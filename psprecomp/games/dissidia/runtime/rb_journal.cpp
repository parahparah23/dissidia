// Write journal for the rollback netcode: who writes which guest memory, exactly.
//
// recomp.h marks every guest store (and the HLE / native-hook writes, gw.h) in the line map of the writing thread (psp_wmap,
// one byte per 64-byte line). This file
//   1. runs the engine's task lists with a native copy of the task runner FUN_0888245C, so the game thread's map can be
//      switched per task (the writer of a line is the innermost task function that ran when it was stored), and
//   2. the census (PSPRECOMP_RB_CENSUS=<file>): during a fight every writer (task function x pass kind, the game thread
//      outside tasks, other threads, file reads) gets its own map; after each root pass the maps are folded into one
//      writer mask per line. The report (stderr summary + <file>.csv/.bin) says which memory each task writes and which
//      lines have more than one writer: the facts the rollback engine's ownership rules are built from
//      (docs/multiplayer.md "Rollback: the write journal").
//   PSPRECOMP_RB_CENSUS_VERIFY=<n>: every n root passes compare the tracked RAM with a shadow copy; a changed line that
//      no writer marked is an UNMARKED write (a native write that bypasses the journal): counted and listed by page.
//
// The runner is a line-for-line copy of the decompile (tasks.md, flow.md "The task scheduler"): node +0 function,
// +40 flags, +52 next, +68/+72 the pass mask / value (the task may change them), list +4 head, +16 running, +20 next
// to run, *(0x089D69B0) the running task. PSPRECOMP_RB_NATIVE_RUNNER=0: the recompiled runner (no per-task maps).
#include "psp_game_module.h"
#include "psp_runtime.h"
#include "psp_memory.h"
#include "recomp.h"
#include "hle/psp_hle.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

bool dissidia_fight_on();            // framerate.cpp
bool dissidia_rb_fight_on();         // rollback.cpp: the fight as the engine sees it
bool dissidia_fight_logic_frame();   // framerate.cpp

namespace rbj {
uint8_t* g_ram = nullptr;
constexpr uint32_t RUNNER = 0x0888245Cu, ROOT_LIST = 0x08C13B40u, CUR_TASK = 0x089D69B0u, DEFAULT_TASK = 0x088828BCu;
FuncPtr g_orig_runner = nullptr;

inline uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + (a & 0x07FFFFFFu), 4); return v; }
inline void w32(uint32_t a, uint32_t v) { psp_mem_write<uint32_t>(g_ram, a, v); }   // marked: the runner's own bookkeeping belongs to its caller's writer

// ---- writer maps (the census) ----
// Pass kind of the root pass now running: L = a gameplay frame of a fight, D = a drawn-only frame (30 Hz logic above 30 fps), X = anything else.
enum : uint8_t { K_X = 0, K_L = 1, K_D = 2 };
const char* const k_kind = "XLD";
uint8_t g_kind = K_X;
bool g_census = false;
std::string g_census_out;
constexpr int MAXW = 511;   // writer ids 0..510; 511 = the overflow writer
constexpr int MW = 8;       // mask words
enum : int { W_OTHER = 0, W_IO = 1, W_OUT_L = 2, W_OUT_D = 3, W_OUT_X = 4, W_FIRST_TASK = 5 };
struct Writer { uint32_t fn; uint8_t kind; uint64_t lines_total = 0; uint32_t calls = 0; uint32_t parent = 0; uint64_t dchg = 0; uint64_t ns = 0; };
uint32_t g_root_task = 0;   // the root-list task running now (the parent of nested tasks)
std::vector<Writer> g_writers;
std::vector<uint8_t*> g_maps;                       // per writer id
std::unordered_map<uint64_t, int> g_wid;            // (fn << 8 | kind) -> id
struct Mask { uint64_t w[MW] = {}; bool any() const { uint64_t o = 0; for (uint64_t x : w) o |= x; return o != 0; } bool has(size_t i) const { return w[i >> 6] >> (i & 63) & 1; } int count() const { int c = 0; for (uint64_t x : w) c += __builtin_popcountll(x); return c; } };
std::vector<uint8_t> g_used;   // per writer: its map was selected since the last fold
std::vector<Mask> g_mask;                           // per line of the tracked span: writer bits
std::vector<uint32_t> g_tmp;
std::vector<uint8_t> g_lw;          // per line: a gameplay-pass task wrote it
std::vector<uint32_t> g_lw_list;
uint64_t g_passes = 0;
// tracked span: user RAM and the model pool (the same ranges rollback.cpp tracks)
constexpr uint32_t SPAN_LO = 0x00800000u, SPAN_HI = 0x06780000u;
inline bool tracked(uint32_t off) { return (off >= 0x00800000u && off < 0x03E00000u) || (off >= 0x04800000u && off < 0x06780000u); }

