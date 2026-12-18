// games/dissidia/runtime/comm_battle.cpp — Communications Mode battles on our own pad link.
//
// The game's own battle exchange is one function, the role-0 handler FUN_0890D664 (a0 = net = *(0x089D8364) + 0x10D8), run
// once a game frame by the network manager task. It samples this PSP's pad, packs it into a 16-bit word (12 buttons + 4 stick
// directions after the game's dead zone), trades words with the other fighter's PSP and, once both words for frame net+0x48
// are in, writes both into the raw pads' injected samples (pad manager + i * 0x60 + 0x40, player i in slot i on both PSPs)
// and returns 0; otherwise it returns 1 and the battle waits that frame. So online fighters only ever had 8 stick directions,
// its input delay grows to 2 frames and never shrinks, and every late word freezes the battle.
//
// This replaces that handler while a battle runs: each frame this copy's whole pad (buttons, the stick at full resolution) for
// frame f + delay goes to the other fighter's copy over the ad-hoc side channel (psp_adhoc_side_*, type byte 'B'), with this
// copy's last 8 frames in every packet (a lost packet is covered by the next), and the other copy's pad for frame f is injected
// next to ours. Every tenth frame the game's own check value (FUN_0890CD90, as the handler takes it) goes along and is compared
// with the other copy's; a difference ends the battle with the game's error, as the game does. When the other copy's pad for a
// frame is not there after a short wait the handler returns 1, as the game's does, so the game waits that frame (window and
// sound keep going) and the game's own timeout still ends a battle whose peer is gone.
//
// Watched fights (Group Battle's members who are not fighting, role 1, the game's FUN_0890DF58): the leading fighter (player 0)
// keeps both pads of every frame it played and streams them (STREAM, up to 36 frames a packet) to each watcher from the first
// frame that watcher lacks (WATCH says which); a watcher runs the fight from the stream, injecting both pads as the fighters do,
// and compares the game's check values with the leader's. The fighters only link once both saw every watcher announce itself.

// Both copies announce the link at the battle's first frame. A copy that hears nothing from the other within 5 s (an older
// build) keeps the game's own exchange for that battle, so mixed versions still play each other.
//
// Design and addresses from VCKing101's port (https://github.com/VCKing101/Dissidia012-pc, docs/port/communication-mode.md
// sections 4 and 11, port/host/d012_comm_battle.cpp, MIT); this file is our own code for our runtime and ad-hoc layer.
//
// PSPRECOMP_NET_LINK=0 keeps the game's exchange, PSPRECOMP_NET_DELAY=<frames> sets the input delay (default 2, 1..8),
// PSPRECOMP_NET_LINK_LOG=1 logs the link's progress, PSPRECOMP_NET_LINK_DROP=<percent> drops that share of the pad packets
// sent (tests).

#include "psp_game_module.h"
#include "psp_memory.h"
#include "psp_runtime.h"
#include "psp_netplay.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "recomp.h"
#include "gw.h"
#include "net_pause.h"
#include "psp_ge_draw.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include <filesystem>
void ge_draw_record_frames(int n, const char* dir);   // psp_ge_draw.cpp (the DESYNCSHOT aid)

float dissidia_camera_turn();   // camera.cpp
bool dissidia_rb_predict_ok(uint32_t floor);           // rollback.cpp: the warm-up is over and no loading barrier is ahead of the confirmed frames: the handler may predict
bool dissidia_rb_ready();                                   // rollback.cpp: tracking, warm-up over
bool dissidia_rb_battle_live();                             // rollback.cpp: battle phase 3 (the intro is over)
uint32_t dissidia_rb_battle_phase();                       // rollback.cpp: bs+72 (3 the fight, 4+ its finish)
void dissidia_rb_note_barrier(uint32_t frame);           // rollback.cpp: nothing is predicted before / re-simulated across this frame
bool dissidia_rb_in_root_pass();
int dissidia_rb_hold_pass();                             // rollback.cpp: 1 = this root pass of a held fight (a cut-in) delivers its frame on the real pad only (2: the same, HOLD_GUESS_OLD)
void dissidia_spectate_frame_confirmed(uint32_t frame);     // spectate.cpp: the spectator publisher reads confirmed state only                           // rollback.cpp: the calling code runs inside a pass of the root task list
uint32_t dissidia_rb_barrier();                        // rollback.cpp
bool dissidia_rb_steady(uint32_t frame);                  // rollback.cpp: no loading pass / barrier / hard call within the last frames (prediction only while steady)
bool dissidia_rb_full_hash(uint32_t frame, uint32_t* all, uint32_t* nf, bool* exact);   // rollback.cpp: the full-state hash after a frame
void dissidia_mods_fingerprint(uint32_t* all, uint32_t* named);   // hooks_io.cpp
bool dissidia_rb_hash(uint32_t frame, uint32_t* h);    // rollback.cpp: the state hash after a frame
bool dissidia_rb_orb(uint32_t frame, uint64_t* o);   // rollback.cpp (PSPRECOMP_ORBDIG)
int dissidia_rb_vals(uint32_t frame, uint32_t* v, int max);   // rollback.cpp: the values behind it (for the log of a difference)
const char* dissidia_state_name(int i);                // netplay.cpp
void dissidia_netsync_log_build();                     // netplay.cpp
void dissidia_netplay_frame_delivered_rb(uint32_t frame);   // netplay.cpp: sets the lock-step frame the fighters' effect emitters seed their random numbers from (framerate.cpp fxemit_hook)
void dissidia_netplay_ls_reset();                      // netplay.cpp
void dissidia_input_turn_stick(uint8_t* lx, uint8_t* ly);   // input.cpp
bool dissidia_l30_slip_ms(double ms);                  // framerate.cpp: push the clock-paced 30 Hz schedule back (false = not clock-paced now)

std::string psp_adhoc_peer_nick(const uint8_t* mac);   // psp_hle_adhoc.cpp: the player's name, empty when unknown
uint32_t dissidia_rb_state_hash_now();               // rollback.cpp: the state hash of the confirmed-frame checks, of the state in memory now

