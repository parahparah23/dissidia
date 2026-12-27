// RetroAchievements client. See include/psp_achievements.h.
#include "psp_achievements.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "../third_party/rcheevos/include/rc_client.h"
#include "../third_party/rcheevos/include/rc_error.h"
#include "../third_party/rcheevos/src/rhash/md5.h"

namespace fs = std::filesystem;

namespace psp_ach {
namespace {

constexpr uint32_t kRamSize = 64u << 20;
using Clock = std::chrono::steady_clock;

enum class State { LoggedOut, LoggingIn, Loading, Ready, Offline, Failed };

struct Job { std::string url, post; rc_client_server_callback_t done; void* data; };

// One login: a client and the thread that runs its web requests. Logging out only lets go of it: the thread drops the
// answers still to come (the library reads the unloaded game when an unlock's answer arrives after a logout) and frees both.
struct Session {
    rc_client_t* client = nullptr;
    std::mutex mu;
    std::condition_variable cv, idle;
    std::deque<Job> jobs;
    std::atomic<bool> stop{false};
    bool finished = false;
    Transport transport;
    std::string agent;
};

std::mutex g_run;                 // a client is in use: a frame, an answer from the server, a login or logout
std::mutex g_mu;                  // everything below; taken after g_run, never held while calling the client
Config g_cfg;
std::shared_ptr<Session> g_session;
State g_state = State::LoggedOut;
std::string g_error, g_paused;
bool g_enabled = true;
Clock::time_point g_retry_at{};
float g_acc = 0;                  // game thread

void work(std::shared_ptr<Session> w) {
    std::unique_lock<std::mutex> l(w->mu);
    for (;;) {
        w->cv.wait(l, [&] { return w->stop || !w->jobs.empty(); });
        if (w->stop) break;
        Job j = std::move(w->jobs.front());
        w->jobs.pop_front();
        l.unlock();
        const Http h = w->transport ? w->transport(j.url, j.post, w->agent) : Http{};
        std::fill(j.post.begin(), j.post.end(), '\0');   // a login's password
        rc_api_server_response_t r{};
        r.body = h.body.c_str();
        r.body_length = h.body.size();
        r.http_status_code = h.status > 0 ? h.status : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
        {
            std::lock_guard<std::mutex> run(g_run);
            if (!w->stop) j.done(&r, j.data);
        }
        l.lock();
    }
    rc_client_destroy(w->client);
    w->finished = true;
    w->idle.notify_all();
}

void RC_CCONV on_server_call(const rc_api_request_t* rq, rc_client_server_callback_t done, void* data, rc_client_t* c) {
    Session* w = static_cast<Session*>(rc_client_get_userdata(c));
    std::lock_guard<std::mutex> l(w->mu);
    w->jobs.push_back({rq->url, rq->post_data ? rq->post_data : "", done, data});
    w->cv.notify_one();
}

uint32_t RC_CCONV on_read(uint32_t address, uint8_t* out, uint32_t n, rc_client_t*) {
    return read_memory(g_cfg.rdram, address, out, n);
}

void notify(const std::string& s) { if (g_cfg.notify) g_cfg.notify(s); }

void RC_CCONV on_event(const rc_client_event_t* e, rc_client_t*) {
    switch (e->type) {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
        std::fprintf(stderr, "[ACH] unlocked %u: %s (%u)\n", e->achievement->id, e->achievement->title, e->achievement->points);
        notify("Achievement: " + std::string(e->achievement->title) + " (" + std::to_string(e->achievement->points) + ")");
        break;
    case RC_CLIENT_EVENT_GAME_COMPLETED: notify("All achievements earned"); break;
    case RC_CLIENT_EVENT_SERVER_ERROR:
        std::fprintf(stderr, "[ACH] server error (%s): %s\n", e->server_error->api ? e->server_error->api : "", e->server_error->error_message ? e->server_error->error_message : "");
        notify("RetroAchievements: the server refused a request");
        break;
    case RC_CLIENT_EVENT_DISCONNECTED: notify("RetroAchievements: no connection, unlocks are waiting"); break;
    case RC_CLIENT_EVENT_RECONNECTED: notify("RetroAchievements: connected again, unlocks were sent"); break;
    default:
        if (const char* v = std::getenv("PSPRECOMP_ACH_LOG"); v && *v && *v != '0') std::fprintf(stderr, "[ACH] event %u\n", e->type);
        break;
    }
}

// The login file: user, token and a mark, one per line. Empty first lines = logged out on purpose (cloud sync leaves that alone).
struct Key {
    std::string user, token;
    std::string mark;   // "new" = typed here and not in the cloud yet, "refused" = the site no longer takes the token
    bool ok() const { return !user.empty() && !token.empty(); }
    bool usable() const { return ok() && mark != "refused"; }
    std::string text() const { return user + "\n" + token + "\n"; }
};

bool parse_key(std::istream& f, Key* k) {
    if (!std::getline(f, k->user) || !std::getline(f, k->token)) return false;
    std::getline(f, k->mark);
    return true;
}

bool read_key(const std::string& path, Key* k) {   // false = no file
    std::ifstream f(fs::u8path(path), std::ios::binary);
    return parse_key(f, k);
}

void write_key(const std::string& path, const Key& k) {
    const fs::path p = fs::u8path(path), tmp = fs::u8path(path + ".tmp");
    std::error_code ec;
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);   // before the token is in it
        f << k.text() << k.mark << '\n';
        if (!f.flush()) { std::fprintf(stderr, "[ACH] cannot save the login\n"); return; }
    }
    fs::rename(tmp, p, ec);
    if (ec) std::fprintf(stderr, "[ACH] cannot save the login: %s\n", ec.message().c_str());
}