uint8_t* new_map() { auto* m = static_cast<uint8_t*>(std::calloc(PSP_WMAP_BYTES, 1)); return m; }
int writer_for(uint32_t fn, uint8_t kind) {
    const uint64_t key = (static_cast<uint64_t>(fn) << 8) | kind;
    auto it = g_wid.find(key);
    if (it != g_wid.end()) return it->second;
    int id = static_cast<int>(g_writers.size());
    if (id >= MAXW) id = MAXW;   // overflow: all further writers share id 63
    if (id == static_cast<int>(g_writers.size())) { g_writers.push_back({fn, kind}); g_writers.back().parent = g_root_task; g_maps.push_back(new_map()); g_used.push_back(1); }
    g_wid[key] = id;
    return id;
}
uint8_t* map_of(int id) { return g_maps[static_cast<size_t>(std::min(id, static_cast<int>(g_maps.size()) - 1))]; }

// ---- verify (unmarked writes) ----
int g_verify_every = 0;
std::vector<uint8_t> g_shadow;      // the tracked span as of the last verify
std::vector<uint8_t> g_seen;        // per line: some writer marked it since the last verify
uint64_t g_unmarked = 0, g_verifies = 0;
std::unordered_map<uint32_t, uint32_t> g_unmarked_pages;   // page -> lines

void fold() {
    // all maps -> g_mask (and g_seen); clears them
    for (size_t id = 0; id < g_maps.size(); id++) {
        if (id > W_IO && !g_used[id]) continue;
        g_used[id] = 0;
        g_tmp.clear();
        const bool shared = id == W_OTHER || id == W_IO;
        psp_wmap_take(g_maps[id], SPAN_LO, SPAN_HI, &g_tmp, shared);
        const uint64_t bit = 1ull << (id & 63); const size_t half = id >> 6;
        uint64_t n = 0;
        for (uint32_t l : g_tmp) {
            const uint32_t off = l << 6;
            if (!tracked(off)) continue;
            const uint32_t i = (off - SPAN_LO) >> 6;
            g_mask[i].w[half] |= bit; n++;
            if (!g_seen.empty()) g_seen[i] = 1;
        }
        g_writers[id].lines_total += n;
        if (g_writers[id].kind == K_L && id >= W_FIRST_TASK)
            for (uint32_t l : g_tmp) { const uint32_t off = l << 6; if (!tracked(off)) continue; const uint32_t i = (off - SPAN_LO) >> 6; if (!g_lw[i]) { g_lw[i] = 1; g_lw_list.push_back(i); } }
    }
}

// ---- D check: do drawn-only passes change the values of lines that gameplay tasks write? ----
bool g_dcheck = false;
std::vector<uint8_t> g_dsnap;
uint64_t g_dchg_unowned = 0, g_dchg_lines = 0, g_dpasses = 0;
std::map<uint64_t, uint32_t> g_dpairs;   // (line << 16 | writer) -> drawn-only passes in which that writer changed that gameplay line
void dcheck_begin() {
    g_dsnap.resize(g_lw_list.size() * 64);
    for (size_t k = 0; k < g_lw_list.size(); k++) std::memcpy(&g_dsnap[k * 64], g_ram + SPAN_LO + (static_cast<uint32_t>(g_lw_list[k]) << 6), 64);
}
void dcheck_end() {
    g_dpasses++;
    const size_t n = g_dsnap.size() / 64;
    for (size_t k = 0; k < n; k++) {
        const uint32_t i = g_lw_list[k];
        if (std::memcmp(&g_dsnap[k * 64], g_ram + SPAN_LO + (i << 6), 64) == 0) continue;
        g_dchg_lines++;
        const uint32_t l = (SPAN_LO >> 6) + i;
        bool owned = false;
        for (size_t id = 0; id < g_maps.size(); id++) if (g_used[id] && g_maps[id][l] && id != W_OTHER && id != W_IO) { g_writers[id].dchg++; owned = true; g_dpairs[(static_cast<uint64_t>(i) << 16) | id]++; }
        if (!owned) g_dchg_unowned++;
    }
}

