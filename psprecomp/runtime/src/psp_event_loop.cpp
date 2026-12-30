#include "psp_fg.h"
#include "psp_local_seats.h"
#include "psp_rumble.h"
#include "psp_env_hot.h"
#include "psp_startup.h"
#include "psp_crashreport.h"
#include "psp_rt.h"
#include "psp_screenfx.h"
#include "psp_gl_window.h"
#include "psp_event_loop.h"
#include "psp_debug_cam.h"
#include "psp_vr.h"
#include "psp_mark.h"
#include "psp_runtime.h"
#include "psp_render_queue.h"
#include "psp_scheduler.h"
#include "psp_ge_draw.h"
#if defined(PSPRECOMP_HAVE_VKGL)
#include "vk/psp_vk_glsl.h"
#endif
#include "psp_settings.h"
#include "psp_wait.h"
#include "psp_window_hold.h"
#include "psp_replay.h"
#include "psp_gpu_driver.h"
#include "psp_report.h"
#include "psp_tex_pack.h"
#include "hle/psp_savedata_dialog.h"   // on-screen keyboard: host typing
#include "hle/psp_audio_sink.h"
#include "hle/psp_cloud_service.h"      // cloud sync sign-in helper

#include <SDL.h>
#include "psp_gl.h"
#include "psp_touch.h"
#include "psp_padmap.h"
#include "psp_platform.h"
void gl_stats_install();
#include <csignal>
#include <cstdio>
#include <atomic>
#include <cstdlib>

// --- KHR_debug driver messages (PSPRECOMP_GL_DEBUG=1) -----------------------
// glad was generated without KHR_debug; fetch the entry points by hand.
typedef void (*GlDebugProcFn)(unsigned source, unsigned type, unsigned id, unsigned severity,
                                       int length, const char* message, const void* user);
typedef void (*PfnDebugMessageCallback)(GlDebugProcFn cb, const void* user);
typedef void (*PfnDebugMessageControl)(unsigned source, unsigned type, unsigned severity,
                                                int count, const unsigned* ids, unsigned char enabled);
static void gl_debug_cb(unsigned source, unsigned type, unsigned id, unsigned severity,
                                 int, const char* message, const void*) {
    static int n = 0;
    if (severity == 0x826B /*GL_DEBUG_SEVERITY_NOTIFICATION*/) return;
    if (++n > 2000) return;   // keep the log bounded
    const char* sev = severity == 0x9146 ? "HIGH" : severity == 0x9147 ? "MED" : severity == 0x9148 ? "LOW" : "?";
    const char* ty = type == 0x824C ? "ERROR" : type == 0x824D ? "DEPRECATED" : type == 0x824E ? "UNDEFINED"
                   : type == 0x824F ? "PORTABILITY" : type == 0x8250 ? "PERFORMANCE" : type == 0x8251 ? "OTHER" : "?";
    std::fprintf(stderr, "[GL_DEBUG] %s/%s src=0x%X id=%u: %s\n", ty, sev, source, id, message);
}
static void gl_debug_install() {
    auto cb = (PfnDebugMessageCallback)SDL_GL_GetProcAddress("glDebugMessageCallback");
    auto ctl = (PfnDebugMessageControl)SDL_GL_GetProcAddress("glDebugMessageControl");
    if (!cb) { std::fprintf(stderr, "[GL_DEBUG] KHR_debug not available\n"); return; }
    glEnable(0x92E0 /*GL_DEBUG_OUTPUT*/);
    glEnable(0x8242 /*GL_DEBUG_OUTPUT_SYNCHRONOUS*/);
    cb(gl_debug_cb, nullptr);
    if (ctl) ctl(0x1100 /*DONT_CARE*/, 0x1100, 0x1100, 0, nullptr, 1);
    std::fprintf(stderr, "[GL_DEBUG] driver debug output on\n");
}
#include <chrono>
#include <vector>
#include <thread>
#include <map>
#include <set>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <string>
#include <unistd.h>
#if defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#endif

// --- Global state definitions (declared extern in psp_runtime.h) ---
std::atomic<bool> g_should_exit{false};
std::atomic<int>  g_alive_threads{0};
std::thread::id   g_main_thread_id;
std::atomic<uint32_t> g_host_buttons{0};

// ---------------------------------------------------------------------------
// Host input -> PSP controller mapping (generic; no game-specific code)
//
// PSP button bits: SELECT 0x0001, START 0x0008, UP 0x0010, RIGHT 0x0020,
//   DOWN 0x0040, LEFT 0x0080, LTRIGGER 0x0100, RTRIGGER 0x0200,
//   TRIANGLE 0x1000, CIRCLE 0x2000, CROSS 0x4000, SQUARE 0x8000.
//
// Keyboard:
//   Arrows        -> D-pad AND left analogue stick (full deflection); in a fight (psp_ctrl_set_fight_camera) the stick only
//                    (D-pad only if PSPRECOMP_ARROWS_DPAD_ONLY=1)
//   X / Enter     -> CROSS      Z -> CIRCLE     A -> SQUARE   S -> TRIANGLE
//   Q -> LTRIGGER               W -> RTRIGGER
//   Space -> START              Tab -> SELECT
//
// SDL game controller (all connected pads, hot-plug aware):
//   A -> CROSS        B -> CIRCLE      X -> SQUARE      Y -> TRIANGLE
//   LEFTSHOULDER  -> LTRIGGER    TRIGGERLEFT  (>18%) -> LTRIGGER (or PSPRECOMP_PAD_L2)
//   RIGHTSHOULDER -> RTRIGGER    TRIGGERRIGHT (>18%) -> RTRIGGER (or PSPRECOMP_PAD_R2)
//   DPAD up/right/down/left -> UP/RIGHT/DOWN/LEFT
//   START -> START    BACK -> SELECT    GUIDE -> ignored
//   Left stick -> analogue lx/ly, 0..255 (centre 128), ~8% deadzone applied
//                 to the PSP-scale value (SDL y-down == PSP y-down).
//   Right stick -> D-pad bits (>50% deflection, applied in the sceCtrl HLE) by
//                 default; PSPRECOMP_RSTICK_DPAD=0 disables. A game module that
//                 uses the stick itself (Dissidia analogue camera) sets
//                 g_rstick_consumed_until_ms and the D-pad conversion pauses.
//
// Environment:
//   PSPRECOMP_SWAP_AB=1            swap confirm/cancel on the pad:
//                                  A->CIRCLE, B->CROSS (X/Y unchanged)
//   PSPRECOMP_PAD_L2=<buttons>     what the analogue triggers press instead of L / R, as PSP
//   PSPRECOMP_PAD_R2=<buttons>     button names joined by '+' (L R CROSS CIRCLE SQUARE TRIANGLE
//                                  UP DOWN LEFT RIGHT START SELECT; case-insensitive), e.g.
//                                  R+CROSS. All are held together for as long as the trigger is
//                                  past 50%. "none" disables the trigger. The shoulder buttons
//                                  (L1/R1) always stay L / R. An unknown name logs and is ignored.
//   PSPRECOMP_ARROWS_DPAD_ONLY=1   arrows do not drive the analogue stick
//   PSPRECOMP_RSTICK_DPAD=0        right stick does NOT act as D-pad (default on)
//   PSPRECOMP_GAMECONTROLLERDB=f   SDL gamecontrollerdb mapping file to load
//   PSPRECOMP_PAD_LOG=1            log every pad button event (SDL name -> PSP bit); the
//                                  "Controller opened" line always prints GUID + SDL mapping
//
// Sources (keyboard, pad buttons, pad triggers, right-stick dpad) are tracked separately and OR-ed into g_host_buttons;
// analogue goes to g_host_analog (packed lx | ly<<8). The sceCtrl HLE ORs in the debug socket's injected buttons.
// ---------------------------------------------------------------------------
std::atomic<uint32_t> g_host_analog{0x8080};
std::atomic<uint32_t> g_host_ranalog{0x8080};
std::atomic<int64_t> g_rstick_consumed_until_ms{0};
// Fight camera: the D-pad keys only steer, and the optional mouse camera (psp_ctrl_set_fight_camera).
std::atomic<bool> g_fight_cam{false};
std::atomic<bool> g_mouse_cam{[] { const char* v = ENV_HOT("PSPRECOMP_MOUSE_CAMERA"); return v && v[0] == '1'; }()};
void psp_ctrl_set_fight_camera(bool on) { g_fight_cam.store(on, std::memory_order_relaxed); }   // publish_input reads it at the next key / pad change
std::atomic<uint32_t> g_select_faces_used{0};
void psp_ctrl_set_select_faces_used(uint32_t buttons) { g_select_faces_used.store(buttons, std::memory_order_relaxed); }
bool psp_ctrl_mouse_camera() { return g_mouse_cam.load(std::memory_order_relaxed); }
void psp_ctrl_set_mouse_camera(bool on) { g_mouse_cam.store(on, std::memory_order_relaxed); }
namespace { std::atomic<int> g_look_x{0}, g_look_y{0}; std::atomic<bool> g_mouse_captured{false}; }
bool psp_ctrl_take_mouse_look(float* x, float* y) {
    static const float sens = [] { const char* v = std::getenv("PSPRECOMP_MOUSE_CAMERA_SENS"); const float f = v ? float(std::atof(v)) : 1.f; return f > 0 ? f : 1.f; }();
    const int dx = g_look_x.exchange(0, std::memory_order_relaxed), dy = g_look_y.exchange(0, std::memory_order_relaxed);
    if (!g_mouse_captured.load(std::memory_order_relaxed)) return false;
    *x = float(dx) * sens; *y = float(dy) * sens;
    return true;
}
// Camera re-center request: R3 (right stick click) on a pad, or the C key. Taken once by the game module that owns
// a free camera (psp_ctrl_take_camera_recenter). L3 together with R3 is the settings menu hotkey, so a press
// while L3 is down, or while the menu is open, is not a request.
static std::atomic<bool> g_recenter_request{false};
bool psp_ctrl_take_camera_recenter() { const bool r = g_recenter_request.exchange(false); if (r) psp_vr::recenter(); return r; }

