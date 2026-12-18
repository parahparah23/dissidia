// games/dissidia/runtime/input.cpp — continuous analogue stick direction for Dissidia 012.
//
// The EBOOT's stick processor FUN_08872138 (called from the pad poll FUN_08871E24 each frame with
// a0 = pad.stick vector (0x08C15BB0 in our runs, pad object 0x08C15B90 + 0x20) and a1 = {lx, ly}
// as floats 0..255) works PER AXIS:
//     v = a1[i] - 127.5;  v -= pad.deadzone (float at pad+0x258, default 100.0 = 78% of travel);
//     clamp at 0 (and set the virtual D-pad bit for that axis);  v /= (127.5 - deadzone)
// then normalises the 2-vector: stick vector = (dir.x, dir.y, 0, min(|v|, 1)).
// With a 78% per-axis dead zone, any direction whose weaker axis is below 100/127.5 collapses onto the
// other axis: on a PSP nub (square gate) that leaves 8 usable directions; on a modern circular-gate stick
// (diagonals never exceed ~90/90 of 127.5) it leaves only 4 cardinal directions. That is the "characters
// snap to fixed angles" effect, and it is entirely in the game, not in our pass-through of the 8-bit
// stick.
//
// Fix: wrap FUN_08872138, let the original run (it still produces the virtual D-pad bits returned in
// v0/v1 that menus use, and any side effects), then overwrite the stick vector with a radial version:
//     m = |{lx,ly} - 127.5| / 127.5
//     m < PSPRECOMP_ANALOG_DEADZONE (default 0.20)  ->  (0,0,0,0)
//     else  (dx/|d|, dy/|d|, 0, min(1, (m - dz) / (1 - dz)))
// i.e. the same vector layout/semantics (unit direction + magnitude 0..1; y down-positive), but with the
// true angle. Consumers keep mapping magnitude to speed as the game always did.
//
// PSPRECOMP_ANALOG_FULL=0 restores the original 8-way behaviour. PSPRECOMP_ANALOG_LOG=<n> logs n stick
// updates (raw, game vector, replacement).
//
// Walking direction. The vector above is not what steers a walk: the walker's input, ovl_battle FUN_08B38A0C
// (a0 = out, a1 = walker, a2 = its pad, a3 = camera; called each frame from FUN_08B36D2C on the world map and for the
// player's fighter in battle), asks the pad for the four logical walk bits and builds a camera-space step from them
// (sp+0x40: x = +-1, z = +-1, or y with walker+0x5B1 bit 0x20), then turns it by the inverted camera matrix
// (FUN_0885EA88 .. FUN_089A3F40) or copies it (FUN_089A3BC8, walker+0x5B1 bit 0x40) and normalises it. So every walk goes
// one of eight ways whatever the stick says. Found by VCKing101 (https://github.com/VCKing101/Dissidia012-pc,
// docs/port/analog-movement.md, MIT); this is our own code from those notes.
// Fix: while FUN_08B38A0C runs for the LogicalPad of raw[0] (the hardware pad) with the stick pushed, the first of FUN_0885EA88 / FUN_089A3BC8
// called from its frame rewrites the step at sp+0x40 to the stick's own direction (the pad's +0x20 vector, the radial
// one written above). Everything after it (camera, normalisation, walker+0x5B0 flags from the 8-way bits) is the game's.
// The walk still starts when the game sees a walk bit. On the world map and in battle (never while the pads are fed by
// the online exchange or a replay). A saved battle replay records just the 8-way bits, so a fight steered by the stick
// can play back a little differently. PSPRECOMP_ANALOG_WALK=0 turns it off, PSPRECOMP_ANALOG_WALK_BATTLE=0 keeps battle
// 8-way, PSPRECOMP_ANALOG_WALK_LOG=<n> logs n replaced steps, PSPRECOMP_ANALOG_WALK_OUTLOG=<n> the walk's world output.
//
// Camera follow. The world map's free camera (ovl_battle FUN_08B3F7F4: a0 = yaw block, yaw at +8; a1 = camera, owner at +248)
// turns its yaw toward the walker's facing (owner+0x90, through the atan2 FUN_089A457C) by up to the row's cap (0.05 rad) a frame,
// with no dead zone. With the 8-way walk a push near straight up walked straight up; with the stick's own angle the facing is a few
// degrees off, the camera turns, the camera-relative walk turns with it and the camera spins (VCKing101 measured 172 deg/s for a
// 15 degree push, docs/port/analog-movement.md section 7). Fix, as theirs: while the follow runs for the walker whose last walk step
// was ours, its atan2 result is moved so that the angle it turns toward is 0 within PSPRECOMP_ANALOG_FOLLOW_ZONE degrees of straight
// ahead, rises to the cap over a ramp of half the zone, and is the game's beyond that. Default 180: the camera does not follow the
// analogue walk at all (the right stick turns it; walking with the D-pad keeps the game's follow). 22.5 is VCKing101's zone (straight
// back, the sides and diagonals turn as in the game), 0 the game's follow.