void verify() {
    if (g_shadow.empty()) { g_shadow.assign(g_ram + SPAN_LO, g_ram + SPAN_HI); g_seen.assign((SPAN_HI - SPAN_LO) >> 6, 0); return; }
    g_verifies++;
    for (uint32_t off = SPAN_LO; off < SPAN_HI; off += 4096) {
        if (!tracked(off)) continue;
        uint8_t* live = g_ram + off; uint8_t* sh = g_shadow.data() + (off - SPAN_LO);
        if (std::memcmp(live, sh, 4096) == 0) { for (uint32_t k = 0; k < 64; k++) g_seen[((off - SPAN_LO) >> 6) + k] = 0; continue; }
        for (uint32_t k = 0; k < 64; k++) {
            const uint32_t i = ((off - SPAN_LO) >> 6) + k;
            if (std::memcmp(live + k * 64, sh + k * 64, 64) != 0 && !g_seen[i]) { g_unmarked++; g_unmarked_pages[off >> 12]++; }
            g_seen[i] = 0;
        }
        std::memcpy(sh, live, 4096);
    }
}

void report(const char* why) {
    if (g_writers.empty()) return;
    std::fprintf(stderr, "[RBJ] census (%s) after %llu root passes: %zu writers\n", why, (unsigned long long)g_passes, g_writers.size());
    // per writer: lines ever written; shared with which others
    std::vector<uint64_t> own(g_writers.size(), 0), multi(g_writers.size(), 0);
    std::vector<std::vector<uint64_t>> pair(g_writers.size(), std::vector<uint64_t>(g_writers.size(), 0));
    for (const Mask& m : g_mask) {
        if (!m.any()) continue;
        const bool one = m.count() == 1;
        for (size_t a = 0; a < g_writers.size(); a++) {
            if (!m.has(a)) continue;
            own[a]++;
            if (!one) { multi[a]++; for (size_t b = a + 1; b < g_writers.size(); b++) if (m.has(b)) pair[a][b]++; }
        }
    }
    auto name = [](size_t id) {
        static char b[64];
        if (id == W_OTHER) return "other-threads"; if (id == W_IO) return "file-reads";
        if (id == W_OUT_L) return "game-thread-outside-tasks/L"; if (id == W_OUT_D) return "game-thread-outside-tasks/D"; if (id == W_OUT_X) return "game-thread-outside-tasks/X";
        std::snprintf(b, sizeof b, "task %08X/%c", g_writers[id].fn, k_kind[g_writers[id].kind]); return static_cast<const char*>(b);
    };
    for (size_t a = 0; a < g_writers.size(); a++)
        std::fprintf(stderr, "[RBJ]   w%-2zu %-30s lines %7llu (shared %6llu) marks %9llu calls %u\n", a, name(a), (unsigned long long)own[a], (unsigned long long)multi[a],
                     (unsigned long long)g_writers[a].lines_total, g_writers[a].calls);
    {   // the 40 largest overlaps (all of them: <file>.bin)
        std::vector<std::tuple<uint64_t, size_t, size_t>> pv;
        for (size_t a = 0; a < g_writers.size(); a++) for (size_t b = a + 1; b < g_writers.size(); b++) if (pair[a][b]) pv.emplace_back(pair[a][b], a, b);
        std::sort(pv.rbegin(), pv.rend());
        for (size_t k = 0; k < pv.size() && k < 40; k++) { auto [c, a, b] = pv[k]; std::string na = name(a); std::fprintf(stderr, "[RBJ]   shared w%zu %s x w%zu %s: %llu lines\n", a, na.c_str(), b, name(b), (unsigned long long)c); }
    }
    if (g_dcheck) {
        std::fprintf(stderr, "[RBJ] dcheck: %llu drawn-only passes, %llu changed gameplay lines (%llu with no game-thread writer)\n", (unsigned long long)g_dpasses, (unsigned long long)g_dchg_lines, (unsigned long long)g_dchg_unowned);
        for (size_t a = 0; a < g_writers.size(); a++) if (g_writers[a].dchg) std::fprintf(stderr, "[RBJ]   dchg %-30s %llu\n", name(a), (unsigned long long)g_writers[a].dchg);
    }
    if (g_verify_every) {
        std::fprintf(stderr, "[RBJ] verify: %llu compares, %llu UNMARKED line changes in %zu pages\n", (unsigned long long)g_verifies, (unsigned long long)g_unmarked, g_unmarked_pages.size());
        std::vector<std::pair<uint32_t, uint32_t>> v(g_unmarked_pages.begin(), g_unmarked_pages.end());
        std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second > y.second; });
        for (size_t i = 0; i < v.size() && i < 24; i++) std::fprintf(stderr, "[RBJ]   unmarked page %08X: %u\n", 0x08000000u + (v[i].first << 12), v[i].second);
    }
    if (!g_census_out.empty()) {
        if (FILE* f = std::fopen((g_census_out + ".csv").c_str(), "w")) {
            std::fprintf(f, "id,fn,kind,lines,shared,marks,calls,parent,dchg,ns\n");
            for (size_t a = 0; a < g_writers.size(); a++) std::fprintf(f, "%zu,%08X,%c,%llu,%llu,%llu,%u,%08X,%llu,%llu\n", a, g_writers[a].fn, k_kind[g_writers[a].kind],
                                                                       (unsigned long long)own[a], (unsigned long long)multi[a], (unsigned long long)g_writers[a].lines_total, g_writers[a].calls, g_writers[a].parent, (unsigned long long)g_writers[a].dchg, (unsigned long long)g_writers[a].ns);
            std::fclose(f);
        }
        if (g_dcheck) if (FILE* f = std::fopen((g_census_out + ".dchg").c_str(), "w")) {   // guest line, writer, kind, drawn-only passes it changed the line in
            for (auto& [k, n] : g_dpairs) { const size_t id = k & 0xFFFF; std::fprintf(f, "%08X %08X %c %u\n", 0x08000000u + SPAN_LO + static_cast<uint32_t>((k >> 16) << 6), g_writers[id].fn, k_kind[g_writers[id].kind], n); }
            std::fclose(f);
        }
        if (FILE* f = std::fopen((g_census_out + ".bin").c_str(), "wb")) {   // (guest address of the line, writer mask) for every written line
            for (size_t i = 0; i < g_mask.size(); i++) if (g_mask[i].any()) { const uint32_t a = 0x08000000u + SPAN_LO + static_cast<uint32_t>(i << 6); std::fwrite(&a, 4, 1, f); std::fwrite(g_mask[i].w, 8, MW, f); }
            std::fclose(f);
        }
    }
}