bool refused_login(int result) { return result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN || result == RC_ACCESS_DENIED; }

// Everything but a refused login is tried again: a site in maintenance answers too, with an error page.
void failed(int result, const char* error) {   // under g_mu
    if (!refused_login(result)) {
        g_state = State::Offline;
        g_retry_at = Clock::now() + std::chrono::seconds(g_cfg.retry_s);
    } else {
        g_state = State::Failed;
        g_error = error && *error ? error : "Login failed";
    }
    std::fprintf(stderr, "[ACH] %s%s\n", g_state == State::Offline ? "no connection, trying again later: " : "", error ? error : "");
}

void RC_CCONV on_loaded(int result, const char* error, rc_client_t* c, void*) {
    std::string msg;
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (result == RC_NO_GAME_LOADED) { g_state = State::Failed; g_error = "This game disc is not recognised"; std::fprintf(stderr, "[ACH] unknown disc\n"); return; }
        if (result != RC_OK) { failed(result, error); return; }
        g_state = State::Ready;
    }
    rc_client_user_game_summary_t s;
    rc_client_get_user_game_summary(c, &s);
    const rc_client_game_t* g = rc_client_get_game_info(c);
    std::fprintf(stderr, "[ACH] game %u \"%s\": %u of %u achievements\n", g ? g->id : 0, g ? g->title : "", s.num_unlocked_achievements, s.num_core_achievements);
    notify("RetroAchievements: " + std::to_string(s.num_unlocked_achievements) + " of " + std::to_string(s.num_core_achievements) + " earned");
}

void RC_CCONV on_login(int result, const char* error, rc_client_t* c, void* typed) {   // typed: with a password, not the saved token
    std::string sfo, eboot;
    {
        std::lock_guard<std::mutex> l(g_mu);
        Key k;
        read_key(g_cfg.key_path, &k);
        if (result != RC_OK) {
            if (typed == nullptr && refused_login(result) && k.ok()) { k.mark = "refused"; write_key(g_cfg.key_path, k); }
            failed(result, error);
            return;
        }
        if (const rc_client_user_t* u = rc_client_get_user_info(c)) {
            const std::string mark = typed || (k.mark == "new") ? "new" : "";
            write_key(g_cfg.key_path, {u->username, u->token, mark});
        }
        sfo = g_cfg.sfo_path; eboot = g_cfg.eboot_path;
        g_state = State::Loading;
    }
    const std::string hash = game_hash(sfo, eboot);
    if (hash.empty()) {
        std::lock_guard<std::mutex> l(g_mu);
        g_state = State::Failed; g_error = "EBOOT.enc.bin is missing in the game's folder: run the setup again";
        std::fprintf(stderr, "[ACH] cannot read %s or %s\n", sfo.c_str(), eboot.c_str());
        return;
    }
    rc_client_begin_load_game(c, hash.c_str(), on_loaded, nullptr);
}

