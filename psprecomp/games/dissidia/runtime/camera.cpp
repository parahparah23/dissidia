// games/dissidia/runtime/camera.cpp — analogue right-stick camera for Dissidia 012 battles.
//
// How the battle camera works (reverse-engineered, see games/dissidia/CAMERA.md):
//   * The camera manager (a0 of ovl_battle FUN_08B3CA24, one per battle; 0x09AE8C70 in our runs)
//     is itself a camera object: view matrix at +0x00, eye +0x40, target +0x50, up +0x60, proj at
//     +0xC0.... FUN_08B3CA24 runs once per frame: it blends up to 8 camera-mode slots
//     (objects at manager+0x6D0[i]; d-pad rotation, lock-on framing, ... all live in those modes),
//     producing a final eye/target/up on its own stack (sp+0xA0 eye, sp+0xB0 target, sp+0x30 up),
//     then calls   SetEye(mgr,&eye) SetTarget(mgr,&tgt) SetUp(mgr,&up) BuildLookAt(mgr)   (FUN_0885EAA8 /
//     EAC4 / EAE0 / E860), adds a shake offset, repeats the four calls, and copies the result to the render
//     camera (FUN_088A5F1C).
//   * We wrap FUN_08B3CA24 (to learn the manager and run once per frame) and the EBOOT's SetEye
//     (FUN_0885EAA8): on the first SetEye(mgr, ...) of each update we rotate the eye vector, in place on
//     the guest stack, about the target (which sits 0x10 after the eye on the same stack frame) by the
//     accumulated stick offset. Everything downstream (lookAt, shake, the copy-out to the render camera FUN_088A5F1C
//     and to the global camera [0x089D5EC0]+0x720 by FUN_08B3C0D8) then sees the rotated camera. The game's own
//     state (d-pad rotation, lock-on, auto-centring, collision pull-in) is untouched: the stick is an offset on top.
//   * Everything this module does is VIEW state (per player, wall-clock smoothed, it runs on frames a lock-step battle
//     holds back) and must never reach the simulation. Checked (gdb read watchpoints, single-player battle with the left
//     stick held): the manager's matrix / eye / target are read only inside FUN_08B3CA24 and its copy-outs; the global
//     copy is read by the render-matrix builders (FUN_08866BA8 ...) and two battle-overlay readers (FUN_08B53C20 eye,
//     FUN_08ABBC48 matrix; not identified). A two-copy battle with one player's view
//     turned by the right stick while moving stays in sync (2100 frames). The one leak was input.cpp turning the
//     left stick by dissidia_camera_turn() for every pad the battle processes; in a lock-step battle that turn is now
//     applied only to the local stick before it is sent (input.cpp, docs/multiplayer.md "Camera and stick").
//
// Options: PSPRECOMP_CAM_FREE=0 disables (stick then acts as D-pad, see psp_hle_ctrl.cpp), PSPRECOMP_CAM_SENS (1.0 =
// 150 deg/s yaw at full deflection), PSPRECOMP_CAM_INVERT_X=1 / PSPRECOMP_CAM_INVERT_Y=1, PSPRECOMP_CAM_PITCH_MIN/MAX
// (deg, elevation of the eye above the target; default -5..80), R3 (right stick click, or the C key) puts the camera
// back at once; PSPRECOMP_CAM_RECENTER=<seconds> (time constant for the offset to drift back to zero once the stick has
// been idle for PSPRECOMP_CAM_RECENTER_DELAY seconds; defaults 1.0 and 0.5; 0 = hold the offset), Not locked on: the
// camera is held (see g_hold_on) - PSPRECOMP_CAM_UNLOCK_HOLD=0 disables. PSPRECOMP_LATE_CAMERA=0: the pictures between
// two game frames do not take the stick and the mouse into account (see LiveTurn).

#include "nt_scenes.h"
#include "psp_memory.h"
#include "psp_env_hot.h"
#include "psp_game_module.h"
#include "psp_runtime.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include "hle/psp_audio_sink.h"
#include "psp_ge_draw.h"
#include "psp_ge.h"
#include "psp_vr.h"
#include <array>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

extern FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_menu_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_extra_lookup(uint32_t vaddr);
extern void dissidia_tagteam_frame(uint8_t* rdram, recomp_context* ctx);   // tagteam.cpp: the tag swap's safe point (the camera step runs once per frame, outside any fighter's update)
bool dissidia_nearest_fighter(const float eye[3], float pos[3]);   // framerate.cpp
uint32_t dissidia_nearest_actor();   // framerate.cpp
extern uint32_t g_dissidia_cine_actor, g_dissidia_cine_seq;   // roster.cpp (hitcam=)
extern int g_dissidia_cine_ticks;
float dissidia_battle_age();
bool dissidia_lock_choosing(uint32_t owner);   // lockhold.cpp
bool dissidia_lock_list_stick();   // lockhold.cpp: the right stick moves in the lock-on list
bool dissidia_tagteam_killcam();   // tagteam.cpp
bool dissidia_tagteam_exb_running();   // tagteam.cpp: an EX Burst is on (anyone's)
float dissidia_tagteam_age();   // tagteam.cpp: its battle clock (moves with the simulation)
bool dissidia_tagteam_body(uint32_t A, float* ymin, float* ymax, float* at = nullptr);   // tagteam.cpp: lowest / highest bone of the fighter's model now and in at[5] the middle of its bones, x and z, and his head (model space, metres; at[2] NaN: no head bone)
bool dissidia_rb_battle_live();        // rollback.cpp: battle phase 3 (the intro is over)
bool dissidia_tagteam_intro_hold();   // tagteam.cpp: the partners' banters hold the retail intro now
const dissidia::NtShots* dissidia_nt_shots(uint32_t side);   // hooks_io.cpp: NT's intro camera of a side's fighter
const dissidia::NtSounds* dissidia_nt_sounds(uint32_t side); // ... and his sounds in NT's scenes
extern std::u16string g_dissidia_caption;                    // menu_settings.cpp: the words of the next battle caption instead of the game's
bool psp_adhoc_in_session(); bool dissidia_ttnet_running(); bool dissidia_match_paused();
void dissidia_hold_flow(bool on); void dissidia_pause_match(uint32_t keep, float seconds);   // framerate.cpp
float dissidia_tagteam_intro_delay();   // tagteam.cpp: ticks the retail intro was held for the partners' banters
uint32_t dissidia_player_actor();   // framerate.cpp: the human-controlled fighter

