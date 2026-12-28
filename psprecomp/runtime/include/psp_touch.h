// On-screen touch controls (Android by default; PSPRECOMP_TOUCH=on|off|auto, settings.ini "touch").
//
// Fingers are turned into synthetic SDL game-controller events (button / left-stick axis, marked with
// PSP_TOUCH_PAD_ID), so everything that listens to a pad works with touch unchanged. The controls are translucent
// shapes drawn over the finished frame (psp_touch_draw, GL thread). The right (camera) stick floats on the right half
// of the screen; a floating left stick uses the left half. Auto mode: hidden until the first touch, hidden again on a
// real pad button.
#pragma once
#include <SDL.h>
#include <cstdint>

constexpr SDL_JoystickID PSP_TOUCH_PAD_ID = -77;   // `which` of the synthetic controller events

bool psp_touch_enabled();                     // false = no controls and touch events are ignored
void psp_touch_event(const SDL_Event& ev);    // finger events; also notes real pad activity (auto-hide). Main thread.
void psp_touch_draw(int w, int h);            // draw over the bound default framebuffer (GL thread, after the frame)
bool psp_touch_editing();                     // the layout editor is open (it takes all touches)
void psp_touch_edit_begin();                  // open the layout editor (Settings > System > Edit Touch Controls)
int psp_touch_mode();                         // 0 auto, 1 on, 2 off
void psp_touch_set_mode(int m);               // runtime change (settings menu)
// A tall window (width at most about 1.15 x the height, e.g. a folding phone's inner screen) with the controls enabled: the displayed
// buffers grow taller so the picture fills the window (g_tall_px in psp_ge_draw.cpp; the PSP's 480x272 picture is at the top in menus,
// in the middle in battle), and the controls use their own layout along the top and bottom edges (saved separately, touch_layout_tall.txt).
// w, h: the drawable size.
bool psp_touch_tall_layout(int w, int h);
// On a tall window: the height (pixels) of the controls' bottom row; the picture is kept above it. 0 on other windows.
int psp_touch_tall_bottom(int w, int h);
// Settings > Display > Tall Screen: whether a tall window gets the treatment above (default on; settings.ini
// tall_screen, PSPRECOMP_TALL_SCREEN). psp_touch_tall_window: the window has that shape (the setting is shown only
// then).
bool psp_touch_tall_window(int w, int h);
bool psp_touch_tall_enabled();
void psp_touch_set_tall_enabled(bool on);
// Settings > Controls > D-Pad in Battle (default off: the d-pad is hidden while a fight runs).
bool psp_touch_dpad_battle();
void psp_touch_set_dpad_battle(bool on);
// On a tall window: how far (pixels) the HUD's icons in the top corners keep from the edge: more with a control there. 0 on other windows.
int psp_touch_tall_top(int w, int h);
// Normal window with the controls shown: the lowest pixel row (from the window top) of the controls over the top-centre; 0 = none.
int psp_touch_top_clear(int w, int h);

// Battle buttons: built-in controls (two-button moves and the lock-on), drawn only in a battle, greyed while the game
// says they cannot be used. No fade: a touch presses as soon as the button is usable.
enum PspTouchMove { PSP_TOUCH_DODGE, PSP_TOUCH_DASH, PSP_TOUCH_ASSIST_BRV, PSP_TOUCH_ASSIST_HP, PSP_TOUCH_EX,
                    PSP_TOUCH_LOCK_LEFT, PSP_TOUCH_LOCK_RIGHT, PSP_TOUCH_LOCK_NEAREST, PSP_TOUCH_MOVES };
// Set by the game module each frame (any thread). battle: the player is in a fight he controls; usable: bit n = button n
// can be used now; ex_move: the EX button does the EX Mode attack. Never called: the buttons stay hidden.
// one_target: there is only one opponent, so one lock-on button is shown and it presses L.
void psp_touch_set_moves(bool battle, uint32_t usable, bool ex_move, bool one_target);

// Game windows that take taps (their rows). The game gives the rows it draws each frame, x0 y0 x1 y1 in the PSP's
// 480x272 picture (they lapse when it stops); the presenter gives that picture's place in the window (pixels, top left).
void psp_touch_set_rows(const float* rects, const int* ids, int n);
void psp_touch_set_picture(float x, float y, float w, float h);
int psp_touch_take_tap(int lo, int hi);   // a row id in [lo, hi) tapped since it was last taken, else -1
int psp_touch_row_held(int lo, int hi);   // the row id in [lo, hi) under a finger (or tapped within 150 ms), else -1

// Layout editor: every control can be dragged, resized, faded and hidden; "Add combo" creates a button that presses
// several PSP buttons at once (e.g. L+R), optionally toggle-hold. Saved next to settings.ini in touch_layout.txt (one
// line per control, positions as fractions of the window).