std::string agent_version(const std::string& v) {   // "v1.2.3" -> "1.2.3"; a development build is not a release number
    int a, b, c, n = 0;
    return std::sscanf(v.c_str(), "v%d.%d.%d%n", &a, &b, &c, &n) == 3 && size_t(n) == v.size() ? v.substr(1) : "0.0.1";
}

#if defined(_WIN32)
constexpr const char* kOs = "Windows";
#elif defined(__ANDROID__)
constexpr const char* kOs = "Android";
#elif defined(__APPLE__)
constexpr const char* kOs = "macOS";
#else
constexpr const char* kOs = "Linux";
#endif

// g_run must be held. The old client's thread ends by itself.
std::shared_ptr<Session> let_go(State now) {
    std::lock_guard<std::mutex> l(g_mu);
    std::shared_ptr<Session> w = std::move(g_session);
    g_session = nullptr;
    g_state = now;
    g_error.clear();
    if (w) {
        std::lock_guard<std::mutex> wl(w->mu);
        w->stop = true;
        w->cv.notify_all();
    }
    return w;
}

// Starts a login; an empty password means with the saved token. g_run must be held.
void begin_login(const std::string& user, const std::string& password) {
    std::string u = user, token, version;
    auto w = std::make_shared<Session>();
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (!g_enabled || !g_cfg.transport) return;
        if (password.empty()) {
            Key k;
            if (!read_key(g_cfg.key_path, &k) || !k.ok()) return;
            u = k.user; token = k.token;
        }
        w->transport = g_cfg.transport;
        version = g_cfg.version;
    }
    let_go(State::LoggingIn);
    rc_client_t* c = w->client = rc_client_create(on_read, on_server_call);
    if (!c) return;
    rc_client_set_hardcore_enabled(c, 0);   // their rule for recompilations; never turned on
    rc_client_set_userdata(c, w.get());
    rc_client_set_event_handler(c, on_event);
    // (background memory reads stay allowed: they only check addresses while the set loads, and without them a login made in
    // the settings menu, where the game stands still, would finish only after the menu is closed)
    char clause[64] = "";
    rc_client_get_user_agent_clause(c, clause, sizeof clause);
    w->agent = "Dissidia-Recomp/" + agent_version(version) + " (" + kOs + ") " + clause;
    std::thread(work, w).detach();   // (shutdown waits for it, but not for a request that hangs)
    { std::lock_guard<std::mutex> l(g_mu); g_session = w; }
    if (password.empty()) rc_client_begin_login_with_token(c, u.c_str(), token.c_str(), on_login, nullptr);
    else rc_client_begin_login_with_password(c, u.c_str(), password.c_str(), on_login, c);
}

}  // namespace

int frames_due(float& acc, float ticks) {
    acc += ticks;
    const int n = std::max(0, int(acc + 1e-3f));   // (90 steps of 0.6667 make 60, not 59.99)
    acc -= float(n);
    return n;
}

std::string game_hash(const std::string& sfo_path, const std::string& eboot_path) {
    md5_state_t st;
    md5_init(&st);
    std::vector<char> buf(1 << 16);
    for (const std::string* p : {&sfo_path, &eboot_path}) {
        std::ifstream f(fs::u8path(*p), std::ios::binary);
        if (!f) return "";
        while (f.read(buf.data(), std::streamsize(buf.size())), f.gcount() > 0)
            md5_append(&st, reinterpret_cast<const md5_byte_t*>(buf.data()), int(f.gcount()));
        if (f.bad()) return "";
    }
    md5_byte_t d[16];
    md5_finish(&st, d);
    char hex[33];
    for (int i = 0; i < 16; i++) std::snprintf(hex + i * 2, 3, "%02x", d[i]);
    return hex;
}

uint32_t read_memory(const uint8_t* rdram, uint32_t address, uint8_t* out, uint32_t n) {
    if (!rdram || address >= kRamSize) return 0;
    n = std::min(n, kRamSize - address);
    std::memcpy(out, rdram + address, n);
    return n;
}

void init(const Config& c) {
    shutdown();
    std::lock_guard<std::mutex> run(g_run);
    { std::lock_guard<std::mutex> l(g_mu); g_cfg = c; g_paused.clear(); }
    begin_login("", "");
}

