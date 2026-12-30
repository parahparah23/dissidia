#include "psp_android.h"
#include "psp_fg.h"
#include "psp_vblank_late.h"
#include "psp_present_sync.h"
#include "psp_startup.h"
#include "psp_ge_draw.h"
#include "psp_env_hot.h"
#include "psp_vblank_late.h"
#include "psp_settings.h"
#include "psp_present_sync.h"
#include "psp_wait.h"
#include "psp_replay.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include "psp_prof.h"
#include "psp_perfline.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "hle/psp_hle_kernel.h"
#include "psp_render_queue.h"
#include "psp_scheduler.h"
#include "psp_memory.h"
#include "recomp.h"

#include <algorithm>
#include <cstdio>
#include <thread>
#include <chrono>
#include <mutex>

// ---- State ----
static uint32_t g_fb_addr = 0;
static uint32_t g_fb_stride = 512;
static uint32_t g_fb_format = 3;  // 8888
static uint32_t g_vcount = 0;

// Loading turbo (psp_hle.h psp_display_load_hurry), all on the loop's thread: vblank waits left that do not sleep, and the last picture shown
static thread_local bool t_load_loop = false;
static thread_local int t_load_hurry = 0;
static bool load_hurry_skips_picture();

// ---- HLE Functions ----

static void hle_sceDisplaySetFrameBuf(
    uint8_t* rdram, recomp_context* ctx
) {
    uint32_t fb_addr = static_cast<uint32_t>(ctx->r[4]);
    uint32_t stride = static_cast<uint32_t>(ctx->r[5]);
    uint32_t format = static_cast<uint32_t>(ctx->r[6]);
    uint32_t sync_mode = static_cast<uint32_t>(ctx->r[7]);

    (void)sync_mode;

    {   // a rollback re-simulation (rollback.cpp) draws nothing: its passes' buffer swaps must neither change the shown
        // buffer nor post a present (they showed stale / the other buffer after a rollback).
        extern std::atomic<bool> g_ge_resim;
        static const bool old = ENV_HOT("PSPRECOMP_ROLLBACK_RESIM_SETFB") != nullptr;
        static uint64_t n = 0;
        if (!old && g_ge_resim.load()) { if ((++n & (n - 1)) == 0) std::fprintf(stderr, "[ROLLBACK] %llu frame-buffer swaps inside re-simulated frames ignored\n", (unsigned long long)n); ctx->r[2] = SCE_OK; return; }
    }
    g_fb_addr = fb_addr;
    g_fb_stride = stride;
    g_fb_format = format;

    if (g_hle_trace_enabled)   // was every frame, always
        std::fprintf(stderr,
            "[HLE] sceDisplaySetFrameBuf(0x%08X, %u, %u)\n",
            fb_addr, stride, format);

    if (load_hurry_skips_picture()) { ctx->r[2] = SCE_OK; return; }
    { static const bool tr = ENV_HOT("PSPRECOMP_INTERP_TRACE") != nullptr; extern std::atomic<bool> g_ge_resim; if (tr) std::fprintf(stderr, "[SETFB] 0x%08X tag seq %u resim %d\n", fb_addr, ge_interp_current_tag().seq, g_ge_resim.load() ? 1 : 0); }
    // Post a FramePresent render request to the render queue
    RenderRequest req;
    req.type = RenderRequestType::FramePresent;
    req.rdram = rdram;
    req.fb_addr = fb_addr;
    req.fb_stride = stride;
    req.fb_format = format;
    if (psp_replay_on()) render_queue_flip(req);
    else if (render_queue_async_present_enabled()) render_queue_post_async(req);
    else render_queue_post(req);

    ctx->r[2] = SCE_OK;
}

// Simulated 60 Hz vblank clock: boundaries are fixed points on a free-running timeline (epoch + k * period). A wait
// returns at the NEXT boundary, so rendering time counts toward the vblank; adding a fixed sleep instead runs the game
// in slow motion.
static const std::chrono::steady_clock::time_point g_vblank_epoch =
    std::chrono::steady_clock::now();
static constexpr std::chrono::microseconds k_vblank_period(16667);

