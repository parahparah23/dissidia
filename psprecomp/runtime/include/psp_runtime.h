#pragma once
#include <string>
#include <utility>
#include <vector>
#include <atomic>
#include <thread>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

/// Global shutdown flag — all threads and the event loop check this.
/// Set by signal handler (SIGTERM/SIGINT) or when all game threads exit.
extern std::atomic<bool> g_should_exit;

/// Count of alive game threads — event loop uses this to detect quiescence.
extern std::atomic<int> g_alive_threads;

/// Main thread ID — set once in main() before any GL init.
/// Used by GL_THREAD_CHECK to assert GL calls happen on the main thread.
extern std::thread::id g_main_thread_id;

/// Host input: PSP button mask driven by SDL keyboard events
/// (set/cleared in psp_event_loop.cpp; ORed in by the sceCtrl HLE).
extern std::atomic<uint32_t> g_host_buttons;
// Packed host analogue stick: lx | (ly << 8), 128 = centre (default 0x8080).
extern std::atomic<uint32_t> g_host_analog;

/// Scripted pad (test driver, games/dissidia/runtime/framerate.cpp): while on, the sceCtrl HLE reports exactly this state
/// (buttons, packed lx | ly << 8) and ignores the keyboard, pad and debug-socket input. psp_ctrl_last_sample gives the state
/// the game was last handed (for recording a play session).
void psp_ctrl_set_script(bool on, uint32_t buttons, uint32_t analog);
void psp_ctrl_last_sample(uint32_t* buttons, uint32_t* analog);
/// The pad as a sceCtrl read would give it right now (buttons, analog x | y << 8), without a guest read: for a game module that
/// needs this machine's input at a moment of its own choosing (an online battle's pad exchange).
void psp_ctrl_sample_now(uint32_t* buttons, uint32_t* analog);
/// A game module can reshape the button state the game is handed (after keyboard / pad / script input): called for
/// every pad poll with the PSP button mask, returns the mask to give the game, on the polling (game) thread. nullptr
/// removes it.
void psp_ctrl_set_filter(uint32_t (*filter)(uint32_t buttons));
/// Button chord window (Settings > Controls > Button Chord Window, PSPRECOMP_CHORD_MS, default 40): a face button
/// pressed with no L / R held is held back this many ms; if L or R comes down meanwhile both reach the game in one read
/// (R + Cross dodge, not Cross). The gate, when set, says whether it applies now (the game module: in battle only).
void psp_ctrl_set_chord_ms(int ms);
int psp_ctrl_chord_ms();
void psp_ctrl_set_chord_gate(bool (*gate)());

/// Debug-socket injected button mask + expiry (steady_clock milliseconds).
/// Set by the `B <hexmask> <ms>` debug-socket command; the sceCtrl HLE ORs
/// the mask in only while now < deadline (one-shot timed overlay).
extern std::atomic<uint32_t> g_injected_buttons;
extern std::atomic<int64_t>  g_injected_buttons_deadline_ms;
/// The injected buttons for the game's own pad read. A press counts from the first read that sees it (a slow machine
/// draws 3 frames a second, and a 120 ms press fell between two reads); PSPRECOMP_TEST_PRESS_OLD=1: from the command.
uint32_t psp_injected_buttons_read(int64_t now_ms);
/// `A <x> <y> <ms>` injected analogue stick (packed lx | ly<<8) + expiry.
extern std::atomic<uint32_t> g_injected_analog;
extern std::atomic<int64_t>  g_injected_analog_deadline_ms;
/// Right stick (a PSP has none): host pad value packed rx | (ry << 8), 128 = centre,
/// and the `A2 <x> <y> <ms>` injected override + expiry.
extern std::atomic<uint32_t> g_host_ranalog;
extern std::atomic<uint32_t> g_injected_ranalog;
extern std::atomic<int64_t>  g_injected_ranalog_deadline_ms;
/// Right stick as a normalised vector: x right+, y UP+ (both -1..1, radial dead
/// zone removed and rescaled). Returns true when outside the dead zone.
bool psp_ctrl_right_stick(float* x, float* y);
/// How far the mouse went since the last call, in its own steps (x right+, y down+), while the mouse camera has captured it;
/// false when it has not.
bool psp_ctrl_take_mouse_look(float* x, float* y);
/// True once per camera re-center request (R3 on a pad, or the C key); false otherwise.
bool psp_ctrl_take_camera_recenter();
/// A game module says whether a fight with a free camera is up (Dissidia: the battle overlay). While it is:
/// keys bound to the D-pad only steer (the left stick), they do not press the D-pad (the camera), and with
/// Controls > Mouse Camera on, mouse movement is the right stick (the pointer is captured).
void psp_ctrl_set_fight_camera(bool on);
void psp_ctrl_set_select_faces_used(uint32_t buttons);   // PSP face buttons the game reads together with SELECT right now: the pad's SELECT + X makes no mark (psp_mark.h) if its X sends one
bool psp_ctrl_mouse_camera();          // Controls > Mouse Camera (saved mouse_camera, PSPRECOMP_MOUSE_CAMERA=1)
void psp_ctrl_set_mouse_camera(bool on);
/// A game module pushes this deadline forward while it consumes the right stick itself
/// (analogue camera); until it expires the sceCtrl HLE does not turn the stick into D-pad bits.
extern std::atomic<int64_t> g_rstick_consumed_until_ms;   // steady_clock ms

/// [#35] LOOKUP_MISS counters for the debug socket I command
/// (implemented in psp_dispatch.cpp; relaxed-atomic, any thread).
void psp_dispatch_get_miss_stats(uint32_t* unique_addrs,
                                 uint64_t* total_calls);

