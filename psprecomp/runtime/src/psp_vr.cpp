// Side-by-side stereo prototype (issue #132). See psp_vr.h and docs/VR.md.
#include "psp_vr.h"
#include "psp_env_hot.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace psp_vr {
static std::atomic<int64_t> g_test_ns{0};   // 0: the real clock
// F [row][column]: the world -> an eye's clip space, w as far as the eye sees straight ahead.
static bool eye_place(const double F[4][4], double p[3]) {   // where x, y and w are all 0
    const double *a = F[0], *b = F[1], *c = F[3];
    const auto det = [](const double* u, const double* v, const double* w, int i, int j, int k) { return u[i] * (v[j] * w[k] - v[k] * w[j]) - u[j] * (v[i] * w[k] - v[k] * w[i]) + u[k] * (v[i] * w[j] - v[j] * w[i]); };
    const double d = det(a, b, c, 0, 1, 2); if (!(std::fabs(d) > 1e-12)) return false;
    p[0] = -det(a, b, c, 3, 1, 2) / d; p[1] = -det(a, b, c, 0, 3, 2) / d; p[2] = -det(a, b, c, 0, 1, 3) / d;
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}
static bool camera_at(const double at[3], const double ahead[3], const double right[3], double R[3][3], float view[12]) {   // right: made square to ahead
    double f[3], r[3]; for (int k = 0; k < 3; k++) { f[k] = ahead[k]; r[k] = right[k]; }
    const auto unit = [](double* v) { const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); for (int k = 0; k < 3; k++) v[k] /= l; return l > 1e-12; };
    if (!unit(f)) return false;
    const double along = r[0] * f[0] + r[1] * f[1] + r[2] * f[2]; for (int k = 0; k < 3; k++) r[k] -= along * f[k];
    if (!unit(r)) return false;
    const double u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    for (int k = 0; k < 3; k++) { R[0][k] = r[k]; R[1][k] = u[k]; R[2][k] = -f[k]; }
    for (int i = 0; i < 3; i++) { for (int k = 0; k < 3; k++) view[k * 3 + i] = float(R[i][k]); view[9 + i] = float(-(R[i][0] * at[0] + R[i][1] * at[1] + R[i][2] * at[2])); }
    return true;
}
static void from_camera(const double F[4][4], const double R[3][3], const double at[3], double G[4][4]) {   // F * view^-1
    for (int i = 0; i < 4; i++) { for (int k = 0; k < 3; k++) G[i][k] = F[i][0] * R[k][0] + F[i][1] * R[k][1] + F[i][2] * R[k][2]; G[i][3] = F[i][3] + F[i][0] * at[0] + F[i][1] * at[1] + F[i][2] * at[2]; }
}
bool eye_camera(const double F[4][4], float view[12], float proj[16]) {
    double at[3], R[3][3], G[4][4];
    if (!eye_place(F, at) || !camera_at(at, F[3], F[0], R, view)) return false;
    from_camera(F, R, at, G);
    for (int k = 0; k < 4; k++) for (int i = 0; i < 4; i++) proj[k * 4 + i] = float(G[i][k]);
    return true;
}
bool head_camera(const double F[2][4][4], float view[12], float proj[16], float m[2][16], float pos[2][3]) {
    double mid[3] = {}, f[3] = {}, r[3] = {}, R[3][3];
    for (int e = 0; e < 2; e++) {
        double p[3]; if (!eye_place(F[e], p)) return false;
        for (int k = 0; k < 3; k++) { pos[e][k] = float(p[k]); mid[k] += 0.5 * p[k]; f[k] += F[e][3][k]; r[k] += F[e][0][k]; }
    }
    if (!camera_at(mid, f, r, R, view)) return false;
    const double A = 0.5, B = 0.5, n = 0.1, far = 2000, C = -(far + n) / (far - n), D = -2 * far * n / (far - n);   // 127 degrees each way: more than a headset shows
    std::fill(proj, proj + 16, 0.f); proj[0] = float(A); proj[5] = float(B); proj[10] = float(C); proj[11] = -1.f; proj[14] = float(D);
    for (int e = 0; e < 2; e++) {
        double G[4][4];
        from_camera(F[e], R, mid, G);
        double H[4][4];   // from its clip space: x = X / A, y = Y / B, z = -W, w = (Z + C W) / D
        for (int i = 0; i < 4; i++) { H[i][0] = G[i][0] / A; H[i][1] = G[i][1] / B; H[i][2] = G[i][3] / D; H[i][3] = -G[i][2] + G[i][3] * C / D; }
        for (int k = 0; k < 4; k++) { H[0][k] = 0.5 * (H[0][k] + (e ? 1 : -1) * H[3][k]); for (int i = 0; i < 4; i++) m[e][k * 4 + i] = float(H[i][k]); }
    }
    return true;
}

std::chrono::steady_clock::time_point clock_now() {
    const int64_t n = g_test_ns.load(std::memory_order_relaxed);
    return n ? std::chrono::steady_clock::time_point(std::chrono::nanoseconds(n)) : std::chrono::steady_clock::now();
}
void test_clock(int ms) { g_test_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(clock_now().time_since_epoch()).count() + int64_t(ms) * 1000000; }

