// RetroAchievements client module with a fake server: game time, hash, memory, login, a full unlock. No network.
#include "psp_achievements.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace psp_ach;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { ++fails; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
static void put(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

static bool has(const std::string& s, const char* t) { return s.find(t) != std::string::npos; }

struct Server {
    std::mutex mu;
    std::vector<std::string> posts, agents;
    std::atomic<bool> down{false}, busy{false}, bad_password{false}; std::string dead_token;   // a token the site no longer takes
    Http operator()(const std::string&, const std::string& post, const std::string& agent) {
        { std::lock_guard<std::mutex> l(mu); posts.push_back(post); agents.push_back(agent); }
        if (down) return {0, ""};
        if (busy) return {503, "<html><title>503 Service Temporarily Unavailable</title></html>"};
        auto is = [&](const char* r) { return post.find(std::string("r=") + r) != std::string::npos; };
        if (is("login2")) {
            if (!dead_token.empty() && has(post, ("t=" + dead_token).c_str())) return {401, R"({"Success":false,"Error":"Invalid token","Code":"invalid_credentials"})"};
            if (bad_password) return {401, R"({"Success":false,"Error":"Invalid user/password combination. Please try again","Code":"invalid_credentials"})"};
            return {200, R"({"Success":true,"User":"player","Token":"TOKEN123","Score":0,"SoftcoreScore":0,"Messages":0})"};
        }
        if (is("achievementsets"))
            return {200, R"({"Success":true,"GameId":3515,"Title":"Test Game","ConsoleId":41,"ImageIconUrl":"","RichPresenceGameId":3515,"RichPresencePatch":"","Sets":[{"AchievementSetId":1,"GameId":3515,"Title":null,"Type":"core","ImageIconUrl":"","Achievements":[)"
                         R"({"ID":77,"Title":"Five","Description":"d","Flags":3,"Points":10,"MemAddr":"0xH001000=5","Author":"a","BadgeName":"0","Created":1,"Modified":1,"Type":null,"Rarity":1.0,"RarityHardcore":1.0,"BadgeURL":"","BadgeLockedURL":""}],"Leaderboards":[]}]})"};
        if (is("startsession")) return {200, R"({"Success":true,"Unlocks":[],"HardcoreUnlocks":[],"ServerNow":1700000000})"};
        if (is("awardachievement")) return {200, R"({"Success":true,"Score":10,"SoftcoreScore":10,"AchievementID":77,"AchievementsRemaining":0})"};
        return {200, R"({"Success":true})"};
    }
    int count(const std::string& what) {
        std::lock_guard<std::mutex> l(mu);
        int n = 0;
        for (auto& p : posts) n += p.find(what) != std::string::npos;
        return n;
    }
};

template <class F> static bool wait_for(F f) {
    for (int i = 0; i < 300; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    return false;
}
static void test_game_time() {
    float a = 0; int n = 0;
    for (float t : {2.f, 0.f, 0.f, 0.f}) n += frames_due(a, t);          // 30 Hz logic drawn at 120 fps
    CHECK(n == 2);
    a = 0; CHECK(frames_due(a, 1.f) == 1);                                // 60 Hz menus
    a = 0; n = 0;
    for (int i = 0; i < 90; i++) n += frames_due(a, 60.f / 90.f);         // 90 fps native
    CHECK(n == 59 || n == 60);
}

static void test_hash(const fs::path& d) {
    put(d / "sfo", "abc"); put(d / "eboot", "def");
    CHECK(game_hash((d / "sfo").string(), (d / "eboot").string()) == "e80b5017098950fc58aad83c8c14978e");   // md5("abcdef")
    CHECK(game_hash((d / "missing").string(), (d / "eboot").string()).empty());
}

static void test_memory(const std::vector<uint8_t>& ram) {
    uint8_t out[4];
    CHECK(read_memory(ram.data(), 0x03FFFFFF, out, 1) == 1);
    CHECK(read_memory(ram.data(), 0x04000000, out, 1) == 0);
    CHECK(read_memory(ram.data(), 0x03FFFFFE, out, 4) == 2);
    CHECK(read_memory(ram.data(), 0xFFFFFFFF, out, 4) == 0);
}

int main() {
    const fs::path dir = fs::temp_directory_path() / ("psp_ach_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    std::vector<uint8_t> ram(64u << 20);
    test_game_time();
    test_hash(dir);
    test_memory(ram);

    Server srv;
    std::mutex tm; std::vector<std::string> toasts;
    auto toast_count = [&](const char* t) { std::lock_guard<std::mutex> l(tm); int n = 0; for (auto& s : toasts) n += has(s, t); return n; };
    Config c;
    c.rdram = ram.data();
    c.key_path = (dir / "key").string();
    c.sfo_path = (dir / "sfo").string();
    c.eboot_path = (dir / "eboot").string();
    c.transport = [&](const std::string& u, const std::string& p, const std::string& a) { return srv(u, p, a); };
    c.notify = [&](const std::string& s) { std::lock_guard<std::mutex> l(tm); toasts.push_back(s); };

    // nothing is sent before a login
    init(c);
    for (int i = 0; i < 10; i++) frame(1.f, nullptr);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(srv.posts.empty());
    CHECK(status() == "Not logged in");

    // a first login without a connection: nothing saved to try again with, so it says so instead of trying every frame
    c.retry_s = 0;
    init(c);
    srv.down = true;
    login("player", "hunter2");
    CHECK(wait_for([] { return has(status(), "No connection"); }));
    for (int i = 0; i < 3; i++) frame(1.f, nullptr);
    CHECK(status() == "Not logged in");
    srv.down = false;

    // a wrong password: a readable error, no key file
    srv.bad_password = true;
    login("player", "hunter2");
    CHECK(wait_for([] { return has(status(), "Invalid user/password"); }));
    CHECK(!fs::exists(c.key_path));

    // a login: the token is kept, the password is not; the set is loaded by its hash
    srv.bad_password = false;
    login("player", "hunter2");
    CHECK(wait_for([] { return has(status(), "0 of 1"); }));
    CHECK(has(slurp(c.key_path), "TOKEN123") && !has(slurp(c.key_path), "hunter2"));
#ifndef _WIN32
    CHECK((fs::status(c.key_path).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
#endif
    CHECK(srv.count("r=achievementsets&u=player&t=TOKEN123&m=e80b5017098950fc58aad83c8c14978e") == 1);

    // the site is in maintenance while the game starts: tried again, not given up for the session
    srv.busy = true;
    init(c);
    CHECK(wait_for([] { return has(status(), "No connection"); }));
    srv.busy = false;
    frame(1.f, nullptr);
    c.retry_s = 60;   // (for the next init)
    CHECK(wait_for([] { return has(status(), "0 of 1"); }));

    // paused: the condition is met but not looked at, and the status says why
    for (int i = 0; i < 5; i++) frame(1.f, nullptr);
    ram[0x1000] = 5;
    for (int i = 0; i < 5; i++) frame(1.f, "Training");
    CHECK(has(status(), "Training"));
    CHECK(toast_count("Five") == 0);

    // running again: one unlock, awarded once, never as hardcore
    for (int i = 0; i < 5; i++) frame(1.f, nullptr);
    CHECK(wait_for([&] { return srv.count("r=awardachievement") == 1; }));
    CHECK(toast_count("Five (10)") == 1);
    CHECK(srv.count("h=1") == 0);
    CHECK(wait_for([] { return has(status(), "1 of 1"); }));
    for (auto& a : srv.agents) CHECK(a.rfind("Dissidia-Recomp/", 0) == 0 && has(a, "rcheevos/12.5"));

    // off: no more frames, no more requests
    set_enabled(false);
    const size_t before = srv.posts.size();
    for (int i = 0; i < 5; i++) frame(1.f, nullptr);
    CHECK(status() == "Off" && srv.posts.size() == before);
    shutdown();

    set_enabled(true);

    // the next start logs in with the token; with no network the game's frames never wait
    srv.down = true;
    init(c);
    CHECK(wait_for([] { return has(status(), "No connection"); }));
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; i++) frame(1.f, nullptr);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(200));
    CHECK(srv.count("t=TOKEN123") >= 1);
    CHECK(fs::exists(c.key_path));
    shutdown();

    // logging out while a request runs: no crash, no late toast, the key is gone
    srv.down = false;
    c.transport = [&](const std::string& u, const std::string& p, const std::string& a) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); return srv(u, p, a); };
    init(c);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const int nt = toast_count("");
    logout();
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    CHECK(status() == "Not logged in" && toast_count("") == nt && !logged_in() && !has(slurp(c.key_path), "TOKEN123"));
    shutdown();

    // cloud sync. Logged out here: the cloud's login does not come back by itself, and there is nothing to send
    c.transport = [&](const std::string& u, const std::string& p, const std::string& a) { return srv(u, p, a); };
    init(c);
    bool fresh = true;
    CHECK(key_export(&fresh).empty() && !fresh);
    CHECK(!key_import("player\nTOKEN123\n") && !logged_in());
    // a login typed here is new until it was sent, across a restart too
    login("player", "hunter2");
    CHECK(wait_for([] { return has(status(), "0 of 1"); }));
    const std::string mine = key_export(&fresh);
    CHECK(mine == "player\nTOKEN123\n" && fresh);
    shutdown(); init(c);
    CHECK(wait_for([] { return has(status(), "0 of 1"); }));
    CHECK(key_export(&fresh) == mine && fresh);
    key_exported("player\nOTHER\n"); key_export(&fresh); CHECK(fresh);   // (another login was typed while the old one was on its way)
    key_exported(mine); CHECK(key_export(&fresh) == mine && !fresh);
    CHECK(!key_import("other\nTOKEN9\n") && key_export(&fresh) == mine);   // a working login is never replaced
    shutdown();
    // the site refuses the token (password changed): asks for a login again, does not send it, takes another one from the cloud
    srv.dead_token = "TOKEN123";
    init(c);
    CHECK(wait_for([] { return has(status(), "Invalid token"); }));
    CHECK(!logged_in() && key_export(&fresh).empty());
    CHECK(!key_import(mine));                                             // the same dead one
    srv.dead_token = "none";
    CHECK(key_import("player\nTOKEN456\n"));
    CHECK(wait_for([] { return has(status(), "0 of 1"); }) && logged_in());
    CHECK(srv.count("t=TOKEN456") >= 1);
    shutdown();
    // a new device takes it; damaged files are not taken
    fs::remove(c.key_path);
    init(c);
    for (const char* bad : {"", "player", "player\n", "\nTOKEN\n", "a b\x01\nTOKEN\n"}) CHECK(!key_import(bad));
    CHECK(key_import(mine) && logged_in());
    CHECK(wait_for([] { return has(status(), "0 of 1"); }));
    key_export(&fresh); CHECK(!fresh);                                    // came from the cloud: nothing to send
    shutdown();

    // a disc file that is not there says so (not "unknown disc")
    c.sfo_path = (dir / "missing").string();
    init(c);
    login("player", "hunter2");
    CHECK(wait_for([] { return has(status(), "EBOOT.enc.bin is missing"); }));
    shutdown();

    fs::remove_all(dir);
    if (!fails) std::printf("achievements: all passed\n");
    return fails != 0;
}