#include "psp_game_module.h"
#include "psp_memory.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include <algorithm>
#include "hle/psp_hle_adhoc.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>

extern std::atomic<bool> g_ge_resim;   // psp_render_queue.cpp: a rollback re-simulation is running

float dissidia_camera_turn();   // camera.cpp
bool dissidia_comm_link_active();   // comm_battle.cpp
bool dissidia_ttnet_running();      // tagteam_net.cpp: the tag battle's own lock-step

namespace {

constexpr uint32_t STICK_PROCESS = 0x08872138u;
FuncPtr g_orig = nullptr;
uint8_t* g_ram = nullptr;
float g_dz = 0.20f;
bool g_full = true, g_online_old = false;   // PSPRECOMP_ANALOG_FULL, PSPRECOMP_ONLINE_INPUT_OLD
int g_log = 0;

float rdf(uint32_t a) { float f; std::memcpy(&f, g_ram + psp_off(a), 4); return f; }
void wrf(uint32_t a, float f) { gw_memcpy(g_ram, g_ram + psp_off(a), &f, 4); }

// The game's own 8-way processing (the virtual D-pad bits it returns, which battle movement and the dash / step
// commands read) needs a PSP nub's square gate: a modern stick's circular gate never reaches 78% on both axes at
// a diagonal, so only the four cardinal bits ever fire. In battle the original is run on a square-gate version of
// the stick (the circle stretched to the square: same angle, same size by the max norm) with the game's per-axis
// dead zone lowered to PSPRECOMP_ANALOG_DPAD_ZONE (default 0.35 of travel), which makes eight even sectors.
// PSPRECOMP_ANALOG_8WAY=0 turns this off.
constexpr uint32_t OVL_BASE = 0x089DD4C0u;      // resident overlay id (1 = battle)
constexpr uint32_t PAD_DEADZONE = 0x258u;       // float in the pad object (stick vector is at pad + 0x20)
bool g_8way = true, g_move_rel = true;   // g_move_rel: PSPRECOMP_CAM_MOVE_REL=0 leaves the stick in the game's own frame
float g_dpad_zone = 0.35f;

// Lock-step battles (Communications mode): the stick turn below is view state (how far THIS player's free camera / held
// camera is turned from the game's camera), so it may only touch the local player's own stick before it is sent, never
// the stick the battle simulates with. In a lock-step battle the net object (FUN_0890D664) reads the local pad and packs
// it into the 16-bit input word with NET_PACK (FUN_0890CE58), which calls the stick processor once for the local stick
// (the stick survives only as its 4 virtual D-pad bits); every machine then unpacks every player's word into the pad
// slots (FUN_0890D090: the stick becomes 0x00 / 0x80 / 0xFF per axis) and runs the stick processor on each slot. Turning
// those slot sticks by the local view (as this hook did) turned BOTH players' sticks by a different angle on each
// machine: a desync whenever a view was turned (right stick) or held (no lock-on, e.g. after a knockdown).
// So in a lock-step battle the turn is applied only inside NET_PACK (it becomes part of the input every machine gets).
constexpr uint32_t NET_PACK = 0x0890CE58u;
FuncPtr g_orig_pack = nullptr;
bool g_in_pack = false, g_net_battle = false, g_legacy_turn = false;   // g_legacy_turn: PSPRECOMP_NET_VIEW_STICK=1, the old behaviour (A/B tests only)   // g_net_battle: NET_PACK ran in this battle (cleared outside the battle overlay)
void dissidia_net_pack(uint8_t* rdram, recomp_context* ctx) {
    g_net_battle = true; g_in_pack = true;
    g_orig_pack(rdram, ctx);
    g_in_pack = false;
}

void dissidia_stick_process(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t out = static_cast<uint32_t>(ctx->r[4]), in = static_cast<uint32_t>(ctx->r[5]);
    float lx = rdf(in), ly = rdf(in + 4);
    uint32_t id = 0;
    std::memcpy(&id, g_ram + psp_off(OVL_BASE), 4);
    // An injected pad (an online battle: raw pad +0x50 == 1) is the same bytes on every copy. It must come out the same on every
    // copy too: it is never turned by this copy's camera (the sender turns its own stick before sending, comm_battle.cpp) and,
    // while our pad link runs, it is processed with the default constants whatever this copy's settings say.
    uint32_t mode = 0;
    std::memcpy(&mode, g_ram + psp_off((out - 0x20u + 0x50u)), 4);
    const bool injected = mode == 1u;
    // Online, the exchanged pads are processed the same way on every copy, whatever this copy's stick settings say; with full-angle movement off, this copy's own pads
    // (and replays) still take the game's own processing. PSPRECOMP_ONLINE_INPUT_OLD=1: old (the settings decide online too: out of sync with a copy set otherwise).
    const bool online = injected && !g_online_old && psp_adhoc_in_session();
    if (!g_full && !(online && id == 1)) { g_orig(rdram, ctx); return; }
    if (!g_full) { static bool said = false; if (!said) { said = true; std::fprintf(stderr, "[INPUT] online fight: full-angle analogue movement falls back to the default (on), the same on every copy; the setting applies offline\n"); } }
    if (injected && id == 1 && psp_adhoc_retail_mode()) { g_orig(rdram, ctx); return; }   // PPSSPP-compatible mode, Extras off: the game's own stick processing of the exchanged pads (retail peers run it too; ours below differs in the last digits)
    const bool fixed = injected && (dissidia_comm_link_active() || dissidia_ttnet_running() || online);   // our pad link, the tag lock-step, any online exchange
    const float dz = fixed ? 0.20f : g_dz, dpad_zone = fixed ? 0.35f : g_dpad_zone;
    if (id != 1) g_net_battle = false;
    const bool lockstep = !g_legacy_turn && (g_net_battle || psp_adhoc_in_session());
    if (g_move_rel && id == 1 && !injected && (!lockstep || g_in_pack)) {
        // The free camera (camera.cpp) turns the view away from the game's own camera, but the game still reads the stick
        // in its own frame (behind the fighter, towards the opponent): without this "up" would not go into the screen.
        // The stick is turned by the same angle the view was turned to the right (right and forward are the stick's x and -y).
        const float psi = dissidia_camera_turn();
        if (psi != 0.f) {
            const float sx = (lx - 127.5f) / 127.5f, sf = -(ly - 127.5f) / 127.5f;   // right, forward
            const float c = std::cos(psi), sn = std::sin(psi);
            const float mx = sx * c + sf * sn, mf = -sx * sn + sf * c;
            lx = 127.5f + mx * 127.5f;
            ly = 127.5f - mf * 127.5f;
            wrf(in, lx); wrf(in + 4, ly);
        }
    }
    if ((g_8way || fixed) && id == 1) {
        const float dx = lx - 127.5f, dy = ly - 127.5f;
        const float ax = std::fabs(dx), ay = std::fabs(dy), linf = ax > ay ? ax : ay;
        float sx = dx, sy = dy;
        if (linf > 1e-3f) {
            const float k = std::sqrt(dx * dx + dy * dy) / linf;   // 1 on an axis, up to sqrt 2 on a diagonal
            sx = dx * k; sy = dy * k;
            if (sx > 127.5f) sx = 127.5f; else if (sx < -127.5f) sx = -127.5f;
            if (sy > 127.5f) sy = 127.5f; else if (sy < -127.5f) sy = -127.5f;
        }
        const uint32_t dz_addr = out - 0x20u + PAD_DEADZONE;
        const float dz_was = rdf(dz_addr);
        wrf(in, 127.5f + sx); wrf(in + 4, 127.5f + sy);
        wrf(dz_addr, dpad_zone * 127.5f);
        g_orig(rdram, ctx);
        wrf(dz_addr, dz_was);
        wrf(in, lx); wrf(in + 4, ly);
    } else {
        g_orig(rdram, ctx);   // v0/v1 (virtual D-pad bits) are left exactly as the game computed them
    }
    const float dx = lx - 127.5f, dy = ly - 127.5f;
    const float len = std::sqrt(dx * dx + dy * dy);
    const float m = len / 127.5f;
    float ox = 0.f, oy = 0.f, w = 0.f;
    if (m >= dz && len > 1e-3f) {
        ox = dx / len; oy = dy / len;
        w = (m - dz) / (1.f - dz);
        if (w > 1.f) w = 1.f;
    }
    if (g_log > 0 && (std::fabs(dx) > 3.f || std::fabs(dy) > 3.f)) {
        g_log--;
        std::fprintf(stderr, "[STICK] raw=(%.0f,%.0f) angle=%.1f game=(%.3f,%.3f,%.3f) -> (%.3f,%.3f,%.3f)\n", lx, ly,
            std::atan2(dx, -dy) * 57.29578f, rdf(out), rdf(out + 4), rdf(out + 12), ox, oy, w);
    }
    wrf(out, ox); wrf(out + 4, oy); wrf(out + 8, 0.f); wrf(out + 12, w);
}

// ---- walking direction (see the top of the file) ----
constexpr uint32_t WALK_INPUT = 0x08B38A0Cu;    // ovl_battle
constexpr uint32_t CAM_MATRIX = 0x0885EA88u;    // first call after the step is built (camera path)
constexpr uint32_t VEC_COPY = 0x089A3BC8u;      // first call after the step is built (no-camera path)
constexpr uint32_t WALK_FRAME = 336u;           // FUN_08B38A0C's stack frame; the step is at sp+0x40
constexpr uint32_t LOGICAL_PAD_VT = 0x089C96E8u, PAD_MGR = 0x08C15B90u, BATTLE_OBJ = 0x089D6A10u;
FuncPtr g_orig_walk = nullptr, g_orig_cam_matrix = nullptr, g_orig_vec_copy = nullptr;
bool g_walk_battle = true, g_walk_local = true;
int g_walk_log = 0;
uint32_t g_walk_sp = 0, g_walk_walker = 0;   // set only while an eligible FUN_08B38A0C runs
float g_walk_dx = 0.f, g_walk_dy = 0.f;
bool g_walk_sync = false;   // this walk's direction comes from the lock-step's synced heading: the camera's follow stays the game's own (it is simulation state online)
uint32_t g_last_walker = 0;          // walker of the last FUN_08B38A0C call, and whether its step was ours
bool g_last_walk_analog = false;

uint32_t rdw(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }

// The tag team lock-step (tagteam_net.cpp) delivers every slot pad's analog heading with its input word: the stick direction quantised to round(31 * unit) per axis,
// identical on every machine, set for the frame about to be simulated (the pads are rewritten before every simulated frame, also in a re-simulation). Walking then
// follows it instead of the 8 virtual D-pad directions. PSPRECOMP_TTLOCK_HEADING_OLD=1: none (8-way online as before).
struct SyncHeading { bool valid = false; float nx = 0.f, ny = 0.f; };
SyncHeading g_sync_heading[2];
int heading_slot(uint32_t pad) { return pad == PAD_MGR ? 0 : pad == PAD_MGR + 0x60u ? 1 : -1; }

bool walk_eligible(uint32_t pad) {
    if (!pad || rdw(pad + 0x34u) != LOGICAL_PAD_VT) return false;           // a CPU brain's or the null pad: the game's way
    if ((rdw(pad + 0x44u) & 1u) || !rdw(pad + 0x4Cu)) return false;         // disabled, or no action map
    if (rdw(PAD_MGR + 0x264u) & 3u) return false;                           // replay playback / muted
    const uint32_t src = rdw(pad + 0x40u);
    if (src != PAD_MGR && src != PAD_MGR + 0x60u) return false;             // a player's raw pad (raw[0] / raw[1]), not a CPU's
    if (rdw(src + 0x50u) == 1u) {                                           // injected: an online battle or a replay
        if (!dissidia_comm_link_active()) {                                 // the game's exchange (8-way words) or a replay
            const int hs = heading_slot(src);                               // the tag lock-step: the synced analog heading of this slot's pad
            if (hs < 0 || !g_sync_heading[hs].valid || !dissidia_ttnet_running()) return false;
        }
    } else if (src != PAD_MGR) {
        return false;                                                       // raw[1] reads no hardware
    }
    const uint32_t bo = rdw(BATTLE_OBJ);
    const bool battle = bo && (rdw(bo + 0x38u) || rdw(bo + 0x3Cu));         // the world map's battle object has no fighters
    const bool linked = !g_online_old && rdw(src + 0x50u) == 1u;            // the online pad link: the same way on every copy
    if (!linked && (!g_walk_local || (battle && !g_walk_battle))) return false;
    return rdf(pad + 0x2Cu) > 0.f;                                          // stick past the radial dead zone
}

// PSPRECOMP_ANALOG_WALK_OUTLOG=<n>: the walk's world-space output for the hardware pad's walker, hook on or off (diagnostics).
int g_out_log = 0;
void walk_log_out(uint32_t pad, uint32_t out) {
    if (g_out_log <= 0 || !pad || rdw(pad + 0x40u) != PAD_MGR) return;
    const float x = rdf(out), z = rdf(out + 8);
    if (x == 0.f && z == 0.f) return;
    g_out_log--;
    std::fprintf(stderr, "[WALKOUT] walker=%08X out=(%.3f,%.3f) heading %.1f analog=%d\n", g_last_walker, x, z,
                 std::atan2(x, z) * 57.29578f, (int)g_last_walk_analog);
}

void walk_input_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t pad = static_cast<uint32_t>(ctx->r[6]);
    const uint32_t out_vec = static_cast<uint32_t>(ctx->r[4]);
    g_last_walker = static_cast<uint32_t>(ctx->r[5]);
    g_last_walk_analog = false;
    if (!walk_eligible(pad)) { g_orig_walk(rdram, ctx); walk_log_out(pad, out_vec); return; }
    const uint32_t prev_sp = g_walk_sp, prev_walker = g_walk_walker;
    const float pdx = g_walk_dx, pdy = g_walk_dy;
    g_walk_sp = static_cast<uint32_t>(ctx->r[29]) - WALK_FRAME;
    g_walk_walker = static_cast<uint32_t>(ctx->r[5]);
    g_walk_dx = rdf(pad + 0x20u); g_walk_dy = rdf(pad + 0x24u); g_walk_sync = false;
    if (rdw(rdw(pad + 0x40u) + 0x50u) == 1u && !dissidia_comm_link_active()) { const int hs = heading_slot(rdw(pad + 0x40u)); if (hs >= 0 && g_sync_heading[hs].valid) { g_walk_dx = g_sync_heading[hs].nx; g_walk_dy = g_sync_heading[hs].ny; g_walk_sync = true; } }
    g_orig_walk(rdram, ctx);
    g_walk_sp = prev_sp; g_walk_walker = prev_walker; g_walk_dx = pdx; g_walk_dy = pdy;
    walk_log_out(pad, out_vec);
}