namespace {
constexpr double kRad = 3.14159265358979323846 / 180.0;
void identity(double* m) { for (int i = 0; i < 16; i++) m[i] = i % 5 == 0 ? 1.0 : 0.0; }
void rot_x(double a, double* m) { identity(m); m[5] = m[10] = std::cos(a); m[6] = std::sin(a); m[9] = -m[6]; }
void rot_y(double a, double* m) { identity(m); m[0] = m[10] = std::cos(a); m[8] = std::sin(a); m[2] = -m[8]; }
void from43(const float* v, double* m) {
    for (int c = 0; c < 4; c++) { for (int r = 0; r < 3; r++) m[c * 4 + r] = v[c * 3 + r]; m[c * 4 + 3] = c == 3 ? 1.0 : 0.0; }
}
float env_f(const char* name, float def) { const char* e = std::getenv(name); return e && *e ? static_cast<float>(std::atof(e)) : def; }

double g_head[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
// Arena view: a viewer who follows the middle of the fight slowly and keeps one heading, whatever the game's camera does.
double g_stage[16]; bool g_stage_ok = false;                  // game camera space -> viewer space
static double g_view[16];   // the game's camera g_stage goes with
float g_lo[3], g_hi[3]; bool g_box = false;                   // the fighters seen in the last frame
double g_anchor[3], g_dist = 12.0, g_yaw = 0.0; bool g_anchor_ok = false;
double g_cam_yaw = 0.0, g_near = 1.0;
std::atomic<float> g_stick_turn{0.f}, g_view_heading{0.f};
std::atomic<double> g_cam_now{0.0};                            // g_cam_yaw for the game's thread
float g_men[24][3]; int g_nmen = 0;                                          // every fighter drawn in the last frame
struct Duel { float me[3], foe[3]; double bearing = 0; unsigned target = 0;   // bearing: heading from me to foe
    std::chrono::steady_clock::time_point t{}; bool busy = false, choosing = false, on = false;   // on: until end_duel. A summon holds the game's camera, and with it these words, for seconds
    bool known() const { return on || clock_now() - t < std::chrono::milliseconds(500); } };
std::mutex g_duel_mu; Duel g_duel;                            // the player's fighter and its lock-on target, from the game module
Speaker g_speaker;                                             // set_speaker (g_duel_mu)
Man g_cast[kMen]; int g_ncast = 0;                               // set_men (g_duel_mu)
std::chrono::steady_clock::time_point g_t, g_scene_t;
bool g_headset = false;
Eyes g_eyes, g_shown;
double g_plane[2][4][4]; bool g_planes_ok = false;            // sphere_visible: each eye's four sides in the game camera's space
double g_follow_yaw = 0, g_follow_pos[3]; bool g_follow_ok = false, g_follow_turn = false;   // hud_place
}  // namespace

static std::atomic<Mode>& mode_var() {
    static std::atomic<Mode> m{[] {
        const int v = std::atoi(std::getenv("PSPRECOMP_VR_SBS") ? std::getenv("PSPRECOMP_VR_SBS") : "0");
        const Mode r = v == 1 ? Mode::GameCamera : v == 2 ? Mode::Arena : Mode::Off;
        if (r != Mode::Off) std::fprintf(stderr, "[VR] side-by-side stereo prototype: %s\n", v == 1 ? "game camera" : "arena view");
        return r;
    }()};
    return m;
}
Mode mode() { return mode_var().load(std::memory_order_relaxed); }
bool headset() { return g_headset; }

static int g_rates[16]; static std::atomic<int> g_nrates{0}, g_rate_want{0}, g_rate_now{0};
void report_rates(const float* hz, int n) {
    n = std::min(n, 16);
    for (int i = 0; i < n; i++) g_rates[i] = int(std::lround(hz[i]));
    std::sort(g_rates, g_rates + n);
    g_nrates = n;
}
int next_rate(int from, int dir) {
    const int n = g_nrates; int best = n ? from : 0;
    for (int i = 0; i < n; i++) { const int r = g_rates[i]; if (dir > 0 ? r > from && (best == from || r < best) : r < from && (best == from || r > best)) best = r; }
    return best;
}
int wanted_rate() {
    const int w = g_rate_want;
    for (int i = 0; i < g_nrates; i++) if (g_rates[i] == w) return w;
    return 0;
}
int rate() { const int w = wanted_rate(); return w ? w : g_rate_now.load(); }
int shown_rate() { return g_rate_now.load(); }
void set_rate(int hz) { g_rate_want = hz; }
void report_rate(float hz) { g_rate_now = int(std::lround(hz)); }
static std::atomic<bool> g_missing{false}; static std::string g_missing_why;   // the text is written once, before the flag
bool headset_wanted() { static const bool w = [] { const char* e = std::getenv("PSPRECOMP_XR"); return e && e[0] == '1'; }(); return w && !g_missing; }
void no_headset(const char* why) { if (!headset_wanted()) return; g_missing_why = why; g_missing = true; std::fprintf(stderr, "[XR] %s: the game runs in its window\n", why); }
const char* headset_missing() { return g_missing ? g_missing_why.c_str() : ""; }
void start_headset(Mode first) { g_headset = true; mode_var() = first; }
void stop_headset() { g_headset = false; mode_var() = Mode::Off; }
static std::atomic<bool> g_new_view{false}, g_home{false};   // taken by set_camera
void set_view(Mode m) { mode_var() = m; g_new_view = true; }
void toggle_view() { set_view(mode() == Mode::GameCamera ? Mode::Arena : mode() == Mode::Arena ? Mode::Window : Mode::GameCamera); }
void recenter() { if (g_headset && mode() == Mode::Arena) g_home = true; }
static std::atomic<int> g_ask_turn{0}, g_ask_near{0};   // steps wanted by a pad, taken by set_camera
static double head_yaw(const float* q) { return std::atan2(2.0 * (q[0] * q[2] + q[3] * q[1]), 1.0 - 2.0 * (q[0] * q[0] + q[1] * q[1])); }
bool head_jumped(const Eye& a, const Eye& b, double dt) {
    double d = 0, q = 0;
    for (int i = 0; i < 3; i++) d += (a.pos[i] - b.pos[i]) * (a.pos[i] - b.pos[i]);
    for (int i = 0; i < 4; i++) q += a.quat[i] * b.quat[i];
    return std::sqrt(d) > std::max(0.2, 10.0 * dt) || 2.0 * std::acos(std::min(1.0, std::fabs(q))) > std::max(20.0, 1200.0 * dt) * kRad;
}
bool forward_off(const float head[3], const float q[4], float at[3], float turn[4]) {
    const double yaw = head_yaw(q);
    std::copy(head, head + 3, at); turn[0] = turn[2] = 0; turn[1] = float(std::sin(yaw / 2)); turn[3] = float(std::cos(yaw / 2));
    return std::fabs(yaw) > 30.0 * kRad || std::hypot(head[0], head[2]) > 0.5;
}
void set_eyes(const Eyes& e) {
    const Eye was = g_eyes.eye[0];
    const bool in_burst = g_eyes.burst, split = g_eyes.split, layers = g_eyes.layers, window = g_eyes.window;
    g_eyes = e; g_eyes.burst = in_burst; g_eyes.split = split; g_eyes.layers = layers; g_eyes.window = window; g_planes_ok = false;
    static std::chrono::steady_clock::time_point last;
    const auto now = clock_now();
    const double dt = std::min(0.1, std::chrono::duration<double>(now - last).count()); last = now;
    const double yaw = head_yaw(e.eye[0].quat);
    if (head_jumped(was, e.eye[0], dt)) g_follow_ok = false;   // the HUD jumps along
    if (!g_follow_ok) { g_follow_ok = true; g_follow_yaw = yaw; for (int i = 0; i < 3; i++) g_follow_pos[i] = 0.5 * (e.eye[0].pos[i] + e.eye[1].pos[i]); }
    const double d = std::remainder(yaw - g_follow_yaw, 360.0 * kRad);
    if (std::fabs(d) > 30.0 * kRad) g_follow_turn = true;    // small looks to the side leave it where it is
    if (std::fabs(d) < 3.0 * kRad) g_follow_turn = false;
    if (g_follow_turn) g_follow_yaw += d * (1.0 - std::exp(-dt * 4.0));
    for (int i = 0; i < 3; i++) g_follow_pos[i] += (0.5 * (e.eye[0].pos[i] + e.eye[1].pos[i]) - g_follow_pos[i]) * (1.0 - std::exp(-dt * 3.0));
}
void hud_place(float yaw, float pitch, float dist, float pos[3], float quat[4]) {
    const double a = g_follow_yaw + yaw * kRad, p = pitch * kRad;
    const double sy = std::sin(a / 2), cy = std::cos(a / 2), sx = std::sin(p / 2), cx = std::cos(p / 2);
    quat[0] = float(cy * sx); quat[1] = float(sy * cx); quat[2] = float(-sy * sx); quat[3] = float(cy * cx);
    pos[0] = float(g_follow_pos[0] - dist * std::sin(a) * std::cos(p)); pos[1] = float(g_follow_pos[1] + dist * std::sin(p)); pos[2] = float(g_follow_pos[2] - dist * std::cos(a) * std::cos(p));
}
static std::vector<HudPart> g_parts{{0, 0, 480, 272, 0, 3, 2.5f, 240, 136, 2.3f / 480, 0}};
static std::vector<std::array<int, 2>> g_cells{{0, 0}};
static int g_rows = 272, g_menu_rows = 272, g_layer0 = 1;
void set_hud_parts(const HudPart* p, int n) {
    g_parts.assign(p, p + n); g_cells.clear(); g_rows = g_menu_rows = 0; g_layer0 = n;
    int x = 0, y = 0, high = 0, kind = 0;   // next to each other in rows; the fight's, a menu's pieces and a menu's layers are never up together and use the same rows
    for (const auto& q : g_parts) {
        if (q.room == 1 && g_layer0 == n) g_layer0 = int(g_cells.size());
        if (q.room != kind) { kind = q.room; x = y = high = 0; }
        if (x + q.w > 480) { x = 0; y += high; high = 0; }
        g_cells.push_back({x, y}); x += q.w; high = std::max<int>(high, q.h);
        int& rows = q.room ? g_menu_rows : g_rows; rows = std::max(rows, y + high);
    }
}
int hud_parts() { return int(g_parts.size()); }
static std::mutex g_pieces_mu; static std::vector<LayerPiece> g_pieces;
void set_layer_pieces(const LayerPiece* p, int n) { std::lock_guard<std::mutex> lk(g_pieces_mu); g_pieces.assign(p, p + n); }
std::vector<LayerPiece> layer_pieces() { std::lock_guard<std::mutex> lk(g_pieces_mu); return g_pieces; }
const HudPart& hud_part(int i) { return g_parts[size_t(i)]; }
void hud_cell(int i, int* x, int* y) { *x = g_cells[size_t(i)][0]; *y = g_cells[size_t(i)][1]; }
int hud_rows() { return g_eyes.layers ? g_menu_rows : g_rows; }
int menu_layer0() { return g_layer0; }
static std::atomic<int> g_hud_size{100}, g_hud_distance{100};
void set_hud_size(int percent) { g_hud_size = std::clamp(percent, 70, 120); }
int hud_size() { return g_hud_size; }
void set_hud_distance(int percent) { g_hud_distance = std::clamp(percent, 75, 175); }
int hud_distance() { return g_hud_distance; }
static std::atomic<int> g_window_w{100}, g_window_h{100}; static std::atomic<bool> g_hud_around{true};
void set_window_size(int w, int h) { g_window_w = std::clamp(w, 50, 200); g_window_h = std::clamp(h, 50, 200); }
int window_width() { return g_window_w; }
int window_height() { return g_window_h; }
static std::atomic<int> g_foveation{0};
void set_foveation(int level) { g_foveation = std::clamp(level, 0, 2); }
int foveation() { return g_foveation; }
static std::atomic<int> g_space_warp{-1};   // -1: the player has not chosen
void set_space_warp(bool on) { g_space_warp = on; }
bool space_warp() {
#ifdef __ANDROID__
    constexpr bool standalone = true;
#else
    constexpr bool standalone = false;
#endif
    const int w = g_space_warp, hz = shown_rate();
    return w < 0 ? space_warp_default(standalone, hz ? hz : rate()) : w == 1;
}
static std::atomic<int64_t> g_warp_at{INT64_MIN / 2};
static int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void note_warp() { g_warp_at = steady_ms(); }
bool warping() { return steady_ms() - g_warp_at < 1000; }
void set_hud_around(bool on) { g_hud_around = on; }
bool hud_around() { return g_hud_around; }
void window_metres(float* w, float* h) { panel_metres(w, h); *w *= g_window_w / 100.f; *h *= g_window_h / 100.f; }
static double g_text_at = 2.5;
double text_distance(double now, const double (*men)[3], int n, double rest, double dt) {
    double near = 1e9;
    for (int i = 0; i < n; i++) if (-men[i][2] > 0.5 && std::fabs(men[i][0]) < -0.8 * men[i][2]) near = std::min(near, std::hypot(men[i][0], men[i][2]));
    const double want = near > 1e8 ? rest : std::clamp(0.9 * near, 1.5, 7.0), r = want / now;
    return now + (want - now) * (near < 1e8 && (r > 1.5 || r < 0.67) ? 1.0 : 1.0 - std::exp(-dt / 0.4));
}
HudPart hud_sized(HudPart p) {
    if (p.room) return p;   // a menu's layer
    const float s = g_hud_size / 100.f, d = g_hud_distance / 100.f, out = std::max(1.f, s);
    if (p.follow) { p.size *= float(g_text_at / p.dist) * s; p.dist = float(g_text_at); return p; }
    p.yaw *= out; p.pitch *= out; p.dist *= d; p.size *= s * d; p.lift *= s * d;
    return p;
}
static Room g_room; static bool g_room_on = false;   // (render thread)
static std::atomic<float> g_menu_back{0.f};   // set_menu_layers: how much farther the layers stand
void hud_part_place(const HudPart& part, float pos[3], float quat[4], float size[2]) {
    HudPart p = hud_sized(part);
    if (p.room == 2) {
        const Piece& a = g_room.piece[p.piece];
        const double t = a.yaw * kRad / 2, u = a.pitch * kRad / 2;
        quat[0] = float(std::cos(t) * std::sin(u)); quat[1] = float(std::sin(t) * std::cos(u)); quat[2] = float(-std::sin(t) * std::sin(u)); quat[3] = float(std::cos(t) * std::cos(u));
        std::copy(a.pos, a.pos + 3, pos); size[0] = a.width; size[1] = a.width * p.h / p.w;
        return;
    }
    if (p.room) {
        p.lift -= g_menu_back;
        float w, h; panel_metres(&w, &h);
        const float k = (1.f - p.lift) * w / 480.f;
        size[0] = p.w * k; size[1] = p.h * k;
        pos[0] = (p.x + 0.5f * p.w - 240.f) * k; pos[1] = (136.f - p.y - 0.5f * p.h) * k; pos[2] = -config().panel_dist * (1.f - p.lift);
        quat[0] = quat[1] = quat[2] = 0.f; quat[3] = 1.f;
        return;
    }
    if (g_shown.window) {   // around the 3D window, flat: what is low in the game's picture hangs under it, the rest stands above it; nothing else moves
        float w, h, pw, ph; window_metres(&w, &h); panel_metres(&pw, &ph);
        constexpr float kLow = 176.f, kHigh = 48.f;   // the rows at the window's edges
        const bool low = p.cy > 136.f; const float row = p.window_y ? p.window_y : p.y, k = std::min(w, pw * 1.2f) / 480.f * g_hud_size / 100.f, near = part.lift > 0 ? 0.03f : 0.f;   // near: the numbers, a share of the distance
        const float x = (p.x + 0.5f * p.w - 240.f) * k, y = low ? -0.5f * h + (kLow - row - 0.5f * p.h) * k : 0.5f * h + (kHigh - row - 0.5f * p.h) * k;
        size[0] = p.w * k * (1 - near); size[1] = p.h * k * (1 - near);
        pos[0] = x * (1 - near); pos[1] = y * (1 - near); pos[2] = -config().panel_dist * (1 - near);
        quat[0] = quat[1] = quat[2] = 0.f; quat[3] = 1.f;
        return;
    }
    hud_place(p.yaw, p.pitch, p.dist, pos, quat);
    size[0] = p.w * p.size; size[1] = p.h * p.size;
    const float v[3] = {(p.x + 0.5f * p.w - p.cx) * p.size, (p.cy - p.y - 0.5f * p.h) * p.size, p.lift}, *q = quat;   // on the surface; turned by quat
    const float t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
    pos[0] += v[0] + q[3] * t[0] + q[1] * t[2] - q[2] * t[1];
    pos[1] += v[1] + q[3] * t[1] + q[2] * t[0] - q[0] * t[2];
    pos[2] += v[2] + q[3] * t[2] + q[0] * t[1] - q[1] * t[0];
}
struct Spot { float pos[3], anchor[2]; std::chrono::steady_clock::time_point t{}; };
static std::mutex g_spot_mu; static Spot g_spots[4];
void set_hud_spot(int i, const float pos[3], float ax, float ay) {
    std::lock_guard<std::mutex> lk(g_spot_mu);
    std::copy(pos, pos + 3, g_spots[i].pos); g_spots[i].anchor[0] = ax / 240.f - 1.f; g_spots[i].anchor[1] = 1.f - ay / 136.f;
    g_spots[i].t = clock_now();
}
bool hud_spot(int i, float pos[3], float anchor[2]) {
    std::lock_guard<std::mutex> lk(g_spot_mu);
    if (i < 0 || i >= 4 || clock_now() - g_spots[i].t > std::chrono::milliseconds(500)) return false;
    std::copy(g_spots[i].pos, g_spots[i].pos + 3, pos); std::copy(g_spots[i].anchor, g_spots[i].anchor + 2, anchor);
    return true;
}
static std::atomic<bool> g_flat{false}, g_burst{false}, g_burst_window{false};
void set_flat(bool on) { g_flat = on; }
bool flat() { return g_flat; }
void set_burst(bool on, bool window) { g_burst_window = window; g_burst = on; }
bool burst() { return g_burst; }

bool in_move() { std::lock_guard<std::mutex> lk(g_duel_mu); return g_duel.busy && g_duel.known(); }
void set_duel(const float me[3], const float* foe, unsigned target, bool busy, bool choosing) {
    std::lock_guard<std::mutex> lk(g_duel_mu);
    std::copy(me, me + 3, g_duel.me); if (foe) std::copy(foe, foe + 3, g_duel.foe);
    if (const double fx = g_duel.foe[0] - me[0], fz = g_duel.foe[2] - me[2]; foe && std::hypot(fx, fz) > 0.05) g_duel.bearing = std::atan2(-fx, -fz);
    g_duel.target = foe ? target : 0; g_duel.t = clock_now(); g_duel.on = true; g_duel.busy = busy; g_duel.choosing = choosing;
}
void end_duel() { std::lock_guard<std::mutex> lk(g_duel_mu); g_duel.on = false; }
void set_men(const Man* m, int n) { std::lock_guard<std::mutex> lk(g_duel_mu); g_ncast = std::min(n, kMen); std::copy(m, m + g_ncast, g_cast); }
void seat_before(const Speaker& s, int i, float eye[3]) {   // degrees round him from straight ahead
    static constexpr double kAt[kSeats] = {20, -20, 40, -40, 0, 60, -60, 90, -90};
    const double y = std::atan2(s.fwd[0], s.fwd[1]) + kAt[i] * kRad, d = std::clamp(1.8 * s.height, 2.8, 5.5);
    eye[0] = float(s.pos[0] + d * std::sin(y)); eye[1] = s.pos[1] + std::max(1.4f, 0.75f * s.height); eye[2] = float(s.pos[2] + d * std::cos(y));
}
static std::atomic<bool> g_reseat{false};   // rebase_camera: the viewer is about to sit somewhere else
static Speaker g_heard; static unsigned g_speakers = 0; static bool g_stale = false;   // g_heard: the speaker of the recording shown
static unsigned g_seats = 0, g_shows = 0, g_heard_n = 0;   // g_shows: pictures shown from recordings
void set_speaker(const Speaker& s) {
    std::lock_guard<std::mutex> lk(g_duel_mu);
    if (s.id != g_speaker.id || std::hypot(s.pos[0] - g_speaker.pos[0], s.pos[2] - g_speaker.pos[2]) > 3.f) g_reseat = true, g_speakers++;
    g_speaker = s;
}
Made made() { std::lock_guard<std::mutex> lk(g_duel_mu); return {g_seats, g_speakers, g_reseat}; }
void show_made(const Made& m) { std::lock_guard<std::mutex> lk(g_duel_mu); g_shows++; if (m.speaker == g_speakers) g_heard = g_speaker, g_heard_n = m.speaker; g_stale = !m.all && m.seat != g_seats; }
bool floor_at(float x, float z, float* y) {
    std::lock_guard<std::mutex> lk(g_duel_mu);
    for (int i = 0; i < g_ncast; i++) if (std::hypot(g_cast[i].pos[0] - x, g_cast[i].pos[2] - z) < 3.f) { *y = g_cast[i].floor; return true; }
    return false;
}
bool lock_target(float pos[3]) {
    std::lock_guard<std::mutex> lk(g_duel_mu);
    if (!g_duel.target || clock_now() - g_duel.t > std::chrono::milliseconds(500)) return false;
    pos[0] = g_duel.foe[0]; pos[1] = g_duel.foe[1] + 1.f; pos[2] = g_duel.foe[2];
    return true;
}

// ---- Changing place in the dark: a view that turns or flies by itself makes people sick, so it steps. ----
namespace {
using clk = std::chrono::steady_clock;
constexpr double kOut = 0.08, kDark = 0.06, kIn = 0.12;       // seconds: dark, change place, bright again
bool g_place_ok = false, g_moving = false;
clk::time_point g_move_t, g_moved_t;
double since(clk::time_point t) { return std::chrono::duration<double>(clock_now() - t).count(); }
bool g_cut = true;                                            // the player's place just jumped: that is no movement (note_motion)
void leave(const char* why, double off, unsigned target) {   // why, off (degrees from the wanted heading), target: for the log
    if (g_moving) return;
    g_moving = true; g_move_t = clock_now();
    static const bool say = env_f("PSPRECOMP_VR_LOG", 0.f) > 0; if (say) std::fprintf(stderr, "[VRSTEP] dark for a step: %s, %.0f degrees off, target %08X, %.2f s after the last\n", why, off, target, since(g_moved_t));
}
bool dark() { return g_moving && since(g_move_t) >= kOut; }
void arrive() { g_seats++; g_place_ok = true; g_moving = false; g_moved_t = clock_now(); g_cut = true; }

// View 2 turns by itself only while the player's fighter is not in a move, and a moment after it, or the turn would fall into the next blow of a
// combo. A turn that has only begun to darken is called off.
bool may_turn(const Duel& d) {
    static clk::time_point last{};
    if (d.busy) { last = clock_now(); g_moving = false; }
    return since(last) > 0.25;
}

// Whoever runs past turns the wanted heading all the way, and a step on the way would be followed by the next: the view waits until he is there
// (10 degrees in 0.2 s), but no longer than a second. off: he is far enough from the middle to turn at all.
struct Rest { double yaw = 0; clk::time_point t{}, off_t{}; };
bool time_to_turn(Rest& r, double want, bool off) {
    static const bool old = std::getenv("PSPRECOMP_VR_TURN_OLD") != nullptr;
    if (std::fabs(std::remainder(want - r.yaw, 360.0 * kRad)) > 10.0 * kRad) r.yaw = want, r.t = clock_now();
    if (!off) r.off_t = clock_now();
    return off && (old || since(r.t) > 0.2 || since(r.off_t) > 1.0);
}

// View 2's heading: from behind the player's fighter towards the lock-on target, a little from the right so that he does not hide
// the target. It steps on a new target or when it is too far off. True: the step happens now.
constexpr double kStepAngle = 25.0, kStepPause = 0.7, kAside = 10.0;
double g_heading = 0; unsigned g_target = 0;
bool face_target(const Duel& d) {
    const double fx = d.foe[0] - d.me[0], fz = d.foe[2] - d.me[2];
    const bool known = d.target && std::hypot(fx, fz) > 1.5;   // right on top of each other the direction jumps about
    static const double aside = kAside + env_f("PSPRECOMP_VR_ASIDE", 0.f);   // test aid: look at the fight from further round
    const double want = known ? std::atan2(-fx, -fz) + aside * kRad : g_heading;
    if (!g_place_ok) { g_heading = known ? want : g_cam_yaw; g_yaw = g_heading; g_target = d.target; arrive(); return true; }
    const bool home = g_home;
    const auto off = [&](double from) { return std::fabs(std::remainder(want - from, 360.0 * kRad)) > kStepAngle * kRad; };
    if (!home && !g_moving && d.target && d.target != g_target && known && !off(g_yaw)) { g_heading = g_yaw; g_target = d.target; }   // already in view: no step
    const bool other = home || (d.target && d.target != g_target);
    static Rest rest; const bool turn = time_to_turn(rest, want, off(g_heading));
    const double deg = std::remainder(want - g_heading, 360.0 * kRad) / kRad;
    if (home) leave("asked for", deg, d.target);                                         // (asked for: at once)
    else if (may_turn(d) && !d.choosing && since(g_moved_t) > kStepPause && (other || turn)) leave(other ? "new target" : "target moved", deg, d.target);   // (several targets in a row, as at the start of a fight: one step)
    if (!dark()) return false;
    g_yaw = other ? want : g_yaw + want - g_heading;           // the player's own turn stays until the target changes
    if (home) { g_near = 1; g_home = false; }
    g_heading = want; if (d.target) g_target = d.target;
    arrive();
    return true;
}

// An EX Burst, the lines before a fight, its end: the player stands in the scene, where the game's camera looks from, but upright, at the
// fighter's height and at the distance of a bystander. That place changes with the game's cuts and goes along with the fighter of the shot.
double g_seat[3], g_seat_yaw = 0; clk::time_point g_sight_t;   // when the game last showed him
// View 1 with comfort on: the game camera's distance and height behind the player's fighter, but the heading rests and steps in the
// dark like view 2's, and place and height follow evenly, so the game's shake, lock-on turns and zooms do not move the player.
double g_seat1[3], g_yaw1 = 0;
bool g_ok1 = false;
std::atomic<Comfort> g_comfort{Comfort::Full};
bool rest_seat(const double inv[16], const Duel& d, double dt) {
    if (g_comfort != Comfort::Full || !d.known()) { if (g_ok1) { g_place_ok = g_moving = false; g_cut = true; } return g_ok1 = false; }
    const double away = std::hypot(inv[12] - d.me[0], inv[14] - d.me[2]);
    const double off = std::fabs(std::remainder(g_cam_yaw - g_yaw1, 360.0 * kRad));
    static Rest rest; const bool turn = time_to_turn(rest, g_cam_yaw, off > kStepAngle * kRad);
    if (g_ok1 && !g_moving && !d.choosing && since(g_moved_t) > kStepPause && turn) leave("camera turned", off / kRad, d.target);
    const bool step = !g_ok1 || dark();
    if (step) { g_yaw1 = g_cam_yaw; arrive(); }
    static double dist, high, side;   // side: the game keeps the fighter a little off the middle, so that he does not hide his target
    const double k = step ? 1.0 : 1.0 - std::exp(-dt / 0.6), kp = step ? 1.0 : 1.0 - std::exp(-dt / 0.12);
    dist += (std::clamp(away, 3.0, 12.0) - dist) * k;
    high += (std::clamp(inv[13] - d.me[1], 0.5, 4.0) - high) * k;
    const double aside = away < 0.5 ? 0.0 : std::remainder(std::atan2(inv[12] - d.me[0], inv[14] - d.me[2]) - g_cam_yaw, 360.0 * kRad);
    side += (std::clamp(aside, -15.0 * kRad, 15.0 * kRad) - side) * k;
    const double to[3] = {d.me[0] + dist * std::sin(g_yaw1 + side), d.me[1] + high, d.me[2] + dist * std::cos(g_yaw1 + side)};
    for (int i = 0; i < 3; i++) g_seat1[i] = std::clamp(g_seat1[i] + (to[i] - g_seat1[i]) * kp, to[i] - 0.6, to[i] + 0.6);   // (never far behind: a fast dash would leave the view)
    return g_ok1 = true;
}

// The edges of the view darken while the player is carried along or turned, more when it is faster. at, yaw: the player's place in the world.
double g_edges = 0;
void note_motion(const double at[3], double yaw, double dt) {
    static double was[3], was_yaw = 0, speed = 0, turn = 0;       // metres and degrees per second, evened out over a few pictures
    const double v = std::sqrt((at[0] - was[0]) * (at[0] - was[0]) + (at[1] - was[1]) * (at[1] - was[1]) + (at[2] - was[2]) * (at[2] - was[2])) / std::max(dt, 1e-4);
    const double w = std::fabs(std::remainder(yaw - was_yaw, 360.0 * kRad)) / kRad / std::max(dt, 1e-4);
    std::copy(at, at + 3, was); was_yaw = yaw;
    if (!g_cut && dt < 0.1 && v < 80.0 && w < 720.0) {            // (more is a cut of the game's camera)
        const double k = 1.0 - std::exp(-dt / 0.08);
        speed += (v - speed) * k; turn += (w - turn) * k;
    }
    g_cut = false;
    const double want = std::clamp(std::max((speed - 1.5) / 12.0, (turn - 10.0) / 110.0), 0.0, 1.0);
    g_edges += (want - g_edges) * (1.0 - std::exp(-dt / (want > g_edges ? 0.12 : 0.35)));
}

// The seat before a speaking fighter: the first of the places where neither the stage nor anybody stands between him and the player, or right beside
// the player; else the best of them, as near to him as the stage makes it.
int speaker_seat(const Speaker& s, const Man* m, int n) {
    double best = -1; int at = 0;
    for (int k = 0; k < kSeats; k++) {
        float eye[3]; seat_before(s, k, eye);
        const double ex = eye[0] - s.pos[0], ez = eye[2] - s.pos[2];
        double room = s.clear[k] < 0.95f ? 0.7 * s.clear[k] : 1.0;   // 1: enough
        for (int i = 0; i < n; i++) {
            const double x = m[i].pos[0] - s.pos[0], z = m[i].pos[2] - s.pos[2];
            if (std::hypot(x, z) < 0.3 || std::fabs(m[i].pos[1] - s.pos[1]) > 3) continue;   // himself; on another level
            const double u = std::clamp((x * ex + z * ez) / (ex * ex + ez * ez), 0.0, 1.0);
            room = std::min({room, std::hypot(x - u * ex, z - u * ez) / 0.9, std::hypot(x - ex, z - ez) / 1.2});
        }
        if (room > best + 1e-6) { best = room; at = k; }
    }
    return at;
}

void burst_seat(const double inv[16], double dt) {   // inv: the game's camera in the world
    const double *cam = inv + 12, f[3] = {-inv[8], -inv[9], -inv[10]};
    double q[3] = {cam[0] + 5 * f[0], cam[1] + 5 * f[1], cam[2] + 5 * f[2]}, best = 1e9;   // nobody in the shot: what it looks at
    constexpr double chest = 1.0;   // the places are at the feet
    int who = -1;
    Man cast[kMen]; int ncast; Speaker sp; { std::lock_guard<std::mutex> lk(g_duel_mu); sp = g_heard; ncast = g_ncast; std::copy(g_cast, g_cast + g_ncast, cast); }
    if (!ncast) return;
    g_nmen = ncast; for (int i = 0; i < ncast; i++) std::copy(cast[i].pos, cast[i].pos + 3, g_men[i]);
    static const bool dbg = std::getenv("PSPRECOMP_VR_LOG") != nullptr;
    if (dbg) for (int i = 0; i < g_nmen; i++) {   // up and aside, in degrees from straight ahead
        const double x = g_men[i][0] - g_seat[0], y = g_men[i][1] + chest - g_seat[1], z = g_men[i][2] - g_seat[2];
        std::fprintf(stderr, "[VRA] %d/%d up %.0f aside %.0f far %.1f cast %d dt %.4f y %.2f\n", i, g_nmen, std::atan2(y, std::hypot(x, z)) / kRad, std::remainder(std::atan2(-x, -z) - g_seat_yaw, 360 * kRad) / kRad, std::hypot(x, y, z), ncast, dt, g_men[i][1]);
    }
    const auto in_shot = [&](int i) {   // how far ahead of the game's camera; 0: not in its picture
        const double d[3] = {g_men[i][0] - cam[0], g_men[i][1] + chest - cam[1], g_men[i][2] - cam[2]};
        const double ahead = d[0] * f[0] + d[1] * f[1] + d[2] * f[2], off = std::sqrt(std::max(0.0, d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - ahead * ahead));
        return ahead > 0.3 && off < 0.7 * ahead + 0.8 ? ahead : 0.0;
    };
    for (int i = 0; i < g_nmen; i++) if (const double a = in_shot(i); a > 0 && a < best) { best = a; who = i; }
    if (who < 0 && g_nmen == 1) who = 0;   // on his way into the shot
    static double last[3], look[3], went[3];
    double jerk = 0, turn = 0;
    for (int i = 0; i < 3; i++) { const double w = cam[i] - last[i]; jerk += (w - went[i]) * (w - went[i]); turn += f[i] * look[i]; went[i] = w; last[i] = cam[i]; look[i] = f[i]; }
    const bool cut = jerk > 2.5 * 2.5 || turn < 0.9;   // the game's camera is suddenly somewhere else or looks elsewhere
    if (cut) std::fill(went, went + 3, 0.0);
    // Within a shot the player keeps to its fighter: at rest while he stays about where he is, along with him when he goes.
    static double man[3], held[3], base[3]; static bool have = false;   // where he was last, the place the player keeps to, the seat seen from there
    const auto floor_seat = [&] {   // the game films from as low as 0.3 m; the player's eyes stay well above the floor of the nearest fighter
        double near = 1e9, floor = -1e9;
        for (int i = 0; i < ncast; i++) if (const double a = std::hypot(cast[i].pos[0] - held[0], cast[i].pos[2] - held[2]); a < near) { near = a; floor = cast[i].floor; }
        for (int k = 0; k < 3; k++) g_seat[k] = held[k] + base[k];
        g_seat[1] = std::max(g_seat[1], floor + kEyes);
    };
    const auto follow = [&] {
        const double e[3] = {man[0] - held[0], man[1] - held[1], man[2] - held[2]}, far = std::hypot(e[0], e[1], e[2]);
        const double step = std::max(std::max(0.0, far - 0.3) * (1.0 - std::exp(-dt / 0.15)), far - 0.6);
        if (step > 0) for (int k = 0; k < 3; k++) held[k] += e[k] / far * step;
        floor_seat();
    };
    // The game module knows who speaks: the player sits before him for all his lines, whatever the game's camera does meanwhile.
    static unsigned speaks = 0; static double faced = 0; static clk::time_point ahead_t{};
    if (sp.id) {
        const double facing = std::atan2(sp.fwd[0], sp.fwd[1]);
        if (std::fabs(std::remainder(facing - faced, 360 * kRad)) < 70 * kRad) ahead_t = clock_now();
        for (int k = 0; k < 3; k++) man[k] = sp.pos[k];
        have = true; g_sight_t = clock_now();
        const bool there = std::hypot(man[0] - held[0], man[2] - held[2]) < 3.0;   // not just put at his mark
        if (sp.id == speaks && there && g_place_ok && since(ahead_t) < 1.0) { follow(); return; }
        speaks = sp.id; faced = facing; ahead_t = clock_now();
        const int k = speaker_seat(sp, cast, ncast); float eye[3]; seat_before(sp, k, eye);
        const double x = eye[0] - sp.pos[0], z = eye[2] - sp.pos[2], near = sp.clear[k] < 0.95f ? std::max<double>(sp.clear[k], 0.4) : 1.0;
        g_seat_yaw = std::atan2(x, z);
        std::copy(man, man + 3, held);
        base[0] = near * x; base[1] = eye[1] - sp.pos[1]; base[2] = near * z;
        floor_seat(); arrive();
        return;
    }
    if (speaks) { speaks = 0; g_place_ok = false; }
    static int fresh = 0;   // the fighters' places are those of the picture before: after a cut the seat is found again as soon as the new shot's are known
    if (cut || !g_place_ok) fresh = 3;
    if (fresh-- <= 0) {
        int he = -1; double jump = 1e9;
        for (int i = 0; have && i < g_nmen; i++) if (const double d = std::hypot(g_men[i][0] - man[0], g_men[i][1] - man[1], g_men[i][2] - man[2]); d < jump) { jump = d; he = i; }
        fresh = 0;
        const bool leapt = he >= 0 && jump >= std::max(5.0, 200.0 * dt) && (in_shot(he) > 0 || g_nmen == 1);
        if (he >= 0 && (leapt || jump < std::max(5.0, 200.0 * dt))) {
            for (int k = 0; k < 3; k++) man[k] = g_men[he][k];
            if (leapt) std::copy(man, man + 3, held);   // the game put him elsewhere (or shows the other one): there at once
            if (he == who || who < 0) g_sight_t = clock_now();   // still the nearest one in the shot (or the shot is of nobody)
            follow();
        }
        if (since(g_moved_t) < 1.0 || since(g_sight_t) < 0.3) return;   // he is gone, or the game shows somebody else: a new seat
    }
    double spread = 0;
    have = who >= 0;
    if (have) {   // the nearest one in the shot, and whoever is close to him
        double lo[3], hi[3]; for (int k = 0; k < 3; k++) man[k] = lo[k] = hi[k] = g_men[who][k];
        for (int i = 0; i < g_nmen; i++) if (std::hypot(g_men[i][0] - man[0], g_men[i][1] - man[1], g_men[i][2] - man[2]) < 5.0)
            for (int k = 0; k < 3; k++) { lo[k] = std::min<double>(lo[k], g_men[i][k]); hi[k] = std::max<double>(hi[k], g_men[i][k]); }
        for (int k = 0; k < 3; k++) q[k] = 0.5 * (lo[k] + hi[k]);
        q[1] += chest; spread = std::hypot(hi[0] - lo[0], hi[2] - lo[2]);
    }
    double bx = cam[0] - q[0], bz = cam[2] - q[2], away = std::hypot(bx, bz);
    if (away < 0.5) { bx = inv[8]; bz = inv[10]; }
    g_seat_yaw = std::atan2(bx, bz);
    const double d = std::clamp(away, 3.0 + 0.7 * spread, 5.5 + 0.7 * spread), seat[3] = {q[0] + d * std::sin(g_seat_yaw), q[1] + 0.4, q[2] + d * std::cos(g_seat_yaw)};
    for (int k = 0; k < 3; k++) { held[k] = have ? man[k] : q[k]; base[k] = seat[k] - held[k]; }
    floor_seat(); g_sight_t = clock_now(); arrive();
}
}  // namespace
// Mode::Window: what lies in the window itself: a little before the nearest fighter in the picture, so nearly nothing comes out of it.
static double g_plane_at = 4.0;
static void window_focus(const double inv[16], double dt) {
    double near = 1e9;
    for (int i = 0; i < g_nmen; i++) {
        const double d[3] = {g_men[i][0] - inv[12], g_men[i][1] - inv[13], g_men[i][2] - inv[14]};
        const double ahead = -(d[0] * inv[8] + d[1] * inv[9] + d[2] * inv[10]), off = std::sqrt(std::max(0.0, d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - ahead * ahead));
        if (ahead > 0.3 && off < 0.7 * ahead + 0.8) near = std::min(near, ahead);
    }
    if (near > 1e8) return;
    const double want = std::clamp(0.85 * near, 0.8, 12.0), r = want / g_plane_at;
    g_plane_at += (want - g_plane_at) * (r > 1.6 || r < 0.6 ? 1.0 : 1.0 - std::exp(-dt / 0.3));   // another shot: at once
}
double window_plane() { return g_plane_at; }
void window_place(int eye, float at[2]) {
    float w, h; window_metres(&w, &h);
    for (int i = 0; i < 2; i++) {
        const double mid = 0.5 * (g_eyes.eye[0].pos[i] + g_eyes.eye[1].pos[i]);
        at[i] = float((std::clamp(mid, -0.4, 0.4) + g_eyes.eye[eye].pos[i] - mid) * 2.0 / (i ? h : w));   // (further aside one would look past the edge of what the game draws)
    }
}
void window_zoom(float z[2]) { const int w = g_window_w, h = g_window_h, s = std::min(w, h); z[0] = float(s) / w; z[1] = float(s) / h; }
void window_matrix(const float eye[2], double plane, const float proj[16], float out[16]) {
    float z[2]; window_zoom(z);
    // the picture of a point at depth w moves with the eye: not at all in the window, as much as the eye itself when it is far away
    std::fill(out, out + 16, 0.f);
    out[0] = z[0]; out[5] = z[1]; out[15] = 1.f; out[12] = eye[0]; out[13] = eye[1];
    out[8] = float(-plane * eye[0]); out[9] = float(-plane * eye[1]);
    out[14] = proj[10] / proj[11]; out[10] = proj[14];   // depth as the game's own projection has it
}
void window_matrix_2d(const float eye[2], double plane, float w, const float vp[4], float out[16]) {
    float z[2]; window_zoom(z);
    for (int i = 0; i < 16; i++) out[i] = i % 5 == 0 ? 1.f : 0.f;
    if (vp) for (int i = 0; i < 2; i++) { out[i * 5] = z[i] * vp[i * 2]; out[12 + i] = z[i] * vp[i * 2 + 1]; }
    if (w > 0) for (int i = 0; i < 2; i++) out[12 + i] += float(eye[i] * (1.0 - plane / w));
}
void set_comfort(Comfort c) { g_comfort = c; }
Comfort comfort() { return g_comfort; }
float edges() { return !g_headset || g_eyes.window || g_comfort == Comfort::Off || burst() || g_edges < 0.02 ? 0.f : float(g_edges); }
void dim_flash(uint8_t c[4]) {
    constexpr int kGrey = 80;
    const int white = std::min({c[0], c[1], c[2]});
    if (g_comfort != Comfort::Off && white > kGrey) for (int i = 0; i < 3; i++) c[i] = uint8_t(c[i] * kGrey / white);
}
static bool in_stage() { return g_stage_ok && scene_drawn() && !burst(); }
bool arena() { return g_headset && mode() == Mode::Arena && in_stage(); }
float stick_turn() { return (mode() == Mode::Arena || g_ok1) && in_stage() ? g_stick_turn.load() : 0.f; }
float view_heading() { return g_view_heading; }
static std::atomic<bool> g_own_dirs{true};
void set_own_directions(bool on) { g_own_dirs = on; }
bool own_directions() { return g_own_dirs; }
void meant_direction(float heading, float rx, float ry, bool attack, float* x, float* z) {
    const float len = std::hypot(rx, ry), s = std::sin(heading), c = std::cos(heading);
    if (len < 1e-3f) { *x = *z = 0.f; return; }
    rx /= len; ry /= len;
    if (attack && std::fabs(ry) < 0.383f) ry = 0.1f;   // straight to the side the game would toss a coin between towards and away: always away
    const float n = std::hypot(rx, ry);
    *x = (rx * c + ry * s) / n; *z = (ry * c - rx * s) / n;
}
bool attack_turn(float* radians) {
    if (!arena()) return false;
    std::lock_guard<std::mutex> lk(g_duel_mu);
    if (!g_duel.target || !g_duel.known()) return false;
    *radians = float(std::remainder(g_cam_now - g_duel.bearing, 360.0 * kRad));
    return true;
}
void attack_stick(float a, float rx, float ry, float* x, float* y) {
    const float raw = std::hypot(rx, ry), len = std::hypot(*x, *y), s = std::sin(a), c = std::cos(a);
    if (raw < 1.f || len < 1.f || std::fabs(ry) < 0.383f * raw) return;   // to the side (0.383: the eight even sectors)
    const float to = (*x * s - *y * c) / len;                       // how far the turned stick points at the opponent: 1 to him, -1 away
    if ((ry < 0.f ? to : -to) >= 0.5f) return;                      // (the game parts the two at 90 degrees; 60 leaves room for its eight directions)
    *x = rx * c - ry * s; *y = rx * s + ry * c;
}
float fade() {
    if (g_shown.window) return 1.f;
    if (g_stale && g_place_ok && since(g_moved_t) < 0.5) return 0.f;   // the picture lacks what only the new place sees
    if (burst()) return 1.f;
    if (g_moving) return float(std::clamp(1.0 - since(g_move_t) / kOut, 0.0, 1.0));
    return g_place_ok ? float(std::clamp((since(g_moved_t) - kDark) / kIn, 0.0, 1.0)) : 1.f;
}
static std::atomic<bool> g_split{false};
void set_hud_split(bool on) { g_split = on; }
bool hud_split() { return g_headset && g_split && (g_hud_around || !(mode() == Mode::Window || g_burst_window)); }
static std::atomic<bool> g_menus_3d{true};
static std::atomic<clk::time_point> g_layers_t{clk::time_point{}};   // the last picture of a menu in layers
void set_menus_3d(bool on) { g_menus_3d = on; }
bool menus_3d() { return g_menus_3d; }
static std::atomic<clk::time_point> g_no_layers_t{clk::time_point{}};
void no_menu_layers() { g_no_layers_t = clock_now(); }
void set_menu_layers(bool on, int at_panel) {
    g_menu_back = on && g_layer0 + at_panel < int(g_parts.size()) ? g_parts[size_t(g_layer0 + at_panel)].lift : 0.f;
    g_layers_t = on ? clock_now() : clk::time_point{};
}
static std::atomic<RoomFn> g_room_fn{nullptr}; static std::atomic<clk::time_point> g_room_t{clk::time_point{}};
void set_room(RoomFn fn) { g_room_fn = fn; g_room_t = clock_now(); }
const Room* room_frame(bool hold) {
    g_room_on = false;
    const RoomFn fn = g_room_fn;
    if (!g_headset || !g_menus_3d || !fn) return nullptr;
    if (hold && since(g_room_t) < 0.5) g_room_t = clock_now();
    const double ago = since(g_room_t);
    if (ago > 0.8) return nullptr;
    g_room.mesh.clear(); g_room.light = 1; g_room.panel = -1; fn(g_room);
    if (hold) g_room.panel = -1;
    static double dim = 1; static clk::time_point t{};   // behind a dialog it is darker
    const double dt = std::min(0.1, since(t)); t = clock_now(); dim += ((hold ? 0.4 : 1.0) - dim) * (1.0 - std::exp(-dt / 0.25));
    g_room.light *= float(dim * std::clamp((0.8 - ago) / 0.5, 0.0, 1.0));
    g_room_on = g_room.sky != nullptr;
    return room_shown();
}
void room_away() { g_room_on = false; }
int room_fade() { return g_room.fade; }
const Room* room_shown() { return g_room_on ? &g_room : nullptr; }
bool room_panel(float pos[3], float quat[4], float size[2]) {
    if (!g_room_on || g_room.panel < 0 || g_room.panel >= hud_parts()) return false;
    const HudPart& p = g_parts[size_t(g_room.panel)]; hud_part_place(p, pos, quat, size);
    const float k = size[0] / p.w, v[2] = {(240.f - p.x - 0.5f * p.w) * k, (p.y + 0.5f * p.h - 136.f) * k}, *q = quat;   // from the part's middle to the picture's
    const float t[3] = {-2 * q[2] * v[1], 2 * q[2] * v[0], 2 * (q[0] * v[1] - q[1] * v[0])};
    pos[0] += v[0] + q[3] * t[0] + q[1] * t[2] - q[2] * t[1]; pos[1] += v[1] + q[3] * t[1] + q[2] * t[0] - q[0] * t[2]; pos[2] += q[3] * t[2] + q[0] * t[1] - q[1] * t[0];
    size[0] = 480 * k; size[1] = 272 * k;
    return true;
}
void room_matrix(int eye, float out[16]) {
    const float none[16] = {}; double m[16]; headset_matrix(g_shown.eye[eye], 1.0, none, m);
    for (int i = 0; i < 16; i++) out[i] = float(m[i]);
}
void begin_picture() {
    g_eyes.window = g_headset && (mode() == Mode::Window || g_burst_window);   // the game's own camera, also in a burst
    g_eyes.burst = g_headset && g_burst && !g_eyes.window; g_eyes.split = g_headset && g_split && (!g_eyes.window || g_hud_around);
    if (g_eyes.window) g_stage_ok = false;   // sphere_visible: before this picture's first camera
    g_eyes.layers = g_headset && g_menus_3d && g_layer0 < int(g_parts.size()) && since(g_layers_t) < 0.5 && since(g_no_layers_t) > 1.0;
}
const Eyes& eyes_now() { return g_eyes; }
void show(const Eyes& e) { g_shown = e.valid ? e : g_eyes; }
const Eyes& eyes_shown() { return g_shown; }
bool arena_stick(float x, float y) {
    if (!g_headset || mode() != Mode::Arena || !scene_drawn() || menu_open()) return false;
    static bool stepped = false;   // one step per push: a smooth turn makes people sick
    const float ax = std::fabs(x), ay = std::fabs(y);
    if (std::max(ax, ay) < 0.4f) stepped = false;
    else if (!stepped && std::max(ax, ay) > 0.7f && !burst()) { stepped = true; if (ax > ay) g_ask_turn += x > 0 ? -1 : 1; else g_ask_near += y > 0 ? 1 : -1; }
    return true;
}
void orbit(float degrees, float distance) { g_cut = true; g_yaw += degrees * kRad; g_near = std::clamp(g_near * distance, 0.25, 2.0); }
static std::atomic<bool> g_menu{false};
void set_menu(bool open) { g_menu = open; }
bool menu_open() { return g_menu; }
bool scene_drawn() { return clock_now() - g_scene_t < std::chrono::milliseconds(500); }
const Config& config() {
    static const Config c = [] {
        Config k;
        k.ipd = env_f("PSPRECOMP_VR_IPD", k.ipd);
        k.screen_dist = env_f("PSPRECOMP_VR_SCREEN_DIST", k.screen_dist);
        k.panel_dist = std::max(0.5f, env_f("PSPRECOMP_VR_PANEL_DIST", k.panel_dist));
        k.world_scale = std::max(0.01f, env_f("PSPRECOMP_VR_WORLD_SCALE", k.world_scale));
        if (const char* e = std::getenv("PSPRECOMP_VR_HEAD"))
            std::sscanf(e, "%f,%f,%f,%f,%f", &k.head[0], &k.head[1], &k.head[2], &k.head[3], &k.head[4]);
        return k;
    }();
    return c;
}

void mul(const double a[16], const double b[16], double out[16]) {
    double r[16];
    for (int c = 0; c < 4; c++) for (int i = 0; i < 4; i++) {
        r[c * 4 + i] = 0;
        for (int k = 0; k < 4; k++) r[c * 4 + i] += a[k * 4 + i] * b[c * 4 + k];
    }
    std::memcpy(out, r, sizeof r);
}

bool invert(const double m[16], double out[16]) {   // Gauss-Jordan with row pivoting
    double a[4][8];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) { a[r][c] = m[c * 4 + r]; a[r][c + 4] = r == c ? 1.0 : 0.0; }
    for (int c = 0; c < 4; c++) {
        int p = c;
        for (int r = c + 1; r < 4; r++) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (!(std::fabs(a[p][c]) > 1e-12)) return false;
        std::swap_ranges(a[c], a[c] + 8, a[p]);
        const double d = a[c][c];
        for (double& v : a[c]) v /= d;
        for (int r = 0; r < 4; r++) if (r != c) { const double f = a[r][c]; for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) out[c * 4 + r] = a[r][c + 4];
    return true;
}

void head_matrix(const float p[5], double out[16]) {
    double t[16], y[16], x[16];
    identity(t); t[12] = -p[2]; t[13] = -p[3]; t[14] = -p[4];
    rot_y(-p[0] * kRad, y); rot_x(-p[1] * kRad, x);   // yaw left and pitch up are positive
    mul(y, t, out); mul(x, out, out);
}

// proj, seen from an eye half an IPD to the side. On a monitor the two pictures are also shifted so that a point at
// screen_dist has no offset; a headset does not want that (its own projection replaces this one).
static void eye_projection(const Config& c, int eye, const double* proj, double scale, double* out) {
    const double h = (eye ? 0.5 : -0.5) * c.ipd / scale;
    double t[16]; identity(t); t[12] = -h;
    mul(proj, t, out);
    if (c.screen_dist > 0.f)
        for (int k = 0; k < 4; k++) out[k * 4] += proj[0] * h / c.screen_dist * proj[k * 4 + 3];
}

struct DepthRange { double base = 0, base_z = 0, near = 0, far = 0; };   // the scene's own depth range
static const DepthRange& depth_range(const float proj[16]) {   // (a projection that has none leaves the last one)
    static thread_local DepthRange g; DepthRange& r = g;
    if (const double n = proj[14] / (proj[10] - 1.0), f = proj[14] / (proj[10] + 1.0); proj[11] != 0.f && n > 0 && f > n && std::isfinite(f)) r = {proj[10], proj[14], n * 0.2, f};
    return r;
}

void headset_matrix(const Eye& e, double scale, const float proj[16], double out[16]) {
    const double x = e.quat[0], y = e.quat[1], z = e.quat[2], w = e.quat[3];
    const double r[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y),    // columns: the eye's axes in the room
                         2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x),
                         2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)};
    double v[16]; identity(v);
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) v[k * 4 + i] = r[i * 3 + k];   // inverse of a rotation: its transpose
        v[12 + i] = -(r[i * 3] * e.pos[0] + r[i * 3 + 1] * e.pos[1] + r[i * 3 + 2] * e.pos[2]) / scale;
    }
    const double l = std::tan(e.fov[0]), rr = std::tan(e.fov[1]), u = std::tan(e.fov[2]), d = std::tan(e.fov[3]);
    double p[16] = {};
    p[0] = 2 / (rr - l); p[8] = (rr + l) / (rr - l); p[5] = 2 / (u - d); p[9] = (u + d) / (u - d); p[11] = -1;
    for (int k = 2; k < 16; k += 4) p[k] = proj[k];   // depth as the game's own projection has it
    // but it cuts off everything nearer than 1 m: from a low camera the floor would end in front of the player's feet
    const auto [base, base_z, near, far] = depth_range(proj);
    if (proj[11] != 0.f && proj[14] != 0.f && proj[14] == base_z) {   // an effect's projection differs in [10] only, to win over what it lies on: the same step in the new range
        p[14] = -2 * far * near / (far - near); p[10] = -(far + near) / (far - near) + (proj[10] - base) * p[14] / base_z;
    }
    mul(p, v, out);
}

