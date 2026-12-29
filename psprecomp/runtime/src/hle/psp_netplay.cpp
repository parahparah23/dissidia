// runtime/src/hle/psp_netplay.cpp - netplay helpers on top of the ad-hoc emulation. See include/psp_netplay.h.
#include "psp_netplay.h"
#include "psp_env_hot.h"
#include "hle/psp_hle_adhoc.h"
#include "psp_ge_draw.h"
#include "psp_report.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <set>
#include <map>
#include <mutex>
#include <string>
#include <vector>

std::string psp_adhoc_peer_nick(const uint8_t* mac);   // psp_hle_adhoc.cpp
std::string psp_git_commit();                           // psp_report.cpp

namespace {
// The battle in progress is repaired by the rollback engine's own check / resync (tag rollback opt-in): the lock-step's toasts and the automatic upload stay quiet then (one repair mechanism per battle).
std::atomic<bool> g_rb_owns{false};
bool g_rb_seen = false;   // some frame of this match was repaired by rollback
std::atomic<uint64_t> g_frame{0};
std::atomic<bool> g_battle{false};
const bool g_trace = [] { const char* e = ENV_HOT("PSPRECOMP_NET_TRACE"); return e && e[0] && e[0] != '0'; }();

std::atomic<int> g_delay{-1};        // the setting: -1 not read from the environment yet, 0 Auto, 1..8 fixed
std::atomic<int> g_auto_delay{PSP_NETPLAY_DEFAULT_DELAY};   // what Auto chose at the last battle start
std::atomic<int> g_check{-1};

// ---- desync check ----
// Message: "NSYN", version, value count, 2 spare bytes, frame (u32 LE), then the values (u32 LE each).
constexpr uint8_t MSG_VERSION = 1;
constexpr size_t MSG_HDR = 12, MAX_VALUES = 160;
constexpr uint32_t KEEP_FRAMES = 600;   // frames kept waiting for the other side's values
using Mac = std::array<uint8_t, 6>;
using Values = std::vector<uint32_t>;

std::mutex g_mu;
const char* const* g_names = nullptr;
int g_name_count = 0;
constexpr uint32_t NEAR_FRAMES = 64;           // two players of one battle are never this far apart: a bigger step back in a frame number is another battle
struct Local { Values v; bool bad = false; };   // bad: this frame differed from some player already (g_mismatched counts frames, not pairs)
struct Remote { std::map<uint32_t, Values> v; uint32_t last = 0; };   // values that came before ours; last: the newest frame heard from that player
std::map<uint32_t, Local> g_local;             // frame -> our values, kept for KEEP_FRAMES: every other player's are compared with them
std::map<Mac, Remote> g_remote;
uint32_t g_last_local = 0;
bool g_have_local = false, g_over = false;     // over: the battle flag fell, the next battle's values may come before ours
uint64_t g_compared = 0, g_mismatched = 0;     // pairs / frames
int g_reports = 0;                             // mismatching frames reported in full so far (the first few: tells a fixed difference, e.g. leftover memory, from a growing one, e.g. float drift)
int64_t g_next_summary = 0;
std::deque<PspNetMismatch> g_events;               // mismatches not yet taken by the game module (capped)
std::atomic<uint32_t> g_first_bad{0xFFFFFFFFu};   // the first mismatching frame of this battle (psp_netplay_first_mismatch)

// ---- automatic desync log (psp_netplay.h "Automatic desync report") ----
struct MatchDesync {
    bool any = false;
    uint32_t first_frame = 0;
    std::string first_field, fields, mode;
    uint64_t count = 0;
    std::set<std::string> peers;
};
MatchDesync g_desync;                          // this match (under g_mu)
std::atomic<int> g_auto{-1};                   // the setting: -1 from the environment, 0 off, 1 on
std::string (*g_mode_hook)() = nullptr;
std::deque<int64_t> g_auto_sent;               // times of the automatic uploads (AUTO_PER_HOUR per hour)
std::atomic<int> g_auto_result{0};             // set by the upload thread: 1 sent (toast), 2 failed (quiet)
constexpr int AUTO_PER_HOUR = 30;   // no GitHub issue is made for these (stored privately), so allow one for nearly every match
constexpr const char* BATTLE_MARK = "[NETSYNC] battle begins";   // log line at the start of every online battle: where the report's log begins

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
std::string mac_str(const Mac& m) {
    char b[24];
    std::snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    return b;
}
const char* field_name(int i) { return (g_names && i < g_name_count && g_names[i]) ? g_names[i] : "?"; }

void summary(const char* why) {   // caller holds g_mu
    if (g_compared || g_mismatched)
        std::fprintf(stderr, "[NETSYNC] %s: frames compared %llu, mismatched %llu\n", why, (unsigned long long)g_compared,
                     (unsigned long long)g_mismatched);
}

void compare(const Mac& peer, uint32_t frame, Local& ours, const Values& theirs) {   // caller holds g_mu
    const Values& mine = ours.v;
    g_compared++;
    int differ = 0, first = -1;
    const size_t n = std::min(mine.size(), theirs.size());
    for (size_t i = 0; i < n; i++)
        if (mine[i] != theirs[i]) { if (first < 0) first = (int)i; differ++; }
    if (mine.size() != theirs.size()) differ++;
    if (!differ) return;
    const bool news = !ours.bad;   // the first player this frame differs from
    ours.bad = true;
    if (news) g_mismatched++;
    if (first >= 0 && g_events.size() < 32) {
        PspNetMismatch e{}; e.frame = frame; std::memcpy(e.mac, peer.data(), 6);
        for (size_t i = 0; i < n && e.count < 96; i++) if (mine[i] != theirs[i]) e.fields[e.count++] = (uint16_t)i;
        g_events.push_back(e);
    }
    static const uint64_t say = std::max(1, 150 / psp_netplay_check_every());   // checks in 150 frames (5 s)
    if (news && g_reports >= 3 && (g_mismatched % say) == 0) {   // later on: which fields still differ (a fixed word or a spreading split)
        std::string names;
        for (size_t i = 0; i < n; i++) if (mine[i] != theirs[i]) { names += ' '; names += field_name((int)i); }
        std::fprintf(stderr, "[NETSYNC] frame %u: %d fields differ:%s\n", frame, differ, names.c_str());
    }
    // A fight that stays out of sync is not the same fight on every machine (the player may not be able to move on one
    // of them, see docs/multiplayer.md "Persistent desync"): the first toast lasts 6 s only, so say it again every ~5 s
    // of mismatching with what to do.
    static const bool old_toast = ENV_HOT("PSPRECOMP_DESYNC_TOAST_OLD") != nullptr;
    if (news && !old_toast && g_mismatched >= say && (g_mismatched % say) == 0 && (!g_rb_owns.load() || g_mismatched >= 6 * say)) {
        std::fprintf(stderr, "[NETSYNC] still out of sync with %s after %llu mismatched frames: the fight differs on the machines (other build, other mods, other save data): leave the match from the pause menu\n",
                     mac_str(peer).c_str(), (unsigned long long)g_mismatched);
        // Name the player this machine differs from when known.
        const std::string who = ENV_HOT("PSPRECOMP_DESYNC_NAME_OLD") ? std::string() : psp_adhoc_peer_nick(peer.data());
        const std::string txt = "Out of sync with " + (who.empty() ? std::string("another player") : who) + ". Check that you both have the same version and mods.";
        ge_draw_toast(txt.c_str(), 5000, 40);
    }
    if (frame < g_first_bad.load(std::memory_order_relaxed)) g_first_bad.store(frame, std::memory_order_relaxed);
    {   // the per-match record for the automatic report: first frame (the lowest), its first field, which fields, how many frames, which peers
        MatchDesync& d = g_desync;
        if (!d.any || frame < d.first_frame) {
            d.first_frame = frame;
            d.first_field = first >= 0 ? field_name(first) : "(value count)";
            d.fields.clear();
            for (size_t i = 0; i < n && d.fields.size() < 300; i++) if (mine[i] != theirs[i]) { d.fields += d.fields.empty() ? "" : " "; d.fields += field_name((int)i); }
            if (g_mode_hook) d.mode = g_mode_hook();
        }
        d.any = true;
        if (news) d.count++;
        if (d.peers.size() < 8) d.peers.insert(mac_str(peer));
    }
    if (g_reports >= 3) return;
    g_reports++;
    char msg[160];
    if (first >= 0) {
        std::fprintf(stderr, "[NETSYNC] DESYNC at frame %u with %s: %d of %zu fields differ, first %s local %08X remote %08X\n", frame,
                     mac_str(peer).c_str(), differ, n, field_name(first), mine[first], theirs[first]);
        for (size_t i = 0; i < n; i++)
            if (mine[i] != theirs[i]) std::fprintf(stderr, "[NETSYNC]   %-24s local %08X remote %08X\n", field_name((int)i), mine[i], theirs[i]);
        { const std::string who = ENV_HOT("PSPRECOMP_DESYNC_NAME_OLD") ? std::string() : psp_adhoc_peer_nick(peer.data());
          if (who.empty()) std::snprintf(msg, sizeof msg, "Desync frame %u (%s)", frame, field_name(first));
          else std::snprintf(msg, sizeof msg, "Desync with %s frame %u (%s)", who.c_str(), frame, field_name(first)); }
    } else {
        std::fprintf(stderr, "[NETSYNC] DESYNC at frame %u with %s: %zu values here, %zu there (different builds?)\n", frame,
                     mac_str(peer).c_str(), mine.size(), theirs.size());
        std::snprintf(msg, sizeof msg, "The other player has a different version");
    }
    ge_draw_toast(msg, 6000, 40);
}

void prune(uint32_t newest) {   // caller holds g_mu
    auto cut = [&](auto& m) {
        m.erase(m.begin(), m.lower_bound(newest > KEEP_FRAMES ? newest - KEEP_FRAMES : 0));
        m.erase(m.upper_bound(newest + KEEP_FRAMES), m.end());
    };
    cut(g_local);
    for (auto& [mac, r] : g_remote) cut(r.v);
}
}  // namespace