// Called at the first of FUN_0885EA88 / FUN_089A3BC8 from the walk's own frame: the step is complete at sp+0x40.
void walk_replace_step(const recomp_context* ctx) {
    if (!g_walk_sp || static_cast<uint32_t>(ctx->r[29]) != g_walk_sp) return;
    const uint32_t v = g_walk_sp + 0x40u;
    const float x = rdf(v), y = rdf(v + 4), z = rdf(v + 8);
    if (x == 0.f && y == 0.f && z == 0.f) return;                            // not walking this frame
    const bool vertical = (g_ram[psp_off((g_walk_walker + 0x5B1u))] & 0x20u) != 0;
    const float nx = g_walk_dx, nf = g_walk_dy;                              // stick: x right, y down = towards the camera
    // (11 Dec) PSPRECOMP_ANALOG_WALK_LOG logs played frames only: with rollback on by default a re-simulated pass walks the same steps again, and its repeats made
    // the two copies' logs differ (mp_analog_walk) with no difference in the game.
    if (g_walk_log > 0 && !::g_ge_resim.load(std::memory_order_relaxed)) {
        g_walk_log--;
        std::fprintf(stderr, "[WALK] walker=%08X step (%.0f,%.0f,%.0f) -> (%.3f,%.3f,%.3f) stick angle %.1f\n", g_walk_walker, x, y, z,
                     nx, vertical ? -nf : 0.f, vertical ? 0.f : nf, std::atan2(nx, -nf) * 57.29578f);
    }
    wrf(v, nx);
    if (vertical) { wrf(v + 4, -nf); wrf(v + 8, 0.f); } else { wrf(v + 4, 0.f); wrf(v + 8, nf); }
    g_walk_sp = 0;   // once per walk call
    g_last_walk_analog = !g_walk_sync;
}

