#pragma once
#include <cstdint>
#include <string>
#include <vector>

/// SDL2+GL initialization: creates window, GL context, loads GLAD.
/// Must be called from main thread before any GL calls.
/// Returns 0 on success, non-zero on failure.
int psp_runtime_init_sdl();

/// Main event loop: processes SDL events, drains render queue, checks alive
/// threads. Blocks until g_should_exit is true or all game threads exit.
void psp_event_loop(uint8_t* rdram);

/// Install SIGTERM/SIGINT signal handlers that set g_should_exit.
void psp_install_signal_handlers();
// Google sign-in: true while the sign-in code could not be copied to the clipboard (Settings then shows a QR code of the link).
bool psp_cloud_signin_clip_failed();

/// Full shutdown: drain render queue, join threads, destroy SDL window/GL
/// context.
void psp_runtime_shutdown();

// Forward declare SDL_Window to avoid SDL.h in header
struct SDL_Window;

/// Get the SDL window pointer (for FBO blit and swap).
SDL_Window* psp_get_sdl_window();

// Window title (default "PSPrecomp Runtime"); may be called before or after the window exists.
void psp_set_window_title(const char* title);
const char* psp_window_title();
// A game module gives its window an icon: w x h RGBA8 pixels (copied). Applied now if the window exists, else when it is created.
void psp_set_window_icon(const unsigned char* rgba, int w, int h);
// The start-up splash picture (backdrop, game icon, LOADING...) as RGBA8 pixels, W x H, top row first; false when too small.
bool psp_splash_rgba(int W, int H, std::vector<uint32_t>* out, bool icon_alpha = false);   // icon_alpha: the alpha channel holds the icon's coverage instead of 255
void psp_set_splash_art(const unsigned char* icon_rgba, int iw, int ih, const unsigned char* text_a, int tw, int th);   // game module: large splash artwork (pointers must stay valid)

/// Test Controls (Settings > Controls): one player's input as the game would read it. Main thread. Player 0: keyboard,
/// the allowed controllers, touch and debug socket, updated even while the settings menu hides input from the game.
/// Player 1: placeholder for split screen (second controller).
///
/// Buttons are PSP SceCtrl bits (Select 1, Start 8, Up 0x10, Right 0x20, Down 0x40, Left 0x80, L 0x100, R 0x200,
/// Triangle 0x1000, Circle 0x2000, Cross 0x4000, Square 0x8000); lx / ly 0..255, 128 = centre.
struct PspInputSample {
    uint32_t buttons = 0;
    uint8_t lx = 128, ly = 128;
    bool present = false;       // false: no device for this player
    std::string name;           // what feeds this player
    // The physical controller behind the player (SDL game controller), raw, before the game's mapping. Keyboard-only / touch: pad = false.
    bool pad = false;
    int16_t rx = 0, ry = 0;     // right stick, -32768..32767
    int16_t lraw_x = 0, lraw_y = 0;   // left stick raw
    int16_t lt = 0, rt = 0;     // analogue triggers 0..32767
    uint32_t pad_buttons = 0;   // bit i = SDL_CONTROLLER_BUTTON i (SDL_GameControllerButton) is down
    std::string pad_l2_map, pad_r2_map;       // what each trigger does in the game: PSP button names ("L", "R + Cross"), "" = nothing
    std::string pad_rstick_map;               // what the right stick does ("" = nothing)
    std::vector<std::string> pad_map;         // [SDL_GameControllerButton] what that button does in the game ("" = nothing)
};
// Local players (split screen): while n > 1, player 1 (index 0) keeps the normal input path and each further player has a controller of
// their own. With a controller for everybody the first one is player 1's; with one fewer, player 1 plays on the keyboard and the
// controllers go to players 2.. in connection order. 0 / 1: off, every controller is player 1's again. Any thread.
void psp_input_set_local_players(int n);
// Player p (1..3): PSP buttons and left stick (x | y << 8, 128 = centre) as of now. false = no controller for that player.
bool psp_input_local_pad(int p, uint32_t* buttons, uint32_t* analog);
// Joining (the lobby's LOCAL PLAYERS screen): while the watch is on, every controller and the keyboard are listed by themselves, whoever they
// belong to. `pressed` = PSP buttons that went down since the last poll (the left stick counts as the D-pad). Any thread.
struct PspJoinDevice { int id = -1; std::string name, guid, serial; uint32_t down = 0, pressed = 0; };   // id PSP_JOIN_KEYBOARD: the keyboard
constexpr int PSP_JOIN_KEYBOARD = -2;
void psp_input_join_watch(bool on);
std::vector<PspJoinDevice> psp_input_join_poll();
void psp_input_local_assign(const std::vector<PspJoinDevice>& players);   // player 1, 2, .. have these from now on; none = automatic (see above)
// Bit p: local player p (0..3) has no controller at the moment. Bit 8: a controller is connected that belongs to nobody.
uint32_t psp_input_local_missing();
void psp_input_local_inject(int p, uint32_t buttons, uint32_t analog, int ms);   // test aid (debug socket P)
int psp_input_sample_players();
bool psp_input_sample(int player, PspInputSample* out);