static float g_slack = 0;
void set_cull_slack(float slack) { g_slack = slack; }
bool rebase_camera(const float view43[12]) {
    double v[16], inv[16]; from43(view43, v);
    if (!g_stage_ok || !invert(v, inv)) return false;
    double m[16]; mul(g_view, inv, m);   // this camera's space -> the last one's
    mul(g_stage, m, g_stage); std::copy(v, v + 16, g_view); g_planes_ok = false;
    static clk::time_point cut{}; static unsigned shown = 0;   // the viewer's place is found again a few pictures after a cut (burst_seat): what is recorded until then must hold all of the new shot
    if (m[12] * m[12] + m[13] * m[13] + m[14] * m[14] >= 2.0 * 2.0 || m[0] + m[5] + m[10] <= 2.8 || g_reseat.exchange(false)) cut = clock_now(), shown = g_shows;   // 2 m, 26 degrees
    return since(cut) > 0.3 && g_shows - shown > 8 && g_heard_n == g_speakers;   // (a loading hitch can outlast the time: pictures shown count too)
}
bool sphere_visible(const float c[3], float radius) {
    if (!g_headset || !g_stage_ok || !g_eyes.valid) return true;
    const double scale = mode() == Mode::Arena ? config().world_scale : 1.0;
    if (!g_planes_ok) {
        g_planes_ok = true;
        const float none[16] = {};
        for (int e = 0; e < 2; e++) {
            double m[16]; headset_matrix(g_eyes.eye[e], scale, none, m); mul(m, g_stage, m);
            for (int k = 0; k < 4; k++) {   // w + x, w - x, w + y, w - y >= 0
                double* p = g_plane[e][k]; const int row = k / 2; const double s = k % 2 ? -1.0 : 1.0;
                for (int i = 0; i < 4; i++) p[i] = m[i * 4 + 3] + s * m[i * 4 + row];
                const double l = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
                for (int i = 0; i < 4; i++) p[i] /= l;
            }
        }
    }
    if (g_slack > 0) {   // the head is where this space's origin would be after the stage: its distance from the sphere
        double d = 0; for (int i = 0; i < 3; i++) { const double q = g_stage[i] * c[0] + g_stage[4 + i] * c[1] + g_stage[8 + i] * c[2] + g_stage[12 + i] - g_eyes.eye[0].pos[i] / scale; d += q * q; }
        radius += g_slack * float(std::sqrt(d));
    }
    for (const auto& eye : g_plane) {
        bool in = true;
        for (const auto& p : eye) in = in && p[0] * c[0] + p[1] * c[1] + p[2] * c[2] + p[3] > -radius;
        if (in) return true;
    }
    return false;
}