void shutdown() {
    std::shared_ptr<Session> w;
    { std::lock_guard<std::mutex> run(g_run); w = let_go(State::LoggedOut); }
    if (!w) return;
    std::unique_lock<std::mutex> l(w->mu);
    w->idle.wait_for(l, std::chrono::seconds(1), [&] { return w->finished; });
}

void login(const std::string& user, const std::string& password) {
    if (user.empty() || password.empty()) return;
    std::lock_guard<std::mutex> run(g_run);
    begin_login(user, password);
}

void logout() {
    std::lock_guard<std::mutex> run(g_run);
    let_go(State::LoggedOut);
    std::lock_guard<std::mutex> l(g_mu);
    write_key(g_cfg.key_path, {});
}

bool logged_in() {
    Key k;
    std::lock_guard<std::mutex> l(g_mu);
    return read_key(g_cfg.key_path, &k) && k.usable();
}

std::string key_export(bool* fresh) {
    Key k;
    std::lock_guard<std::mutex> l(g_mu);
    read_key(g_cfg.key_path, &k);
    *fresh = k.usable() && k.mark == "new";
    return k.usable() ? k.text() : "";
}

void key_exported(const std::string& sent) {
    Key k;
    std::lock_guard<std::mutex> l(g_mu);
    if (!read_key(g_cfg.key_path, &k) || k.mark != "new" || k.text() != sent) return;
    k.mark.clear();
    write_key(g_cfg.key_path, k);
}

bool key_import(const std::string& text) {
    Key in, k;
    std::istringstream f(text);
    if (text.size() > 512 || !parse_key(f, &in) || !in.ok()) return false;
    for (unsigned char ch : in.user + in.token) if (ch <= ' ' || ch == 0x7F) return false;
    in.mark.clear();
    std::lock_guard<std::mutex> run(g_run);
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (g_cfg.key_path.empty()) return false;
        if (read_key(g_cfg.key_path, &k) && (k.mark != "refused" || k.token == in.token)) return false;
        write_key(g_cfg.key_path, in);
    }
    std::fprintf(stderr, "[ACH] login taken from cloud sync\n");
    begin_login("", "");
    return true;
}

void set_enabled(bool on) {
    std::lock_guard<std::mutex> run(g_run);
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (g_enabled == on) return;
        g_enabled = on;
    }
    if (on) begin_login("", "");
    else let_go(State::LoggedOut);
}

bool enabled() {
    std::lock_guard<std::mutex> l(g_mu);
    return g_enabled;
}

std::string status() {
    std::lock_guard<std::mutex> run(g_run);
    std::lock_guard<std::mutex> l(g_mu);
    if (!g_enabled) return "Off";
    switch (g_state) {
    case State::LoggedOut: return "Not logged in";
    case State::LoggingIn: case State::Loading: return "Connecting...";
    case State::Offline: return "No connection";
    case State::Failed: return g_error;
    case State::Ready: break;
    }
    if (!g_paused.empty()) return "Paused: " + g_paused;
    rc_client_user_game_summary_t s;
    rc_client_get_user_game_summary(g_session->client, &s);
    return std::to_string(s.num_unlocked_achievements) + " of " + std::to_string(s.num_core_achievements) + " earned";
}

void frame(float ticks, const char* paused) {
    if (!paused) g_acc += ticks;
    std::unique_lock<std::mutex> run(g_run, std::try_to_lock);   // (an answer is being read: its frames follow with the next one)
    if (!run) return;
    rc_client_t* c;
    bool retry;
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (!g_session || !g_enabled) { g_acc = 0; return; }
        c = g_session->client;
        retry = g_state == State::Offline && Clock::now() >= g_retry_at;
        if (g_state != State::Ready && !retry) { g_acc = 0; return; }
        if (g_paused != (paused ? paused : "")) g_paused = paused ? paused : "";
    }
    if (retry) {
        if (logged_in()) begin_login("", "");
        else let_go(State::LoggedOut);   // a first login that never got through: the password was not kept
        return;
    }
    const int due = paused ? 0 : frames_due(g_acc, 0);
    if (!due) rc_client_idle(c);
    for (int i = 0; i < due; i++) rc_client_do_frame(c);
}

}  // namespace psp_ach