namespace {
constexpr uint32_t P_SELECT = 0x0001, P_START = 0x0008, P_UP = 0x0010,
    P_RIGHT = 0x0020, P_DOWN = 0x0040, P_LEFT = 0x0080, P_L = 0x0100,
    P_R = 0x0200, P_R2 = 0x0800, P_TRI = 0x1000, P_CIRCLE = 0x2000, P_CROSS = 0x4000,
    P_SQUARE = 0x8000;

bool env_flag(const char* name) {
    const char* v = std::getenv(name);
    return v && v[0] && v[0] != '0';
}

bool g_swap_ab = false, g_arrows_dpad_only = false;

uint32_t g_kb_buttons = 0;      // keyboard keys
uint32_t g_pad_buttons = 0;     // pad digital buttons (all pads)
uint32_t g_pad_triggers = 0;    // analogue triggers as L/R
int16_t  g_rx_raw = 0, g_ry_raw = 0;  // right stick (SDL range)
uint8_t  g_kb_arrows = 0;       // bit0 up, 1 down, 2 left, 3 right
int16_t  g_lx_raw = 0, g_ly_raw = 0;  // left stick (SDL range)
std::map<SDL_JoystickID, SDL_GameController*> g_pads;
std::atomic<uint32_t> g_test_buttons{0}, g_test_analog{0x8080};   // what the game would read, even while the settings menu hides it

uint32_t g_trig_l_mask = P_L, g_trig_r_mask = P_R;  // PSPRECOMP_PAD_L2 / _R2
bool g_lr_triggers = false;   // Controls > L / R Buttons = Triggers: LT/RT press L/R, the shoulders nothing (prompts say LT/RT)
// What each pad (by SDL instance id; the on-screen touch controls are a pad too) holds right now, from the events: the layout (psp_padmap.h) turns it into
// PSP buttons in recompute_pad(). Held state is kept for every pad, also one that currently does not count (Player 1 Controller, Steam duplicates).
struct PadState {
    uint32_t btn = 0; int16_t lt = 0, rt = 0;
    uint64_t extra = 0, raw_mapped = 0;   // held joystick buttons the mapping leaves unused (bit I_X0 + raw), and the raw buttons it does use
    uint64_t held(int16_t thr) const { return uint64_t(btn) | extra | (lt > thr ? 1ull << padmap::I_LT : 0) | (rt > thr ? 1ull << padmap::I_RT : 0); }
};
std::map<SDL_JoystickID, PadState> g_pstate;
std::set<SDL_JoystickID> g_hidden;   // pads that are a duplicate of a Steam Input virtual pad (padmap::duplicate_ids): ignored
bool g_l3_raw = false;               // the left stick is clicked (a camera re-center needs R3 alone: L3 + R3 opens the menu)

// "R+CROSS" -> P_R | P_CROSS. Returns fallback if unset/empty or nothing parses.
uint32_t parse_button_set(const char* env, uint32_t fallback) {
    const char* v = std::getenv(env);
    if (!v || !v[0]) return fallback;
    static const struct { const char* name; uint32_t bit; } names[] = {
        {"L", P_L}, {"R", P_R}, {"R2", P_R2}, {"CROSS", P_CROSS}, {"X", P_CROSS}, {"CIRCLE", P_CIRCLE},
        {"SQUARE", P_SQUARE}, {"TRIANGLE", P_TRI}, {"UP", P_UP}, {"DOWN", P_DOWN},
        {"LEFT", P_LEFT}, {"RIGHT", P_RIGHT}, {"START", P_START}, {"SELECT", P_SELECT},
        {"NONE", 0}};
    uint32_t mask = 0;
    bool any = false;
    const char* p = v;
    while (*p) {
        const char* e = p;
        while (*e && *e != '+' && *e != ',') ++e;
        size_t n = static_cast<size_t>(e - p);
        bool found = false;
        for (const auto& nm : names) {
            if (std::strlen(nm.name) == n && SDL_strncasecmp(nm.name, p, n) == 0) {
                mask |= nm.bit; found = any = true; break;
            }
        }
        if (!found && n)
            std::fprintf(stderr, "[RT] %s: unknown button '%.*s' ignored\n", env, static_cast<int>(n), p);
        p = *e ? e + 1 : e;
    }
    if (!any) return fallback;
    std::fprintf(stderr, "[RT] %s=%s -> psp 0x%04x\n", env, v, mask);
    return mask;
}

void recompute_pad();   // below
void update_triggers() {   // a defaults change (L / R Buttons): the layouts are rebuilt and the pads' PSP buttons follow
    padmap::set_defaults(g_swap_ab, g_lr_triggers, g_trig_l_mask, g_trig_r_mask);
    recompute_pad();
}

// ---- Button prompts (psp_input_prompts) ----
std::mutex g_prompt_mu;
PspPrompts g_prompts = [] { PspPrompts p{}; padmap::prompt_buttons(p, padmap::Layout{}, false, false, 0); return p; }();   // the PSP's own symbols
PspPrompts g_menu_prompts = g_prompts;   // for the settings menu (psp_input_menu_prompts)
std::atomic<uint32_t> g_prompts_rev{0};
int g_prompt_setting = -1;    // -1 Automatic
int g_last_device = 0;        // 0 nothing yet, 1 keyboard, 2 gamepad (the on-screen touch controls are one too: g_last_pad = PSP_TOUCH_PAD_ID)
bool g_pads_known = false;    // the pads connected at start have been opened
std::string g_p1_pad;         // Controls > Player 1 Controller: "" any, "keyboard" keyboard only, else the pad's GUID
struct HeldKey { uint32_t buttons; uint8_t arrow; };   // what a key presses (a move key presses two buttons), its bit of g_kb_arrows
std::map<int, HeldKey> g_kb_held;   // the keys held, by scancode: a key's character can change while it is down (another keyboard layout)
bool pad_allowed(SDL_JoystickID which);
SDL_JoystickID g_last_pad = -1;
void prompts_update();
uint32_t key_to_psp_button(SDL_Keycode key) { return padmap::key_mask(key) & ~padmap::CAM; }   // Controls > Keyboard Controls (psp_padmap.cpp)

// What the game's button symbols should look like: the setting, or (Automatic) the device player 1 used last, and what presses each of the PSP's
// buttons in the current layout. Main thread; the renderer reads the result (psp_input_prompts).
std::string pad_guid(SDL_GameController* gc);
static std::string pad_guid_str(SDL_GameController* gc) { return pad_guid(gc); }
int pad_prompt_style(SDL_GameController* gc, bool* numbered) {
    *numbered = false;
    if (!gc) return PSP_PROMPT_PSP;
    const char* name = SDL_GameControllerName(gc);
    if (name && std::strstr(name, "Steam Deck")) { *numbered = true; return PSP_PROMPT_XBOX; }   // A B X Y, L1 / R1
    {   // Steam Input virtual pad: its buttons sit like an Xbox pad's; what is behind it is the type SDL reports (SteamVirtualGamepadInfo), and
        // on a Deck without that file (SteamDeck=1) the Deck itself
        const std::string guid = pad_guid_str(gc);
        if (padmap::is_steam_virtual_guid(guid) && SDL_JoystickGetVendor(SDL_GameControllerGetJoystick(gc)) == 0x28de) {   // no SteamVirtualGamepadInfo: nothing says what is behind it
            const char* d = std::getenv("SteamDeck");
            if (d && d[0] == '1') *numbered = true;
            return PSP_PROMPT_XBOX;
        }
    }
    switch (SDL_GameControllerGetType(gc)) {
    case SDL_CONTROLLER_TYPE_PS3: case SDL_CONTROLLER_TYPE_PS4: case SDL_CONTROLLER_TYPE_PS5: return PSP_PROMPT_PLAYSTATION;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
#if SDL_VERSION_ATLEAST(2, 24, 0)
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
        return PSP_PROMPT_NINTENDO;
    default: return PSP_PROMPT_XBOX;
    }
}
std::string pad_guid(SDL_GameController* gc) {
    char guid[40] = "";
    if (gc) SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(SDL_GameControllerGetJoystick(gc)), guid, sizeof guid);
    return guid;
}
// Local players (psp_input_set_local_players): which player (0..3) a pad belongs to, -1 = nobody. Main thread.
std::atomic<int> g_local_n{0};
struct LocalPad { std::atomic<uint32_t> buttons{0}, analog{0x8080}; std::atomic<bool> present{false}; std::atomic<uint32_t> inj_b{0}, inj_a{0x8080}; std::atomic<int64_t> inj_until{0}; };
LocalPad g_local_pad[4];
// A vJoy device (a virtual joystick driver, vid:pid 1234:bead) is always "connected", also when nothing feeds it: it gets no place among
// the local players until a button of it is pressed. PSPRECOMP_SPLIT_VJOY=1: counted like any controller.
bool pad_idle_virtual(SDL_JoystickID id) {
    static const bool count_it = std::getenv("PSPRECOMP_SPLIT_VJOY") != nullptr; static std::set<SDL_JoystickID> used;
    if (count_it || used.count(id)) return false;
    const auto it = g_pads.find(id); if (it == g_pads.end() || !it->second) return false;
    if (SDL_GameControllerGetVendor(it->second) != 0x1234 || SDL_GameControllerGetProduct(it->second) != 0xBEAD) return false;
    const auto st = g_pstate.find(id); if (st == g_pstate.end() || !st->second.btn) return true;
    used.insert(id); return false;
}
PspLocalSeats g_seats;   // kept between battles (psp_local_seats.h)
// The join screen (psp_event_loop.h): what it shows and what it decided, between the game's thread and this one.
std::mutex g_join_mu; std::vector<PspJoinDevice> g_join_dev, g_join_assign; bool g_join_fresh = false;
std::atomic<bool> g_join_on{false}, g_join_assigned{false}; std::atomic<uint32_t> g_local_missing{0};
int keyboard_player() {   // whose the keyboard is: player 1's unless somebody else joined with it
    if (g_local_n.load(std::memory_order_relaxed) < 2 || !g_seats.joined) return 0;
    const int s = g_seats.seat_of(PspLocalSeats::kKeyboard); return s > 0 && s < g_local_n.load(std::memory_order_relaxed) ? s : 0;
}
void seats_sync() {
    bool assigned = false;
    if (g_join_assigned.exchange(false)) {
        std::vector<PspLocalSeats::Pad> who; { std::lock_guard<std::mutex> lk(g_join_mu); for (const PspJoinDevice& d : g_join_assign) who.push_back({d.id, d.guid, d.serial, false}); }
        g_seats.assign(who); assigned = true; g_local_missing.store(0, std::memory_order_relaxed);
    }
    const int now = g_local_n.load(std::memory_order_relaxed), n = now >= 2 ? now : g_seats.n;
    if (n < 2) return;
    std::vector<PspLocalSeats::Pad> v;
    for (auto& pr : g_pads) {
        if (g_hidden.count(pr.first) || pad_idle_virtual(pr.first)) continue;
        const char* serial = nullptr;
#if SDL_VERSION_ATLEAST(2, 0, 14)
        serial = SDL_GameControllerGetSerial(pr.second);
#endif
        const auto st = g_pstate.find(pr.first);
        v.push_back({static_cast<int>(pr.first), pad_guid(pr.second), serial ? serial : "", st != g_pstate.end() && st->second.btn != 0});
    }
    const bool changed = g_seats.update(n, g_p1_pad, v);
    {   // (dealt places: player 1 has the keyboard)
        uint32_t m = g_seats.joined ? g_seats.missing() : now >= 2 ? g_seats.missing() & ~1u : 0u;
        for (const PspLocalSeats::Pad& p : v) if (g_seats.seat_of(p.id) < 0) m |= 0x100u;
        g_local_missing.store(m, std::memory_order_relaxed);
    }
    if (!changed && !assigned) return;
    std::fprintf(stderr, "[LOCALPAD] %d players%s, controllers (id):", g_seats.n, g_seats.joined ? " (joined)" : "");
    for (int s = 0; s < g_seats.n; s++) { if (g_seats.joined && g_seats.id[static_cast<size_t>(s)] < 0) { std::fprintf(stderr, " P%d=%s", s + 1, g_seats.id[static_cast<size_t>(s)] == PspLocalSeats::kKeyboard ? "keyboard" : "none"); continue; } const int id = g_seats.id[static_cast<size_t>(s)]; if (id >= 0) std::fprintf(stderr, " P%d=%d", s + 1, id); else std::fprintf(stderr, " P%d=%s", s + 1, s ? "none" : "keyboard"); }
    std::fprintf(stderr, "\n");
}
int pad_player(SDL_JoystickID which) {
    if (g_local_n.load(std::memory_order_relaxed) < 2 || !g_pads.count(which)) return 0;
    const int s = g_seats.seat_of(static_cast<int>(which)); return s < g_local_n.load(std::memory_order_relaxed) ? s : -1;
}
bool pad_allowed(SDL_JoystickID which) {
    if (which == PSP_TOUCH_PAD_ID) return true;   // the on-screen controls are player 1's, whatever pad is chosen
    if (g_hidden.count(which)) return false;
    if (pad_player(which) != 0) return false;   // another local player's
    if (g_seats.joined && g_local_n.load(std::memory_order_relaxed) >= 2 && g_pads.count(which)) return true;   // player 1 joined with this one
    if (g_p1_pad.empty()) return true;
    if (g_p1_pad == "keyboard") return false;
    auto it = g_pads.find(which);
    return it != g_pads.end() && pad_guid(it->second) == g_p1_pad;
}
uint8_t g_mark_button = SDL_CONTROLLER_BUTTON_X;   // with SELECT held: the F2 mark (prompts_update)
void prompts_update() {
    SDL_GameController* gc = nullptr;
    if (g_last_pad >= 0 && g_pads.count(g_last_pad) && pad_allowed(g_last_pad)) gc = g_pads[g_last_pad];
    else for (auto& pr : g_pads) if (pad_allowed(pr.first)) { gc = pr.second; break; }
    PspPrompts p{};
    bool numbered = false;
    const int pad_style = pad_prompt_style(gc, &numbered);
    p.style = g_prompt_setting;
    if (p.style < 0) {
        if (g_last_device == 1 && keyboard_player() == 0) p.style = PSP_PROMPT_KEYBOARD;
        else if (g_last_device == 2 && g_last_pad == PSP_TOUCH_PAD_ID) p.style = PSP_PROMPT_PSP;   // the on-screen controls carry the PSP's shapes
        else if (gc) p.style = pad_style;
        else p.style = g_pads_known && !psp_touch_enabled() ? PSP_PROMPT_KEYBOARD : PSP_PROMPT_PSP;   // no pad: only the keyboard is left
    }
    // SDL names a Nintendo pad's buttons by their labels unless told otherwise: its A (Cross by default) is the right button.
    // (A Steam Input virtual pad has an Xbox pad's positions whatever is behind it: its buttons are never swapped.)
    const bool labels = pad_style == PSP_PROMPT_NINTENDO && gc && !padmap::is_steam_virtual_guid(pad_guid(gc)) &&
                        SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE);
    g_mark_button = p.style == PSP_PROMPT_NINTENDO && !labels ? SDL_CONTROLLER_BUTTON_Y : SDL_CONTROLLER_BUTTON_X;   // the one the prompts call X
    // the pad's layout (Controls > Controller Layout), or the keys (Keyboard Controls)
    padmap::prompt_buttons(p, gc ? padmap::layout(pad_guid(gc)) : padmap::default_layout(), p.style == pad_style && numbered, labels,
                           gc ? SDL_GameControllerGetType(gc) : SDL_CONTROLLER_TYPE_PS4);
    static const padmap::Layout plain = [] {   // the pad as it is, without a layout
        padmap::Layout l{};
        l.in[SDL_CONTROLLER_BUTTON_A] = P_CROSS; l.in[SDL_CONTROLLER_BUTTON_B] = P_CIRCLE; l.in[SDL_CONTROLLER_BUTTON_X] = P_SQUARE; l.in[SDL_CONTROLLER_BUTTON_Y] = P_TRI;
        l.in[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = P_L; l.in[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = P_R;
        l.in[SDL_CONTROLLER_BUTTON_START] = P_START; l.in[SDL_CONTROLLER_BUTTON_BACK] = P_SELECT;
        return l;
    }();
    PspPrompts menu{};
    menu.style = g_prompt_setting >= 0 && g_prompt_setting != PSP_PROMPT_KEYBOARD ? g_prompt_setting : pad_style;
    padmap::prompt_buttons(menu, plain, menu.style == pad_style && numbered, labels, gc ? SDL_GameControllerGetType(gc) : SDL_CONTROLLER_TYPE_PS4);
    bool changed;
    {
        std::lock_guard<std::mutex> lk(g_prompt_mu);
        changed = std::memcmp(&p, &g_prompts, sizeof p) != 0;
        g_prompts = p;
        g_menu_prompts = menu;
    }
    if (changed) {
        static const char* const names[] = {"PSP", "Xbox", "PlayStation", "Nintendo", "Keyboard"};
        static const char* const psp[PSP_BTN_COUNT] = {"Cross", "Circle", "Square", "Triangle", "L", "R", "START", "SELECT"};
        std::string all;
        for (int i = 0; p.style != PSP_PROMPT_PSP && i < PSP_BTN_COUNT; i++)
            all += std::string(i ? ", " : " (") + psp[i] + " = " + (p.button[i].name[0] ? p.button[i].name : "nothing");
        std::fprintf(stderr, "[RT] button prompts: %s%s%s\n", names[p.style], all.c_str(), all.empty() ? "" : ")");
        g_prompts_rev.fetch_add(1, std::memory_order_release);
        psp_texpack_editor_restyled();
    }
}

// SDL axis (-32768..32767) -> PSP 0..255, centre 128, 8% deadzone.
uint8_t axis_to_psp(int16_t v) {
    int p = (static_cast<int>(v) + 32768) >> 8;
    if (p < 0) p = 0;
    if (p > 255) p = 255;
    if (std::abs(p - 128) < 10) p = 128;  // ~8% of 128
    return static_cast<uint8_t>(p);
}

uint8_t axis_to_psp_raw(int16_t v) {
    int p = (static_cast<int>(v) + 32768) >> 8;
    return static_cast<uint8_t>(p < 0 ? 0 : p > 255 ? 255 : p);
}

int16_t trigger_threshold();   // below
uint32_t pad_mask(const PadState& st, const padmap::Layout& lay, int16_t thr) {   // the PSP buttons a pad holds
    return padmap::apply(lay, st.held(thr));
}
uint8_t kb_axis(int neg, int pos) { const bool a = g_kb_arrows & neg, b = g_kb_arrows & pos; return a == b ? 128 : a ? 0 : 255; }
uint32_t kb_buttons_now() {   // in a fight the direction keys steer only (the D-pad is the camera there)
    uint32_t kb = g_kb_buttons;
    if (g_fight_cam.load(std::memory_order_relaxed) && g_kb_arrows && !g_arrows_dpad_only) for (const auto& h : g_kb_held) if (h.second.arrow) kb &= ~h.second.buttons;
    return kb;
}
bool local_pads_live() { static const bool pad_bg = env_flag("PSPRECOMP_PAD_BACKGROUND"); return (pad_bg || SDL_GetKeyboardFocus() != nullptr) && !psp_settings_menu_open() && !psp_debug_cam_active(); }
void join_publish() {   // the join screen's list of devices
    if (!g_join_on.load(std::memory_order_relaxed)) return;
    const bool live = local_pads_live(); const int16_t thr = trigger_threshold(); std::vector<PspJoinDevice> v;
    { PspJoinDevice k; k.id = PSP_JOIN_KEYBOARD; k.name = "Keyboard"; k.guid = "keyboard"; k.down = live ? g_kb_buttons & ~padmap::CAM : 0u; v.push_back(k); }
    for (auto& pr : g_pads) {
        if (g_hidden.count(pr.first) || pad_idle_virtual(pr.first)) continue;
        PspJoinDevice d; d.id = static_cast<int>(pr.first); const char* nm = SDL_GameControllerName(pr.second); d.name = nm && *nm ? nm : "Controller"; d.guid = pad_guid(pr.second);
#if SDL_VERSION_ATLEAST(2, 0, 14)
        if (const char* s = SDL_GameControllerGetSerial(pr.second)) d.serial = s;
#endif
        if (live) {
            d.down = pad_mask(g_pstate[pr.first], padmap::layout(d.guid), thr) & ~padmap::CAM;
            const int lx = SDL_GameControllerGetAxis(pr.second, SDL_CONTROLLER_AXIS_LEFTX), ly = SDL_GameControllerGetAxis(pr.second, SDL_CONTROLLER_AXIS_LEFTY);
            if (lx > 20000) d.down |= P_RIGHT; else if (lx < -20000) d.down |= P_LEFT;
            if (ly > 20000) d.down |= P_DOWN; else if (ly < -20000) d.down |= P_UP;
        }
        v.push_back(d);
    }
    std::lock_guard<std::mutex> lk(g_join_mu);
    for (PspJoinDevice& d : v) {
        const auto it = std::find_if(g_join_dev.begin(), g_join_dev.end(), [&](const PspJoinDevice& o) { return o.id == d.id; });
        if (it != g_join_dev.end()) d.pressed = it->pressed | (d.down & ~it->down);
        else d.pressed = g_join_fresh ? 0u : d.down;   // held when the screen opened: no press; a pad that connects while a button is held: one
    }
    g_join_fresh = false; g_join_dev.swap(v);
}
// The controllers of local players 2..4 (main thread, whenever a pad or the focus changes).
void publish_local_pads() {
    seats_sync(); join_publish();
    const int n = g_local_n.load(std::memory_order_relaxed);
    bool have[4] = {};
    if (n > 1) {
        const bool live = local_pads_live();
        const int16_t thr = trigger_threshold();
        if (const int k = keyboard_player(); k > 0) {   // somebody else than player 1 joined with the keyboard
            const uint32_t m = live ? kb_buttons_now() : 0u; const bool stick = live && !g_arrows_dpad_only;
            g_local_pad[k].buttons.store(m & ~padmap::CAM, std::memory_order_relaxed);
            g_local_pad[k].analog.store(stick ? kb_axis(4, 8) | (static_cast<uint32_t>(kb_axis(1, 2)) << 8) : 0x8080u, std::memory_order_relaxed); have[k] = true;
        }
        for (auto& pr : g_pads) {
            if (g_hidden.count(pr.first)) continue;
            const int p = pad_player(pr.first); if (p < 1 || p > 3) continue;
            uint32_t m = 0, a = 0x8080;
            if (live) {
                const PadState& st = g_pstate[pr.first]; const padmap::Layout lay = padmap::layout(pad_guid(pr.second));
                m = pad_mask(st, lay, thr);
                {   // the right stick turns the camera with the game's own D-pad camera (player 1 has the free camera instead)
                    const int rx = SDL_GameControllerGetAxis(pr.second, SDL_CONTROLLER_AXIS_RIGHTX), ry = SDL_GameControllerGetAxis(pr.second, SDL_CONTROLLER_AXIS_RIGHTY);
                    if (rx > 14000) m |= P_RIGHT; else if (rx < -14000) m |= P_LEFT;
                    if (ry > 14000) m |= P_DOWN; else if (ry < -14000) m |= P_UP;
                }
                a = axis_to_psp(SDL_GameControllerGetAxis(pr.second, SDL_CONTROLLER_AXIS_LEFTX)) | (static_cast<uint32_t>(axis_to_psp(SDL_GameControllerGetAxis(pr.second, SDL_CONTROLLER_AXIS_LEFTY))) << 8);
            }
            g_local_pad[p].buttons.store(m & ~padmap::CAM, std::memory_order_relaxed); g_local_pad[p].analog.store(a, std::memory_order_relaxed);
            have[p] = true;
        }
    }
    for (int p = 1; p < 4; p++) { if (!have[p]) { g_local_pad[p].buttons.store(0, std::memory_order_relaxed); g_local_pad[p].analog.store(0x8080, std::memory_order_relaxed); }
        if (g_local_pad[p].present.exchange(have[p]) != have[p]) std::fprintf(stderr, "[LOCALPAD] player %d: %s\n", p + 1, have[p] ? "controller connected" : "no controller"); }
}

// Recompute the published host state from all sources.
void publish_input() {
    publish_local_pads();
    // Pads work in the background (SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS), so with two instances a pad would drive
    // both: only the window with keyboard focus listens (PSPRECOMP_PAD_BACKGROUND=1: also unfocused). Pad state is
    // still tracked, so a held button is right again on regaining focus.
    static const bool pad_bg = env_flag("PSPRECOMP_PAD_BACKGROUND");
    const bool pad_ok = pad_bg || SDL_GetKeyboardFocus() != nullptr;
    const uint32_t pad_buttons = pad_ok ? g_pad_buttons : 0;
    const uint32_t pad_triggers = pad_ok ? g_pad_triggers : 0;
    const int16_t lx_raw = pad_ok ? g_lx_raw : 0, ly_raw = pad_ok ? g_ly_raw : 0;
    int16_t rx_raw = pad_ok ? g_rx_raw : 0, ry_raw = pad_ok ? g_ry_raw : 0;
    // The left stick as the game reads it (keyboard arrows stand in while the pad stick is centred)
    uint8_t lx = axis_to_psp(lx_raw), ly = axis_to_psp(ly_raw);
    const bool kb_other = keyboard_player() > 0;   // another local player's: nothing of it is player 1's
    if (lx == 128 && ly == 128 && !g_arrows_dpad_only && g_kb_arrows && !kb_other) {
        if (g_kb_arrows & 4) lx = 0;
        if (g_kb_arrows & 8) lx = 255;
        if (g_kb_arrows & 1) ly = 0;
        if (g_kb_arrows & 2) ly = 255;
        if ((g_kb_arrows & 12) == 12) lx = 128;  // opposing keys cancel
        if ((g_kb_arrows & 3) == 3) ly = 128;
    }
    // What the game would read, kept even while the menu hides it (Settings > Controls > Test Controls, psp_input_sample)
    g_test_buttons.store(g_kb_buttons | pad_buttons | pad_triggers, std::memory_order_relaxed);
    g_test_analog.store(lx | (static_cast<uint32_t>(ly) << 8), std::memory_order_relaxed);
    // The settings menu takes all input while open (and until it is released after closing).
    if (psp_debug_cam_active() || psp_settings_block_input(g_kb_buttons | pad_buttons | pad_triggers)) {   // debug camera: the pad flies the camera
        g_host_buttons.store(0, std::memory_order_relaxed);
        g_host_analog.store(0x8080, std::memory_order_relaxed);
        g_host_ranalog.store(0x8080, std::memory_order_relaxed);
        return;
    }
    if (psp_vr::arena_stick(rx_raw / 32767.f, -ry_raw / 32767.f)) rx_raw = ry_raw = 0;   // headset, view 2: it moves the viewer
    const uint32_t kb = kb_other ? 0u : kb_buttons_now();
    psp_ctrl_note_pressed((kb | pad_buttons | pad_triggers) & ~g_host_buttons.load(std::memory_order_relaxed));
    g_host_buttons.store(kb | pad_buttons | pad_triggers,
                         std::memory_order_relaxed);
    {   // PSPRECOMP_KEY_LOG=1: every change of the buttons the game will read (keyboard move keys: both bits in one change)
        static const bool key_log = env_flag("PSPRECOMP_KEY_LOG");
        static uint32_t last = 0;
        const uint32_t now = kb | pad_buttons | pad_triggers;
        if (key_log && now != last) { std::fprintf(stderr, "[KEYS] buttons 0x%04x\n", now); last = now; }
    }
    g_host_ranalog.store(static_cast<uint32_t>(axis_to_psp_raw(rx_raw)) | (static_cast<uint32_t>(axis_to_psp_raw(ry_raw)) << 8), std::memory_order_relaxed);
    g_host_analog.store(lx | (static_cast<uint32_t>(ly) << 8),
                        std::memory_order_relaxed);
}

}  // namespace