bool sight(const float V[12], float eye[3], float chest[3], float foe[3]) {
    if (!g_headset || !g_stage_ok || !g_eyes.valid || g_eyes.burst || g_eyes.window || !(mode() == Mode::Arena || g_ok1)) return false;
    { std::lock_guard<std::mutex> lk(g_duel_mu); if (!g_duel.known()) return false; for (int i = 0; i < 3; i++) { chest[i] = g_duel.me[i] + (i == 1 ? 1.f : 0.f); foe[i] = g_duel.target ? g_duel.foe[i] + (i == 1 ? 1.f : 0.f) : chest[i]; } }
    double v[16], m[16], d[3]; identity(v);
    for (int c = 0; c < 4; c++) for (int r = 0; r < 3; r++) v[c * 4 + r] = V[c * 3 + r];
    mul(g_stage, v, m);   // world -> room
    const double scale = mode() == Mode::Arena ? config().world_scale : 1.0;
    for (int i = 0; i < 3; i++) d[i] = 0.5 * (g_eyes.eye[0].pos[i] + g_eyes.eye[1].pos[i]) / scale - m[12 + i];
    for (int i = 0; i < 3; i++) eye[i] = float(m[i * 4] * d[0] + m[i * 4 + 1] * d[1] + m[i * 4 + 2] * d[2]);
    return true;
}