// The vblank rate can be raised above 60 Hz (psp_display_set_vblank_hz) so a game frame loop that waits for one
// vblank per frame runs faster. Boundaries are anchor + k * period; a change re-anchors at the current game time and
// keeps the count going from where it was, so the vcount never goes back. Only the frame loop's guest thread
// normally waits, but the state is behind a mutex because any guest thread may call.
static std::mutex g_vb_mutex;
static std::chrono::steady_clock::time_point g_vb_anchor = g_vblank_epoch;   // game-clock time of count g_vb_base
static uint64_t g_vb_base = 0;
static std::chrono::nanoseconds g_vb_period = k_vblank_period;
static int g_vb_hz = 60;
// psp_display_set_clock_fight: until when (steady ms) it holds. It is said again every game frame, so a loop that stops
// saying it (a load, a quit to the menu, a failed online match) cannot leave it on.
static std::atomic<int64_t> g_clock_fight_until{0};
static int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// PSPRECOMP_VCLOCK=1: virtual clock advancing exactly one period per vblank
// wait return; all time HLE (system time, vcount) derives from it so the game
// sees a steady 60 Hz even when rendering is slow.
std::atomic<uint64_t> g_vclock_us{0};
bool g_vclock_on = ENV_HOT("PSPRECOMP_VCLOCK") != nullptr;

// Fast-forward (debug socket FF <ms> [x]): while it lasts, the vblank wait moves the game's clock on to the next
// boundary instead of sleeping until it, so the game runs as fast as the host renders. The game's clock is the host
// clock plus this skew (vcount here, system time in psp_hle_kernel_thread.cpp); the skew only grows, so time carries on
// from where fast-forward left it and never goes back.
std::atomic<int64_t> g_clock_skew_us{0};
static std::atomic<int64_t> g_fast_forward_until_ms{0};   // steady-clock ms
static std::atomic<int> g_fast_forward_factor{0};         // 0: as fast as frames render; x: x times real time

// ms <= 0: back to real time now. factor x > 1 caps the speed at x times real
// time: a screen with an idle timer (a title that starts its attract movie) then
// still gives a driver real seconds to press before it runs out.
void psp_display_fast_forward(int64_t ms, int factor) {
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    g_fast_forward_factor.store(factor > 1 ? factor : 0);
    g_fast_forward_until_ms.store(ms > 0 ? now_ms + ms : 0);
}

static std::atomic<int64_t> g_slip_ns{0};   // psp_display_slip_ms, taken by the next wait
void psp_display_slip_ms(double ms) { g_slip_ns.fetch_add(static_cast<int64_t>(ms * 1e6)); }

static std::atomic<bool> g_boot_hurry{false};
void psp_display_boot_hurry(bool on) { g_boot_hurry.store(on && !g_vclock_on, std::memory_order_relaxed); }

void psp_display_load_hurry(bool on) { t_load_loop = on && !g_vclock_on; t_load_hurry = 0; }
static bool load_hurry_skips_picture() {
    if (!t_load_loop) return false;
    static thread_local std::chrono::steady_clock::time_point last;
    const auto now = std::chrono::steady_clock::now();
    { std::lock_guard<std::mutex> lk(g_vb_mutex); if (now - last < g_vb_period * 3 / 4) return true; }   // (a frame that did wait may come a little early)
    last = now;
    return false;
}

static uint32_t g_vb_ahead = 0;   // (under g_vb_mutex) the count deferred waits have reached (psp_display_defer); the clock catches up with it
static uint32_t vblank_count_now(int step = 0) {
    if (g_vclock_on) return static_cast<uint32_t>(g_vclock_us.load() / 16667);
    const auto game_now = std::chrono::steady_clock::now() + std::chrono::microseconds(g_clock_skew_us.load());
    std::lock_guard<std::mutex> lk(g_vb_mutex);
    const uint32_t n = static_cast<uint32_t>(g_vb_base + (game_now - g_vb_anchor) / g_vb_period);
    if (static_cast<int32_t>(g_vb_ahead - n) <= 0 || g_vb_ahead - n > 60) g_vb_ahead = n;
    return g_vb_ahead += static_cast<uint32_t>(step);
}

static void display_grid(double* next_ms, double* period_ms) {
    const auto skew = std::chrono::microseconds(g_clock_skew_us.load());
    const auto game_now = std::chrono::steady_clock::now() + skew;
    std::lock_guard<std::mutex> lk(g_vb_mutex);
    const auto next = g_vb_anchor + ((game_now - g_vb_anchor) / g_vb_period + 1) * g_vb_period - skew;
    *next_ms = std::chrono::duration<double, std::milli>(next.time_since_epoch()).count();
    *period_ms = std::chrono::duration<double, std::milli>(g_vb_period).count();
}
static const bool g_grid_set = (psp_display_set_grid(display_grid), true);

