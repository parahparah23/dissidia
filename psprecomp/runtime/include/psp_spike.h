#pragma once
// Always-on game-thread SPIKE logger: every frame longer than PSPRECOMP_SPIKE_MS (default 100, 0 = off) logs ONE
// "[SPIKE]" line with total ms, phase breakdown, counts and host PCs sampled by a watchdog (Linux only;
// tools/spike_symbolize.sh symbolizes them). Hot path: scopes add TSC ticks to a per-frame struct, game thread only; no
// locks or allocation.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__linux__) && !defined(__ANDROID__)
#define PSP_SPIKE_SAMPLER 1
#endif

namespace psp_spike {

enum Ph { P_GE = 0, P_PRESENT, P_PRIM, P_VTX, P_TEX, P_TEXPACK, P_PIPE, P_RTCAP, P_RTPERSIST, P_FX, P_IP, P_HUD, P_RQLOCK, P_N };
inline const char* const kPhName[P_N] = {"ge_list", "present", "prim", "vtx_decode", "tex_bind", "texpack_load", "pipeline", "rt_capture", "rt_persist",
                                         "fx_track", "ip_apply", "menu_hud", "rq_lock"};
constexpr int kHleSlots = 512;   // = HLE_TRACE_MAX_SLOTS (psp_hle_dispatch.cpp)

inline uint64_t ticks() {
#if defined(__x86_64__) || defined(__i386__)
    uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo;
#elif defined(__aarch64__)
    uint64_t v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); return v;
#else
    return (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count();
#endif
}
inline uint64_t mono_ns() { return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Frame {
    uint64_t tk[P_N]; uint32_t cnt[P_N];
    uint32_t lists, prims, draws;
    uint64_t hle_tk[kHleSlots]; uint32_t hle_cnt[kHleSlots];
};
inline Frame g_f;                       // game thread only
inline thread_local bool tl_game = false;   // set by psp_perfline::game_frame_end
// Functions, not variables: the order in which two inline variables are set up at start is not defined across object
// files, and on Windows the second one was set from a first one that was still 0 (the logger was always off there).
inline int limit_ms() { static const int v = [] { const char* e = std::getenv("PSPRECOMP_SPIKE_MS"); return e && e[0] ? std::atoi(e) : 100; }(); return v; }
inline bool enabled() { return limit_ms() > 0; }

struct Scope {
    Ph p; uint64_t t0;
    explicit Scope(Ph ph) : p(ph), t0(0) { if (tl_game) t0 = ticks(); }
    ~Scope() { if (t0) { g_f.tk[p] += ticks() - t0; g_f.cnt[p]++; } }
};
inline void count_list() { if (tl_game) g_f.lists++; }
inline void count_prim() { if (tl_game) g_f.prims++; }
inline void count_draws(unsigned n) { if (tl_game) g_f.draws += n; }

// HLE calls (psp_hle_dispatch.cpp): per-slot ticks, and the slot in progress for the sampler
inline const char* g_hle_name[kHleSlots];
inline volatile int g_hle_cur = -1;
inline void hle_begin(int slot, const char* name) { g_hle_name[slot] = name; g_hle_cur = slot; }
inline void hle_end(int slot, uint64_t t0) { g_f.hle_tk[slot] += ticks() - t0; g_f.hle_cnt[slot]++; g_hle_cur = -1; }

#ifdef PSP_SPIKE_SAMPLER
void start_sampler();                   // psp_spike.cpp: idempotent; called from the game thread
#endif
// Frame boundary on the game thread (from psp_perfline::game_frame_end). waits_ns = vblank, post, drawsync, sleep.
void frame_end(uint64_t now_ns, uint64_t frame_ns, const uint64_t waits_ns[4]);
void frame_begin(uint64_t now_ns);      // first frame / thread registration

}  // namespace psp_spike