float g_dissidia_last_eye[3] = {}, g_dissidia_last_tgt[3] = {}; uint32_t g_dissidia_last_cam = 0;   // the last SetEye (any camera object), for logs
float g_dissidia_shown_eye[3] = {}, g_dissidia_shown_tgt[3] = {};   // the battle camera's eye / look-at after the view-only slot / follow choice (diagnostics: [XVIEW])
constexpr float kBanterLead = 18.f;   // ticks
float g_pre_fov = 0.f;   // the retail camera's fov before the partners' banters held the intro
float last_bE[3], last_bF[3], last_bfov = 0.f, last_b_age = 0.f; bool have_b = false, grace_done = true;   // the last banter shot drawn
float g_entr_fov = 0.f; bool g_fov_scaled = false;   // the game's own fov before the first banter shot wrote its own: put back when the shots are over   // the fov the current entrance shot wants (0 = the game's)
bool g_dissidia_entr_tight = false;   // the shot is a start-of-battle banter's: as tight as the retail intro close-up (eye ~1.8-2.4 m in front, chest height)
bool g_dissidia_entr_more = false;    // another banter follows this one at once: no ease out to the game's camera between them
uint32_t g_dissidia_entr_actor = 0; float g_dissidia_entr_pose_at = 0.f, g_dissidia_entr_until = 0.f, g_dissidia_entr_t0 = 0.f, g_dissidia_entr_scale = 1.f;
uint32_t g_dissidia_vic_actor = 0;   // the winner of a finished tag battle (tagteam.cpp): vic_frame
uint32_t g_dissidia_entr_shown = 0;    // the fighter of the banter shot on the screen (the next one's starts kBanterLead later)
#include <atomic>
extern std::atomic<bool> g_ge_resim;   // psp_render_queue.cpp: a rollback re-simulation is running
float dissidia_frame_seconds();        // framerate.cpp: how much of the game's time the running frame takes (< 0: not in even steps)
bool dissidia_hud_gen(uint32_t* gen);  // framerate.cpp: the number of the running game frame, which its display list is tagged with
namespace {

constexpr uint32_t OVL_BASE = 0x089DD4C0u;
constexpr uint32_t CAM_UPDATE = 0x08B3CA24u;   // ovl_battle: per-frame camera manager update
constexpr uint32_t CAM_NEARFADE = 0x08B3C1E0u; // ovl_battle: fades a fighter the camera is inside of (a1 = eye)
constexpr uint32_t CAM_SETEYE = 0x0885EAA8u;   // EBOOT: camera->eye = *a1

uint8_t* g_ram = nullptr;
FuncPtr g_orig_update = nullptr, g_orig_seteye = nullptr, g_orig_nearfade = nullptr;
uint32_t g_mgr = 0;
bool g_in_update = false;
int g_eye_calls = 0;
bool g_free = true, g_invert = false;
float g_sens = 1.0f, g_pitch_min = -5.f, g_pitch_max = 80.f, g_recenter = 1.0f, g_recenter_delay = 0.5f, g_idle = 0.f;
float g_yaw = 0.f, g_pitch = 0.f;   // accumulated offsets (radians)
float g_ahead_y = 0.f;              // how far g_yaw looks ahead of what the player sees now (LiveTurn)
double g_last_t = 0, g_cam_clock = 0;   // g_cam_clock: the time the camera updates add up to
int g_log_left = 0;
float g_final_eye[3] = {0, 0, 0};   // the eye as SetEye leaves it (after our own changes)
bool g_blocker_on = true;   // PSPRECOMP_CAM_BLOCKER_FADE=0: no fade of walls that block our own camera
bool g_pivot_on = true, g_invert_x = false;   // orbit the fighter (PSPRECOMP_CAM_PIVOT=0: orbit the game's look-at point, the old way)
// hitcam= framing (roster.cpp posts the request when a hitact= action starts)
bool g_cine_on = true;
uint32_t g_cine_seen = 0, g_cine_actor = 0;
double g_cine_t0 = 0, g_cine_len = 0;
float g_cine_side = 0.f;
int g_cine_logs = 0;
// Not locked on: the left stick must not move the camera, though the game's camera follows the fighter and re-centres
// by itself. So the camera keeps its direction and distance and follows the fighter; only the right stick orbits it,
// with no auto re-centre. PSPRECOMP_CAM_UNLOCK_HOLD=0 turns it off.
constexpr uint32_t LOCK_TARGET = 0x08B3B280u, ACT_LOCK = 0x5ACu;   // FUN_08B3B280(*(actor + 0x5AC)) = the lock-on target, 0 = none
FuncPtr g_lock_fn = nullptr;
double g_first_lock_t = 0, g_force_unlock_s = -1;   // PSPRECOMP_CAM_FORCE_UNLOCK=<s>: test aid, report 'not locked' that long after the first lock
bool g_ever_locked = false;
float g_arm_ticks = 600.f;   // PSPRECOMP_CAM_HOLD_ARM=<ticks>: with no lock yet, the hold starts this long after the battle began
bool g_hold_on = true, g_locked = true, g_lock_known = false, g_holding = false, g_held_valid = false;
float g_held_p[3] = {0, 0, 0}, g_off[3] = {0, 0, 0};
bool g_held_p_set = false;
float g_held_e[3], g_held_t[3], g_game_e[3], g_game_t[3];
bool g_game_valid = false;
float g_turn = 0.f, g_relock_w = 0.f;
int g_lock_logs = 0;
constexpr uint32_t ACT_POS = 0x80u, ACT_TARGET = 0x2FCu;    // actor position (vec3), its target actor (roster.cpp)
// Smoothing (all frame-rate independent, time constants in seconds):
//  * the stick drives an angular velocity that eases towards the stick (g_stick_tc), so turns start and stop softly;
//  * the orbit pivot (the player's chest) follows the fighter with a short lag (g_pivot_tc): with the view turned, eye =
//    pivot + R(game eye - pivot), so every jitter of a raw pivot (steps, landing, dashes) was multiplied on screen;
//  * the orbit radius follows the game's own distance with a lag (g_dist_tc): the game zooms and pulls in for ITS view
//    direction (collision behind its own eye, lock-on framing), which pumped the turned view in and out;
//  * the held rig (no lock-on) follows the fighter with a lag, more vertically (jumps no longer bob the view 1:1);
//  * re-centring ramps in after the idle delay instead of starting at full speed.
float g_dt = 0.f;
// rollback camera smoothing state (rb_cam_smooth below)
bool g_rb_cam_pending = false, g_rb_cam_have = false;
float g_rb_cam_off[6] = {}, g_rb_cam_shown[6] = {}, g_rb_cam_vel[6] = {};
uint64_t g_rb_cam_n = 0, g_rb_cam_big = 0;
float g_rb_cam_sum = 0.f;
float g_stick_tc = 0.07f, g_pivot_tc = 0.12f, g_dist_tc = 0.35f, g_hold_tc = 0.15f, g_hold_tc_y = 0.4f;
float g_vyaw = 0.f, g_vpitch = 0.f;           // angular velocity (rad/s)
float g_piv[3] = {0, 0, 0}; bool g_piv_ok = false;
float g_rad = 0.f; bool g_rad_ok = false;
float g_off_s[3] = {0, 0, 0}; bool g_off_ok = false;
float ease_k(float tc) { return tc > 0.f ? 1.f - std::exp(-g_dt / tc) : 1.f; }
// Collision of our own view (turned or held) with the stage (ge_draw_camera_probe_*): the game pulls its camera in for
// walls behind ITS eye only. The allowed distance pulls in fast and lets out slowly. PSPRECOMP_CAM_COLLIDE=0 turns it
// off.
bool g_cc_on = true;
float g_col = 0.f; bool g_col_ok = false;
uint32_t g_cc_id = 0;
bool g_cc_done = false;   // once per update (the game sets the eye a second time with the shake added)

double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
int64_t now_ms() { return static_cast<int64_t>(now_s() * 1000.0); }

float rdf(uint32_t a) { float f; std::memcpy(&f, g_ram + psp_off(a), 4); return f; }
void wr32(uint32_t a, uint32_t v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
void wrf(uint32_t a, float f) { gw_memcpy(g_ram, g_ram + psp_off(a), &f, 4); }

bool ram_ok(uint32_t a, uint32_t n) { return psp_guest_user_ok(a, n); }
bool rdvec(uint32_t a, float* v) {
    if (!ram_ok(a, 12)) return false;
    for (int i = 0; i < 3; i++) { v[i] = rdf(a + 4 * i); if (!std::isfinite(v[i]) || std::fabs(v[i]) > 2000.f) return false; }
    return true;
}
// The fighter is in a move of its own (attack, dodge, guard): it cannot act (+0x190 on the ground, +0x193 in the air) and is not being hit (scripts
// 500-798). The same bytes as the tag menu's "neutral" (tagteam.cpp teamtag_neutral).
bool in_own_move(uint32_t a) {
    int16_t script; std::memcpy(&script, g_ram + psp_off((a + 0x180u)), 2);
    return !(g_ram[psp_off((a + 0x190u))] & 1u) && !(g_ram[psp_off((a + 0x193u))] & 1u) && !(script >= 500 && script <= 798);
}
float smooth01(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x * x * (3 - 2 * x); }

// The hitcam framing weight now (0 = the game's camera), and the eye / look-at it wants; false when off.
// A push-in on the game camera's own line: the eye moves 35 % closer to Noctis's chest (at least 2.5 m away), backed
// out to clear the Alterna sphere. The look-at is only 35 % of the way to the foe, so that Noctis stays in the frame.
bool cine_frame(const float* eye, const float* tgt, float* E, float* F, float* w) {
    (void)tgt;
    if (!g_cine_on || !g_cine_actor) return false;
    const double t = g_cam_clock - g_cine_t0;
    if (t < 0 || t > g_cine_len) { g_cine_actor = 0; return false; }
    *w = std::fmin(smooth01(static_cast<float>(t / 0.25)), smooth01(static_cast<float>((g_cine_len - t) / 0.4)));
    float P[3], T[3];
    uint32_t tg;
    if (!rdvec(g_cine_actor + ACT_POS, P)) return false;
    if (!ram_ok(g_cine_actor + ACT_TARGET, 4)) return false;
    std::memcpy(&tg, g_ram + psp_off((g_cine_actor + ACT_TARGET)), 4);
    if (!ram_ok(tg, 0x100) || !rdvec(tg + ACT_POS, T)) return false;
    const float C[3] = {P[0], P[1] + 1.2f, P[2]};          // Noctis's chest
    float v[3] = {eye[0] - C[0], eye[1] - C[1], eye[2] - C[2]};
    const float L = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (L < 1e-3f) return false;
    float L2 = std::fmin(L, std::fmax(2.5f, 0.65f * L));         // 35 % closer, not under 2.5 m
    // Alterna v8h-v8k: the glass sphere (radius 3 m, its shards out to 3.15 m) is centred 3 m above the foe; a push-in
    // that brings the eye within kSphereClear of that centre puts the lens in / against the shards (23:20: the screen
    // filled with the crack lattice).
    constexpr float kSphereClear = 12.0f;
    const float S[3] = {T[0], T[1] + 3.0f, T[2]};
    auto dist_s = [&](float l) {
        float d2 = 0.f;
        for (int i = 0; i < 3; i++) { const float e = C[i] + v[i] / L * l - S[i]; d2 += e * e; }
        return std::sqrt(d2);
    };
    while (dist_s(L2) < kSphereClear && L2 < 1.3f * L) L2 = std::fmin(1.3f * L, L2 + 0.25f);
    for (int i = 0; i < 3; i++) E[i] = C[i] + v[i] / L * L2;
    for (int i = 0; i < 3; i++) F[i] = C[i] + 0.35f * ((T[i] + (i == 1 ? 1.3f : 0.f)) - C[i]);
    F[1] += 0.3f;
    if (g_cine_logs < 4) {
        g_cine_logs++;
        std::fprintf(stderr, "[HITCAM] push-in on actor %08X: eye %.1f -> %.1f m from him, %.1f m from the sphere, look-at (%.1f,%.1f,%.1f), w %.2f\n",
                     g_cine_actor, L, L2, dist_s(L2), F[0], F[1], F[2], *w);
    }
    return true;
}

// The tag team call-in (tagteam.cpp sets these): while the warp-in runs the camera turns to the entrant; during his battle-start pose it cuts in to
// a front close-up like the opening banter (eye in front of him toward his foe, slightly to the side, pushing in), then eases back.
bool entr_frame(const float* eye, const float* tgt, float* E, float* F, float* w) {
    (void)tgt;
    if (!g_dissidia_entr_actor) return false;
    const float age = dissidia_tagteam_age();   // the tag clock, the one the entrance times are in
    if (age >= g_dissidia_entr_until && g_dissidia_entr_tight && have_b && !grace_done && !ENV_HOT("PSPRECOMP_BANTER_NOGRACE")) {   // the last banter shot stays for ONE more camera update: the retail camera runs its first update of the "vs" shot in it, unseen (no frozen-camera frame between the cut)
        grace_done = true; for (int i = 0; i < 3; i++) { E[i] = last_bE[i]; F[i] = last_bF[i]; } g_entr_fov = last_bfov; *w = 1.f; return true;
    }
    if (age >= g_dissidia_entr_until) { if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) std::fprintf(stderr, "[ENTRCAM] shot over: actor %08X age %.0f until %.0f\n", g_dissidia_entr_actor, age, g_dissidia_entr_until); g_dissidia_entr_actor = 0; return false; }
    float P[3]; if (!rdvec(g_dissidia_entr_actor + ACT_POS, P)) { if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) std::fprintf(stderr, "[ENTRCAM] no position of %08X\n", g_dissidia_entr_actor); return false; }
    const float C[3] = {P[0], P[1] + 1.1f, P[2]};
    const float out = (g_dissidia_entr_tight && g_dissidia_entr_more) ? 1.f : smooth01((g_dissidia_entr_until - age) / 18.f);   // 0.3 s ease out (ages are 60ths); not between two banters
    // the warp-in turn was a hard cut (weight 0.85 at its first update: the look-at moved 27 m at once), and at the
    // pose the shot's cut-in started from the game's camera, so the view snapped back for a frame before cutting in.
    static const bool wease_old = ENV_HOT("PSPRECOMP_ENTRCAM_WARPEASE_OLD") != nullptr;
    static uint32_t warp_for = 0; static float warp_pose = -1.f, warp_t0 = 0.f, warp_E[3], warp_F[3]; static bool warp_seen = false;
    if (warp_for != g_dissidia_entr_actor || warp_pose != g_dissidia_entr_pose_at) { warp_for = g_dissidia_entr_actor; warp_pose = g_dissidia_entr_pose_at; warp_t0 = age; warp_seen = false; }
    if (g_dissidia_entr_pose_at > 0.f && age < g_dissidia_entr_pose_at) {   // warp-in: the game's eye, looking at him
        for (int i = 0; i < 3; i++) { E[i] = eye[i]; F[i] = C[i]; warp_E[i] = eye[i]; warp_F[i] = C[i]; }
        *w = std::fmin(out, wease_old ? 0.85f : 0.85f * smooth01((age - warp_t0) / 12.f));
        warp_seen = !wease_old;
        return true;
    }
    // in front of him: his facing (model -> world matrix at actor +0x330, row 2 = forward), like the battle-start banter shots
    // taken once when the pose starts (the pose itself turns some characters around: a per-frame facing swung the camera behind them)
    static uint32_t latched_for = 0; static float latched_at = -1.f, ld[2] = {0.f, 1.f};
    static float last_E[3], last_F[3], last_age = -1e9f, base_E[3], base_F[3]; static bool have_last = false, chain = false;   // chain: this banter follows another at once (pans from its last shot)
    if (latched_for != g_dissidia_entr_actor || latched_at != g_dissidia_entr_pose_at) {
        latched_for = g_dissidia_entr_actor; latched_at = g_dissidia_entr_pose_at;
        chain = g_dissidia_entr_tight && have_last && age - last_age < 8.f; if (chain) for (int i = 0; i < 3; i++) { base_E[i] = last_E[i]; base_F[i] = last_F[i]; }
        // toward his foe: the battle-start pose turns him to face the opponent (his facing at the start of the pose is still the fly-in's)
        uint32_t foe; std::memcpy(&foe, g_ram + psp_off((g_dissidia_entr_actor + 0x300u)), 4);
        float T[3];
        // his model's facing (the matrix forward row); PSPRECOMP_ENTRCAM_FOE=1: toward the foe
        if (ENV_HOT("PSPRECOMP_ENTRCAM_FOE") && ram_ok(foe, 0x100) && rdvec(foe + ACT_POS, T)) { ld[0] = T[0] - P[0]; ld[1] = T[2] - P[2]; }
        else {   // (until the forward row in the object at actor +0x398 (+0x240 x, +0x248 z), chosen because the yaw word +0x9C and the matrix at +0x330
            // did not follow the model of a member called in)
            uint32_t mo; std::memcpy(&mo, g_ram + psp_off((g_dissidia_entr_actor + 0x398u)), 4);
            if (ENV_HOT("PSPRECOMP_ENTRCAM_YAW")) { const float yaw = rdf(g_dissidia_entr_actor + 0x9Cu); ld[0] = std::sin(yaw); ld[1] = std::cos(yaw); }
            else if (ENV_HOT("PSPRECOMP_ENTRCAM_OLDDIR")) { if (ram_ok(mo, 0x300)) { ld[0] = rdf(mo + 0x240u); ld[1] = rdf(mo + 0x248u); } }
            else { ld[0] = rdf(g_dissidia_entr_actor + 0x350u); ld[1] = rdf(g_dissidia_entr_actor + 0x358u); } }
        if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) std::fprintf(stderr, "[ENTRCAM] latched dir %.3f %.3f at %.1f %.1f %.1f (eye %.1f %.1f %.1f)\n", ld[0], ld[1], P[0], P[1], P[2], eye[0], eye[1], eye[2]);
        if (!(ld[0] * ld[0] + ld[1] * ld[1] > 1e-4f)) { ld[0] = eye[0] - P[0]; ld[1] = eye[2] - P[2]; }
    }
    if (!ENV_HOT("PSPRECOMP_ENTRCAM_OLDDIR") && !ENV_HOT("PSPRECOMP_ENTRCAM_FOE") && !ENV_HOT("PSPRECOMP_ENTRCAM_YAW")) {   // the facing the model is drawn with now (the pose start turns him once more)
        const float fx = rdf(g_dissidia_entr_actor + 0x350u), fz = rdf(g_dissidia_entr_actor + 0x358u); if (std::isfinite(fx) && std::isfinite(fz) && fx * fx + fz * fz > 0.25f) { ld[0] = fx; ld[1] = fz; } }
    float d[3] = {ld[0], 0.f, ld[1]};
    const float L = std::sqrt(d[0] * d[0] + d[2] * d[2]); if (L < 1e-3f) return false;
    d[0] /= L; d[2] /= L;
    float since = age - (g_dissidia_entr_pose_at > 0.f ? g_dissidia_entr_pose_at : (g_dissidia_entr_tight && g_dissidia_entr_t0 > 0.f) ? g_dissidia_entr_t0 : (g_dissidia_entr_until - 150.f));   // (a banter whose line made it longer than 2.5 s: its shots run from its start)
    // banter: measured on the retail intro close-ups: eye 2.1 - 2.4 m away horizontally, 1.75 - 2.0 m above the feet,
    // looking at 1.6 - 1.8 m, with a narrow field of view (camera object + 0xC0: 21 - 26 degrees, the game's own is
    // 50). The call-in pose keeps a waist-up shot at the normal fov.
    const bool tight = g_dissidia_entr_tight && !ENV_HOT("PSPRECOMP_BANTER_LOOSE");
    const float k = smooth01(since / 150.f), dist = tight ? 2.2f - 0.3f * k : 2.8f - 0.5f * k;          // push in from 2.8 to 2.3 m over the pose (waist-up, like the banter shots)
    static const float side = ENV_HOT("PSPRECOMP_ENTRCAM_SIDE") ? static_cast<float>(std::atof(ENV_HOT("PSPRECOMP_ENTRCAM_SIDE"))) : 0.f;   // 0: straight in front (0.7: the old three-quarter view)
    const float sx = -d[2] * side / 0.7f, sz = d[0] * side / 0.7f;
    E[0] = C[0] + d[0] * dist + sx * 0.7f; E[1] = C[1] + (tight ? 0.65f : 0.45f); E[2] = C[2] + d[2] * dist + sz * 0.7f;
    F[0] = C[0]; F[1] = C[1] + (tight ? 0.45f : 0.3f); F[2] = C[2];
    g_entr_fov = tight ? 26.f : 0.f;
    static const bool cam_old = ENV_HOT("PSPRECOMP_BANTER_CAMOLD") != nullptr;
    if (tight && !cam_old) {
        // Every banter shot is retail's own intro shot: E1, a low wide shot from the right (eye 0.28 m up, 1.7 m in
        // front, 1.6 m right; look-at 1.1 m in front / 0.9 m right; fov 36) for 122 ticks, then E2, a front close-up
        // (eye 1.75 m in front at 1.04 m, look-at 0.8 m in front at 1.27 m, fov 23.1). In the fighter's frame (forward
        // = matrix row 2, right = (fz, -fx)), with hard cuts.
        struct K { float t, ef, es, eu, lf, ls, lu, fov; };
        static const K ks[] = {{0, 1.73f, 1.70f, 0.28f, 1.35f, 0.91f, 0.76f, 36.f}, {2, 1.73f, 1.70f, 0.28f, 1.33f, 0.91f, 0.76f, 36.f}, {14, 1.73f, 1.66f, 0.28f, 1.23f, 0.92f, 0.73f, 36.f},
                               {26, 1.75f, 1.59f, 0.28f, 1.12f, 0.94f, 0.70f, 36.f}, {38, 1.76f, 1.56f, 0.28f, 1.08f, 0.94f, 0.68f, 36.f}, {50, 1.77f, 1.55f, 0.29f, 1.08f, 0.94f, 0.68f, 36.f},
                               {62, 1.77f, 1.56f, 0.28f, 1.09f, 0.94f, 0.68f, 36.f}, {121, 1.77f, 1.56f, 0.28f, 1.09f, 0.94f, 0.68f, 36.f},
                               {122, 1.78f, 0.10f, 1.04f, 0.81f, -0.05f, 1.27f, 23.1f}, {158, 1.71f, 0.12f, 1.04f, 0.75f, -0.05f, 1.29f, 23.1f}};
        // The pose starts when the banter starts and its first ~0.3 s are the fighter settling into place: the shot
        // starts kBanterLead ticks later; until then the previous shot stays (the last banter's last frame, or retail's
        // frozen camera for the first banter).
        if (since < kBanterLead) { if (have_b && age >= last_b_age && age - last_b_age < 120.f) { for (int i = 0; i < 3; i++) { E[i] = last_bE[i]; F[i] = last_bF[i]; } g_entr_fov = last_bfov; *w = 1.f; return true; } return false; }
        since -= kBanterLead; g_dissidia_entr_shown = g_dissidia_entr_actor;
        const int nk = static_cast<int>(sizeof ks / sizeof ks[0]);
        K c = since < 0.f ? ks[0] : ks[nk - 1];
        for (int i = 0; i + 1 < nk; i++) if (since >= ks[i].t && since < ks[i + 1].t) { const float u = (since - ks[i].t) / (ks[i + 1].t - ks[i].t);
            c = {since, ks[i].ef + (ks[i + 1].ef - ks[i].ef) * u, ks[i].es + (ks[i + 1].es - ks[i].es) * u, ks[i].eu + (ks[i + 1].eu - ks[i].eu) * u, ks[i].lf + (ks[i + 1].lf - ks[i].lf) * u,
                 ks[i].ls + (ks[i + 1].ls - ks[i].ls) * u, ks[i].lu + (ks[i + 1].lu - ks[i].lu) * u, ks[i].fov + (ks[i + 1].fov - ks[i].fov) * u}; break; }
        // The shot is retail's, measured on one character (Lightning: bone span about 1.42 m), so distances and heights
        // scale with the speaking fighter's current bone span and heights count from the lowest bone (a model need not
        // be at its actor's origin). Smoothed over a few updates.
        static float sm_s = 1.f, sm_lo = 0.f; static float sm_t0 = -1.f;
        float lo = 0.f, hi = 0.f, at[6] = {0.f, 0.f, NAN}; float sc = 1.f, base = P[1];
        if (!ENV_HOT("PSPRECOMP_BANTER_NOSCALE") && dissidia_tagteam_body(g_dissidia_entr_actor, &lo, &hi, at) && hi - lo > 0.3f) {
            const float s_now = std::fmin(3.f, std::fmax(0.3f, (hi - lo) / 1.42f));
            if (sm_t0 != g_dissidia_entr_t0) { sm_t0 = g_dissidia_entr_t0; sm_s = s_now; sm_lo = lo; } else { sm_s += (s_now - sm_s) * 0.25f; sm_lo += (lo - sm_lo) * 0.25f; }
            sc = sm_s; base = P[1] + sm_lo;
        }
        const float rx = d[2], rz = -d[0];
        // Heights scale with the fighter, the horizontal distances stay retail's (scaling them put a 0.75 m Shantotto's camera 0.9 m away - inside the near plane, she vanished) and the fov
        // narrows / widens by the same factor (tan(fov / 2) * scale), so the framing is the same proportion of the body.
        E[0] = P[0] + (d[0] * c.ef + rx * c.es); E[1] = base + c.eu * sc; E[2] = P[2] + (d[2] * c.ef + rz * c.es);
        F[0] = P[0] + (d[0] * c.lf + rx * c.ls); F[1] = base + c.lu * sc; F[2] = P[2] + (d[2] * c.lf + rz * c.ls);
        // A pose that leaves its place takes the shot with it: Gilgamesh strides 1.9 m forward, past the camera 1.7 m in front of him. Up to 0.3 m (a lean) the shot stands still.
        static const bool follow_old = ENV_HOT("PSPRECOMP_BANTER_FOLLOW_OLD") != nullptr;
        const float off = std::hypot(at[0], at[1]), kf = follow_old || !std::isfinite(off) ? 0.f : smooth01((off - 0.3f) / 0.4f);
        float ox = kf * (at[1] * d[0] + at[0] * rx), oz = kf * (at[1] * d[2] + at[0] * rz), oy = 0.f;
        static float sm_h[3] = {}; static bool in_close = false; const bool close = since >= 122.f;
        if (close && !follow_old && std::isfinite(at[2] + at[3] + at[4])) {
            // The close-up is on the face: it moves by what his head is away from where Lightning's is in retail's shot (1.52 body heights up, 0.27 m in front).
            const float now[3] = {at[2], at[3] - sm_lo - 1.52f * sc, at[4] - 0.27f};
            for (int i = 0; i < 3; i++) sm_h[i] = in_close ? sm_h[i] + (now[i] - sm_h[i]) * 0.15f : now[i];
            const float kh = smooth01((std::sqrt(sm_h[0] * sm_h[0] + sm_h[1] * sm_h[1] + sm_h[2] * sm_h[2]) - 0.15f) / 0.25f);
            ox = kh * (sm_h[2] * d[0] + sm_h[0] * rx); oz = kh * (sm_h[2] * d[2] + sm_h[0] * rz); oy = kh * sm_h[1];
            if (sm_h[2] < 0.f) { E[0] -= kh * sm_h[2] * d[0]; E[2] -= kh * sm_h[2] * d[2]; }   // (a head held back: the camera does not follow it into the body)
        }
        in_close = close;
        E[0] += ox; F[0] += ox; E[2] += oz; F[2] += oz; E[1] = std::fmax(E[1] + oy, std::fmin(E[1], base + 0.15f)); F[1] += oy;
        if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) { static int nb = 0; if (nb++ % 10 == 0) std::fprintf(stderr, "[ENTRCAM] body of %08X: middle x %.2f z %.2f, height %.2f, head %.2f %.2f %.2f, scale %.2f since %.0f, shot moved %.2f\n", g_dissidia_entr_actor, at[0], at[1], hi - lo, at[2], at[3], at[4], sc, since, std::hypot(ox, oz)); }
        c.fov = 2.f * std::atan(std::tan(c.fov * 0.5f * 3.14159265f / 180.f) * sc) * 180.f / 3.14159265f;
        if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) { static int nf = 0; if (nf++ % 10 == 0) {   // where body middle and head are in the picture (-1..1; check sp_banter_frame)
            float v[3] = {F[0] - E[0], F[1] - E[1], F[2] - E[2]}, s[4]; const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), h = std::hypot(v[0], v[2]), t = std::tan(c.fov * 0.5f * 3.14159265f / 180.f);
            for (int k = 0; k < 2; k++) {
                const float px = k ? at[2] : at[0], pz = k ? at[4] : at[1], q[3] = {P[0] + pz * d[0] + px * rx - E[0], P[1] + (k ? at[3] : (lo + hi) * 0.5f) - E[1], P[2] + pz * d[2] + px * rz - E[2]};
                const float z = (q[0] * v[0] + q[1] * v[1] + q[2] * v[2]) / l, x = (q[2] * v[0] - q[0] * v[2]) / h, y = (q[1] * h - (q[0] * v[0] + q[2] * v[2]) / h * v[1]) / l;
                s[2 * k] = z > 0.01f ? x / (z * t * 480.f / 272.f) : 99.f; s[2 * k + 1] = z > 0.01f ? y / (z * t) : 99.f;
            }
            std::fprintf(stderr, "[ENTRCAM] frame char %d since %.0f body %.2f %.2f head %.2f %.2f\n", static_cast<int>(at[5]), since, s[0], s[1], s[2], s[3]); } }
        g_entr_fov = ENV_HOT("PSPRECOMP_BANTER_FOVTEST") ? static_cast<float>(std::atof(ENV_HOT("PSPRECOMP_BANTER_FOVTEST"))) : c.fov; *w = 1.f;
        for (int k2 = 0; k2 < 3; k2++) { last_bE[k2] = E[k2]; last_bF[k2] = F[k2]; } last_bfov = g_entr_fov; have_b = true; grace_done = false; last_b_age = age;
        if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) { static int nl = 0; if (nl++ % 10 == 0) std::fprintf(stderr, "[ENTRCAM] banter shot age %.0f since %.0f eye %.2f %.2f %.2f look-at %.2f %.2f %.2f fov %.1f fighter %.2f %.2f %.2f yaw9C %.3f yaw320 %.3f row2 %.3f %.3f fwd90 %.3f %.3f\n", age, since, E[0], E[1], E[2], F[0], F[1], F[2], c.fov, P[0], P[1], P[2], rdf(g_dissidia_entr_actor + 0x9Cu), rdf(g_dissidia_entr_actor + 0x320u), rdf(g_dissidia_entr_actor + 0x350u), rdf(g_dissidia_entr_actor + 0x358u), rdf(g_dissidia_entr_actor + 0x90u), rdf(g_dissidia_entr_actor + 0x98u)); }
        return true;
    }
    if (tight) {
        // the second banter follows the first at once: pan from the last close-up to this one, not through the game's wide camera
        const float kin = smooth01(since / (chain ? 18.f : 12.f));
        if (chain) { for (int i = 0; i < 3; i++) { E[i] = base_E[i] + (E[i] - base_E[i]) * kin; F[i] = base_F[i] + (F[i] - base_F[i]) * kin; } *w = out; }
        else *w = std::fmin(out, kin);
        if (*w > 0.99f) { for (int i = 0; i < 3; i++) { last_E[i] = E[i]; last_F[i] = F[i]; } last_age = age; have_last = true; }
        if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) { static int nl = 0; if (nl++ % 10 == 0) std::fprintf(stderr, "[ENTRCAM] banter shot age %.0f w %.2f chain %d dist %.2f eye %.2f %.2f %.2f look-at %.2f %.2f %.2f fighter %.2f %.2f %.2f\n", age, *w, chain ? 1 : 0, dist, E[0], E[1], E[2], F[0], F[1], F[2], P[0], P[1], P[2]); }
        return true;
    }
    if (warp_seen) {   // (see the warp-in above) from the warp-in view (85 % of the game's eye looking at him) to the shot, not through the game's camera
        const float kin = smooth01(since / 12.f);
        for (int i = 0; i < 3; i++) { E[i] = warp_E[i] + (E[i] - warp_E[i]) * kin; F[i] = warp_F[i] + (F[i] - warp_F[i]) * kin; }
        *w = std::fmin(out, 0.85f + 0.15f * kin);
        return true;
    }
    *w = std::fmin(out, smooth01(since / 12.f));                            // 0.2 s cut-in
    return true;
}

