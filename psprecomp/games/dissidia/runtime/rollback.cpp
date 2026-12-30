// games/dissidia/runtime/rollback.cpp - GGPO-style rollback netcode for online 1-on-1 battles (PSPRECOMP_ROLLBACK=1).
// See docs/multiplayer.md "Rollback".
//
// PSPRECOMP_ROLLBACK_PROBE=1 (diagnostic): per frame of the game's frame loop (FUN_088EC010), which guest memory changed outside
// and inside the loop, as 4 KB pages / bytes, and which 64 KB blocks keep changing.
#include "psp_game_module.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "psp_runtime.h"
#include "hle/psp_hle.h"
#include "recomp.h"
#include "psp_ge_draw.h"
#include "psp_mem_report.h"
#include "rb_tables.h"

#include <algorithm>
#include <utility>
#include <atomic>
#include <memory>
#include <thread>
#include <functional>
#if defined(__GLIBC__) || defined(__APPLE__)   // backtraces for the watchdog (not on Android API < 33 or Windows)
#define PSPRECOMP_HAVE_BACKTRACE 1
#endif
#ifdef PSPRECOMP_HAVE_BACKTRACE
#include <csignal>
#include <execinfo.h>
#include <pthread.h>
#include <unistd.h>
#endif
#ifndef _WIN32
#include <sys/stat.h>   // mkdir for PSPRECOMP_ROLLBACK_HOLDREC (Android too)
#include <unistd.h>
#else
#include <process.h>   // getpid
#endif
#include <chrono>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <array>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "psp_scheduler.h"
const std::vector<std::pair<uint32_t, uint32_t>>& dissidia_model_rb_blocks();   // hooks_models.cpp
uint32_t dissidia_model_fxsys_block(uint32_t* size);
uint32_t dissidia_model_fxengine_block(uint32_t* size);   // hooks_models.cpp
uint32_t dissidia_fxpool_handles(uint32_t* size);   // netplay.cpp
uint32_t dissidia_fxpool_records(uint32_t* size);
uint32_t dissidia_fx_handles(uint32_t* n);   // netplay.cpp: the effect handles, 0x280 bytes each
void ge_draw_record_frames(int n, const char* dir);   // psp_ge_draw.cpp (the HOLDREC diagnostic)
void dissidia_orb_digest(uint32_t frame, char kind);
void dissidia_orb_pass_end(uint32_t frame, char kind);   // tagteam_net.cpp (PSPRECOMP_ORBDIG=2)
void dissidia_orb_first(uint32_t frame, uint64_t orb);   // tagteam_net.cpp (PSPRECOMP_ORBDIG: [ORBFIRST] after a live first pass)
uint64_t dissidia_orb_hash();   // tagteam_net.cpp (PSPRECOMP_ORBDIG: the spheres, kept per frame record)   // tagteam_net.cpp (PSPRECOMP_ORBDIG)

bool dissidia_fight_logic_frame();
void dissidia_step_run_between(uint8_t* rdram, recomp_context* ctx);   // framerate.cpp
float dissidia_battle_age();   // framerate.cpp: ticks since the battle started running
void dissidia_battle_age_set(float a);   // framerate.cpp
int dissidia_l30_pass_bits();   // framerate.cpp: 1 the fighters step (battle_running), 2 30 Hz logic on, 4 this pass is its gameplay frame
bool dissidia_rbj_journal(bool on);   // rb_journal.cpp: the write journal (exact undo records)
extern void (*g_ge_garbage_probe)(uint32_t call_target);
extern uint32_t g_mem_watch_tag;   // runtime psp_dispatch.cpp (diagnostic frame tag)
bool g_rb_tex_event = false;   // hooks_models.cpp: a re-simulated pass called the texture heap (diagnostic PSPRECOMP_ROLLBACK_TEXSWAP_DUMP)
void dissidia_rbj_take(uint32_t lo, uint32_t hi, std::vector<uint32_t>* game, std::vector<uint32_t>* task, std::vector<uint32_t>* live, std::vector<uint32_t>* draw, std::vector<uint32_t>* other);
bool dissidia_rbj_live_task(uint32_t fn);
uint32_t dissidia_camera_manager();   // camera.cpp
int dissidia_tagteam_fighters(uint32_t* out, int max);   // tagteam.cpp: every fighter of a tag battle (0 otherwise)
void dissidia_rumble_resim(uint32_t frame);              // rumble.cpp: a re-simulated frame's vibration events
uint32_t dissidia_comm_rb_settled(); uint32_t dissidia_ttrb_settled();   // frames below this are never re-simulated
bool dissidia_step_pending_run(uint8_t* rdram, bool drop);   // framerate.cpp: the step call deferred out of a drawn-only pass (true = it ran now)
uint64_t dissidia_ui_live_calls();                        // framerate.cpp: live UI updates so far
void dissidia_ui_run_between(uint8_t* rdram, recomp_context* ctx);   // framerate.cpp
uint64_t dissidia_step_live_calls();                      // framerate.cpp: live (not re-simulated) calls of the step task so far
void dissidia_step_resim(uint8_t* rdram);                   // framerate.cpp: that call again, at the start of a re-simulated pass whose live pass ran it first
bool dissidia_fight_on();
bool dissidia_comm_rs_take(uint32_t* id);                      // comm_battle.cpp: resync (the second fighter's request, once)
bool dissidia_comm_rs_host();
bool dissidia_comm_rs_split();
uint32_t dissidia_ttrb_noguess_frame();
bool dissidia_ttrb_guessable(uint32_t a, uint32_t b);
bool dissidia_ttrb_rs_mismatch(); bool dissidia_ttrb_rs_split();
void dissidia_comm_rs_request(uint32_t frame);
void dissidia_comm_rs_send(const uint8_t* data, size_t len);
bool dissidia_comm_rs_poll(std::vector<uint8_t>* out);
void dissidia_comm_rs_finish(uint32_t frame, bool ok);
extern std::atomic<uint64_t> g_psp_io_activity;   // hle/psp_hle_io.cpp
extern std::atomic<uint64_t> g_psp_io_game_activity;
extern std::atomic<size_t> g_psp_io_game_tid;
void psp_io_take_game_ranges(std::vector<std::pair<uint32_t, uint32_t>>* out);
bool dissidia_comm_rb_pads_changed(bool clear);
bool dissidia_comm_rb_mode();                                  // comm_battle.cpp
int psp_thread_stack_tops(uint32_t* out, int max);   // runtime psp_scheduler.cpp: the threads' initial stack pointers
uint32_t dissidia_netplay_ls_frame();                          // netplay.cpp: the lock-step frame being delivered (re-simulation: set before the pass)
uint32_t dissidia_comm_rb_frame();
uint32_t dissidia_comm_rb_net_addr();
uint32_t dissidia_comm_rb_floor();                              // comm_battle.cpp: first frame whose real remote pad is missing
bool dissidia_comm_rb_take(uint32_t* from);
void dissidia_comm_rb_resim_pre(uint32_t frame);
void dissidia_comm_rb_resim_post(uint32_t frame);
void dissidia_comm_rb_stats(uint64_t* rollbacks, uint64_t* frames, uint64_t* predicted);
// The tag team's N-stream provider (tagteam_net.cpp); the engine below talks to one provider at a time (the pad link's or this one).
bool dissidia_ttrb_mode();
bool dissidia_ttrb_coming();
uint32_t dissidia_ttrb_frame();
bool dissidia_tagteam_mid_finish();   // tagteam.cpp: the battle is in the finish phase of a mid-battle KO (the fight goes on after it)
bool dissidia_ttrb_take(uint32_t* from);
bool dissidia_ttrb_pads_changed(bool clear);
void dissidia_ttrb_resim_begin();
void dissidia_ttrb_resim_pre(recomp_context* ctx, uint32_t frame);
void dissidia_ttrb_resim_post(uint32_t frame);
void dissidia_ttrb_resim_end();
void dissidia_ttrb_stats(uint64_t* rollbacks, uint64_t* frames, uint64_t* predicted);
bool dissidia_ttrb_rs_take(uint32_t* id);            // a non-host's pending request (once)
bool dissidia_ttrb_rs_host();
void dissidia_ttrb_rs_request(uint32_t frame);
void dissidia_ttrb_rs_send(const uint8_t* to, const uint8_t* data, size_t len);   // to = nullptr: the host (every other player; only the host answers)
bool dissidia_ttrb_rs_poll(std::vector<uint8_t>* out, uint8_t from[6]);
void dissidia_ttrb_rs_finish(uint32_t frame, bool ok);
uint32_t dissidia_ttrb_unsaved_sig();                          // the part of it that a restore does not put back
uint32_t dissidia_ttrb_sig();                                  // tag team host-side state that changes at discrete events (extras, KO flow, call-ins)
void dissidia_lockhold_host_save(std::vector<uint8_t>* out);   // lockhold.cpp
void dissidia_lockhold_host_load(const uint8_t* p, size_t n);
unsigned dissidia_tagteam_rb_host_where(size_t off, size_t* tail, int* nth);   // tagteam.cpp (STARTDIFF diagnostic)
void dissidia_ttrb_host_save(std::vector<uint8_t>* out);       // host-side scalars the tag machinery advances per frame (restored for a re-simulated frame)
void dissidia_ttrb_host_load(const std::vector<uint8_t>& in);
int dissidia_state_values(uint32_t* v, int max);   // netplay.cpp
int dissidia_tagteam_extra_actors(uint32_t* out, uint32_t* flags, int max = 4);   // tagteam.cpp
uint32_t dissidia_tt_chase_words();
int dissidia_tagteam_chase_ranges(uint32_t out[14]);   // tagteam.cpp
const char* dissidia_state_name(int i);
bool dissidia_comm_rs_theirs(uint32_t f, uint32_t* hash, std::vector<uint32_t>* vals);
uint32_t dissidia_netsync_viewer_mask(uint32_t off);   // netplay.cpp
bool dissidia_netsync_camctl_on();   // netplay.cpp: the fighters' camera controllers are checked state
int dissidia_state_max();

extern std::atomic<uint32_t> g_ge_restore_epoch;   // psp_render_queue.cpp
void dissidia_cam_note_rollback();   // camera.cpp
extern std::atomic<bool> g_ge_resim;
extern std::atomic<uint32_t> g_ge_stale_seq;   // psp_render_queue.cpp: the interrupted frame's list (built before the rollback) runs for its state only
bool dissidia_list_handed();   // framerate.cpp: the finished list went out at the frame end (the one the game sends next is the last re-simulated frame's)
// At 30 fps the lists have no number (0): only marked when the interrupted frame's own list is already drawn, else a picture would be lost with every rollback.
static uint32_t stale_list_seq() { const uint32_t q = ge_interp_current_tag().seq; return q || dissidia_list_handed() ? q + 1u : 0u; }
int render_queue_wait_caught_up(int timeout_ms);
double render_queue_idle_ms();
int dissidia_comm_rb_confirm(uint32_t frame, int timeout_ms);   // comm_battle.cpp: 0 = already confirmed, 1 = waited, 2 = confirmed but a guess was wrong, -1 = timed out
void psp_hle_gamelog_take(std::vector<std::pair<const char*, uint32_t>>* out);   // hle/psp_hle_dispatch.cpp (PSPRECOMP_ROLLBACK_HLELOG)
void psp_hle_set_call_hook(void (*fn)(const char*, uint8_t*, recomp_context*));
void psp_ge_take_tex_ranges(std::vector<std::pair<uint32_t, uint32_t>>* out);   // psp_render_queue.cpp: texture source memory
void psp_ge_take_list_ranges(std::vector<std::pair<uint32_t, uint32_t>>* out);   // psp_render_queue.cpp: memory the GE read display-list commands from   // runtime: every queued GE list is finished or stalled at its stall address

uint8_t* psp_rmap_set(uint8_t* map);   // runtime psp_memory.cpp (diagnostic read map: only a read-marking recomp.h fills it)
void psp_rwatch_dump(const char* why);   // (its read watch, PSPRECOMP_RWATCH)
bool dissidia_rbj_line_marked(uint32_t line);   // rb_journal.cpp (stale GE-list lines, rb::ge_stale_line)
extern bool (*g_ge_stale_line)(uint32_t pc);   // psp_ge.cpp
extern void (*g_ge_stale_test)(uint32_t addr, int op);
void psp_mem_watch_set(uint32_t addr);   // runtime psp_dispatch.cpp (diagnostic watch)
namespace chainchk { void check(const char* where, uint32_t frame); void hang(); void taskpool(); void install_taskfree(); }   // (diagnostic, below)
void dissidia_heapcheck_one(const uint8_t* rdram, const char* when);
void render_queue_dump(const char* why);   // psp_render_queue.cpp (diagnostic PSPRECOMP_ROLLBACK_GEQ_DUMP)   // hooks_models.cpp (PSPRECOMP_HEAPCHECK_ONE)
void dissidia_netplay_ring_capture(uint32_t frame);   // netplay.cpp (WIDE): raw words after a frame's pass, for the dump of a mismatch
void dissidia_fxlist_check(const char* where);   // (netplay.cpp, diagnostic)
namespace {

constexpr uint32_t RUNNER = 0x0888245Cu;      // the task-list runner FUN_0888245C(list, mask, value)
constexpr uint32_t ROOT_LIST = 0x08C13B40u;   // the root list: one pass per game frame (timers, net, pad, scene, frame end)
constexpr uint32_t RAM_LO = 0x00800000u, RAM_HI = 0x04000000u;   // offsets of the guest user RAM that is scanned (0x08800000 .. 0x0C000000)
constexpr uint32_t PAGE = 4096;

uint8_t* g_ram = nullptr;
uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
bool is_ptr_word(uint32_t w) { return w >= 0x08800000u && w < PSP_XHI_END; }
void w32(uint32_t a, uint32_t v) { std::memcpy(g_ram + psp_off(a), &v, 4); }
FuncPtr g_orig_pump = nullptr;
int g_probe = 0;
std::vector<uint8_t> g_shadow;

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Diff { uint32_t pages = 0; uint64_t bytes = 0; };

// Compare the live RAM with the shadow; update the shadow. Fills per-64KB-block change counts.
std::map<uint32_t, uint32_t>* g_words = nullptr;   // when set: every changed word (4 B) address counted
Diff scan(std::map<uint32_t, uint32_t>* blocks, std::map<uint32_t, uint64_t>* bytes_by_block) {
    Diff d;
    for (uint32_t off = RAM_LO; off < RAM_HI; off += PAGE) {
        const uint8_t* a = g_ram + off;
        uint8_t* b = g_shadow.data() + (off - RAM_LO);
        if (std::memcmp(a, b, PAGE) == 0) continue;
        d.pages++;
        uint32_t nb = 0;
        for (uint32_t i = 0; i < PAGE; i += 8) {
            uint64_t x, y;
            std::memcpy(&x, a + i, 8); std::memcpy(&y, b + i, 8);
            if (x != y) { uint64_t m = x ^ y; for (int k = 0; k < 8; k++) nb += ((m >> (8 * k)) & 0xFF) != 0; }
        }
        d.bytes += nb;
        if (g_words) for (uint32_t i = 0; i < PAGE; i += 4) if (std::memcmp(a + i, b + i, 4)) (*g_words)[0x08000000u + off + i]++;
        if (blocks) (*blocks)[off >> 16]++;
        if (bytes_by_block) (*bytes_by_block)[off >> 16] += nb;
        std::memcpy(b, a, PAGE);
    }
    return d;
}

struct Acc { uint64_t frames = 0, pages = 0, bytes = 0, maxpages = 0, maxbytes = 0; double ms = 0; };
void add(Acc& a, const Diff& d, double ms) {
    a.frames++; a.pages += d.pages; a.bytes += d.bytes; a.maxpages = std::max<uint64_t>(a.maxpages, d.pages); a.maxbytes = std::max<uint64_t>(a.maxbytes, d.bytes); a.ms += ms;
}
void print(const char* what, const Acc& a) {
    if (!a.frames) return;
    std::fprintf(stderr, "[RBPROBE] %-7s frames %llu: pages avg %.1f max %llu, bytes avg %.0f max %llu, scan %.2f ms\n", what, (unsigned long long)a.frames,
                 (double)a.pages / a.frames, (unsigned long long)a.maxpages, (double)a.bytes / a.frames, (unsigned long long)a.maxbytes, a.ms / a.frames);
}

void pump_probe(uint8_t* rdram, recomp_context* ctx) {
    if (static_cast<uint32_t>(ctx->r[4]) != ROOT_LIST || ctx->r[5] != 1 || ctx->r[6] != 1) { g_orig_pump(rdram, ctx); return; }
    static Acc outside, inside_logic, inside_drawn;
    static std::map<uint32_t, uint32_t> blk_out, blk_in;
    static std::map<uint32_t, uint64_t> by_out, by_in;
    static uint64_t n = 0, started = 0;
    static std::map<uint32_t, uint32_t> words_out;
    if (!dissidia_fight_on()) { static uint64_t idle = 0; if (++idle % 600 == 0) std::fprintf(stderr, "[RBPROBE] idle pump %llu\n", (unsigned long long)idle); g_orig_pump(rdram, ctx); started = 0; return; }
    const bool logic = dissidia_fight_logic_frame();
    if (g_shadow.empty()) { g_shadow.assign(RAM_HI - RAM_LO, 0); }
    double t = now_ms();
    if (!started) { scan(nullptr, nullptr); started = 1; blk_out.clear(); blk_in.clear(); by_out.clear(); by_in.clear(); outside = inside_logic = inside_drawn = Acc{}; n = 0; }
    else { g_words = &words_out; Diff d = scan(&blk_out, &by_out); g_words = nullptr; add(outside, d, now_ms() - t); }
    g_orig_pump(rdram, ctx);
    t = now_ms();
    Diff d = scan(logic ? &blk_in : nullptr, logic ? &by_in : nullptr);
    add(logic ? inside_logic : inside_drawn, d, now_ms() - t);
    if (++n % 150 == 0) {
        print("outside", outside); print("in-logic", inside_logic); print("in-drawn", inside_drawn);
        std::fprintf(stderr, "[RBPROBE] blocks (64 KB) changed: inside logic frames / outside, [addr count avg_bytes]\n");
        for (auto& [b, c] : blk_in) std::fprintf(stderr, "[RBPROBE]   in  %08X x%u (%.0f B/frame)\n", 0x08000000u + (b << 16), c, (double)by_in[b] / std::max<uint64_t>(1, inside_logic.frames));
        for (auto& [b, c] : blk_out) std::fprintf(stderr, "[RBPROBE]   out %08X x%u (%.0f B/frame)\n", 0x08000000u + (b << 16), c, (double)by_out[b] / std::max<uint64_t>(1, outside.frames));
        { std::vector<std::pair<uint32_t, uint32_t>> v(words_out.begin(), words_out.end()); std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second > y.second; }); for (size_t i = 0; i < v.size() && i < 40; i++) std::fprintf(stderr, "[RBPROBE]   outword %08X x%u\n", v[i].first, v[i].second); std::fprintf(stderr, "[RBPROBE]   outside distinct words %zu\n", v.size()); words_out.clear(); }
        outside = inside_logic = inside_drawn = Acc{}; blk_in.clear(); blk_out.clear(); by_in.clear(); by_out.clear();
    }
}


// ---- probe 3: is a re-simulation of a root pass deterministic? ----
// Full copies of the tracked regions at the start of every logic pass; every PSPRECOMP_ROLLBACK_PROBE_EVERY passes the last D passes are
// run again from the copy (pad input unchanged, no input from outside) and the fighters' state values and the memory are compared with
// what the real passes left.
constexpr uint32_t R_LO[2] = {0x00800000u, 0x04800000u}, R_HI[2] = {0x03E00000u, 0x08000000u};   // user RAM and the high RAM (model pool, sound heap); not the stacks, not VRAM
struct Snap { uint64_t frame = 0; std::vector<uint8_t> mem; std::vector<uint32_t> vals; std::vector<uint8_t> stack; uint32_t sp = 0; };
constexpr uint32_t STACK_WIN = 0x8000;
constexpr int RING = 6;
Snap g_ring[RING];
std::vector<uint32_t> g_after[RING];   // state values after the pass of ring slot
bool g_resim = false;
uint64_t g_cnt = 0;
std::vector<uint32_t> g_excl = {0x08883EE8u, 0x08875540u};
std::vector<uint32_t> g_only;   // PSPRECOMP_ROLLBACK_ONLY=<fn>,...: bisect: only these root tasks run in a resim

void copy_regions(std::vector<uint8_t>& m) {
    size_t n = 0; for (int r = 0; r < 2; r++) n += R_HI[r] - R_LO[r];
    m.resize(n); size_t at = 0;
    for (int r = 0; r < 2; r++) { std::memcpy(m.data() + at, g_ram + R_LO[r], R_HI[r] - R_LO[r]); at += R_HI[r] - R_LO[r]; }
}
void put_regions(const std::vector<uint8_t>& m) {
    size_t at = 0;
    for (int r = 0; r < 2; r++) { std::memcpy(g_ram + R_LO[r], m.data() + at, R_HI[r] - R_LO[r]); at += R_HI[r] - R_LO[r]; }
}
std::vector<uint32_t> state_vals() { std::vector<uint32_t> v(dissidia_state_max()); int n = dissidia_state_values(v.data(), (int)v.size()); v.resize(n); return v; }

// Report where the live memory differs from `m`.
void diff_report(const char* what, const std::vector<uint8_t>& m) {
    size_t at = 0; uint64_t total = 0; std::map<uint32_t, uint64_t> blk; std::vector<std::pair<uint64_t, uint32_t>> runs;
    for (int r = 0; r < 2; r++) {
        const uint32_t n = R_HI[r] - R_LO[r];
        for (uint32_t o = 0; o < n;) {
            if (g_ram[R_LO[r] + o] == m[at + o]) { o++; continue; }
            uint32_t b = o, last = o;
            for (; o < n && o - last < 16; o++) if (g_ram[R_LO[r] + o] != m[at + o]) last = o;
            uint32_t cnt = 0; for (uint32_t k = b; k <= last; k++) cnt += g_ram[R_LO[r] + k] != m[at + k];
            total += cnt; blk[(R_LO[r] + b) >> 16] += cnt; runs.push_back({cnt, 0x08000000u + R_LO[r] + b});
            o = last + 1;
        }
        at += n;
    }
    std::fprintf(stderr, "[RBPROBE] %s: %llu bytes differ in %zu runs\n", what, (unsigned long long)total, runs.size());
    for (auto& [b, c] : blk) std::fprintf(stderr, "[RBPROBE]   block %08X: %llu bytes\n", 0x08000000u + (b << 16), (unsigned long long)c);
    std::sort(runs.begin(), runs.end(), [](auto& x, auto& y) { return x.first > y.first; });
    for (size_t i = 0; i < runs.size() && i < 25; i++) std::fprintf(stderr, "[RBPROBE]   run %08X (%llu B)\n", runs[i].second, (unsigned long long)runs[i].first);
}
int vals_diff(const char* what, const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    int bad = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); i++) if (a[i] != b[i]) { if (bad++ < 6) std::fprintf(stderr, "[RBPROBE]   %s: %s %08X vs %08X\n", what, dissidia_state_name((int)i), a[i], b[i]); }
    return bad;
}

void run_root(uint8_t* rdram, recomp_context* ctx, bool filtered) {
    recomp_context saved = *ctx;
    std::vector<std::pair<uint32_t, uint32_t>> flags;
    if (filtered) {
        uint32_t t = r32(ROOT_LIST + 4u);
        for (int i = 0; i < 100 && t >= 0x08800000u && t < 0x0A000000u; i++, t = r32(t + 52u))
            { bool x = false; for (uint32_t f : g_excl) x |= r32(t) == f; if (!g_only.empty()) { x = true; for (uint32_t f : g_only) if (r32(t) == f) x = false; } if (x) { flags.push_back({t, r32(t + 40u)}); w32(t + 40u, 0u); } }
    }
    g_orig_pump(rdram, ctx);
    for (auto& f : flags) w32(f.first + 40u, f.second);
    *ctx = saved;
}

void probe3(uint8_t* rdram, recomp_context* ctx) {
    static const int depth = ENV_HOT("PSPRECOMP_ROLLBACK_PROBE_DEPTH") ? std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_PROBE_DEPTH")) : 4;
    static const int every = ENV_HOT("PSPRECOMP_ROLLBACK_PROBE_EVERY") ? std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_PROBE_EVERY")) : 60;
    static bool once = [] { if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_EXCL")) { g_excl.clear(); for (const char* q = e; *q;) { g_excl.push_back((uint32_t)std::strtoul(q, nullptr, 16)); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } } return true; }();
    (void)once;
    static bool once2 = [] { if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_ONLY")) { for (const char* q = e; *q;) { g_only.push_back((uint32_t)std::strtoul(q, nullptr, 16)); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } } return true; }();
    (void)once2;
    static std::vector<uint32_t> only2 = [] { std::vector<uint32_t> v; if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_ONLY2")) for (const char* q = e; *q;) { v.push_back((uint32_t)std::strtoul(q, nullptr, 16)); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } return v; }();
    if (g_resim && !only2.empty() && ctx->r[5] == 1 && ctx->r[6] == 1 && static_cast<uint32_t>(ctx->r[4]) != ROOT_LIST) {
        const uint32_t list = static_cast<uint32_t>(ctx->r[4]);
        bool scene = false; uint32_t t = r32(list + 4u);
        for (int i = 0; i < 100 && t >= 0x08800000u && t < 0x0A000000u; i++, t = r32(t + 52u)) if (r32(t) == 0x08841798u) scene = true;
        if (scene) {
            std::vector<std::pair<uint32_t, uint32_t>> fl; t = r32(list + 4u);
            for (int i = 0; i < 100 && t >= 0x08800000u && t < 0x0A000000u; i++, t = r32(t + 52u)) { bool keep = false; for (uint32_t f : only2) keep |= r32(t) == f; if (!keep) { fl.push_back({t, r32(t + 40u)}); w32(t + 40u, 0u); } }
            g_orig_pump(rdram, ctx);
            for (auto& f : fl) w32(f.first + 40u, f.second);
            return;
        }
    }
    if (static_cast<uint32_t>(ctx->r[4]) != ROOT_LIST || ctx->r[5] != 1 || ctx->r[6] != 1 || g_resim || !dissidia_fight_logic_frame()) { g_orig_pump(rdram, ctx); return; }
    const uint64_t n = ++g_cnt;
    static std::vector<uint8_t> outer;   // PSPRECOMP_ROLLBACK_OUTER=1: which memory outside the tracked regions a real pass writes
    static const bool outer_on = ENV_HOT("PSPRECOMP_ROLLBACK_OUTER") != nullptr;
    auto outer_cmp = [&](bool report) {
        const uint32_t segs[3][2] = {{0x00000000u, 0x00800000u}, {0x03E00000u, 0x08000000u}, {0, 0}};
        if (outer.empty()) outer.assign(0x08000000u, 0);
        std::map<uint32_t, uint32_t> blk; uint64_t tot = 0;
        for (int i = 0; i < 2; i++) for (uint32_t o = segs[i][0]; o < segs[i][1]; o += 8) { if (std::memcmp(g_ram + o, outer.data() + o, 8)) { blk[o >> 12] += 8; tot += 8; std::memcpy(outer.data() + o, g_ram + o, 8); } }
        if (report && tot) { std::fprintf(stderr, "[RBPROBE] outer: %llu bytes changed in the pass:", (unsigned long long)tot); int k = 0; for (auto& [b, c] : blk) if (k++ < 12) std::fprintf(stderr, " %08X(%u)", (b << 12) + 0x08000000u, c); std::fprintf(stderr, "\n"); }
    };
    if (outer_on) outer_cmp(false);
    Snap& s = g_ring[n % RING];
    s.frame = n; copy_regions(s.mem); s.vals = state_vals();
    s.sp = psp_off(static_cast<uint32_t>(ctx->r[29])); s.stack.assign(g_ram + s.sp - STACK_WIN, g_ram + s.sp);
    run_root(rdram, ctx, false);
    if (outer_on && n % 30 == 0) outer_cmp(true);
    g_after[n % RING] = state_vals();
    if (n < 200 || n % every != 0) return;
    // the test: rewind to the start of pass n-depth+1, run depth passes again
    std::vector<uint8_t> now; copy_regions(now);
    const std::vector<uint32_t> vnow = g_after[n % RING];
    const uint64_t first = n - depth + 1;
    if (g_ring[first % RING].frame != first) return;
    g_resim = true;
    put_regions(g_ring[first % RING].mem);
    static const bool use_stack = !ENV_HOT("PSPRECOMP_ROLLBACK_NOSTACK");
    if (use_stack) std::memcpy(g_ram + g_ring[first % RING].sp - STACK_WIN, g_ring[first % RING].stack.data(), STACK_WIN);
    int bad = 0;
    const double t0 = now_ms();
    for (uint64_t k = first; k <= n; k++) {
        run_root(rdram, ctx, true);
        std::vector<uint32_t> v = state_vals();
        char w[48]; std::snprintf(w, sizeof w, "pass %llu", (unsigned long long)k);
        bad += vals_diff(w, v, g_after[k % RING]);
    }
    const double ms = now_ms() - t0;
    {   // a second resim from the same copy: do two resims agree with each other?
        std::vector<uint32_t> r1 = state_vals();
        std::vector<uint8_t> m1; copy_regions(m1);
        put_regions(g_ring[first % RING].mem);
        if (use_stack) std::memcpy(g_ram + g_ring[first % RING].sp - STACK_WIN, g_ring[first % RING].stack.data(), STACK_WIN);
        diff_report("sanity: restored vs copy", g_ring[first % RING].mem);
        for (uint64_t k = first; k <= n; k++) run_root(rdram, ctx, true);
        std::vector<uint32_t> r2 = state_vals();
        diff_report("resim2 memory vs resim1 memory", m1);
        std::fprintf(stderr, "[RBPROBE] second resim vs first resim: %d value(s) differ\n", vals_diff("resim2", r2, r1));
    }
    g_resim = false;
    std::fprintf(stderr, "[RBPROBE] resim of %d passes at %llu: %d state value(s) differ, %.2f ms (%.2f ms/pass)\n", depth, (unsigned long long)n, bad, ms, ms / depth);
    {   const uint32_t timer = r32(0x089D69E0u);
        float a, b, c; uint32_t x, y, z; std::memcpy(&x, &g_ring[first % RING].mem[0x089D5EACu - 0x08000000u - R_LO[0]], 4); std::memcpy(&y, &now[0x089D5EACu - 0x08000000u - R_LO[0]], 4); z = r32(0x089D5EACu);
        std::memcpy(&a, &x, 4); std::memcpy(&b, &y, 4); std::memcpy(&c, &z, 4);
        std::fprintf(stderr, "[RBPROBE] global step before %.3f real-after %.3f resim-after %.3f; timer %08X +0x18 live %08X\n", a, b, c, timer, r32(timer + 0x18u)); }
    diff_report("memory after resim vs after real pass", now);
    {   // the fighter structs word by word: before the pass / after the real pass / after the resim
        const uint32_t battle = r32(0x089D6A10u);
        for (int f = 0; f < 2; f++) {
            const uint32_t a = psp_off(r32(battle + 56 + 4 * f)); int shown = 0;
            const std::vector<uint8_t>& pre = g_ring[first % RING].mem;
            for (uint32_t o = 0; o < 0x1100 && shown < 30; o += 4) {
                uint32_t x, y, z; const size_t idx = a - R_LO[0] + o;
                std::memcpy(&x, &pre[idx], 4); std::memcpy(&y, &now[idx], 4); std::memcpy(&z, g_ram + a + o, 4);
                if (y != z) { shown++; std::fprintf(stderr, "[RBPROBE]   fighter%d +%03X: before %08X real %08X resim %08X\n", f, o, x, y, z); }
            }
        }
    }
    put_regions(now);   // go on with the real state
}


// ======================================================================================================================
// The rollback engine (PSPRECOMP_ROLLBACK=1, a 1-on-1 fight on the pad link, comm_battle.cpp).
//
// One game frame is one pass of the root task list (FUN_0888245C(0x08C13B40, 1, 1)) on the main thread. Re-running a
// pass from a restored copy of guest RAM, high RAM (model pool: skeleton poses) included, reproduces the fighters
// exactly. A re-simulation runs every root task but the live ones (without the write journal only the sim tasks and the
// UI task).
//
// Memory is tracked as differences: a shadow copy of the RAM and, per gameplay frame, an undo record of the old bytes
// of the changed 64-byte lines. Rolling back N frames applies the newest N records backwards; only changed lines are
// ever stored, and lines other threads write (audio streaming, loading) are never restored.
// ======================================================================================================================

// PSPRECOMP_ROLLBACK_WATCHDOG=1 (diagnostic, where backtraces exist): if the game thread does not enter a root pass for 3 s while a rollback battle runs, log where it is.
std::atomic<uint64_t> g_heartbeat{0};
std::atomic<int> g_phase{0};
#ifdef PSPRECOMP_HAVE_BACKTRACE
pthread_t g_main_thread;
// The guest state at the hang (the handler runs on the stuck game thread): its registers, and the chains the hangs so far were walking (GE sublist list 0x09AF719C
// next +28; the allocation-record chains of the pools at 0x089DAEE8, head +12 next +8), the first 48 nodes of each raw, no cycle detection, to see their real shape.
void wd_chain(const char* what, uint32_t head, uint32_t next_off) {
    std::fprintf(stderr, "[WATCHDOG]   %s:", what); uint32_t t = head;
    for (int i = 0; i < 48 && t >= 0x08800000u && t < 0x0A000000u; i++) { std::fprintf(stderr, " %08X", t); t = r32(t + next_off); }
    std::fprintf(stderr, " | end %08X\n", t);
}
void wd_signal(int) {
    void* a[40]; const int n = backtrace(a, 40); const char m[] = "[WATCHDOG] main thread backtrace:\n"; (void)!write(2, m, sizeof m - 1); backtrace_symbols_fd(a, n, 2);
    if (PspThread* th = psp_get_current_thread()) { const recomp_context& c = th->ctx; std::fprintf(stderr, "[WATCHDOG] guest registers:");
        for (int i = 1; i < 32; i++) std::fprintf(stderr, " r%d=%08X", i, static_cast<uint32_t>(c.r[i])); std::fprintf(stderr, "\n"); }
    if (g_ram) chainchk::hang();
}
void wd_start() {
    static bool started = false;
    if (started || !ENV_HOT("PSPRECOMP_ROLLBACK_WATCHDOG")) return;
    started = true;
    g_main_thread = pthread_self();
    std::signal(SIGUSR2, wd_signal);
    std::thread([] {
        uint64_t last = 0; int stuck = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const uint64_t h = g_heartbeat.load();
            if (h == last && h) { ++stuck; if (stuck >= 3 && stuck <= 5) { std::fprintf(stderr, "[WATCHDOG] no root pass for %d s, phase %d\n", stuck, g_phase.load()); pthread_kill(g_main_thread, SIGUSR2); } }
            else stuck = 0;
            last = h;
        }
    }).detach();
}
#else
void wd_start() {}
#endif

// ---- the provider the engine runs on: the pad link (1-on-1) or the tag team's lock-step (N streams) ----
bool P_tt() { return dissidia_ttrb_mode(); }
bool P_mode() { return dissidia_comm_rb_mode() || dissidia_ttrb_mode(); }
uint32_t P_frame() { return P_tt() ? dissidia_ttrb_frame() : dissidia_comm_rb_frame(); }
bool P_take(uint32_t* f) { return P_tt() ? dissidia_ttrb_take(f) : dissidia_comm_rb_take(f); }
bool P_pads_changed(bool c) { return P_tt() ? dissidia_ttrb_pads_changed(c) : dissidia_comm_rb_pads_changed(c); }
bool age_old() { static const bool o = ENV_HOT("PSPRECOMP_ROLLBACK_AGE_OLD") != nullptr; return o; }
float g_age_live = 0.f;
void P_resim_begin() { if (P_tt()) dissidia_ttrb_resim_begin(); else g_age_live = dissidia_battle_age(); }
void P_resim_end() {
    if (P_tt()) { dissidia_ttrb_resim_end(); return; }
    if (age_old()) return;
    const float a = dissidia_battle_age();
    if (a != g_age_live) { static int n = 0; if (n++ < 10) std::fprintf(stderr, "[ROLLBACK] battle age %.0f after the re-simulation, %.0f live: the live value is kept\n", a, g_age_live); }
    dissidia_battle_age_set(g_age_live);
}
void P_resim_pre(recomp_context* ctx, uint32_t f) { if (P_tt()) dissidia_ttrb_resim_pre(ctx, f); else dissidia_comm_rb_resim_pre(f); }
void P_resim_post(uint32_t f) { if (P_tt()) dissidia_ttrb_resim_post(f); else { dissidia_comm_rb_resim_post(f); if (!age_old()) dissidia_battle_age_set(dissidia_battle_age() + 2.0f); } dissidia_rumble_resim(f); }
void P_stats(uint64_t* a, uint64_t* b, uint64_t* c) { if (P_tt()) dissidia_ttrb_stats(a, b, c); else dissidia_comm_rb_stats(a, b, c); }
bool P_rs_take(uint32_t* f) { return P_tt() ? dissidia_ttrb_rs_take(f) : dissidia_comm_rs_take(f); }
bool P_rs_host() { return P_tt() ? dissidia_ttrb_rs_host() : dissidia_comm_rs_host(); }
bool P_rs_split() { return P_tt() ? dissidia_ttrb_rs_split() : dissidia_comm_rs_split(); }
// Resync never patches a thread's stack. 256 KB below each thread's initial stack pointer.
bool rs_stack_line(uint32_t line) {
    static std::vector<uint32_t> tops; static double t = -1e9;
    if (now_ms() - t > 1000.0) { uint32_t b[64]; const int n = psp_thread_stack_tops(b, 64); tops.assign(b, b + n); t = now_ms(); }
    const uint32_t a = 0x08000000u + line * 64u;
    for (uint32_t top : tops) { const uint32_t tp = top & 0x0FFFFFFFu; if (a < tp && a + 0x40000u >= tp) return true; }
    return false;
}
void P_rs_request(uint32_t f) { if (P_tt()) dissidia_ttrb_rs_request(f); else dissidia_comm_rs_request(f); }
void P_rs_send(const uint8_t* to, const uint8_t* d, size_t n) { if (P_tt()) dissidia_ttrb_rs_send(to, d, n); else dissidia_comm_rs_send(d, n); }
bool P_rs_poll(std::vector<uint8_t>* out, uint8_t from[6]) { if (P_tt()) return dissidia_ttrb_rs_poll(out, from); std::memset(from, 0, 6); return dissidia_comm_rs_poll(out); }
void P_rs_finish(uint32_t f, bool ok) { if (P_tt()) dissidia_ttrb_rs_finish(f, ok); else dissidia_comm_rs_finish(f, ok); }
uint32_t P_sig() { return P_tt() ? dissidia_ttrb_sig() : 0u; }
uint32_t P_unsaved_sig() { return P_tt() ? dissidia_ttrb_unsaved_sig() : 0u; }
// Host-side per-frame state: [u32 length][the tag machinery's bytes (tag team)][lockhold.cpp's hold state] The battle
// age (framerate.cpp, ticks) is host state the hooks time things on (lockhold's L hold, camera arming).
void P_host_save(std::vector<uint8_t>* o) {
    std::vector<uint8_t> tt; if (P_tt()) dissidia_ttrb_host_save(&tt);
    o->clear(); const uint32_t n = static_cast<uint32_t>(tt.size()); o->resize(4); std::memcpy(o->data(), &n, 4); o->insert(o->end(), tt.begin(), tt.end());
    const float age = dissidia_battle_age(); const size_t at = o->size(); o->resize(at + 4); std::memcpy(o->data() + at, &age, 4);
    dissidia_lockhold_host_save(o);
}
void P_host_load(const std::vector<uint8_t>& i) {
    if (i.size() < 8) return;
    uint32_t n; std::memcpy(&n, i.data(), 4); if (8 + static_cast<size_t>(n) > i.size()) return;
    if (P_tt()) dissidia_ttrb_host_load(std::vector<uint8_t>(i.begin() + 4, i.begin() + 4 + n));
    float age; std::memcpy(&age, i.data() + 4 + n, 4);
    if (!age_old()) dissidia_battle_age_set(age);
    dissidia_lockhold_host_load(i.data() + 8 + n, i.size() - 8 - n);
}

namespace nsw { extern std::vector<std::pair<uint32_t, uint32_t>> cur; void apply(const std::vector<std::pair<uint32_t, uint32_t>>& v); }   // (below: the buffer-flip task replay)
namespace rb {
// The one detector of 'the battle proper runs' for both providers (state driven, no frame counts: the intro, the pre-fight banters - more of them in tag battles - and the VS zoom are over when the
// battle object reaches phase 3; the tag provider's own gate (dissidia_tagteam_rb_gate) also requires this).
uint32_t battle_phase() { const uint32_t bs = r32(0x089D6A10u); return (bs >= 0x08800000u && bs < 0x0A000000u) ? r32(bs + 72) : 0xFFFFu; }
// The fight phase as the engine sees it: battle phase 3, or 4 while it is the finish of a tag battle's mid-battle KO
// (tagteam.cpp mid_finish: the tag KO flow puts the phase back to 3 and the fight goes on). phase 4 ended the engine
// ("battle over") in the middle of the fight; a guessed word of the KO frame could then never be re-simulated (fffa2 B:
// "cannot re-simulate from frame 6359: no undo record") and the copies split there, and tracking started from scratch
// when the phase came back.
bool fight_phase() {
    const uint32_t ph = battle_phase();
    if (ph == 3) return true;
    static const bool old = ENV_HOT("PSPRECOMP_TTRB_MIDFIN_OLD") != nullptr;
    return !old && ph == 4 && dissidia_tagteam_mid_finish();
}
// framerate.cpp's battle_running() calls the fight over when no fighter was stepped for 60 display ticks, but a summon
// cut-in lasts longer, and display ticks differ per machine, so the copies would stop tracking at different frames. A
// linked online fight in battle phase 3 is therefore the fight as long as the link says so. Each such stretch is logged
// where it starts and where the fighters step again.
bool rb_fight_on() {
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_FIGHTON_OLD") != nullptr;
    static uint64_t n = 0, held = 0; static uint32_t stretches = 0;
    if (dissidia_fight_on()) {
        if (held) { if (stretches <= 64) std::fprintf(stderr, "[ROLLBACK] frame %u: the fighters step again after %llu passes without (cut-in over)\n", P_frame(), (unsigned long long)held); held = 0; }
        return true;
    }
    if (old || !P_mode() || !fight_phase()) return false;
    ++n;
    if (held == 0) {   // PSPRECOMP_ROLLBACK_HOLDREC=<dir>: record 40 presented frames at the start of each of the first 3 holds (<dir>/<pid>_hold<k>/), to see what holds the fight
#ifndef _WIN32
        static const char* rec = ENV_HOT("PSPRECOMP_ROLLBACK_HOLDREC");
        if (rec && stretches < 3) { const std::string d = std::string(rec) + "/" + std::to_string(::getpid()) + "_hold" + std::to_string(stretches);
                                    ::mkdir(rec, 0755); ::mkdir(d.c_str(), 0755); ge_draw_record_frames(40, d.c_str()); }
#endif
    }
    if (held++ == 0 && ++stretches <= 64) std::fprintf(stderr, "[ROLLBACK] frame %u: no fighter stepped for a while (a cut-in?), the fight goes on (phase 3, linked; %llu passes so far)\n", P_frame(), (unsigned long long)n);
    return true;
}

constexpr uint32_t LINE = 64, PAGE_SHIFT = 12;
constexpr uint32_t OFF_SPAN = PSP_MEM_SIZE;   // (the 256 MB mapping: the model blocks can be in the extra region)
std::vector<uint8_t> g_lcls; std::vector<uint32_t> g_lfr, g_lundo, g_lsw, g_lsu; uint32_t g_lseq = 0;   // (g_lsw / g_lsu: sequence numbers of the last change / undo)   // (diagnostic: how / when each line's last change was found, see below)
constexpr uint32_t WARM_DEFAULT = 60;       // gameplay frames in lock step while the shared (foreign) lines are learned (2 s; PSPRECOMP_ROLLBACK_WARM)
constexpr double ACTIVE_MS = 2.0, FAR_MS = 0.4, LEARN_SCAN_MS = 3.0;   // time budgets per frame: the non-hot pages of active blocks / the rest of memory / any page while learning (PSPRECOMP_ROLLBACK_SCAN_MS scales them)
constexpr uint32_t OUTSIDE_MIN = 6;        // a line written between passes in this many learning frames and never inside one belongs to another thread
constexpr uint32_t MAX_REC = 96;           // frames of undo kept (3 s: a resync over a slow path rewinds to a check some seconds old)
constexpr uint32_t T_RESIM[3] = {0x08872F08u, 0x08865278u, 0x08864DD8u};
// The root task that runs the UI update (FUN_088D1598 -> FUN_088CED34 -> FUN_088CF550: HUD / banner animations and
// their state). Not simulation, but it writes in the gameplay pass, so it is re-run in re-simulated frames to advance
// the animations once per frame from the corrected state. PSPRECOMP_ROLLBACK_RESIM_UI=0: not re-run.
constexpr uint32_t T_UI = 0x088D1598u;
bool resim_ui() { static const bool on = !(ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_UI") && ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_UI")[0] == '0'); return on; }

constexpr uint32_t NOISE_FLAG = 0x80000000u;
template <class T> using Table = rbt::ZeroTable<T>;
constexpr size_t BIT_WORDS = OFF_SPAN / LINE / 64;   // of a table with one bit per line
Table<uint64_t> noise;   // lines that differ between the two copies by design (camera, HUD, pointers): left out of a repair
// Lines the game thread's passes wrote since the tracking began (learning included: inside_bits). A resync now patches
// a line only when one of the two copies wrote it in the fight (the host flags its lines in the hash's low bit).
Table<uint64_t> g_fwritten;
inline void fw_set(uint32_t line) { if (!g_fwritten.empty()) g_fwritten[line >> 6] |= 1ull << (line & 63); }
bool fight_written(uint32_t line);
bool noise_bit(uint32_t line) { return !noise.empty() && (noise[line >> 6] >> (line & 63) & 1); }
void set_noise(uint32_t line) { if (noise.empty()) noise.make(BIT_WORDS); noise[line >> 6] |= 1ull << (line & 63); }
// In the simulation's fixed-layout structures, learned by-design words are left alone word by word, since they share
// lines with checked state (a local-player flag at +0x1078, a view vector at +0x740..0x764, handles at
// +0x12DC..0x1E5C). Elsewhere a learned line stays out whole: word patches of heap records, whose indices and counts
// are this copy's layout, broke the game. PSPRECOMP_ROLLBACK_NOISE_LINES=1: whole lines everywhere.
std::unordered_map<uint32_t, uint16_t> noise_w;
bool noise_lines() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_NOISE_LINES") != nullptr; return v; }
uint16_t noise_words(uint32_t line) { auto it = noise_w.find(line); return it == noise_w.end() ? 0 : it->second; }
// The simulation's fixed-layout structures (docs/battle-engine): the battle object, both fighters' actors (0x12D0,
// FUN_08831320) and status blocks (+0x52C, 0x2C), the referee *(0x089D69F8) (0xBC) with its per-side modules and judges
// (referee.md: combat 0x130, 0x10, bravery/HP 0x18, assists / EX 0x308, gauge 0x10, assist-gauge machine 0x2C, EX Force
// 0xDC, time limit 0x14, 0x18, HP-only 0x19C; the judges +0x50 / +0x54 are left out: their size is not known), the tag
// battle's extras (actor + status).
constexpr uint32_t EMIT_POOL_PTR = 0x089D4918u, EMIT_LIST = 0x09AFB890u;   // projectile emitters (netplay.cpp `emitters`)
bool rs_emit_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_EMIT_OLD") != nullptr; return v; }
bool emit_order_word(uint32_t a) {   // a word of the free stack, the list head or tail
    if (rs_emit_old()) return false;
    const uint32_t P = r32(EMIT_POOL_PTR);
    return (P && a >= P + 0x2600u && a < P + 0x2680u) || a == EMIT_LIST || a == EMIT_LIST + 4u;
}
struct SimRange { uint32_t lo, hi; };
std::vector<SimRange> g_sim_ranges; uint32_t g_sim_ranges_frame = 0xFFFFFFFEu;
uint32_t g_hh_id0[2] = {0, 0};   // the effect pool's / sound heap's next handle id when the battle's tracking started (rs_apply fx_block: older blocks were allocated before the fight)
SimRange g_sph{0, 0};   // the EX Force sphere array (sphere_word)
size_t g_orb_from = ~size_t(0);   // g_sim_ranges[g_orb_from..]: the EX Force sphere ranges (orb_line)
// The motion trails (FUN_0884BB48): a ring of drawn poses per fighter (header actor +0x76C) and per object of the list *(0x089D4958) +0x24 (header +0x5D8):
// +8 the entries (0x140 each), +0xC how many, +0x10 oldest, +0x14 used. Only drawn (FUN_0884B908). As with the hit sparks, a count patched over this copy's own
// entries names trails it does not hold, so entries and counts stay per copy. PSPRECOMP_ROLLBACK_RS_TRAIL_OLD=1: patched.
std::vector<SimRange> g_trail_arr, g_trail_cnt;   // (filled with g_sim_ranges)
bool trail_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_TRAIL_OLD") != nullptr; return v; }
constexpr uint32_t LOGICAL_PADS = 0x08C15C50u;
bool rs_pad_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_PAD_OLD") != nullptr; return v; }
// A fighter's animated model: *(*(*(actor + 0x394) + 0x84) + 8), motion rows *(+0x1C) x 0x30 (+0x18 rate, +0x1C frame, +0x20 weight), +0x28 how many
// (u16), +0x2A the current one (s16), +0x2C blend time left. The motion player (actor + 0x164: motion, +0x174 bit 0: a start is due) sets +0x2A only
// when a motion starts. Its header's line is written by draw-only tasks too, so a repair left it out: the fighter's data was the host's, but the model
// went on with the old motion, and its root bone (a dash: 14 units) moved the fighter in the first replayed frame.
// PSPRECOMP_ROLLBACK_RS_MOTION_OLD=1: left out.
bool rs_motion_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_MOTION_OLD") != nullptr; return v; }
uint32_t fighter_gmo(uint32_t act) {
    uint32_t p = r32(act + 0x394u); if (!is_ptr_word(p)) return 0;
    p = r32(p + 0x84u); if (!is_ptr_word(p)) return 0;
    p = r32(p + 8u); if (!is_ptr_word(p) || (p & 3u)) return 0;
    const uint32_t rows = r32(p + 0x1Cu); return is_ptr_word(rows) ? p : 0;
}
// The random words of the simulation: the fight's, the projectiles' (beside their list) and the EX Force spheres' (FUN_08AC3C54: a sphere's launch and the
// start of its homing). A repair left the spheres' word as it was (pointers in its line), so every later sphere flew another way on the repaired copy and
// was picked up on another frame; and one value in ten looks like a pointer, which the repair does not take over. PSPRECOMP_ROLLBACK_RS_RNGWORD_OLD=1: old.
constexpr uint32_t ORB_RNG = 0x09B6B824u, SIM_RNG = 0x09AF84D0u;
bool rs_rngword_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_RNGWORD_OLD") != nullptr; return v; }
bool random_word(uint32_t a) { return (a == ORB_RNG || a == SIM_RNG || a == EMIT_LIST + 8u) && !rs_rngword_old(); }
const std::vector<SimRange>& sim_ranges() {
    const uint32_t f = P_frame();
    if (f == g_sim_ranges_frame) return g_sim_ranges;
    g_sim_ranges_frame = f; g_sph = {0, 0}; g_sim_ranges.clear(); g_trail_arr.clear(); g_trail_cnt.clear();
    auto okp = [](uint32_t p) { return p >= 0x08800000u && p < 0x0A000000u; };
    auto add = [&](uint32_t p, uint32_t len) { if (okp(p) && len) g_sim_ranges.push_back({p, p + len}); };
    const uint32_t bs = r32(0x089D6A10u);
    if (!okp(bs)) return g_sim_ranges;
    add(bs, 0x80u);
    uint32_t act[18] = {r32(bs + 56), r32(bs + 60)}; int n = 2;
    static const bool x4 = ENV_HOT("PSPRECOMP_NETSYNC_EXTRAS4_OLD") != nullptr;   // every extra (a 3v3 has up to 8), not the first 4
    uint32_t xa[16] = {}, xf[16] = {}; const int nx = ::dissidia_tagteam_extra_actors(xa, xf, x4 ? 4 : 16);
    for (int x = 0; x < nx && n < 18; x++) act[n++] = xa[x];
    for (int k = 0; k < n; k++) if (okp(act[k])) { add(act[k], 0x12D0u); add(r32(act[k] + 0x52Cu), 0x2Cu); if (const uint32_t g = rs_motion_old() ? 0u : fighter_gmo(act[k])) g_sim_ranges.push_back({g + 0x28u, g + 0x30u}); }
    // The chase controllers of a tag battle (not through add(): ours are above 0x0A000000)
    uint32_t cr[14]; for (int k = 0, m = ::dissidia_tagteam_chase_ranges(cr); k < m; k++) g_sim_ranges.push_back({cr[2 * k], cr[2 * k + 1]});
    {
        auto trail = [&](uint32_t h) { const uint32_t e = r32(h + 8u), c = r32(h + 0xCu); g_trail_cnt.push_back({h + 0x10u, h + 0x18u}); if (okp(e) && c && c <= 256u) g_trail_arr.push_back({e, e + c * 0x140u}); };
        for (int k = 0; k < n; k++) if (okp(act[k])) trail(act[k] + 0x76Cu);
        const uint32_t L = r32(0x089D4958u); int q = 0;
        for (uint32_t o = okp(L) ? r32(L + 0x24u) : 0u; okp(o) && q < 64; o = r32(o + 0x5F0u), q++) trail(o + 0x5D8u);
    }
    // Each slot fighter's camera controller *(actor + 0x5AC) (0x310 B, docs/battle-engine/camera-hud.md 1.1) is
    // simulation state, since a walk is camera-relative (FUN_08B38A0C). It is checked and repaired word by word like
    // the actors (1v1 only, as the hash: netplay.cpp), so its per-viewer byte +0x125 (the on-screen camera) does not
    // exclude its whole line.
    if (::dissidia_netsync_camctl_on()) for (int k = 0; k < 2; k++) if (okp(act[k])) add(r32(act[k] + 0x5ACu), 0x310u);
    // The two logical pads (pad manager 0x08C15B90 + 0xC0, 2 x 0x50, the fighters' +0x5A0): held / previous buttons, from which the
    // next frame's presses come. Both copies feed both the same words in 1v1, so they are simulation state; not taken over by a
    // repair, the first replayed frame saw other presses. PSPRECOMP_ROLLBACK_RS_PAD_OLD=1: old. (Tag modes route the pads per copy.)
    if (!P_tt() && !rs_pad_old()) add(LOGICAL_PADS, 0xA0u);
    const uint32_t ref = r32(0x089D69F8u);
    if (okp(ref)) {
        add(ref, 0xBCu);
        static const uint32_t MOD_LEN[20] = {0x130, 0x130, 0x10, 0x10, 0x18, 0x18, 0x308, 0x308, 0x10, 0x10, 0x2C, 0x2C, 0xDC, 0xDC, 0x14, 0, 0x18, 0x18, 0x19C, 0x19C};
        for (int w = 0; w < 20; w++) if (MOD_LEN[w]) add(r32(ref + 4u * w), MOD_LEN[w]);
    }
    // The EX Force spheres (CRYSTAL_MANAGER *(0x08ABBDF8): pool header +0xDC, EX Core manager +0x16C, fighter entries
    // +0x1B8; sphere array *(pool+8), count *(pool+4) x 0x74; entries *(mgr+0x1C0) x 0x48; EX Cores *(mgr+0x19C) x
    // 0xE0) link each other by pointer.
    //
    // So they are checked structures, patched word by word, pointers included. By-design learning skips them: free
    // slots hold per-copy leftovers. The billboard buffer +0xB4..+0xD3 stays out.
    // The projectile emitters' free stack + count and list head / tail + random seed (rs_apply takes them over).
    if (const uint32_t P = r32(EMIT_POOL_PTR); !rs_emit_old() && okp(P)) { add(P + 0x2600u, 0x84u); add(EMIT_LIST, 0xCu); }
    if (!rs_rngword_old()) add(SIM_RNG, 4u);
    static const bool orbs_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_ORBS_OLD") != nullptr;
    const uint32_t mgr = r32(0x08ABBDF8u);
    const size_t orb_from = g_sim_ranges.size();
    struct OrbMark { size_t from; ~OrbMark() { g_orb_from = from; } } orb_mark{orb_from};
    if (!orbs_old && okp(mgr)) {
        add(mgr, 0xB4u); add(mgr + 0xD4u, 0x1C4u - 0xD4u);   // (+0xB4..+0xD3: the billboard buffer, orb_bb_word)
        const uint32_t pool = mgr + 0xDCu, base = r32(pool + 8u), cnt = r32(pool + 4u);
        if (cnt > 0 && cnt <= 2048u) { add(base, cnt * 0x74u); if (okp(base)) g_sph = {base, base + cnt * 0x74u}; }
        const uint32_t fb = r32(mgr + 0x1C0u), fn = r32(mgr + 0x1BCu);
        if (fn > 0 && fn <= 12u) add(fb, fn * 0x48u);   // (12: the tag team's extras too, orblist_init_hook)
        const uint32_t cb = r32(mgr + 0x19Cu), cn = r32(mgr + 0x198u);
        if (cn > 0 && cn <= 16u) add(cb, cn * 0xE0u);
        if (!rs_rngword_old()) add(ORB_RNG, 4u);
    }
    return g_sim_ranges;
}
// The manager's billboard vertex buffer (+0xB4: +0 on, +0x0C index (= +0xC0), +0x10/+0x14 vertex counts, +0x18/+0x1C
// the two buffers) is presentation, per copy. Its words share lines with checked words, but patching them would pair
// the other copy's index and counts with this copy's vertices and send the GE into data, so a resync keeps them as they
// are.
bool orb_bb_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_ORBBB_OLD") != nullptr; return v; }
bool orb_bb_word(uint32_t a) {
    if (g_orb_from == ~size_t(0) || g_orb_from >= g_sim_ranges.size()) return false;
    const uint32_t mgr = r32(0x08ABBDF8u);
    return mgr >= 0x08800000u && mgr < 0x0A000000u && a >= mgr + 0xB4u && a < mgr + 0xD4u;
}
bool orb_line(uint32_t line) {   // a line of the EX Force sphere ranges (sim_ranges): never learned as by-design
    const std::vector<SimRange>& v = sim_ranges(); const uint32_t a = 0x08000000u + line * 64u;
    for (size_t i = g_orb_from; i < v.size(); i++) if (a + 64u > v[i].lo && a < v[i].hi) return true;
    return false;
}
bool struct_line(uint32_t line) {
    if (noise_lines()) return false;
    const uint32_t a = 0x08000000u + line * 64u;
    for (const SimRange& r : sim_ranges()) if (a + 64u > r.lo && a < r.hi) return true;
    return false;
}
// user RAM and the model hooks' blocks outside it (pool, file heap, OBJDATA, texture overflow:
// dissidia_model_rb_blocks), wherever the layout put them; not the sound heap (the sound thread shares it).
std::vector<uint8_t> g_blk_pg;   // per page: in one of those blocks (filled by init_tracker)
bool eligible_ram(uint32_t page) { const uint32_t off = page << PAGE_SHIFT; return (off >= 0x00800000u && off < 0x03E00000u) || (page < g_blk_pg.size() && g_blk_pg[page]); }   // user RAM and the model pool (high RAM below the sound heap: the sound thread shares that)
// the character texture heap is in VRAM (heap object 0x04110000, 0xF0000 bytes up to the end of VRAM; hooks_models.cpp
// kVramHeap): its block chain and the texture blocks the game thread fills are game state like any heap.
constexpr uint32_t VRAM_TEX_LO = 0x04110000u, VRAM_TEX_HI = 0x04200000u;
bool vram_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_VRAM_OLD") != nullptr || (ENV_HOT("PSPRECOMP_ROLLBACK_VRAM") && ENV_HOT("PSPRECOMP_ROLLBACK_VRAM")[0] == '0'); return v; }
bool eligible(uint32_t page) { const uint32_t off = page << PAGE_SHIFT; return eligible_ram(page) || (!vram_old() && off >= VRAM_TEX_LO && off < VRAM_TEX_HI); }

// c: the class of each range, i.e. which kind of scan found it (the writer is not known: this is the engine's best attribution). C_PASS = the gameplay pass's own scan; the others were appended to the
// previous record (see append_undo): between passes (drawn-only passes, other threads, callbacks), a pass that delivered no frame, before a loading-pass rollback, after a drawn-only pass (ATTRIB=1).
enum : uint8_t { C_PASS = 0, C_GAP = 1, C_WAIT = 2, C_LOAD = 3, C_DRAWN = 4, C_NCLS = 5 };
const char* const k_cls_name[C_NCLS] = {"pass", "gap", "wait", "load", "drawn"};
struct Undo { std::vector<std::pair<uint32_t, uint32_t>> r; std::vector<uint8_t> b; std::vector<uint8_t> c; };   // (offset, length), the old bytes, and a class per range
void append_undo(Undo& dst, const Undo& src, uint8_t cls) {
    if (!g_lcls.empty()) { static const char k[] = "pgwld"; for (const auto& [off, len] : src.r) for (uint32_t o = off; o < off + len; o += LINE) g_lcls[o / LINE] = cls < 5 ? k[cls] : '?'; }
    dst.r.insert(dst.r.end(), src.r.begin(), src.r.end()); dst.b.insert(dst.b.end(), src.b.begin(), src.b.end());
    dst.c.insert(dst.c.end(), src.r.size(), cls);
}
// The full-state hash of a record (see "full-state hash" below): all tracked lines / the lines that are not foreign; exact = the pass was scanned with every page.
void rs_path(uint32_t f);   // (diagnostic, below)
struct Rec { uint32_t frame = 0; Undo u; uint32_t hash = 0; uint32_t fh_all = 0, fh_nf = 0; bool fh_exact = false; bool done = false; bool step_first = false; std::vector<uint32_t> vals; uint32_t sig = 0; std::vector<uint8_t> host; std::vector<uint32_t> fchg; std::vector<std::pair<uint32_t, uint32_t>> nsw; uint64_t orb = 0; uint32_t scm = 0xFFFFFFFFu, scv = 0; std::array<uint32_t, 10> hh{}; bool hh_ok = false; };   // hh: the heap header words as the pass began (hhw)   // scm / scv: the filter its pass ran the battle scene list with (none: 0xFFFFFFFF); orb: PSPRECOMP_ORBDIG sphere hash; sig: host-side event signature after the pass; host: host-side scalars at its start

rbt::Copy g_copy; uint8_t*& shadow = g_copy.shadow;
// Asset lines (textures, models, anything read from files, and the memory the GE decodes textures from) can differ
// between players (texture packs, mods), so a resync never asks for, sends or patches them
// (PSPRECOMP_ROLLBACK_ASSETS_SYNC=1: exchanged). A line stops being an asset when a recorded pass writes it (heap
// memory reused for simulation state).
Table<uint64_t> g_asset;
inline bool asset(uint32_t line) { return !g_asset.empty() && (g_asset[line >> 6] >> (line & 63) & 1); }
void mark_asset(uint32_t off, uint32_t n) {
    static const bool off_sw = ENV_HOT("PSPRECOMP_ROLLBACK_ASSETS_SYNC") && ENV_HOT("PSPRECOMP_ROLLBACK_ASSETS_SYNC")[0] == '1';
    if (off_sw || g_asset.empty() || !n || off + n > OFF_SPAN) return;
    for (uint32_t l = off / LINE; l <= (off + n - 1) / LINE; l++) g_asset[l >> 6] |= 1ull << (l & 63);
}
Table<uint64_t> g_gapundo;                 // lines a drawn-only pass writes that are simulation state (see apply_undo)
Table<uint64_t> g_simw;                   // keep-live: one bit per line ever written by a re-simulated pass (simulation state; see keep_live_on)
Table<uint64_t> foreign;                   // one bit per 64-byte line: written by others (only outside the passes)
Table<uint8_t> outside_cnt;                // (learning) in how many passes' gaps a line changed
Table<uint64_t> inside_bits;               // (learning) lines the game thread's passes wrote; both tables exist only without the journal
std::vector<uint32_t> elig;                // eligible pages
std::vector<uint8_t> is_hot;
std::vector<uint16_t> blk_hot;             // hot pages per 64 KB block
std::vector<uint32_t> hot;
uint32_t cold_cursor = 0;
uint32_t slice_active = 2048, slice_far = 256, slice_learn = 3072;   // pages looked at per frame (from the measured memcmp speed of this device, see calibrate())
uint32_t act_cursor = 0;
std::vector<uint32_t> active_np;           // eligible pages in 64 KB blocks that hold a hot page (when the block got its first one)
std::vector<uint8_t> in_active;
bool far_found = false;                    // a page of a block without hot pages changed (just now)
std::deque<Rec> recs;
bool tracking = false, learning = false, drawn_since = false;
// The write journal (default): every guest store marks its line in the writing thread's map (rb_journal.cpp), so an
// undo record holds exactly what the game thread wrote; other threads', file reads' and the sound task's writes stay
// live. No sliced scan or foreign-line warm-up. PSPRECOMP_ROLLBACK_JOURNAL=0: page scans and learned foreign lines. See
// docs/multiplayer.md "the write journal".
bool g_jm = false;
bool journal_wanted() { static const bool on = !(ENV_HOT("PSPRECOMP_ROLLBACK_JOURNAL") && ENV_HOT("PSPRECOMP_ROLLBACK_JOURNAL")[0] == '0'); return on; }
uint64_t last_io = 0;
bool g_io_in_pass = false;   // the last gameplay pass itself did file IO (not only the drawn-only passes / callbacks after it)
int trace_left = 0;
std::vector<uint32_t> g_end_vals; uint32_t g_end_frame = 0; double g_end_ms = 0; bool g_wait_end = false; const bool g_between_on = ENV_HOT("PSPRECOMP_ROLLBACK_WAITDIFF") != nullptr;
uint32_t barrier = 0, forced_for = 0xFFFFFFFFu;
// The newest LOADING barrier: file IO in a gameplay pass, a frame delivered in a pass that is not a gameplay frame, or
// a lock-step frame delivered outside a root pass. A load cannot be undone (files, heap blocks and effect-pool slots
// outside the undo log), so neither a rollback nor a resync goes back across one. PSPRECOMP_ROLLBACK_LOADCROSS=1: the
// tag provider crosses every barrier.
uint32_t load_barrier = 0;
// The frame after which the tag code last changed state that a restore does not put back (dissidia_tagteam_rb_unsaved_sig): no sync repair rewinds over it. PSPRECOMP_ROLLBACK_RS_UNSAVED_OLD=1: it does.
uint32_t unsaved_barrier = 0, g_unsaved_last = 0;
void unsaved_check(uint32_t f) { const uint32_t s = P_unsaved_sig(); if (s != g_unsaved_last) { g_unsaved_last = s; if (f > unsaved_barrier) unsaved_barrier = f; } }
// Steadiness: prediction (running ahead on guessed pads) is allowed only while the fight is "steady": no loading pass
// (root list with mask 2), loading barrier or hard HLE call (file IO, kernel objects) within STEADY_N frames. Each such
// event restarts the count, and until it runs out both copies play in lock step. PSPRECOMP_ROLLBACK_STEADY=<frames> (0
// = off).
uint32_t g_steady_from = 0;
uint32_t steady_n() { static const uint32_t n = ENV_HOT("PSPRECOMP_ROLLBACK_STEADY") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_STEADY"))) : 45u; return n; }
uint64_t g_unsteady_by[4] = {};   // events that restarted the steady count: loading pass, barrier, hard call, other
const char* const k_unsteady_name[4] = {"loading pass", "barrier", "hard call", "other"};
void note_unsteady(uint32_t frame, int why = 3) {
    if (frame == 0xFFFFFFFFu) return;
    const uint32_t before = g_steady_from;
    g_steady_from = std::max(g_steady_from, frame + steady_n());
    g_unsteady_by[why]++;
    static int n = 0; if (g_steady_from != before && n++ < 80 && ENV_HOT("PSPRECOMP_ROLLBACK_LOG")) std::fprintf(stderr, "[ROLLBACK] not steady until frame %u (%s at frame %u)\n", g_steady_from, k_unsteady_name[why], frame);
}
void set_barrier(uint32_t f, bool unsteady = true) { if (f > barrier) barrier = f; if (unsteady) note_unsteady(f, 1); }
void set_load_barrier(uint32_t f, bool unsteady = true) { if (f > load_barrier) load_barrier = f; set_barrier(f, unsteady); }
bool load_cross_ok() { static const bool o = ENV_HOT("PSPRECOMP_ROLLBACK_LOADCROSS") && ENV_HOT("PSPRECOMP_ROLLBACK_LOADCROSS")[0] == '1'; return o; }
uint32_t noise_at[2] = {0, 0};
uint32_t g_relearn_for = 0, g_relearn_tries = 0;   // the loading barrier the last learning pass was planned for; passes that failed since
uint32_t g_settled = 1u << 30;   // frames the battle clock moved in with the copies together, since the last split (large: never split)
uint32_t logic_passes = 0, warm_frames = WARM_DEFAULT;
bool g_resim_on = false;
std::vector<std::pair<uint32_t, uint32_t>> g_stale_io;   // the file reads before tracking started (made assets once the tracker exists)
bool g_gap_pass = false;   // inside a drawn-only pass of a tracked fight (framerate.cpp defers the step call made there)
int g_hold_pass = 0;
// Diagnostic (PSPRECOMP_ROLLBACK_LEAKLOG=1): the foreign (never undone) lines each recorded gameplay pass changed; a rollback with corrected pads lists those of the undone
// passes ([LEAK]): what the guessed timeline wrote and no undo puts back (the sound / display-list / presentation ranges, which are handled, left out).
bool leak_on() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_LEAKLOG") != nullptr; return on; }
bool g_leak_collect = false; std::vector<uint32_t> g_fchg;
bool g_stale_shadow = false;   // a loading pass ran since the last scan
bool g_in_root = false;

// statistics
struct Stats {
    uint64_t frames = 0, undo_n = 0, undo_bytes = 0, undo_lines = 0, late = 0, scan_us = 0, scan_n = 0, t_hot = 0, t_act = 0, t_far = 0, t_hash = 0, n_hot = 0, n_act = 0, n_far = 0;   // (t_*: microseconds spent per part, n_*: pages looked at)
    uint64_t rollbacks = 0, resim_frames = 0, resim_us = 0, restore_us = 0, max_depth = 0, no_rec = 0, resim_nostep = 0, nostep_tt_held = 0;
    uint64_t far_barriers = 0, new_hot_active = 0, new_hot_cold = 0, gap_io = 0;   // pages that became hot: in a 64 KB block that already had a hot page / in a block that had none
    uint64_t ge_wait_us = 0, ge_waits = 0, ge_wait_real = 0, ge_wait_over_us = 0, ge_resim_wait_us = 0, ge_resim_waits = 0;
    uint64_t hist[10] = {}, barriers = 0, crossed = 0, resyncs = 0, rs_lines = 0, rs_diff_lines = 0, rs_applied = 0, load_passes = 0, full_resyncs = 0, refused = 0, verify_full_n = 0, verify_full_bad = 0, force_strict_skips = 0;
} st;

bool force_here();
uint32_t force_every() { static const uint32_t e = [] { const char* v = ENV_HOT("PSPRECOMP_ROLLBACK_FORCE"); return v ? static_cast<uint32_t>(std::atoi(v)) : 0u; }(); return force_here() ? e : 0u; }   // test: roll back 4 frames every N frames with unchanged pads
bool log_on() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_LOG") != nullptr; return on; }
// ---- full-state hash ----
// One 32-bit value per tracked 64-byte line (0 for an all-zero line; guest pointer words count as 0), XORed over all
// lines and updated wherever the shadow changes: O(changed lines) per frame. h_all = all lines, h_fg = the foreign
// ones, so h_all ^ h_fg = the state the engine claims to restore. The effect LCG's line is excluded.
//
// It follows the shadow, so it is exact only when every page was scanned (PSPRECOMP_ROLLBACK_FULLSCAN=1); otherwise
// flagged exact=0.
Table<uint32_t>& lhash = g_copy.lhash; std::vector<uint32_t>& phash = g_copy.phash;   // per line contribution / per 4 KB page XOR of them (the page digest: PAGEHASH)
uint32_t h_all = 0, h_fg = 0;
using rbt::line_contrib;
// Stale GE-list lines. An undo can bring back an older list whose CALL points into a block since re-laid out, and the
// re-simulation does not rebuild every list line. So each list line an undo changes is marked stale until written again
// (marks expire GESTALE_PASSES gameplay passes later), and the GE checks the target of a CALL / JUMP in a stale line
// before following it (psp_ge.cpp).
constexpr uint32_t GESTALE_PASSES = 6;
std::unique_ptr<std::atomic<uint64_t>[]> g_gstale; std::atomic<uint32_t> g_gstale_n{0};
uint32_t g_gstale_until = 0; uint64_t g_gstale_marked = 0, g_gstale_cleared = 0; std::atomic<uint64_t> g_gstale_ended{0};
bool gestale_old() { static const bool o = ENV_HOT("PSPRECOMP_ROLLBACK_GESTALE_OLD") && ENV_HOT("PSPRECOMP_ROLLBACK_GESTALE_OLD")[0] == '1'; return o; }
constexpr size_t GESTALE_WORDS = OFF_SPAN / 64u / 64u;   // (every line of the mapping: display lists can sit in the extra region)
void gstale_alloc() { if (!g_gstale) { g_gstale.reset(new std::atomic<uint64_t>[GESTALE_WORDS]); for (size_t i = 0; i < GESTALE_WORDS; i++) g_gstale[i].store(0, std::memory_order_relaxed); } }
// Diagnostic PSPRECOMP_ROLLBACK_GESTALE_DIAG=1: lines of the frame lists (0x09844000..0x098F0000) still stale when the marks expire: the first pass's bytes, the
// restored ones, the bytes now and how the line was last written ([GESTALE], 200 lines at most).
bool pres_line(uint32_t line);
bool gestale_diag() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_GESTALE_DIAG") && ENV_HOT("PSPRECOMP_ROLLBACK_GESTALE_DIAG")[0] == '1'; return on; }
struct GsDiag { uint32_t frame; uint8_t first[64], restored[64]; };
std::unordered_map<uint32_t, GsDiag> g_gsd; int g_gsd_logged = 0;
void gstale_diag_report() {
    if (g_gsd.empty()) return;
    for (auto& [l, d] : g_gsd) {
        if (!g_gstale || !(g_gstale[l >> 6].load(std::memory_order_relaxed) >> (l & 63) & 1) || g_gsd_logged >= 200) continue;
        g_gsd_logged++;
        const uint8_t* now = g_ram + static_cast<size_t>(l) * 64u;
        auto hex = [](const uint8_t* b) { std::string o; char t[12]; for (int w = 0; w < 16; w++) { uint32_t v; std::memcpy(&v, b + 4 * w, 4); std::snprintf(t, sizeof t, " %08X", v); o += t; } return o; };
        char h[96] = "-"; if (!g_lcls.empty()) std::snprintf(h, sizeof h, "%c/%u/undo %u", g_lcls[l] ? g_lcls[l] : '?', g_lfr[l], g_lundo[l]);
        std::fprintf(stderr, "[GESTALE] line %08X still stale at expiry / the next rollback (rollback at %u, now %u, last %s%s%s)\n  first pass%s\n  restored  %s\n  now       %s\n",
                     0x08000000u + l * 64u, d.frame, P_frame(), h, pres_line(l) ? " pres" : "", std::memcmp(now, d.restored, 64) ? " NOW-DIFFERS-FROM-RESTORED" : "", hex(d.first).c_str(), hex(d.restored).c_str(), hex(now).c_str());
    }
    g_gsd.clear();
}
void gstale_reset() { if (gestale_diag()) gstale_diag_report(); if (!g_gstale || !g_gstale_n.load(std::memory_order_relaxed)) return; for (size_t i = 0; i < GESTALE_WORDS; i++) g_gstale[i].store(0, std::memory_order_relaxed); g_gstale_n.store(0, std::memory_order_relaxed); }
void gstale_mark(uint32_t line) {
    gstale_alloc();
    std::atomic<uint64_t>& w = g_gstale[line >> 6]; const uint64_t b = 1ull << (line & 63);
    if (!(w.fetch_or(b, std::memory_order_relaxed) & b)) { g_gstale_n.fetch_add(1, std::memory_order_relaxed); g_gstale_marked++; }
}
inline void gstale_clear(uint32_t line) {
    if (!g_gstale_n.load(std::memory_order_relaxed)) return;
    std::atomic<uint64_t>& w = g_gstale[line >> 6]; const uint64_t b = 1ull << (line & 63);
    if (w.load(std::memory_order_relaxed) & b) { w.fetch_and(~b, std::memory_order_relaxed); g_gstale_n.fetch_sub(1, std::memory_order_relaxed); g_gstale_cleared++; }
}
void gstale_test(uint32_t addr, int op) { const uint32_t line = psp_off(addr) / 64u; if (op) gstale_mark(line); else gstale_clear(line); }   // (self-test: mark / write a line)
// (render thread) does the GE's pc lie in a stale line?
bool ge_stale_line(uint32_t pc) {
    if (!g_gstale_n.load(std::memory_order_relaxed)) return false;
    const uint32_t off = psp_off(pc), line = off / 64u;
    if (!(g_gstale[line >> 6].load(std::memory_order_relaxed) >> (line & 63) & 1)) return false;
    if (dissidia_rbj_line_marked(line)) return false;   // (written in this pass, before the journal's next take: the current timeline's bytes)
    g_gstale_ended.fetch_add(1, std::memory_order_relaxed);
    return true;
}
bool is_foreign(uint32_t line);
void h_set(uint32_t line, const uint8_t* newbytes) {   // the shadow's line now holds newbytes
    gstale_clear(line);
    const uint32_t c = line_contrib(line, newbytes), o = lhash[line];
    if (c == o) return;
    lhash[line] = c; h_all ^= o ^ c; phash[line >> 6] ^= o ^ c;
    if (is_foreign(line)) h_fg ^= o ^ c;
}
// Foreign lines: the lines other threads / IO write. `foreign` is learned in each battle's warm-up (emptied by
// init_tracker). `fdyn` holds the ranges the game thread's file reads and the GE's display lists touched since; a line
// not touched for FDYN_TTL gameplay passes expires, and the set is capped at FDYN_CAP lines so the exclusion cannot
// grow without bound.
Table<uint64_t> fdyn;
// Diagnostic (PSPRECOMP_ROLLBACK_WATCHDOG): per line, how and at which lock-step frame its last change was found: 'p'
// gameplay scan, 'R' re-simulated pass, 'g' between passes (kept by a rollback), 'w' wait, 'l' loading, 'd' drawn-only.
//
// Lines in fdyn only because the GE read a list from them stay out of the hash; with PSPRECOMP_ROLLBACK_GEUNDO=1 (off
// by default) they are undone like state.
Table<uint64_t> fdyn_ge; uint64_t g_geundo_lines = 0;
// Every line the GE read a display list from in this battle (no cap, no expiry): a repair never writes one.
Table<uint64_t> gelist;
bool gelist_line(uint32_t line) { return !gelist.empty() && (gelist[line >> 6] >> (line & 63) & 1); }
// Lines the battle scene's draw-only tasks wrote in this battle (rb_journal.cpp g_dmap; journal mode): presentation, never patched by a resync.
Table<uint64_t> pres;
bool pres_line(uint32_t line) { return !pres.empty() && (pres[line >> 6] >> (line & 63) & 1); }
bool geundo_on() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_GEUNDO") && ENV_HOT("PSPRECOMP_ROLLBACK_GEUNDO")[0] == '1'; return on; }   // opt-in: 16 forced rounds same hang rate with it
Table<uint32_t> fdyn_stamp; std::vector<uint32_t> fdyn_list;
uint32_t g_age = 0;                       // gameplay passes since the battle began
constexpr uint32_t FDYN_TTL = 1800, FDYN_CAP = 1u << 16;
uint64_t fdyn_added[2] = {0, 0}, fdyn_expired = 0, fdyn_capped = 0, fdyn_added_last[2] = {0, 0}, fdyn_expired_last = 0, fdyn_capped_last = 0;   // [0] = IO ranges, [1] = GE list ranges
bool is_foreign(uint32_t line) { return (foreign[line >> 6] | fdyn[line >> 6]) >> (line & 63) & 1; }
void set_foreign(uint32_t line) { if (!is_foreign(line)) h_fg ^= lhash[line]; foreign[line >> 6] |= 1ull << (line & 63); }
void set_dyn(uint32_t line, int src) {
    if (foreign[line >> 6] >> (line & 63) & 1) return;
    if (src == 0 && !fdyn_ge.empty()) fdyn_ge[line >> 6] &= ~(1ull << (line & 63));   // (a file read: not a GE-only line)
    if (fdyn[line >> 6] >> (line & 63) & 1) { fdyn_stamp[line] = g_age; return; }
    if (fdyn_list.size() >= FDYN_CAP) { fdyn_capped++; return; }
    if (src == 1 && !fdyn_ge.empty()) fdyn_ge[line >> 6] |= 1ull << (line & 63);
    h_fg ^= lhash[line]; fdyn[line >> 6] |= 1ull << (line & 63); fdyn_stamp[line] = g_age; fdyn_list.push_back(line); fdyn_added[src]++;
}
void expire_dyn() {
    size_t k = 0;
    for (uint32_t l : fdyn_list) {
        if (g_age - fdyn_stamp[l] > FDYN_TTL) { fdyn[l >> 6] &= ~(1ull << (l & 63)); if (!fdyn_ge.empty()) fdyn_ge[l >> 6] &= ~(1ull << (l & 63)); h_fg ^= lhash[l]; fdyn_expired++; }
        else fdyn_list[k++] = l;
    }
    fdyn_list.resize(k);
}

// The sound system's memory is per-machine: foreign, and put back after a re-simulation (LiveKeep), dropping the sound
// requests the re-simulated frames queued. With the write journal, only lines a sound-side writer wrote in this fight
// count, learned as written: the windows are pages that also hold game objects.
//
// PSPRECOMP_ROLLBACK_SOUND_KEEP=0: tracked normally. PSPRECOMP_ROLLBACK_SKEEP_PAGES=1: whole windows.
constexpr uint32_t S_RANGES[4][2] = {{0x09990000u, 0x099C0000u}, {0x09B4C000u, 0x09B4E000u}, {0x098F5000u, 0x098F6000u}, {0x0993E000u, 0x0993F000u}};
Table<uint64_t> g_sndown; uint64_t g_snd_learned = 0;
bool skeep_on() { static const bool on = !(ENV_HOT("PSPRECOMP_ROLLBACK_SOUND_KEEP") && ENV_HOT("PSPRECOMP_ROLLBACK_SOUND_KEEP")[0] == '0'); return on; }
inline bool snd_window(uint32_t line) { const uint32_t a = 0x08000000u + line * LINE; for (auto& r : S_RANGES) if (a >= r[0] && a < r[1]) return true; return false; }
inline bool snd_line(uint32_t line) { return !g_sndown.empty() && (g_sndown[line >> 6] >> (line & 63) & 1); }
void snd_learn(uint32_t line) {   // a sound-side writer wrote this line of the windows: sound state from now on
    if (!skeep_on() || g_sndown.empty() || snd_line(line) || !snd_window(line)) return;
    g_sndown[line >> 6] |= 1ull << (line & 63); set_foreign(line); g_snd_learned++;
}
void snd_init(bool exact) {   // at the start of tracking: exact (journal) = learn the lines; else the whole windows
    if (!skeep_on()) return;
    static const bool pages = ENV_HOT("PSPRECOMP_ROLLBACK_SKEEP_PAGES") && ENV_HOT("PSPRECOMP_ROLLBACK_SKEEP_PAGES")[0] == '1';
    g_snd_learned = 0;
    // Only the window the text system shares (2: the BGM streamer's page 0x098F5000) is learned line by line. The
    // others are the sound system's own heap and stay whole: learning them would undo a sound object built by gameplay
    // code while the sound task's live list still holds it.
    static const bool learn_all = ENV_HOT("PSPRECOMP_ROLLBACK_SKEEP_LEARN_ALL") && ENV_HOT("PSPRECOMP_ROLLBACK_SKEEP_LEARN_ALL")[0] == '1';
    for (int k = 0; k < 4; k++) {
        if (exact && !pages && (learn_all || k == 2)) continue;
        for (uint32_t a = S_RANGES[k][0]; a < S_RANGES[k][1]; a += LINE) { const uint32_t l = psp_off(a) / LINE; g_sndown[l >> 6] |= 1ull << (l & 63); set_foreign(l); }
    }
}

// PSPRECOMP_ROLLBACK_INIT_VERIFY=1 (test): every tracked page is compared with its copy, also those never written, and the hashes are
// worked out again. A line another thread wrote meanwhile may differ: the journal has its mark and the next scan brings it in. Without the
// journal such a line cannot be told from a wrong copy.
void verify_start() {
    static const bool on = std::getenv("PSPRECOMP_ROLLBACK_INIT_VERIFY") && std::getenv("PSPRECOMP_ROLLBACK_INIT_VERIFY")[0] == '1';
    if (!on) return;
    const double t0 = now_ms();
    std::vector<uint32_t> differ; size_t bad_hash = 0; uint32_t all = 0;
    for (uint32_t p : elig) {
        const uint8_t* a = g_ram + (static_cast<size_t>(p) << PAGE_SHIFT); const uint8_t* sh = shadow + (static_cast<size_t>(p) << PAGE_SHIFT);
        uint32_t x = 0;
        for (uint32_t l = 0; l < 4096 / LINE; l++) {
            const uint32_t line = p * (4096 / LINE) + l, c = line_contrib(line, sh + l * LINE);
            x ^= c; bad_hash += lhash[line] != c;
            if (std::memcmp(a + l * LINE, sh + l * LINE, LINE)) differ.push_back(line);
        }
        all ^= x; bad_hash += phash[p] != x;
    }
    bad_hash += all != h_all || g_copy.hash() != all;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));   // (a store and its mark can be seen in either order)
    size_t marked = 0; std::string where; char b[16];
    for (uint32_t l : differ) if (g_jm && dissidia_rbj_line_marked(l)) marked++; else if (where.size() < 200) { std::snprintf(b, sizeof b, " %08X", 0x08000000u + l * LINE); where += b; }
    const char* verdict = bad_hash || (g_jm && differ.size() != marked) ? "FAILED" : differ.size() == marked ? "ok" : "unclear (no journal: nothing tells who wrote the lines)";
    std::fprintf(stderr, "[ROLLBACK] INIT_VERIFY %s: %zu pages compared with their copy: %zu lines differ, %zu of them written meanwhile, %zu wrong hashes (%.0f ms)%s\n", verdict,
                 elig.size(), differ.size(), marked, bad_hash, now_ms() - t0, where.c_str());
}
uint32_t g_fight_no = 0;   // counts the trackers made (soundtask: a new one = a new fight)
void free_tracker();
std::vector<uint32_t> tracked_pages() {
    g_blk_pg.assign(OFF_SPAN >> PAGE_SHIFT, 0);
    for (const auto& [a, n] : dissidia_model_rb_blocks())
        for (uint32_t o = psp_off(a) & ~0xFFFu; o < psp_off(a) + n && o < OFF_SPAN; o += 0x1000u) g_blk_pg[o >> PAGE_SHIFT] = 1;
    std::vector<uint32_t> v;
    for (uint32_t p = 0; p < (OFF_SPAN >> PAGE_SHIFT); p++) if (eligible(p)) v.push_back(p);
    return v;
}
// Brings g_copy up to date. Most tracked pages were never written (the model pool's free part): they are zero, as the shadow is, and reading them
// would only make them cost memory. An answer without the page of the battle object's pointer is no answer.
struct CopyRun { rbt::Copy::Stats n; bool known; double ask_ms, copy_ms; };
CopyRun update_copy(const std::vector<uint32_t>& pages, int threads, const std::atomic<bool>* stop = nullptr) {
    const double t0 = now_ms();
    std::vector<uint64_t> touched; const uint32_t bp = psp_off(0x089D6A10u) >> PAGE_SHIFT;
    const bool known = psp_memory_touched(g_ram, &touched) && (touched[bp >> 6] >> (bp & 63) & 1);
    const double t1 = now_ms();
    const rbt::Copy::Stats n = g_copy.update(g_ram, pages, known ? &touched : nullptr, threads, stop);
    psp_mem::owner("rollback").store(static_cast<int64_t>(std::count(g_copy.held.begin(), g_copy.held.end(), 1)) * (4096 + 256));
    return {n, known, t1 - t0, now_ms() - t1};
}
// The copy made ahead: while the intro of an online fight runs (battle phase 2), a thread already makes the copy and its hashes. The game goes on
// writing meanwhile; init_tracker then compares the written pages with that copy and brings those that changed up to date. The outcome is that of a
// new copy, the game stands still for a fraction of its time. PSPRECOMP_ROLLBACK_COPY_AHEAD=0: off.
std::thread* g_ahead = nullptr; std::atomic<bool> g_ahead_stop{false};   // (g_copy belongs to the thread until it is joined)
void ahead_join() { if (g_ahead) { g_ahead_stop = true; g_ahead->join(); delete g_ahead; g_ahead = nullptr; } }
void copy_ahead() {   // every root pass outside a tracked fight
    static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_COPY_AHEAD") && ENV_HOT("PSPRECOMP_ROLLBACK_COPY_AHEAD")[0] == '0';
    static bool tried = false;
    if (off) return;
    const uint32_t phase = battle_phase();
    const bool coming = phase <= 3 && (dissidia_comm_rb_mode() || dissidia_ttrb_coming());
    if (!coming) { tried = false; if (shadow) { ahead_join(); free_tracker(); } return; }   // (left in the intro: its memory goes back)
    if (phase != 2 || tried || shadow) return;
    tried = true;
    if (!g_copy.make()) { free_tracker(); return; }
    g_ahead_stop = false;
    try { g_ahead = new std::thread([pages = tracked_pages()] {
        const CopyRun r = update_copy(pages, 1, &g_ahead_stop);
        std::fprintf(stderr, "[ROLLBACK] copy of the game's memory made ahead: %zu pages in %.1f ms%s\n", r.n.copied, r.ask_ms + r.copy_ms, g_ahead_stop ? " (cut short)" : "");
    }); } catch (const std::exception&) { g_ahead = nullptr; }
}
// The tables and the shadow of a new fight. false: there is no memory for them.
bool init_tracker() {
    const double t0 = now_ms();
    ahead_join();
    std::vector<uint32_t> pages = tracked_pages();
    bool ok = (shadow || g_copy.make()) && fdyn_stamp.make(OFF_SPAN / LINE);
    for (Table<uint64_t>* t : {&foreign, &g_simw, &g_gapundo, &g_asset, &fdyn, &fdyn_ge, &gelist, &pres, &g_sndown, &g_fwritten}) ok = ok && t->make(BIT_WORDS);
    if (!g_jm) ok = ok && inside_bits.make(BIT_WORDS) && outside_cnt.make(OFF_SPAN / LINE);
    if (!ok) { free_tracker(); return false; }
    if (ENV_HOT("PSPRECOMP_ROLLBACK_WATCHDOG")) { g_lcls.assign(OFF_SPAN / LINE, '-'); g_lfr.assign(OFF_SPAN / LINE, 0); g_lundo.assign(OFF_SPAN / LINE, 0); g_lsw.assign(OFF_SPAN / LINE, 0); g_lsu.assign(OFF_SPAN / LINE, 0); }
    fdyn_list.clear(); g_age = 0;
    fdyn_added[0] = fdyn_added[1] = fdyn_expired = fdyn_capped = fdyn_added_last[0] = fdyn_added_last[1] = fdyn_expired_last = fdyn_capped_last = 0;
    // The display object FUN_0899FBE4 swaps every frame (0x09AF67E8: +44 / +48 the draw and the shown frame buffer) is
    // presentation state, never put back: an undo of it (the swaps of the drawn-only passes since the rollback point
    // are an odd or even number) made the next frame draw into the frame buffer on show: one frame without fighters and
    // HUD after ~40 % of the rollbacks.
    if (!(ENV_HOT("PSPRECOMP_ROLLBACK_DISPLAY_FOREIGN") && ENV_HOT("PSPRECOMP_ROLLBACK_DISPLAY_FOREIGN")[0] == '0'))
        for (uint32_t a = 0x09AF67C0u; a < 0x09AF6840u; a += LINE) set_foreign(psp_off(a) / LINE);
    // The GU library's context (0x09AF6800: frame counter, draw / display buffer offsets swapped every frame) and its
    // display-list double buffer (0x09AF6A00: words 12-13 alternate 0x49844B80 / 0x4989D000) are presentation state,
    // never put back: undone, the next frame is built into the list buffer the GE is still drawing.
    if (!(ENV_HOT("PSPRECOMP_ROLLBACK_DISPLAY_FOREIGN") && ENV_HOT("PSPRECOMP_ROLLBACK_DISPLAY_FOREIGN")[0] == '0'))
        set_foreign(psp_off(0x09AF6A00u) / LINE);
    h_fg = 0;   // (these lines count in it from their next change on, not with the value the copy starts with)
    is_hot.assign(OFF_SPAN >> PAGE_SHIFT, 0);
    blk_hot.assign(OFF_SPAN >> 16, 0);
    in_active.assign(OFF_SPAN >> PAGE_SHIFT, 0); active_np.clear(); act_cursor = 0; far_found = false;
    hot.clear(); elig.swap(pages); recs.clear();
    g_copy.keep_only(elig);
    const double t1 = now_ms();
    const CopyRun r = update_copy(elig, std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 2, 1, 4));
    h_all = g_copy.hash();
    cold_cursor = 0; g_fight_no++;
    std::fprintf(stderr, "[ROLLBACK] copy of the game's memory: %zu tracked pages, %zu looked at%s, %zu copied: %.1f ms (tables %.1f, written pages %.1f, copy %.1f on %d threads)\n", elig.size(), r.n.looked,
                 r.known ? "" : " (this system does not tell which were written)", r.n.copied, now_ms() - t0, t1 - t0, r.ask_ms, r.copy_ms, r.n.threads);
    verify_start();
    return true;
}
void calibrate();
void rs_reset();
// Memory the game thread's file reads filled is data the simulation only reads (loaded models, tables): a rollback must not put the old bytes back, and a repair must not copy it.
// Called before every scan of a gameplay pass so those lines never enter an undo record.
uint64_t g_io_new_lines = 0;   // lines a game-thread read filled that were not known as foreign before (a streaming refill of a known buffer adds none)
void mark_io_foreign() {
    static std::vector<std::pair<uint32_t, uint32_t>> r;
    psp_io_take_game_ranges(&r);
    for (auto& [a, n] : r) {
        if (a + n > OFF_SPAN) continue;
        for (uint32_t l = a / LINE; l <= (a + n - 1) / LINE; l++) { if (!is_foreign(l)) g_io_new_lines++; set_dyn(l, 0); }
        mark_asset(a, n);
    }
    r.clear();
    psp_ge_take_tex_ranges(&r);
    for (auto& [a, n] : r) mark_asset(a, n);
    r.clear();
    static const bool nolist = ENV_HOT("PSPRECOMP_ROLLBACK_GELISTS") != nullptr;   // test: display lists stay state (old behaviour)
    psp_ge_take_list_ranges(&r);
    if (!nolist) for (auto& [a, n] : r) {
        if (a + n > OFF_SPAN) continue;
        for (uint32_t l = a / LINE; l <= (a + n - 1) / LINE; l++) { set_dyn(l, 1); if (!gelist.empty()) gelist[l >> 6] |= 1ull << (l & 63); }
    }
    r.clear();
}
void free_tracker() {
    std::vector<rbt::Block> mem{fdyn_stamp.take(), outside_cnt.take()}; g_copy.take(&mem);
    for (Table<uint64_t>* t : {&foreign, &g_simw, &g_gapundo, &g_asset, &fdyn, &fdyn_ge, &gelist, &pres, &g_sndown, &g_fwritten, &inside_bits, &noise}) mem.push_back(t->take());
    rbt::free_aside(mem);
    recs.clear(); hot.clear(); elig.clear(); is_hot.clear(); fdyn_list.clear(); h_all = h_fg = 0;
    psp_mem::owner("rollback").store(0);
}

enum Mode { FOREIGN, UNDO, SYNC, INSIDE, OUTSIDE };
// Fast equality of two 64-byte-aligned-length blocks (multiple of 64 bytes). libc memcmp is not used: musl/zig builds (the Deck) and
// the many calls of 64 bytes are slower than a straight OR-accumulate of xors, which also needs no early exit per word.
int g_libc_cmp = ENV_HOT("PSPRECOMP_ROLLBACK_LIBCMP") ? std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_LIBCMP")) : 0;   // test: 1 = the libc memcmp everywhere as before, 2 = only for whole pages, 3 = only for lines (A/B timing)
inline bool blocks_differ(const uint8_t* a, const uint8_t* b, size_t n) {
    if (g_libc_cmp == 1 || (g_libc_cmp == 2 && n == 1024) || (g_libc_cmp == 3 && n == 64)) return std::memcmp(a, b, n) != 0;
#if defined(__SSE2__)
    __m128i d = _mm_setzero_si128();
    for (size_t i = 0; i < n; i += 64) {
        const __m128i t0 = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i)));
        const __m128i t1 = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i + 16)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i + 16)));
        const __m128i t2 = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i + 32)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i + 32)));
        const __m128i t3 = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i + 48)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i + 48)));
        d = _mm_or_si128(d, _mm_or_si128(_mm_or_si128(t0, t1), _mm_or_si128(t2, t3)));
    }
    return _mm_movemask_epi8(_mm_cmpeq_epi8(d, _mm_setzero_si128())) != 0xFFFF;
#elif defined(__ARM_NEON)
    uint8x16_t d = vdupq_n_u8(0);
    for (size_t i = 0; i < n; i += 64) {
        const uint8x16_t t0 = veorq_u8(vld1q_u8(a + i), vld1q_u8(b + i));
        const uint8x16_t t1 = veorq_u8(vld1q_u8(a + i + 16), vld1q_u8(b + i + 16));
        const uint8x16_t t2 = veorq_u8(vld1q_u8(a + i + 32), vld1q_u8(b + i + 32));
        const uint8x16_t t3 = veorq_u8(vld1q_u8(a + i + 48), vld1q_u8(b + i + 48));
        d = vorrq_u8(d, vorrq_u8(vorrq_u8(t0, t1), vorrq_u8(t2, t3)));
    }
    return vmaxvq_u8(d) != 0;
#else
    uint64_t d = 0;
    for (size_t i = 0; i < n; i += 32) {
        uint64_t x[4], y[4];
        std::memcpy(x, a + i, 32); std::memcpy(y, b + i, 32);
        d |= (x[0] ^ y[0]) | (x[1] ^ y[1]) | (x[2] ^ y[2]) | (x[3] ^ y[3]);
    }
    return d != 0;
#endif
}
inline void prefetch_page(uint32_t p) {
    const size_t base = static_cast<size_t>(p) << PAGE_SHIFT;
    for (uint32_t o = 0; o < 512; o += 64) { __builtin_prefetch(g_ram + base + o); __builtin_prefetch(shadow + base + o); }
}
inline bool page_differs(const uint8_t* a, const uint8_t* b) {
    for (uint32_t o = 0; o < 4096; o += 1024) if (blocks_differ(a + o, b + o, 1024)) return true;
    return false;
}
// Compare one page with its shadow. FOREIGN: changed lines are marked as written by others. UNDO: changed lines that
// are not foreign go into `u` with their old bytes. SYNC: the shadow just follows. Returns the lines that changed. The
// page becomes hot (looked at in every pass from now on). found: a scan found a change in it (used for the statistics
// and the far-find unsteadiness).
void mark_hot(uint32_t p, bool found) {
    is_hot[p] = 1; hot.push_back(p);
    if (blk_hot[p >> 4]++) { if (found) st.new_hot_active++; }
    else {
        if (found) { st.new_hot_cold++; far_found = true; }
        for (uint32_t q = p & ~15u; q < (p & ~15u) + 16; q++) if (eligible(q) && !in_active[q]) { in_active[q] = 1; if (!is_hot[q]) active_np.push_back(q); }
    }
    in_active[p] = 1;
}
// The scan between passes: a change in a page that was not hot yet is filed with the pass (C_PASS, undone by a
// rollback), not as between-passes (C_GAP, kept): it is a pass's write the sliced scan saw late, and keeping it would
// outlive the undo of what points at it. PSPRECOMP_ROLLBACK_COLD_PASS=0: off.
Undo* g_cold_sink = nullptr; uint64_t g_cold_lines = 0;
bool cold_pass_on() { static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_COLD_PASS") && ENV_HOT("PSPRECOMP_ROLLBACK_COLD_PASS")[0] == '0'; return !off; }
uint32_t scan_page(uint32_t p, Mode m, Undo* u) {
    const bool was_hot = is_hot[p];
    const size_t base = static_cast<size_t>(p) << PAGE_SHIFT;
    const uint8_t* a = g_ram + base;
    uint8_t* sh = shadow + base;
    if (!page_differs(a, sh)) return 0;
    uint32_t n = 0;
    for (uint32_t l = 0; l < 4096 / LINE; l++) {
        if (!blocks_differ(a + l * LINE, sh + l * LINE, LINE)) continue;
        n++;
        const uint32_t line = static_cast<uint32_t>((base + l * LINE) / LINE);
        if (m == FOREIGN) { if (outside_cnt[line] < 255) outside_cnt[line]++; }
        else if (m == OUTSIDE) set_foreign(line);
        else if (m == INSIDE) inside_bits[line >> 6] |= 1ull << (line & 63);
        else if (m == UNDO && (!is_foreign(line) || (geundo_on() && !(foreign[line >> 6] >> (line & 63) & 1) && (fdyn_ge[line >> 6] >> (line & 63) & 1) && ++g_geundo_lines))) {
            if (asset(line)) g_asset[line >> 6] &= ~(1ull << (line & 63));   // (written by a pass: simulation state from now on)
            const uint32_t off = static_cast<uint32_t>(base + l * LINE);
            Undo* t = (g_cold_sink && !was_hot) ? g_cold_sink : u; if (t != u) g_cold_lines++;
            if (!t->r.empty() && t->r.back().first + t->r.back().second == off) t->r.back().second += LINE; else { t->r.push_back({off, LINE}); t->c.push_back(C_PASS); }
            t->b.insert(t->b.end(), sh + l * LINE, sh + (l + 1) * LINE);
            if (!g_lcls.empty()) { g_lcls[line] = g_resim_on ? 'R' : 'p'; g_lfr[line] = P_frame(); }
            fw_set(line);
        }
        else if (m == UNDO && g_leak_collect) g_fchg.push_back(line);
        std::memcpy(sh + l * LINE, a + l * LINE, LINE);
        h_set(line, a + l * LINE);
    }
    if (!is_hot[p]) mark_hot(p, true);
    return n;
}
// The journal's capture: what the game thread's tasks wrote since the last one goes into u (old bytes from the shadow).
// Writes by other threads, file reads or live tasks only update the shadow: never undone. A line the game thread also
// wrote is still undone, except file data and the sound system's own memory, which stay live.
uint64_t g_j_lines = 0, g_j_same = 0, g_j_both = 0;
std::map<uint32_t, uint32_t> g_both_pages;   // (PSPRECOMP_ROLLBACK_BOTHLOG)
void journal_scan(Undo* u) {
    static std::vector<uint32_t> game, task, live, draw, other;
    static const bool test_share = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_SNDSHARE") != nullptr;   // test: as if the sound thread ended a voice in the last sound slot of every effect handle, in every window
    if (test_share) if (uint32_t nh = 0, p = dissidia_fx_handles(&nh); p) for (uint32_t h = 0; h < nh; h++) psp_wmap_mark_line(psp_wmap_other, psp_off(p + h * 0x280u + 0x240u) / LINE);
    dissidia_rbj_take(0x00800000u, OFF_SPAN, &game, &task, &live, &draw, &other);
    {   // A line of a game object that the sound thread wrote too is undone like one the sound task wrote. When a voice ends,
        // the sound thread clears the sound slot in its owner, and an effect handle's last slot shares its line with the
        // effect list's next pointer: kept live, a rollback lost the rest of the list and those effects never ended. File
        // data and the sound system's own memory stay live.
        static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_SNDSHARE_OLD") != nullptr;
        const size_t nt = task.size(), nl = live.size();
        for (uint32_t l : other) (old || snd_window(l) || l * LINE >> PAGE_SHIFT == 0x0197Du ? live : task).push_back(l);   // (page 0997D: the sound library's voice table)
        for (auto [v, n] : {std::pair{&task, nt}, std::pair{&live, nl}}) { std::inplace_merge(v->begin(), v->begin() + n, v->end()); v->erase(std::unique(v->begin(), v->end()), v->end()); }
    }
    if (!pres.empty()) for (uint32_t l : draw) pres[l >> 6] |= 1ull << (l & 63);
    if (g_gstale_n.load(std::memory_order_relaxed)) for (const auto* v : {&game, &task, &live, &draw}) for (uint32_t l : *v) gstale_clear(l);   // (stale GE-list lines: written again)
    if (!g_lcls.empty()) for (uint32_t l : draw) if (l < g_lcls.size()) { g_lcls[l] = 'D'; g_lfr[l] = P_frame(); }   // (diagnostic: a draw-only task wrote it)   // (the scene's draw-only tasks wrote it: presentation, never patched by a resync)
    auto sync_live = [](const std::vector<uint32_t>& v, const std::vector<uint32_t>* except) {
        size_t k = 0;
        for (uint32_t l : v) {
            const uint32_t off = l * LINE;
            if (!eligible(off >> PAGE_SHIFT)) continue;
            if (except) { while (k < except->size() && (*except)[k] < l) k++; if (k < except->size() && (*except)[k] == l) continue; }   // (game-thread state: below)
            set_dyn(l, 0);
            if (!g_lcls.empty()) { g_lcls[l] = except ? 'T' : 'o'; g_lfr[l] = P_frame(); }   // (diagnostic: a live task / another thread or a file read wrote it)
            if (blocks_differ(g_ram + off, shadow + off, LINE)) { std::memcpy(shadow + off, g_ram + off, LINE); h_set(l, g_ram + off); }
        }
    };
    {   // PSPRECOMP_TASKPOOL_LOG: live / asynchronous writes into the task system's memory (task nodes, kill lists, the free ring: 0x08BF4000..0x08BFE000)
        static const bool tl = ENV_HOT("PSPRECOMP_TASKPOOL_LOG") != nullptr; static int nl = 0;
        if (tl) for (int pass = 0; pass < 2; pass++) for (uint32_t l : pass ? task : live) {
            const uint32_t ga = 0x08000000u + l * LINE;
            if (ga >= 0x08BF4000u && ga < 0x08BFE000u && nl++ < 300)
                std::fprintf(stderr, "[TASKPOOL] %s write to line %08X at frame %u%s (game thread too: %d)\n", pass ? "live-task (sound, frame end, network manager)" : "other-thread / IO", ga, P_frame(), g_resim_on ? " RESIM" : "",
                             static_cast<int>(std::binary_search(game.begin(), game.end(), l)));
        }
    }
    static const bool bl = ENV_HOT("PSPRECOMP_ROLLBACK_BOTHLOG") != nullptr;   // diagnostic: the lines the game thread and another thread wrote in one window, with the words that changed
    if (bl) for (uint32_t l : other) if (std::binary_search(game.begin(), game.end(), l) && eligible(l * LINE >> PAGE_SHIFT)) {
        g_both_pages[l * LINE >> PAGE_SHIFT]++;
        static int nl = 0;
        uint32_t nh = 0; const uint32_t p = psp_off(dissidia_fx_handles(&nh)); if (l * LINE - p >= nh * 0x280u || nl++ >= 400) continue;   // (the effect handles)
        std::string o; char b[48];
        for (uint32_t k = 0; k < LINE; k += 4) { uint32_t x, y; std::memcpy(&x, shadow + l * LINE + k, 4); std::memcpy(&y, g_ram + l * LINE + k, 4); if (x != y) { std::snprintf(b, sizeof b, " +%02X %08X>%08X", k, x, y); o += b; } }
        std::fprintf(stderr, "[BOTH] frame %u%s line %08X (handle +%03X)%s\n", P_frame(), g_resim_on ? " RESIM" : "", 0x08000000u + l * LINE, (l * LINE - p) % 0x280u, o.c_str());
    }
    for (uint32_t l : live) snd_learn(l);
    for (uint32_t l : task) snd_learn(l);
    sync_live(live, nullptr);
    sync_live(task, &game);
    size_t k = 0;
    for (uint32_t l : game) {
        const uint32_t off = l * LINE;
        if (!eligible(off >> PAGE_SHIFT)) continue;
        while (k < live.size() && live[k] < l) k++;
        const bool both = k < live.size() && live[k] == l;
        uint8_t* sh = shadow + off; const uint8_t* a = g_ram + off;
        if (both) { g_j_both++; continue; }   // (the shadow has it already)
        if (!blocks_differ(a, sh, LINE)) { g_j_same++; continue; }
        if (u && !(foreign[l >> 6] >> (l & 63) & 1)) {   // (the static presentation / sound lines of init_tracker stay out)
            if (asset(l)) g_asset[l >> 6] &= ~(1ull << (l & 63));
            if (!u->r.empty() && u->r.back().first + u->r.back().second == off) u->r.back().second += LINE; else { u->r.push_back({off, LINE}); u->c.push_back(C_PASS); }
            u->b.insert(u->b.end(), sh, sh + LINE);
            if (!g_lcls.empty()) { g_lcls[l] = g_resim_on ? 'R' : 'p'; g_lfr[l] = P_frame(); g_lsw[l] = ++g_lseq; }
            g_j_lines++; fw_set(l);
            if (!is_hot[off >> PAGE_SHIFT]) mark_hot(off >> PAGE_SHIFT, false);
        }
        std::memcpy(sh, a, LINE); h_set(l, a);
    }
}
void scan_all(Mode m, Undo* u) { for (uint32_t p : elig) scan_page(p, m, u); }
// Before a rollback's undo: every page is compared, and what changed since its last scan goes into the newest record
// (undone with it). The sliced scan looks at a cold page only now and then, so a change the frames being undone made
// there could still be unseen: not in any record, never undone.
uint64_t g_catchup_lines = 0;
bool full_mode();
void catch_up_scan() {
    if (g_jm) { if (recs.empty()) return; Undo late; journal_scan(&late); if (!late.r.empty()) append_undo(recs.back().u, late, C_PASS); return; }
    static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_CATCHUP") && ENV_HOT("PSPRECOMP_ROLLBACK_CATCHUP")[0] == '0';
    if (off || recs.empty() || full_mode()) return;
    Undo late; for (uint32_t p : elig) scan_page(p, UNDO, &late);
    for (const auto& r : late.r) g_catchup_lines += r.second / LINE;
    if (!late.r.empty()) append_undo(recs.back().u, late, C_PASS);
}
// Which pages are looked at each frame. A change seen late sits in the wrong undo record and the copies drift apart.
// So: hot pages (written before) every frame; other pages of 64 KB blocks holding a hot page in rotating parts sized to
// this device's memory speed; the rest of memory in a small slice, where a find is a loading barrier.
void scan_slice(uint32_t far_pages, uint32_t active_pages, Mode m, Undo* u) {
    const double c0 = now_ms();
    for (size_t i = 0; i < hot.size(); i++) scan_page(hot[i], m, u);
    const double c1 = now_ms();
    st.n_hot += hot.size();
    for (uint32_t k = 0, n = static_cast<uint32_t>(active_np.size()); k < active_pages && n; k++) {
        const uint32_t p = active_np[act_cursor++ % n];
        prefetch_page(active_np[(act_cursor + 1) % n]);   // (a hardware prefetcher stops at every page boundary: start the next page's first lines early)
        if (!is_hot[p]) scan_page(p, m, u);
    }
    const double c2 = now_ms();
    st.n_act += std::min<size_t>(active_pages, active_np.size());
    for (uint32_t k = 0; k < far_pages && !elig.empty(); k++) {
        const uint32_t p = elig[cold_cursor++ % elig.size()];
        if (is_hot[p] || in_active[p]) continue;
        if (scan_page(p, m, u)) st.late++;
    }
    const double c3 = now_ms();
    st.n_far += far_pages;
    st.t_hot += static_cast<uint64_t>((c1 - c0) * 1000); st.t_act += static_cast<uint64_t>((c2 - c1) * 1000); st.t_far += static_cast<uint64_t>((c3 - c2) * 1000);
}
bool full_mode() { static const bool full = ENV_HOT("PSPRECOMP_ROLLBACK_FULLSCAN") != nullptr || (force_every() != 0 && !ENV_HOT("PSPRECOMP_ROLLBACK_FORCE_LIGHT")) || ENV_HOT("PSPRECOMP_ROLLBACK_FORCE_BARRIER") != nullptr; return full; }   // (FORCE_LIGHT=1: forced rollbacks without the full scan, at full speed: VERIFY compares the 66 hashed values only)   // test: look at every page every frame (exact, slow); implied by the forced-rollback tests (VERIFY needs an exact hash)
// PSPRECOMP_ROLLBACK_FDUMP=<first frame>,<last frame> (diagnostic, with FULLSCAN): after the pass of each of those frames, one [FDUMP] line with the hash of every non-zero 4 KB page
// (kind o = the original pass, r = re-simulated, s = after a resync): diff the two copies' logs by page to see where they first differ.
void fdump(const Rec& r, char kind) {
    static uint32_t lo = 1, hi = 0;
    static const bool init = [] { if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP")) { lo = static_cast<uint32_t>(std::atoi(e)); const char* c = std::strchr(e, ','); hi = c ? static_cast<uint32_t>(std::atoi(c + 1)) : lo; } return true; }();
    (void)init;
    if (r.frame < lo || r.frame > hi) return;
    std::string out; char b[32];
    static const bool nopages = ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP_NOPAGES") != nullptr;   // only the 66 values and the state line (small enough for a whole Deck run)
    if (!nopages) for (uint32_t p = 0; p < phash.size(); p++) if (phash[p]) { std::snprintf(b, sizeof b, " %X:%04X", p, static_cast<unsigned>((phash[p] ^ (phash[p] >> 16)) & 0xFFFF)); out += b; }
    std::fprintf(stderr, "[FDUMP] %c frame %u all %08X:%s\n", kind, r.frame, h_all, out.c_str());
    {   // PSPRECOMP_ROLLBACK_FDUMP_WORDS=<hex page addr>,...: those pages' bytes after the original pass ('o') are kept per frame; after the re-simulated pass of
        // that frame ('r') every word that differs is logged (address original/re-simulated): which words a re-simulation does not reproduce
        static std::vector<uint32_t> pw; static const bool pwi = [] { if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP_WORDS")) for (const char* q = e; *q;) { char* end = nullptr; const uint32_t a = static_cast<uint32_t>(std::strtoul(q, &end, 16)); if (end == q) break; pw.push_back(a & ~0xFFFu); q = *end == ',' ? end + 1 : end; } return true; }();
        (void)pwi; static std::map<std::pair<uint32_t, uint32_t>, std::vector<uint8_t>> orig;
        for (uint32_t pa : pw) { const uint8_t* cur = g_ram + psp_off(pa);
            if (kind == 'o') orig[{r.frame, pa}].assign(cur, cur + 4096);
            else { auto it = orig.find({r.frame, pa}); if (it == orig.end()) continue; std::string d; int n = 0;
                for (uint32_t o2 = 0; o2 < 4096; o2 += 4) { uint32_t x, y; std::memcpy(&x, it->second.data() + o2, 4); std::memcpy(&y, cur + o2, 4); if (x != y && n++ < 60) { std::snprintf(b, sizeof b, " %08X:%08X/%08X", pa + o2, x, y); d += b; } }
                std::fprintf(stderr, "[FDUMPW] frame %u page %08X: %d words differ:%s\n", r.frame, pa, n, d.c_str()); } } }
    if (ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP_HIWORDS")) {   // every hot page of high RAM (the object heap): kept after the original pass, compared after the re-simulated one
        static std::map<uint32_t, std::vector<std::pair<uint32_t, std::vector<uint8_t>>>> keep;
        if (kind == 'o') { auto& v = keep[r.frame]; v.clear(); for (uint32_t pg : hot) { const uint32_t off = pg << PAGE_SHIFT; if (off < 0x04800000u) continue; v.push_back({0x08000000u + off, std::vector<uint8_t>(g_ram + off, g_ram + off + 4096)}); }
            while (keep.size() > 20) keep.erase(keep.begin()); }
        else { auto it = keep.find(r.frame); if (it != keep.end()) for (const auto& [pa, bytes] : it->second) { const uint8_t* cur = g_ram + psp_off(pa); std::string d; int n = 0;
            for (uint32_t o2 = 0; o2 < 4096; o2 += 4) { uint32_t x, y; std::memcpy(&x, bytes.data() + o2, 4); std::memcpy(&y, cur + o2, 4); if (x != y && n++ < 40) { std::snprintf(b, sizeof b, " %08X:%08X/%08X", pa + o2, x, y); d += b; } }
            if (n) std::fprintf(stderr, "[FDUMPH] frame %u page %08X: %d words differ:%s\n", r.frame, pa, n, d.c_str()); } }
    }
    { std::string v; for (size_t i = 0; i < r.vals.size(); i++) { std::snprintf(b, sizeof b, " %08X", r.vals[i]); v += b; } std::fprintf(stderr, "[FDUMPV] %c frame %u:%s\n", kind, r.frame, v.c_str()); std::fprintf(stderr, "[FDUMPS] %c frame %u globalstep %08X timer+18 %08X rng %08X %08X pad0 %08X %08X pad1 %08X %08X\n", kind, r.frame, r32(0x089D5EACu), r32(r32(0x089D69E0u) + 0x18u), r32(0x09AF84D0u), r32(0x09AFB89Cu), r32(0x08C15B90u + 0x44u), r32(0x08C15B90u + 0x48u), r32(0x08C15B90u + 0x60u + 0x44u), r32(0x08C15B90u + 0x60u + 0x48u)); }
    {   // PSPRECOMP_ROLLBACK_FDUMP_LB=1: both fighters' lock blocks (fighter +0x5AC, 0x600 bytes), live words, as [FDUMPL] lines at the pseudo address F0000000 + side * 0x1000 + offset
        static const bool lb = ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP_LB") != nullptr;
        const uint32_t bt = r32(0x089D6A10u);
        if (lb && bt >= 0x08800000u && bt < 0x0A000000u) for (uint32_t side = 0; side < 2; side++) {
            const uint32_t f = r32(bt + 56u + 4u * side), blk = (f >= 0x08800000u && f < 0x0A000000u) ? r32(f + 0x5ACu) : 0u;
            if (blk < 0x08800000u || blk + 0x600u > 0x0A000000u) continue;
            for (uint32_t o = 0; o < 0x600u; o += 64) { std::string w; for (uint32_t i = 0; i < 64; i += 4) { std::snprintf(b, sizeof b, " %08X", r32(blk + o + i)); w += b; }
                std::fprintf(stderr, "[FDUMPL] %c frame %u %08X:%s\n", kind, r.frame, 0xF0000000u + side * 0x1000u + o, w.c_str()); }
        }
    }
    {   // PSPRECOMP_ROLLBACK_FDUMP_CAM=1: the camera manager (camera.cpp) hashed in 256-byte chunks up to +0xA00 ([FDUMPC]): which part of it differs between the copies first
        static const bool cam = ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP_CAM") != nullptr;
        const uint32_t mgr = cam ? dissidia_camera_manager() : 0u;
        if (mgr >= 0x08800000u && mgr + 0xA00u < 0x0A000000u) {
            std::string w; for (uint32_t o = 0; o < 0xA00u; o += 0x100u) { uint32_t h = 2166136261u; for (uint32_t i = 0; i < 0x100u; i += 4) { h ^= r32(mgr + o + i); h *= 16777619u; } std::snprintf(b, sizeof b, " %08X", h); w += b; }
            std::fprintf(stderr, "[FDUMPC] %c frame %u%s\n", kind, r.frame, w.c_str());
        }
    }
    {   // PSPRECOMP_ROLLBACK_FDUMP_FB=<hex offsets>,... (e.g. 500,1000): those 256-byte blocks of both fighters' structs, live words, as [FDUMPL] lines at E0000000 + side * 0x2000 + offset
        static const std::vector<uint32_t> fb = [] { std::vector<uint32_t> v; if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP_FB")) for (const char* q = e; *q;) { v.push_back(static_cast<uint32_t>(std::strtoul(q, nullptr, 16)) & ~0xFFu); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } return v; }();
        const uint32_t bt = r32(0x089D6A10u);
        if (!fb.empty() && bt >= 0x08800000u && bt < 0x0A000000u) for (uint32_t side = 0; side < 2; side++) {
            const uint32_t f = r32(bt + 56u + 4u * side);
            if (f < 0x08800000u || f + 0x1100u > 0x0A000000u) continue;
            for (uint32_t base : fb) for (uint32_t o = base; o < base + 0x100u; o += 64) { std::string w; for (uint32_t i = 0; i < 64; i += 4) { std::snprintf(b, sizeof b, " %08X", r32(f + o + i)); w += b; }
                std::fprintf(stderr, "[FDUMPL] %c frame %u %08X:%s\n", kind, r.frame, 0xE0000000u + side * 0x2000u + o, w.c_str()); }
        }
    }
    static const std::vector<uint32_t> pages = [] { std::vector<uint32_t> v; if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP_PAGES")) for (const char* q = e; *q;) { v.push_back(static_cast<uint32_t>(std::strtoul(q, nullptr, 16))); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } return v; }();   // guest page addresses: their lines, with the words
    for (uint32_t a : pages) {
        const uint32_t pg = psp_off(a) >> PAGE_SHIFT;
        for (uint32_t l = 0; l < 64; l++) { const uint32_t ln = pg * 64 + l; if (!lhash[ln]) continue;
            std::string w; for (int i = 0; i < 64; i += 4) { uint32_t x; std::memcpy(&x, shadow + static_cast<size_t>(ln) * LINE + i, 4); std::snprintf(b, sizeof b, " %08X", x); w += b; }
            std::fprintf(stderr, "[FDUMPL] %c frame %u %08X:%s\n", kind, r.frame, 0x08000000u + ln * 64, w.c_str()); }
    }
}
// diagnostic (PSPRECOMP_ROLLBACK_FWORDS=1): both slot fighters' 0x1300 bytes after each recorded pass; a VERIFY difference lists the words that differ
bool fw_on() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_FWORDS") != nullptr; return on; }
std::map<uint32_t, std::vector<uint8_t>> g_fw;
void fw_snap(std::vector<uint8_t>* out) {
    out->assign(2 * 0x1300, 0);
    uint32_t bs; std::memcpy(&bs, g_ram + psp_off(0x089D6A10u), 4);
    if (bs < 0x08800000u || bs >= 0x0A000000u) return;
    for (int k = 0; k < 2; k++) { uint32_t a; std::memcpy(&a, g_ram + psp_off((bs + 56u + 4u * k)), 4); if (a >= 0x08800000u && a + 0x1300u < 0x0A000000u) std::memcpy(out->data() + k * 0x1300, g_ram + psp_off(a), 0x1300); }
}
void fw_record(uint32_t frame) { if (!fw_on()) return; fw_snap(&g_fw[frame]); while (g_fw.size() > 40) g_fw.erase(g_fw.begin()); }
void fw_dump(uint32_t frame) {   // both slot fighters as hex words (a NETSYNC difference: the two copies' dumps are diffed offline)
    if (!fw_on()) return; auto it = g_fw.find(frame); if (it == g_fw.end()) { std::fprintf(stderr, "[FWDUMP] frame %u: not kept\n", frame); return; }
    for (size_t o = 0; o < it->second.size(); o += 0x100) { std::string out; char b[16]; for (size_t q = o; q < o + 0x100 && q + 4 <= it->second.size(); q += 4) { uint32_t x; std::memcpy(&x, it->second.data() + q, 4); std::snprintf(b, sizeof b, " %08X", x); out += b; }
        std::fprintf(stderr, "[FWDUMP] frame %u f%d+%03X:%s\n", frame, static_cast<int>(o / 0x1300), static_cast<unsigned>(o % 0x1300), out.c_str()); }
}
void fw_compare(uint32_t frame) {
    if (!fw_on()) return; auto it = g_fw.find(frame); if (it == g_fw.end()) return;
    std::vector<uint8_t> now; fw_snap(&now); int n = 0; std::string out; char b[64];
    for (size_t o = 0; o + 4 <= now.size(); o += 4) { uint32_t x, y; std::memcpy(&x, now.data() + o, 4); std::memcpy(&y, it->second.data() + o, 4); if (x != y && n++ < 48) { std::snprintf(b, sizeof b, " f%d+%03X:%08X/%08X", static_cast<int>(o / 0x1300), static_cast<unsigned>(o % 0x1300), x, y); out += b; } }
    if (n) std::fprintf(stderr, "[FWORDS] frame %u: %d words differ (now/before):%s\n", frame, n, out.c_str());
}
// diagnostic: foreign lines (not undone) inside the slot fighters: simulation state there is kept from the guessed timeline by a rollback with corrected pads
void fighter_foreign_log(const char* when) {
    uint32_t bs; std::memcpy(&bs, g_ram + psp_off(0x089D6A10u), 4); if (bs < 0x08800000u || bs >= 0x0A000000u) return;
    for (uint32_t k = 0; k < 2; k++) { uint32_t a; std::memcpy(&a, g_ram + psp_off((bs + 56u + 4u * k)), 4); if (a < 0x08800000u || a >= 0x0A000000u) continue;
        std::string out; char b[24]; int n = 0;
        for (uint32_t o = 0; o < 0x1300u; o += LINE) { const uint32_t line = psp_off((a + o)) / LINE; if (is_foreign(line)) { n++; std::snprintf(b, sizeof b, " +%03X", ((a + o) & ~(LINE - 1)) - a); out += b; } }
        std::fprintf(stderr, "[ROLLBACK] %s: slot %u fighter %08X has %d foreign lines:%s\n", when, k, a, n, out.c_str()); }
}
// PSPRECOMP_ROLLBACK_RS_PARTLOG: the two slot fighters as played, per frame, to name the words a replay has otherwise
std::map<uint32_t, std::vector<uint32_t>> g_part_act;
std::vector<uint32_t> part_act() { std::vector<uint32_t> v; const uint32_t bs = r32(0x089D6A10u); if (bs >= 0x08800000u && bs < 0x0A000000u) for (uint32_t k = 0; k < 2; k++) { const uint32_t a = r32(bs + 56u + 4u * k); for (uint32_t o = 0; o < 0x12D0u; o += 4u) v.push_back(a >= 0x08800000u && a < 0x0A000000u ? r32(a + o) : 0u); } return v; }
bool partlog() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_PARTLOG") != nullptr; return v; }
void stamp_full(Rec& r, char kind = 'o') { if (partlog() && kind != 's') { g_part_act[r.frame] = part_act(); while (g_part_act.size() > 400) g_part_act.erase(g_part_act.begin()); } r.fh_all = h_all; r.fh_nf = h_all ^ h_fg; r.fh_exact = full_mode() || g_jm; fdump(r, kind); }
void scan_fast(Undo* u, Mode m = UNDO) {
    if (g_jm && m == UNDO) { journal_scan(u); return; }
    if (full_mode()) { for (uint32_t p : elig) scan_page(p, m, u); return; }
    scan_slice(slice_far, slice_active, m, u);
}
// Time a compare of equal pages to size the slices. (init_tracker has just copied the live memory into the shadow.)
void calibrate() {
    const size_t n = std::min<size_t>(elig.size(), 1536);
    if (!n) return;
    volatile int sink = 0;
    double per_page_ms = 0;
    for (int pass = 0; pass < 2; pass++) {   // (the first pass only faults the untouched zero pages in)
    const double t0 = now_ms();
    for (size_t i = 0; i < n; i++) { const uint32_t p = elig[i * elig.size() / n]; sink += page_differs(g_ram + (static_cast<size_t>(p) << PAGE_SHIFT), shadow + (static_cast<size_t>(p) << PAGE_SHIFT)); }
    per_page_ms = std::max(0.0002, (now_ms() - t0) / n);
    }
    double scale = 1.0;
    if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_SCAN_MS")) scale = std::max(0.1, std::atof(e));
    slice_active = static_cast<uint32_t>(std::clamp(ACTIVE_MS * scale / per_page_ms, 256.0, 8192.0));
    slice_far = static_cast<uint32_t>(std::clamp(FAR_MS * scale / per_page_ms, 64.0, 2048.0));
    slice_learn = static_cast<uint32_t>(std::clamp(LEARN_SCAN_MS * scale / per_page_ms, 256.0, 8192.0));
    std::fprintf(stderr, "[ROLLBACK] page compare %.2f us: per frame the hot pages, %u of the other pages of active blocks, %u pages of the rest of memory (%u frames for all of it), %u while learning\n",
                 per_page_ms * 1000, slice_active, slice_far, static_cast<uint32_t>((elig.size() + slice_far - 1) / slice_far), slice_learn);
}
// The GE thread reads the display lists from guest RAM while the game goes on. An undo or repair under a queued list
// would make it run through older or zeroed memory, so every restore first waits until the GE has run everything the
// game wrote.
void ge_quiesce() {
    g_ge_restore_epoch++;
    static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_NOGEWAIT") != nullptr;
    if (off) return;
    const double t0 = now_ms();
    const int r = render_queue_wait_caught_up(1000);
    const double ms = now_ms() - t0;
    st.ge_wait_us += static_cast<uint64_t>(ms * 1000); st.ge_waits++;
    if (ms > 0.05) { st.ge_wait_real++; if (r >= 0) st.ge_wait_over_us += static_cast<uint64_t>(std::clamp(t0 + ms - render_queue_idle_ms(), 0.0, ms) * 1000); }
    if (r < 0) std::fprintf(stderr, "[ROLLBACK] the GE did not catch up in 1 s before a restore\n");
    else if (ms > 15) { static int n = 0; if (n++ < 20) std::fprintf(stderr, "[ROLLBACK] waited %.1f ms for the GE before a restore\n", ms); }
}
// A re-simulated pass enqueues its display list like a live one but does not run the frame end, where the game waits
// for the GE (DrawSync). The next pass would rewrite the double-buffered list memory while the GE still reads it, so
// the GE is waited for after every re-simulated pass.
void ge_resim_sync() {
    // Test switch: wait for the GE after each re-simulated pass. It did not change the GE errors (the queue is already
    // empty after each re-simulated pass: PSPRECOMP_ROLLBACK_GEQ_DUMP=<n> prints it), so it stays off.
    static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_GESYNC") != nullptr;
    if (!on) return;
    const double t0 = now_ms();
    const int r = render_queue_wait_caught_up(1000);
    const double ms = now_ms() - t0;
    st.ge_resim_wait_us += static_cast<uint64_t>(ms * 1000); st.ge_resim_waits++;
    { static const int qd = ENV_HOT("PSPRECOMP_ROLLBACK_GEQ_DUMP") ? std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_GEQ_DUMP")) : 0; static int n = 0;   // diagnostic: the GE queue after the first n re-simulated passes
      if (n < qd) { n++; ::render_queue_dump("after a re-simulated pass"); } }
    if (r < 0) { static int n = 0; if (n++ < 10) std::fprintf(stderr, "[ROLLBACK] the GE did not catch up in 1 s after a re-simulated pass\n"); }
}
// PSPRECOMP_ROLLBACK_KEEP_GAP (default on; =0 off): ranges written between gameplay passes by drawn-only passes /
// callbacks (C_GAP, no loading pass in between) are not put back.
//
// PSPRECOMP_ROLLBACK_KEEP_LIVE=1 (opt-in): after the re-simulation, a restored line it did not rewrite gets its
// pre-rollback value back, unless it is known simulation state (ever written by a re-simulated pass, or written by a
// loading / wait pass in the window).
bool simw(uint32_t line) { return !g_simw.empty() && (g_simw[line >> 6] >> (line & 63) & 1); }
void set_simw(uint32_t line) { if (!g_simw.empty()) g_simw[line >> 6] |= 1ull << (line & 63); }
bool keep_live_on() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_KEEP_LIVE") && ENV_HOT("PSPRECOMP_ROLLBACK_KEEP_LIVE")[0] == '1'; return on; }   // OFF by default: the MISPREDICT harness split 2 of 2 runs with it (a line a guessed input made the sim write, not written by the corrected re-simulation and not yet learned as sim state, was kept); FORCE (unchanged pads) stayed exact
uint64_t g_kept_live = 0, g_kept_cand = 0;
// Keep-drawn (opt-in, PSPRECOMP_ROLLBACK_KEEP_DRAWN=1): a line that only drawn-only passes wrote in the rolled-back
// window, and that is not known simulation state (simw / gapundo), gets its pre-rollback value back after the
// re-simulation. Off because it made the fighters jerkier after rollbacks: some kept line appears to feed the drawn
// pose.
bool keep_drawn_on() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_KEEP_DRAWN") && ENV_HOT("PSPRECOMP_ROLLBACK_KEEP_DRAWN")[0] == '1'; return on; }
uint64_t g_kept_drawn = 0, g_kept_drawn_cand = 0;
bool keep_gap() { static const bool on = !(ENV_HOT("PSPRECOMP_ROLLBACK_KEEP_GAP") && ENV_HOT("PSPRECOMP_ROLLBACK_KEEP_GAP")[0] == '0'); return on; }   // default on since (FORCE 30v240: 0 VERIFY mismatches in 509 forced rollbacks); =0 off
// Lines a drawn-only pass writes that ARE simulation state. Their C_GAP ranges are undone too.
bool gapundo(uint32_t line) { return !g_gapundo.empty() && (g_gapundo[line >> 6] >> (line & 63) & 1); }
void apply_undo(const Undo& u) {
    size_t at = u.b.size();
    const bool skip_gap = !g_jm && keep_gap() && u.c.size() == u.r.size();
    for (size_t i = u.r.size(); i-- > 0;) {   // newest range first (a record can hold the same line twice)
        const auto [off, len] = u.r[i];
        at -= len;
        if (skip_gap && u.c[i] == C_GAP) {   // (except the lines marked simulation state, see g_gapundo)
            if (!g_gapundo.empty()) for (uint32_t k = 0; k < len; k += LINE) if (gapundo((off + k) / LINE)) {
                std::memcpy(g_ram + off + k, u.b.data() + at + k, LINE); std::memcpy(shadow + off + k, u.b.data() + at + k, LINE); h_set((off + k) / LINE, u.b.data() + at + k); }
            continue;
        }
        std::memcpy(g_ram + off, u.b.data() + at, len);
        std::memcpy(shadow + off, u.b.data() + at, len);
        for (uint32_t k = 0; k < len; k += LINE) h_set((off + k) / LINE, u.b.data() + at + k);
        if (!g_lundo.empty()) for (uint32_t k = 0; k < len; k += LINE) { g_lundo[(off + k) / LINE] = P_frame(); g_lsu[(off + k) / LINE] = ++g_lseq; }
    }
}
// Diagnostic (PSPRECOMP_ROLLBACK_WATCHDOG): a GE list ran into data after a CALL to `t` (psp_ge.cpp g_ge_garbage_probe): how its lines were last written / undone.
void ge_garbage_probe(uint32_t t) {
    if (g_lcls.empty() || !t) return;
    if (static bool dumped = false; !dumped) if (const char* p = ENV_HOT("PSPRECOMP_ROLLBACK_GEPROBE_RAM")) {   // (<prefix>: the guest RAM, 0x08800000..0x10000000, at the first bad list -> <prefix><pid>.bin)
        dumped = true; const std::string fn = p + std::to_string(::getpid()) + ".bin";
        if (FILE* f = std::fopen(fn.c_str(), "wb")) { std::fwrite(g_ram + 0x00800000u, 1, 0x07800000u, f); std::fclose(f); std::fprintf(stderr, "[GEPROBE] guest RAM written to %s at frame %u\n", fn.c_str(), P_frame()); }
    }
    const bool around = t & 1u; t &= ~1u;   // (bit 0: the lines around a list's first unknown command, the first unknown at line 4)
    const uint32_t base = psp_off(t) & ~(LINE - 1u);
    std::fprintf(stderr, around ? "[GEPROBE] lines around the first unknown command, from %08X," : "[GEPROBE] CALL target %08X at frame %u%s (line: class / last change frame / last undo frame / flags; class p=pass R=re-sim g=gap w=wait l=load d=drawn D=draw task o=other thread/IO T=live task):", t, P_frame(), g_resim_on ? " RESIM" : "");
    for (uint32_t k = 0; k < 8; k++) {
        const uint32_t off = base + k * LINE, l = off / LINE; if (off >= OFF_SPAN) break;
        std::fprintf(stderr, " %08X:%c/%u/%u%s%s%s%s%s", 0x08000000u + off, g_lcls[l] ? g_lcls[l] : '?', g_lfr[l], g_lundo[l], g_lsu[l] > g_lsw[l] ? " UNDONE-LAST" : "", eligible(off >> PAGE_SHIFT) ? "" : " NOT-TRACKED", is_foreign(l) ? " foreign" : "", pres_line(l) ? " pres" : "", gelist_line(l) ? " gelist" : "");
    }
    {   // who holds the target address (first 4 probes): every aligned word in user RAM / high RAM / VRAM equal to it, with its line's history
        static int scans = 0;
        if (!around && scans++ < 4) {
            std::fprintf(stderr, "\n[GEPROBE]   words holding %08X:", t);
            int hits = 0; const uint32_t want = t, want2 = psp_off(t);
            const uint32_t ranges[3][2] = {{0x00800000u, 0x03E00000u}, {0x04000000u, 0x04200000u}, {0x04800000u, 0x08000000u}};
            for (const auto& rg : ranges) for (uint32_t o = rg[0]; o < rg[1] && hits < 24; o += 4) {
                uint32_t v; std::memcpy(&v, g_ram + o, 4);
                if (v != want && v != (want2 | 0x08000000u) && v != (want2 | 0x48000000u) && v != (0x0A000000u | (t & 0xFFFFFFu)) && v != (0x08000000u | (t & 0xFFFFFFu))) continue;   // (the address, or a GE CALL / JUMP command word)
                const uint32_t l = o / LINE; hits++;
                std::fprintf(stderr, " %08X=%08X(%c/%u/%u%s%s%s)", 0x08000000u + o, v, g_lcls[l] ? g_lcls[l] : '?', g_lfr[l], g_lundo[l], g_lsu[l] > g_lsw[l] ? " UNDONE-LAST" : "", pres_line(l) ? " pres" : "", gelist_line(l) ? " gelist" : "");
            }
        }
    }
    std::fprintf(stderr, "\n[GEPROBE]   words at the target:");
    for (uint32_t k = 0; k < 16; k++) std::fprintf(stderr, " %08X", r32((t & ~3u) + k * 4u));
    std::fprintf(stderr, "\n");
}

uint32_t state_hash(std::vector<uint32_t>* keep = nullptr) {
    static std::vector<uint32_t> v;
    v.resize(dissidia_state_max());
    const int n = dissidia_state_values(v.data(), static_cast<int>(v.size()));
    if (keep) keep->assign(v.begin(), v.begin() + n);
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) for (int k = 0; k < 4; k++) { h ^= (v[i] >> (8 * k)) & 0xFFu; h *= 16777619u; }
    return n ? h : 0;
}

// The state hash (and its values) of the frames played in lock step while the foreign lines are learned: there are no undo records yet, but the
// checks can start at frame 10 and a difference from the first frame on shows up (and says which value) instead of the first check being at frame 170.
struct Early { uint32_t hash = 0; std::vector<uint32_t> vals; uint32_t fh_all = 0, fh_nf = 0; bool fh_exact = false; };
std::map<uint32_t, Early> early;
void early_hash(uint32_t frame) {
    if (frame == 0xFFFFFFFFu) return;
    Early& e = early[frame];
    e.hash = state_hash(&e.vals); e.fh_all = h_all; e.fh_nf = h_all ^ h_fg; e.fh_exact = full_mode();
    if (const char* fd = ENV_HOT("PSPRECOMP_ROLLBACK_FDUMP")) {   // (the frames played in lock step without a record: their values too, kind e)
        const uint32_t lo = static_cast<uint32_t>(std::atoi(fd)); const char* c = std::strchr(fd, ','); const uint32_t hi = c ? static_cast<uint32_t>(std::atoi(c + 1)) : lo;
        if (frame >= lo && frame <= hi) { std::string v; char b[16]; for (uint32_t x : e.vals) { std::snprintf(b, sizeof b, " %08X", x); v += b; } std::fprintf(stderr, "[FDUMPV] e frame %u:%s\n", frame, v.c_str());
            std::fprintf(stderr, "[FDUMPS] e frame %u globalstep %08X timer+18 %08X rng %08X %08X pad0 %08X %08X pad1 %08X %08X\n", frame, r32(0x089D5EACu), r32(r32(0x089D69E0u) + 0x18u), r32(0x09AF84D0u), r32(0x09AFB89Cu), r32(0x08C15B90u + 0x44u), r32(0x08C15B90u + 0x48u), r32(0x08C15B90u + 0x60u + 0x44u), r32(0x08C15B90u + 0x60u + 0x48u)); }
    }
    while (early.size() > 400) early.erase(early.begin());
}

void hle_log_pass(const char* kind, uint32_t f0, uint32_t f1);
void hle_log_totals();
int hlelog_level();
struct RedoTotals {
    uint64_t rb = 0, restored = 0, same = 0, notredo = 0, diff = 0, diff_unchanged_pads = 0, resim_only = 0, nr_cls[C_NCLS] = {}, nr_pass_only = 0, lbk = 0;
    std::map<uint32_t, uint32_t> nr_pages, diff_pages;   // page -> lines not rewritten / redone-different (with unchanged pads)
} g_redo;

struct HardStats { uint64_t calls = 0, waits = 0, benign = 0, poisoned = 0, timeouts = 0, resim_calls = 0; double wait_ms = 0, max_ms = 0; std::map<std::string, uint64_t> by_name; } g_hard;
namespace sdiff { bool on(); void report(const char* why); }
bool force_strict_ok(uint32_t frame) {
    if (!P_tt() || dissidia_ttrb_guessable(frame - 4, frame - 1)) return true;
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_FORCE_STRICT_OLD") != nullptr;
    if (!old) { st.force_strict_skips++; return false; }
    static int n = 0; if (n++ < 20) std::fprintf(stderr, "[ROLLBACK] test: forced over frames %u..%u, one was delivered with every word real (no late word can reach it)\n", frame - 4, frame - 1);
    return true;
}
void log_stats(const char* why) {
    if (sdiff::on() && std::strstr(why, "over")) sdiff::report(why);
    uint64_t rb, fr, pr; P_stats(&rb, &fr, &pr);
    if (!g_both_pages.empty()) {
        std::vector<std::pair<uint32_t, uint32_t>> v; for (auto& [p, n] : g_both_pages) v.push_back({n, p});
        std::sort(v.rbegin(), v.rend()); std::string o; char b[32];
        for (size_t i = 0; i < v.size() && i < 40; i++) { std::snprintf(b, sizeof b, " %08X(%u)", 0x08000000u + (v[i].second << PAGE_SHIFT), v[i].first); o += b; }
        std::fprintf(stderr, "[BOTH] %zu pages:%s\n", v.size(), o.c_str());
    }
    if (g_jm) std::fprintf(stderr, "[ROLLBACK] journal: %llu undo lines, %llu written with the same bytes, %llu written by the game thread and a live writer in one window\n", (unsigned long long)g_j_lines, (unsigned long long)g_j_same, (unsigned long long)g_j_both);
    std::fprintf(stderr, "[ROLLBACK] %s: %llu frames tracked, undo %.0f B / %.1f lines per frame (hot pages %zu, late-found lines %llu, foreign lines %u), scan %.2f ms/frame; "
                 "%llu predicted frames, %llu rollbacks, %llu frames re-simulated (max depth %llu, %.2f ms per re-simulated frame, restore %.2f ms per rollback), %llu without undo\n",
                 why, (unsigned long long)st.frames, st.undo_n ? (double)st.undo_bytes / st.undo_n : 0.0, st.undo_n ? (double)st.undo_lines / st.undo_n : 0.0, hot.size(),
                 (unsigned long long)st.late, [] { uint32_t c = 0; for (uint64_t w : foreign) c += __builtin_popcountll(w); return c; }(),
                 st.scan_n ? st.scan_us / 1000.0 / st.scan_n : 0.0, (unsigned long long)pr, (unsigned long long)st.rollbacks, (unsigned long long)st.resim_frames,
                 (unsigned long long)st.max_depth, st.resim_frames ? st.resim_us / 1000.0 / st.resim_frames : 0.0, st.rollbacks ? st.restore_us / 1000.0 / st.rollbacks : 0.0,
                 (unsigned long long)st.no_rec);
    if (st.scan_n) std::fprintf(stderr, "[ROLLBACK] scan split per frame: hot %.2f ms (%.0f pages), active %.2f ms (%.0f), far %.2f ms (%.0f), state hash %.2f ms\n", st.t_hot / 1000.0 / st.scan_n, (double)st.n_hot / st.scan_n, st.t_act / 1000.0 / st.scan_n, (double)st.n_act / st.scan_n, st.t_far / 1000.0 / st.scan_n, (double)st.n_far / st.scan_n, st.t_hash / 1000.0 / st.scan_n);
    if (force_every()) std::fprintf(stderr, "[ROLLBACK] forced rollbacks: %llu not taken (a frame of the 4 was delivered with every word real, as no late word could reach it)\n", (unsigned long long)st.force_strict_skips);
    std::fprintf(stderr, "[ROLLBACK] pages that became hot: %llu in a 64 KB block that had a hot page, %llu in a block that had none (%llu of those after the warm-up were treated as barriers)\n", (unsigned long long)st.new_hot_active, (unsigned long long)st.new_hot_cold, (unsigned long long)st.far_barriers);
    if (!recs.empty()) { size_t hb = 0; for (const auto& r : recs) hb += r.host.size(); std::fprintf(stderr, "[ROLLBACK] host-side state: %zu B in the newest record, %zu KB over %zu records\n", recs.back().host.size(), hb / 1024, recs.size()); }
    std::fprintf(stderr, "[ROLLBACK] loading barriers %llu (lock step until the pads before it are in; only tag battles roll back across one, by design), rollbacks that did cross one %llu, resyncs %llu; IO only in drawn-only passes (no barrier) %llu\n", (unsigned long long)st.barriers, (unsigned long long)st.crossed, (unsigned long long)st.resyncs, (unsigned long long)st.gap_io);
    if (keep_drawn_on()) std::fprintf(stderr, "[ROLLBACK] keep-drawn: %llu of %llu lines only the drawn-only passes wrote kept their live value after the re-simulation\n", (unsigned long long)g_kept_drawn, (unsigned long long)g_kept_drawn_cand);
    if (keep_live_on()) std::fprintf(stderr, "[ROLLBACK] keep-live: %llu of %llu restored lines kept their live value (not written by the re-simulation, not known sim state)\n", (unsigned long long)g_kept_live, (unsigned long long)g_kept_cand);
    std::fprintf(stderr, "[ROLLBACK] depth histogram (frames re-simulated per rollback, 1..9+):");
    for (int i = 1; i < 10; i++) std::fprintf(stderr, " %llu", (unsigned long long)st.hist[i]);
    std::fprintf(stderr, "\n");
    std::fprintf(stderr, "[ROLLBACK] rollbacks refused across a barrier %llu, full-page scans after loading stretches %llu; VERIFY full-state hash (unchanged pads): %llu frames compared, %llu differ; full hash now %08X (not foreign %08X)\n", (unsigned long long)st.refused, (unsigned long long)st.full_resyncs,
                 (unsigned long long)st.verify_full_n, (unsigned long long)st.verify_full_bad, h_all, h_all ^ h_fg);
    if (g_redo.rb) {
        const RedoTotals& T = g_redo;
        std::fprintf(stderr, "[ROLLBACK] REDO totals over %llu rollbacks: %llu lines restored, %llu redone as before, %llu NOT REWRITTEN (undone, never redone; by record class pass %llu gap %llu wait %llu load %llu drawn %llu; %llu only in pass-class ranges), %llu redone different (%llu with unchanged pads), %llu written only by the re-simulation\n",
                     (unsigned long long)T.rb, (unsigned long long)T.restored, (unsigned long long)T.same, (unsigned long long)T.notredo, (unsigned long long)T.nr_cls[0], (unsigned long long)T.nr_cls[1], (unsigned long long)T.nr_cls[2], (unsigned long long)T.nr_cls[3], (unsigned long long)T.nr_cls[4],
                     (unsigned long long)T.nr_pass_only, (unsigned long long)T.diff, (unsigned long long)T.diff_unchanged_pads, (unsigned long long)T.resim_only);
        if (T.lbk) std::fprintf(stderr, "[ROLLBACK] GE-list lines a replay did not rewrite, given the first pass's bytes back: %llu\n", (unsigned long long)T.lbk);
        std::vector<std::pair<uint32_t, uint32_t>> v(T.nr_pages.begin(), T.nr_pages.end());
        std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second > y.second; });
        std::fprintf(stderr, "[ROLLBACK] REDO not-rewritten lines by page (%zu pages):", v.size());
        for (size_t i = 0; i < v.size() && i < 40; i++) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (v[i].first << 12), v[i].second);
        std::fprintf(stderr, "\n");
        if (!T.diff_pages.empty()) { std::fprintf(stderr, "[ROLLBACK] REDO different-with-unchanged-pads by page:"); int k = 0; for (auto& [pg, c] : T.diff_pages) if (k++ < 40) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (pg << 12), c); std::fprintf(stderr, "\n"); }
    }
    std::fprintf(stderr, "[ROLLBACK] GE waits: %llu before restores (%.1f ms), %llu after re-simulated passes (%.1f ms); the GE was still drawing at %llu of the restores, noticed its end %.1f ms late in all\n", (unsigned long long)st.ge_waits, st.ge_wait_us / 1000.0, (unsigned long long)st.ge_resim_waits, st.ge_resim_wait_us / 1000.0, (unsigned long long)st.ge_wait_real, st.ge_wait_over_us / 1000.0);
    std::fprintf(stderr, "[ROLLBACK] stale GE-list lines%s: %llu marked after an undo, %llu written again, %llu CALL/JUMPs from one checked (%u marked now)\n", gestale_old() ? " (off: GESTALE_OLD)" : "", (unsigned long long)g_gstale_marked, (unsigned long long)g_gstale_cleared, (unsigned long long)g_gstale_ended.load(), g_gstale_n.load());
    std::fprintf(stderr, "[ROLLBACK] GEUNDO: %llu GE-only line changes recorded for undo this battle; COLD_PASS: %llu cold-page changes found between passes filed with the pass; CATCHUP: %llu lines found by the scans before an undo\n", (unsigned long long)g_geundo_lines, (unsigned long long)g_cold_lines, (unsigned long long)g_catchup_lines); g_geundo_lines = 0; g_cold_lines = 0; g_catchup_lines = 0;
    std::fprintf(stderr, "[ROLLBACK] steady gate (%u frames): restarted by %llu loading passes, %llu barriers, %llu hard calls, %llu other\n", steady_n(), (unsigned long long)g_unsteady_by[0], (unsigned long long)g_unsteady_by[1], (unsigned long long)g_unsteady_by[2], (unsigned long long)g_unsteady_by[3]);
    hle_log_totals();
    if (g_hard.calls || g_hard.benign || g_hard.resim_calls) {
        std::fprintf(stderr, "[ROLLBACK] hard HLE calls by the game thread in gameplay passes: %llu (+%llu benign stream refills), %llu waited for the confirmed pads (%.1f ms total, max %.1f), %llu with a wrong guess (poisoned), %llu timeouts, %llu inside re-simulated frames; loading passes %llu:",
                     (unsigned long long)g_hard.calls, (unsigned long long)g_hard.benign, (unsigned long long)g_hard.waits, g_hard.wait_ms, g_hard.max_ms, (unsigned long long)g_hard.poisoned, (unsigned long long)g_hard.timeouts, (unsigned long long)g_hard.resim_calls, (unsigned long long)st.load_passes);
        for (auto& [n, c] : g_hard.by_name) std::fprintf(stderr, " %s=%llu", n.c_str(), (unsigned long long)c);
        std::fprintf(stderr, "\n");
    }
    std::fprintf(stderr, "[ROLLBACK] foreign set: learned %u lines + %zu from IO/GE ranges (%llu IO + %llu GE added, %llu expired after %u passes, %llu not added at the cap of %u)\n",
                 [] { uint32_t c = 0; for (uint64_t w : foreign) c += __builtin_popcountll(w); return c; }(), fdyn_list.size(), (unsigned long long)fdyn_added[0], (unsigned long long)fdyn_added[1], (unsigned long long)fdyn_expired, FDYN_TTL, (unsigned long long)fdyn_capped, FDYN_CAP);
    (void)rb; (void)fr;
}

bool g_test_restart_bar = false;   // PSPRECOMP_ROLLBACK_TEST_RESTART: the restarted tracking guesses nothing at its first frame
void stop() {
    if (!tracking) return;
    log_stats("battle over");
    if (skeep_on() && g_jm) std::fprintf(stderr, "[ROLLBACK] sound lines kept live (written by a sound-side writer in the sound windows): %llu\n", static_cast<unsigned long long>(g_snd_learned));
    chainchk::check("at battle over,", P_frame());
    tracking = false;
    if (g_jm) { dissidia_rbj_journal(false); g_jm = false; }
    rs_reset(); early.clear(); load_barrier = unsaved_barrier = g_unsaved_last = 0;
    noise_w.clear(); noise_at[0] = noise_at[1] = 0; g_relearn_for = 0; g_relearn_tries = 0; g_settled = 1u << 30;
    psp_mem::log("rollback stop");
    free_tracker();
}

void run_resim_pass(uint8_t* rdram, recomp_context* ctx, bool full = false, uint32_t mask = 1) {
    recomp_context saved = *ctx;
    ctx->r[5] = mask; ctx->r[6] = mask;   // the pass type that delivered the frame (the loader runs the root list with mask 2)
    std::vector<std::pair<uint32_t, uint32_t>> flags;
    uint32_t t = r32(ROOT_LIST + 4u);
    for (int i = 0; (!full || g_jm) && i < 100 && t >= 0x08800000u && t < 0x0A000000u; i++, t = r32(t + 52u)) {
        if (g_jm) {   // (journal: every root task but the live ones; test PSPRECOMP_ROLLBACK_RESIM_SKIP=<hex>,..: these not either, =sim: only the old sim set)
            static const std::vector<uint32_t> skip = [] { std::vector<uint32_t> v; if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_SKIP")) { const char* p = e; while (*p) { char* end; const unsigned long x = std::strtoul(p, &end, 16); if (end == p) break; v.push_back(static_cast<uint32_t>(x)); p = *end ? end + 1 : end; } } return v; }();
            static const bool only_sim = ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_SKIP") && !std::strcmp(ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_SKIP"), "sim");
            const uint32_t f = r32(t);
            bool run = !dissidia_rbj_live_task(f);
            for (uint32_t x : skip) run &= f != x;
            if (only_sim) { run = resim_ui() && f == T_UI; for (uint32_t x : T_RESIM) run |= f == x; }
            static std::set<uint32_t> told; if (told.insert(f).second && told.size() < 64) std::fprintf(stderr, "[ROLLBACK] re-simulation root task %08X: %s\n", f, run ? "runs" : "skipped");
            if (!run) { flags.push_back({t, r32(t + 40u)}); w32(t + 40u, 0u); }
            continue;
        }
        bool keep = false;
        for (uint32_t f : T_RESIM) keep |= r32(t) == f;
        keep |= resim_ui() && r32(t) == T_UI;
        {   // test / bisect (PSPRECOMP_ROLLBACK_RESIM_EXTRA=<hex>,<hex>,..): these root-list task functions run in re-simulated passes too
            static const std::vector<uint32_t> extra = [] { std::vector<uint32_t> v; if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_EXTRA")) { const char* p = e; while (*p) { char* end; const unsigned long x = std::strtoul(p, &end, 16); if (end == p) break; v.push_back(static_cast<uint32_t>(x)); p = *end ? end + 1 : end; } } return v; }();
            for (uint32_t x : extra) keep |= r32(t) == x;
        }
        if (!keep) { flags.push_back({t, r32(t + 40u)}); w32(t + 40u, 0u); }
    }
    if (hlelog_level()) { static std::vector<std::pair<const char*, uint32_t>> v; psp_hle_gamelog_take(&v); }
    if (!P_tt()) dissidia_orb_digest(P_frame(), 'r');   // (PSPRECOMP_ORBDIG: the spheres at the start of a re-simulated pass)
    g_orig_pump(rdram, ctx);
    if (hlelog_level()) hle_log_pass("RESIM", P_frame(), P_frame());
    for (auto& f : flags) w32(f.first + 40u, f.second);
    *ctx = saved;
}

// ---- the per-rollback "restored but not rewritten" report (I2) ----
// Compares each undone line before the rollback (pre), after the undo (old) and after the re-simulation (post):
// redone-same (post == pre), NOT REWRITTEN (pre != old, post == old), redone-different, and resim-only (in no undone
// record). PSPRECOMP_ROLLBACK_REDO_RANGE=<lo>-<hi> (hex): with unchanged pads, log each word there the re-simulation
// left different ([REDOR]).
static uint32_t g_rr_lo = 0, g_rr_hi = 0;
static bool redo_range_has(uint32_t a) {
    static const bool init = [] { const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_REDO_RANGE"); if (e) std::sscanf(e, "%x-%x", &g_rr_lo, &g_rr_hi); return true; }();
    (void)init;
    return g_rr_hi > g_rr_lo && a + LINE > g_rr_lo && a < g_rr_hi;
}
static void redo_range_log(uint64_t rb, uint32_t f0, uint32_t f1, uint32_t base, const uint8_t* first, const uint8_t* resim, const char* what) {
    static uint64_t last = ~0ull; static int n = 0;
    if (last != rb) { last = rb; n = 0; }
    for (uint32_t w = 0; w < LINE && n < 40; w += 4) {
        if (base + w < g_rr_lo || base + w >= g_rr_hi) continue;
        uint32_t a0, a1; std::memcpy(&a0, first + w, 4); std::memcpy(&a1, resim + w, 4);
        if (a0 != a1) { n++; std::fprintf(stderr, "[REDOR] rb %llu frames %u..%u %08X: first pass %08X, re-sim %08X (%s)\n", (unsigned long long)rb, f0, f1, base + w, a0, a1, what); }
    }
}

// Diagnostic PSPRECOMP_ROLLBACK_TEXSWAP_DUMP=1: in a rollback whose re-simulation allocated or freed on the texture heap (a model / form swap; hooks_models.cpp sets
// g_rb_tex_event), every line that the re-simulation left different from the first pass or did not rewrite ([TEXSWAP] lines,
// cls = record classes | 0x40 presentation | 0x80 GE list; up to 600 per rollback, first 20 such rollbacks): what of a model swap a replay does not reproduce.
bool texswap_dump() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_TEXSWAP_DUMP") != nullptr; static int nrb = 0; static uint64_t last = ~0ull;
    if (!on || !::g_rb_tex_event) return false;
    if (last != g_redo.rb) { last = g_redo.rb; nrb++; }
    return nrb <= 20; }
void texswap_log(uint64_t rb, uint32_t f0, uint32_t f1, uint32_t line, uint8_t cls, const uint8_t* first, const uint8_t* resim, const char* what) {
    static uint64_t last = ~0ull; static int n = 0;
    if (last != rb) { last = rb; n = 0; std::fprintf(stderr, "[TEXSWAP] rb %llu frames %u..%u: a texture-heap call in the re-simulation; lines it did not reproduce:\n", (unsigned long long)rb, f0, f1); }
    if (n++ >= 600) return;
    char b[700]; int o = std::snprintf(b, sizeof b, "[TEXSWAP]   %08X cls %02X %s:", 0x08000000u + line * LINE, cls, what);
    for (uint32_t w = 0; w < LINE && o < 640; w += 4) { uint32_t a0, a1; std::memcpy(&a0, first + w, 4); std::memcpy(&a1, resim + w, 4); if (a0 != a1) o += std::snprintf(b + o, sizeof b - o, " +%02X %08X>%08X", w, a0, a1); }
    std::fprintf(stderr, "%s\n", b);
}

// Diagnostic PSPRECOMP_ROLLBACK_REDO_STRUCT=1: a re-simulation with unchanged pads must give the checked structures
// (struct_line: the fighters, their status blocks, gauges and camera controllers, the battle state) back word for word;
// every word it did not ([REDOS] address, first pass, re-sim, how the line came out) is a split source.
bool redo_struct_on() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_REDO_STRUCT") && ENV_HOT("PSPRECOMP_ROLLBACK_REDO_STRUCT")[0] == '1'; return on; }
bool struct_line(uint32_t line);
void redo_struct_log(uint64_t rb, uint32_t f0, uint32_t f1, uint32_t line, const uint8_t* first, const uint8_t* now, const char* how) {
    auto camctl = [](uint32_t l) { const uint32_t bs = r32(0x089D6A10u); if (bs < 0x08800000u || bs >= 0x0A000000u) return false; const uint32_t ad = 0x08000000u + l * LINE;
        for (int k = 0; k < 2; k++) { const uint32_t act = r32(bs + 56u + 4u * k); if (act < 0x08800000u || act >= 0x0A000000u) continue; const uint32_t c = r32(act + 0x5ACu);
            if (c >= 0x08800000u && c < 0x0A000000u && ad + LINE > c && ad < c + 0x310u) return true; } return false; };
    if (!struct_line(line) && !camctl(line)) return;
    static uint64_t last = ~0ull; static int per = 0, all = 0;
    if (last != rb) { last = rb; per = 0; }
    for (uint32_t w = 0; w < LINE; w += 4) {
        uint32_t a, b; std::memcpy(&a, first + w, 4); std::memcpy(&b, now + w, 4);
        if (a != b && per < 80 && all < 4000) { per++; all++; std::fprintf(stderr, "[REDOS] rb %llu frames %u..%u %08X: first pass %08X, re-sim %08X (%s)\n", (unsigned long long)rb, f0, f1, 0x08000000u + line * LINE + w, a, b, how); }
    }
}
struct Redo {
    std::unordered_map<uint32_t, uint32_t> idx;   // line -> index
    std::vector<uint32_t> line; std::vector<uint8_t> cls;   // cls: bit mask of the range classes the line was in
    std::vector<uint8_t> pre, old;
    std::vector<uint32_t> newl;
    void begin(size_t j) {
        for (size_t i = j; i < recs.size(); i++) {
            const Undo& u = recs[i].u;
            for (size_t k = 0; k < u.r.size(); k++) {
                const uint8_t c = k < u.c.size() ? u.c[k] : 0;
                for (uint32_t o = u.r[k].first; o < u.r[k].first + u.r[k].second; o += LINE) {
                    auto it = idx.find(o / LINE);
                    if (it == idx.end()) { idx[o / LINE] = static_cast<uint32_t>(line.size()); line.push_back(o / LINE); cls.push_back(static_cast<uint8_t>(1u << c)); }
                    else cls[it->second] |= static_cast<uint8_t>(1u << c);
                }
            }
        }
        pre.resize(line.size() * LINE);
        for (size_t i = 0; i < line.size(); i++) std::memcpy(&pre[i * LINE], g_ram + static_cast<size_t>(line[i]) * LINE, LINE);
    }
    void restored() { old.resize(line.size() * LINE); for (size_t i = 0; i < line.size(); i++) std::memcpy(&old[i * LINE], g_ram + static_cast<size_t>(line[i]) * LINE, LINE); }
    void mark_gestale(uint32_t frame) {
        for (size_t i = 0; i < line.size(); i++) if (gelist_line(line[i]) && std::memcmp(&pre[i * LINE], &old[i * LINE], LINE) != 0) {
            gstale_mark(line[i]);
            const uint32_t a = 0x08000000u + line[i] * LINE;
            if (gestale_diag() && a >= 0x09844000u && a < 0x098F0000u && g_gsd.size() < 64 && g_gsd_logged < 200) { GsDiag d; d.frame = frame; std::memcpy(d.first, &pre[i * LINE], 64); std::memcpy(d.restored, &old[i * LINE], 64); g_gsd[line[i]] = d; }
        }
    }
    void note_new(const Undo& u) { for (auto& [o, n] : u.r) for (uint32_t k = 0; k < n; k += LINE) newl.push_back((o + k) / LINE); }
    void finish(uint32_t f0, uint32_t f1, bool pads_same) {
        RedoTotals& T = g_redo; T.rb++;
        uint64_t restored = 0, same = 0, nr = 0, df = 0, nrc[C_NCLS] = {}, nr_pass = 0;
        std::map<uint32_t, uint32_t> pg, dpg;
        for (size_t i = 0; i < line.size(); i++) {
            const uint8_t* post = g_ram + static_cast<size_t>(line[i]) * LINE;
            const bool changed = std::memcmp(&pre[i * LINE], &old[i * LINE], LINE) != 0;
            if (!changed) continue;
            restored++;
            if (!std::memcmp(post, &pre[i * LINE], LINE)) same++;
            else if (!std::memcmp(post, &old[i * LINE], LINE)) {
                nr++; pg[line[i] / 64]++;
                if (pads_same && redo_range_has(0x08000000u + line[i] * LINE)) redo_range_log(T.rb, f0, f1, 0x08000000u + line[i] * LINE, &pre[i * LINE], post, "NOT REWRITTEN");
                if (pads_same && redo_struct_on()) redo_struct_log(T.rb, f0, f1, line[i], &pre[i * LINE], post, "not rewritten");
                if (pads_same && texswap_dump()) texswap_log(T.rb, f0, f1, line[i], cls[i] | (pres_line(line[i]) ? 0x40 : 0) | (gelist_line(line[i]) ? 0x80 : 0), &pre[i * LINE], post, "NOT REWRITTEN");
                // Test: PSPRECOMP_ROLLBACK_LISTBUF_KEEP=1: a GE-list line the replay (unchanged pads) did not rewrite
                // gets the first pass's bytes back, instead of the window's start: the restored bytes are an older
                // frame's list, whose CALLs can point into a block a model swap in the window re-laid out.
                { static const bool lbk = ENV_HOT("PSPRECOMP_ROLLBACK_LISTBUF_KEEP") && ENV_HOT("PSPRECOMP_ROLLBACK_LISTBUF_KEEP")[0] == '1';
                  if (lbk && pads_same && gelist_line(line[i])) { const uint32_t o = line[i] * LINE; std::memcpy(g_ram + o, &pre[i * LINE], LINE); std::memcpy(shadow + o, &pre[i * LINE], LINE); h_set(line[i], &pre[i * LINE]); T.lbk++; } }
                for (int c = 0; c < C_NCLS; c++) if (cls[i] >> c & 1) nrc[c]++;
                if (cls[i] == 1) nr_pass++;
                T.nr_pages[line[i] / 64]++;
            } else {
                df++; if (pads_same) dpg[line[i] / 64]++;
                if (pads_same && redo_range_has(0x08000000u + line[i] * LINE)) redo_range_log(T.rb, f0, f1, 0x08000000u + line[i] * LINE, &pre[i * LINE], post, "redone different");
                if (pads_same && redo_struct_on()) redo_struct_log(T.rb, f0, f1, line[i], &pre[i * LINE], post, "redone different");
                if (pads_same && texswap_dump()) texswap_log(T.rb, f0, f1, line[i], cls[i] | (pres_line(line[i]) ? 0x40 : 0) | (gelist_line(line[i]) ? 0x80 : 0), &pre[i * LINE], post, "redone different");
                // diagnostic PSPRECOMP_ROLLBACK_REDO_WORDS=<n>: the words a re-simulation with unchanged pads wrote differently (first n rollbacks; presentation / GE list lines left out)
                static const int rw = ENV_HOT("PSPRECOMP_ROLLBACK_REDO_WORDS") ? std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_REDO_WORDS")) : 0;   // (=<n>:<frame>: from that frame on)
                static const uint32_t rw_from = [] { const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_REDO_WORDS"); const char* c = e ? std::strchr(e, ':') : nullptr; return c ? static_cast<uint32_t>(std::atoi(c + 1)) : 0u; }();
                if (f0 < rw_from) continue;
                static int rw_rb = 0; static uint32_t rw_last = 0xFFFFFFFFu; static int rw_n = 0;
                if (pads_same && rw > 0 && !pres_line(line[i]) && !gelist_line(line[i])) {
                    if (rw_last != T.rb) { rw_last = T.rb; rw_rb++; rw_n = 0; }
                    if (rw_rb <= rw && rw_n < 60) for (uint32_t w = 0; w < LINE; w += 4) {
                        uint32_t a0, a1; std::memcpy(&a0, &pre[i * LINE + w], 4); std::memcpy(&a1, post + w, 4);
                        if (a0 != a1 && rw_n++ < 60) std::fprintf(stderr, "[REDOW] rb %llu frames %u..%u %08X: first pass %08X, re-sim %08X\n", (unsigned long long)T.rb, f0, f1, 0x08000000u + line[i] * LINE + w, a0, a1);
                    }
                }
            }
        }
        uint64_t only = 0; for (uint32_t l : newl) if (!idx.count(l)) only++;
        T.restored += restored; T.same += same; T.notredo += nr; T.diff += df; T.resim_only += only;
        for (int c = 0; c < C_NCLS; c++) T.nr_cls[c] += nrc[c];
        T.nr_pass_only += nr_pass;
        if (pads_same) { T.diff_unchanged_pads += df; for (auto& [p, c] : dpg) T.diff_pages[p] += c; }
        if (log_on() || force_every() || T.rb <= 3) {
            std::fprintf(stderr, "[ROLLBACK] REDO frames %u..%u (pads %s): %llu lines restored by the undo: %llu redone as before, %llu NOT REWRITTEN (by record class: pass %llu gap %llu wait %llu load %llu drawn %llu; only in pass-class ranges %llu), %llu redone different%s; %llu lines written by the re-simulation that no undone record held",
                         f0, f1, pads_same ? "unchanged" : "changed", (unsigned long long)restored, (unsigned long long)same, (unsigned long long)nr, (unsigned long long)nrc[0], (unsigned long long)nrc[1], (unsigned long long)nrc[2], (unsigned long long)nrc[3], (unsigned long long)nrc[4],
                         (unsigned long long)nr_pass, (unsigned long long)df, pads_same && df ? " (UNCHANGED PADS: not exact)" : "", (unsigned long long)only);
            std::vector<std::pair<uint32_t, uint32_t>> v(pg.begin(), pg.end());
            std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second > y.second; });
            std::fprintf(stderr, "; not-rewritten pages:");
            for (size_t i = 0; i < v.size() && i < 8; i++) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (v[i].first << 12), v[i].second);
            if (pads_same && !dpg.empty()) { std::fprintf(stderr, "; different pages:"); int k = 0; for (auto& [p, c] : dpg) if (k++ < 8) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (p << 12), c); }
            std::fprintf(stderr, "\n");
        }
    }
};

void pd_forget_from(uint32_t from);
void dump_recs(const char* why) {
    std::fprintf(stderr, "[ROLLBACK] records (%s): %zu, frames", why, recs.size());
    for (size_t i = recs.size() > 24 ? recs.size() - 24 : 0; i < recs.size(); i++) std::fprintf(stderr, " %u%s", recs[i].frame, recs[i].done ? "" : "?");
    std::fprintf(stderr, "\n");
}
// What a re-simulation must leave as the live frame had it. The presentation lines (display object
// 0x09AF67C0..0x09AF6840, GU context 0x09AF6800, list double buffer 0x09AF6A00): the scene task FUN_08865278 flips the
// GU buffers in every re-simulated frame, which draws nothing, so the next frame would draw into one buffer and show
// the other. PSPRECOMP_ROLLBACK_PRESENT_KEEP=0: off.
static const bool pkeep = !(ENV_HOT("PSPRECOMP_ROLLBACK_PRESENT_KEEP") && ENV_HOT("PSPRECOMP_ROLLBACK_PRESENT_KEEP")[0] == '0');
constexpr uint32_t P_LINES[] = {0x09AF67C0u, 0x09AF6800u, 0x09AF6A00u};
// Also kept: the per-frame parity words, which toggle on every frame (drawn-only ones too) and choose the switch back
// to the draw buffer after each render-to-texture pass. A re-simulation runs only gameplay frames, so it would leave
// them out of step.
constexpr uint32_t P_WORDS[] = {0x08C11660u, 0x09AE9D1Cu, 0x09AE9D34u};
static const bool wkeep = pkeep && !(ENV_HOT("PSPRECOMP_ROLLBACK_PARITY_KEEP") && ENV_HOT("PSPRECOMP_ROLLBACK_PARITY_KEEP")[0] == '0');
// 0x09AE9D1C is the EX Force sphere manager's billboard double-buffer index (manager *(0x08ABBDF8) = 0x09AE9C5C,
// +0xC0), a true parity word. 0x09AE9D34 is its +0xD8..+0xDB: only +0xDB ("Update ran this frame") toggles per frame
// and is kept; +0xDA is the stop switch (set at a KO) and +0xD8 / +0xD9 are enable flags, which a replay must have from
// its own frame.
static const uint32_t P_WMASK[3] = {0xFFFFFFFFu, 0xFFFFFFFFu, ENV_HOT("PSPRECOMP_ROLLBACK_PARITY_D8_OLD") ? 0xFFFFFFFFu : 0xFF000000u};
inline uint32_t pw_merge(int k, uint32_t cur, uint32_t keep) { return (cur & ~P_WMASK[k]) | (keep & P_WMASK[k]); }
// Also kept: the display-list buffers the scene task builds into (both halves of the GU double buffer and the game's
// own list areas). Re-simulated frames' lists are dropped, but would overwrite the list the live frame just built, so
// the GE would draw a partial frame.
constexpr uint32_t P_RANGES[2][2] = {{0x0997D000u, 0x09983000u}, {0x09AF0000u, 0x09AF4800u}};
// The sound system is kept live too. Its memory is written by the sound task and refill callback, which a rollback
// never re-runs, and by the scene task (0x0999C200), which it does; undone and partly redone, the two sides disagree
// about the queue and the stream and the sound breaks. PSPRECOMP_ROLLBACK_SOUND_KEEP=0: off.
static const bool skeep = skeep_on();
// The first sound range ends at the menu heap object when that lies inside it: past it are the heap's object (end /
// used / hint) and blocks the sim allocates (HUD nodes, a call-in's portrait), which must keep the re-simulated state.
uint32_t s_end(int k) {
    if (k != 0) return S_RANGES[k][1];
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_SKEEP_HEAP_OLD") != nullptr;
    if (old) return S_RANGES[0][1];
    const uint32_t m = r32(0x089D7830u);
    uint32_t end = S_RANGES[0][1];
    if (m >= 0x08800000u && m < 0x0A000000u) for (uint32_t off : {4u, 8u}) { const uint32_t h = r32(m + off); if (h > S_RANGES[0][0] && h < end) end = h & ~(LINE - 1u); }
    return end;
}
static const bool lkeep = pkeep && ENV_HOT("PSPRECOMP_ROLLBACK_LIST_KEEP") && ENV_HOT("PSPRECOMP_ROLLBACK_LIST_KEEP")[0] == '1';
struct LiveKeep {
    uint8_t pres[3][LINE] = {}; uint32_t pwords[3] = {};
    std::vector<uint32_t> sl;   // the sound lines at the capture (snd_line, up to s_end) and their bytes
    std::vector<uint8_t> slist, plist;
    // The frame timer's vcount of the last flip (*(0x089D69E0)+0x0C) is the real frame's pacing: put back by the undo it was
    // a whole window old, the next frame waited one vblank only, and at 30 fps the copy gained 16.7 ms per rollback.
    uint32_t tvc_at = 0, tvc = 0;
    void capture() {
        { static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_LASTFLIP_OLD") != nullptr;   // =1: put back
          const uint32_t tm = old ? 0u : r32(0x089D69E0u); tvc_at = tm >= 0x08800000u && tm < 0x0A000000u ? tm + 0x0Cu : 0; if (tvc_at) tvc = r32(tvc_at); }
        if (pkeep) for (int k = 0; k < 3; k++) std::memcpy(pres[k], g_ram + psp_off(P_LINES[k]), LINE);
        if (wkeep) for (int k = 0; k < 3; k++) pwords[k] = r32(P_WORDS[k]);
        if (skeep) { slist.clear(); sl.clear(); for (int k = 0; k < 4; k++) for (uint32_t a = S_RANGES[k][0], e = s_end(k); a < e; a += LINE) { const uint32_t l = psp_off(a) / LINE;
            if (snd_line(l)) { sl.push_back(l); slist.insert(slist.end(), g_ram + l * LINE, g_ram + (l + 1) * LINE); } } }
        if (lkeep) { plist.clear(); for (auto& r : P_RANGES) plist.insert(plist.end(), g_ram + psp_off(r[0]), g_ram + psp_off(r[1])); }
    }
    void before_pass() {
        if (pkeep) for (int k = 0; k < 3; k++) std::memcpy(g_ram + psp_off(P_LINES[k]), pres[k], LINE);
        if (wkeep) for (int k = 0; k < 3; k++) w32(P_WORDS[k], pw_merge(k, r32(P_WORDS[k]), pwords[k]));
    }
    void restore() {
        if (tvc_at) { const uint32_t o = psp_off(tvc_at); w32(tvc_at, tvc); std::memcpy(shadow + o, g_ram + o, 4); const uint32_t lo = o & ~(LINE - 1u); h_set(lo / LINE, shadow + lo); }
        if (pkeep) for (int k = 0; k < 3; k++) { const uint32_t o = psp_off(P_LINES[k]); std::memcpy(g_ram + o, pres[k], LINE); std::memcpy(shadow + o, pres[k], LINE); h_set(o / LINE, pres[k]); }
        if (wkeep) for (int k = 0; k < 3; k++) { const uint32_t o = psp_off(P_WORDS[k]); w32(P_WORDS[k], pw_merge(k, r32(P_WORDS[k]), pwords[k])); std::memcpy(shadow + o, g_ram + o, 4); const uint32_t lo = o & ~(LINE - 1u); h_set(lo / LINE, shadow + lo); }
        if (skeep) for (size_t i = 0; i < sl.size(); i++) { const uint32_t o = sl[i] * LINE; const uint8_t* b = slist.data() + i * LINE;
            if (std::memcmp(g_ram + o, b, LINE)) { std::memcpy(g_ram + o, b, LINE); std::memcpy(shadow + o, b, LINE); h_set(sl[i], b); } }
        if (lkeep) { size_t at = 0; for (auto& r : P_RANGES) { const uint32_t o0 = psp_off(r[0]), n = r[1] - r[0];
            for (uint32_t o = 0; o < n; o += LINE) if (std::memcmp(g_ram + o0 + o, plist.data() + at + o, LINE)) { std::memcpy(g_ram + o0 + o, plist.data() + at + o, LINE); std::memcpy(shadow + o0 + o, plist.data() + at + o, LINE); h_set((o0 + o) / LINE, plist.data() + at + o); }
            at += n; } }
    }
};
// The handle heaps' headers (sound heap 0x09B4CF80, effect pool 0x09B4D420: +0 base, +4 size,
// +8 align, +12 list head, +16 next id; FUN_088A0CF8 / FUN_08867310) lie in sound window 1, and only gameplay code
//   writes them (the loads' allocations), but the rest of 0x09B4CF80's line is a live sound object (+28 / +36, written
//   by the sound task every frame), so the lines stay live.
namespace hhw {
constexpr uint32_t BASE[2] = {0x09B4CF80u, 0x09B4D420u}; constexpr int NW = 5;
bool old() { static const bool o = ENV_HOT("PSPRECOMP_ROLLBACK_HEAPHDR_OLD") != nullptr; return o; }
using W = std::array<uint32_t, 2 * NW>;
W g_prev{};   // the words as the next pass begins
W read() { W w{}; for (int h = 0; h < 2; h++) for (int k = 0; k < NW; k++) w[h * NW + k] = r32(BASE[h] + 4u * k); return w; }
void write(const W& w) {
    for (int h = 0; h < 2; h++) {
        for (int k = 0; k < NW; k++) w32(BASE[h] + 4u * k, w[h * NW + k]);
        const uint32_t o = psp_off(BASE[h]) & ~(LINE - 1u); std::memcpy(shadow + o, g_ram + o, LINE); h_set(o / LINE, g_ram + o);
    }
}
}  // namespace hhw
// Diagnostic PSPRECOMP_ROLLBACK_RESIM_TRACE=1: what the re-simulated passes see and do (loading-loop excursion vs a normal rollback).
uint32_t g_rs_n[5] = {}, g_rs_first[5] = {}, g_load_resim_fixed = 0;
bool g_rb_from_m2 = false;   // the rollback was taken at the start of a loading (mask-2) pass
bool resim_trace() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_TRACE") != nullptr; return on; }
uint32_t trace_fighter0() { const uint32_t bs = r32(0x089D6A10u); if (bs < 0x08800000u || bs >= 0x0A000000u) return 0; const uint32_t a = r32(bs + 56u); return (a >= 0x08800000u && a < 0x0A000000u) ? a : 0; }
uint32_t a_f0() { return trace_fighter0() ? r32(trace_fighter0() + 0x3CC) : 0; }
void resim_trace_list(const char* tag, uint32_t frame) {
    std::string s; uint32_t n = 0, orf = 0;
    for (uint32_t t = r32(ROOT_LIST + 4u); t >= 0x08800000u && t < 0x0A000000u && n < 100; t = r32(t + 52u), n++) { orf |= r32(t + 40u); char b[40]; std::snprintf(b, sizeof b, " %08X:%X", r32(t), r32(t + 40u)); s += b; }
    if (std::strcmp(tag, "pre ") == 0) { static int nd[2] = {0, 0}; if (nd[g_rb_from_m2]++ < 1) { for (uint32_t t = r32(ROOT_LIST + 4u), k = 0; t >= 0x08800000u && t < 0x0A000000u && k < 40; t = r32(t + 52u), k++) { std::string w; char b[16]; for (uint32_t o = 0; o < 0x40; o += 4) { std::snprintf(b, sizeof b, " %X", r32(t + o)); w += b; } std::fprintf(stderr, "[RSTRACE]   task@%08X m2=%d%s\n", t, (int)g_rb_from_m2, w.c_str()); } std::string hd; char b[16]; for (uint32_t o = 0; o < 0x30; o += 4) { std::snprintf(b, sizeof b, " %X", r32(ROOT_LIST + o)); hd += b; } std::fprintf(stderr, "[RSTRACE]   rootlist@%08X%s\n", ROOT_LIST, hd.c_str()); } }
    const uint32_t tm = r32(0x089D69E0u), a = trace_fighter0();
    { std::string w; char b[16]; for (uint32_t o = 0; o < 0x30; o += 4) { std::snprintf(b, sizeof b, " %X", r32(0x08B8766Cu + o)); w += b; } std::fprintf(stderr, "[RSTRACE]   sceneobj@08B8766C:%s\n", w.c_str()); }
    std::fprintf(stderr, "[RSTRACE]   pausemask %08X %08X (0x089C7FC0/C4) f0.388/38C %08X %08X\n", r32(0x089C7FC0u), r32(0x089C7FC4u), a ? r32(a + 0x388) : 0, a ? r32(a + 0x38C) : 0);
    if (a) std::fprintf(stderr, "[RSTRACE]   f0 %08X: +320 %08X %08X %08X %08X | +1A0 %08X %08X %08X %08X | +3C8 %08X %08X %08X %08X\n", a, r32(a + 0x320), r32(a + 0x324), r32(a + 0x328), r32(a + 0x32C), r32(a + 0x1A0), r32(a + 0x1A4), r32(a + 0x1A8), r32(a + 0x1AC), r32(a + 0x3C8), r32(a + 0x3CC), r32(a + 0x3D0), r32(a + 0x3D4));
    { const uint32_t sm = r32(0x089D5EA8u), bs = r32(0x089D6A10u); const bool ok1 = sm >= 0x08800000u && sm < 0x0A000000u, ok2 = bs >= 0x08800000u && bs < 0x0A000000u;
      std::fprintf(stderr, "[RSTRACE]   slowmo(%08X %08X %08X) f0(+3CC %08X +380 %08X +388 %08X +3A0 %08X) bs(+40 %X +44 %X +48 %X +4C %X +50 %X +54 %X)\n", ok1 ? r32(sm) : 0, ok1 ? r32(sm + 4) : 0, ok1 ? r32(sm + 8) : 0, a_f0(), trace_fighter0() ? r32(trace_fighter0() + 0x380) : 0, trace_fighter0() ? r32(trace_fighter0() + 0x388) : 0, trace_fighter0() ? r32(trace_fighter0() + 0x3A0) : 0,
                   ok2 ? r32(bs + 0x40) : 0, ok2 ? r32(bs + 0x44) : 0, ok2 ? r32(bs + 0x48) : 0, ok2 ? r32(bs + 0x4C) : 0, ok2 ? r32(bs + 0x50) : 0, ok2 ? r32(bs + 0x54) : 0); }
    { const uint32_t nt = dissidia_comm_rb_net_addr(); if (nt >= 0x08800000u && nt < 0x0A000000u) { std::string w; char b[24]; for (uint32_t o = 0; o < 0x80; o += 4) { std::snprintf(b, sizeof b, " %X", r32(nt + o)); w += b; } std::snprintf(b, sizeof b, " |568: %X", r32(nt + 0x568)); w += b; std::fprintf(stderr, "[RSTRACE]   net@%08X:%s\n", nt, w.c_str()); } }
    std::fprintf(stderr, "[RSTRACE]   calls since last line: ExecTask %u(first r4 %08X) actorUpd %u(%08X) paused? %u(%08X) %u(%08X) %u(%08X)\n", g_rs_n[0], g_rs_first[0], g_rs_n[1], g_rs_first[1], g_rs_n[2], g_rs_first[2], g_rs_n[3], g_rs_first[3], g_rs_n[4], g_rs_first[4]);
    for (int k = 0; k < 5; k++) g_rs_n[k] = 0;
    std::fprintf(stderr, "[RSTRACE] %s f%u m2=%d phase=%u fightlogic=%d step=%08X timer(+4 %X +c %X +10 %X +14 %X +18 %08X) f0(+1A8 %08X +524 %08X) list n=%u:%s\n", tag, frame, (int)g_rb_from_m2, battle_phase(), (int)dissidia_fight_logic_frame(), r32(0x089D5EACu),
                 tm ? r32(tm + 4) : 0, tm ? r32(tm + 0xC) : 0, tm ? r32(tm + 0x10) : 0, tm ? r32(tm + 0x14) : 0, tm ? r32(tm + 0x18) : 0, a ? r32(a + 0x1A8) : 0, a ? r32(a + 0x524) : 0, n, s.c_str());
}
// In the game's loading loop (a 'not delivered' answer, outages over PSPRECOMP_NETLINK_LONGWAIT_MS), the live network
// task FUN_0890E794 sets the battle scene's task filter (scene +0x28 / +0x2C) to the pause filter 0x10 / 0x10, under
// which no fighter is stepped. So every re-simulated pass of a rollback taken there runs the scene with the playing
// filter (1 / 1).
bool loadresim_off() { static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_LOADRESIM_OLD") != nullptr; return old; }
void net_go_flag(uint32_t from) {   // the 'frames flow' byte the game's pause task FUN_08889138 checks (network object *(0x089D8364) +5860): the live network task clears it while it answers 'not delivered'
    const uint32_t po = r32(0x089D8364u);
    if (po < 0x08800000u || po >= 0x0A000000u || g_ram[psp_off((po + 5860u))] == 1) return;
    static int nlog = 0; if (nlog++ < 20) std::fprintf(stderr, "[ROLLBACK] re-simulation from frame %u: the network task's 'frames flow' byte was %u (the game's wait state), set to 1\n", from, (unsigned)g_ram[psp_off((po + 5860u))]);
    g_ram[psp_off((po + 5860u))] = 1; g_load_resim_fixed++;
}
// the host took a rollback in its loading loop during a summon cut-in and found the loop's wait value 0x10 / 0x10 in
// the scene filter, which it replaced with 1 / 1; the original passes of those frames had run the scene list with
// another filter (the hold's, or the loop's own when a frame was delivered right after the loop).
bool scenerec_old() { static const bool o = ENV_HOT("PSPRECOMP_ROLLBACK_SCENEREC_OLD") != nullptr; return o; }
uint32_t g_pass_scm = 0xFFFFFFFFu, g_pass_scv = 0;      // the live pass being recorded: the first filter the scene list ran with
uint32_t g_resim_scm = 0xFFFFFFFFu, g_resim_scv = 0;    // the re-simulated pass: its original pass's filter
void scene_filter_play(uint32_t from) {
    for (uint32_t t = r32(ROOT_LIST + 4u), n = 0; t >= 0x08800000u && t < 0x0A000000u && n < 100; t = r32(t + 52u), n++) {
        if (r32(t) != 0x08865278u) continue;
        const uint32_t so = r32(t + 4u);
        if (resim_trace()) { const uint32_t bs = r32(0x089D6A10u); std::fprintf(stderr, "[RSTRACE] scene_filter_play: node %08X obj %08X filter %X / %X bs+0x48..0x60: %X %X %X %X %X %X %X\n", t, so, r32(so + 0x28u), r32(so + 0x2Cu), r32(bs + 0x48), r32(bs + 0x4C), r32(bs + 0x50), r32(bs + 0x54), r32(bs + 0x58), r32(bs + 0x5C), r32(bs + 0x60)); const uint32_t po = r32(0x089D8364u); if (po >= 0x08800000u && po < 0x0A000000u) std::fprintf(stderr, "[RSTRACE]   pad obj %08X +4328 %X +5860 %X (b %02X) +4320..4340: %X %X %X %X %X %X %X %X\n", po, r32(po + 4328), r32(po + 5860), g_ram[psp_off((po + 5860))], r32(po + 4320), r32(po + 4324), r32(po + 4328), r32(po + 4332), r32(po + 4336), r32(po + 4340), r32(po + 4344), r32(po + 4348)); }
        // only the loading loop's wait value 0x10 / 0x10 is the network task's (live, never undone). A held fight
        // (summon / EX cut-in) runs the scene with the game's own pause filter 2 / 2, which is simulation state: turned
        // into 1 / 1 the re-simulated passes of a rollback taken in the hold stepped the fighters, so that copy left
        // the cut-in early (battle_clock ahead).
        static const bool hold_old = ENV_HOT("PSPRECOMP_ROLLBACK_LOADRESIM_HOLD_OLD") != nullptr;
        const bool waitval = hold_old ? (r32(so + 0x28u) != 1u || r32(so + 0x2Cu) != 1u) : (r32(so + 0x28u) == 0x10u && r32(so + 0x2Cu) == 0x10u);
        if (!hold_old && so >= 0x08800000u && so < 0x0A000000u && !waitval && (r32(so + 0x28u) != 1u || r32(so + 0x2Cu) != 1u)) {
            static int nk = 0; if (nk++ < 20) std::fprintf(stderr, "[ROLLBACK] re-simulation from frame %u: the scene's task filter %X / %X is the game's own (a held fight): kept\n", from, r32(so + 0x28u), r32(so + 0x2Cu));
        }
        if (so >= 0x08800000u && so < 0x0A000000u && waitval && !hold_old && !scenerec_old()) return;   // (the runner takes the original pass's filter, see g_resim_scm)
        if (so >= 0x08800000u && so < 0x0A000000u && waitval) {
            static int nlog = 0; if (nlog++ < 20) std::fprintf(stderr, "[ROLLBACK] re-simulation from frame %u: the scene's task filter was %X / %X (the game's wait state), run with 1 / 1\n", from, r32(so + 0x28u), r32(so + 0x2Cu));
            w32(so + 0x28u, 1u); w32(so + 0x2Cu, 1u);
        }
        return;
    }
}
// PSPRECOMP_ROLLBACK_STARTDIFF=1: what a re-simulated pass starts with that its first pass did not. Each live gameplay
// pass copies the tracked RAM (0x08800000..0x0BE00000 and the model pool 0x0C800000..0x0E780000) and host-side bytes
// into a ring of SLOTS copies. A line differing after the undo was not put back; one differing later was written
// differently. Totals every 100 rollbacks.
namespace sdiff {
constexpr int SLOTS = 10;
constexpr uint32_t R0_LO = 0x00800000u, R0_HI = 0x03E00000u, R1_LO = 0x04800000u, R1_HI = 0x06780000u;
constexpr size_t N0 = R0_HI - R0_LO, SZ = N0 + (R1_HI - R1_LO);
struct Slot { uint32_t frame = 0xFFFFFFFFu; std::vector<uint8_t> mem; std::vector<uint8_t> host; };
Slot g_slot[SLOTS];
bool on() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_STARTDIFF") != nullptr; return v; }
inline size_t at_of(uint32_t off) { return off < R0_HI ? off - R0_LO : N0 + (off - R1_LO); }
std::vector<uint8_t> g_orig; uint32_t g_orig_frame = 0xFFFFFFFFu;   // the first pass's start of the frame a replay is re-simulating (the slot before the replay's capture replaced it)
void capture(uint32_t frame, const std::vector<uint8_t>& host, bool keep_orig = false) {
    Slot& s = g_slot[frame % SLOTS];
    if (keep_orig && s.frame == frame && s.mem.size() == SZ) { g_orig.swap(s.mem); g_orig_frame = frame; }
    if (s.mem.size() != SZ) s.mem.resize(SZ);
    std::memcpy(s.mem.data(), g_ram + R0_LO, N0);
    std::memcpy(s.mem.data() + N0, g_ram + R1_LO, R1_HI - R1_LO);
    s.host = host; s.frame = frame;
}
const Slot* slot(uint32_t frame) { const Slot& s = g_slot[frame % SLOTS]; return s.frame == frame && s.mem.size() == SZ ? &s : nullptr; }
std::unordered_map<uint32_t, uint32_t> g_tot_start, g_tot_new;   // line -> rollbacks in which it differed after the undo / started differing before a later re-simulated pass
std::unordered_set<uint32_t> g_cur;                              // lines differing at the last comparison of this rollback
uint64_t g_rb = 0, g_host_rb = 0;
std::string cls(uint32_t ln, bool win) {
    std::string s;
    if (foreign[ln >> 6] >> (ln & 63) & 1) s += 'F';
    if (fdyn[ln >> 6] >> (ln & 63) & 1) s += 'D';
    if (gelist_line(ln)) s += 'G';
    if (pres_line(ln)) s += 'P';
    if (snd_line(ln)) s += 'S';
    if (rs_stack_line(ln)) s += 'K';
    if (struct_line(ln)) s += 'C';
    if (win) s += 'W';
    if (!g_lcls.empty() && ln < g_lcls.size()) { s += '/'; s += static_cast<char>(g_lcls[ln]); }
    return s.empty() ? "-" : s;
}
void line_words(char* b, size_t n, const uint8_t* first, const uint8_t* now) {
    int k = 0; size_t at = 0; b[0] = 0;
    for (int w = 0; w < 64 && k < 4; w += 4) { uint32_t x, y; std::memcpy(&x, first + w, 4); std::memcpy(&y, now + w, 4); if (x == y) continue; k++; at += std::snprintf(b + at, at < n ? n - at : 0, " +%02X:%08X/%08X", w, x, y); if (at >= n) break; }
}
// kind 0: after the undo (the start of the first re-simulated pass); kind 1: the start of a later re-simulated pass
template <class InWin> void compare(uint32_t frame, int kind, InWin in_win, uint32_t f0, uint32_t f1) {
    const Slot* s = slot(frame);
    if (!s) return;
    if (kind == 0) { g_rb++; g_cur.clear(); }
    const bool detail = g_rb <= 40;
    std::vector<uint32_t> now_diff;
    auto scan = [&](uint32_t lo, uint32_t hi) {
        for (uint32_t pg = lo; pg < hi; pg += PAGE) {
            const uint8_t* a = s->mem.data() + at_of(pg);
            if (!std::memcmp(a, g_ram + pg, PAGE)) continue;
            for (uint32_t o = 0; o < PAGE; o += LINE) if (std::memcmp(a + o, g_ram + pg + o, LINE)) now_diff.push_back((pg + o) / LINE);
        }
    };
    scan(R0_LO, R0_HI); scan(R1_LO, R1_HI);
    std::vector<uint32_t> fresh;
    for (uint32_t ln : now_diff) if (!g_cur.count(ln)) fresh.push_back(ln);
    g_cur.clear(); g_cur.insert(now_diff.begin(), now_diff.end());
    auto& tot = kind == 0 ? g_tot_start : g_tot_new;
    for (uint32_t ln : fresh) tot[ln]++;
    if (detail && !fresh.empty()) {
        std::map<std::string, uint32_t> byc; for (uint32_t ln : fresh) byc[cls(ln, in_win(ln))]++;
        std::string sc; char b[96]; for (auto& [c, n] : byc) { std::snprintf(b, sizeof b, " %s=%u", c.c_str(), n); sc += b; }
        std::fprintf(stderr, "[STARTDIFF] rb %llu (frames %u..%u) %s frame %u: %zu lines %s the first pass's start (%zu differ in all); by class:%s\n", (unsigned long long)g_rb, f0, f1,
                     kind == 0 ? "after the undo, start of" : "start of re-simulated", frame, fresh.size(), kind == 0 ? "differ from" : "NEWLY differ from", now_diff.size(), sc.c_str());
        int shown = 0;
        for (uint32_t ln : fresh) {
            const std::string c = cls(ln, in_win(ln));
            const bool boring = c.find_first_of("FDGSK") != std::string::npos && c.find('C') == std::string::npos;
            if (boring || shown >= 40) continue;
            shown++;
            char w[200]; line_words(w, sizeof w, s->mem.data() + at_of(ln * LINE), g_ram + static_cast<size_t>(ln) * LINE);
            std::fprintf(stderr, "[STARTDIFF]   %08X [%s]%s\n", 0x08000000u + ln * LINE, c.c_str(), w);
        }
    }
}
void host_compare(uint32_t frame, const std::vector<uint8_t>& replay, uint32_t f0) {
    const Slot* s = slot(frame);
    if (!s || s->host == replay) return;
    g_host_rb++;
    size_t first = 0; while (first < s->host.size() && first < replay.size() && s->host[first] == replay[first]) first++;
    if (first < 4 && s->host.size() >= 4 && replay.size() >= 4) { first = 4; while (first < s->host.size() && first < replay.size() && s->host[first] == replay[first]) first++; }   // (the sizes differ: name the first field that differs past the size word)
    if (g_host_rb <= 40) std::fprintf(stderr, "[STARTDIFF] rollback from %u: the host-side bytes at the start of re-simulated frame %u differ from the first pass's (%zu vs %zu bytes, first at byte %zu)\n", f0, frame, s->host.size(), replay.size(), first);
    if (g_host_rb <= 40 && P_tt() && first >= 4) {   // name the field: tagteam.cpp source line of its ttser call (the layout of the replay record, the state now; the record is [u32 n][tag bytes: ttser::all, pause, sched seq][age][lockhold])
        uint32_t n = 0; std::memcpy(&n, replay.data(), 4); size_t tail = 0; int nth = 0;
        const unsigned ln = first - 4 < n ? dissidia_tagteam_rb_host_where(first - 4, &tail, &nth) : 0;
        if (ln) {
            std::fprintf(stderr, "[STARTDIFF]   field: tagteam.cpp:%u call %d on the line\n", ln, nth);
            // the bytes from 16 before the first difference, both records (a map / set is [u32 count][entries]: names the key and value that differ)
            const size_t b0 = first >= 16 ? first - 16 : 0; std::string x1, x2; char hx[4];
            for (size_t i = b0; i < b0 + 48; i++) { std::snprintf(hx, sizeof hx, i < s->host.size() ? "%02X" : "--", i < s->host.size() ? s->host[i] : 0); x1 += hx; std::snprintf(hx, sizeof hx, i < replay.size() ? "%02X" : "--", i < replay.size() ? replay[i] : 0); x2 += hx; if ((i - b0) % 4 == 3) { x1 += ' '; x2 += ' '; } }
            std::fprintf(stderr, "[STARTDIFF]   bytes from %zu: first pass %s\n[STARTDIFF]   bytes from %zu: replay     %s\n", b0, x1.c_str(), b0, x2.c_str());
        }
        else std::fprintf(stderr, "[STARTDIFF]   field: %s +%zu\n", first - 4 < n ? "past ttser::all (pause / sched seq)" : "past the tag bytes (age / lockhold)", first - 4 < n ? tail : first - 4 - n);
        if (!ln && first - 4 >= n && first - 4 - n < 4 && s->host.size() >= 8 + n && replay.size() >= 8 + n) { float x, y; std::memcpy(&x, s->host.data() + 4 + n, 4); std::memcpy(&y, replay.data() + 4 + n, 4); std::fprintf(stderr, "[STARTDIFF]   battle age %.1f first pass, %.1f re-simulated (ls frame %u)\n", x, y, frame); }
    }
}
// PSPRECOMP_ROLLBACK_STARTDIFF=2 with a read-marking build: the words a re-simulated pass READ (before writing them)
// whose bytes at the pass start differed from the first pass's start: the inputs that make a replay with the same pads
// not exact.
bool reads_on() { static const bool v = on() && ENV_HOT("PSPRECOMP_ROLLBACK_STARTDIFF")[0] == '2'; return v; }
std::vector<uint8_t> g_rm; std::vector<uint32_t> g_wdiff; bool g_rm_live = false;
std::unordered_map<uint32_t, uint32_t> g_rd_tot; std::unordered_map<uint32_t, uint32_t> g_rd_frames;
void pass_begin(uint32_t frame) {
    if (!reads_on() || g_orig_frame != frame || g_orig.size() != SZ) return;
    if (g_rm.size() != 0x2000000u) g_rm.assign(0x2000000u, 0); else std::memset(g_rm.data(), 0, g_rm.size());
    g_wdiff.clear();
    auto scan = [&](uint32_t lo, uint32_t hi) {
        for (uint32_t pg = lo; pg < hi; pg += PAGE) {
            const uint8_t* a = g_orig.data() + at_of(pg);
            if (!std::memcmp(a, g_ram + pg, PAGE)) continue;
            for (uint32_t o = 0; o < PAGE; o += LINE) if (std::memcmp(a + o, g_ram + pg + o, LINE)) for (uint32_t w = 0; w < LINE; w += 4) if (std::memcmp(a + o + w, g_ram + pg + o + w, 4)) g_wdiff.push_back(pg + o + w);
        }
    };
    scan(R0_LO, R0_HI); scan(R1_LO, R1_HI);
    psp_rmap_set(g_rm.data()); g_rm_live = true;
}
void pass_end(uint32_t frame, uint32_t f0, bool first) {
    if (!g_rm_live) return;
    psp_rmap_set(nullptr); g_rm_live = false;
    std::vector<uint32_t> hit;
    for (uint32_t w : g_wdiff) if (g_rm[w >> 2] & 1) hit.push_back(w);
    for (uint32_t w : hit) { g_rd_tot[w]++; if (first) g_rd_frames[w]++; }
    static uint64_t shown_rb = 0; static int rbs = 0;
    if (hit.empty()) return;
    if (shown_rb != g_rb) { shown_rb = g_rb; rbs++; }
    if (rbs > 60) return;
    std::map<std::string, uint32_t> byc; for (uint32_t w : hit) byc[cls(w / LINE, false)]++;
    std::string sc; char b[96]; for (auto& [c, n] : byc) { std::snprintf(b, sizeof b, " %s=%u", c.c_str(), n); sc += b; }
    std::fprintf(stderr, "[RDLEAK] rb %llu (from %u) %s pass %u: %zu words read that differed from the first pass's start (of %zu differing); by class:%s\n", (unsigned long long)g_rb, f0, first ? "FIRST re-simulated" : "re-simulated", frame, hit.size(), g_wdiff.size(), sc.c_str());
    int k = 0;
    for (uint32_t w : hit) {
        if (k++ >= 40) break;
        uint32_t x, y; std::memcpy(&x, g_orig.data() + at_of(w), 4); std::memcpy(&y, g_ram + w, 4);
        std::fprintf(stderr, "[RDLEAK]   %08X [%s] first %08X replay-start %08X%s\n", 0x08000000u + w, cls(w / LINE, false).c_str(), x, y, (g_rm[w >> 2] & 2) ? " (written later in the pass)" : "");
    }
}
void report(const char* why) {
    if (reads_on()) psp_rwatch_dump(why);
    if (reads_on() && !g_rd_tot.empty()) {
        std::vector<std::pair<uint32_t, uint32_t>> v(g_rd_tot.begin(), g_rd_tot.end());
        std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second > y.second || (x.second == y.second && x.first < y.first); });
        std::fprintf(stderr, "[RDLEAK] %s: %zu words read while they differed, top (passes / of them first passes):", why, v.size());
        int k = 0; for (auto& [w, c] : v) { if (k++ >= 80) break; std::fprintf(stderr, " %08X[%s]x%u/%u", 0x08000000u + w, cls(w / LINE, false).c_str(), c, g_rd_frames.count(w) ? g_rd_frames[w] : 0); }
        std::fprintf(stderr, "\n");
    }
    for (int k = 0; k < 2; k++) {
        auto& t = k == 0 ? g_tot_start : g_tot_new;
        std::vector<std::pair<uint32_t, uint32_t>> v(t.begin(), t.end());
        std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second > y.second || (x.second == y.second && x.first < y.first); });
        std::map<std::string, uint32_t> byc; for (auto& [ln, c] : v) byc[cls(ln, false)] += c;
        std::fprintf(stderr, "[STARTDIFF] totals (%s, %llu rollbacks, host-side differences in %llu): %zu lines %s; by class:", why, (unsigned long long)g_rb, (unsigned long long)g_host_rb, v.size(), k == 0 ? "differed after the undo" : "started differing in the re-simulation");
        for (auto& [c, n] : byc) std::fprintf(stderr, " %s=%u", c.c_str(), n);
        std::fprintf(stderr, "\n[STARTDIFF]   top:");
        int shown = 0;
        for (auto& [ln, c] : v) { const std::string cs = cls(ln, false); if (cs.find_first_of("FDGSK") != std::string::npos && cs.find('C') == std::string::npos) continue; if (shown++ >= 80) break; std::fprintf(stderr, " %08X[%s]x%u", 0x08000000u + ln * LINE, cs.c_str(), c); }
        std::fprintf(stderr, "\n");
    }
}
}   // namespace sdiff

// Rewind to the start of the pass of `from` and run the passes up to the one about to start again with the pads known now.
// A corrected guess moves a fighter to where it really is in one frame: other players' fighters jumped back and forth. The drawn fighter glides there instead:
// it starts from where it was shown and the difference fades with the time constant PSPRECOMP_ROLLBACK_GLIDE_MS (default 70, as the camera's; 0 = off). View only:
// the renderer moves the draws at that fighter's place. A correction over 3.5 m (a respawn, a teleport) is not smoothed. PSPRECOMP_ROLLBACK_GLIDE_LOG=1: [RBGLIDE] lines.
namespace glide {
struct Body { uint32_t a = 0; float was[3] = {}, off[3] = {}; bool seen = false; };
std::vector<Body> g_bodies; std::deque<GeDrawShift> g_given;
float tau_ms() { static const float t = [] { const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_GLIDE_MS"); return e && e[0] ? static_cast<float>(std::atof(e)) : 70.f; }(); return t; }
bool at(uint32_t a, float* p) { for (int i = 0; i < 3; i++) { const uint32_t w = r32(a + 0x80u + 4u * i); std::memcpy(&p[i], &w, 4); if (!std::isfinite(p[i])) return false; } return true; }
void bodies() {   // the fighters now; one that stays keeps its offset
    uint32_t f[8] = {}; int n = dissidia_tagteam_fighters(f, 8);
    const auto ptr = [](uint32_t a) { return a >= 0x08800000u && a < 0x0A000000u && !(a & 3u); };
    if (!n) if (const uint32_t bs = r32(0x089D6A10u); ptr(bs)) for (uint32_t o : {56u, 60u}) if (const uint32_t a = r32(bs + o); ptr(a)) f[n++] = a;
    for (Body& b : g_bodies) b.seen = false;
    for (int i = 0; i < n; i++) {
        const auto it = std::find_if(g_bodies.begin(), g_bodies.end(), [&](const Body& b) { return b.a == f[i]; });
        if (it != g_bodies.end()) it->seen = true; else { Body b; b.a = f[i]; b.seen = true; g_bodies.push_back(b); }
    }
    g_bodies.erase(std::remove_if(g_bodies.begin(), g_bodies.end(), [](const Body& b) { return !b.seen; }), g_bodies.end());
}
void before() { if (tau_ms() <= 0.f) return; bodies(); for (Body& b : g_bodies) b.seen = at(b.a, b.was); }
void after() {
    if (tau_ms() <= 0.f) return;
    for (Body& b : g_bodies) {
        float p[3], d = 0.f; if (!b.seen || !at(b.a, p)) { std::memset(b.off, 0, sizeof b.off); continue; }
        for (int i = 0; i < 3; i++) { b.off[i] += b.was[i] - p[i]; d += b.off[i] * b.off[i]; }
        if (d > 3.5f * 3.5f) std::memset(b.off, 0, sizeof b.off);
    }
}
void pass_end(uint32_t frame) {   // after every gameplay frame played live
    if (tau_ms() <= 0.f) return;
    static const bool log = ENV_HOT("PSPRECOMP_ROLLBACK_GLIDE_LOG") != nullptr; static const float k = std::exp(-1000.f / 30.f / tau_ms());
    bodies(); bool any = false;
    for (Body& b : g_bodies) {
        float p[3], d = 0.f; if (!at(b.a, p)) continue;
        for (float& o : b.off) { o *= k; d += o * o; }
        if (d < 1e-6f) std::memset(b.off, 0, sizeof b.off); else any = true;
        if (log) std::fprintf(stderr, "[RBGLIDE] %u %08X %llu %.3f %.3f %.3f %.3f %.3f %.3f %llu\n", frame, b.a, static_cast<unsigned long long>(st.rollbacks), p[0], p[1], p[2], b.off[0], b.off[1], b.off[2], static_cast<unsigned long long>(ge_draw_shifted()));
        GeDrawShift s; std::memcpy(s.at, p, sizeof p); std::memcpy(s.by, b.off, sizeof b.off); g_given.push_front(s);
    }
    while (g_given.size() > g_bodies.size() * 3) g_given.pop_back();   // (a list runs up to two frames after its pass)
    static int quiet = 0; quiet = any ? 0 : quiet + 1;
    if (quiet > 3) { ge_draw_set_shifts(nullptr, 0); return; }
    const std::vector<GeDrawShift> v(g_given.begin(), g_given.end()); ge_draw_set_shifts(v.data(), static_cast<int>(v.size()));
}
// What the HUD of the pass being played adds to a fighter's place (its offset fades at the end of this pass).
bool offset(uint32_t a, float out[3]) { for (const Body& b : g_bodies) if (b.a == a) { static const float k = tau_ms() > 0.f ? std::exp(-1000.f / 30.f / tau_ms()) : 0.f; for (int i = 0; i < 3; i++) out[i] = b.off[i] * k; return true; } return false; }
}  // namespace glide

void rollback(uint8_t* rdram, recomp_context* ctx, uint32_t from) {
    size_t j = recs.size();
    for (size_t i = 0; i < recs.size(); i++) if (recs[i].frame == from && recs[i].done) { j = i; break; }
    if (j == recs.size()) { st.no_rec++; dump_recs("no record"); std::fprintf(stderr, "[ROLLBACK] cannot re-simulate from frame %u: no undo record (oldest %u)\n", from, recs.empty() ? 0 : recs.front().frame); return; }
    for (size_t i = j + 1; i < recs.size(); i++) if (recs[i].frame != recs[i - 1].frame + 1) {   // a frame delivered where no pass was recorded: re-simulating the records would play frames twice (or skip some)
        st.no_rec++; dump_recs("not consecutive");
        std::fprintf(stderr, "[ROLLBACK] cannot re-simulate from frame %u: the records skip from frame %u to %u (left to the next check / resync)\n", from, recs[i - 1].frame, recs[i].frame);
        return;
    }
    if (from < barrier) {
        // The frames in between ran a loading step or, in a tag battle, a host-side event: state outside RAM (file
        // positions, the loader's thread, kernel objects) is not in the undo records, so re-simulating across it is not
        // exact. 1-on-1 does not cross a barrier (the next check / resync repairs); PSPRECOMP_ROLLBACK_CROSS=1 does.
        // The tag provider crosses its event barriers unless =0.
        static const bool cross_env = ENV_HOT("PSPRECOMP_ROLLBACK_CROSS") != nullptr;
        static const bool cross_ok = cross_env ? ENV_HOT("PSPRECOMP_ROLLBACK_CROSS")[0] != '0' : P_tt();
        st.crossed++;
        static const bool rb_nocross = ENV_HOT("PSPRECOMP_ROLLBACK_LOAD_NOCROSS_RB") && ENV_HOT("PSPRECOMP_ROLLBACK_LOAD_NOCROSS_RB")[0] == '1';
        if (rb_nocross && cross_ok && from < load_barrier && !load_cross_ok() && !cross_env) { static int nl = 0; if (nl++ < 40) std::fprintf(stderr, "[ROLLBACK] late word for frame %u not re-simulated: a loading barrier at frame %u lies between (left to the next check / resync)\n", from, load_barrier); st.refused++; return; }
        if (!cross_ok) { static int nl = 0; if (nl++ < 40) std::fprintf(stderr, "[ROLLBACK] late word for frame %u not re-simulated: a barrier at frame %u lies between (left to the next check / resync)\n", from, barrier); st.refused++; return; }
        if (log_on()) { dump_recs("crossing"); std::fprintf(stderr, "[ROLLBACK] re-simulating from frame %u across a loading barrier at frame %u\n", from, barrier); }
    }
    glide::before();
    const double t0 = now_ms();
    std::vector<uint32_t> old_hash, old_fh; for (size_t i = j; i < recs.size(); i++) { old_hash.push_back(recs[i].hash); old_fh.push_back(g_jm ? recs[i].fh_nf : recs[i].fh_all); }   // (journal: the hash of the state it restores, live lines left out)
    std::vector<uint32_t> old_clk; for (size_t i = j; i < recs.size(); i++) old_clk.push_back(recs[i].vals.empty() ? 0u : recs[i].vals[0]);   // battle_clock (state value 0) of each pass as first played: the tag-run no-step check
    pd_forget_from(from);
    const bool verify = force_every() || forced_for != 0xFFFFFFFFu;
    Redo redo; redo.begin(j);   // (what the undo will put back, as it is now)
    std::unordered_map<uint32_t, uint32_t> live_at; std::vector<uint8_t> live_b; std::vector<uint32_t> live_lines;   // keep-live: the live bytes of every line the undo puts back
    std::unordered_map<uint32_t, uint32_t> drawn_at; std::vector<uint8_t> drawn_b;   // keep-drawn: the live bytes of the lines only drawn-only passes wrote in the window
    if (keep_drawn_on() && !keep_live_on()) {
        std::unordered_set<uint32_t> other;
        for (size_t i = j; i < recs.size(); i++) { const Undo& u = recs[i].u; for (size_t k = 0; k < u.r.size(); k++) {
            const bool drawn = k < u.c.size() && (u.c[k] == C_GAP || u.c[k] == C_DRAWN);
            for (uint32_t o = u.r[k].first; o < u.r[k].first + u.r[k].second; o += LINE) {
                const uint32_t ln = o / LINE;
                if (!drawn) { other.insert(ln); continue; }
                if (simw(ln) || gapundo(ln)) continue;
                if (drawn_at.emplace(ln, static_cast<uint32_t>(drawn_b.size())).second) drawn_b.insert(drawn_b.end(), g_ram + o, g_ram + o + LINE);
            } } }
        for (uint32_t ln : other) drawn_at.erase(ln);
    }
    if (keep_live_on()) {
        std::unordered_set<uint32_t> loadwait;
        for (size_t i = j; i < recs.size(); i++) { const Undo& u = recs[i].u; for (size_t k = 0; k < u.r.size(); k++) for (uint32_t o = u.r[k].first; o < u.r[k].first + u.r[k].second; o += LINE) {
            const uint32_t ln = o / LINE;
            if (k < u.c.size() && (u.c[k] == C_LOAD || u.c[k] == C_WAIT)) loadwait.insert(ln);
            if (live_at.emplace(ln, static_cast<uint32_t>(live_b.size())).second) { live_b.insert(live_b.end(), g_ram + o, g_ram + o + LINE); live_lines.push_back(ln); } } }
        for (uint32_t ln : loadwait) set_simw(ln);   // (loading / wait passes step the simulation: never kept live)
    }
    // Every re-simulated frame is a 30 Hz gameplay frame: the timer's dt (*(0x089D69E0)+0x18, read by the global-step
    // task and ~85 battle sites) is 2.0 there. On a copy above 30 fps (30 Hz logic) the live value is the pacing of the
    // real frames (a drawn-only frame's, or a fraction), so the re-simulated frames moved the clock / fighters by
    // another step than the played ones.
    const uint32_t timer_obj = r32(0x089D69E0u);
    const bool timer_ok = timer_obj >= 0x08800000u && timer_obj < 0x0A000000u && !(ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_DT") && ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_DT")[0] == '0');
    const uint32_t live_dt = timer_ok ? r32(timer_obj + 0x18u) : 0u;
    static LiveKeep keep; keep.capture();
    const uint32_t live_flip = timer_ok ? r32(timer_obj + 0x0Cu) : 0u;   // (checked at the end)
    static const bool gulog = ENV_HOT("PSPRECOMP_RB_TGTLOG") != nullptr; static int gul = 0; const bool gl = gulog && gul++ < 30;
    std::string gtrace; char gb[40]; auto gu_note = [&](const char* w) { if (gl) { std::snprintf(gb, sizeof gb, " %s:%X/%X", w, r32(0x09AF6814u), r32(0x09AF6818u)); gtrace += gb; } };
    gu_note("live");
    ge_quiesce();
    catch_up_scan();
    dissidia_fxlist_check("before the undo");
    for (size_t i = recs.size(); i-- > j;) apply_undo(recs[i].u);
    dissidia_fxlist_check("after the undo");
    if (!hhw::old() && recs[j].hh_ok) hhw::write(recs[j].hh);   // (the heap header words with the undo: hhw)
    chainchk::check("after the undo", recs[j].frame);
    redo.restored();
    if (!gestale_old() && g_jm) { gstale_reset(); redo.mark_gestale(recs[j].frame); g_gstale_until = g_age + GESTALE_PASSES; }   // (stale GE-list lines, see g_gstale)
    if (sdiff::on()) sdiff::compare(recs[j].frame, 0, [&](uint32_t ln) { return redo.idx.count(ln) != 0; }, recs[j].frame, recs.back().frame);
    gu_note("undone");
    std::unordered_set<uint32_t> rewritten;
    const double t1 = now_ms();
    // Tag / FFA battles need the playing filter too: their net hook takes the same 'not delivered' path
    // (tagteam_net.cpp: a decided battle, and a strict / outside frame, wait for words), so without it a rollback taken
    // in the loading loop re-simulates frames that step nothing.
    static const bool loadresim_tt_old = ENV_HOT("PSPRECOMP_ROLLBACK_LOADRESIM_TT_OLD") != nullptr;
    const bool load_resim_fix = !loadresim_off() && g_rb_from_m2 && (!P_tt() || !loadresim_tt_old);   // (see net_go_flag, scene_filter_play)
    if (load_resim_fix) net_go_flag(from);
    g_resim_on = true; g_ge_resim = true; ::g_rb_tex_event = false;
    P_pads_changed(true);
    P_resim_begin();
    P_host_load(recs[j].host);   // the host-side scalars as the pass of `from` first saw them
    const size_t n = recs.size() - j;
    for (size_t i = j; i < recs.size(); i++) {
        if (sdiff::on() && i > j && !P_pads_changed(false)) sdiff::compare(recs[i].frame, 1, [&](uint32_t ln) { return redo.idx.count(ln) != 0; }, recs[j].frame, recs.back().frame);
        P_host_save(&recs[i].host);
        if (sdiff::on()) { if (!P_pads_changed(false)) sdiff::host_compare(recs[i].frame, recs[i].host, recs[j].frame); sdiff::capture(recs[i].frame, recs[i].host, true); }   // (the newest version of the frame's start: a later rollback over it compares with this)
        P_resim_pre(ctx, recs[i].frame);
        static const bool lastfull = ENV_HOT("PSPRECOMP_ROLLBACK_LASTFULL") != nullptr;
        static const bool resim_full = ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_FULL") != nullptr;   // test: every re-simulated pass runs ALL tasks of the root list (not only the 3 sim tasks)
        if (timer_ok) w32(timer_obj + 0x18u, 0x40000000u);   // 2.0f
        // The presentation lines go back to the live frame's before EVERY re-simulated pass, not only after the last
        // one: the scene task bakes the GU draw buffer into the sublists it builds (the 'back to the draw buffer' after
        // each render-to-texture pass), and the live frame reuses some of them; built with the parity of a re-simulated
        // frame, after an odd number of them the live frame drew half into the other buffer.
        keep.before_pass();
        recs[i].hh = hhw::read(); recs[i].hh_ok = true;   // (this pass's start, re-simulated)
        // (the live pass of `from` began with the deferred step call, framerate.cpp: run it too; the re-simulated passes after it get their step from the pass before, which ends
        // with that task as at 30 fps, so their flag goes)
        if (i == j && recs[i].step_first) dissidia_step_resim(rdram);
        if (i > j) recs[i].step_first = false;
        if (load_resim_fix) scene_filter_play(from);
        g_resim_scm = recs[i].scm; g_resim_scv = recs[i].scv;
        if (resim_trace() && (g_rb_from_m2 || i == j)) resim_trace_list("pre ", recs[i].frame);
        if (sdiff::on() && !P_pads_changed(false)) sdiff::pass_begin(recs[i].frame);
        run_resim_pass(rdram, ctx, resim_full || (lastfull && i + 1 == recs.size()));
        if (sdiff::on()) sdiff::pass_end(recs[i].frame, recs[j].frame, i == j);
        ge_resim_sync();
        if (resim_trace() && (g_rb_from_m2 || i == j)) resim_trace_list("post", recs[i].frame);
        chainchk::check("after the re-simulated pass of", recs[i].frame);
        if (!resim_full && !g_jm) nsw::apply(recs[i].nsw);   // (the buffer flips of the played pass, see namespace nsw)
        P_resim_post(recs[i].frame);
        gu_note("r");
        std::vector<uint32_t> oldv = std::move(recs[i].vals);
        recs[i].hash = state_hash(&recs[i].vals); rs_path(recs[i].frame); recs[i].orb = dissidia_orb_hash(); if (!P_tt()) dissidia_orb_pass_end(recs[i].frame, 'r');   // (the state after the record's own pass, as it was hashed originally)
        dissidia_netplay_ring_capture(recs[i].frame + 1);   // (netplay.cpp, WIDE only: the raw words for the dump of a mismatch)
        if (verify && !P_pads_changed(false) && recs[i].hash != old_hash[i - j]) fw_compare(recs[i].frame);
        fw_record(recs[i].frame);   // (the re-simulated state replaces the played one)
        Undo u; scan_fast(&u);
        for (auto& rg : u.r) for (uint32_t o = rg.first; o < rg.first + rg.second; o += LINE) { set_simw(o / LINE); if (keep_live_on() || !drawn_at.empty()) rewritten.insert(o / LINE); }
        redo.note_new(u);
        recs[i].u = std::move(u); stamp_full(recs[i], 'r');
        { const uint32_t sg = P_sig(); if (i > 0 && sg != recs[i - 1].sig) { set_barrier(recs[i].frame + 1); st.barriers++; } recs[i].sig = sg; }
        if (verify && !P_pads_changed(false) && recs[i].hash != old_hash[i - j]) for (size_t k = 0, shown = 0; k < oldv.size() && k < recs[i].vals.size() && shown < 6; k++) if (oldv[k] != recs[i].vals[k]) { shown++; std::fprintf(stderr, "[ROLLBACK]   %s: %08X now, %08X before\n", dissidia_state_name((int)k), recs[i].vals[k], oldv[k]); }
        if (verify && !P_pads_changed(false) && recs[i].hash != old_hash[i - j]) std::fprintf(stderr, "[ROLLBACK] VERIFY: frame %u hash %08X after the re-simulation, %08X before\n", recs[i].frame, recs[i].hash, old_hash[i - j]);
        if (verify && !P_pads_changed(false)) { st.verify_full_n++; if ((g_jm ? recs[i].fh_nf : recs[i].fh_all) != old_fh[i - j]) { st.verify_full_bad++; if (st.verify_full_bad <= 30) std::fprintf(stderr, "[ROLLBACK] VERIFY-FULL: frame %u full hash %08X after the re-simulation, %08X before (exact %d)\n", recs[i].frame, g_jm ? recs[i].fh_nf : recs[i].fh_all, old_fh[i - j], (int)recs[i].fh_exact); } }
    }
    if (n >= 3 && (!P_tt() || !loadresim_tt_old)) {   // a re-simulation that stepped nothing: the hashed state (it holds the battle clock) is the same after every re-simulated pass (suite check rb_resim_stepped)
        bool same = true; for (size_t i = j + 1; i < recs.size(); i++) same &= recs[i].hash == recs[j].hash;
        // Only a re-simulation of passes that did step when first played counts, so that the game itself holding the
        // fight (e.g. a cut-in) is not reported. PSPRECOMP_ROLLBACK_NOSTEP_ANY=1: any unchanged re-simulation.
        static const bool any_old = ENV_HOT("PSPRECOMP_ROLLBACK_NOSTEP_ANY") != nullptr;
        bool stepped_before = false; for (size_t k = 1; k < old_hash.size(); k++) stepped_before |= old_hash[k] != old_hash[0];
        // Tag runs are judged by battle_clock itself: the hash holds per-machine words (fighterN.lockblk, the camera),
        // so it can change in the original passes while the game held the battle clock (a BREAK freeze).
        // 1v1 too since 23 Dec: the hash holds the fighters' flag words, which a pad can change while the clock is held.
        static const bool tthash_old = ENV_HOT("PSPRECOMP_ROLLBACK_NOSTEP_TTHASH_OLD") != nullptr;
        if (!tthash_old && !any_old) {
            bool clk_same = true; for (size_t i = j + 1; i < recs.size(); i++) clk_same &= !recs[i].vals.empty() && !recs[j].vals.empty() && recs[i].vals[0] == recs[j].vals[0];
            bool clk_before = false; for (size_t k = 1; k < old_clk.size(); k++) clk_before |= old_clk[k] != old_clk[0];
            { bool hs = true; for (size_t i = j + 1; i < recs.size(); i++) hs &= recs[i].hash == recs[j].hash; bool hb = false; for (size_t k = 1; k < old_hash.size(); k++) hb |= old_hash[k] != old_hash[0];
              if (hs && hb && !(clk_same && clk_before)) { st.nostep_tt_held++; static int nh = 0; if (nh++ < 20) std::fprintf(stderr, "[ROLLBACK] no-step check: frames %u..%u: the state hash never changed and changed when first played, but the battle clock %s (%08X, first played %08X..%08X): not counted\n", recs[j].frame, recs.back().frame, clk_same ? "held in the original passes too" : "stepped", recs[j].vals.empty() ? 0u : recs[j].vals[0], old_clk.front(), old_clk.back()); } }
            same = clk_same; stepped_before = clk_before;
        }
        if (same && (stepped_before || any_old)) { st.resim_nostep++; static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[ROLLBACK] RESIM STEPPED NOTHING: frames %u..%u re-simulated (%zu passes), the state hash %08X never changed (battle clock %08X, first played %08X..%08X)%s\n", recs[j].frame, recs.back().frame, n, recs[j].hash, recs[j].vals.empty() ? 0u : recs[j].vals[0], old_clk.front(), old_clk.back(), g_rb_from_m2 ? " (taken in a loading pass)" : ""); }
    }
    P_resim_end();
    if (timer_ok) w32(timer_obj + 0x18u, live_dt);   // (the real frame's pacing again)
    { const hhw::W hr = hhw::read(); keep.restore(); if (!hhw::old()) hhw::write(hr); dissidia_fxlist_check("after the sound lines were put back"); }   // (the re-simulated heap header words stay: hhw)
    if (timer_ok && r32(timer_obj + 0x0Cu) != live_flip) { static int np = 0; if (np++ < 10) std::fprintf(stderr, "[ROLLBACK] PACE: the frame timer's last flip went %u -> %u over this rollback\n", live_flip, r32(timer_obj + 0x0Cu)); }
    gu_note("end");
    if (gl) std::fprintf(stderr, "[RBGU] rollback from %u (%zu frames), GU draw/display buffer:%s\n", recs[j].frame, recs.size() - j, gtrace.c_str());
    g_resim_on = false; g_ge_resim = false;
    for (const auto& [ln, at] : drawn_at) {   // keep-drawn (above)
        g_kept_drawn_cand++;
        if (rewritten.count(ln) || simw(ln)) continue;
        const uint8_t* lb = drawn_b.data() + at;
        std::memcpy(g_ram + static_cast<size_t>(ln) * LINE, lb, LINE); std::memcpy(shadow + static_cast<size_t>(ln) * LINE, lb, LINE); h_set(ln, lb);
        g_kept_drawn++;
    }
    if (keep_live_on()) for (uint32_t ln : live_lines) {   // keep-live: lines the re-simulation did not write and that are not known sim state get their pre-rollback value back
        g_kept_cand++;
        if (rewritten.count(ln) || simw(ln)) continue;
        const uint8_t* lb = live_b.data() + live_at[ln];
        std::memcpy(g_ram + static_cast<size_t>(ln) * LINE, lb, LINE); std::memcpy(shadow + static_cast<size_t>(ln) * LINE, lb, LINE); h_set(ln, lb);
        g_kept_live++;
    }
    if (leak_on() && P_pads_changed(false)) {
        static int shown = 0;
        std::map<uint32_t, uint32_t> pg; uint32_t n = 0, learned = 0, dyn = 0;
        std::unordered_set<uint32_t> seen; std::vector<uint32_t> odd;
        for (size_t i = j; i < recs.size(); i++) for (uint32_t ln : recs[i].fchg) {
            if (!seen.insert(ln).second) continue;
            const uint32_t a = 0x08000000u + ln * LINE;
            bool known = false;
            for (auto& r : S_RANGES) known |= a >= r[0] && a < r[1];
            for (auto& r : P_RANGES) known |= a >= r[0] && a < r[1];
            for (uint32_t l0 : P_LINES) known |= a == l0;
            if (known) continue;
            const bool lrn = foreign[ln >> 6] >> (ln & 63) & 1;
            n++; if (lrn) learned++; else dyn++;
            pg[a & ~0xFFFu]++;
            if ((lrn || a < 0x09844000u || a >= 0x098F0000u) && odd.size() < 24) odd.push_back(a | (lrn ? 1u : 0u));   // (exact lines: every learned one, and IO/GE lines outside the frame lists)
        }
        if (n && shown++ < 60) {
            std::fprintf(stderr, "[LEAK] rollback %u..%u (pads changed): %u foreign lines written by the guessed passes stay as they are (%u learned, %u IO/GE ranges); by page:", recs[j].frame, recs.back().frame, n, learned, dyn);
            int k = 0; for (auto& [p, c] : pg) if (k++ < 48) std::fprintf(stderr, " %08X(%u)", p, c);
            std::fprintf(stderr, "\n");
            if (!odd.empty()) { std::fprintf(stderr, "[LEAK]   lines outside the frame lists (L = learned):"); for (uint32_t a : odd) std::fprintf(stderr, " %08X%s", a & ~1u, (a & 1u) ? "L" : ""); std::fprintf(stderr, "\n"); }
        }
    }
    const double t2 = now_ms();
    redo.finish(recs[j].frame, recs.back().frame, !P_pads_changed(false));
    st.rollbacks++; st.resim_frames += n; st.resim_us += static_cast<uint64_t>((t2 - t1) * 1000); st.restore_us += static_cast<uint64_t>((t1 - t0) * 1000);
    st.max_depth = std::max<uint64_t>(st.max_depth, n);
    st.hist[std::min<size_t>(n, 9)]++;
    glide::after();
    dissidia_cam_note_rollback();   // camera.cpp: the camera glides to the corrected view instead of jumping with the enemy
    g_ge_stale_seq = stale_list_seq();   // psp_render_queue.cpp: the interrupted frame's list draws nothing (it would show the frame rolled back to)
    ge_draw_note_rollback();   // the next presents are checked: a drawn-only frame that lost most of its draws right after a re-simulation is not shown (psp_ge_draw.cpp)
    if (log_on()) std::fprintf(stderr, "[ROLLBACK] rolled back to frame %u, re-simulated %zu frame(s) in %.2f ms (restore %.2f ms), now at frame %u\n", from, n, t2 - t1, t1 - t0, P_frame());
}


// ---- resync: only the memory that differs travels; the game never stops for it ----
// The second fighter asks (REQ f) after frame f's check differed. Each copy snapshots its hot pages after frame f
// without rewinding; the first sends line hashes, the second requests differing lines, patches and re-simulates. The
// pad exchange goes on, so a bad path only makes the resync give up.
//
// Messages (<= ~450 B): 0 REQ, 1 HASH, 2 NEED, 3 DATA, 4 DONE, 5 ABORT (6 VALS, 7 FULL: pad link), 10 PAGES, 11 OWN (8: page digest). id = frame (+ NOISE_FLAG
// when learning).
// A guest pointer in a line is a heap layout, which differs between the copies by design (each allocates for its own view): the words that hold one are left out of the hash and never copied
// (the rest of the line, the floats and counters beside it, are state: the first versions skipped such lines whole and a repair left them different).
uint16_t line_hash(const uint8_t* p) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 64; i += 4) {
        uint32_t w; std::memcpy(&w, p + i, 4);
        if (is_ptr_word(w)) w = 0;
        for (int k = 0; k < 4; k++) { h ^= (w >> (8 * k)) & 0xFFu; h *= 16777619u; }
    }
    const uint16_t r = static_cast<uint16_t>(h ^ (h >> 16));
    return r ? r : 1u;
}
bool fight_written(uint32_t line) { return (!g_fwritten.empty() && (g_fwritten[line >> 6] >> (line & 63) & 1)) || (!inside_bits.empty() && (inside_bits[line >> 6] >> (line & 63) & 1)); }
// A resync leaves out the foreign / asset / stack / GE-list / presentation lines, but not a checked structure's line
// (struct_line: the fighters' blocks, their assist gauges, the battle state the check compares).
uint64_t g_rs_struct_out = 0;
// PSPRECOMP_ROLLBACK_RS_DIAG=<mask>, both players: a resync also patches 1 learned by-design lines, 2 foreign lines, 4
// presentation lines, 8 lines neither copy wrote (bisects which left-out memory a split after a repaired resync comes
// from; not for play)
unsigned rs_diag() { static const unsigned m = ENV_HOT("PSPRECOMP_ROLLBACK_RS_DIAG") ? static_cast<unsigned>(std::strtoul(ENV_HOT("PSPRECOMP_ROLLBACK_RS_DIAG"), nullptr, 0)) : 0u; return m; }
// The battle's hit sparks (*(0x089D4D80) = 0x08BA4FA0): a ring of 150 x 0x40 (+0x34 time left, +0x38 / +0x39 type and layer, +0x3C the type's settings), +0x2580
// used, +0x2584 oldest, +0x2588 next, then 32 types x 0x14 (+0x258C: two textures, two live counts), +0x2810 the settings. Only drawn (FUN_0884D9B4). A resync
// left the entries whose settings pointer differed and patched the others and the counts: the draw reserves list room by the count and writes what the ring
// holds, over the commands behind it (garbage, or a list that never ends). Each copy keeps its own pool. PSPRECOMP_ROLLBACK_RS_SPARK_OLD=1: patched.
constexpr uint32_t SPARK_PTR = 0x089D4D80u, SPARK_N = 150u;
bool spark_line(uint32_t ln) {
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_SPARK_OLD") != nullptr;
    const uint32_t P = r32(SPARK_PTR), a = 0x08000000u + ln * LINE;
    return !old && P >= 0x08800000u && P < 0x0A000000u && a + LINE > P && a < P + 0x2814u;
}
void spark_check(uint32_t f) {   // the live counts against the ring, after a resync (rollback_suite resync_invariants)
    const uint32_t P = r32(SPARK_PTR); if (P < 0x08800000u || P >= 0x0A000000u) return;
    const uint32_t n = r32(P + 0x2580u), h = r32(P + 0x2584u); if (n > SPARK_N || h >= SPARK_N) { std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: spark pool: %u used, oldest %u\n", f, n, h); return; }
    int cnt[32][2] = {};
    for (uint32_t i = 0; i < n; i++) { const uint8_t* e = g_ram + psp_off(P + (h + i) % SPARK_N * 0x40u); if (e[0x38] < 32 && e[0x39] < 2) cnt[e[0x38]][e[0x39]]++; }
    for (uint32_t t = 1; t < 32; t++) for (uint32_t k = 0; k < 2; k++) if (const int c = static_cast<int>(r32(P + 0x2598u + t * 0x14u + k * 4u)); c != cnt[t][k]) {
        std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: spark pool mixed: type %u layer %u counts %d, the ring holds %d\n", f, t, k, c, cnt[t][k]); return; }
}
bool trail_line(uint32_t ln) {
    if (trail_old()) return false;
    sim_ranges(); const uint32_t a = 0x08000000u + ln * LINE;
    for (const SimRange& r : g_trail_arr) if (a >= (r.lo & ~(LINE - 1u)) && a < r.hi) return true;
    return false;
}
bool trail_word(uint32_t a) { for (const SimRange& r : g_trail_cnt) if (a >= r.lo && a < r.hi) return true; return false; }
// An actor's upper body bone list (netplay.cpp viewer_mask, +0xA00) belongs to this copy's model: with the host's list of a model with more bones, the motions wrote bones this model
// does not have. PSPRECOMP_ROLLBACK_RS_BONES_OLD=1: patched as before. Check mp_rb_resync_bones.
bool bone_word(uint32_t a) {
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_BONES_OLD") != nullptr;
    if (!old) for (const SimRange& r : sim_ranges()) if (r.hi - r.lo == 0x12D0u && a >= r.lo + 0xA00u && a < r.lo + 0xB98u) return true;
    return false;
}
bool rs_line_out(uint32_t ln) {
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_STRUCT_FOREIGN_OLD") != nullptr;
    if (rs_stack_line(ln) || gelist_line(ln) || spark_line(ln) || (trail_line(ln) && !struct_line(ln))) return true;
    if (!old && struct_line(ln)) return false;
    const bool out = ((rs_diag() & 2) ? false : is_foreign(ln)) || asset(ln) || ((rs_diag() & 4) ? false : pres_line(ln));
    if (out && old && struct_line(ln)) g_rs_struct_out++;   // (the invariant rollback_suite's resync_invariants checks: 0 without the opt-out)
    return out;
}
bool rs_unwritten_old() { static const bool o = ENV_HOT("PSPRECOMP_ROLLBACK_RS_UNWRITTEN_OLD") != nullptr || (rs_diag() & 8); return o; }
// (the hash a resync compares: 15 bits of line_hash, the low bit says the host's passes wrote the line in the fight)
// Never 0: 0 = the line is not served.
//
// Pointer words of the checked structures are compared and patched when they mean the same on both machines (null, file
// data outside the tracked heap, the module image, a checked structure). Pointers into the heap (effect / scene
// objects, copying them hangs) and the actors' by-design words (netplay.cpp viewer_mask) stay as they are.
bool sptr_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_SPTR_OLD") != nullptr; return v; }
constexpr uint32_t IMAGE_LO = 0x08804000u, IMAGE_HI = 0x08B63170u;   // EBOOT + the overlay window ([OVL] overlay resolver window 0x089DD4C0..0x08B63170)
bool shared_ptr(uint32_t v) {
    if (v == 0 || !is_ptr_word(v)) return true;
    if (v >= IMAGE_LO && v < IMAGE_HI) return true;
    if (!eligible_ram(psp_off(v) >> PAGE_SHIFT)) return true;   // (VRAM texture pointers: shared, as before the VRAM undo)
    for (const SimRange& r : sim_ranges()) if (v >= r.lo && v < r.hi) return true;
    return false;
}
bool struct_viewer_word(uint32_t a) {
    for (const SimRange& r : sim_ranges()) if (r.hi - r.lo == 0x12D0u && a >= r.lo && a < r.hi) return dissidia_netsync_viewer_mask(a - r.lo) != ~0u;
    return false;
}
// A word of the sphere array. A slot not used yet holds what the heap had there before, on each copy something else, and any of it can look like a
// pointer. The rule "a word that is a pointer on either side stays" then kept that in a live sphere's speed, direction and draw data for the rest of the
// fight: it flew and was collected otherwise, and the copies parted again and again (assist_gauge first). So the host's word is taken unless it is
// a heap pointer that no sphere of this copy holds. PSPRECOMP_ROLLBACK_RS_ORBWORD_OLD=1: old.
bool rs_orbword_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_ORBWORD_OLD") != nullptr; return v; }
bool sphere_word(uint32_t a) { sim_ranges(); return a >= g_sph.lo && a < g_sph.hi; }
bool sptr_ok(uint32_t a, uint32_t mine, uint32_t theirs) { return !emit_order_word(a) && !sptr_old() && shared_ptr(mine) && shared_ptr(theirs) && !struct_viewer_word(a); }
// What a fighter is doing: its state object (+0x3A4, a row of the fixed table 0x09AEECE0) and its place in its own character file:
// the current move row (+0x17C), the motion track (+0x1C4), the running, second and last attack records (+0x101C, +0x1020, +0x1024).
// shared_ptr() takes them for private heap pointers. Left as they were, a repaired fighter had the host's move number and time but
// was in its own old state and motion, and split again at once. Hashed here, patched in rs_apply when both copies have the file at the same address (MOVE_BASE).
constexpr uint32_t MOVE_PTR[] = {0x17Cu, 0x1C4u, 0x3A4u, 0x101Cu, 0x1020u, 0x1024u}, MOVE_BASE[] = {0x178u, 0x1C0u, 0x3A0u};
bool move_ptr_word(uint32_t a) {
    for (const SimRange& r : sim_ranges()) if (r.hi - r.lo == 0x12D0u && a >= r.lo && a < r.hi) { for (uint32_t o : MOVE_PTR) if (a - r.lo == o) return true; for (uint32_t o : MOVE_BASE) if (a - r.lo == o) return true; return false; }
    return false;
}
// The fighters' flag words (rb_tables.h FLAG_WORD). Learned as by-design for their per-viewer bits, the
// whole word was never repaired: the other flags stayed wrong and the fighters parted again. rs_apply takes the shared bits from
// the host and keeps ours. PSPRECOMP_ROLLBACK_RS_FLAGS_OLD=1: old.
using rbt::FLAG_WORD;
bool rs_flags_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_FLAGS_OLD") != nullptr; return v; }
bool flag_word(uint32_t a) {
    for (const SimRange& r : sim_ranges()) if (r.hi - r.lo == 0x12D0u && a >= r.lo && a < r.hi) return rbt::flag_off(a - r.lo);
    return false;
}
uint16_t line_hash_struct(const uint8_t* p, uint32_t line) {
    if (sptr_old()) return line_hash(p);
    const uint32_t a0 = 0x08000000u + line * 64u;
    uint32_t h = 2166136261u;
    for (int i = 0; i < 64; i += 4) {
        uint32_t w; std::memcpy(&w, p + i, 4);
        if (random_word(a0 + i)) {}
        else if (is_ptr_word(w) && !rs_orbword_old() && sphere_word(a0 + i)) { if (!shared_ptr(w)) w = 1u; }   // (a heap pointer: not equal to a number or to nothing)
        else if (is_ptr_word(w) && !emit_order_word(a0 + i) && !(shared_ptr(w) && !struct_viewer_word(a0 + i)) && !move_ptr_word(a0 + i)) w = 0;
        for (int k = 0; k < 4; k++) { h ^= (w >> (8 * k)) & 0xFFu; h *= 16777619u; }
    }
    const uint16_t r = static_cast<uint16_t>(h ^ (h >> 16));
    return r ? r : 1u;
}
uint16_t hash15(const uint8_t* p, uint32_t line, bool sl) { const uint16_t h = static_cast<uint16_t>((sl ? line_hash_struct(p, line) : line_hash(p)) & 0xFFFEu); return h ? h : 2u; }
uint16_t served_hash(const uint8_t* p, uint32_t line) { return static_cast<uint16_t>(hash15(p, line, struct_line(line)) | (fight_written(line) ? 1u : 0u)); }
// PSPRECOMP_ROLLBACK_RS_DUMP=<dir>: the host writes the snapshot it serves (<dir>/rsdump_host_<frame>.bin), the guest
// its patched memory of that frame before the re-simulation (<dir>/rsdump_guest_<frame>.bin): per page u32 page, 4096
// bytes, 64 category bytes (1 noise line, 2 foreign, 4 asset, 8 presentation, 16 stack / GE list, 32 checked structure,
// 64 written in the fight, 128 learned by-design words). tools/rs_dump_diff.py compares them.
void rs_dump(const char* who, uint32_t f, const std::vector<uint32_t>& pages, const uint8_t* (*mem)(uint32_t pg, const void* ctx), const void* ctx) {
    static const char* dir = ENV_HOT("PSPRECOMP_ROLLBACK_RS_DUMP");
    static int n = 0;
    const bool path_dump = !std::strcmp(who, "path");
    if (!dir || (!path_dump && n >= 12)) return;
    if (!path_dump) n++;
    std::string dp = dir; if (const auto q = dp.find("%p"); q != std::string::npos) dp.replace(q, 2, std::to_string(::getpid()));   // ("%p" = the process id: several copies, one setting; the folder must exist but for its last part)
#ifndef _WIN32
    ::mkdir(dp.c_str(), 0755);
#endif
    char path[512]; std::snprintf(path, sizeof path, "%s/rsdump_%s_%u.bin", dp.c_str(), who, f);
    FILE* fp = std::fopen(path, "wb"); if (!fp) return;
    for (uint32_t pg : pages) {
        std::fwrite(&pg, 4, 1, fp); std::fwrite(mem(pg, ctx), 1, 4096, fp);
        uint8_t c[64];
        for (uint32_t l = 0; l < 64; l++) { const uint32_t ln = pg * 64 + l;
            c[l] = (noise_bit(ln) ? 1 : 0) | (is_foreign(ln) ? 2 : 0) | (asset(ln) ? 4 : 0) | (pres_line(ln) ? 8 : 0) | ((rs_stack_line(ln) || gelist_line(ln)) ? 16 : 0)
                 | (struct_line(ln) ? 32 : 0) | (fight_written(ln) ? 64 : 0) | (noise_words(ln) ? 128 : 0); }
        std::fwrite(c, 1, 64, fp);
    }
    std::fclose(fp);
    if (!path_dump) std::fprintf(stderr, "[ROLLBACK] RS_DUMP %s\n", path);
}
// PSPRECOMP_ROLLBACK_RS_PATH=<first>-<last> (with RS_DUMP): both copies write rsdump_path_<frame>.bin after every one of
// these frames, a re-simulation over the live pass: the first word that parts in a repair's replay.
void rs_path(uint32_t f) {
    static const std::pair<uint32_t, uint32_t> r = [] { unsigned a = 1, b = 0; if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_RS_PATH")) std::sscanf(e, "%u-%u", &a, &b); return std::pair<uint32_t, uint32_t>{a, b}; }();
    if (f < r.first || f > r.second) return;
    std::vector<uint32_t> pg = hot; std::sort(pg.begin(), pg.end());
    rs_dump("path", f, pg, [](uint32_t p, const void*) -> const uint8_t* { return g_ram + (static_cast<size_t>(p) << PAGE_SHIFT); }, nullptr);
}
void p32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back(static_cast<uint8_t>(x >> (8 * i))); }
void p16(std::vector<uint8_t>& v, uint32_t x) { v.push_back(static_cast<uint8_t>(x)); v.push_back(static_cast<uint8_t>(x >> 8)); }
void p64(std::vector<uint8_t>& v, uint64_t x) { for (int i = 0; i < 8; i++) v.push_back(static_cast<uint8_t>(x >> (8 * i))); }
uint32_t g32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
uint16_t g16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint64_t g64(const uint8_t* p) { return g32(p) | (static_cast<uint64_t>(g32(p + 4)) << 32); }

// A line with a guest pointer in it is a heap layout, which differs between the copies by design (each allocates for its own view): never patched.
bool has_ptr(const uint8_t* p) { for (int i = 0; i < 64; i += 4) { uint32_t w; std::memcpy(&w, p + i, 4); if (w >= 0x08800000u && w < PSP_XHI_END) return true; } return false; }
// (page numbers are 32-bit: the 512 MB mapping has 131072 pages)
constexpr size_t PAGES_PER_PACKET = 3;     // 3 x (4 + 128) + 10 = 406 bytes
constexpr int LINES_PER_DATA = 6;          // 6 x 64 + 17 = 401 bytes
constexpr size_t NEEDS_PER_PACKET = 32;    // 32 x 12 + 6 = 390 bytes
constexpr int PACKETS_PER_PASS = 24;       // (PACE_OLD) sent per root pass at least
// The host sends by the clock, not by the pass: a pass runs with every picture, and at 144 a second the packets would push the pads out of a small
// uplink. Bytes a millisecond to one player, headers included: a repair is urgent (2.6 Mbit/s), a learning pass has time (1.1 Mbit/s).
constexpr double REPAIR_RATE = 325, LEARN_RATE = 140, FIRST_MS = 35, SAVED_MS = 60;   // (the first pass sends 35 ms' worth, a late one makes up for 60)
constexpr int WIRE_HEAD = 59;              // of a packet: UDP/IP 28, the relay's and the link's 31
constexpr double GUEST_IDLE_MS = 3500, GUEST_MAX_MS = 10000, HOST_IDLE_MS = 14000;
constexpr double LEARN_MAX_MS = 30000;   // a learning pass compares a snapshot and needs no undo records: a slow link gets the time
// Fighters that tag in load their models later, at addresses that may differ between the copies: tens of thousands of
// lines nobody had learned, all asked for by the next repair, which ran out of time on a mobile link (23 Dec).
// Learned again after each load. PSPRECOMP_ROLLBACK_RELEARN_OLD=1: only at the start of the fight.
bool relearn_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RELEARN_OLD") != nullptr; return v; }
// PSPRECOMP_ROLLBACK_RS_PACE_OLD=1: packets by the pass, every hash packet twice, a lost one asked for after a silence only (this copy's side of it).
bool pace_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_PACE_OLD") != nullptr; return v; }

// The memory of the hot pages as it was after frame f.
struct Snap {
    std::vector<uint32_t> pages;
    std::vector<int32_t> slot;   // page -> index in `pages`, -1 when not in the snapshot
    std::vector<uint8_t> data;
    const uint8_t* line(uint32_t line_no) const {
        const int32_t s = slot[line_no >> 6];
        return s >= 0 ? data.data() + static_cast<size_t>(s) * 4096 + (line_no & 63) * LINE : g_ram + static_cast<size_t>(line_no) * LINE;
    }
};
size_t rec_after(uint32_t f) { for (size_t i = 0; i < recs.size(); i++) if (recs[i].frame == f + 1 && recs[i].done) return i; return recs.size(); }
bool build_snap(uint32_t f, const std::vector<uint32_t>& pages, Snap& s) {
    const size_t j = rec_after(f);
    if (j == recs.size()) return false;
    s.pages = pages;
    s.slot.assign(OFF_SPAN >> PAGE_SHIFT, -1);
    s.data.resize(pages.size() * 4096);
    for (size_t i = 0; i < pages.size(); i++) { s.slot[pages[i]] = static_cast<int32_t>(i); std::memcpy(s.data.data() + i * 4096, g_ram + (static_cast<size_t>(pages[i]) << PAGE_SHIFT), 4096); }
    for (size_t r = recs.size(); r-- > j;) {   // newest first: the oldest record's bytes end up in the copy
        const Undo& u = recs[r].u;
        size_t at = u.b.size();
        for (size_t i = u.r.size(); i-- > 0;) {
            const auto [off, len] = u.r[i];
            at -= len;
            for (uint32_t k = 0; k < len; k += LINE) {
                const uint32_t o = off + k, pg = o >> PAGE_SHIFT;
                const int32_t sl = s.slot[pg];
                if (sl >= 0) std::memcpy(s.data.data() + static_cast<size_t>(sl) * 4096 + (o & 4095), u.b.data() + at + k, LINE);
            }
        }
    }
    return true;
}

using Mac = std::array<uint8_t, 6>;
// One requesting player (1-on-1: the second fighter; tag battle: every other human asks the roster host): its own send queue and pacing, the snapshot and hashes are shared.
struct HostPeer {
    double last = 0; bool done = false;
    size_t cursor = 0;                          // the next HASH packet to send
    std::deque<uint16_t> resend;                // HASH packets asked for again
    bool second_round = false;                  // every HASH packet goes out twice: only in a repair, to a player of an earlier version (it asks for a lost one after 350 ms of silence)
    std::deque<std::vector<uint8_t>> out;       // DATA answers
    std::set<std::pair<uint32_t, uint64_t>> queued;   // (page, mask) answers waiting in `out` (a repeated NEED does not queue them twice)
};
struct HostSess {
    bool on = false; uint32_t id = 0;
    Snap snap; std::vector<uint16_t> hashes;   // 64 per snapshot page, 0 = a line other threads write (not compared)
    size_t total = 0;                           // HASH packets
    std::map<Mac, HostPeer> peers;
    double last_pump = 0, tokens = 0;           // bytes that may go out now (all players together)
    uint32_t needs_in = 0, data_out = 0, hashes_out = 0, pumps = 0; double t_start = 0;
} g_host;
struct GuestSess {
    std::vector<uint32_t> learned;   // lines a learning pass found to differ (marked when it completes)
    std::set<uint32_t> mb_pages;     // rs_model_records: pages asked for because a model block's record lies there
    std::vector<uint32_t> row_line; std::set<uint32_t> peek;   // rs_layout_split: the lines of this copy's fighters' +0x2F8 words; those of them fetched only to be looked at, never patched
    bool on = false, learn = false, ready = false; uint32_t id = 0, f = 0;
    double t0 = 0, last_rx = 0, last_req = 0, last_need = 0, last_data = 0, last_hash = 0;
    std::vector<std::pair<uint32_t, uint64_t>> ask_q;   // NEED entries still to be sent (a few packets a pass)
    Snap snap;
    std::map<uint32_t, std::array<uint16_t, 64>> theirs;
    std::set<uint16_t> got; uint16_t total = 0;
    double rtt = 0;                         // from the first question to the first hash packet
    int newest = -1; std::map<uint16_t, double> holes;   // hash packets a later one overtook -> when they are asked for
    std::map<std::pair<uint32_t, uint64_t>, std::vector<uint8_t>> need;   // (page, mask) -> the lines once they are here
    size_t left = 0;           // line groups asked for and not here yet
    uint32_t data_in = 0, hash_in = 0, asked = 0, passes = 0;
    uint32_t uw_patched = 0;   // (opt-out: differing lines neither copy wrote, patched anyway)
    uint32_t skip_unwritten = 0; std::map<uint32_t, uint32_t> skip_uw_pages;   // (differing lines neither copy wrote in the fight: per-copy, left as they are)
    uint32_t skip_noise = 0; std::map<uint32_t, uint32_t> skip_pages;   // (diagnostic) differing lines left out as learned by-design differences
    std::set<uint32_t> own; bool own_set = false; int own_tries = 0; double last_own = 0; uint32_t own_n = 0;   // pages only this copy has written, their hashes still to come
    bool nak = false;          // the host answered NAK / ABORT (it holds no session for this player)
} g_guest;
bool g_rs_layout_split = false;   // this battle's fighters are at other addresses on the host (rs_layout_split): no resync can repair it
bool leave_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_LEAVE_OLD") != nullptr; return v; }

std::vector<uint8_t> rs_msg(uint8_t kind, uint32_t id) { std::vector<uint8_t> o{kind}; p32(o, id); return o; }

void host_end(const char* why) { if (g_host.on) std::fprintf(stderr, "[ROLLBACK] %s (serving frame %u to %zu player(s)): %s (%u hash packets, %u NEED entries in, %u line packets out; %u root passes in %.0f ms)\n", g_host.id & NOISE_FLAG ? "learning the by-design differences, no split" : "resync", g_host.id & ~NOISE_FLAG, g_host.peers.size(), why, g_host.hashes_out, g_host.needs_in, g_host.data_out, g_host.pumps, now_ms() - g_host.t_start); g_host = HostSess{}; }
// A page this copy has not written, asked for by a player that has: as it was after frame f (the undo records hold it if it was written since).
void snap_add(Snap& s, uint32_t f, uint32_t pg) {
    const size_t at = s.data.size(), j = rec_after(f) == recs.size() ? 0 : rec_after(f);
    s.slot[pg] = static_cast<int32_t>(at / 4096); s.data.resize(at + 4096);
    std::memcpy(s.data.data() + at, g_ram + (static_cast<size_t>(pg) << PAGE_SHIFT), 4096);
    for (size_t r = recs.size(); r-- > j;) {
        const Undo& u = recs[r].u; size_t b = u.b.size();
        for (size_t i = u.r.size(); i-- > 0;) { const auto [off, len] = u.r[i]; b -= len; for (uint32_t k = 0; k < len; k += LINE) if ((off + k) >> PAGE_SHIFT == pg) std::memcpy(s.data.data() + at + ((off + k) & 4095u), u.b.data() + b + k, LINE); }
    }
}
// `from` = who sent it (the tag provider's MAC; the pad link has one peer: zeros).
void host_message(const std::vector<uint8_t>& m, const uint8_t* from) {
    const uint32_t id = g32(&m[1]);
    Mac who; std::memcpy(who.data(), from, 6);
    if (m[0] == 0 && m.size() >= 6) {   // REQ
        if (g_host.on && g_host.id != id && g_host.peers.count(who) && !leave_old()) {   // a player already in the session asks for another frame: it left the old one
            g_host.peers.erase(who);
            if (g_host.peers.empty()) host_end("replaced by a newer request");
        }
        if (g_host.on && g_host.id != id) {
            if (!(g_host.peers.size() == 1 && g_host.peers.count(who))) {   // another frame than the one being served to other players: this player gives up at once (NAK)
                auto o = rs_msg(5, id); P_rs_send(from, o.data(), o.size());
                return;
            }
            host_end("replaced by a newer request");   // (the one player it served has dropped that resync and asks again)
        }
        if (!g_host.on) {
            // Not played here yet: no answer, the player asks again after 700 ms.
            const uint32_t next = (id & ~NOISE_FLAG) + 1;
            if (!pace_old() && !learning && !recs.empty() && (recs.back().frame < next || (recs.back().frame == next && !recs.back().done))) return;
            g_host = HostSess{};
            std::vector<uint32_t> pages = hot;
            if (static const bool fxs = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_FXSERVE") != nullptr; fxs) {   // (that aid changes a count of the hit sparks below: its page is served even when no spark flew yet)
                const uint32_t c = r32(SPARK_PTR) + 0x2598u + 6u * 0x14u, pg = (c - 0x08000000u) >> PAGE_SHIFT;
                if (c >= 0x08800000u && c < 0x0A000000u && std::find(pages.begin(), pages.end(), pg) == pages.end()) pages.push_back(pg);
            }
            std::sort(pages.begin(), pages.end());
            if (learning || !build_snap(id & ~NOISE_FLAG, pages, g_host.snap)) {
                std::fprintf(stderr, "[ROLLBACK] resync from frame %u asked for: no undo record that far back (oldest %u): answering ABORT\n", id & ~NOISE_FLAG, recs.empty() ? 0 : recs.front().frame);
                auto o = rs_msg(5, id); P_rs_send(from, o.data(), o.size());
                g_host = HostSess{};
                return;
            }
            g_host.on = true; g_host.id = id; g_host.t_start = now_ms();
            {   // PSPRECOMP_ROLLBACK_TEST_BBSERVE=1: the served state (this snapshot, not the game's memory) has the EX
                // sphere billboard buffer index changed (bit 1), so the player always gets a differing billboard word
                static const bool bbs = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_BBSERVE") != nullptr;
                const uint32_t mgr = r32(0x08ABBDF8u), a = mgr + 0xC0u, ln = (a - 0x08000000u) / LINE, pg = ln / 64;
                if (bbs && !(id & NOISE_FLAG) && mgr >= 0x08800000u && mgr < 0x0A000000u && pg < g_host.snap.slot.size() && g_host.snap.slot[pg] >= 0) {
                    uint8_t* q = const_cast<uint8_t*>(g_host.snap.line(ln)) + (a & (LINE - 1)); q[0] ^= 2u;   // (bit 1: 2 / 3 always differ from the player's 0 / 1; the game reads it as == 0 or not, like 1)
                    std::fprintf(stderr, "[ROLLBACK] test: serving frame %u with the EX sphere billboard index at %08X changed\n", id & ~NOISE_FLAG, a);
                }
            }
            {   // PSPRECOMP_ROLLBACK_TEST_FXSERVE=1: in the served state (this snapshot, not the game's memory) the
                // first snapshot line of the effect system heap (the setup's arena, dissidia_model_fxsys_block) with a
                // non-pointer word gets that word changed (^ 1): the other copy's object at that address, as when the
                // copies sub-allocated their effects in another order
                static const bool fxs = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_FXSERVE") != nullptr;
                Snap& sn = g_host.snap;
                auto in_snap = [&](uint32_t a) { const uint32_t ln = (a - 0x08000000u) / LINE; return (ln >> 6) < sn.slot.size() && sn.slot[ln >> 6] >= 0; };
                auto sp = [&](uint32_t a) { return const_cast<uint8_t*>(sn.line((a - 0x08000000u) / LINE)) + (a & (LINE - 1)); };
                auto sr32 = [&](uint32_t a) { uint32_t v; std::memcpy(&v, sp(a), 4); return v; };
                if (const uint32_t bs = r32(0x089D6A10u), f1 = fxs && is_ptr_word(bs) ? r32(bs + 60u) : 0u; is_ptr_word(f1)) {   // (fighter 1's motion trails: the count in use, or in a learning pass the ring's size, a word the check compares)
                    const uint32_t c = f1 + (id & NOISE_FLAG ? 0x778u : 0x780u);
                    if (in_snap(c)) { const uint32_t v = sr32(c) + 1u; std::memcpy(sp(c), &v, 4); std::fprintf(stderr, "[ROLLBACK] test: serving frame %u with the motion trail word at %08X changed to %u (%s)\n", id & ~NOISE_FLAG, c, v, id & NOISE_FLAG ? "learning" : "resync"); }
                }
                if (fxs && !(id & NOISE_FLAG)) {
                    uint32_t n = 0, done = 0; const uint32_t b = ::dissidia_model_fxsys_block(&n);
                    for (uint32_t a = b; b && a + 64u <= b + n && !done; a += 64u) {
                        if (!in_snap(a)) { a = ((a + 4096u) & ~4095u) - 64u; continue; }   // (the next page)
                        const uint32_t ln = (a - 0x08000000u) / LINE;
                        bool ptrs = false; for (uint32_t w = 0; w < 64u; w += 4) ptrs |= is_ptr_word(sr32(a + w));
                        if (ptrs || rs_line_out(ln) || noise_bit(ln) || struct_line(ln) || !fight_written(ln)) continue;   // (a line the player compares and the line rules patch)
                        for (uint32_t w = 0; w < 64u; w += 4) {
                            const uint32_t v = sr32(a + w);
                            if (!v || is_ptr_word(v) || is_ptr_word(v ^ 1u)) continue;
                            const uint32_t nv = v ^ 1u; std::memcpy(sp(a + w), &nv, 4); done = a + w;
                            break;
                        }
                    }
                    if (const uint32_t c = r32(SPARK_PTR) + 0x2598u + 6u * 0x14u; c >= 0x08800000u && c < 0x0A000000u && in_snap(c)) {   // (and one live count of the hit sparks, as when the copies hold different sparks)
                        const uint32_t v = sr32(c) + 1u; std::memcpy(sp(c), &v, 4); std::fprintf(stderr, "[ROLLBACK] test: serving frame %u with the live count of the type 6 sparks at %08X changed to %u\n", id & ~NOISE_FLAG, c, v);
                    }
                    if (done) std::fprintf(stderr, "[ROLLBACK] test: serving frame %u with a word of the setup's effect pool block changed at %08X\n", id & ~NOISE_FLAG, done);
                    else std::fprintf(stderr, "[ROLLBACK] test: serving frame %u: no effect pool block to change\n", id & ~NOISE_FLAG);
                }
            }
            g_host.hashes.assign(pages.size() * 64, 0);
            for (size_t i = 0; i < pages.size(); i++) for (uint32_t l = 0; l < 64; l++) {
                const uint32_t ln = pages[i] * 64 + l;
                g_host.hashes[i * 64 + l] = rs_line_out(ln) ? 0 : served_hash(g_host.snap.line(ln), ln);
            }
            rs_dump((id & NOISE_FLAG) ? "hostlearn" : "host", id & ~NOISE_FLAG, pages, [](uint32_t pg, const void* c) { return static_cast<const Snap*>(c)->line(pg * 64); }, &g_host.snap);
            g_host.total = (pages.size() + PAGES_PER_PACKET - 1) / PAGES_PER_PACKET;
            if (g_rs_struct_out) { std::fprintf(stderr, "[ROLLBACK] RSINV resync: %llu checked-structure lines not served (foreign / presentation)\n", (unsigned long long)g_rs_struct_out); g_rs_struct_out = 0; }
            if (log_on()) std::fprintf(stderr, "[ROLLBACK] resync: serving the state after frame %u (%zu pages, %zu packets)\n", id & ~NOISE_FLAG, pages.size(), g_host.total);
        }
        HostPeer& pe = g_host.peers[who];
        pe.done = false; pe.last = now_ms();
        const uint32_t n = m[5];
        const bool asks = m.size() > 6 + 2 * n && (m[6 + 2 * n] & 1);   // (a byte behind the list: this player asks for a lost packet at once)
        if (n == 0) { pe.cursor = 0; pe.second_round = pace_old() || (!asks && !(id & NOISE_FLAG)); }   // (first ask: everything)
        else for (uint32_t k = 0; k < n && 6 + 2 * (k + 1) <= m.size(); k++) { const uint16_t seq = g16(&m[6 + 2 * k]); if (seq < g_host.total && pe.resend.size() < 512) pe.resend.push_back(seq); }
    } else if (g_host.on && g_host.id == id && g_host.peers.count(who)) {
        HostPeer& pe = g_host.peers[who];
        pe.last = now_ms();
        if (m[0] == 2 && m.size() >= 6) {   // NEED
            const uint32_t n = m[5];
            for (uint32_t k = 0; k < n && 6 + 12 * (k + 1) <= m.size(); k++) {
                const uint32_t pg = g32(&m[6 + 12 * k]); const uint64_t mask = g64(&m[10 + 12 * k]);
                if (pg >= g_host.snap.slot.size() || g_host.snap.slot[pg] < 0) continue;
                g_host.needs_in++;
                if (!pe.queued.insert({pg, mask}).second) continue;
                auto o = rs_msg(3, id); p32(o, pg); p64(o, mask);
                for (uint32_t l = 0; l < 64; l++) if (mask >> l & 1) { const uint8_t* q = g_host.snap.line(pg * 64 + l); o.insert(o.end(), q, q + LINE); }
                pe.out.push_back(std::move(o));
                st.rs_lines += __builtin_popcountll(mask);
            }
        } else if (m[0] == 10 && m.size() >= 6) {   // PAGES: pages only that player has written in the fight -> their hashes (OWN)
            const uint32_t n = std::min<uint32_t>(m[5], static_cast<uint32_t>((m.size() - 6) / 4));
            for (uint32_t k = 0; k < n; k += PAGES_PER_PACKET) {
                auto o = rs_msg(11, id); const uint32_t c = std::min<uint32_t>(PAGES_PER_PACKET, n - k); o.push_back(static_cast<uint8_t>(c));
                for (uint32_t q = 0; q < c; q++) {
                    const uint32_t pg = g32(&m[6 + 4 * (k + q)]); const bool ok = pg < g_host.snap.slot.size() && eligible(pg);
                    if (ok && g_host.snap.slot[pg] < 0) snap_add(g_host.snap, id & ~NOISE_FLAG, pg);
                    p32(o, pg); for (uint32_t l = 0; l < 64; l++) p16(o, !ok || rs_line_out(pg * 64 + l) ? 0u : served_hash(g_host.snap.line(pg * 64 + l), pg * 64 + l));
                }
                pe.out.push_back(std::move(o));
            }
        } else if (m[0] == 6) {   // LEAVE: this player dropped the resync (its own checks ruled it out): the session goes on for the others, or ends
            g_host.peers.erase(who);
            if (g_host.peers.empty()) host_end("the player(s) dropped it");
            else { bool all = true; for (auto& [k, v] : g_host.peers) all = all && v.done; if (all) host_end("done"); }
        } else if (m[0] == 4) {   // DONE: the session ends when every player that asked is done
            pe.done = true;
            bool all = true; for (auto& [k, v] : g_host.peers) all = all && v.done;
            if (all) host_end("done");
        }
    }
}
size_t host_hash_packet(size_t seq, const Mac& to) {   // -> its size
    auto o = rs_msg(1, g_host.id); p16(o, seq); p16(o, g_host.total);
    const size_t first = seq * PAGES_PER_PACKET, n = std::min(PAGES_PER_PACKET, g_host.snap.pages.size() - first);
    o.push_back(static_cast<uint8_t>(n));
    static const bool t_bad = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_BADPAGE") != nullptr;   // (tagteam_test mp_rb_badpage: the first page number sent is garbage)
    for (size_t k = 0; k < n; k++) {
        p32(o, t_bad && !seq && !k ? 0x03FFFFF0u : g_host.snap.pages[first + k]);
        for (uint32_t l = 0; l < 64; l++) p16(o, g_host.hashes[(first + k) * 64 + l]);
    }
    P_rs_send(to.data(), o.data(), o.size());
    g_host.hashes_out++;
    return o.size();
}
void host_pump() {
    if (!g_host.on) return;
    const double now = now_ms();
    const double since = g_host.last_pump ? now - g_host.last_pump : 0;
    double busy = 0;                            // players that still get something
    for (auto& [k, v] : g_host.peers) busy += !v.done && (!v.out.empty() || !v.resend.empty() || v.cursor < g_host.total);
    busy = std::max(busy, 1.0);
    const double rate = ((g_host.id & NOISE_FLAG) ? LEARN_RATE : REPAIR_RATE) * std::min(2.0, 0.5 + 0.5 * busy);   // (all together: two players 1.5 times, three and more twice as much)
    g_host.tokens = g_host.last_pump ? std::min(g_host.tokens + since * rate, SAVED_MS * rate) : FIRST_MS * rate;
    const int per = pace_old() ? std::clamp(static_cast<int>(since), PACKETS_PER_PASS, 80) : static_cast<int>(g_host.tokens / busy);
    auto cost = [](size_t bytes) { return pace_old() ? 1 : static_cast<int>(bytes) + WIRE_HEAD; };
    g_host.last_pump = now; g_host.pumps++;
    for (auto it = g_host.peers.begin(); it != g_host.peers.end();) {
        HostPeer& pe = it->second; const Mac& to = it->first;
        int budget = pe.done && !pace_old() ? 0 : per;
        const int had = budget;
        while (budget > 0 && !pe.out.empty()) {
            const auto& o = pe.out.front();
            P_rs_send(to.data(), o.data(), o.size());
            budget -= cost(o.size());
            pe.queued.erase({g32(&o[5]), g64(&o[9])});
            pe.out.pop_front(); g_host.data_out++;
        }
        while (budget > 0 && !pe.resend.empty()) { budget -= cost(host_hash_packet(pe.resend.front(), to)); pe.resend.pop_front(); }
        while (budget > 0 && pe.cursor < g_host.total) {
            budget -= cost(host_hash_packet(pe.cursor++, to));
            if (pe.cursor == g_host.total && pe.second_round) { pe.second_round = false; pe.cursor = 0; }
        }
        g_host.tokens -= had - budget;
        if (now_ms() - pe.last > HOST_IDLE_MS) it = g_host.peers.erase(it); else ++it;
    }
    if (g_host.peers.empty()) host_end("the other copy went quiet");
}

// A learning pass that came to nothing (no answer, no record of its frame) is tried again: with nothing learned a repair also patches what each copy
// has for itself. A round frame number: several players of a tag battle then ask for the same one.
void learn_again(uint32_t f) {
    const uint32_t now = P_frame();
    if (pace_old() || now >= 3000) return;
    for (int k = 0; k < 2; k++) if (noise_at[k] == f + 12) { noise_at[k] = (now / 60 + 2) * 60; if (k == 0 && noise_at[1] < noise_at[0] + 120) noise_at[1] = noise_at[0] + 120; }
}
void guest_end(bool ok, const char* why) {
    if (!g_guest.on) return;
    const bool learn = g_guest.learn;
    const uint32_t f = g_guest.f;
    if (!learn || !ok) {
        std::fprintf(stderr, "[ROLLBACK] %s from the state after frame %u: %s in %.0f ms (%zu line groups asked for, %u answers in of %u asked; %u of %u hash packets in; %u root passes; %u pages only this copy wrote)\n", learn ? "by-design differences learned" : "resync", f, why, now_ms() - g_guest.t0, g_guest.need.size(), g_guest.data_in, g_guest.asked, g_guest.hash_in, (unsigned)g_guest.total, g_guest.passes, g_guest.own_n);
        if (g_guest.need.size() > 500) {   // where a large request lies, by MB of guest memory
            std::map<uint32_t, uint32_t> mb; for (auto& [k, v] : g_guest.need) mb[k.first >> 8] += __builtin_popcountll(k.second);
            std::fprintf(stderr, "[ROLLBACK]   lines asked for by MB:"); for (auto& [m, c] : mb) if (c >= 64) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (m << 20), c); std::fprintf(stderr, "\n");
        }
        if (!learn && g_guest.uw_patched) std::fprintf(stderr, "[ROLLBACK] RSINV resync: %u differing lines neither copy wrote in the fight PATCHED\n", g_guest.uw_patched);
        if (!learn && g_guest.skip_unwritten) {
            std::fprintf(stderr, "[ROLLBACK]   %u differing lines neither copy wrote in the fight left as they are (per-copy):", g_guest.skip_unwritten);
            int k = 0; for (auto& [p, c] : g_guest.skip_uw_pages) if (k++ < 16) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (p << PAGE_SHIFT), c);
            std::fprintf(stderr, "\n");
        }
        if (!learn && g_guest.skip_noise) {
            std::fprintf(stderr, "[ROLLBACK]   %u differing lines hold learned by-design words (%s):", g_guest.skip_noise, noise_lines() ? "left out" : "the other words patched");
            for (auto& [p, c] : g_guest.skip_pages) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (p << PAGE_SHIFT), c);
            { const uint32_t bs = r32(0x089D6A10u); std::fprintf(stderr, " | fighters %08X %08X", bs ? r32(bs + 56) : 0, bs ? r32(bs + 60) : 0); }
            std::fprintf(stderr, "\n");
        }
    }
    if (ok) { auto o = rs_msg(4, g_guest.id); for (int i = 0; i < 2; i++) P_rs_send(nullptr, o.data(), o.size()); }
    // A failed or dropped session tells the host it left.
    else if (!leave_old() && !g_guest.nak) { auto o = rs_msg(6, g_guest.id); for (int i = 0; i < 2; i++) P_rs_send(nullptr, o.data(), o.size()); }
    if (learn && !ok && !relearn_old() && g_relearn_tries++ < 3) noise_at[1] = P_frame() + 300;
    g_guest = GuestSess{};
    if (learn && !ok) learn_again(f);
    P_rs_finish(ok && !learn ? f : 0xFFFFFFFFu, ok || learn);   // (a learning pass that failed does not hold up a repair)
}
// A resync from the state after frame f would rewind over a load (dropped; the next check asks from a newer frame): the reason, else nullptr.
const char* rs_over_load(uint32_t f) {
    const bool nocross = ENV_HOT("PSPRECOMP_ROLLBACK_NOCROSS") != nullptr || (!P_tt() && !(ENV_HOT("PSPRECOMP_ROLLBACK_CROSS") && ENV_HOT("PSPRECOMP_ROLLBACK_CROSS")[0] == '1'));   // 1-on-1: never across a loading barrier by default
    if (nocross && barrier > f) return "dropped (a loading step ran after its frame: rewinding over it is not safe; asking again from a newer frame)";
    if (!nocross && load_barrier > f && !load_cross_ok()) return "dropped (a file load ran after its frame: rewinding over it is not safe; asking again from a newer frame)";
    static const bool unsaved_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_UNSAVED_OLD") != nullptr;
    if (!unsaved_old && unsaved_barrier > f) return "dropped (a fighter was made, moved or handed over after its frame, which a rewind does not undo; asking again from a newer frame)";
    return nullptr;
}
uint32_t rs_layout_split();   // below
bool rs_peek_old() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_RS_LAYOUTPEEK_OLD") != nullptr; return v; }
bool rs_row_ptr(uint32_t v) { return v >= 0x09AFEE60u && v < 0x09AFEE60u + 1170u * 0x44u && (v - 0x09AFEE60u) % 0x44u == 0; }   // a row of the object table
void rs_row_lines() {   // (rs_layout_split)
    static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_RS_LAYOUT_OLD") != nullptr;
    if (off || !P_tt() || g_guest.learn) return;
    uint32_t f[16]; const int n = dissidia_tagteam_fighters(f, 14);
    for (int i = 0; i < n; i++) {
        const uint32_t at = f[i] + 0x2F8u - 0x08000000u, line = at / LINE;
        if (!is_ptr_word(f[i]) || (line >> 6) >= g_guest.snap.slot.size() || g_guest.snap.slot[line >> 6] < 0) continue;
        uint32_t mine; std::memcpy(&mine, g_guest.snap.line(line) + at % LINE, 4);
        if (rs_row_ptr(mine)) g_guest.row_line.push_back(line);
    }
}
void guest_start(uint32_t id) {
    // Known before anything is asked: dropped at once. PSPRECOMP_ROLLBACK_RS_LATEDROP=1: found at the rewind, as
    // before.
    static const bool late_drop = ENV_HOT("PSPRECOMP_ROLLBACK_RS_LATEDROP") != nullptr;
    if (!late_drop && !(id & NOISE_FLAG)) if (const char* why = rs_over_load(id & ~NOISE_FLAG)) { std::fprintf(stderr, "[ROLLBACK] resync from the state after frame %u: %s (before asking)\n", id & ~NOISE_FLAG, why); P_rs_finish(0xFFFFFFFFu, true); return; }
    if (g_rs_layout_split && !(id & NOISE_FLAG)) { P_rs_finish(0xFFFFFFFFu, false); return; }
    g_guest = GuestSess{};
    g_guest.on = true; g_guest.id = id; g_guest.f = id & ~NOISE_FLAG; g_guest.learn = (id & NOISE_FLAG) != 0;
    g_guest.t0 = g_guest.last_rx = now_ms(); g_guest.last_req = 0;
    std::vector<uint32_t> pages = hot;
    std::sort(pages.begin(), pages.end());
    if (learning || !build_snap(g_guest.f, pages, g_guest.snap)) { std::fprintf(stderr, "[ROLLBACK] resync from frame %u: no undo record that far back (oldest %u)%s\n", g_guest.f, recs.empty() ? 0 : recs.front().frame, learning ? " (still learning)" : ""); g_guest.on = false; if (g_guest.learn) learn_again(g_guest.f); P_rs_finish(0xFFFFFFFFu, g_guest.learn); }
    else rs_row_lines();
}
// A page of the other copy's hashes arrived: which of its lines differ from this copy's state after the frame? In a
// learning pass those are the by-design ones. Diagnostic PSPRECOMP_ROLLBACK_LEARN_WORDS=1: a learning pass also fetches
// them and logs which words differ.
bool learn_words() { static const bool v = ENV_HOT("PSPRECOMP_ROLLBACK_LEARN_WORDS") != nullptr; return v; }
void learn_words_report() {
    GuestSess& g = g_guest;
    const uint32_t bs = r32(0x089D6A10u);
    uint32_t fa[2] = {bs ? r32(bs + 56) : 0, bs ? r32(bs + 60) : 0};
    std::map<uint32_t, uint32_t> fw[2];   // offset in the fighter block -> times
    uint32_t lines = 0, words = 0, other = 0; int shown = 0;
    for (auto& [k, bytes] : g.need) {
        if (bytes.empty()) continue;
        size_t at = 0;
        for (uint32_t l = 0; l < 64; l++) if (k.second >> l & 1) {
            const uint32_t line = k.first * 64 + l, a0 = 0x08000000u + line * LINE;
            const uint8_t* mine = g.snap.line(line);
            lines++;
            for (int w = 0; w < 64; w += 4) {
                uint32_t t, m; std::memcpy(&t, &bytes[at + w], 4); std::memcpy(&m, mine + w, 4);
                if (t == m || is_ptr_word(t) || is_ptr_word(m)) continue;
                words++;
                const uint32_t a = a0 + w;
                bool inf = false;
                for (int f = 0; f < 2; f++) if (fa[f] && a >= fa[f] && a < fa[f] + 0x2000u) { fw[f][a - fa[f]]++; inf = true; if (shown++ < 60) std::fprintf(stderr, "[ROLLBACK]   learn: fighter%d+%04X: %08X here, %08X there\n", f, a - fa[f], m, t); }
                if (!inf) other++;
            }
            at += LINE;
        }
    }
    std::fprintf(stderr, "[ROLLBACK]   learn words (frame %u): %u lines, %u non-pointer words differ (%u outside the fighters' blocks); fighter0 %zu offsets, fighter1 %zu offsets\n", g.f, lines, words, other, fw[0].size(), fw[1].size());
}
void guest_compare_page(uint32_t pg, const std::array<uint16_t, 64>& h) {
    GuestSess& g = g_guest;
    // the page number comes from the network: one past the end of the RAM read and wrote outside the page tables
    static const bool pg_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_PAGECHECK_OLD") != nullptr;
    if (!pg_old && pg >= g.snap.slot.size()) { static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[ROLLBACK] resync: page number %08X from the other copy is out of range: ignored\n", pg); return; }
    g.theirs[pg] = h;   // (rs_apply: a handle-heap block header line that was not fetched is equal only if its page was compared, fx_block)
    uint64_t mask = 0;
    for (uint32_t l = 0; l < 64; l++) {
        const uint32_t line = pg * 64 + l;
        if (h[l] == 0 || rs_line_out(line)) continue;
        const bool sl = struct_line(line);
        if (noise_bit(line) && !g.learn && !sl && !(rs_diag() & 1)) continue;
        const uint8_t* mine = g.snap.line(line);
        if (hash15(mine, line, sl) != (h[l] & 0xFFFEu)) {
            if (!g.learn && !sl && !(h[l] & 1u) && !fight_written(line)) { if (!rs_unwritten_old()) { g.skip_unwritten++; g.skip_uw_pages[pg]++; continue; } g.uw_patched++; }
            if (g.learn) g.learned.push_back(line);
            else if (noise_bit(line)) { g.skip_noise++; g.skip_pages[pg]++; }   // (a checked structure's line: fetched, the words beside the by-design ones are patched)
            if (!g.learn || sl || learn_words()) mask |= 1ull << l;   // (a learning pass fetches the checked structures' lines: their by-design words)
        }
    }
    static const bool test_skip = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_ROWSKIP") != nullptr;   // (tagteam_test mp_rb_layout_split: these lines never count as differing, as when nobody wrote them in the fight)
    if (test_skip) for (uint32_t line : g.row_line) if (line >> 6 == pg) mask &= ~(1ull << (line & 63));
    uint64_t part = 0; int c = 0;
    auto add = [&](uint64_t pm) { g.need[{pg, pm}]; g.ask_q.push_back({pg, pm}); g.left++; };
    if (!rs_peek_old()) for (uint32_t line : g.row_line) if (line >> 6 == pg && !(mask >> (line & 63) & 1) && g.peek.insert(line).second) add(1ull << (line & 63));
    for (uint32_t l = 0; l < 64; l++) if (mask >> l & 1) { part |= 1ull << l; st.rs_diff_lines++; if (++c == LINES_PER_DATA) { add(part); part = 0; c = 0; } }
    if (part) add(part);
}
// The model memory (allocator at 0x089DAEE8: three chains of records, each right behind its block: +0 the block's start, +8 the next record).
template <class F> void model_blocks(F&& f) {
    for (uint32_t k = 0; k < 3; k++) {
        uint32_t n = 0;
        for (uint32_t rec = r32(0x089DAEF4u + 24u * k); is_ptr_word(rec) && !(rec & 3u) && n < 4096u; n++, rec = r32(rec + 8u)) {
            const uint32_t lo = r32(rec); if (!is_ptr_word(lo) || lo >= rec) break;
            f(rec, lo);
        }
    }
}
// Is this model block the same one on the host? 1 yes, 0 another block there, -1 not known (yet).
int model_block_same(uint32_t rec) {
    GuestSess& g = g_guest;
    const uint32_t line = psp_off(rec) / LINE, pg = line >> 6, bit = line & 63;
    for (auto it = g.need.lower_bound({pg, 0}); it != g.need.end() && it->first.first == pg; ++it) if (it->first.second >> bit & 1) {
        const size_t o = static_cast<size_t>(__builtin_popcountll(it->first.second & ((1ull << bit) - 1))) * LINE + (rec & 63u);
        if (o + 4 > it->second.size()) return -1;
        uint32_t t, m; std::memcpy(&t, &it->second[o], 4); std::memcpy(&m, g.snap.line(line) + (rec & 63u), 4);
        return t == m;
    }
    const auto h = g.theirs.find(pg);
    if (h == g.theirs.end() || !h->second[bit]) return -1;
    return hash15(g.snap.line(line), line, struct_line(line)) == (h->second[bit] & 0xFFFEu) ? 1 : -1;
}
// The records of the model blocks that have lines to patch: what the host holds there is asked for, to be looked at only (rs_apply). Nobody writes the record of a model loaded before
// the fight, so its line never came by itself. True = something was asked for.
bool rs_model_records() {
    GuestSess& g = g_guest;
    if (g.learn) return false;
    std::set<uint32_t> lines;
    for (auto& [k, v] : g.need) for (uint32_t l = 0; l < 64; l++) if ((k.second >> l & 1) && !g.peek.count(k.first * 64 + l)) lines.insert(k.first * 64 + l);
    bool asked = false;
    model_blocks([&](uint32_t rec, uint32_t lo) {
        const uint32_t line = psp_off(rec) / LINE, pg = line >> 6;
        const auto it = lines.lower_bound(psp_off(lo) / LINE);
        if (it == lines.end() || *it > line || pg >= g.snap.slot.size() || lines.count(line) || model_block_same(rec) >= 0) return;
        const auto h = g.theirs.find(pg);
        if (h == g.theirs.end()) { if (g.mb_pages.insert(pg).second) { g.own.insert(pg); g.own_tries = 0; g.last_own = 0; asked = true; } }
        else if (h->second[line & 63] && g.peek.insert(line).second) { const uint64_t pm = 1ull << (line & 63); g.need[{pg, pm}]; g.ask_q.push_back({pg, pm}); g.left++; asked = true; }
    });
    return asked;
}
void guest_message(const std::vector<uint8_t>& m) {
    GuestSess& g = g_guest;
    if (g32(&m[1]) != g.id) return;
    g.last_rx = now_ms();
    if (m[0] == 5) { g_guest.nak = true; guest_end(false, "refused: the other copy has no record that far back, or is repairing another player right now"); return; }
    if (m[0] == 1 && m.size() >= 10) {
        const uint16_t seq = g16(&m[5]); const uint32_t n = m[9];
        if (!g.total && g.last_req) g.rtt = now_ms() - g.last_req;
        g.total = g16(&m[7]);
        if (!g.got.count(seq) && seq < g.total && m.size() >= 10 + n * 132) {
            g.got.insert(seq); g.hash_in++; g.last_hash = now_ms();
            if (!pace_old()) for (int q = g.newest + 1; q < seq; q++) g.holes[static_cast<uint16_t>(q)] = g.last_hash + 40;   // (40 ms: it may only be late)
            g.newest = std::max<int>(g.newest, seq); g.holes.erase(seq);
            for (uint32_t k = 0; k < n; k++) {
                const uint8_t* q = &m[10 + k * 132];
                std::array<uint16_t, 64> h; for (int l = 0; l < 64; l++) h[l] = g16(q + 4 + 2 * l);
                guest_compare_page(g32(q), h);   // (asks for the differing lines right away: the data starts while the other hashes are still coming)
            }
        }
    } else if (m[0] == 11 && m.size() >= 6 && m.size() >= 6 + m[5] * 132u) {
        for (uint32_t k = 0; k < m[5]; k++) {
            const uint8_t* q = &m[6 + k * 132]; if (!g.own.erase(g32(q))) continue;
            std::array<uint16_t, 64> h; for (int l = 0; l < 64; l++) h[l] = g16(q + 4 + 2 * l);
            guest_compare_page(g32(q), h);
        }
    } else if (m[0] == 3 && m.size() >= 17) {
        const uint32_t pg = g32(&m[5]); const uint64_t mask = g64(&m[9]);
        auto it = g.need.find({pg, mask});
        if (it != g.need.end() && it->second.empty() && m.size() >= 17 + static_cast<size_t>(__builtin_popcountll(mask)) * LINE) { it->second.assign(m.begin() + 17, m.begin() + 17 + __builtin_popcountll(mask) * LINE); g.left--; g.data_in++; g.last_data = now_ms(); }
    }
}
void guest_pump() {
    GuestSess& g = g_guest;
    if (!g.on || g.ready) return;
    g.passes++;
    const double t = now_ms();
    if (t - g.last_rx > GUEST_IDLE_MS || t - g.t0 > (g.learn && !relearn_old() ? LEARN_MAX_MS : GUEST_MAX_MS)) { guest_end(false, "GAVE UP (no answer; the battle goes on)"); return; }
    if (g.learn && P_tt() && !relearn_old() && dissidia_ttrb_rs_mismatch()) { guest_end(false, "dropped (a check differed: the repair goes first)"); return; }
    const bool all_hashes = g.total && g.got.size() >= g.total;
    const double answer = std::max(200.0, g.rtt + 120);   // an answer to a second question would be here by then
    std::vector<uint16_t> miss;                           // (none: all of them, the first question)
    auto ask = [&] {
        auto o = rs_msg(0, g.id); o.push_back(static_cast<uint8_t>(miss.size()));
        for (uint16_t q : miss) p16(o, q);
        if (!pace_old()) o.push_back(1);   // (see host_message; an earlier version does not read it)
        P_rs_send(nullptr, o.data(), o.size());
    };
    if (!all_hashes && t - std::max(g.last_req, g.last_hash) > (!g.total ? 700 : pace_old() ? 350 : answer)) {   // nothing new for a moment: ask for all (first time) or for the packets still missing
        for (uint16_t q = 0; q < g.total && miss.size() < 40; q++) if (!g.got.count(q)) { miss.push_back(q); if (!pace_old()) g.holes[q] = t + answer; }
        ask();
        g.last_req = t;
    } else if (!all_hashes) {   // packets that later ones overtook are lost: asked for at once
        for (auto& [q, due] : g.holes) if (t >= due && miss.size() < 40) { miss.push_back(q); due = t + answer; }
        if (!miss.empty()) ask();
    }
    // The host sends the hashes of the pages it has written itself. A page only this copy has written (in its own wrong timeline) was never compared,
    // so what it holds stayed wrong: a broken wall, a random word. Asked for by number. PSPRECOMP_ROLLBACK_RS_OWNPAGES_OLD=1: old.
    static const bool own_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_OWNPAGES_OLD") != nullptr;
    if (all_hashes && !g.own_set) {
        g.own_set = true;
        if (!own_old) for (uint32_t pg : g.snap.pages) if (!g.theirs.count(pg)) for (uint32_t l = 0; l < 64; l++) if (fight_written(pg * 64 + l) && !rs_line_out(pg * 64 + l)) { g.own.insert(pg); break; }
        g.own_n = static_cast<uint32_t>(g.own.size());
        rs_model_records();
    }
    if (!g.own.empty() && t - g.last_own > 350) {
        if (g.own_tries++ >= 9) { std::fprintf(stderr, "[ROLLBACK] resync from frame %u: %zu pages only this copy has written: no answer, left as they are\n", g.f, g.own.size()); g.own.clear(); }
        for (auto it = g.own.begin(); it != g.own.end();) { auto o = rs_msg(10, g.id); o.push_back(0); for (; it != g.own.end() && o[5] < 99; ++it) { p32(o, *it); o[5]++; } P_rs_send(nullptr, o.data(), o.size()); }
        g.last_own = t;
    }
    if (all_hashes && g.own.empty() && !g.left && g.ask_q.empty() && !rs_model_records()) {
        if (g.learn) {
            for (uint32_t line : g.learned) set_noise(line);
            uint32_t c = 0; for (uint64_t w : noise) c += __builtin_popcountll(w);
            std::fprintf(stderr, "[ROLLBACK] by-design differences learned from the state after frame %u: done in %.0f ms, %u lines differ between the copies so far\n", g.f, now_ms() - g.t0, c);
            if (learn_words()) learn_words_report();
            rs_dump("guestlearn", g.f, g.snap.pages, [](uint32_t pg, const void* c) { return static_cast<const Snap*>(c)->line(pg * 64); }, &g.snap);
            for (auto& [k, bytes] : g.need) {
                if (bytes.empty()) continue;
                size_t at = 0;
                for (uint32_t l = 0; l < 64; l++) if (k.second >> l & 1) {
                    const uint32_t line = k.first * 64 + l; const uint8_t* mine = g.snap.line(line);
                    uint16_t wm = 0;
                    if (!struct_line(line) || orb_line(line)) { at += LINE; continue; }
                    for (int w = 0; w < 16; w++) { uint32_t t, m; std::memcpy(&t, &bytes[at + 4 * w], 4); std::memcpy(&m, mine + 4 * w, 4); if (t != m) wm |= static_cast<uint16_t>(1u << w); }
                    {   // A difference in a fighter word the check compares is no by-design one: the copies were apart in this frame (the checks before and after it agreed).
                        // Learned, no resync repaired the word again. PSPRECOMP_ROLLBACK_LEARN_CHECKED_OLD=1: learned.
                        static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_LEARN_CHECKED_OLD") != nullptr;
                        uint16_t chk = 0; const uint32_t la = 0x08000000u + line * LINE;
                        for (const SimRange& r : sim_ranges()) if (r.hi - r.lo == 0x12D0u) for (uint32_t w = 0; w < 16; w++) if (const uint32_t wa = la + 4u * w; (wm >> w & 1) && wa >= r.lo && wa < r.hi) {
                            uint32_t t, m; std::memcpy(&t, &bytes[at + 4 * w], 4); std::memcpy(&m, mine + 4 * w, 4);
                            if (!is_ptr_word(t) && !is_ptr_word(m) && ((t ^ m) & dissidia_netsync_viewer_mask(wa - r.lo))) chk |= static_cast<uint16_t>(1u << w);
                        }
                        if (chk) std::fprintf(stderr, "[ROLLBACK] %sby-design learning at frame %u: line %08X words %04X differ and are compared by the check: %s\n", old ? "RSINV " : "", g.f, la, chk, old ? "learned" : "not learned");
                        if (!old) wm &= static_cast<uint16_t>(~chk);
                    }
                    if (wm) noise_w[line] |= wm;
                    at += LINE;
                }
            }
            { uint32_t wc = 0; for (auto& [ln, wm] : noise_w) wc += __builtin_popcount(wm);
              uint32_t pc = 0; for (uint64_t w : pres) pc += __builtin_popcountll(w);
              std::fprintf(stderr, "[ROLLBACK]   by word: %u words in %zu lines (a repair copies the other words of those lines); %u presentation lines (the scene's draw-only tasks: never patched)\n", wc, noise_w.size(), pc); }
            if (ENV_HOT("PSPRECOMP_ROLLBACK_NOISE_PAGES")) {   // (diagnostic) the learned lines by 4 KB page
                std::fprintf(stderr, "[ROLLBACK]   by page:");
                for (size_t k = 0; k < noise.size(); k++) if (noise[k]) std::fprintf(stderr, " %08X(%d)", 0x08000000u + static_cast<uint32_t>(k) * 4096u, __builtin_popcountll(noise[k]));
                std::fprintf(stderr, "\n");
            }
            guest_end(true, "done");
        } else if (g.need.size() == g.peek.size() && !rs_layout_split()) guest_end(true, "the hot pages agree (nothing to patch)");
        else g.ready = true;
        return;
    }
    if (g.ask_q.empty() && g.left && t - std::max(g.last_need, g.last_data) > (pace_old() ? 450 : answer) && g.last_need) {   // quiet: ask again for what is still missing
        for (auto& [k, v] : g.need) if (v.empty()) g.ask_q.push_back(k);
        g.last_need = t;
    }
    for (int packets = 0; packets < 8 && !g.ask_q.empty(); packets++) {
        const size_t n = std::min(NEEDS_PER_PACKET, g.ask_q.size());
        auto o = rs_msg(2, g.id); o.push_back(static_cast<uint8_t>(n));
        for (size_t k = 0; k < n; k++) { p32(o, g.ask_q[k].first); p64(o, g.ask_q[k].second); }
        P_rs_send(nullptr, o.data(), o.size());
        g.asked += static_cast<uint32_t>(n);
        g.ask_q.erase(g.ask_q.begin(), g.ask_q.begin() + n);
        g.last_need = t;
    }
}
// ---- page digest (PAGEHASH): which pages differ between the two copies, for a confirmed frame ----
// The full-state hashes of the two copies never agree (camera, HUD, audio and effect state is view state, written by
// non-sim tasks); the digest of every 4 KB page's hash at a confirmed frame (taken at every 300th frame + 60, sent in
// ~330-byte packets, compared by both copies) says which memory it is, i.e. the candidates for a static exclusion list
// shared by both copies.
struct Digest { std::vector<std::pair<uint32_t, uint16_t>> e; uint32_t got_mask_n = 0; std::set<uint16_t> got; uint16_t total = 0; std::map<uint32_t, uint16_t> m; };
std::map<uint32_t, std::vector<uint32_t>> pd_mine;      // frame -> page hashes as of the end of that frame's pass (a rollback to it or before drops it)
std::map<uint32_t, Digest> pd_theirs;
uint32_t pd_sent = 0;                                   // newest snapshot frame whose digest was sent
std::vector<std::vector<uint8_t>> pd_out; size_t pd_out_at = 0;
uint32_t pd_cmp_n = 0, pd_cmp_diff_pages = 0;
uint16_t ph16(uint32_t h) { return static_cast<uint16_t>(h ^ (h >> 16)); }
void pd_snapshot(uint32_t frame) {
    static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_PAGEHASH") && ENV_HOT("PSPRECOMP_ROLLBACK_PAGEHASH")[0] == '0';
    if (off || P_tt() || frame == 0xFFFFFFFFu || frame < 60 || frame % 300 != 60 || !full_mode() ) return;   // (only with an exact hash: the sliced scan leaves the shadow behind)
    pd_mine[frame] = phash;
    while (pd_mine.size() > 3) pd_mine.erase(pd_mine.begin());
}
void pd_forget_from(uint32_t from) { for (auto it = pd_mine.begin(); it != pd_mine.end();) { if (it->first >= from) it = pd_mine.erase(it); else ++it; } if (pd_sent >= from) pd_sent = from ? from - 1 : 0; }
void pd_pump(uint32_t floor) {
    if (pd_out_at < pd_out.size()) {
        for (int k = 0; k < 12 && pd_out_at < pd_out.size(); k++) { auto& o = pd_out[pd_out_at++]; P_rs_send(nullptr, o.data(), o.size()); }
        if (pd_out_at >= pd_out.size()) { pd_out.clear(); pd_out_at = 0; }
    } else {
        for (auto& [f, v] : pd_mine) if (f > pd_sent && floor > f + 2) {   // (confirmed: every pad up to it is real)
            std::vector<std::pair<uint32_t, uint16_t>> e;
            for (uint32_t p = 0; p < v.size(); p++) if (v[p]) e.push_back({p, ph16(v[p])});
            const size_t per = 55, total = (e.size() + per - 1) / per;
            for (size_t i = 0; i < total; i++) {
                std::vector<uint8_t> o{8}; p32(o, f); p16(o, static_cast<uint32_t>(i)); p16(o, static_cast<uint32_t>(total));
                const size_t n = std::min(per, e.size() - i * per); o.push_back(static_cast<uint8_t>(n));
                for (size_t k = 0; k < n; k++) { p32(o, e[i * per + k].first); p16(o, e[i * per + k].second); }
                pd_out.push_back(std::move(o));
            }
            pd_sent = f; pd_out_at = 0; break;
        }
    }
    for (auto it = pd_theirs.begin(); it != pd_theirs.end();) {   // compare as soon as both digests are complete
        Digest& d = it->second; auto mine = pd_mine.find(it->first);
        if (d.total && d.got.size() == d.total && mine != pd_mine.end()) {
            const std::vector<uint32_t>& v = mine->second;
            std::vector<uint32_t> diff; uint32_t withf = 0, n = 0;
            std::set<uint32_t> pages; for (auto& [p, h] : d.m) pages.insert(p); for (uint32_t p = 0; p < v.size(); p++) if (v[p]) pages.insert(p);
            for (uint32_t p : pages) {
                n++;
                const uint16_t a = p < v.size() ? ph16(v[p]) : 0; auto t = d.m.find(p); const uint16_t b = t == d.m.end() ? 0 : t->second;
                if (a != b) { diff.push_back(p); if ((foreign[p] | fdyn[p]) != 0) withf++; }
            }
            pd_cmp_n++; pd_cmp_diff_pages += static_cast<uint32_t>(diff.size());
            std::map<uint32_t, uint32_t> blk; for (uint32_t p : diff) blk[p >> 4]++;
            std::fprintf(stderr, "[PAGEHASH] frame %u: %zu of %u pages differ between the copies (%u of them hold foreign lines); by 64 KB block:", it->first, diff.size(), n, withf);
            int k = 0; for (auto& [b, c] : blk) if (k++ < 48) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (b << 16), c);
            std::fprintf(stderr, "\n");
            if (log_on() || diff.size() < 400) { std::fprintf(stderr, "[PAGEHASH] frame %u differing pages:", it->first); k = 0; for (uint32_t p : diff) if (k++ < 160) std::fprintf(stderr, " %08X", 0x08000000u + (static_cast<uint32_t>(p) << 12)); std::fprintf(stderr, "\n"); }
            it = pd_theirs.erase(it); pd_mine.erase(mine);
        } else ++it;
    }
}
void pd_message(const std::vector<uint8_t>& m) {
    if (m.size() < 10) return;
    const uint32_t f = g32(&m[1]); Digest& d = pd_theirs[f];
    const uint16_t seq = g16(&m[5]), total = g16(&m[7]); const uint32_t n = m[9];
    d.total = total; d.got.insert(seq);
    for (uint32_t k = 0; k < n && 10 + 6 * (k + 1) <= m.size(); k++) d.m[g32(&m[10 + 6 * k])] = g16(&m[14 + 6 * k]);
    while (pd_theirs.size() > 3) pd_theirs.erase(pd_theirs.begin());
}
uint32_t g_floor_hint = 0;   // the other copy's confirmed floor (set from the hook: dissidia_comm_rb_floor)
// Called on every root pass while the battle is tracked (not re-simulating): serve, ask, collect. Never blocks.
void rs_service() {
    std::vector<uint8_t> m;
    uint8_t from[6];
    int guard = 600;
    const bool host = P_rs_host();
    while (guard-- > 0 && P_rs_poll(&m, from)) {
        if (m.size() < 5) continue;
        if (m[0] == 8) { pd_message(m); continue; }
        if (m[0] == 0 || m[0] == 2 || m[0] == 4 || m[0] == 6 || m[0] == 10) { if (host) host_message(m, from); }
        else if (g_guest.on && !host) guest_message(m);
    }
    if (!P_tt()) pd_pump(dissidia_comm_rb_floor());
    if (host) host_pump();
    else {
        uint32_t id;
        if (!g_guest.on && P_rs_take(&id)) guest_start(id);
        guest_pump();
    }
}
void rs_reset() { g_host = HostSess{}; g_guest = GuestSess{}; g_rs_layout_split = false; }
// the copies had their extra fighters at different addresses (one of them had no assists), and a resync patched the
// host's memory over other objects: fighters at (0,0,0) with HP -131, the tag clock stopped, the fighter list cut. The
// fight could never be torn down again: the battle HUD stayed over the menus, then a white screen (Deck) or a crash in
// the allocator (RP6).
uint32_t rs_layout_split() {
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_LAYOUT_OLD") != nullptr;
    if (old || !P_tt()) return 0;
    auto row = rs_row_ptr;
    uint32_t f[16]; const int n = dissidia_tagteam_fighters(f, 14);
    for (int i = 0; i < n; i++) {
        const uint32_t at = f[i] + 0x2F8u, line = (at - 0x08000000u) / LINE, in = (at - 0x08000000u) % LINE;
        if (!is_ptr_word(f[i]) || (line >> 6) >= g_guest.snap.slot.size()) continue;
        uint32_t mine; std::memcpy(&mine, g_guest.snap.line(line) + in, 4);
        if (!row(mine)) continue;   // (made after that frame)
        if (!rs_peek_old() && !g_guest.theirs.count(line >> 6) && std::find(g_guest.row_line.begin(), g_guest.row_line.end(), line) != g_guest.row_line.end()) return f[i];
        for (auto& [k, bytes] : g_guest.need) {
            if (k.first != line / 64 || !(k.second >> (line & 63) & 1)) continue;
            const size_t o = static_cast<size_t>(__builtin_popcountll(k.second & ((1ull << (line & 63)) - 1))) * LINE + in;
            uint32_t theirs; if (o + 4 > bytes.size()) break;
            std::memcpy(&theirs, &bytes[o], 4);
            if (!row(theirs)) return f[i];
            break;
        }
    }
    return 0;
}

// The patched copy goes back to the frame, takes the host's lines and plays forward again with the pads it has.
void rs_apply(uint8_t* rdram, recomp_context* ctx) {
    GuestSess& g = g_guest;
    const size_t j = rec_after(g.f);
    if (j == recs.size()) { guest_end(false, "GAVE UP (the frame is out of the undo window by now)"); return; }
    for (size_t i = j + 1; i < recs.size(); i++) if (recs[i].frame != recs[i - 1].frame + 1) { guest_end(false, "dropped (the undo records skip a frame: a re-simulation would play frames twice)"); P_rs_finish(0xFFFFFFFFu, true); return; }
    if (const char* why = rs_over_load(g.f)) { guest_end(false, why); P_rs_finish(0xFFFFFFFFu, true); return; }
    if (const uint32_t a = rs_layout_split()) {
        g_rs_layout_split = true;
        std::fprintf(stderr, "[ROLLBACK] resync refused: this copy's fighter %08X is no fighter in the host's memory (the fighters are at other addresses there): nothing is patched, no more resyncs this battle\n", a);
        guest_end(false, "REFUSED (another memory layout on the host)"); return;
    }
    const double t0 = now_ms();
    const uint32_t rs_timer = r32(0x089D69E0u);
    const bool rs_timer_ok = rs_timer >= 0x08800000u && rs_timer < 0x0A000000u && !(ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_DT") && ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_DT")[0] == '0');
    const uint32_t rs_live_dt0 = rs_timer_ok ? r32(rs_timer + 0x18u) : 0u; uint32_t rs_live_dt = rs_live_dt0;   // before the undo, as in rollback(): read after it, it was often a drawn-only frame's 0 and the next frame's timers stood still (PSPRECOMP_ROLLBACK_RS_LIVEDT_OLD=1)
    static LiveKeep keep; keep.capture();   // (as a rollback: the presentation and sound lines stay the live frame's)
    ge_quiesce();
    catch_up_scan();
    dissidia_fxlist_check("before the undo");
    for (size_t i = recs.size(); i-- > j;) apply_undo(recs[i].u);
    dissidia_fxlist_check("after the undo");
    if (!hhw::old() && recs[j].hh_ok) hhw::write(recs[j].hh);   // (the heap header words with the undo: hhw)
    chainchk::check("after the undo", recs[j].frame);
    static const bool bisect = ENV_HOT("PSPRECOMP_ROLLBACK_RS_BISECT") != nullptr;   // (test aid, below)
    std::vector<uint8_t> pre; if (bisect && !g.learn) { pre.resize(elig.size() << PAGE_SHIFT); for (size_t k = 0; k < elig.size(); k++) std::memcpy(&pre[k << PAGE_SHIFT], shadow + (static_cast<size_t>(elig[k]) << PAGE_SHIFT), size_t(1) << PAGE_SHIFT); }
    sim_ranges(); std::vector<std::pair<uint32_t, uint32_t>> trails; for (const SimRange& q : g_trail_cnt) { trails.push_back({q.lo, r32(q.lo)}); trails.push_back({q.lo + 4u, r32(q.lo + 4u)}); }   // (this copy's trail counts, compared after the patch)
    std::set<uint32_t> sph_ptr; if (!g.learn) for (uint32_t a = g_sph.lo; a < g_sph.hi; a += 4u) if (const uint32_t v = r32(a); !shared_ptr(v)) sph_ptr.insert(v);   // (heap pointers this copy's spheres hold: sphere_word)
    uint32_t sph_taken = 0, sph_left = 0;
    uint32_t applied = 0, ptr_lines = 0, mixed_lines = 0, bones_kept = 0, bb_kept = 0, bb_patched = 0, side_kept = 0;
    const uint32_t em_pool = r32(EMIT_POOL_PTR), em_n = em_pool >= 0x08800000u && em_pool < 0x0A000000u ? r32(em_pool + 0x2680u) : ~0u;   // (this copy's own count of free projectile emitters, before the patch: see the pool below)
    // Every fighter's camera controller (camera manager *0x08B3D6B8 +0x6D0[8]) holds one per-viewer byte, +0x125 "this
    // is the on-screen camera" (docs/battle-engine/camera-hud.md 1.1). A resync keeps these bytes as this copy had them
    // (the netplay hash leaves them out too), or this player's camera would stop following its fighter.
    static const bool camshown_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_CAMSHOWN_OLD") != nullptr;
    uint32_t cs_addr[8] = {}; uint8_t cs_val[8] = {}; int cs_n = 0;
    { const uint32_t mgr = r32(0x08B3D6B8u); if (is_ptr_word(mgr)) for (uint32_t k = 0; k < 8; k++) { const uint32_t c = r32(mgr + 0x6D0u + 4u * k); if (is_ptr_word(c)) { cs_addr[cs_n] = c + 0x125u; cs_val[cs_n] = g_ram[psp_off((c + 0x125u))]; cs_n++; } } }
    // A line whose pointer words differ holds another object on this copy: it is left whole, not mixed. The checked
    // structures (struct_line: fighters, gauges, battle state) are still patched word by word.
    static const bool ptrline_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_PTRLINE_OLD") != nullptr;
    uint32_t sptr_words = 0, zero_lines = 0;
    // The effect pool and sound heap are handle heaps (64-byte headers {+0 id, +4 size, +8 used, +12 prev, +16 next});
    // each copy allocates in its own order, so one address holds different objects. Blocks from before the fight (id
    // below g_hh_id0) are never patched; later ones only if the header matches on both copies and no fetched line is
    // one left whole. Headers are never patched.
    static const bool fxb_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_FXBLOCK_OLD") != nullptr;
    static const bool zl_old0 = ENV_HOT("PSPRECOMP_ROLLBACK_RS_ZEROLINE_OLD") != nullptr;
    struct HBlk { uint32_t hdr, end; int8_t keep, why, heap; };   // keep -1 = not decided; why 1 header differs, 2 header not compared, 3 a line left whole, 4 allocated before the fight
    std::vector<HBlk> hb;
    for (int hi = 0; hi < 2; hi++) {
        const uint32_t heap = hi ? 0x09B4CF80u : 0x09B4D420u;
        uint32_t n = 0;
        for (uint32_t b = r32(heap + 12u); b && n < 200000u; ++n, b = r32(b + 16u)) {
            if ((b & 0x3Fu) || !is_ptr_word(b)) break;
            const uint32_t e = b + 64u + r32(b + 4u);
            if (b < 0x0B800000u && e > 0x0B810000u) continue;   // (a bridge's gap block: spans other memory up to region 2)
            hb.push_back({b, e, -1, 0, static_cast<int8_t>(hi)});
        }
    }
    // The effect system heap (the effect objects) was such a setup block until it got its own host block (292a652e), out of the walk above; the effect handles
    // (*(0x09B4D434): netplay.cpp fxpool, 0x280 each, then the free stack and its count) name those objects. Mixed, an effect never ended, and a projectile that lives while its
    // effect plays never did either.
    if (uint32_t n = 0, b = ::dissidia_model_fxsys_block(&n); b) hb.push_back({b, b + n, 1, 4, 0});
    // The effect engine heap (every playing effect's instance and particles) has a host block of its own as well: with the host's words in it a particle drew a step its
    // animation does not have, and that draw's list ran over all memory (28 Dec: bad calls and a freeze seconds after a resync). Check mp_rb_resync_fxheap.
    if (uint32_t n = 0, b = ::dissidia_model_fxengine_block(&n); b) hb.push_back({b, b + n, 1, 4, 0});
    if (uint32_t n = 0, b = ::dissidia_fxpool_handles(&n); b >= 0x08800000u) hb.push_back({b & ~63u, b + n, 1, 4, 0});
    // The play records (*(0x089D6D58): 0x50 each, then the free stack and its count) are the other half of the same effects. The stack's words are pointers and were left, but the count
    // is a plain word: with the host's count over this copy's stack a record was handed out twice or never again, an effect ended at another time, and with it the projectile that lives
    // while it plays (30 Dec: `emitters`, then the hits, then the battle clock). PSPRECOMP_ROLLBACK_RS_FXREC_OLD=1: patched. Check mp_rb_resync_fxheap.
    static const bool fxrec_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_FXREC_OLD") != nullptr;
    uint32_t fr_at = 0, fr_n = 0;   // the count's address and value
    if (uint32_t n = 0, b = ::dissidia_fxpool_records(&n); b >= 0x08800000u) { fr_at = b + n - 4u; fr_n = r32(fr_at); if (!fxrec_old) hb.push_back({b & ~63u, b + n, 1, 4, 0}); }
    std::unordered_map<uint32_t, const uint8_t*> tl;   // line -> the host's bytes
    for (auto& [k, bytes] : g.need) { size_t at = 0; for (uint32_t l = 0; l < 64; l++) if (k.second >> l & 1) { if (at + LINE <= bytes.size() && !g.peek.count(k.first * 64 + l)) tl[k.first * 64 + l] = &bytes[at]; at += LINE; } }
    // A model block whose record is not the same on the host is another block there: a fighter's model got the host's words of a texture, its motion count became 257 and the next draw
    // walked motions that do not exist for ever (29 Dec, 1 resync in ~40 with the fighters' models at other addresses). Left whole, also when the host's record could not be had.
    // PSPRECOMP_ROLLBACK_RS_MODELBLK_OLD=1: patched as before. Check mp_rb_resync_models.
    static const bool mb_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_MODELBLK_OLD") != nullptr;
    uint32_t mb_lines = 0, mb_mixed = 0; std::set<uint32_t> mb_hit;
    std::vector<std::pair<uint32_t, uint32_t>> mb;   // [first line, last line] of those blocks
    model_blocks([&](uint32_t rec, uint32_t lo) { if (model_block_same(rec) != 1) mb.push_back({psp_off(lo) / LINE, psp_off(rec) / LINE}); });
    std::sort(mb.begin(), mb.end());
    auto in_mb = [&](uint32_t line) { auto it = std::upper_bound(mb.begin(), mb.end(), std::pair<uint32_t, uint32_t>(line, ~0u)); if (it == mb.begin() || line > (--it)->second) return false; mb_hit.insert(it->first); return true; };
    std::sort(hb.begin(), hb.end(), [](const HBlk& x, const HBlk& y) { return x.hdr < y.hdr; });
    auto blk_of = [&](uint32_t a) -> HBlk* {
        auto it = std::upper_bound(hb.begin(), hb.end(), a, [](uint32_t v, const HBlk& b) { return v < b.hdr; });
        if (it == hb.begin()) return nullptr;
        --it; return a < it->end ? &*it : nullptr;
    };
    auto line_whole = [&](const uint8_t* t8, uint32_t line) {   // (the ptr-line / zero-line rules below)
        const uint16_t nw = noise_words(line); const size_t off = static_cast<size_t>(line) * LINE;
        bool pd = false, tz = true, mz = true;
        for (int w = 0; w < 64; w += 4) { uint32_t t, m; std::memcpy(&t, t8 + w, 4); std::memcpy(&m, g_ram + off + w, 4); tz &= t == 0; mz &= m == 0; if (t == m || (nw >> (w / 4) & 1)) continue; if (is_ptr_word(t) || is_ptr_word(m)) pd = true; }
        return (pd && !ptrline_old) || (tz != mz && !zl_old0);
    };
    auto blk_keep = [&](HBlk& b) -> bool {
        if (b.keep >= 0) return b.keep != 0;
        const uint32_t hl = (b.hdr - 0x08000000u) / LINE;
        int why = 0;
        const uint32_t myid = r32(b.hdr), id0 = g_hh_id0[static_cast<int>(b.heap)];
        if (id0 && myid < id0) why = 4;   // (an arena / package of the setup: the game sub-allocates its effect objects inside, in each copy's order)
        else if (auto t = tl.find(hl); t != tl.end()) { if (std::memcmp(t->second, g_ram + static_cast<size_t>(hl) * LINE, 12) != 0) why = 1; }
        else {
            auto th = g.theirs.find(hl / 64);
            const uint16_t h = th == g.theirs.end() ? 0 : th->second[hl & 63];
            if (!h || (hl >> 6) >= g.snap.slot.size() || hash15(g.snap.line(hl), hl, false) != (h & 0xFFFEu)) why = 2;
        }
        for (uint32_t line = hl + 1; !why && 0x08000000u + static_cast<uint64_t>(line) * LINE < b.end; line++) { auto it = tl.find(line); if (it != tl.end() && line_whole(it->second, line)) why = 3; }
        b.keep = why ? 1 : 0; b.why = static_cast<int8_t>(why); return why != 0;
    };
    uint32_t fx_lines = 0, fx_hdr_lines = 0, fx_mixed = 0; std::unordered_set<uint32_t> fx_blocks; uint32_t fx_why[5] = {0, 0, 0, 0, 0};
    for (auto& [k, bytes] : g.need) {
        size_t at = 0;
        for (uint32_t l = 0; l < 64; l++) if (k.second >> l & 1) {
            const size_t off = (static_cast<size_t>(k.first) * 64 + l) * LINE;
            if (g.peek.count(static_cast<uint32_t>(off / LINE))) { at += LINE; continue; }   // (rs_layout_split's look only)
            bool any = false;
            const uint16_t nw = noise_words(static_cast<uint32_t>(off / LINE));
            const bool sl_line = struct_line(static_cast<uint32_t>(off / LINE));
            if (!mb.empty() && in_mb(static_cast<uint32_t>(off / LINE))) {   // (also the checked words there, a model's motion: set from its fighter below)
                if (!mb_old) { mb_lines++; at += LINE; continue; }
                if (sl_line || !line_whole(&bytes[at], static_cast<uint32_t>(off / LINE))) mb_mixed++;
            }
            if (!sl_line) {
                if (HBlk* b = hb.empty() ? nullptr : blk_of(0x08000000u + static_cast<uint32_t>(off))) {
                    const bool hdr_line = 0x08000000u + static_cast<uint32_t>(off) == b->hdr;
                    const bool keep = blk_keep(*b) || hdr_line;
                    if (keep && !fxb_old) { (hdr_line ? fx_hdr_lines : fx_lines)++; if (fx_blocks.insert(b->hdr).second) fx_why[b->why]++; at += LINE; continue; }
                    if (fxb_old && (b->why == 1 || b->why == 4) && !line_whole(&bytes[at], static_cast<uint32_t>(off / LINE))) fx_mixed++;
                }
                bool ptr_diff = false, other = false;
                for (int w = 0; w < 64; w += 4) { uint32_t t, m; std::memcpy(&t, &bytes[at + w], 4); std::memcpy(&m, g_ram + off + w, 4); if (t == m || (nw >> (w / 4) & 1)) continue; if (is_ptr_word(t) || is_ptr_word(m)) ptr_diff = true; else other = true; }
                if (ptr_diff && !ptrline_old) { ptr_lines++; at += LINE; continue; }
                {   // A line that is all zeros on one copy and not on the other is an object only one copy holds (the
                    // effect / scene arena: B's live object with its semaphore uid, GE list id and stall address, free
                    // memory on A). Such a line is left whole, like a line whose pointer words differ. The checked
                    // structures never point into such an object (their heap pointers are not patched).
                    static const bool zl_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_ZEROLINE_OLD") != nullptr;
                    bool tz = true, mz = true;
                    for (int w = 0; w < 64; w += 4) { uint32_t t, m; std::memcpy(&t, &bytes[at + w], 4); std::memcpy(&m, g_ram + off + w, 4); tz &= t == 0; mz &= m == 0; }
                    if (tz != mz && !zl_old) { zero_lines++; at += LINE; continue; }
                }
                if (ptr_diff && other) mixed_lines++;
            }
            // A checked line can hold words beside its structure: the next heap block's header with its size, the neighbour's data. They follow the rule above on their own:
            // all kept when a pointer among them differs or the line would not be patched but for the structure. PSPRECOMP_ROLLBACK_RS_SIDE_OLD=1: patched one by one.
            uint16_t side = 0;
            if (static const bool side_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_SIDE_OLD") != nullptr; sl_line && !side_old) {
                const uint32_t la = 0x08000000u + static_cast<uint32_t>(off), ln = static_cast<uint32_t>(off / LINE);
                side = 0xFFFFu;
                for (const SimRange& q : sim_ranges()) if (la + 64u > q.lo && la < q.hi) for (uint32_t w = 0; w < 16; w++) if (la + 4u * w + 4u > q.lo && la + 4u * w < q.hi) side &= static_cast<uint16_t>(~(1u << w));
                bool keep = is_foreign(ln) || asset(ln) || pres_line(ln);
                for (int w = 0; side && !keep && w < 64; w += 4) if (side >> (w / 4) & 1) { uint32_t t, m; std::memcpy(&t, &bytes[at + w], 4); std::memcpy(&m, g_ram + off + w, 4); keep = t != m && (is_ptr_word(t) || is_ptr_word(m)); }
                if (!keep) side = 0;
            }
            for (int w = 0; w < 64; w += 4) {   // word by word: the pointer words (the host's or ours) and the learned by-design words stay as they are
                uint32_t theirs_w, mine_w; std::memcpy(&theirs_w, &bytes[at + w], 4); std::memcpy(&mine_w, g_ram + off + w, 4);
                const bool ptrw = (is_ptr_word(theirs_w) || is_ptr_word(mine_w)) && !random_word(0x08000000u + static_cast<uint32_t>(off + w));
                const bool sph = ptrw && sl_line && theirs_w != mine_w && !(nw >> (w / 4) & 1) && sphere_word(0x08000000u + static_cast<uint32_t>(off + w)) && (shared_ptr(theirs_w) || sph_ptr.count(theirs_w)) && !(shared_ptr(mine_w) && shared_ptr(theirs_w));
                if (sph) { if (rs_orbword_old()) sph_left++; else sph_taken++; }
                const bool sptr = (sph && !rs_orbword_old()) || (ptrw && sl_line && theirs_w != mine_w && !(nw >> (w / 4) & 1) && sptr_ok(0x08000000u + static_cast<uint32_t>(off + w), mine_w, theirs_w));
                const bool bbw = sl_line && theirs_w != mine_w && orb_bb_word(0x08000000u + static_cast<uint32_t>(off + w));   // (the sphere billboard buffer: per copy)
                if (!bbw && (side >> (w / 4) & 1)) { if (theirs_w != mine_w) side_kept++; continue; }   // (the billboard words have their own rule and count below)
                if (theirs_w != mine_w && sl_line && !rs_flags_old() && flag_word(0x08000000u + static_cast<uint32_t>(off + w))) continue;   // (by bits, below)
                if (theirs_w != mine_w && !trail_old() && trail_word(0x08000000u + static_cast<uint32_t>(off + w))) continue;
                if (theirs_w != mine_w && bone_word(0x08000000u + static_cast<uint32_t>(off + w))) { bones_kept++; continue; }
                if (bbw && orb_bb_old()) bb_patched++;
                if (bbw && !orb_bb_old()) { bb_kept++; continue; }
                if ((ptrw && !sptr) || theirs_w == mine_w || (nw >> (w / 4) & 1)) {
                    static const bool pl = ENV_HOT("PSPRECOMP_ROLLBACK_RS_PATCHLOG") != nullptr; static uint32_t sk_id = 0xFFFFFFFFu, sk_n = 0;   // (diagnostic: differing words left as they are)
                    if (pl && theirs_w != mine_w) { if (sk_id != g.id) { sk_id = g.id; sk_n = 0; } if (sk_n++ < 200) std::fprintf(stderr, "[RSPATCH] frame %u: %08X %08X == %08X kept (%s)\n", g.f, 0x08000000u + static_cast<uint32_t>(off + w), mine_w, theirs_w, (nw >> (w / 4) & 1) ? "by-design word" : "pointer"); }
                    continue;
                }
                std::memcpy(g_ram + off + w, &theirs_w, 4); std::memcpy(shadow + off + w, &theirs_w, 4); any = true; if (sptr) sptr_words++;
                {   // PSPRECOMP_ROLLBACK_RS_PATCHLOG=1: every word a resync patches (address, ours -> the host's), up to 300 per resync
                    static const bool pl = ENV_HOT("PSPRECOMP_ROLLBACK_RS_PATCHLOG") != nullptr; static uint32_t pl_id = 0xFFFFFFFFu, pl_n = 0;
                    static const uint32_t pl_cap = pl ? std::max(300, std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_RS_PATCHLOG"))) : 0;
                    if (pl) { if (pl_id != g.id) { pl_id = g.id; pl_n = 0; } if (pl_n++ < pl_cap) std::fprintf(stderr, "[RSPATCH] frame %u: %08X %08X -> %08X\n", g.f, 0x08000000u + static_cast<uint32_t>(off + w), mine_w, theirs_w); }
                }
            }
            h_set(static_cast<uint32_t>(off / LINE), shadow + off);
            if (any) applied++;
            at += LINE;
        }
    }
    auto theirs = [&](uint32_t a) { const uint32_t ln = (a - 0x08000000u) / LINE; auto it = tl.find(ln); if (it == tl.end()) return r32(a); uint32_t v; std::memcpy(&v, it->second + (a & 63u), 4); return v; };
    auto put = [&](uint32_t a, uint32_t v) { if (r32(a) == v) return 0; const size_t o = psp_off(a); std::memcpy(g_ram + o, &v, 4); std::memcpy(shadow + o, &v, 4); h_set(static_cast<uint32_t>(o / LINE), shadow + (o / LINE) * LINE); return 1; };
    if (const uint32_t cb = g.learn ? 0u : ::dissidia_tt_chase_words()) for (uint32_t o = 0; o < 12u; o += 4u) put(cb + 0x90u + o, r32(cb + 0x80u + o));   // (dissidia_tt_chase_latch: the chase rates the next step is made from)
    if (sph_taken) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u words of the EX Force spheres taken over that looked like pointers on one copy\n", g.f, sph_taken);
    if (sph_left) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u words of the EX Force spheres left wrong (they look like pointers on one copy)\n", g.f, sph_left);
    {   // the fighters' states and places in their character files (MOVE_PTR)
        static const bool mp_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_MOVEPTR_OLD") != nullptr;
        uint32_t taken = 0, left = 0, moved = 0, at = 0;
        if (!g.learn && !sptr_old()) for (const SimRange& q : sim_ranges()) if (q.hi - q.lo == 0x12D0u) {
            bool same = true; for (uint32_t o : MOVE_BASE) same = same && theirs(q.lo + o) == r32(q.lo + o);
            for (uint32_t o : MOVE_PTR) {
                if (theirs(q.lo + o) == r32(q.lo + o)) continue;
                if (!same) moved++;
                else if (mp_old) { left++; at = q.lo + o; }
                else taken += put(q.lo + o, theirs(q.lo + o));
            }
        }
        if (taken || moved) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u state / move pointers of the fighters taken over, %u left (character file at another address here)\n", g.f, taken, moved);
        uint32_t fl = 0, fl_left = 0;
        if (!g.learn) for (const SimRange& q : sim_ranges()) if (q.hi - q.lo == 0x12D0u) for (uint32_t o : FLAG_WORD) {
            const uint32_t m = r32(q.lo + o), d = (m ^ theirs(q.lo + o)) & (o == 0x5B0u ? ~0x80000004u : dissidia_netsync_viewer_mask(o));   // (viewer_mask is 0 for +0x5B0 with the opt-out)
            if (!d) continue;
            if (rs_flags_old()) { fl_left++; at = q.lo + o; } else fl += put(q.lo + o, m ^ d);
        }
        if (!g.learn && !P_tt()) { uint32_t pw = 0; for (uint32_t w = LOGICAL_PADS; w < LOGICAL_PADS + 0xA0u; w += 4u) pw += r32(w) != theirs(w); if (pw) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u words of the logical pads still differ\n", g.f, pw); }
        if (!g.learn && r32(ORB_RNG) != theirs(ORB_RNG)) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: the EX Force spheres' random word still differs (%08X, %08X there)\n", g.f, r32(ORB_RNG), theirs(ORB_RNG));
        if (fl) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u flag words of the fighters taken over (all but the per-viewer bits)\n", g.f, fl);
        if (fl_left) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u flag words of the fighters still differ (last %08X)\n", g.f, fl_left, at);
        // The models' motions: the player's (repaired above) is the host's. A model at another address than the host's got nothing useful from its lines, so
        // the motion is set from the player: whole weight, at the player's time (+0x1A8, 60 a second), no blend.
        uint32_t mo = 0, mo_left = 0;
        if (!g.learn) for (const SimRange& q : sim_ranges()) if (q.hi - q.lo == 0x12D0u) {
            const uint32_t gm = fighter_gmo(q.lo), want = r32(q.lo + 0x164u);
            if (!gm || (r32(q.lo + 0x174u) & 1u)) continue;
            const uint32_t w = r32(gm + 0x28u), n = w & 0xFFFFu, rows = r32(gm + 0x1Cu);
            if (want >= n || n > 1024u || (w >> 16) == want) continue;
            if (rs_motion_old()) { mo_left++; at = q.lo; continue; }
            {   const uint32_t r = rows + want * 0x30u; float f[5]; const uint32_t fw[5] = {r32(r + 0x10u), r32(r + 0x14u), r32(r + 0x18u), r32(r + 0x1Cu), r32(q.lo + 0x1A8u)}; std::memcpy(f, fw, sizeof f);
                std::fprintf(stderr, "[ROLLBACK]     fighter %08X model %08X: motion %u -> %u of %u (blend %08X), row %08X: tracks %08X keys %08X count / loop %08X, %.1f..%.1f rate %.1f at %.1f, the player's time %.1f\n",
                             q.lo, gm, w >> 16, want, n, r32(gm + 0x2Cu), r, r32(r + 4u), r32(r + 8u), r32(r + 0xCu), f[0], f[1], f[2], f[3], f[4]); }
            mo += put(gm + 0x28u, n | want << 16); put(gm + 0x2Cu, 0u);
            for (uint32_t i = 0; i < n; i++) if (i != want) put(rows + i * 0x30u + 0x20u, 0u);
            const uint32_t tw = r32(q.lo + 0x1A8u), rw = r32(rows + want * 0x30u + 0x18u); float t, rate; std::memcpy(&t, &tw, 4); std::memcpy(&rate, &rw, 4); t = t * rate / 60.0f; uint32_t tb; std::memcpy(&tb, &t, 4);
            put(rows + want * 0x30u + 0x1Cu, tb); put(rows + want * 0x30u + 0x20u, 0x3F800000u);
        }
        if (mo) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u fighter models set to their motion from the player (model at another address on the host)\n", g.f, mo);
        if (mo_left) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u fighter models still play another motion than their fighter (last %08X)\n", g.f, mo_left, at);
        if (left) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u state / move pointers of the fighters still differ (last %08X)\n", g.f, left, at);
    }
    {   // The projectile emitters' pool (MAGIC_2, *(0x089D4918): 32 x 0x130, free stack +0x2600, count +0x2680; active list
        // 0x09AFB890 / tail +4, next +0x120). NETSYNC checks its order, but its words are pointers, so the rules above leave
        // its lines whole and a split there was never repaired: the next projectile took another slot on this copy and the
        // hits parted. When the same emitters are in use on both copies, only the order differs and the host's is taken
        // over. Otherwise it waits: a live emitter's bullets are this copy's own objects.
        constexpr uint32_t N = 32u, SZ = 0x130u, LIST = EMIT_LIST;
        const uint32_t P = em_pool, n = em_n;
        if (!rs_emit_old() && !g.learn && n <= N && theirs(EMIT_POOL_PTR) == P) {
            const uint32_t tn = theirs(P + 0x2680u);
            auto slot = [&](uint32_t e) { return e >= P && e < P + N * SZ && (e - P) % SZ == 0; };
            std::vector<uint32_t> tf, mf, ta, ma; bool ok = tn == n;
            for (uint32_t i = 0; i < std::min(tn, N); i++) tf.push_back(theirs(P + 0x2600u + 4u * i));
            for (uint32_t i = 0; i < n; i++) mf.push_back(r32(P + 0x2600u + 4u * i));
            for (uint32_t e = theirs(LIST); slot(e) && ta.size() < N; e = theirs(e + 0x120u)) ta.push_back(e);
            for (uint32_t e = r32(LIST); slot(e) && ma.size() < N; e = r32(e + 0x120u)) ma.push_back(e);
            for (uint32_t e : tf) ok = ok && slot(e);
            auto same = [](std::vector<uint32_t> x, std::vector<uint32_t> y) { std::sort(x.begin(), x.end()); std::sort(y.begin(), y.end()); return x == y; };
            const bool differs = tn != n || tf != mf || ta != ma;
            ok = ok && same(tf, mf) && same(ta, ma);
            if (ok && differs) {
                for (uint32_t i = 0; i < n; i++) put(P + 0x2600u + 4u * i, tf[i]);
                for (size_t i = 0; i < ta.size(); i++) put(ta[i] + 0x120u, i + 1 < ta.size() ? ta[i + 1] : 0u);
                put(LIST, ta.empty() ? 0u : ta.front()); put(LIST + 4u, ta.empty() ? 0u : ta.back());
            }
            put(P + 0x2680u, n);   // (the count is a plain word the loop above patches alone: it must match this copy's own stack)
            const uint32_t seed = r32(LIST + 8u), tseed = theirs(LIST + 8u);   // (the projectiles' random numbers share the list head's line: left whole with it when the head differs)
            put(LIST + 8u, tseed);
            if (differs || seed != tseed) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: projectile emitters: %u free here, %u there, %zu / %zu in use, order %s; random seed %s\n", g.f, n, tn, ma.size(), ta.size(), !differs ? "equal" : ok ? "taken over from the host" : "left (other emitters in use here)", seed == tseed ? "equal" : "taken over");
        }
    }
    {   uint32_t cs_fixed = 0;   // (the per-viewer on-screen camera bytes, see cs_addr)
        // test aid PSPRECOMP_ROLLBACK_TEST_CAMPATCH=1: this copy's on-screen byte arrives as the host has it (0). Whether the
        // host's line gets here at all depends on what the heap was used for before.
        static const bool test_patch = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_CAMPATCH") != nullptr;
        if (test_patch) for (int q = 0; q < cs_n; q++) if (cs_val[q]) { const size_t o = psp_off(cs_addr[q]); g_ram[o] = shadow[o] = 0; }
        std::string bef, aft, fin;
        for (int q = 0; q < cs_n; q++) { char t[8]; std::snprintf(t, sizeof t, "%s%u", q ? " " : "", static_cast<unsigned>(cs_val[q])); bef += t; std::snprintf(t, sizeof t, "%s%u", q ? " " : "", static_cast<unsigned>(g_ram[psp_off(cs_addr[q])])); aft += t; }
        if (!camshown_old) for (int q = 0; q < cs_n; q++) { const size_t o = psp_off(cs_addr[q]); if (g_ram[o] != cs_val[q]) { g_ram[o] = cs_val[q]; shadow[o] = cs_val[q]; h_set(static_cast<uint32_t>(o / LINE), shadow + (o / LINE) * LINE); cs_fixed++; } }
        for (int q = 0; q < cs_n; q++) { char t[8]; std::snprintf(t, sizeof t, "%s%u", q ? " " : "", static_cast<unsigned>(g_ram[psp_off(cs_addr[q])])); fin += t; }
        if (cs_n) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: on-screen camera bytes (+0x125) before [%s] patched [%s] final [%s]%s\n", g.f, bef.c_str(), aft.c_str(), fin.c_str(), camshown_old ? " (RS_CAMSHOWN_OLD: left patched)" : (cs_fixed ? ": kept as this copy had them" : "")); }
    spark_check(g.f);
    if (fr_at && r32(fr_at) != fr_n) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: the count of free effect play records was taken over (%u -> %u), its list was not\n", g.f, fr_n, r32(fr_at));
    for (const auto& [ta, tv] : trails) if (r32(ta) != tv) { std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: a motion trail count at %08X taken over (%u -> %u), the trails were not\n", g.f, ta, tv, r32(ta)); break; }
    st.rs_applied += applied;
    if (mixed_lines) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u lines patched beside differing pointer words (mixed records)\n", g.f, mixed_lines);
    if (fx_lines || fx_hdr_lines) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u differing lines of %zu handle-heap blocks left whole (%u header lines; blocks: %u allocated before the fight, %u another allocation there (header differs), %u header not compared, %u with a line left whole, %u header line only)\n", g.f, fx_lines + fx_hdr_lines, fx_blocks.size(), fx_hdr_lines, fx_why[4], fx_why[1], fx_why[2], fx_why[3], fx_why[0]);
    { int shown = 0; for (const HBlk& b : hb) if (fx_blocks.count(b.hdr) && shown++ < 6) std::fprintf(stderr, "[ROLLBACK]     handle-heap block %08X..%08X id %u flags %08X (%s)\n", b.hdr, b.end, r32(b.hdr), r32(b.hdr + 8u), b.why == 4 ? "allocated before the fight" : b.why == 1 ? "header differs" : b.why == 2 ? "header not compared" : b.why == 3 ? "a line left whole" : "header line"); }
    if (mb_lines) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u differing lines of %u model blocks left whole (another block there on the host)\n", g.f, mb_lines, static_cast<uint32_t>(mb_hit.size()));
    if (mb_mixed) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u lines of %u model blocks patched with the host's words of another block\n", g.f, mb_mixed, static_cast<uint32_t>(mb_hit.size()));
    if (fx_mixed) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u lines of handle-heap blocks patched that hold another copy's objects (allocated before the fight, or the header differs)\n", g.f, fx_mixed);
    if (bb_patched) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: %u EX sphere billboard buffer words patched (index / vertex counts: per copy)\n", g.f, bb_patched);
    if (bones_kept) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u words of the upper body bone lists kept (this copy's models have other bones)\n", g.f, bones_kept);
    if (side_kept) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u differing words beside a checked structure kept (another object's)\n", g.f, side_kept);
    if (bb_kept) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u EX sphere billboard buffer words kept (per copy)\n", g.f, bb_kept);
    {   // the patched state of frame f against the host's check of that frame: equal = the resync repaired every
        // checked value and a later split comes from memory the resync does not touch (the re-simulation reads it);
        // different = a checked value the patch missed (named)
        if (!g.learn) { std::vector<uint32_t> pg = hot; std::sort(pg.begin(), pg.end()); rs_dump("guest", g.f, pg, [](uint32_t p, const void*) -> const uint8_t* { return g_ram + (static_cast<size_t>(p) << PAGE_SHIFT); }, nullptr); }
        uint32_t th = 0; std::vector<uint32_t> tv;
        if (!g.learn && !P_tt() && dissidia_comm_rs_theirs(g.f, &th, &tv)) {
            std::vector<uint32_t> mv; const uint32_t mh = state_hash(&mv);
            std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: the patched state hashes %08X, the host's check %08X (%s)\n", g.f, mh, th, mh == th ? "repaired" : "still differs");
            int shown = 0; for (size_t i = 0; mh != th && i < mv.size() && i < tv.size(); i++) if (mv[i] != tv[i] && shown++ < 12) std::fprintf(stderr, "[ROLLBACK]     %s: %08X here, %08X there\n", dissidia_state_name(static_cast<int>(i)), mv[i], tv[i]);
        }
    }
    if (const char* w = ENV_HOT("PSPRECOMP_ROLLBACK_RS_WATCH")) {   // diagnostic: watch the second fighter's word at this offset (hex) from here on
        const uint32_t f1 = r32(r32(0x089D6A10u) + 60u);
        if (!g.learn && f1 >= 0x08800000u && f1 < 0x0A000000u) { ::psp_mem_watch_set(f1 + static_cast<uint32_t>(std::strtoul(w, nullptr, 16))); std::fprintf(stderr, "[ROLLBACK]   watching %08X + %s\n", f1, w); }
    }
    if (zero_lines) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u differing lines left whole (all zeros on one copy: an object only one copy holds)\n", g.f, zero_lines);
    if (sptr_words) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u pointer words of the checked structures patched\n", g.f, sptr_words);
    if (ptr_lines) std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: %u differing lines left whole (their pointer words differ: another object on this copy)\n", g.f, ptr_lines);
    static const bool livedt_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_LIVEDT_OLD") != nullptr;
    if (livedt_old && rs_timer_ok) rs_live_dt = r32(rs_timer + 0x18u);
    g_resim_on = true; g_ge_resim = true; ::g_rb_tex_event = false;
    P_resim_begin();
    bool parted = false; std::vector<std::vector<uint32_t>> was; for (size_t k = j; k < recs.size(); k++) was.push_back(recs[k].vals);   // (as played before the repair)
    uint32_t part_f = 0; size_t rp_end = recs.size();   // the first replayed frame that is not as played (PARTLOG / BISECT); how far to replay
    uint32_t pads_f = ~0u;   // from here on a frame was played with a guess of the other player's word that the replay knows better
    if (partlog() || bisect) P_pads_changed(true);
    auto replay = [&] {
    P_host_load(recs[j].host); part_f = 0;
    for (size_t i = j; i < rp_end; i++) {
        P_host_save(&recs[i].host);
        P_resim_pre(ctx, recs[i].frame);
        if (rs_timer_ok) w32(rs_timer + 0x18u, 0x40000000u);   // (the re-simulation's step, as in rollback())
        keep.before_pass();
        recs[i].hh = hhw::read(); recs[i].hh_ok = true;   // (this pass's start, re-simulated)
        if (i == j && recs[i].step_first) dissidia_step_resim(rdram);
        if (i > j) recs[i].step_first = false;
        g_resim_scm = recs[i].scm; g_resim_scv = recs[i].scv;   // (as in rollback(): the last rollback's filter stayed otherwise)
        run_resim_pass(rdram, ctx);
        chainchk::check("after the re-simulated pass (resync) of", recs[i].frame);
        if (!g_jm) nsw::apply(recs[i].nsw);   // (journal: the full re-simulation runs the flips itself, as in rollback())
        P_resim_post(recs[i].frame);
        recs[i].hash = state_hash(&recs[i].vals); rs_path(recs[i].frame); recs[i].orb = dissidia_orb_hash(); if (!P_tt()) dissidia_orb_pass_end(recs[i].frame, 'r');
        {   // PSPRECOMP_ROLLBACK_RS_PARTLOG=1 (test aid, for a forced repair of copies that agree): the first replayed frames whose values are not the ones played before the repair
            const bool pl = partlog(); static uint32_t pl_id = 0xFFFFFFFFu, pl_n = 0;
            if (pl && pl_id != g.f) { pl_id = g.f; pl_n = 0; }
            const std::vector<uint32_t>& w = was[i - j];
            if ((pl || bisect) && P_pads_changed(false)) pads_f = std::min(pads_f, recs[i].frame);
            const bool part = recs[i].vals != w && recs[i].frame < pads_f;
            if (!part_f && part) part_f = recs[i].frame;
            if (pl && part && pl_n++ < 4) {
                std::fprintf(stderr, "[ROLLBACK] PARTLOG resync from frame %u: replayed frame %u is not as played:", g.f, recs[i].frame);
                int shown = 0; for (size_t k = 0; k < w.size() && k < recs[i].vals.size(); k++) if (recs[i].vals[k] != w[k] && shown++ < 14) std::fprintf(stderr, " %s %08X/%08X", dissidia_state_name(static_cast<int>(k)), recs[i].vals[k], w[k]);
                std::fprintf(stderr, " (%d fields)", shown);
                if (auto it = g_part_act.find(recs[i].frame); it != g_part_act.end()) { const std::vector<uint32_t> now = part_act(); int n = 0;
                    for (size_t k = 0; k < now.size() && k < it->second.size(); k++) if (((now[k] ^ it->second[k]) & dissidia_netsync_viewer_mask(static_cast<uint32_t>(k % 0x4B4u) * 4u)) && n++ < 12) std::fprintf(stderr, " | f%zu+%03zX %08X/%08X", k / 0x4B4u, (k % 0x4B4u) * 4u, now[k], it->second[k]); }
                std::fprintf(stderr, "\n");
            }
        }
        {   // the first replayed frame whose host check disagrees: the repair held up to there
            uint32_t th = 0; std::vector<uint32_t> tv;
            if (!parted && !P_tt() && i > j && dissidia_comm_rs_theirs(recs[i].frame, &th, &tv) && th != recs[i].hash) {
                parted = true; std::fprintf(stderr, "[ROLLBACK]   resync from frame %u: the replay parts from the host by frame %u (%08X here, %08X there)\n", g.f, recs[i].frame, recs[i].hash, th);
                int shown = 0; for (size_t k = 0; k < recs[i].vals.size() && k < tv.size(); k++) if (recs[i].vals[k] != tv[k] && shown++ < 12) std::fprintf(stderr, "[ROLLBACK]     %s: %08X here, %08X there\n", dissidia_state_name(static_cast<int>(k)), recs[i].vals[k], tv[k]);
            }
        }
        dissidia_netplay_ring_capture(recs[i].frame + 1);
        Undo u; scan_fast(&u);
        recs[i].u = std::move(u); stamp_full(recs[i], 's');
        { const uint32_t sg = P_sig(); if (i > 0 && sg != recs[i - 1].sig) set_barrier(recs[i].frame + 1); recs[i].sig = sg; }
    }
    };
    replay();
    // PSPRECOMP_ROLLBACK_RS_BISECT=1 (test aid, for a forced repair of copies that agree): a replay that is not as played is run again without the patched words, then without halves of
    // them, until the few that make the difference are left.
    if (bisect && !g.learn && part_f) {
        P_pads_changed(true);
        struct W { uint32_t off, mine, theirs; }; std::vector<W> pw;
        auto back = [&] { for (size_t i = rp_end; i-- > j;) apply_undo(recs[i].u); if (!hhw::old() && recs[j].hh_ok) hhw::write(recs[j].hh); };
        back(); rp_end = std::min(recs.size(), static_cast<size_t>(part_f - recs[j].frame) + j + 4);   // (the records skip no frame: see above)
        for (size_t k = 0; k < pre.size(); k += 4) { const size_t o = (static_cast<size_t>(elig[k >> PAGE_SHIFT]) << PAGE_SHIFT) + (k & ((size_t(1) << PAGE_SHIFT) - 1)); if (std::memcmp(&pre[k], shadow + o, 4) != 0) { W w; w.off = static_cast<uint32_t>(o); std::memcpy(&w.mine, &pre[k], 4); std::memcpy(&w.theirs, shadow + o, 4); pw.push_back(w); } }
        auto set = [&](const W& w, uint32_t v) { std::memcpy(g_ram + w.off, &v, 4); std::memcpy(shadow + w.off, &v, 4); h_set(w.off / LINE, shadow + (w.off / LINE) * LINE); };
        auto run = [&](size_t lo, size_t hi) {   // only pw[lo, hi) patched; the state at the start is back afterwards
            for (size_t k = 0; k < pw.size(); k++) set(pw[k], k >= lo && k < hi ? pw[k].theirs : pw[k].mine);
            replay(); const uint32_t f = part_f; back(); return f; };
        std::fprintf(stderr, "[ROLLBACK] BISECT resync from frame %u: parted at %u, %zu words patched\n", g.f, part_f, pw.size());
        const uint32_t none = run(0, 0), all = run(0, pw.size());
        std::fprintf(stderr, "[ROLLBACK] BISECT without any patch: parts at %u; with all again: %u (0 = as played)\n", none, all);
        if (!none && all) {
            size_t lo = 0, hi = pw.size();
            while (hi - lo > 1) { const size_t m = (lo + hi) / 2; const uint32_t a = run(lo, m), b = a ? 0u : run(m, hi); std::fprintf(stderr, "[ROLLBACK] BISECT [%zu, %zu): first half %u, second %u\n", lo, hi, a, b); if (a) hi = m; else if (b) lo = m; else break; }
            for (size_t k = lo; k < hi && k < lo + 40; k++) std::fprintf(stderr, "[ROLLBACK] BISECT word %08X %08X -> %08X\n", 0x08000000u + pw[k].off, pw[k].mine, pw[k].theirs);
        }
        for (const W& w : pw) set(w, w.theirs);
        rp_end = recs.size(); replay();
    }
    if (static int np = 0; parted && np++ < 3) {   // both fighters' path in the replay, beside the one played before the repair
        std::vector<int> col; for (int k = 0; k < static_cast<int>(recs[j].vals.size()); k++) { const std::string nm = dissidia_state_name(k); if (nm.size() > 9 && (nm.compare(9, 4, "pos.") == 0 || nm.compare(9, 6, "script") == 0 || nm.compare(9, 11, "motion_time") == 0)) col.push_back(k); }
        for (size_t i = j; i < recs.size(); i++) { std::string l; char t[48];
            for (int side = 0; side < 2; side++) { const std::vector<uint32_t>& v = side ? was[i - j] : recs[i].vals; l += side ? " | before" : " replay"; for (int k : col) if (k < static_cast<int>(v.size())) { float f; std::memcpy(&f, &v[k], 4); if (std::string(dissidia_state_name(k)).find("script") != std::string::npos) std::snprintf(t, sizeof t, " %X", v[k]); else std::snprintf(t, sizeof t, " %.2f", static_cast<double>(f)); l += t; } }
            std::fprintf(stderr, "[ROLLBACK]     path frame %u:%s\n", recs[i].frame, l.c_str()); }
    }
    P_resim_end();
    if (rs_timer_ok) w32(rs_timer + 0x18u, rs_live_dt);
    if (rs_live_dt != rs_live_dt0) std::fprintf(stderr, "[ROLLBACK] RSINV resync from frame %u: the frame timer's step put back as %08X, it was %08X\n", g.f, rs_live_dt, rs_live_dt0);
    { const hhw::W hr = hhw::read(); keep.restore(); if (!hhw::old()) hhw::write(hr); dissidia_fxlist_check("after the sound lines were put back"); }   // (the re-simulated heap header words stay: hhw)
    g_resim_on = false; g_ge_resim = false;
    dissidia_cam_note_rollback();
    g_ge_stale_seq = stale_list_seq();
    ge_draw_note_rollback();
    st.resyncs++;
    char why[96]; std::snprintf(why, sizeof why, "done (%u lines patched, %zu frames re-simulated, %.1f ms)", applied, recs.size() - j, now_ms() - t0);
    guest_end(true, why);
}

// ---- game-thread HLE calls per frame (PSPRECOMP_ROLLBACK_HLELOG=1 [=2: hard calls only]) ----
// Every HLE call the game thread makes while a pass runs: the host-side (kernel / IO / audio) state the simulation touches that no undo record holds. One [HLEF] line per pass that made calls
// (kind: logic = gameplay pass, drawn = drawn-only pass, load = loading pass, RESIM = a re-simulated frame), totals per kind and function in the battle's stats.
int hlelog_level() { static const int v = [] { const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_HLELOG"); return e && e[0] ? std::atoi(e) : 0; }(); return v; }
std::map<std::string, std::map<std::string, uint64_t>> g_hle_tot;   // kind -> function -> calls
std::map<std::string, uint64_t> g_hle_passes;                       // kind -> passes
bool hle_hard_name(const char* n) { for (const char* p : {"sceUmdGet", "sceUmdCheck", "sceIoGetstat", "sceIoSetAsyncCallback", "sceIoPollAsync"}) if (!std::strncmp(n, p, std::strlen(p))) return false; for (const char* p : {"sceIo", "sceUmd", "sceKernelLoadModule", "sceKernelStartModule", "sceKernelCreate", "sceKernelStartThread", "sceKernelAllocPartitionMemory", "sceKernelFreePartitionMemory", "sceKernelDeleteThread", "sceKernelTerminate"}) if (!std::strncmp(n, p, std::strlen(p))) return true; return false; }
void hle_log_pass(const char* kind, uint32_t f0, uint32_t f1) {
    if (!hlelog_level()) return;
    static std::vector<std::pair<const char*, uint32_t>> v;
    psp_hle_gamelog_take(&v);
    g_hle_passes[kind]++;
    if (v.empty() || f0 == 0xFFFFFFFFu) return;   // (only while a battle runs on the link)
    std::string line; uint32_t hard = 0;
    for (auto& [n, c] : v) { g_hle_tot[kind][n] += c; const bool h = hle_hard_name(n); hard += h ? c : 0; if (hlelog_level() == 1 || h) { line += ' '; line += n; line += 'x'; line += std::to_string(c); if (h) line += '*'; } }
    static int printed = 0;
    if (hlelog_level() >= 1 && (hlelog_level() == 1 || hard) && (printed++ < 40000 || hard)) std::fprintf(stderr, "[HLEF] %s frame %u->%u:%s\n", kind, f0, f1, line.c_str());
}
void hle_log_totals() {
    if (g_hle_tot.empty()) return;
    for (auto& [kind, m] : g_hle_tot) {
        std::vector<std::pair<uint64_t, std::string>> v; for (auto& [n, c] : m) v.push_back({c, n});
        std::sort(v.rbegin(), v.rend());
        std::fprintf(stderr, "[HLEF] totals, %s passes (%llu): ", kind.c_str(), (unsigned long long)g_hle_passes[kind]);
        for (size_t i = 0; i < v.size() && i < 24; i++) std::fprintf(stderr, " %s=%llu%s", v[i].second.c_str(), (unsigned long long)v[i].first, hle_hard_name(v[i].second.c_str()) ? "*" : "");
        std::fprintf(stderr, "\n");
    }
}
// A hard HLE call (file IO, kernel object creation, partition memory: host state no undo record holds) by the game
// thread in a gameplay pass: if the frame used a guessed pad or follows unconfirmed frames, wait until every pad up to
// it is real, so it is never rolled back across the call. A re-simulated frame only counts the call.
// PSPRECOMP_ROLLBACK_HARDWAIT=0 off, 2 = log only.
uint32_t g_cur_frame = 0xFFFFFFFFu;   // the frame of the gameplay pass in progress (game thread)
void hard_hook(const char* name, uint8_t*, recomp_context* ctx) {
    static const int mode = ENV_HOT("PSPRECOMP_ROLLBACK_HARDWAIT") ? std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_HARDWAIT")) : 1;
    if (!tracking || learning || P_tt()) return;
    if (g_resim_on) {
        g_hard.resim_calls++; static int n = 0; if (n++ < 30) std::fprintf(stderr, "[ROLLBACK] HARD CALL %s inside a re-simulated frame (host state the re-simulation cannot undo)\n", name);
        return;
    }
    if (!g_in_root || g_cur_frame == 0xFFFFFFFFu) return;
    // The BGM streamer's refills (sceIoReadAsync about every 33 frames, from the game thread in a gameplay pass) write
    // only the audio ring. The destination is made foreign before the read, on both copies, so a refill is no loading
    // barrier that would refuse the rollback correcting a guess. PSPRECOMP_ROLLBACK_ASYNC_STREAM=0: off.
    static const bool async_stream = !(ENV_HOT("PSPRECOMP_ROLLBACK_ASYNC_STREAM") && ENV_HOT("PSPRECOMP_ROLLBACK_ASYNC_STREAM")[0] == '0');
    if (async_stream && !std::strcmp(name, "sceIoReadAsync")) {
        const uint32_t a = psp_off(static_cast<uint32_t>(ctx->r[5])), n = static_cast<uint32_t>(ctx->r[6]);
        if (n && a + n <= OFF_SPAN) for (uint32_t l = a / LINE; l <= (a + n - 1) / LINE; l++) set_dyn(l, 0);
        g_hard.benign++; g_hard.by_name["sceIoReadAsync (stream)"]++;
        return;
    }
    if (!std::strncmp(name, "sceIoRead", 9) || !std::strncmp(name, "sceIoLseek", 10) || !std::strncmp(name, "sceIoWaitAsync", 14) || !std::strncmp(name, "sceIoPollAsync", 14)) {
        // a stream refill into a known foreign buffer (the BGM) changes nothing a rollback could see: no wait. (Reads: a1 = buffer, a2 = size; the others carry no memory effect.)
        bool benign = true;
        if (!std::strncmp(name, "sceIoRead", 9)) { const uint32_t a = psp_off(static_cast<uint32_t>(ctx->r[5])), n = static_cast<uint32_t>(ctx->r[6]); if (n && a + n <= OFF_SPAN) for (uint32_t l = a / LINE; l <= (a + n - 1) / LINE; l++) if (!is_foreign(l)) { benign = false; break; } }
        if (benign) { g_hard.benign++; g_hard.by_name[std::string(name) + " (benign)"]++; return; }
    }
    g_hard.calls++; g_hard.by_name[name]++;
    note_unsteady(g_cur_frame, 2);
    if (mode == 0 || mode == 2) return;
    const double t0 = now_ms();
    const int r = dissidia_comm_rb_confirm(g_cur_frame, 1500);
    const double ms = now_ms() - t0;
    if (r == 0) return;
    g_hard.waits++; g_hard.wait_ms += ms; g_hard.max_ms = std::max(g_hard.max_ms, ms);
    if (r == 2) g_hard.poisoned++; else if (r < 0) g_hard.timeouts++;
    static int n = 0; if (n++ < 60) std::fprintf(stderr, "[ROLLBACK] hard call %s at frame %u waited %.1f ms for the confirmed pads%s\n", name, g_cur_frame, ms, r == 2 ? ": a GUESSED PAD WAS WRONG (frame poisoned, the check / resync repairs it)" : r < 0 ? ": TIMED OUT" : "");
}

bool g_load_ui = false; uint32_t g_load_ui_frame = 0; uint64_t g_load_ui_calls = 0;   // a loading pass is running: the frame and the UI updates at its start (dissidia_rb_load_ui)
void root_hook(uint8_t* rdram, recomp_context* ctx) {
    struct StateLog {   // diagnostic PSPRECOMP_ROLLBACK_STATELOG=1: after every root-list pass while tracking, the fighters' state word +0x524, motion time +0x1A8, flags +0x380
        bool on = false; int m = 0; bool logic = false, rs = false; uint32_t f0 = 0;
        StateLog(recomp_context* c) {
            static const bool lg = ENV_HOT("PSPRECOMP_ROLLBACK_STATELOG") != nullptr;
            if (!lg || static_cast<uint32_t>(c->r[4]) != ROOT_LIST || !tracking) return;
            on = true; m = static_cast<int>(c->r[5]); logic = dissidia_fight_logic_frame(); rs = g_resim_on; f0 = P_frame();
        }
        ~StateLog() {
            if (!on) return;
            const uint32_t bs = r32(0x089D6A10u); if (bs < 0x08800000u || bs >= 0x0A000000u) return;
            char b[200]; int n = std::snprintf(b, sizeof b, "[STLOG] %s m%d %s f%u->%u", rs ? "RESIM" : "live", m, logic ? "L" : "D", f0, P_frame());
            for (uint32_t k = 0; k < 2; k++) { const uint32_t a = r32(bs + 56u + 4u * k); if (a < 0x08800000u || a >= 0x0A000000u) continue;
                n += std::snprintf(b + n, sizeof b - n, " | %08X %08X %08X", r32(a + 0x524u), r32(a + 0x1A8u), r32(a + 0x380u)); }
            std::fprintf(stderr, "%s\n", b);
        }
    } state_log(ctx);
    struct UiLog {   // diagnostic PSPRECOMP_ROLLBACK_UILOG=1: the live passes whose UI updates or step calls are not one per delivered frame
        bool on = false; int m = 0; uint32_t f0 = 0; uint64_t u0 = 0, s0 = 0;
        UiLog(recomp_context* c) {
            static const bool lg = ENV_HOT("PSPRECOMP_ROLLBACK_UILOG") != nullptr;
            if (!lg || g_resim_on || static_cast<uint32_t>(c->r[4]) != ROOT_LIST || !tracking) return;
            on = true; m = static_cast<int>(c->r[5]); f0 = P_frame(); u0 = dissidia_ui_live_calls(); s0 = dissidia_step_live_calls();
        }
        ~UiLog() {
            if (!on) return;
            const long long u = static_cast<long long>(dissidia_ui_live_calls() - u0), sc = static_cast<long long>(dissidia_step_live_calls() - s0), f = static_cast<int32_t>(P_frame() - f0);
            static long long du = 0; du += u - f;
            const bool drawn = f == 0 && (dissidia_l30_pass_bits() & 2);   // a drawn-only pass at 30 Hz logic: its step call has step 0
            if (u != f || (sc != f && !drawn)) std::fprintf(stderr, "[UILOG] mask %d l30 %d frame %u +%lld: UI updates %lld, step calls %lld (UI ahead by %lld in all)\n", m, dissidia_l30_pass_bits(), f0, f, u, sc, du);
        }
    } ui_log(ctx);
    g_heartbeat++; g_phase = 1;
    // Diagnostic PSPRECOMP_ROLLBACK_LISTCHK=1: the task list this runner call walks (head +4, next +52) is checked for
    // a cycle first; a cycle is logged with every node (+0 function, +40 flags, +52 next) once per list.
    { static const bool lc = ENV_HOT("PSPRECOMP_ROLLBACK_LISTCHK") != nullptr;
      if (lc) { const uint32_t L = static_cast<uint32_t>(ctx->r[4]); static std::set<uint32_t> told;
        if (L >= 0x08800000u && L < 0x0A000000u && !told.count(L)) {
            std::vector<uint32_t> seen; uint32_t t = r32(L + 4u); bool cyc = false;
            while (t >= 0x08800000u && t < 0x0A000000u && seen.size() < 4096) { for (uint32_t x : seen) if (x == t) { cyc = true; break; } if (cyc) break; seen.push_back(t); t = r32(t + 52u); }
            if (cyc && told.size() < 8) { told.insert(L);
                std::fprintf(stderr, "[LISTCHK] task list %08X (mask %d) has a cycle at frame %u (%s): back to %08X after %zu nodes:", L, static_cast<int>(ctx->r[5]), P_frame(), g_resim_on ? "RESIM" : "played", t, seen.size());
                for (uint32_t x : seen) std::fprintf(stderr, " %08X[f %08X fl %08X n %08X]", x, r32(x), r32(x + 40u), r32(x + 52u));
                std::fprintf(stderr, "\n"); } } } }
    struct HleLog {
        const char* kind = nullptr; uint32_t f0 = 0;
        HleLog(recomp_context* c, bool resim) {
            if (!hlelog_level() || resim || static_cast<uint32_t>(c->r[4]) != ROOT_LIST) return;
            static std::vector<std::pair<const char*, uint32_t>> v; psp_hle_gamelog_take(&v);   // (calls made between passes are dropped)
            kind = c->r[5] == 2 ? "load" : c->r[5] == 1 ? (dissidia_fight_logic_frame() ? "logic" : "drawn") : "other"; f0 = P_frame();
        }
        ~HleLog() { if (kind) hle_log_pass(kind, f0, P_frame()); }
    } hle_log(ctx, g_resim_on);
    struct PassLog {   // test (PSPRECOMP_ROLLBACK_PASSLOG=1): every pass of the root list around the start of the fight, to compare the two copies' sequences
        uint32_t f0 = 0xFFFFFFFFu; int m = 0; bool on = false; double t0 = 0;
        PassLog(recomp_context* c, bool resim) {
            static const bool lg = ENV_HOT("PSPRECOMP_ROLLBACK_PASSLOG") != nullptr;
            if (!lg || resim || static_cast<uint32_t>(c->r[4]) != ROOT_LIST) return;
            f0 = P_frame(); m = static_cast<int>(c->r[5]); t0 = now_ms();
            // =2: every pass from a hold (no gameplay frame) until 20 frames after it, with the 30 Hz logic bits, the
            // global step and the slow-motion object (step, time left), so the copies' passes can be lined up frame by
            // frame
            static const bool hold = ENV_HOT("PSPRECOMP_ROLLBACK_PASSLOG")[0] == '2';
            if (hold) { static uint32_t until = 0; if (!dissidia_fight_logic_frame() && f0 != 0xFFFFFFFFu) until = f0 + 20u; on = f0 != 0xFFFFFFFFu && f0 <= until && until != 0; hold_mode = true; }
            else on = f0 >= 40 && f0 <= 130;
        }
        bool hold_mode = false;
        ~PassLog() {
            if (!on) return;
            if (!hold_mode) { std::fprintf(stderr, "[PASS] mask %d frame %u -> %u (%.1f ms, tracking %d learning %d logic %d)\n", m, f0, P_frame(), now_ms() - t0, (int)tracking, (int)learning, (int)dissidia_fight_logic_frame()); return; }
            static int lines = 0; if (++lines > 30000) return;
            const uint32_t so = r32(0x089D5EA8u); const bool sok = so >= 0x08800000u && so < 0x0A000000u;
            { const uint32_t bs = r32(0x089D6A10u); const bool bok = bs >= 0x08800000u && bs < 0x0A000000u; const uint32_t tm = r32(0x089D69E0u); const bool tok = tm >= 0x08800000u && tm < 0x0A000000u;
              std::fprintf(stderr, "[PASS] mask %d frame %u -> %u l30 %d step %08X slowmo %08X/%08X/%08X clock %08X dt %08X\n", m, f0, P_frame(), dissidia_l30_pass_bits(), r32(0x089D5EACu), sok ? r32(so) : 0u, sok ? r32(so + 4u) : 0u, sok ? r32(so + 8u) : 0u,
                           bok ? r32(bs + 96u) : 0u, tok ? r32(tm + 0x18u) : 0u); }
        }
    } pass_log(ctx, g_resim_on);
    g_psp_io_game_tid.store(std::hash<std::thread::id>()(std::this_thread::get_id()), std::memory_order_relaxed);
    wd_start();
    if (static_cast<uint32_t>(ctx->r[4]) != ROOT_LIST || ctx->r[5] != 1 || ctx->r[6] != 1 || g_resim_on) {
        if (!g_resim_on && static_cast<uint32_t>(ctx->r[4]) == ROOT_LIST) dissidia_step_pending_run(rdram, false);   // (a deferred step call, framerate.cpp: the next pass is not a gameplay pass)
        static const bool lg = ENV_HOT("PSPRECOMP_ROLLBACK_OTHERPASS_LOG") != nullptr;
        if (lg && tracking && !g_resim_on && !g_in_root) { static int n = 0; if (n++ < 200) std::fprintf(stderr, "[ROLLBACK] other runner call: list %08X mask %llX value %llX at frame %u (in root %d)\n", (uint32_t)ctx->r[4], (unsigned long long)ctx->r[5], (unsigned long long)ctx->r[6], P_frame(), (int)g_in_root); }
        // The loading passes (the root list with mask 2): the net update runs there in lock step (comm_battle.cpp), and a late pad that differs from a guess is re-simulated here too
        // (this pass may be the only one for a while: the game's loading loop calls nothing else).
        if (tracking && !g_resim_on && !P_tt() && static_cast<uint32_t>(ctx->r[4]) == ROOT_LIST && ctx->r[5] == 2) { st.load_passes++; g_stale_shadow = true; }   // (a mask-2 pass is mostly the game's wait loop after a handler answer of 'not delivered', not a load: only the file IO / hard calls in it make the fight unsteady)
        if (tracking && !learning && !g_resim_on && static_cast<uint32_t>(ctx->r[4]) == ROOT_LIST && ctx->r[5] == 2 && ctx->r[6] == 2 && P_mode() && rb_fight_on() && !g_guest.ready) {
            uint32_t from;
            // test aid PSPRECOMP_ROLLBACK_TEST_M2_DRAWN=1: with 30 Hz logic a loading-loop rollback is taken only on a
            // drawn-only displayed frame (pass bit 4 clear)
            static const bool m2_drawn = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_M2_DRAWN") != nullptr;
            const int pbits = dissidia_l30_pass_bits();
            if (m2_drawn && (pbits & 2) && (pbits & 4)) {}
            else if (P_take(&from)) {
                if (m2_drawn) { static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[ROLLBACK] test: M2_DRAWN: loading-loop rollback from frame %u taken with pass bits %d\n", from, pbits); }
                mark_io_foreign();
                Undo extra; scan_fast(&extra);   // (what changed since the last recorded pass belongs to its record, as at the start of a gameplay pass)
                if (!recs.empty()) append_undo(recs.back().u, extra, C_LOAD);
                g_rb_from_m2 = true; rollback(rdram, ctx, from); g_rb_from_m2 = false;
            }
        }
        if (g_between_on && ENV_HOT("PSPRECOMP_ROLLBACK_LOADPASS_LOG") && tracking && !g_resim_on && static_cast<uint32_t>(ctx->r[4]) == ROOT_LIST && ctx->r[5] == 2) {   // test (WAITDIFF + LOADPASS_LOG): what does a loading pass change, with and without a delivered frame?
            std::vector<uint32_t> b4, af; state_hash(&b4); const uint32_t f0 = P_frame();
            g_orig_pump(rdram, ctx);
            state_hash(&af);
            static int n = 0, nc = 0; n++;
            if (af != b4) { nc++; if (nc < 40) { std::fprintf(stderr, "[ROLLBACK] LOADPASS: frame %u -> %u (%s) changed:", f0, P_frame(), P_frame() == f0 ? "NOT delivered" : "delivered"); for (size_t k = 0; k < b4.size() && k < af.size(); k++) if (b4[k] != af[k]) std::fprintf(stderr, " %s", dissidia_state_name((int)k)); std::fprintf(stderr, " (%d of %d loading passes)\n", nc, n); } }
            return;
        }
        const uint32_t lf0 = P_frame();
        const bool is_load_pass = static_cast<uint32_t>(ctx->r[4]) == ROOT_LIST && ctx->r[5] == 2;   // (read before the pump: the callee changes the argument registers)
        const uint64_t steps0 = dissidia_step_live_calls(), ui0 = dissidia_ui_live_calls();
        static const bool loadui_old = ENV_HOT("PSPRECOMP_TTRB_LOADUI_OLD") != nullptr, loadui_late = ENV_HOT("PSPRECOMP_TTRB_LOADUI_LATE_OLD") != nullptr;
        // (only the root list's own pass sets it: the lists its tasks run come through here too, inside it)
        if (is_load_pass) { g_load_ui = !loadui_old && !loadui_late && tracking && !g_resim_on && lf0 != 0xFFFFFFFFu && P_mode(); g_load_ui_frame = lf0; g_load_ui_calls = ui0; }
        g_orig_pump(rdram, ctx);
        if (is_load_pass) g_load_ui = false;
        // A frame delivered by a loading pass has no undo record, but its state hash is kept (the checks of the 10th
        // frames, and the log of the first frame that differs, work for it too). every simulated frame gets one call of
        // the global step / slow-motion task FUN_08864DD8.
        // The same for the UI update (T_UI, before the step in the list): some HUD animations decide gameplay. Kain's EX
        // Burst waits for its button icon, a summon cut-in for its banner, so a copy one UI step short ended them a frame
        // later than the other.
        // (normally dissidia_rb_load_ui has run it already, before the battle scene; this is for a pass without one)
        if (!loadui_old && tracking && !g_resim_on && lf0 != 0xFFFFFFFFu && P_frame() == lf0 + 1 && is_load_pass && P_mode() && dissidia_ui_live_calls() == ui0) {
            dissidia_ui_run_between(rdram, ctx);
            static int n = 0; if (n++ < 20) std::fprintf(stderr, "[ROLLBACK] frame %u delivered in a loading pass without its UI update: run now\n", lf0);
        }
        static const bool loadstep_old = ENV_HOT("PSPRECOMP_TTRB_LOADSTEP_OLD") != nullptr;
        if (!loadstep_old && tracking && !g_resim_on && lf0 != 0xFFFFFFFFu && P_frame() == lf0 + 1 && is_load_pass && P_mode() && dissidia_step_live_calls() == steps0) {
            dissidia_step_run_between(rdram, ctx);
            static int n = 0; if (n++ < 20) std::fprintf(stderr, "[ROLLBACK] frame %u delivered in a loading pass without its step task call: run now\n", lf0);
        }
        if (tracking && !g_resim_on && lf0 != 0xFFFFFFFFu && P_frame() == lf0 + 1 && is_load_pass && P_mode() && !P_tt()) early_hash(lf0);
        return; }
    {   // diagnostic (PSPRECOMP_ROLLBACK_FLIPSCAN=<pass>): from that tracked pass on, RAM at three passes in a row; words that flip by 0x44000 (the two frame buffers) every pass are listed
        static const int fs = ENV_HOT("PSPRECOMP_ROLLBACK_FLIPSCAN") ? std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_FLIPSCAN")) : 0;
        static int seen = 0; static std::vector<uint8_t> snap[6];
        if (fs && tracking && !learning && static_cast<uint32_t>(ctx->r[4]) == ROOT_LIST && ctx->r[5] == 1 && !g_resim_on) {
            const int k = seen++ - fs;
            if (k >= 0 && k < 6) snap[k].assign(g_ram + 0x00800000u, g_ram + 0x02000000u);
            if (k == 5) {   // words whose every change over 6 passes is by exactly 0x44000 (a frame buffer parity), changed at least once
                std::string out, cnt, altl; char b[64]; int n = 0, ncnt = 0, nalt = 0;
                for (size_t o = 0; o + 4 <= snap[0].size(); o += 4) {
                    uint32_t w[6]; for (int q = 0; q < 6; q++) std::memcpy(&w[q], &snap[q][o], 4);
                    int ch = 0; bool okp = true; for (int q = 1; q < 6; q++) if (w[q] != w[q - 1]) { ch++; if ((w[q] ^ w[q - 1]) != 0x44000u) okp = false; }
                    const uint32_t ga = static_cast<uint32_t>(0x08800000u + o); if (ga >= 0x09844000u && ga < 0x098F0000u) continue;   // (the two halves of the frame list: rebuilt every frame)
                    if (ch && okp && n++ < 80) { std::snprintf(b, sizeof b, " %08X:%08X/%d", static_cast<uint32_t>(0x08800000u + o), w[0], ch); out += b; }
                    bool inc = true; for (int q = 1; q < 6; q++) inc = inc && w[q] == w[q - 1] + 1u;
                    if (inc && cnt.size() < 3000) { std::snprintf(b, sizeof b, " %08X:%X", ga, w[0]); cnt += b; ncnt++; }
                    bool alt = true; for (int q = 1; q < 6; q++) alt = alt && w[q] != w[q - 1] && (q < 2 || w[q] == w[q - 2]);
                    if (alt && altl.size() < 3000) { std::snprintf(b, sizeof b, " %08X:%X/%X", ga, w[0], w[1]); altl += b; nalt++; }
                }
                std::fprintf(stderr, "[FLIPSCAN] %d words change only by 0x44000 over 6 passes (addr:first/changes):%s\n", n, out.c_str());
                std::fprintf(stderr, "[FLIPSCAN] %d words count up by 1 every pass:%s\n", ncnt, cnt.c_str());
                std::fprintf(stderr, "[FLIPSCAN] %d words alternate between two values every pass:%s\n", nalt, altl.c_str());
            }
        }
    }
    chainchk::taskpool();
    struct InPass { InPass() { g_in_root = true; } ~InPass() { g_in_root = false; } } in_pass;   // (the lock-step delivers frames only inside a root pass: see dissidia_rb_in_root_pass)
    if (!tracking) copy_ahead();
    static bool no_memory = false;   // this fight goes on without the tracker: lock step, as in the intro
    if (!P_mode() || !rb_fight_on()) { no_memory = false; dissidia_step_pending_run(rdram, false); stop(); g_orig_pump(rdram, ctx); return; }
    {   // test aid PSPRECOMP_ROLLBACK_TEST_RESTART=<frame>: tracking stops and starts again at that frame once per run,
        // as at the end of a mid-battle KO finish.
        static const long rf = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_RESTART") ? std::atol(ENV_HOT("PSPRECOMP_ROLLBACK_TEST_RESTART")) : -1; static bool rdone = false;
        // No guess in the 20 frames before it, as near a real KO (dissidia_tagteam_rb_finish_near): a wrong guess still open at the stop could never be corrected.
        if (rf >= 20 && !rdone && tracking && P_tt() && P_frame() != 0xFFFFFFFFu && P_frame() + 20 >= static_cast<uint32_t>(rf) && P_frame() < static_cast<uint32_t>(rf) && barrier < static_cast<uint32_t>(rf)) barrier = static_cast<uint32_t>(rf);
        if (rf >= 0 && !rdone && tracking && P_tt() && P_frame() == static_cast<uint32_t>(rf)) { rdone = true; std::fprintf(stderr, "[ROLLBACK] test: tracking restarts at frame %ld\n", rf); stop(); g_test_restart_bar = true; }
    }
    if (no_memory) { g_orig_pump(rdram, ctx); return; }
    if (!P_tt() && P_frame() != 0xFFFFFFFFu) ::g_mem_watch_tag = P_frame() & 0x3FFFFFFFu;   // ([MEM_WATCH] f<frame to deliver>; bit 30 = a drawn-only pass, set below; the tag provider sets its own)
    if (!tracking && !P_tt()) {
        // The intro (pre-fight banters, the 'VS <name>' zoom, the camera) differs per player and runs through the same
        // passes: lock step, with no tracking, undo records, scan or prediction until the battle proper (battle phase
        // 3, as dissidia_tagteam_rb_gate). PSPRECOMP_ROLLBACK_INTRO=1: track from the first frame.
        static const bool old_intro = ENV_HOT("PSPRECOMP_ROLLBACK_INTRO") != nullptr;
        const uint32_t phase = battle_phase();
        static uint32_t last_phase = 0xFFFFFFFFu;
        if (phase != last_phase) { last_phase = phase; std::fprintf(stderr, "[ROLLBACK] battle phase %u at frame %u (rollback waits for phase 3)\n", phase, P_frame()); }
        if (!old_intro && phase != 3) { g_orig_pump(rdram, ctx); return; }
        std::fprintf(stderr, "[ROLLBACK] the battle proper runs (phase 3) at frame %u: tracking starts\n", P_frame());
        {   // test hook PSPRECOMP_ROLLBACK_CORRUPT=<frame>[+_N]: it runs only in tracked frames; a window that ended before this frame was never applied
            const char* ce = ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT"); const char* cne = ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_N");
            if (ce && !P_rs_host()) { const uint32_t cf0 = static_cast<uint32_t>(std::atoi(ce)), cn0 = cne ? static_cast<uint32_t>(std::atoi(cne)) : 40u;
                if (cf0 + cn0 <= P_frame()) std::fprintf(stderr, "[ROLLBACK] test: CORRUPT=%u (+%u frames) is before the tracked battle (frame %u): it is never applied\n", cf0, cn0, P_frame()); }
        }
        void attr_arm(); attr_arm();
    }
    if (!tracking) {
        {   // the ranges the game thread's reads filled since boot (menus, loading screens) are not battle state: only reads from now on are foreign (they made 97-105 thousand lines foreign)
            std::vector<std::pair<uint32_t, uint32_t>> stale; psp_io_take_game_ranges(&stale); g_stale_io.swap(stale); stale.clear(); psp_ge_take_list_ranges(&stale);
        }
        g_jm = journal_wanted() && dissidia_rbj_journal(true);   // (before the copy: what other threads write while it is made has its marks)
        if (!init_tracker()) {
            std::fprintf(stderr, "[ROLLBACK] no memory for the copy of the game's state: this fight stays in lock step\n");
            if (g_jm) { dissidia_rbj_journal(false); g_jm = false; }
            no_memory = true; g_orig_pump(rdram, ctx); return;
        }
        if (P_tt()) { void attr_arm(); attr_arm(); }   // (diagnostic PSPRECOMP_ROLLBACK_ATTR: the tag provider never goes through the 1-on-1 intro gate above)
        // The file reads before tracking are not made assets: the loads reuse much of that memory for simulation state
        // before tracking starts, and marked it would never be patched by a resync. Textures among it are caught by the
        // GE hook on first draw. PSPRECOMP_ROLLBACK_ASSETS_STALE=1: mark them anyway.
        static const bool stale_assets = ENV_HOT("PSPRECOMP_ROLLBACK_ASSETS_STALE") && ENV_HOT("PSPRECOMP_ROLLBACK_ASSETS_STALE")[0] == '1';
        if (stale_assets) for (auto& [a, n] : g_stale_io) mark_asset(psp_off(a), n);
        g_stale_io.clear();
        if (!g_jm) calibrate();
        g_hh_id0[0] = r32(0x09B4D420u + 16u); g_hh_id0[1] = r32(0x09B4CF80u + 16u);
        // Both barriers start at 0 with each battle: frame numbers restart, so a barrier left from the previous battle
        // would block prediction until passed. Test aid PSPRECOMP_ROLLBACK_TEST_STALE_BARRIER=<frame>: the barrier a
        // battle before left.
        if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_STALE_BARRIER")) { barrier = std::max<uint32_t>(barrier, static_cast<uint32_t>(std::atoi(e))); std::fprintf(stderr, "[ROLLBACK] test: STALE_BARRIER: barrier %u before the battle starts\n", barrier); }
        { static const bool keep_old = ENV_HOT("PSPRECOMP_ROLLBACK_BARRIER_KEEP_OLD") != nullptr; if (barrier || load_barrier) std::fprintf(stderr, "[ROLLBACK] barrier %u / loading barrier %u left from the battle before: %s\n", barrier, load_barrier, keep_old ? "kept (BARRIER_KEEP_OLD)" : "reset"); if (!keep_old) barrier = load_barrier = 0; unsaved_barrier = g_unsaved_last = 0; }
        tracking = true; learning = true; logic_passes = 0; st = Stats{}; g_redo = RedoTotals{}; g_hard = HardStats{}; g_hle_tot.clear(); g_hle_passes.clear(); g_steady_from = 0; g_unsteady_by[0] = g_unsteady_by[1] = g_unsteady_by[2] = g_unsteady_by[3] = 0; g_cur_frame = 0xFFFFFFFFu;
        psp_hle_set_call_hook(hard_hook);
        if (!g_lcls.empty()) ::g_ge_garbage_probe = ge_garbage_probe;
        snd_init(g_jm);
        if (g_jm) {   // nothing to learn: the journal knows every writer
            learning = false; g_j_lines = g_j_same = g_j_both = 0;
            { void pathguard_install(); pathguard_install(); }
            std::fprintf(stderr, "[ROLLBACK] on (write journal): %zu pages tracked, prediction and rollback start\n", elig.size());
        } else {
        if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_WARM")) warm_frames = static_cast<uint32_t>(std::max(10, std::atoi(e)));
        std::fprintf(stderr, "[ROLLBACK] on: %zu pages tracked, lock step for %u frames while the lines other threads write are learned\n", elig.size(), warm_frames);
        }
        if (g_test_restart_bar) { g_test_restart_bar = false; barrier = P_frame() + 1; std::fprintf(stderr, "[ROLLBACK] test: barrier at frame %u after the restart (no guess: the first pass waits for the stalled copy)\n", barrier); }
        psp_mem::log("rollback start");
    }
    rs_service();   // resync messages (every pass; never waits)
    mark_io_foreign();
    // Issue #223: a pass of a held fight (a summon / EX Mode cut-in: no fighter steps, so battle_running() is false)
    // that would be a gameplay pass otherwise (no 30 Hz logic, or its logic-now pass) is recorded, predicted and
    // re-simulated like one.
    static const bool hold_logic = ENV_HOT("PSPRECOMP_ROLLBACK_HOLD_LOGIC_OLD") == nullptr;
    const int pb0 = hold_logic ? dissidia_l30_pass_bits() : 1;
    const uint32_t f_now = P_frame();
    const bool hold_as_logic = hold_logic && !P_tt() && !learning && !(pb0 & 1) && (!(pb0 & 2) || (pb0 & 4)) && f_now != 0xFFFFFFFFu && f_now > 0 && battle_phase() == 3;
    const bool logic = dissidia_fight_logic_frame() || hold_as_logic;
    if (hold_as_logic) { static int nh = 0; if (nh++ < 8) std::fprintf(stderr, "[ROLLBACK] hold pass at frame %u recorded as a gameplay pass (issue #223)\n", f_now); }
    if (!P_tt()) dissidia_orb_digest(P_frame(), logic ? 'p' : 'd');   // (PSPRECOMP_ORBDIG, 1v1: the spheres at the start of every pass: p gameplay, d not a gameplay frame)
    if (learning) {
        // around every gameplay pass: what changes before it runs was written by other threads (or by the drawn-only passes, which are not re-run: not state either)
        if (!logic) { g_orig_pump(rdram, ctx); return; }
        const uint32_t lframe = dissidia_comm_rb_frame();
        scan_slice(slice_learn, slice_learn / 2, FOREIGN, nullptr);
        g_orig_pump(rdram, ctx);
        mark_io_foreign();
        scan_slice(slice_learn, slice_learn / 2, INSIDE, nullptr);
        early_hash(lframe);
        if (++logic_passes >= std::max<uint32_t>(warm_frames, 2 * static_cast<uint32_t>((elig.size() + slice_learn - 1) / slice_learn))) {
            learning = false; far_found = false;
            for (uint32_t l = 0; l < OFF_SPAN / LINE; l++) if (outside_cnt[l] >= OUTSIDE_MIN && !(inside_bits[l >> 6] >> (l & 63) & 1)) set_foreign(l);   // streaming buffers, not one-off callbacks
            outside_cnt.release();
            for (size_t i = 0; i < 0; i++) foreign[i] &= ~inside_bits[i];   // lines the passes write too are the game's state: restored (a race with the other writer is the lesser evil)
            inside_bits.release();
            { std::map<uint32_t, uint32_t> blk; for (uint32_t l = 0; l < OFF_SPAN / LINE; l++) if (is_foreign(l)) blk[(l * LINE) >> 12]++;
              std::fprintf(stderr, "[ROLLBACK] foreign lines by page:"); int k = 0; for (auto& [pg, c] : blk) if (k++ < 60) std::fprintf(stderr, " %08X(%u)", 0x08000000u + (pg << 12), c); std::fprintf(stderr, "\n"); }
            std::fprintf(stderr, "[ROLLBACK] learned %u foreign lines (+ %zu from IO/GE ranges); prediction and rollback start\n", [] { uint32_t c = 0; for (uint64_t w : foreign) c += __builtin_popcountll(w); return c; }(), fdyn_list.size());
            fighter_foreign_log("end of learning");
            { void pathguard_install(); pathguard_install(); }   // (the battle overlay is loaded by now)
            std::fprintf(stderr, "[ROLLBACK] orb / core manager *(0x08ABBDF8) = %08X (EX force particles from +0x15C: a range for PSPRECOMP_ROLLBACK_ATTR)\n", r32(0x08ABBDF8u));   // (ttone4 same_lan: the orb counter fighter +0x10CA split 34 frames after the last rollback)
        }
        return;
    }
    if (!logic) {
        const uint32_t fb = P_frame();
        // A pass of a held fight (a summon / EX Mode cut-in) that delivers a frame: the frame is a marker record and a
        // barrier, so nothing before it can be re-simulated afterwards. So every played frame is confirmed first, a
        // wrong guess is re-simulated here, and comm_battle.cpp delivers this frame on the real pad only (g_hold_pass).
        static const bool hold_old = ENV_HOT("PSPRECOMP_ROLLBACK_HOLD_GUESS_OLD") != nullptr;
        const int pb = dissidia_l30_pass_bits();
        const bool held = !P_tt() && !(pb & 1) && (!(pb & 2) || (pb & 4)) && fb != 0xFFFFFFFFu && fb > 0;   // (30 Hz logic: only its gameplay passes run the net task)
        const bool hold = held && !hold_old;
        if (hold) {
            const int c = dissidia_comm_rb_confirm(fb - 1, 1000);
            uint32_t from;
            if (!g_stale_shadow && P_take(&from)) {
                mark_io_foreign();
                Undo extra; scan_fast(&extra); if (!recs.empty()) append_undo(recs.back().u, extra, C_GAP);   // (what the drawn-only passes since the last record wrote, as a gameplay pass files it)
                drawn_since = false;
                static int nh = 0; if (nh++ < 30) std::fprintf(stderr, "[ROLLBACK] hold pass at frame %u: a late word for frame %u is re-simulated before the frame is delivered (confirm %d)\n", fb, from, c);
                rollback(rdram, ctx, from);
            }
        }
        struct HoldPass { explicit HoldPass(int k) { g_hold_pass = k; } ~HoldPass() { g_hold_pass = 0; } } hold_pass(!held ? 0 : hold ? 1 : 2);
        drawn_since = true;
        std::vector<uint8_t> hp; P_host_save(&hp);
        std::vector<uint32_t> nl_before; if (g_between_on) state_hash(&nl_before);
        dissidia_step_pending_run(rdram, false);   // (a gameplay frame postponed after its step was decided: run where it would have run)
        // Diagnostic PSPRECOMP_ROLLBACK_HOLDDIFF=1: a pass that starts with the fighters held and ends with them
        // stepping lists the words of user RAM it changed ([HOLDDIFF]); compare the copies' lists (the 30 fps copy's is
        // the frame's gameplay pass, the 240 fps copy's a drawn-only pass) to find the hold word.
        static const bool holddiff = ENV_HOT("PSPRECOMP_ROLLBACK_HOLDDIFF") != nullptr;
        static std::vector<uint8_t> hd_snap; const bool hd_on = holddiff && !(pb & 1);
        constexpr uint32_t HD_LO = 0x08800000u, HD_HI = 0x0A000000u;
        if (hd_on) hd_snap.assign(g_ram + psp_off(HD_LO), g_ram + psp_off(HD_HI));
        // Diagnostic PSPRECOMP_ROLLBACK_CAMDIFF=1: the words of the slot fighters' camera controllers (actor +0x5AC,
        // 0x310 B) that a pass which is not a gameplay frame changed ([CAMDIFF], first 60 lines); a gameplay-only
        // controller must not change there.
        static const bool camdiff = ENV_HOT("PSPRECOMP_ROLLBACK_CAMDIFF") != nullptr;
        uint32_t cd_at[2] = {0, 0}; static uint32_t cd_snap[2][0x310 / 4];
        auto okp = [](uint32_t a) { return a >= 0x08800000u && a + 0x310u <= 0x0A000000u; };
        if (camdiff) { const uint32_t bs = r32(0x089D6A10u); for (int k = 0; k < 2; k++) { const uint32_t a = okp(bs) ? r32(bs + 56 + 4 * k) : 0; cd_at[k] = okp(a) ? r32(a + 0x5ACu) : 0; if (!okp(cd_at[k])) cd_at[k] = 0; else std::memcpy(cd_snap[k], g_ram + psp_off(cd_at[k]), 0x310); } }
        { struct Gap { Gap() { g_gap_pass = true; ::g_mem_watch_tag |= 0x40000000u; } ~Gap() { g_gap_pass = false; ::g_mem_watch_tag &= ~0x40000000u; } } gap; g_orig_pump(rdram, ctx); }
        if (camdiff) { static int nl = 0;
            for (int k = 0; k < 2 && nl < 60; k++) { if (!cd_at[k]) continue; const uint32_t* b = reinterpret_cast<const uint32_t*>(g_ram + psp_off(cd_at[k])); std::string ln;
                for (uint32_t o = 0; o < 0x310 / 4; o++) if (cd_snap[k][o] != b[o]) { char t[48]; std::snprintf(t, sizeof t, " +%03X %08X->%08X", 4 * o, cd_snap[k][o], b[o]); ln += t; if (ln.size() > 600) break; }
                if (!ln.empty()) { nl++; std::fprintf(stderr, "[CAMDIFF] frame %u -> %u pass bits %d -> %d fighter%d camctl %08X:%s\n", fb, P_frame(), pb, dissidia_l30_pass_bits(), k, cd_at[k], ln.c_str()); } } }
        if (hd_on && (dissidia_l30_pass_bits() & 1)) {
            static int nd = 0;
            if (nd++ < 4) {
                const uint32_t* a = reinterpret_cast<const uint32_t*>(hd_snap.data()); const uint32_t* b = reinterpret_cast<const uint32_t*>(g_ram + psp_off(HD_LO));
                const size_t n = hd_snap.size() / 4; size_t ch = 0;
                for (size_t i = 0; i < n; i++) if (a[i] != b[i]) ch++;
                std::fprintf(stderr, "[HOLDDIFF] frame %u -> %u (pass bits %d -> %d): the fighters step again in this pass; %zu words changed\n", fb, P_frame(), pb, dissidia_l30_pass_bits(), ch);
                size_t k = 0; for (size_t i = 0; i < n && k < 600; i++) if (a[i] != b[i]) { k++; std::fprintf(stderr, "[HOLDDIFF]   %08X: %08X -> %08X\n", HD_LO + static_cast<uint32_t>(4 * i), a[i], b[i]); }
            }
        }   // (tag bit 30: [MEM_WATCH] / [ARG_WATCH] lines of a drawn-only pass)
        if (g_between_on) { std::vector<uint32_t> a; state_hash(&a); static int nn = 0, nc = 0; nn++; if (a != nl_before) { nc++; if (nc < 30) std::fprintf(stderr, "[ROLLBACK] NONLOGIC: a pass that is not a gameplay frame (frame %u -> %u, drawn-only/not running) changed the state (%d of %d such passes)\n", fb, P_frame(), nc, nn); } }
        if (fb != 0xFFFFFFFFu && P_frame() != fb) {   // a frame was delivered in a pass the engine does not count as gameplay (the battle is not "running": a load, a hold): kept as a marker record, never rolled back across
            Undo u; scan_fast(&u);
            recs.push_back(Rec{fb}); recs.back().u = std::move(u); recs.back().hash = state_hash(&recs.back().vals); recs.back().orb = dissidia_orb_hash(); stamp_full(recs.back()); recs.back().done = true; recs.back().host = std::move(hp); recs.back().sig = P_sig(); unsaved_check(fb + 1);
            set_load_barrier(fb + 1); st.barriers++;
            static int nb = 0; if (nb++ < 30) std::fprintf(stderr, "[ROLLBACK] barrier after frame %u (delivered in a pass that is not a gameplay frame)\n", fb);
            while (recs.size() > MAX_REC) recs.pop_front();
        }
        return;
    }
    const uint32_t frame = P_frame();
    const hhw::W hh0 = hhw::read();   // (the heap header words as this pass begins: hhw)
    if (g_between_on) {   // test (PSPRECOMP_ROLLBACK_WAITDIFF): does the hashed state change between two gameplay passes (loading loops, other threads)? A rollback undoes such changes and never redoes them
        std::vector<uint32_t> nv; state_hash(&nv);
        if (!g_end_vals.empty() && nv != g_end_vals) { static int n = 0; if (n++ < 60) { std::fprintf(stderr, "[ROLLBACK] BETWEEN: state changed between the pass ending at frame %u and the pass at frame %u:", g_end_frame, frame); for (size_t k = 0; k < nv.size() && k < g_end_vals.size(); k++) if (nv[k] != g_end_vals[k]) std::fprintf(stderr, " %s(%08X>%08X)", dissidia_state_name((int)k), g_end_vals[k], nv[k]); std::fprintf(stderr, " [t %.1f ms ago, %s]\n", now_ms() - g_end_ms, g_wait_end ? "after a wait pass" : "after a delivering pass"); } }
    }
    {   // what changed since the last gameplay pass ended (other threads, callbacks, drawn-only passes): part of the previous record, so a rollback undoes it too
        const double t0 = now_ms();
        mark_io_foreign();
        Undo extra;
        // Passes outside the recorded gameplay passes (loading passes that deliver frames, the game's wait loop) change
        // memory nobody scanned, and the sliced scan would find it late, in later records. So the first gameplay pass
        // after such a stretch looks at every page.
        const bool stale = g_stale_shadow;   // (loading / wait-loop passes ran since: they step the simulation, so their writes stay undoable as C_LOAD)
        if (g_stale_shadow) { g_stale_shadow = false; st.full_resyncs++; if (g_jm) journal_scan(&extra); else for (uint32_t p : elig) scan_page(p, UNDO, &extra); }
        else { Undo cold; g_cold_sink = cold_pass_on() ? &cold : nullptr; scan_fast(&extra); g_cold_sink = nullptr;
            if (!recs.empty() && !cold.r.empty()) append_undo(recs.back().u, cold, C_PASS); }
        if (!recs.empty()) append_undo(recs.back().u, extra, stale ? C_LOAD : C_GAP);
        drawn_since = false;
        st.scan_us += static_cast<uint64_t>((now_ms() - t0) * 1000);
        // Loading (file reads) keeps state outside the RAM (file positions, the loader's thread): never roll back across a frame it ran in.
        static const bool io_all = ENV_HOT("PSPRECOMP_ROLLBACK_IO_ALL") != nullptr;   // reads by every thread (the audio streaming too) stop a rollback; default: the game thread's only
        const uint64_t io = io_all ? g_psp_io_activity.load() : g_psp_io_game_activity.load();
        static const bool io_old = ENV_HOT("PSPRECOMP_ROLLBACK_IO_BARRIER_ALL") != nullptr;   // every game-thread read is a barrier (old rule)
        static uint64_t last_new = 0;
        const bool new_mem = g_io_new_lines != last_new; last_new = g_io_new_lines;
        // A read into memory already foreign (the BGM stream's ring) is no barrier. Only IO inside a gameplay pass or
        // loading stretch is one: a rollback would re-run it and read from another file position. IO in drawn-only
        // passes is never re-run, so it is no barrier either.
        static const bool gap_io_barrier = ENV_HOT("PSPRECOMP_ROLLBACK_GAP_IO_BARRIER") && ENV_HOT("PSPRECOMP_ROLLBACK_GAP_IO_BARRIER")[0] == '1';
        const bool io_counts = gap_io_barrier || g_io_in_pass || stale;
        if (io != last_io && !io_counts) { st.gap_io++; last_io = io; }
        if (io != last_io && (new_mem || io_old)) { last_io = io; set_load_barrier(frame); st.barriers++; static int nb = 0; if (nb++ < 30) std::fprintf(stderr, "[ROLLBACK] loading barrier at frame %u (file IO)\n", frame); trace_left = 3; } else last_io = io;
        // A page in a part of memory where nothing was written before started changing: when it did is unknown (the far
        // slice looks rarely), so its undo bytes may be from the wrong moment for a rollback to before now: treated
        // like a loading barrier (the pads before it are awaited, no prediction across).
        static const bool far_gate = ENV_HOT("PSPRECOMP_ROLLBACK_FAR_GATE") && ENV_HOT("PSPRECOMP_ROLLBACK_FAR_GATE")[0] == '1';
        if (far_found) { far_found = false; if (far_gate) note_unsteady(frame, 1); st.far_barriers++; }
    }
    {   // test: PSPRECOMP_ROLLBACK_CORRUPT=<frame>: the second fighter's copy moves fighter 0 a little (a desync to repair)
        static const uint32_t cf = ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT"))) : 0xFFFFFFFFu;
        static const uint32_t cn = ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_N") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_N"))) : 40u;   // (frames)
        if (frame >= cf && frame < cf + cn && !P_rs_host()) { const uint32_t a = r32(0x089D6A10u + 0) ? r32(r32(0x089D6A10u) + 56) : 0; if (a) { float x; std::memcpy(&x, g_ram + psp_off(a) + 0x80, 4); x += 0.25f; std::memcpy(g_ram + psp_off(a) + 0x80, &x, 4); std::fprintf(stderr, "[ROLLBACK] test: fighter 0 moved by 0.25 on this copy at frame %u\n", frame); } }
    }
    {   // test: PSPRECOMP_ROLLBACK_CORRUPT_MOVE=<frame>: for 3 frames the guest's fighter 0 has another move row and another flag (+0x5B0 bit 30, not used by the game code we have decompiled) than the host's (repaired with RESYNC_AT=<frame + 8>)
        static const uint32_t mf = ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_MOVE") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_MOVE"))) : 0xFFFFFFFFu;
        static uint32_t was = 0;
        if (frame >= mf && frame < mf + 3u && !P_rs_host()) if (const uint32_t bs = r32(0x089D6A10u), a = bs ? r32(bs + 56) : 0; a) {
            const uint32_t row = r32(a + 0x17Cu), base = r32(a + 0x178u);
            if (frame == mf) { const uint32_t fw = r32(a + 0x5B0u) ^ 0x40000000u; std::memcpy(g_ram + psp_off(a + 0x5B0u), &fw, 4); }
            if (row != was && row > base + 16u) { was = row - 8u; std::memcpy(g_ram + psp_off(a + 0x17Cu), &was, 4); std::fprintf(stderr, "[ROLLBACK] test: CORRUPT_MOVE: fighter 0's move row %08X -> %08X on this copy at frame %u\n", row, was, frame); }
        }
    }
    {   // test: PSPRECOMP_ROLLBACK_CORRUPT_STAGE=<frame>: up to 8 solid breakable stage objects are switched off on the guest only, as by a hit in its own wrong timeline; 150 frames later they must be solid again
        static const uint32_t sf = ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_STAGE") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_STAGE"))) : 0xFFFFFFFFu;
        static std::vector<uint32_t> off;   // the collision records' flag words (0x4C per object, +0x24 bit 0 = solid)
        const uint32_t W = 0x09AEF8D8u, hd = r32(W + 0x58u), rec = r32(W + 0x70u), cnt = is_ptr_word(hd) ? r32(hd + 0x14u) : 0u, st_n = r32(0x08B632D8u), st_a = r32(0x08B632DCu);
        if (frame == sf && !P_rs_host() && is_ptr_word(rec) && is_ptr_word(st_a)) {
            off.clear();
            for (uint32_t i = 0; i < std::min(cnt, st_n) && off.size() < 8; i++) if (const uint32_t fl = rec + i * 0x4Cu + 0x24u; r32(st_a + 4u * i) == 1u && (r32(fl) & 1u)) {
                recomp_context c = *ctx; c.r[4] = static_cast<int32_t>(W); c.r[5] = static_cast<int32_t>(i); c.r[6] = 0; c.r[7] = 1; RECOMP_LOOKUP(0x088981B4u)(rdram, &c); off.push_back(fl); }
            std::fprintf(stderr, "[ROLLBACK] test: CORRUPT_STAGE: %zu of %u stage objects switched off on this copy at frame %u\n", off.size(), cnt, frame);
        }
        if (sf != 0xFFFFFFFFu && frame == sf + 150u && !off.empty()) {
            uint32_t bad = 0; for (uint32_t fl : off) bad += !(r32(fl) & 1u);
            std::fprintf(stderr, "[ROLLBACK] %stest: CORRUPT_STAGE: %u of %zu switched-off stage objects still off at frame %u\n", bad ? "RSINV " : "", bad, off.size(), frame);
        }
    }
    {   // test: PSPRECOMP_ROLLBACK_CORRUPT_ORB=<frame>: the guest's first 16 EX Force spheres get a direction (+0x3C, +0x40) that looks like a pointer, as from leftover heap data, and the spheres a random word that looks like one (repaired with RESYNC_AT=<frame + 8>)
        static const uint32_t of = ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_ORB") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_ORB"))) : 0xFFFFFFFFu;
        if (frame == of && !P_rs_host()) if (sim_ranges(); g_sph.hi >= g_sph.lo + 16u * 0x74u && g_sph.lo) {
            const uint32_t junk[2] = {0x1B5D21EFu, 0x0F210FF1u};
            for (uint32_t i = 0; i < 16u; i++) std::memcpy(g_ram + psp_off(g_sph.lo + i * 0x74u + 0x3Cu), junk, 8);
            const uint32_t rng = 0x146E0034u; std::memcpy(g_ram + psp_off(ORB_RNG), &rng, 4);
            for (uint32_t a : {ORB_RNG, g_sph.lo}) if (const uint32_t pg = psp_off(a) >> PAGE_SHIFT; !is_hot[pg]) mark_hot(pg, false);
            std::fprintf(stderr, "[ROLLBACK] test: CORRUPT_ORB: 16 EX Force spheres with leftover data on this copy at frame %u\n", frame);
        }
    }
    {   // test: PSPRECOMP_ROLLBACK_CORRUPT_EMIT=<frame>: for 10 frames the copies keep the two next free projectile emitters in opposite order, the guest with another random seed
        static const uint32_t ef = ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_EMIT") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_CORRUPT_EMIT"))) : 0xFFFFFFFFu;
        if (frame >= ef && frame < ef + 10u) if (const uint32_t P = r32(EMIT_POOL_PTR); P) {
            for (uint32_t a : {P + 0x2600u, P + 0x2680u, EMIT_LIST}) if (const uint32_t pg = psp_off(a) >> PAGE_SHIFT; !is_hot[pg]) mark_hot(pg, false);   // (both copies: as after the first projectile)
            const uint32_t n = r32(P + 0x2680u), at = P + 0x2600u + 4u * (n - 2u);
            // (the host keeps the pair falling, the guest rising: they differ whatever order the fight left them in)
            if (n >= 2u && n <= 32u && (r32(at) > r32(at + 4u)) != P_rs_host()) {
                const uint32_t w[2] = {r32(at + 4u), r32(at)}, seed = r32(0x09AFB898u) + 1u;
                std::memcpy(g_ram + psp_off(at), w, 8); if (!P_rs_host()) std::memcpy(g_ram + psp_off(0x09AFB898u), &seed, 4);
                std::fprintf(stderr, "[ROLLBACK] test: CORRUPT_EMIT: the next two projectile emitters swapped on this copy at frame %u\n", frame);
            }
        }
    }
    {   static const uint32_t rf = ENV_HOT("PSPRECOMP_ROLLBACK_RESYNC_AT") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_RESYNC_AT"))) : 0xFFFFFFFFu;   // test: a resync with nothing wrong (how much memory differs by design)
        static bool rf_due = false; if (frame == rf) rf_due = true;
        if (rf_due && !g_guest.on) { rf_due = false; P_rs_request(frame - 6); } }   // (a learning pass in progress would swallow it)
    {   // test: PSPRECOMP_ROLLBACK_TEST_RS_EVERY=<n>: a member asks for a resync every n frames, from 6 frames before (what a rewind and a patch can leave behind)
        static const uint32_t every = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_RS_EVERY") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_TEST_RS_EVERY"))) : 0u; static uint32_t next = 200;
        if (every && !P_rs_host() && !g_guest.on && frame >= next && frame < next + 100000u) { next = frame + every; P_rs_request(frame - 6); } }
    {   // test: PSPRECOMP_TEST_RB_RESYNC_OVER_LOAD=<frame>: a member marks a loading barrier at that frame and asks for
        // a resync from 6 frames before it. The answer must be dropped, not applied.
        static const uint32_t lf = ENV_HOT("PSPRECOMP_TEST_RB_RESYNC_OVER_LOAD") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_TEST_RB_RESYNC_OVER_LOAD"))) : 0xFFFFFFFFu;
        if (frame == lf && !P_rs_host()) { set_load_barrier(frame); st.barriers++; std::fprintf(stderr, "[ROLLBACK] test: a loading barrier at frame %u, resync asked from frame %u\n", frame, frame - 6); P_rs_request(frame - 6); } }
    {   // the by-design differences are learned twice (two moments the copies agree), then a repair leaves them out
        if (noise_at[0] == 0 && !learning) { noise_at[0] = frame + 40; noise_at[1] = frame + 160; g_relearn_for = load_barrier; }
        else if (P_tt() && !relearn_old() && load_barrier > g_relearn_for && frame >= load_barrier && frame > noise_at[1]) { g_relearn_for = load_barrier; g_relearn_tries = 0; noise_at[1] = frame + 150; }
        static const bool early = ENV_HOT("PSPRECOMP_ROLLBACK_NOISE_EARLY") != nullptr;
        // test aid PSPRECOMP_ROLLBACK_TEST_NOLEARN=1: no by-design learning at all, as on a copy that stayed split
        // through both learning frames (the Pixel: every learning was postponed, so a resync patched the per-viewer
        // lines too)
        static const bool test_nolearn = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_NOLEARN") != nullptr;
        if (test_nolearn) for (int k = 0; k < 2; k++) if (noise_at[k] && frame == noise_at[k] && !P_rs_host()) { noise_at[k] = frame + 1000000u; std::fprintf(stderr, "[ROLLBACK] test: NOLEARN: by-design learning at frame %u skipped\n", frame); }
        // A repair can leave damage outside the checked values, and the checks of a frozen fight (a cut-in: the battle
        // clock stands) agree without testing it: learned then, no later repair touches it. PSPRECOMP_ROLLBACK_LEARN_SETTLE_OLD=1: learned.
        static const bool settle_old = ENV_HOT("PSPRECOMP_ROLLBACK_LEARN_SETTLE_OLD") != nullptr;
        constexpr uint32_t SETTLE = 120;
        {   static uint32_t clk_last = 0; const uint32_t bo = r32(0x089D6A10u), clk = bo ? r32(bo + 96) : 0;
            if (P_rs_split()) g_settled = 0; else if (clk != clk_last && g_settled < SETTLE) g_settled++;
            clk_last = clk; }
        for (int k = 0; k < 2; k++) if (noise_at[k] && frame == noise_at[k] && !P_rs_host()) {
            if (!early && frame < barrier + 90 && frame < 3000) { noise_at[k] = frame + 30; if (k == 0 && noise_at[1] < noise_at[0] + 120) noise_at[1] = noise_at[0] + 120; continue; }
            // A learning pass waits while the newest check differed or a resync is due or running.
            static const bool split_old = ENV_HOT("PSPRECOMP_ROLLBACK_NOISE_SPLIT_OLD") != nullptr;
            if (split_old && P_rs_split()) std::fprintf(stderr, "[ROLLBACK] RSINV by-design learning at frame %u while the copies are split\n", frame);
            if (!split_old && P_rs_split()) {
                static uint32_t nlog = 0; if (nlog++ < 8) std::fprintf(stderr, "[ROLLBACK] by-design learning at frame %u postponed: the copies are split (a check differed or a resync is running)\n", frame);
                noise_at[k] = frame + 30; if (k == 0 && noise_at[1] < noise_at[0] + 120) noise_at[1] = noise_at[0] + 120; continue;
            }
            if (g_settled < SETTLE && !split_old) {
                static uint32_t nlog = 0; if (settle_old || nlog++ < 8) std::fprintf(stderr, "[ROLLBACK] %sby-design learning at frame %u %s: only %u of %u running frames since the copies were split\n", settle_old ? "RSINV " : "", frame, settle_old ? "not postponed" : "postponed", g_settled, SETTLE);
                if (!settle_old) { noise_at[k] = frame + 30; if (k == 0 && noise_at[1] < noise_at[0] + 120) noise_at[1] = noise_at[0] + 120; continue; }
            }
            P_rs_request((frame - 12) | NOISE_FLAG);
        }
    }
    g_phase = 2;
    uint32_t from;
    bool resimmed = true;
    // test aid PSPRECOMP_ROLLBACK_TEST_RS_HOLD=<n>: a repair is applied no sooner than n frames after its frame, as over a slow link
    static const uint32_t rs_hold = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_RS_HOLD") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_TEST_RS_HOLD"))) : 0u;
    if (g_guest.ready && P_frame() >= g_guest.f + rs_hold) rs_apply(rdram, ctx);
    else if (P_take(&from)) rollback(rdram, ctx, from);
    else if (force_every() && frame != 0xFFFFFFFFu && frame % force_every() == 0 && frame > 8 && frame - 4 >= barrier && force_strict_ok(frame)) rollback(rdram, ctx, frame - 4);
    else if (ENV_HOT("PSPRECOMP_ROLLBACK_FORCE_BARRIER") && frame != 0xFFFFFFFFu && frame > 8 && forced_for != barrier
             && (ENV_HOT("PSPRECOMP_ROLLBACK_FORCE_BARRIER_ALL") || !P_tt() ? frame == barrier + 2 : (frame == barrier && dissidia_ttrb_guessable(frame - 4, frame - 1)))) {   // test: roll back across the newest barrier with unchanged pads (VERIFY lines say whether that is exact)
        forced_for = barrier;
        std::fprintf(stderr, "[ROLLBACK] test: forced rollback from frame %u across the barrier at frame %u\n", frame - 4, barrier);
        rollback(rdram, ctx, frame - 4);
    } else resimmed = false;
    if (resimmed && P_frame() != frame) std::fprintf(stderr, "[ROLLBACK] RSINV the re-simulation at frame %u ended with the frame counter at %u\n", frame, P_frame());
    const bool step_first = dissidia_step_pending_run(rdram, resimmed);   // the step of this frame, deferred from the drawn-only frame before it (framerate.cpp): inside this pass's record now
    // (after a re-simulation every record is done and the shadow is the live memory)
    if (st.frames && st.frames % 600 == 0) log_stats("running");
    g_phase = 3;
    g_age++;
    if (g_age >= g_gstale_until) gstale_reset();   // (stale GE-list marks expire)
    if (g_age % 600 == 0) {
        const size_t before = fdyn_list.size(); expire_dyn();
        std::fprintf(stderr, "[ROLLBACK] foreign set at pass %u: learned %u, IO/GE %zu (was %zu; +%llu IO +%llu GE added, %llu expired, %llu not added at the cap since the last line; %llu expired in all)\n", g_age, [] { uint32_t c = 0; for (uint64_t w : foreign) c += __builtin_popcountll(w); return c; }(),
                     fdyn_list.size(), before, (unsigned long long)(fdyn_added[0] - fdyn_added_last[0]), (unsigned long long)(fdyn_added[1] - fdyn_added_last[1]), (unsigned long long)(fdyn_expired - fdyn_expired_last), (unsigned long long)(fdyn_capped - fdyn_capped_last), (unsigned long long)fdyn_expired);
        fdyn_added_last[0] = fdyn_added[0]; fdyn_added_last[1] = fdyn_added[1]; fdyn_expired_last = fdyn_expired; fdyn_capped_last = fdyn_capped;
    }
    g_cur_frame = frame; g_pass_scm = 0xFFFFFFFFu; g_pass_scv = 0;
    std::vector<uint8_t> host_pre; P_host_save(&host_pre);
    static const bool waitdiff = ENV_HOT("PSPRECOMP_ROLLBACK_WAITDIFF") != nullptr;   // test: does a pass that delivered no frame (the lock-step waited) change the hashed state?
    std::vector<uint32_t> wd_before; if (waitdiff) state_hash(&wd_before);
    const uint64_t io_before = ENV_HOT("PSPRECOMP_ROLLBACK_IO_ALL") ? g_psp_io_activity.load() : g_psp_io_game_activity.load();
    if (sdiff::on() && frame != 0xFFFFFFFFu) { sdiff::capture(frame, host_pre); if (sdiff::g_rb && sdiff::g_rb % 100 == 0) { static uint64_t told = 0; if (told != sdiff::g_rb) { told = sdiff::g_rb; sdiff::report("running"); } } }
    g_orig_pump(rdram, ctx);
    g_io_in_pass = (ENV_HOT("PSPRECOMP_ROLLBACK_IO_ALL") ? g_psp_io_activity.load() : g_psp_io_game_activity.load()) != io_before;
    g_cur_frame = 0xFFFFFFFFu;
    if (waitdiff && P_frame() == frame) {
        std::vector<uint32_t> wd_after; state_hash(&wd_after);
        static int nw = 0, nwc = 0; nw++;
        if (wd_after != wd_before) { nwc++; if (nwc < 40) { std::fprintf(stderr, "[ROLLBACK] WAITDIFF: a pass at frame %u that delivered nothing changed:", frame); for (size_t k = 0; k < wd_before.size() && k < wd_after.size(); k++) if (wd_before[k] != wd_after[k]) std::fprintf(stderr, " %s", dissidia_state_name((int)k)); std::fprintf(stderr, " (%d of %d such passes changed state)\n", nwc, nw); } }
    }
    g_phase = 4;
    static const bool trace_on = ENV_HOT("PSPRECOMP_ROLLBACK_TRACE") != nullptr;   // per-pass debug lines after a barrier (off by default)
    if (trace_on && trace_left > 0) { trace_left--; std::fprintf(stderr, "[ROLLBACK] trace: pass at frame %u -> %u, %zu records, newest %u\n", frame, P_frame(), recs.size(), recs.empty() ? 0 : recs.back().frame); }
    if (g_between_on) { state_hash(&g_end_vals); g_end_frame = P_frame(); g_end_ms = now_ms(); g_wait_end = P_frame() == frame; }
    mark_io_foreign();
    if (frame != 0xFFFFFFFFu && P_frame() == frame && !recs.empty()) {   // the pass delivered no frame (the lock-step made the game wait): what it changed belongs to the previous record
        Undo u; scan_fast(&u);
        append_undo(recs.back().u, u, C_WAIT);
    } else if (frame != 0xFFFFFFFFu && P_frame() == frame && !ENV_HOT("PSPRECOMP_ROLLBACK_FIRSTWAIT_OLD")) {
        // the first pass after tracking (re)started (the end of a mid-battle KO finish) waited for a word. With no
        // record yet it fell through to the next branch: a record "after frame 2496" holding the state from before
        // frame 2496 ran, and the check sent it as frame 2497's confirmed state: "DESYNC at frame 2497, battle_clock 2
        // ticks apart", while the fight itself never split.
        Undo u; scan_fast(&u);
        static int nfw = 0; if (nfw++ < 10) std::fprintf(stderr, "[ROLLBACK] the first pass at frame %u after tracking started delivered no frame: no record\n", frame);
    } else if (frame != 0xFFFFFFFFu) {   // the undo record of this pass: what it changed, with the old bytes
        { const uint32_t fa = P_frame(); static int nj = 0; if (fa != frame + 1 && nj++ < 30) std::fprintf(stderr, "[ROLLBACK] a pass moved the frame counter from %u to %u (not by one)\n", frame, fa); }
        const double t0 = now_ms();
        g_fchg.clear(); g_leak_collect = leak_on();
        Undo u; scan_fast(&u);
        g_leak_collect = false;
        st.undo_bytes += u.b.size(); st.undo_lines += u.b.size() / LINE; st.undo_n++;
        { void attr_pass(); attr_pass(); }
        recs.push_back(Rec{frame}); recs.back().step_first = step_first; recs.back().scm = g_pass_scm; recs.back().scv = g_pass_scv; recs.back().hh = hh0; recs.back().hh_ok = true;
        recs.back().u = std::move(u); recs.back().fchg.swap(g_fchg); recs.back().nsw.swap(nsw::cur); nsw::cur.clear();
        const double th0 = now_ms();
        recs.back().hash = state_hash(&recs.back().vals); rs_path(recs.back().frame); recs.back().orb = dissidia_orb_hash(); if (!P_tt()) { dissidia_orb_pass_end(recs.back().frame, 'p'); dissidia_orb_first(recs.back().frame, recs.back().orb); } dissidia_netplay_ring_capture(recs.back().frame + 1); stamp_full(recs.back()); fw_record(recs.back().frame); if (recs.back().frame % 300 == 0 && fw_on()) fighter_foreign_log("frame check");
        {   // diagnostic PSPRECOMP_ROLLBACK_POSLOG=1: after every live gameplay pass both fighters' positions (what this copy shows) and the rollbacks so far; the owner's own copy
            // has the true path of its fighter, so diffing the other copy's line of the same frame shows how far a guessed / corrected frame put that fighter
            static const bool poslog = ENV_HOT("PSPRECOMP_ROLLBACK_POSLOG") != nullptr;
            static int ix[4] = {-1, -1, -1, -1};
            if (poslog && ix[0] < 0) { const char* nm[4] = {"fighter0.pos.x", "fighter0.pos.z", "fighter1.pos.x", "fighter1.pos.z"}; for (int k = 0; k < 4; k++) for (int i = 0; i < dissidia_state_max(); i++) if (!std::strcmp(dissidia_state_name(i), nm[k])) ix[k] = i; }
            if (poslog && ix[3] >= 0 && static_cast<size_t>(ix[3]) < recs.back().vals.size()) {
                float v[4]; for (int k = 0; k < 4; k++) std::memcpy(&v[k], &recs.back().vals[ix[k]], 4);
                std::fprintf(stderr, "[POSLOG] %u %.1f %llu %.3f %.3f %.3f %.3f\n", frame, now_ms(), (unsigned long long)st.rollbacks, v[0], v[1], v[2], v[3]);
            }
        }
        pd_snapshot(frame); glide::pass_end(frame);
        st.t_hash += static_cast<uint64_t>((now_ms() - th0) * 1000);
        recs.back().done = true;
        recs.back().host = std::move(host_pre);
        { const uint32_t sg = P_sig(); if (recs.size() > 1 && sg != recs[recs.size() - 2].sig) { set_barrier(frame + 1); st.barriers++; static int nb = 0; if (nb++ < 30) std::fprintf(stderr, "[ROLLBACK] barrier after frame %u (tag machinery state changed)\n", frame); } recs.back().sig = sg; }
        unsaved_check(frame + 1);
        while (recs.size() > (g_guest.on ? 360u : MAX_REC)) recs.pop_front();   // (a resync in progress needs the records back to its frame)
        st.scan_us += static_cast<uint64_t>((now_ms() - t0) * 1000); st.scan_n++;
        st.frames++;
        if (st.frames == 120) { log_stats("first 120 frames"); st.t_hot = st.t_act = st.t_far = st.t_hash = st.n_hot = st.n_act = st.n_far = 0; st.scan_us = st.scan_n = st.undo_bytes = st.undo_lines = st.undo_n = 0; }
    }
}

}  // namespace rb

}  // namespace
bool dissidia_rb_glide(uint32_t actor, float out[3]) { return rb::glide::offset(actor, out); }   // tagteam_hud.cpp: how far from its place a corrected fighter is shown
// Diagnostic (netplay.cpp fxrec): how rollback treats a guest address's 64-byte line: 'F' foreign (not undone), 'S' sound-owned, 'N' not tracked, '-' undone normally.
char dissidia_rb_line_class(uint32_t guest) {
    const uint32_t off = psp_off(guest); if (off >= rb::OFF_SPAN) return 'N';
    const uint32_t l = off / rb::LINE;
    if (!rb::eligible(off >> rb::PAGE_SHIFT)) return 'N';
    if (rb::foreign.empty()) return '?';
    return (rb::foreign[l >> 6] >> (l & 63) & 1) ? 'F' : rb::is_foreign(l) ? 'D' : '-';
}

bool dissidia_rb_resim_active() { return rb::g_resim_on; }
// framerate.cpp, right before the battle scene list: a loading pass that delivered a frame runs its UI update here, where a
// normal pass has it. After the scene, a cut-in that looks at its banner in that very frame saw it end one frame late.
void dissidia_rb_load_ui(uint8_t* rdram, recomp_context* ctx) {
    if (!rb::g_load_ui || P_frame() != rb::g_load_ui_frame + 1 || dissidia_ui_live_calls() != rb::g_load_ui_calls) return;
    rb::g_load_ui = false;
    dissidia_ui_run_between(rdram, ctx);
    static int n = 0; if (n++ < 20) std::fprintf(stderr, "[ROLLBACK] frame %u delivered in a loading pass without its UI update: run now (before the scene)\n", rb::g_load_ui_frame);
}
bool dissidia_rb_tracking() { return rb::tracking; }   // achievements.cpp: a fight runs with rollback
// framerate.cpp task_run_hook, battle scene list only (see rb::g_resim_scm): a live tracked pass notes the filter the list runs with; a re-simulated pass gets its original
// pass's filter in *m / *v (returns true) when one of the two is the loading loop's wait value 0x10 / 0x10 and they differ.
bool dissidia_rb_scene_filter(uint32_t* m, uint32_t* v) {
    if (rb::scenerec_old()) return false;
    if (!rb::g_resim_on) { if (rb::g_cur_frame != 0xFFFFFFFFu && rb::g_pass_scm == 0xFFFFFFFFu) { rb::g_pass_scm = *m; rb::g_pass_scv = *v; } return false; }
    if (rb::g_resim_scm == 0xFFFFFFFFu || (rb::g_resim_scm == *m && rb::g_resim_scv == *v)) return false;
    const bool w_now = *m == 0x10u && *v == 0x10u, w_rec = rb::g_resim_scm == 0x10u && rb::g_resim_scv == 0x10u;
    if (!w_now && !w_rec) return false;
    static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[ROLLBACK] re-simulated pass: the scene list's filter %X / %X -> %X / %X (its original pass's; the loading loop's wait value is live)\n", *m, *v, rb::g_resim_scm, rb::g_resim_scv);
    *m = rb::g_resim_scm; *v = rb::g_resim_scv; return true;
}
void dissidia_rb_line_desc(uint32_t addr, char* buf, size_t n) {   // (diagnostic, PSPRECOMP_ROLLBACK_WATCHDOG) how a line was last written / undone
    const uint32_t off = psp_off(addr), l = off / rb::LINE;
    if (rb::g_lcls.empty() || off >= rb::OFF_SPAN) { std::snprintf(buf, n, "-"); return; }
    std::snprintf(buf, n, "%c/%u/undo %u now %u%s", rb::g_lcls[l] ? rb::g_lcls[l] : '?', rb::g_lfr[l], rb::g_lundo[l], P_frame(), rb::eligible(off >> rb::PAGE_SHIFT) ? "" : " NOT-TRACKED");
}
bool dissidia_rb_gap_pass() { return rb::g_gap_pass && !rb::g_resim_on; }
void dissidia_rb_gap_undoable(uint32_t addr, uint32_t len) {   // framerate.cpp: these lines are simulation state even when a drawn-only pass writes them (undone by a rollback)
    static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_GAPUNDO") && ENV_HOT("PSPRECOMP_ROLLBACK_GAPUNDO")[0] == '0';
    if (off || rb::g_gapundo.empty() || !len) return;
    const uint32_t a = psp_off(addr); if (a + len > rb::OFF_SPAN) return;
    for (uint32_t l = a / rb::LINE; l <= (a + len - 1) / rb::LINE; l++) rb::g_gapundo[l >> 6] |= 1ull << (l & 63);
}
// hooks_models.cpp, after every heap allocation: the block's pages (and its header's) are looked at in every pass from
// now on, so a write to a cold block is not found late and kept while the links to it are undone.
// PSPRECOMP_ROLLBACK_ALLOC_HOT=1: on (off by default).
void dissidia_rb_heap_block(uint32_t addr, uint32_t size) {
    static const bool off = !(ENV_HOT("PSPRECOMP_ROLLBACK_ALLOC_HOT") && ENV_HOT("PSPRECOMP_ROLLBACK_ALLOC_HOT")[0] == '1');   // opt-in: no change in the forced hang rate, more pages scanned
    if (off || !rb::tracking || rb::is_hot.empty() || !addr || !size) return;
    const uint32_t lo = (psp_off(addr) - 0x20u) >> rb::PAGE_SHIFT, hi = ((psp_off(addr) + size - 1u) >> rb::PAGE_SHIFT);
    if (hi >= rb::is_hot.size() || hi - lo > 1024u) return;   // (a huge block, e.g. a file buffer: left to the scan)
    for (uint32_t p = lo; p <= hi; p++) if (rb::eligible(p) && !rb::is_hot[p]) rb::mark_hot(p, false);
}
bool dissidia_rb_in_root_pass() { return rb::g_in_root; }
int dissidia_rb_hold_pass() { return rb::g_hold_pass; }   // comm_battle.cpp: this pass of a held fight delivers its frame on the real pad only
// The tag provider during its events (KO, call-in, rebuild + its settle window): the next gameplay pass scans every
// page first, so what the event wrote into cold pages (the rebuilt member's character record) belongs to the pass that
// wrote it. Found by the sliced scan frames later instead, a later rollback would put the record back to its bytes from
// before the event. PSPRECOMP_TTRB_EVENT_FULLSCAN=0: off.
void dissidia_rb_full_scan_next() { static const bool off = ENV_HOT("PSPRECOMP_TTRB_EVENT_FULLSCAN") && ENV_HOT("PSPRECOMP_TTRB_EVENT_FULLSCAN")[0] == '0'; if (!off && rb::tracking) rb::g_stale_shadow = true; }
bool dissidia_tagteam_roster_host();
// test: PSPRECOMP_ROLLBACK_FORCE_HOSTONLY=1: the forced rollbacks run on the tag battle's roster host only (one-sided, as real lag makes them)
namespace { namespace rb { bool force_here() { static const bool ho = ENV_HOT("PSPRECOMP_ROLLBACK_FORCE_HOSTONLY") != nullptr; return !ho || !P_tt() || dissidia_tagteam_roster_host(); } } }
void dissidia_rb_fw_dump(uint32_t frame) { rb::fw_dump(frame); }
bool dissidia_rb_battle_live() { return rb::fight_phase(); }
uint32_t dissidia_rb_battle_phase() { return rb::battle_phase(); }
// rumble.cpp: the gameplay frame that just ran (the number its undo record has) and the first frame that can still be
// simulated again; false = no rollback runs.
bool dissidia_rb_event_clock(uint32_t* frame, uint32_t* settled) {
    if (!rb::tracking || !P_mode()) return false;
    *frame = P_frame() - 1u; *settled = P_tt() ? dissidia_ttrb_settled() : dissidia_comm_rb_settled();
    return true;
}
bool dissidia_rb_fight_on() { return rb::rb_fight_on(); }   // rb_journal.cpp   // bs+72: 3 the fight, 4+ its finish (0xFFFF: no battle)
bool dissidia_rb_ready() { return rb::tracking && !rb::learning; }
bool dissidia_rb_repaired() { return rb::st.rs_applied != 0; }   // (a resync was applied in this fight)
bool dissidia_rb_predict_ok(uint32_t floor) { return rb::tracking && !rb::learning && floor >= rb::barrier; }
bool dissidia_rb_vals(uint32_t frame, std::vector<uint32_t>* v) {   // the state values after a frame's pass (for the desync check of confirmed frames)
    for (size_t i = rb::recs.size(); i-- > 0;) if (rb::recs[i].frame == frame && rb::recs[i].done) { *v = rb::recs[i].vals; return true; }
    return false;
}
uint32_t dissidia_rb_barrier() { return rb::barrier; }
void dissidia_rb_note_barrier(uint32_t frame) { if (frame > rb::barrier) { rb::set_load_barrier(frame, false); rb::st.barriers++; } else if (frame > rb::load_barrier) rb::load_barrier = frame; }
// Prediction at `frame` is allowed only in a steady stretch (no loading pass / barrier / hard call within STEADY_N frames). The tag provider does not use this.
bool dissidia_rb_steady(uint32_t frame) {
    static const uint32_t grace = ENV_HOT("PSPRECOMP_ROLLBACK_GRACE") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_GRACE"))) : 0u;   // no prediction in the first frames of a fight (the intro, its loads)
    return frame >= rb::g_steady_from && frame >= grace;
}
// The same state hash of the state in memory now (a Group Battle watcher compares it with the leader's confirmed-frame hashes; it runs no rollback tracking).
uint32_t dissidia_rb_state_hash_now() { return rb::state_hash(); }
bool dissidia_rb_orb(uint32_t frame, uint64_t* o) {   // (PSPRECOMP_ORBDIG: the sphere hash of a frame record)
    for (size_t i = rb::recs.size(); i-- > 0;) if (rb::recs[i].frame == frame && rb::recs[i].done) { *o = rb::recs[i].orb; return true; }
    return false;
}
bool dissidia_rb_hash(uint32_t frame, uint32_t* h) {
    for (size_t i = rb::recs.size(); i-- > 0;) if (rb::recs[i].frame == frame && rb::recs[i].done) { *h = rb::recs[i].hash; return true; }
    auto e = rb::early.find(frame);
    if (e != rb::early.end()) { *h = e->second.hash; return true; }
    return false;
}
// The full-state hash after a frame (all tracked lines / the lines that are not foreign) and whether it is exact (every page was scanned; see "full-state hash").
bool dissidia_rb_full_hash(uint32_t frame, uint32_t* all, uint32_t* nf, bool* exact) {
    for (size_t i = rb::recs.size(); i-- > 0;) if (rb::recs[i].frame == frame && rb::recs[i].done) { *all = rb::recs[i].fh_all; *nf = rb::recs[i].fh_nf; *exact = rb::recs[i].fh_exact; return true; }
    auto e = rb::early.find(frame);
    if (e != rb::early.end()) { *all = e->second.fh_all; *nf = e->second.fh_nf; *exact = e->second.fh_exact; return true; }
    return false;
}
// The hashed values of a frame (for the log of a difference): how many were copied.
int dissidia_rb_vals(uint32_t frame, uint32_t* v, int max) {
    const std::vector<uint32_t>* src = nullptr;
    for (size_t i = rb::recs.size(); i-- > 0;) if (rb::recs[i].frame == frame && rb::recs[i].done) { src = &rb::recs[i].vals; break; }
    if (!src) { auto e = rb::early.find(frame); if (e != rb::early.end()) src = &e->second.vals; }
    if (!src) return 0;
    const int n = std::min<int>(max, static_cast<int>(src->size()));
    for (int i = 0; i < n; i++) v[i] = (*src)[i];
    return n;
}
const char* dissidia_rb_val_name(int i) { return dissidia_state_name(i); }

// The effect LCG (0x09AFB89C) is seeded per machine and drawn by cosmetic code and by the sim, so in a 1-on-1 rollback
// battle each sim task draws from its own sequence seeded from shared state. PSPRECOMP_ROLLBACK_SIMRNG=0: off.
//
// Also: the buffer-flip task FUN_0885C348's words in 0x0BD00000-0x0BE00000 are recorded per pass and rewritten after
// its re-simulation, or a list cursor overruns. PSPRECOMP_ROLLBACK_NSW=0: off.
namespace { namespace nsw {
constexpr uint32_t LO = 0x08800000u, HI = 0x0C000000u, PG = 4096u;
std::vector<std::pair<uint32_t, uint32_t>> cur;
struct T { uint32_t fn = 0; FuncPtr orig = nullptr; uint64_t calls = 0; double max_ms = 0; std::vector<uint8_t> pages; std::vector<uint32_t> list; };
std::vector<T> g_t; std::vector<uint8_t> g_full, g_pg;
bool on() { static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_NSW") && ENV_HOT("PSPRECOMP_ROLLBACK_NSW")[0] == '0'; return !off; }
bool stack_addr(uint32_t a) { return rs_stack_line((psp_off(a)) / 64u); }
template <int K> void hook(uint8_t* rdram, recomp_context* ctx) {
    T& t = g_t[K];
    // the journal engine (default) never replays these words (rollback(): `if (!g_jm) nsw::apply`, its full
    // re-simulation runs the flips itself), so its first 120 calls' full 56 MB copy + diff per task was pure cost.
    static const bool jm_old = ENV_HOT("PSPRECOMP_ROLLBACK_NSW_JM_OLD") != nullptr;
    const bool watch = on() && rb::tracking && !rb::g_resim_on && P_tt() && (jm_old || !rb::g_jm);
    if (!watch) { t.orig(rdram, ctx); return; }
    // the full 56 MB copy + diff of every 30th call cost the Deck 60-90 ms every 30 frames ([HITCH] spacing 30).
    static const bool slice_old = ENV_HOT("PSPRECOMP_ROLLBACK_NSW_SLICE_OLD") != nullptr;
    constexpr uint32_t NP = (HI - LO) / PG;
    const bool full = t.calls < 120 || (slice_old && t.calls % 30 == 0);
    const uint32_t s0 = (full || slice_old) ? 0u : static_cast<uint32_t>(NP * (t.calls % 30) / 30), s1 = (full || slice_old) ? 0u : static_cast<uint32_t>(NP * (t.calls % 30 + 1) / 30);
    t.calls++;
    const auto t0 = std::chrono::steady_clock::now();
    const uint8_t* m = g_ram + psp_off(LO);
    if (full) { g_full.assign(m, m + (HI - LO)); }
    else {
        g_pg.resize(t.list.size() * PG); for (size_t k = 0; k < t.list.size(); k++) std::memcpy(g_pg.data() + k * PG, m + t.list[k] * PG, PG);
        if (s1 > s0) g_full.assign(m + s0 * PG, m + s1 * PG);
    }
    const size_t known = t.list.size();
    t.orig(rdram, ctx);
    auto diffpage = [&](uint32_t pi, const uint8_t* b) {
        const uint8_t* n = m + pi * PG;
        if (!std::memcmp(b, n, PG)) return false;
        for (uint32_t q = 0; q < PG; q += 4) { uint32_t x, y; std::memcpy(&x, b + q, 4); std::memcpy(&y, n + q, 4); if (x != y) { const uint32_t a = LO + pi * PG + q; if (!stack_addr(a)) cur.push_back({a, y}); } }
        return true;
    };
    if (full) { for (uint32_t pi = 0; pi < (HI - LO) / PG; pi++) if (diffpage(pi, g_full.data() + pi * PG) && !t.pages[pi]) { t.pages[pi] = 1; t.list.push_back(pi); } }
    else {
        for (size_t k = 0; k < known; k++) diffpage(t.list[k], g_pg.data() + k * PG);
        for (uint32_t pi = s0; pi < s1; pi++) if (!t.pages[pi] && diffpage(pi, g_full.data() + (pi - s0) * PG)) { t.pages[pi] = 1; t.list.push_back(pi); }
    }
    if (t.calls > 120) {   // (the learning cost after the warm-up: the full diff of every 30th call was a 60-90 ms spike on the Deck; check mp_rb_tagin_guessed reads the max)
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); t.max_ms = std::max(t.max_ms, ms);
        if ((t.calls % 600) == 0) { std::fprintf(stderr, "[ROLLBACK] task %08X learning: max %.2f ms per call over the last 600 calls (%zu pages known)\n", t.fn, t.max_ms, t.list.size()); t.max_ms = 0; }
    }
}
template <int... Ks> void reg(std::integer_sequence<int, Ks...>) {
    const FuncPtr hooks[] = {hook<Ks>...};
    for (size_t k = 0; k < g_t.size() && k < sizeof...(Ks); k++) if ((g_t[k].orig = psp_dispatch_probe_lookup(g_t[k].fn))) { g_t[k].pages.assign((HI - LO) / PG, 0); psp_dispatch_register(g_t[k].fn, hooks[k]); std::fprintf(stderr, "[ROLLBACK] task %08X: its writes are replayed after re-simulated passes\n", g_t[k].fn); }
}
void install() {
    static bool done = false; if (done || !on()) return; done = true;
    const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_NSW_TASKS"); std::string sp = e ? e : "0885C348,088D15BC";
    for (size_t p = 0; p < sp.size();) { size_t c = sp.find(',', p); if (c == std::string::npos) c = sp.size(); const uint32_t f = static_cast<uint32_t>(std::strtoul(sp.substr(p, c - p).c_str(), nullptr, 16)); if (f) { T t; t.fn = f; g_t.push_back(std::move(t)); } p = c + 1; }
    if (g_t.size() > 6) g_t.resize(6);
    reg(std::make_integer_sequence<int, 6>{});
}
void apply(const std::vector<std::pair<uint32_t, uint32_t>>& v) { for (auto& [a, x] : v) w32(a, x); }
} }  // namespace nsw (anonymous)
// Diagnostic PSPRECOMP_ROLLBACK_RESIM_TRACE=1: counts of the calls the object manager makes while a pass runs (printed by resim_trace_list).
namespace rstrace {
constexpr uint32_t FN[5] = {0x088413D0u, 0x08833910u, 0x08865278u, 0x08841798u, 0x0881B878u};
FuncPtr g_orig[5] = {};
template <int K> void hook(uint8_t* rdram, recomp_context* ctx) { if (!rb::g_rs_n[K]++) rb::g_rs_first[K] = static_cast<uint32_t>(ctx->r[4]); g_orig[K](rdram, ctx); }
void install() {
    if (!ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_TRACE")) return;
    const FuncPtr hooks[5] = {hook<0>, hook<1>, hook<2>, hook<3>, hook<4>};
    for (int k = 0; k < 5; k++) if ((g_orig[k] = psp_dispatch_probe_lookup(FN[k]))) psp_dispatch_register(FN[k], hooks[k]);
}
}  // namespace rstrace

namespace simrng {
constexpr uint32_t EFF = 0x09AFB89Cu, SIM = 0x09AF84D0u;
FuncPtr g_orig[3] = {};
template <int K> void task_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool off = ENV_HOT("PSPRECOMP_ROLLBACK_SIMRNG") && ENV_HOT("PSPRECOMP_ROLLBACK_SIMRNG")[0] == '0';
    const uint32_t f = dissidia_netplay_ls_frame();
    if (off || !f || !dissidia_comm_rb_mode()) { g_orig[K](rdram, ctx); return; }
    const uint32_t saved = r32(EFF);
    uint32_t h = (r32(SIM) ^ 0x5BD1E995u) + f * 2654435761u + static_cast<uint32_t>(K + 1) * 0x85EBCA6Bu; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    w32(EFF, h);
    g_orig[K](rdram, ctx);
    w32(EFF, saved);
}
void install() {
    const FuncPtr hooks[3] = {task_hook<0>, task_hook<1>, task_hook<2>};
    int n = 0;
    for (int k = 0; k < 3; k++) if ((g_orig[k] = psp_dispatch_probe_lookup(rb::T_RESIM[k]))) { psp_dispatch_register(rb::T_RESIM[k], hooks[k]); n++; }
    std::fprintf(stderr, "[ROLLBACK] sim tasks draw their own effect-LCG sequence (%d of 3 hooked)\n", n);
}
}  // namespace simrng

// Diagnostic (PSPRECOMP_ROLLBACK_ATTR=<lo hex>-<hi hex>, e.g. 09A90000-09AA0000): which root-list task writes that
// range, in played and in re-simulated passes.
namespace attr {
uint32_t lo = 0, hi = 0; bool armed = false;
constexpr int N = 48;
FuncPtr orig[N] = {}; uint32_t fn[N] = {}; uint64_t writes[N][2] = {}, calls[N][2] = {}; int n = 0; uint64_t passes = 0;
std::vector<uint8_t> before;
uint32_t cur_task = 0;
template <int K> void hook(uint8_t* rdram, recomp_context* ctx) {
    const int r = rb::g_resim_on ? 1 : 0;
    const uint32_t outer = cur_task; cur_task = fn[K];
    struct Back { uint32_t v; ~Back() { cur_task = v; } } back{outer};
    std::memcpy(before.data(), g_ram + psp_off(lo), hi - lo);
    // PSPRECOMP_ROLLBACK_TASKDIFF=1: on the 200th-202nd played call of each task, the whole user RAM is compared around the call ([TASKDIFF] task: changed line ranges)
    static const bool td = ENV_HOT("PSPRECOMP_ROLLBACK_TASKDIFF") != nullptr;
    static std::vector<uint8_t> full;
    const bool dodiff = td && !r && calls[K][0] >= 200 && calls[K][0] < 203;
    if (dodiff) full.assign(g_ram + 0x00800000u, g_ram + 0x02000000u);
    orig[K](rdram, ctx);
    calls[K][r]++;
    if (std::memcmp(before.data(), g_ram + psp_off(lo), hi - lo)) {
        writes[K][r]++;
        if (r && ENV_HOT("PSPRECOMP_ROLLBACK_ATTR_RESIM")) { std::string o2; char b2[40]; for (uint32_t o = 0; o + 4 <= hi - lo; o += 4) { uint32_t x, y; std::memcpy(&x, before.data() + o, 4); std::memcpy(&y, g_ram + psp_off((lo + o)), 4); if (x != y) { std::snprintf(b2, sizeof b2, " %08X:%X>%X", lo + o, x, y); o2 += b2; } } std::fprintf(stderr, "[ATTRR] re-simulated task %08X (in %08X) wrote:%s\n", fn[K], cur_task, o2.c_str()); }
        // PSPRECOMP_ROLLBACK_ATTR_WORDS=1: a task that is NOT re-simulated wrote there in a played pass: the words (address: before/after), 60 such calls at most
        // (=2: the re-simulated tasks too, every word, 4000 calls at most: which task owns which field of an object)
        static const int aw = ENV_HOT("PSPRECOMP_ROLLBACK_ATTR_WORDS") ? std::atoi(ENV_HOT("PSPRECOMP_ROLLBACK_ATTR_WORDS")) : 0; static int nlog = 0;
        bool sim = false; for (uint32_t s : rb::T_RESIM) sim |= fn[K] == s;
        if (aw && !r && (!sim || aw >= 2) && nlog < (aw >= 2 ? 4000 : 60)) { nlog++; std::string out; char b[48]; int nw = 0;
            for (uint32_t o = 0; o + 4 <= hi - lo && nw < (aw >= 2 ? 4000 : 24); o += 4) { uint32_t x, y; std::memcpy(&x, before.data() + o, 4); std::memcpy(&y, g_ram + psp_off((lo + o)), 4); if (x != y) { nw++; std::snprintf(b, sizeof b, " %08X:%08X/%08X", lo + o, x, y); out += b; } }
            std::fprintf(stderr, "[ATTRW] task %08X (not re-simulated) at frame %u wrote:%s\n", fn[K], P_frame(), out.c_str()); }
    }
    if (dodiff) {
        std::string out; char b[40]; uint32_t run0 = 0, runn = 0, nl = 0;
        for (uint32_t o = 0; o < 0x01800000u; o += 64) {
            const bool d = std::memcmp(full.data() + o, g_ram + 0x00800000u + o, 64) != 0;
            if (d) { if (!runn) run0 = 0x08800000u + o; runn++; nl++; }
            if ((!d || o + 64 >= 0x01800000u) && runn) { if (out.size() < 3000) { std::snprintf(b, sizeof b, " %08X+%X", run0, runn * 64); out += b; } runn = 0; }
        }
        std::fprintf(stderr, "[TASKDIFF] task %08X call %llu: %u lines changed:%s\n", fn[K], (unsigned long long)calls[K][0], nl, out.c_str());
    }
}
template <int K> bool reg_one(uint32_t f) { if (K < N && n == K) { orig[K] = psp_dispatch_probe_lookup(f); if (orig[K]) { fn[K] = f; psp_dispatch_register(f, hook<K>); n++; } return true; } return false; }
template <int... Ks> void reg(uint32_t f, std::integer_sequence<int, Ks...>) { (reg_one<Ks>(f) || ...); }   // (one slot per function: stop at the first that takes it)
void arm() {
    if (armed) return; armed = true;
    const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_ATTR"); if (!e) return;
    std::sscanf(e, "%x-%x", &lo, &hi); if (hi <= lo || hi - lo > 0x100000u) { lo = hi = 0; return; }
    before.resize(hi - lo);
    std::fprintf(stderr, "[ATTR] task list:");
    uint32_t t = r32(ROOT_LIST + 4u);
    for (int i = 0; i < 100 && t >= 0x08800000u && t < 0x0A000000u; i++, t = r32(t + 52u)) {
        const uint32_t f = r32(t); bool sim = false; for (uint32_t s : rb::T_RESIM) sim |= f == s;
        std::fprintf(stderr, " %d:%08X(f%X%s)", i, f, r32(t + 40u), sim ? ",SIM" : "");
        bool dup = false; for (int k = 0; k < n; k++) dup |= fn[k] == f;
        if (!dup) reg(f, std::make_integer_sequence<int, N>{});
    }
    std::fprintf(stderr, "\n[ATTR] %d task functions wrapped, range %08X-%08X\n", n, lo, hi);
}
void pass_done() {
    if (!lo || ++passes % 300) return;
    std::fprintf(stderr, "[ATTR] after %llu passes, tasks that wrote %08X-%08X (played calls/writes, re-simulated calls/writes):", (unsigned long long)passes, lo, hi);
    for (int k = 0; k < n; k++) if (writes[k][0] || writes[k][1]) std::fprintf(stderr, " %08X %llu/%llu %llu/%llu;", fn[k], (unsigned long long)calls[k][0], (unsigned long long)writes[k][0], (unsigned long long)calls[k][1], (unsigned long long)writes[k][1]);
    std::fprintf(stderr, "\n");
}
}  // namespace attr
uint32_t dissidia_rb_cur_task() { return attr::cur_task; }   // diagnostic (ATTR armed): the root task function running now

// Diagnostic PSPRECOMP_ROLLBACK_FNWATCH=<hex fn>[,..] (up to 4): log every call of those guest functions (frame, played
// or re-simulated, ra, a0 / a1, root task).
//
// The GE sublist list (head 0x09AF719C, next +28) is appended to by FUN_089AD204. A rollback can leave a node linking
// to a freed block that gets reallocated, forming a loop, so after every append a link back into the list is cut.
// PSPRECOMP_ROLLBACK_DLFIX=0: off.
namespace dlfix {
FuncPtr orig = nullptr; uint64_t cuts = 0;
void hook(uint8_t* rdram, recomp_context* ctx) {
    orig(rdram, ctx);
    uint32_t seen[512]; int n = 0; uint32_t prev = 0, t = r32(0x09AF719Cu);
    while (t >= 0x08800000u && t < 0x0A000000u && n < 512) {
        bool dup = false; for (int i = 0; i < n; i++) if (seen[i] == t) { dup = true; break; }
        if (dup) { w32(prev + 28u, 0u); cuts++; static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[DLFIX] GE sublist list: node %08X linked back to %08X (after %d nodes, frame %u%s): link cut (%llu so far)\n", prev, t, n, P_frame(), rb::g_resim_on ? ", re-simulated" : "", (unsigned long long)cuts); break; }
        seen[n++] = t; prev = t; t = r32(t + 28u);
    }
}
void install() {
    if (ENV_HOT("PSPRECOMP_ROLLBACK_DLFIX") && ENV_HOT("PSPRECOMP_ROLLBACK_DLFIX")[0] == '0') return;
    if ((orig = psp_dispatch_probe_lookup(0x089AD204u))) psp_dispatch_register(0x089AD204u, hook);
}
}  // namespace dlfix
// Diagnostic PSPRECOMP_ROLLBACK_CHAINCHK=1: after the undo and after every re-simulated pass, the GE sublist list (0x09AF719C, next +28) and the allocation-record
// chains of the pools at 0x089DAEE8 (24-byte entries, head +12, next +8; FUN_089AB62C) are walked; a cycle is logged with where it was found and each node line's
// class (n normal, g GE-only foreign, i IO foreign, f learned foreign).
namespace chainchk {
using rb::LINE; using rb::foreign; using rb::fdyn; using rb::fdyn_ge; using rb::eligible; using rb::asset; using rb::PAGE_SHIFT;
inline bool gok(uint32_t a) { return (a >= 0x08800000u && a < 0x0A000000u) || (a >= 0x0C800000u && a < PSP_XHI_END) || (a >= rb::VRAM_TEX_LO && a < rb::VRAM_TEX_HI); }
bool on() { static const bool o = ENV_HOT("PSPRECOMP_ROLLBACK_CHAINCHK") != nullptr; return o; }
char cls(uint32_t a) { const uint32_t line = psp_off(a) / LINE; if (!eligible(psp_off(a) >> PAGE_SHIFT)) return 'x'; if (asset(line)) return 'a'; if (foreign[line >> 6] >> (line & 63) & 1) return 'f'; if (!(fdyn[line >> 6] >> (line & 63) & 1)) return 'n'; return (fdyn_ge[line >> 6] >> (line & 63) & 1) ? 'g' : 'i'; }
void walk(const char* what, uint32_t head, uint32_t next_off, const char* where, uint32_t frame) {
    uint32_t seen[1024]; int n = 0; uint32_t t = head;
    while (gok(t) && n < 1024) {
        for (int i = 0; i < n; i++) if (seen[i] == t) { static int nl = 0; if (nl++ < 30) { std::fprintf(stderr, "[CHAINCHK] %s: cycle %s frame %u, back to %08X after %d nodes:", what, where, frame, t, n);
            for (int k = 0; k < n && k < 40; k++) std::fprintf(stderr, " %08X%c", seen[k], cls(seen[k] + next_off)); std::fprintf(stderr, "\n"); } return; }
        seen[n++] = t; t = r32(t + next_off);
    }
}
// The watchdog: each chain with every node's line class (head word's too), the first 48 nodes.
void dump(const char* what, uint32_t head_addr, uint32_t head, uint32_t next_off) {
    if (foreign.empty()) return;
    { const uint32_t hl = psp_off(head_addr) / LINE; std::fprintf(stderr, "[WATCHDOG]   %s (head word %08X class %c/%c%u, frame now %u):", what, head_addr, cls(head_addr), rb::g_lcls.empty() ? '?' : rb::g_lcls[hl], rb::g_lfr.empty() ? 0u : rb::g_lfr[hl], P_frame()); } uint32_t t = head;
    for (int i = 0; i < 48 && gok(t); i++) { const uint32_t ln = psp_off((t + next_off)) / LINE; std::fprintf(stderr, " %08X%c/%c%u", t, cls(t + next_off), rb::g_lcls.empty() ? '?' : rb::g_lcls[ln], rb::g_lfr.empty() ? 0u : rb::g_lfr[ln]); t = r32(t + next_off); }
    std::fprintf(stderr, " | end %08X\n", t);
}
// The task pool: its record chains start at the words 0x08BFDBFC / 0x08BFDC00 (the object at 0x08BEE94C, +0x10000 -3408
// / -3404; FUN_0888204C / FUN_0888208C use the second), linked at +4.
constexpr uint32_t TASKPOOL_A = 0x08BFDBFCu, TASKPOOL_B = 0x08BFDC00u;
void hang() { dump("task pool records A (+4)", TASKPOOL_A, r32(TASKPOOL_A), 4u); dump("task pool records B (+4)", TASKPOOL_B, r32(TASKPOOL_B), 4u);
    dump("GE sublist list (+28)", 0x09AF719Cu, r32(0x09AF719Cu), 28u); for (uint32_t k = 0; k < 3; k++) { char b[64]; std::snprintf(b, sizeof b, "pool %u records (+8), hint +16 %08X", k, r32(0x089DAEE8u + 24u * k + 16u)); dump(b, 0x089DAEE8u + 24u * k + 12u, r32(0x089DAEE8u + 24u * k + 12u), 8u); } }
// PSPRECOMP_TASKPOOL_LOG=1: every root pass, the task pool ring (from TASKPOOL_A, +4) - its records in use (word +0 !=
// 0) - logged when it changes.
void taskpool() {
    static const bool on = ENV_HOT("PSPRECOMP_TASKPOOL_LOG") != nullptr;
    if (!on) return;
    static uint32_t last_used = 0xFFFFFFFFu, last_a = 0, last_b = 0; static int lines = 0;
    const uint32_t ha = r32(TASKPOOL_A), hb = r32(TASKPOOL_B);
    uint32_t n = 0, used = 0, t = ha;
    while (n < 1024 && t >= 0x08800000u && t < 0x0A000000u) { n++; if (r32(t)) used++; t = r32(t + 4u); if (t == ha) break; }
    if (used == last_used && ha == last_a && hb == last_b) return;
    if (used != last_used && lines++ < 4000)
        std::fprintf(stderr, "[TASKPOOL] frame %u phase %u%s%s: %u of %u records in use (A %08X, B %08X)\n", P_frame(), rb::battle_phase(), rb::tracking ? " tracked" : "",
                     rb::g_resim_on ? " RESIM" : "", used, n, ha, hb);
    last_used = used; last_a = ha; last_b = hb;
}
// PSPRECOMP_TASKPOOL_LOG=1 also hooks FUN_0887DA08 (frees every node of the list in a1 into the ring at TASKPOOL_B; spins for ever when the ring is full):
// each freed node is logged, and one that is in the ring already (a double free) is flagged with the frame, phase, engine state, caller and running task.
FuncPtr g_orig_taskfree = nullptr;
void taskfree_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t list = static_cast<uint32_t>(ctx->r[5]);
    static int lines = 0;
    for (uint32_t n = r32(list), k = 0; n && k < 64; n = r32(n), k++) {
        bool dup = false; uint32_t t = r32(TASKPOOL_A), c = 0;
        while (c++ < 1024 && t >= 0x08800000u && t < 0x0A000000u) { if (r32(t) == n) { dup = true; break; } t = r32(t + 4u); if (t == r32(TASKPOOL_A)) break; }
        if (dup || lines++ < 2000) {
            const bool ok = !(foreign.empty() || fdyn_ge.empty() || fdyn.empty());
            const uint32_t ll = psp_off(list) / LINE, nl = psp_off(n) / LINE;
            std::fprintf(stderr, "[TASKPOOL] %sfree node %08X (list %08X) frame %u phase %u%s%s, ra %08X, running task %08X fn %08X | list line %c/%c%u, node line %c/%c%u\n", dup ? "DOUBLE " : "", n, list, P_frame(),
                         rb::battle_phase(), rb::tracking ? " tracked" : "", rb::g_resim_on ? " RESIM" : "", static_cast<uint32_t>(ctx->r[31]), r32(0x089D69B0u), r32(r32(0x089D69B0u)),
                         ok ? cls(list) : '?', rb::g_lcls.empty() ? '?' : rb::g_lcls[ll], rb::g_lfr.empty() ? 0u : rb::g_lfr[ll], ok ? cls(n) : '?', rb::g_lcls.empty() ? '?' : rb::g_lcls[nl], rb::g_lfr.empty() ? 0u : rb::g_lfr[nl]);
        }
    }
    g_orig_taskfree(rdram, ctx);
}
// FUN_0887D68C(a0 pool, a1 obj): obj+2 is a reference count byte; at 0 the node list at obj+488 goes back to the pool
// (FUN_0887E7D0). Logged with each line's class (f foreign, i/g fdyn IO/GE, n not foreign, a asset) and how and when
// its last change was found.
FuncPtr g_orig_unref = nullptr;
void unref_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t obj = static_cast<uint32_t>(ctx->r[5]);
    static int lines = 0;
    if (lines++ < 2000) {
        auto lc = [](uint32_t a) { const uint32_t ln = psp_off(a) / LINE; static char b[4][24]; static int i = 0; char* o = b[i++ & 3];
            std::snprintf(o, 24, "%08X %c/%c%u", a & ~(LINE - 1), (foreign.empty() || fdyn_ge.empty() || fdyn.empty()) ? '?' : cls(a), rb::g_lcls.empty() ? '?' : rb::g_lcls[ln], rb::g_lfr.empty() ? 0u : rb::g_lfr[ln]); return o; };
        std::fprintf(stderr, "[TASKPOOL] unref obj %08X count %u list %08X (head %08X n %u) frame %u phase %u%s%s, ra %08X | lines: count %s, list %s\n", obj, rdram[psp_off((obj + 2))],
                     obj + 488, r32(obj + 488), r32(obj + 496), P_frame(), rb::battle_phase(), rb::tracking ? " tracked" : "", rb::g_resim_on ? " RESIM" : "", static_cast<uint32_t>(ctx->r[31]), lc(obj + 2), lc(obj + 488));
    }
    g_orig_unref(rdram, ctx);
}
// Test aid PSPRECOMP_TEST_MODEL_PAD=<bytes>: every block of model memory of 64 KB or more is that much bigger on this copy, so its models lie at other addresses than the other copy's
// (FUN_089AB4FC(pool, align, size)). Check mp_rb_resync_models.
FuncPtr g_orig_malloc = nullptr;
void malloc_hook(uint8_t* rdram, recomp_context* ctx) {
    static const uint32_t pad = static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_TEST_MODEL_PAD")));
    if (static_cast<uint32_t>(ctx->r[6]) >= 0x10000u) { static int n = 0; if (n++ < 4) std::fprintf(stderr, "[ROLLBACK] test: a model block of %u B made %u B bigger\n", static_cast<uint32_t>(ctx->r[6]), pad); ctx->r[6] += pad; }
    g_orig_malloc(rdram, ctx);
}
void install_taskfree() {
    if (ENV_HOT("PSPRECOMP_TEST_MODEL_PAD") && !g_orig_malloc && (g_orig_malloc = psp_dispatch_probe_lookup(0x089AB4FCu))) psp_dispatch_register(0x089AB4FCu, malloc_hook);
    if (!ENV_HOT("PSPRECOMP_TASKPOOL_LOG") || g_orig_taskfree) return;
    g_orig_taskfree = psp_dispatch_probe_lookup(0x0887DA08u);
    if (g_orig_taskfree) psp_dispatch_register(0x0887DA08u, taskfree_hook);
    g_orig_unref = psp_dispatch_probe_lookup(0x0887D68Cu);
    if (g_orig_unref) psp_dispatch_register(0x0887D68Cu, unref_hook);
}
void check(const char* where, uint32_t frame) {
    { char w[160]; std::snprintf(w, sizeof w, "%s frame %u", where, frame); dissidia_heapcheck_one(g_ram, w); }   // (PSPRECOMP_HEAPCHECK_ONE, hooks_models.cpp)
    if (!on() || foreign.empty() || fdyn_ge.empty()) return;
    walk("GE sublist list", r32(0x09AF719Cu), 28u, where, frame);
    walk("task pool records A", r32(TASKPOOL_A), 4u, where, frame); walk("task pool records B", r32(TASKPOOL_B), 4u, where, frame);
    for (uint32_t k = 0; k < 3; k++) { char b[32]; std::snprintf(b, sizeof b, "pool %u records", k); walk(b, r32(0x089DAEE8u + 24u * k + 12u), 8u, where, frame); }
}
}  // namespace chainchk
namespace fnwatch {
FuncPtr orig[4] = {}; uint32_t fn[4] = {}; int nlog = 0;
template <int K> void hook(uint8_t* rdram, recomp_context* ctx) {
    if (nlog < 4000) { nlog++; std::fprintf(stderr, "[FNWATCH] %08X frame %u %s ra %08X a0 %08X a1 %08X task %08X %s\n", fn[K], P_frame(), rb::g_resim_on ? "RESIM" : "played",
        static_cast<uint32_t>(ctx->r[31]), static_cast<uint32_t>(ctx->r[4]), static_cast<uint32_t>(ctx->r[5]), attr::cur_task, dissidia_fight_logic_frame() ? "logic" : "NONLOGIC"); }
    orig[K](rdram, ctx);
}
void install() {
    static bool done = false; if (done) return;
    const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_FNWATCH"); if (!e) return; done = true;
    void (*hooks[4])(uint8_t*, recomp_context*) = {hook<0>, hook<1>, hook<2>, hook<3>};
    int k = 0; for (const char* q = e; *q && k < 4;) { char* end = nullptr; const uint32_t f = static_cast<uint32_t>(std::strtoul(q, &end, 16)); if (end == q) break;
        if ((orig[k] = psp_dispatch_probe_lookup(f))) { fn[k] = f; psp_dispatch_register(f, hooks[k]); std::fprintf(stderr, "[FNWATCH] watching %08X\n", f); k++; }
        q = (*end == ',') ? end + 1 : end; }
}
}  // namespace fnwatch
namespace { namespace rb { void attr_arm() { attr::arm(); fnwatch::install(); } void attr_pass() { attr::pass_done(); } } }   // (fnwatch: battle overlay loaded by now)

// The sound task (root task FUN_088A1AE4: BGM bookkeeping next to the ATRAC ring at 0x0999E580, and 0x09B4CF80) is not
// re-simulated since it drives the HLE audio. Every line it changes in its windows is made foreign (not put back or
// hashed), or a rollback would replay a stretch of music. PSPRECOMP_ROLLBACK_SOUND_FOREIGN=0: off.
namespace soundtask {
// The sound task (FUN_088A1AE4) is never re-simulated, so every line it changes is made foreign (not undone or hashed).
// Its writes reach past the fixed windows: for its first 120 calls of a fight all user RAM is compared around the call,
// and the pages it wrote are compared from then on. PSPRECOMP_ROLLBACK_SOUND_FOREIGN=0: off.
constexpr uint32_t FN = 0x088A1AE4u, LO = 0x08800000u, HI = 0x0A000000u, PG = 0x1000u;
constexpr uint32_t WIN[2][2] = {{0x09990000u, 0x099C0000u}, {0x09B4C000u, 0x09B4E000u}};
FuncPtr orig = nullptr; std::vector<uint8_t> before; uint64_t marked = 0; uint32_t calls = 0, fight = 0;
std::vector<uint32_t> pages;   // guest page addresses to compare after the learning calls
std::unordered_set<uint32_t> page_set;
// A fighter's own struct is simulation state even where the sound task writes it (its voice / SE state at +0xD00..: a
// float counter the game advances every frame, a small state machine): made foreign, a rollback never put it back and
// the re-simulation advanced it again (tag QA VERIFY fighter
// +0xD00 exactly 2 x the re-simulated frames ahead). Lines inside any fighter (slot fighters, tag extras) are left to the undo.
bool in_fighter(uint32_t a) {
    uint32_t f[16]; int n = dissidia_tagteam_fighters(f, 14);
    const uint32_t bt = r32(0x089D6A10u);
    if (bt >= 0x08800000u && bt < 0x0A000000u) for (uint32_t side = 0; side < 2 && n < 16; side++) f[n++] = r32(bt + 56u + 4u * side);
    for (int i = 0; i < n; i++) if (f[i] >= 0x08800000u && a >= f[i] && a < f[i] + 0x1300u) return true;
    return false;
}
void mark(uint32_t a) {
    if (in_fighter(a)) { static int n = 0; if (n++ < 20 && ENV_HOT("PSPRECOMP_ROLLBACK_LOG")) std::fprintf(stderr, "[ROLLBACK] sound task line %08X is inside a fighter: left to the undo\n", a); return; }
    const uint32_t line = psp_off(a) / rb::LINE;
    // The same for every other game object: the task clears an ended voice's sound slot in its owner, and an effect
    // handle's last slot shares its line with the effect list's next pointer. Foreign, that pointer was never put back
    // again for the rest of the match. The journal sorts such a line per frame (journal_scan).
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_SNDTASK_OLD") != nullptr;
    if (!old && rb::g_jm && !rb::snd_window(line)) return;
    rb::snd_learn(line);   // (inside the sound windows: kept by LiveKeep too)
    if (!rb::is_foreign(line)) { rb::set_foreign(line); if (marked++ < 200 && ENV_HOT("PSPRECOMP_ROLLBACK_LOG")) std::fprintf(stderr, "[ROLLBACK] sound task line %08X made foreign\n", a); }
    const uint32_t pg = a & ~(PG - 1u);
    if (page_set.insert(pg).second) pages.push_back(pg);
}
// A playing sound (list *(0x09B4CF98), link +0x58) holds a pointer to its owner's volume record (+0x54 -> actor +0x510: volume, target, step, 0x089C8838,
// the actor), and the task steps the volume through it. Sounds are never undone, so one started by a frame that a rollback undid kept the record of an
// object that was never made, or was made at another address: the task wrote into whatever lies there now. In a thrown object's list link (+0x5F0) that
// was FFFFFFFF (when the word at +0x5F8 was a number), and the game walked the list for ever when the object was destroyed. After a rollback such a sound lets go of its owner, as in the
// owner's destructor (FUN_088A26F8). PSPRECOMP_ROLLBACK_SNDOWNER_OLD=1: old.
bool in_live_block(uint32_t a) {   // of the battle heap (world +8: chunks from +20 to *(+4), next +0, size +8)
    const uint32_t w = r32(0x089D4958u), h = is_ptr_word(w) ? r32(w + 8u) : 0u; if (!is_ptr_word(h)) return true;
    const uint32_t end = r32(h + 4u); if (a < h || a >= end) return true;   // (not in that heap: not judged)
    for (uint32_t p = h + 20u, n = 0; p != end && n < 100000u; n++) { if (a >= p && a < p + r32(p + 8u)) return true; const uint32_t nx = r32(p); if (nx <= p || nx > end) break; p = nx; }
    return false;
}
uint32_t g_test_link = 0, g_test_was[2];   // (the test's object: its link and the word after it, put back after the task)
void drop_dead_owners(uint8_t* rdram) {
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_SNDOWNER_OLD") != nullptr, test = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_SNDOWNER") != nullptr;
    static uint64_t seen = 0, told = 0; if (seen == rb::st.rollbacks) return;
    seen = rb::st.rollbacks;
    if (test) {   // test: as if the owners of the playing sounds had been undone and a thrown object now lay there, its link where their record was
        const uint32_t w = r32(0x089D4958u), o = is_ptr_word(w) ? r32(w + 0x24u) : 0u; int k = 0;
        if (is_ptr_word(o)) for (uint32_t s = r32(0x09B4CF98u); is_ptr_word(s) && k < 64; s = r32(s + 0x58u), k++) psp_mem_write<uint32_t>(rdram, s + 0x54u, o + 0x5F0u);
        if (k) { g_test_link = o + 0x5F0u; g_test_was[0] = r32(g_test_link); g_test_was[1] = r32(g_test_link + 8u); w32(g_test_link + 8u, 0x3F800000u); }   // (the volume step: mostly FFFFFFFF there, a number now and then, and only then the task writes)
        static int n = 0; if (k && n++ < 20) std::fprintf(stderr, "[SNDOWNER] test: frame %u: %d sounds given the link of object %08X as their owner\n", P_frame(), k, o);
    }
    if (old) return;
    int n = 0;
    for (uint32_t s = r32(0x09B4CF98u); is_ptr_word(s) && n < 64; s = r32(s + 0x58u), n++) {
        const uint32_t v = r32(s + 0x54u); if (!is_ptr_word(v)) continue;
        if (r32(v + 0xCu) == 0x089C8838u && r32(v + 0x10u) == v - 0x510u && in_live_block(v)) continue;
        psp_mem_write<uint32_t>(rdram, s + 0x54u, 0u);
        if (told++ < 40) std::fprintf(stderr, "[SNDOWNER] frame %u: sound %08X let go of %08X: its owner was undone\n", P_frame(), s, v);
    }
}
void hook(uint8_t* rdram, recomp_context* ctx) {
    if (rb::tracking && !rb::g_resim_on) drop_dead_owners(rdram);
    if (!rb::tracking || rb::g_resim_on || !rb::shadow) { orig(rdram, ctx); return; }
    if (fight != rb::g_fight_no) { fight = rb::g_fight_no; calls = 0; pages.clear(); page_set.clear(); for (auto& w : WIN) for (uint32_t a = w[0]; a < w[1]; a += PG) if (page_set.insert(a).second) pages.push_back(a); }   // (a new fight)
    const bool full = calls < 160;
    const uint32_t SL = (HI - LO) / 8u, slo = LO + (calls % 8u) * SL;
    calls++;
    if (full) before.assign(g_ram + psp_off(slo), g_ram + psp_off((slo + SL)));
    else { before.resize(pages.size() * PG); for (size_t k = 0; k < pages.size(); k++) std::memcpy(before.data() + k * PG, g_ram + psp_off(pages[k]), PG); }
    orig(rdram, ctx);
    if (g_test_link) {
        w32(g_test_link + 8u, g_test_was[1]);
        if (r32(g_test_link) != g_test_was[0]) std::fprintf(stderr, "[SNDOWNER] test: frame %u: the sound task wrote %08X over the object's link %08X\n", P_frame(), r32(g_test_link), g_test_was[0]);
        g_test_link = 0;
    }
    static const bool test = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_SNDTASK") != nullptr;   // test: as if the task ended a voice in the last sound slot of every effect handle
    if (test) if (uint32_t nh = 0, p = dissidia_fx_handles(&nh); p) for (uint32_t h = 0; h < nh; h++) mark(p + h * 0x280u + 0x240u);
    if (full) { for (uint32_t o = 0; o < SL; o += rb::LINE) if (std::memcmp(before.data() + o, g_ram + psp_off((slo + o)), rb::LINE)) mark(slo + o);
        if (calls == 160) { std::vector<uint8_t>().swap(before); if (ENV_HOT("PSPRECOMP_ROLLBACK_LOG")) std::fprintf(stderr, "[ROLLBACK] sound task: %zu pages watched after learning\n", pages.size()); } }
    else for (size_t k = 0; k < pages.size(); k++) for (uint32_t o = 0; o < PG; o += rb::LINE) if (std::memcmp(before.data() + k * PG + o, g_ram + psp_off((pages[k] + o)), rb::LINE)) mark(pages[k] + o);
}
void install() {
    if (ENV_HOT("PSPRECOMP_ROLLBACK_SOUND_FOREIGN") && ENV_HOT("PSPRECOMP_ROLLBACK_SOUND_FOREIGN")[0] == '0') return;
    if ((orig = psp_dispatch_probe_lookup(FN))) psp_dispatch_register(FN, hook);
}
}  // namespace soundtask

// The AI path walk (ovl_battle FUN_08A99CF0) follows 72-byte nodes (+84, current index +76) by `next` (s16 at node +36,
// -1 = end), writing back links (+38), with no bound, and a partial rollback can make a cycle. So the chain is walked
// here first; a cycle is logged once per fight ([PATHGUARD]) and cut. PSPRECOMP_ROLLBACK_PATHGUARD=0: off.
namespace pathguard {
constexpr uint32_t FN = 0x08A99CF0u, NODE = 72u, MAXN = 4096u;
FuncPtr orig = nullptr;
uint64_t cut = 0;
bool okp(uint32_t a, uint32_t n) { return a >= 0x08800000u && a + n <= 0x0A000000u; }
void hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]);
    if (rb::tracking && okp(obj, 136)) {
        const uint32_t arr = r32(obj + 84u), start = r32(obj + 76u);
        if (okp(arr, NODE) && start < MAXN) {
            std::unordered_set<uint32_t> seen; uint32_t i = start, prev = 0xFFFFFFFFu;
            while (seen.size() <= MAXN && okp(arr + i * NODE, NODE)) {
                if (!seen.insert(i).second) {   // node i is reached a second time: prev's link closes a cycle
                    const uint32_t la = arr + prev * NODE + 36u;
                    if (cut++ < 8) {
                        std::string lines; char b[64];
                        for (uint32_t k : seen) { const uint32_t a = arr + k * NODE, ln = psp_off(a) / rb::LINE, pg = psp_off(a) >> 12;
                            if (lines.size() < 900) { std::snprintf(b, sizeof b, " %u@%08X:%s%s", k, a, (rb::foreign[ln >> 6] >> (ln & 63) & 1) ? "F" : (rb::fdyn[ln >> 6] >> (ln & 63) & 1) ? "D" : "-", rb::is_hot[pg] ? "h" : "c"); lines += b; } }
                        const uint32_t ol = psp_off(obj) / rb::LINE;
                        std::fprintf(stderr, "[PATHGUARD] frame %u (resim %d, %llu rollbacks so far): path object %08X (line %s) nodes %08X: the chain from node %u returns to node %u after %zu nodes; link of node %u cut. Nodes (index@addr:F learned foreign / D IO-GE foreign / - undone, h hot page / c not):%s\n",
                                     P_frame(), rb::g_resim_on ? 1 : 0, static_cast<unsigned long long>(rb::st.rollbacks), obj, rb::is_foreign(ol) ? "foreign" : "undone", arr, start, i, seen.size(), prev, lines.c_str());
                    }
                    if (prev != 0xFFFFFFFFu) { g_ram[psp_off(la)] = 0xFF; g_ram[psp_off((la + 1u))] = 0xFF; }
                    break;
                }
                const uint32_t a = arr + i * NODE + 36u;
                const int16_t nx = static_cast<int16_t>(g_ram[psp_off(a)] | (g_ram[psp_off((a + 1u))] << 8));
                if (nx < 0) break;
                prev = i; i = static_cast<uint32_t>(nx);
            }
        }
    }
    orig(rdram, ctx);
}
void install() {
    if (orig || (ENV_HOT("PSPRECOMP_ROLLBACK_PATHGUARD") && ENV_HOT("PSPRECOMP_ROLLBACK_PATHGUARD")[0] == '0')) return;
    if ((orig = psp_dispatch_probe_lookup(FN))) { psp_dispatch_register(FN, hook); std::fprintf(stderr, "[PATHGUARD] AI path walk %08X guarded\n", FN); }
}
}  // namespace pathguard
namespace { namespace rb { void pathguard_install() { pathguard::install(); } } }

// Diagnostic (PSPRECOMP_ROLLBACK_AUDLINES=1): the guest memory the BGM streamer's refill callback (FUN_088637A8, sceIoReadAsync's async callback) writes, for its first 40 calls:
// a full user-RAM compare around the call, changed 64-byte line ranges printed ([AUDLINES]).
namespace audlines {
constexpr uint32_t CB = 0x088637A8u, LO = 0x08800000u, HI = 0x0A000000u;
FuncPtr orig = nullptr; std::vector<uint8_t> before; int calls = 0;
void hook(uint8_t* rdram, recomp_context* ctx) {
    if (calls >= 40) { orig(rdram, ctx); return; }
    before.assign(g_ram + psp_off(LO), g_ram + psp_off(HI));
    const uint32_t a0 = static_cast<uint32_t>(ctx->r[4]), a1 = static_cast<uint32_t>(ctx->r[5]), a2 = static_cast<uint32_t>(ctx->r[6]);
    orig(rdram, ctx);
    calls++;
    std::string out; char b[48]; uint32_t run0 = 0, runn = 0;
    for (uint32_t o = 0; o < HI - LO; o += 64) {
        const bool d = std::memcmp(before.data() + o, g_ram + psp_off((LO + o)), 64) != 0;
        if (d) { if (!runn) run0 = LO + o; runn++; }
        if ((!d || o + 64 >= HI - LO) && runn) { std::snprintf(b, sizeof b, " %08X+%X", run0, runn * 64); out += b; runn = 0; }
    }
    std::fprintf(stderr, "[AUDLINES] refill callback call %d (a0 %08X a1 %08X a2 %08X, frame %u, resim %d): changed%s\n", calls, a0, a1, a2, P_frame(), rb::g_resim_on ? 1 : 0, out.c_str());
}
void install() {
    if (!ENV_HOT("PSPRECOMP_ROLLBACK_AUDLINES")) return;
    if ((orig = psp_dispatch_probe_lookup(CB))) { psp_dispatch_register(CB, hook); std::fprintf(stderr, "[AUDLINES] refill callback %08X wrapped\n", CB); }
}
}  // namespace audlines

void dissidia_rollback_install(uint8_t* rdram) {
    g_ram = rdram;
    if (!rb::gestale_old()) { ::g_ge_stale_line = rb::ge_stale_line; ::g_ge_stale_test = rb::gstale_test; }   // (stale GE-list lines, see g_gstale; the test op: psp_ge.cpp PSPRECOMP_GE_STALE_SELFTEST)
    const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_PROBE");
    g_probe = e ? std::atoi(e) : 0;
    // PSPRECOMP_ROLLBACK=1 (1v1) or PSPRECOMP_TTROLLBACK=1 (tag) turns it on; the settings set both from the Rollback
    // netcode row at start-up; the settings loader runs at every start, so a harness copy without net_rollback in its
    // settings.ini gets the 1-on-1 default.
    const char* ttr = ENV_HOT("PSPRECOMP_TTROLLBACK");
    const bool engine = ((e = std::getenv("PSPRECOMP_ROLLBACK")) && e[0] != '0') || (ttr && ttr[0] != '0');
    if (g_probe < 1 && !engine) return;
    if (g_probe < 1) {
        g_orig_pump = psp_dispatch_probe_lookup(RUNNER);   // framerate.cpp's task_run_hook (30 Hz logic's drawn-only filter) over the native runner (hooks_main.cpp order)
        if (!g_orig_pump) { std::fprintf(stderr, "[ROLLBACK] task runner not found\n"); return; }
        psp_dispatch_register(RUNNER, rb::root_hook);
        chainchk::install_taskfree();
        simrng::install();
        rstrace::install();
        nsw::install();
        dlfix::install();
        audlines::install();
        soundtask::install();
        std::fprintf(stderr, "[ROLLBACK] rollback netcode on (max %s frames ahead)\n", ENV_HOT("PSPRECOMP_ROLLBACK_MAX") ? ENV_HOT("PSPRECOMP_ROLLBACK_MAX") : "8");
        return;
    }
    g_orig_pump = psp_dispatch_probe_lookup(RUNNER);
    if (!g_orig_pump) { std::fprintf(stderr, "[ROLLBACK] frame loop not found\n"); return; }
    psp_dispatch_register(RUNNER, g_probe == 3 ? probe3 : pump_probe);
    std::fprintf(stderr, "[ROLLBACK] probe %d on\n", g_probe);
}

// framerate.cpp: the battle age of a 1v1 with rollback goes on through a cut-in. battle_running() ends 60 display ticks
// after the last fighter step, on another frame on each machine, and the age restarted there, while a re-simulated frame
// of the cut-in counted on: lockhold's L hold saw two different clocks for one frame.
bool dissidia_rb_age_runs() {
    static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_AGEHOLD_OLD") != nullptr;
    return !old && !dissidia_ttrb_mode() && dissidia_comm_rb_mode() && rb::fight_phase();
}
