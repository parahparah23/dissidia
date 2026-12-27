// The title menu in a headset: its pieces (vr_hud.cpp title_part) stand in Cosmos's Sanctuary, a bright sky over shallow water, with crystals and drifting
// lights around the player. The other menus stand in the same place, with their own layers in front of it (dissidia_vr_place).
// Everything here is a function of the time since the place came up, so it runs as smoothly as pictures are shown.
#include "psp_vr.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <vector>

extern const int kVrTitleRows, kVrTitleFade;   // vr_hud.cpp: their numbers among its parts
namespace {
using clk = std::chrono::steady_clock;
std::atomic<clk::time_point> g_place{clk::time_point{}}, g_place_last{clk::time_point{}}, g_start{clk::time_point{}}, g_last{clk::time_point{}}, g_figures{clk::time_point{}}, g_rows{clk::time_point{}};   // written by the game's thread
constexpr float kWater = -1.6f, kPi = 3.14159265f;
double age(const std::atomic<clk::time_point>& t) { const auto v = t.load(); return v == clk::time_point{} ? -1.0 : std::chrono::duration<double>(clk::now() - v).count(); }
float come(double t, double over) { const float k = float(std::clamp(1.0 - t / over, 0.0, 1.0)); return t < 0 ? 0.f : 1.f - k * k * k; }   // 0 -> 1, fast, then slowly to rest

// param 0: time, seconds since the figures came (< 0: not yet), height of the water, -
const char* const kSky = R"GLSL(
in vec3 v_dir;
uniform vec4 u_eye;
uniform vec4 u_p[4];
out vec4 o_color;
float hash(vec2 p) { p = fract(p * vec2(0.1031, 0.1130)); p += dot(p, p.yx + 33.33); return fract((p.x + p.y) * p.x); }
float noise(vec2 p) {
    vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);
}
const vec3 kHorizon = vec3(0.80, 0.84, 0.90);
vec3 sky(vec3 d, float detail) {
    float up = max(d.y, 0.0);
    vec3 c = mix(kHorizon, vec3(0.27, 0.39, 0.66), pow(up, 0.6));
    vec2 q = d.xz / (up + 0.22) * 1.3 + vec2(u_p[0].x * 0.012, 0.0);
    float cloud = noise(q) * 0.55 + (detail > 0.5 ? noise(q * 2.3 + 7.0) * 0.28 + noise(q * 5.1 + 3.0) * 0.17 : 0.22);
    c = mix(c, vec3(0.90, 0.92, 0.96), smoothstep(0.45, 0.85, cloud) * 0.55 * smoothstep(0.02, 0.25, up));
    float ahead = max(dot(d, normalize(vec3(0.0, 0.10, -1.0))), 0.0);
    float flash = u_p[0].y < 0.0 ? 0.0 : exp(-u_p[0].y * 1.1);
    c += vec3(0.15, 0.13, 0.08) * (pow(ahead, 5.0) + flash * pow(ahead, 2.0));   // light behind the logo, brighter for a moment when the figures come
    return c;
}
float rings(vec2 p, float t) { float r = length(p), at = t * 1.5; return t < 0.0 ? 0.0 : sin((r - at) * 7.0) * exp(-abs(r - at) * 1.6) * exp(-t * 0.28); }
void main() {
    vec3 d = normalize(v_dir), c;
    if (d.y >= 0.0) c = sky(d, 1.0);
    else {
        float high = max(u_eye.y - u_p[0].z, 0.25), t = high / max(-d.y, 0.002), time = u_p[0].x;
        vec2 p = u_eye.xz + d.xz * t;
        float near = exp(-t * 0.09);
        vec2 n = vec2(noise(p * 1.7 + vec2(time * 0.22, time * 0.13)) - 0.5, noise(p * 1.9 - vec2(time * 0.17, time * 0.2) + 19.0) - 0.5) * 0.16;
        float r = rings(p - vec2(-2.4, -6.8), u_p[0].y) + rings(p - vec2(3.0, -8.2), u_p[0].y - 0.35) + 0.6 * rings(p - vec2(0.0, -3.2), mod(time, 9.0));
        n += normalize(p - vec2(0.0, -6.0) + vec2(0.001)) * r * 0.10;
        n *= near;
        vec3 m = reflect(d, normalize(vec3(n.x, 1.0, n.y))); m.y = abs(m.y);
        float clear = pow(1.0 - min(-d.y, 1.0), 2.5);
        c = mix(vec3(0.34, 0.46, 0.63), sky(m, 0.0), 0.35 + 0.65 * clear);
        c += vec3(0.10) * max(r, 0.0) * near;
        c = mix(kHorizon, c, exp(-t * 0.035));
    }
    o_color = vec4(clamp(c + vec3((hash(gl_FragCoord.xy) - 0.5) / 160.0), 0.0, 1.0) * u_eye.w, 1.0);
}
)GLSL";