// The finish of a tag battle: the retail result scene puts the winner at (0, 0, 10) but keeps the camera at the fight
// level's height, so after a fight on a raised level it looks at empty floor. If the game's eye is not near the
// winner's height, the view is replaced by the ground-level close-up (eye 5.6 m in front, 1 m up).
bool vic_frame(const float* eye, const float* tgt, float* E, float* F, float* w) {
    (void)tgt;
    if (!g_dissidia_vic_actor) return false;
    float P[3]; if (!rdvec(g_dissidia_vic_actor + ACT_POS, P)) return false;
    if (std::fabs(eye[1] - P[1]) < 5.0f && std::fabs(eye[0] - P[0]) < 40.f) return false;   // the game's own camera is on him
    E[0] = P[0] - 1.0f; E[1] = P[1] + 1.2f; E[2] = P[2] + 5.6f;
    F[0] = P[0]; F[1] = P[1] + 1.1f; F[2] = P[2];
    *w = 1.f;
    return true;
}

}  // namespace
void psp_split_get(int* n, int* view);   // psp_render_queue.cpp
int dissidia_tagteam_split_views();
bool dissidia_split_main_moved();   // tagteam.cpp: split screen: somebody else plays the human slot fighter
bool dissidia_tagteam_split_camera();   // tagteam.cpp: split screen in one game picks this frame's view
uint32_t dissidia_split_view_fighter();   // tagteam.cpp: the fighter of the view being drawn (0: no split screen)
float dissidia_stage_clear(const float* from, const float* to, float radius);   // tagteam.cpp: how far (0..1) a sphere gets from one point to the other before it touches the stage
namespace {
uint32_t overlay_id() { uint32_t id; std::memcpy(&id, g_ram + psp_off(OVL_BASE), 4); return id; }

// Which fighter this player's VIEW follows. The camera slot table (mgr + 0x6D0 + 4 * i, 8 entries) is SIMULATION state:
// re-pointing a slot splits a lock-step battle. So the slot's camera (mgr + 0x110 + 0x30 * i, one update old) is put
// into the final eye / look-at only. dissidia_camera_set_view_slot(i) (-1 = the game's choice);
// PSPRECOMP_CAM_VIEW_SLOT=<i> for tests.
uint32_t rd32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
int g_view_slot = -2;   // -2: not read from the environment yet
uint32_t g_view_actor = 0;
// the chase direction, per followed fighter (split screen in one game follows a different one every frame)
struct VfDir { uint32_t actor; float dx, dz; float room = 1.f, high = 0.f; };   // room: how much of the way to the eye is free, high: 0 = behind, 1 = from above (no room behind)
VfDir g_vf[6] = {};
VfDir& vf_of(uint32_t actor) {
    for (auto& v : g_vf) if (v.actor == actor) return v;
    static int next = 0; VfDir& v = g_vf[next++ % 6]; v = VfDir{actor, 0.f, 1.f, 1.f, 0.f}; return v;
}
// Split screen: the eye E of a view stays on this side of the stage's walls (the game does that only for the camera it shows itself). H: the
// fighter's head, (ux, uz): the view's direction. Pulled in at once, let out slowly; with little room behind the fighter it looks from above.
void wall_eye(VfDir& vd, const float* H, float ux, float uz, float* E) {
    static const bool off = std::getenv("PSPRECOMP_SPLIT_NOWALL") != nullptr; if (off) return;
    const float U[3] = {H[0] - ux * 3.0f, H[1] + 4.0f, H[2] - uz * 3.0f};
    const float back = dissidia_stage_clear(H, E, 0.3f);
    const float want = back < 0.45f ? 1.f : back > 0.6f ? 0.f : vd.high > 0.5f ? 1.f : 0.f;
    vd.high += (want - vd.high) * 0.15f; if (std::fabs(want - vd.high) < 0.01f) vd.high = want;
    float room = back;
    if (vd.high > 0.f) { for (int i = 0; i < 3; i++) E[i] += (U[i] - E[i]) * vd.high; room = dissidia_stage_clear(H, E, 0.3f); }
    vd.room = room < vd.room ? room : vd.room + (room - vd.room) * 0.12f;
    for (int i = 0; i < 3; i++) E[i] = H[i] + (E[i] - H[i]) * vd.room;
}
bool view_follow_frame(uint32_t eye) {
    if (!g_view_actor) return false;
    VfDir* const vd = &vf_of(g_view_actor);
    float& g_vf_dx = vd->dx; float& g_vf_dz = vd->dz;
    float P[3], F[3]; if (!rdvec(g_view_actor + 0x80u, P)) return false;
    const uint32_t foe = rd32(g_view_actor + 0x300u);
    float dx = g_vf_dx, dz = g_vf_dz;
    if (foe >= 0x08800000u && foe < 0x0A000000u && rdvec(foe + 0x80u, F)) { const float ex = F[0] - P[0], ez = F[2] - P[2], d = std::sqrt(ex * ex + ez * ez); if (d > 0.05f) { dx = ex / d; dz = ez / d; } }
    g_vf_dx += (dx - g_vf_dx) * 0.08f; g_vf_dz += (dz - g_vf_dz) * 0.08f;
    const float n = std::sqrt(g_vf_dx * g_vf_dx + g_vf_dz * g_vf_dz); const float ux = n > 1e-3f ? g_vf_dx / n : 0.f, uz = n > 1e-3f ? g_vf_dz / n : 1.f;
    float E[3] = {P[0] - ux * 6.5f, P[1] + 2.6f, P[2] - uz * 6.5f}, T[3] = {P[0] + ux * 2.5f, P[1] + 1.2f, P[2] + uz * 2.5f};
    if (dissidia_tagteam_split_views()) { const float H[3] = {P[0], P[1] + 1.5f, P[2]}; wall_eye(*vd, H, ux, uz, E); }
    static int logs = ENV_HOT("PSPRECOMP_CAM_VIEW_LOG") ? 40 : 0, k = 0;
    if (logs > 0 && k++ % 30 == 0) { logs--; std::fprintf(stderr, "[CAMFOLLOW] actor %08X at %.2f,%.2f,%.2f eye %.2f,%.2f,%.2f look-at %.2f,%.2f,%.2f (game eye %.2f,%.2f,%.2f)\n", g_view_actor, P[0], P[1], P[2], E[0], E[1], E[2], T[0], T[1], T[2], rdf(eye), rdf(eye + 4), rdf(eye + 8)); }
    for (int i = 0; i < 3; i++) { wrf(eye + 4u * i, E[i]); wrf(eye + 0x10u + 4u * i, T[i]); }
    return true;
}
void view_slot_frame(uint32_t eye) {
    if (g_view_slot == -2) { const char* e = ENV_HOT("PSPRECOMP_CAM_VIEW_SLOT"); g_view_slot = e && *e ? std::atoi(e) : -1; }
    if (g_view_slot < 0 || g_view_slot > 7 || !g_mgr) return;
    uint32_t lb; std::memcpy(&lb, g_ram + psp_off((g_mgr + 0x6D0u + 4u * g_view_slot)), 4);
    if (!lb) return;
    const uint32_t s = g_mgr + 0x110u + 0xB0u * static_cast<uint32_t>(g_view_slot);
    float E[3], T[3];
    if (!rdvec(s, E) || !rdvec(s + 0x10u, T)) return;
    if (const uint32_t f = dissidia_split_view_fighter(); f && dissidia_tagteam_split_views()) {   // split screen: no walls between player 2's camera and their fighter
        float P[3]; const float dx = T[0] - E[0], dz = T[2] - E[2], d = std::sqrt(dx * dx + dz * dz);
        if (rdvec(f + 0x80u, P) && d > 0.05f) { const float H[3] = {P[0], P[1] + 1.5f, P[2]}; VfDir& v = vf_of(f); const float R[3] = {E[0], E[1], E[2]}; wall_eye(v, H, dx / d, dz / d, E);
            static const bool wl = ENV_HOT("PSPRECOMP_SPLIT_WALLLOG") != nullptr; static int wn = 0;
            if (wl && wn++ % 30 == 0) std::fprintf(stderr, "[SPLITEYE] fighter %.2f %.2f %.2f slot eye %.2f %.2f %.2f shown %.2f %.2f %.2f look-at %.2f %.2f %.2f high %.2f room %.2f\n", P[0], P[1], P[2], R[0], R[1], R[2], E[0], E[1], E[2], T[0], T[1], T[2], v.high, v.room);
            const float w = std::fmax(v.high, 1.f - v.room);   // the closer or higher the eye, the more it looks at the fighter instead of the far foe
            const float N[3] = {P[0] + dx / d * 2.5f, P[1] + 1.2f, P[2] + dz / d * 2.5f}; for (int i = 0; i < 3; i++) T[i] += (N[i] - T[i]) * w; }
    }
    static int logs = ENV_HOT("PSPRECOMP_CAM_VIEW_LOG") ? 40 : 0, n = 0;
    if (logs > 0 && n++ % 30 == 0) {
        logs--;
        std::fprintf(stderr, "[CAMVIEW] slot %d (shown by the game: %u) lock block %08X eye %.2f,%.2f,%.2f look-at %.2f,%.2f,%.2f  game eye %.2f,%.2f,%.2f look-at %.2f,%.2f,%.2f\n",
                     g_view_slot, rd32(g_mgr + 0x8B8u), lb, E[0], E[1], E[2], T[0], T[1], T[2], rdf(eye), rdf(eye + 4), rdf(eye + 8), rdf(eye + 0x10), rdf(eye + 0x14), rdf(eye + 0x18));
    }
    for (int i = 0; i < 3; i++) { wrf(eye + 4u * i, E[i]); wrf(eye + 0x10u + 4u * i, T[i]); }
}

}   // namespace

// Is a slot's camera at this fighter (a slot just given to an extra still has the origin's)?
bool dissidia_camera_slot_near(int slot, uint32_t actor) {
    float P[3], E[3], T[3]; if (slot < 0 || slot > 7 || !g_ram || !g_mgr || !rdvec(actor + 0x80u, P)) return false;
    const uint32_t s = g_mgr + 0x110u + 0xB0u * static_cast<uint32_t>(slot);
    if (!rdvec(s, E) || !rdvec(s + 0x10u, T)) return false;
    const float dx = E[0] - P[0], dy = E[1] - P[1], dz = E[2] - P[2], d2 = dx * dx + dy * dy + dz * dz;
    return d2 > 0.04f && d2 < 30.f * 30.f;   // (false for NaN too)
}
void dissidia_camera_set_view_slot(int slot) { g_view_slot = slot; }   // view only: which camera-manager slot this player sees (-1 = the game's)
// View only: a chase camera on an actor (a human-driven tag extra: its own lock-block camera is stepped but its target
// stays at the origin; see docs/tag-team.md "Multiplayer: handovers"), behind it, looking past it toward its foe (actor
// +0x300).
void dissidia_camera_set_view_follow(uint32_t actor) { g_view_actor = actor; }

// How far the free camera has turned the view to the RIGHT of the game's own camera, radians (negative: left); 0 when
// the module is not running. input.cpp turns the left stick by this so "up" goes into the screen. This player's view
// only: it is applied to the local stick before it is sent, never to the pad slots every machine simulates with.
float dissidia_camera_turn() {
    if (!(now_s() - g_last_t < 0.5 && g_last_t != 0)) return 0.f;
    return (g_holding ? g_turn + g_ahead_y : g_ahead_y - g_yaw) + psp_vr::stick_turn();   // (VR view 2 looks from a place of its own)
}

namespace {

bool pl_pos(float* P) {
    // While spectating, the right stick orbits the WATCHED fighter (view_follow_frame puts the eye behind that
    // fighter), not the player's own parked body.
    static const bool old = ENV_HOT("PSPRECOMP_CAM_SPEC_PIVOT_OLD") != nullptr;
    const uint32_t a = (!old && g_view_actor) ? g_view_actor : dissidia_player_actor();
    return a && rdvec(a + ACT_POS, P);
}

// Field-of-view setting (Display > Field of View). The camera object keeps its vertical FOV at +0xC0 (radians or
// degrees, told apart by size), used for projection, culling and the lock-on ring, so changing it here keeps them in
// step. The game may rewrite it (zoom effects): a value that is not our last write is taken as the new base.
float g_fov_written = 0.f, g_fov_base = 0.f;
void apply_fov(uint8_t* rdram) {
    uint8_t* p = rdram + psp_off((g_mgr + 0xC0u));
    float f; std::memcpy(&f, p, sizeof f);
    const int off = ge_fov_offset();
    if (g_fov_written != 0.f && f == g_fov_written) f = g_fov_base;   // still ours: back to the game's value
    const bool deg = f > 3.2f;
    const float lo = deg ? 10.f : 0.17f, hi = deg ? 170.f : 2.97f;
    if (!(f >= lo && f <= hi)) { g_fov_written = 0.f; return; }       // not a plausible FOV: leave it alone
    g_fov_base = f;
    static bool logged = false;
    if (!logged) { logged = true; std::fprintf(stderr, "[CAMFOV] camera fov field %g (%s), offset %d\n", f, deg ? "degrees" : "radians", off); }
    ge_fov_use_projection(false);   // this module owns the setting now (psp_ge.h)
    float n = deg ? f + float(off) : f + float(off) * 3.14159265f / 180.f;
    n = std::fmin(std::fmax(n, lo), hi);
    if (off == 0) n = f;
    std::memcpy(p, &n, sizeof n);
    g_fov_written = n;
    {   // the lock-on ring is placed by the game with its own FOV: tell the drawing the ratio of focal lengths
        const float d2r = deg ? 3.14159265f / 180.f : 1.f;
        ge_fov_match_set(off == 0 ? 0.f : 1.f / std::tan(f * d2r * 0.5f), 1.f / std::tan(n * d2r * 0.5f));
        ge_draw_set_hud_follow_scale(std::tan(f * d2r * 0.5f) / std::tan(n * d2r * 0.5f));
    }
}

// The retail battle flow phase (battle state *0x089D6A10 + 72: 0 = loading / VS page / intro, 3 = the fight, 4 = a
// finish / result scenes, 7 / 8 = leaving) says whether the fight is on; the right stick turns the camera in phase 3
// only.
uint32_t battle_flow_phase() { const uint32_t bs = rd32(0x089D6A10u); return (bs >= 0x08800000u && bs < 0x0A000000u) ? rd32(bs + 72u) : 0xFFFFu; }
// The world map / story field runs in the battle overlay with a battle object that has no fighters (+0x38 / +0x3C are
// 0) and flow phase 0, so the phase gate must not apply there: on the field the right stick turns the camera.
bool on_field() { const uint32_t bs = rd32(0x089D6A10u); return bs >= 0x08800000u && bs < 0x0A000000u && rd32(bs + 0x38u) == 0u && rd32(bs + 0x3Cu) == 0u; }
bool stick_phase_ok() {
    static const bool old = ENV_HOT("PSPRECOMP_CAM_STICK_PHASE_OLD") != nullptr;
    static const bool field_old = ENV_HOT("PSPRECOMP_CAM_STICK_FIELD_OLD") != nullptr;
    if (!field_old && on_field()) {
        static bool logged = false; if (!logged) { logged = true; std::fprintf(stderr, "[CAMGATE] on the field (a battle object without fighters): the right stick turns the camera\n"); }
        return true;
    }
    const uint32_t ph = battle_flow_phase();
    static uint32_t last = 0x10000u;
    if (ph != last) { last = ph; std::fprintf(stderr, "[CAMGATE] t=%.2fs battle phase %u: the right stick %s the camera\n", dissidia_battle_age() / 60.0f, ph, old || ph == 3u ? "turns" : "does not turn"); }
    static const bool exb_old = ENV_HOT("PSPRECOMP_CAM_STICK_EXB_OLD") != nullptr;   // no stick control in anyone's EX Burst
    return old || (ph == 3u && (exb_old || !dissidia_tagteam_exb_running()));
}

constexpr float kRate = 2.6f;      // rad/s at full deflection and sens 1.0
constexpr float kStep = 0.0012f;   // rad per mouse step at sens 1.0
void stick_rates(float sx, float sy, bool active, float* wy, float* wp) {   // response curve: fine aim near the centre, full speed at the rim
    const float m = std::sqrt(sx * sx + sy * sy);
    const float c = m > 1e-4f ? std::pow(std::fmin(m, 1.f), 1.6f) / m : 0.f;
    *wy = active ? -(g_invert_x ? -sx : sx) * c * g_sens * kRate : 0.f;          // stick right: the view turns right
    *wp = active ? (g_invert ? sy : -sy) * c * g_sens * kRate * 0.6f : 0.f;      // stick up: the view tilts up
}
// Let go of the stick: after a short pause (a brief release while adjusting must not snap back) the offset eases back to
// the game's own camera, so a big turn cannot leave the fighter out of sight. The pull ramps in over half a second.
void ease_back(float h, float idle, float vy, float vp, float* y, float* p) {
    if (idle <= g_recenter_delay) return;
    const float k = std::exp(-h * smooth01((idle - g_recenter_delay) / 0.5f) / g_recenter);
    *y *= k; *p *= k;
    if (std::fabs(*y) < 0.002f && vy == 0.f) *y = 0.f;
    if (std::fabs(*p) < 0.002f && vp == 0.f) *p = 0.f;
}
float wrap_pi(float a) { const float PI = 3.14159265f; while (a > PI) a -= 2 * PI; while (a < -PI) a += 2 * PI; return a; }

// The turn the player asks for, in real time. With the frame replay (docs/frame-rate.md) the graphics card draws the
// pictures between two game frames, some 45 ms after the camera of the later one was computed. The player's own turn
// need not wait for that: the stick and the mouse are read again for every picture (late_view, called by the renderer),
// and the picture shows the game frames' camera turned further about the fighter by what has been asked for since.
// The game's camera update takes its turn from the same sum, looking ahead to the moment its frame will be on the screen,
// so the two cannot part, and in an even turn there is nothing left to add. View state, like everything here.
struct LiveTurn {
    double at = 0, tick = 0;                              // the time the values stand for; the last camera update
    float y = 0, p = 0, vy = 0, vp = 0, wy = 0, wp = 0;   // the turn, its speed, the speed the stick asks for (rad, rad/s)
    float my = 0, mp = 0;                                 // the mouse's speed, smoothed: only for looking ahead
    float idle = 0;
    float ahead = 0;                                      // how long before it is seen the last picture that was turned on asked
    bool gate = false, center = false;                    // the player turns the camera now; an idle turn eases back
};
struct LateFrame { uint32_t gen = 0; bool ok = false; double at = 0; float y = 0, p = 0, w = 0, piv[3] = {0, 0, 0}; };   // the turn a game frame's camera has, how far pictures may add to it (0..1), its pivot
std::mutex g_live_mu;   // everything down to g_late_w
LiveTurn g_live;
LateFrame g_late_fr[8]; uint32_t g_late_gen = 0;
double g_late_asked = 0;       // the last picture that asked
constexpr double kStill = 0.3; // seconds without a picture, or without a camera update: there are none any more
float g_late_lead = 0.047f;    // from a camera update to the moment its frame is on the screen as it is (t = 1)
float g_late_w = 0.f;
bool g_late_on = true, g_late_testing = false;
float g_late_room = 0.12f;     // of the picture's width: what the game draws beside it
float g_late_test[2] = {0.f, 0.f}, g_late_lead_fix = -1.f;
int g_late_log = 0;
float g_nt_up[3]; bool g_nt_up_on = false, g_nt_close = false; void nt_near_plane(); void nt_sounds_step();   // the drawn camera's up vector in this update (NT's cameras lean)
bool g_framed = false;         // this update's camera was placed by entr_frame / vic_frame / cine_frame
float g_nt_fov = 0.f;          // the fov (degrees) nt_frame wants of this update, 0 = none
bool g_tilt_known = false; float g_tilt_lo = 0.f, g_tilt_hi = 0.f;   // the tilt the limits allow in this update

float turn_in(float h, float v, float w) { return g_stick_tc > 0.f ? w * h + (v - w) * g_stick_tc * (1.f - std::exp(-h / g_stick_tc)) : w * h; }   // of a speed v that eases to w
void live_step(double now) {   // (locked)
    LiveTurn& L = g_live;
    const float h = std::fmin(static_cast<float>(now - L.at), 0.1f);
    if (!(h > 0.f)) return;
    L.at = now;
    float sx = 0, sy = 0;
    bool active = L.gate && !dissidia_lock_list_stick() && psp_ctrl_right_stick(&sx, &sy);
    stick_rates(sx, sy, active, &L.wy, &L.wp);
    L.y += turn_in(h, L.vy, L.wy); L.p += turn_in(h, L.vp, L.wp);
    const float e = g_stick_tc > 0.f ? std::exp(-h / g_stick_tc) : 0.f;
    L.vy = L.wy + (L.vy - L.wy) * e; L.vp = L.wp + (L.vp - L.wp) * e;
    if (!active && std::fabs(L.vy) < 1e-3f) L.vy = 0.f;
    if (!active && std::fabs(L.vp) < 1e-3f) L.vp = 0.f;
    float mx = 0, my = 0, ty = 0, tp = 0;
    if (psp_ctrl_take_mouse_look(&mx, &my) && L.gate && (mx != 0.f || my != 0.f)) {   // by the distance it moved: no curve, no easing, no top speed
        ty = (g_invert_x ? mx : -mx) * kStep * g_sens; tp = (g_invert ? -my : my) * kStep * 0.6f * g_sens;
        L.y += ty; L.p += tp; active = true;
    }
    const float k = 1.f - std::exp(-h / 0.03f);
    L.my += (ty / h - L.my) * k; L.mp += (tp / h - L.mp) * k;
    if (std::fabs(L.my) < 1e-2f) L.my = 0.f;
    if (std::fabs(L.mp) < 1e-2f) L.mp = 0.f;
    if (active) L.idle = 0.f;
    else {
        L.idle += h;
        if (g_recenter > 0.f && L.center) ease_back(h, L.idle - 0.5f * h, L.vy, L.vp, &L.y, &L.p);
    }
    L.y = wrap_pi(L.y);
}
void live_ahead(float h, float* y, float* p) {   // the turn h seconds later if the player goes on like this (locked)
    const LiveTurn& L = g_live;
    *y = L.y + turn_in(h, L.vy, L.wy); *p = L.p + turn_in(h, L.vp, L.wp);
    if (g_recenter > 0.f && L.center && L.idle > 0.f) ease_back(h, L.idle + 0.5f * h, L.vy, L.vp, y, p);
}
// The turn is set, not turned (back to the game's camera): the pictures of the frames before it are to stay as they are.
void live_set(float y, float p) {   // (locked)
    LiveTurn& L = g_live;
    for (LateFrame& f : g_late_fr) { f.y += y - L.y; f.p += p - L.p; }
    L.y = y; L.p = p; L.vy = L.vp = L.wy = L.wp = L.my = L.mp = L.idle = 0.f;
}
bool look_at(const float e[3], const float b[3], float R[3][3]) {   // rows right, up, back of a camera at e that looks along -b, upright
    (void)e;
    const float h = std::sqrt(b[0] * b[0] + b[2] * b[2]);
    if (!(h > 1e-3f)) return false;
    R[0][0] = b[2] / h; R[0][1] = 0.f; R[0][2] = -b[0] / h;                                      // (0,1,0) x b
    for (int i = 0; i < 3; i++) R[2][i] = b[i];
    R[1][0] = b[1] * R[0][2] - b[2] * R[0][1]; R[1][1] = b[2] * R[0][0] - b[0] * R[0][2]; R[1][2] = b[0] * R[0][1] - b[1] * R[0][0];   // b x right
    return true;
}
// The camera of view matrix v (4x3, GE layout) turned by (ey, ep) about piv as dissidia_cam_seteye turns it: the motion of
// view space that does it.
bool turn_view(const float v[12], const float piv[3], float ey, float ep, float d[12]) {
    float eye[3] = {0.f, 0.f, 0.f}, back[3] = {0.f, 0.f, 0.f};
    for (int r = 0; r < 3; r++) {   // (a blended matrix is a touch short of orthonormal)
        const float a[3] = {v[r], v[3 + r], v[6 + r]}, n = a[0] * a[0] + a[1] * a[1] + a[2] * a[2];
        if (!(n > 1e-6f)) return false;
        for (int i = 0; i < 3; i++) { eye[i] -= v[9 + r] * a[i] / n; if (r == 2) back[i] = a[i] / std::sqrt(n); }
    }
    float R0[3][3], R1[3][3];
    if (!look_at(eye, back, R0)) return false;
    float E[3] = {eye[0] - piv[0], eye[1] - piv[1], eye[2] - piv[2]};
    const float horiz = std::sqrt(E[0] * E[0] + E[2] * E[2]);
    if (!(horiz > 1e-2f)) return false;
    const float el = std::atan2(E[1], horiz), d2r = 3.14159265f / 180.f;
    const float nel = std::fmin(std::fmax(el + ep, std::fmin(g_pitch_min * d2r, el)), std::fmax(g_pitch_max * d2r, el));
    const float cy = std::cos(ey), sy = std::sin(ey);
    auto yaw = [&](float o[3]) { const float x = o[0] * cy + o[2] * sy, z = o[2] * cy - o[0] * sy; o[0] = x; o[2] = z; };
    yaw(E); yaw(back);
    const float ax = E[2] / horiz, az = -E[0] / horiz, th = -(nel - el), ct = std::cos(th), st = std::sin(th);
    auto tilt = [&](float o[3]) {
        const float dot = ax * o[0] + az * o[2], cx = -az * o[1], cyv = az * o[0] - ax * o[2], cz = ax * o[1];
        const float q[3] = {o[0] * ct + cx * st + ax * dot * (1 - ct), o[1] * ct + cyv * st, o[2] * ct + cz * st + az * dot * (1 - ct)};
        o[0] = q[0]; o[1] = q[1]; o[2] = q[2];
    };
    tilt(E); tilt(back);
    const float e1[3] = {piv[0] + E[0], piv[1] + E[1], piv[2] + E[2]};
    if (!look_at(e1, back, R1)) return false;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) d[c * 3 + r] = R1[r][0] * R0[c][0] + R1[r][1] * R0[c][1] + R1[r][2] * R0[c][2];
        d[9 + r] = R1[r][0] * (eye[0] - e1[0]) + R1[r][1] * (eye[1] - e1[1]) + R1[r][2] * (eye[2] - e1[2]);
    }
    return true;
}
bool late_view(uint32_t gen, float t, std::chrono::steady_clock::time_point shown, const float v[12], float d[12]) {   // render thread (GeLateView)
    constexpr float kMaxYaw = 0.35f, kMaxPitch = 0.2f;   // what the game frame drew ends somewhere beside the picture
    const double vis = std::chrono::duration<double>(shown.time_since_epoch()).count();
    float ey, ep, piv[3];
    {
        std::lock_guard<std::mutex> lk(g_live_mu);
        const double now = now_s();
        LiveTurn& L = g_live;
        g_late_asked = now;
        const LateFrame* a = &g_late_fr[gen & 7u];
        if (a->gen != gen) { a = &g_late_fr[g_late_gen & 7u]; t = 1.f; }   // no camera update in that frame (the pause menu): the last one stands
        else if (t < 1.f && vis > a->at) g_late_lead += (std::fmin(static_cast<float>(vis - a->at) + (1.f - t) / 30.f, 0.15f) - g_late_lead) * 0.02f;
        if (!a->ok) return false;
        const LateFrame& b = g_late_fr[(a->gen - 1u) & 7u];
        const LateFrame& q = b.ok && b.gen == a->gen - 1u ? b : *a;
        if (now - L.tick < 0.12) { live_step(now); L.ahead = std::fmin(std::fmax(static_cast<float>(vis - now), 0.f), 0.03f); }
        else if (now - L.tick < kStill) L.at = now;   // the game is late: the turn waits for it (and L.ahead with it, else it would tremble)
        else {   // the game stands still: the picture settles on the last game frame's camera
            const float k = 1.f - std::exp(-std::fmin(static_cast<float>(now - L.at), 0.1f) / 0.1f);
            if (L.vy != 0.f || L.vp != 0.f || L.wy != 0.f || L.wp != 0.f) live_ahead(L.ahead, &L.y, &L.p);   // from where the pictures are
            L.at = now; L.vy = L.vp = L.wy = L.wp = L.my = L.mp = 0.f;
            const float dy = wrap_pi(a->y - L.y), dp = a->p - L.p;
            if (std::fabs(dy) + std::fabs(dp) < 1e-4f) { L.y = a->y; L.p = a->p; } else { L.y += dy * k; L.p += dp * k; }
        }
        const float w = q.w + (a->w - q.w) * t;
        float y, p;
        live_ahead(L.ahead, &y, &p);
        ey = wrap_pi(y - (q.y + wrap_pi(a->y - q.y) * t)) * w;
        ep = (p - (q.p + (a->p - q.p) * t)) * w;
        for (int i = 0; i < 3; i++) piv[i] = q.piv[i] + (a->piv[i] - q.piv[i]) * t;
        if (g_late_log > 0) std::fprintf(stderr, "[LATE] vis=%.5f now=%.5f gen=%u t=%.3f turn=%.5f,%.5f frame=%.5f,%.5f w=%.2f lead=%.1f", vis, now, gen, t, y, p, a->y, a->p, w, g_late_lead * 1000.f);
    }
    if (g_late_testing) { ey = g_late_test[0]; ep = g_late_test[1]; }
    ey = std::fmin(std::fmax(ey, -kMaxYaw), kMaxYaw); ep = std::fmin(std::fmax(ep, -kMaxPitch), kMaxPitch);
    const bool on = (ey != 0.f || ep != 0.f) && turn_view(v, piv, ey, ep, d);
    if (g_late_log > 0) {   // ... and the camera the picture has: direction and height angle as seen from the picture, before and after
        g_late_log--;
        float b0[3], b1[3];
        for (int i = 0; i < 3; i++) { b0[i] = v[i * 3 + 2]; b1[i] = on ? d[2] * v[i * 3] + d[5] * v[i * 3 + 1] + d[8] * v[i * 3 + 2] : b0[i]; }
        auto az = [](const float* b) { return std::atan2(b[0], b[2]); };
        auto el = [](const float* b) { return std::atan2(b[1], std::sqrt(b[0] * b[0] + b[2] * b[2])); };
        std::fprintf(stderr, " extra=%.5f,%.5f from=%.5f,%.5f to=%.5f,%.5f\n", on ? ey : 0.f, on ? ep : 0.f, az(b0), el(b0), az(b1), el(b1));
    }
    return on;
}

