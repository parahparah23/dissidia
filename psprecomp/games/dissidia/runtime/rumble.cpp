// Controller vibration for Dissidia (10 Dec; patterns per action 10 Dec, user: "vibration should happen at different actions and have
// different patterns"): watches the fighter this machine's player drives (dissidia_player_actor, framerate.cpp) at every frame end of a
// running battle and plays a pattern (runtime/include/psp_rumble.h; strength = Settings > Controls > Vibration). Priority in brackets:
//   taken  - Bravery hit: a short buzz by the amount lost (0.2..0.35); broken (Bravery to 0 in a hit reaction): three falling knocks (0.8);
//            HP hit: a heavy double thump by the share of max HP lost (0.6..0.95); KO: a long fading roll (1.0);
//   dealt  - Bravery hit landed (Bravery up outside a hit reaction): a light tick, at most one per 110 ms (0.15); a Bravery gain of 900+
//            at once (break bonus): a knock (0.5); HP attack landed (Bravery spent to 0 outside a
//            hit reaction): a punch and an echo (0.55);
//   EX     - EX Mode entered: a rising swell (0.7); an EX Burst starts:
//            his own: a heartbeat (0.85), someone else's: two dull knocks (0.5);
//   assist - he calls his assist (the assist gauge spent): a double tap (0.3).
// View only: reads battle state, never writes it (online lock-step safe). PSPRECOMP_RUMBLE=0..3 overrides the setting,
// PSPRECOMP_RUMBLE_LOG=1 logs every rumble ([RUMBLE]).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "psp_rumble.h"
#include <SDL.h>

uint32_t dissidia_player_actor();   // framerate.cpp
#include "psp_memory.h"

namespace {
uint8_t* g_ram = nullptr;
uint32_t rd(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + (a & 0x07FFFFFFu), 4); return v; }
float rdf(uint32_t a) { float v; std::memcpy(&v, g_ram + (a & 0x07FFFFFFu), 4); return v; }
bool ok(uint32_t a, uint32_t n) { return psp_guest_user_ok(a, n); }

struct Prev { uint32_t actor = 0; int hp = -1, brv = -1; float ex = -1.f, assist = -1.f; bool exmode = false, burst = false; } g_prev;

int script_of(uint32_t a) { return static_cast<int16_t>(rd(a + 0x180u) & 0xFFFFu); }
bool in_reaction(uint32_t a) { const int s = script_of(a); return s >= 500 && s <= 798; }   // FUN_08838074: a hit reaction
bool burst_running() { const uint32_t c = rd(0x08A405E0u); return ok(c, 0x300) && rd(c + 632u) != 0; }   // the EX Burst controller's phase (framerate.cpp exb_log)

using S = PspRumbleStep;
const char* g_why = ""; char g_vals[96] = "";
template <size_t N> void play(const S (&p)[N], float prio) {
    static const bool lg = [] { const char* e = std::getenv("PSPRECOMP_RUMBLE_LOG"); return e && *e && *e != '0'; }();
    if (lg) std::fprintf(stderr, "[RUMBLE] t=%u ms event %s (priority %.2f, %zu steps) %s\n", static_cast<unsigned>(SDL_GetTicks()), g_why, static_cast<double>(prio), N, g_vals);
    psp_rumble_pattern(p, static_cast<int>(N), prio);
}
}  // namespace