void tag_matrix(int eye, const float proj[16], float x, float y, float w, float out[16], const float* anchor) {
    const double z = w / proj[11];
    const double v[4] = {(x * w - proj[8] * z) / proj[0], (y * w - proj[9] * z) / proj[5], z, 1.0};
    double s[4] = {};
    if (g_stage_ok) for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) s[i] += g_stage[k * 4 + i] * v[k];
    else std::copy(v, v + 4, s);
    double q[16] = {}, m[16]; const float none[16] = {};
    q[0] = w / proj[0]; q[5] = w / proj[5];
    q[12] = s[0] - (anchor ? anchor[0] : x) * q[0]; q[13] = s[1] - (anchor ? anchor[1] : y) * q[5]; q[14] = s[2]; q[15] = 1.0;
    headset_matrix(g_eyes.eye[eye], mode() == Mode::Arena ? config().world_scale : 1.0, none, m);
    mul(m, q, m);
    for (int i = 0; i < 16; i++) out[i] = static_cast<float>(i % 4 == 2 ? 0.0 : m[i]);
}

static double g_shot_depth = 4.0;
void set_shot_depth(double m) { g_shot_depth = m; }
void shot_matrix(int eye, bool flat, const float proj[16], float out[16]) {
    const double kDepth = g_shot_depth;
    float pos[3], quat[4]; hud_place(0, 0, 0, pos, quat);
    double turn[16], q[16] = {}, m[16]; const float none[16] = {};
    rot_y(2.0 * std::atan2(quat[1], quat[3]), turn);   // the game's camera stands where the player does and looks where the HUD is
    for (int i = 0; i < 3; i++) turn[12 + i] = pos[i];
    const double zw = 1.0 / proj[11];   // clip -> view space: flat (x, y, any, 1), else (x, y, 1, w) as in scene_matrix
    q[0] = 1.0 / proj[0]; q[5] = 1.0 / proj[5];
    if (flat) { q[0] *= kDepth; q[5] *= kDepth; q[12] = -proj[8] * zw * kDepth / proj[0]; q[13] = -proj[9] * zw * kDepth / proj[5]; q[14] = zw * kDepth; q[15] = 1.0; }
    else { q[11] = 1.0; q[12] = -proj[8] * zw / proj[0]; q[13] = -proj[9] * zw / proj[5]; q[14] = zw; }
    headset_matrix(g_eyes.eye[eye], 1.0, none, m); mul(m, turn, m); mul(m, q, m);
    for (int i = 0; i < 16; i++) out[i] = static_cast<float>(i % 4 == 2 ? 0.0 : m[i]);
}