namespace {

uint32_t g_load_frame = 0;   // the newest frame delivered in a loading pass (the root list with mask 2) of this battle; no prediction until g_load_quiet frames after it
const uint32_t g_load_quiet = std::getenv("PSPRECOMP_ROLLBACK_LOADQUIET") ? static_cast<uint32_t>(std::atoi(std::getenv("PSPRECOMP_ROLLBACK_LOADQUIET"))) : 0;   // 0 = off (30 gave 0 desyncs in 5 runs but the loader interleaves a loading pass every ~15 frames, so prediction never came back: plain lock step)
const bool g_strict_warm = !std::getenv("PSPRECOMP_NETLINK_STRICT_WARM") || std::atoi(std::getenv("PSPRECOMP_NETLINK_STRICT_WARM")) != 0;   // loading passes are strict during the warm-up too (=0: old)
const bool g_outside_strict = !std::getenv("PSPRECOMP_NETLINK_OUTSIDE_STRICT") || std::atoi(std::getenv("PSPRECOMP_NETLINK_OUTSIDE_STRICT")) != 0;   // test: frames of the loading passes (mask 2) are lock step + a barrier (measured: no better than predicting them)

constexpr uint32_t HANDLER = 0x0890D664u;      // role 0's per-frame exchange (a0 = net)
constexpr uint32_t WATCH_HANDLER = 0x0890DF58u; // role 1's (a watcher's, Group Battle) per-frame handler (a0 = net)
constexpr uint32_t CHECK_STEP = 0x0890CD90u;   // the check value of every tenth frame (a0 = net)
constexpr uint32_t SESSION = 0x089D8364u;      // -> the lobby session; net is at +0x10D8
constexpr uint32_t SESSION_GROUP = 0x1664u;    // the battle group's name, 8 characters
constexpr uint32_t PAD_MGR = 0x08C15B90u;      // raw[i] = PAD_MGR + i * 0x60
constexpr uint32_t RAW_PAD = 0x60u, INJECTED = 0x40u;
// net fields
constexpr uint32_t N_QUIT_FRAME = 0x0Cu, N_FLAGS = 0x10u, N_CHECKS = 0x1Cu, N_CHECK_COUNT = 0x3Cu, N_ROLE = 0x40u,
                   N_LOCAL = 0x44u, N_FRAME = 0x48u, N_PEER_CONFIRMED = 0x4Cu + 0x50u, N_SAMPLED = 0x568u, N_SPECTATORS = 0x358u;
constexpr uint32_t F_OPEN = 1u, F_RUNNING = 2u, F_QUIT = 4u;

constexpr uint8_t MSG = 'B', VERSION = 2, K_PADS = 0, K_LEAVE = 1, K_WATCH = 2, K_STREAM = 3, K_RS = 4;   // K_RS: rollback resync (rollback.cpp)
constexpr uint8_t WATCHER = 0xFF;   // the player byte of a watcher's packets
constexpr uint32_t MAX_REPEAT = 120;   // most pads repeated in one PADS packet (unacknowledged ones, rollback)
constexpr int HISTORY = 8;          // own pads repeated in every PADS packet
constexpr uint32_t STREAM_MAX = 36; // frames in one STREAM packet
constexpr uint32_t KEEP = 1800;     // frames the leader keeps for watchers (60 s)
// Wire (side channel type byte 'B', little endian): 'B' version kind player tag(4), then by kind
//   PADS   newest(4) n(1) n * {buttons(4) lx ly}   check frame(4) value(4)   watchers seen(1)
//   LEAVE  (as PADS)
//   WATCH  have(4): the watcher holds every frame below this
//   STREAM first(4) n(1) n * {player 0 pad(6), player 1 pad(6)}   check frame(4) value(4)
// Version 1 builds send version 1 and are ignored here (and ignore these): the link then falls back to the game's exchange.

FuncPtr g_orig = nullptr, g_orig_watch = nullptr, g_check = nullptr;
uint8_t* g_ram = nullptr;
bool g_enabled = true;
// PPSSPP-compatible mode with Extras off (psp_adhoc_retail_mode, set at sceNetAdhocInit, i.e. AFTER this module's install): the pad link is never
// offered: it would stall the game's own exchange for 5 s waiting for an announcement a PPSSPP peer cannot answer (the peer's game then reports
// a network sync failure).
bool link_on() { return g_enabled && !psp_adhoc_retail_mode(); }
bool g_log = false;
uint32_t g_delay = 2;
uint32_t g_corrupt_frame = 0xFFFFFFFFu;   // PSPRECOMP_ROLLBACK_CORRUPT_PAD=<frame>: test, the second fighter's copy plays a different pad there than it sent (a desync to repair)
bool g_rb_pads_changed = false;   // a re-simulation used a remote pad that differs from the one the frame was first played with
bool g_rb_enabled = false;   // PSPRECOMP_ROLLBACK=1
uint32_t g_rb_max = 8;       // PSPRECOMP_ROLLBACK_MAX: frames this copy may run ahead of the other's confirmed pads
uint32_t g_rb_delay = 0;     // PSPRECOMP_ROLLBACK_DELAY: input delay with rollback (frames); default 0: the prediction hides the latency
// Rollback battles play the intro (banters, the VS zoom: battle phase < 3) in lock step, where nothing is predicted: with no input delay every intro frame waited one network
// delay for the other copy's pad (measured 2 Dec, 100 ms one way: ~32 s of waits per fight, median 15 fps). Nobody controls a fighter in the intro, so its pads are sampled this many
// frames ahead (an input delay for the intro only); it drops to PSPRECOMP_ROLLBACK_DELAY (0) at the first frame of the battle proper. The pads are still exchanged and real on both
// copies, so the lock step stays exact; each copy picks its own delay. PSPRECOMP_ROLLBACK_INTRO_DELAY=<0..8> (0 = old behaviour).
uint32_t g_rb_intro_delay = 8;
// Rollback input delay from the measured round trip (10 Dec, mobile-like link 250+-150 ms one way, 20-50 % loss): with delay 0 the other copy's pads
// arrived 8-12 frames late, beyond the g_rb_max - 1 frames this copy may run ahead on guesses, so nearly every frame waited (14 fps), and a wait of
// more than PSPRECOMP_NETLINK_LONGWAIT_MS put the game into its loading loop, whose passes step the simulation a wall-clock number of times (the
// copies split at the next rollback, see rb_frame's caller). Each copy picks its own delay: it only decides how early its own pads reach the other
// copy, whose slack is this delay plus its run-ahead (g_rb_max - 1). Delay = the one-way trip (half the smoothed round trip plus its jitter) in
// frames, plus 2 (a resent packet, the frame phase), minus that run-ahead; never below PSPRECOMP_ROLLBACK_DELAY, at most 8. A link that fits the
// run-ahead keeps PSPRECOMP_ROLLBACK_DELAY (0). PSPRECOMP_ROLLBACK_DELAY_AUTO=0: off.
uint32_t rb_auto_delay();   // (below Link)
uint32_t g_drop = 0;   // PSPRECOMP_NET_LINK_DROP=<percent>: drop that share of outgoing pad packets (tests)

uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
void w32(uint32_t a, uint32_t v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
void w8(uint32_t a, uint8_t v) { gw_b(g_ram, psp_off(a)) = v; }
int64_t now_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Pad { uint32_t buttons = 0; uint8_t lx = 128, ly = 128; };
using Mac = std::array<uint8_t, 6>;
const Mac BCAST{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// ---- inbox (filled on the network thread, read on the game thread) ----
std::mutex g_mu;
std::deque<std::pair<Mac, std::vector<uint8_t>>> g_inbox;

struct Watcher { uint32_t have = 0; int64_t heard = 0, sent = 0; };

// ---- the link of the battle in progress (a fighter's, or a watcher's) ----
struct Link {
    enum State { NONE, ANNOUNCING, LINKED, GAME } state = NONE;
    bool watcher = false;               // this copy watches (role 1): it runs the fight from the leader's stream
    Mac peer{};                         // fighter: the other fighter's copy; watcher: the leader's
    bool peer_known = false;
    bool ko_done = false;               // test aid PSPRECOMP_NETLINK_TEST_KO applied in this battle
    uint32_t ko_frame = 0; int ko_slot = 1;   // (its frame and fighter: a rollback across that frame re-applies it in the re-simulation)
    bool leader_left = false;           // watcher: the leader's LEAVE came (sticky; the frames of its stream that are still here are played first, issue #194)
    uint32_t tag = 0;
    int local = 0;                      // fighter: this copy's player (0 leads: it streams to the watchers)
    uint32_t frame = 0;                 // the frame the game asks for next
    std::map<uint32_t, Pad> mine, theirs;
    std::map<uint32_t, uint32_t> my_checks, their_checks;
    int64_t started_us = 0, heard_us = 0, sent_us = 0;
    uint32_t newest_mine = 0;           // highest frame of mine filled (frames < delay are neutral)
    uint32_t waits = 0, agreed = 0;
    std::deque<int64_t> recent_waits;   // when the game last had to wait (warning)
    uint32_t latched = 0;               // buttons seen pressed between two logic frames (dissidia_comm_note_pad)
    // rollback (PSPRECOMP_ROLLBACK=1; the two fighters; watchers play the confirmed frames the leader streams)
    struct Used { Pad pad; bool real = false; };
    bool rb = false;
    uint32_t net = 0;                   // the net struct (for the resim callbacks)
    std::map<uint32_t, Used> used;      // the remote pad each simulated frame used, and whether it was the real one
    uint32_t peer_ack = 0xFFFFFFFFu;    // rollback: the other copy has every one of my pads below this (from its PADS packets; unknown = max)
    uint32_t rb_floor = 0;              // first frame whose real remote pad is missing
    bool rb_proper = false;             // the battle proper has started (the intro delay is gone; rb_auto_delay from here on)
    // time sync (rollback): how many frames late each copy sees the other's frames (smoothed); half their difference is how far this copy runs ahead
    uint32_t ts_their_frame = 0; bool ts_have_local = false, ts_have_remote = false;
    double ts_local = 0, ts_remote = 0;
    double ts_ep_ms = 0, ts_ep_adv = 0; uint32_t ts_mute_until = 0;   // time sync: this slowdown episode's ms and starting lead; no new episode before this frame
    int late_max_cur = -1000, late_max_prev = -1000;   // the most frames late the other's frames arrived here, this second and the one before (input delay)
    int64_t late_second_us = 0;                        // when the current second started
    int peer_late = -1;                                // the same as measured on the other copy for this copy's frames (-1: not heard yet)
    bool ts_slipping = false; uint32_t ts_last_frame = 0xFFFFFFFFu; double ts_debt_ms = 0, ts_slipped_ms = 0; uint64_t ts_slips = 0;
    uint32_t rb_delay_next = 0;         // the frame of the next look at the auto delay
    int64_t rb_delay_lower_since = 0;   // since when the auto delay has wanted a lower delay (0 = it does not)
    uint32_t rb_from = 0xFFFFFFFFu;     // a late real pad differed from the prediction: re-simulate from this frame
    uint32_t rb_hash_next = 0;
    uint64_t rb_rollbacks = 0, rb_frames = 0, rb_predicted = 0;
    uint64_t rb_wrong_buttons = 0, rb_wrong_stick = 0;   // guesses of the other copy's pad that were wrong: the buttons differed / only the stick did
    uint64_t stick_held = 0, stick_samples = 0;          // own stick samples the hysteresis kept at the previous value / all (rollback)
    uint8_t stick_lx = 128, stick_ly = 128;              // the stick this copy last played (rollback hysteresis)
    uint64_t own_button_changes = 0; uint32_t own_buttons = 0;   // this copy's own button changes sent (the log: which side's input moved)
    uint32_t rb_stream_next = 0;        // rollback leader with watchers: the first frame not yet streamed (frames are streamed once both pads are real)
    bool finish_seen = false;           // the game's finish of a decided fight started on this copy (tagteam.cpp finstart_hook)
    bool peer_left = false;             // a fighter: the other fighter's LEAVE came (sticky: drain()'s callers that only take pads, e.g. rollback.cpp's confirm wait, dropped it)
    bool rb_flushing = false;           // rollback leader at the fight's end: the watchers still lack its last frames (handler_hook)
    int64_t rb_flush_t0 = 0;
    uint32_t rb_flush_last = 0;         // the last frame this copy played
    std::deque<std::pair<int64_t, uint32_t>> rb_recent;   // rollback: when each recent rollback ran and how many frames it re-simulated (the 'unstable' notice)
    uint32_t rb_delay_told = 0;         // the input delay the player was last told of (0: none told; 'back to none' is said once it returns)
    uint32_t rs_frame = 0xFFFFFFFFu;    // a resync from the state after this frame is due (the second fighter asks, the first one answers)
    int rs_attempts = 0;
    bool rs_busy = false;               // the second fighter has a resync running (rollback.cpp)
    int64_t rs_next_us = 0;             // no new resync before this
    struct Full { uint32_t all = 0, nf = 0; bool exact = false; };
    std::map<uint32_t, Full> full_mine, full_theirs;   // the full-state hashes of confirmed frames (every 10th), compared as both arrive
    uint32_t full_agree = 0, full_differ = 0, full_differ_nf = 0, full_inexact = 0;
    std::map<uint32_t, std::vector<uint32_t>> vals_mine, vals_theirs;   // the hashed values of frames whose check differed, to log which one differs
    std::deque<std::vector<uint8_t>> rs_in;   // resync messages from the other fighter (payload after the 8-byte header)
    // watchers
    uint32_t spectators = 0;            // fighter: how many the game says watch
    std::map<Mac, Watcher> watchers;    // fighter: the watchers that announced themselves
    bool rb_warned = false;             // the rollback mismatch warning was logged
    bool their_watch_ok = false;        // fighter: the other fighter saw every watcher too
    std::map<uint32_t, std::array<Pad, 2>> history;   // leader: both pads of every played frame (for the stream)
    std::map<uint32_t, uint32_t> stream_checks;       // leader: the latest check values; watcher: the leader's
    std::map<uint32_t, std::array<Pad, 2>> stream;    // watcher: both pads by frame
    uint32_t have = 0;                  // watcher: every frame below this is in `stream` (or played)
    uint32_t w_agreed = 0, w_differ = 0;   // watcher of a rollback fight: its state hashes against the leader's (log only)
    bool stream_rb = false;             // watcher: the fighters run rollback (the leader's STREAM says so): seed the effects as they do
};
Link g_link;
uint64_t g_wait_n[7] = {}, g_wait_us[7] = {};   // waits in rb_frame by reason: 1 warm-up / not tracking, 2 not steady, 3 barrier ahead, 4 depth bound, 5 strict (loading pass), 6 timeout / other
std::map<std::string, uint32_t> g_battles;   // battles begun per group (fighting or watching), for the tag

void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back(static_cast<uint8_t>(x >> (8 * i))); }
uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
void put_pad(std::vector<uint8_t>& b, const Pad& p) { put32(b, p.buttons); b.push_back(p.lx); b.push_back(p.ly); }
Pad get_pad(const uint8_t* p) { return Pad{get32(p), p[4], p[5]}; }

std::vector<uint8_t> header(uint8_t kind) {
    std::vector<uint8_t> b{MSG, VERSION, kind, g_link.watcher ? WATCHER : static_cast<uint8_t>(g_link.local)};
    put32(b, g_link.tag);
    return b;
}
bool watchers_ok() { return g_link.spectators == 0 || g_link.watchers.size() >= g_link.spectators; }

// A fighter's PADS (or LEAVE): to the other fighter once known, to the whole group while announcing.
// The input delay of this copy's own pads with rollback (10 Dec): 0 unless the other copy would have to wait for them. A pad this copy sends at its
// frame f for frame f + d reaches the other copy when that one is at f + L (L: how many frames late it sees this copy's frames, sustained over 2 s,
// sent back in every packet), and it plays guesses up to g_rb_max - 1 frames past the pads it has: it waits once L - d reaches g_rb_max - 1. So
// d = L - (g_rb_max - 2) (one frame of margin), never below PSPRECOMP_ROLLBACK_DELAY. Measured 10 Dec, Deck vs Pixel on Wi-Fi: the ping rule this
// replaces (half the ping plus its jitter) went to 8 frames at every battle start on a ~400 ms ping spike and took ~60 s to come back down, while
// neither copy ever waited (the guesses cover ~230 ms). PSPRECOMP_ROLLBACK_DELAY_PING=1: the ping rule; PSPRECOMP_ROLLBACK_DELAY_AUTO=0: off.
// The trip of the link is long enough to explain a lateness at the depth bound (half the ping plus its jitter >= 3 frames; see the time sync's pinned)
bool ts_trip_long() {
    const int rtt = psp_adhoc_ping_ms();
    return rtt < 0 || (rtt / 2.0 + std::max(0, psp_adhoc_ping_jitter_ms())) >= 3.0 * (1000.0 / 30.0);
}
uint32_t rb_auto_delay() {
    static const bool off = std::getenv("PSPRECOMP_ROLLBACK_DELAY_AUTO") && std::getenv("PSPRECOMP_ROLLBACK_DELAY_AUTO")[0] == '0';
    static const bool ping_rule = std::getenv("PSPRECOMP_ROLLBACK_DELAY_PING") && std::getenv("PSPRECOMP_ROLLBACK_DELAY_PING")[0] == '1';
    if (off) return g_rb_delay;
    int d;
    if (ping_rule) {
        const int rtt = psp_adhoc_ping_ms();
        if (rtt < 0) return g_rb_delay;
        const double one_way_ms = rtt / 2.0 + std::max(0, psp_adhoc_ping_jitter_ms());
        d = static_cast<int>(std::ceil(one_way_ms / (1000.0 / 30.0))) + 2 - (static_cast<int>(g_rb_max) - 1);
    } else {
        if (g_link.peer_late < 0) return g_rb_delay;
        int late = g_link.peer_late;
        // (12 Dec, RP6 60 fps vs host 30 fps, ping 5 ms) The intro plays with 8 frames of input delay, so the faster copy enters the fight up to 8 frames ahead: this copy's
        // frames arrive ~8 late there from the clock lead alone, and the pick at the battle proper was 2 frames, shed one per 3 s (9 s of DELAY on the RP6 with the
        // time sync fix, 36 s before it). On a short link the time sync slows the copy ahead off that lead within a few seconds, so the part of the lateness that is
        // this copy running behind is not input delay. PSPRECOMP_ROLLBACK_DELAY_LEAD_OLD=1: the whole lateness, as before.
        static const bool lead_old = std::getenv("PSPRECOMP_ROLLBACK_DELAY_LEAD_OLD") != nullptr;
        static const bool ts_off = std::getenv("PSPRECOMP_ROLLBACK_TIMESYNC") && std::getenv("PSPRECOMP_ROLLBACK_TIMESYNC")[0] == '0';
        if (!lead_old && !ts_off && g_link.ts_have_local && g_link.ts_have_remote && !ts_trip_long()) {
            const double behind = (g_link.ts_remote - g_link.ts_local) / 2.0;
            if (behind > 0.5) late -= static_cast<int>(std::floor(behind));
        }
        d = late - (static_cast<int>(g_rb_max) - 2);
    }
    return static_cast<uint32_t>(std::clamp(d, static_cast<int>(g_rb_delay), 8));
}

// Input delay with rollback (10 Dec): how many frames late the other copy's frames arrive here. A late frame is one sample: this copy's frame
// when the packet came in minus the frame the other copy was at when it sent it. The per-second maxima of the last two seconds; the smaller of
// the two is what is sent (a lateness that lasted, so one hitch or one late packet does not add input delay for seconds).
void late_note(int late) {
    const int64_t t = now_us();
    if (g_link.late_second_us == 0) g_link.late_second_us = t;
    while (t - g_link.late_second_us >= 1000000) { g_link.late_max_prev = g_link.late_max_cur; g_link.late_max_cur = -1000; g_link.late_second_us += 1000000; if (t - g_link.late_second_us > 3000000) g_link.late_second_us = t; }
    g_link.late_max_cur = std::max(g_link.late_max_cur, late);
}
int late_here() { return std::min(g_link.late_max_cur, g_link.late_max_prev); }

void send(uint8_t kind) {
    std::vector<uint8_t> b = header(kind);
    const uint32_t newest = g_link.newest_mine;
    uint32_t n = std::min<uint32_t>(HISTORY, newest + 1);
    // Rollback: a blackout longer than HISTORY frames would lose pads for good (the other copy then waits for them while this copy waits for its next ones: a mutual stall).
    // So repeat every pad the other copy has not acknowledged (PSPRECOMP_NETACK_OLD=1: the fixed window).
    static const bool ack_on = !std::getenv("PSPRECOMP_NETACK_OLD");
    if (ack_on && g_link.rb && kind == K_PADS && g_link.peer_ack != 0xFFFFFFFFu && g_link.peer_ack + HISTORY <= newest && !g_link.mine.empty()) {
        const uint32_t oldest = g_link.mine.begin()->first;
        const uint32_t want = std::min<uint32_t>(newest + 1 - std::max(g_link.peer_ack, oldest), MAX_REPEAT);
        n = std::max(n, std::min(want, newest + 1));
    }
    put32(b, newest);
    b.push_back(static_cast<uint8_t>(n));
    for (uint32_t i = 0; i < n; i++) put_pad(b, g_link.mine[newest - i]);
    uint32_t cf = 0xFFFFFFFFu, cv = 0;
    if (!g_link.my_checks.empty()) { cf = g_link.my_checks.rbegin()->first; cv = g_link.my_checks.rbegin()->second; }
    put32(b, cf); put32(b, cv);
    b.push_back((watchers_ok() ? 1 : 0) | (g_link.rb ? 2 : 0));   // bit 1: this copy runs rollback (the other copy must too)
    put32(b, g_link.rb ? g_link.rb_floor : 0xFFFFFFFFu);   // (ack: every pad of the other copy below this is here)
    put32(b, g_link.frame);   // time sync: this copy's frame now, and how many frames late it sees the other's (x 256)
    put32(b, static_cast<uint32_t>(static_cast<int32_t>(std::lround(g_link.ts_local * 256.0))));
    b.push_back(static_cast<uint8_t>(std::clamp(late_here(), 0, 255)));   // input delay: how late the other copy's frames arrive here, sustained over 2 s
    g_link.sent_us = now_us();
    if (g_drop && kind == K_PADS && static_cast<uint32_t>(std::rand() % 100) < g_drop) return;   // test: a lossy network
    psp_adhoc_side_send(g_link.peer_known ? g_link.peer.data() : BCAST.data(), b.data(), b.size());
    if (kind == K_LEAVE && !g_link.watchers.empty()) psp_adhoc_side_send(BCAST.data(), b.data(), b.size());   // the watchers too
}

// The leader: frames a watcher lacks, as many as fit, while it lacks any (else every 100 ms).
void stream_to(const Mac& to, Watcher& w, bool force) {
    const int64_t t = now_us();
    const bool behind = !g_link.history.empty() && w.have <= g_link.history.rbegin()->first;
    if (!force && !behind && t - w.sent < 100000) return;
    std::vector<uint8_t> b = header(K_STREAM);
    uint32_t first = w.have;
    if (!g_link.history.empty() && first < g_link.history.begin()->first) first = g_link.history.begin()->first;   // older than kept
    put32(b, first);
    const size_t at = b.size();
    b.push_back(0);
    uint8_t n = 0;
    for (auto it = g_link.history.lower_bound(first); it != g_link.history.end() && it->first == first + n && n < STREAM_MAX; ++it, ++n) {
        put_pad(b, it->second[0]);
        put_pad(b, it->second[1]);
    }
    b[at] = n;
    uint32_t cf = 0xFFFFFFFFu, cv = 0;
    if (!g_link.stream_checks.empty()) { cf = g_link.stream_checks.rbegin()->first; cv = g_link.stream_checks.rbegin()->second; }
    put32(b, cf); put32(b, cv);
    b.push_back(g_link.rb ? 1 : 0);   // flags: bit 0 = the fighters run rollback (an older watcher ignores the byte)
    w.sent = t;
    psp_adhoc_side_send(to.data(), b.data(), b.size());
}

void send_watch() {
    std::vector<uint8_t> b = header(K_WATCH);
    put32(b, g_link.have);
    g_link.sent_us = now_us();
    psp_adhoc_side_send(g_link.peer_known ? g_link.peer.data() : BCAST.data(), b.data(), b.size());
}

// (the other copy's check hash and values of the frames whose check differed: a resync compares its patched state with them, see rs_apply)
std::map<uint32_t, uint32_t> g_rs_theirs_hash; std::map<uint32_t, std::vector<uint32_t>> g_rs_theirs_vals;
// Which hashed values of a frame differ between the copies (both sent theirs after a check differed): a real run shows the field at once.
void log_vals_diff(uint32_t f) {
    auto a = g_link.vals_mine.find(f);
    auto b = g_link.vals_theirs.find(f);
    if (a == g_link.vals_mine.end() || b == g_link.vals_theirs.end()) return;
    int shown = 0, bad = 0;
    for (size_t i = 0; i < a->second.size() && i < b->second.size(); i++) if (a->second[i] != b->second[i]) bad++;
    std::fprintf(stderr, "[ROLLBACK] frame %u: %d of %zu hashed values differ between the copies%s\n", f, bad, std::min(a->second.size(), b->second.size()), bad ? ":" : " (the hashes were taken at different moments or the memory was repaired since)");
    for (size_t i = 0; i < a->second.size() && i < b->second.size(); i++)
        if (a->second[i] != b->second[i] && shown++ < 24) std::fprintf(stderr, "[ROLLBACK]   %s: %08X here, %08X there\n", dissidia_state_name(static_cast<int>(i)), a->second[i], b->second[i]);
    g_rs_theirs_vals[f] = b->second; while (g_rs_theirs_vals.size() > 8) g_rs_theirs_vals.erase(g_rs_theirs_vals.begin());
    g_link.vals_mine.erase(a); g_link.vals_theirs.erase(b);
    while (g_link.vals_mine.size() > 8) g_link.vals_mine.erase(g_link.vals_mine.begin());
    while (g_link.vals_theirs.size() > 8) g_link.vals_theirs.erase(g_link.vals_theirs.begin());
}
void send_vals(uint32_t f);

void full_compare(uint32_t f) {
    auto a = g_link.full_mine.find(f); auto b = g_link.full_theirs.find(f);
    if (a == g_link.full_mine.end() || b == g_link.full_theirs.end()) return;
    const bool ex = a->second.exact && b->second.exact;
    if (a->second.all == b->second.all) g_link.full_agree++;
    else {
        g_link.full_differ++; if (a->second.nf != b->second.nf) g_link.full_differ_nf++; if (!ex) g_link.full_inexact++;
        static int n = 0;
        if (n++ < (g_log ? 40 : 3)) std::fprintf(stderr, "[ROLLBACK] FULLHASH frame %u differs: all %08X here, %08X there; not foreign %08X here, %08X there (%s; %u of %u full checks differ so far)\n", f, a->second.all, b->second.all, a->second.nf, b->second.nf,
                                   ex ? "both exact" : "approximate: the sliced scan had not looked at every page", g_link.full_differ, g_link.full_agree + g_link.full_differ);
    }
    g_link.full_mine.erase(a); g_link.full_theirs.erase(b);
    while (g_link.full_mine.size() > 64) g_link.full_mine.erase(g_link.full_mine.begin());
    while (g_link.full_theirs.size() > 64) g_link.full_theirs.erase(g_link.full_theirs.begin());
}
void send_full(uint32_t f, const Link::Full& fu) {
    if (!g_link.peer_known) return;
    std::vector<uint8_t> b = header(K_RS);
    b.push_back(7); put32(b, f); put32(b, fu.all); put32(b, fu.nf); b.push_back(fu.exact ? 1 : 0);
    psp_adhoc_side_send(g_link.peer.data(), b.data(), b.size());
}

// Take what the others sent. Returns false when the copy this one depends on said it left.
bool drain() {
    std::deque<std::pair<Mac, std::vector<uint8_t>>> in;
    { std::lock_guard<std::mutex> lk(g_mu); in.swap(g_inbox); }
    bool alive = true;
    for (auto& [mac, b] : in) {
        if (b.size() < 8 || b[1] != VERSION || get32(&b[4]) != g_link.tag) continue;
        const uint8_t kind = b[2], from = b[3];
        if (g_link.watcher) {   // a watcher listens to the leader's STREAM (and its LEAVE)
            if (from != 0 || (kind != K_STREAM && kind != K_LEAVE)) continue;
            if (!g_link.peer_known) { g_link.peer = mac; g_link.peer_known = true; }
            if (mac != g_link.peer) continue;
            g_link.heard_us = now_us();
            if (kind == K_LEAVE) { g_link.leader_left = true; alive = false; continue; }
            if (b.size() < 13) continue;
            const uint32_t first = get32(&b[8]), n = b[12];
            if (b.size() < 13 + 12u * n + 8u) continue;
            for (uint32_t i = 0; i < n; i++)
                if (first + i >= g_link.frame) g_link.stream[first + i] = {get_pad(&b[13 + 12 * i]), get_pad(&b[13 + 12 * i + 6])};
            while (g_link.stream.count(g_link.have) || g_link.have < g_link.frame) g_link.have++;
            const uint8_t* c = &b[13 + 12 * n];
            if (get32(c) != 0xFFFFFFFFu) g_link.stream_checks[get32(c)] = get32(c + 4);
            if (b.size() >= 13 + 12u * n + 9u) g_link.stream_rb = (c[8] & 1) != 0;
            if (g_link.state == Link::ANNOUNCING) {
                g_link.state = Link::LINKED;
                if (g_log) std::fprintf(stderr, "[NETLINK] watching on the leader's stream (tag %06X)\n", g_link.tag);
            }
            continue;
        }
        // a fighter
        if (kind == K_WATCH && from == WATCHER && b.size() >= 12) {
            Watcher& w = g_link.watchers[mac];
            w.have = std::max(w.have, get32(&b[8]));
            w.heard = now_us();
            continue;
        }
        if (kind == K_RS) {
            if (g_link.rb && from == static_cast<uint8_t>(1 - g_link.local) && mac == g_link.peer && b.size() > 8) {
                g_link.heard_us = now_us();   // (any message of the other copy counts as "heard")
                if (b[8] == 6 && b.size() >= 14) {   // VALS f n values: the other copy's hashed values of a frame whose check differed
                    const uint32_t f = get32(&b[9]), n = std::min<uint32_t>(b[13], (b.size() - 14) / 4);
                    std::vector<uint32_t> v(n);
                    for (uint32_t i = 0; i < n; i++) v[i] = get32(&b[14 + 4 * i]);
                    g_link.vals_theirs[f] = std::move(v);
                    log_vals_diff(f);
                    continue;
                }
                if (b[8] == 7 && b.size() >= 22) {   // FULL f all nf exact: the other copy's full-state hash of a confirmed frame
                    Link::Full fu; const uint32_t f = get32(&b[9]); fu.all = get32(&b[13]); fu.nf = get32(&b[17]); fu.exact = b.size() > 21 && b[21] != 0;
                    g_link.full_theirs[f] = fu;
                    full_compare(f);
                    continue;
                }
                if (g_link.rs_in.size() > 1024) g_link.rs_in.pop_front();
                g_link.rs_in.emplace_back(b.begin() + 8, b.end());
            }
            continue;
        }
        if ((kind != K_PADS && kind != K_LEAVE) || from != static_cast<uint8_t>(1 - g_link.local)) continue;
        if (!g_link.peer_known) { g_link.peer = mac; g_link.peer_known = true; }
        if (mac != g_link.peer || b.size() < 13) continue;
        g_link.heard_us = now_us();
        if (kind == K_LEAVE) { alive = false; g_link.peer_left = true; }
        const uint32_t newest = get32(&b[8]);
        const uint32_t n = b[12];
        if (b.size() < 13 + 6u * n + 9u) continue;
        for (uint32_t i = 0; i < n && i <= newest; i++) {
            const uint32_t f = newest - i;
            const Pad p = get_pad(&b[13 + 6 * i]);
            if (i >= HISTORY && f < g_link.rb_floor) break;   // (a repeat of pads already confirmed)
            g_link.theirs[f] = p;
            auto u = g_link.used.find(f);
            if (g_link.rb && u != g_link.used.end() && !u->second.real) {   // a pad this copy had to guess: right or wrong
                u->second.real = true;
                if (u->second.pad.buttons != p.buttons || u->second.pad.lx != p.lx || u->second.pad.ly != p.ly) {
                    g_link.rb_from = std::min(g_link.rb_from, f);
                    if (u->second.pad.buttons != p.buttons) g_link.rb_wrong_buttons++; else g_link.rb_wrong_stick++;
                }
            }
        }
        const uint8_t* c = &b[13 + 6 * n];
        if (get32(c) != 0xFFFFFFFFu) g_link.their_checks[get32(c)] = get32(c + 4);
        g_link.their_watch_ok = (c[8] & 1) != 0;
        if (((c[8] & 2) != 0) != g_link.rb && !g_link.rb_warned) {
            g_link.rb_warned = true;
            std::fprintf(stderr, "[NETLINK] WARNING: rollback netcode is %s here but %s on the other copy; both players must use the same Rollback setting (Settings > Network), else the battle can desync or stall\n", g_link.rb ? "ON" : "OFF", g_link.rb ? "OFF" : "ON");
        }
        if (b.size() >= 13 + 6u * n + 13u) { const uint32_t a = get32(c + 9); if (a == 0xFFFFFFFFu || g_link.peer_ack == 0xFFFFFFFFu || a > g_link.peer_ack) g_link.peer_ack = a; }
        if (b.size() >= 13 + 6u * n + 21u) {   // time sync: a newer frame of the other copy = one sample of how late its frames arrive here
            const uint32_t tf = get32(c + 13);
            if (tf > g_link.ts_their_frame) {
                g_link.ts_their_frame = tf;
                const double late = static_cast<double>(static_cast<int64_t>(g_link.frame) - static_cast<int64_t>(tf));
                g_link.ts_local = g_link.ts_have_local ? g_link.ts_local * 0.95 + late * 0.05 : late; g_link.ts_have_local = true;
                late_note(static_cast<int>(late));
            }
            g_link.ts_remote = static_cast<int32_t>(get32(c + 17)) / 256.0; g_link.ts_have_remote = true;
            if (b.size() >= 13 + 6u * n + 22u) g_link.peer_late = c[21];
        }
        if (g_link.state == Link::ANNOUNCING && g_link.their_watch_ok && watchers_ok()) {
            g_link.state = Link::LINKED;
            // one line a battle, always: the test tools take it as the start of the lock-step battle (mp_test.py IN_BATTLE)
            std::fprintf(stderr, "[NETLINK] linked with the other fighter's copy (tag %06X, delay %u, %zu watching)\n", g_link.tag, g_delay,
                             g_link.watchers.size());
        }
    }
    // (10 Dec: the leader of a Group Battle fight with a watcher sat 30 s on the finish, its frame 508 waiting for pads the other copy, its fight over at 501,
    // never sent: that copy's LEAVE had been taken by a drain() whose caller only wanted pads, so the waits never saw it.)
    return alive && !(g_link.peer_left && !g_link.watcher);
}

// diagnostic (PSPRECOMP_ROLLBACK_PADLOG=1): the pads put into a frame, played (o) or re-simulated (r), for an offline compare of the two copies
void padlog(char kind, uint32_t frame, const Pad& p0, const Pad& p1) {
    static const bool on = std::getenv("PSPRECOMP_ROLLBACK_PADLOG") != nullptr;
    if (on) std::fprintf(stderr, "[PADLOG] %c frame %u p0 %08X %02X%02X p1 %08X %02X%02X\n", kind, frame, p0.buttons, p0.lx, p0.ly, p1.buttons, p1.lx, p1.ly);
}
void inject(int player, const Pad& p) {
    const uint32_t s = PAD_MGR + static_cast<uint32_t>(player) * RAW_PAD + INJECTED;
    w32(s, 0); w32(s + 4, p.buttons); w8(s + 8, p.lx); w8(s + 9, p.ly);
    for (uint32_t i = 10; i < 16; i++) w8(s + i, 0);
}

Pad sample_mine() {
    uint32_t buttons = 0, analog = 0x8080;
    psp_ctrl_sample_now(&buttons, &analog);
    Pad p;
    p.buttons = buttons | g_link.latched;
    g_link.latched = 0;
    if (p.buttons != g_link.own_buttons) { g_link.own_buttons = p.buttons; g_link.own_button_changes++; }
    p.lx = static_cast<uint8_t>(analog & 0xFF);
    p.ly = static_cast<uint8_t>((analog >> 8) & 0xFF);
    // The free camera's turn (camera.cpp) is this copy's view only: the stick is turned by it here, once, so every copy
    // injects the same bytes (input.cpp leaves injected sticks alone while the link runs).
    dissidia_input_turn_stick(&p.lx, &p.ly);
    if (g_link.rb) {
        // test aid (PSPRECOMP_TEST_STICK_NOISE=<n>): a held stick wobbles by up to n either way each frame, like a thumb on the touch stick
        static const int noise = std::getenv("PSPRECOMP_TEST_STICK_NOISE") ? std::atoi(std::getenv("PSPRECOMP_TEST_STICK_NOISE")) : 0;
        if (noise > 0 && (p.lx != 128 || p.ly != 128)) {
            static uint32_t rng = 0x9E3779B9u;
            auto wob = [&](uint8_t v) { rng = rng * 1664525u + 1013904223u; return static_cast<uint8_t>(std::clamp(int(v) + int((rng >> 16) % uint32_t(2 * noise + 1)) - noise, 0, 255)); };
            p.lx = wob(p.lx); p.ly = wob(p.ly);
        }
        // Stick hysteresis (rollback): the other copy guesses this pad as the last one it got, so every change of the stick bytes is a wrong guess
        // there and a rollback (a correction on its screen). A touch stick (Android) moves a step or two nearly every frame under a resting thumb:
        // measured 10 Dec, Pixel on the touch controls vs Deck: 513 rollbacks on the Deck in 4769 frames, 144 the other way. The stick keeps the
        // value it last played until it moves more than PSPRECOMP_ROLLBACK_STICK_HYST steps (of 255) on an axis (default 6, about 3 degrees at full
        // tilt); letting go (centred) goes through at once. 0 = off.
        static const int hyst = std::getenv("PSPRECOMP_ROLLBACK_STICK_HYST") ? std::max(0, std::atoi(std::getenv("PSPRECOMP_ROLLBACK_STICK_HYST"))) : 6;
        g_link.stick_samples++;
        const bool centred = p.lx == 128 && p.ly == 128;
        if (hyst > 0 && !centred && !(g_link.stick_lx == 128 && g_link.stick_ly == 128)
            && std::abs(int(p.lx) - int(g_link.stick_lx)) <= hyst && std::abs(int(p.ly) - int(g_link.stick_ly)) <= hyst) {
            if (p.lx != g_link.stick_lx || p.ly != g_link.stick_ly) g_link.stick_held++;
            p.lx = g_link.stick_lx; p.ly = g_link.stick_ly;
        }
        g_link.stick_lx = p.lx; g_link.stick_ly = p.ly;
    }
    return p;
}

uint32_t call_check(uint8_t* rdram, recomp_context* ctx, uint32_t net) {
    const recomp_context saved = *ctx;
    ctx->r[4] = static_cast<int32_t>(net);
    g_check(rdram, ctx);
    *ctx = saved;
    const uint32_t count = r32(net + N_CHECK_COUNT);
    if (count == 0 || count > 4) return 0xFFFFFFFFu;
    const uint32_t newest = net + N_CHECKS + (count - 1) * 8;
    return r32(newest) == g_link.frame ? r32(newest + 4) : 0xFFFFFFFFu;
}

void quit(recomp_context* ctx, uint32_t net, const char* why) {
    std::fprintf(stderr, "[NETLINK] battle ends at frame %u: %s\n", g_link.frame, why);
    psp_net_notice("link_end", 0, "Online: %s. The battle ends.", why);
    w32(net + N_FLAGS, r32(net + N_FLAGS) | F_QUIT);
    w32(net + N_QUIT_FRAME, g_link.frame);
    if (!g_link.watcher) send(K_LEAVE);
    g_link.state = Link::NONE;
    ctx->r[2] = 3;
}

uint32_t tag_for_battle() {
    const uint32_t session = r32(SESSION);
    std::string group;
    for (uint32_t i = 0; session && i < 8; i++) {
        const char c = static_cast<char>(g_ram[psp_off((session + SESSION_GROUP + i))]);
        if (!c) break;
        group += c;
    }
    const uint32_t ordinal = g_battles[group]++;
    uint32_t h = 2166136261u;
    for (char c : group) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
    return (h + ordinal * 0x9E3779B1u) & 0xFFFFFFu;
}

// A new battle at frame 0, fighting or watching: announce, and run on the link once the others answer.
void begin(uint32_t net, bool watcher) {
    if (g_link.stream_rb) dissidia_netplay_ls_reset();   // (a watcher of a rollback fight seeded the effects from the frame number)
    g_link = Link{};
    g_link.state = Link::GAME;
    g_load_frame = 0;
    // Rollback with watchers too (10 Dec: a Group Battle with a third player watching ran in lock step, with the Network Delay's input lag): the fighters
    // predict and roll back between themselves, the leader streams each frame to the watchers once both of its pads are real (rb_frame), so a watcher plays
    // the confirmed fight a round trip behind. PSPRECOMP_ROLLBACK_WATCHERS=0: lock step whenever someone watches, as before.
    static const bool rb_watched = !(std::getenv("PSPRECOMP_ROLLBACK_WATCHERS") && std::getenv("PSPRECOMP_ROLLBACK_WATCHERS")[0] == '0');
    const bool rb = g_rb_enabled && !watcher && (rb_watched || r32(net + N_SPECTATORS) == 0);
    // Rollback: no input delay at all (the Network Delay setting and the ping-based Auto choice are for the lock-step link only).
    g_delay = rb ? std::max(g_rb_delay, g_rb_intro_delay) : static_cast<uint32_t>(psp_netplay_pick_delay());   // the Settings row may have changed since the last battle; Auto: from the ping now
    uint8_t peers[16][6]; size_t n = 0; uint8_t own[6];
    psp_adhoc_group_peers(peers, 16, &n, own);
    if (n == 0) return;
    g_link.watcher = watcher;
    g_link.tag = tag_for_battle();
    g_link.local = watcher ? 0 : static_cast<int>(r32(net + N_LOCAL)) & 1;
    g_link.spectators = watcher ? 0 : r32(net + N_SPECTATORS);
    g_link.rb = rb;
    g_link.state = Link::ANNOUNCING;
    g_link.started_us = g_link.heard_us = now_us();
    if (!watcher) {
        for (uint32_t f = 0; f < g_delay; f++) g_link.mine[f] = Pad{};   // the first frames: no input, on both copies
        g_link.newest_mine = g_delay - 1;
    }
    { std::lock_guard<std::mutex> lk(g_mu); g_inbox.clear(); }
    if (g_link.rb) {
        dissidia_netsync_log_build();
        const char* fps = std::getenv("PSPRECOMP_FPS");
        std::fprintf(stderr, "[NETSYNC] settings that could matter: PSPRECOMP_FPS=%s PSPRECOMP_LOGIC30=%s PSPRECOMP_NETSYNC_WIDE=%s\n", fps ? fps : "(unset)", std::getenv("PSPRECOMP_LOGIC30") ? std::getenv("PSPRECOMP_LOGIC30") : "(unset)", std::getenv("PSPRECOMP_NETSYNC_WIDE") ? "1" : "(unset)");
        uint32_t mfa = 0, mfn = 0; dissidia_mods_fingerprint(&mfa, &mfn);
        std::fprintf(stderr, "[NETSYNC] handshake fields (compare both logs): netcode version %u, rollback max %u frames, input delay %u, steady %s, mods fingerprint %08X (not by_crc: %08X), see the [NETSYNC] this build line for the architecture, FMA and sim-maths hash\n",
                     static_cast<unsigned>(VERSION), g_rb_max, g_delay, std::getenv("PSPRECOMP_ROLLBACK_STEADY") ? std::getenv("PSPRECOMP_ROLLBACK_STEADY") : "(default)", mfa, mfn);
    }
    if (g_log)
        std::fprintf(stderr, "[NETLINK] battle starts: %s, announcing (tag %06X, %u watching), effective input delay %u frame(s)%s\n", watcher ? "watching" : (g_link.local ? "player 1" : "player 0"),
                     g_link.tag, g_link.spectators, g_delay, g_link.rb ? " (rollback)" : "");
}

// What the player is told about a rollback fight's connection (the log has the numbers). The input delay rises only when this copy's input arrives later
// there than the other copy can guess ahead (rb_auto_delay): say so once it does (at most every 20 s), and once it is back to none.
void rb_tell_delay() {
    const std::string who = g_link.peer_known ? psp_adhoc_peer_nick(g_link.peer.data()) : std::string();
    const char* name = who.empty() ? "the other player" : who.c_str();
    if (g_delay > g_rb_delay) {   // (only a rise past what was said: a delay going 3 -> 2 -> 3 is not news)
        if (g_delay <= g_link.rb_delay_told) return;
        g_link.rb_delay_told = g_delay;
        psp_net_notice("rb_delay", 10, "Slow connection to %s (ping %d ms): input delay %u frame%s to keep the fight smooth", name, psp_adhoc_ping_ms(), g_delay, g_delay == 1 ? "" : "s");
    } else if (g_link.rb_delay_told) {
        g_link.rb_delay_told = 0;
        psp_net_notice("rb_delay_ok", 20, "Connection to %s is steady again: no input delay", name);
    }
}
// Big corrections: rollbacks are the normal case (a phone on Wi-Fi: several a second, 2-3 frames each, hardly seen), but one of 6+ frames (200 ms) moves the
// other fighter visibly. 4 of those within 3 s: tell the player (at most every 30 s).
void rb_tell_unstable(int64_t t) {
    while (!g_link.rb_recent.empty() && t - g_link.rb_recent.front().first > 3000000) g_link.rb_recent.pop_front();
    uint32_t deep = 0, frames = 0; for (const auto& r : g_link.rb_recent) { frames += r.second; if (r.second >= 6) deep++; }
    if (deep < 4 || psp_net_notice_showing()) return;   // (not over another network notice: the next look, a second later)
    const std::string who = g_link.peer_known ? psp_adhoc_peer_nick(g_link.peer.data()) : std::string();
    std::fprintf(stderr, "[NETLINK] %u rollbacks of 6+ frames in 3 s (%zu in all, %u frames re-simulated; ping %d ms, jitter %d ms)\n", deep, g_link.rb_recent.size(), frames, psp_adhoc_ping_ms(), psp_adhoc_ping_jitter_ms());
    psp_net_notice("rb_unstable", 30, "Unstable connection to %s (ping %d ms, jitter %d ms): the fight is corrected often", who.empty() ? "the other player" : who.c_str(), psp_adhoc_ping_ms(), psp_adhoc_ping_jitter_ms());
    g_link.rb_recent.clear();
}

void note_wait() {
    g_link.waits++;
    ge_draw_net_icon(0, 1500, true);   // the lag spike icon (top-right), flashing red: the game held a frame for the other player's input
    // Waiting often: tell the player why the fight stutters (more than 5 waited frames within 2 s).
    const int64_t now = now_us();
    g_link.recent_waits.push_back(now);
    while (!g_link.recent_waits.empty() && now - g_link.recent_waits.front() > 2000000) g_link.recent_waits.pop_front();
    if (g_link.recent_waits.size() > 5) {
        const std::string who = g_link.peer_known ? psp_adhoc_peer_nick(g_link.peer.data()) : std::string();
        const char* name = who.empty() ? (g_link.watcher ? "the fighters" : "the other player") : who.c_str();
        if (g_link.watcher) psp_net_notice("link_wait", 15, "Watching: the fight is late from %s (ping %d ms)", name, psp_adhoc_ping_ms());
        else if (g_link.rb) psp_net_notice("link_wait", 15, "Connection to %s stalls: the game waits for their input (ping %d ms)", name, psp_adhoc_ping_ms());
        else psp_net_notice("link_wait", 15, "Waiting for %s's input: slow or lossy connection (ping %d ms)", name, psp_adhoc_ping_ms());
    }
}

// Both copies' check values for the same frame must agree; returns false (and ends the battle) on a difference.
bool compare_checks(recomp_context* ctx, uint32_t net, std::map<uint32_t, uint32_t>& mine, std::map<uint32_t, uint32_t>& theirs) {
    for (auto it = mine.begin(); it != mine.end();) {
        auto t = theirs.find(it->first);
        if (t == theirs.end()) { ++it; continue; }
        if (t->second != it->second && g_link.rb && g_link.state == Link::LINKED) {   // rollback battle: the second fighter asks the first one for the differing memory
            // (the repair starts from a frame at or after the newest loading step, and one the other copy still holds undo records for)
            const uint32_t from_frame = std::max(it->first, dissidia_rb_barrier());
            // (10 Dec: this also required from_frame + 2 < the frame now; with no lag a check's answer comes in exactly 2 frames after it, so no resync was ever asked
            // for and the copies stayed split all fight. The request now waits in dissidia_comm_rs_take until both copies hold the records after its frame.)
            const bool ask = g_link.local == 1 && g_link.rs_frame == 0xFFFFFFFFu && !g_link.rs_busy && now_us() >= g_link.rs_next_us;
            if (ask) std::fprintf(stderr, "[ROLLBACK] check at frame %u differs (%08X here, %08X there): asking for a resync\n", it->first, it->second, t->second);
            else std::fprintf(stderr, "[ROLLBACK] check at frame %u differs (%08X here, %08X there)%s (no request now: second fighter %d, pending %d, busy %d, wait %lld ms, from %u, frame %u)\n", it->first, it->second, t->second, "",
                              (int)(g_link.local == 1), (int)(g_link.rs_frame != 0xFFFFFFFFu), (int)g_link.rs_busy, (long long)((int64_t)(g_link.rs_next_us - now_us()) / 1000), from_frame, g_link.frame);
            {   // PSPRECOMP_ROLLBACK_DESYNCSHOT=<prefix> (12 Dec, user request): record 3 presented frames at the start of each of the first 6 splits (<prefix>_f<frame>/f*.tga; a split
                // = a differing check 60+ frames after the last one), to see what was on screen when the copies came apart. rollback_suite.py sets it for every run.
                static const char* shot = std::getenv("PSPRECOMP_ROLLBACK_DESYNCSHOT"); static int nshots = 0; static uint32_t last = 0;
                if (shot && nshots < 6 && (nshots == 0 || it->first >= last + 60)) {
                    nshots++; const std::string d = std::string(shot) + "_f" + std::to_string(it->first);
                    { std::error_code ec; std::filesystem::create_directories(d, ec); } ge_draw_record_frames(3, d.c_str());
                    std::fprintf(stderr, "[ROLLBACK] split at frame %u: 3 frames recorded to %s\n", it->first, d.c_str());
                }
                if (shot) last = it->first;
            }
            g_rs_theirs_hash[it->first] = t->second; while (g_rs_theirs_hash.size() > 16) g_rs_theirs_hash.erase(g_rs_theirs_hash.begin());
            if (g_link.rs_attempts++ < 12) send_vals(it->first);   // (never ends the battle: a resync that fails is tried again later, quietly)
            if (ask) g_link.rs_frame = from_frame;
            theirs.erase(t);
            it = mine.erase(it);
            continue;
        }
        if (t->second != it->second) {
            char why[112];
            std::snprintf(why, sizeof why, "the battles differ (check at frame %u: %08X here, %08X there)", it->first, it->second, t->second);
            quit(ctx, net, why);
            return false;
        }
        theirs.erase(t);
        g_link.agreed++;
        if (g_link.rb) g_link.rs_attempts = 0;   // (the resyncs worked: only checks that keep differing right after each other end the battle)
        if (g_log && g_link.rb) std::fprintf(stderr, "[NETLINK] check at frame %u agrees (%08X)\n", it->first, it->second);
        it = mine.erase(it);
    }
    return true;
}


void send_vals(uint32_t f) {
    uint32_t v[160];
    const int n = dissidia_rb_vals(f, v, 100);
    if (n <= 0 || !g_link.peer_known) return;
    g_link.vals_mine[f].assign(v, v + n);
    std::vector<uint8_t> b = header(K_RS);
    b.push_back(6); put32(b, f); b.push_back(static_cast<uint8_t>(n));
    for (int i = 0; i < n; i++) put32(b, v[i]);
    psp_adhoc_side_send(g_link.peer.data(), b.data(), b.size());
    log_vals_diff(f);
}

// ---- rollback (PSPRECOMP_ROLLBACK=1): predict the other fighter's pad, re-simulate when the real one differs (rollback.cpp) ----
Pad rb_own_pad(uint32_t frame) {
    Pad p = g_link.mine[frame];
    // (11 Dec, fault_corrupt_pad_lag / _pad_300: one frame of another pad was sometimes ignored by the fighter (hit-stun, a move running), the copies never split and
    // the suite counted a missed fault) PSPRECOMP_ROLLBACK_CORRUPT_PAD_N=<frames> (default 1) holds the other pad that long; each frame is logged.
    static const uint32_t cpn = std::getenv("PSPRECOMP_ROLLBACK_CORRUPT_PAD_N") ? static_cast<uint32_t>(std::max(1, std::atoi(std::getenv("PSPRECOMP_ROLLBACK_CORRUPT_PAD_N")))) : 1u;
    if (frame >= g_corrupt_frame && frame < g_corrupt_frame + cpn && g_link.local == 1) {
        p.buttons |= 0x4000u | 0x8000u; p.lx = 255; p.ly = 0;
        static uint32_t last = 0xFFFFFFFFu; if (frame != last) { last = frame; std::fprintf(stderr, "[ROLLBACK] test: CORRUPT_PAD: this copy plays another pad than it sent at frame %u\n", frame); }
    }
    return p;
}
void rb_floor_update() { while (g_link.theirs.count(g_link.rb_floor)) g_link.rb_floor++; }
Pad rb_predict(uint32_t frame) {   // the newest real pad before this frame, repeated
    auto it = g_link.theirs.lower_bound(frame);
    return it == g_link.theirs.begin() ? Pad{} : std::prev(it)->second;
}
// A frame of a rollback battle: never wait for the other copy's pad unless it is more than g_rb_max frames behind.
void rb_frame(recomp_context* ctx, uint32_t net, uint32_t frame, bool strict = false, int64_t max_wait_us = 25000) {
    g_link.net = net;
    // Test aid (13 Dec), PSPRECOMP_NETLINK_TEST_FIGHTER_LAG=<player>:<ms>: that fighter's copy takes <ms> more per frame (a slower device), so the other copy runs ahead
    // on guesses and reaches the match-ending KO first (desksoak2; tagteam_test mp_rb_peer_left_ko).
    static const int lag_pl = [] { const char* e = std::getenv("PSPRECOMP_NETLINK_TEST_FIGHTER_LAG"); return e ? std::atoi(e) : -1; }();
    static const int lag_fms = [] { const char* e = std::getenv("PSPRECOMP_NETLINK_TEST_FIGHTER_LAG"); const char* c = e ? std::strchr(e, ':') : nullptr; return c ? std::atoi(c + 1) : 0; }();
    if (lag_pl >= 0 && lag_fms > 0 && static_cast<int>(g_link.local) == lag_pl) std::this_thread::sleep_for(std::chrono::milliseconds(lag_fms));
    bool predict_ok = false;   // (re-evaluated as the floor moves)
    const int64_t t0 = now_us();
    bool alive = true;
    for (;;) {
        alive = drain();
        rb_floor_update();
        predict_ok = !strict && dissidia_rb_predict_ok(g_link.rb_floor) && dissidia_rb_steady(frame) && (g_load_quiet == 0 || g_load_frame == 0 || frame >= g_load_frame + g_load_quiet);   // (frames played in loading passes cannot be replayed exactly, nor the ones the loader interleaves with: lock step until the loading is over)
        // A frame is delivered when every pad up to it is real (confirmed), or as a guess within the depth bound. A frame whose own real pad is in while an earlier one is still missing
        // (a lost or reordered packet) is a guess too: it sits on the guessed earlier frame, so it counts against the bound (unbounded before: rollbacks of 9+ frames in lagged runs).
        if (!alive || (g_link.theirs.count(frame) && g_link.rb_floor > frame)) break;
        if (predict_ok && frame - g_link.rb_floor + 1 < g_rb_max) break;   // (the depth bound: at most g_rb_max - 1 frames ahead of the confirmed ones, so a rollback never re-simulates more than g_rb_max)
        if (now_us() - t0 > max_wait_us) break;
        if (now_us() - g_link.sent_us > 8000) send(K_PADS);
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    if (strict && now_us() - t0 > 400000) std::fprintf(stderr, "[NETLINK] strict wait at frame %u timed out after %lld ms: floor %u, rb_from %u, theirs has frame %d, newest theirs %u\n", frame, (long long)((now_us() - t0) / 1000), g_link.rb_floor,
                                                    g_link.rb_from, (int)g_link.theirs.count(frame), g_link.theirs.empty() ? 0 : g_link.theirs.rbegin()->first);
    {   // where the time of a frame goes (log every 900 frames): waits of more than 1 ms, by why this frame could not run ahead on a guess
        const int64_t w = now_us() - t0;
        if (w > 1000) {
            int why = strict ? 5 : !dissidia_rb_ready() ? 1 : !dissidia_rb_steady(frame) ? 2 : !dissidia_rb_predict_ok(g_link.rb_floor) ? 3 : frame - g_link.rb_floor + 1 >= g_rb_max ? 4 : 6;
            g_wait_n[why]++; g_wait_us[why] += w;
        }
    }
    // The other copy's fight ended while this copy still plays its finish (10 Dec, 3-copy Group Battle: the copies' fights end a few frames apart, the KO
    // sequence is not frame-exact between them). Quitting set the game's quit flag on a decided fight: a fighter showed "the other player left" at its own
    // finish (or, with its LEAVE taken by a drain that only wanted pads, sat 30 s on the finish). The finish plays out here with the other's last pad.
    // PSPRECOMP_ROLLBACK_FINISH_QUIT=1: quit as before.
    static const bool fin_quit = std::getenv("PSPRECOMP_ROLLBACK_FINISH_QUIT") && std::getenv("PSPRECOMP_ROLLBACK_FINISH_QUIT")[0] == '1';
    if (!alive && g_link.peer_left && !fin_quit) {
        const uint32_t ph = dissidia_rb_battle_phase();
        if (g_link.finish_seen || (ph > 3 && ph != 0xFFFFu)) {
            static uint32_t told_tag = 0;
            if (told_tag != g_link.tag) { told_tag = g_link.tag; std::fprintf(stderr, "[NETLINK] frame %u: the other copy's fight is over; this copy plays its finish (phase %u%s) alone\n", frame, ph, g_link.finish_seen ? ", finish started" : ""); }
            inject(g_link.local, rb_own_pad(frame));
            inject(1 - g_link.local, rb_predict(frame));
            dissidia_netplay_frame_delivered_rb(frame + 1);
            w32(net + N_FRAME, frame + 1);
            ctx->r[2] = 0;
            return;
        }
        // (13 Dec, desksoak2 on the desktop: the other copy reached the KO first, played its finish and left; this slower copy was at frame 6405, the frame
        // the finish starts at, and quit with "the other player left the battle": no rematch.) The other copy leaves at its finish, so its real pads cover
        // every frame up to the KO: play on them (confirmed frames, the same fight) until this copy's own finish starts (the branch above), and quit only
        // when they run out first. PSPRECOMP_ROLLBACK_PEERLEFT_PLAY_OLD=1: quit at once as before.
        static const bool pl_old = std::getenv("PSPRECOMP_ROLLBACK_PEERLEFT_PLAY_OLD") != nullptr;
        if (!pl_old && g_link.theirs.count(frame) && g_link.rb_floor > frame) {
            static uint32_t told = 0;
            if (told != g_link.tag) { told = g_link.tag; std::fprintf(stderr, "[NETLINK] frame %u: the other copy left (its pads are in up to frame %u); this copy plays them up to its own finish\n", frame, g_link.rb_floor - 1); }
            alive = true;
        }
    }
    if (!alive) return quit(ctx, net, "the other player left the battle");
    if (!compare_checks(ctx, net, g_link.my_checks, g_link.their_checks)) return;
    // A loading-pass frame (strict) must not be delivered while a late pad has just shown that an earlier guess was wrong: the re-simulation of the recorded passes has to run first (it is taken at the
    // start of the next pass) or the delivered frame would sit between frames that are then replayed. A pass that delivers nothing changes no state.
    if (strict && g_link.rb_from != 0xFFFFFFFFu) { ctx->r[2] = 1; return; }
    const bool confirmed = g_link.theirs.count(frame) != 0 && g_link.rb_floor > frame;
    const bool real = g_link.theirs.count(frame) != 0 && (!strict || confirmed);
    if (!confirmed && !(predict_ok && frame - g_link.rb_floor + 1 < g_rb_max)) {
        note_wait();
        if (g_log && (g_link.waits % 30) == 1) std::fprintf(stderr, "[NETLINK] rollback: waiting at frame %u (floor %u, newest theirs %u)\n", frame, g_link.rb_floor, g_link.theirs.empty() ? 0 : g_link.theirs.rbegin()->first);
        // pause on disconnect (net_pause.cpp): hold the frame with the countdown, give up after its time-out (PSPRECOMP_NETPAUSE_OFF=1: the old 10 s quit)
        if (!dissidia_net_pause_on_loss(frame, now_us() - g_link.heard_us)) return quit(ctx, net, "the other player did not come back in time");
        ctx->r[2] = 1;
        return;
    }
    Pad remote = real ? g_link.theirs[frame] : rb_predict(frame);
    bool used_real = real;
    {   // test (PSPRECOMP_ROLLBACK_MISPREDICT=<n>): every n-th frame is played with the guess (the newest real pad before it) although the real pad is here, then rolled back
        // and re-simulated with the real one at the next pass: many rollbacks with changed pads at no lag, the same frames in every run (a re-simulation that is not exact splits the copies)
        static const uint32_t mp = std::getenv("PSPRECOMP_ROLLBACK_MISPREDICT") ? static_cast<uint32_t>(std::atoi(std::getenv("PSPRECOMP_ROLLBACK_MISPREDICT"))) : 0u;
        if (mp && real && !strict && predict_ok && frame % mp == 0 && frame - g_link.rb_floor + 1 < g_rb_max) {
            const Pad guess = rb_predict(frame);
            if (guess.buttons != remote.buttons || guess.lx != remote.lx || guess.ly != remote.ly) { remote = guess; used_real = false; g_link.rb_from = std::min(g_link.rb_from, frame); g_link.rb_predicted++; }
        }
    }
    {   // test (PSPRECOMP_ROLLBACK_MISPREDICT_HOLD=<n>): with HOLD_GUESS_OLD, every n-th frame delivered in a pass of a held fight is played on a wrong guess (stick to the other side), as a
        // guess there could be: nothing re-simulates it (the pass is a barrier), so the copies split (tagteam_test.py mp_rb_hold_guess). With the fix such a pass never guesses (strict).
        static const uint32_t mph = std::getenv("PSPRECOMP_ROLLBACK_MISPREDICT_HOLD") ? static_cast<uint32_t>(std::atoi(std::getenv("PSPRECOMP_ROLLBACK_MISPREDICT_HOLD"))) : 0u;
        if (mph && real && !strict && dissidia_rb_hold_pass() == 2 && frame % mph == 0) {
            remote.lx = remote.lx < 128 ? 255 : 0; remote.ly = remote.ly < 128 ? 255 : 0; used_real = false; g_link.rb_from = std::min(g_link.rb_from, frame); g_link.rb_predicted++;
            static uint32_t nm = 0; if (nm++ < 10) std::fprintf(stderr, "[NETLINK] test: frame %u (a pass of a held fight) played on a wrong guess (MISPREDICT_HOLD)\n", frame);
        }
    }
    if (!real) g_link.rb_predicted++;
    g_link.used[frame] = {remote, used_real};
    // the spectator publisher (spectate.cpp): the state in memory now (after frame - 1) is confirmed when every earlier pad is real and no re-simulation is pending
    if (frame > 0 && g_link.rb_from == 0xFFFFFFFFu && g_link.rb_floor >= frame) dissidia_spectate_frame_confirmed(frame - 1);
    inject(g_link.local, rb_own_pad(frame));
    inject(1 - g_link.local, remote);
    if (g_link.local == 0) padlog('o', frame, rb_own_pad(frame), remote); else padlog('o', frame, remote, rb_own_pad(frame));
    if (g_link.rb_from == 0xFFFFFFFFu) {   // hashes of the frames every input of which is known (a pending re-simulation rewrites them first)
        while (g_link.rb_hash_next < frame && g_link.rb_hash_next < g_link.rb_floor) {
            const uint32_t f = g_link.rb_hash_next++;
            uint32_t h;
            static const bool orbdig = std::getenv("PSPRECOMP_ORBDIG") != nullptr;
            if (orbdig) { uint64_t o; if (dissidia_rb_orb(f, &o)) std::fprintf(stderr, "[ORBSTOOD] f%u all %08X pos %08X\n", f, static_cast<uint32_t>(o >> 32), static_cast<uint32_t>(o)); }   // (the spheres after frame f, final)
            static const uint32_t ck_every = std::getenv("PSPRECOMP_NETLINK_CHECK_EVERY") ? std::max(1, std::atoi(std::getenv("PSPRECOMP_NETLINK_CHECK_EVERY"))) : 10;   // (diagnostic, both players: a check every N frames)
            if (f > 0 && f % ck_every == 0 && !g_link.my_checks.count(f) && !dissidia_rb_hash(f, &h) && g_log) std::fprintf(stderr, "[NETLINK] no state hash for frame %u (check skipped; frame %u now, floor %u)\n", f, frame, g_link.rb_floor);
            if (f > 0 && f % ck_every == 0 && !g_link.my_checks.count(f) && dissidia_rb_hash(f, &h)) {
                g_link.my_checks[f] = h;
                if (g_link.local == 0) {   // the watchers compare the state after this frame with it (watch_hook)
                    g_link.stream_checks[f] = h;
                    while (g_link.stream_checks.size() > 8) g_link.stream_checks.erase(g_link.stream_checks.begin());
                }
                Link::Full fu;
                if (dissidia_rb_full_hash(f, &fu.all, &fu.nf, &fu.exact)) { g_link.full_mine[f] = fu; send_full(f, fu); full_compare(f); }
            }
        }
    }
    if (g_link.local == 0 && !g_link.watchers.empty()) {   // the leader: frames whose two pads are real (the other's below the floor) go to the watchers, each once
        while (g_link.rb_stream_next < g_link.rb_floor && g_link.rb_stream_next <= frame) {
            const uint32_t f = g_link.rb_stream_next;
            auto m = g_link.mine.find(f); auto th = g_link.theirs.find(f);
            if (m == g_link.mine.end() || th == g_link.theirs.end()) break;
            g_link.history[f] = std::array<Pad, 2>{m->second, th->second};
            g_link.rb_stream_next++;
        }
        while (!g_link.history.empty() && g_link.history.begin()->first + KEEP < frame) g_link.history.erase(g_link.history.begin());
        for (auto& [mac, w] : g_link.watchers) stream_to(mac, w, false);
    }
    const uint32_t keep = frame > 400 ? frame - 400 : 0;   // (the pads of every frame rollback.cpp still holds undo records for: MAX_REC, or up to 360 while a resync runs)
    g_link.mine.erase(g_link.mine.begin(), g_link.mine.lower_bound(keep));
    g_link.theirs.erase(g_link.theirs.begin(), g_link.theirs.lower_bound(keep));
    g_link.used.erase(g_link.used.begin(), g_link.used.lower_bound(keep));
    dissidia_net_pause_frame(frame);   // a delivered frame: an open pause ends (net_pause.cpp)
    dissidia_netplay_frame_delivered_rb(frame + 1);   // (the effect emitters' random numbers come from this frame number, not from the per-machine effect LCG: a split at the first attack otherwise)
    w32(net + N_FRAME, frame + 1);
    w32(net + N_SAMPLED, frame + 1);
    w32(net + N_PEER_CONFIRMED, frame);
    if (frame % 900 == 0 && frame)
        std::fprintf(stderr, "[NETLINK] frame %u: %u checks agreed, floor %u, %llu predicted, %llu rollbacks (wrong guesses: %llu buttons, %llu stick only; own stick held by the hysteresis %llu of %llu); time sync: theirs arrive %.2f frames late here, mine %.2f there, %.0f ms slipped in %llu frames; input delay %u (mine arrive up to %d frames late there, theirs %d here); own button changes %llu, %zu watching\n", frame, g_link.agreed, g_link.rb_floor,
                     (unsigned long long)g_link.rb_predicted, (unsigned long long)g_link.rb_rollbacks, (unsigned long long)g_link.rb_wrong_buttons, (unsigned long long)g_link.rb_wrong_stick,
                     (unsigned long long)g_link.stick_held, (unsigned long long)g_link.stick_samples, g_link.ts_local, g_link.ts_remote, g_link.ts_slipped_ms, (unsigned long long)g_link.ts_slips, g_delay, g_link.peer_late, late_here(), (unsigned long long)g_link.own_button_changes, g_link.watchers.size());
    if (frame % 900 == 0 && frame) {
        std::fprintf(stderr, "[NETLINK] waits so far (n / total ms), by reason: warm-up %llu/%llu, not steady %llu/%llu, barrier %llu/%llu, depth bound %llu/%llu, loading pass %llu/%llu, other %llu/%llu\n",
                     (unsigned long long)g_wait_n[1], (unsigned long long)(g_wait_us[1] / 1000), (unsigned long long)g_wait_n[2], (unsigned long long)(g_wait_us[2] / 1000), (unsigned long long)g_wait_n[3], (unsigned long long)(g_wait_us[3] / 1000),
                     (unsigned long long)g_wait_n[4], (unsigned long long)(g_wait_us[4] / 1000), (unsigned long long)g_wait_n[5], (unsigned long long)(g_wait_us[5] / 1000), (unsigned long long)g_wait_n[6], (unsigned long long)(g_wait_us[6] / 1000));
    }
    ctx->r[2] = 0;
}

// Test aid, PSPRECOMP_NETLINK_TEST_KO=<frame>: at that lock-step frame the second fighter's live HP -> 0 (every copy writes it at the same frame of its own simulation), so the retail
// finish decides the fight the natural way, as the issue #194 repro needs. Tag battles have their own (PSPRECOMP_TTNET_LOWHP).
// PSPRECOMP_NETLINK_TEST_KO_SLOT = 0 / 1 (default 1) / alt: whose HP; alt = 0, 1, 0, 1 ... by the fights of this session (every copy, fighters and watchers, applies
// the KO once per fight, so the count is the same everywhere): a Group Battle then has both parties lose fighters and every member fights (xdev_test --mode plain).
// A rollback across the KO frame undoes the HP write: the re-simulation of that frame (resim = true) writes it again (11 Dec: without it the leader's copy
// fought on alone after a rollback over frame 600 - phase 4 -> 3 - while the others finished: a stalled Group Battle in the rig, not a game bug).
// Test aid (12 Dec, mixed-rate cut-in repro): PSPRECOMP_NETLINK_TEST_EXFULL=<slot>:<from>-<to>[,...]: the slot fighter's EX gauge (status +0x18) is full on every frame in the
// range, as Training's "EX GAUGE: Always full" (training.cpp, offline only) - written in the frame's pass before its input, live and in a re-simulation alike, so every copy
// has it on the same frames. The suite presses R + Square inside the window (timeline 'exmode') to enter EX Mode on cue.
void test_exfull(uint32_t frame) {
    struct W { int slot; uint32_t from, to; };
    static const std::vector<W> ws = [] { std::vector<W> v; if (const char* e = std::getenv("PSPRECOMP_NETLINK_TEST_EXFULL")) for (const char* q = e; *q;) {
        W w{}; unsigned f = 0, t = 0; if (std::sscanf(q, "%d:%u-%u", &w.slot, &f, &t) == 3) { w.from = f; w.to = t; v.push_back(w); }
        const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } return v; }();
    if (ws.empty()) return;
    const uint32_t bs = r32(0x089D6A10u);
    if (!bs) return;
    {   // PSPRECOMP_NETLINK_TEST_EXLOG=<from>-<to> (12 Dec, user: is the EX Mode drain rate the same at 30 and 240 fps?): both slot fighters' EX gauge (status +0x18),
        // EX Mode flag (actor +0x5B2 bit 2), assist gauge (status +0x1C) and a hash of actor +0x1000..+0x10FF at the start of each simulated frame in that range, once per frame number and simulation kind
        static unsigned lo = 0, hi = 0; static bool rd = false; if (!rd) { rd = true; if (const char* e = std::getenv("PSPRECOMP_NETLINK_TEST_EXLOG")) std::sscanf(e, "%u-%u", &lo, &hi); }
        static uint32_t last = 0xFFFFFFFFu;
        if (frame >= lo && frame <= hi && frame != last) { last = frame; float g[2] = {0, 0}, as[2] = {0, 0}; int x[2] = {0, 0}; uint32_t h[2] = {0, 0};
            for (int k = 0; k < 2; k++) { const uint32_t a = r32(bs + 56 + 4 * k), st = a ? r32(a + 0x52Cu) : 0; if (st) { uint32_t u = r32(st + 0x18u); std::memcpy(&g[k], &u, 4); u = r32(st + 0x1Cu); std::memcpy(&as[k], &u, 4); x[k] = (gw_b(g_ram, psp_off((a + 0x5B2u))) >> 2) & 1;
                                          h[k] = 2166136261u; for (uint32_t o = 0x1000; o < 0x1100; o += 4) { h[k] ^= r32(a + o); h[k] *= 16777619u; } } }
            std::fprintf(stderr, "[EXLOG] frame %u gauge %.3f %.3f exmode %d %d assist %.3f %.3f b1000 %08X %08X\n", frame, g[0], g[1], x[0], x[1], as[0], as[1], h[0], h[1]); }
    }
    for (const W& w : ws) {
        if (frame < w.from || frame > w.to || w.slot < 0 || w.slot > 1) continue;
        const uint32_t a = r32(bs + 56 + 4 * w.slot), st = a ? r32(a + 0x52Cu) : 0;
        if (!st) continue;
        const float full = 10000.f; uint32_t u; std::memcpy(&u, &full, 4); w32(st + 0x18u, u);
        static int nl = 0; if (frame == w.from && nl++ < 8) std::fprintf(stderr, "[NETLINK] test: slot %d EX gauge full from frame %u to %u\n", w.slot, w.from, w.to);
    }
}
// Test aid PSPRECOMP_NETLINK_TEST_SUMMON=<slot>:<frame>[:<stone id>][,...] (12 Dec, rollback QA: a summon cut-in on cue without a save that has a manual stone): at that frame the slot
// fighter asks for a summon (request bit 0x10 of actor +0x5B3, what its R + Circle action sets; the summon manager FUN_08A23DA8 takes it, docs/tag-team.md "Summonstones, seventh
// round") and, with a stone id, that side's summon entry (bs + 0x754 + 40 * slot, +20 and +24) gets the stone first (28 = Asura). Game state only, set in every simulation of the frame
// (live and re-simulated), so both copies see the same request.
void test_summon(uint32_t frame) {
    struct W { int slot; uint32_t at; int stone; };
    static const std::vector<W> ws = [] { std::vector<W> v; if (const char* e = std::getenv("PSPRECOMP_NETLINK_TEST_SUMMON")) for (const char* q = e; *q;) {
        W w{0, 0, -1}; unsigned f = 0; const int n = std::sscanf(q, "%d:%u:%d", &w.slot, &f, &w.stone); if (n >= 2) { w.at = f; if (n < 3) w.stone = -1; v.push_back(w); }
        const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } return v; }();
    if (ws.empty()) return;
    const uint32_t bs = r32(0x089D6A10u);
    if (!bs) return;
    for (const W& w : ws) {
        if ((frame == w.at + 1 || frame == w.at + 5) && w.slot >= 0 && w.slot <= 1) {   // (what the manager did with it)
            const uint32_t a = r32(bs + 56 + 4 * w.slot), e = bs + 0x754u + 40u * w.slot; static int nf = 0;
            if (a && nf++ < 8) { std::fprintf(stderr, "[NETLINK] test: summon request of slot %d, frame %u: bit %d, uses left %d, entry:", w.slot, frame, (gw_b(g_ram, psp_off((a + 0x5B3u))) >> 4) & 1, (int)static_cast<int16_t>(r32(a + 0x10CCu) >> 16));
                                 for (uint32_t o = 0; o < 40; o += 4) std::fprintf(stderr, " %08X", r32(e + o)); std::fprintf(stderr, "\n"); }
        }
        if (frame != w.at || w.slot < 0 || w.slot > 1) continue;
        const uint32_t a = r32(bs + 56 + 4 * w.slot);
        if (!a) continue;
        if (w.stone >= 0) { w32(bs + 0x754u + 40u * w.slot + 20u, static_cast<uint32_t>(w.stone)); w32(bs + 0x754u + 40u * w.slot + 24u, static_cast<uint32_t>(w.stone)); }
        gw_b(g_ram, psp_off((a + 0x5B3u))) |= 0x10u;
        static int nl = 0; if (nl++ < 8) std::fprintf(stderr, "[NETLINK] test: slot %d asks for a summon at frame %u (stone %d, uses left %d)\n", w.slot, frame, w.stone, (int)static_cast<int16_t>(r32(a + 0x10CCu) >> 16));
    }
}
// Test aid PSPRECOMP_NETLINK_TEST_CRYSTAL_STOP=<from>-<to>[,...] (12 Dec, rollback QA: the EX Force sphere manager's stop switch, manager *(0x08ABBDF8) +0xDA, which the game
// sets at an EX Burst / KO (FUN_08ABB5BC) and clears after it (FUN_08ABB570)): set at <from>, cleared at <to> + 1, in the frame's pass before its input, live and re-simulated
// alike, so a forced rollback over such a frame has to replay the frames before it with the switch as they had it (tagteam_test mp_rb_crystal_stop).
// A leading "B:" (or "A:") applies the ranges on that fighter's copy only: the copies' spheres part on purpose, a resync has to repair the whole sphere pool
// (tagteam_test mp_rb_orb_resync).
void test_crystal_stop(uint32_t frame) {
    struct W { uint32_t from, to; };
    static int only = -1;   // -1 both copies, 0 the first fighter's, 1 the second's
    static const std::vector<W> ws = [] { std::vector<W> v; if (const char* e = std::getenv("PSPRECOMP_NETLINK_TEST_CRYSTAL_STOP")) {
        if ((e[0] == 'A' || e[0] == 'B') && e[1] == ':') { only = e[0] == 'B' ? 1 : 0; e += 2; }
        for (const char* q = e; *q;) {
        unsigned f = 0, t = 0; if (std::sscanf(q, "%u-%u", &f, &t) == 2) v.push_back({f, t});
        const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } } return v; }();
    if (ws.empty() || (only >= 0 && g_link.local != only)) return;
    const uint32_t mgr = r32(0x08ABBDF8u);
    if (mgr < 0x08800000u || mgr >= 0x0A000000u) return;
    for (const W& w : ws) {
        if (frame != w.from && frame != w.to + 1) continue;
        gw_b(g_ram, psp_off((mgr + 0xDAu))) = frame == w.from ? 1u : 0u;
        static int nl = 0; if (nl++ < 16) std::fprintf(stderr, "[NETLINK] test: sphere manager %s at frame %u\n", frame == w.from ? "stopped" : "running again", frame);
    }
}
// Test aid PSPRECOMP_NETLINK_TEST_HPFLOOR=1 (13 Dec, RP6 memory runs: the pad exercise's own hits KO'd a fighter ~75 s into a fight meant to last minutes): at every
// lock-step frame, in the simulation (also in a re-simulation, so every copy and every replay does the same), a fighter below half its HP has its damage taken put
// back to 0 (status +0x8 / +0x20 / the high half of +0x0, as the KOLIST mark writes them). Off once the test KO fired, so the fight still ends at NETLINK_TEST_KO.
void test_hpfloor(uint32_t frame) {
    static const bool on = std::getenv("PSPRECOMP_NETLINK_TEST_HPFLOOR") != nullptr;
    if (!on || g_link.ko_done) return;
    const uint32_t bs = r32(0x089D6A10u);
    if (bs < 0x08800000u || bs >= 0x0A000000u) return;
    for (uint32_t k = 0; k < 2; k++) {
        const uint32_t a = r32(bs + 56u + 4u * k); if (a < 0x08800000u || a >= 0x0A000000u) continue;
        const uint32_t st = r32(a + 0x52Cu); if (st < 0x08800000u || st >= 0x0A000000u) continue;
        const int32_t hp = static_cast<int32_t>(r32(st + 0xCu)), d = static_cast<int32_t>(r32(st + 0x8u));
        if (hp <= 0 || d <= 0 || hp - d >= hp / 2) continue;
        w32(st + 0x8u, 0u); w32(st + 0x20u, 0u); w32(st + 0x0u, r32(st + 0x0u) & 0xFFFFu);
        static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[NETLINK] test: frame %u: slot %u fighter %08X healed (HP %d of %d -> full)\n", frame, k, a, hp - d, hp);
    }
}
void test_ko(uint32_t frame, bool resim = false) {
    static const long at = std::getenv("PSPRECOMP_NETLINK_TEST_KO") ? std::atol(std::getenv("PSPRECOMP_NETLINK_TEST_KO")) : -1;
    static const char* const ks = std::getenv("PSPRECOMP_NETLINK_TEST_KO_SLOT");
    static uint32_t n_kos = 0;
    if (at < 0 || frame < static_cast<uint32_t>(at)) return;
    if (g_link.ko_done && !(resim && frame == g_link.ko_frame)) return;
    const uint32_t bs = r32(0x089D6A10u);
    if (!bs) return;
    if (g_link.ko_done) {   // re-simulated KO frame
        const uint32_t a = r32(bs + 56 + 4 * g_link.ko_slot), st = a ? r32(a + 0x52Cu) : 0;
        if (st) w32(st + 0xCu, 0u);
        std::fprintf(stderr, "[NETLINK] test KO: slot %d live HP -> 0 again in the re-simulation of frame %u\n", g_link.ko_slot, frame);
        return;
    }
    g_link.ko_done = true;
    g_link.ko_frame = frame;
    {
        const int sl = (ks && std::strcmp(ks, "alt") == 0) ? static_cast<int>(n_kos & 1u) : (ks && ks[0] == '0') ? 0 : 1;
        g_link.ko_slot = sl;
        n_kos++;
        const uint32_t a = r32(bs + 56 + 4 * sl), st = a ? r32(a + 0x52Cu) : 0;
        if (st) w32(st + 0xCu, 0u);
        std::fprintf(stderr, "[NETLINK] test KO: slot %d fighter %08X live HP -> 0 at frame %u\n", sl, a, frame);
    }
}

// The rollback leader at its fight's end (10 Dec, Group Battle: the watcher left the whole Group Battle at the KO). In rollback the leader streams a frame
// only once both of its pads are real, so when its fight ended the last few frames (up to a round trip of them: the finish itself) were not streamed yet, and
// the LEAVE went out at once: the watcher ran out of frames short of the finish and quit with the game's quit flag. Now the leader first takes the other
// copy's last pads and streams every frame it played. 0: every watcher has them, 1: all sent, not every watcher said it has them, 2: frames still missing.
int rb_flush_step() {
    drain();
    if (!g_link.rb) {   // lock step: every played frame is in the history already (both pads were real); only the last ones may not have reached a watcher
        const uint32_t last = g_link.history.empty() ? 0 : g_link.history.rbegin()->first;
        const int64_t t = now_us();
        bool acked = true;
        for (auto& [mac, w] : g_link.watchers) {
            if (g_link.history.empty() || w.have > last || t - w.heard > 500000) continue;
            acked = false;
            if (t - w.sent >= 20000) stream_to(mac, w, true);
        }
        return acked ? 0 : 1;
    }
    rb_floor_update();
    uint32_t last = g_link.rb_flush_last;   // (the other copy left: its pads end at the floor; the frames past it were this copy's finish alone)
    if (g_link.peer_left && g_link.rb_floor > 0) last = std::min(last, g_link.rb_floor - 1);
    while (g_link.rb_stream_next <= last && g_link.rb_stream_next < g_link.rb_floor) {
        const uint32_t f = g_link.rb_stream_next;
        auto m = g_link.mine.find(f); auto th = g_link.theirs.find(f);
        if (m == g_link.mine.end() || th == g_link.theirs.end()) break;
        g_link.history[f] = std::array<Pad, 2>{m->second, th->second};
        g_link.rb_stream_next++;
    }
    const int64_t t = now_us();
    bool acked = true;
    for (auto& [mac, w] : g_link.watchers) {
        if (w.have > last || t - w.heard > 500000) continue;   // (a watcher sends every 30 ms while it plays the fight: one not heard for 0.5 s has ended its fight, or is gone)
        acked = false;
        if (t - w.sent >= 20000) stream_to(mac, w, true);
    }
    if (now_us() - g_link.sent_us > 8000) send(K_PADS);   // (the other copy may still wait for this copy's last pads)
    return g_link.rb_stream_next <= last ? 2 : acked ? 0 : 1;
}

void handler_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t net = static_cast<uint32_t>(ctx->r[4]);
    const uint32_t flags = r32(net + N_FLAGS);
    const bool ours = link_on() && (flags & (F_OPEN | F_RUNNING)) == (F_OPEN | F_RUNNING) && !(flags & F_QUIT) && r32(net + N_ROLE) == 0;
    const uint32_t frame = r32(net + N_FRAME);
    if (!ours) {
        // The rollback leader with watchers: get them the fight's last frames before the LEAVE. Waits here (on the game thread) only while the other copy's last
        // pads are missing, at most 150 ms; then the hook's later calls (the game keeps calling it through the finish) resend until each watcher has them, at most
        // 2 s. PSPRECOMP_ROLLBACK_FLUSH_OLD=1: the LEAVE at once, as before.
        static const bool flush_old = std::getenv("PSPRECOMP_ROLLBACK_FLUSH_OLD") && std::getenv("PSPRECOMP_ROLLBACK_FLUSH_OLD")[0] == '1';
        // (10 Dec, user: lock step too. There every played frame is streamed at once, but the last packets can be lost and the LEAVE came right behind them:
        // a watcher that missed the last frames quit the Group Battle as well. Same flush, without the wait for pads.)
        if (!flush_old && g_link.local == 0 && !g_link.watcher && g_link.state == Link::LINKED && !g_link.watchers.empty()) {
            int r;
            if (!g_link.rb_flushing) {
                g_link.rb_flushing = true;
                g_link.rb_flush_t0 = now_us();
                g_link.rb_flush_last = g_link.frame;
                while ((r = rb_flush_step()) == 2 && now_us() - g_link.rb_flush_t0 < 150000) std::this_thread::sleep_for(std::chrono::microseconds(500));
                if (g_log || r == 2) std::fprintf(stderr, "[NETLINK] fight over at frame %u: %s after %lld ms (floor %u, streamed up to %u)\n", g_link.rb_flush_last,
                                                  r == 2 ? "the other copy's last pads are still missing" : "the last frames went to the watchers", (long long)((now_us() - g_link.rb_flush_t0) / 1000), g_link.rb_floor, g_link.rb_stream_next);
            } else r = rb_flush_step();
            if (r != 0 && now_us() - g_link.rb_flush_t0 < 2000000) { g_orig(rdram, ctx); return; }
            if (g_log || r != 0) std::fprintf(stderr, "[NETLINK] fight over: %s after %lld ms\n", r == 0 ? "every watcher has the last frames" : "a watcher did not confirm the last frames", (long long)((now_us() - g_link.rb_flush_t0) / 1000));
        }
        if (!g_link.watcher && (g_link.state == Link::LINKED || g_link.state == Link::ANNOUNCING)) { send(K_LEAVE); g_link.state = Link::NONE; }
        if (g_link.rb) { g_link.rb = false; dissidia_netplay_ls_reset(); }
        g_orig(rdram, ctx);
        return;
    }
    if (frame == 0 && (g_link.state == Link::NONE || g_link.frame > 0 || g_link.watcher)) begin(net, false);   // a new battle
    if (g_link.rb && g_link.rb_proper && g_delay > 0) ge_draw_net_icon(1, 300);   // the input delay icon (top-right) while rollback needs input delay
    g_link.frame = frame;
    test_ko(frame); test_exfull(frame); test_hpfloor(frame); test_summon(frame); test_crystal_stop(frame);
    if (g_link.state == Link::GAME || g_link.state == Link::NONE) { g_orig(rdram, ctx); return; }

    if (g_link.state == Link::ANNOUNCING) {
        send(K_PADS);
        drain();
        if (g_link.state == Link::ANNOUNCING) {
            if (now_us() - g_link.started_us > 5000000) {
                const bool others = g_link.peer_known;
                std::fprintf(stderr, "[NETLINK] %s in 5 s: the game's own exchange\n",
                             !others ? "no answer from the other fighter's copy (an older build?)" : "not every watcher answered (an older build?)");
                psp_net_notice("link_old", 30, others ? "Online: a watcher's game is an older version, so this fight uses the game's own netcode (8-way stick)."
                                                      : "Online: the other player's game is an older version, so this fight uses the game's own netcode (8-way stick).");
                g_link.state = Link::GAME;
                g_orig(rdram, ctx);
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            ctx->r[2] = 1;   // the game waits this frame
            return;
        }
    }

    // (3 Dec: only once the rollback engine is READY (its warm-up lock step over), not at the battle proper's start: the warm-up's ~60 frames ran in lock step with no
    // input delay, a network round trip per frame, seconds of stutter at every battle start (RP6 on mobile data: 5.1 s of warm-up waits). With the intro's delay kept
    // until then those frames' pads are already in. PSPRECOMP_ROLLBACK_DELAY_EARLY=1: drop it at the battle proper as before.)
    static const bool delay_early = std::getenv("PSPRECOMP_ROLLBACK_DELAY_EARLY") && std::getenv("PSPRECOMP_ROLLBACK_DELAY_EARLY")[0] == '1';
    if (g_link.rb && !g_link.rb_proper && dissidia_rb_battle_live() && (delay_early || dissidia_rb_ready())) {   // the battle proper starts: no intro input delay from now on (frames up to newest_mine keep the pads already sent)
        g_link.rb_proper = true;
        const uint32_t d = rb_auto_delay();
        if (g_log || d != g_rb_delay) std::fprintf(stderr, "[NETLINK] battle proper at frame %u: intro input delay %u -> %u (own pads sampled up to frame %u; mine arrive %d frames late there; ping %d ms, jitter %d ms)\n", frame, g_delay, d, g_link.newest_mine, g_link.peer_late, psp_adhoc_ping_ms(), psp_adhoc_ping_jitter_ms());
        g_delay = d;
        if (d > 0) ge_draw_net_icon(1, 300, true);   // input delay from the start: the DELAY icon flashes red
        g_link.rb_delay_next = frame + 30;
    } else if (g_link.rb && g_link.rb_proper && frame >= g_link.rb_delay_next) {   // once a second: follow how late this copy's frames arrive there (up at once; down by one after 3 s of a lower need)
        g_link.rb_delay_next = frame + 30;
        const uint32_t d = rb_auto_delay();
        const int64_t t = now_us();
        if (d > g_delay) { std::fprintf(stderr, "[NETLINK] frame %u: input delay %u -> %u (mine arrive %d frames late there; ping %d ms, jitter %d ms)\n", frame, g_delay, d, g_link.peer_late, psp_adhoc_ping_ms(), psp_adhoc_ping_jitter_ms()); g_delay = d; g_link.rb_delay_lower_since = 0; rb_tell_delay(); ge_draw_net_icon(1, 300, true); }
        else if (d < g_delay) {
            if (g_link.rb_delay_lower_since == 0) g_link.rb_delay_lower_since = t;
            else if (t - g_link.rb_delay_lower_since >= 3000000) { std::fprintf(stderr, "[NETLINK] frame %u: input delay %u -> %u (mine arrive %d frames late there; ping %d ms, jitter %d ms)\n", frame, g_delay, g_delay - 1, g_link.peer_late, psp_adhoc_ping_ms(), psp_adhoc_ping_jitter_ms()); g_delay--; g_link.rb_delay_lower_since = d < g_delay ? t : 0; rb_tell_delay(); }
        } else g_link.rb_delay_lower_since = 0;
        rb_tell_unstable(t);
    }
    // Time sync (10 Dec, Deck vs Pixel on mobile data, ~100 ms ping): with no time sync the copy that started its battle earlier stays ahead for good. The Deck
    // ran ~3 frames ahead: it guessed 1686 of 1765 frames of the Pixel's input and rolled the Pixel's fighter back 2-4 frames at every stick change (the walk
    // 'teleported' back and forth on the Deck), while the Pixel guessed 310. Each copy measures how many frames late the other's frames arrive (smoothed) and
    // sends it; half the difference of the two is how far this copy runs ahead (the trip itself cancels out). The copy ahead by more than 0.75 frame slows down
    // until it is within 0.25: 3 ms later per gameplay frame (~9 %, a frame in ~0.4 s), as a shift of the 30 Hz schedule; with frame-paced play (30 Hz logic
    // off) by waiting a whole frame once 33 ms are due. Neither copy then guesses more than about half the round trip. PSPRECOMP_ROLLBACK_TIMESYNC=0: off.
    static const bool ts_off = std::getenv("PSPRECOMP_ROLLBACK_TIMESYNC") && std::getenv("PSPRECOMP_ROLLBACK_TIMESYNC")[0] == '0';
    {   // test aid (PSPRECOMP_TEST_TS_HITCH=<frame>:<ms>): one hitch of that length on this copy at that frame (a hitch past 100 ms restarts the 30 Hz schedule: this copy stays behind)
        static uint32_t hf = 0; static int hms = 0; static bool init = false;
        if (!init) { init = true; if (const char* e = std::getenv("PSPRECOMP_TEST_TS_HITCH")) std::sscanf(e, "%u:%d", &hf, &hms); }
        if (hms > 0 && g_link.rb && frame == hf && g_link.ts_last_frame != frame) { std::fprintf(stderr, "[NETLINK] test: a %d ms hitch at frame %u\n", hms, frame); std::this_thread::sleep_for(std::chrono::milliseconds(hms)); }
    }
    if (g_link.rb && g_link.rb_proper && !ts_off && g_link.ts_have_local && g_link.ts_have_remote && frame != g_link.ts_last_frame) {
        g_link.ts_last_frame = frame;
        const double adv = (g_link.ts_local - g_link.ts_remote) / 2.0;
        static int nlog = 0;
        // (11 Dec, net_mobile: 250 ms one way, 150 ms jitter, 20/50 % loss) On a link whose trip is longer than the depth bound this copy's frames are paced by the other's pads
        // (rb_frame waits at the bound), so how late theirs arrive here sits at about bound + input delay (8-11 frames) whatever this copy's own clock does: slowing down moved
        // nothing (A slipped 4.6 s = 138 frames in 1532 frames, 'theirs arrive' rose 8.1 -> 11.3) and cost 9 % of the fps for the whole fight. Slowing down only when the lateness
        // is below the bound (where the clock offset is what the measure sees), and giving up an episode that did not bring the lead down (a budget of 100 ms per frame of lead).
        // PSPRECOMP_ROLLBACK_TS_PIN_OLD=1: always slow down while ahead (old).
        static const bool pin_old = std::getenv("PSPRECOMP_ROLLBACK_TS_PIN_OLD") != nullptr;
        // (12 Dec, RP6 at 60 fps against this host at 30, ping 5 ms: the user saw the DELAY icon for most of the fight) The host started its battle ~7.5 frames before the
        // RP6, so theirs arrived 7.3-7.6 frames late there: at the bound, read as a long link, and the lead was never slowed off; the RP6 saw its own frames arrive 8 late
        // and held 2 frames of input delay until a drift put the lateness under the bound (frame 1094 of the fight). The lateness is a long link's only when the trip can
        // explain it: pinned needs half the ping plus its jitter at 3 frames or more (net_mobile: ~400 ms; Wi-Fi: a few ms). PSPRECOMP_ROLLBACK_TS_PINTRIP_OLD=1: any lateness at the bound.
        static const bool pintrip_old = std::getenv("PSPRECOMP_ROLLBACK_TS_PINTRIP_OLD") != nullptr;
        const bool trip_long = pintrip_old || ts_trip_long();
        const bool pinned = !pin_old && ((trip_long && g_link.ts_local >= static_cast<double>(g_rb_max) - 1.0) || frame < g_link.ts_mute_until);
        // (12 Dec, net_ts_lead: a lead that appeared at once (one 240 ms hitch on the other copy) shows up in the smoothed measure over ~1 s: the episode started at a lead
        // of 1.07 frames, its budget (107 ms) ran out while the measure still rose to 4.5, and the time sync gave up and was muted for 600 frames (even at frame 1062).
        // The budget follows the highest lead of the episode; nothing starts again in the frame of a give-up. PSPRECOMP_ROLLBACK_TS_PEAK_OLD=1: the first lead, as before.
        static const bool peak_old = std::getenv("PSPRECOMP_ROLLBACK_TS_PEAK_OLD") != nullptr;
        bool gave_up = false;
        if (g_link.ts_slipping && !pin_old) {
            g_link.ts_ep_ms += 3.0;
            if (!peak_old) g_link.ts_ep_adv = std::max(g_link.ts_ep_adv, adv);
            if (pinned || g_link.ts_ep_ms > 100.0 * std::max(1.0, g_link.ts_ep_adv)) {
                gave_up = !peak_old;
                g_link.ts_slipping = false;
                if (!pinned) g_link.ts_mute_until = frame + 600;
                static int ng = 0; if (ng++ < 10) std::fprintf(stderr, "[NETLINK] frame %u: time sync: gave up slowing down (%s; %.0f ms in this episode, lead %.2f frames, theirs arrive %.2f late here)\n", frame, pinned ? "arrival lateness is at the depth bound" : "the lead did not come down", g_link.ts_ep_ms, adv, g_link.ts_local);
                g_link.ts_ep_ms = 0;
            }
        }
        if (!g_link.ts_slipping && adv > 0.75 && !pinned && !gave_up) { g_link.ts_slipping = true; g_link.ts_ep_ms = 0; g_link.ts_ep_adv = adv; if (nlog++ < 40) std::fprintf(stderr, "[NETLINK] frame %u: time sync: this copy runs %.2f frames ahead (theirs arrive %.2f late here, mine %.2f there): slowing down\n", frame, adv, g_link.ts_local, g_link.ts_remote); }
        else if (g_link.ts_slipping && adv < 0.25) { g_link.ts_slipping = false; if (nlog++ < 40) std::fprintf(stderr, "[NETLINK] frame %u: time sync: even (%.2f frames ahead; %.0f ms slipped so far)\n", frame, adv, g_link.ts_slipped_ms); }
        if (g_link.ts_slipping) {
            const double ms = 3.0;
            g_link.ts_slipped_ms += ms; g_link.ts_slips++;
            if (!dissidia_l30_slip_ms(ms)) {
                g_link.ts_debt_ms += ms;
                if (g_link.ts_debt_ms >= 1000.0 / 30.0) { g_link.ts_debt_ms -= 1000.0 / 30.0; std::this_thread::sleep_for(std::chrono::microseconds(33333)); }
            }
        }
    }
    // This copy's pad for frame + delay (once per frame: a retried frame keeps its sample). A delay that grew leaves frames between the newest sampled one
    // and frame + delay: they repeat the newest sample (sent and played like any other pad). A delay that shrank samples nothing until frame + delay passes the newest.
    if (g_link.newest_mine == 0xFFFFFFFFu || frame + g_delay > g_link.newest_mine) {   // (delay 0: nothing sampled yet = newest_mine wrapped)
        const Pad p = sample_mine();
        if (g_link.newest_mine != 0xFFFFFFFFu) for (uint32_t f = g_link.newest_mine + 1; f < frame + g_delay; f++) g_link.mine[f] = p;
        g_link.mine[frame + g_delay] = p;
        g_link.newest_mine = frame + g_delay;
    }
    // The game's check value for this frame, before its input goes in, as the handler takes it.
    if (!g_link.rb && frame > 0 && frame % 10 == 0 && !g_link.my_checks.count(frame)) {
        const uint32_t v = call_check(rdram, ctx, net);
        if (v != 0xFFFFFFFFu) {
            g_link.my_checks[frame] = v;
            if (g_link.local == 0) {   // the leader passes its check values on to the watchers
                g_link.stream_checks[frame] = v;
                while (g_link.stream_checks.size() > 8) g_link.stream_checks.erase(g_link.stream_checks.begin());
            }
        }
    }
    send(K_PADS);
    if (g_link.rb) {
        // One frame = one pass of the root task list (mask 1). While the game loads it runs passes of the same list with mask 2 (measured: ROOT_LIST, 2, 2; the net update and the
        // simulation both run in them, and the frame counter advances there). Those frames are not recorded passes, so a rollback can neither undo nor redo them: they are played
        // in lock step (the real pad of the frame, every earlier pad real, no rollback pending) and are a barrier (nothing is predicted across, nothing re-simulated across).
        // Measured 1 Dec (two copies, 100 ms one way): a predicted frame there, or one answered 'not delivered', put the copies one animation frame apart.
        // Also during the warm-up (before rollback is ready): the first frames of a fight are delivered by loading passes, and a pass that is answered 'not delivered' still steps the simulation in a
        // mask-2 pass, so a wall-clock-dependent number of waits (25 ms each) put the copies one animation step apart at frame ~10 with 0 rollbacks (rollback_rt/t4). Strict from the first frame.
        if (!dissidia_rb_in_root_pass() && g_outside_strict && (g_strict_warm || dissidia_rb_ready())) {
            g_load_frame = std::max(g_load_frame, frame);
            rb_frame(ctx, net, frame, true, 1500000);   // a loading pass: the game steps the simulation in it whether or not a frame is delivered, so this waits for the real pad (a pending re-simulation is taken at the next pass)
            if (ctx->r[2] == 0) dissidia_rb_note_barrier(frame + 1);
            return;
        }
        // A pass that answers 'not delivered' makes the game fall into its loading loop, which delivers the frame in a mask-2 pass: a different kind of pass for this frame on this copy than on the one that
        // delivered it in a mask-1 pass, and the two do not step the simulation identically (measured: the first split after the first rollback; frames 340-370 in lagged runs). So a mask-1 pass waits
        // for the real pad up to PSPRECOMP_NETLINK_LONGWAIT_MS when it cannot predict; the game window is not drawn meanwhile. Default 1900 (was 250 until 10 Dec: on a
        // mobile-like link, 250+-150 ms one way and 20-50 % loss, waits past 250 ms were common, every one sent the game into its loading loop and the next rollback split the
        // copies (checks differed from frame 280 on, every run); at 3000 ms: 0 differing checks over 50 rollbacks). Just under 2 s, where net_pause.cpp's countdown shows:
        // a longer hold goes through the loading loop again, which draws it (a real outage; the checks then ask for a resync).
        static const int64_t longwait = (std::getenv("PSPRECOMP_NETLINK_LONGWAIT_MS") ? std::atoi(std::getenv("PSPRECOMP_NETLINK_LONGWAIT_MS")) : 1900) * 1000;
        // A root pass of a held fight (a cut-in: no fighter steps) is a barrier, never re-simulated: its frame is played on the real pad (every earlier one confirmed: rollback.cpp
        // waited for that and re-simulated a wrong guess before the pass), as a loading pass's is. See dissidia_rb_hold_pass; PSPRECOMP_ROLLBACK_HOLD_GUESS_OLD=1: delivered on a guess as before.
        if (dissidia_rb_in_root_pass() && dissidia_rb_hold_pass() == 1) {
            static uint32_t nh = 0; if (nh++ < 3) std::fprintf(stderr, "[NETLINK] frame %u: a pass of a held fight (cut-in) plays this frame on the real pad (lock step)\n", frame);
            return rb_frame(ctx, net, frame, true, longwait);
        }
        return rb_frame(ctx, net, frame, false, dissidia_rb_in_root_pass() ? longwait : 25000);
    }

    const int64_t t0 = now_us();
    bool alive = true;
    for (;;) {
        alive = drain();
        if (!alive || g_link.theirs.count(frame)) break;
        if (now_us() - t0 > 25000) break;                                // let the game wait this frame
        if (now_us() - g_link.sent_us > 8000) send(K_PADS);             // resend while waiting
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    if (!alive) return quit(ctx, net, "the other player left the battle");
    if (!compare_checks(ctx, net, g_link.my_checks, g_link.their_checks)) return;
    if (!g_link.theirs.count(frame)) {
        note_wait();
        // pause on disconnect (net_pause.cpp): hold the frame, countdown on screen, give up after its time-out (default 30 s)
        if (!dissidia_net_pause_on_loss(frame, now_us() - g_link.heard_us)) return quit(ctx, net, "the other player did not come back in time");
        ctx->r[2] = 1;
        return;
    }
    inject(g_link.local, g_link.mine[frame]);
    inject(1 - g_link.local, g_link.theirs[frame]);
    if (g_link.local == 0 && !g_link.watchers.empty()) {   // the leader: keep the frame for the watchers and send them what they lack
        g_link.history[frame] = g_link.local == 0 ? std::array<Pad, 2>{g_link.mine[frame], g_link.theirs[frame]}
                                                  : std::array<Pad, 2>{g_link.theirs[frame], g_link.mine[frame]};
        while (!g_link.history.empty() && g_link.history.begin()->first + KEEP < frame) g_link.history.erase(g_link.history.begin());
        for (auto& [mac, w] : g_link.watchers) stream_to(mac, w, false);
    }
    g_link.mine.erase(g_link.mine.begin(), g_link.mine.lower_bound(frame > HISTORY ? frame - HISTORY : 0));
    g_link.theirs.erase(g_link.theirs.begin(), g_link.theirs.lower_bound(frame));
    w32(net + N_FRAME, frame + 1);
    w32(net + N_SAMPLED, frame + 1);
    w32(net + N_PEER_CONFIRMED, frame);
    dissidia_net_pause_frame(frame);   // a delivered frame: an open pause ends (net_pause.cpp)
    if (g_log && frame % 900 == 0 && frame)
        std::fprintf(stderr, "[NETLINK] frame %u: %u checks agreed, %u frames waited, %zu watching\n", frame, g_link.agreed, g_link.waits,
                     g_link.watchers.size());
    ctx->r[2] = 0;
}

// A watcher's frame (role 1, the game's FUN_0890DF58): both pads from the leader's stream, as the fighters inject them; the
// game's check value compared with the leader's; the game's wait (return 1) while the frame has not come.
void watch_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t net = static_cast<uint32_t>(ctx->r[4]);
    const uint32_t flags = r32(net + N_FLAGS);
    const bool ours = link_on() && (flags & (F_OPEN | F_RUNNING)) == (F_OPEN | F_RUNNING) && !(flags & F_QUIT) && r32(net + N_ROLE) == 1;
    const uint32_t frame = r32(net + N_FRAME);
    if (!ours) {
        if (g_link.watcher) g_link.state = Link::NONE;
        if (g_link.watcher && g_link.stream_rb) { g_link.stream_rb = false; dissidia_netplay_ls_reset(); }
        g_orig_watch(rdram, ctx);
        return;
    }
    if (frame == 0 && (g_link.state == Link::NONE || g_link.frame > 0 || !g_link.watcher)) begin(net, true);
    g_link.frame = frame;
    test_ko(frame); test_exfull(frame); test_hpfloor(frame); test_summon(frame); test_crystal_stop(frame);
    if (g_link.state == Link::GAME || g_link.state == Link::NONE) { g_orig_watch(rdram, ctx); return; }
    if (now_us() - g_link.sent_us > 30000) send_watch();
    const int64_t t0 = now_us();
    bool alive = true;
    for (;;) {
        alive = drain();
        if (!alive || g_link.stream.count(frame)) break;
        if (g_link.state == Link::ANNOUNCING || now_us() - t0 > 25000) break;
        if (now_us() - g_link.sent_us > 30000) send_watch();
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    if (g_link.state == Link::ANNOUNCING) {
        if (now_us() - g_link.started_us > 5000000) {
            std::fprintf(stderr, "[NETLINK] no stream from the fighters in 5 s: the game's own exchange\n");
            g_link.state = Link::GAME;
            g_orig_watch(rdram, ctx);
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        ctx->r[2] = 1;
        return;
    }
    // Issue #194: the fighters send LEAVE when their fight ends, and a watcher is always behind them, so it still holds frames of the fight (the last hits, the finish) when the LEAVE
    // arrives. Quitting at once cut the watcher's fight short and sent it out of the whole Group Battle (flag F_QUIT) while the others went on to the next round. Now it plays the frames it
    // has and quits only when the next one is missing and the leader said it left. PSPRECOMP_NETLINK_WATCH_LEAVE_OLD=1: quit at the LEAVE as before.
    static const bool leave_old = std::getenv("PSPRECOMP_NETLINK_WATCH_LEAVE_OLD") && std::atoi(std::getenv("PSPRECOMP_NETLINK_WATCH_LEAVE_OLD")) != 0;
    if (!alive && (leave_old || !g_link.stream.count(frame))) return quit(ctx, net, "the fighters left the battle");
    if (!g_link.stream.count(frame)) {
        if (g_link.leader_left) return quit(ctx, net, "the fighters left the battle");
        note_wait();
        if (now_us() - g_link.heard_us > 10000000) return quit(ctx, net, "nothing from the fighters for 10 s");
        ctx->r[2] = 1;
        return;
    }
    if (g_link.stream_rb) {   // a rollback fight: the leader sends the state hash after each 10th confirmed frame (rollback.cpp); this pass starts from the state after frame - 1
        const uint32_t f = frame - 1;
        if (frame > 1 && f % 10 == 0 && !g_link.my_checks.count(f)) g_link.my_checks[f] = dissidia_rb_state_hash_now();
        for (auto it = g_link.my_checks.begin(); it != g_link.my_checks.end();) {   // log only: a watcher that splits shows another fight, it does not end the others'
            auto t = g_link.stream_checks.find(it->first);
            if (t == g_link.stream_checks.end()) { if (it->first + 300 < frame) it = g_link.my_checks.erase(it); else ++it; continue; }
            if (t->second == it->second) g_link.w_agreed++;
            else if (g_link.w_differ++ < 10) std::fprintf(stderr, "[NETLINK] watching: state after frame %u differs from the fighters' (%08X here, %08X there)\n", it->first, it->second, t->second);
            it = g_link.my_checks.erase(it);
        }
    } else {
        if (frame > 0 && frame % 10 == 0 && !g_link.my_checks.count(frame)) {
            const uint32_t v = call_check(rdram, ctx, net);
            if (v != 0xFFFFFFFFu) g_link.my_checks[frame] = v;
        }
        if (!compare_checks(ctx, net, g_link.my_checks, g_link.stream_checks)) return;
    }
    // A rollback fight: the fighters' effect emitters take their random numbers from the frame number (rb_frame), not the per-machine effect LCG; so does
    // the watcher, or it splits from the fight at the first attack.
    if (g_link.stream_rb) dissidia_netplay_frame_delivered_rb(frame + 1);
    inject(0, g_link.stream[frame][0]);
    inject(1, g_link.stream[frame][1]);
    g_link.stream.erase(g_link.stream.begin(), g_link.stream.upper_bound(frame));
    w32(net + N_FRAME, frame + 1);
    if (g_log && frame % 900 == 0 && frame)
        std::fprintf(stderr, "[NETLINK] watching frame %u: %u checks agreed, %u frames waited%s\n", frame, g_link.stream_rb ? g_link.w_agreed : g_link.agreed, g_link.waits, g_link.stream_rb ? (g_link.w_differ ? " (rollback fight; some state hashes DIFFER)" : " (rollback fight, state hashes)") : "");
    // Test aid, PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS=<ms>: this watcher takes that long more per frame (it falls behind the fighters, as a watcher on a slow device or link does).
    static const int lag_ms = std::getenv("PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS") ? std::atoi(std::getenv("PSPRECOMP_NETLINK_TEST_WATCH_LAG_MS")) : 0;
    if (lag_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(lag_ms));
    ctx->r[2] = 0;
}

}  // namespace

void dissidia_comm_finish_started() { g_link.finish_seen = true; }

// The ad-hoc side channel's 'B' messages (net_packs.cpp owns the handler; network thread, lock held: copy only).
void dissidia_comm_on_side(const uint8_t mac[6], const uint8_t* data, size_t len) {
    if (len < 8 || data[0] != MSG) return;
    Mac m; std::memcpy(m.data(), mac, 6);
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_inbox.size() > 512) g_inbox.pop_front();
    g_inbox.emplace_back(m, std::vector<uint8_t>(data, data + len));
}


// ---- what rollback.cpp asks of the pad link ----
bool dissidia_comm_rb_pads_changed(bool clear) { const bool c = g_rb_pads_changed; if (clear) g_rb_pads_changed = false; return c; }
bool dissidia_comm_rb_mode() { return g_link.rb && g_link.state == Link::LINKED; }
uint32_t dissidia_comm_rb_floor() { return g_link.rb_floor; }
uint32_t dissidia_comm_rb_net_addr() { return g_link.net; }   // (diagnostic, rollback.cpp RESIM_TRACE)
uint32_t dissidia_comm_rb_frame() { return g_link.net ? r32(g_link.net + N_FRAME) : 0xFFFFFFFFu; }
// A late real pad differed from the prediction: the frame to re-simulate from (once).
bool dissidia_comm_rb_take(uint32_t* from) {
    if (g_link.rb_from == 0xFFFFFFFFu) return false;
    *from = g_link.rb_from;
    g_link.rb_from = 0xFFFFFFFFu;
    g_link.rb_rollbacks++;
    g_link.rb_recent.emplace_back(now_us(), g_link.frame > *from ? g_link.frame - *from : 1u);
    if (g_link.frame >= *from + 6) ge_draw_net_icon(0, 1500, true);   // a correction of 6+ frames (200 ms) shows: the lag spike icon too
    return true;
}
// A hard HLE call (file IO, kernel objects) inside the pass of `frame`: wait, on the game thread, until the other copy's real pads up to and including this frame are in (the handler runs on the same
// thread, so the network can be drained here). 0 = they were already in, 1 = waited, 2 = they are in and a guessed pad of frame <= `frame` was wrong (the frame is poisoned: its own input is
// already in the simulation), -1 = timed out.
int dissidia_comm_rb_confirm(uint32_t frame, int timeout_ms) {
    if (!g_link.rb || g_link.state != Link::LINKED) return 0;
    drain(); rb_floor_update();
    if (g_link.rb_floor > frame) return g_link.rb_from != 0xFFFFFFFFu && g_link.rb_from <= frame ? 2 : 0;
    const int64_t t0 = now_us();
    for (;;) {
        if (!drain()) return -1;
        rb_floor_update();
        if (g_link.rb_floor > frame) break;
        if (now_us() - t0 > static_cast<int64_t>(timeout_ms) * 1000) return -1;
        if (now_us() - g_link.sent_us > 8000) send(K_PADS);
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    return g_link.rb_from != 0xFFFFFFFFu && g_link.rb_from <= frame ? 2 : 1;
}
// Re-simulating a frame: both pads of the frame (the other's real pad if it is here by now) and the net counters, as the handler leaves them.
void dissidia_comm_rb_resim_pre(uint32_t frame) {
    const bool real = g_link.theirs.count(frame) != 0;
    const Pad remote = real ? g_link.theirs[frame] : rb_predict(frame);
    auto old = g_link.used.find(frame);
    if (old == g_link.used.end() || old->second.pad.buttons != remote.buttons || old->second.pad.lx != remote.lx || old->second.pad.ly != remote.ly) g_rb_pads_changed = true;
    g_link.used[frame] = {remote, real};
    inject(g_link.local, rb_own_pad(frame));
    inject(1 - g_link.local, remote);
    test_ko(frame, true); test_exfull(frame); test_hpfloor(frame); test_summon(frame); test_crystal_stop(frame);
    if (g_link.local == 0) padlog('r', frame, rb_own_pad(frame), remote); else padlog('r', frame, remote, rb_own_pad(frame));
    dissidia_netplay_frame_delivered_rb(frame + 1);   // (before the pass: the emitters run inside it)
    g_link.rb_frames++;
}
void dissidia_comm_rb_resim_post(uint32_t frame) {
    dissidia_netplay_frame_delivered_rb(frame + 1);
    w32(g_link.net + N_FRAME, frame + 1);
    w32(g_link.net + N_SAMPLED, frame + 1);
    w32(g_link.net + N_PEER_CONFIRMED, frame);
}
// the battle's network state for the log
void dissidia_comm_rb_stats(uint64_t* rollbacks, uint64_t* frames, uint64_t* predicted) { *rollbacks = g_link.rb_rollbacks; *frames = g_link.rb_frames; *predicted = g_link.rb_predicted; }

// ---- resync (rollback.cpp): the second fighter asks for the memory that differs, the first one's version wins ----
bool dissidia_comm_rs_take(uint32_t* id) {   // the second fighter's pending request (a frame, + a flag for a learning pass), once
    if (g_link.rs_frame == 0xFFFFFFFFu) return false;
    if ((g_link.rs_frame & 0x7FFFFFFFu) + 2 >= g_link.frame) return false;   // (not yet: the undo record of the frame after it must be done here and on the host)
    *id = g_link.rs_frame;
    g_link.rs_frame = 0xFFFFFFFFu;
    g_link.rs_busy = true;
    return true;
}
bool dissidia_comm_rs_host() { return g_link.local == 0; }
// The copies are known to be split: the newest compared check differed (rs_attempts is reset by an agreeing one) or a resync is due or running.
bool dissidia_comm_rs_theirs(uint32_t f, uint32_t* hash, std::vector<uint32_t>* vals) {
    auto h = g_rs_theirs_hash.find(f); if (h == g_rs_theirs_hash.end()) return false;
    *hash = h->second; auto v = g_rs_theirs_vals.find(f); if (v != g_rs_theirs_vals.end()) *vals = v->second; else vals->clear();
    return true;
}
bool dissidia_comm_rs_split() { return g_link.rs_attempts > 0 || g_link.rs_frame != 0xFFFFFFFFu || g_link.rs_busy; }
// player_models.cpp: this copy's fighter (0 / 1) from the game's own net object, readable while the battle loads (before begin()); -1 when there
// is no session net or this copy watches (role 1).
int dissidia_comm_local_side() {
    const uint32_t ses = r32(SESSION);
    if (ses < 0x08800000u || ses >= 0x0A000000u) return -1;
    const uint32_t net = ses + 0x10D8u;
    if (r32(net + N_ROLE) != 0) return -1;
    return static_cast<int>(r32(net + N_LOCAL) & 1u);
}
void dissidia_comm_rs_request(uint32_t frame) { if (g_link.local == 1 && g_link.rs_frame == 0xFFFFFFFFu && !g_link.rs_busy) g_link.rs_frame = frame; }   // test / learning passes
void dissidia_comm_rs_send(const uint8_t* data, size_t len) {
    std::vector<uint8_t> b = header(K_RS);
    b.insert(b.end(), data, data + len);
    if (g_link.peer_known) psp_adhoc_side_send(g_link.peer.data(), b.data(), b.size());
}
bool dissidia_comm_rs_poll(std::vector<uint8_t>* out) {   // the next resync message (drains the network first)
    if (g_link.rs_in.empty()) drain();
    if (g_link.rs_in.empty()) return false;
    *out = std::move(g_link.rs_in.front());
    g_link.rs_in.pop_front();
    return true;
}
// A resync ended (ok or given up). frame 0xFFFFFFFF: nothing changed (learning pass, failure, nothing to patch): the pending check values stay.
void dissidia_comm_rs_finish(uint32_t frame, bool ok) {
    g_link.rs_busy = false;
    g_link.rs_frame = 0xFFFFFFFFu;
    g_link.rs_next_us = now_us() + (frame != 0xFFFFFFFFu ? 1500000 : ok ? 0 : 4000000);   // (a learning pass or "nothing to patch" changes nothing: no wait)
    if (frame == 0xFFFFFFFFu) return;
    g_link.rs_attempts = 0;   // (the values of the next differing check are logged again)
    g_link.my_checks.clear(); g_link.their_checks.clear(); g_link.full_mine.clear(); g_link.full_theirs.clear();
    g_link.rb_hash_next = frame + 1;
}

// Whether this copy's battle runs on the link (input.cpp: injected sticks are then left as sent, with fixed constants).
bool dissidia_comm_link_active() { return g_link.state == Link::LINKED || g_link.state == Link::ANNOUNCING; }

// Called on drawn-only frames (framerate.cpp, 30 Hz logic): a press shorter than a logic frame still reaches the next sample.
void dissidia_comm_note_pad() {
    if (!dissidia_comm_link_active() || g_link.watcher) return;
    uint32_t buttons = 0, analog = 0;
    psp_ctrl_sample_now(&buttons, &analog);
    g_link.latched |= buttons;
}

void dissidia_comm_battle_install(uint8_t* rdram) {
    g_ram = rdram;
    const char* e = std::getenv("PSPRECOMP_NET_LINK");
    if (e && e[0] == '0') { std::fprintf(stderr, "[NETLINK] off: online battles use the game's own exchange\n"); return; }
    if ((e = std::getenv("PSPRECOMP_ROLLBACK_CORRUPT_PAD"))) g_corrupt_frame = static_cast<uint32_t>(std::atoi(e));
    g_rb_enabled = (e = std::getenv("PSPRECOMP_ROLLBACK")) && e[0] != '0';   // PSPRECOMP_ROLLBACK=1 = rollback (the settings set it, on by default since 11 Dec), else the delay-only pad link
    if ((e = std::getenv("PSPRECOMP_ROLLBACK_MAX"))) g_rb_max = static_cast<uint32_t>(std::min(30, std::max(1, std::atoi(e))));
    if ((e = std::getenv("PSPRECOMP_ROLLBACK_INTRO_DELAY"))) g_rb_intro_delay = static_cast<uint32_t>(std::min(8, std::max(0, std::atoi(e))));
    if ((e = std::getenv("PSPRECOMP_ROLLBACK_DELAY"))) g_rb_delay = static_cast<uint32_t>(std::min(8, std::max(0, std::atoi(e))));
    g_log = (e = std::getenv("PSPRECOMP_NET_LINK_LOG")) && e[0] && e[0] != '0';
    g_delay = static_cast<uint32_t>(psp_netplay_input_delay());   // the one network delay (env / Settings), read again at every battle start
    if ((e = std::getenv("PSPRECOMP_NET_LINK_DROP"))) g_drop = static_cast<uint32_t>(std::min(90, std::max(0, std::atoi(e))));
    g_orig = psp_dispatch_probe_lookup(HANDLER);
    g_orig_watch = psp_dispatch_probe_lookup(WATCH_HANDLER);
    g_check = psp_dispatch_probe_lookup(CHECK_STEP);
    if (!g_orig || !g_orig_watch || !g_check) { std::fprintf(stderr, "[NETLINK] NOT installed\n"); return; }
    psp_dispatch_register(HANDLER, handler_hook);
    psp_dispatch_register(WATCH_HANDLER, watch_hook);
    psp_netplay_set_rollback(g_rb_enabled);
    std::fprintf(stderr, "[NETLINK] online battles on our pad link (%s; the effective input delay is logged at each battle start)\n",
                 g_rb_enabled ? "rollback for 1-on-1 fights: no input delay" : "lock-step with the Network Delay setting");
}