// ---- Test Controls: the raw controller panel ----
// Test rigs only: PSPRECOMP_TEST_VPAD="rx,ry,lt,rt,buttonmask,lx,ly" attaches an SDL virtual game controller holding those raw values
// (axes -32768..32767, triggers 0..32767, buttonmask bit i = SDL_GameControllerButton i), so Test Controls can be checked without a pad.
static SDL_Joystick* g_vpad = nullptr;
static int16_t g_vpad_axes[6];
static int g_vpad_buttons = 0;
// Applied once the runtime has opened the controller, so the changes arrive as events like a real pad's
static void test_vpad_apply() {
    if (!g_vpad) return;
    for (int i = 0; i < 6; ++i) SDL_JoystickSetVirtualAxis(g_vpad, i, g_vpad_axes[i]);
    for (int i = 0; i < 15; ++i) SDL_JoystickSetVirtualButton(g_vpad, i, (g_vpad_buttons >> i) & 1);
    g_vpad = nullptr;
}
void test_vpad_attach() {
    const char* e = ENV_HOT("PSPRECOMP_TEST_VPAD");
    if (!e || !e[0]) return;
    int v[7] = {0, 0, 0, 0, 0, 0, 0};
    std::sscanf(e, "%d,%d,%d,%d,%d,%d,%d", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]);
    const int idx = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 15, 0);
    SDL_Joystick* js = idx >= 0 ? SDL_JoystickOpen(idx) : nullptr;
    if (!js) { std::fprintf(stderr, "[RT] test virtual pad failed: %s\n", SDL_GetError()); return; }
    g_vpad = js;
    for (int i = 0; i < 6; ++i) g_vpad_axes[i] = int16_t(std::max(-32768, std::min(32767, i < 2 ? v[5 + i] : i < 4 ? v[i - 2] : v[i - 2] * 2 - 32768)));   // lx ly rx ry; a trigger axis rests at -32768 (SDL maps it to 0..32767)
    g_vpad_buttons = v[4];
    std::fprintf(stderr, "[RT] test virtual pad attached (device %d)\n", idx);
}

namespace {
std::string psp_bits_name(uint32_t m) {
    static const struct { uint32_t bit; const char* n; } nm[] = {{P_L, "L"}, {P_R, "R"}, {P_R2, "R2"}, {P_UP, "Up"}, {P_DOWN, "Down"}, {P_LEFT, "Left"}, {P_RIGHT, "Right"},
        {P_CROSS, "Cross"}, {P_CIRCLE, "Circle"}, {P_SQUARE, "Square"}, {P_TRI, "Triangle"}, {P_START, "Start"}, {P_SELECT, "Select"}};
    std::string r;
    for (auto& e : nm) if (m & e.bit) { if (!r.empty()) r += " + "; r += e.n; }
    return r;
}
// The pad player 1 reads: the one last used if allowed, else the first allowed (as the button prompts pick it)
SDL_GameController* test_p1_pad() {
    if (g_p1_pad == "keyboard") return nullptr;
    if (g_last_pad >= 0 && g_pads.count(g_last_pad) && pad_allowed(g_last_pad)) return g_pads[g_last_pad];
    for (auto& pr : g_pads) if (pad_allowed(pr.first)) return pr.second;
    return nullptr;
}
void test_fill_pad(SDL_GameController* gc, PspInputSample* out) {
    out->pad = true;
    out->rx = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX);
    out->ry = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY);
    out->lraw_x = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
    out->lraw_y = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
    out->lt = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
    out->rt = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    const padmap::Layout lay = padmap::layout(pad_guid(gc));
    out->pad_map.assign(SDL_CONTROLLER_BUTTON_MAX, std::string());
    for (int i = 0; i < SDL_CONTROLLER_BUTTON_MAX; ++i) {
        if (SDL_GameControllerGetButton(gc, SDL_GameControllerButton(i))) out->pad_buttons |= 1u << i;
        out->pad_map[size_t(i)] = lay.in[i] ? padmap::mask_name(lay.in[i]) : std::string();   // this pad's layout (Controls > Controller Layout)
    }
    out->pad_l2_map = lay.in[padmap::I_LT] ? padmap::mask_name(lay.in[padmap::I_LT]) : std::string();
    out->pad_r2_map = lay.in[padmap::I_RT] ? padmap::mask_name(lay.in[padmap::I_RT]) : std::string();
    out->pad_rstick_map = "Right analog";
}
}  // namespace
// psp_rumble.cpp (event loop thread): player 1's controller, or none when he plays on the keyboard or the screen (the pad
// lying there stays still; on a phone the screen's player gets the phone). PSPRECOMP_RUMBLE_DEVICE_OLD=1: the last pad.
SDL_GameController* psp_rumble_p1_pad(bool* device) {
    static const bool old = env_flag("PSPRECOMP_RUMBLE_DEVICE_OLD");
    *device = true;
    if (!old && g_last_device == 1 && keyboard_player() == 0 && !psp_settings_menu_open()) { *device = false; return nullptr; }
    if (!old && g_last_device == 2 && g_last_pad == PSP_TOUCH_PAD_ID) return nullptr;
    return test_p1_pad();
}

// ---- Test Controls (Settings > Controls): the input a player would give the game, readable while the menu hides it ----
void psp_input_set_local_players(int n) { g_local_n.store(n >= 2 && n <= 4 ? n : 0, std::memory_order_relaxed); }   // the event loop hands the pads over
void psp_input_join_watch(bool on) { { std::lock_guard<std::mutex> lk(g_join_mu); g_join_dev.clear(); g_join_fresh = true; } g_join_on.store(on, std::memory_order_relaxed); }
std::vector<PspJoinDevice> psp_input_join_poll() { std::lock_guard<std::mutex> lk(g_join_mu); std::vector<PspJoinDevice> v = g_join_dev; for (PspJoinDevice& d : g_join_dev) d.pressed = 0; return v; }
void psp_input_local_assign(const std::vector<PspJoinDevice>& players) { { std::lock_guard<std::mutex> lk(g_join_mu); g_join_assign = players; } g_join_assigned.store(true); }
uint32_t psp_input_local_missing() {
    uint32_t m = g_local_missing.load(std::memory_order_relaxed), b, a;
    for (int p = 1; p < 4; p++) if ((m >> p & 1u) && psp_input_local_pad(p, &b, &a)) m &= ~(1u << p);   // (the debug socket's P stands for a controller)
    return m;
}
static int64_t local_now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void psp_input_local_inject(int p, uint32_t buttons, uint32_t analog, int ms) {
    if (p < 1 || p > 3) return;
    g_local_pad[p].inj_b.store(buttons); g_local_pad[p].inj_a.store(analog); g_local_pad[p].inj_until.store(local_now_ms() + ms);
}
bool psp_input_local_pad(int p, uint32_t* buttons, uint32_t* analog) {
    if (p < 1 || p > 3) return false;
    const LocalPad& l = g_local_pad[p];
    if (local_now_ms() < l.inj_until.load(std::memory_order_relaxed)) { *buttons = l.inj_b.load(std::memory_order_relaxed); *analog = l.inj_a.load(std::memory_order_relaxed); return true; }
    *buttons = l.buttons.load(std::memory_order_relaxed); *analog = l.analog.load(std::memory_order_relaxed);
    return l.present.load(std::memory_order_relaxed);
}
// Test aid: PSPRECOMP_TEST_VPADS=<1..4> connects that many virtual game controllers (SDL's own, seen by this program only), driven by the debug
// socket's J command: split screen's real controller path without controllers. Attached and set on the event loop's thread.
struct TestVpad { int dev = -1; SDL_Joystick* js = nullptr; std::atomic<uint32_t> btn{0}; std::atomic<int> lx{0}, ly{0}; std::atomic<int64_t> until{0}; std::atomic<bool> in{true}; };
static TestVpad g_tpad[4];
void psp_input_test_vpad(int i, uint32_t btn, int lx, int ly, int ms) { if (i < 0 || i > 3) return; g_tpad[i].btn = btn; g_tpad[i].lx = lx; g_tpad[i].ly = ly; g_tpad[i].until = local_now_ms() + ms; }
void psp_input_test_vpad_plug(int i, bool in) { if (i >= 0 && i < 4) g_tpad[i].in = in; }
bool psp_input_test_key(const char* name, bool down) {   // debug socket K
    const SDL_Keycode k = SDL_GetKeyFromName(name); if (k == SDLK_UNKNOWN) return false;
    SDL_Event e; SDL_zero(e); e.type = down ? SDL_KEYDOWN : SDL_KEYUP; e.key.keysym.sym = k; e.key.keysym.scancode = SDL_GetScancodeFromKey(k); e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    return SDL_PushEvent(&e) >= 0;
}
static void test_vpads_tick() {
#if SDL_VERSION_ATLEAST(2, 24, 0)
    static const int n = [] { const char* e = std::getenv("PSPRECOMP_TEST_VPADS"); return e ? std::clamp(std::atoi(e), 0, 4) : 0; }();
    static uint32_t tried = 0;   // bit i: this plugging-in was tried
    for (int i = 0; i < n; i++) { TestVpad& t = g_tpad[i];
        if (!t.in.load()) { tried &= ~(1u << i);
            if (t.js) { const SDL_JoystickID id = SDL_JoystickInstanceID(t.js); SDL_JoystickClose(t.js); t.js = nullptr;
                for (int d = 0; d < SDL_NumJoysticks(); d++) if (SDL_JoystickGetDeviceInstanceID(d) == id) { std::fprintf(stderr, "[TESTPAD] virtual controller %d: unplugged %s\n", i + 1, SDL_JoystickDetachVirtual(d) == 0 ? "" : SDL_GetError()); break; } } }
        else if (!t.js && !(tried >> i & 1u)) { tried |= 1u << i;
            const int d = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
            if (d >= 0) t.js = SDL_JoystickOpen(d);
            std::fprintf(stderr, "[TESTPAD] virtual controller %d: device %d %s\n", i + 1, d, t.js ? "open" : SDL_GetError());
            if (t.js) { SDL_JoystickSetVirtualAxis(t.js, SDL_CONTROLLER_AXIS_TRIGGERLEFT, -32768); SDL_JoystickSetVirtualAxis(t.js, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, -32768); } } }
    for (int i = 0; i < n; i++) if (g_tpad[i].js) { const bool on = local_now_ms() < g_tpad[i].until.load(); const uint32_t m = on ? g_tpad[i].btn.load() : 0u;
        for (int k = 0; k < SDL_CONTROLLER_BUTTON_MAX; k++) SDL_JoystickSetVirtualButton(g_tpad[i].js, k, (m >> k) & 1u ? SDL_PRESSED : SDL_RELEASED);
        SDL_JoystickSetVirtualAxis(g_tpad[i].js, SDL_CONTROLLER_AXIS_LEFTX, static_cast<Sint16>(on ? g_tpad[i].lx.load() : 0)); SDL_JoystickSetVirtualAxis(g_tpad[i].js, SDL_CONTROLLER_AXIS_LEFTY, static_cast<Sint16>(on ? g_tpad[i].ly.load() : 0)); }
#endif
}
int psp_input_sample_players() { return 2; }
bool psp_input_sample(int player, PspInputSample* out) {
    *out = PspInputSample{};
    out->lx = out->ly = 128;
    if (player <= 0) {   // player 1: keyboard, the pads Player 1 Controller allows, touch; plus the debug socket's injections (what the game reads)
        out->present = true;
        out->name = g_p1_pad.empty() ? "Any controller + keyboard" : g_p1_pad == "keyboard" ? "Keyboard only" : "Selected controller";
        if (g_p1_pad.size() && g_p1_pad != "keyboard")
            for (auto& pr : g_pads) if (pad_guid(pr.second) == g_p1_pad) { const char* n = SDL_GameControllerName(pr.second); out->name = n ? n : "Controller"; }
        uint32_t b = g_test_buttons.load(std::memory_order_relaxed);
        uint32_t a = g_test_analog.load(std::memory_order_relaxed);
        const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (now_ms < g_injected_buttons_deadline_ms.load(std::memory_order_relaxed)) b |= g_injected_buttons.load(std::memory_order_relaxed);
        if (now_ms < g_injected_analog_deadline_ms.load(std::memory_order_relaxed)) a = g_injected_analog.load(std::memory_order_relaxed);
        out->buttons = b;
        out->lx = uint8_t(a & 255); out->ly = uint8_t((a >> 8) & 255);
        if (SDL_GameController* gc = test_p1_pad()) test_fill_pad(gc, out);
        return true;
    }
    // Player 2 (placeholder until split screen): the second connected controller, i.e. the first one Player 1 does not use
    std::vector<SDL_GameController*> others;
    for (auto& pr : g_pads) if (!g_hidden.count(pr.first)) others.push_back(pr.second);
    if (g_p1_pad.empty()) { if (!others.empty()) others.erase(others.begin()); }   // Any Controller: player 1 has the first
    else if (g_p1_pad != "keyboard") others.erase(std::remove_if(others.begin(), others.end(), [](SDL_GameController* gc) { return pad_guid(gc) == g_p1_pad; }), others.end());
    if (others.empty()) { out->name = "No second controller connected"; return true; }
    SDL_GameController* gc = others.front();
    out->present = true;
    { const char* n = SDL_GameControllerName(gc); out->name = n ? n : "Controller"; }
    uint32_t b = 0;
    const padmap::Layout lay2 = padmap::layout(pad_guid(gc));
    for (int i = 0; i < SDL_CONTROLLER_BUTTON_MAX; ++i)
        if (SDL_GameControllerGetButton(gc, SDL_GameControllerButton(i))) b |= lay2.in[i];
    if (SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000) b |= lay2.in[padmap::I_LT];
    if (SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000) b |= lay2.in[padmap::I_RT];
    out->buttons = b & ~padmap::CAM;
    out->lx = axis_to_psp(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX));
    out->ly = axis_to_psp(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY));
    test_fill_pad(gc, out);
    return true;
}