// framerate.cpp, every frame end; running = a battle is running (its age counts).
void dissidia_rumble_frame(uint8_t* rdram, bool running) {
    g_ram = rdram;
    if (!running || psp_rumble_level() <= 0) { g_prev = Prev(); return; }
    const uint32_t a = dissidia_player_actor();
    if (!a || !ok(a, 0x12D0)) { g_prev = Prev(); return; }
    const uint32_t st = rd(a + 0x52Cu);
    if (!ok(st, 0x40)) { g_prev = Prev(); return; }
    const int32_t pend = static_cast<int32_t>(rd(st + 0x8u));
    const int hp = static_cast<int32_t>(rd(st + 0xCu)) - (pend > 0 ? pend : 0);
    const int brv = static_cast<int>(rd(st + 0x14u) & 0xFFFFu);
    const int hpmax = std::max(1, static_cast<int>(rd(a + 0x10B0u)));
    const float ex = rdf(st + 0x18u), assist = rdf(st + 0x1Cu);
    const bool exmode = ((g_ram[(a + 0x5B2u) & 0x07FFFFFFu] >> 2) & 1u) != 0;
    const bool burst = burst_running();
    const bool hit = in_reaction(a);
    std::snprintf(g_vals, sizeof g_vals, "hp %d->%d brv %d->%d ex %.0f->%.0f assist %.0f->%.0f scr %d", g_prev.hp, hp, g_prev.brv, brv, static_cast<double>(g_prev.ex), static_cast<double>(ex), static_cast<double>(g_prev.assist), static_cast<double>(assist), script_of(a));
    if (a != g_prev.actor) { g_prev = Prev{a, hp, brv, ex, assist, exmode, burst}; return; }   // a new fighter (battle start, tag-in): no rumble for the change itself
    if (g_prev.hp > 0 && hp <= 0) {
        static const S ko[] = {{1.f, 1.f, 280}, {0.75f, 0.6f, 240}, {0.45f, 0.3f, 260}, {0.2f, 0.1f, 300}};
        g_why = "KO"; play(ko, 1.f);
    } else if (hp < g_prev.hp) {
        const float sh = std::min(1.f, static_cast<float>(g_prev.hp - hp) / (hpmax * 0.3f));
        const S p[] = {{0.6f + 0.4f * sh, 0.45f + 0.4f * sh, 110}, {0.f, 0.f, 55}, {0.35f + 0.5f * sh, 0.2f + 0.3f * sh, 150 + static_cast<int>(200 * sh)}};
        g_why = "HP hit taken"; play(p, 0.6f + 0.35f * sh);
    } else if (brv < g_prev.brv && hit) {
        if (brv == 0) { static const S br[] = {{0.8f, 0.5f, 140}, {0.f, 0.f, 50}, {0.55f, 0.3f, 120}, {0.f, 0.f, 45}, {0.3f, 0.15f, 110}}; g_why = "broken"; play(br, 0.8f); }
        else {   // a Bravery hit; a slow drain in a reaction (-3 a frame) is no hit: at least 8 lost, one buzz per 110 ms at most
            static uint32_t last = 0; static int acc = 0;
            if (g_prev.brv - brv >= 8) acc += g_prev.brv - brv;   // a hit takes 8+ in one update; the drain takes 3
            const uint32_t now = SDL_GetTicks();
            if (acc >= 8 && now - last >= 110) { const float k = std::min(1.f, static_cast<float>(acc) / 600.f); const S p[] = {{0.1f * k, 0.25f + 0.25f * k, 60 + static_cast<int>(60 * k)}}; g_why = "Bravery hit taken"; play(p, 0.2f + 0.15f * k); last = now; acc = 0; }
            else if (now - last >= 400) acc = 0;   // a drain that never adds up to a hit is forgotten
        }
    } else if (!hit && brv == 0 && g_prev.brv > 0) {   // he spent his Bravery: an HP attack connected
        static const S hpa[] = {{0.55f, 0.75f, 90}, {0.f, 0.f, 40}, {0.3f, 0.4f, 130}};
        g_why = "HP attack landed"; play(hpa, 0.55f);
    } else if (!hit && brv > g_prev.brv + 8 && g_prev.brv >= 0) {   // Bravery taken from a foe (each hit of a combo; the slow refill toward base is smaller)
        static uint32_t last = 0; static int acc = 0;
        acc += brv - g_prev.brv;
        const uint32_t now = SDL_GetTicks();
        if (brv - g_prev.brv >= 900) { g_why = "big Bravery gain (break bonus)"; static const S bb[] = {{0.45f, 0.6f, 120}, {0.f, 0.f, 40}, {0.25f, 0.35f, 90}}; play(bb, 0.5f); last = now; acc = 0; }
        else if (now - last >= 110) {   // one tick per 110 ms at most: a multi-hit combo is a rattle, not a drone
            const float k = std::min(1.f, static_cast<float>(acc) / 400.f);
            const S p[] = {{0.f, 0.12f + 0.2f * k, 40 + static_cast<int>(30 * k)}};
            g_why = "Bravery hit landed"; play(p, 0.15f); last = now; acc = 0;
        }
    }
    if (burst && !g_prev.burst) {
        if (g_prev.exmode || exmode) { static const S hb[] = {{0.6f, 0.35f, 110}, {0.f, 0.f, 90}, {0.75f, 0.45f, 140}, {0.f, 0.f, 260}, {0.6f, 0.35f, 110}, {0.f, 0.f, 90}, {0.75f, 0.45f, 140}}; g_why = "own EX Burst"; play(hb, 0.85f); }
        else { static const S kn[] = {{0.5f, 0.2f, 120}, {0.f, 0.f, 100}, {0.5f, 0.2f, 160}}; g_why = "EX Burst (other)"; play(kn, 0.5f); }
    } else if (exmode && !g_prev.exmode) {
        static const S sw[] = {{0.15f, 0.1f, 90}, {0.3f, 0.25f, 90}, {0.5f, 0.45f, 110}, {0.8f, 0.7f, 170}};
        g_why = "EX Mode"; play(sw, 0.7f);
    }
    // 14 Dec (user: "controller vibration seems to be like 7 secs late"; "not all of them are delayed but most are"; "I didnt call any assist"): the assist
    // gauge also falls slowly without a call (5-7 a frame, idle), and every frame of that fall counted as an "assist call": the double tap restarted each frame
    // (313 of 327 events in the desktop log) and, at priority 0.30, kept the hit feedback (0.15-0.25) out the whole time. A call spends a whole share of the
    // gauge in one step ([AGAUGE]: -500 at once), so only a fall of 300+ in one frame is a call now. PSPRECOMP_RUMBLE_ASSIST_OLD=1: old (any fall of 5+).
    { static const bool as_old = std::getenv("PSPRECOMP_RUMBLE_ASSIST_OLD") != nullptr;
      if (g_prev.assist >= 0.f && assist < g_prev.assist - (as_old ? 5.f : 300.f) && !hit && !burst) {   // the assist gauge spent: an assist called
          static const S dt[] = {{0.f, 0.4f, 55}, {0.f, 0.f, 55}, {0.f, 0.4f, 55}};
          g_why = "assist call"; play(dt, 0.3f);
      }
    }
    g_prev = Prev{a, hp, brv, ex, assist, exmode, burst};
}