static std::atomic<bool> g_unlocked{false};
void psp_display_set_unlocked(bool on) {
    if (g_unlocked.exchange(on) != on) std::fprintf(stderr, "[HLE] unlocked frame rate %s\n", on ? "on" : "off");
}
bool psp_display_unlocked() { return g_unlocked.load(std::memory_order_relaxed); }

void psp_display_set_clock_fight(bool on) {
    const bool was = g_clock_fight_until.exchange(on ? steady_ms() + 500 : 0) != 0;
    if (was != on) std::fprintf(stderr, "[HLE] clock-paced fight: %s\n", on ? "late frames skip the vblank wait" : "over");
}

void psp_display_set_vblank_hz(int hz) {
    if (hz < 30) hz = 30;
    if (hz > 480) hz = 480;
    std::lock_guard<std::mutex> lk(g_vb_mutex);
    if (hz == g_vb_hz) return;
    const auto game_now = std::chrono::steady_clock::now() + std::chrono::microseconds(g_clock_skew_us.load());
    g_vb_base += (game_now - g_vb_anchor) / g_vb_period;
    g_vb_anchor = game_now;
    g_vb_hz = hz;
    g_vb_period = std::chrono::nanoseconds(1000000000LL / hz);
    std::fprintf(stderr, "[HLE] vblank rate %d Hz\n", hz);
}

// Frame replay (psp_replay.h): the waits of the game's frame end only move the vblank count on; the real wait comes when the display list is out.
static thread_local bool t_defer = false, t_owed = false;   // (only the game's main thread)
static std::atomic<std::chrono::steady_clock::time_point> g_tick_due{};
static double g_tick_slip = 0;   // (game thread)
std::chrono::steady_clock::time_point psp_display_tick() { return g_tick_due.load(std::memory_order_relaxed); }
double psp_display_tick_ms() { return 1000.0 / 30.0 + g_tick_slip; }
void psp_display_slip(double ms) { g_tick_slip = std::clamp(g_tick_slip + ms, -20.0, 33.0); }
void psp_display_defer(bool on) { t_defer = on; }
static thread_local std::chrono::nanoseconds t_lead{0};                      // psp_display_lead
static thread_local std::chrono::steady_clock::time_point t_lead_due{};      // the vblank the last early wait returned before (host clock)
static thread_local std::chrono::steady_clock::time_point t_last_host, t_last_game;   // when this thread's last wait returned, on the host clock and on the game's (FF's speed cap)
void psp_display_lead(double ms) { t_lead = std::chrono::nanoseconds(static_cast<int64_t>(ms * 1e6)); }
double psp_display_wait_end_ms() { return std::chrono::duration<double, std::milli>(t_last_host.time_since_epoch()).count(); }
void psp_display_deferred_wait() {
    if (!t_owed) {
        if (std::chrono::steady_clock::now() >= t_lead_due) return;
        psp_perfline::GtScope pf_vblank(psp_perfline::GW_VBLANK);
        psp_sleep_until(t_lead_due);
        return;
    }
    t_owed = false;
    psp_perfline::GtScope pf_vblank(psp_perfline::GW_VBLANK);
    // A frame every 1/30 s. After one that took longer the next ones follow at once until the time is made up for;
    // more than 100 ms late (a hitch) the clock starts again from now.
    const auto period = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double, std::milli>(psp_display_tick_ms()));
    g_tick_slip = 0;
    const auto now = std::chrono::steady_clock::now();
    auto due = g_tick_due.load(std::memory_order_relaxed) + period;
    if (due + std::chrono::milliseconds(100) < now || due > now + 2 * period) due = now;
    psp_next_input_at(due);
    psp_sleep_until(due);
    g_tick_due.store(due, std::memory_order_relaxed);
    psp_perfline::game_frame_end();
#ifdef __ANDROID__
    psp_android_game_hint();
#endif
}
// Split screen draws one view per vblank, and a view is a whole frame of the game: a view that came late lost its vblank for
// good, so the fight ran slower than real time (112 of 120 views per second = 93 % speed). With a budget set, a frame is due
// one period after the one before was due, not at the next boundary: the views after a late one wait less until the
// schedule is met again. More than `periods` behind, the rest is given up (a loading pause is not caught up).
static std::atomic<int> g_catchup{0};
void psp_display_set_catchup(int periods) { g_catchup.store(periods > 0 ? periods : 0, std::memory_order_relaxed); }