// ---- camera follow dead zone ----
constexpr uint32_t FREE_CAM_INPUT = 0x08B3F7F4u;   // ovl_battle
constexpr uint32_t ATAN2 = 0x089A457Cu;            // f0 = atan2(f12, f13)
FuncPtr g_orig_free_input = nullptr, g_orig_atan2 = nullptr;
float g_follow_zone = 180.f * 0.017453293f;   // default: no follow at all (the right stick turns the camera)
uint32_t g_follow_owner = 0, g_follow_yaw = 0;   // set while FUN_08B3F7F4 runs for that walker
int g_follow_log = 0;

void free_input_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t yaw_blk = static_cast<uint32_t>(ctx->r[4]), cam = static_cast<uint32_t>(ctx->r[5]);
    const uint32_t owner = cam ? rdw(cam + 248u) : 0;
    if (!owner || owner != g_last_walker || !g_last_walk_analog) { g_orig_free_input(rdram, ctx); return; }
    g_follow_owner = owner; g_follow_yaw = yaw_blk;
    g_orig_free_input(rdram, ctx);
    g_follow_owner = 0; g_follow_yaw = 0;
}

float wrap_pi(float a) {
    const float two_pi = 6.2831853f;
    while (a > 3.14159265f) a -= two_pi;
    while (a <= -3.14159265f) a += two_pi;
    return a;
}