/// [#35] Recent dispatched-function ring (cross-thread copy of the
/// PC-TRACE ring in psp_dispatch.cpp), oldest first. Returns count.
int psp_dispatch_get_recent_funcs(uint32_t* out, int max);

/// Debug-only GL thread safety check.
/// In debug builds: aborts if current thread is not the main thread.
/// In release builds: no-op.
#ifndef NDEBUG
#define GL_THREAD_CHECK() do { \
    if (std::this_thread::get_id() != g_main_thread_id) { \
        std::fprintf(stderr, \
            "FATAL: GL call from non-main thread at %s:%d\n", \
            __FILE__, __LINE__); \
        std::abort(); \
    } \
} while(0)
#else
#define GL_THREAD_CHECK() ((void)0)
#endif

/// Initialize SDL2 window and OpenGL 3.3 core context.
/// Must be called from main thread. Returns 0 on success.
/// Implemented in Plan 04.
int psp_runtime_init_sdl();

/// Clean shutdown: signal threads, drain render queue, join threads.
/// Implemented in Plan 05.
void psp_runtime_shutdown();

/// Install signal handlers for SIGTERM and SIGINT that set g_should_exit.
/// Implemented in Plan 05.
void psp_install_signal_handlers();

// ---- Button prompts: what the game's button symbols should look like (games/<id>/runtime redraws them) ----
enum PspPromptStyle { PSP_PROMPT_PSP = 0, PSP_PROMPT_XBOX = 1, PSP_PROMPT_PLAYSTATION = 2, PSP_PROMPT_NINTENDO = 3, PSP_PROMPT_KEYBOARD = 4 };
enum PspPromptButton { PSP_BTN_CROSS, PSP_BTN_CIRCLE, PSP_BTN_SQUARE, PSP_BTN_TRIANGLE, PSP_BTN_L, PSP_BTN_R, PSP_BTN_START, PSP_BTN_SELECT, PSP_BTN_COUNT };
/// Where the pad button (or key) is that presses a PSP button: one of the four face buttons by its place (its letter or shape follows from
/// place and style), the pad's own Start or Select, a direction (D-pad or arrow key), or any other button or key, which only has a name.
enum PspPromptPos { PSP_POS_NONE = -1 /* nothing presses it */, PSP_POS_SOUTH = 0, PSP_POS_EAST, PSP_POS_WEST, PSP_POS_NORTH, PSP_POS_START, PSP_POS_SELECT,
                    PSP_POS_UP, PSP_POS_RIGHT, PSP_POS_DOWN, PSP_POS_LEFT, PSP_POS_NAMED };
struct PspPromptLabel {
    int8_t pos;                               // PspPromptPos
    char name[23];                            // as the pad or the key is printed, short (UTF-8): "A", "Cross", "RB", "OPTIONS", "SPACE"; "" with PSP_POS_NONE
};
struct PspPrompts {
    int style;                                // PspPromptStyle
    PspPromptLabel button[PSP_BTN_COUNT];     // what presses each PSP button (PspPromptButton) in the current layout
};
/// The setting: -1 Automatic (the device player 1 used last), else a PspPromptStyle.
void psp_input_set_prompt_setting(int setting);
int psp_input_prompt_setting();
/// What to draw now (thread-safe; any thread).
PspPrompts psp_input_prompts();
/// Counts the changes of it: a picture with prompts in it is drawn again when this has moved.
uint32_t psp_input_prompts_rev();
/// The same for the settings menu, which reads the pad itself, not through the layout: `button` holds the pad's own buttons, named by the PSP button
/// in their place (Cross: SDL's A, L: the left shoulder, Start: Start). Never the keyboard's keys.
PspPrompts psp_input_menu_prompts();
/// What player 1 uses, for a menu that comes up on its own: 0 a controller, 1 the keyboard, 2 the on-screen touch controls. Main thread.
int psp_input_device();
/// Controls > L / R Buttons: false shoulders (LB / RB press L / R, as the triggers do unless PSPRECOMP_PAD_L2 / R2 say otherwise),
/// true triggers (LT / RT press L / R, the shoulders nothing; the prompts name the triggers).
void psp_input_set_lr_triggers(bool on);
bool psp_input_lr_triggers();
/// The remap screens changed a controller layout or the keyboard map (psp_padmap.h): recompute what the pads and keys hold.
void psp_input_remap_changed();
/// The controller Settings > Controls > Controller Layout edits: the one Player 1 uses (the one used last, else the first allowed).
struct PspPadSubject {
    bool present = false, deck = false, generic = false, steam_virtual = false;
    int style = 1;                        // PspPromptStyle of the physical pad (names of its buttons)
    int sdl_type = 0;                     // SDL_GameControllerType
    std::string guid, name, type, ids;    // ids: "vid:pid, mapping source" for the info line
};
PspPadSubject psp_input_layout_pad();
/// GUID of the controller with this SDL instance id ("" for the on-screen touch controls and unknown ids).
std::string psp_input_pad_guid(int instance_id);
int psp_input_extra_input(int instance_id, int raw_button);   // the padmap input of a joystick button the mapping leaves unused, -1 = the mapping uses it
/// Connected controllers (GUID, name) and Controls > Player 1 Controller: "" (or "any") every controller, "keyboard" keyboard only,
/// else one controller's GUID; the others are ignored.
std::vector<std::pair<std::string, std::string>> psp_input_pads();
void psp_input_set_p1_controller(const std::string& choice);
std::string psp_input_p1_controller();