namespace {
// The match is over (the battle flag fell, or the next match starts): send its log when it had a desync. Caller must NOT hold g_mu.
void finish_match() {
    MatchDesync d;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_desync.any) return;
        d = std::move(g_desync);
        g_desync = MatchDesync();
    }
    std::fprintf(stderr, "[NETSYNC] match had a desync (first frame %u, %s, %llu checked frames)\n", d.first_frame, d.first_field.c_str(), (unsigned long long)d.count);
    if (g_rb_seen) { g_rb_seen = false; std::fprintf(stderr, "[NETSYNC] rollback battle: its own resync handles desyncs; no automatic report\n"); return; }
    if (!psp_netplay_auto_report()) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const int64_t now = now_ms();
        while (!g_auto_sent.empty() && now - g_auto_sent.front() > 3600 * 1000) g_auto_sent.pop_front();
        if ((int)g_auto_sent.size() >= AUTO_PER_HOUR) { std::fprintf(stderr, "[NETSYNC] automatic report skipped (%d per hour)\n", AUTO_PER_HOUR); return; }
        g_auto_sent.push_back(now);
    }
    psp_report::Params p;
    p.kind = "auto-desync";
    p.title = "auto-desync";
    p.description = "Sent automatically after a lock-step match went out of sync.";
    p.include_dump = false;
    p.log_mark = BATTLE_MARK;
    p.hold = [] { return psp_netplay_in_battle(); };   // (the retry two minutes later may fall into the next battle)
    std::string peers;
    for (const auto& m : d.peers) peers += (peers.empty() ? "" : ",") + m;
    p.desync = {{"build", psp_git_commit()}, {"mode", d.mode}, {"first_frame", std::to_string(d.first_frame)}, {"first_field", d.first_field},
                {"fields", d.fields}, {"count", std::to_string(d.count * static_cast<uint64_t>(psp_netplay_check_every()))}, {"peers", peers}};   // (count: in frames)
    if (psp_settings_report_contact()) p.contact = psp_report::contact_lines();   // names only when "Include my names" is on, as for a normal report
    psp_report::send_background(p, [](bool ok) { g_auto_result.store(ok ? 1 : 2); });
}
}  // namespace