// CAM_UPDATE is a battle-overlay address; the menu/extra overlays map other code there.
void dissidia_cam_update(uint8_t* rdram, recomp_context* ctx) {
    uint32_t id = overlay_id();
    {   // diagnostic (PSPRECOMP_ROLLBACK_CAMLOG=1): does the camera manager update run in a rollback's re-simulated passes?
        static const bool cl = ENV_HOT("PSPRECOMP_ROLLBACK_CAMLOG") != nullptr; static uint64_t n[2] = {};
        if (cl && id == 1) { const int r = ::g_ge_resim.load() ? 1 : 0; if ((++n[r] & (n[r] - 1)) == 0) std::fprintf(stderr, "[CAMRS] camera updates: %llu in played passes, %llu in re-simulated passes\n", (unsigned long long)n[0], (unsigned long long)n[1]); }
    }
    if (id == 1) dissidia_tagteam_frame(rdram, ctx);
    if (id != 1) {
        FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(CAM_UPDATE) : id == 3 ? dissidia_ovl_extra_lookup(CAM_UPDATE) : nullptr;
        if (f) f(rdram, ctx);
        return;
    }
    const double t = now_s();
    double dt = t - g_last_t;
    const bool fresh = g_last_t == 0 || dt > 1.0;
    if (fresh) { g_rb_cam_have = g_rb_cam_pending = false; std::memset(g_rb_cam_off, 0, sizeof g_rb_cam_off); g_yaw = g_pitch = g_vyaw = g_vpitch = 0.f; dt = 0; g_ever_locked = g_held_valid = false; g_locked = true; g_piv_ok = g_rad_ok = g_off_ok = false; }   // new battle / long pause: reset
    g_last_t = t;
    if (dt > 0.1) dt = 0.1;
    // Frames of the game are 1/30 s apart whatever moment they are computed at, and are shown that way: with measured times the turn of the
    // right stick would run unevenly. A drawn-only frame of the 30 Hz logic and a rollback's re-simulated pass take no time.
    static const bool even_off = std::getenv("PSPRECOMP_CAM_EVEN_OLD") != nullptr;
    if (dt > 0 && !even_off) if (const float s = dissidia_frame_seconds(); s >= 0.f) dt = s;
    if (::g_ge_resim.load(std::memory_order_relaxed)) dt = 0;
    g_cam_clock += dt;
    g_dt = static_cast<float>(dt);
    g_mgr = static_cast<uint32_t>(ctx->r[4]);
    // Widescreen: the camera object keeps its aspect ratio at +0xCC (+0xC0 = {fov, near, far, aspect}, 480/272 on the
    // PSP), used for culling. It is made wide only AFTER the camera update, so the update and HUD projection (e.g. the
    // lock-on ring) see the PSP aspect.
    static const bool wide_cull = !(ENV_HOT("PSPRECOMP_WIDE_CULL") && ENV_HOT("PSPRECOMP_WIDE_CULL")[0] == '0');   // =0: the PSP's own aspect (A/B tests)
    const bool set_wide = wide_cull && ge_draw_widescreen();
    auto set_aspect = [&](float asp) { gw_memcpy(rdram, rdram + psp_off((g_mgr + 0xCCu)), &asp, sizeof asp); };
    static bool roomy = false;
    if (set_wide || roomy) set_aspect(480.0f / 272.0f);
    roomy = false;
    float sx = 0, sy = 0;
    bool active = psp_ctrl_right_stick(&sx, &sy);
    if (!g_free || dissidia_lock_list_stick()) { active = false; sx = sy = 0.f; }
    const bool moved = dissidia_split_main_moved();   // split screen: this camera is another player's now, not the one with the right stick
    if (!stick_phase_ok() || moved) {   // the right stick turns the camera only in the fight (not the VS page, the intro / banters, the kill cam, the victory / defeat scenes); an offset left over snaps back at once
        active = false; sx = sy = 0.f;
        if (g_yaw != 0.f || g_pitch != 0.f || g_vyaw != 0.f || g_vpitch != 0.f) { g_yaw = g_pitch = g_vyaw = g_vpitch = 0.f; g_idle = 0.f; }
    }
    {   // lock-on state of the player's fighter
        bool locked = true, known = false;
        // The hold is a battle feature, off on the world map: the walker never has a lock target, so the hold would
        // freeze the game's last view and slide it along with no terrain pull-in or event shots, ending inside cliffs.
        // PSPRECOMP_CAM_HOLD_FIELD_OLD=1 turns this off.
        static const bool hold_field_old = ENV_HOT("PSPRECOMP_CAM_HOLD_FIELD_OLD") != nullptr;
        const bool field = !hold_field_old && on_field();
        if (field) {
            if (g_held_valid || g_holding) { g_held_valid = g_holding = false; g_relock_w = 0.f; }
            static bool logged = false; if (!logged) { logged = true; std::fprintf(stderr, "[CAMHOLD] on the field: no free hold (the game's camera follows the walker)\n"); }
        }
        // From the final hit on the game films the fight's end: a view held since the lock went would stay at its place and
        // hide the winner. PSPRECOMP_CAM_HOLD_VICTORY_OLD=1: as before.
        static const bool hold_vic_old = ENV_HOT("PSPRECOMP_CAM_HOLD_VICTORY_OLD") != nullptr;
        const uint32_t ph = battle_flow_phase();
        const bool filmed = !field && ((!hold_vic_old && ph >= 4u && ph != 0xFFFFu) || (psp_vr::headset() && dissidia_tagteam_killcam()));
        if (filmed) { g_held_valid = g_holding = false; g_relock_w = 0.f; }
        const uint32_t pl = g_hold_on && g_lock_fn && !field && !filmed ? dissidia_player_actor() : 0;
        bool told = false;
        if (pl && ram_ok(pl, 0x5B0)) {
            uint32_t blk; std::memcpy(&blk, g_ram + psp_off((pl + ACT_LOCK)), 4);
            if (ram_ok(blk, 0x140)) {
                const recomp_context saved = *ctx;
                ctx->r[4] = static_cast<int32_t>(blk);
                g_lock_fn(rdram, ctx);
                const uint32_t tgt = static_cast<uint32_t>(ctx->r[2]);
                *ctx = saved;
                locked = tgt != 0; known = true;
                if (psp_vr::headset()) {
                    float me[3], foe[3];
                    if ((told = rdvec(pl + ACT_POS, me))) psp_vr::set_duel(me, tgt && ram_ok(tgt, 0x100) && rdvec(tgt + ACT_POS, foe) ? foe : nullptr, tgt, in_own_move(pl), dissidia_lock_choosing(pl));
                }
                if (locked && !g_ever_locked) { g_ever_locked = true; g_first_lock_t = t; }
                if (g_force_unlock_s >= 0 && g_ever_locked && t - g_first_lock_t > g_force_unlock_s) locked = false;
                if (g_lock_logs && (locked != g_locked || !g_lock_known)) {
                    g_lock_logs--;
                    std::fprintf(stderr, "[CAMLOCK] age %.0f player %08X lock block %08X target %08X -> %s\n", dissidia_battle_age(), pl, blk, tgt, locked ? "locked" : "NOT locked");
                }
            }
        }
        if (!told) psp_vr::end_duel();
        if (g_lock_logs > 0 && !known) { static int n = 0; if (n++ % 60 == 0) std::fprintf(stderr, "[CAMLOCK] unknown: player %08X\n", pl); }
        if (!g_ever_locked && (!dissidia_rb_battle_live() || dissidia_battle_age() - dissidia_tagteam_intro_delay() < g_arm_ticks)) { locked = true; known = false; }   // intro (longer with a held flow): the game's camera runs
        if (g_locked && !locked && g_game_valid) {
            g_relock_w = 0.f;   // just lost the lock: freeze the camera where the game had it
            std::memcpy(g_held_e, g_game_e, sizeof g_held_e); std::memcpy(g_held_t, g_game_t, sizeof g_held_t); g_held_valid = true; g_held_p_set = false;
        }
        if (!locked && !g_locked && !g_held_valid && g_game_valid) {   // (first update already unlocked)
            std::memcpy(g_held_e, g_game_e, sizeof g_held_e); std::memcpy(g_held_t, g_game_t, sizeof g_held_t); g_held_valid = true; g_held_p_set = false;
        }
        if (!g_locked && locked) g_relock_w = 1.f;   // (the held rig keeps following the fighter meanwhile)   // lock regained: ease from the held camera back to the game's
        g_locked = locked; g_lock_known = known;
        g_holding = known && !locked && g_held_valid;
        if (known && locked && g_relock_w <= 0.f) g_held_valid = false;
    }
    const bool recenter = psp_ctrl_take_camera_recenter();   // R3 / C: back to the game's camera now
    if (recenter) { g_yaw = g_pitch = g_vyaw = g_vpitch = 0.f; g_idle = 0.f; }
    const bool gate = g_free && stick_phase_ok() && !moved, center = !(g_lock_known && !g_locked);
    uint32_t gen = 0;
    bool live = false;   // the pictures shown now ask for the turn themselves (late_view)
    if (g_late_on && g_free && dt > 0 && dissidia_hud_gen(&gen)) {
        std::lock_guard<std::mutex> lk(g_live_mu);
        LiveTurn& L = g_live;
        const double now = now_s();
        live = now - g_late_asked < kStill;
        if (live) {
            if (fresh || recenter || !gate) { live_set(0.f, 0.f); L.at = now; g_late_w = 0.f; }
            L.gate = gate; L.center = center; L.tick = now;
            live_step(now);
            const float ahead = g_late_lead_fix >= 0.f ? g_late_lead_fix : g_late_lead;
            live_ahead(ahead, &g_yaw, &g_pitch);
            g_yaw += L.my * ahead; g_pitch += L.mp * ahead;
            g_ahead_y = g_yaw - L.y;
            g_vyaw = L.vy; g_vpitch = L.vp; g_idle = L.idle;
        }
    }
    if (g_free && !moved) g_rstick_consumed_until_ms.store(now_ms() + 400, std::memory_order_relaxed);   // (off: the right stick stays the D-pad)
    if (!live) {   // ease the angular velocity towards what the stick asks for
        g_ahead_y = 0.f;
        float wy, wp; stick_rates(sx, sy, active, &wy, &wp);
        const float k = ease_k(g_stick_tc);
        g_vyaw += (wy - g_vyaw) * k; g_vpitch += (wp - g_vpitch) * k;
        if (!active && std::fabs(g_vyaw) < 1e-3f) g_vyaw = 0.f;
        if (!active && std::fabs(g_vpitch) < 1e-3f) g_vpitch = 0.f;
        g_yaw += g_vyaw * g_dt; g_pitch += g_vpitch * g_dt;
    }
    // The mouse turns the view by the distance it moved: no curve, no easing, no top speed. A pass without time (drawn
    // only, or re-simulated) leaves the distance for the next one.
    if (float mx = 0, my = 0; !live && dt > 0 && psp_ctrl_take_mouse_look(&mx, &my) && gate && (mx != 0.f || my != 0.f)) {
        g_yaw += (g_invert_x ? mx : -mx) * kStep * g_sens;
        g_pitch += (g_invert ? -my : my) * kStep * 0.6f * g_sens;
        active = true;
    }
    if (live) {}
    else if (active) g_idle = 0.f;
    else {
        g_idle += static_cast<float>(dt);
        if (g_recenter > 0.f && dt > 0 && center) ease_back(static_cast<float>(dt), g_idle, g_vyaw, g_vpitch, &g_yaw, &g_pitch);
    }
    // Test aid (multiplayer determinism): PSPRECOMP_CAM_FORCE_YAW=<radians> holds this machine's free camera at that yaw / PSPRECOMP_CAM_FORCE_PITCH likewise,
    // so machines with different local cameras can be run against each other (the simulation must not notice).
    { static const char* fy = ENV_HOT("PSPRECOMP_CAM_FORCE_YAW"); static const char* fp = ENV_HOT("PSPRECOMP_CAM_FORCE_PITCH"); if (fy) g_yaw = static_cast<float>(std::atof(fy)); if (fp) g_pitch = static_cast<float>(std::atof(fp)); }
    g_yaw = wrap_pi(g_yaw);   // unbounded, but kept in (-pi, pi]
    if (g_dissidia_cine_seq != g_cine_seen) {         // a new hitcam= request
        g_cine_seen = g_dissidia_cine_seq;
        g_cine_actor = g_dissidia_cine_actor; g_cine_t0 = g_cam_clock; g_cine_len = g_dissidia_cine_ticks / 60.0; g_cine_side = 0.f;
    }
    apply_fov(rdram);   // the update (lock-on ring placement) sees the wider view too
    g_in_update = true; g_eye_calls = 0; g_cc_done = false; g_framed = g_tilt_known = g_nt_up_on = g_nt_close = false; g_nt_fov = 0.f;
    g_orig_update(rdram, ctx);
    g_in_update = false;
    if (g_late_on && g_free && dt > 0) {   // what this frame's camera has of the turn, for the pictures shown of it
        float P[3] = {0, 0, 0};
        const bool pl = g_pivot_on && pl_pos(P);
        std::lock_guard<std::mutex> lk(g_live_mu);
        LiveTurn& L = g_live;
        if (!live) { L = LiveTurn{}; L.y = g_yaw; L.p = g_pitch; L.vy = g_vyaw; L.vp = g_vpitch; L.idle = g_idle; L.at = L.tick = now_s(); L.gate = gate; L.center = center; }
        else if (g_tilt_known) L.p = std::fmin(std::fmax(L.p, g_tilt_lo), g_tilt_hi);   // keep the sum inside the window (no wind-up)
        g_late_w = live && gate && pl && !g_framed ? std::fmin(1.f, g_late_w + g_dt / 0.15f) : 0.f;
        if (dissidia_hud_gen(&gen)) {
            LateFrame& r = g_late_fr[gen & 7u];
            r.gen = g_late_gen = gen; r.ok = pl; r.at = t; r.y = g_yaw; r.p = g_pitch; r.w = g_late_w;
            for (int i = 0; i < 3; i++) r.piv[i] = g_piv_ok ? g_piv[i] : P[i] + (i == 1 ? 1.0f : 0.f);
        }
    }
    {   // PSPRECOMP_CAMF_LOG=<n>: one line per update for n updates (camera tests: smoothness of the final eye)
        static int left = [] { const char* e = ENV_HOT("PSPRECOMP_CAMF_LOG"); return e ? std::atoi(e) : 0; }();
        float P[3] = {0, 0, 0};
        if (left > 0 && pl_pos(P)) {
            left--;
            std::fprintf(stderr, "[CAMF] t=%.4f ph=%u age=%.1f yaw=%.4f pitch=%.4f hold=%d eye=%.4f,%.4f,%.4f game=%.4f,%.4f,%.4f pl=%.4f,%.4f,%.4f\n", t, battle_flow_phase(), dissidia_battle_age() / 60.0f, g_yaw, g_pitch, (int)g_holding,
                         g_final_eye[0], g_final_eye[1], g_final_eye[2], g_game_e[0], g_game_e[1], g_game_e[2], P[0], P[1], P[2]);
        }
    }
    {   // our own camera (turned view or hold): the game's wall fade used its eye, so fade what blocks ours
        float P[3];
        const bool ours = (g_yaw != 0.f || g_pitch != 0.f || g_holding) && g_blocker_on && pl_pos(P);
        if (ours) P[1] += 1.0f;
        ge_draw_set_view_blocker(ours, P, g_final_eye);
    }
    // The partners' spawn leaves the camera object's fov 0 for an update, which gives a frame of stray polygons. While
    // the intro is held the last retail fov stands in (a write here, unlike one inside SetEye, reaches the projection).
    if (dissidia_tagteam_intro_hold() && g_pre_fov > 1.f && !(rdf(g_mgr + 0xC0u) >= 1.f) && !ENV_HOT("PSPRECOMP_BANTER_NOFOVFIX")) wrf(g_mgr + 0xC0u, g_pre_fov);
    apply_fov(rdram);   // the render camera copy, culling and the GE projection use it
    if (g_nt_fov > 0.f) {   // only here: 012's script still moves its own fov after SetEye, and the projection takes the moved one
        const float fv = rdf(g_mgr + 0xC0u), r = fv > 3.2f ? 3.14159265f / 180.f : 1.f;
        if (fv > 1e-3f) { ge_set_fov_scale(std::tan(fv * r * 0.5f) / std::tan(g_nt_fov * 3.14159265f / 360.f)); g_fov_scaled = true; }
    }
    nt_near_plane();
    nt_sounds_step();
    // The pictures shown of this frame may be turned a little further than its camera (late_view), and the game leaves out what its
    // own view does not reach: that view gets some room at the sides.
    // (The GE projection takes its aspect ratio from the same place: the renderer gives the picture its own angle back.)
    roomy = live && g_late_room > 0.f;
    float aspect = static_cast<float>(set_wide ? ge_draw_widescreen_width() : 480) / 272.0f;
    if (roomy) { aspect *= 1.f + g_late_room; ge_draw_set_cull_room(aspect, 1.f + g_late_room); }
    if (set_wide || roomy) set_aspect(aspect);
}