void atan2_hook(uint8_t* rdram, recomp_context* ctx) {
    if (!g_follow_owner) { g_orig_atan2(rdram, ctx); return; }
    // Only the follow's own call: atan2(-facing.x, -facing.z) of the owner.
    const float a = ctx->f[12], b = ctx->f[13];
    const bool follow = a == -rdf(g_follow_owner + 0x90u) && b == -rdf(g_follow_owner + 0x98u);
    g_orig_atan2(rdram, ctx);
    if (!follow) return;
    const float yaw = rdf(g_follow_yaw + 8u), target = ctx->f[0];
    const float diff = wrap_pi(target - yaw), ad = std::fabs(diff);
    float cap = rdf(static_cast<uint32_t>(ctx->r[18]) + 32u);   // the follow's per-frame cap (read the same way right after this call)
    if (!(cap > 0.f && cap < 1.f)) cap = 0.05f;
    const float ramp = std::max(g_follow_zone * 0.5f, cap);
    float fed = diff;
    if (ad <= g_follow_zone) fed = 0.f;
    else if (ad < g_follow_zone + ramp) fed = std::copysign(cap * (ad - g_follow_zone) / ramp, diff);
    if (g_follow_log > 0 && fed != diff) {
        g_follow_log--;
        std::fprintf(stderr, "[FOLLOW] yaw %.1f target %.1f diff %.2f -> %.2f deg (cap %.2f)\n", yaw * 57.29578f, target * 57.29578f,
                     diff * 57.29578f, fed * 57.29578f, cap * 57.29578f);
    }
    ctx->f[0] = yaw + fed;
}