namespace {
void pad_reconcile();
void pad_open(int device_index) {
    padmap::lr_connected(device_index);   // (L1 / R1 and L2 / R2 swapped for this one)
    SDL_GameController* gc = SDL_GameControllerOpen(device_index);
    if (!gc) {
        std::fprintf(stderr, "[RT] Controller open failed (%d): %s\n",
                     device_index, SDL_GetError());
        return;
    }
    SDL_JoystickID id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc));
    if (g_pads.count(id)) { SDL_GameControllerClose(gc); return; }
    g_pads[id] = gc;
    PadState& st = g_pstate[id];
    st = PadState{};
    for (int i = 0; i < SDL_CONTROLLER_BUTTON_MAX; ++i) if (SDL_GameControllerGetButton(gc, SDL_GameControllerButton(i))) st.btn |= 1u << i;
    const auto used = [&](SDL_GameControllerButtonBind bd) { if (bd.bindType == SDL_CONTROLLER_BINDTYPE_BUTTON && bd.value.button >= 0 && bd.value.button < 64) st.raw_mapped |= 1ull << bd.value.button; };
    for (int i = 0; i < SDL_CONTROLLER_BUTTON_MAX; ++i) used(SDL_GameControllerGetBindForButton(gc, SDL_GameControllerButton(i)));
    for (int i = 0; i < SDL_CONTROLLER_AXIS_MAX; ++i) used(SDL_GameControllerGetBindForAxis(gc, SDL_GameControllerAxis(i)));
    st.lt = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
    st.rt = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    // Everything there is to know about the pad, for a report from a machine nobody can look at (an Ally, a Deck ...)
    std::fprintf(stderr, "%s\n", padmap::log_line(padmap::describe_pad(gc, device_index)).c_str());
    std::fprintf(stderr, "[RT] Controller opened: %s (id %d, guid %s)\n", SDL_GameControllerName(gc), static_cast<int>(id), pad_guid(gc).c_str());
    pad_reconcile();
}

void pad_axis(uint8_t axis, int16_t v);
void pad_close(SDL_JoystickID id) {
    auto it = g_pads.find(id);
    if (it == g_pads.end()) return;
    std::fprintf(stderr, "[RT] Controller removed: %s (id %d)\n",
                 SDL_GameControllerName(it->second), static_cast<int>(id));
    SDL_GameControllerClose(it->second);
    g_pads.erase(it);
    g_pstate.erase(id);
    g_hidden.erase(id);
    g_lx_raw = g_ly_raw = g_rx_raw = g_ry_raw = 0;   // nothing stays held from it
    g_l3_raw = false;
    if (g_pads.empty()) g_pad_buttons = g_pad_triggers = 0;
    pad_reconcile();
    for (auto& pr : g_pads) {   // a stick held still on another pad sends no event of its own
        if (!pad_allowed(pr.first)) continue;
        for (int a = SDL_CONTROLLER_AXIS_LEFTX; a <= SDL_CONTROLLER_AXIS_RIGHTY; ++a)
            if (const int16_t v = SDL_GameControllerGetAxis(pr.second, SDL_GameControllerAxis(a)); v > 8000 || v < -8000) pad_axis(uint8_t(a), v);
        if (SDL_GameControllerGetButton(pr.second, SDL_CONTROLLER_BUTTON_LEFTSTICK)) g_l3_raw = true;
    }
    publish_input();
}

// The analogue triggers count as pressed from ~18% travel: with a higher threshold, R + X (dodge) pressed together
// reaches the game as X first and R a frame or two later, so X alone can start a chase.
// PSPRECOMP_PAD_TRIGGER_THRESH=<0..32767> overrides.
int16_t trigger_threshold() { static const int t = [] { const char* e = ENV_HOT("PSPRECOMP_PAD_TRIGGER_THRESH"); return e ? std::atoi(e) : 6000; }(); return static_cast<int16_t>(t); }
void pad_axis(uint8_t axis, int16_t v) {   // the sticks; the triggers are tracked in g_pstate (recompute_pad)
    switch (axis) {
        case SDL_CONTROLLER_AXIS_LEFTX: g_lx_raw = v; break;
        case SDL_CONTROLLER_AXIS_LEFTY: g_ly_raw = v; break;
        case SDL_CONTROLLER_AXIS_RIGHTX: g_rx_raw = v; break;
        case SDL_CONTROLLER_AXIS_RIGHTY: g_ry_raw = v; break;
        default: break;
    }
}

// The PSP buttons the pads hold: every pad that counts, through its own layout (psp_padmap.h). A camera re-center is a press of an input the
// layout gives CAM (a request, as before: never while the menu is open or the window has no focus, never with L3 held).
void recompute_pad() {
    uint32_t m = 0;
    const int16_t thr = trigger_threshold();
    for (const auto& pr : g_pstate) {
        if (!pad_allowed(pr.first)) continue;
        auto git = g_pads.find(pr.first);
        padmap::Layout lay = git != g_pads.end() ? padmap::layout(pad_guid(git->second)) : padmap::default_layout();   // not a game controller = the touch controls
        if (git == g_pads.end()) {   // psp_touch.cpp's buttons: L and R also with L / R on the triggers, a combination button's "R2", the lock buttons
            lay.in[SDL_CONTROLLER_BUTTON_LEFTSHOULDER] = P_L; lay.in[SDL_CONTROLLER_BUTTON_RIGHTSHOULDER] = P_R; lay.in[SDL_CONTROLLER_BUTTON_MISC1] = P_R2;
            lay.in[SDL_CONTROLLER_BUTTON_PADDLE1] = padmap::K_LOCK_L; lay.in[SDL_CONTROLLER_BUTTON_PADDLE2] = padmap::K_LOCK_R;
            lay.in[SDL_CONTROLLER_BUTTON_PADDLE3] = padmap::K_LOCK_NEAR;
        }
        m |= padmap::apply(lay, pr.second.held(thr));
    }
    static bool cam_prev = false;
    const bool cam = (m & padmap::CAM) != 0;
    if (cam && !cam_prev && !g_l3_raw && !psp_settings_menu_open() && (env_flag("PSPRECOMP_PAD_BACKGROUND") || SDL_GetKeyboardFocus() != nullptr))
        g_recenter_request.store(true);
    cam_prev = cam;
    g_pad_buttons = m & ~padmap::CAM;
    g_pad_triggers = 0;
}

// Which open pads are copies of one another (Steam Input forwards a real pad as a virtual one and may leave the real one visible): hide the copies.
void pad_reconcile() {
    std::vector<padmap::OpenPad> open;
    for (auto& pr : g_pads) {
        SDL_Joystick* js = SDL_GameControllerGetJoystick(pr.second);
        const char* n = SDL_GameControllerName(pr.second);
        open.push_back({int(pr.first), n ? n : "", SDL_JoystickGetVendor(js), SDL_JoystickGetProduct(js), padmap::is_steam_virtual_guid(pad_guid(pr.second))});
    }
    std::set<SDL_JoystickID> now;
    for (int id : padmap::duplicate_ids(open)) now.insert(SDL_JoystickID(id));
    for (SDL_JoystickID id : now)
        if (!g_hidden.count(id)) std::fprintf(stderr, "[PAD] ignoring \"%s\" (id %d): Steam Input already forwards it as a virtual gamepad (PSPRECOMP_STEAM_REAL_PADS=keep uses it too)\n", SDL_GameControllerName(g_pads[id]), int(id));
    for (SDL_JoystickID id : g_hidden)
        if (!now.count(id) && g_pads.count(id)) std::fprintf(stderr, "[PAD] \"%s\" (id %d) counts again\n", SDL_GameControllerName(g_pads[id]), int(id));
    g_hidden = now;
    seats_sync();
    recompute_pad();
    publish_input();
    prompts_update();
}

}  // namespace