void psp_netplay_frame_end(bool battle) {
    g_frame.fetch_add(1, std::memory_order_relaxed);
    const bool was = g_battle.exchange(battle, std::memory_order_relaxed);
    if (battle && !was && psp_adhoc_in_session()) std::fprintf(stderr, "%s\n", BATTLE_MARK);
    if (was && !battle) {
        finish_match();
        std::lock_guard<std::mutex> lk(g_mu);   // nothing of this battle may meet the next one, whose frame numbers start again
        g_local.clear();
        g_remote.clear();
        g_over = true;
    }
    const int r = g_auto_result.exchange(0);
    if (r == 1) ge_draw_toast("That match went out of sync. A report was sent to the developer.", 6000, 40);
}
bool psp_netplay_take_mismatch(PspNetMismatch* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_events.empty()) return false;
    *out = g_events.front(); g_events.pop_front();
    return true;
}
bool psp_netplay_in_battle() { return g_battle.load(std::memory_order_relaxed); }
bool psp_netplay_auto_report() {
    int a = g_auto.load(std::memory_order_relaxed);
    if (a < 0) { const char* e = ENV_HOT("PSPRECOMP_AUTO_DESYNC"); a = (e && e[0] == '0') ? 0 : 1; g_auto.store(a, std::memory_order_relaxed); }
    return a != 0;
}
void psp_netplay_set_auto_report(bool on) { g_auto.store(on ? 1 : 0, std::memory_order_relaxed); }
void psp_netplay_set_mode_hook(std::string (*mode)()) { g_mode_hook = mode; }
uint32_t psp_netplay_first_mismatch() { return g_first_bad.load(std::memory_order_relaxed); }
uint64_t psp_netplay_frame() { return g_frame.load(std::memory_order_relaxed); }