void cam_matrix_hook(uint8_t* rdram, recomp_context* ctx) { walk_replace_step(ctx); g_orig_cam_matrix(rdram, ctx); }
void vec_copy_hook(uint8_t* rdram, recomp_context* ctx) { walk_replace_step(ctx); g_orig_vec_copy(rdram, ctx); }

}  // namespace

// A rollback re-simulation (tagteam_net.cpp dissidia_ttrb_resim_*) rewrites the pads of the past frames: the live frame's headings are put back when it ends.
static SyncHeading g_sync_heading_saved[2];
void dissidia_input_heading_save() { g_sync_heading_saved[0] = g_sync_heading[0]; g_sync_heading_saved[1] = g_sync_heading[1]; }
void dissidia_input_heading_restore() { g_sync_heading[0] = g_sync_heading_saved[0]; g_sync_heading[1] = g_sync_heading_saved[1]; }
void dissidia_input_sync_heading(uint32_t pad, uint32_t word) {   // tagteam_net.cpp, once per pad write
    const int hs = heading_slot(pad); if (hs < 0) return;
    SyncHeading& h = g_sync_heading[hs];
    h.valid = false;
    static const bool walk_off = std::getenv("PSPRECOMP_TTLOCK_HEADING_WALK_OFF") != nullptr;   // test: the heading travels but is not used
    if (!(word & (1u << 28)) || g_online_old || walk_off) return;
    const int qx = static_cast<int>((word >> 16) & 63u) - 32, qy = static_cast<int>((word >> 22) & 63u) - 32;
    const float len = std::sqrt(static_cast<float>(qx * qx + qy * qy));
    if (len < 1.f) return;
    h.nx = static_cast<float>(qx) / len; h.ny = static_cast<float>(qy) / len; h.valid = true;
}