static void toggle_fullscreen(SDL_Window* w) {
    if (!w) return;
    bool fs = (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
    if (SDL_SetWindowFullscreen(w, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP) != 0)
        std::fprintf(stderr, "[RT] fullscreen toggle failed: %s\n", SDL_GetError());
}

// ---- On-screen keyboard: host text input and the Steam Deck keyboard -------
// While the game's keyboard dialog is open, SDL text input is on and, on a Steam Deck, Steam's keyboard is shown by its
// steam:// link (Mode=0: single line, so Enter finishes and closes it), opened on the host with distrobox-host-exec.
// PSPRECOMP_STEAM_KEYBOARD=1 forces it on, =0 off; default on when SteamDeck=1.
static bool steam_keyboard_wanted() {
    if (const char* e = ENV_HOT("PSPRECOMP_STEAM_KEYBOARD")) return e[0] && e[0] != '0';
    const char* d = std::getenv("SteamDeck");
    return d && d[0] == '1';
}
static void steam_keyboard(bool show) {
    static const bool wanted = steam_keyboard_wanted();
    if (!wanted) return;
    const char* url = show ? "steam://open/keyboard?XPosition=0&YPosition=0&Width=0&Height=0&Mode=0"
                           : "steam://close/keyboard";
    const bool in_box = std::getenv("CONTAINER_ID") || access("/run/.containerenv", F_OK) == 0;
    std::string cmd = in_box ? "distrobox-host-exec steam '" : "steam '";
    cmd += url;
    cmd += "' >/dev/null 2>&1 &";
    const int rc = std::system(cmd.c_str());
    std::fprintf(stderr, "[OSK] Steam keyboard %s (%s, rc %d)\n", show ? "open" : "close", in_box ? "host" : "local", rc);
}
// The clipboard's text into the game's on-screen keyboard (its Paste key, Ctrl+V), as typed keys; line breaks dropped.
static void osk_paste() {
    char* clip = SDL_GetClipboardText();
    if (!clip) return;
    const unsigned char* t = reinterpret_cast<const unsigned char*>(clip);
    for (size_t i = 0; t[i];) {
        uint32_t cp = t[i];
        int n = cp < 0x80 ? 1 : (cp >> 5) == 6 ? 2 : (cp >> 4) == 14 ? 3 : (cp >> 3) == 30 ? 4 : 1;
        if (n > 1) { cp &= 0xFFu >> (n + 1); for (int k = 1; k < n && t[i + k]; ++k) cp = (cp << 6) | (t[i + k] & 63u); }
        if (cp != '\r' && cp != '\n') psp_sddialog::osk_push_key(cp);
        i += size_t(n);
    }
    SDL_free(clip);
}
static void osk_tick() {
    static bool was = false;
    const bool now = psp_sddialog::osk_active();
    if (now && psp_sddialog::osk_take_paste_request()) osk_paste();
    if (now == was) return;
    was = now;
    if (now) SDL_StartTextInput(); else SDL_StopTextInput();
    steam_keyboard(now);
}

// Handle one SDL event: window close, keyboard and game controller state.
static void handle_sdl_event(const SDL_Event& ev) {
    if (ev.type == SDL_MOUSEMOTION && g_mouse_captured) {
        g_look_x.fetch_add(ev.motion.xrel, std::memory_order_relaxed); g_look_y.fetch_add(ev.motion.yrel, std::memory_order_relaxed);
        return;
    }
    psp_touch_event(ev);   // on-screen touch controls: fingers become synthetic pad events (and real pad input hides them)
    {   // settings menu first: its hotkey is swallowed; opening / closing re-gates the game's input
        const bool was_open = psp_settings_menu_open();
        const bool eaten = psp_settings_handle_event(ev);
        // A button or key that closes the menu (Back, Start) is not eaten: its press is recorded just below and
        // published there. Publishing before that would see no held button, end the menu's wait-for-release at once and
        // let that press through to the game.
        const bool closed_by_press = was_open && !psp_settings_menu_open() && !eaten;
        if (was_open != psp_settings_menu_open() && !closed_by_press) publish_input();
        if (eaten) return;
    }
    if (psp_sddialog::osk_active()) {   // the on-screen keyboard is open: the host keyboard types into it
        if (ev.type == SDL_TEXTINPUT) {
            const unsigned char* t = reinterpret_cast<const unsigned char*>(ev.text.text);
            for (size_t i = 0; t[i];) {   // UTF-8 -> code points (Latin text only is kept by the dialog)
                uint32_t cp = t[i];
                int n = cp < 0x80 ? 1 : (cp >> 5) == 6 ? 2 : (cp >> 4) == 14 ? 3 : (cp >> 3) == 30 ? 4 : 1;
                if (n > 1) { cp &= 0xFFu >> (n + 1); for (int k = 1; k < n && t[i + k]; ++k) cp = (cp << 6) | (t[i + k] & 63u); }
                psp_sddialog::osk_push_key(cp);
                i += size_t(n);
            }
            return;
        }
        if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_v && (ev.key.keysym.mod & (KMOD_CTRL | KMOD_GUI))) { osk_paste(); return; }
        if (ev.type == SDL_KEYDOWN && !(ev.key.keysym.mod & (KMOD_ALT | KMOD_GUI | KMOD_CTRL))) {
            const SDL_Keycode k = ev.key.keysym.sym;
            if (k == SDLK_BACKSPACE || k == SDLK_DELETE) { psp_sddialog::osk_push_key(8); return; }
            if (k == SDLK_RETURN || k == SDLK_KP_ENTER) { if (!ev.key.repeat) psp_sddialog::osk_push_key(13); return; }
            if (k >= 32 && !(k & SDLK_SCANCODE_MASK)) return;   // a character: arrives as SDL_TEXTINPUT; must not also press a PSP button
        }
    }
    switch (ev.type) {
    case SDL_QUIT:
        psp_crash::mark_clean_exit();   // an orderly quit has begun: a kill later in the teardown is not a crash (a crash-*.txt still wins)
        g_should_exit.store(true);
        return;
    case SDL_KEYMAPCHANGED: prompts_update(); return;   // another keyboard layout: the keys' names
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        if (ev.key.repeat) return;  // ignore OS key repeat
        bool down = ev.type == SDL_KEYDOWN;
        SDL_Keycode k = ev.key.keysym.sym;
        if (down && k == SDLK_F2) { psp_mark_request(); return; }   // "something looks wrong here" (psp_mark.h)
        if (down && k == SDLK_F5) { psp_debug_cam_toggle(); publish_input(); return; }   // debug camera (psp_debug_cam.h)
        if (psp_debug_cam_active()) {
            if (down && k == SDLK_SPACE) psp_debug_cam_toggle_freeze();
            if (down && k == SDLK_BACKSPACE) psp_debug_cam_reset();
            return;   // the keys fly the camera (psp_debug_cam_tick reads them), the game gets none
        }
        if (down && (k == SDLK_F11 ||
                     ((k == SDLK_RETURN || k == SDLK_KP_ENTER) && (ev.key.keysym.mod & KMOD_ALT)))) {
            toggle_fullscreen(SDL_GetWindowFromID(ev.key.windowID));
            return;
        }
        {   // stage light editing (psp_screenfx.cpp): F6 drop, F7 remove, F8 edit mode; in edit mode J/L I/K U/O move, , . radius, - = intensity, [ ] select
            int what = -1;
            switch (k) {
                case SDLK_F6: what = PSP_LIGHT_DROP; break;
                case SDLK_F7: what = PSP_LIGHT_REMOVE; break;
                case SDLK_F8: what = PSP_LIGHT_TOGGLE_EDIT; break;
                case SDLK_PAGEUP: what = PSP_LIGHT_DIST_UP; break;
                case SDLK_PAGEDOWN: what = PSP_LIGHT_DIST_DOWN; break;
                case SDLK_LSHIFT: case SDLK_RSHIFT: what = PSP_LIGHT_FAST; break;
                case SDLK_j: what = PSP_LIGHT_LEFT; break;
                case SDLK_l: what = PSP_LIGHT_RIGHT; break;
                case SDLK_i: what = PSP_LIGHT_FWD; break;
                case SDLK_k: what = PSP_LIGHT_BACK; break;
                case SDLK_u: what = PSP_LIGHT_DOWN; break;
                case SDLK_o: what = PSP_LIGHT_UP; break;
                case SDLK_COMMA: what = PSP_LIGHT_RAD_DOWN; break;
                case SDLK_PERIOD: what = PSP_LIGHT_RAD_UP; break;
                case SDLK_MINUS: what = PSP_LIGHT_INT_DOWN; break;
                case SDLK_EQUALS: what = PSP_LIGHT_INT_UP; break;
                case SDLK_p: what = PSP_LIGHT_NEAREST; break;
                case SDLK_t: what = PSP_LIGHT_COPY_COLOR; break;
                case SDLK_g: what = PSP_LIGHT_GLOW; break;
                case SDLK_LEFTBRACKET: what = PSP_LIGHT_PREV; break;
                case SDLK_RIGHTBRACKET: what = PSP_LIGHT_NEXT; break;
                default: break;
            }
            if (what >= 0 && !psp_settings_menu_open() && psp_stage_light_input(what, down)) return;
        }
        if (down && k == SDLK_F9) {
            // RT scene debugging: log the next frame's draws and save a full-resolution screenshot of the same moment (rtdump_N.tga)
            static int seq = 0;
            ++seq;
            char path[64]; std::snprintf(path, sizeof path, "rtdump_%d.tga", seq);
            if (!std::getenv("PSPRECOMP_SHOT_FULL")) psp_plat::setenv_("PSPRECOMP_SHOT_FULL", "1");   // (portable: setenv does not exist on Windows)
            psp_rt_request_dump();
            std::fprintf(stderr, "[RTDUMP] requested #%d (F9), screenshot %s\n", seq, path);
            std::thread([p = std::string(path)] { ge_draw_capture_screenshot(p.c_str(), 5000); }).detach();   // served by this thread's next loop pass
            return;
        }
        // Controls > Keyboard Controls: what the key does (psp_padmap.cpp). The keys bound to the D-pad also steer while the pad stick rests.
        const uint32_t kmask = padmap::key_mask(padmap::game_key(ev.key.keysym));
        if (env_flag("PSPRECOMP_KEY_LOG")) std::fprintf(stderr, "[KEYS] key %s %s -> mask 0x%x\n", SDL_GetKeyName(k), down ? "down" : "up", kmask);
        const uint8_t arrow = kmask == P_UP ? 1 : kmask == P_DOWN ? 2 :
                              kmask == P_LEFT ? 4 : kmask == P_RIGHT ? 8 : 0;
        const uint32_t bit = kmask & ~padmap::CAM;
        const int key = ev.key.keysym.scancode ? static_cast<int>(ev.key.keysym.scancode) : static_cast<int>(k);
        bool held = bit != 0;
        if (!down) held |= g_kb_held.erase(key) != 0;
        else if (bit) g_kb_held[key] = {bit, arrow};
        if (held) {   // what every held key presses (a move key's R must not let go while W still holds R)
            g_kb_buttons = 0;
            g_kb_arrows = 0;
            for (const auto& h : g_kb_held) { g_kb_buttons |= h.second.buttons; g_kb_arrows |= h.second.arrow; }
            publish_input();
        }
        if (down && bit && g_last_device != 1) { g_last_device = 1; prompts_update(); }
        if (down && (kmask & padmap::CAM) && !psp_settings_menu_open() && !(ev.key.keysym.mod & (KMOD_ALT | KMOD_GUI | KMOD_CTRL)))
            g_recenter_request.store(true);
        return;
    }
    case SDL_JOYDEVICEADDED: {   // every joystick, also those SDL has no controller mapping for (or only got one just now: the built-in database)
        const int idx = ev.jdevice.which;
        if (SDL_IsGameController(idx)) { pad_open(idx); test_vpad_apply(); prompts_update(); return; }
        std::string note;
        const bool ok = padmap::adopt_unmapped_joystick(idx, &note);
        if (!note.empty()) std::fprintf(stderr, "%s\n", note.c_str());
        if (ok) { pad_open(idx); prompts_update(); }
        return;
    }
    case SDL_CONTROLLERDEVICEADDED:
        pad_open(ev.cdevice.which);  // 'which' is a device index here
        test_vpad_apply();
        prompts_update();
        return;
    case SDL_CONTROLLERDEVICEREMOVED:
        pad_close(ev.cdevice.which);  // instance id here
        if (g_last_pad == ev.cdevice.which) { g_last_pad = -1; if (g_last_device == 2) g_last_device = 0; }
        publish_input();
        prompts_update();
        return;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP: {
        const bool down = ev.type == SDL_CONTROLLERBUTTONDOWN;
        if (ev.cbutton.button < SDL_CONTROLLER_BUTTON_MAX) {   // held state of every pad (also one that does not count right now)
            if (down) g_pstate[ev.cbutton.which].btn |= 1u << ev.cbutton.button; else g_pstate[ev.cbutton.which].btn &= ~(1u << ev.cbutton.button);
        }
        if (ev.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK) g_l3_raw = down;
        if (!pad_allowed(ev.cbutton.which)) { publish_local_pads(); return; }   // Controls > Player 1 Controller: another pad
        {   // SELECT held, then X: the F2 mark. The game never sees that X
            uint32_t& held = g_pstate[ev.cbutton.which].btn;
            const auto pad = g_pads.find(ev.cbutton.which);
            if (down && ev.cbutton.button == g_mark_button && (held & (1u << SDL_CONTROLLER_BUTTON_BACK)) && pad != g_pads.end() &&
                !(padmap::layout(pad_guid(pad->second)).in[g_mark_button] & g_select_faces_used.load(std::memory_order_relaxed))) {
                held &= ~(1u << g_mark_button);
                psp_mark_request(); return;
            }
        }
        {   // debug camera (psp_debug_cam.h): SELECT + R3 on / off; while on START runs / stops the game, R3 alone puts the camera back
            const uint32_t held = g_pstate[ev.cbutton.which].btn;
            const bool sel = held & (1u << SDL_CONTROLLER_BUTTON_BACK), r3 = held & (1u << SDL_CONTROLLER_BUTTON_RIGHTSTICK);
            if (down && sel && r3 && (ev.cbutton.button == SDL_CONTROLLER_BUTTON_BACK || ev.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK)) {
                psp_debug_cam_toggle(); publish_input(); return;
            }
            if (psp_debug_cam_active()) {
                if (down && ev.cbutton.button == SDL_CONTROLLER_BUTTON_START) psp_debug_cam_toggle_freeze();
                if (down && ev.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK && !sel) psp_debug_cam_reset();
                recompute_pad(); publish_input(); return;
            }
        }
        if (down && (g_last_device != 2 || g_last_pad != ev.cbutton.which)) {
            g_last_device = 2; g_last_pad = ev.cbutton.which; prompts_update();
        }
        static const bool pad_log = env_flag("PSPRECOMP_PAD_LOG");
        if (pad_log) {
            auto git = g_pads.find(ev.cbutton.which);
            const padmap::Layout lay = git != g_pads.end() ? padmap::layout(pad_guid(git->second)) : padmap::default_layout();
            std::fprintf(stderr, "[PAD] %s %s -> psp 0x%04x%s\n", SDL_GameControllerGetStringForButton(
                             static_cast<SDL_GameControllerButton>(ev.cbutton.button)),
                         down ? "down" : "up", ev.cbutton.button < SDL_CONTROLLER_BUTTON_MAX ? lay.in[ev.cbutton.button] & ~padmap::CAM : 0u,
                         ev.cbutton.button < SDL_CONTROLLER_BUTTON_MAX && (lay.in[ev.cbutton.button] & padmap::CAM) ? " + camera re-center" : "");
        }
        recompute_pad();
        publish_input();
        return;
    }
    case SDL_JOYBUTTONDOWN:
    case SDL_JOYBUTTONUP: {   // a button the controller mapping has no name for (a handheld's back button): an input of its own
        const auto it = g_pstate.find(ev.jbutton.which);
        const int raw = ev.jbutton.button;
        if (it == g_pstate.end() || !g_pads.count(ev.jbutton.which) || raw >= padmap::N_EXTRA || ((it->second.raw_mapped >> raw) & 1u)) return;
        const uint64_t bit = 1ull << (padmap::I_X0 + raw);
        if (ev.type == SDL_JOYBUTTONDOWN) it->second.extra |= bit; else it->second.extra &= ~bit;
        static const bool pad_log = env_flag("PSPRECOMP_PAD_LOG");
        if (pad_log) std::fprintf(stderr, "[PAD] extra button %d %s\n", raw + 1, ev.type == SDL_JOYBUTTONDOWN ? "down" : "up");
        if (!pad_allowed(ev.jbutton.which)) { publish_local_pads(); return; }
        recompute_pad();
        publish_input();
        return;
    }
    case SDL_CONTROLLERAXISMOTION:
        if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT) g_pstate[ev.caxis.which].lt = ev.caxis.value;
        else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) g_pstate[ev.caxis.which].rt = ev.caxis.value;
        if (!pad_allowed(ev.caxis.which)) { publish_local_pads(); return; }
        if ((ev.caxis.value > 16000 || ev.caxis.value < -16000) && (g_last_device != 2 || g_last_pad != ev.caxis.which)) {
            g_last_device = 2; g_last_pad = ev.caxis.which; prompts_update();
        }
        pad_axis(ev.caxis.axis, ev.caxis.value);
        if (ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || ev.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT) recompute_pad();
        publish_input();
        return;
    case SDL_WINDOWEVENT:
        if (ev.window.event == SDL_WINDOWEVENT_EXPOSED || ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || ev.window.event == SDL_WINDOWEVENT_RESTORED ||
            ev.window.event == SDL_WINDOWEVENT_SHOWN || ev.window.event == SDL_WINDOWEVENT_MAXIMIZED)
            psp_settings_redraw();   // a settings menu at rest draws nothing by itself
        if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            int dw = 0, dh = 0;
            psp_gl_drawable_size(SDL_GetWindowFromID(ev.window.windowID), &dw, &dh);
            std::fprintf(stderr, "[RT] window %dx%d (drawable %dx%d)\n",
                         ev.window.data1, ev.window.data2, dw, dh);
        }
        if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            if (!env_flag("PSPRECOMP_PAD_BACKGROUND")) psp_rumble_focus(false);
            psp_audio_set_window_focused(false);
            // KEYUP is not delivered after focus loss; release keyboard
            // state so no key sticks. Pads are muted by publish_input() while unfocused.
            g_kb_buttons = 0;
            g_kb_held.clear();
            g_kb_arrows = 0;
            publish_input();
        }
        if (ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) { psp_rumble_focus(true); psp_audio_set_window_focused(true); publish_input(); }  // pads listen again
        return;
    default:
        return;
    }
}

// --- Static state (SDL window + GL context, module-private) ---
static SDL_Window*  g_window     = nullptr;
static std::string  g_window_title = "PSPrecomp Runtime";
// A game module names its window (the title shown in the taskbar / window list).
const char* psp_window_title() { return g_window_title.c_str(); }
void psp_set_window_title(const char* title) {
    if (!title || !*title) return;
    g_window_title = title;
    if (g_window) SDL_SetWindowTitle(g_window, title);
}
static std::vector<unsigned char> g_icon_px;
static int g_icon_w = 0, g_icon_h = 0;
static void apply_window_icon(SDL_Window* w) {
    if (!w || g_icon_px.empty()) return;
    if (SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(g_icon_px.data(), g_icon_w, g_icon_h, 32, g_icon_w * 4, SDL_PIXELFORMAT_RGBA32)) {
        SDL_SetWindowIcon(w, s);   // SDL copies the pixels
        SDL_FreeSurface(s);
    }
}
void psp_set_window_icon(const unsigned char* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return;
    g_icon_px.assign(rgba, rgba + size_t(w) * h * 4);
    g_icon_w = w; g_icon_h = h;
    apply_window_icon(g_window);
}
static SDL_GLContext g_gl_context = nullptr;
static bool g_vk_fallback_notice = false;
static bool g_driver_failed_notice = false, g_driver_failed_custom = false;     // the Vulkan driver drew a wrong picture in the self-test (vkgl::selftest)
static bool vk_renderer_requested() {
#if defined(PSPRECOMP_HAVE_VKGL) && defined(__ANDROID__)
    return vkgl::requested();
#elif defined(PSPRECOMP_HAVE_VKGL)
    return vkgl::wanted();   // not tried out first (that would start the driver twice): the window and vkgl::init below fall back to OpenGL
#else
    return false;
#endif
}


