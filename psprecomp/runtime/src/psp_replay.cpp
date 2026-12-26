#include "psp_replay.h"
#include "psp_ge_draw.h"
#include "psp_event_loop.h"
#include "psp_perfline.h"
#include "psp_present_sync.h"
#include "psp_settings.h"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#ifdef _WIN32
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {
using clk = std::chrono::steady_clock;
using tp = clk::time_point;
using dur = clk::duration;
constexpr double kTickMs = 1000.0 / 30.0;
dur ms(double v) { return std::chrono::duration_cast<dur>(std::chrono::duration<double, std::milli>(v)); }
double to_ms(dur d) { return std::chrono::duration<double, std::milli>(d).count(); }

std::atomic<bool> g_on{false};
std::atomic<int> g_fps{0};

// Everything below belongs to the render thread.
struct Item {                    // a game frame: its recording, with split screen one per view
    GeTakeFrame f[4]; int n = 1; tp tick; double len = kTickMs;   // len: ms from its first picture to its own state
    const GeTakeFrame& newest() const { const GeTakeFrame* m = f; for (int i = 1; i < n; i++) if (f[i].id > m->id) m = &f[i]; return *m; }
};
std::deque<Item> g_q;            // [0] is on the screen, the others wait
Item g_part; unsigned g_part_have = 0;   // split screen: the game frame whose views are being recorded, and which of them are there
double g_delay = 0;              // ms from a game frame's start to its first picture
double g_want = 0;               // where it is going
double g_ready[64]; unsigned g_ready_n = 0;   // ms from a game frame's start to its recording, the last ones
double g_list_ms = 4;            // how long the render thread is busy with a list
tp g_vis{};                      // when the newest picture is on the screen
tp g_step{};                     // the frame rate setting's own clock
tp g_drawn{};                    // when a picture was last handed over
tp g_next = tp::max();
unsigned long long g_last_id = 0; float g_last_t = -1.f; double g_last_len = kTickMs;

struct Stats { uint32_t shown = 0, held = 0, late = 0, missed = 0, ticks = 0, full = 0; double st = 0, st2 = 0, late_ms = 0; uint32_t nst = 0; tp t0{}; } g_st;
bool log_on() { static const bool on = [] { const char* e = std::getenv("PSPRECOMP_REPLAY_LOG"); return e && e[0] && e[0] != '0'; }(); return on; }

// The display's refreshes: one at `at`, then one every `period`.
struct Refresh { tp at{}; dur period{}; bool exact = false; } g_rf;
void refresh_poll(tp now) {
    static tp next{};
    if (now < next) return;
    next = now + std::chrono::milliseconds(500);
    int hz = 0;
    if (SDL_Window* w = psp_get_sdl_window()) {
        SDL_DisplayMode m{};
        if (SDL_GetCurrentDisplayMode(std::max(0, SDL_GetWindowDisplayIndex(w)), &m) == 0) hz = m.refresh_rate;
    }
#ifdef _WIN32
    using Fn = HRESULT(WINAPI*)(HWND, DWM_TIMING_INFO*);
    static const Fn fn = [] { HMODULE h = LoadLibraryA("dwmapi.dll"); return h ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(h, "DwmGetCompositionTimingInfo"))) : nullptr; }();
    DWM_TIMING_INFO ti{}; ti.cbSize = sizeof ti;
    LARGE_INTEGER f, q;
    if (fn && SUCCEEDED(fn(nullptr, &ti)) && ti.qpcRefreshPeriod > 0 && QueryPerformanceFrequency(&f) && QueryPerformanceCounter(&q)) {
        const tp at = clk::now();
        const double period = 1000.0 * double(ti.qpcRefreshPeriod) / double(f.QuadPart);
        if (period > 1.5 && period < 60.0 && (hz <= 0 || std::fabs(1000.0 / period - hz) < 1.5)) {   // (else: the window is on another display)
            g_rf.period = ms(period);
            g_rf.at = at - ms(1000.0 * double(static_cast<int64_t>(q.QuadPart) - static_cast<int64_t>(ti.qpcVBlank)) / double(f.QuadPart));
            g_rf.exact = true;
            return;
        }
    }
#endif
    // Not known when the refreshes are: a clock that runs a touch fast, so pictures queue up now and then; the moment an
    // image of the swap chain comes free is a refresh and sets it right (note_free).
    const dur p = ms(1000.0 / (hz > 0 ? hz : 60) * 0.9998);
    if (g_rf.exact || g_rf.period != p) { g_rf.period = p; g_rf.at = now; g_rf.exact = false; }
}
tp refresh_from(tp t) {   // the first refresh at or after t
    const auto n = (t - g_rf.at) / g_rf.period;
    tp x = g_rf.at + n * g_rf.period;
    while (x < t) x += g_rf.period;
    return x;
}
void note_free(tp now) {
    if (g_rf.exact || g_rf.period.count() <= 0) return;
    tp r = refresh_from(now);
    dur e = now - r;                                   // [-period, 0]
    if (e < -g_rf.period / 2) e += g_rf.period;
    g_rf.at += e / 8;
}