bool g_was_fight = false;
uint32_t battle_phase() { const uint32_t bs = r32(0x089D6A10u); return (bs >= 0x08800000u && bs < 0x0A000000u) ? r32(bs + 72) : 0xFFFFu; }
void census_root_begin() {
    // the fight proper (battle phase 3: intro, banters and loads are over), as the rollback engine tracks it
    const bool fight = dissidia_rb_fight_on() && battle_phase() == 3;   // (10 Dec: rollback.cpp rb_fight_on: a cut-in that stops the fighters' steps does not end the fight)
    if (fight && !g_was_fight) {   // a fight starts: fresh tables
        for (uint8_t* m : g_maps) std::memset(m, 0, PSP_WMAP_BYTES);
        std::memset(psp_wmap_other, 0, PSP_WMAP_BYTES); std::memset(psp_wmap_io, 0, PSP_WMAP_BYTES);
        std::fill(g_mask.begin(), g_mask.end(), Mask{});
        for (auto& w : g_writers) { w.lines_total = 0; w.calls = 0; w.dchg = 0; w.ns = 0; }
        std::fill(g_lw.begin(), g_lw.end(), 0); g_lw_list.clear(); g_dpairs.clear(); g_dchg_unowned = g_dchg_lines = g_dpasses = 0;
        g_shadow.clear(); g_seen.clear(); g_unmarked = 0; g_verifies = 0; g_unmarked_pages.clear(); g_passes = 0;
        std::fprintf(stderr, "[RBJ] fight starts: census on\n");
    }
    if (!fight && g_was_fight) report("fight over");
    g_was_fight = fight;
    g_kind = !fight ? K_X : (dissidia_fight_logic_frame() ? K_L : K_D);
    if (g_dcheck && g_kind == K_D) dcheck_begin();
}
void census_root_end() {
    if (!g_was_fight) return;
    // the shared maps are the global ones; copy their content into writer 0 / 1 maps by folding them directly
    g_tmp.clear(); psp_wmap_take(psp_wmap_other, SPAN_LO, SPAN_HI, &g_tmp, true);
    for (uint32_t l : g_tmp) psp_wmap_mark_line(g_maps[W_OTHER], l);
    g_tmp.clear(); psp_wmap_take(psp_wmap_io, SPAN_LO, SPAN_HI, &g_tmp, true);
    for (uint32_t l : g_tmp) psp_wmap_mark_line(g_maps[W_IO], l);
    if (g_dcheck && g_kind == K_D) dcheck_end();
    fold();
    g_passes++;
    if (g_verify_every && g_passes % static_cast<uint64_t>(g_verify_every) == 0) verify();
    if (g_passes % 300 == 0) report("periodic");
}

}  // namespace rbj (reopened below)
bool dissidia_l30_skip_task(uint32_t fn);   // framerate.cpp
namespace rbj {
// ---- journal mode (the rollback engine, PSPRECOMP_ROLLBACK_JOURNAL): the game thread's writes go to g_jmap (state the rollback
// undoes and re-simulates), the live tasks' (the sound streamer: it runs next to the async file reads into its ring) to g_lmap ----
bool g_journal = false;
uint8_t* g_jmap = nullptr;
uint8_t* g_lmap = nullptr;
// The battle scene's draw-only tasks (10 Dec): the tasks of the scene list (root task FUN_08865278) that run while paused (flags & 4), but not the ones
// 30 Hz logic leaves out of drawn-only frames because they change gameplay (framerate.cpp l30_skip_list). Their lines are game-thread state like the
// rest (undone, re-simulated), and also presentation: a resync never patches them (a patched effect record made the scene task loop for 5 s).
uint8_t* g_dmap = nullptr;
// The root tasks a re-simulation never runs (their memory is live): the sound task FUN_088A1AE4 (BGM streaming / mixing bookkeeping next to the async
// reads into its ring) and the frame end FUN_08883EE8 (-> FUN_08883F9C: GU finish / sync, buffer swap, vblank wait; 55 % of a pass's time is its waiting).
// the game's network manager FUN_0890E794 (NETWORK_MANAGER__Update: the lobby / pad-link packets of this machine; re-run, it moved the remote stream
// and the re-simulated frames differed with unchanged pads: 6 VERIFY mismatches per 90 s, 0 without it).
// Census and forced-rollback runs 9-10 Dec (docs/multiplayer.md "the write journal").
constexpr uint32_t LIVE_TASKS[] = {0x088A1AE4u, 0x08883EE8u, 0x0890E794u};
bool live_task(uint32_t fn) { for (uint32_t f : LIVE_TASKS) if (f == fn) return true; return false; }
// ---- the native runner ----
int g_depth = 0;
void native_runner(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t list = static_cast<uint32_t>(ctx->r[4]);
    uint32_t mask = static_cast<uint32_t>(ctx->r[5]), value = static_cast<uint32_t>(ctx->r[6]);
    const bool root = list == ROOT_LIST && mask == 1 && value == 1 && g_depth == 0;
    // callee-saved registers as the recompiled runner keeps them (it saves s0-s5 and ra on its guest stack)
    int32_t saved[8]; for (int i = 0; i < 6; i++) saved[i] = ctx->r[16 + i]; saved[6] = ctx->r[31]; saved[7] = ctx->r[29];
    if (g_journal && g_depth == 0 && psp_wmap_get() != g_lmap) psp_wmap_set(g_jmap);
    uint8_t* const outer_map = psp_wmap_get();
    if (root && g_census) { census_root_begin(); if (g_was_fight) { const int o = g_kind == K_L ? W_OUT_L : g_kind == K_D ? W_OUT_D : W_OUT_X; g_used[o] = 1; psp_wmap_set(g_maps[o]); } else psp_wmap_set(nullptr); }
    g_depth++;
    auto next_match = [&](uint32_t n) {
        do {
            n = n ? r32(n + 52u) : r32(list + 4u);
            if (--ctx->preempt_budget <= 0) sched_preempt(ctx);
        } while (n && (r32(n + 40u) & mask) != value);
        return n;
    };
    uint32_t node = next_match(0);
    while (node) {
        w32(list + 20u, next_match(node));
        const uint32_t prev = r32(CUR_TASK);
        w32(CUR_TASK, node); w32(list + 16u, node);
        const uint32_t fn = r32(node);
        if (fn == 0) {
            ctx->r[4] = static_cast<int32_t>(list); ctx->r[5] = static_cast<int32_t>(node);
            RECOMP_LOOKUP(DEFAULT_TASK)(rdram, ctx);
        } else {
            w32(node + 68u, mask); w32(node + 72u, value);
            ctx->r[4] = static_cast<int32_t>(node);
            uint8_t* const before = psp_wmap_get();
            if (root) g_root_task = fn;
            if (g_census && g_was_fight) { const int id = writer_for(fn, g_kind); g_writers[static_cast<size_t>(id)].calls++; g_used[static_cast<size_t>(id)] = 1; psp_wmap_set(map_of(id)); }
            else if (g_journal && live_task(fn)) psp_wmap_set(g_lmap);
            else if (g_journal && g_depth >= 2 && g_root_task == 0x08865278u && (r32(node + 40u) & 4u) && !dissidia_l30_skip_task(fn)) psp_wmap_set(g_dmap);
            const bool timed = g_census && g_was_fight && g_depth == 1;
            const auto t0 = timed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            RECOMP_LOOKUP(fn)(rdram, ctx);
            if (timed) g_writers[static_cast<size_t>(writer_for(fn, g_kind))].ns += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            psp_wmap_set(before);
            mask = r32(node + 68u); value = r32(node + 72u);
        }
        w32(CUR_TASK, prev); w32(list + 16u, 0);
        node = r32(list + 20u);
        if (node && (r32(node + 40u) & mask) != value) { node = next_match(node); w32(list + 20u, node); }
    }
    g_depth--;
    if (root && g_census) census_root_end();
    psp_wmap_set(outer_map == psp_wmap_other ? nullptr : outer_map);
    for (int i = 0; i < 6; i++) ctx->r[16 + i] = saved[i];
    ctx->r[31] = saved[6]; ctx->r[29] = saved[7];
}
bool g_native = false;

}  // namespace rbj