// ---------------------------------------------------------------------------
// Start-up splash (desktop): a picture is drawn into the window's software surface before the Vulkan / GL context is
// made, and stays until the game's first presented frame (the init's clear-and-swap is skipped). Android uses the
// activity's launch theme instead. A video driver without window surfaces gets none.
// ---------------------------------------------------------------------------
static void splash_text(uint32_t* px, int pitch_px, int W, int H, int x, int y, int scale, const char* text, uint32_t col) {
    // 5x7 capitals (rows, bit 4 = left); only the letters the splash needs
    struct G { char c; uint8_t r[7]; };
    static const G font[] = {
        {'L', {16,16,16,16,16,16,31}}, {'O', {14,17,17,17,17,17,14}}, {'A', {14,17,17,31,17,17,17}}, {'D', {30,17,17,17,17,17,30}},
        {'I', {14,4,4,4,4,4,14}},      {'N', {17,25,21,19,17,17,17}}, {'G', {14,17,16,23,17,17,14}}, {'.', {0,0,0,0,0,12,12}},
        {'S', {15,16,16,14,1,1,30}},   {'T', {31,4,4,4,4,4,4}},       {'R', {30,17,17,30,20,18,17}}, {' ', {0,0,0,0,0,0,0}},
    };
    for (const char* t = text; *t; ++t, x += 6 * scale) {
        const G* g = nullptr;
        for (const G& f : font) if (f.c == *t) { g = &f; break; }
        if (!g) continue;
        for (int ry = 0; ry < 7; ++ry)
            for (int rx = 0; rx < 5; ++rx) {
                if (!(g->r[ry] & (16 >> rx))) continue;
                for (int dy = 0; dy < scale; ++dy)
                    for (int dx = 0; dx < scale; ++dx) {
                        const int X = x + rx * scale + dx, Y = y + ry * scale + dy;
                        if (X >= 0 && X < W && Y >= 0 && Y < H) px[size_t(Y) * pitch_px + X] = col;
                    }
            }
    }
}
// The splash picture as RGBA8 bytes (W x H, top row first): dark blue backdrop, game icon, "LOADING...". Shared by the
// window-surface splash and the renderer's present_startup_splash. The game module can supply large artwork
// (psp_set_splash_art); without it the window icon and 5x7 letters are used, smoothed. PSPRECOMP_SPLASH_LOWQ=1:
// unsmoothed.
static const unsigned char* g_splash_icon = nullptr; static int g_splash_icon_w = 0, g_splash_icon_h = 0;
static const unsigned char* g_splash_text = nullptr; static int g_splash_text_w = 0, g_splash_text_h = 0;
void psp_set_splash_art(const unsigned char* icon_rgba, int iw, int ih, const unsigned char* text_a, int tw, int th) {
    g_splash_icon = icon_rgba; g_splash_icon_w = iw; g_splash_icon_h = ih;
    g_splash_text = text_a; g_splash_text_w = tw; g_splash_text_h = th;
}
// one channel of a source image (stride `bpp` bytes, channel `c`) at destination pixel (x, y) of a dw x dh target: the average of
// the source pixels the target pixel covers when shrinking, a bilinear tap when enlarging (premultiplied by alpha for RGBA)
static float splash_sample(const unsigned char* src, int sw, int sh, int bpp, int c, int dw, int dh, int x, int y, bool premul) {
    const float fx = float(sw) / float(dw), fy = float(sh) / float(dh);
    auto px = [&](int X, int Y) { X = std::clamp(X, 0, sw - 1); Y = std::clamp(Y, 0, sh - 1); const unsigned char* p = src + (size_t(Y) * sw + X) * bpp;
        return premul && c != 3 ? float(p[c]) * float(p[3]) / 255.f : float(p[c]); };
    if (fx > 1.f || fy > 1.f) {
        const int x0 = int(x * fx), x1 = std::max(x0 + 1, int((x + 1) * fx)), y0 = int(y * fy), y1 = std::max(y0 + 1, int((y + 1) * fy));
        float sum = 0.f; int n = 0;
        for (int Y = y0; Y < y1; ++Y) for (int X = x0; X < x1; ++X) { sum += px(X, Y); ++n; }
        return sum / float(std::max(1, n));
    }
    const float u = (x + 0.5f) * fx - 0.5f, v = (y + 0.5f) * fy - 0.5f;
    const int X = int(std::floor(u)), Y = int(std::floor(v)); const float a = u - float(X), b = v - float(Y);
    return (px(X, Y) * (1 - a) + px(X + 1, Y) * a) * (1 - b) + (px(X, Y + 1) * (1 - a) + px(X + 1, Y + 1) * a) * b;
}
static void splash_rgba(int W, int H, std::vector<uint32_t>* out) {
    out->assign(size_t(W) * H, 0);
    uint32_t* px = out->data();
    auto rgb = [](int r, int g, int b) { return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | 0xFF000000u; };
    static const bool lowq = [] { const char* e = ENV_HOT("PSPRECOMP_SPLASH_LOWQ"); return e && e[0] && e[0] != '0'; }();
    for (int y = 0; y < H; ++y) {   // dark blue, lighter in the middle: a smooth radial glow (no visible bands)
        for (int x = 0; x < W; ++x) {
            const float dx = (float(x) - W * 0.5f) / (W * 0.5f), dy = (float(y) - H * 0.5f) / (H * 0.5f);
            const float g = lowq ? (100 - std::abs(y - H / 2) * 100 / std::max(1, H / 2)) / 100.f : std::max(0.f, 1.f - std::sqrt(dx * dx * 0.45f + dy * dy));
            const float dith = lowq ? 0.f : (float(((x * 7 + y * 13) ^ (x * y)) & 7) - 3.5f) / 8.f;   // (ordered noise: no 8-bit gradient steps)
            px[size_t(y) * W + x] = rgb(int(12 + g * 12.5f + dith), int(16 + g * 16.7f + dith), int(28 + g * 33.3f + dith));
        }
    }
    const int box = std::min(W, H) * 40 / 100;
    const bool big = !lowq && g_splash_icon && g_splash_icon_w > 0;
    const unsigned char* ic = big ? g_splash_icon : (g_icon_px.empty() ? nullptr : g_icon_px.data());
    const int iw = big ? g_splash_icon_w : g_icon_w, ih = big ? g_splash_icon_h : g_icon_h;
    if (ic && iw > 0 && ih > 0 && box > 0) {
        const int x0 = (W - box) / 2, y0 = H / 2 - box * 60 / 100;
        for (int y = 0; y < box; ++y)
            for (int x = 0; x < box; ++x) {
                uint32_t& d = px[size_t(y0 + y) * W + x0 + x];
                const int br = d & 255, bg = (d >> 8) & 255, bb = (d >> 16) & 255;
                if (lowq) {
                    const unsigned char* p = &ic[(size_t(y * ih / box) * iw + size_t(x * iw / box)) * 4]; const int a = p[3];
                    d = rgb((p[0] * a + br * (255 - a)) / 255, (p[1] * a + bg * (255 - a)) / 255, (p[2] * a + bb * (255 - a)) / 255);
                    continue;
                }
                const float a = splash_sample(ic, iw, ih, 4, 3, box, box, x, y, false) / 255.f;
                if (a <= 0.f) continue;
                auto ch = [&](int c, int bgc) { return std::clamp(int(splash_sample(ic, iw, ih, 4, c, box, box, x, y, true) + bgc * (1.f - a) + 0.5f), 0, 255); };
                d = rgb(ch(0, br), ch(1, bg), ch(2, bb));
            }
    }
    const uint32_t tc = rgb(190, 205, 235);
    if (!lowq && g_splash_text && g_splash_text_w > 0) {   // "LOADING...": the anti-aliased mask, cap height ~3.2 % of the short side
        const int th = std::max(8, std::min(W, H) * 36 / 1000), tw = g_splash_text_w * th / std::max(1, g_splash_text_h);
        const int x0 = (W - tw) / 2, y0 = H / 2 + box * 45 / 100;
        for (int y = 0; y < th; ++y) for (int x = 0; x < tw; ++x) {
            const int X = x0 + x, Y = y0 + y; if (X < 0 || X >= W || Y < 0 || Y >= H) continue;
            const float a = splash_sample(g_splash_text, g_splash_text_w, g_splash_text_h, 1, 0, tw, th, x, y, false) / 255.f; if (a <= 0.f) continue;
            uint32_t& d = px[size_t(Y) * W + X];
            d = rgb(int((tc & 255) * a + (d & 255) * (1 - a)), int(((tc >> 8) & 255) * a + ((d >> 8) & 255) * (1 - a)), int(((tc >> 16) & 255) * a + ((d >> 16) & 255) * (1 - a)));
        }
        return;
    }
    const int sc = std::max(2, std::min(W, H) / 120);
    const char* label = "LOADING...";
    const int tw = int(std::strlen(label)) * 6 * sc - sc;
    splash_text(px, W, W, H, (W - tw) / 2, H / 2 + box * 45 / 100, sc, label, tc);
}
static std::vector<uint32_t> g_splash_px;   // the picture splash_show put into the window, for the renderer's splash that follows it
static int g_splash_w = 0, g_splash_h = 0;
bool psp_splash_rgba(int W, int H, std::vector<uint32_t>* out, bool icon_alpha) {
    if (W < 64 || H < 64 || !out) return false;
    if (!g_splash_px.empty()) {
        *out = std::move(g_splash_px);
        g_splash_px = {};
        if (g_splash_w == W && g_splash_h == H) return true;
    }
    splash_rgba(W, H, out);
    if (icon_alpha) {
        for (uint32_t& p : *out) p &= 0x00FFFFFFu;
        const bool big = g_splash_icon && g_splash_icon_w > 0;
        const unsigned char* ic = big ? g_splash_icon : (g_icon_px.empty() ? nullptr : g_icon_px.data());
        const int iw = big ? g_splash_icon_w : g_icon_w, ih = big ? g_splash_icon_h : g_icon_h;
        const int box = std::min(W, H) * 40 / 100, x0 = (W - box) / 2, y0 = H / 2 - box * 60 / 100;   // (as in splash_rgba)
        if (ic && iw > 0 && ih > 0)
            for (int y = 0; y < box; ++y) for (int x = 0; x < box; ++x)
                (*out)[size_t(y0 + y) * W + x0 + x] |= uint32_t(splash_sample(ic, iw, ih, 4, 3, box, box, x, y, false)) << 24;
    }
    return true;
}
#ifndef __ANDROID__
static bool g_splash_shown = false;
static void splash_show(SDL_Window* w) {
    const char* off = ENV_HOT("PSPRECOMP_SPLASH_OLD");
    if (!w || (off && off[0] && off[0] != '0')) return;
    {   // Wayland: a window surface (shm buffer) and then Vulkan on the same wl_surface is untested here (no usable compositor on the dev host): opt in with PSPRECOMP_SPLASH=1
        const char* drv = SDL_GetCurrentVideoDriver();
        const char* on = ENV_HOT("PSPRECOMP_SPLASH");
        if (drv && !std::strcmp(drv, "wayland") && !(on && on[0] && on[0] != '0')) return;
    }
    // SDL2 may back the window surface with an accelerated renderer, and making a GL renderer recreates the window
    // WITHOUT SDL_WINDOW_VULKAN. A Vulkan window takes the native (software) framebuffer for the splash.
    const bool vkwin = (SDL_GetWindowFlags(w) & SDL_WINDOW_VULKAN) != 0;
    if (vkwin && !ENV_HOT("PSPRECOMP_SPLASH_VKHINT_OLD")) SDL_SetHintWithPriority(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0", SDL_HINT_OVERRIDE); // override: a SDL_FRAMEBUFFER_ACCELERATION env var beats a normal-priority hint
    SDL_Surface* s = SDL_GetWindowSurface(w);
    if (vkwin && !(SDL_GetWindowFlags(w) & SDL_WINDOW_VULKAN)) std::fprintf(stderr, "[RT] the splash's window surface took the window's Vulkan flag (SDL recreated it): Vulkan will fail\n");
    if (!s || s->w < 64 || s->h < 64 || !s->pixels || SDL_BYTESPERPIXEL(s->format->format) != 4) return;
    const int W = s->w, H = s->h, pitch = s->pitch / 4;
    uint32_t* px = static_cast<uint32_t*>(s->pixels);
    std::vector<uint32_t> img; splash_rgba(W, H, &img);   // (one picture for every path: the renderer's splash draws the same)
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) { const uint32_t c = img[size_t(y) * W + x]; px[size_t(y) * pitch + x] = SDL_MapRGB(s->format, uint8_t(c), uint8_t(c >> 8), uint8_t(c >> 16)); }
    SDL_UpdateWindowSurface(w);
    g_splash_px = std::move(img); g_splash_w = W; g_splash_h = H;
    SDL_PumpEvents();
#if SDL_VERSION_ATLEAST(2, 28, 0)
    SDL_DestroyWindowSurface(w);   // the Vulkan / GL surface of the window is made next; the picture stays until a frame replaces it
#endif
    g_splash_shown = true;
    if (const char* hold = ENV_HOT("PSPRECOMP_SPLASH_HOLD_MS")) SDL_Delay(Uint32(std::max(0, std::atoi(hold))));   // test rigs: keep the picture up long enough to photograph
}
#endif

#if defined(__linux__) && !defined(__ANDROID__)
// The display server is gone (the session ended): Xlib would call exit(), which destroys our globals under the threads that still run
// (std::terminate, or stuck for good). End like main() does. PSPRECOMP_X11EXIT_OLD=1: Xlib's exit().
static int x11_gone(void*) {
    std::fprintf(stderr, "[RT] the X server is gone: ending the game\n");
    psp_crash::mark_clean_exit();
    std::fflush(stderr);
    std::_Exit(1);
}
static void x11_gone_handler() {
    const char* drv = SDL_GetCurrentVideoDriver();
    if (!drv || std::strcmp(drv, "x11") || ENV_HOT("PSPRECOMP_X11EXIT_OLD")) return;
    void* x = dlopen("libX11.so.6", RTLD_NOW | RTLD_NOLOAD);   // (the one SDL uses)
    using Set = void* (*)(int (*)(void*));
    if (Set set = x ? reinterpret_cast<Set>(dlsym(x, "XSetIOErrorHandler")) : nullptr) set(x11_gone);
}
#else
static void x11_gone_handler() {}
#endif

// ---------------------------------------------------------------------------
// psp_runtime_init_sdl — create SDL window + GL 3.3 core context + GLAD
// ---------------------------------------------------------------------------
int psp_runtime_init_sdl() {
    // Record main thread id for GL_THREAD_CHECK
    g_main_thread_id = std::this_thread::get_id();

    // 1. Initialize SDL video subsystem
    g_swap_ab          = env_flag("PSPRECOMP_SWAP_AB");
    if (const char* bp = ENV_HOT("PSPRECOMP_BUTTON_PROMPTS")) {   // auto | psp | xbox | playstation | nintendo | keyboard
        static const char* const keys[6] = {"auto", "psp", "xbox", "playstation", "nintendo", "keyboard"};
        for (int i = 0; i < 6; i++) if (!std::strcmp(bp, keys[i])) g_prompt_setting = i - 1;
    }
    g_lr_triggers = env_flag("PSPRECOMP_LR_TRIGGERS");
    if (const char* pc = ENV_HOT("PSPRECOMP_P1_CONTROLLER")) g_p1_pad = std::strcmp(pc, "any") == 0 ? "" : pc;
    g_arrows_dpad_only = env_flag("PSPRECOMP_ARROWS_DPAD_ONLY");
    g_trig_l_mask      = parse_button_set("PSPRECOMP_PAD_L2", P_L);
    g_trig_r_mask      = parse_button_set("PSPRECOMP_PAD_R2", P_R);
    padmap::set_defaults(g_swap_ab, g_lr_triggers, g_trig_l_mask, g_trig_r_mask);   // the layouts' defaults (psp_padmap.cpp)
    prompts_update();   // the style to draw from the start (a pad connected at start-up updates it again)
    padmap::init_hints();                                                             // Steam's virtual gamepads, before SDL looks for pads
    // Keep pad input flowing even when the window is unfocused.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // Text input is only wanted while the on-screen keyboard is open, and SDL must not summon the
    // Steam Deck keyboard by itself (SDL_StartTextInput does on a Deck): steam_keyboard() below does it.
    SDL_SetHint("SDL_ENABLE_SCREEN_KEYBOARD", "0");
#if defined(__linux__) && !defined(__ANDROID__)
    // SDL2 tries X11 before Wayland, and XWayland has no HDR, so with the Vulkan renderer ask for a native Wayland
    // window first (X11 is the fallback). Not under gamescope (X11 windows only) or over a user's SDL_VIDEODRIVER.
    // Reads PSPRECOMP_RENDERER because vk_renderer_requested() would start SDL video and pick X11 before this hint
    // exists.
    {
        const char* wl = std::getenv("WAYLAND_DISPLAY");
        const char* drv = std::getenv("SDL_VIDEODRIVER");
        const char* rr = ENV_HOT("PSPRECOMP_RENDERER");
        const bool want_vk = rr && (!std::strcmp(rr, "vulkan") || !std::strcmp(rr, "vk"));
        if (want_vk && wl && wl[0] && !(drv && drv[0]) && !std::getenv("GAMESCOPE_WAYLAND_DISPLAY")) {
            SDL_SetHint(SDL_HINT_VIDEODRIVER, "wayland,x11");
            // Steam sees the focused game only through X11: with a Wayland window it gives the pad its desktop layout
            // and its virtual pad (28de:11ff) sends nothing. So under Steam read the real pads (clear Steam's
            // IGNORE_DEVICES list) and hide the virtual ones, or a pad could count twice.
            // PSPRECOMP_STEAM_VIRTUAL_PADS=1 keeps Steam's pads.
            const char* sid = std::getenv("SteamAppId");
            const char* keep = ENV_HOT("PSPRECOMP_STEAM_VIRTUAL_PADS");
            if (sid && sid[0] && std::strcmp(sid, "0") != 0 && !(keep && keep[0] && keep[0] != '0')) {
                SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES, "", SDL_HINT_OVERRIDE);
                SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "", SDL_HINT_OVERRIDE);
                SDL_SetHintWithPriority("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD", "0", SDL_HINT_OVERRIDE);
                std::fprintf(stderr, "[PAD] Steam launch, native Wayland window: reading the real pads directly (Steam's virtual pads hidden; PSPRECOMP_STEAM_VIRTUAL_PADS=1 to keep them)\n");
            }
        }
    }