bool vsync() { return psp_vsync_wanted() != 0; }
// How long before its refresh a picture is handed over.
double lead_ms() {
    if (!vsync()) return 0.0;
    const double p = to_ms(g_rf.period);
    return g_rf.exact ? std::clamp(p * 0.6, 2.0, 5.0) : p;
}
tp start_of(const Item& i) { return i.tick + ms(g_delay); }

// The next picture: when it is on the screen, and when it has to be handed over for that.
void plan(tp now, tp* vis, tp* due) {
    static const int max_fps = [] { const char* e = std::getenv("PSPRECOMP_UNLOCK_MAX"); const int f = e && e[0] ? std::atoi(e) : 1000; return f > 0 ? f : 100000; }();
    const int fps = g_fps.load(std::memory_order_relaxed);
    double p = 1000.0 / (fps > 0 ? fps : max_fps);
    const uint32_t wf = psp_get_sdl_window() ? SDL_GetWindowFlags(psp_get_sdl_window()) : 0;
    if (wf & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) p = std::max(p, kTickMs);   // nobody sees it: once per game frame keeps the overlays and the recordings going
    tp step = g_step + ms(p);
    if (step + ms(p) < now || step > now + ms(4 * p + 40)) step = now;   // behind (a list, a pause) or just begun
    if (vsync() && g_rf.period.count() > 0) {
        const double lead = lead_ms(), r = to_ms(g_rf.period);
        tp v = refresh_from(std::max(g_vis + g_rf.period * 3 / 4, now + ms(1.0)));
        if (p > r * 1.05) { v = std::max(v, refresh_from(step - g_rf.period / 2)); g_step = std::max(step, v - ms(p)); }
        else g_step = v;
        *vis = v; *due = v - ms(lead);
    } else {
        g_step = step;
        *vis = std::max(step, now); *due = step;
    }
}

// Draws the picture for time `vis`. False: nothing can be shown.
bool show(tp now, tp vis) {
    // the delay moves by a few percent of the time that passes: too little to see in the motion
    const double dt = std::clamp(to_ms(vis - g_vis), 0.0, kTickMs);
    g_delay += std::clamp(g_want - g_delay, -0.01 * dt, 0.08 * dt);
    bool advanced = false;
    while (g_q.size() > 1 && vis >= start_of(g_q[1])) { ge_draw_take_drop(g_q.front().newest()); g_q.pop_front(); advanced = true; }
    const Item& it = g_q.front();
    const double raw = to_ms(vis - start_of(it)) / it.len;
    const float t = static_cast<float>(std::clamp(raw, 0.0, 1.0));
    if (raw > 1.02) { g_st.held++; }
    const bool turned = it.n == 1 && ge_draw_take_late(it.f[0], t, vis);   // what the player has turned the camera by since
    if (!turned && it.f[0].id == g_last_id && std::fabs(t - g_last_t) < 1e-4f) {   // the same picture again (the game is late or stands still)
        g_vis = vis;
        if (now - g_drawn < std::chrono::milliseconds(33)) return true;
        g_drawn = now;
        return ge_draw_take_group(it.f, it.n, t);   // the overlays over it may have changed
    }
    if (g_last_t >= 0 && g_st.t0.time_since_epoch().count()) {   // how even the motion is: blend steps against the time between the pictures
        const double err = (advanced ? (1.0 - g_last_t) * g_last_len + t * it.len : (t - g_last_t) * it.len) - to_ms(vis - g_vis);
        g_st.st += err; g_st.st2 += err * err; g_st.nst++;
        if (vsync() && vis - g_vis > g_rf.period * 3 / 2) g_st.missed++;
    }
    if (!ge_draw_take_group(it.f, it.n, t)) return false;
    g_last_id = it.f[0].id; g_last_t = t; g_last_len = it.len; g_vis = vis; g_drawn = now;
    g_st.shown++;
    return true;
}