static void hle_sceDisplayWaitVblankStart(
    uint8_t* rdram, recomp_context* ctx
) {
    (void)rdram;
    sched_yield_point();
    psp_adhoc_pump(rdram, ctx);   // ad-hoc handler/callback events
    psp_settings_guest_wait(rdram, ctx);   // the settings menu pauses the game here

    psp_prof::seq("vblank-begin");
    // A slip moves the grid and is slept here: a frame with time to spare waits that much longer (the sleep is part of the wait), one with
    // none still loses it. A sleep alone was absorbed: a late frame goes at once (PspVblankLate), and the next one is on the grid again.
    if (const std::chrono::nanoseconds slip{g_slip_ns.exchange(0)}; slip.count() != 0) {
        { std::lock_guard<std::mutex> lk(g_vb_mutex); g_vb_anchor += slip; }   // (negative: the next boundary comes sooner)
        if (slip.count() > 0) std::this_thread::sleep_for(slip);
    }
    const auto now = std::chrono::steady_clock::now();
    const auto skew = std::chrono::microseconds(g_clock_skew_us.load());
    std::chrono::steady_clock::time_point next;
    {
        std::lock_guard<std::mutex> lk(g_vb_mutex);
        const auto from = t_lead.count() > 0 ? std::max(now, t_lead_due) : now;   // (an early wait has used up its vblank already)
        next = g_vb_anchor + ((from + skew - g_vb_anchor) / g_vb_period + 1) * g_vb_period;
    }
    bool early = false;
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    // The start's black frames (some 40) do not wait; without a picture after 300 waits the game keeps the normal pace (27 Dec: a game that drew nothing ran at 2,000+ fps under the splash).
    static std::atomic<int> boot_waits{0};
    if (g_boot_hurry.load(std::memory_order_relaxed) && boot_waits.fetch_add(1, std::memory_order_relaxed) >= 300) g_boot_hurry.store(false, std::memory_order_relaxed);
    const bool hurry = g_boot_hurry.load(std::memory_order_relaxed) || t_load_hurry > 0;
    if (t_load_hurry > 0) t_load_hurry--;
    if (t_defer && !g_vclock_on && !hurry && now_ms >= g_fast_forward_until_ms.load(std::memory_order_relaxed)) {
        t_owed = true;
        g_vcount = vblank_count_now(1);
        t_last_host = now; t_last_game = now + skew;
        ctx->r[2] = SCE_OK;
        return;
    }
    {
    psp_perfline::GtScope pf_vblank(psp_perfline::GW_VBLANK);
    if (hurry || now_ms < g_fast_forward_until_ms.load(std::memory_order_relaxed)) {
        // Capped at x: the game time from this thread's last wait to the boundary takes 1/x of it on the host clock (a
        // frame already that long does not wait; no catch-up). The skew then moves the clock the rest of the way,
        // rounded up: a few ns short would not count this vblank and a waiting frame loop would spin. PSPRECOMP_VCLOCK
        // needs only the skipped sleep.
        if (const int x = g_fast_forward_factor.load(std::memory_order_relaxed); x > 1)
            psp_sleep_until(t_last_host + (next - t_last_game) / x);
        const auto rest = next - (std::chrono::steady_clock::now() + std::chrono::microseconds(g_clock_skew_us.load()));
        if (!g_vclock_on && rest > rest.zero())
            g_clock_skew_us.fetch_add(std::chrono::ceil<std::chrono::microseconds>(rest).count());
    } else {
        // Above 60 Hz a frame finishing slightly after its vblank would sleep a whole extra period (30 real frames where 50
        // fit). Within the fraction of a period it is let through at once; the next frame is back on the grid by itself.
        // In a clock-paced fight that does not reach its target any late frame goes at once: on the Steam Deck the sleep
        // left the CPU at a low clock (60 real frames where 88 fit at 90 Hz). At 60 Hz and below nothing changes unless
        // frames are generated: with vertical sync the queue filled and the pacing turned uneven (psp_vblank_late.h).
        // PSPRECOMP_VBLANK_LATE=<fraction of a period> overrides the fraction, 0 = off.
        static const char* const env = ENV_HOT("PSPRECOMP_VBLANK_LATE");
        extern std::atomic<bool> g_ge_resim;
        const bool clock_fight = steady_ms() < g_clock_fight_until.load(std::memory_order_relaxed), resim = g_ge_resim.load();
        const bool generating = psp_fg_stats().active;
        bool late_ok = false;
        {
            std::lock_guard<std::mutex> lk(g_vb_mutex);
            const auto prev = next - g_vb_period;   // the boundary just passed: only a frame that was running while it passed is late
            static PspVblankLate rule;   // under g_vb_mutex
            const double late = prev > t_last_game ? std::chrono::duration<double>((now + skew) - prev) / std::chrono::duration<double>(g_vb_period) : -1;
            const double tol = rule.fraction(env, clock_fight, g_vb_hz, generating, late, resim);
            late_ok = tol > 0 && prev > t_last_game &&
                      (now + skew) - prev <= std::chrono::duration_cast<std::chrono::nanoseconds>(g_vb_period * tol);
        }
        if (g_unlocked.load(std::memory_order_relaxed)) {
            // Unlocked: no wait for the boundary; only a floor on the frame time (a frame that costs a few microseconds would spin a core)
            static const double floor_ms = [] { const char* e = ENV_HOT("PSPRECOMP_UNLOCK_MAX"); const int f = e && e[0] ? std::atoi(e) : 1000; return f > 0 ? 1000.0 / f : 0.0; }();
            const int cap = psp_present_cap_fps();   // VRR: just under the display's rate
            const double min_ms = cap > 0 ? std::max(floor_ms, 1000.0 / cap) : floor_ms;
            if (min_ms > 0 && t_last_host.time_since_epoch().count() != 0)
                psp_sleep_until(t_last_host + std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double, std::milli>(min_ms)));
        } else if (const int cu = g_catchup.load(std::memory_order_relaxed); cu > 0 && !g_vclock_on) {
            static thread_local std::chrono::steady_clock::time_point t_due;
            std::chrono::nanoseconds period; { std::lock_guard<std::mutex> lk(g_vb_mutex); period = g_vb_period; }
            t_due += period;
            if (now - t_due > period * cu || t_due - now > period) t_due = next - skew;   // too far behind (or the rate changed): the next boundary, as without this
            psp_next_input_at(t_due);
            psp_sleep_until(t_due);
            // The frame loop waits until the vblank count has moved: when no boundary passed since its last wait, move the
            // game's clock on to the next one (as fast-forward does).
            const auto game = std::chrono::steady_clock::now() + std::chrono::microseconds(g_clock_skew_us.load());
            std::lock_guard<std::mutex> lk(g_vb_mutex);
            const int64_t last = (t_last_game - g_vb_anchor) / g_vb_period, cur = (game - g_vb_anchor) / g_vb_period;
            if (cur <= last) g_clock_skew_us.fetch_add(std::chrono::ceil<std::chrono::microseconds>(g_vb_anchor + (cur + 1) * g_vb_period - game).count());
        } else if (!late_ok) {
            psp_next_input_at(next - skew);
            early = t_lead.count() > 0;
            if (early) t_lead_due = next - skew;
            psp_sleep_until(next - skew - t_lead);
        }
    }
    }
    psp_prof::seq("vblank-end");
    if (g_vclock_on) g_vclock_us.fetch_add(16667);
    g_vcount = vblank_count_now(early ? 1 : 0);
    t_last_host = std::chrono::steady_clock::now();
    if (t_defer) g_tick_due.store(t_last_host, std::memory_order_relaxed);   // fast-forward: not deferred, but the frame begins now all the same
    t_last_game = (early ? std::max(t_last_host, t_lead_due) : t_last_host) + std::chrono::microseconds(g_clock_skew_us.load());
    psp_perfline::game_frame_end();
