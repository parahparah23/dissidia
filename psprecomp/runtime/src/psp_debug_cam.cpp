// Debug camera: see psp_debug_cam.h.
//
// The game's view matrix V (4x3 column-major, world -> eye) is replaced by V' = R^T [V3 | Vt - p]: the user's camera sits at p
// in the game camera's own eye space and looks along R (yaw about the eye's up axis, then pitch). So the user's camera keeps
// its place relative to the game's camera; while the game is frozen that camera does not move. Draws in through mode (the HUD)
// use no view matrix and stay as they are.
#include "psp_debug_cam.h"
#include "psp_ge_draw.h"
#include "hle/psp_hle_adhoc.h"

#include <SDL.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace {
std::atomic<bool> g_on{false}, g_freeze{true};
std::mutex g_mu;
double g_yaw = 0, g_pitch = 0;      // radians
double g_p[3] = {0, 0, 0};          // position in the game camera's eye space
bool g_world = false;               // DCAM LOOK: a world-space look-at (g_we eye, g_wt target) replaces the game's view
double g_we[3] = {0, 0, 0}, g_wt[3] = {0, 0, -1}, g_zoom = 1.0;

void basis(double R[3][3]) {        // columns: right, up, back (the eye looks down -Z)
    const double cy = std::cos(g_yaw), sy = std::sin(g_yaw), cp = std::cos(g_pitch), sp = std::sin(g_pitch);
    // R = Ry(yaw) * Rx(pitch)
    const double Ry[3][3] = {{cy, 0, sy}, {0, 1, 0}, {-sy, 0, cy}};
    const double Rx[3][3] = {{1, 0, 0}, {0, cp, -sp}, {0, sp, cp}};
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) { R[i][j] = 0; for (int k = 0; k < 3; k++) R[i][j] += Ry[i][k] * Rx[k][j]; }
}

void note(const char* what) {
    std::fprintf(stderr, "[DCAM] %s\n", what);
    ge_draw_toast(what, 2500);
}
}  // namespace

bool psp_debug_cam_active() { return g_on.load(std::memory_order_relaxed); }
bool psp_debug_cam_frozen() { return g_on.load(std::memory_order_relaxed) && g_freeze.load(std::memory_order_relaxed); }

void psp_debug_cam_reset() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_yaw = g_pitch = 0; g_p[0] = g_p[1] = g_p[2] = 0; g_world = false;
}

void psp_debug_cam_pose(double yaw_deg, double pitch_deg, double x, double y, double z) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_yaw = yaw_deg * M_PI / 180.0; g_pitch = pitch_deg * M_PI / 180.0; g_p[0] = x; g_p[1] = y; g_p[2] = z; g_world = false;
}

void psp_debug_cam_look(const double eye[3], const double target[3], double zoom) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (int i = 0; i < 3; i++) { g_we[i] = eye[i]; g_wt[i] = target[i]; }
    g_zoom = zoom > 0 ? zoom : 1.0;
    g_world = true;
}

void psp_debug_cam_set(bool on) {
    if (on == g_on.load()) return;
    if (on && psp_adhoc_in_session()) { note("Debug camera: not in multiplayer"); return; }   // it stops the game: never in a shared match
    if (on) { psp_debug_cam_reset(); g_freeze.store(true); }
    g_on.store(on);
    note(on ? "Debug camera on (F5 / SELECT+R3 off, Space / START run or stop the game)" : "Debug camera off");
}
void psp_debug_cam_toggle() { psp_debug_cam_set(!g_on.load()); }
void psp_debug_cam_toggle_freeze() {
    if (!g_on.load()) return;
    g_freeze.store(!g_freeze.load());
    note(g_freeze.load() ? "Debug camera: game stopped" : "Debug camera: game running");
}