// After a slot fighter's KO swap the game's camera sometimes computes eye / look-at = NaN (a lock block's +0x40..
// words) and keeps them: empty sky and static (the audio listener is the camera). Replace them here: look at the
// player's fighter from the last good eye's side. PSPRECOMP_TAGTEAM_NOCAMNAN=1 turns this off.
static void nan_guard(uint32_t cam, uint32_t eye) {
    if (!g_in_update || cam != g_mgr) return;
    static const bool off = ENV_HOT("PSPRECOMP_TAGTEAM_NOCAMNAN") != nullptr;
    if (off) return;
    float v[6]; bool bad = false;
    for (int i = 0; i < 3; i++) { v[i] = rdf(eye + 4u * i); v[3 + i] = rdf(eye + 0x10u + 4u * i); }
    for (float f : v) if (!std::isfinite(f) || std::fabs(f) > 1.0e6f) bad = true;
    static float good[6] = {0, 0, 0, 0, 0, 0}; static bool have = false; static int n = 0;
    if (!bad) { for (int i = 0; i < 6; i++) good[i] = v[i]; have = true; return; }
    float P[3] = {0, 0, 0}; const bool pl = pl_pos(P) && std::isfinite(P[0]) && std::isfinite(P[1]) && std::isfinite(P[2]);
    float T[3], E[3];
    if (pl) { T[0] = P[0]; T[1] = P[1] + 1.4f; T[2] = P[2]; } else for (int i = 0; i < 3; i++) T[i] = have ? good[3 + i] : 0.f;
    float dx = have ? good[0] - T[0] : 0.f, dz = have ? good[2] - T[2] : 6.f;
    float len = std::sqrt(dx * dx + dz * dz);
    if (!(len > 0.5f)) { dx = 0.f; dz = 6.f; len = 6.f; }
    const float r = len < 4.f ? 4.f : (len > 8.f ? 8.f : len);
    E[0] = T[0] + dx / len * r; E[1] = T[1] + 2.0f; E[2] = T[2] + dz / len * r;
    for (int i = 0; i < 3; i++) { wrf(eye + 4u * i, E[i]); wrf(eye + 0x10u + 4u * i, T[i]); good[i] = E[i]; good[3 + i] = T[i]; }
    have = true;
    if (n++ < 5 || n % 600 == 0) std::fprintf(stderr, "[CAMNAN] SetEye got NaN / garbage (%f %f %f | %f %f %f): eye/look-at replaced (player %d) n=%d\n", v[0], v[1], v[2], v[3], v[4], v[5], (int)pl, n);
}

// Rollback camera smoothing: a rollback that moves the enemy would jerk the whole stage, so the difference to the
// corrected camera fades with time constant PSPRECOMP_ROLLBACK_CAM_SMOOTH_MS (default 70; 0 = off). View only, applied
// to the final eye / target, never in a re-simulated pass; jumps over 2.5 m (a cut, an EX Burst) are not smoothed.
void rb_cam_smooth(uint32_t eye) {
    static const float tau = [] { const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_CAM_SMOOTH_MS"); return (e && e[0] ? static_cast<float>(std::atof(e)) : 70.f) / 1000.f; }();
    if (tau <= 0.f || ::g_ge_resim.load()) return;
    float R[6];
    for (int i = 0; i < 3; i++) { R[i] = rdf(eye + 4u * i); R[3 + i] = rdf(eye + 0x10u + 4u * i); }
    if (g_rb_cam_pending) {
        g_rb_cam_pending = false;
        if (g_rb_cam_have) {
            float o[6], m2e = 0.f, m2t = 0.f;
            for (int i = 0; i < 6; i++) o[i] = g_rb_cam_shown[i] + g_rb_cam_vel[i] - R[i];
            for (int i = 0; i < 3; i++) { m2e += o[i] * o[i]; m2t += o[3 + i] * o[3 + i]; }
            if (m2e < 2.5f * 2.5f && m2t < 2.5f * 2.5f) { std::memcpy(g_rb_cam_off, o, sizeof o); g_rb_cam_n++; g_rb_cam_sum += std::sqrt(m2e); }
            else { std::memset(g_rb_cam_off, 0, sizeof g_rb_cam_off); g_rb_cam_big++; }
            if (((g_rb_cam_n + g_rb_cam_big) & (g_rb_cam_n + g_rb_cam_big - 1)) == 0)
                std::fprintf(stderr, "[CAMRB] %llu rollback corrections of the camera smoothed (mean eye offset %.3f m), %llu too big (cuts)\n", (unsigned long long)g_rb_cam_n, g_rb_cam_n ? g_rb_cam_sum / g_rb_cam_n : 0.f, (unsigned long long)g_rb_cam_big);
        }
    } else {
        const float k = std::exp(-g_dt / tau);
        for (float& v : g_rb_cam_off) v *= k;
    }
    float S[6];
    for (int i = 0; i < 6; i++) S[i] = R[i] + g_rb_cam_off[i];
    if (g_rb_cam_off[0] != 0.f || g_rb_cam_off[1] != 0.f || g_rb_cam_off[2] != 0.f || g_rb_cam_off[3] != 0.f || g_rb_cam_off[4] != 0.f || g_rb_cam_off[5] != 0.f)
        for (int i = 0; i < 3; i++) { wrf(eye + 4u * i, S[i]); wrf(eye + 0x10u + 4u * i, S[3 + i]); }
    if (g_rb_cam_have) for (int i = 0; i < 6; i++) { const float v = S[i] - g_rb_cam_shown[i]; g_rb_cam_vel[i] = std::fabs(v) < 0.5f ? v : 0.f; }
    std::memcpy(g_rb_cam_shown, S, sizeof S); g_rb_cam_have = true;
}

// Split screen in one game. The update makes player 1's camera (free camera, hold and all), kept here; then the eye /
// look-at of the view this frame shows goes in its place.
float g_split_p1[6] = {}; bool g_split_p1_ok = false;
void split_view_eye(uint32_t eye) {   // the view of dissidia_tagteam_split_camera over player 1's; the view choice is only for this call
    if (!view_follow_frame(eye)) view_slot_frame(eye);
    int n = 0, v = 0; psp_split_get(&n, &v);
    if (n > 1) { dissidia_camera_set_view_slot(-1); dissidia_camera_set_view_follow(0); }
    static int sl = [] { const char* e = std::getenv("PSPRECOMP_SPLIT_CAMLOG"); return e ? std::atoi(e) : 0; }();   // =<n>: the next n cameras of a split screen: the view, player 1's eye, the shown eye and look-at
    if (sl > 0 && n > 1) { sl--; std::fprintf(stderr, "[SPLITCAM] view %d game eye %.2f %.2f %.2f shown %.2f %.2f %.2f look-at %.2f %.2f %.2f\n", v, g_split_p1[0], g_split_p1[1], g_split_p1[2], rdf(eye), rdf(eye + 4), rdf(eye + 8), rdf(eye + 0x10), rdf(eye + 0x14), rdf(eye + 0x18)); }
}
void split_eye(uint32_t eye) {
    for (int i = 0; i < 3; i++) { g_split_p1[i] = rdf(eye + 4u * i); g_split_p1[3 + i] = rdf(eye + 0x10u + 4u * i); }
    g_split_p1_ok = true;
    if (dissidia_tagteam_split_camera()) split_view_eye(eye);
}

// ---- NT's intro (nt_scenes.h) ----
// 012's intro runs as it is: its scripts, its times and its camera, which the fighters are steered by when the fight starts. NT's camera is only
// drawn over it, from the shown fighter's motion time; the rest of NT's longer scene plays while everything but that fighter is held.
uint32_t g_nt_held = 0; float g_nt_until = 0.f;
uint32_t nt_actor(uint32_t side) { const uint32_t bs = rd32(0x089D6A10u), a = ram_ok(bs, 0x80) ? rd32(bs + 56u + 4u * side) : 0u; return ram_ok(a, 0x12D0) ? a : 0u; }
uint32_t nt_script(uint32_t a) { return rd32(a + 0x180u) & 0xFFFFu; }
/// NT's close-ups go to 0.64 m from a face, and 012's camera cuts off everything nearer than 1 m (+0xC4): heads would be open. Nearer in NT's scenes.
void nt_near_plane() {
    constexpr float kNear = 0.25f;
    static float game = 0.f;   // 012's own, while ours is in
    bool on = g_nt_close;
    if (const uint32_t ph = battle_flow_phase(); !on && ph >= 4u && ph != 0xFFFFu)
        for (uint32_t s = 0; s < 2 && !on; s++) { const uint32_t a = nt_actor(s), k = a ? nt_script(a) : 0u; on = (k == 1200u || k == 1210u) && dissidia_nt_shots(s); }
    const uint32_t at = g_mgr + 0xC4u; const float now = rdf(at);
    if (now != kNear) game = now;
    if (on ? now > kNear : now == kNear && game > kNear) wrf(at, on ? kNear : game);
}
/// The side whose camera the game shows now (each fighter has a controller, actor + 0x5AC; the picture's eye is the shown one's).
int nt_shown(const float* eye) {
    int best = -1; float bd = 0.f;
    for (uint32_t s = 0; s < 2; s++) {
        const uint32_t a = nt_actor(s), c = a ? rd32(a + 0x5ACu) : 0u; float e[3];
        if (!c || !ram_ok(c, 0x100) || !rdvec(c, e)) continue;
        const float d = (e[0] - eye[0]) * (e[0] - eye[0]) + (e[1] - eye[1]) * (e[1] - eye[1]) + (e[2] - eye[2]) * (e[2] - eye[2]);
        if (best < 0 || d < bd) { best = int(s); bd = d; }
    }
    return best;
}
// Feathers in NT's intro. 012 sheds them at the times of its own motion, and its feathers stand still while the scene is held. NT's scene has a set of
// its own, let go as NT's wings sweep (NtShots::feathers), drawn in place of the game's. It takes the game's place in memory only for the length of a
// call, random numbers included, so the game's own feathers (replays, online) go on as if it were not there.
constexpr uint32_t kFeathers = 40u, kFeatherSize = 0x60u, kEffectRandom = 0x09AFB89Cu;
struct NtFeathers {
    uint32_t actor = 0;                     // the fighter whose scene is shown; 0: none
    float last = -1.f;                      // motion time up to which feathers were let go
    uint32_t first = 0, count = 0, random = 0x4E54u;
    uint8_t set[kFeathers * kFeatherSize] = {};
} g_ntf;
uint32_t nt_pool() { const uint32_t e = rd32(0x089D4DC8u), p = e + 0x4E0u; return ram_ok(e, 0x500) && rd32(p) && ram_ok(rd32(p + 8u), kFeathers * kFeatherSize) ? p : 0u; }
template <class F> void nt_feathers_do(recomp_context* ctx, F&& f) {
    const uint32_t p = nt_pool();
    if (!p) return;
    static uint8_t game[sizeof g_ntf.set];
    uint8_t* mem = g_ram + psp_off(rd32(p + 8u));
    const uint32_t at = rd32(p + 12u), n = rd32(p + 16u), random = rd32(kEffectRandom);
    std::memcpy(game, mem, sizeof game); gw_memcpy(g_ram, mem, g_ntf.set, sizeof game);
    wr32(p + 12u, g_ntf.first); wr32(p + 16u, g_ntf.count); wr32(kEffectRandom, g_ntf.random);
    const recomp_context in = *ctx;
    ctx->r[29] -= 0x100;
    f(p);
    *ctx = in;
    std::memcpy(g_ntf.set, mem, sizeof game); gw_memcpy(g_ram, mem, game, sizeof game);
    g_ntf.first = rd32(p + 12u); g_ntf.count = rd32(p + 16u); g_ntf.random = rd32(kEffectRandom);
    wr32(p + 12u, at); wr32(p + 16u, n); wr32(kEffectRandom, random);
}
FuncPtr g_orig_feathers = nullptr, g_orig_feathers_draw = nullptr, g_orig_ripple = nullptr; bool g_ntf_in = false;
/// The fighter whose NT intro is shown now (0: none).
void nt_feathers_of(uint32_t a, const dissidia::NtShots* shots) {
    if (!shots || shots->feathers.empty()) a = 0;
    if (a != g_ntf.actor) { g_ntf = {}; g_ntf.actor = a; }
}
void nt_feathers_step(uint8_t* rdram, recomp_context* ctx) {
    const int side = !g_ntf.actor ? -1 : g_ntf.actor == nt_actor(0) ? 0 : g_ntf.actor == nt_actor(1) ? 1 : -1;
    const dissidia::NtShots* shots = side < 0 || nt_script(g_ntf.actor) != 1100u ? nullptr : dissidia_nt_shots(uint32_t(side));
    if (!shots) { g_ntf.actor = 0; return; }
    const float mt = rdf(g_ntf.actor + 0x1A8u);
    g_ntf_in = true;
    nt_feathers_do(ctx, [&](uint32_t pool) {
        const recomp_context at = *ctx;
        if (FuncPtr shed = psp_dispatch_probe_lookup(0x08854B14u))
            for (const auto& f : shots->feathers) if (f.tick > g_ntf.last && f.tick <= mt) {
                ctx->r[4] = (int32_t)pool; ctx->r[5] = (int32_t)g_ntf.actor; ctx->r[6] = (int32_t)f.bone;
                shed(rdram, ctx);
                *ctx = at;
            }
        ctx->r[4] = (int32_t)pool;
        g_orig_feathers(rdram, ctx);
    });
    g_ntf_in = false;
    g_ntf.last = mt;
    static const bool lg = ENV_HOT("PSPRECOMP_NT_SCENES_LOG") != nullptr;
    if (lg) std::fprintf(stderr, "[NTSCENES] feathers mt %.0f: %u in the air, first at %.2f %.2f %.2f\n", mt, g_ntf.count, *reinterpret_cast<float*>(g_ntf.set + g_ntf.first * kFeatherSize + 16), *reinterpret_cast<float*>(g_ntf.set + g_ntf.first * kFeatherSize + 20), *reinterpret_cast<float*>(g_ntf.set + g_ntf.first * kFeatherSize + 24));
}
// FUN_08854FAC / FUN_08855438 (pool): one step of the feathers / draw them. FUN_0885AD38: a ripple where one lands on water, the game's own state.
void nt_feathers(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    g_orig_feathers(rdram, ctx);
    if (g_ntf.actor) nt_feathers_step(rdram, ctx);
}
void nt_feathers_draw(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    if (!g_ntf.actor) { g_orig_feathers_draw(rdram, ctx); return; }
    nt_feathers_do(ctx, [&](uint32_t) { g_orig_feathers_draw(rdram, ctx); });
}
void nt_ripple(uint8_t* rdram, recomp_context* ctx) { if (!g_ntf_in) g_orig_ripple(rdram, ctx); }

FuncPtr g_orig_parts = nullptr, g_orig_springs = nullptr;
/// FUN_0880EA20(springs, model, actor): swings the capes and hair. Their pull is a direction saved in 012's idle that only the actor's own matrix turns
/// (docs/spring-bones.md), but NT turns the body itself: Firion lies with his chest 86 degrees from it, and his cape stood out level. In NT's scenes the
/// pull is straight down, for the call only.
void nt_springs(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    const uint32_t a = static_cast<uint32_t>(ctx->r[6]);
    bool on = false, jumped = false;
    const dissidia::NtShots* shots = nullptr;
    static struct { uint32_t script; float tick; } last[2] = {};
    for (uint32_t side = 0; side < 2 && !on; side++)
        if (nt_actor(side) == a && a) {
            const uint32_t k = nt_script(a);
            const float t = rdf(a + 0x1A8u);
            if ((shots = dissidia_nt_shots(side))) { on = k == 1100u || k == 1110u || k == 1200u || k == 1210u; jumped = on && shots->jumped(last[side].script, last[side].tick, k, t); }
            last[side] = {k, t};
        }
    const uint32_t obj = on ? rd32(a + 0x398u) : 0u;
    static const bool off = [] { const char* e = std::getenv("PSPRECOMP_NT_CAPES"); return e && e[0] == '0'; }();
    if (off || !ram_ok(obj, 0x40u)) { g_orig_springs(rdram, ctx); return; }
    const uint32_t n = rd32(obj + 0x20u), e = rd32(obj + 0x34u);
    if (n > 64u || !ram_ok(e, n * 0x170u)) { g_orig_springs(rdram, ctx); return; }
    std::array<std::array<float, 3>, 64> was;
    std::array<int, 64> swung;                                  // entry+0x150 (0: it follows the motion) of the bones the scene holds, -1: not one
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t at = e + 0x170u * i, rec = rd32(at + 0x158u);
        for (uint32_t k = 0; k < 3; k++) { was[i][k] = rdf(at + 0xD0u + 4u * k); wrf(at + 0xD0u + 4u * k, k == 1u ? -1.f : 0.f); }
        swung[i] = -1;
        if (!ram_ok(rec, 0x40u) || std::find(shots->held.begin(), shots->held.end(), rd32(rec) & 0xFFFFu) == shots->held.end()) continue;
        uint8_t& f = gw_b(g_ram, psp_off(at + 0x150u));
        swung[i] = f;
        f = 0;
    }
    if (jumped) {
        // The pose is another from here on, but the cloth still has the place and speed of the old one: Warrior of Light's cape blew about for seconds.
        // It comes to rest in the new pose first. Each round starts from the bones as the motion has them: the springs write theirs over them.
        const uint32_t mc = rd32(a + 0x394u), gm = ram_ok(mc, 0x20u) ? rd32(mc + 0x0Cu) : 0u, bones = ram_ok(gm, 0x40u) ? rd32(gm + 0x0Cu) : 0u, size = ram_ok(gm, 0x40u) ? 256u * (rd32(gm + 0x20u) & 0xFFFFu) : 0u;
        if (size && size <= 256u * 300u && ram_ok(bones, size)) {
            const std::vector<uint8_t> pose(g_ram + psp_off(bones), g_ram + psp_off(bones) + size);
            const recomp_context call = *ctx;
            for (int i = 0; i < 60; i++) {
                g_orig_springs(rdram, ctx);
                *ctx = call;
                gw_memcpy(g_ram, g_ram + psp_off(bones), pose.data(), size);
            }
        }
    }
    g_orig_springs(rdram, ctx);
    for (uint32_t i = 0; i < n; i++) {
        for (uint32_t k = 0; k < 3; k++) wrf(e + 0x170u * i + 0xD0u + 4u * k, was[i][k]);
        if (swung[i] >= 0) gw_b(g_ram, psp_off(e + 0x170u * i + 0x150u)) = uint8_t(swung[i]);
    }
}

