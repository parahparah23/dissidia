// games/dissidia/runtime/framerate.cpp — native 60 Hz battle logic for Dissidia 012.
//
// How the game paces itself (EBOOT, byte-identical US/EU):
//   * One frame timer object, pointer at 0x089D69E0, built by FUN_08883E74: +0x04 mode (0), +0x0C vcount of the last
//     flip, +0x10 frame interval in vblanks (2), +0x14 vblanks this frame, +0x18 dt (float), +0x24/+0x25 dt enables.
//   * FUN_08883F9C(timer, useNonCB, flag) ends every frame of every loop (battle, menus, loading, movies): it waits
//     for vblanks until `interval` have passed since the last flip, swaps, and stores dt = vblanks x 1.0 in +0x18.
//     In mode 0 the vblank count is clamped to the interval, so dt is a fixed step: 2.0 at 30 Hz, in 1/60 s ticks.
//   * Nothing but the constructor writes the interval, and only FUN_08883F54 (inside the frame end) reads it.
//   * FUN_08864DD8 copies dt into the global frame step 0x089D5EAC (or a slow-motion value derived from it).
//   * The battle code is written against that step: 85 reads of timer+0x18 and 146 of 0x089D5EAC in the battle
//     overlay, plus FUN_08838300 (an actor's step = actor clock x global step, 217 call sites). Motion time,
//     timeline events ((prev, now] windows), movement (speed x dt), decays (pow(a, dt/2)), effect lifetimes and the
//     camera all advance by it. So interval 1 gives dt 1.0 and the same game at 60 updates a second.
//
// What does NOT follow the step (each fixed here, only while running at 60):
//   * Pad auto-repeat (FUN_08871BD0): the repeat timer counts down by max(step, 2.0). Its reload values
//     (pad manager *0x089D6008 +0x25C delay 30, +0x260 interval 4) are scaled by 2/step for the call.
//   * Actors on their own clock (actor+0x3CC, used while the rest of the world is slowed/stopped): the battle
//     overlay sets it to a constant 2.0 (0x08A374B0, 0x08A37868, 0x08A37960, 0x08B46BE0). FUN_08838300's result
//     for such an actor is scaled by interval/2.
//   * Battle camera mode 2 (FUN_08B3B4FC, camera +0x100 == 2) uses camera +0x104, a constant 2.0 from its
//     constructor: scaled by interval/2.
//   * Effect components that step once per update instead of x dt (docs/archive/open-questions/fx.md item 7): the
//     ch61 envelope, the ch95/100/102/103 point and line emitters, the ch68/70 trail paths, the ch105 locus UV scroll
//     and the ch106 locus history (weapon trails). See "Effect components" below.
//   * The face texture animation (FUN_0886E5D0: blinking, mouth shapes) steps trunc(actor step) whole ticks per call, 0 above
//     60 Hz: the fraction is carried per model (face_step_hook).
// Mod code that counts per call rather than per tick uses dissidia_frame_ticks() (roster.cpp warp-dash link).
//
// Scope: the battle overlay only by default. Menus mostly count frames (4 dt reads in the menu overlay), so they
// keep 30 Hz. PSPRECOMP_FPS_SCOPE=all applies 60 everywhere (for testing; menus then run fast).
//
// Options: PSPRECOMP_FPS=30|60 (default 30; the settings menu changes it live and saves it),
// PSPRECOMP_FPS_SCOPE=battle|all, PSPRECOMP_FPS_LOG=1 (logic rate, dt, step and how often body poses change, every
// 5 s, plus each switch), PSPRECOMP_FX60=0 (leave the effect components below as they are, for A/B checks).

#include "psp_livefx.h"
#include "watch.h"
#include "menu_layer.h"
#include "nt_scenes.h"
#include "psp_debug_cam.h"
#include "psp_env_hot.h"
#include "psp_padmap.h"
#include "psp_mem_report.h"
#include "psp_perfline.h"
#include "psp_memory.h"
#include "psp_game_module.h"
#include "psp_runtime.h"
#include "psp_settings.h"
#include "psp_report.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
bool dissidia_ttnet_running(); uint32_t dissidia_netplay_ls_frame();   // tagteam_net.cpp / netplay.cpp
uint32_t dissidia_rb_battle_phase();   // rollback.cpp: 3 = the fight itself
extern uint32_t g_dissidia_entr_actor, g_dissidia_entr_shown; extern float g_dissidia_entr_until; extern bool g_dissidia_entr_tight;   // camera.cpp: the close-up of a tag-in / a banter
bool dissidia_tagteam_body(uint32_t A, float* ymin, float* ymax, float* at = nullptr);   // tagteam.cpp
float dissidia_stage_clear(const float* from, const float* to, float radius); extern float g_dissidia_shown_eye[3];   // camera.cpp: the battle camera's eye
int dissidia_tagteam_extra_actors(uint32_t* out, uint32_t* flags, int max);   // tagteam.cpp
bool dissidia_tagteam_killcam();   // tagteam.cpp
bool dissidia_tagteam_mid_finish();   // tagteam.cpp: phase 4 is a tag battle's mid-battle KO, the fight goes on
bool dissidia_comm_link_active();   // comm_battle.cpp
bool dissidia_rb_age_runs();        // rollback.cpp
bool dissidia_ttnet_rollback_cfg();   // tagteam_net.cpp
bool dissidia_tagteam_comms_battle();   // tagteam.cpp: a tag battle of linked machines
int dissidia_tagteam_split_passes(); void dissidia_tagteam_split_first();   // tagteam.cpp: split screen, frame replay: how many views a gameplay frame is drawn for (0: one picture); the coming frame draws the first
float dissidia_tagteam_age();   // tagteam.cpp: its battle clock (one step per battle frame; the match pause runs on it)
#include "psp_netplay.h"
#include "psp_fg.h"
#include "psp_ge_draw.h"
#include "psp_screenfx.h"
#include "psp_present_sync.h"
#include "psp_render_queue.h"
#include "psp_replay.h"
void ge_texture_want_ids(bool on);   // psp_ge_texture.h (needs GL types)
void ge_texture_trim(uint32_t unused, size_t keep_bytes);
#include <algorithm>
#if defined(__GLIBC__) || defined(__APPLE__)   // PSPRECOMP_TASK_TRACE's backtraces (not on Android API < 33 or Windows)
#define PSPRECOMP_HAVE_BACKTRACE 1
#include <dlfcn.h>
#include <execinfo.h>
#endif
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <atomic>
#include <chrono>
#include <thread>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include "psp_vr.h"
#include <string>
#include <sstream>
#include <string>
#include <functional>
#include <vector>
#include <iterator>
#include <unordered_map>
bool dissidia_training_jecht_timing();   // training.cpp: Training's JECHT TIMING option (a Training fight with Jecht)
void dissidia_training_set_opt(int row, int val);   // training.cpp (script command "train")
void dissidia_lockhold_tick(uint8_t* rdram, recomp_context* ctx, uint32_t owner);   // lockhold.cpp

extern FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
uint32_t dissidia_netplay_ls_frame();   // netplay.cpp
bool dissidia_net_pause_active();   // net_pause.cpp
uint32_t dissidia_rb_cur_task();   // rollback.cpp (diagnostic)
extern FuncPtr dissidia_ovl_menu_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_extra_lookup(uint32_t vaddr);

int dissidia_test_action(uint8_t* rdram, recomp_context* ctx, uint32_t actor, int id);   // roster.cpp

void psp_mem_watch_set(uint32_t addr);   // runtime/src/psp_dispatch.cpp
std::string dissidia_player_name();   // discord_presence.cpp: the save-data player name
void dissidia_tagteam_frame_end(uint8_t* rdram, recomp_context* ctx);
void dissidia_heapcheck_frame(const uint8_t* rdram);   // hooks_models.cpp (PSPRECOMP_HEAPCHECK=1: every game heap's chain checked)
bool dissidia_tagteam_pad_blocked(uint32_t actor);   // tagteam.cpp: fighters held out of an EX Burst (any player, also a human's pad)   // tagteam.cpp: takes the tag team overlay off the screen when the fight stops refreshing it

float dissidia_tt_chase_actor_scale(uint32_t actor, float ticks);   // tagteam.cpp
float dissidia_tt_chase_cam_scale(uint32_t cam, float ticks);
void dissidia_tt_chase_step_log(uint32_t actor, float before, float after);
void dissidia_ttprof_start();   // ttprof.cpp (PSPRECOMP_TTPROF=<s>, debug)
void dissidia_ttprof_mark();
static const bool g_ttprof_started_ = (dissidia_ttprof_start(), true);
void dissidia_tagteam_acc_take(double* ms, uint64_t* n);   // tagteam.cpp
uint32_t dissidia_tagteam_local_fighter();   // tagteam.cpp: the fighter this machine's player drives in a tag battle
uint32_t dissidia_player_actor();   // below
uint32_t dissidia_comm_rb_frame();   // comm_battle.cpp
namespace {

constexpr uint32_t OVL_BASE = 0x089DD4C0u;
constexpr uint32_t FRAME_END = 0x08883F9Cu;     // EBOOT: per-frame end (a0 = frame timer)
constexpr uint32_t TIMER_PTR = 0x089D69E0u;     // EBOOT: frame timer object pointer
constexpr uint32_t FRAME_STEP = 0x089D5EACu;    // EBOOT: global frame step (float, 1/60 s ticks)
constexpr uint32_t PRESSED = 0x08AB399Cu;       // battle overlay: virtual pad 'pressed this update' test (obj, bit) = state & ~prev
constexpr uint32_t PAD_SET = 0x08871BD0u;       // EBOOT: pad button state + auto-repeat
constexpr uint32_t PAD_MGR_PTR = 0x089D6008u;   // EBOOT: pad manager pointer (+0x25C delay, +0x260 interval)
constexpr uint32_t ACTOR_DT = 0x08838300u;      // EBOOT: an actor's time step
constexpr uint32_t SLOWMO_FRAME = 0x08864DD8u;  // EBOOT: per-frame update of the slow-motion object, writes the global step
constexpr uint32_t SLOWMO_PTR = 0x089D5EA8u;    // EBOOT: pointer to that object (+0 step value, +4 time left, +8 flags)
constexpr uint32_t ROOT_MOTION = 0x0882F784u;   // EBOOT: adds (bone pose now - pose last tick) to the motion player's accumulator
constexpr uint32_t CHAIN_CHECK = 0x08AB81E0u;   // battle overlay: chain check (a0 = chain table, a1 = actor, a2 = u16* requested action id); window = element start <= actor+0x1A8 < end
constexpr uint32_t GATE_37 = 0x08B334D0u, GATE_36 = 0x08B33508u, GATE_3A = 0x08B33544u;   // battle overlay: input-window gates (a0 = actor): +0x195&1 / +0x194&0x80 / +0x195&2, 0 while the lockout latch +0x5B4&2 is set
constexpr uint32_t CHAIN_TABLE_PTR = 0x08AB8388u;   // battle overlay data: pointer to the chain table (the move picker FUN_08848160 loads it as *(0x08AC0000 - 31864))
constexpr uint32_t CPU_TICK = 0x08A64400u;      // battle overlay: brain tick (a0 = brain = actor +0x5C4); NO_AI skips it for CPU brains
constexpr uint32_t CPU_AI = 0x08A75D38u;        // battle overlay: CPU AI action chooser (returns -1 / -4: no action)
constexpr uint32_t STEER_MOVE = 0x08A2C960u;   // battle overlay: ground steered move controller (Squall's Revolver Drive rush): a0 = out vector (metres to move this update)
constexpr uint32_t UI_PARAM_STEP = 0x088DA520u; // EBOOT: UI animation parameter stepper (value += rate x UI step toward a target)
constexpr uint32_t UI_MGR_PTR = 0x089D7830u;    // EBOOT: pointer to the UI manager (+33: use the frame dt as the UI step, +34: paused)
constexpr uint32_t UI_UPDATE = 0x088CF550u;     // EBOOT: the UI update (sets the UI step, runs the HUD / banner animations and their state)
constexpr uint32_t UI_STEP = 0x089D7834u;       // EBOOT: the UI step FUN_088CF550 sets every update (0 paused, 1.0 fixed, or the frame dt)
constexpr uint32_t OWN_MASK0 = 0x089C7FD8u, OWN_MASK1 = 0x089C7FDCu;
constexpr uint32_t EXB_PRESSED = 0x08B326C4u;
constexpr uint32_t EXB_PRESSED2 = 0x08B324CCu;  // the same test for another virtual button (5; 08B326C4 asks for 1): the button prompt (08A3D1C4) counts presses of both   // battle overlay: 'virtual button pressed this update' test of an actor (r4), used by the EX Burst code
constexpr uint32_t EXB_PROMPT = 0x08A3D1C4u;    // battle overlay: EX Burst button prompt update (state machine with a timer at +28; log only)
constexpr uint32_t EXB_UI = 0x08A40E60u;        // battle overlay: EX Burst quicktime UI update (calls the 08A41558 / 08A41774 states)
constexpr uint32_t EXB_CTRL = 0x08A3FE10u;      // battle overlay: EX Burst controller update (prompt, release gauge, slow motion)
constexpr uint32_t CAM_DT = 0x08B3B4FCu;        // battle overlay: a camera's time step
constexpr uint32_t FACE_STEP = 0x0886E5D0u;     // EBOOT: a model's face texture animation (TexAnm groups: eyes, mouth), a1 = whole ticks to step

uint8_t* g_ram = nullptr;
bool g_exb_in = false;   // inside a gated EX Burst call (see exb_ctrl_hook)
double g_exb_t0 = 0;   // play time the current burst began (log only)
const bool g_exb_log_on = ENV_HOT("PSPRECOMP_EXB_LOG") != nullptr;
bool g_exb_poll = false;   // polling the burst's button tests on a held update (exb_poll_held)
FuncPtr g_orig_ui_param = nullptr, g_orig_steer_move = nullptr, g_orig_pressed = nullptr, g_orig_rootmotion = nullptr, g_orig_slowmo = nullptr, g_orig_frame_end = nullptr, g_orig_pad = nullptr, g_orig_actor_dt = nullptr, g_orig_cam_dt = nullptr, g_orig_exb_ctrl = nullptr, g_orig_exb_pressed = nullptr, g_orig_exb_pressed2 = nullptr, g_orig_exb_prompt = nullptr, g_orig_exb_ui = nullptr, g_orig_face_step = nullptr;
std::atomic<int> g_target{30};     // requested rate (settings / env); kUnlocked = the "Unlocked" choice (see below)
// "Unlocked" frame rate (PSPRECOMP_FPS=1000): in the fight (30 Hz logic) there is no vblank wait, and interpolated
// frames follow the real-time clock. Others see 240 (g_rate), and where it cannot hold (menus, movies, tests, a 30 fps
// player) it is plain 240 fps. With vertical sync off it is capped at PSPRECOMP_UNLOCK_MAX fps (default 1000).
// PSPRECOMP_UNLOCK=0: acts as 240.
constexpr int kUnlocked = 1000;
bool g_unlock_ok = true;
double g_unl_frame_ms = 4.0;       // measured frame time while unlocked (smoothed): replaces 1000 / g_rate in the 30 Hz pacing
int g_interval = 2;                // interval written on the last frame end (2 = 30 Hz, 1 = 60 Hz and above)
int g_rate = 30;                   // logic rate in effect (30, 60, 90, ... one frame per vblank above 30)
double g_play_ms = 0;              // wall-independent play time: advances by the frame's ticks (every frame, menus and battle)
bool g_input_dbg = false;          // PSPRECOMP_INPUT_DEBUG=1: pressed buttons on screen and in the log
float g_ticks = 2.0f;              // 1/60 s ticks one frame advances: 60 / g_rate (the step the update that just ran used)
// Exact steps (PSPRECOMP_EXACT_STEP=0 turns it off). At 90 / 150 / 180 / 210 fps the step 60 / rate is inexact in
// floating point, so the game's clocks land just short of whole ticks and events fire an update late. Instead the
// updates cycle through rate / 30 multiples of 1/256 tick that add up to exactly 2.0.
bool g_exact_step = true;
// 30 Hz logic (on by default; PSPRECOMP_LOGIC30=0 turns it off): above 30 fps only every rate/30-th frame runs the
// battle's gameplay, with the PSP's 2-tick step; the frames in between run the battle scene's task list with the pause
// filter (mask / value 4: what the game runs while paused, every gameplay task skipped) and a zero step, so the game
// still draws but nothing advances.
bool g_logic30 = true;
uint32_t overlay_id();
// Online, and for the rest of the fight once seen there: the group cap reads 0 while a peer is expired or reconnecting, and the logic mode must not change then.
bool online_play() {
    static bool seen = false;
    const bool now = psp_adhoc_group_fps_cap() > 0 || dissidia_ttnet_running();
    if (overlay_id() != 1) seen = false; else if (now) seen = true;
    return now || seen;
}
// Online every fight runs at 30 Hz logic, also with it turned off here: a lock-step frame is a 30 Hz frame for the other player, the rollback and the
// tag team's clocks. PSPRECOMP_NET_LOGIC30_OLD=1: the setting counts online too.
bool logic30() {
    static const bool old = ENV_HOT("PSPRECOMP_NET_LOGIC30_OLD") != nullptr;
    if (g_logic30 || old || !online_play()) return g_logic30;
    static bool said = false;
    if (!said) { said = true; std::fprintf(stderr, "[FPS] 30 Hz logic is turned off here, but an online fight needs it: on\n"); }
    return true;
}
bool in_fight();
bool fg_fight_phase();
bool l30_active();                 // 30 Hz logic is on and the fight is past its intro
bool on_world_map();               // the Story Mode world map (000 overworld) is up
bool replay_wanted(int rate, bool link_ok);
bool g_replay = false;             // frame replay (psp_replay.h): the fight runs at the game's own 30 frames per second, the graphics card draws the pictures between
int g_rv_n = 0, g_rv_pass = 0;     // ... with split screen: the passes of a gameplay frame, one per view (0: one picture), and the one running. The first is the gameplay frame, the others are drawn only
uint64_t g_l30_frame = 0;
bool g_l30_logic_now = true;       // the frame being run is a gameplay frame
uint64_t g_l30_calls[2][2] = {};   // diagnostic (PSPRECOMP_L30_TIMING): [0 UI update, 1 effect components][0 gameplay, 1 drawn-only frame]
float g_logic_step = 2.0f;         // ticks of gameplay the frame that just ran advanced (2 or 0 in 30 Hz logic mode, else g_ticks)
uint64_t g_step_idx = 0;           // index of the step the next update uses
float step_for(int rate, uint64_t i) {
    const int n = rate / 30;
    if (n <= 1 || !g_exact_step || (n & (n - 1)) == 0) return 60.0f / static_cast<float>(rate);   // 30, 60, 120, 240: exact
    const uint64_t j = i % static_cast<uint64_t>(n);
    const uint64_t a = (j + 1) * 512u / static_cast<uint64_t>(n), b = j * 512u / static_cast<uint64_t>(n);   // 512 = 2 ticks in 1/256 units
    return static_cast<float>(a - b) / 256.0f;
}
int g_fx_period = 1;               // updates per effect-component step at 30 Hz pacing: g_rate / 30
bool g_scope_all = false, g_log = false;
bool net_menu30_old() { static const bool v = ENV_HOT("PSPRECOMP_NET_MENU30_OLD") != nullptr; return v; }
std::atomic<int> g_menu_fps{60};   // Display > Menu Frame Cap (PSPRECOMP_MENU_FPS; 30 = menus as on the PSP)
int g_switch_logs = 0;
int g_rm_log_left = 300;
bool g_fighter_log = false;   // PSPRECOMP_FIGHTER_LOG (see fighter_log_frame)
uint32_t g_prev_scr[4] = {0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu};
bool g_action_new[4] = {false, false, false, false};   // the script id changed during the previous update: this update is the move's first one with a step   // each fighter's script id at the end of the previous update
// 30 Hz grid (Jecht's timed windows): above 30 Hz the human Jecht's Circle / Square are only seen on every P-th update
// (P = 2 / ticks: 4 at 120 Hz, 2 at 60), counted from the first update after his last move change (g_grid_anchor):
// reads come right after the move's first visible frame and then every 33 ms, as on the PSP.
bool g_jecht_grid = true;   // PSPRECOMP_JECHT_GRID=0 turns the input half off for A/B (the first update step stays)
int grid_period() { return std::max(1, static_cast<int>(2.0f / g_ticks + 0.5f)); }
float first_step() { return 2.0f; }
uint64_t g_grid_anchor = 0;   // g_tick of the first update after Jecht's last move change: the grid is every P-th update counted from here
bool g_dbg_no_ai = false;      // debug menu: Enemy AI off (the CPU brain tick is skipped once the fight has been running a while)
bool g_dbg_combo = false;      // debug menu: Jecht combo timing helper (flash when a chain window opens, messages for early / late presses)
bool combo_on() { return g_dbg_combo || dissidia_training_jecht_timing(); }
bool g_env_no_ai = false;      // PSPRECOMP_TEST_NO_AI (the test harnesses)
bool g_ai_armed = false;       // the fight has run long enough for the Enemy AI option to apply; kept across a pause (the age resets then), cleared when the battle is left or new fighters appear
float g_battle_age = 0.f;      // ticks (1/60 s) the battle has been running
bool g_action_start_step = true;   // see actor_dt_hook (PSPRECOMP_ACTION_START_STEP=0 turns it off for A/B)
uint32_t g_press_calls = 0, g_press_edges = 0, g_press_latched = 0, g_press_dropped = 0;   // press latch counters for the [FPS] log
uint64_t g_tick = 1;               // frame ends seen (the effect system updates once per frame)
uint64_t g_logic_tick = 1;         // frame ends of frames that ran gameplay (30 Hz logic: every rate / 30-th frame; else every frame)
// logic-rate log
int64_t g_win_t0 = 0;
int g_win_frames = 0;
int g_win_logic = 0;               // PSPRECOMP_FPS_LOG: gameplay frames (30 Hz logic) in the window
uint64_t g_win_steps = 0;

uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
float rdf(uint32_t a) { float f; std::memcpy(&f, g_ram + psp_off(a), 4); return f; }
void w32(uint32_t a, uint32_t v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
void wrf(uint32_t a, float f) { gw_memcpy(g_ram, g_ram + psp_off(a), &f, 4); }
bool ok(uint32_t a) { return psp_guest_user_ok(a, 0x100u); }   // high RAM too (tag team pools)
uint32_t overlay_id() { return r32(OVL_BASE); }

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// PSPRECOMP_FPS_LOG: does body animation change every frame? FUN_089B2974 builds a skeleton's matrices from the local
// poses (bone i at node+0x0C base + 256 i: scale +80, rotation +96, translation +112). Each skeleton's poses are hashed
// and compared with the previous frame's: motions rounded to 30 fps frames change on only half of 60 Hz frames.
constexpr uint32_t SKEL_BUILD = 0x089B2974u;
FuncPtr g_orig_skel = nullptr;
struct SkelSeen { uint32_t node = 0, hash = 0; int64_t frame = -1; };
SkelSeen g_skel[16];
int64_t g_frame_no = 0;
int g_pose_changed = 0, g_pose_same = 0;

void skel_build_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t node = static_cast<uint32_t>(ctx->r[4]);
    if (ok(node) && overlay_id() == 1) {
        const uint32_t base = r32(node + 0x0Cu);
        uint32_t n = 0;
        std::memcpy(&n, g_ram + psp_off((node + 32u)), 2);
        n &= 0xFFFFu;
        if (ok(base) && n >= 8 && n <= 200) {   // a character skeleton (weapons / props have few bones)
            uint32_t h = 2166136261u;
            for (uint32_t i = 0; i < n; i++)
                for (uint32_t o = 80; o < 128; o += 4) { h ^= r32(base + 256u * i + o); h *= 16777619u; }
            SkelSeen* slot = nullptr;
            for (auto& sk : g_skel) if (sk.node == node) { slot = &sk; break; }
            if (!slot) for (auto& sk : g_skel) if (sk.frame < g_frame_no - 30) { slot = &sk; sk = SkelSeen{}; sk.node = node; break; }
            if (slot && slot->frame != g_frame_no) {   // first build of this skeleton this frame
                if (slot->frame == g_frame_no - 1) (h != slot->hash ? g_pose_changed : g_pose_same)++;
                slot->hash = h;
                slot->frame = g_frame_no;
            }
        }
    }
    g_orig_skel(rdram, ctx);
}

void fx_log_window();uint32_t g_fighters[4] = {};
uint64_t g_fight_held_tick = 0;    // the last tick the game ran the battle with its pause filter (task_run_hook)
bool g_hud_pause_hold = false;     // the pause menu opened: no ultrawide HUD sides until the fighters move again
uint64_t g_hud_pause_tick = 0;
uint64_t g_fighter_seen[4] = {};   // g_tick when the fighter's step was last asked for (stale = left the battle)

// ---- Test driver (PSPRECOMP_TEST_SCRIPT / PSPRECOMP_INPUT_RECORD): scripted pad input in GAME time ----
// A script is a text file, one event per line:  <ms> set <BUTTONS|-> [ax ay]   hold exactly that pad state (and stick, 128 = centre)
//                                               <ms> tap <BUTTONS> [ms]         press, release after ms (default 100)
//                                               <ms> analog <ax> <ay>           stick only
//                                               <ms> mark <text>                 [TEST] line in the log
//                                               <ms> rstick <ax> <ay>           hold the right stick (128 128 = centre; camera tests)
//                                               <ms> quit                        exit the game
//                                               <ms> sync [timeout] [scr]        hold the script until the player's action (script id) changes (or becomes `scr`); that update is T0
//                                               <ms> batch <file>                hold it until <file> exists, then play (and delete) the lines in it: a driver feeds trials into a running battle
//                                               <ms> waitidle [timeout]          hold it until the player is out of any action (script id 0xFFFF); that update is T0
//                                               <ms> place <m>                   put the player <m> metres from the dummy (same bearing), teleport
//                                               +<ms> <command>                  any command with a '+' time runs <ms> of game time after T0 (a script with such lines is
//                                                                                played in file order). The player's action changes are logged as '[TEST] gt=<ms> scr <old> -> <new>'.
// BUTTONS: CROSS CIRCLE SQUARE TRIANGLE L R UP DOWN LEFT RIGHT START SELECT joined by '+', or a 0x hex mask. Times are
// game ms since the battle began, so a script plays the same at any frame rate; it replaces all other input in battle.
// PSPRECOMP_INPUT_RECORD=<file> records the pad as such a script.
struct TestEvent { double t; int kind; uint32_t a, b; std::string text; bool rel = false; };   // kind 0 set, 1 analog, 2 mark, 3 quit, 4 action, 10 sync, 11 waitidle, 12 place, 13 batch, 14 scan (5 gauge and 6 shot are the assist-gauge / screenshot commands); rel: t counts from the last sync
std::vector<TestEvent> g_test_events;
size_t g_test_next = 0;
double g_gt_ms = 0;                     // game time in the battle, ms
bool g_gt_started = false, g_test_on = false;
uint32_t g_test_buttons = 0, g_test_analog = 0x8080;
bool g_test_has_rel = false;
double g_ref_gt = 0;                    // game time of the last `sync` (the update the player's action changed on): `+<ms>` events count from it
int g_wait_kind = 0;                    // 5 = waiting in `sync`, 6 = in `waitidle`; the script is held until it ends
uint32_t g_wait_scr = 0;
double g_wait_since = 0, g_wait_timeout = 0;
int g_wait_target = -1;
bool g_scan_seeded = false;   // `scan`: the candidate lists exist (second scan on)
bool g_test_ai_off = false;      // PSPRECOMP_TEST_AI_OFF=1: the CPU fighter's pad never gets a button (no AI input) but runs at the normal time step, so it takes hits and reacts
bool g_test_freeze_cpu = false;   // PSPRECOMP_TEST_FREEZE_CPU=1: every fighter but the first one seen gets time step 0 while a test runs (a standing dummy)
int g_player_char = -1;   // PSPRECOMP_TEST_PLAYER_CHAR=<charId>: the fighter under test (default: the first one seen)
// PSPRECOMP_TEST_PARITY=1 (tools/fps_parity.py): frame-rate parity runs.
//  - `[PAR]` sample lines on the 30 Hz lattice (game time k x 33.3 ms; every rate the game offers is a multiple of 30 Hz, so each one
//    has an update exactly there): the player's and the dummy's script / motion / motion time / position / facing, and the hit count;
//  - `[PARHIT]` for every hit a fighter takes (FUN_0883A150, the take-hit routine): attack (atkp) id, reaction, flags, HP damage;
//  - `sync` / `waitidle` end on the lattice (the next lattice update), so `+<ms>` events land on the same game moment at every rate;
//  - event times are compared with a small tolerance (the sum of 8.33 ms steps can be 99.99999 at 100 ms, a whole update late).
bool g_parity = false;
uint64_t g_par_updates = 0;   // logic updates since the test clock started
uint32_t g_par_hits[2] = {};  // hits taken by the player [0] / the dummy [1] since the clock started
uint32_t g_par_scratch = 0;   // 16 guest bytes for the facing vector handed to FUN_08835BA4
// PSPRECOMP_TEST_INPUT_DELAY=<ms> (parity runs above 30 fps, experiments only): scripted pad changes reach the game this much game time later.
// Not a latency fix: a press starts the motion on the same update at every rate (motion time 0 on the first update); what differs is
// how far the fighter moves on that first update (see docs/testing.md "Frame-rate parity tests").
double g_par_input_delay = 0;
bool g_mt_snap = false;   // PSPRECOMP_MT_SNAP=1, see mt_snap()
uint32_t g_human_vt = 0;   // vtable of the human's controller object (found at the first battle: the one a scripted press reaches)
FILE* g_record = nullptr;
char g_record_path[512] = {};
uint32_t g_rec_buttons = 0xFFFFFFFFu, g_rec_analog = 0;

uint32_t parse_buttons(const std::string& s) {
    static const struct { const char* n; uint32_t m; } k[] = {{"SELECT", 0x1}, {"START", 0x8}, {"UP", 0x10}, {"RIGHT", 0x20}, {"DOWN", 0x40}, {"LEFT", 0x80},
        {"L", 0x100}, {"R", 0x200}, {"TRIANGLE", 0x1000}, {"CIRCLE", 0x2000}, {"CROSS", 0x4000}, {"SQUARE", 0x8000}};
    if (s == "-" || s == "NONE") return 0;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return static_cast<uint32_t>(std::strtoul(s.c_str(), nullptr, 16));
    uint32_t m = 0;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find('+', i);
        if (j == std::string::npos) j = s.size();
        const std::string w = s.substr(i, j - i);
        bool hit = false;
        for (const auto& e : k) if (w == e.n) { m |= e.m; hit = true; }
        if (!hit && !w.empty()) std::fprintf(stderr, "[TEST] unknown button '%s'\n", w.c_str());
        i = j + 1;
    }
    return m;
}

// parse script lines into `ev` (rel events keep file order)
void parse_script(std::istream& in, std::vector<TestEvent>& ev) {
    std::string line;
    while (std::getline(in, line)) {
        const size_t h = line.find('#');
        if (h != std::string::npos) line.resize(h);
        std::istringstream ss(line);
        double t; std::string cmd;
        const size_t f0 = line.find_first_not_of(" \t");
        const bool rel = f0 != std::string::npos && line[f0] == '+';   // +<ms>: relative to the last sync
        if (rel) line[f0] = ' ', ss.str(line);
        if (!(ss >> t >> cmd)) continue;
        const size_t before = ev.size();
        if (cmd == "sync" || cmd == "waitidle") {   // sync [timeout ms]: hold the script until the player's action (script id) changes, then +ms counts from that update
            double to = 3000; int tgt = -1; ss >> to >> tgt;   // sync [timeout ms] [script id]: ... changes (or becomes that script id)
            ev.push_back({t, cmd == "sync" ? 10 : 11, static_cast<uint32_t>(tgt), static_cast<uint32_t>(to), "", rel});   // waitidle [timeout ms]: hold it until the player is out of any action
        } else if (cmd == "batch") {   // batch <file>: hold the script until <file> exists, then play the lines in it (and delete it): lets a driver feed trials into a running battle
            std::string f; ss >> f;
            ev.push_back({t, 13, 0, 0, f, rel});
        } else if (cmd == "scan") {   // scan <min drop> <max drop> <max value>: user RAM words that dropped by min..max since the last scan, and kept dropping (finds a stat the HUD shows)
            double lo = 150, hi = 400, mx = 2000; ss >> lo >> hi >> mx;
            ev.push_back({t, 14, static_cast<uint32_t>(lo), static_cast<uint32_t>(hi), std::to_string(static_cast<int>(mx)), rel});
        } else if (cmd == "fxlights") {   // fxlights <0|1>: lights from glowing effects off / on (psp_fx_lights_set), for an A/B of the same trial in one run
            int v = 1; ss >> v;
            ev.push_back({t, 16, static_cast<uint32_t>(v), 0, "", rel});
        } else if (cmd == "vsync") {   // vsync <0|1|2>: vertical sync off / on / VRR while running (psp_vsync_set), for pacing A/B in one run
            int v = 1; ss >> v;
            ev.push_back({t, 30, static_cast<uint32_t>(v), 0, "", rel});
        } else if (cmd == "train") {   // train <option row> <value>: set a Training option as the options panel would (0 CPU ACTION: 0 normal 1 stand 2 guard)
            unsigned r = 0, v = 0; ss >> r >> v;
            ev.push_back({t, 32, r, v, "", rel});
        } else if (cmd == "gate") {   // gate <hex guest addr> <byte>: write one guest byte (PSPRECOMP_FIRSTCALL phase gate: diff the functions two runs call in a phase)
            std::string a; int v = 0; ss >> a >> v;
            ev.push_back({t, 31, static_cast<uint32_t>(std::strtoul(a.c_str(), nullptr, 16)), static_cast<uint32_t>(v), "", rel});
        } else if (cmd == "poke") {   // poke <player|cpu|0..3> <hex offset into the fighter> <int value>: write one word of a fighter (finding which stat a number on the HUD comes from)
            std::string who = "player", off; long v = 0; ss >> who >> off >> v;
            const size_t via = off.find('>');   // 52C>8: offset 8 of what the pointer at +0x52C points to
            const uint32_t at = static_cast<uint32_t>(std::strtoul(off.c_str(), nullptr, 16)), in = via == std::string::npos ? 0u : static_cast<uint32_t>(std::strtoul(off.c_str() + via + 1, nullptr, 16));
            ev.push_back({t, 15, via == std::string::npos ? at : 0x80000000u | at << 16 | in, static_cast<uint32_t>(v), who, rel});
        } else if (cmd == "ko") {   // ko <player|cpu|0..3>: that fighter's HP (status +0xC) to 0, so the referee ends the battle
            std::string who = "cpu"; ss >> who;
            ev.push_back({t, 15, 0xFFFFFFFFu, 0, who, rel});
        } else if (cmd == "where") {   // where: log both fighters' body root x y z ([TEST] where <i> x y z; the face-shot harness aims the debug camera from it)
            ev.push_back({t, 41, 0, 0, "", rel});
        } else if (cmd == "place" || cmd == "home") {   // place <metres>: the player stands that far from the dummy (on the line they were on), at once
            double d = 4; ss >> d;                       // home <metres> [x z [y]]: the same, the dummy at stage point x,z, both at height y (default: where it stood at the
            std::string xz;                              // first place / home), both fighters turned to face each other (a trial's fixed start)
            if (cmd == "home") { double x, z, y; if (ss >> x >> z) { xz = std::to_string(x) + " " + std::to_string(z); if (ss >> y) xz += " " + std::to_string(y); } }
            ev.push_back({t, 12, static_cast<uint32_t>(d * 100.0 + 0.5), cmd == "home" ? 1u : 0u, xz, rel});
        } else if (cmd == "set" || cmd == "tap") {
            std::string b; ss >> b;
            const uint32_t m = parse_buttons(b);
            if (cmd == "tap") {
                double d = 100; ss >> d;
                ev.push_back({t, 0, m, 0x8080, ""});
                ev.push_back({t + d, 0, 0, 0x8080, "tap"});   // 'tap' release keeps the stick: marked by text
            } else {
                unsigned ax = 128, ay = 128; ss >> ax >> ay;
                ev.push_back({t, 0, m, (ay & 255u) << 8 | (ax & 255u), "set"});
            }
        } else if (cmd == "analog") {
            unsigned ax = 128, ay = 128; ss >> ax >> ay;
            ev.push_back({t, 1, 0, (ay & 255u) << 8 | (ax & 255u), ""});
        } else if (cmd == "rstick") {   // rstick <ax> <ay>: hold the right stick there (128 128 = let go); camera tests
            unsigned ax = 128, ay = 128; ss >> ax >> ay;
            ev.push_back({t, 17, 0, (ay & 255u) << 8 | (ax & 255u), ""});
        } else if (cmd == "mark") {
            std::string rest; std::getline(ss, rest);
            ev.push_back({t, 2, 0, 0, rest});
        } else if (cmd == "action") {   // action <id> [who]: start the action; who = player (default) | cpu | <slot>; id -1 lists them
            int id = -1; std::string who = "player"; ss >> id >> who;
            ev.push_back({t, 4, static_cast<uint32_t>(id), who == "cpu" ? 1u : (who == "player" ? 0u : 2u + static_cast<uint32_t>(std::atoi(who.c_str()))), ""});
        } else if (cmd == "rec") {   // rec <n> <dir>: write the next n presented frames, the whole window after the post passes (debug socket REC); with HDR live also as .f32, the float output
            unsigned n = 1; std::string dir; ss >> n >> dir;
            ev.push_back({t, 6, n, 0, dir});
        } else if (cmd == "shot") {   // shot <path>: save a screenshot (TGA) of the picture shown at this game time (renderer comparisons)
            std::string path; ss >> path;
            ev.push_back({t, 6, 0, 0, path});
        } else if (cmd == "gauge" || cmd == "assist") {   // gauge / assist <side> <0..10000>: set a side's EX (+0x18) / assist (+0x1C) gauge (side 0 / 1 = the controller table order of the HUD)
            unsigned side = 1; double v = 0; ss >> side >> v;
            ev.push_back({t, 5, side, cmd == "assist" ? 1u : 0u, std::to_string(v)});
        } else if (cmd == "exburst") {   // exburst [who]: start the EX Burst (controller FUN_08A3EB70) of a fighter without the EX gauge / trigger
            std::string who = "player"; ss >> who;
            ev.push_back({t, 7, 0, who == "cpu" ? 1u : (who == "player" ? 0u : 2u + static_cast<uint32_t>(std::atoi(who.c_str()))), ""});
        } else if (cmd == "exstate") {   // exstate <n> [who]: write the EX Mode state (actor +1924 +4); logs the state table
            unsigned n = 0; std::string who = "player"; ss >> n >> who;
            ev.push_back({t, 8, n, who == "cpu" ? 1u : (who == "player" ? 0u : 2u + static_cast<uint32_t>(std::atoi(who.c_str()))), ""});
        } else if (cmd == "padlive") ev.push_back({t, 40, 0, 0, ""});   // padlive: from here the pad is the live one (keyboard, controller, debug-socket B), not the script's
        else if (cmd == "quit") ev.push_back({t, 3, 0, 0, ""});
        else std::fprintf(stderr, "[TEST] unknown command '%s'\n", cmd.c_str());
        for (size_t i = before; i < ev.size(); i++) ev[i].rel = rel;
        if (rel) g_test_has_rel = true;
    }
}

void testdrive_load(const char* path) {
    std::ifstream in;
    std::stringstream own;   // "benchmark": the player's fighter runs about and attacks for four minutes (Settings > Graphics > Benchmark)
    const bool bench = !std::strcmp(path, "benchmark");
    if (bench) for (int t = 1500, k = 0; t < 240000; t += 1500, ++k) {
        static const char* const dir[4] = {"255 128", "30 30", "0 128", "230 30"};
        own << t << " analog " << dir[k % 4] << '\n';
        for (int i = 0; i < 3; ++i) own << t + 300 + 350 * i << " tap " << ((k + i) % 3 ? "CROSS" : k % 2 ? "SQUARE" : "CIRCLE") << " 80\n";
    } else in.open(path);
    if (!bench && !in) { std::fprintf(stderr, "[TEST] cannot read script %s\n", path); return; }
    parse_script(bench ? static_cast<std::istream&>(own) : in, g_test_events);
    // a script with relative events keeps its file order (the times only mean something after the sync before them)
    if (!g_test_has_rel) std::stable_sort(g_test_events.begin(), g_test_events.end(), [](const TestEvent& x, const TestEvent& y) { return x.t < y.t; });
    std::fprintf(stderr, "[TEST] script %s: %zu events\n", path, g_test_events.size());
}

uint32_t assist_gauge_addr(int side);
// Updates without a fighter update after which a fighter counts as gone (the fight is over).
uint64_t stale_ticks() { return g_parity ? static_cast<uint64_t>(20 * std::max(30, g_rate)) : 60u; }
bool battle_running() {
    if (overlay_id() != 1) return false;
    for (int i = 0; i < 4; i++) {
        const uint32_t a = g_fighters[i];
        if (a && ok(a) && g_tick - g_fighter_seen[i] < stale_ticks()) return true;
    }
    return false;
}
// The fight as the network code counts it (psp_netplay_frame_end): an online one lasts until its exchange ends. A summon cut-in, the pause
// menu or a KO camera stops the fighters for longer than battle_running() waits, and is no new fight.
bool net_fight() {
    static bool on = false;
    on = battle_running() || (on && overlay_id() == 1 && (dissidia_ttnet_running() || dissidia_comm_link_active()));
    return on;
}

// PSPRECOMP_TEST_GO=<file>: the clock and the scripted pad wait until this file exists (the harness creates it when the fight's HUD
// is on screen: the loading and opponent pages before it are in the battle overlay too and need real button presses).
const char* g_test_go = nullptr;
bool g_go_seen = false;
bool g_test_pad_live = false;   // script command padlive: the live pad from then on
bool test_go() {
    if (!g_test_go || g_go_seen) return true;
    static bool looked = false;   // the first look too: a file there from the start holds nothing back (fg_check.py)
    if (!looked || g_tick % 10 == 0) {
        looked = true;
        if (FILE* f = std::fopen(g_test_go, "r")) { std::fclose(f); g_go_seen = true; std::fprintf(stderr, "[TEST] go file seen (tick %llu)\n", (unsigned long long)g_tick); }
    }
    return g_go_seen;
}

// the fighter a script command means: 0 = the player's, 1 = the CPU's, 2+n = the n-th known fighter. The human's is the one whose
// controller object (actor +0x5C4) has the virtual-pad owner flag... found by looking at what [TEST] fighters prints (see below).
int fighter_char(uint32_t a) {
    const uint32_t info = r32(a + 0x2F8u);
    return ok(info) ? static_cast<int8_t>(g_ram[psp_off((info + 6u))]) : -99;
}
uint32_t test_player() {   // the fighter under test
    uint32_t first = 0;
    for (int i = 0; i < 4; i++) {
        const uint32_t a = g_fighters[i];
        if (!a || !ok(a) || g_tick - g_fighter_seen[i] > stale_ticks()) continue;
        if (!first) first = a;
        if (g_player_char >= 0 && fighter_char(a) == g_player_char) return a;
    }
    return g_player_char >= 0 ? 0u : first;
}
uint32_t test_fighter(uint32_t who) {
    uint32_t list[4]; int n = 0;
    for (int i = 0; i < 4; i++) {
        const uint32_t a = g_fighters[i];
        if (a && ok(a) && g_tick - g_fighter_seen[i] < stale_ticks()) list[n++] = a;
    }
    if (who >= 2) return static_cast<int>(who - 2) < n ? list[who - 2] : 0u;
    const uint32_t pl = test_player();
    for (int i = 0; i < n; i++) if ((list[i] == pl) == (who == 0)) return list[i];
    const uint32_t lf = who == 0 ? dissidia_player_actor() : 0u; return ok(lf) ? lf : 0u;   // the player's tag-in has another charId than the fighter under test
}
void test_describe_fighters() {
    for (int i = 0; i < 4; i++) {
        const uint32_t a = g_fighters[i];
        if (!a || !ok(a) || g_tick - g_fighter_seen[i] > stale_ticks()) continue;
        const uint32_t ctrl = r32(a + 0x5C4u), info = r32(a + 0x1108u - 0x1108u + 0x0u);
        (void)info;
        std::fprintf(stderr, "[TEST] fighter %08X char=%d ctrl=%08X vt=%08X scr=%u pos=%.2f,%.2f\n", a, fighter_char(a), ctrl, ok(ctrl) ? r32(ctrl) : 0u, r32(a + 0x540u) & 0xFFFFu, rdf(a + 0x80u), rdf(a + 0x88u));
    }
}

// once per logic update, after the frame end

// ---- Input debug (PSPRECOMP_INPUT_DEBUG=1) ---------------------------------------------------------------------------
// What the game is handed each frame: pressed buttons and the stick, drawn at the top centre and logged ("[INPUT]
// t=<play ms> down=CROSS+L stick=x,y" on every button change, plus "up" when released).
std::string button_names(uint32_t b) {
    static const struct { uint32_t m; const char* n; } k[] = {{0x4000, "CROSS"}, {0x2000, "CIRCLE"}, {0x8000, "SQUARE"}, {0x1000, "TRIANGLE"},
        {0x100, "L"}, {0x200, "R"}, {0x800, "R2"}, {0x10, "UP"}, {0x40, "DOWN"}, {0x80, "LEFT"}, {0x20, "RIGHT"}, {0x8, "START"}, {0x1, "SELECT"}};
    std::string out;
    for (const auto& e : k) if (b & e.m) { if (!out.empty()) out += "+"; out += e.n; }
    return out;
}
void input_debug_frame() {
    if (!g_input_dbg) return;
    uint32_t b = 0, a = 0x8080;
    psp_ctrl_last_sample(&b, &a);
    const uint32_t face = b & 0xFBF9u;   // buttons only: the stick has its own fields
    static uint32_t last = 0xFFFFFFFFu;
    static uint64_t presses = 0;
    static std::string shown;
    static double shown_at = -1e9;
    if (face != last) {
        const uint32_t newly = face & ~(last == 0xFFFFFFFFu ? 0u : last);
        for (uint32_t bit = 1; bit; bit <<= 1) if (newly & bit) presses++;
        std::fprintf(stderr, "[INPUT] t=%.0f %s=%s stick=%u,%u presses=%llu\n", g_play_ms, face ? "down" : "up", face ? button_names(face).c_str() : "-",
                     a & 255u, (a >> 8) & 255u, (unsigned long long)presses);
        last = face;
    }
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s  stick %u,%u  presses %llu", face ? button_names(face).c_str() : "-", a & 255u, (a >> 8) & 255u, (unsigned long long)presses);
    if (shown != buf || g_play_ms - shown_at > 100.0) { shown = buf; shown_at = g_play_ms; ge_draw_toast(buf, 400); }
}

void testdrive_frame(uint8_t* rdram, recomp_context* ctx) {
    if (!g_test_on) return;
    const bool run = battle_running() && test_go();
    if (!run) {
        if (g_gt_started) {
            std::fprintf(stderr, "[TEST] battle ended at gt=%.0f ms\n", g_gt_ms);
            g_gt_started = false;
            psp_ctrl_set_script(false, 0, 0x8080);
            if (g_record) { std::fclose(g_record); g_record = nullptr; }
        }
        return;
    }
    if (!g_gt_started) {
        g_gt_started = true; g_gt_ms = 0; g_test_next = 0; g_test_buttons = 0; g_test_analog = 0x8080; g_wait_kind = 0; g_ref_gt = 0;
        g_par_updates = 0; g_par_hits[0] = g_par_hits[1] = 0;
        if (g_parity) {   // PSPRECOMP_TEST_NO_DRAW=<mode>: nothing needs a picture once the clock runs (the harness has seen the HUD); runs go several times faster
            static const char* nd = ENV_HOT("PSPRECOMP_TEST_NO_DRAW");
            if (nd && nd[0] && nd[0] != '0') ge_draw_request_no_raster(std::atoi(nd));
        }
        std::fprintf(stderr, "[TEST] battle started (tick %llu)\n", (unsigned long long)g_tick);
        if (g_record_path[0]) {   // one file per fight: <file>, <file>.2, <file>.3 ...
            static int fights = 0;
            fights++;
            char path[600];
            if (fights == 1) std::snprintf(path, sizeof path, "%s", g_record_path); else std::snprintf(path, sizeof path, "%s.%d", g_record_path, fights);
            if (g_record) std::fclose(g_record);
            g_record = std::fopen(path, "w");
            if (g_record) std::fprintf(g_record, "# recorded pad input, game-time ms (PSPRECOMP_TEST_SCRIPT=this file)\n");
            g_rec_buttons = 0xFFFFFFFFu; g_rec_analog = 0;
            std::fprintf(stderr, "[TEST] recording to %s\n", path);
        }
    } else {
        g_gt_ms += g_logic_step * (1000.0 / 60.0);
        g_par_updates++;
    }
    const bool lattice = !g_parity || (l30_active() ? g_logic_step > 0.0f : g_par_updates % static_cast<uint64_t>(std::max(1, g_rate / 30)) == 0);   // a 30 Hz frame boundary (every update below 60 fps; the gameplay frames in 30 Hz logic mode)
    if (g_record) {
        uint32_t b, a; psp_ctrl_last_sample(&b, &a);
        if (b != g_rec_buttons || a != g_rec_analog) {
            std::fprintf(g_record, "%.0f set 0x%X %u %u\n", g_gt_ms, b, a & 255u, (a >> 8) & 255u);
            std::fflush(g_record);
            g_rec_buttons = b; g_rec_analog = a;
        }
    }
    static bool described = false;
    if (!g_gt_started) described = false;
    if (!described && g_gt_ms >= 1000) { described = true; test_describe_fighters(); }
    if (g_test_freeze_cpu || g_test_ai_off) {   // the dummy keeps the HP it started with (actor +0x10B0): a hit never ends the fight
        static uint32_t keep_actor = 0, keep_hp = 0;
        for (int i = 0; i < 4; i++) {
            const uint32_t a = g_fighters[i];
            if (!a || !ok(a) || g_tick - g_fighter_seen[i] > stale_ticks() || a == test_player()) continue;
            if (a != keep_actor || !g_gt_started || g_gt_ms < 34) { keep_actor = a; keep_hp = r32(a + 0x10B0u); }
            else if (keep_hp) w32(a + 0x10B0u, g_test_ai_off ? 100000000u : keep_hp);   // AI-off dummies get a huge pool: once broken, hits do HP damage and the KO check runs inside the update, before this write
            if (g_test_ai_off) {   // the CPU's virtual pad (brain actor+0x5C4, pad brain+0x53C: +4 state, +8 pending, +12 previous) keeps what the brain held when it
                                  // stopped (its setters are blocked): a CPU caught mid-dash at the start dashed for the whole run. Nothing stays held.
                const uint32_t brain = r32(a + 0x5C4u);
                if (ok(brain)) for (uint32_t o : {4u, 8u, 12u}) w32(brain + 0x53Cu + o, 0u);
            }
            if (g_parity || g_test_ai_off) {   // +0x10B0 is only the maximum: the live HP is the status block's (actor+0x52C: +0x8 HP damage taken, +0xC HP; docs/tag-team.md). No damage
                                                // piles up (the Jecht combo sweep's HP finishers KO'd the dummy after ~10 min of game time: every later trial timed out)
                const uint32_t st = r32(a + 0x52Cu);
                if (ok(st)) w32(st + 0x8u, 0u);
            }
        }
    }
    // the player's action (script id): every change is logged, and sync / waitidle watch it
    static uint32_t prev_scr = 0xFFFFu;
    uint32_t cur_scr = 0xFFFFu;
    if (const uint32_t pa = test_player(); pa && ok(pa)) cur_scr = r32(pa + 0x540u) & 0xFFFFu;
    if (!g_gt_started) prev_scr = 0xFFFFu;
    else if (cur_scr != prev_scr) {
        const uint32_t da = test_fighter(1), pa2 = test_player();   // HP / bravery words of the player and the dummy (offsets 0x10A8..0x10B8)
        std::fprintf(stderr, "[TEST] gt=%.0f scr %d -> %d  me %d %d %d %d %d  dummy %d %d %d %d %d\n", g_gt_ms, prev_scr == 0xFFFFu ? -1 : static_cast<int>(prev_scr), cur_scr == 0xFFFFu ? -1 : static_cast<int>(cur_scr),
                     (int)r32(pa2 + 0x10A8u), (int)r32(pa2 + 0x10ACu), (int)r32(pa2 + 0x10B0u), (int)r32(pa2 + 0x10B4u), (int)r32(pa2 + 0x10B8u),
                     (int)r32(da + 0x10A8u), (int)r32(da + 0x10ACu), (int)r32(da + 0x10B0u), (int)r32(da + 0x10B4u), (int)r32(da + 0x10B8u));
        prev_scr = cur_scr;
        if (ENV_HOT("PSPRECOMP_TEST_DUMP")) {   // raw words 0x1000..0x1400 of the player and the dummy: finds the HP / bravery fields by what changes on a hit
            for (int w = 0; w < 2; w++) {
                const uint32_t a = w ? test_fighter(1) : test_player();
                std::fprintf(stderr, "[TESTDUMP] gt=%.0f %s", g_gt_ms, w ? "dummy" : "me");
                static uint32_t lo = 0x1000, hi = 0x1400;
                static bool rd = false;
                if (!rd) { rd = true; if (const char* r = ENV_HOT("PSPRECOMP_TEST_DUMP_RANGE")) std::sscanf(r, "%x,%x", &lo, &hi); }
                for (uint32_t o = lo; o < hi; o += 4) std::fprintf(stderr, " %X", r32(a + o));
                std::fprintf(stderr, "\n");
                if (w == 1) {   // the info block the actor points to (+0x2F8) and the one it points to in turn (info +0 ...), 0x600 bytes each
                    for (uint32_t po : {0x2F8u, 0x2FCu, 0x300u, 0x304u}) {
                        const uint32_t q = r32(a + po);
                        if (!ok(q)) continue;
                        std::fprintf(stderr, "[TESTDUMP] gt=%.0f info%X", g_gt_ms, po);
                        for (uint32_t o = 0; o < 0x600; o += 4) std::fprintf(stderr, " %X", r32(q + o));
                        std::fprintf(stderr, "\n");
                    }
                }
            }
        }
    }
    if (g_test_events.empty()) return;
    for (;;) {
        if (g_wait_kind) {
            bool dummy_neutral = true;   // waitidle also waits for the CPU fighter to be out of its hit reactions (motion ids 1 / 2 are its standing idle): a hit on a dummy that is still recovering does not connect, so no chain
        if (g_wait_kind == 11) if (const uint32_t da = test_fighter(1)) { const int dc = static_cast<int16_t>(r32(da + 0x180u) & 0xFFFFu); dummy_neutral = dc == 1 || dc == 2; }
        const bool done = g_wait_kind == 10 ? (g_wait_target >= 0 ? static_cast<int>(cur_scr) == g_wait_target : cur_scr != g_wait_scr) : (cur_scr == 0xFFFFu && dummy_neutral);
            const bool late = g_gt_ms - g_wait_since > g_wait_timeout;
            if (!done && !late) break;
            if (!lattice) break;   // parity runs: the wait ends on the next 30 Hz frame boundary, the same game moment at every rate
            std::fprintf(stderr, "[TEST] gt=%.0f %s %s (scr %d)\n", g_gt_ms, g_wait_kind == 10 ? "sync" : "waitidle", done ? "done" : "TIMEOUT", cur_scr == 0xFFFFu ? -1 : static_cast<int>(cur_scr));
            g_ref_gt = g_parity ? std::round(g_gt_ms * 0.03) / 0.03 : g_gt_ms;   // (on the lattice: k x 33.3 ms without the rounding error of the sum)
            g_wait_kind = 0;
        }
        if (g_test_next >= g_test_events.size()) break;
        const TestEvent& e = g_test_events[g_test_next];
        const double delay = (e.kind == 0 || e.kind == 1) && g_rate > 30 ? g_par_input_delay : 0.0;   // pad input only
        if (g_gt_ms + (g_parity ? 0.01 : 0.0) < (e.rel ? g_ref_gt + e.t : e.t) + delay) break;
        g_test_next++;
        if (e.kind == 13) {   // batch: wait for the file, then splice its events in here
            if (FILE* f = std::fopen(e.text.c_str(), "r")) {
                std::fclose(f);
                std::ifstream in(e.text);
                std::vector<TestEvent> more;
                parse_script(in, more);
                std::remove(e.text.c_str());
                std::fprintf(stderr, "[TEST] gt=%.0f batch %s: %zu events\n", g_gt_ms, e.text.c_str(), more.size());
                g_test_events.insert(g_test_events.begin() + g_test_next, more.begin(), more.end());
            } else { g_test_next--; break; }   // not yet: look again next update
            continue;
        }
        if (e.kind == 14) {   // scan: see the `scan` command. Followed at once: 32-bit int, 16-bit halves, float; the baseline is only stored, the first comparison builds the candidate lists
            static std::vector<uint32_t> prev32, cand[3];   // previous snapshot of user RAM (0x08800000..0x0A000000), candidate indexes per encoding (32-bit words, 16-bit halves, floats)
            static bool have = false;
            const uint32_t base = 0x08800000u, words = (0x0A000000u - 0x08800000u) / 4;
            std::vector<uint32_t> now(words);
            std::memcpy(now.data(), g_ram + psp_off(base), words * 4ull);
            const double mx = std::atof(e.text.c_str());
            auto val = [](const std::vector<uint32_t>& m, uint32_t i, int enc) -> double {
                if (enc == 0) return static_cast<double>(static_cast<int32_t>(m[i]));
                if (enc == 1) return static_cast<double>(static_cast<uint16_t>((m[i >> 1] >> ((i & 1) * 16)) & 0xFFFFu));
                float f; std::memcpy(&f, &m[i], 4); return f;
            };
            const uint32_t counts[3] = {words, words * 2, words};
            for (int enc = 0; enc < 3; enc++) {
                std::vector<uint32_t> next;
                auto test = [&](uint32_t i) {
                    const double d = val(prev32, i, enc) - val(now, i, enc), nv = val(now, i, enc);
                    if (d >= e.a && d <= e.b && nv >= 0 && nv <= mx) next.push_back(i);
                };
                if (have) { if (cand[enc].empty() && !g_scan_seeded) { for (uint32_t i = 0; i < counts[enc]; i++) test(i); } else for (uint32_t i : cand[enc]) test(i); }
                if (have) cand[enc].swap(next);
                std::fprintf(stderr, "[TEST] gt=%.0f scan enc%d: %zu candidates\n", g_gt_ms, enc, have ? cand[enc].size() : size_t(0));
                if (have && cand[enc].size() <= 30) for (uint32_t i : cand[enc]) std::fprintf(stderr, "[TEST]   scan enc%d %08X = %g (was %g)\n", enc, base + i * (enc == 1 ? 2 : 4), val(now, i, enc), val(prev32, i, enc));
            }
            if (have) g_scan_seeded = true;
            prev32.swap(now); have = true;
            continue;
        }
        if (e.kind == 10 || e.kind == 11) {
            g_wait_kind = e.kind; g_wait_scr = cur_scr; g_wait_since = g_gt_ms; g_wait_timeout = e.b; g_wait_target = static_cast<int>(e.a);
            continue;
        }
        if (e.kind == 16) { psp_fx_lights_set(e.a != 0); continue; }
        if (e.kind == 31) { gw_b(g_ram, psp_off(e.a)) = static_cast<uint8_t>(e.b); continue; }
        if (e.kind == 32) { dissidia_training_set_opt(static_cast<int>(e.a), static_cast<int>(e.b)); continue; }   // train <row> <value>: what the Training options panel does (test aid)
        if (e.kind == 17) {   // rstick: the debug socket's right-stick injection, held until the next rstick
            g_injected_ranalog.store(e.b, std::memory_order_relaxed);
            g_injected_ranalog_deadline_ms.store(e.b == 0x8080u ? 0 : INT64_MAX, std::memory_order_relaxed);
            continue;
        }
        if (e.kind == 30) { psp_vsync_set(int(e.a)); continue; }
        if (e.kind == 41) {
            for (uint32_t i = 0; i < 2; i++) if (const uint32_t a = i ? test_fighter(1) : test_player())
                std::fprintf(stderr, "[TEST] where %u %.4f %.4f %.4f\n", i, rdf(a + 0x110u), rdf(a + 0x114u), rdf(a + 0x118u));
            continue;
        }
        if (e.kind == 40) { g_test_pad_live = true; std::fprintf(stderr, "[TEST] gt=%.0f pad is live from here\n", g_gt_ms); continue; }
        if (e.kind == 15) {
            const uint32_t a = (e.text.size() > 2 && e.text[0] == '0' && e.text[1] == 'x') ? static_cast<uint32_t>(std::strtoul(e.text.c_str(), nullptr, 16)) : test_fighter(e.text == "cpu" ? 1u : (!e.text.empty() && std::isdigit(static_cast<unsigned char>(e.text[0])) ? 2u + static_cast<uint32_t>(std::atoi(e.text.c_str())) : 0u));   // (a slot number too: poke 2 D60 1 = the third fighter seen)
            if (a && e.a == 0xFFFFFFFFu) { if (const uint32_t st = r32(a + 0x52Cu); ok(st)) { w32(st + 0xCu, 0); std::fprintf(stderr, "[TEST] gt=%.0f ko %s\n", g_gt_ms, e.text.c_str()); } }
            const uint32_t to = !a || e.a == 0xFFFFFFFFu ? 0u : e.a & 0x80000000u ? r32(a + (e.a >> 16 & 0x7FFFu)) + (e.a & 0xFFFFu) : a + e.a;
            if (to >= 0x08800000u) { w32(to, e.b); std::fprintf(stderr, "[TEST] gt=%.0f poke %s +%X = %d\n", g_gt_ms, e.text.c_str(), e.a, static_cast<int>(e.b)); }
            continue;
        }
        if (e.kind == 12) {   // place: both fighters back at their start spot (the dummy where it stood at the first `place`, the player <m> metres from it on the x axis);
                             // every hit pushes the dummy on, 42 m after 18 trials and out of the arena. x/z of the body root and its copies (+0x30/+0x38, +0x80/+0x88, +0x100/+0x108, +0x110/+0x118)
            static bool have_home = false;
            static float hx = 0, hz = 0;
            const uint32_t me = test_player(), dm = test_fighter(1);
            if (me && dm) {
                float hy = 0; bool have_y = false;
                if (!e.text.empty()) { have_y = std::sscanf(e.text.c_str(), "%f %f %f", &hx, &hz, &hy) == 3; have_home = true; }
                if (!have_home) { hx = rdf(dm + 0x110u); hz = rdf(dm + 0x118u); have_home = true; }
                auto put = [](uint32_t a, float x, float z) {
                    for (uint32_t o : {0x30u, 0x80u, 0x100u, 0x110u}) { uint32_t u; std::memcpy(&u, &x, 4); w32(a + o, u); }
                    for (uint32_t o : {0x38u, 0x88u, 0x108u, 0x118u}) { uint32_t u; std::memcpy(&u, &z, 4); w32(a + o, u); }
                };
                const float d = e.a / 100.0f;
                put(dm, hx, hz);
                put(me, hx - d, hz);
                if (have_y) for (uint32_t a : {me, dm}) for (uint32_t o : {0x34u, 0x84u, 0x104u, 0x114u}) wrf(a + o, hy);
                if (e.b == 1) {   // home: both fighters' status blocks (actor+0x52C, 0x80 bytes: +0x8 HP damage, +0xC HP, +0x14 bravery <initial><current>, break
                    // state ...) as at the first home, so a trial does not inherit a break, a big bravery or HP damage from the one before (with only HP and
                    // bravery put back, the same HP attack did 465 or 1254 damage in two 30 fps runs)
                    static uint8_t first[2][0x80];
                    static bool have_stats = false;
                    for (int w = 0; w < 2; w++) {
                        const uint32_t st = r32((w ? dm : me) + 0x52Cu);
                        if (!ok(st)) continue;
                        uint8_t* p = g_ram + psp_off(st);
                        if (!have_stats) std::memcpy(first[w], p, sizeof first[w]); else std::memcpy(p, first[w], sizeof first[w]);
                        // +0x14 holds <initial bravery u16 hi><current u16 lo>. The first home's snapshot catches
                        // whatever the current bravery was then, which would offset HP damage over a whole run, so
                        // every trial starts with the initial bravery.
                        const uint32_t bv = r32(st + 0x14u);
                        w32(st + 0x14u, (bv & 0xFFFF0000u) | (bv >> 16));
                    }
                    have_stats = true;
                    if (const uint32_t st = r32(me + 0x52Cu); ok(st))   // what every trial starts with (bravery = +0x14)
                        std::fprintf(stderr, "[TEST] gt=%.0f home status me %d %d %d %d %d %d %d %d\n", g_gt_ms, (int)r32(st), (int)r32(st + 4u), (int)r32(st + 8u),
                                     (int)r32(st + 0xCu), (int)r32(st + 0x10u), (int)r32(st + 0x14u), (int)r32(st + 0x18u), (int)r32(st + 0x1Cu));
                    // face each other (FUN_08835BA4(actor, &dir): yaw from the direction's x / z)
                    static FuncPtr turn = psp_dispatch_probe_lookup(0x08835BA4u);
                    if (!g_par_scratch) g_par_scratch = psp_kmem_bump_alloc_named(16, "TEST_FACE_VEC");
                    if (turn && g_par_scratch) {
                        const recomp_context keep = *ctx;
                        for (int w = 0; w < 2; w++) {
                            wrf(g_par_scratch, w ? -1.0f : 1.0f); wrf(g_par_scratch + 4u, 0.0f); wrf(g_par_scratch + 8u, 0.0f);   // the player looks along +x (at the dummy), the dummy along -x
                            recomp_context c = *ctx;
                            c.r[4] = static_cast<int32_t>(w ? dm : me); c.r[5] = static_cast<int32_t>(g_par_scratch);
                            turn(rdram, &c);
                        }
                        *ctx = keep;
                    }
                    for (uint32_t a : {me, dm}) for (uint32_t o : {0xE0u, 0xE4u, 0xE8u}) wrf(a + o, 0.0f);   // no velocity left over from the last trial
                }
                std::fprintf(stderr, "[TEST] gt=%.0f %s: dummy at %.2f,%.2f, player %.2f m away\n", g_gt_ms, e.b == 1 ? "home" : "place", hx, hz, d);
            }
        }
        else if (e.kind == 0) { g_test_buttons = e.a; if (e.text == "set") g_test_analog = e.b; }
        else if (e.kind == 1) g_test_analog = e.b;
        else if (e.kind == 2) {
            std::fprintf(stderr, "[TEST] gt=%.0f mark%s\n", g_gt_ms, e.text.c_str());
            if (e.text.find("summon") != std::string::npos) {   // test aid: "<ms> mark summon": the player's fighter gets the summon request bit (0x10 of +0x5B3, as R + Circle sets it); the retail step may still refuse (no gauge / stone)
                const uint32_t who = e.text.find("cpu") != std::string::npos;   // "mark summon 28 cpu": the opponent's
                const uint32_t a = test_fighter(who);
                int stone = -1; std::sscanf(e.text.c_str() + e.text.find("summon"), "summon %d", &stone);   // "mark summon 28": with this summonstone (28 = Asura)
                const uint32_t bs = r32(0x089D6A10u);
                if (stone >= 0 && ok(bs)) for (uint32_t o = 20; o <= 24; o += 4) { const uint32_t v = uint32_t(stone); std::memcpy(g_ram + psp_off(bs + 0x754u + 40u * who + o), &v, 4); }
                if (a && ok(a)) { gw_b(g_ram, psp_off((a + 0x5B3u))) |= 0x10u; std::fprintf(stderr, "[TEST] gt=%.0f summon requested on %08X\n", g_gt_ms, a); }
            }
        }
        else if (e.kind == 4) {
            const uint32_t a = test_fighter(e.b);
            const float keep_step = rdf(FRAME_STEP);
            if (l30_active()) wrf(FRAME_STEP, 2.0f);   // 30 Hz logic: the move starts with the gameplay step, as one started inside a gameplay update
            const int r = a ? dissidia_test_action(rdram, ctx, a, static_cast<int>(e.a)) : -2;
            if (l30_active()) wrf(FRAME_STEP, keep_step);
            std::fprintf(stderr, "[TEST] gt=%.0f action %d on %08X (%s): %s\n", g_gt_ms, static_cast<int>(e.a), a, e.b == 1 ? "cpu" : "player",
                         r == 1 ? "started" : r == 0 ? "NOT started" : r == -1 ? "no such record" : "no such fighter");
        }
        else if (e.kind == 6 && e.a) ge_draw_record_frames(int(e.a), e.text.c_str());
        else if (e.kind == 6) { const bool ok = ge_draw_capture_screenshot(e.text.c_str(), 10000); std::fprintf(stderr, "[TEST] gt=%.0f shot %s: %s\n", g_gt_ms, e.text.c_str(), ok ? "saved" : "FAILED"); }
        else if (e.kind == 5) {
            const uint32_t ga = assist_gauge_addr(static_cast<int>(e.a));
            if (ga) wrf(ga + 4u * e.b, static_cast<float>(std::atof(e.text.c_str())));
            std::fprintf(stderr, "[TEST] gt=%.0f %s side %u = %s (%s)\n", g_gt_ms, e.b ? "assist" : "gauge", e.a, e.text.c_str(), ga ? "set" : "no gauge");
        }
        else if (e.kind == 8) {
            const uint32_t a = test_fighter(e.b);
            if (a && ok(a)) {
                for (int i = 0; i < 7; i++) std::fprintf(stderr, "[TEST] ex state table %d -> %08X\n", i + 1, r32(0x08ACBBA8u + 4u * i));
                std::fprintf(stderr, "[TEST] gt=%.0f EX obj %08X state %u -> %u\n", g_gt_ms, a + 1924u, r32(a + 1928u), e.a);
                w32(a + 1928u, e.a);
            }
        }
        else if (e.kind == 7) {
            const uint32_t a = test_fighter(e.b);
            FuncPtr start = dissidia_ovl_battle_lookup(0x08A3EB70u);
            const uint32_t ctl = r32(0x08A405E0u);   // the EX Burst controller object (global, the caller in FUN_08ACB208 reads it at 0x08A40000 + 1504)
            bool started = false;
            if (a && start && ok(ctl)) {
                const recomp_context after = *ctx;
                const uint32_t info = r32(a + 1348u) + 288u;   // the caller's own query: the foe, through the actor's vtable-like entry
                static recomp_context c;   // static: the hooks the burst's start runs keep a pointer to it (tagteam.cpp g_ctx)
                c = *ctx;
                c.r[4] = static_cast<int32_t>(a + static_cast<uint32_t>(static_cast<int16_t>(r32(info) & 0xFFFFu)));
                FuncPtr getter = ok(info) ? (dissidia_ovl_battle_lookup(r32(info + 4u)) ? dissidia_ovl_battle_lookup(r32(info + 4u)) : psp_dispatch_probe_lookup(r32(info + 4u))) : nullptr;
                if (getter) getter(rdram, &c);
                const uint32_t foe = getter ? static_cast<uint32_t>(c.r[2]) : 0u;
                // on the game's own context, as in play: hooks on this path keep the pointer (chase_end_hook), one to a local would dangle
                // FUN_08ACB208 stops the voice lines and frees their buffers first (FUN_08B0DDC8): without it the burst's background overruns the stage collision and the game hangs
                if (FuncPtr quiet = dissidia_ovl_battle_lookup(0x08B0DDC8u)) { ctx->r[4] = static_cast<int32_t>(r32(0x08B11E28u)); ctx->r[5] = 0; quiet(rdram, ctx); }
                ctx->r[4] = static_cast<int32_t>(ctl); ctx->r[5] = static_cast<int32_t>(a); ctx->r[6] = static_cast<int32_t>(foe);
                start(rdram, ctx);
                *ctx = after;
                started = true;
            }
            std::fprintf(stderr, "[TEST] gt=%.0f exburst on %08X: %s\n", g_gt_ms, a, started ? "started" : "NOT started");
        }
        else if (e.kind == 3) { std::fprintf(stderr, "[TEST] quit at gt=%.0f ms\n", g_gt_ms); g_should_exit.store(true); }
    }
    {   static const bool padfree = ENV_HOT("PSPRECOMP_TEST_PADFREE") != nullptr;   // test aid: the script's events (shots, quit, ...) run, but the pad is left to the debug socket / host (wall-clock presses)
        if (!padfree) psp_ctrl_set_script(!g_test_pad_live, g_test_buttons, g_test_analog); }
    if (g_parity) {   // a sample every update (fps_parity.py compares on the 30 Hz lattice and aligns paths by whole updates): both fighters at this game moment
        const uint32_t pa = test_player(), da = test_fighter(1);
        char buf[512]; int n = std::snprintf(buf, sizeof buf, "[PAR] %.2f%s", g_gt_ms, lattice ? "" : "~");
        for (uint32_t a : {pa, da}) {
            if (!a || !ok(a)) { n += std::snprintf(buf + n, sizeof buf - n, " | -"); continue; }
            n += std::snprintf(buf + n, sizeof buf - n, " | %d %d %.4f %.3f %.3f %.3f %.3f %.3f", static_cast<int>(static_cast<int16_t>(r32(a + 0x540u) & 0xFFFFu)),
                               static_cast<int>(static_cast<int16_t>(r32(a + 0x180u) & 0xFFFFu)), rdf(a + 0x1A8u), rdf(a + 0x110u), rdf(a + 0x114u), rdf(a + 0x118u), rdf(a + 0x90u), rdf(a + 0x98u));
        }
        std::fprintf(stderr, "%s | %u %u\n", buf, g_par_hits[0], g_par_hits[1]);
    }
}

// Parity runs: every hit a fighter takes. FUN_0883A150(a0 = defender, a1 = the 64-byte hit record: +0x20 attacker, +0x28 flags, +0x30 atkp record
// (+0 id), +0x34 reaction, +0x38 HP damage); see docs/archive/hit-reaction.
FuncPtr g_orig_take_hit = nullptr;
void take_hit_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t def = static_cast<uint32_t>(ctx->r[4]), rec = static_cast<uint32_t>(ctx->r[5]);
    if (g_parity && g_gt_started && ok(def) && ok(rec)) {
        const uint32_t pa = test_player();
        const int who = def == pa ? 0 : 1;
        if (def == pa || def == test_fighter(1)) {
            g_par_hits[who]++;
            const uint32_t atkp = r32(rec + 0x30u), att = r32(rec + 0x20u);
            std::fprintf(stderr, "[PARHIT] %.0f %s atkp=%d react=%u flags=%X dmg=%d by=%s\n", g_gt_ms, who ? "dummy" : "player",
                         ok(atkp) ? static_cast<int>(static_cast<int16_t>(r32(atkp) & 0xFFFFu)) : -1, static_cast<unsigned>(g_ram[psp_off((rec + 0x34u))]),
                         r32(rec + 0x28u), static_cast<int>(r32(rec + 0x38u)), att == pa ? "player" : (ok(att) && g_ram[psp_off((att + 0x542u))] != 0 ? "object" : "other"));
        }
    }
    g_orig_take_hit(rdram, ctx);
}

// ---- Debug menu: Jecht combo timing helper ------------------------------------------------------------------------------------------
// Reads the game's own timing rule: the chain check FUN_08AB81E0(table, actor, &requested action id) walks groups of
// 8-byte elements {s16 action id, s16 start, s16 end, ...}. Element j is reachable from action (the u16 behind actor
// +0x101C) j-1 while start <= motion time (actor +0x1A8) and (end < 0 or time < end). Jecht's timed steps are the
// bounded ones; an opening window flashes the edge green.
//   a press while a bounded element is open                 -> GOOD;  before its start -> TOO EARLY;  after its end -> TOO LATE
// The verdict of a press is taken inside the chain check itself (the motion time and window of the element it tested),
// so it is exactly what the game compared. Works for every Jecht move incl. the air ones.
constexpr int JECHT_CHAR = 20;
constexpr uint32_t CMB_BUTTONS = 0x2000u | 0x8000u;   // Circle (Brave), Square (HP): the attack buttons (Triangle is the dash with R, Cross the dodge with R)
FuncPtr g_orig_chain_check = nullptr;
uint32_t g_chain_table = 0;               // chain table pointer (a0), cached from the last call
struct CmbVerdict { uint64_t tick = ~0ull; int kind = 0; int start = 0, end = 0; float mt = 0; uint32_t id = 0; };   // kind 1 GOOD, 2 EARLY, 3 LATE
CmbVerdict g_cmb_verdict;                 // best verdict of the update (GOOD beats the others)
struct CmbElem { uint32_t id; int start, end; };
int16_t rs16(uint32_t a) { int16_t v; std::memcpy(&v, g_ram + psp_off(a), 2); return v; }
// elements reachable from action `cur` in the table: calls f(next id, start, end)
template <class F> void chain_next(uint32_t table, uint32_t cur, F f) {
    const uint32_t base = r32(table);
    if (!ok(base)) return;
    const int groups = rs16(base + 2);
    for (int g = 0; g < groups && g < 256; g++) {
        if (!(r32(table + 36u + 4u * static_cast<uint32_t>(g >> 5)) & (1u << (g & 31)))) continue;   // group enabled for this fighter
        const uint32_t grp = base + r32(base + 4u + 4u * static_cast<uint32_t>(g));
        if (!ok(grp)) continue;
        const int count = rs16(grp + 2);
        for (int j = 1; j < count && j < 64; j++) {
            const uint32_t prev = grp + 8u + 8u * static_cast<uint32_t>(j - 1), el = prev + 8u;
            if (rs16(el) == -1) break;
            if (static_cast<uint16_t>(rs16(prev)) == cur) f(static_cast<uint32_t>(static_cast<uint16_t>(rs16(el))), static_cast<int>(rs16(el + 2)), static_cast<int>(rs16(el + 4)));
        }
    }
}
bool in_action(uint32_t a) { const uint32_t scr = r32(a + 0x540u) & 0xFFFFu; return scr >= 10000u && scr < 10200u; }   // in one of Jecht's own attack moves (the dodge, dash, guard... have timeline windows of their own and other script ids)   // the fighter is in an action (the "current action" fields keep the last move once it is over)
bool human_jecht(uint32_t a) {
    if (!a || !ok(a) || fighter_char(a) != JECHT_CHAR) return false;
    const uint32_t brain = r32(a + 0x5C4u);
    return ok(brain) && static_cast<int32_t>(r32(brain + 0x54u)) != 0;   // CPU brains have +0x54 == 0 (see cpu_tick_noai_hook)
}
// 30 Hz input grid for Jecht (see the g_jecht_grid comment at the top): the Circle / Square the game is handed change only on every P-th update (the
// grid: g_tick % P == 0), and a tap that came and went between two grid updates is latched, so it is seen once, as a 33 ms PSP frame would show it.
// Only while the human player is Jecht; the other buttons and the stick pass through.
constexpr uint32_t GRID_MASK = 0x2000u | 0x8000u;
}  // namespace
uint32_t dissidia_lock_pad(int player, uint32_t raw);   // lockhold.cpp
uint32_t dissidia_walk_filter(uint32_t buttons);   // direct_battle.cpp
uint32_t dissidia_tagteam_solo_buttons(uint32_t buttons);   // tagteam.cpp: the offline Free-for-all's tag-in menu
uint32_t dissidia_tagteam_pad(uint32_t raw);        // tagteam.cpp: the tag swap button
uint32_t dissidia_tagteam_menu_pad(uint32_t raw);   // tagteam_menu.cpp: the CPU settings dialog takes the pad while it is open
uint32_t dissidia_training_pad(uint32_t raw);   // training.cpp: Training mode's options panel takes the pad while it is open
bool dissidia_training_ai_skip(uint32_t brain);
void dissidia_training_frame_end(uint8_t* rdram, recomp_context* ctx, const uint32_t f[4], int idle, float age);
void dissidia_rumble_frame(uint8_t* rdram, bool running, bool paused);   // rumble.cpp
void dissidia_touch_moves_frame(uint8_t* rdram, recomp_context* ctx, bool running, bool scene);   // touch_moves.cpp
int dissidia_ttnet_pause_menu(int* sel);   // tagteam_net.cpp: the online pause menu (0 closed)
void dissidia_cheats_frame(uint8_t* rdram);   // cheats.cpp
void dissidia_achievements_frame(float ticks);   // achievements.cpp
void dissidia_saveguard_frame(uint8_t* rdram);   // saveguard.cpp
void dissidia_split_burst_code(bool in);   // tagteam.cpp
void dissidia_training_overlay(bool paused_hint); bool dissidia_training_paused();
uint32_t dissidia_roster_pad(uint32_t raw); void dissidia_roster_frame(uint8_t* rdram, recomp_context* ctx);
namespace {
uint32_t pad_chain(uint32_t raw);
// The registered button filter: the lock-on buttons become their command first (lockhold.cpp); it passes the chain untouched.
uint32_t jecht_grid_filter(uint32_t raw) {
    raw = dissidia_lock_pad(0, raw);
    const uint32_t cmd = raw & 0x0F000000u;
    return pad_chain(raw & ~cmd) | cmd;
}
uint32_t pad_chain(uint32_t raw) {
    static const bool chain_log = ENV_HOT("PSPRECOMP_PADCHAIN_LOG") != nullptr;   // debug: each filter's output while a button is down
    const uint32_t r0 = raw;
    raw = dissidia_walk_filter(raw);   // direct_battle.cpp: test-only pad record / replay of the menu walk (a no-op unless asked for)
    raw = dissidia_tagteam_solo_buttons(raw);
    const uint32_t r1 = raw;
    raw = dissidia_tagteam_pad(raw);   // tagteam.cpp: takes the swap button out of the input in a tag battle
    const uint32_t r2 = raw;
    raw = dissidia_tagteam_menu_pad(raw);
    const uint32_t r3 = raw;
    raw = dissidia_training_pad(raw);
    raw = dissidia_watch_pad(raw);   // watch.cpp: the viewer's controls in a watched match
    raw = dissidia_roster_pad(raw);   // roster.cpp: L / R switch the pages of the character grid
    if (chain_log && (r0 & 0x4000u) && overlay_id() == 1) { static int n = 0; if (n++ < 200) std::fprintf(stderr, "[PADCHAIN] raw %08X walk %08X tag %08X menu %08X training+roster %08X\n", r0, r1, r2, r3, raw); }
    static uint32_t shown = 0, latched = 0;
    if (l30_active()) {   // 30 Hz logic: the pad changes only on gameplay frames (the PSP reads it once per 30 Hz frame);
        // a press that came and went between two of them is shown once (latched)
        latched |= raw & ~shown;
        if (g_l30_logic_now) { shown = raw | (latched & ~shown); latched = 0; }
        return shown;
    }
    shown = raw; latched = 0;   // not now (the pause menu ...): it goes on from the buttons as they are, not from those before the menu (a held START was let go and pressed again: the menu came back)
    static uint32_t held = 0, pend = 0;
    static uint64_t decided = ~0ull;
    bool jecht = false;
    if (g_jecht_grid && g_ticks < 2.0f && overlay_id() == 1) for (uint32_t f : g_fighters) if (f && human_jecht(f)) jecht = true;
    if (!jecht) { held = raw & GRID_MASK; pend = 0; return raw; }
    pend |= raw & GRID_MASK;
    if ((g_tick - g_grid_anchor) % static_cast<uint64_t>(grid_period()) == 0 && decided != g_tick) { decided = g_tick; held = pend; pend = 0; }
    return (raw & ~GRID_MASK) | held;
}

// The timed window of the fighter's current action `cur`: the motion-time ticks in which the chain move is the one
// played. The repeat move (the id listed with more than one window) wins where its windows overlap a chain move's, so
// those parts are cut off.
bool chain_window(uint32_t table, uint32_t cur, int* lo, int* hi) {
    CmbElem els[64];
    int n = 0;
    chain_next(table, cur, [&](uint32_t id, int st, int en) { if (en >= 0 && n < 64) els[n++] = {id, st, en}; });
    auto is_rep = [&](uint32_t id) { for (int i = 0; i < n; i++) if (els[i].id == id) for (int j = 0; j < n; j++) if (els[j].id == id && (els[j].start != els[i].start || els[j].end != els[i].end)) return true; return false; };
    int gs = 1 << 30, ge = -1;
    for (int i = 0; i < n; i++) if (!is_rep(els[i].id)) { gs = std::min(gs, els[i].start); ge = std::max(ge, els[i].end); }
    if (ge <= gs) return false;
    int first = -1, last = -1;
    for (int t = gs; t < ge; t++) {
        bool good = false, repeat = false;
        for (int i = 0; i < n; i++) if (t >= els[i].start && t < els[i].end) (is_rep(els[i].id) ? repeat : good) = true;
        if (good && !repeat) { if (first < 0) first = t; last = t; }
    }
    if (first < 0) return false;
    *lo = first; *hi = last + 1;
    return true;
}
void chain_check_hook(uint8_t* rdram, recomp_context* ctx) {
    if (const uint32_t id = overlay_id(); id == 2 || id == 3) {   // the menu / extra overlay's own code at this address
        if (const FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(CHAIN_CHECK) : dissidia_ovl_extra_lookup(CHAIN_CHECK)) f(rdram, ctx);
        return;
    }
    const uint32_t table = static_cast<uint32_t>(ctx->r[4]), actor = static_cast<uint32_t>(ctx->r[5]);
    {
        static const bool dump = ENV_HOT("PSPRECOMP_PRESS_LOG") != nullptr;
        static uint64_t dumped = ~0ull;
        if (dump && dumped != g_tick && ok(actor) && human_jecht(actor) && ok(r32(actor + 0x101Cu))) {
            dumped = g_tick;
            const uint32_t cur = static_cast<uint16_t>(rs16(r32(actor + 0x101Cu)));
            std::fprintf(stderr, "[CHAIN] gt=%.0f current action %u motion time %.1f requested %u reachable:", g_gt_ms, cur, rdf(actor + 0x1A8u), static_cast<uint16_t>(rs16(static_cast<uint32_t>(ctx->r[6]))));
            chain_next(table, cur, [&](uint32_t id, int st, int en) { std::fprintf(stderr, " %u[%d,%d)", id, st, en); });
            std::fprintf(stderr, "\n");
        }
    }
    if (combo_on() && ok(table) && ok(actor) && g_cmb_verdict.tick != g_tick && human_jecht(actor) && in_action(actor)) {   // once per update: the first candidate tested for a press, in a move (from neutral the "current action" is the last move's)
        const uint32_t cur_p = r32(actor + 0x101Cu);
        int lo = 0, hi = 0;
        if (ok(cur_p) && chain_window(table, static_cast<uint16_t>(rs16(cur_p)), &lo, &hi)) {
            const float mt = rdf(actor + 0x1A8u);
            const int kind = static_cast<float>(lo) > mt ? 2 : (static_cast<float>(hi) <= mt ? 3 : 1);
            g_cmb_verdict = CmbVerdict{g_tick, kind, lo, hi, mt, static_cast<uint32_t>(static_cast<uint16_t>(rs16(cur_p)))};
        }
    }
    g_orig_chain_check(rdram, ctx);
}
// The timed button windows that are not chain-table elements (HP finishers etc.) are timeline flags: op 0x004C holds
// +0x196 bit 0x04 (lockout range), and a command press in it latches +0x5B4 bit 2; ops 0x36 / 0x37 / 0x3A set +0x194
// bit 7, +0x195 bits 0 / 1 (the window). Three tiny gate functions answer 0 while the latch is set; their answers are
// taken as the game gave them.
struct GateSeen { uint64_t tick = ~0ull; bool open = false, lock = false, latched = false; };
GateSeen g_gate;
FuncPtr g_orig_gate_37 = nullptr, g_orig_gate_36 = nullptr, g_orig_gate_3a = nullptr;
void gate_note(uint32_t actor, uint32_t result) {
    if (!combo_on() || !ok(actor) || !human_jecht(actor)) return;
    if (g_gate.tick != g_tick) g_gate = GateSeen{g_tick, false, false, false};
    g_gate.open |= (result & 1) != 0;
    g_gate.lock = (g_ram[psp_off((actor + 0x196u))] & 4) != 0;
    g_gate.latched = (g_ram[psp_off((actor + 0x5B4u))] & 2) != 0;
}
void gate_37_hook(uint8_t* rdram, recomp_context* ctx) { const uint32_t a = static_cast<uint32_t>(ctx->r[4]); g_orig_gate_37(rdram, ctx); gate_note(a, static_cast<uint32_t>(ctx->r[2])); }
void gate_36_hook(uint8_t* rdram, recomp_context* ctx) { const uint32_t a = static_cast<uint32_t>(ctx->r[4]); g_orig_gate_36(rdram, ctx); gate_note(a, static_cast<uint32_t>(ctx->r[2])); }
void gate_3a_hook(uint8_t* rdram, recomp_context* ctx) { const uint32_t a = static_cast<uint32_t>(ctx->r[4]); g_orig_gate_3a(rdram, ctx); gate_note(a, static_cast<uint32_t>(ctx->r[2])); }
bool flag_window(uint32_t a) { return (g_ram[psp_off((a + 0x195u))] & 3) != 0 || (g_ram[psp_off((a + 0x194u))] & 0x80) != 0; }
uint32_t g_cmb_scr[4] = {0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu};
bool g_cmb_seen_win[4] = {};
bool g_cmb_flag_open[4] = {};
bool g_cmb_was_in_action[4] = {};   // the fighter was in an action at the start of the update that just ended (a press from neutral starts a move, it is not a chain press)
bool g_cmb_in_action_now[4] = {};
float g_cmb_prev_mt[4] = {}, g_cmb_mt_now[4] = {};   // motion time at the end of the previous update (= at the start of the update that just ended) / now

uint32_t g_cmb_prev_buttons = 0;
bool g_cmb_open[4] = {};
uint64_t g_cmb_open_scr[4] = {};
// once per update, before g_action_new is recomputed
void combo_frame() {
    if (!combo_on()) return;
    uint32_t buttons = 0, stick = 0;
    psp_ctrl_last_sample(&buttons, &stick);
    const uint32_t edge = (buttons & 0x300u) ? 0u : (buttons & ~g_cmb_prev_buttons & CMB_BUTTONS);   // pressed in the update that just ended; not with L / R held (dodge, dash, dodge cancel)
    g_cmb_prev_buttons = buttons;
    if (const uint32_t t0 = r32(CHAIN_TABLE_PTR); ok(t0)) g_chain_table = t0;   // the table the move picker reads (a global; the same one the chain check gets inside a move)
    for (int i = 0; i < 4; i++) { g_cmb_prev_mt[i] = g_cmb_mt_now[i]; g_cmb_was_in_action[i] = g_cmb_in_action_now[i]; }
    for (int i = 0; i < 4; i++) {
        const uint32_t a = g_fighters[i];
        if (!human_jecht(a) || !g_chain_table) { g_cmb_open[i] = false; continue; }
        {
            static const bool flog = ENV_HOT("PSPRECOMP_PRESS_LOG") != nullptr;
            static uint8_t last[4][16] = {};
            if (flog) {   // the per-update flag bytes +0x190..+0x19B, the follow-up list count (+0x1068) and the lockout latch, whenever they change or a button is pressed
                uint8_t cur[16];
                for (int k = 0; k < 12; k++) cur[k] = g_ram[psp_off((a + 0x190u + k))];
                cur[12] = static_cast<uint8_t>(r32(a + 0x1068u) & 0xFFu); cur[13] = g_ram[psp_off((a + 0x5B4u))]; cur[14] = cur[15] = 0;
                if (std::memcmp(cur, last[i], 16) != 0 || edge) {
                    std::memcpy(last[i], cur, 16);
                    std::fprintf(stderr, "[FLAGS] gt=%.0f scr=%u mt=%.1f edge=%04X b190=", g_gt_ms, r32(a + 0x540u) & 0xFFFFu, rdf(a + 0x1A8u), edge);
                    for (int k = 0; k < 12; k++) std::fprintf(stderr, "%02X", cur[k]);
                    std::fprintf(stderr, " list=%d 5B4=%02X\n", cur[12], cur[13]);
                }
            }
        }
        const uint32_t cur_p = r32(a + 0x101Cu);
        bool open = false;
        if (ok(cur_p) && in_action(a)) {   // (out of a move the "current action" and its motion time stay at the last move's, frozen inside its window)
            int lo = 0, hi = 0;
            const float mt = rdf(a + 0x1A8u);
            if (chain_window(g_chain_table, static_cast<uint16_t>(rs16(cur_p)), &lo, &hi) && static_cast<float>(lo) <= mt && mt < static_cast<float>(hi)) open = true;
        }
        const uint32_t scr_now = r32(a + 0x540u) & 0xFFFFu;
        const bool same_move = scr_now == g_cmb_scr[i] && in_action(a);   // (a press that starts the next move, or the move ending, is not a window closing)
        if (g_cmb_open[i] && !open && same_move) { ge_draw_flash(0xFF8A30, 160); static const bool lg2 = ENV_HOT("PSPRECOMP_PRESS_LOG") != nullptr; if (lg2) std::fprintf(stderr, "[COMBO] gt=%.0f window closes (motion time %.1f)\n", g_gt_ms, rdf(a + 0x1A8u)); }
        if (g_cmb_flag_open[i] && !(in_action(a) && flag_window(a)) && same_move) ge_draw_flash(0xFF8A30, 160);
        if (open && !g_cmb_open[i]) {
            ge_draw_flash(0x40FF70, 160);
            static const bool log = ENV_HOT("PSPRECOMP_PRESS_LOG") != nullptr;
            if (log) std::fprintf(stderr, "[COMBO] gt=%.0f window opens (motion time %.1f)\n", g_gt_ms, rdf(a + 0x1A8u));
        }
        g_cmb_open[i] = open;
        const uint32_t scr = r32(a + 0x540u) & 0xFFFFu;
        if (scr != g_cmb_scr[i]) { g_cmb_scr[i] = scr; g_cmb_seen_win[i] = false; g_cmb_flag_open[i] = false; }
        const bool fw = in_action(a) && flag_window(a);
        if (fw && !g_cmb_flag_open[i]) { ge_draw_flash(0x40FF70, 160); static const bool lg = ENV_HOT("PSPRECOMP_PRESS_LOG") != nullptr; if (lg) std::fprintf(stderr, "[COMBO] gt=%.0f flag window opens (motion time %.1f)\n", g_gt_ms, rdf(a + 0x1A8u)); }
        g_cmb_flag_open[i] = fw;
        if (fw) g_cmb_seen_win[i] = true;
        g_cmb_mt_now[i] = rdf(a + 0x1A8u);
        g_cmb_in_action_now[i] = in_action(a);
    }
    bool was_in_move = false;   // a press from neutral starts a move: it is not a chain press, whatever the chain check was asked
    for (int i = 0; i < 4; i++) if (human_jecht(g_fighters[i]) && g_cmb_was_in_action[i]) was_in_move = true;
    if (!was_in_move) g_cmb_verdict.kind = 0;
    bool shown = edge && g_cmb_verdict.kind && g_cmb_verdict.tick + 1 == g_tick;   // (the chain verdict is shown below)
    if (edge && !shown) {   // not a chain-table press: the flag windows (HP finishers)
        for (int i = 0; i < 4; i++) {
            if (!human_jecht(g_fighters[i]) || !g_cmb_was_in_action[i]) continue;
            int kind = 0;
            if (g_gate.tick + 1 == g_tick) kind = g_gate.open ? 1 : (g_gate.lock || g_gate.latched) ? 2 : (g_cmb_seen_win[i] ? 3 : 0);
            else if (g_cmb_seen_win[i] && !g_cmb_flag_open[i]) kind = 3;
            if (!kind) break;
            const char* msg = kind == 1 ? "GOOD" : kind == 2 ? "TOO EARLY" : "TOO LATE";
            char buf[64]; std::snprintf(buf, sizeof buf, "Jecht combo: %s", msg);
            ge_draw_toast(buf, 900, 28);
            ge_draw_flash(kind == 1 ? 0x40FF70 : 0xFF3030, 220);
            std::fprintf(stderr, "[COMBO] gt=%.0f %s (flag window; open=%d lock=%d latched=%d)\n", g_gt_ms, buf, g_gate.open, g_gate.lock, g_gate.latched);
            shown = true;
            break;
        }
    }
    if (edge & 0x2000u && !shown) {   // a Circle the chain check never saw (pressed before the move accepts any input): judged against the table with the motion time at the start of the update
        for (int i = 0; i < 4; i++) {
            const uint32_t a = g_fighters[i];
            if (!human_jecht(a) || !g_chain_table || !ok(r32(a + 0x101Cu)) || !g_cmb_was_in_action[i]) continue;
            int lo = 0, hi = 0;
            static const bool dbg = ENV_HOT("PSPRECOMP_PRESS_LOG") != nullptr;
            if (dbg) std::fprintf(stderr, "[COMBO] gt=%.0f unseen Circle: current action %u prev mt %.1f window %s\n", g_gt_ms, static_cast<uint16_t>(rs16(r32(a + 0x101Cu))), g_cmb_prev_mt[i], chain_window(g_chain_table, static_cast<uint16_t>(rs16(r32(a + 0x101Cu))), &lo, &hi) ? "found" : "none");
            if (!chain_window(g_chain_table, static_cast<uint16_t>(rs16(r32(a + 0x101Cu))), &lo, &hi)) continue;
            const float mt = g_cmb_prev_mt[i];
            if (static_cast<float>(lo) <= mt && mt < static_cast<float>(hi)) continue;   // inside the window yet unseen by the check: say nothing
            const bool early = mt < static_cast<float>(lo);
            const int ms = static_cast<int>(((early ? static_cast<float>(lo) - mt : mt - static_cast<float>(hi)) * 1000.f / 60.f) + 0.5f);
            char buf[96];
            if (ms < 8) std::snprintf(buf, sizeof buf, "Jecht combo: %s (just)", early ? "TOO EARLY" : "TOO LATE");
            else std::snprintf(buf, sizeof buf, "Jecht combo: %s (%d ms)", early ? "TOO EARLY" : "TOO LATE", ms);
            ge_draw_toast(buf, 900, 28);
            ge_draw_flash(0xFF3030, 220);
            std::fprintf(stderr, "[COMBO] gt=%.0f %s (unseen by the chain check; motion time %.1f window %d..%d)\n", g_gt_ms, buf, mt, lo, hi);
            break;
        }
    }
    if (edge && g_cmb_verdict.kind && g_cmb_verdict.tick + 1 == g_tick) {   // the verdict of the update that just ended (g_tick was advanced at the start of this frame end)
        const CmbVerdict& v = g_cmb_verdict;
        const char* msg = v.kind == 1 ? "GOOD" : v.kind == 2 ? "TOO EARLY" : "TOO LATE";
        const float ms = (v.kind == 2 ? (static_cast<float>(v.start) - v.mt) : (v.mt - static_cast<float>(v.end))) * 1000.f / 60.f;
        char buf[96];
        if (v.kind == 1) std::snprintf(buf, sizeof buf, "Jecht combo: GOOD");
        else if (ms < 8.f) std::snprintf(buf, sizeof buf, "Jecht combo: %s (just)", msg);
        else std::snprintf(buf, sizeof buf, "Jecht combo: %s (%d ms)", msg, static_cast<int>(ms + 0.5f));
        ge_draw_toast(buf, 900, 28);
        ge_draw_flash(v.kind == 1 ? 0x40FF70 : 0xFF3030, 220);
        std::fprintf(stderr, "[COMBO] gt=%.0f %s action=%u motion time %.1f window %d..%d\n", g_gt_ms, buf, v.id, v.mt, v.start, v.end);
        g_cmb_verdict.kind = 0;
    }
}

void testdrive_install() {
#ifdef __linux__
    // PSPRECOMP_ALLOW_PTRACE=1: let any process of this user attach a debugger (Yama ptrace_scope 1 only allows a parent); for
    // `gdb -p` write traces ("which function stores this guest word") on an unstripped build
    if (const char* ap = ENV_HOT("PSPRECOMP_ALLOW_PTRACE"); ap && ap[0] && ap[0] != '0') prctl(PR_SET_PTRACER, (unsigned long)-1 /* PR_SET_PTRACER_ANY */, 0, 0, 0);
#endif
    if (const char* ao = ENV_HOT("PSPRECOMP_TEST_AI_OFF"); ao && ao[0] && ao[0] != '0') g_test_ai_off = true;
    if (const char* fz = ENV_HOT("PSPRECOMP_TEST_FREEZE_CPU"); fz && fz[0] && fz[0] != '0') g_test_freeze_cpu = true;
    if (const char* pc = ENV_HOT("PSPRECOMP_TEST_PLAYER_CHAR"); pc && pc[0]) g_player_char = std::atoi(pc);
    if (const char* pp = ENV_HOT("PSPRECOMP_TEST_PARITY"); pp && pp[0] && pp[0] != '0') g_parity = true;
    if (const char* id = ENV_HOT("PSPRECOMP_TEST_INPUT_DELAY"); id && id[0]) g_par_input_delay = std::atof(id);
    if (const char* ms = ENV_HOT("PSPRECOMP_MT_SNAP"); ms && ms[0] == '1') g_mt_snap = true;
    if (const char* es = ENV_HOT("PSPRECOMP_EXACT_STEP"); es && es[0] == '0') g_exact_step = false;
    g_test_go = ENV_HOT("PSPRECOMP_TEST_GO");
    if (g_test_go && !g_test_go[0]) g_test_go = nullptr;
    const char* e = ENV_HOT("PSPRECOMP_TEST_SCRIPT");
    if (e && e[0]) { testdrive_load(e); g_test_on = true; }
    if ((e = ENV_HOT("PSPRECOMP_INPUT_RECORD")) && e[0]) {
        std::snprintf(g_record_path, sizeof g_record_path, "%s", e);   // opened at each fight's start
        g_test_on = true;
    }
}

void fighter_log_frame();
void fighter_dump_frame();

// A multiplayer group agrees on a frame rate: logged, and again when it changes or the group ends.
void note_negotiated_rate(int cap, bool own_rate) {
    static int shown = 0;
    static bool shown_own = false;
    if (cap == shown && own_rate == shown_own) return;
    shown_own = own_rate;
    int own = g_target.load(std::memory_order_relaxed);
    if (own == kUnlocked) own = 240;   // advertised as 240
    char msg[96];
    if (cap && own_rate) {
        std::snprintf(msg, sizeof msg, "Online: %d fps (everyone above 30 keeps their own rate)", own);
    } else if (cap) {
        std::snprintf(msg, sizeof msg, cap < own ? "Online: %d fps (lowest player's setting)" : "Online: %d fps (all players agree)", cap);
    } else {
        std::snprintf(msg, sizeof msg, "Online session ended: back to %d fps", own);
    }
    std::fprintf(stderr, "[FPS] negotiated frame rate %d (own setting %d)\n", cap, own);
    static const bool toast = ENV_HOT("PSPRECOMP_FPS_TOAST") && ENV_HOT("PSPRECOMP_FPS_TOAST")[0] == '1';
    if (toast && !psp_net_notice_showing()) ge_draw_toast(msg, 5000);   // a network warning (why the session ended) stays on screen
    shown = cap;
}


// The root task FUN_08864DD8 copies the frame timer's step to the global step (0x089D5EAC, what actors move by) near
// the end of a frame, so it is used by the NEXT frame, while battle code also reads the timer's step (+0x18) for the
// current one. With varying steps the two would differ, so while this task runs the timer shows the next frame's step.
FuncPtr g_orig_global_step = nullptr;
// 30 Hz logic: is the next frame a gameplay frame? Decided once per frame. Paced by the clock (play): one is due every
// 33.3 ms of real time, and the frames between are blended by elapsed time (g_l30_next_phase). Paced by frame count
// (tests, PSPRECOMP_L30_PACE=frames): every rate/30-th frame.
uint64_t g_l30_dec_frame = ~0ull;
bool g_l30_next_logic = true;
float g_l30_next_phase = 0.0f;
double g_l30_next_t_ms = 0;   // the clock value that phase was computed from
double g_l30_due_ms = 0, g_l30_last_ms = 0;   // when the next gameplay frame is due / the last one was (real time, ms)
double g_l30_end_ms = 0;                      // when the last frame ended (frame_end_hook, after the frame's wait: a steady point)
bool g_l30_spread_on = [] { const char* e = ENV_HOT("PSPRECOMP_L30_SPREAD"); return e && e[0] == '1'; }();   // slow-tick spread (default off, see below)
uint64_t g_l30_slipped = 0;                   // gameplay ticks postponed by one frame after a slow tick (spread; [L30S] line)
// Per window stats of the frames: [0] gameplay frames, [1] drawn-only frames: count, sum ms, max ms, slow (>= 45 ms); plus longest run of consecutive gameplay frames.
struct L30Stat { uint32_t n = 0, slow = 0; double sum = 0, mx = 0; } g_l30_stat[2];
double g_l30_last_logic_ms = 0;   // duration of the last completed gameplay frame (the spread predicts a slow tick from it: they come in clusters)
uint32_t g_l30_slow_then_tick = 0; bool g_l30_prev_slow_tick = false;   // a gameplay frame >= 30 ms directly followed by another gameplay frame (catch-up burst)
uint32_t g_l30_run = 0, g_l30_run_max = 0, g_l30_slow_after_slow = 0; bool g_l30_prev_was_slow = false;
uint32_t g_ip_gen = 0, g_ip_seq = 0;          // the last interpolation tag's numbers
bool g_ip_paused = true;                      // no tags since: the next one starts afresh
GeInterpTag g_l30_list_tag;                   // the interpolation tag of the frame that just ended: its display list is submitted after frame_end_hook (see there)
double l30_now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
bool l30_clock_paced() {
    static const int m = [] {
        const char* e = ENV_HOT("PSPRECOMP_L30_PACE");
        if (e && !std::strcmp(e, "frames")) return 0;
        if (e && !std::strcmp(e, "clock")) return 1;
        return ENV_HOT("PSPRECOMP_TEST_PARITY") || ENV_HOT("PSPRECOMP_TEST_SCRIPT") || ENV_HOT("PSPRECOMP_VCLOCK") ? 0 : 1;
    }();
    return m == 1;
}
bool l30_decide_next() {
    if (g_l30_dec_frame == g_l30_frame) return g_l30_next_logic;
    g_l30_dec_frame = g_l30_frame;
    {   // test aid (synthetic slow ticks): PSPRECOMP_L30_TEST_SLOW=<every N gameplay ticks>:<ms>: this gameplay tick busy-waits that long
        static int every = 0, ms = 0; static bool init = false; static uint32_t cnt = 0;
        if (!init) { init = true; if (const char* e = ENV_HOT("PSPRECOMP_L30_TEST_SLOW")) std::sscanf(e, "%d:%d", &every, &ms); }
        if (every > 0 && g_l30_logic_now && g_battle_age > 600.f && ++cnt % every == 0) { const double t0 = l30_now_ms(); while (l30_now_ms() - t0 < ms) {} }
    }
    if (g_replay && g_rv_n) {   // frame replay with split screen: the views of a gameplay frame one right after the other, unless there are others now
        g_l30_next_logic = g_rv_pass + 1 >= g_rv_n || dissidia_tagteam_split_passes() != g_rv_n;
        g_l30_next_phase = 1.0f;
        return g_l30_next_logic;
    }
    const uint64_t n = static_cast<uint64_t>(std::max(1, g_rate / 30));
    if (n == 1) { g_l30_next_phase = 0.0f; return g_l30_next_logic = true; }   // online at 30: never a drawn-only frame
    if (!l30_clock_paced()) {
        g_l30_next_logic = (g_l30_frame + 1) % n == 0;
        g_l30_next_phase = static_cast<float>((g_l30_frame + 1) % n) / static_cast<float>(n);
        g_l30_next_t_ms = (g_l30_frame + 1) * 1000.0 / g_rate;
        return g_l30_next_logic;
    }
    // Timed from the end of the last frame, not from now: this runs part way through the frame, later on a gameplay frame (more work
    // before it) than on a drawn-only one, and timing from there gave uneven phases (0, 0.26, 0.73, 0.23 at a steady 60 fps: jitter).
    const double frame = psp_display_unlocked() ? std::clamp(g_unl_frame_ms, 0.25, 16.0) : 1000.0 / g_rate, period = 1000.0 / 30.0;
    const double now = l30_now_ms();
    const double shown = g_l30_end_ms > 0 && now - g_l30_end_ms < 4 * frame ? g_l30_end_ms + 2 * frame : now + frame;   // the frame after this one reaches the screen about two frame times after the last frame ended
    if (g_l30_due_ms == 0 || shown - g_l30_due_ms > 100.0) g_l30_due_ms = shown;   // start, or far behind (a hitch): catch up at once
    g_l30_next_logic = shown + frame * 0.5 >= g_l30_due_ms;   // the 30 Hz step falls within this frame (nearest frame)
    // Spread (default off; PSPRECOMP_L30_SPREAD=1 or Settings > Debug > Frame spread): after a slow gameplay frame (>=
    // 30 ms, PSPRECOMP_L30_SPREAD_MS), present a drawn-only frame before the next tick instead of catching up at once;
    // only wall-clock pacing changes. Under investigation: docs/l30-frame-spread.md.
    const bool spread = g_l30_spread_on;
    static const double spread_ms = [] { const char* e = ENV_HOT("PSPRECOMP_L30_SPREAD_MS"); return e && e[0] ? std::atof(e) : 30.0; }();
    if (spread && g_l30_logic_now && g_l30_end_ms > 0 && (now - g_l30_end_ms >= spread_ms || g_l30_last_logic_ms >= spread_ms) && g_l30_next_logic) {
        g_l30_next_logic = false; g_l30_due_ms = shown + frame; g_l30_slipped++;
    }
    if (g_l30_next_logic) { g_l30_last_ms = g_l30_due_ms; g_l30_due_ms += period; }
    // not clamped at 0: a gameplay frame shown a little before its slot gets a small negative phase (the blend runs that bit back from
    // the step before); clamping it made the steps uneven (0 -> 0.31 -> 1.0 at 60 fps instead of a steady half step)
    g_l30_next_phase = static_cast<float>(std::clamp((shown - g_l30_last_ms) / period, -0.5, 1.0));
    g_l30_next_t_ms = shown;
    static int dlog = [] { const char* e = ENV_HOT("PSPRECOMP_L30_PACE_LOG"); return e ? std::atoi(e) : 0; }();
    if (dlog > 0 && g_battle_age > 300.f) { dlog--; std::fprintf(stderr, "[L30P] frame %llu now %.2f shown %.2f due %.2f last %.2f -> %s phase %.2f\n", (unsigned long long)g_l30_frame,
        now, shown, g_l30_due_ms, g_l30_last_ms, g_l30_next_logic ? "GAMEPLAY" : "drawn", g_l30_next_phase); }
    return g_l30_next_logic;
}
// Online, before the 30 Hz logic engages (it needs a fighter that has been updated once: the first lock-step frames),
// the fighters' first update takes the frame step of THIS machine's rate, and keeps it in their blocks (+0x168 / +0x1B0
// .., and the position's last bit): 90 fps 171/256, 120 fps 0.5, 60 fps 1.0. Every machine now gives that update the 30
// Hz step (2.0), as an engaged gameplay frame has.
bool online_prestep() {
    static const bool old_step = ENV_HOT("PSPRECOMP_NET_PRESTEP_OLD") != nullptr;
    if (old_step || !logic30() || g_rate <= 30 || overlay_id() != 1 || !in_fight()) return false;
    if (!(psp_adhoc_group_fps_cap() > 0 || dissidia_ttnet_running())) return false;
    static int logged = 0;
    if (logged++ < 4) std::fprintf(stderr, "[FPS] online fight, 30 Hz logic not on yet: frame step 2.0 (the machine's own rate %d would give %.3f)\n", g_rate, step_for(g_rate, g_step_idx + 1));
    return true;
}
// Frame replay, at the end of a pass: what the coming one is.
void replay_views_next() {
    if (g_rv_n && !l30_decide_next()) { g_rv_pass++; return; }
    const int n = dissidia_tagteam_split_passes();
    g_rv_n = n > 1 ? n : 0; g_rv_pass = 0;
    if (g_rv_n) dissidia_tagteam_split_first();
}
float next_frame_step() {
    if (g_replay && !g_rv_n) return 2.0f;
    if (l30_active()) return l30_decide_next() ? 2.0f : 0.0f;
    if (online_prestep()) return 2.0f;
    if (g_rate > 60) return step_for(g_rate, g_step_idx + 1);
    return -1.0f;   // constant step: leave it
}
}  // namespace
bool dissidia_rb_resim_active();   // rollback.cpp
bool dissidia_rb_scene_filter(uint32_t* m, uint32_t* v);   // rollback.cpp: the filter a re-simulated pass's original pass ran the battle scene list with
void dissidia_rb_load_ui(uint8_t* rdram, recomp_context* ctx);   // rollback.cpp: the UI update of a frame a loading pass delivered
bool dissidia_rb_in_root_pass();   // rollback.cpp
bool dissidia_rb_tracking();   // rollback.cpp: a fight runs with rollback
extern std::atomic<uint32_t> g_ge_stale_seq;   // psp_render_queue.cpp: not 0 from a rollback until the next list
bool dissidia_rb_gap_pass();       // rollback.cpp: a drawn-only pass between two recorded gameplay passes of a rollback fight
uint32_t dissidia_tt_chase_words(); void dissidia_tt_chase_latch();   // tagteam.cpp: the chases' slow-motion rates, latched with the step
void dissidia_rb_gap_undoable(uint32_t addr, uint32_t len);   // rollback.cpp
namespace {
// Rollback (30 Hz logic above 30 fps): a gameplay frame's step is computed at the end of the drawn-only frame before
// it, outside the recorded passes. PSPRECOMP_ROLLBACK_STEP_DEFER=1 (opt-in) defers the call into the next gameplay
// pass; otherwise what it writes is marked for a rollback to undo, or the copies would split.
bool g_step_pending = false; float g_step_pending_nx = 0.f, g_step_forced = -1.f; recomp_context g_step_ctx;
uint64_t g_step_live_calls = 0;   // (rollback.cpp dissidia_step_live_calls: a loading pass that delivered a frame without one runs it)
void global_step_hook(uint8_t* rdram, recomp_context* ctx) {
    if (!dissidia_rb_resim_active()) g_step_live_calls++;
    {   // diagnostic PSPRECOMP_STEP_LOG=<from>:<to>: every call of the step task in those lock-step frames (live and re-simulated), with the slow-motion time left
        static long lf = -1, lt = -1; static bool parsed = false; if (!parsed) { parsed = true; if (const char* e = ENV_HOT("PSPRECOMP_STEP_LOG")) std::sscanf(e, "%ld:%ld", &lf, &lt); }
        const long f = static_cast<long>(dissidia_netplay_ls_frame());
        if (lf >= 0 && f >= lf && f <= lt) { const uint32_t sm = r32(SLOWMO_PTR);
            std::fprintf(stderr, "[STEP] frame %ld: step task (root pass %d, resim %d, gap %d) slow-motion time %.3f flags %X\n", f, (int)dissidia_rb_in_root_pass(), (int)dissidia_rb_resim_active(), (int)dissidia_rb_gap_pass(), ok(sm) ? rdf(sm + 4u) : -1.f, ok(sm) ? r32(sm + 8u) : 0u); }
    }
    if (dissidia_rb_resim_active()) { g_orig_global_step(rdram, ctx); return; }   // a rollback re-simulation: every pass is a gameplay frame with the game's own step (not the pacing decision of the real time)
    const uint32_t timer = r32(0x089D69E0u);
    if (psp_debug_cam_frozen() || dissidia_watch_frozen()) { wrf(FRAME_STEP, 0.0f); return; }   // debug camera (psp_debug_cam.h): the game stands still, drawn as it is
    const bool forced = g_step_forced >= 0.0f;
    const float nx = forced ? g_step_forced : ok(timer) && overlay_id() == 1 ? next_frame_step() : -1.0f;
    if (nx < 0.0f) { g_orig_global_step(rdram, ctx); return; }
    if (l30_active() && nx == 0.0f) { wrf(FRAME_STEP, 0.0f); return; }   // before a drawn-only frame: nothing moves, and the slow-motion clock (also
                                                                          // advanced by this task) only runs on gameplay frames, as at 30 fps
    static const bool defer = ENV_HOT("PSPRECOMP_ROLLBACK_STEP_DEFER") && ENV_HOT("PSPRECOMP_ROLLBACK_STEP_DEFER")[0] == '1';   // opt-in
    if (defer && !forced && dissidia_rb_gap_pass()) { g_step_pending = true; g_step_pending_nx = nx; g_step_ctx = *ctx; return; }
    if (dissidia_rb_gap_pass()) {   // the real step call in a drawn-only pass: what it writes is simulation state (rollback.cpp g_gapundo): the step line and the slow-motion object
        dissidia_rb_gap_undoable(FRAME_STEP & ~63u, 64);
        const uint32_t sm = r32(SLOWMO_PTR); if (ok(sm)) dissidia_rb_gap_undoable(sm, 0x40);
        if (const uint32_t cw = dissidia_tt_chase_words()) dissidia_rb_gap_undoable(cw, 0xA0);
    }
    const float cur = rdf(timer + 0x18u);
    wrf(timer + 0x18u, nx);
    g_orig_global_step(rdram, ctx);
    wrf(timer + 0x18u, cur);
}

void task_dump_frame();
}  // namespace
uint64_t dissidia_step_live_calls() { return g_step_live_calls; }
// rollback.cpp, at the start of a pass: run the deferred step call (drop = a re-simulation or a resync already produced its result)
bool dissidia_step_pending_run(uint8_t* rdram, bool drop) {
    if (!g_step_pending) return false;
    g_step_pending = false;
    if (drop) return false;
    recomp_context c = g_step_ctx;
    g_step_forced = g_step_pending_nx;
    if (FuncPtr f = psp_dispatch_probe_lookup(0x08864DD8u)) f(rdram, &c);
    g_step_forced = -1.0f;
    return true;
}
// rollback.cpp: a loading pass delivered a frame without its step task call; run it now.
void dissidia_step_run_between(uint8_t* rdram, recomp_context* ctx) {
    static const bool old = ENV_HOT("PSPRECOMP_TTRB_LOADSTEP30_OLD") != nullptr;
    FuncPtr f = psp_dispatch_probe_lookup(0x08864DD8u);
    if (!f) return;
    recomp_context c = *ctx;
    if (!old && l30_active()) g_step_forced = g_l30_logic_now ? 2.0f : 0.0f;
    static const bool drawn = ENV_HOT("PSPRECOMP_TTRB_TEST_STEPDRAWN") != nullptr;   // test aid (mp_rb_loadstep90): the clock just decided that the coming pass is a drawn-only one
    if (drawn && l30_active()) { g_l30_next_logic = false; g_l30_dec_frame = g_l30_frame; }
    f(rdram, &c);
    g_step_forced = -1.0f;
}
// rollback.cpp: a re-simulated pass whose live pass began with the deferred call runs it too (the timer holds the re-simulation's step; global_step_hook passes it through)
void dissidia_step_resim(uint8_t* rdram) {
    recomp_context c = g_step_ctx;
    if (FuncPtr f = psp_dispatch_probe_lookup(0x08864DD8u)) f(rdram, &c);
}
void dissidia_xmods_frame();
void dissidia_spectate_frame(bool running, float battle_age, recomp_context* ctx);   // spectate.cpp
void dissidia_spectate_note_actor(uint32_t actor);   // spectate.cpp
void dissidia_spectate_step_actor(uint32_t actor);   // spectate.cpp: the actor whose step is running (sound requests inside it are its own), 0 = none
int dissidia_ex_cores(float (*P)[3], int max);   // below
void dissidia_camera_split_drawn(uint8_t* rdram, recomp_context* ctx);   // camera.cpp: split screen: the view of a drawn-only frame
void dissidia_split_ev(const char* what, uint32_t x);
int dissidia_tagteam_split_views();   // tagteam.cpp: views of split screen in one game (0 = none)
int dissidia_split_planned();         // tagteam.cpp: the views this battle will have, known while it loads
namespace {
// PSPRECOMP_EXCORE_LIGHT_LOG=1 (test aid): every 5 s, the frames an EX core's pickup light was on and its gaps (off for under 10 frames, then on again: a flicker)
void excore_light_log() {
    static const bool on = ENV_HOT("PSPRECOMP_EXCORE_LIGHT_LOG") != nullptr;
    if (!on) return;
    static uint64_t frames_on = 0, gaps = 0, off_run = 0, last_t = 0; static bool was_on = false;
    float P[4][3];
    const bool lit = dissidia_ex_cores(P, 4) > 0;
    if (lit) { frames_on++; if (!was_on && off_run > 0 && off_run < 10) gaps++; was_on = true; off_run = 0; }
    else { if (was_on) off_run = 0; was_on = false; off_run++; }
    const uint64_t now = static_cast<uint64_t>(l30_now_ms());
    if (!last_t) last_t = now;
    if (now - last_t >= 5000) { if (frames_on) std::fprintf(stderr, "[EXCORE] light: %llu frames on, %llu gaps (rate %d)\n", (unsigned long long)frames_on, (unsigned long long)gaps, g_rate); frames_on = gaps = 0; last_t = now; }
}
// the netcode reports each pass it held for a player's input (comm_battle.cpp, tagteam_net.cpp).
static std::map<std::string, int> g_held_for;
}  // namespace
void dissidia_netspeed_held(const std::string& who) { if (!who.empty()) g_held_for[who]++; }
namespace {
// [MEM] lines (psp_mem_report.h) where a scene starts, 600 frames into it, and where a fight ends. On the loading screens before and after
// a fight the last scene's textures go until 128 MB are left. That is for HD packs (without one there are about 80 MB in a fight): the render
// thread has to decode and upload what went when its scene comes back.
void mem_scenes() {
    static uint32_t last = ~0u; static uint64_t since = 0; static bool fight = false;
    const uint32_t ovl = overlay_id();
    if (ovl != last) {
        if (last == 1) psp_mem::log("battle end");
        if (ovl == 2) psp_mem::log("menu");
        if (last == 1 || ovl == 1) ge_texture_trim(10, size_t(128) << 20);
        last = ovl; since = g_tick; fight = false;
    }
    if (!fight && battle_running()) { fight = true; since = g_tick; psp_mem::log("battle start"); }
    if (g_tick == since + 600 && (fight || ovl == 2)) psp_mem::log(fight ? "battle, 600 frames" : "menu, 600 frames");
}
// Frame replay: the list of the frame that just ended goes to the graphics card at once, and only then does the game wait for the next frame. By itself the
// game waits first and hands the list over as the first task of the next pass (FUN_08865E98), where it would have lain ready for most of 1/30 s. A linked
// fight checks for late pads between the two (rollback.cpp root_hook): after the wait, with everything that has arrived, and with the list already drawn, so
// a rollback costs no picture. The game's own call for a list that was handed over here does nothing.
constexpr uint32_t SEND_LIST = 0x08865918u;      // EBOOT: hands the finished list to the GE (a0 = the renderer)
constexpr uint32_t BEGIN_LIST = 0x0886598Cu;     // EBOOT: begins the next one in the other buffer (a0 = the renderer)
constexpr uint32_t RENDERER_PTR = 0x089D5EC0u;   // +2240 which buffer (-1 none), +11470 a list is being built, +11472 being set up anew, +11473 the picture stands still
FuncPtr g_orig_send_list = nullptr, g_orig_begin_list = nullptr;
bool g_list_handed = false;   // the finished list went out at the frame end; until the next one begins
void send_list_hook(uint8_t* rdram, recomp_context* ctx) {
    // (what a rollback leaves behind runs for its state: the lists of the re-simulated frames, and the last of them in the pass that goes on)
    if (g_list_handed && !dissidia_rb_resim_active() && g_ge_stale_seq.load() == 0) return;
    g_orig_send_list(rdram, ctx);
}
void begin_list_hook(uint8_t* rdram, recomp_context* ctx) {
    if (!dissidia_rb_resim_active()) g_list_handed = false;
    g_orig_begin_list(rdram, ctx);
}
void hand_over_list(uint8_t* rdram, const recomp_context* ctx) {
    const uint32_t rd = r32(RENDERER_PTR);
    if (g_list_handed || !g_orig_send_list || !g_orig_begin_list || !ok(rd)) return;
    const uint8_t* b = g_ram + psp_off(rd);
    if (b[11472] != 0 || b[11470] == 1 || b[11473] != 0 || static_cast<int32_t>(r32(rd + 2240u)) < 0) return;   // the game would not hand it over either
    recomp_context c = *ctx;
    c.r[4] = static_cast<int32_t>(rd);
    g_orig_send_list(rdram, &c);
    g_list_handed = true;
}
// The game's random sequences (the rand() LCG word 0x09AF84D0 and the effect LCG 0x09AFB89C) are shared by
// gameplay and effects; a drawn-only frame that drew from them would shift what gameplay draws next (HP damage,
// projectile spreads) away from 30 fps. They are put back after every drawn-only frame.
constexpr uint32_t RNG_WORDS[2] = {0x09AF84D0u, 0x09AFB89Cu};
uint32_t g_rng_saved[2] = {}; bool g_rng_have = false;   // the frame being run is drawn-only: the sequences before it
void l30_rng_keep() {
    static const bool on = [] { const char* e = ENV_HOT("PSPRECOMP_L30_RNG"); return !(e && e[0] == '0'); }();
    if (on) { for (int i = 0; i < 2; i++) g_rng_saved[i] = r32(RNG_WORDS[i]); g_rng_have = true; }
}
void l30_rng_back() {
    if (!g_rng_have) return;
    g_rng_have = false;
    static uint64_t moved = 0, frames = 0;
    frames++;
    for (int i = 0; i < 2; i++) if (r32(RNG_WORDS[i]) != g_rng_saved[i]) { moved++; w32(RNG_WORDS[i], g_rng_saved[i]); }
    if (frames % 3600 == 0) std::fprintf(stderr, "[FPS] 30 Hz logic: random sequence drawn from in %llu of %llu drawn-only frames (put back)\n", (unsigned long long)moved, (unsigned long long)frames);
}
void frame_end_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t timer = static_cast<uint32_t>(ctx->r[4]);
    g_tick++;
    {   // Test aid PSPRECOMP_GAME_SLOW=<ms>:<every>: in a fight the game thread stands still that long after every <every>-th frame (PSPRECOMP_GE_SLOW: the same for the display lists)
        static int ms = 0, every = 1, n = 0;
        static const bool slow = [] { const char* e = std::getenv("PSPRECOMP_GAME_SLOW"); return e && std::sscanf(e, "%d:%d", &ms, &every) >= 1 && ms > 0; }();
        if (slow && battle_running() && ++n % std::max(every, 1) == 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    excore_light_log();
    mem_scenes();
    dissidia::MenuLayer::trim();   // what closed screens held
    dissidia_xmods_frame();   // xdelta_mods.cpp: code a mod rewrote while running
    dissidia_heapcheck_frame(rdram);
    dissidia_ttprof_mark();
    {   // test aid PSPRECOMP_TEST_FRAME_FPS=<fps>: in a running battle this copy waits at each frame end so it draws at most that many frames a second (a slow machine)
        static const double cap = [] { const char* e = ENV_HOT("PSPRECOMP_TEST_FRAME_FPS"); return e && e[0] ? std::atof(e) : 0.0; }();
        static double last = 0;
        if (cap > 0 && battle_running()) { const double due = last + 1000.0 / cap; double t; if (due - l30_now_ms() > 1.5) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(due - l30_now_ms() - 1.0)); while ((t = l30_now_ms()) < due) {} last = t; } else last = l30_now_ms();   // (sleep, then spin the last ms: no whole core for a test aid)
    }
    {   // the lock-step holds every copy to the slowest machine, so the online game slows down as on the PSP.
        static const bool off = ENV_HOT("PSPRECOMP_NETSPEED_ICON_OLD") != nullptr;
        static int64_t t0 = 0; static uint32_t f0 = 0; static bool slow = false;
        const uint32_t f = dissidia_netplay_ls_frame();
        const bool online = psp_adhoc_group_fps_cap() > 0 || dissidia_ttnet_running();
        if (off || !online || !battle_running() || dissidia_net_pause_active() || f < 150) { t0 = 0; if (slow) { slow = false; std::fprintf(stderr, "[NETSPEED] SLOW icon off (battle stopped or paused)\n"); } }
        else if (const int64_t t = now_ms(); !t0 || f < f0) { t0 = t; f0 = f; g_held_for.clear(); }
        else if (t - t0 >= 2000) {
            const double rate = (f - f0) * 1000.0 / double(t - t0);
            if (rate < 26.0) {
                ge_draw_net_icon(2, 2600, !slow); if (!slow) std::fprintf(stderr, "[NETSPEED] lock-step frame %u: game speed %.1f frames/s (full 30): SLOW icon on\n", f, rate); slow = true;
                static const bool blame_old = ENV_HOT("PSPRECOMP_NETICON_BLAME_OLD") != nullptr;
                int held = 0; const std::pair<const std::string, int>* top = nullptr;
                for (const auto& kv : g_held_for) { held += kv.second; if (!top || kv.second > top->second) top = &kv; }
                const std::string who = held < 6 || !top ? std::string("YOU") : top->first;
                static std::string said;
                if (!blame_old && who != said) { said = who; std::fprintf(stderr, "[NETSPEED] SLOW blame: %s (this copy held %d passes in 2 s)\n", who.c_str(), held); }
                if (!blame_old) ge_draw_net_icon_blame(2, who.c_str());
            }
            else if (slow) { slow = false; std::fprintf(stderr, "[NETSPEED] lock-step frame %u: game speed %.1f frames/s: SLOW icon off\n", f, rate); }
            t0 = t; f0 = f; g_held_for.clear();
        }
    }
    dissidia_tagteam_frame_end(rdram, ctx);   // tagteam.cpp: the overlay leaves the screen when the fight stops refreshing it
    ge_draw_perf_set_gameplay(battle_running());
    psp_ctrl_set_fight_camera(battle_running());   // keys bound to the D-pad only steer in a fight; Mouse Camera captures the mouse (psp_event_loop.cpp)   // the performance overlay's average / 1% low count battle frames only
    {   // In a fight the callbacks of file reads stay on the sound thread: a track's start and the jingle and line of a knock-out are read inside
        // them, and a slow disk must hold up no frame. Byte 0x089D4E30 is 0 while this thread itself waits for a file (0x0885CC70).
        // PSPRECOMP_CB_FIGHT=1: on this thread in a fight too.
        static const bool here = [] { const char* e = std::getenv("PSPRECOMP_CB_FIGHT"); return e && e[0] == '1'; }();
        psp_kernel_callbacks_elsewhere(!here && battle_running() && rdram[psp_off(0x089D4E30u)] != 0);
    }
    if (ok(timer)) {
        // In an ad-hoc session every player runs at the lowest rate any of them asked for, so the
        // lock-step battle stays in sync (psp_adhoc_group_fps_cap() is 0 when not connected).
        const int cap = psp_adhoc_group_fps_cap();
        // With 30 Hz logic every player above 30 fps runs the fight's logic at 30 Hz, the frames between are only drawn: each keeps
        // their own rate. PSPRECOMP_NET_SAME_FPS=1 keeps the oldest rule (lowest setting for all).
        static const bool same_fps = [] { const char* v = ENV_HOT("PSPRECOMP_NET_SAME_FPS"); return v && v[0] && v[0] != '0'; }();
        // A player above 30 keeps their rate against a player at 30 too: plain 30 fps runs the gameplay passes only,
        // which is exactly what a rollback's re-simulation runs, and forced rollbacks at 120 fps leave the checked
        // state identical (VERIFY 0 of all frames): the drawn-only passes do not change it.
        static const bool mixed30 = [] { const char* v = ENV_HOT("PSPRECOMP_NET_MIXED30"); return !(v && v[0] == '0'); }();
        // Tag battles too, with and without rollback. PSPRECOMP_NET_MIXED30_TAG=0: the slowest rate for all there.
        static const bool mixed30_tag = [] { const char* v = ENV_HOT("PSPRECOMP_NET_MIXED30_TAG"); return !(v && v[0] == '0'); }();
        const bool mixed_ok = mixed30 && (mixed30_tag || !dissidia_ttnet_running());
        const bool own_rate = (cap > 30 || (mixed_ok && cap >= 30)) && logic30() && !same_fps && g_target.load(std::memory_order_relaxed) > 30;
        note_negotiated_rate(cap, own_rate);
        int rate = 30;
        // The menu overlay (2) runs at up to 60 too: its only frame-counted code, the UI animation stepper, is scaled
        // by ui_param_hook. Display > Menu Frame Cap (PSPRECOMP_MENU_FPS, default 60; 30 = as before).
        if (g_scope_all || overlay_id() == 1) {
            rate = g_target.load(std::memory_order_relaxed);
            if (cap > 0 && cap < rate && !own_rate) rate = cap;   // never above what the slowest player asked for
            if (overlay_id() == 1 && on_world_map()) rate = 30;
        } else if (overlay_id() == 2 && !dissidia_ttnet_running() && (cap == 0 || !net_menu30_old())) {
            // Menus follow the Menu Frame Cap online too (not while the tag team's lock-step runs): nothing in them is
            // lock-stepped.
            rate = g_menu_fps.load(std::memory_order_relaxed);   // Menu Frame Cap
            if (rate >= kUnlocked) rate = 240;
        }
        if (const int sv = dissidia_tagteam_split_views(); sv > 1 && overlay_id() == 1) rate = std::min(240, sv * (g_target.load(std::memory_order_relaxed) >= 60 ? 60 : 30));   // split screen in one game: every view at the frame-rate setting (30 or 60 each), the fight at 30 Hz
        if (rate < 30) rate = 30;
        // Every rate plays online as it is set. PSPRECOMP_NET_ODDFPS_ROUND=1: a rate whose rate/30 is not a power of
        // two runs at the next exact one (90 -> 120).
        { static const bool odd_round = ENV_HOT("PSPRECOMP_NET_ODDFPS_ROUND") != nullptr;
          if (odd_round && (cap > 0 || dissidia_ttnet_running()) && overlay_id() == 1 && rate < kUnlocked) { const int n = rate / 30; if (n > 1 && (n & (n - 1)) != 0 || rate % 30) { int m = 1; while (m * 30 < rate) m <<= 1; rate = std::min(240, m * 30); } } }
        // test aid PSPRECOMP_TEST_RATE_FLIP=<ms>: online, this copy's Frame Rate moves between its own and 30 every <ms> of a fight
        { static const int flip = ENV_HOT("PSPRECOMP_TEST_RATE_FLIP") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_RATE_FLIP")) : 0;
          // PSPRECOMP_TEST_CAP_ZERO=<ms>: the group cap reads 0 every other <ms> of a fight (a peer expired or reconnecting); the flip goes on then.
           static const int zero = ENV_HOT("PSPRECOMP_TEST_CAP_ZERO") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_CAP_ZERO")) : 0;
           if (zero > 0) psp_adhoc_test_cap_zero(battle_running() && ((static_cast<int64_t>(l30_now_ms()) / zero) & 1));
           if (flip > 0 && (own_rate || zero > 0) && battle_running() && ((static_cast<int64_t>(l30_now_ms()) / flip) & 1)) rate = 30; }
        // test aid PSPRECOMP_TEST_RATE_CAP_AT=<frame>: online, this copy goes to 30 at that lock-step frame and stays there
        { static const int at = ENV_HOT("PSPRECOMP_TEST_RATE_CAP_AT") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_RATE_CAP_AT")) : 0;
          if (at > 0 && own_rate && overlay_id() == 1) { const uint32_t f = dissidia_comm_rb_frame(); if (f != 0xFFFFFFFFu && f >= static_cast<uint32_t>(at)) rate = 30; } }
        const bool unlocked_cfg = g_target.load(std::memory_order_relaxed) == kUnlocked;
        if (unlocked_cfg && rate >= kUnlocked) rate = 240;
        // Frame replay in a linked session: to the others this machine is one that plays at 30 fps, so only where such a player may
        // have their own rate (tag battles with rollback too). PSPRECOMP_NET_REPLAY=0: drawn-only frames there, as before.
        static const bool net_replay = [] { const char* v = std::getenv("PSPRECOMP_NET_REPLAY"); return !(v && v[0] == '0'); }();
        const bool linked = cap > 0 || dissidia_ttnet_running();
        bool replay = replay_wanted(g_target.load(std::memory_order_relaxed) > 30 ? rate : 30, !linked || (net_replay && mixed_ok && (cap == 0 || own_rate) && (mixed30_tag || !dissidia_tagteam_comms_battle())));
        if (replay && !g_replay && l30_active() && g_l30_dec_frame == g_l30_frame && !g_l30_next_logic) replay = false;   // the coming pass is already set up as a drawn-only one: from the next gameplay pass on
        g_replay = replay;
        // frame generation 2x / 3x / 4x: the game draws 1 frame of every N (psp_fg.h). Only where the logic does not follow the
        // draw rate: offline, or online when everyone keeps their own rate (30 Hz logic); else it would run other steps.
        if (!replay && fg_fight_phase() && (own_rate || (!cap && !dissidia_ttnet_running()))) rate = psp_fg_real_cap(rate);
        const bool ran_drawn = g_rv_n && g_rv_pass != 0;   // the pass that just ran drew another view of a gameplay frame
        if (g_replay) { replay_views_next(); rate = g_rv_n ? 30 * g_rv_n : 30; } else g_rv_n = g_rv_pass = 0;
        psp_replay_set(g_replay, unlocked_cfg ? 0 : g_target.load(std::memory_order_relaxed));
        const int interval = rate > 30 ? 1 : 2;      // vblanks per frame: the vblank clock itself runs faster above 60
        psp_display_set_vblank_hz(rate > 60 ? rate : 60);
        { static const bool cu_off = std::getenv("PSPRECOMP_SPLIT_CATCHUP_OFF") != nullptr;
          const int sv = dissidia_tagteam_split_views(); psp_display_set_catchup(!cu_off && sv > 1 && overlay_id() == 1 && interval == 1 ? sv * 2 : 0); }   // split screen: late views are caught up
        if (r32(timer + 0x10u) != static_cast<uint32_t>(interval) || g_rate != rate) {
            w32(timer + 0x10u, static_cast<uint32_t>(interval));
            if (g_log || g_switch_logs < 12) {
                g_switch_logs++;
                std::fprintf(stderr, "[FPS] game logic now %d Hz (frame interval %d, overlay %u)\n", rate, interval, overlay_id());
            }
        }
        g_interval = interval;
        if (g_rate != rate) g_step_idx = 0;
        g_rate = rate;
        psp_perfline::logic_hz.store(rate, std::memory_order_relaxed);
        psp_perfline::fps_cap.store(g_target.load(std::memory_order_relaxed), std::memory_order_relaxed);
        g_ticks = rate > 60 ? step_for(rate, g_step_idx) : 60.0f / static_cast<float>(rate);   // the step the update that just ran was given
        g_logic_step = g_ticks;
        if (l30_active()) { g_ticks = 2.0f; g_logic_step = g_l30_logic_now ? 2.0f : 0.0f; }
        else if (overlay_id() == 1 && (cap > 0 || dissidia_ttnet_running())) {
            // Online: the frames before the 30 Hz logic engages (the fight's first lock-step frame) ran with the step
            // of THIS machine's rate (90 fps: 171/256, 120 fps: 0.5, 30: 2), which the fighters keep in their blocks
            // (+0x168 / +0x1B0 ..): a Deck at 90 fps desynced from two phones at 120 on lock-step frame 1. Every
            // machine uses the 30 Hz step there.
            static const bool old_step = ENV_HOT("PSPRECOMP_NET_PRESTEP_OLD") != nullptr;
            if (!old_step) { g_ticks = 2.0f; g_logic_step = 2.0f; }
        }
        if (ran_drawn) g_logic_step = 0.0f;
        if (g_logic_step > 0.f) g_logic_tick++;
        g_fx_period = rate / 30;
        const int vrr_cap = psp_present_cap_fps();   // VRR: a cap above what the display can show runs like Unlocked, just under its rate
        psp_display_set_unlocked(((unlocked_cfg && rate == 240) || (vrr_cap > 0 && rate > vrr_cap)) && g_unlock_ok && l30_active() && l30_clock_paced() && !g_scope_all);
    }
    // At 30 fps in a fight with rollback too: a list still waiting at the rollback calls into model blocks the re-simulation may have rebuilt (a tag-in's body), and ran into data.
    static const bool rblist_old = ENV_HOT("PSPRECOMP_ROLLBACK_LISTLATE_OLD") != nullptr;
    const bool rb_list = !g_replay && g_rate <= 30 && !rblist_old && dissidia_rb_tracking();
    // There the wait ends early by what the page flip and the list take, so the list is drawn when the next frame begins and may roll back: a rollback
    // waited for the whole list, handed over just before it. Never so early that the frame's own work does not fit any more.
    static const bool lead_old = ENV_HOT("PSPRECOMP_ROLLBACK_LISTLEAD_OLD") != nullptr;
    static double lead = 0, work = 0, tick = 0, flip = 0;   // ms: how early, a frame's work, when the frame began, the page flip
    if (rb_list && !lead_old) {
        const double need = flip + render_queue_list_ms() + 1.0;
        work += (std::clamp(l30_now_ms() - tick, 0.0, 33.0) - work) * 0.1;
        lead += (need - lead) * (need > lead ? 0.1 : 0.02);   // (slowly: the pictures come at an even pace)
        lead = std::clamp(std::min(lead, 1000.0 / 30.0 - work - 3.0), 0.0, 14.0);
        psp_display_lead(lead);
    } else lead = 0;
    psp_display_defer(g_replay);   // frame replay: the wait comes at the end of this hook, after the list of the frame that just ran
    {   // generated frames only while the fight runs: not paused, on the world map, in an EX Burst or while the game holds the
        // fight (a summon cut-in): parts of their HUD are drawn with the scene (docs/battle-engine/camera-hud.md)
        const uint32_t exb = r32(0x08A405E0u);   // the EX Burst controller: phase +632, 0 = no burst
        const bool burst = ok(exb) && r32(exb + 632u) != 0;
        const bool held = g_fight_held_tick && g_tick - g_fight_held_tick <= 2;
        static bool was_fight = false;
        const bool fight = fg_fight_phase() && in_fight();   // a pause or a burst changes neither
        if (fight && !was_fight) psp_fg_new_fight();
        was_fight = fight;
        psp_fg_in_fight(fight);
        const bool fighting = fg_fight_phase() && battle_running() && in_fight() && !g_hud_pause_hold && !on_world_map() && !burst && !held;
        psp_fg_allow(fighting, fight && !g_hud_pause_hold && (burst || held));   // not allowed for a burst or cut-in, not a pause
        // EX Bursts and summon cut-ins too: the 30 Hz logic stays on and clock-paced through them (l30_active)
        psp_display_set_clock_fight(fg_fight_phase() && g_rate > 30 && l30_active() && l30_clock_paced() && !g_hud_pause_hold && !on_world_map());
    }
    g_orig_frame_end(rdram, ctx);
    psp_display_defer(false); psp_display_lead(0);
    psp_netplay_frame_end(net_fight());
    g_play_ms += 1000.0 / static_cast<double>(std::max(30, g_rate));
    input_debug_frame();
    testdrive_frame(rdram, ctx);
    dissidia_roster_frame(rdram, ctx);   // roster.cpp: page switch of the character grid + its hint
    if (battle_running()) {
        g_battle_age += g_logic_step;
        // Online tag battle (docs "Batch eighty-two"): the battle age counts frames from when the battle started
        // running ON THIS MACHINE, which can be a frame or two apart between machines; everything timed on it (mate
        // call-in 50 frames after a KO, slot call-ins, countdowns) then lands on different lock-step frames.
        static const bool lsage_old = ENV_HOT("PSPRECOMP_TAGTEAM_LSAGE_OLD") != nullptr;
        if (!lsage_old && dissidia_ttnet_running()) { const uint32_t lf = dissidia_netplay_ls_frame(); if (lf) { g_battle_age = static_cast<float>(lf) * 2.0f; static uint32_t once = 0; if (once++ == 0) std::fprintf(stderr, "[LSAGE] the battle age follows the lock-step frame (frame %u -> age %.0f)\n", lf, g_battle_age); } }
    } else if (g_battle_age > 0.f && overlay_id() == 1 && dissidia_rb_age_runs()) g_battle_age += g_logic_step;   // a cut-in of a 1v1 with rollback
    else g_battle_age = 0.f;
    dissidia_cheats_frame(rdram);   // cheats.cpp: Settings > Cheats
    dissidia_achievements_frame(overlay_id() == 1 ? g_logic_step : g_ticks);   // achievements.cpp: RetroAchievements
    dissidia_saveguard_frame(rdram);   // saveguard.cpp: a battle never changes a loadout in the save
    dissidia_rumble_frame(rdram, battle_running() && g_battle_age > 0.f, g_hud_pause_hold);   // rumble.cpp: controller vibration on hits / breaks / KOs (view only)
    {   // touch_moves.cpp: which on-screen move buttons to offer (view only); at once when a pause menu opens, else with each logic step
        const uint32_t mgr = r32(UI_MGR_PTR);
        const bool menu = (ok(mgr) && g_ram[psp_off((mgr + 34u))] != 0) || dissidia_ttnet_pause_menu(nullptr) != 0;
        if (menu || !battle_running() || g_logic_step > 0.f)
            dissidia_touch_moves_frame(rdram, ctx, battle_running() && g_battle_age > 0.f && !menu, overlay_id() == 1 && !menu && !g_hud_pause_hold);
    }
    dissidia_spectate_frame(battle_running(), g_battle_age, ctx);   // spectate.cpp: copy-only state collection for the spectator site (online matches only)
    {   // Training mode (training.cpp; inert unless Battle Mode > Training was chosen): the fighters, the frames since one stepped (the pause menu) and the fight's age
        int idle = 1 << 20; uint32_t tf[4] = {}; for (int i = 0; i < 4; i++) if (g_fighters[i] && g_tick - g_fighter_seen[i] < 3600) { tf[i] = g_fighters[i]; idle = std::min<int>(idle, static_cast<int>(g_tick - g_fighter_seen[i])); }
        dissidia_training_frame_end(rdram, ctx, tf, idle, g_battle_age > 0.f ? g_battle_age : (overlay_id() == 1 ? 1.f : 0.f));
        dissidia_training_overlay(dissidia_training_paused());
    }
    {   // tall windows: the picture is centred from the moment the fight runs until the battle overlay goes (summons, the pause menu and
        // the results keep it; the loading / opponent pages before the fight are at the top like the menus), see ge_draw_note_scene_view
        static bool in_battle = false;
        if (overlay_id() != 1) in_battle = false;
        else if (g_battle_age > 0.f) in_battle = true;
        if (in_battle) ge_draw_note_scene_view(); else psp_vr::end_duel();
        psp_vr::set_menu(in_battle && (g_hud_pause_hold || !in_fight()));   // VR: the left stick is the D-pad there
        // ultrawide HUD sides only while the fight runs: not from the moment the pause menu opens until the fighters
        // move again (its bars and help line are drawn in the HUD's rows and must stay whole), and not during an EX
        // Burst (its prompts, gauge and dial are drawn over the HUD's rows and belong together).
        if (g_hud_pause_hold) for (int i = 0; i < 4; i++) if (g_fighters[i] && g_fighter_seen[i] > g_hud_pause_tick + 2) g_hud_pause_hold = false;
        const uint32_t exb = r32(0x08A405E0u);   // the EX Burst controller (see exb_log): phase +632, 0 = no burst
        const bool burst = overlay_id() == 1 && ok(exb) && r32(exb + 632u) != 0;
        // During a burst only the normal HUD's own textures go to the sides (HP / assist bars, Bravery, portraits,
        // ...); the burst's prompts, gauges and dial stay centred. PSPRECOMP_WIDE_HUD_BURST=all moves everything (to
        // find texture ids with PSPRECOMP_WIDE_HUD_LOG=1).
        static const int burst_mode = [] { const char* e = ENV_HOT("PSPRECOMP_WIDE_HUD_BURST"); return !e ? 1 : e[0] == '0' ? 0 : std::strcmp(e, "all") == 0 ? 2 : 1; }();
        ge_draw_hud_sides_restrict(burst && burst_mode == 1);
        // VR: outside the fight itself (battle phase 3) the game films: the lines before it, the final hit, the result
        const uint32_t bo = r32(0x089D6A10u);
        const bool film = in_fight() && r32(bo + 72u) != 3u;
        psp_vr::set_flat(in_battle && g_hud_pause_hold);
        if (psp_vr::headset()) {   // (in a burst the fighters' own places are 100 m up, not where they are drawn)
            const auto f = [&](uint32_t at) { return psp_mem_read<float>(rdram, at); };
            psp_vr::Man men[4 + 10]; uint32_t who[4 + 10]; int n = 0;
            if (film && !burst) {   // g_fighters has room for four, a tag team or free-for-all has more: its extras too
                uint32_t all[4 + 10], flags[10]; std::copy(g_fighters, g_fighters + 4, all);
                const int have = 4 + dissidia_tagteam_extra_actors(all + 4, flags, 10);
                for (int i = 0; i < have; i++) if (ok(all[i]) && std::find(all, all + i, all[i]) == all + i && (i < 4 || (flags[i - 4] & 1u)))
                    who[n] = all[i], men[n++] = {{f(all[i] + 0x80u), f(all[i] + 0x84u), f(all[i] + 0x88u)}, f(all[i] + 0x3C0u)};
            }
            psp_vr::set_men(men, n);
            psp_vr::Speaker s; float lo = 0, hi = 0;
            // the game's own two lines before a fight: he whose face its camera is at, until it is at another's or at nobody's for a second
            static uint32_t own = 0; static int alone = 0;
            uint32_t at = 0; float best = 3.2f;
            for (int i = 0; i < n && r32(bo + 72u) < 3u; i++) {
                const float dx = g_dissidia_shown_eye[0] - f(who[i] + 0x80u), dz = g_dissidia_shown_eye[2] - f(who[i] + 0x88u), d = std::hypot(dx, dz);
                if (d < best && dx * f(who[i] + 0x350u) + dz * f(who[i] + 0x358u) > 0.3f * d) best = d, at = who[i];
            }
            if (at) own = at, alone = 0; else if (!n || r32(bo + 72u) >= 3u || ++alone > g_rate) own = 0;
            const bool filmed = g_dissidia_entr_actor && g_dissidia_entr_tight && dissidia_tagteam_age() < g_dissidia_entr_until;
            const uint32_t next = g_dissidia_entr_actor; const bool placed = filmed && std::hypot(f(next + 0x80u), f(next + 0x88u)) > 0.1f;   // (new fighters stand at 0, 0 until they are put at their marks)
            if (const uint32_t a = !filmed ? own : g_dissidia_entr_shown ? g_dissidia_entr_shown : placed ? next : own; n && ok(a))
                s = {a, {f(a + 0x80u), f(a + 0x84u), f(a + 0x88u)}, {f(a + 0x350u), f(a + 0x358u)}, dissidia_tagteam_body(a, &lo, &hi) ? hi - lo : 1.5f};
            if (!n || !filmed) g_dissidia_entr_shown = 0;
            static psp_vr::Speaker was;   // the stage is asked once for every place he speaks from
            if (s.id && (s.id != was.id || std::hypot(s.pos[0] - was.pos[0], s.pos[2] - was.pos[2]) > 0.5f || s.fwd[0] * was.fwd[0] + s.fwd[1] * was.fwd[1] < 0.98f)) {
                was = s; const float chest[3] = {s.pos[0], s.pos[1] + 0.75f * s.height, s.pos[2]}, knees[3] = {s.pos[0], s.pos[1] + std::max(0.4f, 0.25f * s.height), s.pos[2]};
                for (int i = 0; i < psp_vr::kSeats; i++) { float eye[3]; psp_vr::seat_before(s, i, eye); was.clear[i] = std::min(dissidia_stage_clear(chest, eye, 0.3f), dissidia_stage_clear(knees, eye, 0.2f)); }
                if (ENV_HOT("PSPRECOMP_ENTRCAM_LOG")) { std::fprintf(stderr, "[VRSEAT] speaker %08X at %.1f %.1f %.1f, free:", s.id, s.pos[0], s.pos[1], s.pos[2]); for (const float c : was.clear) std::fprintf(stderr, " %.2f", c); std::fprintf(stderr, "\n"); }
            }
            std::copy(was.clear, was.clear + psp_vr::kSeats, s.clear);
            psp_vr::set_speaker(s);
        }
        // a tag-in in the middle of the fight: the game's camera goes to the newcomer (camera.cpp entr_frame), which views 1 and 2 only show in the window
        const bool entrance = in_fight() && !film && g_dissidia_entr_actor && dissidia_tagteam_age() < g_dissidia_entr_until;
        // the final hit: the game's own finish (phase 4), or the tag team's for an extra fighter, which plays inside the fight. The same window, whoever did it
        const bool killcam = in_fight() && (r32(bo + 72u) == 4u || dissidia_tagteam_killcam());
        psp_vr::set_burst(in_battle && (burst || film), in_battle && (burst || entrance || killcam));   // (after set_men: it needs them)
        psp_vr::set_hud_split(in_battle && !g_hud_pause_hold && (burst || in_fight()));   // VR: the parts float on their own
        if (burst && burst_mode == 0) ge_draw_hud_sides_off();
        else if (in_battle && !g_hud_pause_hold) ge_draw_note_hud_sides();
        // not the intro, the victory / defeat scene or the results (docs/battle-engine/camera-hud.md); EX Bursts and summon
        // cut-ins too: the 30 Hz logic stays on and clock-paced through them (l30_active)
        const uint32_t ph = overlay_id() == 1 ? dissidia_rb_battle_phase() : 0;
        psp_display_set_clock_fight((ph == 3 || (ph == 4 && dissidia_tagteam_mid_finish())) && l30_active() && l30_clock_paced() && !g_hud_pause_hold && !on_world_map());
    }
    psp_settings_set_in_game(overlay_id() == 1, overlay_id() == 1 ? dissidia_split_planned() : 0);   // the battle overlay is loaded: Settings > Render Scale (In Game), else (Menus)
    fighter_log_frame();
    task_dump_frame();
    {   // PSPRECOMP_L30_PRIMLOG=<n> (diagnostic): GE prims per frame for n frames once 30 Hz logic runs ("G" gameplay frame, "d" drawn-only)
        static int left = [] { const char* e = ENV_HOT("PSPRECOMP_L30_PRIMLOG"); return e ? std::atoi(e) : 0; }();
        static int last = 0;
        if (left > 0 && l30_active() && g_battle_age > 600.f) {
            int prims = 0; ge_draw_get_stats(nullptr, &prims, nullptr, nullptr, nullptr);
            std::fprintf(stderr, "[L30PRIM] %s %d\n", g_logic_step > 0.0f ? "G" : "d", prims - last);
            last = prims; left--;
        }
    }
    combo_frame();
    if (g_battle_age > 420.f) g_ai_armed = true; else if (overlay_id() != 1) g_ai_armed = false;
    for (int i = 0; i < 4; i++) {
        const uint32_t scr = (g_fighters[i] && ok(g_fighters[i])) ? (r32(g_fighters[i] + 0x540u) & 0xFFFFu) : 0xFFFFu;
        g_action_new[i] = scr != 0xFFFFu && scr != g_prev_scr[i];
        if (scr != g_prev_scr[i] && g_fighters[i] && human_jecht(g_fighters[i])) g_grid_anchor = g_tick;   // the next update is the first read of the new move's grid
        g_prev_scr[i] = scr;
    }
    if (g_ip_paused && (g_replay || l30_active())) { g_ip_paused = false; g_ip_gen += 16; }   // the frame before was not recorded: nothing to blend the first one with
    l30_rng_back();
    if (g_replay && !g_rv_n && ok(timer)) {   // every frame is a gameplay frame, and its list is recorded (the list handed over next is the one of the frame that just ran, see below)
        // Online the 30 Hz logic stays on beside the replay (l30_active), and what it was last told would last as long as the replay: switched on after a
        // drawn-only pass, no fighter stepped for 12 s and the other player saw "Connection lost". PSPRECOMP_REPLAY_STEP_OLD=1: as before.
        static const bool step_old = ENV_HOT("PSPRECOMP_REPLAY_STEP_OLD") != nullptr;
        if (!step_old) g_l30_logic_now = true;
        wrf(timer + 0x18u, 2.0f);
        GeInterpTag tag; tag.gen = ++g_ip_gen; tag.seq = ++g_ip_seq; tag.phase = 1.0f; tag.record = tag.take = true;
        ge_interp_set_frame(g_l30_list_tag);
        g_l30_list_tag = tag;
    } else if (l30_active() && ok(timer)) {   // 30 Hz logic: the next frame is a gameplay frame (step 2) or a drawn-only one (step 0)
        static const bool timing = ENV_HOT("PSPRECOMP_L30_TIMING") != nullptr;   // diagnostic: frame time by position in the 30 Hz frame
        if (timing) {
            using clk = std::chrono::steady_clock;
            static clk::time_point last{}; static double sum[8] = {}, mx[8] = {}; static uint64_t cnt[8] = {}, late[8] = {}, frames = 0;
            const clk::time_point t = clk::now();
            static int since = 0; since = g_l30_logic_now ? 0 : std::min(since + 1, 7);
            const int ph = since;   // 0 = the gameplay frame that just ended
            if (last.time_since_epoch().count()) {
                const double ms = std::chrono::duration<double, std::milli>(t - last).count();
                sum[ph] += ms; cnt[ph]++; mx[ph] = std::max(mx[ph], ms); if (ms > 1000.0 / g_rate * 1.5) late[ph]++;
                if (++frames % 240 == 0) {
                    std::fprintf(stderr, "[L30T] %d fps, frame time by position (0 = gameplay):", g_rate);
                    for (int i = 0; i < std::min(8, g_rate / 30); i++) {
                        std::fprintf(stderr, " %d: avg %.2f max %.1f late %llu |", i, cnt[i] ? sum[i] / cnt[i] : 0.0, mx[i], (unsigned long long)late[i]);
                        sum[i] = mx[i] = 0; cnt[i] = late[i] = 0;
                    }
                    std::fprintf(stderr, " UI updates %llu / %llu, effect steps %llu / %llu (gameplay / drawn-only frames)\n",
                                 (unsigned long long)g_l30_calls[0][0], (unsigned long long)g_l30_calls[0][1], (unsigned long long)g_l30_calls[1][0], (unsigned long long)g_l30_calls[1][1]);
                    std::memset(g_l30_calls, 0, sizeof g_l30_calls);
                }
            }
            last = t;
        }
        const bool next_logic = l30_decide_next();
        const float next_phase = g_l30_next_phase;
        const double next_t_ms = g_l30_next_t_ms;
        {
            const double t = l30_now_ms();
            if (g_l30_end_ms > 0 && g_l30_logic_now) g_l30_last_logic_ms = t - g_l30_end_ms;
            if (g_l30_end_ms > 0 && g_log) {   // stats of the frame that just ended (it was a gameplay frame when g_l30_logic_now)
                const double d = t - g_l30_end_ms; L30Stat& st = g_l30_stat[g_l30_logic_now ? 0 : 1];
                st.n++; st.sum += d; st.mx = std::max(st.mx, d); const bool slow = d >= 45.0; if (slow) st.slow++;
                if (slow && g_l30_prev_was_slow) g_l30_slow_after_slow++;
                g_l30_prev_was_slow = slow;
                { static struct { double d, lag; bool g; } ring[12]; static int rh = 0; static double last_dump = 0;
                  ring[rh++ % 12] = {d, t - g_l30_due_ms, g_l30_logic_now};
                  if (g_l30_logic_now && g_l30_run >= 3 && t - last_dump > 3000) { last_dump = t; std::fprintf(stderr, "[L30B] burst:"); for (int i = 0; i < 12; i++) { const auto& r = ring[(rh + i) % 12]; std::fprintf(stderr, " %c%.0f(lag%.0f)", r.g ? 'G' : 'd', r.d, r.lag); } std::fprintf(stderr, "\n"); } }
                if (g_l30_logic_now && g_l30_prev_slow_tick) g_l30_slow_then_tick++;
                g_l30_prev_slow_tick = g_l30_logic_now && d >= 30.0;
                if (g_l30_logic_now) { g_l30_run++; g_l30_run_max = std::max(g_l30_run_max, g_l30_run); } else g_l30_run = 0;
                static const double sp = [] { const char* e = ENV_HOT("PSPRECOMP_SPIKE_MS"); return e && e[0] ? std::atof(e) : 100.0; }();
                if (sp > 0 && d >= sp) std::fprintf(stderr, "[L30T] %.1f ms %s frame, gameplay run %u, due lag %.1f ms, slipped %llu\n", d, g_l30_logic_now ? "GAMEPLAY" : "drawn-only", g_l30_run, t - g_l30_due_ms, (unsigned long long)g_l30_slipped);
            }
            if (g_l30_end_ms > 0 && t - g_l30_end_ms < 100.0) g_unl_frame_ms += (std::min(t - g_l30_end_ms, 33.0) - g_unl_frame_ms) * 0.05;
            g_l30_end_ms = t;
        }
        g_l30_frame++;
        g_l30_logic_now = next_logic;
        wrf(timer + 0x18u, g_l30_logic_now ? 2.0f : 0.0f);   // the coming frame's step (read directly by 85 battle sites); the global step follows via global_step_hook
        // The renderer blends draws between the last two gameplay frames (ge_interp_set_frame). A frame's display list
        // is submitted right after this hook, so the tag published here is the one computed at the previous frame end,
        // which describes the frame that just ran; publishing the coming frame's tag would tag every list with the next
        // frame's step and make the camera stutter.
        if (g_l30_logic_now) g_ip_gen++;
        GeInterpTag tag; tag.gen = g_ip_gen; tag.seq = ++g_ip_seq; tag.phase = next_phase; tag.record = g_l30_logic_now; tag.t_ms = next_t_ms;
        if (g_rate <= 30 && !g_replay) tag = GeInterpTag{};   // online at 30: nothing to blend
        if (g_replay) tag.record = tag.take = true;   // (split screen: every view of a gameplay frame is recorded)
        ge_interp_set_frame(g_l30_list_tag);
        static const bool iptrace2 = [] { const char* e = ENV_HOT("PSPRECOMP_INTERP_TRACE"); return e && std::atoi(e) >= 2; }();   // where the frame end falls among the lists (psp_ge_draw.cpp [IPL])
        if (iptrace2 && g_battle_age > 600.f) std::fprintf(stderr, "[IPF] frame end tick %llu: list tag seq %u rec %d; next frame seq %u gen %u rec %d phase %.3f\n", (unsigned long long)g_tick,
                                                             g_l30_list_tag.seq, g_l30_list_tag.record ? 1 : 0, tag.seq, tag.gen, tag.record ? 1 : 0, tag.phase);
        g_l30_list_tag = tag;
        if (!g_l30_logic_now) l30_rng_keep();   // the coming frame is drawn-only
    } else if (ok(timer) && online_prestep()) wrf(timer + 0x18u, 2.0f);   // the next frame holds the fighters' first update (see online_prestep)
    else if (g_rate > 60 && ok(timer)) wrf(timer + 0x18u, step_for(g_rate, ++g_step_idx));   // the frame waited for one (short) vblank: dt = 60 / rate (exact steps above)
    if (!g_replay && !l30_active()) {   // nothing is blended, but the frames keep their numbers: the HUD's layer goes with the picture of its frame (dissidia_frame_gen)
        GeInterpTag ran, next; ran.gen = g_l30_list_tag.gen; next.gen = ++g_ip_gen;
        ge_interp_set_frame(ran); g_l30_list_tag = next; g_ip_paused = true;
    }

    if (g_log && ok(timer)) {
        const int64_t t = now_ms();
        if (!g_win_t0) g_win_t0 = t;
        g_win_frames++;
        if (l30_active() && g_logic_step > 0.0f) g_win_logic++;
        g_frame_no++;
        if (t - g_win_t0 >= 5000) {
            const int pose_n = g_pose_changed + g_pose_same;
            std::fprintf(stderr, "[FPS] logic %.1f Hz, interval %d, dt %.2f, step %.2f, overlay %u; body poses changed on %d of %d "
                         "frame-to-frame checks (%.0f%%); press latch: %u calls, %u edges, %u latched, %u dropped\n",
                         g_win_frames * 1000.0 / double(t - g_win_t0), g_interval, rdf(timer + 0x18u), rdf(FRAME_STEP),
                         overlay_id(), g_pose_changed, pose_n, pose_n ? 100.0 * g_pose_changed / pose_n : 0.0,
                         g_press_calls, g_press_edges, g_press_latched, g_press_dropped);
            if (l30_active()) std::fprintf(stderr, "[FPS] 30 Hz logic: %.2f gameplay frames per second (%.1f frames per second drawn%s)\n", g_win_logic * 1000.0 / double(t - g_win_t0),
                                           g_win_frames * 1000.0 / double(t - g_win_t0), psp_display_unlocked() ? ", unlocked" : "");
            if (l30_active()) { const L30Stat &a = g_l30_stat[0], &b = g_l30_stat[1];
                std::fprintf(stderr, "[L30S] gameplay frames %u avg %.2f max %.1f ms slow %u | drawn-only %u avg %.2f max %.1f ms slow %u | max consecutive gameplay frames %u, slow-after-slow %u, slow(>=30ms) tick directly followed by a tick %u, slipped total %llu\n",
                             a.n, a.n ? a.sum / a.n : 0.0, a.mx, a.slow, b.n, b.n ? b.sum / b.n : 0.0, b.mx, b.slow, g_l30_run_max, g_l30_slow_after_slow, g_l30_slow_then_tick, (unsigned long long)g_l30_slipped);
                { double tms = 0; uint64_t tn = 0; dissidia_tagteam_acc_take(&tms, &tn); if (tn) std::fprintf(stderr, "[L30S] tag team hooks: %.2f ms per frame (%llu steps in 5 s)\n", tms / double(a.n + b.n ? a.n + b.n : 1), (unsigned long long)tn); }
                g_l30_stat[0] = g_l30_stat[1] = L30Stat{}; g_l30_run_max = 0; g_l30_slow_after_slow = 0; g_l30_slow_then_tick = 0; }
            g_win_logic = 0;
            g_win_t0 = t;
            g_win_frames = 0;
            g_pose_changed = g_pose_same = 0;
            fx_log_window();
        }
    }
    if (g_replay || rb_list) hand_over_list(rdram, ctx);
    flip = l30_now_ms() - psp_display_wait_end_ms();
    if (g_rv_pass == 0) psp_display_deferred_wait();   // (the other views of a gameplay frame follow it at once)
    tick = l30_now_ms();
}

// The 2D layer's root task (FUN_088D15BC -> FUN_088CED50 -> FUN_088D16F4: the battle HUD and the other UI): the GU
// list's write pointer at its entry (GU context *0x09AF6830 +8) is where the HUD begins in the list; the renderer copies
// the scene there (psp_ge_draw.h). Reads only. Battles only: menus and movies are never split.
// Floating texts and damage numbers are drawn inside the scene task (effect manager FUN_0885A41C -> FUN_08859194 "CRITICAL"
// etc., then FUN_0885883C digits; through-mode sprites), so a frame that has some is split there; what the effect manager draws
// after them goes into the HUD layer too (traced: nothing 3D).
void mark_hud() {
    const uint32_t gu = overlay_id() == 1 && !dissidia_rb_resim_active() ? r32(0x09AF6830u) : 0u;
    if (ok(gu)) ge_draw_set_hud_mark(r32(gu + 8u));
}
FuncPtr g_orig_hud_2d = nullptr, g_orig_popups = nullptr, g_orig_texts = nullptr;
// Both draw nothing unless their "on" byte and their entry count are set: +0x2A8 / +0x2A4 (texts), +0x338 / +0x334 (numbers).
void mark_if_drawing(const recomp_context* ctx, uint32_t on, uint32_t count) {
    const uint32_t p = static_cast<uint32_t>(ctx->r[4]);
    if (ok(p) && g_ram[psp_off((p + on))] && r32(p + count)) mark_hud();
}
void texts_hook(uint8_t* rdram, recomp_context* ctx) { mark_if_drawing(ctx, 0x2A8u, 0x2A4u); g_orig_texts(rdram, ctx); }
void popup_hook(uint8_t* rdram, recomp_context* ctx) { mark_if_drawing(ctx, 0x338u, 0x334u); g_orig_popups(rdram, ctx); }
void hud_2d_hook(uint8_t* rdram, recomp_context* ctx) {
    mark_hud();
    g_orig_hud_2d(rdram, ctx);
}

// Slow motion (hit stops, assist and summon cut-ins, EX bursts) replaces the global step with the slow-motion object's
// value (+0), also subtracted from its time left (+4) each frame, in units where a 30 Hz frame is 2.0. So the value is
// scaled by ticks / 2 for the update, then put back, or slow motion runs too fast above 30 fps.
void slowmo_frame_hook(uint8_t* rdram, recomp_context* ctx) {
    dissidia_tt_chase_latch();
    const uint32_t obj = r32(SLOWMO_PTR);
    if (g_ticks == 2.0f || !ok(obj) || dissidia_rb_resim_active()) { g_orig_slowmo(rdram, ctx); return; }   // (a re-simulated frame is a 30 Hz gameplay frame: no per-machine tick scaling)
    const float was = rdf(obj);
    wrf(obj, was * g_ticks * 0.5f);
    g_orig_slowmo(rdram, ctx);
    wrf(obj, was);
}

// UI animation step. FUN_088CF550 stores the UI animations' step (0x089D7834): 0 while paused, the frame dt when the UI
// manager's flag +33 is set, else a FIXED 1.0 per update, written for 30 updates a second. The stepper FUN_088DA520 is
// the only reader, so the fixed step is scaled by ticks / 2 for its call and put back. PSPRECOMP_UI_STEP=0 turns it
// off.
bool g_ui_step = true;
// 30 Hz logic: the UI update runs on gameplay frames only, as on the PSP, because HUD sequences that count updates or
// wait on gameplay misbehave when run every frame. The HUD is still drawn every frame. PSPRECOMP_L30_UI=every: run it
// every frame with scaled steps.
FuncPtr g_orig_ui_update = nullptr;
uint64_t g_ui_live_calls = 0;   // (dissidia_ui_live_calls)
bool g_ui_forced = false;       // (dissidia_ui_run_between)
bool l30_ui_every() { static const bool e = [] { const char* v = ENV_HOT("PSPRECOMP_L30_UI"); return v && !std::strcmp(v, "every"); }(); return e || dissidia_tagteam_split_views() > 0; }   // (split screen: every view's HUD is made in its own frame)
void ui_update_hook(uint8_t* rdram, recomp_context* ctx) {
    { static int n = 0; if (n < 3 && ENV_HOT("PSPRECOMP_ROLLBACK_ATTR")) { const uint32_t t = ::dissidia_rb_cur_task(); if (t) { n++; std::fprintf(stderr, "[ATTR] UI update FUN_088CF550 runs inside root task %08X\n", t); } } }
    if (l30_active() && !g_l30_logic_now && !l30_ui_every() && !dissidia_rb_resim_active() && !g_ui_forced) return;   // (a rollback's re-simulated frames are gameplay frames: the UI steps once per frame there too)
    g_ui_live_calls += !dissidia_rb_resim_active();
    dissidia_split_ev("UI update", g_l30_logic_now);
    g_orig_ui_update(rdram, ctx);
}
// Split screen: the UI runs once per drawn view. The drawn frames of one gameplay frame share its step in quarters (exact
// in the UI's arithmetic), by the number of frames the last gameplay frame had, so HUD messages last as long as they
// should at any frame rate. Never 0: the UI takes that as paused and keeps the previous view's fighters.
float split_ui_step() {
    static int in = 0, len = 4;
    if (g_l30_logic_now) { if (in > 0) len = std::clamp(in, 1, 4); in = 0; }
    const int j = std::min(in++, 3);
    const int q = j < len ? (j + 1) * 4 / len - j * 4 / len : 1;
    return static_cast<float>(q) * 0.25f;
}
void ui_param_hook(uint8_t* rdram, recomp_context* ctx) {
    if (l30_active()) g_l30_calls[0][g_l30_logic_now ? 0 : 1]++;
    // 30 Hz logic: where the UI update still runs on every frame, its fixed steps are scaled by 30 / rate as at a
    // native high rate. The exact 1/256-tick steps (step_for) are used so that a HUD animation waiting to land on its
    // end value does not miss it.
    static uint64_t ui_idx = 0;
    const float k = l30_active() ? (dissidia_tagteam_split_views() > 0 ? split_ui_step() : l30_ui_every() ? step_for(g_rate, ui_idx++) * 0.5f : 1.0f) : g_ticks * 0.5f;
    const uint32_t mgr = r32(UI_MGR_PTR);
    const uint32_t ovl = overlay_id();
    if (!g_ui_step || k == 1.0f || (ovl != 1 && ovl != 2) || !ok(mgr) || g_ram[psp_off((mgr + 33u))] != 0 || g_ram[psp_off((mgr + 34u))] != 0) { g_orig_ui_param(rdram, ctx); return; }
    const float was = rdf(UI_STEP);
    wrf(UI_STEP, was * k);
    g_orig_ui_param(rdram, ctx);
    wrf(UI_STEP, was);
}

// Root motion across a loop. A looping motion (Kain's Sky Spear dive, Sky Rave: a 12-tick loop of travel) moves the
// fighter by the change of the root bone's pose each tick. On the last tick before the loop wraps, that change is minus
// the whole loop's travel; 30 Hz steps by 2 and never lands on that tick, but 60 Hz and above does. A change far larger
// than the previous tick's is dropped there. Player layout (FUN_08830444): +112 range end, +116 previous time, +120
// time, +16..31 root motion.
void root_motion_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t player = static_cast<uint32_t>(ctx->r[4]);
    if (!ok(player)) { g_orig_rootmotion(rdram, ctx); return; }
    static struct { uint32_t player; float mag; } last[8];
    static int next = 0;
    auto slot = [&]() -> float& {
        for (auto& l : last) if (l.player == player) return l.mag;
        last[next & 7] = {player, 0.f};
        return last[next++ & 7].mag;
    };
    const float t = rdf(player + 120u), pt = rdf(player + 116u), end = rdf(player + 112u);
    uint8_t saved[16];
    std::memcpy(saved, g_ram + psp_off((player + 16u)), 16);
    g_orig_rootmotion(rdram, ctx);
    float d[3];
    for (int i = 0; i < 3; i++) d[i] = rdf(player + 16u + 4u * i) - [&] { float f; std::memcpy(&f, saved + 4 * i, 4); return f; }();
    const float mag = std::max(std::fabs(d[0]), std::max(std::fabs(d[1]), std::fabs(d[2])));
    float& prev_mag = slot();
    const bool last_before_wrap = g_ticks != 2.0f && t >= pt && t + g_ticks >= end - 0.001f && end > 0.f;
    const bool spike = last_before_wrap && mag > 0.5f && mag > 3.f * std::max(prev_mag, 0.05f);
    if (g_fighter_log && g_rm_log_left > 0 && (spike || mag > 2.f)) {
        g_rm_log_left--;
        std::fprintf(stderr, "[ROOTMOTION] player %08X tick=%llu time=%.3f prev=%.3f end=%.3f delta=(%.3f,%.3f,%.3f) last_mag=%.3f spike=%d\n", player,
                     (unsigned long long)g_tick, t, pt, end, d[0], d[1], d[2], prev_mag, spike ? 1 : 0);
    }
    if (spike) gw_memcpy(g_ram, g_ram + psp_off((player + 16u)), saved, 16);   // keep what was accumulated before
    else prev_mag = mag;
}


// FUN_08A2C960(out, ctrl, actor): the movement of a steered ground move (Squall's Revolver Drive rush: timeline op
// 0x0225, actor controller +0x3A4). It writes how far the actor moves THIS UPDATE and never reads the frame time, so
// the returned vector is scaled by the frame time (dt 2 = 30 Hz) or the rush goes too fast above 30 fps.
void steer_move_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t out = static_cast<uint32_t>(ctx->r[4]);
    g_orig_steer_move(rdram, ctx);
    const uint32_t timer = r32(TIMER_PTR);
    const float dt = ok(timer) ? rdf(timer + 0x18u) : 2.f;
    if (dt > 0.f && dt < 2.f && ok(out)) for (uint32_t i = 0; i < 3; i++) wrf(out + 4 * i, rdf(out + 4 * i) * dt * 0.5f);
}

void pad_set_hook(uint8_t* rdram, recomp_context* ctx) {
    const float step = rdf(FRAME_STEP);
    const uint32_t mgr = r32(PAD_MGR_PTR);
    if (step > 0.f && step < 2.f && ok(mgr)) {   // the repeat timer always counts down >= 2 per call
        const float delay = rdf(mgr + 0x25Cu), every = rdf(mgr + 0x260u), k = 2.f / step;
        wrf(mgr + 0x25Cu, delay * k);
        wrf(mgr + 0x260u, every * k);
        g_orig_pad(rdram, ctx);
        wrf(mgr + 0x25Cu, delay);
        wrf(mgr + 0x260u, every);
        return;
    }
    g_orig_pad(rdram, ctx);
}

// PSPRECOMP_ASSIST_LOG=1: log each actor's time step whenever it changes (debug aid for actors that run at the
// wrong speed): address, kind (actor+0x542, roster.cpp ACT_KIND: 0 fighter, 1 assist, 3 summoned), own-clock flag, both clocks, the step the game
// gets and the global step. Capped, so a long battle does not flood the log.
bool g_actor_log = false;
// PSPRECOMP_FIGHTER_LOG=1: one line per frame for each fighter that is in an action (script id != 0xFFFF): height, the
// floor height the game keeps for it (+0x2E4), flags (+0x380) and a few fields that moved while an attack misbehaved.
int g_fighter_log_left = 40000;

// Press latch (PSPRECOMP_PRESS_LATCH=0 turns it off). FUN_08AB399C's "pressed this update" lasts one update, so above
// 30 Hz timed chain inputs get harder to hit. A press is therefore reported for 2 / step updates, while the fighter has
// not started another action: the press that starts a move must not count again for its early-press lockout (event
// 0x004C).
bool g_press_latch = true;
float g_press_ms = 33.4f;   // PSPRECOMP_PRESS_LATCH=<ms>: how long a press counts (default one PSP update; 0 = off)
struct PressEntry { uint32_t obj = 0, bit = 0, actor = 0, scr = 0; uint64_t tick = 0; };
PressEntry g_press[48];
uint32_t actor_of_pad(uint32_t pad) {   // the fighter whose controller (actor+0x5C4) owns this virtual pad (controller+0x53C)
    for (uint32_t a : g_fighters) {
        if (!a || !ok(a)) continue;
        const uint32_t ctrl = r32(a + 0x5C4u);
        if (ok(ctrl) && ctrl + 0x53Cu == pad) return a;
    }
    return 0;
}
// AI off (PSPRECOMP_TEST_AI_OFF=1): the virtual pad (obj: +4 state, +8 pending, +12 previous) is fed by the human's pad
// and the CPU's AI through the same bit setters, FUN_08AB387C (state) and FUN_08AB38C4 (pending). For the CPU fighter's
// pad they do nothing.
constexpr uint32_t PAD_SET_STATE = 0x08AB387Cu, PAD_SET_PENDING = 0x08AB38C4u;
FuncPtr g_orig_pad_set_state = nullptr, g_orig_pad_set_pending = nullptr;
bool ai_off_blocks(uint32_t pad) {
    const uint32_t a = actor_of_pad(pad);
    if (a && ::dissidia_tagteam_pad_blocked(a)) return true;
    if (!g_test_ai_off || !g_gt_started) return false;
    return a && a != test_player();
}
void pad_set_state_hook(uint8_t* rdram, recomp_context* ctx) {
    { static const bool lg = ENV_HOT("PSPRECOMP_TTLOCK_PADLOG") != nullptr; if (lg) std::fprintf(stderr, "[PADSET] state pad %08X (actor %08X) a1 %08X a2 %08X\n", static_cast<uint32_t>(ctx->r[4]), actor_of_pad(static_cast<uint32_t>(ctx->r[4])), static_cast<uint32_t>(ctx->r[5]), static_cast<uint32_t>(ctx->r[6])); }
    if (ai_off_blocks(static_cast<uint32_t>(ctx->r[4]))) { ctx->r[2] = 0; return; }
    g_orig_pad_set_state(rdram, ctx);
}
void pad_set_pending_hook(uint8_t* rdram, recomp_context* ctx) {
    { static const bool lg = ENV_HOT("PSPRECOMP_TTLOCK_PADLOG") != nullptr; if (lg) std::fprintf(stderr, "[PADSET] pending pad %08X (actor %08X) a1 %08X a2 %08X\n", static_cast<uint32_t>(ctx->r[4]), actor_of_pad(static_cast<uint32_t>(ctx->r[4])), static_cast<uint32_t>(ctx->r[5]), static_cast<uint32_t>(ctx->r[6])); }
    if (ai_off_blocks(static_cast<uint32_t>(ctx->r[4]))) { ctx->r[2] = 0; return; }
    g_orig_pad_set_pending(rdram, ctx);
}

void pressed_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]), bit = static_cast<uint32_t>(ctx->r[5]);
    g_orig_pressed(rdram, ctx);
    {   static const bool lg = ENV_HOT("PSPRECOMP_EXB_LOG") != nullptr; static uint32_t seen[64]; static int ns = 0;
        if (lg && overlay_id() == 1 && ok(r32(0x08A405E0u))) {
            const uint32_t ph = r32(r32(0x08A405E0u) + 632u); const uint32_t key = ph * 64u + (bit & 63u) + (g_exb_in ? 4096u : 0u);
            bool k = false; for (int i = 0; i < ns; i++) if (seen[i] == key) k = true;
            if (!k && ph && ns < 64) { seen[ns++] = key; std::fprintf(stderr, "[EXBT] pressed(08AB399C) obj=%08X bit=%u phase=%u in=%d gt=%.0f\n", obj, bit, ph, g_exb_in ? 1 : 0, g_gt_ms); } } }
    if (g_exb_log_on && (ctx->r[2] & 1) && overlay_id() == 1 && ok(r32(0x08A405E0u)) && r32(r32(0x08A405E0u) + 632u) != 0)
        std::fprintf(stderr, "[EXBG] bt=%.0f pad-edge pad=%08X(ctrl %08X) bit=%u owner=%08X in=%d\n", g_play_ms - g_exb_t0, obj, obj - 0x53Cu, bit, actor_of_pad(obj), g_exb_in ? 1 : 0);
    {   static const bool lg3 = [] { const char* v = ENV_HOT("PSPRECOMP_EXB_LOG"); return v && v[0] == '3'; }();   // =3: every pad bit test (08AB399C) during a burst, counted by (pad, bit): calls / true
        if (lg3 && overlay_id() == 1) {
            static struct { uint32_t obj, bit; unsigned calls, tr, in; } tab[64]; static int nt = 0; static double lastp = 0;
            int k = 0; while (k < nt && !(tab[k].obj == obj && tab[k].bit == bit)) k++;
            if (k == nt && nt < 64) { tab[nt] = {obj, bit, 0, 0, 0}; nt++; }
            if (k < 64) { tab[k].calls++; if (ctx->r[2] & 1) tab[k].tr++; if (g_exb_in) tab[k].in++; }
            if (g_play_ms - lastp > 2000) { lastp = g_play_ms; for (int i = 0; i < nt; i++) std::fprintf(stderr, "[EXBP3] pad %08X bit %u: %u calls (%u in gated) %u true\n", tab[i].obj, tab[i].bit, tab[i].calls, tab[i].in, tab[i].tr); std::fprintf(stderr, "[EXBP3] --\n"); }
        } }
    g_press_calls++;
    if (g_exb_in || g_exb_poll) return;   // the EX Burst keeps its own edges (sticky): a latched press would count once per run and again from the sticky flag
    if (!g_press_latch || g_ticks >= 2.0f || overlay_id() != 1) return;
    const uint64_t window = static_cast<uint64_t>(g_press_ms * 0.001f * 60.0f / g_ticks + 0.5f);   // updates a press stays "pressed"
    PressEntry* free_slot = nullptr;
    PressEntry* mine = nullptr;
    for (auto& e : g_press) {
        if (e.obj == obj && e.bit == bit) { mine = &e; break; }
        if (!free_slot && (!e.obj || g_tick - e.tick > 16)) free_slot = &e;
    }
    if (ctx->r[2] & 1) {   // a real edge: remember it
        PressEntry* e = mine ? mine : free_slot;
        if (!e) return;
        const uint32_t a = actor_of_pad(obj);
        *e = PressEntry{obj, bit, a, a ? (r32(a + 0x540u) & 0xFFFFu) : 0u, g_tick};
        g_press_edges++;
        return;
    }
    if (!mine || g_tick == mine->tick || g_tick - mine->tick >= window) return;
    if (mine->actor && (!ok(mine->actor) || (r32(mine->actor + 0x540u) & 0xFFFFu) != mine->scr)) { mine->obj = 0; g_press_dropped++; return; }   // a new action began
    ctx->r[2] = 1;
    g_press_latched++;
}


uint32_t g_objects[12] = {};      // assists (kind 1), summoned / thrown objects (3, 6 ...): PSPRECOMP_FIGHTER_LOG logs their motion time
float g_object_time[12] = {};
int g_object_log_left = 30000;
// PSPRECOMP_FIGHTER_DUMP=1 (with PSPRECOMP_FIGHTER_LOG=1): every update, each fighter's state words that changed
// (offset, old -> new, hex and float) over the position, input-flag and action-state ranges. Finds counters that tick
// per update instead of by dt and the fields behind a move's speed.
bool g_fighter_dump = false;
int g_fighter_dump_left = 400000;
uint32_t g_dump_prev[4][0x1400 / 4] = {};
uint32_t g_dump_prev_actor[4] = {};
void fighter_dump_frame() {
    if (!g_fighter_dump) return;
    static uint32_t ranges[][2] = {{0x20, 0x140}, {0x180, 0x200}, {0x380, 0x3A0}, {0x540, 0x600}, {0x1A0, 0x1C0}};
    static bool ranged = false;
    if (!ranged) {   // PSPRECOMP_FIGHTER_DUMP_RANGE=<lo>-<hi> (hex actor offsets, below 0x700): dump only that range instead
        ranged = true;
        unsigned lo = 0, hi = 0;
        const char* e = ENV_HOT("PSPRECOMP_FIGHTER_DUMP_RANGE");
        if (e && std::sscanf(e, "%x-%x", &lo, &hi) == 2 && lo < hi && hi <= 0x1400) { ranges[0][0] = lo; ranges[0][1] = hi; for (int k = 1; k < 5; k++) ranges[k][0] = ranges[k][1] = 0; }
    }
    for (int i = 0; i < 4 && g_fighter_dump_left > 0; i++) {
        const uint32_t a = g_fighters[i];
        if (!a || !ok(a)) continue;
        const uint32_t scr = r32(a + 0x540u) & 0xFFFFu;
        if (scr == 0xFFFFu && !g_test_on) continue;
        const bool fresh = g_dump_prev_actor[i] != a;
        g_dump_prev_actor[i] = a;
        for (const auto& rg : ranges)
            for (uint32_t off = rg[0]; off < rg[1] && g_fighter_dump_left > 0; off += 4) {
                const uint32_t v = r32(a + off);
                uint32_t& prev = g_dump_prev[i][off / 4];
                if (!fresh && v != prev) {
                    float fo, fn; const uint32_t po = prev; std::memcpy(&fo, &po, 4); std::memcpy(&fn, &v, 4);
                    std::fprintf(stderr, "[FDUMP] t=%llu %08X scr=%u +%03X %08X -> %08X (%g -> %g)\n", (unsigned long long)g_tick, a, scr, off, po, v, fo, fn);
                    g_fighter_dump_left--;
                }
                prev = v;
            }
    }
}
// PSPRECOMP_ASSIST_GAUGE=1 (with FIGHTER_LOG): logs each fighter's assist gauge when it changes. It is a float 0..10000
// at [ctrl+0x52C]+0x18 (ctrl = [[0x089D6A10]+56+4*side]; the HUD reads it in ovl FUN_089E97FC). =2 also arms the write
// watch on the first gauge word that becomes non-zero ([MEM_WATCH] lines).

uint32_t assist_gauge_addr(int side) {   // guest address of a side's assist gauge float, 0 if not there
    const uint32_t base = r32(0x089D6A10u);
    if (!base || !ok(base) || side < 0 || side > 1) return 0;
    const uint32_t pc = r32(base + 56u + 4u * static_cast<uint32_t>(side));
    if (!pc || !ok(pc)) return 0;
    const uint32_t gp = r32(pc + 0x52Cu);
    return gp && ok(gp) ? gp + 0x18u : 0;
}
void assist_gauge_log() {
    static const char* e = ENV_HOT("PSPRECOMP_ASSIST_GAUGE");
    if (!e || !e[0] || e[0] == '0') return;
    static float last[2] = {-1, -1};
    static int armed = 0;
    const uint32_t base = r32(0x089D6A10u);   // per-side controller table (ovl FUN_089E95B0(side) = [base + 56 + 4 * side])
    if (!base || !ok(base)) return;
    for (int i = 0; i < 2; i++) {
        const uint32_t pc = r32(base + 56u + 4u * i);
        if (!pc || !ok(pc)) continue;
        const uint32_t gp = r32(pc + 0x52Cu);
        if (!gp || !ok(gp)) continue;
        if (e[0] == '2' && !armed && g_test_on && i == 0 && g_gt_ms > 100) { armed = 1; psp_mem_watch_set(gp + 0x1Cu); }   // =2: watch side 0's +0x1C
        { // whole gauge struct (0x40 bytes before / after the value), logged when any word changes
            static uint32_t prev[2][24] = {};
            bool diff = false;
            for (int k = 0; k < 24; k++) { const uint32_t w = r32(gp + 4u * k); if (w != prev[i][k]) diff = true; }
            if (diff) {
                std::fprintf(stderr, "[GSTRUCT] gt=%.0f side=%d step=%.3f", g_gt_ms, i, rdf(FRAME_STEP));
                for (int k = 0; k < 24; k++) { const uint32_t w = r32(gp + 4u * k); prev[i][k] = w; float f; std::memcpy(&f, &w, 4); std::fprintf(stderr, " +%02X=%g", 4 * k, std::fabs(f) > 1e-6f && std::fabs(f) < 1e7f ? f : (float)(int32_t)w); }
                std::fprintf(stderr, "\n");
            }
        }
        const float v = rdf(gp + 0x18u);
        if (v == last[i]) continue;
        const bool changed = last[i] >= 0;
        last[i] = v;
        std::fprintf(stderr, "[ASSIST] gt=%.0f side=%d ctrl=%08X gauge=%.2f addr=%08X step=%.3f\n", g_gt_ms, i, pc, v, gp + 0x18u, rdf(FRAME_STEP));
    }
}
void fighter_log_frame() {
    if (!g_fighter_log) return;
    for (int i = 0; i < 12 && g_object_log_left > 0; i++) {   // motion time of the other actors, whenever it changes
        const uint32_t a = g_objects[i];
        if (!a || !ok(a)) continue;
        const float t = rdf(a + 0x1A8u);   // motion player (actor+0x130) time
        if (t == g_object_time[i]) continue;
        g_object_time[i] = t;
        g_object_log_left--;
        std::fprintf(stderr, "[MOTION] gt=%.0f pos=%.3f,%.3f,%.3f t=%llu %08X kind=%u step=%.3f time=%.3f prev=%.3f end=%.3f len=%.3f scr=%u\n", g_gt_ms, rdf(a + 0x110u), rdf(a + 0x114u), rdf(a + 0x118u), (unsigned long long)g_tick, a,
                     (unsigned)g_ram[psp_off((a + 0x542u))], rdf(FRAME_STEP), t, rdf(a + 0x1A4u), rdf(a + 0x1A0u), rdf(a + 0x1BCu),
                     r32(a + 0x540u) & 0xFFFFu);
    }
    fighter_dump_frame();
    assist_gauge_log();
    if (g_fighter_log_left <= 0) return;
    for (uint32_t a : g_fighters) {
        if (!a || !ok(a)) continue;
        const uint32_t scr = r32(a + 0x540u) & 0xFFFFu;
        if (scr == 0xFFFFu && !g_test_on) continue;   // test runs log every frame (the rush of a move can run with no action script id)
        g_fighter_log_left--;
        std::fprintf(stderr, "[FIGHTER] gt=%.0f t=%llu %08X scr=%u cur=%d mt=%.3f step=%.3f pos=%.3f,%.3f y=%.3f floor=%.3f fl=%08X f110=%.3f f114=%.3f f134=%.3f f0F4=%.3f f104=%.3f f144=%.3f vel=%.3f,%.3f,%.3f\n",
                     g_gt_ms, (unsigned long long)g_tick, a, scr, (int)(int16_t)(r32(a + 0x180u) & 0xFFFFu), rdf(a + 0x1A8u), rdf(FRAME_STEP), rdf(a + 0x110u), rdf(a + 0x118u), rdf(a + 0x34u), rdf(a + 0x2E4u), r32(a + 0x380u), rdf(a + 0x110u),
                     rdf(a + 0x114u), rdf(a + 0x134u), rdf(a + 0xF4u), rdf(a + 0x104u), rdf(a + 0x144u), rdf(a + 0xE0u), rdf(a + 0xE4u),
                     rdf(a + 0xE8u));
        // PSPRECOMP_FIGHTER_LOG_HASH=1: FNV-1a over the fighter's whole actor struct (0xC00 bytes: position, HP, motion state, every float, bit
        // for bit) per update, for bit-identity checks between builds (x86-64 baseline vs v3, issue #159).
        static const bool hash_on = [] { const char* e = ENV_HOT("PSPRECOMP_FIGHTER_LOG_HASH"); return e && e[0] == '1'; }();
        if (hash_on) {
            uint64_t h = 1469598103934665603ull;
            for (uint32_t o = 0; o < 0xC00u; o += 4) { const uint32_t w = r32(a + o); if (w >= 0x04000000u && w < 0x0C000000u) continue; /* guest pointer: differs per run */ h ^= w; h *= 1099511628211ull; }
            std::fprintf(stderr, "[FHASH] gt=%.0f %08X %016llX pos=%08X,%08X,%08X\n", g_gt_ms, a, (unsigned long long)h, r32(a + 0x110u), r32(a + 0x114u), r32(a + 0x118u));
        }
    }
}
// Action start step (PSPRECOMP_ACTION_START_STEP=0 turns it off): a move's first update runs with a 30 Hz sized step (2
// ticks), or its timed chain windows open later than on the PSP.
//
// Face textures (FUN_0886E5D0, eyes, mouth): its caller passes trunc(actor step) ticks, which is 0 at 90 / 120 Hz.
// Above 30 Hz the fraction is carried per model (a0); at 30 Hz the call is untouched.
void eye_ticks(uint32_t obj, int ticks);   // below
float g_face_dt = 0.f;        // the last actor step actor_dt_hook returned (the caller truncates it for the face step)
bool g_face_dt_set = false;
struct FaceAcc { uint32_t obj; float frac; uint64_t seen; double win_ms; int ticks, changes; uint32_t cells[8]; };
FaceAcc g_face_acc[32];
bool g_face_log = ENV_HOT("PSPRECOMP_FACE_LOG") != nullptr;
bool g_face_fix = true;   // PSPRECOMP_FACE_STEP=0: pass the game's tick count through (A/B); the log still runs

// PSPRECOMP_FACE_LOG: per model and 5 s of play time, the ticks stepped and how many times a group's cell changed (blinks, mouth shapes).
void face_stats(FaceAcc& s, int ticks) {
    const uint32_t tab = r32(s.obj + 132u);
    if (!ok(tab)) return;
    const uint32_t groups = r32(tab), n = std::min<uint32_t>(r32(tab + 4u), 8u);
    if (!ok(groups)) return;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t cell = r32(groups + i * 96u + 48u);   // u16 u, u16 v
        if (cell != s.cells[i]) { if (s.cells[i] != 0xFFFFFFFFu) s.changes++; s.cells[i] = cell; }
    }
    s.ticks += ticks;
    if (s.win_ms < 0) s.win_ms = g_play_ms;
    if (g_play_ms - s.win_ms >= 5000.0) {
        std::fprintf(stderr, "[FACESTAT] obj=%08X groups=%u ms=%.0f ticks=%d per_s=%.1f cell_changes=%d fps=%d fix=%d\n", s.obj, n, g_play_ms - s.win_ms, s.ticks,
                     s.ticks * 1000.0 / (g_play_ms - s.win_ms), s.changes, g_rate, g_face_fix ? 1 : 0);
        s.win_ms = g_play_ms; s.ticks = 0; s.changes = 0;
    }
}

void face_step_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]);
    const int game_ticks = static_cast<int>(ctx->r[5]);
    const bool have_dt = g_face_dt_set;
    g_face_dt_set = false;
    FaceAcc* slot = nullptr;
    for (auto& a : g_face_acc) if (a.obj == obj) { slot = &a; break; }
    if (!slot) {   // a free slot, else the one seen longest ago
        slot = &g_face_acc[0];
        for (auto& a : g_face_acc) if (!a.obj || a.seen < slot->seen) { slot = &a; if (!a.obj) break; }
        *slot = {obj, 0.f, 0, -1.0, 0, 0, {}};
        for (auto& c : slot->cells) c = 0xFFFFFFFFu;
    }
    slot->seen = g_tick;
    if (g_face_fix && g_ticks < 2.0f && have_dt && std::isfinite(g_face_dt) && g_face_dt >= 0.f && g_face_dt < 64.f &&
        game_ticks == static_cast<int>(g_face_dt)) {
        const float t = slot->frac + g_face_dt;
        const int n = static_cast<int>(t);
        slot->frac = t - static_cast<float>(n);
        ctx->r[5] = n;
    }
    const int stepped = static_cast<int>(ctx->r[5]);
    g_orig_face_step(rdram, ctx);
    if (g_face_log) face_stats(*slot, stepped);
    eye_ticks(obj, stepped);
}

// Stuck eyes (users: a fighter's eyes stay closed, any device, trigger unknown). FUN_0886D618 runs on every draw of a model and
// copies a face group's cell into the model's texture when +0x44 is set, so what the player sees is checked there: an eye group
// (0 / 1) that does not blink for 8 s of its own stepping (a frozen actor does not count) logs one [EYESTUCK] line with the layer that failed. Groups are 0x60 bytes at *(obj + 0x84).
constexpr uint32_t FACE_XFER = 0x0886D618u, FACE_COPY = 0x089A09A8u, FACE_EVENT = 0x08831CECu, FACE_SWAP = 0x0886A54Cu;
FuncPtr g_orig_face_xfer = nullptr, g_orig_face_copy = nullptr, g_orig_face_event = nullptr, g_orig_face_swap = nullptr;
struct EyeCopy { uint32_t src = 0, dst = 0; int bpp = 0, sx = 0, sy = 0, w = 0, h = 0, sstride = 0, dx = 0, dy = 0, dstride = 0; };
struct EyeSeen { uint32_t obj = 0, tab = 0, cell[2] = {}; double change_ms[2] = {}, flag_ms[2] = {-1, -1}, diff_ms[2] = {-1, -1}, hold_ms = -1e9, swap_ms = -1e9, last_ms = 0, check_ms = 0; int ticks[2] = {}, calls = 0; bool told[2] = {}; EyeCopy copy[2]; };
EyeSeen g_eyes[32];
uint32_t g_eye_drawing = 0;   // the model FUN_0886D618 is copying for (FACE_COPY)
int g_eye_rate = 0; double g_eye_rate_ms = -1e9;
EyeSeen* eye_slot(uint32_t obj, bool make) {
    EyeSeen* old = &g_eyes[0];
    for (auto& e : g_eyes) { if (e.obj == obj) return &e; if (e.last_ms < old->last_ms || !e.obj) old = &e; }
    if (!make) return nullptr;
    *old = EyeSeen{}; old->obj = obj; old->last_ms = g_play_ms; for (double& c : old->change_ms) c = g_play_ms; return old;
}
int s16(uint32_t a) { return static_cast<int16_t>(r32(a & ~3u) >> ((a & 2u) * 8u)); }
bool eye_blinks(uint32_t g) {   // the group's default pattern shows more than one cell (its steps end with a jump: low bits set)
    const uint32_t pats = r32(g + 0x58u); const int d = s16(g + 0x50u); if (!ok(pats) || d < 0) return false;
    const uint32_t st = r32(pats + 4u * static_cast<uint32_t>(d)); if (!ok(st)) return false;
    const uint32_t first = r32(st) & 0xFFCu; for (uint32_t i = 0; i < 64; i++) { const uint32_t v = r32(st + 4u * i); if (v & 3u) return false; if ((v & 0xFFCu) != first) return true; }
    return false;
}
bool eye_texels_differ(const EyeCopy& c) {
    if (!c.bpp || !ok(c.src) || c.w <= 0 || c.h <= 0 || c.w > 256 || c.h > 256) return false;
    for (int y = 0; y < c.h; y++) if (std::memcmp(g_ram + psp_off(c.src + static_cast<uint32_t>(((c.sy + y) * c.sstride + c.sx) * c.bpp)), g_ram + psp_off(c.dst + static_cast<uint32_t>(((c.dy + y) * c.dstride + c.dx) * c.bpp)), static_cast<size_t>(c.w * c.bpp)) != 0) return true;
    return false;
}
void eye_ticks(uint32_t obj, int ticks) { if (EyeSeen* e = eye_slot(obj, false)) { for (int& t : e->ticks) t += ticks; e->calls = ticks > 0 ? 0 : e->calls + 1; } }   // (60 ticks a second)
void face_copy_hook(uint8_t* rdram, recomp_context* ctx) {   // (psm, sx, sy, w, h, src stride, src, dx, dy | stack: dst stride, dst): sceGuCopyImage
    if (EyeSeen* e = g_eye_drawing ? eye_slot(g_eye_drawing, false) : nullptr) {
        const uint32_t groups = r32(e->tab), sp = static_cast<uint32_t>(ctx->r[29]);
        for (uint32_t i = 0; i < 2; i++) { const uint32_t g = groups + i * 96u; if (s16(g + 0x44u) == 0 || s16(g + 0x2Cu) == 0) continue;
            EyeCopy c; c.bpp = ctx->r[4] == 3 ? 4 : 2; c.sx = ctx->r[5]; c.sy = ctx->r[6]; c.w = ctx->r[7]; c.h = ctx->r[8]; c.sstride = ctx->r[9]; c.src = static_cast<uint32_t>(ctx->r[10]); c.dx = ctx->r[11]; c.dy = static_cast<int>(r32(sp)); c.dstride = static_cast<int>(r32(sp + 4u)); c.dst = r32(sp + 8u);
            e->copy[i] = c; break; }   // (the groups are copied in order and the flag is cleared after each: the first one still set is this one)
    }
    g_orig_face_copy(rdram, ctx);
}
void face_event_hook(uint8_t* rdram, recomp_context* ctx) {   // a script's face_texture event holds a pattern (closed eyes on purpose)
    if (EyeSeen* e = eye_slot(r32(static_cast<uint32_t>(ctx->r[4]) + 0x394u), false)) e->hold_ms = g_play_ms;
    g_orig_face_event(rdram, ctx);
}
void face_swap_hook(uint8_t* rdram, recomp_context* ctx) {   // the model changes to another form (EX Mode)
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]), was = r32(obj + 0x84u);
    g_orig_face_swap(rdram, ctx);
    if (r32(obj + 0x84u) != was) if (EyeSeen* e = eye_slot(obj, false)) e->swap_ms = g_play_ms;
}
void face_xfer_hook(uint8_t* rdram, recomp_context* ctx) {
    static const char* test = ENV_HOT("PSPRECOMP_TEST_EYESTUCK");   // test aid: break one layer from 20 s of play on: state | pattern | transfer
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]), tab = r32(obj + 0x84u), groups = ok(tab) ? r32(tab) : 0u;
    if (!ok(groups) || overlay_id() != 1 || g_should_exit.load()) { g_orig_face_xfer(rdram, ctx); return; }
    EyeSeen& e = *eye_slot(obj, true); const double now = g_play_ms;
    if (g_eye_rate != g_rate) { g_eye_rate = g_rate; g_eye_rate_ms = now; }
    const bool fresh = e.tab != tab || now - e.last_ms > 1000.0 || now < e.last_ms || dissidia_rb_battle_phase() != 3;   // (another form, not drawn for a while, a new battle, or not the fight itself: a fighter waiting in the intro is drawn but not animated)
    e.tab = tab; e.last_ms = now;
    const uint32_t n = std::min<uint32_t>(r32(tab + 4u), 2u); const bool brk = test && now > 20000.0;
    if (brk) for (uint32_t i = 0; i < n; i++) { const uint32_t g = groups + i * 96u; const uint16_t two = 2;
        if (!std::strcmp(test, "state")) std::memcpy(g_ram + psp_off(g + 0x46u), &two, 2);
        else if (!std::strcmp(test, "pattern")) for (int p = 0; p <= s16(g + 0x48u); p++) { const uint32_t st = r32(r32(g + 0x58u) + 4u * static_cast<uint32_t>(p)); if (p == s16(g + 0x50u) || !ok(st) || (r32(st + 4u) & 3u) == 0) continue; const uint32_t w = static_cast<uint32_t>(p); std::memcpy(g_ram + psp_off(g + 0x24u), &w, 4); break; } }
    if (!(brk && !std::strcmp(test, "transfer"))) { g_eye_drawing = obj; g_orig_face_xfer(rdram, ctx); g_eye_drawing = 0; }
    const bool texels = now - e.check_ms > 500.0; if (texels) e.check_ms = now;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t g = groups + i * 96u, cell = r32(g + 0x30u);
        if (fresh || cell != e.cell[i]) { e.cell[i] = cell; e.change_ms[i] = now; e.ticks[i] = 0; if (fresh) { e.flag_ms[i] = e.diff_ms[i] = -1; e.copy[i] = EyeCopy{}; e.told[i] = false; } }
        if (now - e.hold_ms < 500.0) { e.change_ms[i] = now; e.ticks[i] = 0; e.flag_ms[i] = e.diff_ms[i] = -1; continue; }
        if (s16(g + 0x44u) == 0) e.flag_ms[i] = -1; else if (e.flag_ms[i] < 0) e.flag_ms[i] = now;
        if (texels) { if (!eye_texels_differ(e.copy[i])) e.diff_ms[i] = -1; else if (e.diff_ms[i] < 0) e.diff_ms[i] = now; }
        const bool lost = e.flag_ms[i] >= 0 && now - e.flag_ms[i] > 2000.0, stale = e.diff_ms[i] >= 0 && now - e.diff_ms[i] > 2000.0;
        if (e.told[i] || !(lost || stale || (now - e.change_ms[i] > 8000.0 && (e.ticks[i] >= 480 || e.calls > 8 * g_rate))) || !eye_blinks(g)) continue;
        e.told[i] = true; static int left = 20; if (left-- <= 0) continue;
        const int st = s16(g + 0x46u), cur = s16(g + 0x4Au), def = s16(g + 0x50u);
        const char* layer = lost ? "transfer" : stale ? "texture" : (st != 0 && st != 1) ? "state" : cur != def ? "pattern" : e.ticks[i] == 0 ? "ticks" : "wait";
        std::fprintf(stderr, "[EYESTUCK] obj=%08X group=%u layer=%s want=%d cur=%d default=%d state=%d step=%d left=%d ticks=%d cell=%d,%d fps=%d play=%.0f since: model form %.0f ms, fps change %.0f ms, face event %.0f ms\n",
                     obj, i, layer, static_cast<int>(r32(g + 0x24u)), cur, def, st, s16(g + 0x4Cu), s16(g + 0x4Eu), e.ticks[i], s16(g + 0x30u), s16(g + 0x32u), g_rate, now, std::min(now - e.swap_ms, 9e8), std::min(now - g_eye_rate_ms, 9e8), std::min(now - e.hold_ms, 9e8));
    }
}

int g_actor_log_left = 4000;
struct CoreSeen { uint32_t actor; uint64_t seen; };
CoreSeen g_cores[8];   // kind-6 objects (EX cores) and the gameplay frame (core_clock) they last updated; one that stops updating was picked up
// The EX core's pickup light (psp_screenfx.cpp) is kept alive by counting gameplay frames, not frame ends: a core
// updates on gameplay frames only, and at high frame rates the frame ends between two made the light flicker.
uint64_t core_clock() { static const bool old = ENV_HOT("PSPRECOMP_EXCORE_LIGHT_OLD") != nullptr; return old ? g_tick : g_logic_tick; }
struct ActorSeen { uint32_t actor; float res; int own; };
ActorSeen g_actor_seen[24];

// Tag team call-in: for `ticks` frame ends every fighter but `keep` gets time step 0 (the match is paused while the new
// member makes an entrance). The pause runs on the tag team's battle clock (one step per battle frame), not on frame
// ends, which also run while a lock-step battle waits and differ per machine: that would split the copies.
uint32_t g_pause_keep = 0; float g_pause_from = 0.f, g_pause_until = -1.f;
std::unordered_map<uint32_t, std::pair<float, float>> g_pauseall_seen;   // [PAUSEALL] (actor_dt_hook): per non-fighter actor its first / last update (tag clock)
void pause_match_impl(uint32_t keep, float seconds) { g_pause_keep = keep; g_pause_from = dissidia_tagteam_age(); g_pause_until = seconds > 0.f ? g_pause_from + seconds * 60.f : -1.f; }
bool match_paused_impl() { const float a = dissidia_tagteam_age(); if (a < g_pause_from) g_pause_until = -1.f; return a < g_pause_until; }   // (a new battle: the clock went back)
// PSPRECOMP_MT_SNAP=1 (experiment): a move's motion time (actor +0x1A8) sums the step every update, and at 90 / 150 /
// 180 / 210 fps lands just short of whole ticks, so events fire late. The actor's step is trimmed to land on the step
// lattice. It fixes only about half the late hits. The rehit timer (FUN_0880ACBC) is not the cause.
void mt_snap(uint32_t actor, recomp_context* ctx) {
    if (!g_mt_snap || g_ticks >= 2.0f || !ok(actor)) return;
    const float mt = rdf(actor + 0x1A8u), dt = ctx->f[0];
    if (!(dt > 0.0f) || !(mt >= 0.0f) || mt > 100000.0f) return;
    const double want = static_cast<double>(mt) + dt, k = std::round(want / g_ticks), target = k * static_cast<double>(g_ticks);
    if (std::fabs(want - target) < 1e-3 && std::fabs(dt - g_ticks) < 1e-4) ctx->f[0] = static_cast<float>(target + 1e-5 - mt);
}

// PSPRECOMP_TASK_TRACE=1 (diagnostic): who calls the object update task and the draw task (return addresses), once each per caller.
FuncPtr g_orig_task_exec = nullptr, g_orig_task_draw = nullptr;
void task_note(const char* what, recomp_context* ctx) {
    static uint32_t seen[32]; static int n = 0;
    const uint32_t ra = static_cast<uint32_t>(ctx->r[31]);
    for (int i = 0; i < n; i++) if (seen[i] == ra) return;
    if (n < 32) seen[n++] = ra;
    std::fprintf(stderr, "[TASKTRACE] %s called from ra=%08X a0=%08X tick=%llu bt:", what, ra, static_cast<uint32_t>(ctx->r[4]), (unsigned long long)g_tick);
#ifdef PSPRECOMP_HAVE_BACKTRACE
    void* bt[24]; const int k = backtrace(bt, 24);
    Dl_info di{}; dladdr(reinterpret_cast<void*>(&task_note), &di);
    for (int i = 0; i < k; i++) std::fprintf(stderr, " %lx", static_cast<unsigned long>(reinterpret_cast<uintptr_t>(bt[i]) - reinterpret_cast<uintptr_t>(di.dli_fbase)));
#else
    std::fprintf(stderr, " (not available on this platform)");
#endif
    std::fprintf(stderr, "\n");
}
// PSPRECOMP_TASK_DUMP=<battle ticks> (diagnostic): once the battle has run that long, list the root task list (sys = *(0x089D69A8): list
// *(sys+8192) -> head +4 first task, filter mask sys+8196 / value sys+8200; task: +0 function, +40 flags, +44 priority, +52 next).
void task_dump_frame() {
    static const char* e = ENV_HOT("PSPRECOMP_TASK_DUMP");
    static int dumps = 0;
    if (!e || dumps >= 8 || overlay_id() != 1 || g_tick % static_cast<uint64_t>(std::max(1, std::atoi(e))) != 0) return;   // every <n> frames in the battle overlay
    dumps++;
    const uint32_t sys = r32(0x089D0000u + 27048u);
    if (!ok(sys)) return;
    const uint32_t list = r32(sys + 8192u), mask = r32(sys + 8196u), value = r32(sys + 8200u);
    std::fprintf(stderr, "[TASKDUMP] battle age %.0f sys=%08X list=%08X mask=%08X value=%08X\n", g_battle_age, sys, list, mask, value);
    uint32_t t = ok(list) ? r32(list + 4u) : 0u;
    for (int i = 0; i < 200 && ok(t); i++, t = r32(t + 52u)) {
        std::fprintf(stderr, "[TASKDUMP]   task %08X fn=%08X flags=%08X prio=%d runs=%d words:", t, r32(t), r32(t + 40u), (int)r32(t + 44u), ((r32(t + 40u) & mask) == value) ? 1 : 0);
        for (uint32_t o = 4; o < 40; o += 4) std::fprintf(stderr, " %08X", r32(t + o));
        std::fprintf(stderr, "\n");
    }
}

// PSPRECOMP_TASK_RUNLOG=<frame>,<frame>,... (diagnostic): during those frames (g_tick), every task-runner call (FUN_0888245C(list, mask, value))
// with the tasks of the list: function, flags, and whether this filter runs it.
FuncPtr g_orig_task_run = nullptr;
std::vector<uint64_t> g_runlog_ticks;
bool battle_scene_list(uint32_t list) {   // the battle scene's task list: the one holding the object manager task (FUN_08841798)
    static uint32_t yes = 0, no = 0;
    if (list == yes) return true;
    if (list == no || !ok(list)) return false;
    uint32_t t = r32(list + 4u);
    for (int i = 0; i < 100 && ok(t); i++, t = r32(t + 52u)) if (r32(t) == 0x08841798u) { yes = list; return true; }
    no = list;
    return false;
}
// The network manager task (FUN_0890E794) runs a Communications battle's per-frame pad exchange (FUN_0890D664). It runs
// on logic frames only: on drawn-only frames the handler counted a waiting frame each time and ended the session after
// 900. PSPRECOMP_L30_NET_EVERY_FRAME=1: every frame (tests).
FuncPtr g_orig_net_task = nullptr;
}  // namespace
bool dissidia_list_handed() { return g_list_handed; }   // rollback.cpp
void dissidia_comm_note_pad();   // comm_battle.cpp: presses between two logic frames reach the next pad sent
namespace {
void net_task_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool every = ENV_HOT("PSPRECOMP_L30_NET_EVERY_FRAME") != nullptr;
    if (!every && l30_active() && !g_l30_logic_now) { dissidia_comm_note_pad(); return; }
    g_orig_net_task(rdram, ctx);
}

// Tag team (docs "Batch twenty"): the retail intro runs in update tasks of the battle scene list, so pausing the
// fighters does not hold it. While partners' banters play in it (g_pre_hold) the list runs with the (4, 4) pause filter
// plus the object manager family (0x0884 1xxx) and the camera manager's tasks. PSPRECOMP_TAGTEAM_BANTERHOLD=0: no hold.
bool g_hold_flow = false; float g_hold_dt = 0.f;
}
bool dissidia_nt_intro_held();
float dissidia_nt_agreed_until(uint8_t* rdram, uint32_t side);   // hooks_io.cpp
void dissidia_nt_feathers_held(uint8_t* rdram, recomp_context* ctx);   // camera.cpp: NT's intro is held, its feathers fall on
namespace {
// The battle-scene tasks left out of drawn-only frames although they run while paused (flags & 4): they change gameplay (see task_run_hook).
// rb_journal.cpp uses the same list: a pause-filter task not in it only draws, and the lines it writes are presentation (never patched by a resync).
const std::vector<uint32_t>& l30_skip_list() {
    static const std::vector<uint32_t> v = [] { std::vector<uint32_t> v{0x088892C8u, 0x088CD704u, 0x088CCB18u, 0x088DE5ACu, 0x088D7028u, 0x088CE5F4u,
                                                                         0x08ADFA74u, 0x08A229C8u, 0x08A22A18u, 0x08B01BC4u, 0x08B1DAB0u};
        if (const char* e = ENV_HOT("PSPRECOMP_L30_SKIP")) { v.clear();
        for (const char* q = e; *q;) { v.push_back(static_cast<uint32_t>(std::strtoul(q, nullptr, 16))); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } } return v; }();
    return v;
}
// PSPRECOMP_L30_HOLDRUNLOG=1: while the fight is held (no fighter stepped: a summon cut-in) with 30 Hz logic on, every
// distinct task-runner call (list, filter, logic / drawn pass, scene list or not, each task's function / flags) once,
// to see what advances a cut-in on drawn-only passes.
void hold_runlog(const recomp_context* ctx) {
    static std::vector<size_t> seen; static int lines = 0;
    if (lines >= 80) return;
    const uint32_t list = static_cast<uint32_t>(ctx->r[4]), mask = static_cast<uint32_t>(ctx->r[5]), value = static_cast<uint32_t>(ctx->r[6]);
    std::string line; char b[48];
    std::snprintf(b, sizeof b, "list %08X filter %X/%X %s %s:", list, mask, value, g_l30_logic_now ? "logic" : "drawn", battle_scene_list(list) ? "scene" : "other"); line = b;
    uint32_t t = ok(list) ? r32(list + 4u) : 0u;
    for (int i = 0; i < 120 && ok(t); i++, t = r32(t + 52u)) { std::snprintf(b, sizeof b, " %08X/%X", r32(t), r32(t + 40u)); line += b; }
    const size_t h = std::hash<std::string>{}(line);
    for (size_t x : seen) if (x == h) return;
    seen.push_back(h); lines++;
    std::fprintf(stderr, "[HOLDRUN] tick %llu %s\n", (unsigned long long)g_tick, line.c_str());
}
// EFFECT_MANAGER::ExecBefore, ExecAfter, MainTask. While NT's intro is held they run too, at the frame's own step: effects sit on the shown fighter's
// bones (the glow of Kuja's orbs stayed behind them). The random numbers they draw are put back: a replay's fight must not see any of it.
constexpr uint32_t kEffectTasks[3] = {0x088A5C34u, 0x088A5C54u, 0x088A5D18u};
FuncPtr g_orig_effect_task[3] = {};
bool g_effects_held = false;
template <int N> void effect_task_hook(uint8_t* rdram, recomp_context* ctx) {
    if (!g_effects_held) { g_orig_effect_task[N](rdram, ctx); return; }
    const uint32_t rnd[2] = {r32(0x09AF84D0u), r32(0x09AFB89Cu)};
    const float step = rdf(FRAME_STEP);
    wrf(FRAME_STEP, g_hold_dt);
    g_orig_effect_task[N](rdram, ctx);
    wrf(FRAME_STEP, step);
    w32(0x09AF84D0u, rnd[0]); w32(0x09AFB89Cu, rnd[1]);
}
// NT's full-length intro online (scene_share.cpp): every machine starts and ends the hold on the same frame, from the fight's own state and what the
// players agreed on before it. Both fighters play on, each to the end of its own scene. Both must have one: each player sees his own fighter.
constexpr uint32_t kNtBoth = 1;   // g_pause_keep: no actor's address
uint32_t nt_side_actor(uint32_t side) { const uint32_t bs = r32(0x089D6A10u), a = ok(bs) ? r32(bs + 56u + 4u * side) : 0u; return ok(a) ? a : 0u; }
bool nt_plays_on(uint32_t actor) {
    for (uint32_t s : {0u, 1u}) if (nt_side_actor(s) == actor) return rdf(actor + 0x1A8u) < dissidia_nt_agreed_until(g_ram, s);
    return false;
}
void nt_online_hold() {
    const bool held = g_hold_flow && g_pause_keep == kNtBoth;
    if (!held && (g_hold_flow || match_paused_impl())) return;
    const uint32_t bs = r32(0x089D6A10u);
    bool on = ok(bs) && r32(bs + 72u) < 3u, more = false;
    for (uint32_t s = 0; s < 2 && on; s++) {
        const uint32_t a = nt_side_actor(s);
        const float until = a && (r32(a + 0x180u) & 0xFFFFu) == 1100u ? dissidia_nt_agreed_until(g_ram, s) : 0.f, mt = a ? rdf(a + 0x1A8u) : 0.f;
        on = until > 0.f && mt >= dissidia::kHoldFrom;
        more = more || mt < until;
    }
    on = on && more;
    if (on == held) return;
    pause_match_impl(on ? kNtBoth : 0u, on ? 60.f : 0.f);
    g_hold_flow = on;
    std::fprintf(stderr, "[NTSCENES] online: the intro is %s at frame %u\n", on ? "held" : "let go", dissidia_netplay_ls_frame());
}
bool pause_keeps(uint32_t actor) { return actor == g_pause_keep || (g_pause_keep == kNtBoth && nt_plays_on(actor)); }
void task_run_hook(uint8_t* rdram, recomp_context* ctx) {
    if (ctx->r[5] == 2 && ctx->r[6] == 2 && overlay_id() == 1 && battle_scene_list(static_cast<uint32_t>(ctx->r[4]))) g_fight_held_tick = g_tick;   // pause, summon cut-in
    if (overlay_id() == 1 && battle_scene_list(static_cast<uint32_t>(ctx->r[4]))) {
        dissidia_rb_load_ui(rdram, ctx);
        // (before the 30 Hz / hold filters below: those act on the game's value)
        // Test aid PSPRECOMP_ROLLBACK_TEST_SCENEWAIT=<lock-step frame>: in the LIVE pass of that frame the scene list
        // runs with the loading loop's wait value 0x10 / 0x10, as the loop leaves it for a frame delivered right after
        // it (a live value: never in a re-simulated pass). Give it to every copy.
        { static const long sw = ENV_HOT("PSPRECOMP_ROLLBACK_TEST_SCENEWAIT") ? std::atol(ENV_HOT("PSPRECOMP_ROLLBACK_TEST_SCENEWAIT")) : -1;
          if (sw >= 0 && !dissidia_rb_resim_active() && dissidia_netplay_ls_frame() == static_cast<uint32_t>(sw) && ctx->r[5] == 1 && ctx->r[6] == 1) {
              static int nl = 0; if (nl++ < 4) std::fprintf(stderr, "[ROLLBACK] test: the scene list runs with the loading loop's wait value at frame %ld\n", sw);
              ctx->r[5] = 0x10; ctx->r[6] = 0x10; } }
        uint32_t m = static_cast<uint32_t>(ctx->r[5]), v = static_cast<uint32_t>(ctx->r[6]);
        if (dissidia_rb_scene_filter(&m, &v)) { ctx->r[5] = static_cast<int32_t>(m); ctx->r[6] = static_cast<int32_t>(v); }
    }
    static const bool hrl = ENV_HOT("PSPRECOMP_L30_HOLDRUNLOG") != nullptr;
    static bool hrl_fought = false;   // (only holds after the fighters have stepped: not the intro)
    if (hrl && overlay_id() == 1) { if (battle_running()) hrl_fought = true; else if (hrl_fought && l30_active()) hold_runlog(ctx); }
    const bool logic_pass = ctx->r[5] == 1 && ctx->r[6] == 1 && (!l30_active() || g_l30_logic_now || (dissidia_rb_resim_active() && !ENV_HOT("PSPRECOMP_L30_RESIM_DRAWN_OLD"))) && battle_scene_list(static_cast<uint32_t>(ctx->r[4]));
    if (logic_pass && overlay_id() == 1) nt_online_hold();
    if (g_hold_flow && logic_pass) {
        std::vector<std::pair<uint32_t, uint32_t>> saved;
        g_effects_held = g_orig_effect_task[2] && (dissidia_nt_intro_held() || g_pause_keep == kNtBoth);
        uint32_t t = r32(static_cast<uint32_t>(ctx->r[4]) + 4u);
        for (int i = 0; i < 200 && ok(t); i++, t = r32(t + 52u)) { const uint32_t f = r32(t); if ((f >= 0x08841000u && f < 0x08842000u) || f == 0x08B3C41Cu || f == 0x08B3C43Cu || (g_effects_held && std::find(std::begin(kEffectTasks), std::end(kEffectTasks), f) != std::end(kEffectTasks))) { saved.push_back({t, r32(t + 40u)}); w32(t + 40u, r32(t + 40u) | 4u); } }
        ctx->r[5] = 4; ctx->r[6] = 4;
        g_hold_dt = rdf(FRAME_STEP); wrf(FRAME_STEP, 0.0f);   // (the camera manager's own shot track advances by the global step: held too; the banter's fighter is given it back in actor_dt_hook)
        g_orig_task_run(rdram, ctx);
        g_effects_held = false;
        wrf(FRAME_STEP, g_hold_dt);
        dissidia_nt_feathers_held(rdram, ctx);   // (with the frame's step again)
        for (auto& sv : saved) w32(sv.first + 40u, sv.second);
        return;
    }
    // While the game holds the fight (a summon cut-in) it runs the scene list with its own pause filter (2, 2). A
    // drawn-only frame then runs only the tasks that run while paused AND are drawn-safe ((6, 6)), minus the skip list,
    // or the cut-in's counters run ahead. PSPRECOMP_L30_PAUSEDRAW_OLD=1 turns this off.
    static const bool pausedraw_old = ENV_HOT("PSPRECOMP_L30_PAUSEDRAW_OLD") != nullptr;
    const bool paused_filter = !pausedraw_old && ctx->r[5] == 2 && ctx->r[6] == 2;
    static const bool resim_drawn_old = ENV_HOT("PSPRECOMP_L30_RESIM_DRAWN_OLD") != nullptr;
    if (l30_active() && !g_l30_logic_now && (resim_drawn_old || !dissidia_rb_resim_active()) && ((ctx->r[5] == 1 && ctx->r[6] == 1) || paused_filter) && battle_scene_list(static_cast<uint32_t>(ctx->r[4]))) {
        if (paused_filter) { static int nl = 0; if (nl++ < 3) std::fprintf(stderr, "[L30] drawn-only frame of a paused battle (a cut-in): pause-time tasks run on 30 Hz frames only\n"); }
        if (dissidia_tagteam_split_views() > 0) dissidia_camera_split_drawn(rdram, ctx);   // split screen: this frame is another player's view
        ctx->r[5] = paused_filter ? 6 : 4; ctx->r[6] = paused_filter ? 6 : 4;   // a drawn-only frame: the battle runs as if paused
        static const bool none = ENV_HOT("PSPRECOMP_L30_NONE") != nullptr;   // experiment: no battle task at all on drawn-only frames
        if (none) return;
        // PSPRECOMP_L30_KEEP=<fn>,<fn>... (experiment): on drawn-only frames ONLY these tasks run (every other one's filter flags cleared for this pass)
        static std::vector<uint32_t> keep = [] { std::vector<uint32_t> v; if (const char* e = ENV_HOT("PSPRECOMP_L30_KEEP"))
            for (const char* q = e; *q;) { v.push_back(static_cast<uint32_t>(std::strtoul(q, nullptr, 16))); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } return v; }();
        if (!keep.empty()) {
            std::vector<std::pair<uint32_t, uint32_t>> saved;
            uint32_t t = r32(static_cast<uint32_t>(ctx->r[4]) + 4u);
            for (int i = 0; i < 200 && ok(t); i++, t = r32(t + 52u)) {
                bool k = false;
                for (uint32_t f : keep) k |= r32(t) == f;
                if (!k) { saved.push_back({t, r32(t + 40u)}); w32(t + 40u, 0u); }
            }
            g_orig_task_run(rdram, ctx);
            for (auto& sv : saved) w32(sv.first + 40u, sv.second);
            return;
        }
        // Tasks left out of drawn-only frames by default: they run while paused but change gameplay, and none draws the
        // battle scene. Most are flagged 0x27 / 0x2F (UI). PSPRECOMP_L30_SKIP=<fn>,<fn>... (experiment) replaces the
        // list.
        const std::vector<uint32_t>& skip = l30_skip_list();
        if (!skip.empty()) {
            std::vector<std::pair<uint32_t, uint32_t>> saved;
            uint32_t t = r32(static_cast<uint32_t>(ctx->r[4]) + 4u);
            for (int i = 0; i < 200 && ok(t); i++, t = r32(t + 52u))
                for (uint32_t f : skip) if (r32(t) == f) { saved.push_back({t, r32(t + 40u)}); w32(t + 40u, 0u); }
            if (dissidia_tagteam_split_views() > 0 && !paused_filter) {   // split screen: every view's frame makes its own HUD (the battle HUD's update: panels, numbers, lock-on ring)
                t = r32(static_cast<uint32_t>(ctx->r[4]) + 4u);
                for (int i = 0; i < 200 && ok(t); i++, t = r32(t + 52u))
                    if (r32(t) == 0x089DDE7Cu && (r32(t + 40u) & 1u)) { saved.push_back({t, r32(t + 40u)}); w32(t + 40u, r32(t + 40u) | 4u); break; }
            }
            g_orig_task_run(rdram, ctx);
            for (auto& sv : saved) w32(sv.first + 40u, sv.second);
            return;
        }
    }
    bool on = false;
    for (uint64_t t : g_runlog_ticks) on |= g_tick == t;
    if (on) {
        const uint32_t list = static_cast<uint32_t>(ctx->r[4]), mask = static_cast<uint32_t>(ctx->r[5]), value = static_cast<uint32_t>(ctx->r[6]);
        std::fprintf(stderr, "[TASKRUN] tick %llu list %08X mask %08X value %08X:", (unsigned long long)g_tick, list, mask, value);
        uint32_t t = ok(list) ? r32(list + 4u) : 0u;
        for (int i = 0; i < 100 && ok(t); i++, t = r32(t + 52u))
            std::fprintf(stderr, " %s%08X/%X", ((r32(t + 40u) & mask) == value) ? "+" : "-", r32(t), r32(t + 40u));
        std::fprintf(stderr, "\n");
    }
    g_orig_task_run(rdram, ctx);
}

void task_exec_hook(uint8_t* rdram, recomp_context* ctx) { task_note("OBJ_MANAGER::ExecTask 088413D0", ctx); g_orig_task_exec(rdram, ctx); }
void task_draw_hook(uint8_t* rdram, recomp_context* ctx) { task_note("draw task 088881BC", ctx); g_orig_task_draw(rdram, ctx); }

void actor_dt_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t actor = static_cast<uint32_t>(ctx->r[4]);
    dissidia_spectate_step_actor(actor);
    g_orig_actor_dt(rdram, ctx);
    dissidia_spectate_step_actor(0);
    dissidia_lockhold_tick(rdram, ctx, actor);   // lockhold.cpp: hold L -> lock on the EX core (every battle mode; one gameplay step of the fighter)
    mt_snap(actor, ctx);
    if (ok(actor) && g_ram[psp_off((actor + 0x542u))] != 0) dissidia_spectate_note_actor(actor);   // spectator site: assists / summoned objects / cores (read only)
    bool own = false;
    if (ok(actor)) own = ((r32(actor + 0x388u) & r32(OWN_MASK0)) | (r32(actor + 0x38Cu) & r32(OWN_MASK1))) != 0;
    if (ok(actor)) {   // remember the fighters (kind 0: camera.cpp pivots on one) and, for the log, the other actors
        const bool fighter = g_ram[psp_off((actor + 0x542u))] == 0;
        if (fighter) {
            int slot = -1;
            for (int i = 0; i < 4; i++) if (g_fighters[i] == actor) slot = i;
            if (slot < 0) for (int i = 0; i < 4 && slot < 0; i++) if (!g_fighters[i] || g_tick - g_fighter_seen[i] > 120) slot = i;   // free or stale
            if (slot >= 0 && g_fighters[slot] != actor) g_ai_armed = false;   // a new fighter: a new fight (its intro waits for the brains)
            static int st_at = -1, st_len = 0; static double st_t0 = 0;   // test aid PSPRECOMP_TEST_STALL=<at s>:<len s> after the first fighter step: pretend the fighters are not stepped (a summon cut-in)
            if (st_at < 0) { st_at = -2; if (const char* e = ENV_HOT("PSPRECOMP_TEST_STALL")) { std::sscanf(e, "%d:%d", &st_at, &st_len); st_t0 = l30_now_ms(); } }
            const double st_el = (l30_now_ms() - st_t0) / 1000.0;
            const bool stalled = st_at >= 0 && st_el >= st_at && st_el < st_at + st_len;
            if (slot >= 0) { g_fighters[slot] = actor; if (!stalled) g_fighter_seen[slot] = g_tick; }
        } else if (g_ram[psp_off((actor + 0x542u))] == 6) {   // object kind 6 = an EX core (the dash's fixed-point target): remembered for its light
            int slot = -1;
            for (int i = 0; i < 8; i++) if (g_cores[i].actor == actor) slot = i;
            if (slot < 0) for (int i = 0; i < 8 && slot < 0; i++) if (!g_cores[i].actor || core_clock() - g_cores[i].seen > 4) slot = i;
            if (slot >= 0) {
                if (g_cores[slot].actor != actor) { static int logged = 0; if (logged++ < 40) std::fprintf(stderr, "[EXCORE] actor %08X appeared at %.2f %.2f %.2f\n", actor, rdf(actor + 0x80u), rdf(actor + 0x84u), rdf(actor + 0x88u)); }
                g_cores[slot].actor = actor; g_cores[slot].seen = core_clock();
            }
        }
        if (!fighter && g_fighter_log) {
            bool known = false;
            for (uint32_t f : g_objects) known |= f == actor;
            for (uint32_t& f : g_objects) if (!known && !f) { f = actor; known = true; }
        }
    }
    const float before = ctx->f[0];
    struct NoteDt { recomp_context* c; ~NoteDt() { g_face_dt = c->f[0]; g_face_dt_set = true; } } note_dt{ctx};   // for face_step_hook
    if (ENV_HOT("PSPRECOMP_PAUSELOG") && match_paused_impl() && ok(actor) && actor != g_pause_keep) { static std::unordered_map<uint32_t, float> lgd; auto& lv = lgd[actor]; if (lv != g_pause_from + 1.f && (lv = g_pause_from + 1.f, true)) std::fprintf(stderr, "[PAUSELOG] t=%.2f actor %08X kind %u dt %.3f during the pause\n", dissidia_tagteam_age() / 60.f, actor, static_cast<unsigned>(g_ram[psp_off((actor + 0x542u))]), ctx->f[0]); }
    if ((psp_debug_cam_frozen() || dissidia_watch_frozen()) && ok(actor)) { ctx->f[0] = 0.f; return; }   // debug camera: every actor stands still (an EX Burst's too: they keep their own step)
    if (match_paused_impl() && ok(actor) && g_ram[psp_off((actor + 0x542u))] == 0 && !pause_keeps(actor)) { ctx->f[0] = 0.f; return; }
    if (ok(actor) && !pause_keeps(actor) && g_ram[psp_off((actor + 0x542u))] != 0 && !ENV_HOT("PSPRECOMP_TAGTEAM_PAUSEALL_OLD")) {
        // Everything but the banter pauses: non-fighter objects (assists, projectiles, summons, cores ...) that existed
        // before the pause stand still and resume exactly (dt 0 changes no state). Objects born during the pause keep
        // running. A clock per actor address holds the first and last update seen.
        auto& seen = g_pauseall_seen; const float now = dissidia_tagteam_age();   // (rollback: saved with the pause, dissidia_pause_host_save)
        auto it = seen.find(actor);
        if (it == seen.end() || now - it->second.second > 30.f || now < it->second.second) it = seen.insert_or_assign(actor, std::make_pair(now, now)).first;
        else it->second.second = now;
        if (match_paused_impl() && ctx->f[0] != 0.f && it->second.first < g_pause_from) { static int lg = 0; if (g_face_log || lg++ < 12) std::fprintf(stderr, "[PAUSEALL] t=%.2f actor %08X kind %u held during the pause\n", now / 60.f, actor, static_cast<unsigned>(g_ram[psp_off((actor + 0x542u))])); ctx->f[0] = 0.f; return; }
    }
    if (g_hold_flow && ctx->f[0] == 0.f && g_hold_dt > 0.f && match_paused_impl() && pause_keeps(actor)) ctx->f[0] = g_hold_dt;   // the held intro: the banter's fighter plays at the step the task pass was given
    if (g_test_freeze_cpu && g_gt_started && ok(actor) && g_ram[psp_off((actor + 0x542u))] == 0 && actor != test_player()) { ctx->f[0] = 0.f; return; }
    if (g_ticks != 2.0f && ok(actor) && own) ctx->f[0] *= g_ticks * 0.5f;   // own clock: a fixed 2.0 per frame
    if (!own && ok(actor) && ctx->f[0] != 0.f) { const float b4 = ctx->f[0]; ctx->f[0] *= dissidia_tt_chase_actor_scale(actor, g_ticks); dissidia_tt_chase_step_log(actor, b4, ctx->f[0]); }   // tag team "chase slow: chasers only": actors outside a running chase do not take its slow motion
    if (g_action_start_step && g_ticks < 2.0f && ok(actor) && g_ram[psp_off((actor + 0x542u))] == 0) {
        for (int i = 0; i < 4; i++) {
            if (g_fighters[i] != actor) continue;
            if (g_action_new[i]) ctx->f[0] *= first_step() / g_ticks;
            break;
        }
    }
    if (g_actor_log && g_actor_log_left > 0 && ok(actor)) {
        ActorSeen* slot = nullptr;
        for (auto& a : g_actor_seen) if (a.actor == actor) { slot = &a; break; }
        if (!slot) for (auto& a : g_actor_seen) if (!a.actor) { slot = &a; a.res = -1.f; a.own = -1; a.actor = actor; break; }
        if (slot && (slot->res != ctx->f[0] || slot->own != (own ? 1 : 0))) {
            slot->res = ctx->f[0]; slot->own = own ? 1 : 0;
            g_actor_log_left--;
            std::fprintf(stderr, "[ACTOR] %08X kind=%u master=%08X own=%d clock=%.3f ownclock=%.3f game=%.3f ours=%.3f step=%.3f ticks=%.3f overlay=%u\n",
                         actor, (unsigned)(g_ram[psp_off((actor + 0x542u))]), r32(actor + 0x1108u), own ? 1 : 0, rdf(actor + 0x3C8u),
                         rdf(actor + 0x3CCu), before, ctx->f[0], rdf(FRAME_STEP), g_ticks, overlay_id());
        }
    }
}

void cam_dt_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t id = overlay_id();
    if (id != 1) {   // the same address in another overlay is another function
        FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(CAM_DT) : id == 3 ? dissidia_ovl_extra_lookup(CAM_DT) : nullptr;
        if (f) f(rdram, ctx);
        return;
    }
    const uint32_t cam = static_cast<uint32_t>(ctx->r[4]);
    g_orig_cam_dt(rdram, ctx);
    if (g_ticks != 2.0f && ok(cam) && r32(cam + 0x100u) == 2u) ctx->f[0] *= g_ticks * 0.5f;
    if (ok(cam)) ctx->f[0] *= dissidia_tt_chase_cam_scale(cam, g_ticks);   // the camera of a fighter outside a running chase (chasers-only slow motion; by the camera's owner, the same on every machine)
}


// EX Burst controller (FUN_08A3FE10): all burst phases use fixed per-call steps and counters that ignore dt. So it runs
// once per 30 Hz frame's worth of time (an accumulator of ticks / 2), with the global step set to a 30 Hz frame's (2.0,
// or the slow-motion value) for the call. PSPRECOMP_EXB30=0 turns it off.
bool g_exb30 = true;
// The controller reads 'pressed this update' edges (FUN_08B326C4(actor)), which last one update. It runs only on some
// updates, so while it is held every actor it asked about is polled and the edge kept until its next run.
uint32_t g_exb_args[8] = {};
bool g_exb_sticky[8] = {};
int g_exb_nargs = 0;
// Two tests are polled (08B326C4 and 08B324CC); each actor keeps one sticky flag per test.
bool g_exb_sticky2[8] = {};
int g_exb_edges = 0, g_exb_used = 0;
void exb_pressed_common(FuncPtr orig, bool* sticky, uint32_t addr, uint8_t* rdram, recomp_context* ctx) {
    const uint32_t id = overlay_id();
    if (id != 1) {
        FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(addr) : id == 3 ? dissidia_ovl_extra_lookup(addr) : nullptr;
        if (f) f(rdram, ctx);
        return;
    }
    const uint32_t actor = static_cast<uint32_t>(ctx->r[4]);
    {   static const bool lg = ENV_HOT("PSPRECOMP_EXB_LOG") != nullptr; static uint32_t seen[32]; static int ns = 0;
        const uint32_t key = (ok(r32(0x08A405E0u)) ? r32(r32(0x08A405E0u) + 632u) : 99u) * 4u + (g_exb_in ? 1u : 0u);
        bool k = false; for (int i = 0; i < ns; i++) if (seen[i] == key) k = true;
        if (lg && !k && ns < 32) { seen[ns++] = key; std::fprintf(stderr, "[EXBT] test %08X ra=%08X gt=%.0f phase=%u in=%d\n", addr, static_cast<uint32_t>(ctx->r[31]), g_gt_ms, ok(r32(0x08A405E0u)) ? r32(r32(0x08A405E0u) + 632u) : 99u, g_exb_in ? 1 : 0); } }
    orig(rdram, ctx);
    if (ctx->r[2] != 0 && g_exb_in) { g_exb_edges++; if (g_exb_log_on) std::fprintf(stderr, "[EXBG] bt=%.0f edge test=%08X actor=%08X src=run\n", g_play_ms - g_exb_t0, addr, actor); }
    if (!g_exb_in) return;
    int i = 0;
    while (i < g_exb_nargs && g_exb_args[i] != actor) i++;
    if (i == g_exb_nargs && i < 8) { g_exb_args[i] = actor; g_exb_sticky[i] = g_exb_sticky2[i] = false; g_exb_nargs++; }
    if (i < 8) {
        if (sticky[i]) ctx->r[2] = 1;
        sticky[i] = false;
    }
    if (ctx->r[2] != 0) g_exb_used++;
}
void exb_pressed_hook(uint8_t* rdram, recomp_context* ctx) { exb_pressed_common(g_orig_exb_pressed, g_exb_sticky, EXB_PRESSED, rdram, ctx); }
void exb_pressed2_hook(uint8_t* rdram, recomp_context* ctx) { exb_pressed_common(g_orig_exb_pressed2, g_exb_sticky2, EXB_PRESSED2, rdram, ctx); }
void vt_poll_held(uint8_t* rdram, recomp_context* ctx);
void exb_poll_held(uint8_t* rdram, recomp_context* ctx) {
    struct Guard { Guard() { g_exb_poll = true; } ~Guard() { g_exb_poll = false; } } guard;
    vt_poll_held(rdram, ctx);
    for (int i = 0; i < g_exb_nargs; i++) {
        recomp_context tmp = *ctx;
        tmp.r[4] = static_cast<int32_t>(g_exb_args[i]);
        g_orig_exb_pressed(rdram, &tmp);
        if (tmp.r[2] != 0) { g_exb_sticky[i] = true; g_exb_edges++; if (g_exb_log_on) std::fprintf(stderr, "[EXBG] bt=%.0f edge test=%08X actor=%08X src=held\n", g_play_ms - g_exb_t0, EXB_PRESSED, g_exb_args[i]); }
        if (g_orig_exb_pressed2) {
            tmp = *ctx;
            tmp.r[4] = static_cast<int32_t>(g_exb_args[i]);
            g_orig_exb_pressed2(rdram, &tmp);
            if (tmp.r[2] != 0) { g_exb_sticky2[i] = true; if (g_exb_log_on) std::fprintf(stderr, "[EXBG] bt=%.0f edge test=%08X actor=%08X src=held\n", g_play_ms - g_exb_t0, EXB_PRESSED2, g_exb_args[i]); }
        }
    }
}
// PSPRECOMP_EXB_LOG=1: one line per controller update (before the gate) while a burst is active: phase (+632), phase timer (+636),
// +644 flag, the global step, slow-motion object value / time left, whether the update ran the controller.

// PSPRECOMP_EXB_LOG=1: every virtual-button test function (FUN_08B30B54 ... 08B3315C, 37 of them) is counted per burst
// phase: calls, and calls that returned true ("ph3=12/80": 12 true of 80 calls in phase 3).
constexpr uint32_t k_vtests[] = {0x08B30B54u, 0x08B30CC0u, 0x08B30D68u, 0x08B30F9Cu, 0x08B31244u, 0x08B313BCu, 0x08B31640u, 0x08B316E8u, 0x08B318BCu, 0x08B31964u, 0x08B31A0Cu, 0x08B31CFCu, 0x08B31DA4u, 0x08B31F54u, 0x08B31FFCu, 0x08B3237Cu, 0x08B32424u, 0x08B324CCu, 0x08B32574u, 0x08B3261Cu, 0x08B326C4u, 0x08B32774u, 0x08B32824u, 0x08B328CCu, 0x08B32974u, 0x08B32A1Cu, 0x08B32AC4u, 0x08B32B6Cu, 0x08B32C14u, 0x08B32CBCu, 0x08B32D64u, 0x08B32E14u, 0x08B32EBCu, 0x08B32F64u, 0x08B3300Cu, 0x08B330B4u, 0x08B3315Cu};
constexpr int kNV = static_cast<int>(sizeof(k_vtests) / sizeof(k_vtests[0]));
FuncPtr g_vt_orig[kNV] = {};
uint32_t g_vt_calls[kNV][6] = {}, g_vt_true[kNV][6] = {};
// Sticky presses for every virtual-button test the gated burst code calls (the two 08B326C4 / 08B324CC have their own hooks above): the
// first gated call of a (test, actor) pair registers it; on skipped updates exb_poll_held polls every registered pair and keeps an edge
// until the next gated call asks. The mash prompt of Kain / Terra uses the test of the displayed button (08B328CC = Square, ...).
struct VtPair { int test; uint32_t actor; bool sticky; };
VtPair g_vt_pairs[48];
int g_vt_npairs = 0;
void vt_poll_held(uint8_t* rdram, recomp_context* ctx) {
    for (int i = 0; i < g_vt_npairs; i++) {
        recomp_context tmp = *ctx;
        tmp.r[4] = static_cast<int32_t>(g_vt_pairs[i].actor);
        g_vt_orig[g_vt_pairs[i].test](rdram, &tmp);
        if (tmp.r[2] & 1) {
            g_vt_pairs[i].sticky = true;
            if (g_exb_log_on) std::fprintf(stderr, "[EXBG] bt=%.0f edge test=%08X actor=%08X src=held\n", g_play_ms - g_exb_t0, k_vtests[g_vt_pairs[i].test], g_vt_pairs[i].actor);
        }
    }
}
template <int I> void vt_probe(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t id = overlay_id();
    if (id != 1) { FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(k_vtests[I]) : id == 3 ? dissidia_ovl_extra_lookup(k_vtests[I]) : nullptr; if (f) f(rdram, ctx); return; }
    const uint32_t who = static_cast<uint32_t>(ctx->r[4]);
    g_vt_orig[I](rdram, ctx);
    const uint32_t c = r32(0x08A405E0u);
    const uint32_t ph = ok(c) ? r32(c + 632u) : 0u;
    if (g_exb_in) {
        int k = 0;
        while (k < g_vt_npairs && !(g_vt_pairs[k].test == I && g_vt_pairs[k].actor == who)) k++;
        if (k == g_vt_npairs && k < 48) { g_vt_pairs[k] = VtPair{I, who, false}; g_vt_npairs++; }
        if (k < 48) {
            if (g_vt_pairs[k].sticky) ctx->r[2] = 1;
            g_vt_pairs[k].sticky = false;
        }
    }
    if (ph < 6) {
        g_vt_calls[I][ph]++;
        if (ctx->r[2] & 1) {
            g_vt_true[I][ph]++;
            if (g_exb_log_on && ph) std::fprintf(stderr, "[EXBG] bt=%.0f ph=%u true test=%08X on=%08X gauge=%.2f in=%d\n", g_play_ms - g_exb_t0, ph, k_vtests[I], who, rdf(c + 596u), g_exb_in ? 1 : 0);
        }
        if (g_exb_log_on && ph && k_vtests[I] == 0x08B328CCu) std::fprintf(stderr, "[EXBG] bt=%.0f ph=%u call test=08B328CC in=%d result=%d\n", g_play_ms - g_exb_t0, ph, g_exb_in ? 1 : 0, static_cast<int>(ctx->r[2] & 1));
    }
}
template <int I> struct VtReg { static void go() { VtReg<I - 1>::go(); if (k_vtests[I] != 0x08B326C4u && k_vtests[I] != 0x08B324CCu && (g_vt_orig[I] = dissidia_ovl_battle_lookup(k_vtests[I]))) psp_dispatch_register(k_vtests[I], vt_probe<I>); } };
template <> struct VtReg<-1> { static void go() {} };
void vt_summary() {
    if (g_exb_log_on) for (int k = 0; k < g_vt_npairs; k++) std::fprintf(stderr, "[EXBG] pair test %08X actor %08X\n", k_vtests[g_vt_pairs[k].test], g_vt_pairs[k].actor);
    for (int i = 0; i < kNV; i++) {
        bool any = false;
        for (int ph = 1; ph < 6; ph++) any = any || g_vt_calls[i][ph];
        if (any) {
            std::fprintf(stderr, "[EXBG] test %08X:", k_vtests[i]);
            for (int ph = 1; ph < 6; ph++) if (g_vt_calls[i][ph]) std::fprintf(stderr, " ph%d=%u/%u", ph, g_vt_true[i][ph], g_vt_calls[i][ph]);
            std::fprintf(stderr, "\n");
        }
        for (int ph = 0; ph < 6; ph++) g_vt_calls[i][ph] = g_vt_true[i][ph] = 0;
    }
}

void exb_log(const char* what, uint32_t ctl, bool ran) {
    {   static const bool d = [] { const char* v = ENV_HOT("PSPRECOMP_EXB_LOG"); return v && v[0] == '4'; }();   // =4: dump the controller's words every 0.3 s
        static double last = 0;
        if (d && ok(ctl) && g_play_ms - last > 60) { last = g_play_ms; std::fprintf(stderr, "[EXBW] t=%.0f", g_play_ms); for (uint32_t o = 0; o < 0x300; o += 4) std::fprintf(stderr, " %X", r32(ctl + o)); std::fprintf(stderr, "\n");
            for (int w = 0; w < 2; w++) { const uint32_t a = r32(ctl + 620u + 4u * w), c = ok(a) ? r32(a + 0x5C4u) : 0u; if (ok(c)) std::fprintf(stderr, "[EXBW] actor%d %08X pad %08X: %08X %08X %08X %08X %08X %08X\n", w, a, c + 0x53Cu, r32(c + 0x53Cu), r32(c + 0x540u), r32(c + 0x544u), r32(c + 0x548u), r32(c + 0x54Cu), r32(c + 0x550u)); } } }
    static const char* lv = ENV_HOT("PSPRECOMP_EXB_LOG");
    if (!lv || !ok(ctl)) return;
    const bool verbose = lv[0] == '2';   // =2: also the held (skipped) updates, with the full [EXB] line
    const uint32_t ph = r32(ctl + 632u);
    static uint32_t last_ph = 0xFFFFFFFFu;
    static int n = 0, runs = 0;
    double& t0 = g_exb_t0; static double p0 = 0;
    static int used0 = 0, edges0 = 0;
    if (ph == 0 && last_ph == 0) return;
    const uint32_t sm = r32(SLOWMO_PTR);
    if (ph != last_ph) {
        n = 0;
        if (last_ph == 0xFFFFFFFFu || last_ph == 0) { t0 = g_play_ms; runs = 0; used0 = g_exb_used; edges0 = g_exb_edges; }   // a burst begins
        if (last_ph == 0xFFFFFFFFu || last_ph == 0) {
            for (int w = 0; w < 2; w++) {
                const uint32_t a = r32(ctl + 620u + 4u * w);
                const uint32_t info = ok(a) ? r32(a + 0x2F8u) : 0u;
                std::fprintf(stderr, "[EXBG] burst actor%d=%08X char=%d pad-owner-ctrl=%08X\n", w, a, ok(info) ? static_cast<int8_t>(g_ram[psp_off((info + 6u))]) : -99, ok(a) ? r32(a + 0x5C4u) : 0u);
            }
        }
        std::fprintf(stderr, "[EXBG] bt=%.0f phase %u -> %u (fps %d)\n", g_play_ms - t0, last_ph == 0xFFFFFFFFu ? 0u : last_ph, ph, g_rate);
        if (ph == 4) p0 = g_play_ms;
        if (ph == 0 && last_ph != 0xFFFFFFFFu && last_ph != 0) vt_summary();
        if (ph == 0 && last_ph == 4) std::fprintf(stderr, "[EXBG] bt=%.0f burst end: gauge %.2f, presses handed to the burst %d, edges seen %d, runs %d, fps %d\n", g_play_ms - t0,
                                                   rdf(ctl + 596u), g_exb_used - used0, g_exb_edges - edges0, runs, g_rate);
    }
    last_ph = ph;
    if (ran) {
        runs++;
        uint32_t b = 0, an = 0x8080; psp_ctrl_last_sample(&b, &an);
        // one line per burst update at the burst's own 30 Hz rate (identical rows at any frame rate): bt = ms since the burst began,
        // pt = ms since the gauge phase began, gauge = the bar (0..100), vel = its speed, used/edges = presses seen so far
        std::fprintf(stderr, "[EXBG] bt=%.0f pt=%.0f phase=%u gauge=%.2f vel=%.2f used=%d edges=%d btn=%s\n", g_play_ms - t0, ph == 4 ? g_play_ms - p0 : 0.0, ph,
                     rdf(ctl + 596u), rdf(ctl + 604u), g_exb_used - used0, g_exb_edges - edges0, button_names(b & 0xFBF9u).c_str());
    }
    if (!verbose) return;
    if (n++ > 4000) return;
    std::fprintf(stderr, "[EXB] gt=%.0f %s ran=%d phase=%u t636=%d f644=%u pointer=(pos %.2f vel %.2f held %u) step=%.3f slow=(%.3f,%.3f) ticks=%.2f edges=%d used=%d\n", g_gt_ms, what, ran ? 1 : 0, ph,
                 static_cast<int>(r32(ctl + 636u)), r32(ctl + 644u), rdf(ctl + 596u), rdf(ctl + 604u), r32(ctl + 593u) & 0xFFu, rdf(FRAME_STEP), ok(sm) ? rdf(sm) : -1.f, ok(sm) ? rdf(sm + 4u) : -1.f, g_ticks, g_exb_edges, g_exb_used);
}
// Log only (PSPRECOMP_EXB_LOG=1): the prompt object (r4+20 -> state words +0 state, +4 stage, +8 / +12 button counters, +16 / +20 gauges, +28 timer).
void exb_prompt_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t id = overlay_id();
    if (id != 1) {
        FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(EXB_PROMPT) : id == 3 ? dissidia_ovl_extra_lookup(EXB_PROMPT) : nullptr;
        if (f) f(rdram, ctx);
        return;
    }
    static const bool on = ENV_HOT("PSPRECOMP_EXB_LOG") != nullptr;
    const uint32_t self = static_cast<uint32_t>(ctx->r[4]);
    g_orig_exb_prompt(rdram, ctx);
    if (!on || !ok(self)) return;
    const uint32_t o = r32(self + 20u);
    if (!ok(o)) return;
    static int n = 0;
    static uint32_t last_state = 0xFFFFFFFFu, last_stage = 0xFFFFFFFFu;
    const uint32_t st = r32(o), sg = r32(o + 4u);
    if (st != last_state || sg != last_stage) n = 0;
    last_state = st; last_stage = sg;
    if (n++ > 150) return;
    std::fprintf(stderr, "[EXBP] state=%u stage=%u cnt=(%u,%u) g=(%.1f,%.1f) timer=%.2f step=%.3f ticks=%.2f\n", st, sg, r32(o + 8u), r32(o + 12u),
                 rdf(o + 16u), rdf(o + 20u), rdf(o + 28u), rdf(FRAME_STEP), g_ticks);
}
// The quicktime that starts the burst (FUN_08A40E60 and its 08A41558 / 08A41774 states) is the same kind of code: fixed steps per call,
// no dt. Same treatment as the controller (PSPRECOMP_EXB_UI=0 turns it off).
// Scales the frame time the gated EX Burst code reads: the global step and the frame timer's dt (+0x18, what menus and 2D code
// use, e.g. the countdown of the quicktime), both to what a 30 Hz frame has.
struct ExbStep {
    float step, dt; uint32_t timer;
    ExbStep() : step(rdf(FRAME_STEP)), dt(0.f), timer(r32(TIMER_PTR)) {
        const float k = 2.f / g_ticks;
        wrf(FRAME_STEP, step * k);
        if (ok(timer)) { dt = rdf(timer + 0x18u); wrf(timer + 0x18u, dt * k); }
    }
    ~ExbStep() { wrf(FRAME_STEP, step); if (ok(timer)) wrf(timer + 0x18u, dt); }
};
// Burst mini-games fire events when the burster's motion time crosses a mark: previous (actor +0x1A4) < mark <= current
// (+0x1A8). The gated controller skips updates, so for a run the previous time of burster and victim is set to the
// current time the last run saw (same script, not gone back), and restored after unless the call restarted the motion.
struct MotionSpan {
    struct Seen { uint32_t actor = 0; uint32_t script = 0; float t = 0.f; };
    static Seen s_seen[2];
    uint32_t actor[2] = {}; float own_prev[2] = {}, put[2] = {}, cur[2] = {}; bool patched[2] = {};
    explicit MotionSpan(uint32_t ctl) {
        static const bool off = ENV_HOT("PSPRECOMP_EXB_SPAN_OLD") != nullptr;
        static const bool lg = ENV_HOT("PSPRECOMP_EXB_LOG") != nullptr;
        if (off || !ok(ctl)) return;
        const bool running = r32(ctl + 632u) != 0;
        for (int w = 0; w < 2; w++) {
            const uint32_t a = running ? r32(ctl + 620u + 4u * w) : 0u;
            Seen& s = s_seen[w];
            if (!ok(a)) { s = Seen{}; continue; }
            actor[w] = a;
            const uint32_t sc = r32(a + 0x180u) & 0xFFFFu;
            own_prev[w] = rdf(a + 0x1A4u); cur[w] = rdf(a + 0x1A8u);
            if (s.actor == a && s.script == sc && s.t <= cur[w] && s.t < own_prev[w]) {
                put[w] = s.t; patched[w] = true; wrf(a + 0x1A4u, s.t);
                if (lg) std::fprintf(stderr, "[EXBSPAN] bt=%.0f actor%d scr %u prev %.2f -> %.2f cur %.2f\n", g_play_ms - g_exb_t0, w, sc, own_prev[w], s.t, cur[w]);
            }
        }
    }
    ~MotionSpan() {
        for (int w = 0; w < 2; w++) {
            const uint32_t a = actor[w];
            if (!a) continue;
            if (patched[w] && rdf(a + 0x1A4u) == put[w] && rdf(a + 0x1A8u) == cur[w]) wrf(a + 0x1A4u, own_prev[w]);   // not restarted by the call
            s_seen[w] = Seen{a, r32(a + 0x180u) & 0xFFFFu, rdf(a + 0x1A8u)};
        }
    }
};
MotionSpan::Seen MotionSpan::s_seen[2];

// PSPRECOMP_EXB_LOG: Kain's mini-game (FUN_08A47CA8) state after each controller run: stage, old / new button, the icon sprite's animation
void exb_mg_log(uint32_t ctl) {
    static const bool lg = ENV_HOT("PSPRECOMP_EXB_LOG") != nullptr;
    if (!lg || !ok(ctl) || r32(ctl + 632u) == 0) return;
    const uint32_t burster = r32(ctl + 620u), mg = r32(ctl + 0x214u), sc = ok(mg) ? r32(mg + 0x14u) : 0u;
    if (!ok(burster) || !ok(sc)) return;
    const uint32_t spr = r32(sc + 0x60u);
    const int anim = ok(spr) ? static_cast<int16_t>(r32(spr + 0xCu) & 0xFFFFu) : -1;
    static uint32_t last[5] = {}; const uint32_t now[5] = {r32(sc), r32(sc + 0x10u), r32(sc + 0x2Cu), r32(sc + 0x30u), static_cast<uint32_t>(anim)};
    if (!std::memcmp(last, now, sizeof now)) return;
    std::memcpy(last, now, sizeof now);
    std::fprintf(stderr, "[EXBMG] bt=%.0f state %u stage %u btn old %u new %u icon anim %d presses %u mt %.2f\n", g_play_ms - g_exb_t0, now[0], now[1], now[2], now[3], anim, r32(sc + 0x14u), rdf(burster + 0x1A8u));
}

bool g_exb_ui = true;
struct SplitBurst { SplitBurst() { dissidia_split_burst_code(true); } ~SplitBurst() { dissidia_split_burst_code(false); } };   // tagteam.cpp: split screen, the burst's commands are the attacker's
void exb_ui_hook(uint8_t* rdram, recomp_context* ctx) {
    SplitBurst split_burst;
    const uint32_t id = overlay_id();
    if (id != 1) {
        FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(EXB_UI) : id == 3 ? dissidia_ovl_extra_lookup(EXB_UI) : nullptr;
        if (f) f(rdram, ctx);
        return;
    }
    static float acc = 1.f;
    if (ENV_HOT("PSPRECOMP_TTCAM_EXUILOG")) {   // debug: the quicktime object (r4): +0 actor, +4, +8 state, +C, +10, +14, and the caller, once per 30 calls or on a change
        static uint32_t n = 0, lo = 0, l8 = ~0u; const uint32_t o = static_cast<uint32_t>(ctx->r[4]);
        if (ok(o) && (n++ % 30 == 0 || o != lo || r32(o + 8u) != l8)) { lo = o; l8 = r32(o + 8u);
            std::fprintf(stderr, "[EXUI] gt=%.0f obj %08X +0 %08X +4 %08X +8 %08X +C %08X +10 %08X +14 %08X +18 %08X +1C %08X ra %08X calls %u\n", g_gt_ms, o, r32(o), r32(o + 4u), r32(o + 8u), r32(o + 12u), r32(o + 16u), r32(o + 20u), r32(o + 24u), r32(o + 28u), static_cast<uint32_t>(ctx->r[31]), n); }
    }
    if (g_ticks == 2.0f || !g_exb_ui || !g_orig_exb_pressed || g_exb_in) { g_orig_exb_ui(rdram, ctx); return; }   // inside a gated call: already at 30 Hz, do not gate twice
    acc += g_ticks * 0.5f;
    if (acc < 1.f - 1e-4f) { exb_poll_held(rdram, ctx); return; }
    acc -= 1.f;
    if (acc > 1.f) acc = 0.f;
    ExbStep scaled;
    const bool was_in = g_exb_in;
    g_exb_in = true;
    g_orig_exb_ui(rdram, ctx);
    g_exb_in = was_in;
}
void exb_ctrl_hook(uint8_t* rdram, recomp_context* ctx) {
    SplitBurst split_burst;
    const uint32_t id = overlay_id();
    if (id != 1) {
        FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(EXB_CTRL) : id == 3 ? dissidia_ovl_extra_lookup(EXB_CTRL) : nullptr;
        if (f) f(rdram, ctx);
        return;
    }
    static float acc = 1.f;
    const uint32_t ctl = static_cast<uint32_t>(ctx->r[4]);
    if (g_ticks == 2.0f || !g_exb30 || !g_orig_exb_pressed || g_exb_in) { exb_log("all", ctl, true); g_orig_exb_ctrl(rdram, ctx); exb_mg_log(ctl); return; }   // g_exb_in: called from the gated UI, already at 30 Hz
    acc += g_ticks * 0.5f;
    if (acc < 1.f - 1e-4f) { exb_poll_held(rdram, ctx); exb_log("held", ctl, false); return; }
    exb_log("run ", ctl, true);
    acc -= 1.f;
    if (acc > 1.f) acc = 0.f;
    ExbStep scaled;
    MotionSpan span(ctl);
    g_exb_in = true;
    g_orig_exb_ctrl(rdram, ctx);
    g_exb_in = false;
    exb_mg_log(ctl);
}

// ---- Assist gauge ---------------------------------------------------------------------------------------------------------
// ovl FUN_08AEC1EC(this, ctrl-ish, float amount in f12): gauge (+0x18 of [ctrl+0x52C]) = clamp(gauge + amount, 0, 10000).
// PSPRECOMP_ASSIST_GAUGE=1 logs every call: amount and the return address (who adds).
constexpr uint32_t GAUGE_ADD = 0x08AEC1ECu;
FuncPtr g_orig_gauge_add = nullptr;
void gauge_add_hook(uint8_t* rdram, recomp_context* ctx) {
    static const char* e = ENV_HOT("PSPRECOMP_ASSIST_GAUGE");
    if (e && e[0] && e[0] != '0') {
        static int left = 20000;
        if (left > 0) { left--; std::fprintf(stderr, "[GAUGE_ADD] gt=%.0f amount=%.3f ra=%08X this=%08X step=%.3f\n", g_gt_ms, ctx->f[12], (unsigned)ctx->r[31], (unsigned)ctx->r[4], rdf(FRAME_STEP)); }
    }
    g_orig_gauge_add(rdram, ctx);
}

// ovl FUN_08AEC7D8(this): per update, for each assist on the field, gauge -= table * 0.01 * K (no frame step in sight).
constexpr uint32_t GAUGE_DRAIN = 0x08AEC7D8u;
FuncPtr g_orig_gauge_drain = nullptr;
uint32_t gauge_of_this(uint32_t self) {
    if (!self || !ok(self)) return 0;
    const uint32_t pc = r32(self + 8u);
    if (!pc || !ok(pc)) return 0;
    const uint32_t gp = r32(pc + 0x52Cu);
    return gp && ok(gp) ? gp + 0x18u : 0;
}
void gauge_drain_hook(uint8_t* rdram, recomp_context* ctx) {
    static const char* e = ENV_HOT("PSPRECOMP_ASSIST_GAUGE");
    const bool log = e && e[0] && e[0] != '0';
    const uint32_t self = static_cast<uint32_t>(ctx->r[4]);
    const uint32_t ga = log ? gauge_of_this(self) : 0;
    const float before = ga ? rdf(ga) : 0.f;
    g_orig_gauge_drain(rdram, ctx);
    if (ga) {
        static int left = 20000;
        const float after = rdf(ga);
        if (after != before && left > 0) { left--; std::fprintf(stderr, "[GAUGE_DRAIN] gt=%.0f %.3f -> %.3f (%.3f) step=%.3f\n", g_gt_ms, before, after, after - before, rdf(FRAME_STEP)); }
    }
}

// ovl FUN_089E97FC(side): the HUD's read of the gauge, returns the percent in f0. PSPRECOMP_ASSIST_GAUGE=1 logs it when it changes.
constexpr uint32_t GAUGE_HUD = 0x089E97FCu;
FuncPtr g_orig_gauge_hud = nullptr;
void gauge_hud_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t side = static_cast<uint32_t>(ctx->r[4]);
    g_orig_gauge_hud(rdram, ctx);
    static const char* e = ENV_HOT("PSPRECOMP_ASSIST_GAUGE");
    if (e && e[0] && e[0] != '0' && side < 2) {
        static float last[2] = {-1, -1};
        static int left = 20000;
        if (ctx->f[0] != last[side] && left > 0) {
            left--;
            const uint32_t ga = assist_gauge_addr(static_cast<int>(side));
            std::fprintf(stderr, "[GAUGE_HUD] gt=%.0f side=%u pct=%.0f raw=%.2f addr=%08X step=%.3f\n", g_gt_ms, side, ctx->f[0], ga ? rdf(ga) : -1.f, ga, rdf(FRAME_STEP));
        }
        last[side] = ctx->f[0];
    }
}

// ovl FUN_08AEC000(this, ...): the gauge's per-update tick (passive gain via FUN_08AEC338, idle drain scaled by the global step).
constexpr uint32_t GAUGE_TICK = 0x08AEC000u;
FuncPtr g_orig_gauge_tick = nullptr;
void gauge_tick_hook(uint8_t* rdram, recomp_context* ctx) {
    static const char* e = ENV_HOT("PSPRECOMP_ASSIST_GAUGE");
    const bool log = e && e[0] && e[0] != '0';
    const uint32_t self = static_cast<uint32_t>(ctx->r[4]);
    const uint32_t ga = log ? gauge_of_this(self) : 0;
    const float before = ga ? rdf(ga) : 0.f;
    g_orig_gauge_tick(rdram, ctx);
    if (ga) {
        static int n = 0, left = 6000;
        const float after = rdf(ga);
        n++;
        if ((after != before || n % 60 == 0) && left > 0) {
            left--;
            const uint32_t pc = r32(self + 8u);
            std::fprintf(stderr, "[GAUGE_TICK] gt=%.0f this=%08X %.2f -> %.2f (%+.3f) step=%.3f flags=%02X %02X %02X\n", g_gt_ms, self, before, after, after - before,
                         rdf(FRAME_STEP), (unsigned)(g_ram[psp_off((pc + 1456u + 2u))]), (unsigned)(g_ram[psp_off((pc + 1456u + 5u))]), (unsigned)(g_ram[psp_off((pc + 1456u + 4u))]));
        }
    }
}

// ovl FUN_08AED330(machine, owner): the assist gauge's state machine, one call per update per side. Its drain of the
// second gauge word (+0x1C) is partly per update, not per step, so above 30 fps it runs every rate/30-th update with
// the skipped steps added, as the PSP's 30 Hz frame does. PSPRECOMP_GAUGE30=0 turns it off.
constexpr uint32_t GAUGE_SM = 0x08AED330u;
FuncPtr g_orig_gauge_sm = nullptr;
bool g_gauge30 = true;
void gauge_sm_hook(uint8_t* rdram, recomp_context* ctx) {
    if (!g_gauge30 || g_ticks >= 2.0f || overlay_id() != 1) { g_orig_gauge_sm(rdram, ctx); return; }
    static uint32_t key[12] = {}; static float acc[12] = {};   // 2 slots + the extras' machine copies (tagteam.cpp xgauge_step)
    const uint32_t self = static_cast<uint32_t>(ctx->r[4]);
    int slot = -1;
    for (int i = 0; i < 12; i++) if (key[i] == self) slot = i;
    if (slot < 0) { for (int i = 0; i < 12 && slot < 0; i++) if (!key[i]) slot = i; if (slot < 0) slot = 0; key[slot] = self; acc[slot] = 0; }
    const float step = rdf(FRAME_STEP);
    acc[slot] += step;
    if (acc[slot] < 2.0f - 1e-3f) return;                 // not this update: the PSP frame has not "elapsed" yet
    const float run_step = acc[slot];
    acc[slot] = 0;
    wrf(FRAME_STEP, run_step);
    g_orig_gauge_sm(rdram, ctx);
    wrf(FRAME_STEP, step);
}

// ovl_battle FUN_08AC8318 (an effect component at actor +0xBA4) draws from the effect LCG (0x09AFB89C), which
// view-dependent cosmetic code also draws from. In a lock-step battle each call starts the LCG from (shared random word,
// lock-step frame, component address) and restores it afterwards. PSPRECOMP_FXEMIT_RNG_OFF=1: off.
// So do the fighter update's three effect functions: FUN_0885436C (ground effects), FUN_08859844 and FUN_08851974, which
// reloads the timer at actor +0xD3C with a random 2..6 and spawns an effect when it runs out: on copies with another
// camera it ran out on another frame (`fighter1.blockD00`, mp_teams12). PSPRECOMP_FXTIMER_RNG_OLD=1: those three as before.
constexpr uint32_t FXEMIT_FN = 0x08AC8318u, FXACTOR_FN[3] = {0x0885436Cu, 0x08851974u, 0x08859844u};
FuncPtr g_orig_fxemit = nullptr, g_orig_fxactor[3] = {};
void own_fx_rng(FuncPtr orig, bool off, uint8_t* rdram, recomp_context* ctx) {
    const uint32_t f = off ? 0u : dissidia_netplay_ls_frame();
    if (!f || overlay_id() != 1) { orig(rdram, ctx); return; }
    constexpr uint32_t EFF = 0x09AFB89Cu, SIM = 0x09AF84D0u;
    const uint32_t a0 = static_cast<uint32_t>(ctx->r[4]), saved = r32(EFF);
    uint32_t h = (r32(SIM) ^ 0x7F4A7C15u) + f * 2654435761u + a0 * 0x85EBCA6Bu; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    w32(EFF, h);
    orig(rdram, ctx);
    w32(EFF, saved);
}
void fxemit_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool off = ENV_HOT("PSPRECOMP_FXEMIT_RNG_OFF") != nullptr;
    own_fx_rng(g_orig_fxemit, off, rdram, ctx);
}
template <int K> void fxactor_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool old = ENV_HOT("PSPRECOMP_FXTIMER_RNG_OLD") != nullptr, draw = ENV_HOT("PSPRECOMP_TEST_FXLCG_DRAW") != nullptr;
    if (draw && dissidia_netplay_ls_frame()) w32(0x09AFB89Cu, r32(0x09AFB89Cu) * 0x343FDu + 0x269EC3u);   // test: this copy's camera made one more draw
    static const bool log = ENV_HOT("PSPRECOMP_FXTIMER_LOG") != nullptr;
    const uint32_t a0 = static_cast<uint32_t>(ctx->r[4]); const float was = K == 1 && log ? rdf(a0 + 0xD3Cu) : 0.f;
    own_fx_rng(g_orig_fxactor[K], old, rdram, ctx);
    if (K == 1 && log && dissidia_netplay_ls_frame() && rdf(a0 + 0xD3Cu) > was) std::fprintf(stderr, "[FXTIMER] frame %u %08X reload %.0f\n", dissidia_netplay_ls_frame(), a0, rdf(a0 + 0xD3Cu));
}

// Callers pass the floor query FUN_088976E4 a 0x30-byte result struct on their stack. A miss leaves it as it was, and some callers use it all the same:
// the ground step FUN_0883B470 copies +0x2C and +8 to actor +0x3C4..+0x3C7, the CPU brain's place record FUN_08A95CC4 takes its +0x5D flag from +0x2C,
// FUN_08AD4504 returns the surface type. Those stale stack bytes differ per copy (and after a rollback) and split the copies, so the struct is cleared
// first for every caller, as the query itself does when the stage has no collision: a miss stores 0.
constexpr uint32_t FLOORQ_FN = 0x088976E4u, GROUNDSTEP_LO = 0x0883B470u, GROUNDSTEP_HI = 0x0883C2E8u, BRAINPLACE_LO = 0x08A95CC4u, BRAINPLACE_HI = 0x08A96350u;
FuncPtr g_orig_floorq = nullptr;
void floorq_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t ra = static_cast<uint32_t>(ctx->r[31]), out = static_cast<uint32_t>(ctx->r[5]);
    static const bool old = ENV_HOT("PSPRECOMP_FLOORQ_CLEAR_OLD") != nullptr;
    static const uint32_t junk = [] { const char* e = ENV_HOT("PSPRECOMP_TEST_FLOORQ_JUNK"); return e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 16)) : 0u; }();   // test: these stack leftovers (one copy, --env-a)
    if (out && psp_guest_user_ok(out, 0x30u)) {
        if (junk) for (uint32_t i = 0; i < 0x30u; i += 4) w32(out + i, junk);
        if (!old) for (uint32_t i = 0; i < 0x30u; i += 4) w32(out + i, 0u);
        // test: every ground-step and CPU brain query of lock-step frames N..N+3 misses (no floor; `out` untouched, f0 = -FLT_MAX like a real miss), the same on every copy
        static const uint32_t miss_at = [] { const char* e = ENV_HOT("PSPRECOMP_TEST_FLOORQ_MISS"); return e ? static_cast<uint32_t>(std::atoi(e)) : 0u; }();
        const uint32_t lf = miss_at && ((ra >= GROUNDSTEP_LO && ra < GROUNDSTEP_HI) || (ra >= BRAINPLACE_LO && ra < BRAINPLACE_HI)) ? dissidia_netplay_ls_frame() : 0u;
        if (miss_at && lf >= miss_at && lf < miss_at + 4u) { ctx->f[0] = -3.40282347e+38f; return; }
    }
    g_orig_floorq(rdram, ctx);
    static const bool lg = ENV_HOT("PSPRECOMP_FLOORQ_LOG") != nullptr;   // diagnostic: ground-step queries and misses (no floor: f0 far below), every 600 calls
    if (lg && ra >= GROUNDSTEP_LO && ra < GROUNDSTEP_HI) { static uint32_t n = 0, miss = 0; n++; if (ctx->f[0] < -50.f) miss++;
        if (ctx->f[0] < -50.f || n % 600 == 0) std::fprintf(stderr, "[FLOORQ] ra %08X out %08X f0 %g: %u call(s), %u miss(es); out+8 %08X out+2C %08X\n", ra, out, static_cast<double>(ctx->f[0]), n, miss, r32(out + 8u), r32(out + 0x2Cu)); }
}

// PSPRECOMP_EXB_LOG=1: which of the button-mash style updaters (all six virtual-button tests) the burst calls (log only)
#define EXB_PROBE(NAME, ADDR) \
    FuncPtr g_orig_probe_##NAME = nullptr; \
    void probe_##NAME(uint8_t* rdram, recomp_context* ctx) { \
        const uint32_t id = overlay_id(); \
        if (id != 1) { FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(ADDR) : id == 3 ? dissidia_ovl_extra_lookup(ADDR) : nullptr; if (f) f(rdram, ctx); return; } \
        static int n = 0; if (n++ < 6 || n % 200 == 0) std::fprintf(stderr, "[EXBX] %08X called gt=%.0f n=%d\n", ADDR, g_gt_ms, n); \
        g_orig_probe_##NAME(rdram, ctx); }
EXB_PROBE(a, 0x08A32EBCu)
EXB_PROBE(b, 0x08A3419Cu)
EXB_PROBE(c, 0x08A35B20u)
EXB_PROBE(d, 0x08A36830u)
EXB_PROBE(e, 0x08A38F50u)
EXB_PROBE(f, 0x08A37A00u)


// PSPRECOMP_EXB_LOG=1: every distinct (test function, return address) of the virtual-button tests while a burst runs (log only)
#define EXB_TPROBE(NAME, ADDR) \
    FuncPtr g_orig_tp_##NAME = nullptr; \
    void tp_##NAME(uint8_t* rdram, recomp_context* ctx) { \
        const uint32_t id = overlay_id(); \
        if (id != 1) { FuncPtr f = id == 2 ? dissidia_ovl_menu_lookup(ADDR) : id == 3 ? dissidia_ovl_extra_lookup(ADDR) : nullptr; if (f) f(rdram, ctx); return; } \
        static uint32_t seen[16]; static int ns = 0; const uint32_t ra = ok(r32(0x08A405E0u)) ? r32(r32(0x08A405E0u) + 632u) : 99u; bool k = false; \
        for (int i = 0; i < ns; i++) if (seen[i] == ra) k = true; \
        if (!k && ns < 16) { seen[ns++] = ra; std::fprintf(stderr, "[EXBT] test %08X ra=%08X gt=%.0f phase=%u\n", ADDR, ra, g_gt_ms, r32(r32(0x08A405E0u) + 632u)); } \
        g_orig_tp_##NAME(rdram, ctx); }
EXB_TPROBE(t0, 0x08B320A4u)
EXB_TPROBE(t1, 0x08B3214Cu)
EXB_TPROBE(t2, 0x08B321F4u)
EXB_TPROBE(t3, 0x08B322B8u)
EXB_TPROBE(t4, 0x08B3237Cu)
EXB_TPROBE(t5, 0x08B32424u)
EXB_TPROBE(t7, 0x08B32574u)
EXB_TPROBE(t8, 0x08B3261Cu)

// ---- Effect components ------------------------------------------------------------------------------------------
// The effect runtime advances its components by dt = instance+352 (the global step x the handle's scale, written by
// FUN_0894B48C): 2.0 per update on the PSP, 1.0 per update at 60 Hz. Most components scale by it. These step once per
// update instead, so at 60 Hz they would run twice as fast or live half as long:
//   ch61  envelope     m2 0x08953A50  mult += rate per update while timer += 0.5 dt: each ramp lasts twice as many
//                                     updates with the same rate, overshoots 2x, and ch62's clamp makes it strobe
//   ch95  points       m2 0x0897F3E4  life -1, motion and history per update; only emission (acc += rate dt) by dt
//   ch100 streaks      m2 0x0897DE38  (-> FUN_08984508: emission by dt, FUN_08984B40 steps the sparks per update)
//   ch102 line burst   m2 0x08974DCC  as ch95
//   ch103 line rays    m2 0x089760E8  as ch95
//   ch68  trail path   m2 0x08966018  (-> FUN_0896B710) one ring-buffer sample per update: ch80 ribbons half as long
//   ch70  smoke path   m2 0x08967438  (-> FUN_0896C9B0) shift + drift per update
//   ch105 locus UVs    m2 0x08964B40  u -= P+48, v -= P+52 per update
// At 60 Hz each runs on every other update of its own state block (a3), with instance+352 doubled for the call: on
// those updates it does exactly what the PSP does on a 30 Hz frame (dt 2, one step), and in between it holds, as the
// PSP's picture does. The shift updates of the ch106 locus history (FUN_0896808C) run with dt x 2, the others with dt 0
// (the trail head still follows the bone). Before each shift, pos[0] of both point buffers (object +0 / +4) is restored
// to the previous shift's point. Emitter dt (runner *0x09B6F478 +136) is scaled once too.
constexpr uint32_t CUR_RUNNER = 0x09B6F478u;   // EBOOT: runner being updated (+136 instance); read by the emitters
constexpr uint32_t LOCUS_HIST = 0x0896808Cu;   // EBOOT: ch106 history update (a0 object, a1 runner, a2 params)
struct FxHookDef { uint32_t addr; const char* what; };
constexpr FxHookDef k_fx_hooks[] = {
    {0x08953A50u, "ch61 envelope"},   {0x0897F3E4u, "ch95 points"},     {0x0897DE38u, "ch100 streaks"},
    {0x08974DCCu, "ch102 lines"},     {0x089760E8u, "ch103 rays"},      {0x08966018u, "ch68 trail path"},
    {0x08967438u, "ch70 smoke path"}, {0x08964B40u, "ch105 locus UVs"},
};
constexpr int kFxHooks = static_cast<int>(sizeof(k_fx_hooks) / sizeof(k_fx_hooks[0]));
FuncPtr g_fx_orig[kFxHooks] = {};
FuncPtr g_orig_locus_hist = nullptr;
bool g_fx60 = true;

struct FxStep { uint64_t tick = 0; int phase = 0; bool ran = false, have = false; uint8_t pos0[32] = {}; };
std::unordered_map<uint32_t, FxStep> g_fx_step;
uint64_t g_fx_pruned = 0;
int g_fx_runs = 0, g_fx_holds = 0;

// Run this update? One update in every g_fx_period (2 at 60 Hz, 3 at 90 Hz, 4 at 120 Hz...) per state block; a new
// block, or one not seen on the previous update, runs at once.
bool fx_step_due(FxStep& s) {
    if (s.tick == g_tick) return s.ran;
    if (s.tick + 1 == g_tick) s.phase = (s.phase + 1) % (g_fx_period > 1 ? g_fx_period : 1);
    else s.phase = 0;
    s.tick = g_tick;
    s.ran = s.phase == 0;
    return s.ran;
}
FxStep& fx_step_of(uint32_t key) {
    if (g_tick - g_fx_pruned >= 1024) {   // forget blocks not seen for a while (ended effects)
        g_fx_pruned = g_tick;
        for (auto it = g_fx_step.begin(); it != g_fx_step.end();) it = g_tick - it->second.tick > 8 ? g_fx_step.erase(it) : std::next(it);
    }
    return g_fx_step[key];
}
// Scale instance+352 of the runner's instance (and the current runner's, if different) for one call.
struct DtScale {
    uint32_t addr[2] = {};
    float was[2] = {};
    int n = 0;
    DtScale(uint32_t runner, float k) {
        const uint32_t cur = r32(CUR_RUNNER);
        const uint32_t inst[2] = {ok(runner) ? r32(runner + 136u) : 0u, ok(cur) ? r32(cur + 136u) : 0u};
        for (uint32_t in : inst) {
            if (!ok(in) || (n && addr[0] == in + 352u)) continue;
            addr[n] = in + 352u;
            was[n] = rdf(addr[n]);
            wrf(addr[n], was[n] * k);
            n++;
        }
    }
    ~DtScale() { for (int i = n - 1; i >= 0; i--) wrf(addr[i], was[i]); }
};
bool fx_fix_on() { return g_rate > 30 && g_fx60 && !l30_active(); }   // 30 Hz logic: the components already step once per 30 Hz frame, with step 2

template <int I>
void fx_every_other_hook(uint8_t* rdram, recomp_context* ctx) {
    if (l30_active()) g_l30_calls[1][g_l30_logic_now ? 0 : 1]++;
    if (!fx_fix_on()) { g_fx_orig[I](rdram, ctx); return; }
    if (!fx_step_due(fx_step_of(static_cast<uint32_t>(ctx->r[7])))) { g_fx_holds++; return; }
    g_fx_runs++;
    DtScale dt(static_cast<uint32_t>(ctx->r[5]), 2.0f);
    g_fx_orig[I](rdram, ctx);
}
template <int... I> struct FxHookFns { static constexpr FuncPtr fns[] = {fx_every_other_hook<I>...}; };
using FxFns = FxHookFns<0, 1, 2, 3, 4, 5, 6, 7>;
static_assert(sizeof(FxFns::fns) / sizeof(FxFns::fns[0]) == kFxHooks, "one hook function per address");

void locus_hist_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]);
    if (!fx_fix_on() || !ok(obj)) { g_orig_locus_hist(rdram, ctx); return; }
    FxStep& s = fx_step_of(obj);
    const bool first = g_ram[psp_off((obj + 8u))] != 0;   // the history is (re)filled on its next shift
    bool run = fx_step_due(s);
    if (first && !run) run = s.ran = true;
    const uint32_t a = r32(obj), b = r32(obj + 4u);
    const bool bufs = ok(a) && ok(b);
    if (!run) {
        g_fx_holds++;
        DtScale dt(static_cast<uint32_t>(ctx->r[5]), 0.0f);
        g_orig_locus_hist(rdram, ctx);
        return;
    }
    g_fx_runs++;
    if (bufs && s.have && !first) {
        gw_memcpy(g_ram, g_ram + psp_off(a), s.pos0, 16);
        gw_memcpy(g_ram, g_ram + psp_off(b), s.pos0 + 16, 16);
    }
    {
        DtScale dt(static_cast<uint32_t>(ctx->r[5]), 2.0f);
        g_orig_locus_hist(rdram, ctx);
    }
    s.have = bufs;
    if (bufs) {
        std::memcpy(s.pos0, g_ram + psp_off(a), 16);
        std::memcpy(s.pos0 + 16, g_ram + psp_off(b), 16);
    }
}

// Three effects keep their mesh twice and draw the two copies in turn (the PSP's graphics chip may still read the last one): the draw
// function flips the copy's number, the update writes the coming copy only. When one gameplay frame is drawn several times (the views of a
// split screen, drawn-only frames), every second drawing got the copy the update had not touched: the zoom blur of a hard hit was squeezed
// into the left half of views 2 and 4. A drawn-only pass draws the copy its gameplay frame drew and leaves the number alone.
// PSPRECOMP_FX_PAIR_OLD=1: as before.
struct FxPairDef { uint32_t addr, num; const char* what; };   // EBOOT: draw function (a0 = the object), offset of the copy's number
constexpr FxPairDef k_fx_pairs[] = {
    {0x0895BDD4u, 8u, "ch110 zoom blur"}, {0x08960478u, 24u, "screen grid"}, {0x0897C4C8u, 8u, "strip"},
};
constexpr int kFxPairs = static_cast<int>(sizeof(k_fx_pairs) / sizeof(k_fx_pairs[0]));
FuncPtr g_fx_pair_orig[kFxPairs] = {};
struct FxPairSeen { uint64_t gen = 0; uint32_t num = 0; };
std::unordered_map<uint32_t, FxPairSeen> g_fx_pair_seen;   // object -> the copy drawn for gameplay frame gen
template <int I>
void fx_pair_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]), at = obj + k_fx_pairs[I].num;
    if (!l30_active() || !ok(obj)) { g_fx_pair_orig[I](rdram, ctx); return; }
    const uint64_t gen = static_cast<uint64_t>(g_ip_gen);
    if (g_fx_pair_seen.size() > 256) g_fx_pair_seen.clear();   // (ended effects)
    FxPairSeen& s = g_fx_pair_seen[obj];
    const uint32_t now = r32(at);
    if (g_l30_logic_now || s.gen != gen) { s.gen = gen; s.num = now; g_fx_pair_orig[I](rdram, ctx); return; }
    w32(at, s.num);
    g_fx_pair_orig[I](rdram, ctx);
    w32(at, now);
}
template <int... I> struct FxPairFns { static constexpr FuncPtr fns[] = {fx_pair_hook<I>...}; };
using FxPairs = FxPairFns<0, 1, 2>;
static_assert(sizeof(FxPairs::fns) / sizeof(FxPairs::fns[0]) == kFxPairs, "one hook function per address");

void fx_log_window() {
    if (!g_fx_runs && !g_fx_holds) return;
    std::fprintf(stderr, "[FPS] effect components stepped at 30 Hz: %d steps, %d held updates, %zu state blocks\n", g_fx_runs,
                 g_fx_holds, g_fx_step.size());
    g_fx_runs = g_fx_holds = 0;
}

void fx_install() {
    const char* e = ENV_HOT("PSPRECOMP_FX60");
    g_fx60 = !(e && e[0] == '0');
    if (const char* x = ENV_HOT("PSPRECOMP_EXB30"); x && x[0] == '0') g_exb30 = false;
    int n = 0;
    for (int i = 0; i < kFxHooks; i++) {
        g_fx_orig[i] = psp_dispatch_probe_lookup(k_fx_hooks[i].addr);
        if (g_fx_orig[i]) { psp_dispatch_register(k_fx_hooks[i].addr, FxFns::fns[i]); n++; }
        else std::fprintf(stderr, "[FPS] effect hook %s NOT installed (no function at %08X)\n", k_fx_hooks[i].what, k_fx_hooks[i].addr);
    }
    for (int i = 0; i < kFxPairs && !std::getenv("PSPRECOMP_FX_PAIR_OLD"); i++) {
        g_fx_pair_orig[i] = psp_dispatch_probe_lookup(k_fx_pairs[i].addr);
        if (g_fx_pair_orig[i]) psp_dispatch_register(k_fx_pairs[i].addr, FxPairs::fns[i]);
        else std::fprintf(stderr, "[FPS] effect mesh hook %s NOT installed (no function at %08X)\n", k_fx_pairs[i].what, k_fx_pairs[i].addr);
    }
    g_orig_locus_hist = psp_dispatch_probe_lookup(LOCUS_HIST);
    if (g_orig_locus_hist) { psp_dispatch_register(LOCUS_HIST, locus_hist_hook); n++; }
    else std::fprintf(stderr, "[FPS] effect hook ch106 locus history NOT installed (no function at %08X)\n", LOCUS_HIST);
    std::fprintf(stderr, "[FPS] %d/%d effect component hooks installed (60 Hz: stepped at 30 Hz)%s\n", n, kFxHooks + 1,
                 g_fx60 ? "" : "; off (PSPRECOMP_FX60=0)");
}

int fps_get() { return g_target.load(); }
void fps_set(int fps) {
    fps = fps >= kUnlocked ? kUnlocked : fps < 30 ? 30 : fps > 240 ? 240 : (fps + 15) / 30 * 30;   // a multiple of 30, or Unlocked
    if (g_target.exchange(fps) != fps) std::fprintf(stderr, "[FPS] target frame rate %d%s\n", fps, fps == kUnlocked ? " (unlocked)" : "");
    const int eff = fps == kUnlocked ? 240 : fps;
    psp_adhoc_set_local_fps(eff);   // told to the other players (Unlocked: 240)
    psp_present_set_target_fps(eff);   // Android: ask the display for a matching refresh rate (Unlocked: the highest it has)
}
const int k_rates[] = {30, 60, 90, 120, 150, 180, 210, 240, kUnlocked};

}  // namespace

// EX cores in the world right now (psp_screenfx.cpp pickup lights): kind-6 objects that updated within the last few frames
int dissidia_ex_cores(float (*P)[3], int max) {
    int n = 0;
    for (const CoreSeen& c : g_cores) {
        if (n >= max) break;
        if (!c.actor || !ok(c.actor) || core_clock() - c.seen > 4) continue;
        P[n][0] = rdf(c.actor + 0x80u); P[n][1] = rdf(c.actor + 0x84u); P[n][2] = rdf(c.actor + 0x88u);
        ++n;
    }
    return n;
}

uint32_t dissidia_ex_core_actor() {   // the first EX core in the world (test aids), 0 = none
    for (const CoreSeen& c : g_cores) if (c.actor && ok(c.actor) && core_clock() - c.seen <= 4) return c.actor;
    return 0;
}

// The position (actor+0x80, vec3) of the fighter nearest to `eye` among those that were updated in the last two
// seconds, for camera.cpp: the game's own camera sits behind the fighter you control, so that is the one the free camera
// pivots on. false when no fighter is known.
static uint32_t g_nearest_actor = 0;
uint32_t dissidia_nearest_actor() { return g_nearest_actor; }   // (camera.cpp, PSPRECOMP_INTROCAM_LOG=2) the actor of the last dissidia_nearest_fighter answer
bool dissidia_nearest_fighter(const float eye[3], float pos[3]) {
    float best = 1e30f;
    bool found = false;
    for (int i = 0; i < 4; i++) {
        const uint32_t a = g_fighters[i];
        if (!a || !ok(a) || g_tick - g_fighter_seen[i] > 120) continue;
        float p[3] = {rdf(a + 0x80u), rdf(a + 0x84u), rdf(a + 0x88u)};
        const float d = (p[0] - eye[0]) * (p[0] - eye[0]) + (p[1] - eye[1]) * (p[1] - eye[1]) + (p[2] - eye[2]) * (p[2] - eye[2]);
        if (d < best) { best = d; found = true; g_nearest_actor = a; pos[0] = p[0]; pos[1] = p[1]; pos[2] = p[2]; }
    }
    return found;
}

void dissidia_battle_age_set(float a) { g_battle_age = a; }   // tagteam_net.cpp: a rollback re-simulation runs the frame with the clock it had
float dissidia_battle_age() { return g_battle_age; }   // ticks (1/60 s) since the battle started running (camera.cpp)
float dissidia_logic_tick_len() { return g_ticks; }
// tagteam_hud.cpp (HUD smoothing): the gameplay-frame number (the interpolation tag's gen) of the frame that just ran;
// false = no 30 Hz logic interpolation.
GeInterpTag dissidia_list_tag() { return l30_active() ? g_l30_list_tag : GeInterpTag{}; }   // the tag that the list being built will get (lock_ring.cpp)
bool dissidia_hud_gen(uint32_t* gen) { if (!(g_replay || l30_active()) || !(g_l30_list_tag.phase > -1.0f)) return false; *gen = g_l30_list_tag.gen; return true; }   // 1/60 s per game logic frame (tagteam.cpp: its own battle clock)
// The number of the game frame that is running, or at its end the one that just ran, at every frame rate: its display list carries it (GeInterpTag::gen).
uint32_t dissidia_frame_gen() { return g_l30_list_tag.gen; }
// Rollback time sync (comm_battle.cpp, tagteam_net.cpp): push this copy back by `ms`, on the clock-paced 30 Hz schedule
// (the next gameplay frames come that much later; the blend phase follows) or else on the vertical sync grid. A wait
// inside the frame would not do it: both catch up. Negative: that much sooner (a copy that is behind catches up).
void dissidia_l30_slip_ms(double ms) {
    if (g_replay) psp_display_slip(ms);   // frame replay: the display clock paces the game frames
    else if (g_rate > 30 && l30_active() && l30_clock_paced() && g_l30_due_ms != 0) g_l30_due_ms += ms;   // the 30 Hz schedule paces the fight
    else psp_display_slip_ms(ms);   // at 30 the vertical syncs do
}

// The fighter a person controls (its brain, actor +0x5C4, is in human mode: brain +0x54 != 0), 0 if none is known (camera.cpp).
uint32_t dissidia_tagteam_local_fighter();   // tagteam.cpp: the fighter this machine's player drives in an online tag battle
uint32_t dissidia_split_player1();   // tagteam.cpp: split screen: player 1's fighter (0 = no split screen)
uint32_t dissidia_player_actor() {
    if (const uint32_t p1 = dissidia_split_player1()) return p1;
    static uint32_t last = 0;   // sticky: a lookup that fails for a frame keeps the last answer
    // In a lock-step battle both slot fighters have a human brain (+0x54 != 0) on every machine, so the local fighter
    // is the one this machine drives (a tag handover or extra), else the slot bs+84 names (bs = *0x089D6A10, slot
    // fighters bs+56 / bs+60). PSPRECOMP_CAM_PLAYER_OLD=1 turns this off.
    static const bool old = ENV_HOT("PSPRECOMP_CAM_PLAYER_OLD") != nullptr;
    if (!old && psp_adhoc_in_session()) {
        uint32_t a = dissidia_tagteam_local_fighter();
        if (!a) { const uint32_t bs = r32(0x089D6A10u); if (bs >= 0x08800000u && bs < 0x0A000000u && r32(bs + 72u) != 0) a = r32(bs + 56u + 4u * (r32(bs + 84u) & 1u)); }
        if (a && ok(a) && g_ram[psp_off((a + 0x542u))] == 0) {
            static const bool plog = ENV_HOT("PSPRECOMP_CAM_PLAYERLOG") != nullptr; static uint32_t shown = 0; static int n = 0;
            if (plog && a != shown && n++ < 60) {   // test aid: the local fighter vs what the old "first fighter with a human brain" would answer
                uint32_t o = 0; for (int i = 0; i < 4 && !o; i++) { const uint32_t f = g_fighters[i]; if (!f || !ok(f) || g_tick - g_fighter_seen[i] > 120) continue; const uint32_t b = r32(f + 0x5C4u); if (ok(b) && r32(b + 0x54u) != 0) o = f; }
                const uint32_t bs = r32(0x089D6A10u);
                std::fprintf(stderr, "[CAMPLAYER] local fighter %08X (bs+84 %u, slots %08X %08X); the old answer: %08X%s\n", a, (bs >= 0x08800000u && bs < 0x0A000000u) ? r32(bs + 84u) : 99u, r32(bs + 56u), r32(bs + 60u), o, o != a ? "  <- DIFFERENT" : "");
            }
            shown = a; return last = a;
        }
    }
    for (int i = 0; i < 4; i++) {
        const uint32_t a = g_fighters[i];
        if (!a || !ok(a) || g_tick - g_fighter_seen[i] > 120) continue;
        const uint32_t brain = r32(a + 0x5C4u);
        if (ok(brain) && r32(brain + 0x54u) != 0) return last = a;
    }
    return last && ok(last) && g_ram[psp_off((last + 0x542u))] == 0 ? last : 0u;
}

// The fighters on stage now (updated within the last 2 s), for discord_presence.cpp: fills up to `max` actors, returns the count.
// Safe to call from another thread (it only reads words that the game thread writes whole).
int dissidia_live_fighters(uint32_t* out, int max) {
    int n = 0;
    if (overlay_id() != 1) return 0;
    for (int i = 0; i < 4 && n < max; i++) {
        const uint32_t a = g_fighters[i];
        if (!a || !ok(a) || g_tick - g_fighter_seen[i] > 120 || g_ram[psp_off((a + 0x542u))] != 0) continue;
        out[n++] = a;
    }
    return n;
}
// The assists (kind 1) and summoned / thrown objects (3, 6 ..) seen this battle (spectate.cpp: summon / assist flags). Game thread.
int dissidia_spectate_objects(uint32_t* out, int max) { int n = 0; for (uint32_t o : g_objects) if (o && ok(o) && n < max) out[n++] = o; return n; }
// charId of a fighter (-99 = unknown) and the object-table type of its model (actor +0x2F8 -> its object record: +6 charId,
// +8 type: 0 player, 5 manikin), and whether a person drives it (brain +0x54 != 0, as dissidia_player_actor).
int dissidia_fighter_char_id(uint32_t a) { return ok(a) ? fighter_char(a) : -99; }
int dissidia_fighter_model_type(uint32_t a) {
    const uint32_t info = ok(a) ? r32(a + 0x2F8u) : 0u;
    return ok(info) ? g_ram[psp_off((info + 8u))] : -1;
}
// The fighter this copy's player drives: actor +0x5B0 bit 0x04 (0x...35 vs 0x...31; +0x760 is only set on it too). Unlike the brain's
// human mode (+0x54, set for every pad-driven fighter, the remote players' too) it tells the local player apart in Communications Mode
// (found by diffing two copies in one Group Battle; the same in a single-player Quick Battle).
bool dissidia_fighter_local(uint32_t a) { return ok(a) && (r32(a + 0x5B0u) & 0x4u) != 0; }
uint32_t dissidia_fighter_brain_mode(uint32_t a) {   // brain +0x54 (0 = CPU), for logs
    const uint32_t brain = ok(a) ? r32(a + 0x5C4u) : 0u;
    return ok(brain) ? r32(brain + 0x54u) : 0xFFFFFFFFu;
}
bool dissidia_fighter_human(uint32_t a) {
    const uint32_t brain = ok(a) ? r32(a + 0x5C4u) : 0u;
    return ok(brain) && r32(brain + 0x54u) != 0;
}

// Ticks (1/60 s) one game frame advances: 2 at 30 Hz, 1 at 60 Hz, 2/3 at 90 Hz, 0.5 at 120 Hz.
float dissidia_frame_ticks() { return g_ticks; }
// 30 Hz logic applies once the fight is past its intro (7 s of battle: the intro sequence did not finish with drawn-only frames in it)
namespace {
// Where frames are generated (and the game capped for it): not the intro, the victory / defeat scene or the result screens
// (docs/battle-engine/camera-hud.md).
bool fg_fight_phase() {
    const uint32_t ph = overlay_id() == 1 ? dissidia_rb_battle_phase() : 0;
    return ph == 3 || (ph == 4 && dissidia_tagteam_mid_finish());
}
// A fight, not the Story Mode world map: the map runs on the battle overlay too, with its walker as an actor, but its
// battle object (*0x089D6A10) has no fighters at +0x38 / +0x3C. With 30 Hz logic there, entering its menu overlay hung.
bool in_fight() {
    const uint32_t bo = r32(0x089D6A10u);
    return ok(bo) && (r32(bo + 0x38u) || r32(bo + 0x3Cu));
}
// The world map runs in slow motion above 30 fps, so the frame rate is held at 30 there. The walker's updates start it (a fight
// that is still loading has no fighters yet either); it lasts until the map's battle object is gone or gets fighters.
// PSPRECOMP_FIELD_FPS_OLD=1: the set frame rate.
bool on_world_map() {
    static const bool old = ENV_HOT("PSPRECOMP_FIELD_FPS_OLD") != nullptr;
    static bool on = false;
    const bool was = on;
    on = !old && overlay_id() == 1 && ok(r32(0x089D6A10u)) && !in_fight() && (on || battle_running());
    if (on != was) std::fprintf(stderr, "[FPS] world map: %s\n", on ? "held at 30 fps" : "left");
    return on;
}
bool l30_active() {
    static bool on = false;
    static const bool from_clock = ENV_HOT("PSPRECOMP_L30_FROM_CLOCK") != nullptr;   // experiment: only from the test clock on
    // Online it stays on when the player sets 30 in the fight: switching it off ran one lock-step frame with a zero step on that copy only, and the copies split.
    // (A fight that starts at 30 runs without it, as offline.) PSPRECOMP_NET_L30RATE_OLD=1: off at 30.
    static const bool rate_old = ENV_HOT("PSPRECOMP_NET_L30RATE_OLD") != nullptr;
    const bool rate_ok = (!rate_old && online_play()) || g_rate > 30;   // (online_play first: it has to see every frame)
    const bool want = logic30() && g_rate > 30 && overlay_id() == 1 && (from_clock ? g_gt_started : battle_running()) && in_fight();
    if (want && !on) { g_l30_frame = 0; g_l30_logic_now = true; g_l30_dec_frame = ~0ull; g_l30_due_ms = 0; g_l30_end_ms = 0; }
    const bool was = on;
    // A summon cut-in (also pause, KO cams) stops the fighters' updates for seconds and battle_running() goes false,
    // which would turn 30 Hz logic off and play the cut-in in slow motion. So the mode is held for up to 12 s
    // (PSPRECOMP_L30_HOLD_MS) after the last frame with updating fighters, while the fight overlay stays up.
    static const int64_t hold_ms = ENV_HOT("PSPRECOMP_L30_HOLD_MS") ? std::atoll(ENV_HOT("PSPRECOMP_L30_HOLD_MS")) : 12000;
    static int64_t last_run_ms = 0;
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const bool running = battle_running();
    if (running) last_run_ms = now_ms;
    const bool held = !running && now_ms - last_run_ms < hold_ms;
    on = want || (g_replay && g_rv_n) || (on && logic30() && rate_ok && overlay_id() == 1 && (running || held) && in_fight());
    if (on != was) std::fprintf(stderr, "[FPS] 30 Hz logic %s\n", on ? "on (fight)" : "off");
    psp_perfline::logic30.store(on ? 1 : 0, std::memory_order_relaxed);
    return on;
}
// Frame replay instead of 30 Hz logic with drawn-only frames: for the same frames, while the renderer can (ge_draw_take_ok). It also stays on for as long as the
// pause menu is open.
bool replay_wanted(int rate, bool link_ok) {
    static const bool off = [] { const char* e = std::getenv("PSPRECOMP_REPLAY"); return e && e[0] == '0'; }();
    static bool on = false;
    static int64_t last_run_ms = 0;
    const bool running = battle_running();
    const int64_t now = now_ms();
    if (running) last_run_ms = now;
    // test aid PSPRECOMP_TEST_REPLAY_FLIP=<ms>: replay is off every other <ms> of a fight, to compare both ways on the same picture
    static const int flip = ENV_HOT("PSPRECOMP_TEST_REPLAY_FLIP") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_REPLAY_FLIP")) : 0;
    const bool flip_off = flip > 0 && ((now / flip) & 1);
    const bool can = !off && !flip_off && g_logic30 && rate > 30 && !g_scope_all && overlay_id() == 1 && link_ok && l30_clock_paced()
                     && !psp_debug_cam_frozen() && ge_draw_take_check_every() == 0 && ge_draw_take_ok() && in_fight();
    on = can && (running || (on && (g_hud_pause_hold || now - last_run_ms < 12000)));
    return on;
}
}  // namespace
// Factor for a value the game keeps as "ticks per 30 Hz frame" (the actor own clock): 1 at 30 Hz, 0.5 at 60 Hz.
float dissidia_own_clock_scale() { return g_ticks * 0.5f; }

// PSPRECOMP_TEST_NO_AI=1 (test harnesses): the CPU brain tick (FUN_08A64400, a0 = actor +0x5C4) returns at once for CPU
// brains (+0x54 == 0) once the test clock runs (earlier leaves the fight stuck in its intro). Settings > Debug > Enemy
// AI does the same live, after 7 s of fight. PSPRECOMP_DBG_NOAI=1 starts with it off.
FuncPtr g_orig_cpu_tick = nullptr;
void cpu_tick_noai_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t brain = static_cast<uint32_t>(ctx->r[4]);
    const bool off = (g_env_no_ai && g_gt_started) || (g_dbg_no_ai && g_ai_armed) || dissidia_training_ai_skip(brain);
    if (off && ok(brain) && static_cast<int32_t>(r32(brain + 0x54u)) == 0) return;   // only once the fight runs: the intro waits for the brains
    g_orig_cpu_tick(rdram, ctx);
}

// True while the debug menu / test harness has the CPU brains switched off (tagteam.cpp hooks the same brain tick and has to honour it).
bool dissidia_cpu_ai_off() { return (g_env_no_ai && g_gt_started) || (g_dbg_no_ai && g_ai_armed); }
// The battle pause menu is being built (menu_settings.cpp): the ultrawide HUD sides go back to the middle at once.
bool dissidia_game_paused() { const uint32_t mgr = r32(UI_MGR_PTR); return ok(mgr) && g_ram[psp_off((mgr + 34u))] != 0; }   // the UI manager's paused flag (pause menu)
void dissidia_hud_pause_opened() { g_hud_pause_hold = true; g_hud_pause_tick = g_tick; ge_draw_hud_sides_off(); psp_fg_allow(false); psp_display_set_clock_fight(false); }

void dissidia_framerate_install(uint8_t* rdram) {
    g_ram = rdram;
    {   // tall windows in battle: the HUD's top strip (buffs, EX / assist icons, multipliers, move names: PSP rows
        // 0-39) is pinned to the top of the window, the bottom strip (portraits, HP / Bravery bars, gauges: draws
        // within rows 145-271; the portraits are sprites from row 162, the visible part from about row 175) to its
        // bottom edge (ge_draw_set_hud_zones). PSPRECOMP_TALL_HUD=0 keeps the HUD with the centred picture.
        const char* h = ENV_HOT("PSPRECOMP_TALL_HUD");
        static constexpr uint64_t RING[] = {0x53F4A5375C72ED7Dull, 0xB92A42C70CD0F644ull};   // the lock-on ring's sheet, by content (its address changes with the way into the fight)
        ge_texture_want_ids(true);
        if (!(h && h[0] == '0')) {
            ge_draw_set_hud_zones(40, 127, 97);
            // Ultrawide: the player's half of the HUD goes to the left edge, the opponent's to the right, matched by texture
            // content id. The move-name box and stage Bravery stay in the middle, with distances allowing for HUD shake.
            // VRAM textures (popups) are left alone.
            constexpr uint64_t ATLAS = 0xC3761F427B671E53ull;    // HUD atlas (bars, digits, caps), was at 0xC73A70
            constexpr uint64_t FONT = 0x99C88C37C0B0A8C4ull;     // message / move-name font (0xC8DF30)
            constexpr uint64_t MSGLINE = 0xAB86B48E3A1F876Full;  // message frame line and sparkle (0xC3CAF0)
            ge_draw_set_hud_sides(16, 10, true);
            ge_draw_add_hud_centre_piece(ATLAS, 0, 128, 64, 128, 238, 70);
            ge_draw_add_hud_glide_piece(ATLAS, 0, 128, 64, 128, 30, 60);
            // the sides only while the fight HUD is drawn (HP numbers, multiplier, Bravery orb): not the KO, the results, the reward /
            // summonstone notices or the menu after the fight, whose banners and help line use the same rows
            static const uint64_t anchors[] = {0x5CF95A29E0D11A94ull, 0xC271511D71C1FE78ull, 0x2C6C6E51D52FB9A8ull};
            ge_draw_set_hud_anchor_tex(anchors, 3);
            // on the picture in every window: the lock-on ring's sheet (ring, "LOCK ON", pointer to a target out of view; two palettes)
            // and the lettering before the fight ("VS", "RULES", "AP Chance", its bars)
            static const uint64_t fixed_ids[] = {RING[0], RING[1], 0xC905E26819480808ull};
            ge_draw_set_hud_fixed_ids(fixed_ids, 3);
            // the 3D lock-on ring at the target's feet (untextured: an 84-vertex disc and a 6-vertex strip, vertex type 0x98): not an
            // effect light (Vulkan ray tracing lit the fighter cyan from it)
            static const uint32_t ring_draws[][3] = {{0x98u, 3u, 84u}, {0x98u, 4u, 6u}};
            ge_draw_set_fx_light_skip_draws(ring_draws, 2);
            // the messages ("accessory created!", "Counterattack initialized!") stack downward to about row 136: their font and frame
            ge_draw_add_hud_top_tex(FONT, 140);
            ge_draw_add_hud_top_tex(MSGLINE, 140);
            ge_draw_add_hud_top_tex(0x62FA17196827D7F6ull, 140);   // buff icons, and the icon of a message line (0xC2E5B0)
            // Prompts and popups that follow a fighter (the EX Mode Burst icon, Kain's burst commands, text over a
            // fighter) are drawn between the strips too, so such textures stay centred for 1.5 s (90 frames at 60 fps).
            // The HUD has nothing near the middle of the bottom strip above row 200, where those prompts sit.
            ge_draw_set_hud_free(90, 200, 60);
            // the flash at a Bravery Break: rays and glints radiating from the broken fighter's number
            ge_draw_add_hud_anchored_tex(0x8E86126767991506ull);
            // the normal HUD's textures that still move during an EX Burst (ge_draw_hud_sides_restrict): the atlas
            // (bars, Bravery digits, caps), HP numbers, multiplier, Bravery orb, buff icons, portraits and their frames
            // (ids from a Kain burst with PSPRECOMP_WIDE_HUD_BURST=all: the textures that moved before the burst).
            static const uint64_t burst_ids[] = {ATLAS, anchors[0], anchors[1], anchors[2], 0x62FA17196827D7F6ull,
                                                 0x1E1517AEF61068D8ull, 0x9ED2A19B68CE565Dull, 0xE0B29F7C3D1316E1ull, 0xB08C9C934B786D42ull,
                                                 0x843AF5766873A6AEull};   // the BREAK label in place of a broken fighter's Bravery
            ge_draw_set_hud_restrict_ids(burst_ids, 10);
            static const uint64_t hp[] = {0x9D3B9E83403A7369ull}, brv[] = {0x00D0D604541AB9EFull};   // damage digits
            ge_draw_add_vr_hud(VrHudPart::Target, RING, 2); ge_draw_add_vr_hud(VrHudPart::Target, brv, 1); ge_draw_add_vr_hud(VrHudPart::Fighter, hp, 1);
        }
        // the four arcs of the lock-on ring go with the fighter they are on: on the blended scene, on the turned view and with a
        // changed field of view (psp_ge_draw.cpp ge_draw_follow_mark)
        if (!ENV_HOT("PSPRECOMP_TAGTEAM_HUDSMOOTH_OLD")) for (uint64_t id : RING) ge_draw_add_hud_follow_piece(id, 0, 20, 0, 18);
    }
    const char* e = ENV_HOT("PSPRECOMP_FPS");
    if (e && std::atoi(e) >= kUnlocked) g_target = kUnlocked;
    else if (e && std::atoi(e) >= 30) g_target = (std::min(std::atoi(e), 240) + 15) / 30 * 30;
    if ((e = ENV_HOT("PSPRECOMP_UNLOCK")) && e[0] == '0') g_unlock_ok = false;
    g_scope_all = (e = ENV_HOT("PSPRECOMP_FPS_SCOPE")) && std::strcmp(e, "all") == 0;
    g_log = (e = ENV_HOT("PSPRECOMP_FPS_LOG")) && e[0] && e[0] != '0';
    g_actor_log = (e = ENV_HOT("PSPRECOMP_ASSIST_LOG")) && e[0] && e[0] != '0';
    g_fighter_log = (e = ENV_HOT("PSPRECOMP_FIGHTER_LOG")) && e[0] && e[0] != '0';
    if ((e = ENV_HOT("PSPRECOMP_PRESS_LATCH")) && e[0]) { g_press_ms = float(std::atof(e)); if (g_press_ms == 1.0f) g_press_ms = 33.4f; }
    g_press_latch = g_press_ms > 0.5f;
    if ((e = ENV_HOT("PSPRECOMP_ACTION_START_STEP")) && e[0] == '0') g_action_start_step = false;
    testdrive_install();
    if (const char* id = ENV_HOT("PSPRECOMP_INPUT_DEBUG"); id && id[0] && id[0] != '0') { g_input_dbg = true; std::fprintf(stderr, "[FPS] input debug on (buttons on screen, [INPUT] log)\n"); }
    g_fighter_dump = g_fighter_log && (e = ENV_HOT("PSPRECOMP_FIGHTER_DUMP")) && e[0] && e[0] != '0';
    g_orig_frame_end = psp_dispatch_probe_lookup(FRAME_END);
    g_orig_pad = psp_dispatch_probe_lookup(PAD_SET);
    g_orig_actor_dt = psp_dispatch_probe_lookup(ACTOR_DT);
    g_orig_cam_dt = dissidia_ovl_battle_lookup(CAM_DT);
    g_orig_pressed = dissidia_ovl_battle_lookup(PRESSED);
    if (!g_orig_frame_end || !g_orig_pad || !g_orig_actor_dt || !g_orig_cam_dt) {
        std::fprintf(stderr, "[FPS] hooks NOT installed (frame end %p pad %p actor dt %p camera dt %p): 30 Hz only\n",
                     (void*)g_orig_frame_end, (void*)g_orig_pad, (void*)g_orig_actor_dt, (void*)g_orig_cam_dt);
        return;
    }
    psp_dispatch_register(FRAME_END, frame_end_hook);
    g_orig_send_list = psp_dispatch_probe_lookup(SEND_LIST);
    g_orig_begin_list = psp_dispatch_probe_lookup(BEGIN_LIST);
    if (g_orig_send_list && g_orig_begin_list) { psp_dispatch_register(SEND_LIST, send_list_hook); psp_dispatch_register(BEGIN_LIST, begin_list_hook); }
    psp_dispatch_register(PAD_SET, pad_set_hook);
    psp_dispatch_register(ACTOR_DT, actor_dt_hook);
    psp_dispatch_register(CAM_DT, cam_dt_hook);
    if (const char* fs = ENV_HOT("PSPRECOMP_FACE_STEP"); fs && fs[0] == '0') g_face_fix = false;
    if (!ENV_HOT("PSPRECOMP_EYESTUCK_OFF") && (g_orig_face_xfer = psp_dispatch_probe_lookup(FACE_XFER))) {
        psp_dispatch_register(FACE_XFER, face_xfer_hook);
        if ((g_orig_face_copy = psp_dispatch_probe_lookup(FACE_COPY))) psp_dispatch_register(FACE_COPY, face_copy_hook);
        if ((g_orig_face_event = psp_dispatch_probe_lookup(FACE_EVENT))) psp_dispatch_register(FACE_EVENT, face_event_hook);
        if ((g_orig_face_swap = psp_dispatch_probe_lookup(FACE_SWAP))) psp_dispatch_register(FACE_SWAP, face_swap_hook);
    }
    if ((g_face_fix || g_face_log) && (g_orig_face_step = psp_dispatch_probe_lookup(FACE_STEP))) psp_dispatch_register(FACE_STEP, face_step_hook);
    if ((g_orig_exb_pressed = dissidia_ovl_battle_lookup(EXB_PRESSED))) psp_dispatch_register(EXB_PRESSED, exb_pressed_hook);
    if ((g_orig_exb_pressed2 = dissidia_ovl_battle_lookup(EXB_PRESSED2))) psp_dispatch_register(EXB_PRESSED2, exb_pressed2_hook);
    if ((g_orig_fxemit = dissidia_ovl_battle_lookup(FXEMIT_FN))) psp_dispatch_register(FXEMIT_FN, fxemit_hook);
    { const FuncPtr h[3] = {fxactor_hook<0>, fxactor_hook<1>, fxactor_hook<2>};
      for (int k = 0; k < 3; k++) if ((g_orig_fxactor[k] = psp_dispatch_probe_lookup(FXACTOR_FN[k]))) psp_dispatch_register(FXACTOR_FN[k], h[k]); }
    if ((!ENV_HOT("PSPRECOMP_FLOORQ_CLEAR_OLD") || ENV_HOT("PSPRECOMP_TEST_FLOORQ_JUNK") || ENV_HOT("PSPRECOMP_FLOORQ_LOG") || ENV_HOT("PSPRECOMP_TEST_FLOORQ_MISS")) && (g_orig_floorq = psp_dispatch_probe_lookup(FLOORQ_FN))) psp_dispatch_register(FLOORQ_FN, floorq_hook);
    VtReg<kNV - 1>::go();   // sticky presses for every virtual-button test the gated burst code calls (+ counts with PSPRECOMP_EXB_LOG)
    if (ENV_HOT("PSPRECOMP_EXB_LOG")) {
        if ((g_orig_probe_a = dissidia_ovl_battle_lookup(0x08A32EBCu))) psp_dispatch_register(0x08A32EBCu, probe_a);
        if ((g_orig_probe_b = dissidia_ovl_battle_lookup(0x08A3419Cu))) psp_dispatch_register(0x08A3419Cu, probe_b);
        if ((g_orig_probe_c = dissidia_ovl_battle_lookup(0x08A35B20u))) psp_dispatch_register(0x08A35B20u, probe_c);
        if ((g_orig_probe_d = dissidia_ovl_battle_lookup(0x08A36830u))) psp_dispatch_register(0x08A36830u, probe_d);
        if ((g_orig_probe_e = dissidia_ovl_battle_lookup(0x08A38F50u))) psp_dispatch_register(0x08A38F50u, probe_e);
        if ((g_orig_probe_f = dissidia_ovl_battle_lookup(0x08A37A00u))) psp_dispatch_register(0x08A37A00u, probe_f);
    }
    if (ENV_HOT("PSPRECOMP_EXB_LOG") && (g_orig_exb_prompt = dissidia_ovl_battle_lookup(EXB_PROMPT))) psp_dispatch_register(EXB_PROMPT, exb_prompt_hook);
    if (const char* x = ENV_HOT("PSPRECOMP_EXB_UI"); x && x[0] == '0') g_exb_ui = false;
    if ((g_orig_exb_ui = dissidia_ovl_battle_lookup(EXB_UI))) psp_dispatch_register(EXB_UI, exb_ui_hook);
    if ((g_orig_exb_ctrl = dissidia_ovl_battle_lookup(EXB_CTRL))) psp_dispatch_register(EXB_CTRL, exb_ctrl_hook);
    else std::fprintf(stderr, "[FPS] EX Burst controller hook NOT installed\n");
    if ((g_orig_gauge_add = dissidia_ovl_battle_lookup(GAUGE_ADD))) psp_dispatch_register(GAUGE_ADD, gauge_add_hook);
    if ((g_orig_gauge_drain = dissidia_ovl_battle_lookup(GAUGE_DRAIN))) psp_dispatch_register(GAUGE_DRAIN, gauge_drain_hook);
    if ((g_orig_gauge_hud = dissidia_ovl_battle_lookup(GAUGE_HUD))) psp_dispatch_register(GAUGE_HUD, gauge_hud_hook);
    if ((g_orig_gauge_tick = dissidia_ovl_battle_lookup(GAUGE_TICK))) psp_dispatch_register(GAUGE_TICK, gauge_tick_hook);
    if (const char* x = ENV_HOT("PSPRECOMP_GAUGE30"); x && x[0] == '0') g_gauge30 = false;
    if ((g_orig_gauge_sm = dissidia_ovl_battle_lookup(GAUGE_SM))) psp_dispatch_register(GAUGE_SM, gauge_sm_hook);
    if (g_orig_pressed) psp_dispatch_register(PRESSED, pressed_hook);
    if (const char* g = ENV_HOT("PSPRECOMP_JECHT_GRID"); g && g[0] == '0') g_jecht_grid = false;
    psp_ctrl_set_filter(jecht_grid_filter);
    if (!ENV_HOT("PSPRECOMP_LOCKON_OLD")) padmap::set_lock_defaults(true);   // the triggers switch the lock-on
    // Button chord window: ordinary combat only. Not in menus, the pause menu, outside the fight, or during an EX
    // Burst, where a press held back, merged or lost in the window matters.
    psp_ctrl_set_chord_gate([]() -> bool {
        static const bool always = ENV_HOT("PSPRECOMP_CHORD_ALWAYS") != nullptr;   // test aid: the old gate (any time the battle overlay runs)
        if (always) return overlay_id() == 1;
        if (overlay_id() != 1 || !in_fight()) return false;
        const uint32_t mgr = r32(UI_MGR_PTR);
        if (ok(mgr) && g_ram[psp_off((mgr + 34u))] != 0) return false;   // the UI manager's paused flag (pause menu)
        const uint32_t bm = r32(0x08A405E0u);
        if (ok(bm) && r32(bm + 632u) != 0) return false;                      // an EX Burst phase is running
        return true;
    });
    if ((g_orig_chain_check = dissidia_ovl_battle_lookup(CHAIN_CHECK))) psp_dispatch_register(CHAIN_CHECK, chain_check_hook);
    if ((g_orig_gate_37 = dissidia_ovl_battle_lookup(GATE_37))) psp_dispatch_register(GATE_37, gate_37_hook);
    if ((g_orig_gate_36 = dissidia_ovl_battle_lookup(GATE_36))) psp_dispatch_register(GATE_36, gate_36_hook);
    if ((g_orig_gate_3a = dissidia_ovl_battle_lookup(GATE_3A))) psp_dispatch_register(GATE_3A, gate_3a_hook);
    if (const char* d = ENV_HOT("PSPRECOMP_DBG_COMBO"); d && d[0] && d[0] != '0') g_dbg_combo = true;   // start with the debug options on (tests)
    if (const char* d = ENV_HOT("PSPRECOMP_DBG_NOAI"); d && d[0] && d[0] != '0') g_dbg_no_ai = true;
    if (const char* na = ENV_HOT("PSPRECOMP_TEST_NO_AI"); na && na[0] && na[0] != '0') g_env_no_ai = true;
    if ((g_orig_cpu_tick = dissidia_ovl_battle_lookup(CPU_TICK))) psp_dispatch_register(CPU_TICK, cpu_tick_noai_hook);
    if (const char* l3 = ENV_HOT("PSPRECOMP_LOGIC30"); l3 && l3[0] == '0') g_logic30 = false;   // default on
    if (const char* rl = ENV_HOT("PSPRECOMP_TASK_RUNLOG"))
        for (const char* q = rl; *q;) { g_runlog_ticks.push_back(std::strtoull(q, nullptr, 10)); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; }
    if ((g_orig_task_run = psp_dispatch_probe_lookup(0x0888245Cu))) psp_dispatch_register(0x0888245Cu, task_run_hook);
    for (int i = 0; i < 3; i++) if ((g_orig_effect_task[i] = psp_dispatch_probe_lookup(kEffectTasks[i])))
        psp_dispatch_register(kEffectTasks[i], i == 0 ? effect_task_hook<0> : i == 1 ? effect_task_hook<1> : effect_task_hook<2>);
    if ((g_orig_hud_2d = psp_dispatch_probe_lookup(0x088D15BCu))) psp_dispatch_register(0x088D15BCu, hud_2d_hook);
    if ((g_orig_popups = psp_dispatch_probe_lookup(0x0885883Cu))) psp_dispatch_register(0x0885883Cu, popup_hook);
    if ((g_orig_texts = psp_dispatch_probe_lookup(0x08859194u))) psp_dispatch_register(0x08859194u, texts_hook);
    if ((g_orig_net_task = psp_dispatch_probe_lookup(0x0890E794u))) psp_dispatch_register(0x0890E794u, net_task_hook);
    if (ENV_HOT("PSPRECOMP_TASK_TRACE")) {
        if ((g_orig_task_exec = psp_dispatch_probe_lookup(0x088413D0u))) psp_dispatch_register(0x088413D0u, task_exec_hook);
        if ((g_orig_task_draw = psp_dispatch_probe_lookup(0x088881BCu))) psp_dispatch_register(0x088881BCu, task_draw_hook);
    }
    if (ENV_HOT("PSPRECOMP_TEST_PARITY") && (g_orig_take_hit = psp_dispatch_probe_lookup(0x0883A150u))) psp_dispatch_register(0x0883A150u, take_hit_hook);   // test only
    if (g_orig_cpu_tick) {
        psp_settings_add_debug_toggle({"Enemy AI", "Enemy AI (debug)\nOff: the CPU fighter stands still and takes hits. Starts about 7 s into a fight. This session only.",
                                       +[]() { return !g_dbg_no_ai; }, +[](bool on) { g_dbg_no_ai = !on; }, false, true});
    }
    psp_settings_add_debug_toggle({"Free Camera", "Debug camera (debug)\nThe game stops and you move the camera: left stick / WASD move, right stick / arrows look, triggers / Q E go down and up. START / Space runs the game. SELECT + R3 or F5 switches it in the game. Not in multiplayer.",
                                   +[]() { return psp_debug_cam_active(); }, +[](bool on) { psp_debug_cam_set(on); }, false, false});
    psp_settings_add_debug_toggle({"Hide HUD", "Hide HUD (debug)\nOn: battles are drawn without the HUD, the bars over the fighters, the target lines and the mini map, for pictures and videos. Works with Free Camera. The pause menu is hidden too. This session only.",
                                   +[]() { return ge_draw_hide_hud(); }, +[](bool on) { ge_draw_set_hide_hud(on); }, false, false});
    psp_settings_add_debug_toggle({"Jecht Combo Timing", "Jecht combo helper (debug)\nThe screen edge flashes green when the window for his next chain press opens, and each press shows GOOD, TOO EARLY or TOO LATE with the milliseconds off. This session only.",
                                   +[]() { return g_dbg_combo; }, +[](bool on) { g_dbg_combo = on; }, true, false});
    psp_settings_add_debug_toggle({"Frame Spread", "Slow-tick frame spread (debug)\nAfter a slow gameplay frame (30 ms or more). This session only.\n=On: one extra drawn frame evens out the spike, and game time slips by a frame.\n=Off: no slip (default).",
                                   +[]() { return g_l30_spread_on; }, +[](bool on) { g_l30_spread_on = on; }, true, false});
    if ((g_orig_pad_set_state = dissidia_ovl_battle_lookup(PAD_SET_STATE)) && (g_orig_pad_set_pending = dissidia_ovl_battle_lookup(PAD_SET_PENDING))) {   // always: the tag team blocks pads too
        psp_dispatch_register(PAD_SET_STATE, pad_set_state_hook); psp_dispatch_register(PAD_SET_PENDING, pad_set_pending_hook);
        if (g_test_ai_off) std::fprintf(stderr, "[FPS] test: CPU AI input off\n");
    }
    std::fprintf(stderr, "[FPS] press latch %s (pressed-test hook %s)\n", g_press_latch ? "on" : "off", g_orig_pressed ? "installed" : "NOT FOUND");
    if ((g_orig_rootmotion = psp_dispatch_probe_lookup(ROOT_MOTION))) psp_dispatch_register(ROOT_MOTION, root_motion_hook);
    else std::fprintf(stderr, "[FPS] root motion hook NOT installed (no function at %08X)\n", ROOT_MOTION);
    if (const char* us = ENV_HOT("PSPRECOMP_UI_STEP"); us && us[0] == '0') g_ui_step = false;
    if ((g_orig_ui_param = psp_dispatch_probe_lookup(UI_PARAM_STEP))) psp_dispatch_register(UI_PARAM_STEP, ui_param_hook);
    else std::fprintf(stderr, "[FPS] UI step hook NOT installed (no function at %08X)\n", UI_PARAM_STEP);
    if ((g_orig_ui_update = psp_dispatch_probe_lookup(UI_UPDATE))) psp_dispatch_register(UI_UPDATE, ui_update_hook);
    else std::fprintf(stderr, "[FPS] UI update hook NOT installed (no function at %08X)\n", UI_UPDATE);
    if ((g_orig_slowmo = psp_dispatch_probe_lookup(SLOWMO_FRAME))) {
        psp_dispatch_register(SLOWMO_FRAME, global_step_hook);   // global_step_hook -> slowmo_frame_hook -> the game's FUN_08864DD8
        g_orig_global_step = slowmo_frame_hook;
    }
    else std::fprintf(stderr, "[FPS] slow-motion hook NOT installed (no function at %08X)\n", SLOWMO_FRAME);
    if (const char* sm = ENV_HOT("PSPRECOMP_STEER_MOVE"); !(sm && sm[0] == '0') && (g_orig_steer_move = dissidia_ovl_battle_lookup(STEER_MOVE))) { psp_dispatch_register(STEER_MOVE, steer_move_hook); std::fprintf(stderr, "[FPS] steered-move hook installed\n"); }
    if (g_log && (g_orig_skel = psp_dispatch_probe_lookup(SKEL_BUILD))) psp_dispatch_register(SKEL_BUILD, skel_build_hook);
    fx_install();
    psp_report::set_nickname_hook(&dissidia_player_name);
    psp_report::set_state_hook(+[]() -> std::string {   // the report button's "what was the game doing"
        const uint32_t ovl = overlay_id();
        return std::string("in_battle=") + (battle_running() ? "yes" : "no") + "\ncurrent_mode=" + (ovl == 0 ? "menu" : ovl == 1 ? "battle overlay" : "overlay " + std::to_string(ovl)) +
               "\nframe_rate=" + std::to_string(g_target.load()) + "\nlogic30=" + (g_logic30 ? "on" : "off") + "\n";
    });
    { const char* v = ENV_HOT("PSPRECOMP_MENU_FPS"); if (v && *v) g_menu_fps = std::clamp(std::atoi(v), 30, kUnlocked); }
    psp_settings_set_frame_rate_hook({k_rates, static_cast<int>(std::size(k_rates)), fps_get, fps_set,
                                      +[]() { return g_menu_fps.load(); }, +[](int fps) { g_menu_fps = fps; }});
    psp_adhoc_set_local_fps(g_target.load() == kUnlocked ? 240 : g_target.load());
    psp_present_set_target_fps(g_target.load() == kUnlocked ? 240 : g_target.load());
    std::fprintf(stderr, "[FPS] frame rate %d (battle logic; scope %s)\n", g_target.load(), g_scope_all ? "all" : "battle");
}

uint32_t dissidia_pause_sig() {   // tagteam.cpp / rollback: the host-side hold state (a call-in's pause of the match, the held intro) as one number
    uint32_t a, b; std::memcpy(&a, &g_pause_from, 4); std::memcpy(&b, &g_pause_until, 4);
    return (g_pause_keep * 2654435761u) ^ (a * 40503u) ^ (b * 2246822519u) ^ (g_hold_flow ? 0x9E3779B9u : 0u);
}
void dissidia_hold_flow(bool on) { g_hold_flow = on; }   // tag team: hold the battle's update tasks (the retail intro) except the object manager and the camera
void dissidia_pause_match(uint32_t keep, float seconds) { pause_match_impl(keep, seconds); }   // tag team call-in: the match stands still (see actor_dt_hook)
bool dissidia_match_paused() { return match_paused_impl(); }

// Rollback netcode (rollback.cpp): the fight is on (battle overlay, fighters running) and this pump of the game's frame loop is one
// gameplay frame (always at 30 fps; under 30 Hz logic only the gameplay frames, not the drawn-only ones between them).
bool dissidia_fight_logic_frame() { return battle_running() && (!l30_active() || g_l30_logic_now); }
// (diagnostic, rollback.cpp PASSLOG=2) the pass's 30 Hz logic state: bit 0 battle running, bit 1 30 Hz logic on, bit 2 this pass is a gameplay frame of it
int dissidia_l30_pass_bits() { const bool l = l30_active(); return (battle_running() ? 1 : 0) | (l ? 2 : 0) | (l && g_l30_logic_now ? 4 : 0); }
// How much of the game's time the running frame takes, in seconds: 1/30 for a gameplay frame at 30 Hz, 0 for a drawn-only one; < 0 when the
// rate is not 30 Hz (the camera then measures it).
float dissidia_frame_seconds() {
    if (!(g_replay || l30_active() || g_rate == 30)) return -1.0f;
    const uint32_t timer = r32(TIMER_PTR);
    const float s = ok(timer) ? rdf(timer + 0x18u) : -1.0f;
    return s >= 0.0f && s <= 6.0f ? s / 60.0f : -1.0f;
}
bool dissidia_fight_on() { return battle_running(); }
bool dissidia_in_battle_overlay() { return overlay_id() == 1; }   // texpack_download.cpp: updates wait while a fight is loaded

// Rollback: the match pause (a call-in's entrance), the held intro flow and the [PAUSEALL] per-actor clock
// (g_pauseall_seen) are simulation state, saved and restored with the frame. Without the clocks, a rolled-back copy
// treated actors as born during the pause and ran them through it, splitting the copies.
static bool pauseall_save_on() { static const bool on = ENV_HOT("PSPRECOMP_ROLLBACK_PAUSEALL_SAVE_OLD") == nullptr; return on; }
void dissidia_pause_host_save(std::vector<uint8_t>* out) {
    constexpr size_t kHead = sizeof g_pause_keep + sizeof g_pause_from + sizeof g_pause_until + sizeof g_hold_flow + sizeof g_hold_dt;
    const size_t ns = pauseall_save_on() ? g_pauseall_seen.size() : 0u;
    out->resize(kHead + (pauseall_save_on() ? 4u + ns * 12u : 0u));
    uint8_t* p = out->data();
    std::memcpy(p, &g_pause_keep, sizeof g_pause_keep); p += sizeof g_pause_keep;
    std::memcpy(p, &g_pause_from, sizeof g_pause_from); p += sizeof g_pause_from;
    std::memcpy(p, &g_pause_until, sizeof g_pause_until); p += sizeof g_pause_until;
    std::memcpy(p, &g_hold_flow, sizeof g_hold_flow); p += sizeof g_hold_flow;
    std::memcpy(p, &g_hold_dt, sizeof g_hold_dt); p += sizeof g_hold_dt;
    if (!pauseall_save_on()) return;
    const uint32_t n32 = static_cast<uint32_t>(ns); std::memcpy(p, &n32, 4); p += 4;
    std::vector<std::pair<uint32_t, std::pair<float, float>>> srt(g_pauseall_seen.begin(), g_pauseall_seen.end()); std::sort(srt.begin(), srt.end(), [](const auto& x, const auto& y) { return x.first < y.first; });   // (key order: an unordered_map's order depends on its insert history, so equal tables gave unequal records)
    for (const auto& kv : srt) { std::memcpy(p, &kv.first, 4); std::memcpy(p + 4, &kv.second.first, 4); std::memcpy(p + 8, &kv.second.second, 4); p += 12; }
}
// test aid (TTRB_TEST_PAUSEALL, tagteam.cpp): [PAUSEALL] actor clocks whose last update is later than the tag clock `now` (after a restore: from an undone frame)
int dissidia_pauseall_newer(float now, size_t* total) { int k = 0; for (const auto& kv : g_pauseall_seen) if (kv.second.second > now) k++; if (total) *total = g_pauseall_seen.size(); return k; }
void dissidia_pause_host_load(const uint8_t* p, size_t n) {
    constexpr size_t kHead = sizeof g_pause_keep + sizeof g_pause_from + sizeof g_pause_until + sizeof g_hold_flow + sizeof g_hold_dt;
    if (n < kHead) return;
    std::memcpy(&g_pause_keep, p, sizeof g_pause_keep); p += sizeof g_pause_keep;
    std::memcpy(&g_pause_from, p, sizeof g_pause_from); p += sizeof g_pause_from;
    std::memcpy(&g_pause_until, p, sizeof g_pause_until); p += sizeof g_pause_until;
    std::memcpy(&g_hold_flow, p, sizeof g_hold_flow); p += sizeof g_hold_flow;
    std::memcpy(&g_hold_dt, p, sizeof g_hold_dt); p += sizeof g_hold_dt;
    if (!pauseall_save_on() || n < kHead + 4u) return;
    uint32_t n32 = 0; std::memcpy(&n32, p, 4); p += 4;
    if (n < kHead + 4u + static_cast<size_t>(n32) * 12u) return;
    g_pauseall_seen.clear();
    for (uint32_t i = 0; i < n32; i++, p += 12) { uint32_t a; float f0, f1; std::memcpy(&a, p, 4); std::memcpy(&f0, p + 4, 4); std::memcpy(&f1, p + 8, 4); g_pauseall_seen[a] = {f0, f1}; }
}

uint64_t dissidia_ui_live_calls() { return g_ui_live_calls; }   // rollback.cpp: live (not re-simulated) UI updates so far
// rollback.cpp: a loading pass delivered a frame without the UI task FUN_088D1598 (it runs in normal passes only); run it now
void dissidia_ui_run_between(uint8_t* rdram, recomp_context* ctx) {
    FuncPtr f = psp_dispatch_probe_lookup(0x088D1598u);
    if (!f) return;
    recomp_context c = *ctx;
    g_ui_forced = true; f(rdram, &c); g_ui_forced = false;
}
// psp_livefx.h: the fighters for the drawing, with script 702 / 752 (down on the floor) as the slam; reads only
int dissidia_live_fighters(LiveFighter* out, int max) {
    int n = 0;
    for (uint32_t a : g_fighters) {
        if (n >= max || !a || !ok(a)) continue;
        LiveFighter& f = out[n]; const int s = int(r32(a + 0x180u) & 0xFFFFu);
        f = {{rdf(a + 0x110u), rdf(a + 0x34u), rdf(a + 0x118u)}, {rdf(a + 0x110u), rdf(a + 0x114u), rdf(a + 0x118u)}, s == 702 || s == 752 ? 1 : 0};   // (0x34: its feet, 0x114 the hip)
        if (!std::isfinite(f.hip[0] + f.hip[1] + f.hip[2] + f.feet[1]) || std::fabs(f.hip[0]) > 500.f || std::fabs(f.hip[2]) > 500.f) continue;
        n++;
    }
    return n;
}
// rb_journal.cpp: is fn one of the pause-filter tasks that change gameplay (l30_skip_list)?
bool dissidia_l30_skip_task(uint32_t fn) { for (uint32_t f : l30_skip_list()) if (f == fn) return true; return false; }

// The drawing asks where the fighters are (grass bends away from them); reads only
int dissidia_fighter_places(float* xyz, int max) {
    int n = 0;
    for (uint32_t a : g_fighters) {
        if (n >= max || !a || !ok(a)) continue;
        const float p[3] = {rdf(a + 0x110u), rdf(a + 0x34u), rdf(a + 0x118u)};   // (0x34: its feet, 0x114 is the hip)
        if (!std::isfinite(p[0] + p[1] + p[2]) || std::fabs(p[0]) > 500.f || std::fabs(p[2]) > 500.f) continue;
        std::memcpy(xyz + 3 * n++, p, 12);
    }
    return n;
}