#ifdef __ANDROID__
    psp_android_game_hint();
#endif

    ctx->r[2] = SCE_OK;
}

// How long callbacks may hold this thread up before it waits for the vblank (us): until 1 ms before it, 1 to 8 ms. A deferred
// wait returns at once and the frame's list comes after it, so there the callbacks get 1 ms.
static int64_t callback_budget_us() {
    if (t_defer) return 1000;
    const auto now = std::chrono::steady_clock::now();
    if (g_boot_hurry.load(std::memory_order_relaxed) ||
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() < g_fast_forward_until_ms.load(std::memory_order_relaxed)) return 8000;
    const auto game_now = now + std::chrono::microseconds(g_clock_skew_us.load());
    std::lock_guard<std::mutex> lk(g_vb_mutex);
    const auto left = g_vb_period - (game_now - g_vb_anchor) % g_vb_period;
    return std::clamp<int64_t>(std::chrono::duration_cast<std::chrono::microseconds>(left).count() - 1000, 1000, 8000);
}

static void hle_sceDisplayWaitVblankStartCB(
    uint8_t* rdram, recomp_context* ctx
) {
    if (psp_kernel_run_callbacks(rdram, ctx, callback_budget_us()) > 0 && t_load_loop) t_load_hurry = 2;   // (a frame at 30 Hz waits for two vblanks)
    hle_sceDisplayWaitVblankStart(rdram, ctx);
}