/// FUN_0886A180(model): hands the table of shown parts (+0x10C, {bone, shown, alpha} each, +0x8E of them) to the model before it is drawn. In NT's scenes
/// some parts are on at other times than 012's: the table holds those only for the call, so the game's own (replays, online) stays.
void nt_parts(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    const uint32_t m = static_cast<uint32_t>(ctx->r[4]);
    for (uint32_t side = 0; side < 2; side++) {
        const uint32_t a = nt_actor(side);
        if (!a || rd32(a + 0x394u) != m) continue;
        const dissidia::NtShots* shots = dissidia_nt_shots(side);
        if (!shots) break;
        const uint32_t script = nt_script(a), table = rd32(m + 0x10Cu), n = gw_b(g_ram, psp_off(m + 0x8Eu));
        if (!ram_ok(table, n * 3u)) break;
        static const bool lg = ENV_HOT("PSPRECOMP_NT_SCENES_LOG") != nullptr;
        if (lg) {
            std::string on;
            for (uint32_t i = 0; i < n; i++) if (gw_b(g_ram, psp_off(table + 3u * i + 1u))) on += " " + std::to_string(gw_b(g_ram, psp_off(table + 3u * i)));
            static std::string was[2];
            if (on += " of script " + std::to_string(script); on != was[side]) std::fprintf(stderr, "[NT_SCENES] side %u tick %.0f: 012 shows the parts of bones%s\n", side, double(rdf(a + 0x1A8u)), (was[side] = on).c_str());
        }
        const float mt = rdf(a + 0x1A8u);
        std::vector<std::pair<uint32_t, std::array<uint8_t, 2>>> game;
        for (const auto& p : shots->parts) {
            if (p.script != script || p.tick > mt) continue;
            for (uint32_t i = 0; i < n; i++) {
                const uint32_t e = table + 3u * i;
                if (gw_b(g_ram, psp_off(e)) != p.bone) continue;
                game.push_back({e, {uint8_t(gw_b(g_ram, psp_off(e + 1u))), uint8_t(gw_b(g_ram, psp_off(e + 2u)))}});
                gw_b(g_ram, psp_off(e + 1u)) = uint8_t(p.shown != 0); gw_b(g_ram, psp_off(e + 2u)) = p.shown ? 0xFFu : 0u;
            }
        }
        g_orig_parts(rdram, ctx);
        for (size_t i = game.size(); i-- > 0;) for (uint32_t k = 0; k < 2; k++) gw_b(g_ram, psp_off(game[i].first + 1u + k)) = game[i].second[k];
        return;
    }
    g_orig_parts(rdram, ctx);
}

/// A timeline's `effect` event in an NT scene: none while NT has every weapon of the fighter away (Bartz's fire of a copied weapon came out of empty hands).
/// Offline only: an effect draws from a random sequence both players of an online match have to share.
FuncPtr g_orig_fx = nullptr;
bool nt_scene_on(uint32_t script);
void nt_effect(uint8_t* rdram, recomp_context* ctx) {
    if (static_cast<uint32_t>(ctx->r[31]) == 0x0882E008u && !psp_adhoc_in_session() && !dissidia_ttnet_running()) {
        g_ram = rdram;
        for (uint32_t side = 0; side < 2; side++) {
            const uint32_t a = nt_actor(side), script = a ? nt_script(a) : 0u;
            const dissidia::NtShots* shots = a && static_cast<uint32_t>(ctx->r[6]) == a + 0x4C8u && nt_scene_on(script) ? dissidia_nt_shots(side) : nullptr;
            if (shots && shots->no_parts(script, rdf(a + 0x1A8u))) { ctx->r[2] = 0; return; }   // (the event takes "none started")
        }
    }
    g_orig_fx(rdram, ctx);
}

/// A timeline's `summon_object` event in an NT scene: none, NT's scene has its own objects (012's aeon stood behind Yuna and filled the victory picture).
/// Offline only, as nt_effect.
FuncPtr g_orig_summon = nullptr;
void nt_summon(uint8_t* rdram, recomp_context* ctx) {
    if (static_cast<uint32_t>(ctx->r[31]) == 0x0882C720u && !psp_adhoc_in_session() && !dissidia_ttnet_running()) {
        g_ram = rdram;
        for (uint32_t side = 0; side < 2; side++) {
            const uint32_t a = nt_actor(side), script = a ? nt_script(a) : 0u;
            if (a && static_cast<uint32_t>(ctx->r[4]) == a + 0xD64u && nt_scene_on(script) && dissidia_nt_shots(side)) { ctx->r[2] = 0; return; }   // (the event takes "none out")
        }
    }
    g_orig_summon(rdram, ctx);
}

bool nt_frame(const float* ev, float* E, float* F, float* fov) {
    const uint32_t ph = battle_flow_phase();
    if (g_ntf.actor && (ph == 0xFFFFu || ph >= 3u)) g_ntf.actor = 0;
    if (ph == 0xFFFFu || ph >= 3u) return false;
    const int side = nt_shown(ev);
    if (side < 0) return false;
    const uint32_t a = nt_actor(uint32_t(side)), script = nt_script(a);
    if (script != 1100u && script != 1110u) return false;
    const dissidia::NtShots* shots = dissidia_nt_shots(uint32_t(side)); dissidia::NtShots::Frame f;
    const float mt = rdf(a + 0x1A8u);
    nt_feathers_of(script == 1100u ? a : 0u, shots);
    if (!shots || !shots->at(script, mt, &f)) return false;
    float ax[3][3], p[3];
    if (!rdvec(a + 0x30u, p)) return false;
    for (uint32_t r = 0; r < 3; r++) {
        if (!rdvec(a + 0x10u * r, ax[r])) return false;
        const float n = std::sqrt(ax[r][0] * ax[r][0] + ax[r][1] * ax[r][1] + ax[r][2] * ax[r][2]);
        if (!(n > 1e-3f)) return false;
        for (float& v : ax[r]) v /= n;
    }
    for (int i = 0; i < 3; i++) {
        E[i] = p[i]; F[i] = p[i]; g_nt_up[i] = 0.f;
        for (int r = 0; r < 3; r++) { E[i] += ax[r][i] * f.eye[r]; F[i] += ax[r][i] * f.look[r]; g_nt_up[i] += ax[r][i] * f.up[r]; }
    }
    *fov = f.fov;
    g_nt_close = true;
    g_nt_up_on = !psp_vr::headset();   // (a leaning world makes the wearer sick)
    static const bool lg = ENV_HOT("PSPRECOMP_NT_SCENES_LOG") != nullptr;
    float ylo, yhi, body[5] = {};
    if (lg && dissidia_tagteam_body(a, &ylo, &yhi, body)) std::fprintf(stderr, "[NTSCENES] mt %.1f head %.5f %.5f %.5f\n", mt, body[2], body[3], body[4]);
    if (lg) std::fprintf(stderr, "[NTSCENES] age %.0f side %d script %u mt %.1f other %u/%.1f hold %d eye %.2f %.2f %.2f look %.2f %.2f %.2f fov %.1f at %.4f %.4f %.4f game eye %.2f %.2f %.2f\n", dissidia_battle_age(), side, script, mt,
                         nt_actor(1u - uint32_t(side)) ? nt_script(nt_actor(1u - uint32_t(side))) : 0u, nt_actor(1u - uint32_t(side)) ? rdf(nt_actor(1u - uint32_t(side)) + 0x1A8u) : 0.f, g_nt_held != 0, E[0], E[1], E[2], F[0], F[1], F[2], f.fov, p[0], p[1], p[2], ev[0], ev[1], ev[2]);
    return true;
}
void nt_hold_end() { if (g_nt_held) { g_nt_held = 0; dissidia_pause_match(0, 0.f); dissidia_hold_flow(false); } }
/// Once per camera update of the battle: starts and ends the hold for the shown fighter's scene. Offline: online every copy must run the same frames.
void nt_hold_step(const float* ev) {
    const uint32_t ph = battle_flow_phase();
    if (g_nt_held) {
        const bool same = (g_nt_held == nt_actor(0) || g_nt_held == nt_actor(1)) && nt_script(g_nt_held) == 1100u;
        if (!same || ph == 0xFFFFu || ph >= 3u || rdf(g_nt_held + 0x1A8u) >= g_nt_until) nt_hold_end();
        return;
    }
    static const bool off = [] { const char* e = std::getenv("PSPRECOMP_NT_INTRO_LENGTH"); return e && e[0] == '0'; }();   // =0: 012's length, as online
    if (off || ph == 0xFFFFu || ph >= 3u || psp_adhoc_in_session() || dissidia_ttnet_running() || dissidia_tagteam_intro_hold() || dissidia_match_paused()) return;
    const int side = nt_shown(ev);
    const uint32_t a = side < 0 ? 0u : nt_actor(uint32_t(side));
    if (!a || nt_script(a) != 1100u) return;
    const float mt = rdf(a + 0x1A8u);
    if (!(mt >= dissidia::kHoldFrom && mt < dissidia::kIntroEnd)) return;
    const dissidia::NtShots* shots = dissidia_nt_shots(uint32_t(side));
    size_t frames = 0;
    if (shots) if (const auto it = shots->scripts.find(1100u); it != shots->scripts.end()) frames = it->second.size();
    const float until = dissidia::nt_hold_until(frames);
    if (!(until > mt)) return;
    g_nt_held = a; g_nt_until = until;
    dissidia_pause_match(a, 60.f); dissidia_hold_flow(true);
}
FuncPtr g_orig_lookat = nullptr;
/// BuildLookAt(cam): the up vector is at cam + 0x60.
void nt_lookat(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t cam = static_cast<uint32_t>(ctx->r[4]);
    if (!g_nt_up_on || !g_in_update || cam != g_mgr) { g_orig_lookat(rdram, ctx); return; }
    float up[3];
    for (uint32_t i = 0; i < 3; i++) { up[i] = rdf(cam + 0x60u + 4u * i); wrf(cam + 0x60u + 4u * i, g_nt_up[i]); }
    g_orig_lookat(rdram, ctx);
    for (uint32_t i = 0; i < 3; i++) wrf(cam + 0x60u + 4u * i, up[i]);
}

// NT's voices and sound effects (NtSounds), played over the game's by the motion time of the shown fighter. 012's own line is started as always but
// silent, the sounds of its pose are left out, and its caption gets NT's words. Offline only.
struct { uint32_t actor = 0, script = 0; float last = -1.f; bool played = false, seen = false, long_intro = false; } g_nts[2];
bool nt_scene_on(uint32_t script) {
    const uint32_t ph = battle_flow_phase();
    return ph != 0xFFFFu && (script == 1100u || script == 1110u ? ph < 3u : (script == 1200u || script == 1210u) && ph >= 4u);
}
/// NT's sounds for the scene a side's fighter is in now; null: 012's are heard.
const dissidia::NtSounds* nt_sounds_of(uint32_t side) {
    static const bool off = [] { const char* e = std::getenv("PSPRECOMP_NT_SOUNDS"); return e && e[0] == '0'; }();
    const uint32_t a = off || !g_ram ? 0u : nt_actor(side), script = a ? nt_script(a) : 0u;
    if (!a || !nt_scene_on(script) || psp_adhoc_in_session() || dissidia_ttnet_running()) return nullptr;
    const dissidia::NtSounds* s = dissidia_nt_sounds(side);
    return s && s->has(script) ? s : nullptr;
}
/// Settings > Sound of the game: 0xD effects, 0xE voices (0 = off).
bool nt_option(uint32_t id) { const uint32_t p = rd32(0x089D712Cu) + 0x1DE04u + id; return !ram_ok(p, 1) || gw_b(g_ram, psp_off(p)) != 0; }
void nt_sounds_step() {
    static const bool lg = ENV_HOT("PSPRECOMP_NT_SCENES_LOG") != nullptr;
    const int shown = nt_shown(g_dissidia_shown_eye);
    for (uint32_t side = 0; side < 2; side++) {
        auto& st = g_nts[side];
        const uint32_t a = nt_actor(side), script = a ? nt_script(a) : 0u;
        if (a != st.actor || script != st.script) {
            if (st.played && st.script != 1110u) psp_audio_play_stop();   // left early (skipped); the short intro's line may go on into the fight, as 012's
            st = {a, script, -1.f, false, false, script == 1110u && a == st.actor && (st.script == 1100u || st.long_intro)};
        }
        const dissidia::NtSounds* s = nt_sounds_of(side);
        if (!s) continue;
        const float mt = rdf(a + 0x1A8u);
        const bool seen = script >= 1200u || shown == int(side);
        if (seen && !st.seen && mt < st.last) st.last = -1.f;             // the enemy's pose ran unseen during the player's shot and starts anew for his own
        st.seen |= seen;
        if (!(mt > st.last)) continue;                                    // paused, or the pose's end going round
        if (seen)
            for (const auto& c : s->cues)
                if (c.script == script && c.tick > st.last && c.tick <= mt && nt_option(c.voice ? 0xEu : 0xDu) &&
                    !(c.voice && st.long_intro)) {                        // the "vs" shot after the long intro: its line was spoken there
                    psp_audio_play(s->clips[c.clip], 0.8f * c.volume);   // NT's are mastered to full scale: room for the music under them
                    st.played = true;
                    if (lg) std::fprintf(stderr, "[NTSCENES] sound: side %u script %u mt %.1f clip %u%s\n", side, script, mt, c.clip, c.voice ? " (voice)" : "");
                }
        st.last = mt;
    }
}
/// Calls f with 012's line `record` (volume in percent at +0x12, read once as it starts) silent and NT's words for its caption.
template <class F> void nt_line(uint32_t side, uint32_t record, F&& f) {
    const dissidia::NtSounds* s = side < 2u && ram_ok(record, 0x18) ? nt_sounds_of(side) : nullptr;
    const uint32_t script = s ? nt_script(nt_actor(side)) : 0u;
    if (!s || !s->speaks(script)) { f(); return; }
    uint8_t& volume = gw_b(g_ram, psp_off(record + 0x12u));
    const uint8_t was = volume;
    if (const auto it = s->lines.find(script); it != s->lines.end()) g_dissidia_caption = it->second;
    volume = 0;
    f();
    volume = was;
    g_dissidia_caption.clear();
}
FuncPtr g_orig_line = nullptr, g_orig_caption = nullptr, g_orig_finish_line = nullptr;
// FUN_08B11114 / FUN_08B11334(sequence, row): line k is spoken (k = row +4) / its caption (k = row +8); the record of the line is at the banter's
// +0x78 + 16 k.
template <uint32_t kFn, uint32_t kRow, FuncPtr* kOrig> void nt_line_op(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    const uint32_t ovl = overlay_id(), k = ovl == 1u ? rd32((uint32_t)ctx->r[5] + kRow) : 2u;
    const uint32_t ctl = k < 2u ? rd32(rd32((uint32_t)ctx->r[4] + 0x34u) + 0x14u) : 0u;
    nt_line(k, ctl ? rd32(ctl + 0x78u + 16u * k) : 0u, [&] {
        if (FuncPtr f = ovl == 1u ? *kOrig : ovl == 2u ? dissidia_ovl_menu_lookup(kFn) : dissidia_ovl_extra_lookup(kFn)) f(rdram, ctx);
    });
}
constexpr FuncPtr nt_line_start = nt_line_op<0x08B11114u, 4u, &g_orig_line>, nt_caption = nt_line_op<0x08B11334u, 8u, &g_orig_caption>;
// FUN_08B08B6C(finish, 1): the caption and the line of the victory or defeat; the record is at +0xD4.
void nt_finish_line(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    const uint32_t ovl = overlay_id();
    uint32_t side = 2u;
    if (ovl == 1u) for (uint32_t s = 2; s-- > 0;) if (const uint32_t a = nt_actor(s); a && nt_script(a) / 100u == 12u) side = s;
    nt_line(side, ovl == 1u ? rd32((uint32_t)ctx->r[4] + 0xD4u) : 0u, [&] {
        if (FuncPtr f = ovl == 1u ? g_orig_finish_line : ovl == 2u ? dissidia_ovl_menu_lookup(0x08B08B6Cu) : dissidia_ovl_extra_lookup(0x08B08B6Cu)) f(rdram, ctx);
    });
}