int psp_netplay_delay_setting() {
    int d = g_delay.load(std::memory_order_relaxed);
    if (d < 0) {
        const char* e = ENV_HOT("PSPRECOMP_NET_DELAY");
        if (!e || !*e) e = ENV_HOT("PSPRECOMP_NET_INPUT_DELAY");   // the old name
        d = (!e || !*e || !std::strcmp(e, "auto")) ? PSP_NETPLAY_AUTO_DELAY : std::clamp(std::atoi(e), PSP_NETPLAY_AUTO_DELAY, PSP_NETPLAY_MAX_DELAY);
        g_delay.store(d, std::memory_order_relaxed);
    }
    return d;
}
int psp_netplay_input_delay() {
    const int d = psp_netplay_delay_setting();
    return d == PSP_NETPLAY_AUTO_DELAY ? g_auto_delay.load(std::memory_order_relaxed) : d;
}
void psp_netplay_set_input_delay(int frames) { g_delay.store(std::clamp(frames, PSP_NETPLAY_AUTO_DELAY, PSP_NETPLAY_MAX_DELAY), std::memory_order_relaxed); }

int psp_netplay_delay_for(int rtt_ms, int jitter_ms) {
    const double need = std::max(0, rtt_ms) + 4.0 * std::max(0, jitter_ms) + 12.0;   // ms the two delays together have to cover
    const int lost = rtt_ms > 20 ? 1 : 0;   // not a LAN: one frame more, so that a lost packet (its words come with the next, a frame later) is not a wait
    return std::clamp(static_cast<int>(std::ceil(need / (2000.0 / 30.0))) + lost, PSP_NETPLAY_MIN_DELAY, PSP_NETPLAY_MAX_DELAY);
}
static std::atomic<bool> g_rollback{false};
// The battle in progress is repaired by the rollback engine's own check / resync (tag rollback opt-in): the lock-step's toasts and the automatic upload then stay quiet (one repair mechanism per battle).
void psp_netplay_set_rb_owns_repair(bool on) { g_rb_owns.store(on, std::memory_order_relaxed); if (on) g_rb_seen = true; }
void psp_netplay_set_rollback(bool on) { g_rollback.store(on, std::memory_order_relaxed); }
bool psp_netplay_rollback() { return g_rollback.load(std::memory_order_relaxed); }
int psp_netplay_pick_delay(const uint8_t (*macs)[6], int n) {
    const int set = psp_netplay_delay_setting();
    if (set != PSP_NETPLAY_AUTO_DELAY) return set;
    int jit = -1, loss = 0;
    const int rtt = psp_adhoc_ping_stats(macs, n, &jit, &loss);
    // A path that loses packets (1 % of the pings or more): one frame more. A lost packet's words come with the next
    // one, a frame later, and with jitter on top the delay for a clean path is one frame short for it.
    const int d = rtt < 0 ? PSP_NETPLAY_DEFAULT_DELAY : std::min(PSP_NETPLAY_MAX_DELAY, psp_netplay_delay_for(rtt, jit) + (loss >= 10 ? 1 : 0));
    g_auto_delay.store(d, std::memory_order_relaxed);
    if (rtt < 0) std::fprintf(stderr, "[NETPLAY] network delay Auto: %d frames (no ping from the other player yet)\n", d);
    else std::fprintf(stderr, "[NETPLAY] network delay Auto: %d frame(s) for a round trip of %d ms, jitter %d ms, %.1f %% of the pings lost\n", d, rtt, std::max(0, jit), loss / 10.0);
    return d;
}

bool psp_netplay_sync_check() {
    int c = g_check.load(std::memory_order_relaxed);
    if (c < 0) {
        const char* e = ENV_HOT("PSPRECOMP_NET_SYNCCHECK");
        c = (e && e[0] == '0') ? 0 : 1;
        g_check.store(c, std::memory_order_relaxed);
    }
    return c != 0;
}
void psp_netplay_set_sync_check(bool on) { g_check.store(on ? 1 : 0, std::memory_order_relaxed); }
int psp_netplay_check_every() {
    static const int every = [] { const char* e = std::getenv("PSPRECOMP_NETSYNC_EVERY"); return e && *e ? std::clamp(std::atoi(e), 1, 30) : 10; }();
    return every;
}

