// psp_fps_count.h: the FPS counter with Frame Generation picked, "113 (56)": pictures shown a second, and in brackets the
// game's own among them (frame replay's too: the graphics card draws those from the game's lists). Pure arithmetic.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

struct FpsCount {
    uint64_t direct = 0;                  // shown without the presenter queue: all of them the game's own
    uint64_t seen = 0, seen_real = 0;     // the queue's running counts at the last take
    void restart(uint64_t q, uint64_t q_real) { direct = 0; seen = q; seen_real = q_real; }
    // Pictures shown since the last take: all, and the game's own. q, q_real: the queue's running counts (a new presenter
    // starts them over).
    void take(uint64_t q, uint64_t q_real, uint64_t* all, uint64_t* real) {
        *all = direct + (q >= seen ? q - seen : q);
        *real = direct + (q_real >= seen_real ? q_real - seen_real : q_real);
        restart(q, q_real);
    }
};

// fg: a mode is picked and can run here; else flips (the game's presents a second), as without frame generation.
inline std::string fps_counter_text(bool fg, double flips_fps, uint64_t all, uint64_t real, double win_ms) {
    char b[48];
    if (fg) std::snprintf(b, sizeof b, "%.0f (%.0f)", all * 1000.0 / win_ms, real * 1000.0 / win_ms);
    else std::snprintf(b, sizeof b, "%.0f", flips_fps);
    return b;
}