/// The player's fighter has NT's long intro on now (his line belongs to it). Offline.
bool nt_intro_speaks() {
    const uint32_t a = g_ram ? nt_actor(0) : 0u;
    return a && nt_script(a) == 1100u && !psp_adhoc_in_session() && !dissidia_ttnet_running() && dissidia_nt_shots(0);
}
FuncPtr g_orig_names = nullptr;
// The intro's "name plate" operation, FUN_08B1114C(sequence, row + 24). 012 has the player's line loaded but plays only the enemy's in the
// long intro: with NT's scene it is started here and its caption shown, by the game's own operations for the enemy's (10 = FUN_08B11114,
// 13 = FUN_08B11334).
void nt_names(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t ovl = overlay_id();   // 1 battle, 2 menu, 3 extra
    if (ovl != 1u) { if (FuncPtr f = ovl == 2u ? dissidia_ovl_menu_lookup(0x08B1114Cu) : ovl == 3u ? dissidia_ovl_extra_lookup(0x08B1114Cu) : nullptr) f(rdram, ctx); return; }
    uint32_t arg[3]; std::memcpy(arg, rdram + psp_off((uint32_t)ctx->r[5]), sizeof arg);
    const recomp_context in = *ctx;
    g_orig_names(rdram, ctx);
    if (arg[1] != 0 || !nt_intro_speaks()) return;
    const recomp_context out = *ctx;
    const uint32_t sp = (uint32_t)in.r[29] - 0x40u;
    auto op = [&](FuncPtr f, uint32_t id, uint32_t v) {
        const uint32_t row[3] = {id, v, 0};
        std::memcpy(rdram + psp_off(sp + 0x20u), row, sizeof row);
        *ctx = in;
        ctx->r[5] = (int32_t)(sp + 0x20u);
        ctx->r[29] = (int32_t)sp;
        f(rdram, ctx);
    };
    if (!g_orig_line || !g_orig_caption) return;
    op(nt_line_start, 10, 0);
    op(nt_caption, 13, 90);   // (012 gives the enemy 120; started 60 ticks into the 160 of his shot, it would stand in the next)
    *ctx = out;
}

// SetEye(cam, vec): rotate vec about the target stored 0x10 after it, once per update.
void dissidia_cam_seteye(uint8_t* rdram, recomp_context* ctx) {
    uint32_t cam = static_cast<uint32_t>(ctx->r[4]), eye = static_cast<uint32_t>(ctx->r[5]);
    g_ram = rdram;
    nan_guard(cam, eye);
    const bool first_eye = g_in_update && cam == g_mgr && g_eye_calls == 0;   // (the counter moves during this call)
    for (int i = 0; i < 3; i++) { g_dissidia_last_eye[i] = rdf(eye + 4u * i); g_dissidia_last_tgt[i] = rdf(eye + 0x10u + 4u * i); } g_dissidia_last_cam = cam;
    float E[3], F[3], w = 0.f;
    bool held_now = false;
    float game_az = 0.f;
    if (g_in_update && cam == g_mgr && g_eye_calls == 0) { if (!view_follow_frame(eye)) view_slot_frame(eye); }
    if (first_eye) for (int i = 0; i < 3; i++) { g_dissidia_shown_eye[i] = rdf(eye + 4u * i); g_dissidia_shown_tgt[i] = rdf(eye + 0x10u + 4u * i); }
    if (g_in_update && cam == g_mgr && g_eye_calls == 0 && g_hold_on) {
        const float ge[3] = {rdf(eye), rdf(eye + 4), rdf(eye + 8)}, gt[3] = {rdf(eye + 0x10), rdf(eye + 0x14), rdf(eye + 0x18)};
        std::memcpy(g_game_e, ge, sizeof ge); std::memcpy(g_game_t, gt, sizeof gt); g_game_valid = true;
        game_az = std::atan2(ge[0] - gt[0], ge[2] - gt[2]);
        {   // the held rig keeps its orientation and distance but moves with the player's fighter
            float P[3];
            if (g_held_valid && pl_pos(P)) {
                if (!g_held_p_set) { std::memcpy(g_held_p, P, sizeof P); g_held_p_set = true; g_off_ok = false; }
                float want[3];
                for (int i = 0; i < 3; i++) want[i] = P[i] - g_held_p[i];
                const float d2 = (want[0] - g_off_s[0]) * (want[0] - g_off_s[0]) + (want[1] - g_off_s[1]) * (want[1] - g_off_s[1]) + (want[2] - g_off_s[2]) * (want[2] - g_off_s[2]);
                if (!g_off_ok || d2 > 15.f * 15.f) { std::memcpy(g_off_s, want, sizeof want); g_off_ok = true; }   // first frame / teleport: no swoop
                const float kh = ease_k(g_hold_tc), kv = ease_k(g_hold_tc_y);
                for (int i = 0; i < 3; i++) g_off_s[i] += (want[i] - g_off_s[i]) * (i == 1 ? kv : kh);
                std::memcpy(g_off, g_off_s, sizeof g_off);
            } else { g_off[0] = g_off[1] = g_off[2] = 0.f; g_off_ok = false; }
        }
        float he[3], ht[3];
        for (int i = 0; i < 3; i++) { he[i] = g_held_e[i] + g_off[i]; ht[i] = g_held_t[i] + g_off[i]; }
        if (g_relock_w > 0.f && !g_holding && g_held_valid) {   // easing back to the game's camera after a lock
            g_relock_w -= g_dt / 0.6f;   // 0.6 s at any frame rate (was 20 updates)
            const float k = smooth01(g_relock_w < 0.f ? 0.f : g_relock_w);
            if (g_relock_w <= 0.f) g_held_valid = false;
            for (int i = 0; i < 3; i++) { wrf(eye + 4 * i, ge[i] + (he[i] - ge[i]) * k); wrf(eye + 0x10 + 4 * i, gt[i] + (ht[i] - gt[i]) * k); }
        } else if (g_holding) {
            for (int i = 0; i < 3; i++) { wrf(eye + 4 * i, he[i]); wrf(eye + 0x10 + 4 * i, ht[i]); }
            held_now = true;
        }
    }
    if (g_in_update && cam == g_mgr && g_eye_calls == 0) {
        // The partners' constructors leave one camera update with eye / target 0 while the intro is held: the last retail camera is shown for it.
        static float pre_e[3], pre_t[3]; static bool pre_ok = false, pre_scaled = false; static int hold_updates = 0;
        const float e3[3] = {rdf(eye), rdf(eye + 4), rdf(eye + 8)}, t3[3] = {rdf(eye + 0x10), rdf(eye + 0x14), rdf(eye + 0x18)}, fv = rdf(g_mgr + 0xC0u);
        bool sane = std::isfinite(fv) && fv > 1.f;
        for (int i = 0; i < 3; i++) if (!std::isfinite(e3[i]) || !std::isfinite(t3[i]) || std::fabs(e3[i]) > 5000.f || std::fabs(t3[i]) > 5000.f) sane = false;
        if (std::fabs(e3[0]) < 1e-3f && std::fabs(e3[1]) < 1e-3f && std::fabs(e3[2]) < 1e-3f) sane = false;
        const bool hold = dissidia_tagteam_intro_hold();
        if (ENV_HOT("PSPRECOMP_CAMUP_LOG") && dissidia_tagteam_age() > 318.f && dissidia_tagteam_age() < 350.f) std::fprintf(stderr, "[CAMUP] age %.0f eye %.2f %.2f %.2f tgt %.2f %.2f %.2f fov %.1f sane %d hold %d entr %08X\n", dissidia_tagteam_age(), e3[0], e3[1], e3[2], t3[0], t3[1], t3[2], fv, sane, hold, g_dissidia_entr_actor);
        if (!hold) { hold_updates = 0; if (sane) { std::memcpy(pre_e, e3, sizeof e3); std::memcpy(pre_t, t3, sizeof t3); g_pre_fov = fv; pre_ok = true; } if (pre_scaled && !g_dissidia_entr_actor) { ge_set_fov_scale(1.f); pre_scaled = false; } }
        else if (pre_ok && !ENV_HOT("PSPRECOMP_BANTER_NOPRECAM") && (!sane || (++hold_updates <= 3 && std::fabs(fv - g_pre_fov) < 0.05f && (std::fabs(e3[0] - pre_e[0]) + std::fabs(e3[1] - pre_e[1]) + std::fabs(e3[2] - pre_e[2])) > 0.5f))) {   // (also the update after it: the camera is already on the next shot while its fov is still the old shot's - a view into the void)   // (only the broken update: the frozen retail camera behind it is retail's own next shot, the human's wide "vs" start, and is shown as it is)
            for (int i = 0; i < 3; i++) { wrf(eye + 4 * i, pre_e[i]); wrf(eye + 0x10 + 4 * i, pre_t[i]); }
            if (fv > 1.f && g_pre_fov > 1.f) { const float r = fv > 3.2f ? 3.14159265f / 180.f : 1.f; ge_set_fov_scale(std::tan(fv * r * 0.5f) / std::tan(g_pre_fov * r * 0.5f)); pre_scaled = true; }
            if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) { static int np = 0; if (np++ % 6 == 0) std::fprintf(stderr, "[ENTRCAM] held: last retail camera shown at age %.0f (game eye %.1f %.1f %.1f)\n", dissidia_tagteam_age(), e3[0], e3[1], e3[2]); }
        }
    }
    if (g_in_update && cam == g_mgr && g_eye_calls == 0 && !held_now) {
        float ev[3] = {rdf(eye), rdf(eye + 4), rdf(eye + 8)}, tv[3] = {rdf(eye + 0x10), rdf(eye + 0x14), rdf(eye + 0x18)};
        if (static const bool il = ENV_HOT("PSPRECOMP_INTROCAM_LOG") != nullptr; il) {   // debug: the game's own eye / look-at against the nearest fighter (the retail intro close-up's framing)
            static int n = 0; float np[3];
            if (n < 6000 && dissidia_nearest_fighter(ev, np)) {
                const float dh = std::sqrt((ev[0] - np[0]) * (ev[0] - np[0]) + (ev[2] - np[2]) * (ev[2] - np[2])), dt = std::sqrt((tv[0] - np[0]) * (tv[0] - np[0]) + (tv[1] - np[1]) * (tv[1] - np[1]) + (tv[2] - np[2]) * (tv[2] - np[2]));
                if (ENV_HOT("PSPRECOMP_INTROCAM_LOG")[0] == '2') {   // every update: the eye / look-at in the fighter's own frame (forward = matrix row 2, +0x350 / +0x358), for the retail intro's shot path
                    const uint32_t na = dissidia_nearest_actor(); const float fx = rdf(na + 0x350u), fz = rdf(na + 0x358u), fl = std::sqrt(fx * fx + fz * fz) + 1e-6f, ux = fx / fl, uz = fz / fl;
                    const float ex = ev[0] - np[0], ez = ev[2] - np[2], tx = tv[0] - np[0], tz = tv[2] - np[2];
                    std::fprintf(stderr, "[INTROPATH] age=%.1f actor=%08X eye fwd %.2f side %.2f up %.2f | look fwd %.2f side %.2f up %.2f | fov %.1f ra %08X a0 %08X ent %08X | yaw9C %.3f yaw320 %.3f row2 %.3f %.3f fwd90 %.3f %.3f\n", dissidia_tagteam_age(), na, ex * ux + ez * uz, ex * uz - ez * ux, ev[1] - np[1], tx * ux + tz * uz, tx * uz - tz * ux, tv[1] - np[1], rdf(g_mgr + 0xC0u), static_cast<uint32_t>(ctx->r[31]), cam, g_dissidia_entr_actor, rdf(na + 0x9Cu), rdf(na + 0x320u), rdf(na + 0x350u), rdf(na + 0x358u), rdf(na + 0x90u), rdf(na + 0x98u));
                    n++;
                } else
                if (n++ % 3 == 0) std::fprintf(stderr, "[INTROCAM] fov %.3f n=%d age=%.0f entr=%08X eye-fighter horiz %.2f dy %.2f look-at: dy %.2f dist %.2f eye %.1f %.1f %.1f\n", rdf(g_mgr + 0xC0u), n, dissidia_tagteam_age(), g_dissidia_entr_actor, dh, ev[1] - np[1], tv[1] - np[1], dt, ev[0], ev[1], ev[2]);
            }
        }
        if ((entr_frame(ev, tv, E, F, &w) || vic_frame(ev, tv, E, F, &w) || cine_frame(ev, tv, E, F, &w)) && w > 0.f) {    // the call-in close-up, or hitcam=: frame the attacker and his target from the side
            for (int i = 0; i < 3; i++) {
                wrf(eye + 4 * i, ev[i] + (E[i] - ev[i]) * w);
                wrf(eye + 0x10 + 4 * i, tv[i] + (F[i] - tv[i]) * w);
            }
            if (g_entr_fov > 0.f && g_dissidia_entr_actor && !ENV_HOT("PSPRECOMP_BANTER_NOFOV")) {
                // The retail shot's fov is reached with a view-only focal scale on every projection the game uploads
                // (psp_ge_viewport.cpp ge_set_fov_scale).
                const float fv = rdf(g_mgr + 0xC0u), r = fv > 3.2f ? 3.14159265f / 180.f : 1.f;
                const float want = fv + (g_entr_fov - fv) * w;
                if (fv > 1e-3f && want > 1e-3f) { ge_set_fov_scale(std::tan(fv * r * 0.5f) / std::tan(want * r * 0.5f)); g_fov_scaled = true; }
                if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) { static int nf = 0; if (nf++ % 10 == 0) std::fprintf(stderr, "[ENTRCAM] fov: game %.2f, banter wants %.2f (w %.2f)\n", fv, g_entr_fov, w); }
            }
            g_eye_calls++; g_framed = true;
        } else if (float nf = 0.f; nt_hold_step(ev), nt_frame(ev, E, F, &nf)) {
            for (int i = 0; i < 3; i++) { wrf(eye + 4 * i, E[i]); wrf(eye + 0x10 + 4 * i, F[i]); }
            g_nt_fov = nf;
            g_eye_calls++; g_framed = true;
        } else if (g_fov_scaled) { ge_set_fov_scale(1.f); g_fov_scaled = false; }
    }
    float pivot[3];
    if (g_in_update && cam == g_mgr && g_eye_calls == 0 && g_yaw == 0.f && g_pitch == 0.f) g_piv_ok = g_rad_ok = false;   // back on the game's camera: start fresh next time
    if (g_in_update && cam == g_mgr && g_eye_calls == 0 && (g_yaw != 0.f || g_pitch != 0.f) && g_pivot_on) {
        // Orbit the fighter, not the game's look-at point (which sits in front of him): the whole rig, eye and look-at,
        // turns about a vertical axis through the fighter, and tilts about a horizontal one, so the fighter keeps the
        // same place on the screen and can't be lost behind the lens. The pivot is the fighter nearest to the game's
        // own eye.
        const float ev[3] = {rdf(eye), rdf(eye + 4), rdf(eye + 8)};
        // The player's own fighter (the nearest fighter to the lens could switch to the opponent when he came close and
        // throw the view across the stage), the nearest fighter only when the player is not known.
        if (pl_pos(pivot) || (!held_now && dissidia_nearest_fighter(ev, pivot))) {
            g_eye_calls++;
            pivot[1] += 1.0f;   // about the chest
            {
                const float d2 = (pivot[0] - g_piv[0]) * (pivot[0] - g_piv[0]) + (pivot[1] - g_piv[1]) * (pivot[1] - g_piv[1]) + (pivot[2] - g_piv[2]) * (pivot[2] - g_piv[2]);
                if (!g_piv_ok || d2 > 15.f * 15.f) { std::memcpy(g_piv, pivot, sizeof pivot); g_piv_ok = true; }   // first use / teleport
                const float k = ease_k(g_pivot_tc);
                for (int i = 0; i < 3; i++) { g_piv[i] += (pivot[i] - g_piv[i]) * k; pivot[i] = g_piv[i]; }
            }
            float E[3] = {ev[0] - pivot[0], ev[1] - pivot[1], ev[2] - pivot[2]};
            if (!held_now) {   // the orbit radius eases after the game's distance instead of jumping with it
                const float L = std::sqrt(E[0] * E[0] + E[1] * E[1] + E[2] * E[2]);
                if (L > 1e-3f) {
                    if (!g_rad_ok) { g_rad = L; g_rad_ok = true; }
                    g_rad += (L - g_rad) * ease_k(g_dist_tc);
                    // full effect once the view is turned a little, none at zero offset (no pop when the offset reaches 0)
                    const float w = smooth01(std::sqrt(g_yaw * g_yaw + g_pitch * g_pitch) / 0.15f);
                    const float s = 1.f + (g_rad / L - 1.f) * w;
                    for (int i = 0; i < 3; i++) E[i] *= s;
                }
            }
            float T[3] = {rdf(eye + 0x10) - pivot[0], rdf(eye + 0x14) - pivot[1], rdf(eye + 0x18) - pivot[2]};
            const float horiz = std::sqrt(E[0] * E[0] + E[2] * E[2]);
            if (horiz > 1e-3f) {
                const float d2r = 3.14159265f / 180.f;
                float el = std::atan2(E[1], horiz), nel = el + g_pitch;
                const float lo = g_pitch_min * d2r, hi = g_pitch_max * d2r, lo_e = std::fmin(lo, el), hi_e = std::fmax(hi, el);
                if (nel < lo_e) nel = lo_e; else if (nel > hi_e) nel = hi_e;
                g_pitch = nel - el;                    // keep the accumulator inside the window (no wind-up)
                g_tilt_known = true; g_tilt_lo = lo_e - el; g_tilt_hi = hi_e - el;
                const float cy = std::cos(g_yaw), sy = std::sin(g_yaw);
                auto yaw = [&](float v[3]) { const float x = v[0] * cy + v[2] * sy, z = v[2] * cy - v[0] * sy; v[0] = x; v[2] = z; };
                yaw(E); yaw(T);
                // tilt about the horizontal axis (perpendicular to the eye's horizontal direction): +angle lowers the eye
                const float hx = E[0] / horiz, hz = E[2] / horiz;
                const float ax = hz, az = -hx;         // (0,1,0) x (hx,0,hz)
                const float th = -(nel - el), ct = std::cos(th), st = std::sin(th);
                auto tilt = [&](float v[3]) {
                    const float dot = ax * v[0] + az * v[2];
                    const float cx = -az * v[1], cyv = az * v[0] - ax * v[2], cz = ax * v[1];   // a x v (a has no y part)
                    float o[3] = {v[0] * ct + cx * st + ax * dot * (1 - ct), v[1] * ct + cyv * st, v[2] * ct + cz * st + az * dot * (1 - ct)};
                    v[0] = o[0]; v[1] = o[1]; v[2] = o[2];
                };
                tilt(E); tilt(T);
                for (int i = 0; i < 3; i++) { wrf(eye + 4 * i, pivot[i] + E[i]); wrf(eye + 0x10 + 4 * i, pivot[i] + T[i]); }
            }
        }
    }
    if (g_in_update && cam == g_mgr && g_eye_calls++ == 0 && (g_yaw != 0.f || g_pitch != 0.f)) {
        const uint32_t tg = eye + 0x10;
        float ex = rdf(eye), ey = rdf(eye + 4), ez = rdf(eye + 8);
        float tx = rdf(tg), ty = rdf(tg + 4), tz = rdf(tg + 8);
        float dx = ex - tx, dy = ey - ty, dz = ez - tz;
        float r = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (r > 1e-3f) {
            float horiz = std::sqrt(dx * dx + dz * dz);
            float az = std::atan2(dx, dz);               // yaw of the eye around the target
            float el = std::atan2(dy, horiz);            // elevation
            const float d2r = 3.14159265f / 180.f;
            float nel = el + g_pitch;
            float lo = g_pitch_min * d2r, hi = g_pitch_max * d2r;
            // Clamp the *result*, but never fight the game if it is already outside our window.
            float lo_e = std::fmin(lo, el), hi_e = std::fmax(hi, el);
            if (nel < lo_e) nel = lo_e; else if (nel > hi_e) nel = hi_e;
            g_pitch = nel - el;   // keep the accumulator inside the window (no wind-up)
            float naz = az + g_yaw;
            float ch = std::cos(nel) * r;
            wrf(eye,     tx + std::sin(naz) * ch);
            wrf(eye + 4, ty + std::sin(nel) * r);
            wrf(eye + 8, tz + std::cos(naz) * ch);
        }
    }
    if (g_in_update && cam == g_mgr && g_cc_on && !g_cc_done) {
        g_cc_done = true;
        const float wgt = held_now ? 1.f : smooth01(std::sqrt(g_yaw * g_yaw + g_pitch * g_pitch) / 0.15f);
        float P[3];
        if (wgt > 0.f && pl_pos(P)) {
            P[1] += 1.0f;   // chest
            const float e[3] = {rdf(eye), rdf(eye + 4), rdf(eye + 8)};
            const float dir[3] = {e[0] - P[0], e[1] - P[1], e[2] - P[2]};
            const float L = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            if (L > 1.2f) {
                constexpr float kStart = 0.6f, kMargin = 0.35f, kMin = 1.2f;   // the test starts off the body; the eye stays this far off the wall
                const float s0[3] = {P[0] + dir[0] / L * kStart, P[1] + dir[1] / L * kStart, P[2] + dir[2] / L * kStart};
                ge_draw_camera_probe_request(s0, e, ++g_cc_id);
                uint32_t rid = 0;
                const float r = ge_draw_camera_probe_result(&rid);
                float want = L;
                if (rid && g_cc_id - rid < 8 && r < 1.f) want = std::fmax(kMin, kStart + r * (L - kStart) - kMargin);
                if (!g_col_ok) { g_col = L; g_col_ok = true; }
                g_col += (want - g_col) * ease_k(want < g_col ? 0.06f : 0.5f);
                const float dist = L + (std::fmin(L, g_col) - L) * wgt;
                if (dist < L - 1e-3f) for (int i = 0; i < 3; i++) wrf(eye + 4 * i, P[i] + dir[i] / L * dist);
            }
        } else g_col_ok = false;
    }
    if (held_now) {   // the stick is read in the game's own frame: turn it by how far this view is from the game's
        float d = std::atan2(rdf(eye) - rdf(eye + 0x10), rdf(eye + 8) - rdf(eye + 0x18)) - game_az;
        const float PI = 3.14159265f;
        while (d > PI) d -= 2 * PI;
        while (d < -PI) d += 2 * PI;
        g_turn = -d;
    }
    if (g_log_left > 0 && g_in_update && cam == g_mgr && g_eye_calls == 1) {
        g_log_left--;
        float ex = rdf(eye), ey = rdf(eye + 4), ez = rdf(eye + 8);
        float tx = rdf(eye + 0x10), ty = rdf(eye + 0x14), tz = rdf(eye + 0x18);
        std::fprintf(stderr, "[CAMX] hold=%d locked=%d known=%d held_valid=%d game_valid=%d yaw=%.2fdeg pitch_off=%.2fdeg yaw_off=%.2fdeg eye=(%.2f,%.2f,%.2f) tgt=(%.2f,%.2f,%.2f)\n",
            (int)held_now, (int)g_locked, (int)g_lock_known, (int)g_held_valid, (int)g_game_valid, std::atan2(ex - tx, ez - tz) * 57.29578f, g_pitch * 57.29578f, g_yaw * 57.29578f, ex, ey, ez, tx, ty, tz);
    }
    if (first_eye) rb_cam_smooth(eye);
    if (first_eye) {   // diagnostic: PSPRECOMP_CAM_EYELOG=1 logs the final eye / look-at of every camera update
        static const bool el = ENV_HOT("PSPRECOMP_CAM_EYELOG") != nullptr; static uint64_t n = 0;
        if (el) std::fprintf(stderr, "[EYE] %llu t=%.3f resim %d follow %08X eye %.2f,%.2f,%.2f at %.2f,%.2f,%.2f\n", (unsigned long long)n++, now_s(), ::g_ge_resim.load() ? 1 : 0, g_view_actor,
                             rdf(eye), rdf(eye + 4), rdf(eye + 8), rdf(eye + 0x10), rdf(eye + 0x14), rdf(eye + 0x18));
    }
    if (g_in_update && cam == g_mgr) for (int i = 0; i < 3; i++) g_final_eye[i] = rdf(eye + 4 * i);
    if (first_eye) split_eye(eye);
    g_orig_seteye(rdram, ctx);
}