#endif
    // PSPRECOMP_NO_PADS=1: no game controllers at all (test copies on a machine where the user plays: they must never open or read the user's pad).
    static const bool no_pads = [] { const char* e = ENV_HOT("PSPRECOMP_NO_PADS"); return e && *e && *e != '0'; }();
    if (SDL_Init(no_pads ? SDL_INIT_VIDEO : (SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) != 0) {
        std::fprintf(stderr,
            "[RT] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    psp_startup_mark("SDL initialised");
    x11_gone_handler();

    test_vpad_attach();

    // 1b. The built-in controller database (SDL_GameControllerDB), then the optional user gamecontrollerdb mapping file
    if (!no_pads) padmap::load_database();
    if (const char* db = ENV_HOT("PSPRECOMP_GAMECONTROLLERDB")) {
        if (db[0]) {
            int n = SDL_GameControllerAddMappingsFromFile(db);
            if (n < 0)
                std::fprintf(stderr, "[RT] gamecontrollerdb '%s': %s\n",
                             db, SDL_GetError());
            else
                std::fprintf(stderr,
                    "[RT] gamecontrollerdb '%s': %d mappings loaded\n", db, n);
        }
    }

#ifdef __ANDROID__
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");   // the game is landscape: a foldable (or a sensor) must not turn it to portrait, where the picture and the touch layout break
#endif
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");   // touch drives the on-screen controls, not a fake mouse
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");

    // 2. Set GL attributes: OpenGL 3.3 core profile, double-buffered
#ifdef PSP_GLES
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);   // Android: OpenGL ES 3.2 (3.0 is the floor the renderer needs)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(
        SDL_GL_CONTEXT_PROFILE_MASK,
        SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    // PSPRECOMP_GL_DEBUG=1: ask for a debug context so the driver reports
    // errors, undefined behaviour and performance notes (KHR_debug) to the log.
    const bool gl_debug = ENV_HOT("PSPRECOMP_GL_DEBUG") != nullptr;
    if (gl_debug) SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);

    // 3. Create the window. Size: PSPRECOMP_WINDOW=<w>x<h> (explicit), else PSPRECOMP_SCALE=<n> * 480x272, else the
    //   largest integer scale that fits the desktop's usable area (min 1).
    int win_w = 480, win_h = 272;
    {
        int ww = 0, wh = 0;
        const char* wenv = std::getenv("PSPRECOMP_WINDOW");
        const char* senv = std::getenv("PSPRECOMP_SCALE");
        if (wenv && std::sscanf(wenv, "%dx%d", &ww, &wh) == 2 && ww > 0 && wh > 0) {
            win_w = ww; win_h = wh;
        } else {
            int scale = senv ? std::atoi(senv) : 0;
            if (scale < 1) {
                SDL_Rect r{0, 0, 0, 0};
                if (SDL_GetDisplayUsableBounds(0, &r) != 0 || r.w <= 0) {
                    SDL_DisplayMode dm;
                    if (SDL_GetDesktopDisplayMode(0, &dm) == 0) { r.w = dm.w; r.h = dm.h; }
                }
                // Leave room for the title bar / dock / panels vertically.
                scale = (r.w > 0) ? std::min(r.w / 480, (r.h - 40) / 272) : 1;
                if (scale < 1) scale = 1;
            }
            win_w = 480 * scale; win_h = 272 * scale;
        }
    }
    const char* fs_env = std::getenv("PSPRECOMP_FULLSCREEN");
    psp_startup_mark("controllers and display read");
    bool use_vk = vk_renderer_requested();
    {   // Vulkan is the default: no renderer chosen and none usable = an automatic fallback to OpenGL (announced below)
        const char* rr0 = ENV_HOT("PSPRECOMP_RENDERER");
        if (!use_vk && !(rr0 && rr0[0])) g_vk_fallback_notice = true;
    }
    uint32_t wflags = (use_vk ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL) | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE |
                      SDL_WINDOW_ALLOW_HIGHDPI;
    if (fs_env && fs_env[0] && fs_env[0] != '0') wflags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
#ifndef PSP_GLES
    {   // PSPRECOMP_BORDERLESS=1 (settings: Display > Borderless): a window with no frame that fills the display
        const char* bl = ENV_HOT("PSPRECOMP_BORDERLESS");
        if (bl && bl[0] && bl[0] != '0' && !(wflags & SDL_WINDOW_FULLSCREEN_DESKTOP)) {
            wflags |= SDL_WINDOW_BORDERLESS;
            SDL_Rect r{0, 0, 0, 0};
            if (SDL_GetDisplayBounds(0, &r) == 0 && r.w > 0) { win_w = r.w; win_h = r.h; }
        }
    }
#endif
#ifdef PSP_GLES
    wflags |= SDL_WINDOW_FULLSCREEN;   // Android: one full-screen window; SDL sizes it to the display
    win_w = win_h = 0;
#endif
#if defined(PSPRECOMP_HAVE_VKGL)
    if (use_vk) vkgl::preload_wait();
#endif
    g_window = SDL_CreateWindow(
        g_window_title.c_str(),
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        win_w, win_h, wflags);
    if (!g_window && use_vk) {
        // The Vulkan device was usable but SDL cannot make a Vulkan window here (e.g. an offscreen / dummy video
        // driver, or SDL built without Vulkan): fall back to OpenGL instead of quitting, as when no Vulkan device
        // exists.
        std::fprintf(stderr, "[RT] Vulkan window failed (%s): falling back to OpenGL\n", SDL_GetError());
        use_vk = false;
        { const char* rr1 = ENV_HOT("PSPRECOMP_RENDERER"); if (!(rr1 && rr1[0])) g_vk_fallback_notice = true; }
        wflags = (wflags & ~static_cast<uint32_t>(SDL_WINDOW_VULKAN)) | SDL_WINDOW_OPENGL;
        g_window = SDL_CreateWindow(g_window_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h, wflags);
    }
    apply_window_icon(g_window);
    psp_startup_mark("window created");
#ifndef __ANDROID__
    splash_show(g_window);
    if (g_splash_shown) psp_startup_mark("splash drawn");
#endif
    if (!g_window) {
        std::fprintf(stderr,
            "[RT] SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    // 4. Create GL context (must precede gladLoadGL — Pitfall 6). With the Vulkan backend there is no GL context: the
    //    Vulkan layer is brought up after the window exists and installs the GL entry points itself (step 5).
    if (!use_vk) {
    g_gl_context = SDL_GL_CreateContext(g_window);
    if (!g_gl_context) {
        std::fprintf(stderr,
            "[RT] SDL_GL_CreateContext failed: %s\n",
            SDL_GetError());
        SDL_DestroyWindow(g_window);
        SDL_Quit();
        return 1;
    }
    }

    SDL_StopTextInput();   // started while the on-screen keyboard is open (osk_tick)

    // 5. Load GL function pointers via GLAD2 (MUST be after context creation)
    //    GLAD2 requires a loader function; SDL2 provides SDL_GL_GetProcAddress.
#if defined(PSPRECOMP_HAVE_VKGL)
#ifdef PSP_GLES
    void psp_gl_table_use_gles();   // psp_gl_table.cpp
    psp_gl_table_use_gles();   // the GL calls go through a table here (psp_gl_table.h); the Vulkan layer replaces its entries
#endif
    if (use_vk) {
        std::string verr;
        bool vk_ok = vkgl::init(g_window, psp_vsync_wanted(), &verr);
        psp_startup_mark(vk_ok ? "Vulkan device and swapchain up" : "Vulkan init failed");
        if (vk_ok) {
            // A driver that starts without an error and then draws garbage (a broken custom or vendor driver) is caught by a known-picture test.
            // A custom driver stays marked as failed while the test and the shader warm-up run (a crash there also skips it next start).
            std::string cdrv;
#ifdef __ANDROID__
            if (psp_gpu::custom_driver_active()) cdrv = psp_gpu::selected();
#endif
            if (!cdrv.empty()) psp_gpu::mark_failed(cdrv);
            const char* st = ENV_HOT("PSPRECOMP_VK_SELFTEST");
            if (!(st && st[0] == '0') && !vkgl::selftest(&verr)) {
                std::fprintf(stderr, "[RT] Vulkan self-test FAILED: %s\n", verr.c_str());
                vkgl::shutdown();
                vk_ok = false;
                g_driver_failed_notice = true;
                g_driver_failed_custom = !cdrv.empty();
                if (!cdrv.empty() && psp_settings_saved_value("gpu_driver") == cdrv) {   // the player's driver (not one Compare Drivers tries): forget the choice so the next start uses the system driver
                    psp_settings_save_value("gpu_driver", "");
                    std::fprintf(stderr, "[GPU-DRIVER] %s drew a wrong picture: the choice is cleared (system driver next start)\n", cdrv.c_str());
                }
            }
        }
        if (!vk_ok) {
            std::fprintf(stderr, "[RT] Vulkan backend unavailable: %s\n", verr.c_str());
#if 1
            // Vulkan is the default on desktops now: if it will not start (driver, display server), fall back to OpenGL
            // with a new window (the first one was made for Vulkan).
            std::fprintf(stderr, "[RT] falling back to OpenGL\n");
            const char* rr = ENV_HOT("PSPRECOMP_RENDERER");
            g_vk_fallback_notice = !(rr && rr[0]);   // only an automatic fallback is announced, not a Vulkan the player asked for
            SDL_DestroyWindow(g_window);
#ifndef __ANDROID__
            g_splash_shown = false;
#endif
            wflags = (wflags & ~SDL_WINDOW_VULKAN) | SDL_WINDOW_OPENGL;
            g_window = SDL_CreateWindow(g_window_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h, wflags);
            if (g_window) { apply_window_icon(g_window); g_gl_context = SDL_GL_CreateContext(g_window); }
            if (!g_window || !g_gl_context) {
                std::fprintf(stderr, "[RT] OpenGL fallback failed: %s\n", SDL_GetError());
                if (g_window) SDL_DestroyWindow(g_window);
                SDL_Quit();
                return 1;
            }
            use_vk = false;
#ifdef PSP_GLES
            psp_gl_table_use_gles();   // the GL calls go to the phone's OpenGL ES again
#endif
#endif
        }
    }
    if (!use_vk)
#endif
#ifdef PSP_GLES
    if (false) {   // libGLESv3 exports the ES 3.2 entry points directly
#else
    if (!gladLoadGL((GLADloadfunc)SDL_GL_GetProcAddress)) {
#endif
        std::fprintf(stderr, "[RT] gladLoadGL failed\n");
        SDL_GL_DeleteContext(g_gl_context);
        SDL_DestroyWindow(g_window);
        SDL_Quit();
        return 1;
    }

    gl_stats_install();   // PSPRECOMP_GL_STATS=1 call counters (psp_gl_stats.cpp)

    // Vertical sync is a setting (off by default on desktops): the guest's vblank is simulated (hle display), so
    // without it the swap never waits; with it the swap waits for the display, which on a VRR display follows the game.
    if (!use_vk) psp_vsync_apply_gl();

    // 6. Print GL info for diagnostics
    std::fprintf(stderr, "[RT] GL: %s\n",
        glGetString(GL_VERSION));
    std::fprintf(stderr, "[RT] GL renderer: %s (%s)\n",
        glGetString(GL_RENDERER), glGetString(GL_VENDOR));
    if (!use_vk) psp_report::note_gpu(reinterpret_cast<const char*>(glGetString(GL_VERSION)), reinterpret_cast<const char*>(glGetString(GL_RENDERER)), reinterpret_cast<const char*>(glGetString(GL_VENDOR)));
    if (gl_debug && !use_vk) gl_debug_install();

    psp_startup_mark("GL / Vulkan ready (self-test done)");
    // 7. Clear to black and swap — show initial frame (not with the start-up splash: it stays until the game's first frame)
#ifndef __ANDROID__
    if (!g_splash_shown)
#endif
    {
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    psp_gl_swap(g_window);
    }

#if defined(PSPRECOMP_HAVE_VKGL)
    if (use_vk) {
        // A shader compiled during play (cache miss outside the warm-up) stalls the draw: say so. Every further compile
        // renews one toast; ge_draw_toast only stores the text, the render thread draws it. PSPRECOMP_SHADER_TOAST=0
        // turns it off.
        const char* e = ENV_HOT("PSPRECOMP_SHADER_TOAST");
        static int toast_ms = 1500;   // PSPRECOMP_SHADER_TOAST=<ms >= 100>: testing, keep the toast up longer
        if (e && std::atoi(e) >= 100) toast_ms = std::atoi(e);
        if (!(e && e[0] == '0'))
            pspvk::set_compile_miss_hook([] {
                static std::atomic<int> n{0};
                if (n.fetch_add(1) == 0) std::fprintf(stderr, "[VKGL] compiling a shader during play (toast shown)\n");
                ge_draw_toast("Compiling shaders...", toast_ms, 10);
            });
    }
    if (use_vk) { vkgl::warmup_shaders(); psp_startup_mark("shader warm-up done"); vkgl::warmup_pipelines(); psp_startup_mark("pipeline warm-up done"); }
    if (use_vk) psp_gpu::note_started();   // through the test picture and the shader / pipeline warm-up: the driver did not fail   // compile the shader pack's missing shaders behind a progress screen (vk/psp_vk_warmup.cpp)
#endif
    if (g_driver_failed_notice && !use_vk) {
        static const char* const msg = g_driver_failed_custom ? "The custom GPU driver drew a wrong picture - using OpenGL instead. The driver is switched off: the next start uses the system driver."
                                                              : "The graphics driver drew a wrong picture - using OpenGL instead. Performance may be lower.";
        std::fprintf(stderr, "[RT] NOTICE: %s\n", msg);
        ge_draw_toast_deferred(msg, 15000, 10);
    } else if (g_vk_fallback_notice && !use_vk) {
        static const char* msg = "Vulkan couldn't start on this device - using OpenGL instead. Performance may be lower.";
        std::fprintf(stderr, "[RT] NOTICE: %s\n", msg);
        ge_draw_toast_deferred(msg, 12000, 10);
    }
    if (!use_vk) psp_vr::no_headset("VR needs Vulkan");
    if (*psp_vr::headset_missing()) {
        static const std::string msg = std::string("VR headset not in use: ") + psp_vr::headset_missing() + ".";
        ge_draw_toast_deferred(msg.c_str(), 12000, 10);
    }
    std::fprintf(stderr, "[RT] SDL/GL initialized (480x272)\n");
    psp_startup_mark("SDL/GL initialised");
    return 0;
}

// Google sign-in (cloud sync): when a sign-in code appears, copy it to the clipboard and open the verification page in
// the browser, so the person only has to paste it. Done on the main thread because SDL's URL opener belongs there. Once
// per code.
static std::atomic<bool> g_signin_clip_failed{false};   // the code could not be put on the clipboard: Settings shows a QR code of the sign-in link instead
bool psp_cloud_signin_clip_failed() { return g_signin_clip_failed.load(); }
static void cloud_signin_assist() {
    static std::chrono::steady_clock::time_point next{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + std::chrono::milliseconds(200);
    static std::string opened_code;
    static bool minimized = false;   // we stepped aside for the browser: come back when the sign-in is over
    const psp_cloud_svc::Status st = psp_cloud_svc::status();
    if (st.state != psp_cloud_svc::Status::SigningIn || st.user_code.empty()) {
        if (st.state != psp_cloud_svc::Status::SigningIn) {
            opened_code.clear(); g_signin_clip_failed = false;
            if (minimized && g_window) {
                minimized = false;
                SDL_RestoreWindow(g_window);
                SDL_RaiseWindow(g_window);
            }
        }
        return;
    }
    if (st.user_code == opened_code) return;
    opened_code = st.user_code;
    {   // PSPRECOMP_TEST_CLIPBOARD_FAIL=1: pretend the copy failed (tests of the QR code screen)
        const bool forced = ENV_HOT("PSPRECOMP_TEST_CLIPBOARD_FAIL") != nullptr;
        const bool failed = forced || SDL_SetClipboardText(st.user_code.c_str()) != 0;
        g_signin_clip_failed = failed;
        if (failed) std::fprintf(stderr, "[CLOUD] cannot copy the code: %s (a QR code of the sign-in link is shown)\n", forced ? "forced by PSPRECOMP_TEST_CLIPBOARD_FAIL" : SDL_GetError());
    }
    if (ENV_HOT("PSPRECOMP_TEST_CLIPBOARD_FAIL")) std::fprintf(stderr, "[CLOUD] test: browser not opened\n");   // (a test never opens a real page)
    else if (SDL_OpenURL(st.verify_url.c_str()) != 0) std::fprintf(stderr, "[CLOUD] cannot open the browser: %s\n", SDL_GetError());
    else std::fprintf(stderr, "[CLOUD] opened %s (code %s copied)\n", st.verify_url.c_str(), st.user_code.c_str());
#ifndef __ANDROID__
    // A fullscreen game window would hide the browser: minimize it until the sign-in finishes (it is restored above).
    // Android opens the browser as its own app on top of the game. The window is also not minimized when the QR code is
    // up: it is on the game's screen, for a phone to scan.
    if (g_window && !g_signin_clip_failed && (SDL_GetWindowFlags(g_window) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP))) {
        SDL_MinimizeWindow(g_window);
        minimized = true;
    }
#endif
}

// ---------------------------------------------------------------------------
// psp_event_loop — main-thread loop: SDL events + render queue + alive check
// ---------------------------------------------------------------------------
static void test_events_pump() {
    struct Ev { int64_t ms; SDL_Event e; };
    static std::vector<Ev> evs;
    static bool loaded = false;
    static size_t next = 0;
    static const auto t0 = std::chrono::steady_clock::now();
    if (!loaded) {
        loaded = true;
        const char* f = ENV_HOT("PSPRECOMP_TEST_SDL_EVENTS");
        std::FILE* fp = f && f[0] ? std::fopen(f, "r") : nullptr;
        char line[256];
        while (fp && std::fgets(line, sizeof line, fp)) {
            long long ms = 0; char kind[16] = "", a[64] = "", b[64] = "", c[64] = "";
            if (std::sscanf(line, "%lld %15s %63s %63s %63s", &ms, kind, a, b, c) < 3) continue;
            Ev ev{ms, {}};
            SDL_zero(ev.e);
            if (!std::strcmp(kind, "quit")) ev.e.type = SDL_QUIT;   // "<ms> quit x": the window close button
            else if (!std::strcmp(kind, "key")) {
                std::string name = a;
                for (char& ch : name) if (ch == '_') ch = ' ';
                const SDL_Keycode k = SDL_GetKeyFromName(name.c_str());
                if (k == SDLK_UNKNOWN) { std::fprintf(stderr, "[TEST] unknown key '%s'\n", name.c_str()); continue; }
                ev.e.type = !std::strcmp(b, "up") ? SDL_KEYUP : SDL_KEYDOWN;
                ev.e.key.keysym.sym = k;
                for (char* ch = c; *ch; ++ch) if (*ch == '_') *ch = ' ';
                ev.e.key.keysym.scancode = c[0] ? SDL_GetScancodeFromName(c) : SDL_GetScancodeFromKey(k);   // a third word: the key's place on a US keyboard
                ev.e.key.state = ev.e.type == SDL_KEYDOWN ? SDL_PRESSED : SDL_RELEASED;
            } else if (!std::strcmp(kind, "mouse")) {
                const int x = std::atoi(a), y = std::atoi(b);
                if (!std::strcmp(c, "move")) { ev.e.type = SDL_MOUSEMOTION; ev.e.motion.x = x; ev.e.motion.y = y; ev.e.motion.xrel = 5; ev.e.motion.yrel = 5; }
                else { ev.e.type = !std::strcmp(c, "up") ? SDL_MOUSEBUTTONUP : SDL_MOUSEBUTTONDOWN; ev.e.button.x = x; ev.e.button.y = y; ev.e.button.button = SDL_BUTTON_LEFT; ev.e.button.state = ev.e.type == SDL_MOUSEBUTTONDOWN ? SDL_PRESSED : SDL_RELEASED; }
            } else if (!std::strncmp(kind, "finger", 6)) {   // "<ms> finger[N] <x> <y> down|up|move": a touch, x y as fractions of the window
                ev.e.type = !std::strcmp(c, "up") ? SDL_FINGERUP : !std::strcmp(c, "move") ? SDL_FINGERMOTION : SDL_FINGERDOWN;
                ev.e.tfinger.fingerId = 1 + std::atoi(kind + 6);
                ev.e.tfinger.x = static_cast<float>(std::atof(a)); ev.e.tfinger.y = static_cast<float>(std::atof(b));
            } else continue;
            evs.push_back(ev);
        }
        if (fp) std::fclose(fp);
        if (!evs.empty()) std::fprintf(stderr, "[TEST] %zu scripted SDL events\n", evs.size());
    }
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    while (next < evs.size() && evs[next].ms <= now) { std::fprintf(stderr, "[TEST] scripted event %zu at %lld ms (type 0x%x)\n", next, (long long)now, evs[next].e.type); SDL_PushEvent(&evs[next].e); ++next; }
}

// Controls > Mouse Camera: during a fight (no menu, window focused) the pointer is captured and turns the camera: the game
// module takes the distance once per camera update (psp_ctrl_take_mouse_look; PSPRECOMP_MOUSE_CAMERA_SENS, default 1.0).
// Released on a menu or on leaving the fight.
static void mouse_camera_tick() {
    static const bool rig = [] { const char* f = ENV_HOT("PSPRECOMP_TEST_SDL_EVENTS"); return f && f[0]; }();   // scripted events: the real pointer is left alone
    const bool want = g_mouse_cam.load(std::memory_order_relaxed) && g_fight_cam.load(std::memory_order_relaxed) && !psp_settings_menu_open() &&
                      (rig || SDL_GetKeyboardFocus() != nullptr) && !psp_sddialog::osk_active();
    if (want == g_mouse_captured.load(std::memory_order_relaxed)) return;
    if (!rig) SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE);
    g_look_x = 0; g_look_y = 0;
    g_mouse_captured = want;
    std::fprintf(stderr, "[INPUT] mouse camera %s\n", want ? "captures the mouse" : "released the mouse");
}

// How long the main loop may idle. Work from the game and (Windows) window events end the wait at once; the time limit
// is for what has to be polled: controllers, vibration steps, requests from other threads.
static std::chrono::steady_clock::time_point idle_until() {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (psp_settings_menu_open()) {   // it says when it draws next; a controller must still be read in time for a press
#ifdef _WIN32
        const int most = g_pads.empty() ? 16 : 4;
#else
        const int most = g_pads.empty() ? 8 : 4;   // (window events do not end the wait here)
#endif
        return now + milliseconds(std::clamp(psp_settings_due_ms(), 1, most));
    }
    auto t = now + milliseconds(4);
    const auto input = psp_next_input_time() - microseconds(800);   // read the controllers just before the game's frame does
    if (input > now && input < t) t = input;
    if (psp_fg_stats().active) t = std::min(t, now + milliseconds(1));   // generated frames are queued from the loop (psp_fg_poll)
    return std::min(t, psp_replay_next());
}

// The part of a round that draws: the game's lists, the pictures between its frames, the settings menu.
static void draw_round(uint8_t* rdram) {
    static bool busy = false;
    if (busy) return;   // (a window message handled while something in here waits)
    busy = true;
    // 2. Drain render queue: execute pending GL work from game threads
    render_queue_process();
    psp_replay_run(false);   // the pictures between the game's frames (psp_replay.h)

    // 2a. Liveness net: present the front buffer if lists were processed but no real page-flip arrived recently. No-op
    //     when a flip just presented (not dirty / within budget).
    ge_draw_present_if_stale(rdram);
    ge_draw_splash_tick();

    // 2b. Service any pending debug-socket screenshot request here on the main (GL) thread; the socket thread never
    //     touches GL.
    ge_draw_service_screenshot_request();

    // 2c. Settings menu: input repeat, drawing and presenting while the game is paused.
    psp_settings_tick();
    if (psp_settings_take_gate_dirty()) publish_input();   // the menu opened / closed from the tick: gate (or release) the game's input
    busy = false;
}

static uint8_t* g_loop_rdram = nullptr;
// A round while Windows holds the main thread (psp_window_hold.h). Only the controllers are read: taking window messages
// here would take them away from the loop that waits for the mouse button.
static void held_round(std::chrono::steady_clock::time_point end) {
    if (!g_loop_rdram || g_should_exit.load()) { psp_sleep_until(end); return; }
    SDL_GameControllerUpdate();
    SDL_Event ev;
    while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERBUTTONUP) > 0) handle_sdl_event(ev);
    psp_rumble_pump();
    draw_round(g_loop_rdram);
    render_queue_wait_for_work(std::min(end, idle_until()));
}