static bool facing(double n[3], bool upright, double r[3], double u[3]) {   // n: towards the viewer, made one long; r right, u up
    if (upright) n[1] = 0;
    const double dist = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), flat = std::hypot(n[0], n[2]);
    if (flat < 1e-3) return false;
    for (int i = 0; i < 3; i++) n[i] /= dist;
    r[0] = n[2] * dist / flat; r[1] = 0; r[2] = -n[0] * dist / flat;
    u[0] = n[1] * r[2]; u[1] = n[2] * r[0] - n[0] * r[2]; u[2] = -n[1] * r[0];
    return true;
}
constexpr double kBefore = 0.8;   // metres a damage number stands before the place it is told: out of the body that was hit
// In the window the mark goes the way of the scene (window_matrix), its place and each of its directions. It lies straight in the picture; an upright
// one turns to the game's camera.
static bool window_mark(int eye, const float V[12], const float P[16], const WorldMark& mark, float out[16]) {
    double v[3], axis[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; const bool line = !mark.line.empty();
    if (line) for (int c = 0; c < 9; c++) axis[c / 3][c % 3] = V[c];   // the world's own
    for (int j = 0; j < 3; j++) v[j] = mark.pos[0] * V[j] + mark.pos[1] * V[3 + j] + mark.pos[2] * V[6 + j] + V[9 + j];
    if (mark.solid()) { const double f = 1.0 - std::min(0.4, kBefore / std::max(1e-3, std::fabs(v[2]))); for (double& c : v) c *= f; }
    double w = P[11] * v[2] + P[15], x = P[0] * v[0] + P[8] * v[2] + P[12], y = P[5] * v[1] + P[9] * v[2] + P[13];
    if (w < 0.3 && !line) return false;
    if (mark.upright) {
        double n[3], r[3], u[3];
        for (int i = 0; i < 3; i++) n[i] = -(V[i * 3] * v[0] + V[i * 3 + 1] * v[1] + V[i * 3 + 2] * v[2]);   // the camera is the view's origin
        if (!facing(n, true, r, u)) return false;
        for (int j = 0; j < 3; j++) { const auto in_view = [&](const double* d) { return d[0] * V[j] + d[1] * V[3 + j] + d[2] * V[6 + j]; }; axis[0][j] = in_view(r); axis[1][j] = in_view(u); axis[2][j] = in_view(n); }
    }
    float at[2], z[2], m[16]; window_place(eye, at); window_zoom(z); window_matrix(at, window_plane(), P, m);
    const double ex = 0.95 / z[0], ey = 0.88 / z[1];
    if (mark.keep && (std::fabs(x) > ex * w || std::fabs(y) > ey * w)) {   // at the edge, in the window's own plane
        const double p = window_plane(); x = p * std::clamp(x / w, -ex, ex); y = p * std::clamp(y / w, -ey, ey); w = p;
    }
    const double k = line ? 1.0 : mark.angle > 0 ? mark.angle * w : mark.size;   // (the least size is for a viewer among the fighters)
    for (int c = 0; c < 4; c++) {
        const double* e = axis[c < 3 ? c : 0];
        const double q[3] = {c == 3 ? x : k * (P[0] * e[0] + P[8] * e[2]), c == 3 ? y : k * (P[5] * e[1] + P[9] * e[2]), c == 3 ? w : k * P[11] * e[2]};
        for (int i = 0; i < 4; i++) out[c * 4 + i] = i == 2 && !mark.solid() ? 0.f : float(m[i] * q[0] + m[4 + i] * q[1] + (c == 3 ? m[8 + i] : 0.f) + m[12 + i] * q[2]);
    }
    return true;
}
bool mark_matrix(int eye, const float view43[12], const float proj[16], const WorldMark& mark, float out[16]) {
    if (g_headset && g_eyes.window) return window_mark(eye, view43, proj, mark, out);
    if (!g_headset || !g_stage_ok) return false;
    const double scale = mode() == Mode::Arena ? config().world_scale : 1.0;
    double v[4] = {0, 0, 0, 1}, s[3] = {}, n[3], r[3], u[3];
    for (int j = 0; j < 3; j++) v[j] = mark.pos[0] * view43[j] + mark.pos[1] * view43[3 + j] + mark.pos[2] * view43[6 + j] + view43[9 + j];
    for (int i = 0; i < 3; i++) for (int k = 0; k < 4; k++) s[i] += g_stage[k * 4 + i] * v[k];
    for (int i = 0; i < 3; i++) n[i] = 0.5 * (g_eyes.eye[0].pos[i] + g_eyes.eye[1].pos[i]) / scale - s[i];   // the same for both eyes
    double dist = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    const bool line = !mark.line.empty();
    if (line) for (int i = 0; i < 3; i++) { r[i] = u[i] = n[i] = 0; for (int j = 0; j < 3; j++) { r[i] += g_stage[j * 4 + i] * view43[j]; u[i] += g_stage[j * 4 + i] * view43[3 + j]; n[i] += g_stage[j * 4 + i] * view43[6 + j]; } }   // the world's axes
    else if (dist < 0.6 || !facing(n, mark.upright, r, u)) return false;
    if (mark.solid()) { const double b = std::min(kBefore, 0.4 * dist); for (int i = 0; i < 3; i++) s[i] += b * n[i]; dist -= b; }
    const double k = line ? 1.0 : std::max<double>(mark.size, mark.angle * dist);
    double q[16] = {}, m[16]; const float none[16] = {};
    for (int i = 0; i < 3; i++) { q[i] = k * r[i]; q[4 + i] = k * u[i]; q[8 + i] = k * n[i]; q[12 + i] = s[i]; }
    q[15] = 1.0;
    headset_matrix(g_eyes.eye[eye], scale, mark.solid() ? proj : none, m); mul(m, q, m);   // (with the depth the scene has there)
    for (int i = 0; i < 16; i++) out[i] = static_cast<float>(i % 4 == 2 && !mark.solid() ? 0.0 : m[i]);
    return true;
}

void panel_metres(float* w, float* h) {
    *h = static_cast<float>(2 * config().panel_fill * config().panel_dist * std::tan(22.5 * kRad)); *w = *h * 480.f / 272.f;
}

bool sheet_turn(const double stage[16], const double viewer[3], const float at[3], double out[16]) {
    static double of[16], inv[16]; static bool ok = false;   // (render thread) one camera a picture, and many sheets
    if (std::memcmp(of, stage, sizeof of) || !ok) { std::memcpy(of, stage, sizeof of); ok = invert(stage, inv); }
    if (!ok) return false;
    double x[3], y[3], z[3], l = 0;
    for (int i = 0; i < 3; i++) { z[i] = inv[i] * viewer[0] + inv[4 + i] * viewer[1] + inv[8 + i] * viewer[2] + inv[12 + i] - at[i]; y[i] = inv[4 + i]; l += z[i] * z[i]; }   // to the viewer; up
    if (l < 1e-6) return false;
    for (double& v : z) v /= std::sqrt(l);
    for (int i = 0; i < 3; i++) x[i] = y[(i + 1) % 3] * z[(i + 2) % 3] - y[(i + 2) % 3] * z[(i + 1) % 3];
    l = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    if (l < 0.05) return false;   // straight above or below: no telling which way is up
    for (double& v : x) v /= l;
    for (int i = 0; i < 3; i++) y[i] = z[(i + 1) % 3] * x[(i + 2) % 3] - z[(i + 2) % 3] * x[(i + 1) % 3];
    identity(out);
    for (int i = 0; i < 3; i++) { out[i] = x[i]; out[4 + i] = y[i]; out[8 + i] = z[i]; out[12 + i] = at[i] - x[i] * at[0] - y[i] * at[1] - z[i] * at[2]; }
    return true;
}

void scene_matrix(const Config& c, int eye, const double head[16], const double* stage, const float proj[16], float out[16], const float* sheet) {
    double p[16], m[16];
    for (int i = 0; i < 16; i++) p[i] = proj[i];
    // (clip x, clip y, 1, clip w) -> view space. Not from clip z: z and w are nearly equal far away, and the lost digits
    // made ground shadows flicker through the floor.
    double inv[16] = {}; const double zw = 1.0 / p[11];
    inv[0] = 1.0 / p[0]; inv[5] = 1.0 / p[5]; inv[11] = 1.0;
    inv[12] = -p[8] * zw / p[0]; inv[13] = -p[9] * zw / p[5]; inv[14] = zw;
    double hd[16]; std::memcpy(hd, head, sizeof hd);
    const double scale = stage && mode() == Mode::Arena ? c.world_scale : 1.0;
    if (g_headset) headset_matrix(g_eyes.eye[eye], scale, proj, m);
    else {
        for (int i = 12; i < 15; i++) hd[i] /= scale;
        eye_projection(c, eye, p, scale, m);
        mul(m, hd, m);
    }
    if (stage) mul(m, stage, m);
    if (stage && sheet && g_headset) {   // the middle of the head: both eyes see the sheet the same way round
        double v[3], turn[16]; for (int i = 0; i < 3; i++) v[i] = (g_eyes.eye[0].pos[i] + g_eyes.eye[1].pos[i]) / 2 / scale;
        if (sheet_turn(stage, v, sheet, turn)) mul(m, turn, m);
    }
    mul(m, inv, m);
    for (int i = 0; i < 16; i++) out[i] = static_cast<float>(m[i]);
}

void stand_sprite(const float p[16], float w, float* const c[4]) {
    double turn[16]; bool turned = false;
    const double z = w / p[11];
    const auto view = [&](const float* q, double v[2]) { for (int i = 0; i < 2; i++) v[i] = (q[i] * w - p[8 + i] * z) / p[i * 5]; };
    if (g_headset && g_stage_ok && !g_eyes.window && p[11] != 0.f) {
        double a[2], b[2]; view(c[0], a); view(c[2], b);
        const float at[3] = {float((a[0] + b[0]) / 2), float((a[1] + b[1]) / 2), float(z)};
        const double scale = mode() == Mode::Arena ? config().world_scale : 1.0;
        double v[3]; for (int i = 0; i < 3; i++) v[i] = (g_eyes.eye[0].pos[i] + g_eyes.eye[1].pos[i]) / 2 / scale;
        turned = sheet_turn(g_stage, v, at, turn);
    }
    for (int k = 0; k < 4; k++) {
        float* q = c[k]; double v[3] = {0, 0, z};
        if (!turned) { for (int i = 0; i < 3; i++) q[i] *= w; q[3] = w; continue; }
        view(q, v);
        double t[3]; for (int i = 0; i < 3; i++) t[i] = turn[i] * v[0] + turn[4 + i] * v[1] + turn[8 + i] * v[2] + turn[12 + i];
        q[0] = float(p[0] * t[0] + p[8] * t[2]); q[1] = float(p[5] * t[1] + p[9] * t[2]); q[2] = float(p[10] * t[2] + p[14]); q[3] = float(p[11] * t[2]);
    }
}

void panel_matrix(const Config& c, int eye, const double head[16], const float vp[4], float out[16]) {
    // A fixed 45 degree projection, so the panel does not breathe when the game zooms. Only x, y and w matter.
    double p[16] = {}; p[5] = 1.0 / std::tan(22.5 * kRad); p[0] = p[5] * 272.0 / 480.0; p[10] = -1.0; p[11] = -1.0;
    const double d = c.panel_dist, f = c.panel_fill;
    double q[16] = {};   // the draw's clip space -> the panel in viewer space, homogeneous
    q[0] = f * d / p[0] * vp[0]; q[12] = f * d / p[0] * vp[1];
    q[5] = f * d / p[5] * vp[2]; q[13] = f * d / p[5] * vp[3];
    q[14] = -d; q[15] = 1.0;
    double m[16];
    if (g_headset) { const float none[16] = {}; headset_matrix(g_eyes.eye[eye], 1.0, none, m); }
    else { eye_projection(c, eye, p, 1.0, m); mul(m, head, m); }
    mul(m, q, m);
    // The draw keeps its own depth value (w is about d times what it was).
    m[2] = m[6] = m[14] = 0.0; m[10] = d;
    for (int i = 0; i < 16; i++) out[i] = static_cast<float>(m[i]);
}

void begin_list() {
    static const float sway = env_f("PSPRECOMP_VR_HEAD_SWAY", 0.f);   // test aid: the head turns by this many degrees each way
    static const auto t0 = clock_now();
    float p[5]; std::memcpy(p, config().head, sizeof p);
    if (sway != 0.f) p[0] += sway * std::sin(std::chrono::duration<float>(clock_now() - t0).count() * 2.f);
    head_matrix(p, g_head);
}

void note_fighter(const float p[3]) {
    for (int i = 0; i < 3; i++) { g_lo[i] = g_box ? std::min(g_lo[i], p[i]) : p[i]; g_hi[i] = g_box ? std::max(g_hi[i], p[i]) : p[i]; }
    g_box = true;
    for (int i = 0; i < g_nmen; i++) if (std::hypot(g_men[i][0] - p[0], g_men[i][1] - p[1], g_men[i][2] - p[2]) < 0.6f) return;   // another piece of the same one
    if (g_nmen < int(std::size(g_men))) std::copy(p, p + 3, g_men[g_nmen++]);
}

void set_camera(const float view43[12]) {
    double v[16], inv[16], t[16], ry[16], rx[16];
    from43(view43, v);
    const auto now = clock_now();
    g_scene_t = now;
    if (!invert(v, inv)) return;
    std::copy(v, v + 16, g_view);
    g_cam_yaw = std::atan2(inv[8], inv[10]);
    if (g_new_view.exchange(false)) g_stage_ok = g_anchor_ok = g_ok1 = g_place_ok = g_moving = false, g_cut = true;
    const double dt = std::min(0.1, std::chrono::duration<double>(now - g_t).count());
    g_t = now;
    struct Clear { ~Clear() { g_nmen = 0; } } clear;
    if (g_eyes.window) { g_stage_ok = g_place_ok = g_moving = g_ok1 = g_anchor_ok = g_box = false; g_stick_turn = 0.f; g_cut = true; window_focus(inv, dt); return; }
    static bool was_burst = false;
    if (g_eyes.burst != was_burst) { was_burst = g_eyes.burst; g_place_ok = g_moving = g_anchor_ok = g_ok1 = false; }
    auto stand = [&](const double at[3], double yaw) {
        if (!g_eyes.burst) note_motion(at, yaw, dt); else { g_edges = 0; g_cut = true; }
        identity(t); for (int i = 0; i < 3; i++) t[12 + i] = -at[i];
        rot_y(-yaw, ry); mul(ry, t, g_stage); mul(g_stage, inv, g_stage);
        g_stage_ok = true; g_planes_ok = false;
    };
    const auto focus = [&](const double at[3], double yaw) {   // the text's distance: the fighters as the viewer at `at` sees them
        double men[24][3]; const double s = std::sin(yaw), c = std::cos(yaw);
        for (int i = 0; i < g_nmen; i++) { const double x = g_men[i][0] - at[0], z = g_men[i][2] - at[2]; men[i][0] = x * c - z * s; men[i][1] = g_men[i][1] - at[1]; men[i][2] = x * s + z * c; }
        g_text_at = text_distance(g_text_at, men, g_nmen, 2.5, dt);
    };
    static const bool dbg = std::getenv("PSPRECOMP_VR_LOG") != nullptr; static int nlog = 0;
    const bool say = dbg && ++nlog % 15 == 0;
    if (g_eyes.burst) {
        burst_seat(inv, dt); g_box = false;
        stand(g_seat, g_seat_yaw); focus(g_seat, g_seat_yaw);
        if (say) std::fprintf(stderr, "[VRTEXT] at %.2f m\n", g_text_at);
        if (say) std::fprintf(stderr, "[VRP] burst: game's camera %.1f,%.1f,%.1f looks %.2f,%.2f,%.2f, %d fighters, first %.1f,%.1f,%.1f, seat %.1f,%.1f,%.1f heading %.0f\n", inv[12], inv[13], inv[14], -inv[8], -inv[9], -inv[10], g_nmen, g_men[0][0], g_men[0][1], g_men[0][2], g_seat[0], g_seat[1], g_seat[2], g_seat_yaw / kRad);
        return;
    }
    if (mode() == Mode::GameCamera) {   // headset: the camera's place and heading, but the horizon stays level (the head does the pitch)
        if (!g_headset) return;
        Duel duel; { std::lock_guard<std::mutex> lk(g_duel_mu); duel = g_duel; }
        const bool rests = rest_seat(inv, duel, dt);
        stand(rests ? g_seat1 : inv + 12, rests ? g_yaw1 : g_cam_yaw); focus(rests ? g_seat1 : inv + 12, rests ? g_yaw1 : g_cam_yaw);
        g_stick_turn = rests ? float(std::remainder(g_cam_yaw - g_yaw1, 360.0 * kRad)) : 0.f;
        if (!rests) g_place_ok = g_moving = false;
        if (say) std::fprintf(stderr, "[VRP] view 1 %s: game's camera %.2f,%.2f,%.2f heading %.0f, seat %.2f,%.2f,%.2f heading %.0f, fighter %.1f,%.1f,%.1f, edges %.2f\n", rests ? "rests" : "follows", inv[12], inv[13], inv[14], g_cam_yaw / kRad, g_seat1[0], g_seat1[1], g_seat1[2], g_yaw1 / kRad, duel.me[0], duel.me[1], duel.me[2], g_edges);
        return;
    }
    if (const int t = g_ask_turn.exchange(0), z = g_ask_near.exchange(0); t || z) orbit(30.f * t, float(std::pow(0.8, z)));
    Duel duel; { std::lock_guard<std::mutex> lk(g_duel_mu); duel = g_duel; }
    bool step = false, near_me = false;
    if (g_headset && duel.known()) {
        near_me = true;
        step = face_target(duel);
        if (!duel.target && g_box) for (int i = 0; i < 3; i++) duel.foe[i] = g_lo[i] + g_hi[i] - duel.me[i];   // no lock: towards the middle of all on stage
        if (duel.target || g_box) {   // the fight is between these two; the view turns about a point at most 4 m from the player's fighter, or he would swing out of sight when the target is far off
            const double d[3] = {duel.foe[0] - duel.me[0], duel.foe[1] - duel.me[1], duel.foe[2] - duel.me[2]}, f = std::min(1.0, 8.0 / std::max(1e-3, std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])));
            for (int i = 0; i < 3; i++) { const double e = duel.me[i] + f * d[i]; g_lo[i] = std::min<double>(duel.me[i], e); g_hi[i] = std::max<double>(duel.me[i], e); }
            g_box = true;
        }
        if (say) std::fprintf(stderr, "[VRP] fighter %.1f,%.1f,%.1f target %X %.1f,%.1f,%.1f heading %.0f, game's camera %.0f, distance %.1f, edges %.2f%s\n", duel.me[0], duel.me[1], duel.me[2], duel.target, duel.foe[0], duel.foe[1], duel.foe[2], g_yaw / kRad, g_cam_yaw / kRad, g_dist, g_edges, duel.busy ? ", in a move" : "");
    } else g_place_ok = g_moving = false;
    if (g_box) {
        double c[3], ext = 0, jump = 0;
        for (int i = 0; i < 3; i++) { c[i] = 0.5 * (g_lo[i] + g_hi[i]); ext += (g_hi[i] - g_lo[i]) * (g_hi[i] - g_lo[i]); jump += (c[i] - g_anchor[i]) * (c[i] - g_anchor[i]); }
        if (near_me) c[1] = duel.me[1] + std::clamp(c[1] - duel.me[1], -1.5, 1.5);   // stay at the height of the player's fighter
        c[1] += 1.0;
        // far enough to see both when they stand side by side, and behind the nearer one when they stand in line with the view
        const double yaw = g_anchor_ok || step ? g_yaw : g_cam_yaw, off = g_anchor_ok && !step ? (c[0] - g_anchor[0]) * std::sin(yaw) + (c[2] - g_anchor[2]) * std::cos(yaw) : 0.0;
        const double depth = 0.5 * (std::fabs((g_hi[0] - g_lo[0]) * std::sin(yaw)) + std::fabs((g_hi[2] - g_lo[2]) * std::cos(yaw))) + std::max(0.0, off);
        const double want = std::clamp(std::max(4.0 + 0.5 * std::sqrt(ext), depth + 8.0), 6.0, 60.0);
        if (!g_anchor_ok || step || jump > 60.0 * 60.0) {   // a new fight: start behind the game's camera
            std::copy(c, c + 3, g_anchor); g_dist = want; g_yaw = yaw; g_anchor_ok = true;
        }
        const double k = 1.0 - std::exp(-dt / 1.0);
        for (int i = 0; i < 3; i++) g_anchor[i] += (c[i] - g_anchor[i]) * k;
        g_dist += (want - g_dist) * (want > g_dist ? 1.0 - std::exp(-dt / 0.3) : k);   // back off quickly, come closer slowly
        g_box = false;
    }
    if (!g_anchor_ok) return;
    identity(t); for (int i = 0; i < 3; i++) t[12 + i] = -g_anchor[i];
    rot_y(-g_yaw, ry); rot_x(15.0 * kRad, rx);   // looking down on the fight a little
    mul(ry, t, g_stage);
    const double dist = g_dist * g_near;
    if (g_headset) { g_stage[13] -= std::min(2.8, dist * std::sin(15.0 * kRad)); g_stage[14] -= dist * std::cos(15.0 * kRad); }   // the same place, floor level
    else { mul(rx, g_stage, g_stage); g_stage[14] -= dist; }
    mul(g_stage, inv, g_stage);
    g_stage_ok = true; g_planes_ok = false;
    double seen[16], at[3]; mul(g_stage, v, seen);
    for (int i = 0; i < 3; i++) at[i] = -(seen[i * 4] * seen[12] + seen[i * 4 + 1] * seen[13] + seen[i * 4 + 2] * seen[14]);
    note_motion(at, g_yaw, dt); focus(at, g_yaw);
    g_stick_turn = float(std::remainder(g_cam_yaw - g_yaw, 360.0 * kRad)); g_cam_now = g_cam_yaw; g_view_heading = float(g_yaw);
}

