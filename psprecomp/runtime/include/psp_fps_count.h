// psp_fps_count.h: the FPS counter with Frame Generation picked, "113 (56)": pictures shown a second, and in brackets the
// game's own among them (frame replay's too: the graphics card draws those from the game's lists). Pure arithmetic.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

// Pictures the presenter queue has shown since the program started: all of them in the low half, the game's own in the high
// one (one word, so that a reader never sees the one without the other). Never reset: presenters come and go.
// shortcut: the low half carries into the high one after 2^32 pictures (207 days at 240 fps), two words read under a lock if a run can last that long.
inline std::atomic<uint64_t> g_fps_queue_shown{0};
inline void fps_queue_shown(bool real) { g_fps_queue_shown.fetch_add(real ? (uint64_t(1) << 32) + 1 : 1, std::memory_order_relaxed); }

struct FpsCount {
    uint64_t direct = 0;   // shown without the presenter queue: all of them the game's own
    uint64_t seen = 0;     // g_fps_queue_shown at the last take
    void restart() { direct = 0; seen = g_fps_queue_shown.load(std::memory_order_relaxed); }
    // Pictures shown since the last take or restart: all, and the game's own.
    void take(uint64_t* all, uint64_t* real) {
        const uint64_t now = g_fps_queue_shown.load(std::memory_order_relaxed), d = now - seen;
        *all = direct + uint32_t(d);
        *real = direct + (d >> 32);
        direct = 0;
        seen = now;
    }
};

// fg: a mode is picked and can run here; else flips (the game's presents a second), as without frame generation.
inline std::string fps_counter_text(bool fg, double flips_fps, uint64_t all, uint64_t real, double win_ms) {
    char b[48];
    if (fg) std::snprintf(b, sizeof b, "%.0f (%.0f)", all * 1000.0 / win_ms, real * 1000.0 / win_ms);
    else std::snprintf(b, sizeof b, "%.0f", flips_fps);
    return b;
}