void psp_event_loop(uint8_t* rdram) {
    g_loop_rdram = rdram;
    psp_window_hold_install(g_window, held_round);
    struct QuitMark { ~QuitMark() { psp_crash::mark_clean_exit(); } } quit_mark;   // any way out of the loop = orderly quit (in-game Quit, settings, window, signal)
    while (!g_should_exit.load()) {
        // 1. Pump SDL events (window close, keyboard input)
        test_vpads_tick();
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            handle_sdl_event(ev);
        }
        { static int seen = 0; const int n = g_local_n.load(std::memory_order_relaxed);   // local players on / off: the pads change hands, nothing stays held
          if (g_join_assigned.load(std::memory_order_relaxed)) publish_input();
          join_publish();   // (controllers that come and go)
          if (n != seen) { seen = n; seats_sync(); g_lx_raw = g_ly_raw = g_rx_raw = g_ry_raw = 0; recompute_pad(); publish_input(); prompts_update(); } }
        if (!g_pads_known) { g_pads_known = true; prompts_update(); }   // the pads connected at start are open now
        psp_rumble_pump();   // controller vibration asked for by the game (psp_rumble.h)
        mouse_camera_tick();

        {   // 1a. Debug camera: fly from the held sticks / triggers / keys
            static auto last = std::chrono::steady_clock::now();
            const auto now = std::chrono::steady_clock::now();
            const double dt = std::chrono::duration<double>(now - last).count(); last = now;
            if (psp_debug_cam_active()) {
                int16_t lt = 0, rt = 0;
                for (auto& [id, ps] : g_pstate) if (pad_allowed(id)) { lt = std::max(lt, ps.lt); rt = std::max(rt, ps.rt); }
                psp_debug_cam_tick(dt, g_lx_raw, g_ly_raw, g_rx_raw, g_ry_raw, lt, rt);
            }
        }
        // 1b. Test rigs: PSPRECOMP_TEST_SDL_EVENTS=<file> pushes keyboard / mouse events at set times (lines: "<ms since start> key <SDL key name> down|up",
        //     with a fourth word for the key's place on a US keyboard, "<ms> mouse <x> <y> down|up|move" in window pixels); the video driver of a headless run (offscreen) has no keyboard or mouse of its own.
        test_events_pump();

        // 2. Everything that draws
        draw_round(rdram);
        osk_tick();
        cloud_signin_assist();

        // 3. Check if any game threads are still alive
        if (g_alive_threads.load() == 0) {
            std::fprintf(stderr,
                "[RT] All game threads finished — lingering 3s to flush render\n");
            auto linger_end = std::chrono::steady_clock::now()
                              + std::chrono::seconds(3);
            while (std::chrono::steady_clock::now() < linger_end
                   && !g_should_exit.load()) {
                SDL_Event ev;
                while (SDL_PollEvent(&ev)) {
                    handle_sdl_event(ev);
                }
                render_queue_process();
                ge_draw_present_if_stale(rdram);
                ge_draw_service_screenshot_request();
                SDL_Delay(16);  // ~60fps drain rate
            }
            break;
        }

        // 4. Idle until there is something to do.
        psp_fg_poll();
        render_queue_wait_for_work(idle_until());
    }

    // Final drain to unblock any game thread blocked in render_queue_post
    render_queue_process();
}

// ---------------------------------------------------------------------------
// Signal handling — SIGTERM / SIGINT set g_should_exit
// ---------------------------------------------------------------------------
static void signal_handler(int sig) {
    (void)sig;
    psp_crash::mark_clean_exit();   // unlink only (async-signal-safe); Steam may SIGKILL us a few seconds after this
    g_should_exit.store(true);
}

void psp_install_signal_handlers() {
#ifdef _WIN32
    std::signal(SIGTERM, signal_handler);   // Ctrl+C / console close
    std::signal(SIGINT, signal_handler);
#else
    struct sigaction sa{};
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr);
#endif
}

// ---------------------------------------------------------------------------
// psp_runtime_shutdown — clean shutdown: threads, render queue, SDL/GL
// ---------------------------------------------------------------------------
SDL_Window* psp_get_sdl_window() {
    return g_window;
}

void psp_runtime_shutdown() {
    const auto t0 = std::chrono::steady_clock::now();
    auto step = [&](const char* w) { std::fprintf(stderr, "[SHUTDOWN]   runtime: %-16s +%lld ms\n", w, (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()); };
    // 1. Ensure exit flag is set (in case called without signal)
    g_should_exit.store(true);

    // 2. Shutdown scheduler — wake all threads, join with timeout
    psp_scheduler_shutdown(); step("scheduler");

    // 3. Final render queue drain
    render_queue_process(); step("render drain");

    // 4. Destroy GL context
#if defined(PSPRECOMP_HAVE_VKGL)
    vkgl::shutdown();
#endif
    if (g_gl_context) {
        SDL_GL_DeleteContext(g_gl_context);
        g_gl_context = nullptr;
    }

    step("gl context");
#ifdef __ANDROID__
    if (psp_vr::headset_wanted()) return;   // the session is over and the app no longer in front: SDL_Quit never came back on the Quest 3 (the process ends right after this)
#endif
    // 5. Destroy SDL window
    if (g_window) {
        SDL_DestroyWindow(g_window);
        g_window = nullptr;
    }

    // 5b. Close controllers
    for (auto& kv : g_pads) SDL_GameControllerClose(kv.second);
    g_pads.clear();

    step("window/pads");
    // 6. Quit SDL
    SDL_Quit(); step("SDL_Quit");

    std::fprintf(stderr, "[RT] Shutdown complete\n");
}

void psp_input_set_prompt_setting(int setting) { g_prompt_setting = setting < -1 || setting > PSP_PROMPT_KEYBOARD ? -1 : setting; prompts_update(); }
int psp_input_prompt_setting() { return g_prompt_setting; }
PspPrompts psp_input_prompts() { std::lock_guard<std::mutex> lk(g_prompt_mu); return g_prompts; }
uint32_t psp_input_prompts_rev() { return g_prompts_rev.load(std::memory_order_acquire); }
PspPrompts psp_input_menu_prompts() { std::lock_guard<std::mutex> lk(g_prompt_mu); return g_menu_prompts; }
int psp_input_device() {
    if (g_last_device == 2) return g_last_pad == PSP_TOUCH_PAD_ID ? 2 : 0;
    if (g_last_device == 1) return 1;
    for (const auto& pr : g_pads) if (pad_allowed(pr.first)) return 0;
    return psp_touch_enabled() ? 2 : 1;
}

void psp_input_set_lr_triggers(bool on) { g_lr_triggers = on; update_triggers(); prompts_update(); publish_input(); }
void psp_input_remap_changed() { recompute_pad(); publish_input(); prompts_update(); }   // a layout or the keyboard map changed (the remap screens)
bool psp_input_lr_triggers() { return g_lr_triggers; }
std::vector<std::pair<std::string, std::string>> psp_input_pads() {
    std::vector<std::pair<std::string, std::string>> v;
    for (auto& pr : g_pads) {
        if (g_hidden.count(pr.first)) continue;
        const std::string g = pad_guid(pr.second);
        bool dup = false;
        for (auto& e : v) dup |= e.first == g;
        if (!dup) v.emplace_back(g, SDL_GameControllerName(pr.second) ? SDL_GameControllerName(pr.second) : "Controller");
    }
    return v;
}
void psp_input_set_p1_controller(const std::string& choice) {
    g_p1_pad = choice == "any" ? "" : choice;
    seats_sync();
    g_lx_raw = g_ly_raw = g_rx_raw = g_ry_raw = 0;   // nothing stays held from a pad that no longer counts
    recompute_pad();
    publish_input();
    prompts_update();
}
std::string psp_input_p1_controller() { return g_p1_pad; }
std::string psp_input_pad_guid(int id) { auto it = g_pads.find(SDL_JoystickID(id)); return it == g_pads.end() ? std::string() : pad_guid(it->second); }
int psp_input_extra_input(int id, int raw) {
    const auto it = g_pstate.find(SDL_JoystickID(id));
    return it == g_pstate.end() || raw < 0 || raw >= padmap::N_EXTRA || ((it->second.raw_mapped >> raw) & 1u) ? -1 : padmap::I_X0 + raw;
}
PspPadSubject psp_input_layout_pad() {
    PspPadSubject r;
    SDL_GameController* gc = test_p1_pad();
    if (!gc) return r;
    bool numbered = false;
    r.present = true;
    r.style = pad_prompt_style(gc, &numbered);
    r.deck = numbered && r.style == PSP_PROMPT_XBOX;
    r.sdl_type = SDL_GameControllerGetType(gc);
    r.guid = pad_guid(gc);
    const padmap::PadInfo pi = padmap::describe_pad(gc, -1);
    r.name = pi.name; r.type = pi.type; r.steam_virtual = pi.steam_virtual; r.generic = pi.generic;
    char b[160];
    std::snprintf(b, sizeof b, "%04x:%04x, %s%s", pi.vid, pi.pid, pi.generic ? "generic layout (SDL had no mapping)" : pi.has_mapping ? "SDL mapping" : "no mapping", pi.steam_virtual ? ", Steam Input" : "");
    r.ids = b;
    return r;
}