// The free camera's turn applied to a stick sample (the same turn dissidia_stick_process gives this copy's own pad): for the
// online pad link, which turns this copy's stick before sending it so every copy injects the same bytes.
void dissidia_input_turn_stick(uint8_t* lx, uint8_t* ly) {
    if (!g_ram || !g_move_rel) return;
    uint32_t id = 0;
    std::memcpy(&id, g_ram + psp_off(OVL_BASE), 4);
    if (id != 1) return;
    const float psi = dissidia_camera_turn();
    if (psi == 0.f) return;
    const float sx = (*lx - 127.5f) / 127.5f, sf = -(*ly - 127.5f) / 127.5f;
    const float c = std::cos(psi), sn = std::sin(psi);
    const float mx = sx * c + sf * sn, mf = -sx * sn + sf * c;
    const float x = 127.5f + mx * 127.5f, y = 127.5f - mf * 127.5f;
    *lx = static_cast<uint8_t>(std::lround(std::fmin(255.f, std::fmax(0.f, x))));
    *ly = static_cast<uint8_t>(std::lround(std::fmin(255.f, std::fmax(0.f, y))));
}

extern FuncPtr ovl_battle_lookup(uint32_t vaddr);

void dissidia_input_install(uint8_t* rdram) {
    const char* e = std::getenv("PSPRECOMP_ANALOG_FULL");
    g_full = !(e && e[0] == '0');
    g_online_old = std::getenv("PSPRECOMP_ONLINE_INPUT_OLD") != nullptr;
    if (!g_full) std::fprintf(stderr, "[INPUT] analogue stick: original 8-way processing (PSPRECOMP_ANALOG_FULL=0)%s\n", g_online_old ? "" : "; online fights process the stick as every copy does");
    if (!g_full && g_online_old) return;
    g_ram = rdram;
    if ((e = std::getenv("PSPRECOMP_ANALOG_8WAY")) && e[0] == '0') g_8way = false;
    if ((e = std::getenv("PSPRECOMP_CAM_MOVE_REL")) && e[0] == '0') g_move_rel = false;
    g_legacy_turn = (e = std::getenv("PSPRECOMP_NET_VIEW_STICK")) && e[0] == '1';
    if ((e = std::getenv("PSPRECOMP_ANALOG_DPAD_ZONE"))) g_dpad_zone = static_cast<float>(std::atof(e));
    if (g_dpad_zone < 0.05f) g_dpad_zone = 0.05f; else if (g_dpad_zone > 0.78f) g_dpad_zone = 0.78f;
    if ((e = std::getenv("PSPRECOMP_ANALOG_DEADZONE"))) g_dz = static_cast<float>(std::atof(e));
    if (g_dz < 0.f) g_dz = 0.f; else if (g_dz > 0.9f) g_dz = 0.9f;
    if ((e = std::getenv("PSPRECOMP_ANALOG_LOG"))) g_log = std::atoi(e);
    g_orig = psp_dispatch_probe_lookup(STICK_PROCESS);
    if (!g_orig) { std::fprintf(stderr, "[INPUT] stick hook NOT installed\n"); return; }
    psp_dispatch_register(STICK_PROCESS, dissidia_stick_process);
    if ((g_orig_pack = psp_dispatch_probe_lookup(NET_PACK))) psp_dispatch_register(NET_PACK, dissidia_net_pack);
    else std::fprintf(stderr, "[INPUT] lock-step pack hook NOT installed: the camera turn stays off in lock-step battles\n");
    std::fprintf(stderr, "[INPUT] continuous analogue stick direction (dead zone %.2f)\n", g_dz);

    g_walk_local = g_full && !((e = std::getenv("PSPRECOMP_ANALOG_WALK")) && e[0] == '0');
    if (!g_walk_local) { std::fprintf(stderr, "[INPUT] walking: original 8 ways\n"); if (g_online_old) return; }
    if ((e = std::getenv("PSPRECOMP_ANALOG_WALK_BATTLE"))) g_walk_battle = e[0] != '0';
    if ((e = std::getenv("PSPRECOMP_ANALOG_WALK_LOG"))) g_walk_log = std::atoi(e);
    if ((e = std::getenv("PSPRECOMP_ANALOG_WALK_OUTLOG"))) g_out_log = std::atoi(e);
    g_orig_walk = ovl_battle_lookup(WALK_INPUT);
    g_orig_cam_matrix = psp_dispatch_probe_lookup(CAM_MATRIX);
    g_orig_vec_copy = psp_dispatch_probe_lookup(VEC_COPY);
    if (!g_orig_walk || !g_orig_cam_matrix || !g_orig_vec_copy) { std::fprintf(stderr, "[INPUT] walk hook NOT installed\n"); return; }
    psp_dispatch_register(WALK_INPUT, walk_input_hook);
    psp_dispatch_register(CAM_MATRIX, cam_matrix_hook);
    psp_dispatch_register(VEC_COPY, vec_copy_hook);
    if (!g_walk_local) return;
    std::fprintf(stderr, "[INPUT] analogue walking direction (world map%s)\n", g_walk_battle ? " and battle" : "");

    if ((e = std::getenv("PSPRECOMP_ANALOG_FOLLOW_ZONE"))) g_follow_zone = static_cast<float>(std::atof(e)) * 0.017453293f;
    if (g_follow_zone > 180.f * 0.017453293f) g_follow_zone = 180.f * 0.017453293f;
    if ((e = std::getenv("PSPRECOMP_ANALOG_FOLLOW_LOG"))) g_follow_log = std::atoi(e);
    if (g_follow_zone <= 0.f) return;
    g_orig_free_input = ovl_battle_lookup(FREE_CAM_INPUT);
    g_orig_atan2 = psp_dispatch_probe_lookup(ATAN2);
    if (!g_orig_free_input || !g_orig_atan2) { std::fprintf(stderr, "[INPUT] camera follow zone NOT installed\n"); return; }
    psp_dispatch_register(FREE_CAM_INPUT, free_input_hook);
    psp_dispatch_register(ATAN2, atan2_hook);
    if (g_follow_zone >= 3.14159f) std::fprintf(stderr, "[INPUT] world map camera does not follow the analogue walk (right stick turns it)\n");
    else std::fprintf(stderr, "[INPUT] camera follow dead zone %.1f deg for the analogue walk\n", g_follow_zone * 57.29578f);
}