void edge_mesh(float s, std::vector<MarkVertex>& out) {
    constexpr int kSides = 32;
    const float in = 1.1f - 0.45f * s, wide = 0.45f, dark = std::min(1.f, 2.5f * s);   // fast: clear up to 33 degrees from the middle, black from 48
    const float r[5] = {in, in + wide / 3, in + wide * 2 / 3, in + wide, 6.f}, a[5] = {0, 0.26f, 0.74f, 1, 1};   // (6: outside every eye's corners)
    for (int k = 0; k < 4; k++) for (int i = 0; i < kSides; i++) {
        const auto at = [&](int ring, int side) { const double t = side * 360.0 * kRad / kSides; return MarkVertex{r[ring] * float(std::cos(t)), r[ring] * float(std::sin(t)), 0, uint32_t(a[ring] * dark * 255.f + 0.5f) << 24}; };
        const MarkVertex p = at(k, i), q = at(k, i + 1), u = at(k + 1, i + 1), v = at(k + 1, i);
        out.insert(out.end(), {p, q, u, p, u, v});
    }
}

// A picture has hundreds of batches and a handful of projections: the last few matrices of each eye are kept with all they were made from.
static void scene_matrix_kept(int eye, const float proj[16], float out[16]) {
    struct From { Eye eye; float proj[16]; DepthRange range; double stage[16], scale; };
    struct Kept { From from; float m[16]; bool ok = false; };
    static Kept kept[2][4]; static int next[2] = {};
    const DepthRange& range = depth_range(proj);
    const double scale = mode() == Mode::Arena ? config().world_scale : 1.0;
    for (const Kept& k : kept[eye])
        if (k.ok && !std::memcmp(k.from.proj, proj, sizeof k.from.proj) && !std::memcmp(&k.from.range, &range, sizeof range) && !std::memcmp(&k.from.eye, &g_eyes.eye[eye], sizeof(Eye))
            && !std::memcmp(k.from.stage, g_stage, sizeof g_stage) && k.from.scale == scale) { std::memcpy(out, k.m, sizeof k.m); return; }
    Kept& k = kept[eye][next[eye]++ & 3];
    k.ok = true; k.from.eye = g_eyes.eye[eye]; std::memcpy(k.from.proj, proj, sizeof k.from.proj); k.from.range = range; std::memcpy(k.from.stage, g_stage, sizeof g_stage); k.from.scale = scale;
    scene_matrix(config(), eye, g_head, g_stage, proj, k.m, nullptr); std::memcpy(out, k.m, sizeof k.m);
}

void eye_matrix(Kind kind, int eye, const float proj[16], const float vp[4], float out[16], const float* sheet) {
    if (kind == Kind::Scene && g_headset && g_stage_ok && !sheet) scene_matrix_kept(eye, proj, out);
    else if (kind == Kind::Scene) scene_matrix(config(), eye, g_head, g_stage_ok ? g_stage : nullptr, proj, out, sheet);
    else if (kind == Kind::Panel) panel_matrix(config(), eye, g_head, vp, out);
    else for (int i = 0; i < 16; i++) out[i] = i % 5 == 0 ? 1.f : 0.f;
    if (kind == Kind::Edges) {   // tangents -> this eye's picture, whose middle is not straight ahead
        const float* f = g_eyes.eye[eye].fov; const float l = std::tan(f[0]), r = std::tan(f[1]), u = std::tan(f[2]), d = std::tan(f[3]);
        out[0] = 2 / (r - l); out[12] = -(r + l) / (r - l); out[5] = 2 / (u - d); out[13] = -(u + d) / (u - d);
    }
}

}  // namespace psp_vr