void psp_netplay_set_fields(const char* const* names, int count) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_names = names;
    g_name_count = count;
}

void psp_netplay_submit_state(uint32_t frame, const uint32_t* values, int count) {
    if (!psp_netplay_sync_check() || count <= 0) return;
    count = std::min<int>(count, (int)MAX_VALUES);
    {
        std::unique_lock<std::mutex> lk(g_mu);
        if (g_have_local && frame < g_last_local) {   // a new battle
            summary("battle over");
            if (g_desync.any) { lk.unlock(); finish_match(); lk.lock(); }
            g_local.clear();
            for (auto& [mac, r] : g_remote) {   // what is left from the old battle
                r.v.erase(r.v.lower_bound(frame + NEAR_FRAMES), r.v.end());
                r.last = r.v.empty() ? 0 : r.v.rbegin()->first;
            }
            g_compared = g_mismatched = 0;
            g_reports = 0;
            g_events.clear();
            g_first_bad.store(0xFFFFFFFFu, std::memory_order_relaxed);
        }
        g_have_local = true;
        g_over = false;
        g_last_local = frame;
        Local& l = g_local[frame];
        l.v.assign(values, values + count);
        l.bad = false;
        for (auto& [mac, r] : g_remote) {
            auto it = r.v.find(frame);
            if (it == r.v.end()) continue;
            compare(mac, frame, l, it->second);
            r.v.erase(it);
        }
        prune(frame);
        const int64_t t = now_ms();
        static uint64_t said = 0;   // (a fight run faster than real time in a test is over before the clock says it is time)
        if (g_compared < said) said = 0;
        if (t >= g_next_summary || g_compared >= said + 600) {
            said = g_compared;
            if (g_next_summary) summary("so far");
            g_next_summary = t + 10000;
        }
    }
    std::vector<uint8_t> msg(MSG_HDR + 4 * (size_t)count);
    std::memcpy(msg.data(), "NSYN", 4);
    msg[4] = MSG_VERSION;
    msg[5] = (uint8_t)count;
    std::memcpy(&msg[8], &frame, 4);
    std::memcpy(&msg[MSG_HDR], values, 4 * (size_t)count);
    psp_adhoc_send_aux(msg.data(), msg.size());
}

void psp_netplay_on_message(const uint8_t src_mac[6], const uint8_t* data, size_t n) {
    if (n < MSG_HDR || std::memcmp(data, "NSYN", 4) != 0 || data[4] != MSG_VERSION) return;
    const size_t count = data[5];
    if (n < MSG_HDR + 4 * count || !psp_netplay_sync_check()) return;
    uint32_t frame;
    std::memcpy(&frame, data + 8, 4);
    if (frame % static_cast<uint32_t>(psp_netplay_check_every())) return;   // no values of ours for it (an older build sends every frame)
    Values v(count);
    std::memcpy(v.data(), data + MSG_HDR, 4 * count);
    Mac mac;
    std::memcpy(mac.data(), src_mac, 6);
    std::lock_guard<std::mutex> lk(g_mu);
    Remote& r = g_remote[mac];
    if (frame + NEAR_FRAMES < r.last) {   // that player's next battle (or a very late packet)
        if (!g_over) return;
        r = Remote{};
    }
    r.last = std::max(r.last, frame);
    auto it = g_local.find(frame);
    if (it != g_local.end()) { compare(mac, frame, it->second, v); return; }   // (kept: every player's answer is compared)
    if (g_have_local && !g_over && frame + KEEP_FRAMES < g_last_local) return;   // too old: this side has moved on
    r.v[frame] = std::move(v);
}

bool psp_netplay_trace_on() { return g_trace; }
void psp_netplay_trace_ptp(const char* what, int sock, const uint8_t* data, uint32_t n) {
    if (!g_trace) return;
    char hex[3 * 96 + 1] = {0};
    for (uint32_t i = 0; i < n && i < 96; i++) std::snprintf(hex + i * 3, 4, "%02x ", data[i]);
    std::fprintf(stderr, "[NETTRACE] f=%llu b=%d %s sock=%d n=%u %s\n", (unsigned long long)psp_netplay_frame(), g_battle.load() ? 1 : 0, what, sock, n, hex);
}