// The runner rollback.cpp calls for every task list (its own hook sits on RUNNER and passes the lists it does not handle here).
FuncPtr dissidia_rbj_runner() { return rbj::g_native ? rbj::native_runner : rbj::g_orig_runner; }
bool dissidia_rbj_census() { return rbj::g_census; }
bool dissidia_rbj_live_task(uint32_t fn) { return rbj::live_task(fn); }
// Journal mode on / off (the rollback engine while it tracks a fight). Needs the native runner; false = not available (census on, runner off).
bool dissidia_rbj_journal(bool on) {
    using namespace rbj;
    if (!g_native || g_census) return false;
    if (on && !g_jmap) { g_jmap = new_map(); g_lmap = new_map(); g_dmap = new_map(); }
    if (on && !g_journal) {   // a fresh start: nothing older counts
        std::vector<uint32_t> t; psp_wmap_take(g_jmap, 0, PSP_MEM_SIZE, &t, false); t.clear(); psp_wmap_take(g_lmap, 0, PSP_MEM_SIZE, &t, false); t.clear(); psp_wmap_take(g_dmap, 0, PSP_MEM_SIZE, &t, false);
        // ... the other threads' and the file reads' maps too (11 Dec): they are global, and kept everything written since the last fight, the battle's
        // loading included. The first take of the fight handed those lines over as written live in this fight: the heap the load had read files into,
        // where the battle's objects (the text system's, next to the BGM streamer) live by then, became live / sound memory, never undone. The shadow
        // is a full copy taken at the tracker's start, so nothing older is needed.
        t.clear(); psp_wmap_take(psp_wmap_other, 0, PSP_MEM_SIZE, &t, true); t.clear(); psp_wmap_take(psp_wmap_io, 0, PSP_MEM_SIZE, &t, true);
    }
    if (!on && g_journal && (psp_wmap_get() == g_jmap || psp_wmap_get() == g_dmap)) psp_wmap_set(nullptr);   // (called on the game thread)
    g_journal = on;
    return true;
}
// The lines written since the last call, in [lo, hi): game = the game thread's (state; the live tasks' excluded),
// Called on the game thread between passes. Line numbers are offset >> 6, ascending in each vector.
// task = the live tasks' (game thread), live = other threads' and file reads' (asynchronous writers), draw = the scene's draw-only tasks' (also in game).
// (render thread, rollback.cpp ge_stale_line) a writer marked the line since the journal's last take: it holds bytes the current pass wrote
bool dissidia_rbj_line_marked(uint32_t line) {
    using namespace rbj;
    if (!g_jmap || line >= PSP_WMAP_LINES) return false;
    return (g_jmap[line] | g_dmap[line] | g_lmap[line] | psp_wmap_other[line]) != 0;
}
void dissidia_rbj_take(uint32_t lo, uint32_t hi, std::vector<uint32_t>* game, std::vector<uint32_t>* task, std::vector<uint32_t>* live, std::vector<uint32_t>* draw) {
    using namespace rbj;
    game->clear(); task->clear(); live->clear(); draw->clear();
    if (!g_journal) return;
    psp_wmap_take(g_jmap, lo, hi, game, false);
    psp_wmap_take(g_dmap, lo, hi, draw, false);
    if (!draw->empty()) { const size_t n = game->size(); game->insert(game->end(), draw->begin(), draw->end()); std::inplace_merge(game->begin(), game->begin() + n, game->end()); game->erase(std::unique(game->begin(), game->end()), game->end()); }
    psp_wmap_take(g_lmap, lo, hi, task, false);
    psp_wmap_take(psp_wmap_other, lo, hi, live, true);
    psp_wmap_take(psp_wmap_io, lo, hi, live, true);
    std::sort(live->begin(), live->end()); live->erase(std::unique(live->begin(), live->end()), live->end());
}