void psp_debug_cam_tick(double dt, int16_t lx, int16_t ly, int16_t rx, int16_t ry, int16_t lt, int16_t rt) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    if (psp_adhoc_in_session()) { psp_debug_cam_set(false); return; }   // a multiplayer session began while it was on
    if (dt > 0.1) dt = 0.1;
    auto ax = [](int16_t v) { const double f = v / 32767.0; return std::fabs(f) < 0.2 ? 0.0 : (f - (f > 0 ? 0.2 : -0.2)) / 0.8; };
    const Uint8* k = SDL_GetKeyboardState(nullptr);
    const SDL_Keymod mod = SDL_GetModState();
    double mx = ax(lx), mz = ax(ly), my = (rt - lt) / 32767.0;   // stick down = back (+z)
    double lookx = ax(rx), looky = ax(ry);
    if (k[SDL_SCANCODE_A]) mx -= 1; if (k[SDL_SCANCODE_D]) mx += 1;
    if (k[SDL_SCANCODE_W]) mz -= 1; if (k[SDL_SCANCODE_S]) mz += 1;
    if (k[SDL_SCANCODE_E]) my += 1; if (k[SDL_SCANCODE_Q]) my -= 1;
    if (k[SDL_SCANCODE_LEFT]) lookx -= 1; if (k[SDL_SCANCODE_RIGHT]) lookx += 1;
    if (k[SDL_SCANCODE_UP]) looky -= 1; if (k[SDL_SCANCODE_DOWN]) looky += 1;
    int mdx = 0, mdy = 0;
    const Uint32 mb = SDL_GetRelativeMouseState(&mdx, &mdy);
    double speed = 1.5;   // game units (metres) per second
    if (mod & KMOD_SHIFT) speed *= 4; if (mod & KMOD_CTRL) speed *= 0.25;
    std::lock_guard<std::mutex> lk(g_mu);
    g_yaw -= lookx * 1.6 * dt; g_pitch -= looky * 1.2 * dt;
    if (mb & SDL_BUTTON(SDL_BUTTON_RIGHT)) { g_yaw -= mdx * 0.004; g_pitch -= mdy * 0.004; }
    if (g_pitch > 1.5) g_pitch = 1.5; if (g_pitch < -1.5) g_pitch = -1.5;
    double R[3][3]; basis(R);
    const double v[3] = {mx * speed * dt, my * speed * dt, mz * speed * dt};
    for (int i = 0; i < 3; i++) g_p[i] += R[i][0] * v[0] + R[i][1] * v[1] + R[i][2] * v[2];
}

void psp_debug_cam_view(float view[12]) {
    if (!g_on.load(std::memory_order_relaxed)) return;
    double R[3][3], p[3];
    bool world; double we[3], wt[3], zm;
    { std::lock_guard<std::mutex> lk(g_mu); basis(R); p[0] = g_p[0]; p[1] = g_p[1]; p[2] = g_p[2]; world = g_world; zm = g_zoom;
      for (int i = 0; i < 3; i++) { we[i] = g_we[i]; wt[i] = g_wt[i]; } }
    if (world) {   // look-at, world up = +y: rows right / up / back (the eye looks down -Z), translation -rows . eye
        double f[3] = {wt[0] - we[0], wt[1] - we[1], wt[2] - we[2]};
        const double fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
        if (fl < 1e-9) return;
        for (double& x : f) x /= fl;
        double r[3] = {f[1] * 0 - f[2] * 1, f[2] * 0 - f[0] * 0, f[0] * 1 - f[1] * 0};   // f x (0,1,0)
        const double rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        if (rl < 1e-9) { r[0] = 1; r[1] = r[2] = 0; } else for (double& x : r) x /= rl;
        const double u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
        const double* rows[3] = {r, u, f};
        for (int row = 0; row < 3; row++) {
            const double sg = row == 2 ? -1.0 : zm;   // back = -forward; right / up scaled by the zoom
            double t = 0;
            for (int c = 0; c < 3; c++) { view[c * 3 + row] = static_cast<float>(sg * rows[row][c]); t += sg * rows[row][c] * we[c]; }
            view[9 + row] = static_cast<float>(-t);
        }
        return;
    }
    float out[12];
    for (int c = 0; c < 4; c++) {
        double col[3] = {view[c * 3], view[c * 3 + 1], view[c * 3 + 2]};
        if (c == 3) for (int i = 0; i < 3; i++) col[i] -= p[i];
        for (int r = 0; r < 3; r++) out[c * 3 + r] = static_cast<float>(R[0][r] * col[0] + R[1][r] * col[1] + R[2][r] * col[2]);   // R^T col
    }
    for (int i = 0; i < 12; i++) view[i] = out[i];
}
