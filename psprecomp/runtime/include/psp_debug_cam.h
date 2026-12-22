#pragma once
// Debug camera: the game stops and a user-flown camera replaces every view matrix sent to the GE, relative to the
// game's camera; the game reads a neutral pad. F5 or SELECT + R3 toggles (socket "DCAM [0|1]"). Left stick / WASD move,
// R / L or E / Q up and down, right stick / arrows look.
//
// Shift x4 and Ctrl x0.25 speed; R3 / Backspace reset; Space / START let the game run or stop it again (the camera
// stays relative to the game's).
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