// hooks_main.cpp calls it before framerate.cpp and rollback.cpp install their runner hooks: they wrap the native runner.
void dissidia_rbj_install(uint8_t* rdram) {
    using namespace rbj;
    g_ram = rdram;
    g_orig_runner = psp_dispatch_probe_lookup(RUNNER);
    const char* c = std::getenv("PSPRECOMP_RB_CENSUS");
    g_census = c && c[0] && c[0] != '0';
    if (g_census && std::strcmp(c, "1") != 0) g_census_out = c;
    const char* nr = std::getenv("PSPRECOMP_RB_NATIVE_RUNNER");
    g_native = g_orig_runner && !(nr && nr[0] == '0');   // (default on: the rollback engine's journal needs it)
    if (const char* v = std::getenv("PSPRECOMP_RB_CENSUS_VERIFY")) g_verify_every = std::atoi(v);
    if (g_census) {
        g_mask.assign((SPAN_HI - SPAN_LO) >> 6, Mask{}); g_lw.assign((SPAN_HI - SPAN_LO) >> 6, 0);
        if (const char* d = std::getenv("PSPRECOMP_RB_CENSUS_DCHECK")) g_dcheck = d[0] == '1';
        for (int id : {W_OTHER, W_IO, W_OUT_L, W_OUT_D, W_OUT_X}) { g_writers.push_back({0u, static_cast<uint8_t>(id == W_OUT_L ? K_L : id == W_OUT_D ? K_D : K_X)}); g_maps.push_back(new_map()); g_used.push_back(1); }
        std::fprintf(stderr, "[RBJ] write census on (out %s, verify every %d passes)\n", g_census_out.empty() ? "-" : g_census_out.c_str(), g_verify_every);
    }
    if (g_native) psp_dispatch_register(RUNNER, native_runner);
}