void log_line(tp now) {
    if (!log_on()) return;
    if (!g_st.t0.time_since_epoch().count()) { g_st = Stats{}; g_st.t0 = now; return; }
    const double s = to_ms(now - g_st.t0) / 1000.0;
    if (s < 5.0) return;
    double worst = 0, sum = 0; const unsigned n = std::min(g_ready_n, 64u);
    for (unsigned i = 0; i < n; i++) { worst = std::max(worst, g_ready[i]); sum += g_ready[i]; }
    const double m = g_st.nst ? g_st.st / g_st.nst : 0;
    std::fprintf(stderr, "[REPLAY] %.1f pictures/s, %.2f game frames/s | delay %.1f ms (ready after %.1f, at worst %.1f; list %.1f) | motion error sd %.2f ms | %u held, %u game frames late (%.1f ms), %u refreshes missed, %u times full, %u drawn unseen | %s, refresh %.3f ms%s\n",
                 g_st.shown / s, g_st.ticks / s, g_delay, n ? sum / n : 0.0, worst, g_list_ms, g_st.nst ? std::sqrt(std::max(0.0, g_st.st2 / g_st.nst - m * m)) : 0.0,
                 g_st.held, g_st.late, g_st.late ? g_st.late_ms / g_st.late : 0.0, g_st.missed, g_st.full, ge_draw_takes_unseen(), vsync() ? "vsync" : "no vsync", to_ms(g_rf.period), g_rf.exact ? "" : " (assumed)");
    g_st = Stats{}; g_st.t0 = now;
}
}  // namespace

bool psp_replay_on() { return g_on.load(std::memory_order_relaxed); }
void psp_replay_set(bool on, int fps) {
    g_fps.store(fps, std::memory_order_relaxed);
    if (g_on.exchange(on) != on) std::fprintf(stderr, "[REPLAY] %s\n", on ? "on: the game draws 30 frames per second, the graphics card the ones between" : "off");
}

bool psp_replay_showing() { return !g_q.empty(); }

static void part_drop() {
    for (int i = 0; i < 4; i++) if ((g_part_have >> i) & 1u) ge_draw_take_drop_one(g_part.f[i]);
    g_part_have = 0;
}

void psp_replay_add(const GeTakeFrame& f, tp tick, double tick_ms, double list_ms) {
    const tp now = clk::now();
    g_list_ms += (std::min(list_ms, 60.0) - g_list_ms) * (list_ms > g_list_ms ? 0.3 : 0.05);
    const int views = std::clamp(f.split_n, 1, 4), view = std::clamp(f.split_view, 0, views - 1);
    if (g_part_have && (g_part.n != views || g_part.tick != tick || ((g_part_have >> view) & 1u))) part_drop();   // the views it still lacked are not coming any more
    g_part.f[view] = f; g_part.n = views; g_part.tick = tick; g_part.len = std::max(tick_ms, 1.0);
    g_part_have |= 1u << view;
    if (g_part_have != (1u << views) - 1u) return;   // the others follow
    g_part_have = 0;
    const double ready = std::clamp(to_ms(now - tick), 0.0, 200.0);
    g_ready[g_ready_n++ % 64] = ready;
    // Long enough for all but the slowest recording of the last two seconds.
    double a = 0, b = 0;
    for (unsigned i = 0; i < std::min(g_ready_n, 64u); i++) { const double r = g_ready[i]; if (r > a) { b = a; a = r; } else if (r > b) b = r; }
    g_want = std::clamp((g_ready_n < 3 ? a : b) + lead_ms() + 1.0, 2.0, 80.0);
    g_st.ticks++;
    if (g_q.empty()) { g_delay = g_want + 2.0; g_step = g_vis = tp{}; g_last_t = -1.f; g_last_id = 0; }
    else if (const tp s = tick + ms(g_delay); g_vis > s) { g_st.late++; g_st.late_ms += to_ms(g_vis - s); }
    g_q.push_back(g_part);
    g_next = now;
}

void psp_replay_stop() {
    part_drop();
    if (g_q.empty()) return;
    ge_draw_take_drop(g_q.back().newest());
    g_q.clear();
    g_next = tp::max();
    g_ready_n = 0;
}

tp psp_replay_next() { return g_q.empty() ? tp::max() : g_next; }

void psp_replay_run(bool before_list) {
    ge_draw_take_poll();
    if (g_q.empty()) return;
    tp now = clk::now();
    if (psp_settings_menu_open()) { g_next = now + std::chrono::milliseconds(4); return; }   // the menu draws over the last picture itself
    refresh_poll(now);
    log_line(now);
    for (int n = 0; n < 3; n++) {
        const tp keep = g_step;
        tp vis, due;
        plan(now, &vis, &due);
        const tp until = before_list ? now + ms(g_list_ms * 1.15 + 0.3) : now;
        const bool needs_next = g_q.size() == 1 && to_ms(vis - start_of(g_q.front())) > g_q.front().len * 1.02;
        if (due > until || (before_list && needs_next)) { g_step = keep; g_next = due; return; }
        if (vsync() && !ge_draw_present_ready()) {   // the display has not taken the last pictures yet
            g_step = keep; g_st.full++;
            g_next = now + std::chrono::microseconds(400);
            return;
        }
        if (vsync()) note_free(now);
        if (!show(now, vis)) {   // this recording cannot be drawn any more (the picture size changed)
            ge_draw_take_drop(g_q.front().newest());
            g_q.pop_front();
            if (g_q.empty()) { g_next = tp::max(); return; }
        }
        now = clk::now();
    }
    g_next = now;
}