static void hle_sceDisplayWaitVblank(
    uint8_t* rdram, recomp_context* ctx
) {
    hle_sceDisplayWaitVblankStart(rdram, ctx);
}

static void hle_sceDisplayGetFrameBuf(
    uint8_t* rdram, recomp_context* ctx
) {
    uint32_t fb_addr_ptr = static_cast<uint32_t>(ctx->r[4]);
    uint32_t stride_ptr = static_cast<uint32_t>(ctx->r[5]);
    uint32_t format_ptr = static_cast<uint32_t>(ctx->r[6]);

    if (fb_addr_ptr != 0) {
        psp_mem_write<uint32_t>(rdram, fb_addr_ptr, g_fb_addr);
    }
    if (stride_ptr != 0) {
        psp_mem_write<uint32_t>(rdram, stride_ptr, g_fb_stride);
    }
    if (format_ptr != 0) {
        psp_mem_write<uint32_t>(rdram, format_ptr, g_fb_format);
    }

    ctx->r[2] = SCE_OK;
}

static void hle_sceDisplayGetVcount(
    uint8_t* rdram, recomp_context* ctx
) {
    g_vcount = vblank_count_now();
    ctx->r[2] = static_cast<int32_t>(g_vcount);
    (void)rdram;
    static const bool log = ENV_HOT("PSPRECOMP_VCOUNT_LOG") != nullptr;   // diagnostic: the callers (return addresses) of sceDisplayGetVcount, first 32
    if (log) { static uint32_t seen[32]; static int n = 0; const uint32_t ra = static_cast<uint32_t>(ctx->r[31]); bool k = false;
        for (int i = 0; i < n; i++) k |= seen[i] == ra;
        if (!k && n < 32) { seen[n++] = ra; std::fprintf(stderr, "[VCOUNT] sceDisplayGetVcount from ra %08X (vcount %u)\n", ra, g_vcount); } }
}

static void hle_sceDisplaySetMode(
    uint8_t* rdram, recomp_context* ctx
) {
    std::fprintf(stderr, "[HLE] sceDisplaySetMode(%d, %d, %d)\n",
        (int)ctx->r[4], (int)ctx->r[5], (int)ctx->r[6]);
    ctx->r[2] = SCE_OK;
    (void)rdram;
}

static void hle_sceDisplayGetFramePerSec(
    uint8_t* rdram, recomp_context* ctx
) {
    // Return 59.94 as float in v0 (PSP returns float via register)
    // Actually PSP returns a float, but the ABI puts it in $f0.
    // For simplicity, store the float representation.
    union { float f; int32_t i; } u;
    u.f = 59.94f;
    ctx->r[2] = u.i;
    (void)rdram;
}

// ---- Registration ----

void psp_hle_register_display() {
    psp_hle_register("sceDisplaySetFrameBuf",
                      hle_sceDisplaySetFrameBuf);
    psp_hle_register("sceDisplayWaitVblankStart",
                      hle_sceDisplayWaitVblankStart);
    psp_hle_register("sceDisplayWaitVblankStartCB",
                      hle_sceDisplayWaitVblankStartCB);
    psp_hle_register("sceDisplayWaitVblank",
                      hle_sceDisplayWaitVblank);
    psp_hle_register("sceDisplayGetFrameBuf",
                      hle_sceDisplayGetFrameBuf);
    psp_hle_register("sceDisplayGetVcount",
                      hle_sceDisplayGetVcount);
    psp_hle_register("sceDisplaySetMode",
                      hle_sceDisplaySetMode);
    psp_hle_register("sceDisplayGetFramePerSec",
                      hle_sceDisplayGetFramePerSec);
}
