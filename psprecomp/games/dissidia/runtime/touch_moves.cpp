// games/dissidia/runtime/touch_moves.cpp: which two-button moves the local player's fighter can use right now, for the
// on-screen move buttons (runtime/include/psp_touch.h psp_touch_set_moves).
//
// The answers come from the game's own tests (docs/battle-engine/ex-assist.md 4.3), called at the end of a logic frame.
// They only read the fighter (their locals go on the stack below the caller's), so online play and rollback see nothing.
// PSPRECOMP_TOUCH_MOVES_LOG=1 prints a line for every change of the answers or of the fighter's action.
#include "psp_env_hot.h"
#include "psp_game_module.h"
#include "psp_memory.h"
#include "psp_touch.h"
#include "recomp.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"

#include <SDL.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

uint32_t dissidia_player_actor();   // framerate.cpp
uint32_t dissidia_tagteam_local_fighter();   // tagteam.cpp
bool dissidia_comm_watching();   // comm_battle.cpp
int dissidia_tagteam_lock_enemies(uint32_t owner, uint32_t* out, int* ids);   // tagteam.cpp: standing enemies of a tag battle

namespace {
uint8_t* g_ram = nullptr;
uint32_t rd(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
uint8_t rb(uint32_t a) { return g_ram[psp_off(a)]; }
bool ok(uint32_t a, uint32_t n) { return psp_guest_user_ok(a, n); }

uint32_t call(recomp_context* ctx, uint32_t fn, uint32_t a0, uint32_t a1 = 0) {   // fn(a0, a1); 0 when the function is not loaded
    const FuncPtr f = psp_dispatch_probe_lookup(fn);
    if (!f) return 0;
    const recomp_context saved = *ctx;
    ctx->r[4] = static_cast<int32_t>(a0);
    ctx->r[5] = static_cast<int32_t>(a1);
    ctx->r[29] = static_cast<int32_t>(saved.r[29] - 256);
    f(g_ram, ctx);
    const uint32_t v = static_cast<uint32_t>(ctx->r[2]);
    *ctx = saved;
    return v;
}
}  // namespace

// framerate.cpp, at the end of a logic frame; running = a fight is running and not paused; scene = in the battle program without a pause menu.
// The buttons show in the fight itself (the battle manager's phase 3: not the intro or the finish); an EX Burst or a
// cinematic greys them, and so does a cut-in that stops the fighters (running turns false there).
void dissidia_touch_moves_frame(uint8_t* rdram, recomp_context* ctx, bool running, bool scene) {
    if (!psp_touch_enabled()) return;
    g_ram = rdram;
    const bool watching = psp_adhoc_in_session() && !dissidia_tagteam_local_fighter() && dissidia_comm_watching();   // a watcher has no fighter to move
    uint32_t a = running && !watching ? dissidia_player_actor() : 0u, mask = 0;
    const uint32_t bm = scene ? rd(0x089D6A10u) : 0u;
    const bool fight = a && ok(bm, 0x100) && rd(bm + 72u) == 3u && ok(a, 0x12D0) && ok(rd(a + 0x52Cu), 0x40) && ok(rd(a + 0x2F8u), 0x10) && ok(rd(a + 0x310u), 4);
    bool blocked = false;
    if (fight) {
        const uint32_t burst = rd(0x08A405E0u);                              // the EX Burst controller
        blocked = (ok(burst, 0x300) && rd(burst + 0x278u) != 0) || (rb(a + 0x5B1u) & 0x80u);   // an EX Burst, a cinematic
    }
    bool ex_mode = false;
    static bool many = false;   // this fight had several opponents on the stage at once (one falling does not take the buttons away)
    if (fight && !blocked) {
        const auto set = [&](PspTouchMove m, bool on) { if (on) mask |= 1u << m; };
        set(PSP_TOUCH_DODGE, call(ctx, 0x08AB344Cu, a) != 0);
        set(PSP_TOUCH_DASH, call(ctx, 0x08B2FBCCu, a) != 0 && !(rb(a + 0x5B6u) & 0x80u) && call(ctx, 0x08A52FE4u, a) != 0xFFFFFFFFu);
        if (ok(rd(a + 0x1108u), 0x600)) {
            set(PSP_TOUCH_ASSIST_BRV, call(ctx, 0x08B3418Cu, a) != 0);
            set(PSP_TOUCH_ASSIST_HP, call(ctx, 0x08B341E8u, a) != 0);
        }
        ex_mode = (rb(a + 0x5B2u) & 4u) != 0;
        set(PSP_TOUCH_EX, ex_mode ? !(rb(a + 0x5B7u) & 2u) && !(rb(rd(a + 0x2F8u) + 8u) & 4u) && (call(ctx, 0x08B2FAECu, a) != 0 || ((rb(a + 0x195u) & 2u) && !(rb(a + 0x5B4u) & 2u)))
                                  : call(ctx, 0x08B337A0u, a) != 0);
        // lock-on: something to switch to, or the lock is off (or on the core) and there is someone to take it back to
        const uint32_t L = rd(a + 0x5ACu), h1 = ok(L, 0x200) ? rd(L + 304u) : 0u;
        if (ok(h1, 0x40)) {
            uint32_t f[6]; int ids[6];
            const int n = dissidia_tagteam_lock_enemies(a, f, ids);
            many = many || n >= 2;
            const bool on = rd(L + 264u) == 1u && rd(h1 + 28u) != 2u;
            const bool core = call(ctx, 0x08B40A50u, h1, L) != 0;   // an EX or summon core is out: holding any of them locks it
            set(PSP_TOUCH_LOCK_LEFT, core || n >= 2 || (n == 1 && !on));
            set(PSP_TOUCH_LOCK_RIGHT, core || n >= 2 || (n == 1 && !on));
            set(PSP_TOUCH_LOCK_NEAREST, core || n >= 2 || !on);
        }
    }
    static bool show = false;
    show = fight || (show && scene && !watching && ok(bm, 0x100) && rd(bm + 72u) == 3u);
    if (!show) many = false;
    psp_touch_set_moves(show, mask, ex_mode, !many);
    static const bool lg = ENV_HOT("PSPRECOMP_TOUCH_MOVES_LOG") != nullptr;
    static uint32_t prev = ~0u;
    const uint32_t script = fight ? rd(a + 0x180u) & 0xFFFFu : 0u;
    const uint32_t now = mask | (show ? 0x200u : 0u) | (ex_mode ? 0x400u : 0u) | (many ? 0x800u : 0u) | script << 16;
    if (lg && now != prev) {
        prev = now;
        std::fprintf(stderr, "[TOUCHMOVES] t=%u fight %d:%s%s%s%s%s%s%s%s%s script %d\n", static_cast<unsigned>(SDL_GetTicks()), show, mask & 1u ? " dodge" : "",
                     mask & 2u ? " dash" : "", mask & 4u ? " brv" : "", mask & 8u ? " hp" : "", mask & 16u ? " ex" : "", mask & 32u ? " left" : "", mask & 64u ? " right" : "",
                     mask & 128u ? " nearest" : "", ex_mode ? " (ex mode)" : many ? " (several opponents)" : "", static_cast<int>(script));
    }
}