uint32_t rgba(float r, float g, float b, float a) {
    const auto c = [](float v) { return uint32_t(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
    return c(r) | c(g) << 8 | c(b) << 16 | c(a) << 24;
}
float dice(int i, int k) { const float v = std::sin(float(i) * 12.9898f + float(k) * 78.233f) * 43758.547f; return v - std::floor(v); }
// A place at this heading (0: ahead, right positive). The pieces are always in front of what is drawn here, so ahead of the player it stands behind all of them.
bool ahead(float a) { return std::fabs(std::remainder(a, 2 * kPi)) < 0.75f; }

// Two six-sided points on each other, turning; seen through, so the far sides come first. flip: its mirror image in the water.
void crystal(std::vector<psp_vr::MarkVertex>& out, const float at[3], float high, float turn, const float tint[3], float alpha, bool flip) {
    const float wide = 0.30f * high; float ring[6][3];
    const auto y = [&](float v) { return flip ? 2 * kWater - v : v; };
    for (int i = 0; i < 6; i++) { const float a = turn + kPi / 3 * float(i); ring[i][0] = at[0] + wide * std::sin(a); ring[i][1] = at[1] + 0.12f * high; ring[i][2] = at[2] + wide * std::cos(a); }
    const float tip[2][3] = {{at[0], at[1] + 0.5f * high, at[2]}, {at[0], at[1] - 0.5f * high, at[2]}};
    for (const bool front : {false, true}) for (int i = 0; i < 12; i++) {
        const int k = i % 6, up = i < 6; const float *a = ring[k], *b = ring[(k + 1) % 6], *c = tip[!up];
        const float m = turn + kPi / 3 * (float(k) + 0.5f), n[3] = {std::sin(m) * 0.88f, up ? 0.47f : -0.30f, std::cos(m) * 0.88f};
        if ((n[0] * at[0] + n[1] * at[1] + n[2] * at[2] < 0) != front) continue;   // (the head is near 0, 0, 0)
        const float lit = 0.55f + 0.45f * std::max(0.f, 0.3f * n[0] + 0.8f * n[1] + 0.5f * n[2]) + (front ? 0.25f * std::pow(std::max(0.f, std::sin(m * 2.f + 1.f)), 6.f) : 0.f);
        const uint32_t edge = rgba(tint[0] * lit, tint[1] * lit, tint[2] * lit, alpha * (front ? 0.62f : 0.5f)), point = rgba(lit * 0.5f + tint[0] * 0.5f, lit * 0.5f + tint[1] * 0.5f, lit * 0.5f + tint[2] * 0.5f, alpha * 0.9f);
        out.push_back({a[0], y(a[1]), a[2], edge}); out.push_back({b[0], y(b[1]), b[2], edge}); out.push_back({c[0], y(c[1]), c[2], point});
    }
}
void crystals(std::vector<psp_vr::MarkVertex>& out, float t) {
    static const float tint[6][3] = {{0.55f, 0.80f, 1.f}, {1.f, 0.72f, 0.50f}, {0.66f, 0.95f, 0.76f}, {0.98f, 0.62f, 0.78f}, {0.78f, 0.68f, 1.f}, {1.f, 0.92f, 0.58f}};
    struct One { float at[3], high, turn, far; int i; } all[14]; int n = 0;
    for (int i = 0; i < 14; i++) {
        const float a = 2 * kPi * (float(i) + 0.5f * dice(i, 1)) / 14 + 0.012f * t, r = ahead(a) ? 13.f + 5.f * dice(i, 2) : 4.5f + 4.f * dice(i, 2);
        const float high = (ahead(a) ? 1.5f : 0.75f) * (0.8f + 0.6f * dice(i, 3)), rise = come(t - 0.8 - 0.12 * i, 3.0);
        One& c = all[n++]; c = {{r * std::sin(a), kWater - high + rise * (high * 1.7f + (ahead(a) ? 3.2f : 2.2f) * dice(i, 4)) + 0.07f * std::sin(0.7f * t + float(i)), -r * std::cos(a)}, high, 0.25f * t + float(i), r, i};
    }
    std::sort(all, all + n, [](const One& a, const One& b) { return a.far > b.far; });
    for (const bool flip : {true, false}) for (int i = 0; i < n; i++) if (all[i].at[1] - 0.5f * all[i].high > kWater) crystal(out, all[i].at, all[i].high, all[i].turn, tint[all[i].i % 6], flip ? 0.28f : 1.f, flip);
}
// Soft lights that rise slowly; when the figures come they are pushed outwards for a moment.
void lights(std::vector<psp_vr::MarkVertex>& out, float t, float since) {
    for (int i = 0; i < 130; i++) {
        const float life = std::fmod(t * (0.035f + 0.03f * dice(i, 5)) + dice(i, 6), 1.f), a = 2 * kPi * dice(i, 7) + 0.05f * std::sin(0.2f * t + float(i));
        const float push = since < 0 ? 0.f : 1.2f * std::exp(-0.5f * since) * (1 - std::exp(-4 * since));
        const float r = (ahead(a) ? 9.f + 6.f * dice(i, 8) : 2.f + 7.f * dice(i, 8)) + push, size = 0.006f * r * (0.6f + dice(i, 9));
        const float c[3] = {r * std::sin(a), kWater + 0.05f + 5.f * life, -r * std::cos(a)}, side[2] = {std::cos(a), std::sin(a)};
        const float shine = std::sin(kPi * life) * (0.55f + 0.45f * std::sin(1.3f * t + 5.f * float(i))) * come(t, 3.0);
        const bool gold = i % 3 == 0;
        const uint32_t mid = gold ? rgba(1.f, 0.93f, 0.62f, 0.95f * shine) : rgba(1.f, 1.f, 1.f, 0.95f * shine), rim = gold ? rgba(1.f, 0.85f, 0.45f, 0) : rgba(0.85f, 0.93f, 1.f, 0);
        for (int k = 0; k < 6; k++) {
            const auto p = [&](int j) { const float b = kPi / 3 * float(j), x = size * std::cos(b); return psp_vr::MarkVertex{c[0] + x * side[0], c[1] + size * std::sin(b), c[2] + x * side[1], rim}; };
            out.push_back({c[0], c[1], c[2], mid}); out.push_back(p(k)); out.push_back(p(k + 1));
        }
    }
}

// Shown again after a pause: it comes up anew. From one menu to the next it goes on.
void keep_place() {
    const auto now = clk::now(), last = g_place_last.load(); g_place_last = now;
    if (last == clk::time_point{} || now - last > std::chrono::seconds(2)) g_place = now;
}
void place(psp_vr::Room& r, float since) {   // since: seconds since the title's figures came
    keep_place();
    const float t = float(std::max(0.0, age(g_place)));
    r.sky = kSky; r.fade = -1; r.light = come(t, 1.2);
    r.param[0][0] = t; r.param[0][1] = since; r.param[0][2] = kWater;
    crystals(r.mesh, t); lights(r.mesh, t, since);
}
void plain(psp_vr::Room& r) { place(r, 1000.f); }   // long ago: no flash, no rings under them

// Piece numbers as in vr_hud.cpp kParts: mirror images, figures, logo, copyright line, rows, the game's fades.
void room(psp_vr::Room& r) {
    const float t = float(std::max(0.0, age(g_start))), f = float(age(g_figures)), w = float(age(g_rows));
    g_last = clk::now();   // still shown (behind the load dialog the game may draw nothing): the intro does not start again
    place(r, f); r.fade = kVrTitleFade; r.panel = kVrTitleRows;   // our "Settings" is one of the rows
    // Chaos and Cosmos over the water, turned to the player; the game fades them in while they come out of the distance
    struct { float x, z, scale, yaw, foot, phase, mid; } const who[2] = {{-2.35f, -7.f, 0.0200f, 15.f, 244.f, 0.f, 152.f}, {3.05f, -8.4f, 0.0235f, -17.f, 233.f, 2.2f, 326.f}};
    for (int i = 0; i < 2; i++) {
        const auto& a = who[i]; const float near = come(f, 2.8 + 0.5 * i), far = 1.f + 0.55f * (1.f - near);
        const float foot = kWater + 0.22f + 0.07f * std::sin(0.6f * t + a.phase), row = a.scale;
        psp_vr::Piece &p = r.piece[2 + i], &m = r.piece[i];
        const float wide = i ? 196.f : 184.f;
        p.pos[0] = a.x * far; p.pos[2] = a.z * far; p.yaw = a.yaw; p.width = wide * row;
        p.pos[1] = foot + (a.foot - 136.f) * row;
        m = p; m.pos[1] = 2 * kWater - (foot + (a.foot - 184.f) * row);   // rows 124 to 244 upside down: the cell's middle is row 184
    }
    psp_vr::Piece& logo = r.piece[4];
    const float in = come(t, 2.8);
    logo.pos[0] = 0; logo.pos[1] = 0.02f + 0.018f * std::sin(0.5f * t); logo.pos[2] = -3.2f - 9.f * (1.f - in);
    logo.yaw = 5.f * std::sin(0.42f * t) * in - 38.f * (1.f - in); logo.pitch = 1.5f * std::sin(0.31f * t); logo.width = 400 * 0.0088f; logo.depth = 0.10f;
    psp_vr::Piece &copy = r.piece[5], &rows = r.piece[6], &fade = r.piece[7];
    copy.pos[0] = -0.95f; copy.pos[1] = -1.02f; copy.pos[2] = -3.3f; copy.yaw = 10.f; copy.pitch = -12.f; copy.width = 290 * 0.0072f;
    const float slide = 1.f - come(w, 0.8);
    rows.pos[0] = 1.12f + 0.9f * slide; rows.pos[1] = -0.72f; rows.pos[2] = -2.75f + 0.5f * slide; rows.yaw = -16.f; rows.pitch = -8.f; rows.width = 190 * 0.0078f;
    fade.pos[0] = fade.pos[1] = 0; fade.pos[2] = -0.7f; fade.width = 5.f;
}
}  // namespace

void dissidia_vr_title(bool figures, bool rows) {   // the game draws a piece of the title now
    const auto now = clk::now(); const auto last = g_last.load(); g_last = now;
    if (last == clk::time_point{} || now - last > std::chrono::seconds(2)) { g_start = now; g_figures = g_rows = clk::time_point{}; }
    if (figures && g_figures.load() == clk::time_point{}) g_figures = now;
    if (rows && g_rows.load() == clk::time_point{}) g_rows = now;
    keep_place(); psp_vr::set_room(room);
}
void dissidia_vr_place() { keep_place(); psp_vr::set_room(plain); }   // the game draws another menu now
