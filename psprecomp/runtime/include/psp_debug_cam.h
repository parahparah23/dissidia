#pragma once
// Debug camera (inspection mode): the game stops (the game module freezes its own clock while this is on) and the picture is
// seen from a camera the user flies, so details of a model (hands, weapons, hair) can be looked at in any moment, an EX Burst
// or a cut scene included. Works below the game: every view matrix the game uploads to the GE is replaced by the user's camera,
// placed relative to the game's own camera of that moment. The game reads a neutral pad while it is on.
//   F5 (keyboard) or SELECT + R3 (controller): on / off. Debug socket: "DCAM" (toggle), "DCAM 0" / "DCAM 1".
//   Move: left stick / WASD; up and down: R / L triggers or E / Q; look: right stick / arrow keys (or the mouse with
//   the right button held); speed: Shift x4, Ctrl x0.25; reset to the game's camera: R3 / Backspace;
//   Space / START: let the game run (the camera stays where it is relative to the game's camera) or stop it again.
#include <cstdint>

bool psp_debug_cam_active();             // on (the input is the camera's, the view is replaced)
bool psp_debug_cam_frozen();             // on and the game is held (the game module gives it a time step of 0)
void psp_debug_cam_set(bool on);
void psp_debug_cam_toggle();
// main thread, every loop: moves the camera from the held input. sticks / triggers in SDL range; keys from SDL_GetKeyboardState
void psp_debug_cam_tick(double dt, int16_t lx, int16_t ly, int16_t rx, int16_t ry, int16_t lt, int16_t rt);
void psp_debug_cam_reset();
void psp_debug_cam_toggle_freeze();
void psp_debug_cam_pose(double yaw_deg, double pitch_deg, double x, double y, double z);   // scripted shots (debug socket DCAM POSE)
void psp_debug_cam_look(const double eye[3], const double target[3], double zoom = 1.0);   // scripted shots in world space (debug socket DCAM LOOK): a plain look-at until the next pose / reset; zoom > 1 narrows the view (eye x / y scaled, depth kept: a close-up without the near plane cutting the model)
// GE thread: a completed view matrix upload (4x3 column-major) -> replaced in place while on
void psp_debug_cam_view(float view[12]);