// Stereo prototype (psp_vr.h, docs/VR.md): the stage's cull test FUN_08894B64(planes, boxes, 1, count) sets +68 of every
// 80-byte box record to "seen by the game's camera". PSPRECOMP_VR_NOCULL=1 (default with a headset): all of them, for a viewer who looks elsewhere.
// Drawing only: MAP::CullingTask turns the flag into the stage nodes' show / hide bit.
FuncPtr g_orig_stagecull = nullptr;
void vr_stage_cull(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t boxes = static_cast<uint32_t>(ctx->r[5]); const int n = ctx->r[7];
    g_orig_stagecull(rdram, ctx);
    for (int i = 0; i < n; i++) MEM_W_WRITE(rdram, boxes + 80 * i + 68, 1);
}

// The game makes a fighter half see-through when its camera is inside of them. It measures from its own camera, which a
// wall can push into the fighter while ours (turned or held) is metres away: measure from the eye that is shown.
void dissidia_cam_nearfade(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t mgr = static_cast<uint32_t>(ctx->r[4]), eye = static_cast<uint32_t>(ctx->r[5]);
    static const bool off = ENV_HOT("PSPRECOMP_CAM_NEARFADE_OLD") != nullptr;
    const float asked[3] = {rdf(eye), rdf(eye + 4), rdf(eye + 8)};
    if (!off && g_in_update) for (uint32_t i = 0; i < 3; i++) wrf(eye + 4 * i, g_final_eye[i]);
    g_orig_nearfade(rdram, ctx);
    for (uint32_t i = 0; i < 3; i++) wrf(eye + 4 * i, asked[i]);
    static int left = [] { const char* e = ENV_HOT("PSPRECOMP_CAM_NEARFADE_LOG"); return e ? std::atoi(e) : 0; }();
    if (left > 0) { left--; std::fprintf(stderr, "[NEARFADE] asked %.2f,%.2f,%.2f shown %.2f,%.2f,%.2f alpha %.2f %.2f\n", asked[0], asked[1], asked[2], g_final_eye[0], g_final_eye[1], g_final_eye[2], rdf(mgr + 0x6F0), rdf(mgr + 0x6FC)); }
}

}  // namespace
/// 012's own sounds of a fighter's pose are left out: NT's are heard for the scene (spectate.cpp's hook of the sound requests).
bool dissidia_nt_quiet(uint32_t actor) { return g_ram && actor && ((actor == nt_actor(0) && nt_sounds_of(0)) || (actor == nt_actor(1) && nt_sounds_of(1))); }
bool dissidia_nt_intro_held() { return g_nt_held != 0; }
void dissidia_nt_feathers_held(uint8_t* rdram, recomp_context* ctx) { g_ram = rdram; if (g_ntf.actor && g_orig_feathers) nt_feathers_step(rdram, ctx); }   // framerate.cpp: while the intro is held

// Split screen, a drawn-only frame (framerate.cpp, before its tasks): the game updates its camera on gameplay frames only,
// but this frame shows the next player's view. The last steps of the update (FUN_08B3CA24) are made for it: SetEye,
// SetTarget, BuildLookAt, and the copies to the render camera and the global one.
void dissidia_camera_split_drawn(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    if (!g_mgr || !g_split_p1_ok || !g_orig_seteye || overlay_id() != 1 || !dissidia_tagteam_split_camera()) return;
    static const FuncPtr set_tgt = psp_dispatch_probe_lookup(0x0885EAC4u), look_at = psp_dispatch_probe_lookup(0x0885E860u), to_render = psp_dispatch_probe_lookup(0x088A5F1Cu);
    const FuncPtr to_global = dissidia_ovl_battle_lookup(0x08B3C0D8u);
    if (!set_tgt || !look_at || !to_render || !to_global) return;
    const recomp_context saved = *ctx;
    const uint32_t sp = (static_cast<uint32_t>(ctx->r[29]) - 0x180u) & ~15u, eye = sp + 0x100u;
    for (int i = 0; i < 3; i++) { wrf(eye + 4u * i, g_split_p1[i]); wrf(eye + 0x10u + 4u * i, g_split_p1[3 + i]); }
    wrf(eye + 0xCu, 1.f); wrf(eye + 0x1Cu, 1.f);
    split_view_eye(eye);
    auto run = [&](FuncPtr f, uint32_t a0, uint32_t a1, uint32_t a2) { ctx->r[29] = static_cast<int32_t>(sp); ctx->r[4] = static_cast<int32_t>(a0); ctx->r[5] = static_cast<int32_t>(a1); ctx->r[6] = static_cast<int32_t>(a2); f(rdram, ctx); };
    run(g_orig_seteye, g_mgr, eye, 0); run(set_tgt, g_mgr, eye + 0x10u, 0); run(look_at, g_mgr, 0, 0);
    if (const uint32_t rc = rd32(0x089D6D80u)) run(to_render, rc, g_mgr, g_mgr + 0xC0u);
    run(to_global, g_mgr, 0, 0);
    *ctx = saved;
}
// Split screen: the view matrix of the frame being made, in the GE's 4 x 3 layout. The last one the GE was given is the
// frame before, another player's view.
bool dissidia_camera_split_matrix(float V[12]) {
    if (!g_ram || !g_mgr || !g_split_p1_ok || dissidia_tagteam_split_views() < 2) return false;
    for (int c = 0; c < 4; c++) for (int i = 0; i < 3; i++) V[c * 3 + i] = rdf(g_mgr + 16u * static_cast<uint32_t>(c) + 4u * static_cast<uint32_t>(i));
    return true;
}

bool dissidia_player_pos(float* P) { return g_ram && pl_pos(P); }   // stage light editor / effect-light log (psp_screenfx.cpp)

void dissidia_lock_ring_install();   // lock_ring.cpp
void dissidia_vr_hud_install(uint8_t* rdram);   // vr_hud.cpp
void dissidia_camera_install(uint8_t* rdram) {
    dissidia_lock_ring_install();
    dissidia_vr_hud_install(rdram);
    const char* e = ENV_HOT("PSPRECOMP_HITCAM");
    g_cine_on = !(e && e[0] == '0');
    e = ENV_HOT("PSPRECOMP_CAM_FREE");
    g_free = !(e && e[0] == '0');
    g_ram = rdram;   // also for dissidia_player_pos with the analogue camera off
    // Free camera off is a VIEW setting: the hooks are still installed, because the tag team's once-per-frame step and
    // its camera manager pointer come from the camera update and are simulation state in a lock-step battle. Off = the
    // stick, the camera hold and the wall handling do nothing.
    if (!g_free && ENV_HOT("PSPRECOMP_CAM_FREE_HOOK_OLD")) { std::fprintf(stderr, "[CAM] analogue camera disabled (PSPRECOMP_CAM_FREE=0), no hooks (old)\n"); return; }
    if ((e = ENV_HOT("PSPRECOMP_CAM_SENS"))) g_sens = static_cast<float>(std::atof(e));
    g_invert = (e = ENV_HOT("PSPRECOMP_CAM_INVERT_Y")) && e[0] && e[0] != '0';
    if ((e = ENV_HOT("PSPRECOMP_CAM_PITCH_MIN"))) g_pitch_min = static_cast<float>(std::atof(e));
    if ((e = ENV_HOT("PSPRECOMP_CAM_PITCH_MAX"))) g_pitch_max = static_cast<float>(std::atof(e));
    if ((e = ENV_HOT("PSPRECOMP_CAM_BLOCKER_FADE"))) g_blocker_on = e[0] != '0';
    if ((e = ENV_HOT("PSPRECOMP_CAM_PIVOT"))) g_pivot_on = e[0] != '0';
    g_invert_x = (e = ENV_HOT("PSPRECOMP_CAM_INVERT_X")) && e[0] && e[0] != '0';
    if ((e = ENV_HOT("PSPRECOMP_CAM_RECENTER"))) g_recenter = static_cast<float>(std::atof(e));
    if ((e = ENV_HOT("PSPRECOMP_CAM_RECENTER_DELAY"))) g_recenter_delay = static_cast<float>(std::atof(e));
    if ((e = ENV_HOT("PSPRECOMP_CAMX_LOG"))) g_log_left = std::atoi(e);
    if ((e = ENV_HOT("PSPRECOMP_CAM_COLLIDE"))) g_cc_on = e[0] != '0';
    if ((e = ENV_HOT("PSPRECOMP_CAM_STICK_TC"))) g_stick_tc = static_cast<float>(std::atof(e));
    if ((e = ENV_HOT("PSPRECOMP_CAM_PIVOT_TC"))) g_pivot_tc = static_cast<float>(std::atof(e));
    if ((e = ENV_HOT("PSPRECOMP_CAM_DIST_TC"))) g_dist_tc = static_cast<float>(std::atof(e));
    if ((e = ENV_HOT("PSPRECOMP_CAM_HOLD_TC"))) { g_hold_tc = static_cast<float>(std::atof(e)); g_hold_tc_y = g_hold_tc * 2.6f; }
    g_hold_on = !((e = ENV_HOT("PSPRECOMP_CAM_UNLOCK_HOLD")) && e[0] == '0');
    if ((e = ENV_HOT("PSPRECOMP_CAMLOCK_LOG"))) g_lock_logs = std::atoi(e);
    if ((e = ENV_HOT("PSPRECOMP_CAM_HOLD_ARM"))) g_arm_ticks = static_cast<float>(std::atof(e));
    if ((e = ENV_HOT("PSPRECOMP_CAM_FORCE_UNLOCK"))) g_force_unlock_s = std::atof(e);
    g_late_on = !((e = ENV_HOT("PSPRECOMP_LATE_CAMERA")) && e[0] == '0');
    if ((e = ENV_HOT("PSPRECOMP_LATE_CAMERA_TEST"))) g_late_testing = std::sscanf(e, "%f,%f", &g_late_test[0], &g_late_test[1]) >= 1;   // test aid: every picture is turned by that much more (radians)
    if ((e = ENV_HOT("PSPRECOMP_LATE_CAMERA_LEAD"))) g_late_lead_fix = static_cast<float>(std::atof(e)) / 1000.f;   // ms; 0: the game's camera does not look ahead
    if ((e = ENV_HOT("PSPRECOMP_LATE_CAMERA_LOG"))) g_late_log = std::atoi(e);
    if (!g_free) { g_hold_on = false; g_cc_on = false; g_blocker_on = false; g_cine_on = false; g_recenter = 0.f; }
    g_lock_fn = dissidia_ovl_battle_lookup(LOCK_TARGET);
    g_orig_update = dissidia_ovl_battle_lookup(CAM_UPDATE);
    g_orig_seteye = psp_dispatch_probe_lookup(CAM_SETEYE);
    if ((g_orig_nearfade = dissidia_ovl_battle_lookup(CAM_NEARFADE))) psp_dispatch_register(CAM_NEARFADE, dissidia_cam_nearfade);
    if (!g_orig_update || !g_orig_seteye) {
        std::fprintf(stderr, "[CAM] hooks NOT installed (update %p seteye %p)\n", (void*)g_orig_update, (void*)g_orig_seteye);
        return;
    }
    psp_dispatch_register(CAM_UPDATE, dissidia_cam_update);
    if ((psp_vr::mode() != psp_vr::Mode::Off || psp_vr::headset_wanted()) && (std::getenv("PSPRECOMP_VR_NOCULL") ? std::atoi(std::getenv("PSPRECOMP_VR_NOCULL")) != 0 : psp_vr::headset_wanted()) && (g_orig_stagecull = psp_dispatch_probe_lookup(0x08894B64u)))
        psp_dispatch_register(0x08894B64u, vr_stage_cull);
    psp_dispatch_register(CAM_SETEYE, dissidia_cam_seteye);
    if ((g_orig_lookat = psp_dispatch_probe_lookup(0x0885E860u))) psp_dispatch_register(0x0885E860u, nt_lookat);
    if ((g_orig_springs = psp_dispatch_probe_lookup(0x0880EA20u))) psp_dispatch_register(0x0880EA20u, nt_springs);
    if ((g_orig_parts = psp_dispatch_probe_lookup(0x0886A180u))) psp_dispatch_register(0x0886A180u, nt_parts);
    if ((g_orig_fx = psp_dispatch_probe_lookup(0x088A9DE8u))) psp_dispatch_register(0x088A9DE8u, nt_effect);
    if ((g_orig_summon = psp_dispatch_probe_lookup(0x08850574u))) psp_dispatch_register(0x08850574u, nt_summon);
    g_orig_feathers = psp_dispatch_probe_lookup(0x08854FACu); g_orig_feathers_draw = psp_dispatch_probe_lookup(0x08855438u); g_orig_ripple = psp_dispatch_probe_lookup(0x0885AD38u);
    if (g_orig_feathers && g_orig_feathers_draw && g_orig_ripple) {
        psp_dispatch_register(0x08854FACu, nt_feathers); psp_dispatch_register(0x08855438u, nt_feathers_draw); psp_dispatch_register(0x0885AD38u, nt_ripple);
    }
    if ((g_orig_names = dissidia_ovl_battle_lookup(0x08B1114Cu))) psp_dispatch_register(0x08B1114Cu, nt_names);
    if ((g_orig_line = dissidia_ovl_battle_lookup(0x08B11114u))) psp_dispatch_register(0x08B11114u, nt_line_start);
    if ((g_orig_caption = dissidia_ovl_battle_lookup(0x08B11334u))) psp_dispatch_register(0x08B11334u, nt_caption);
    if ((g_orig_finish_line = dissidia_ovl_battle_lookup(0x08B08B6Cu))) psp_dispatch_register(0x08B08B6Cu, nt_finish_line);
    if ((e = std::getenv("PSPRECOMP_LATE_CAMERA_ROOM")) && e[0]) g_late_room = std::fmin(std::fmax(static_cast<float>(std::atof(e)) * 0.01f, 0.f), 1.f);
    if (g_free && g_late_on) ge_draw_set_late_view(late_view);
    if (!g_free) { std::fprintf(stderr, "[CAM] analogue camera disabled (PSPRECOMP_CAM_FREE=0): the right stick does not turn the view\n"); return; }
    std::fprintf(stderr, "[CAM] analogue camera installed (sens %.2f%s, pitch %.0f..%.0f deg, recenter %.1fs)\n",
                 g_sens, g_invert ? ", inverted" : "", g_pitch_min, g_pitch_max, g_recenter);
}

uint32_t dissidia_camera_manager() { return g_mgr; }   // the game's camera manager (0 before the first update), for tagteam.cpp

// rollback.cpp: a rollback / resync re-simulated frames; the next camera update smooths the correction (rb_cam_smooth).
void dissidia_cam_note_rollback() { g_rb_cam_pending = true; }
