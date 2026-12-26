// games/dissidia/runtime/rank_fx.cpp - rank-change notifications inside the game (issue #179, PROTOCOL_V2.md D.6).
//
// The spectator server tells every install how its player's rank changed after each re-rating (GET /api/my/rank). This file polls it (title screen
// and start menu only: a safe moment, never mid-battle) and shows the news in the game's own style:
//   * rank UP        the retail toast plate + a light burst, rays, the rank number counting up and crystal shards (kRankUpSec);
//   * rank UP into the top 3   a full-screen gold / silver / bronze crest with rays, sparkles, the podium with the player's place and a fanfare (kTopSec);
//   * rank DOWN      the toast plate only (the server already filters: normal mode only tells a drop from the top 20, "All changes" tells every one).
// Everything is drawn on the CPU into the engine's fx overlay canvas (ge_draw_set_fx_overlay) from the clock alone, so a frame is a pure function of the
// time since the start: PSPRECOMP_TEST_RANK_FREEZE=<seconds> renders that one moment for screenshots. Original art only (polygons, glows, the runtime's
// serif font); no game assets.
//
// Test switches: PSPRECOMP_TEST_RANK=<up|down|ranked|top3>:<old>:<new> fakes the server answer (old 0 = unranked) and, together with
// PSPRECOMP_TEST_RANK_FX=1, shows the effect from the per-frame hook even in a battle (no menu needed); PSPRECOMP_TEST_RANK_AT=<s> delays it.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "menu_layer.h"
#include "psp_ge_draw.h"
#include "psp_spectate_cfg.h"

void psp_rank_alive_tick();   // psp_rank_notify.cpp: tells the background helper that the game is running

namespace {
using Clock = std::chrono::steady_clock;
constexpr int S = 2;                       // canvas pixels per design unit (480 x 272)
constexpr int W = 480 * S, H = 272 * S;
constexpr double kRankUpSec = 3.6, kTopSec = 6.4;
constexpr float kPi = 3.14159265f;

struct Rgb { float r, g, b; };
Rgb lerp(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
float clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
float smooth(float t) { t = clamp01(t); return t * t * (3.f - 2.f * t); }
float ease_out(float t) { t = clamp01(t); return 1.f - (1.f - t) * (1.f - t) * (1.f - t); }
float ease_back(float t) { t = clamp01(t); const float c = 1.9f; const float u = t - 1.f; return 1.f + (c + 1.f) * u * u * u + c * u * u; }
float hash01(uint32_t n) { n ^= n >> 16; n *= 0x7FEB352Du; n ^= n >> 15; n *= 0x846CA68Bu; n ^= n >> 16; return float(n & 0xFFFFFF) / float(0x1000000); }

// ---- a premultiplied RGBA canvas -------------------------------------------------------------------------------------------------------------
struct Canvas {
    std::vector<float> px;   // r g b a, premultiplied, 0..255 / 0..255
    Canvas() : px(size_t(W) * H * 4, 0.f) {}
    void clear() { std::fill(px.begin(), px.end(), 0.f); }
    inline void over(int x, int y, Rgb c, float a) {
        if (a <= 0.f || x < 0 || y < 0 || x >= W || y >= H) return;
        a = a > 1.f ? 1.f : a;
        float* p = &px[(size_t(y) * W + x) * 4]; const float k = 1.f - a;
        p[0] = c.r * a + p[0] * k; p[1] = c.g * a + p[1] * k; p[2] = c.b * a + p[2] * k; p[3] = 255.f * a + p[3] * k;
    }
    void dim(float a, Rgb c) {   // a flat veil over everything
        for (size_t i = 0; i < size_t(W) * H; i++) { float* p = &px[i * 4]; const float k = 1.f - a; p[0] = c.r * a + p[0] * k; p[1] = c.g * a + p[1] * k; p[2] = c.b * a + p[2] * k; p[3] = 255.f * a + p[3] * k; }
    }
    void vignette(float a, Rgb c) {   // a veil that is strongest at the screen edges
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            const float dx = (x - W * 0.5f) / (W * 0.5f), dy = (y - H * 0.5f) / (H * 0.5f), d = std::sqrt(dx * dx * 0.7f + dy * dy);
            over(x, y, c, a * clamp01(0.35f + d * 0.75f));
        }
    }
    // soft round glow (design units): alpha falls off as (1 - d)^power
    void glow(float cx, float cy, float rad, Rgb c, float a, float power = 2.f) {
        const int x0 = std::max(0, int((cx - rad) * S)), x1 = std::min(W, int((cx + rad) * S) + 1), y0 = std::max(0, int((cy - rad) * S)), y1 = std::min(H, int((cy + rad) * S) + 1);
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
            const float dx = (x + 0.5f) / S - cx, dy = (y + 0.5f) / S - cy, d = std::sqrt(dx * dx + dy * dy) / rad;
            if (d < 1.f) over(x, y, c, a * std::pow(1.f - d, power));
        }
    }
    void ring(float cx, float cy, float rad, float thick, Rgb c, float a) {
        const float r0 = rad - thick, r1 = rad + thick;
        const int x0 = std::max(0, int((cx - r1 - 1) * S)), x1 = std::min(W, int((cx + r1 + 1) * S)), y0 = std::max(0, int((cy - r1 - 1) * S)), y1 = std::min(H, int((cy + r1 + 1) * S));
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
            const float dx = (x + 0.5f) / S - cx, dy = (y + 0.5f) / S - cy, d = std::sqrt(dx * dx + dy * dy);
            if (d < r0 - 0.5f || d > r1 + 0.5f) continue;
            const float e = std::min(clamp01((d - r0) * S + 0.5f), clamp01((r1 - d) * S + 0.5f));   // antialiased edges
            over(x, y, c, a * e);
        }
    }
    // convex polygon (design units) with a vertical gradient top -> bottom between two colours
    struct P { float x, y; };
    void convex(const std::vector<P>& p, Rgb top, Rgb bot, float a) {
        float ymin = 1e9f, ymax = -1e9f;
        for (const P& q : p) { ymin = std::min(ymin, q.y); ymax = std::max(ymax, q.y); }
        const int y0 = std::max(0, int(ymin * S)), y1 = std::min(H - 1, int(ymax * S));
        const size_t n = p.size();
        for (int y = y0; y <= y1; y++) {
            const float fy = (y + 0.5f) / S; float lo = 1e9f, hi = -1e9f;
            for (size_t i = 0; i < n; i++) {
                const P &u = p[i], &v = p[(i + 1) % n];
                if ((u.y <= fy && v.y > fy) || (v.y <= fy && u.y > fy)) { const float t = (fy - u.y) / (v.y - u.y), x = u.x + (v.x - u.x) * t; lo = std::min(lo, x); hi = std::max(hi, x); }
            }
            if (lo > hi) continue;
            const Rgb c = lerp(top, bot, clamp01((fy - ymin) / std::max(0.001f, ymax - ymin)));
            const int xa = std::max(0, int(lo * S)), xb = std::min(W - 1, int(hi * S));
            for (int x = xa; x <= xb; x++) {
                float e = 1.f;   // edge coverage
                if (x == xa) e = clamp01(1.f - (lo * S - xa)); if (x == xb) e = std::min(e, clamp01(hi * S - xb));
                over(x, y, c, a * e);
            }
        }
    }
    void convex(const std::vector<P>& p, Rgb c, float a) { convex(p, c, c, a); }
    void line(float x0, float y0, float x1, float y1, float thick, Rgb c, float a) {   // a thin quad
        const float dx = x1 - x0, dy = y1 - y0, l = std::sqrt(dx * dx + dy * dy); if (l < 1e-4f) return;
        const float nx = -dy / l * thick * 0.5f, ny = dx / l * thick * 0.5f;
        convex({{x0 + nx, y0 + ny}, {x1 + nx, y1 + ny}, {x1 - nx, y1 - ny}, {x0 - nx, y0 - ny}}, c, a);
    }
    // straight-alpha image (MenuLayer's text layer) over the canvas inside [bx0,bx1) x [by0,by1), times `alpha`
    void image(const std::vector<uint32_t>& im, int bx0, int by0, int bx1, int by1, float alpha) {
        for (int y = std::max(0, by0); y < std::min(H, by1); y++) for (int x = std::max(0, bx0); x < std::min(W, bx1); x++) {
            const uint32_t v = im[size_t(y) * W + x]; const unsigned a8 = v >> 24; if (!a8) continue;
            over(x, y, {float(v & 255), float((v >> 8) & 255), float((v >> 16) & 255)}, float(a8) / 255.f * alpha);
        }
    }
    void to_rgba(std::vector<uint32_t>& out) const {   // premultiplied float -> straight 8 bit (colours above the alpha are light: clamped)
        out.resize(size_t(W) * H);
        for (size_t i = 0; i < out.size(); i++) {
            const float* p = &px[i * 4]; const float a = p[3];
            if (a < 0.5f) { out[i] = 0; continue; }
            const float k = 255.f / a;
            auto ch = [&](float v) { return uint32_t(std::min(255.f, v * k + 0.5f)); };
            out[i] = ch(p[0]) | ch(p[1]) << 8 | ch(p[2]) << 16 | uint32_t(std::min(255.f, a + 0.5f)) << 24;
        }
    }
};

// ---- rays: one lookup per pixel (angle and distance from the centre are computed once per effect) --------------------------------------------
struct RayField {
    std::vector<float> ang, rad; float cx = -1, cy = -1;
    void setup(float x, float y) {
        if (x == cx && y == cy) return;
        cx = x; cy = y; ang.resize(size_t(W) * H); rad.resize(size_t(W) * H);
        for (int py = 0; py < H; py++) for (int px = 0; px < W; px++) {
            const float dx = (px + 0.5f) / S - x, dy = (py + 0.5f) / S - y;
            ang[size_t(py) * W + px] = std::atan2(dy, dx) / (2.f * kPi) + 0.5f; rad[size_t(py) * W + px] = std::sqrt(dx * dx + dy * dy);
        }
    }
    // n rays, turning by `rot` (turns), tapering from r0 to r1 (design units); width 0..1 of the period
    void draw(Canvas& c, int n, float rot, float r0, float r1, Rgb col, float alpha, float width) {
        static float prof[257]; static float prof_w = -1.f;
        if (prof_w != width) { prof_w = width; for (int i = 0; i <= 256; i++) { const float d = std::fabs(i / 256.f - 0.5f) * 2.f; prof[i] = std::pow(clamp01(1.f - d / width), 1.6f); } }
        const float inv = 1.f / (r1 - r0);
        for (size_t i = 0; i < size_t(W) * H; i++) {
            const float r = rad[i]; if (r > r1) continue;
            float ph = ang[i] * n + rot; ph -= std::floor(ph);
            const float v = prof[int(ph * 256.f)]; if (v <= 0.002f) continue;
            const float f = r < r0 ? r / r0 : 1.f - (r - r0) * inv;
            const int x = int(i % W), y = int(i / W);
            c.over(x, y, col, alpha * v * f * 0.7f);
        }
    }
};

// ---- text: MenuLayer renders the lettering (serif capitals), the canvas composites it -----------------------------------------------------------
struct TextLayer {
    dissidia::MenuLayer ml{"rankfx", false};
    std::vector<uint32_t> img; uint64_t key = ~0ull; int bb[4] = {0, 0, 0, 0};
    // draw(): `fn` paints into the (cleared) layer; re-rendered only when `k` changes
    template <class F> void update(uint64_t k, F fn) {
        if (k == key) return;
        key = k; ml.begin_raw(S); fn(ml);
        const auto b = ml.bake(); img = *b;
        int x0 = W, y0 = H, x1 = 0, y1 = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (img[size_t(y) * W + x] >> 24) { x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1); }
        bb[0] = x0; bb[1] = y0; bb[2] = x1; bb[3] = y1;
    }
    void blit(Canvas& c, float alpha) { if (bb[2] > bb[0]) c.image(img, bb[0], bb[1], bb[2], bb[3], alpha); }
};

const Rgb kGold0{255, 244, 207}, kGold1{246, 220, 140}, kGold2{217, 180, 90}, kGold3{164, 124, 44};
const Rgb kSilver0{250, 252, 255}, kSilver1{214, 224, 240}, kSilver2{160, 174, 200}, kSilver3{100, 112, 140};
const Rgb kBronze0{255, 226, 190}, kBronze1{232, 170, 112}, kBronze2{190, 118, 62}, kBronze3{116, 62, 28};
const Rgb kCrystal{127, 216, 255}, kNavy{6, 10, 38}, kWhite{255, 255, 255};

struct Medal { Rgb c0, c1, c2, c3; const char* name; const char* ord; };
Medal medal(int place) { return place == 1 ? Medal{kGold0, kGold1, kGold2, kGold3, "GOLD", "1ST"} : place == 2 ? Medal{kSilver0, kSilver1, kSilver2, kSilver3, "SILVER", "2ND"} : Medal{kBronze0, kBronze1, kBronze2, kBronze3, "BRONZE", "3RD"}; }

dissidia::LayerColor lc(Rgb c, float a = 1.f) { return {c.r, c.g, c.b, a}; }

// A crystal shard: a long kite, two shaded halves.
void shard(Canvas& c, float x, float y, float ang, float len, Rgb base, float a) {
    const float ca = std::cos(ang), sa = std::sin(ang), w = len * 0.32f;
    auto pt = [&](float u, float v) { return Canvas::P{x + u * ca - v * sa, y + u * sa + v * ca}; };
    const Canvas::P tip = pt(len, 0), tail = pt(-len * 0.55f, 0), up = pt(0, -w), dn = pt(0, w);
    c.convex({tip, up, tail}, lerp(base, kWhite, 0.55f), lerp(base, kWhite, 0.15f), a);
    c.convex({tip, dn, tail}, lerp(base, kNavy, 0.15f), lerp(base, kNavy, 0.5f), a);
}
void star4(Canvas& c, float x, float y, float r, Rgb col, float a) {   // a four pointed sparkle
    c.glow(x, y, r * 1.6f, col, a * 0.35f, 2.f);
    c.convex({{x, y - r}, {x + r * 0.16f, y - r * 0.16f}, {x + r, y}, {x + r * 0.16f, y + r * 0.16f}, {x, y + r}, {x - r * 0.16f, y + r * 0.16f}, {x - r, y}, {x - r * 0.16f, y - r * 0.16f}}, kWhite, a);
}

// ---- the effect ---------------------------------------------------------------------------------------------------------------------------------
struct Effect {
    bool active = false, top3 = false; int old_rank = 0, new_rank = 0, total = 0; double t_start = 0; double freeze = -1;
    Canvas canvas; RayField rays; TextLayer text_a, text_b; std::vector<uint32_t> out; uint32_t seed = 1;
    bool se1 = false, se2 = false;
};
std::unique_ptr<Effect> g_fx;   // only while one runs: its pictures take some 40 MB
double now_s() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

int shown_rank(int old_rank, int new_rank, int total, float t) {   // the counting number: from the old rank (or a few places below the list's end) to the new one
    const int from = old_rank > 0 ? old_rank : new_rank + std::min(30, std::max(6, total - new_rank));
    return int(std::lround(from + (new_rank - from) * ease_out(t)));
}

void draw_rank_up(Effect& e, double t) {
    Canvas& c = e.canvas; const float cx = 240, cy = 118;
    const float tt = float(t);
    const float fade = clamp01(float((kRankUpSec - t) / 0.7)) * clamp01(tt / 0.12f);
    // veil: a soft navy pool behind the number so it reads on any menu
    c.glow(cx, cy + 4, 120, kNavy, 0.62f * fade, 0.6f);
    e.rays.setup(cx, cy);
    e.rays.draw(c, 14, tt * 0.035f, 18, 190, kGold1, clamp01(tt / 0.35f) * fade * 0.85f, 0.30f);
    e.rays.draw(c, 7, -tt * 0.02f + 0.1f, 18, 140, kCrystal, clamp01(tt / 0.5f) * fade * 0.55f, 0.22f);
    // the burst: a white flash, an expanding ring
    const float fl = std::exp(-tt * 5.5f);
    c.glow(cx, cy, 70 + tt * 80, kWhite, fl * 0.9f, 1.4f);
    c.glow(cx, cy, 90, kGold1, 0.55f * fade, 2.2f);
    const float rr = 10 + ease_out(tt / 1.1f) * 150;
    c.ring(cx, cy, rr, 2.5f, kGold0, clamp01(1.f - tt / 1.1f) * 0.9f);
    c.ring(cx, cy, rr * 0.7f, 1.2f, kCrystal, clamp01(1.f - tt / 0.9f) * 0.8f);
    // shards
    for (int i = 0; i < 18; i++) {
        const float h1 = hash01(e.seed * 7 + i * 3), h2 = hash01(e.seed * 13 + i * 5 + 1), h3 = hash01(e.seed * 17 + i * 11 + 2);
        const float ang = (i / 18.f + (h1 - 0.5f) * 0.05f) * 2.f * kPi, sp = 70 + h2 * 110, life = 1.6f + h3 * 1.2f, u = tt - 0.05f;
        if (u < 0 || u > life) continue;
        const float d = sp * (1.f - std::exp(-u * 2.6f)) / 2.6f * 2.6f * 0.6f, x = cx + std::cos(ang) * d, y = cy + std::sin(ang) * d + 40.f * u * u;
        shard(c, x, y, ang + u * (h1 - 0.5f) * 7.f, 5 + h3 * 7, i % 3 == 0 ? kGold1 : kCrystal, clamp01(1.f - u / life) * fade);
    }
    // lettering
    const int sh = shown_rank(e.old_rank, e.new_rank, e.total, (tt - 0.35f) / 1.25f);
    const float pop = tt < 1.6f ? 1.f : 1.f + 0.16f * std::exp(-(tt - 1.6f) * 9.f) * std::sin((tt - 1.6f) * 22.f);   // a small bounce when it lands
    const bool landed = tt >= 1.6f;
    const float em = 66.f * (landed ? pop : 1.f);
    const std::string num = "#" + std::to_string(sh);
    e.text_a.update(uint64_t(sh) * 1000003u + uint64_t(em * 10) + 17u, [&](dissidia::MenuLayer& m) {
        const float w = m.serif_caps(num, em, 1.f, 1.f, 0, 0, lc(kWhite), true), x = cx - w * 0.5f, by = cy + em * 0.34f;
        m.serif_caps(num, em, 1.f, 1.f, x + 1.8f, by + 2.4f, lc(kNavy, 0.9f));
        m.serif_caps(num, em, 1.f, 1.f, x, by, lc(landed ? kGold0 : kWhite));
    });
    e.text_a.blit(c, fade);
    e.text_b.update(e.old_rank * 977u + 3u, [&](dissidia::MenuLayer& m) {
        const char* head = "RANK UP"; const float w = m.serif_caps(head, 17, 1.f, 5.f, 0, 0, lc(kGold1), true);
        m.serif_caps(head, 17, 1.f, 5.f, cx - w * 0.5f + 1, cy - 50 + 1.5f, lc(kNavy, 0.9f)); m.serif_caps(head, 17, 1.f, 5.f, cx - w * 0.5f, cy - 50, lc(kGold1));
        const std::string sub = e.old_rank > 0 ? "FROM #" + std::to_string(e.old_rank) : "RANKED";
        const float w2 = m.serif_caps(sub, 12, 1.f, 3.f, 0, 0, lc(kWhite), true);
        m.serif_caps(sub, 12, 1.f, 3.f, cx - w2 * 0.5f + 1, cy + 52 + 1, lc(kNavy, 0.9f)); m.serif_caps(sub, 12, 1.f, 3.f, cx - w2 * 0.5f, cy + 52, lc(kCrystal));
    });
    e.text_b.blit(c, fade * clamp01((tt - 0.15f) / 0.3f));
}

void draw_crest(Canvas& c, const Medal& m, float cx, float cy, float s, float a, float t) {
    // wings: five feathers each side, swept up, graded from light (inner) to dark (outer)
    for (int side = -1; side <= 1; side += 2)
        for (int i = 0; i < 5; i++) {
            const float ang = (-0.28f - i * 0.2f) * side, len = (52 - i * 5.5f) * s, wid = (9.5f - i * 0.8f) * s;
            const float bx = cx + side * 26 * s, by = cy - 4 * s + i * 4.5f * s;
            const float dx = std::sin(ang) * -1.f * side * 0, ex = bx + std::cos(ang * 0.0f) * 0;   // (keep the compiler quiet)
            (void)dx; (void)ex;
            const float ux = side * std::cos(ang * side), uy = std::sin(ang * side) * -1.f;
            const float tx = bx + ux * len, ty = by + uy * len - (i * 1.5f) * s;
            const float nx = -uy * wid * 0.5f * side * side, ny = ux * wid * 0.5f;
            c.convex({{bx + nx, by + ny}, {tx, ty}, {bx - nx, by - ny}, {bx - ux * 6 * s, by - uy * 6 * s}}, lerp(m.c0, m.c1, i / 4.f), lerp(m.c2, m.c3, i / 4.f), a);
        }
    // outer ring and eight diamonds
    c.ring(cx, cy, 58 * s, 2.2f * s, m.c1, a * 0.9f);
    c.ring(cx, cy, 52 * s, 0.9f * s, m.c0, a * 0.7f);
    for (int i = 0; i < 8; i++) {
        const float ang = i * kPi / 4.f + t * 0.1f, x = cx + std::cos(ang) * 58 * s, y = cy + std::sin(ang) * 58 * s, r = 4.5f * s;
        c.convex({{x, y - r}, {x + r * 0.7f, y}, {x, y + r}, {x - r * 0.7f, y}}, m.c0, m.c2, a);
    }
    // the shield (hexagon) with a bevel, and the crystal above it
    const std::vector<Canvas::P> hex = {{cx - 36 * s, cy - 22 * s}, {cx, cy - 40 * s}, {cx + 36 * s, cy - 22 * s}, {cx + 36 * s, cy + 14 * s}, {cx, cy + 44 * s}, {cx - 36 * s, cy + 14 * s}};
    c.convex(hex, m.c1, m.c3, a);
    std::vector<Canvas::P> in; for (const auto& p : hex) in.push_back({cx + (p.x - cx) * 0.82f, cy + (p.y - cy) * 0.82f});
    c.convex(in, lerp(m.c3, kNavy, 0.55f), lerp(m.c3, kNavy, 0.85f), a);
    c.convex({{cx - 36 * s, cy - 22 * s}, {cx, cy - 40 * s}, {cx, cy - 33 * s}, {cx - 29 * s, cy - 18 * s}}, m.c0, m.c1, a * 0.9f);   // a highlight along the top left bevel
    const float ty = cy - 56 * s;
    c.convex({{cx, ty - 17 * s}, {cx + 8 * s, ty}, {cx, ty + 17 * s}, {cx - 8 * s, ty}}, kWhite, lerp(m.c1, kCrystal, 0.4f), a);
    c.convex({{cx, ty - 17 * s}, {cx + 8 * s, ty}, {cx, ty}}, kWhite, m.c0, a * 0.7f);
}

void draw_podium(Canvas& c, int place, float a, float rise) {
    struct B { float x0, x1, h; int p; };
    const B bl[3] = {{158, 214, 26, 2}, {214, 266, 40, 1}, {266, 322, 17, 3}};
    const float base = 240;
    for (const B& b : bl) {
        const bool me = b.p == place; const Medal m = medal(b.p);
        const float h = b.h * rise, top = base - h;
        c.convex({{b.x0, top}, {b.x1, top}, {b.x1, base}, {b.x0, base}}, me ? m.c1 : Rgb{70, 82, 150}, me ? m.c3 : Rgb{22, 30, 86}, a * (me ? 1.f : 0.85f));
        c.convex({{b.x0, top}, {b.x1, top}, {b.x1 - 3, top + 3.5f}, {b.x0 + 3, top + 3.5f}}, me ? m.c0 : Rgb{150, 164, 230}, me ? m.c1 : Rgb{90, 104, 180}, a);   // the lit top edge
        if (me) c.glow((b.x0 + b.x1) / 2, top - 4, 46, m.c0, 0.45f * a, 2.f);
    }
}

void draw_top3(Effect& e, double t) {
    Canvas& c = e.canvas; const float tt = float(t); const int place = std::max(1, std::min(3, e.new_rank)); const Medal m = medal(place);
    const float fin = clamp01(tt / 0.45f), fout = clamp01(float((kTopSec - t) / 0.8));
    const float fade = fin * fout;
    c.vignette(0.74f * fade, kNavy);
    c.dim(0.28f * fade, kNavy);
    const float cx = 240, cy = 112;
    e.rays.setup(cx, cy);
    e.rays.draw(c, 24, tt * 0.025f, 30, 330, m.c1, clamp01((tt - 0.1f) / 0.5f) * fade * 0.9f, 0.34f);
    e.rays.draw(c, 12, -tt * 0.018f + 0.04f, 30, 260, kWhite, clamp01((tt - 0.3f) / 0.6f) * fade * 0.5f, 0.2f);
    c.glow(cx, cy, 160, m.c1, 0.5f * fade, 2.2f);
    const float flash = std::exp(-std::max(0.f, tt - 0.25f) * 4.5f) * (tt > 0.25f ? 1.f : tt / 0.25f);
    c.glow(cx, cy, 190, kWhite, flash * 0.85f, 1.3f);
    for (int k = 0; k < 3; k++) { const float u = tt - 0.3f - k * 0.22f; if (u > 0 && u < 1.5f) c.ring(cx, cy, 20 + ease_out(u / 1.5f) * 220, 2.6f, k == 1 ? kWhite : m.c0, (1.f - u / 1.5f) * 0.8f * fade); }
    const float sc = tt < 0.25f ? 0.f : ease_back((tt - 0.25f) / 0.7f);
    if (sc > 0.01f) draw_crest(c, m, cx, cy, sc, fade, tt);
    draw_podium(c, place, fade, ease_out((tt - 0.5f) / 0.7f));
    // a marker over the player's block
    { const float x = place == 1 ? 240.f : place == 2 ? 186.f : 294.f, top = 240.f - (place == 1 ? 40.f : place == 2 ? 26.f : 17.f) * ease_out((tt - 0.5f) / 0.7f);
      const float bob = std::sin(tt * 3.f) * 1.8f; shard(c, x, top - 14 + bob, kPi / 2.f, 8, kWhite, fade * clamp01((tt - 1.1f) / 0.3f)); }
    // shards and sparkles
    for (int i = 0; i < 30; i++) {
        const float h1 = hash01(e.seed * 7 + i * 3), h2 = hash01(e.seed * 13 + i * 5 + 1), h3 = hash01(e.seed * 17 + i * 11 + 2);
        const float ang = (i / 30.f + (h1 - 0.5f) * 0.04f) * 2.f * kPi, sp = 120 + h2 * 200, life = 2.4f + h3 * 1.6f, u = tt - 0.3f;
        if (u < 0 || u > life) continue;
        const float d = sp * (1.f - std::exp(-u * 2.2f)) / 2.2f * 0.62f, x = cx + std::cos(ang) * d, y = cy + std::sin(ang) * d * 0.8f + 34.f * u * u;
        shard(c, x, y, ang + u * (h1 - 0.5f) * 6.f, 6 + h3 * 9, i % 2 ? m.c1 : kCrystal, clamp01(1.f - u / life) * fade);
    }
    for (int i = 0; i < 26; i++) {
        const float h1 = hash01(e.seed * 3 + i * 7), h2 = hash01(e.seed * 5 + i * 13 + 4), h3 = hash01(e.seed * 11 + i * 19 + 9);
        const float ph = std::fmod(tt * (0.25f + h3 * 0.25f) + h2, 1.f), x = 40 + h1 * 400, y = 270 - ph * 300;
        if (tt > 0.6f) star4(c, x, y, 2.5f + h3 * 4.f, i % 3 ? kWhite : m.c0, std::sin(ph * kPi) * 0.9f * fade);
    }
    // lettering: TOP 3, the place, the rank number
    e.text_b.update(uint64_t(place) * 31u + 5u, [&](dissidia::MenuLayer& ml) {
        auto center = [&](const std::string& s, float em, float tr, float by, Rgb col) {
            const float w = ml.serif_caps(s, em, 1.f, tr, 0, 0, lc(kWhite), true), x = cx - w * 0.5f;
            ml.serif_caps(s, em, 1.f, tr, x + 1.6f, by + 2.2f, lc(kNavy, 0.95f)); ml.serif_caps(s, em, 1.f, tr, x, by, lc(col));
        };
        center("TOP 3", 20, 9.f, 28, m.c0);
        center(std::string(m.ord) + " PLACE", 15, 5.f, 252, lerp(m.c0, kWhite, 0.3f));
        center(std::string(m.name) + " RANK", 11, 4.f, 264, m.c1);
    });
    e.text_b.blit(c, fade * clamp01((tt - 0.5f) / 0.4f));
    const int sh = shown_rank(e.old_rank, e.new_rank, e.total, (tt - 0.7f) / 1.3f);
    e.text_a.update(uint64_t(sh) * 7919u + 11u, [&](dissidia::MenuLayer& ml) {
        const std::string n = std::to_string(sh);
        const float em = 46.f, w = ml.serif_caps(n, em, 1.f, 1.f, 0, 0, lc(kWhite), true), x = cx - w * 0.5f, by = cy + 16;
        ml.serif_caps(n, em, 1.f, 1.f, x + 1.8f, by + 2.4f, lc(kNavy, 0.95f)); ml.serif_caps(n, em, 1.f, 1.f, x, by, lc(sh == e.new_rank ? kWhite : m.c0));
    });
    e.text_a.blit(c, fade * clamp01((tt - 0.65f) / 0.3f));
}

void start_effect(Effect& e, bool top3, int old_rank, int new_rank, int total, const std::function<void(int)>& se) {
    e.active = true; e.top3 = top3; e.old_rank = old_rank; e.new_rank = new_rank; e.total = total; e.t_start = now_s(); e.se1 = e.se2 = false;
    e.seed = uint32_t(now_s() * 1000.0) & 0xFFFF; e.text_a.key = e.text_b.key = ~0ull;
    if (const char* f = std::getenv("PSPRECOMP_TEST_RANK_FREEZE")) { e.freeze = std::atof(f); e.seed = 7; }
    (void)se;
}

// Draws one frame of the active effect. Returns false when it is over (the canvas is removed).
bool step_effect(Effect& e, const std::function<void(int)>& se) {
    if (!e.active) return false;
    double t = now_s() - e.t_start; if (e.freeze >= 0) t = e.freeze;
    const double dur = e.top3 ? kTopSec : kRankUpSec;
    if (t >= dur) { e.active = false; ge_draw_set_fx_overlay(nullptr, 0, 0); return false; }
    // Sounds from the game's own menu SE bank (menu_settings.cpp's PLAY_SE): PSPRECOMP_RANK_SE=<up>,<top>,<top2> overrides the ids (tests)
    static int se_up = 2, se_top = 7, se_top2 = 2;   // ids 0-7 measured: 0..7 are 0.5-1.4 s sounds; 7 has the longest tail (not auditioned: tune with PSPRECOMP_RANK_SE, sweep with PSPRECOMP_TEST_RANK_SESWEEP=a-b)
    static bool env = false; if (!env) { env = true; if (const char* s = std::getenv("PSPRECOMP_RANK_SE")) std::sscanf(s, "%d,%d,%d", &se_up, &se_top, &se_top2); }
    if (!e.se1 && t >= 0.0) { e.se1 = true; if (se && e.freeze < 0) se(e.top3 ? se_top : se_up); }
    if (!e.se2 && t >= 0.9 && e.top3) { e.se2 = true; if (se && e.freeze < 0) se(se_top2); }
    e.canvas.clear();
    if (e.top3) draw_top3(e, t); else draw_rank_up(e, t);
    e.canvas.to_rgba(e.out);
    ge_draw_set_fx_overlay(e.out.data(), W, H);
    return true;
}

// ---- the notice text (the engine's toast plate) -----------------------------------------------------------------------------------------------
std::string ordinal(int n) { const int m100 = n % 100, m10 = n % 10; return std::to_string(n) + ((m100 >= 11 && m100 <= 13) ? "th" : m10 == 1 ? "st" : m10 == 2 ? "nd" : m10 == 3 ? "rd" : "th"); }
std::string toast_text(const psp_spectate_cfg::RankInfo& r) {
    if (r.kind == "down") return "Rank down\nYou are now rank " + std::to_string(r.new_rank) + " (was " + std::to_string(r.old_rank) + ")";
    if (r.new_top3) return "Top 3!\nYou reached " + ordinal(r.new_rank) + " place" + (r.old_rank > 0 ? " (was " + std::to_string(r.old_rank) + ")" : "");
    if (r.old_rank <= 0) return "You are ranked!\nRank " + std::to_string(r.new_rank) + (r.total > 0 ? " of " + std::to_string(r.total) : "");
    return "Rank up!\nYou are now rank " + std::to_string(r.new_rank) + " (was " + std::to_string(r.old_rank) + ")";
}

bool g_started_poll = false; double g_next_poll = 0, g_last_menu_tick = 0, g_after_battle_poll[2] = {0, 0}; bool g_have_pending_after = false;

void handle_info(const psp_spectate_cfg::RankInfo& r, const std::function<void(int)>& se, bool forced) {
    const int mode = psp_spectate_cfg::rank_mode();
    psp_spectate_cfg::rank_ack_async(r.seq);                       // told or not: the server forgets it now
    if (!forced && (mode == 2 || !r.notify)) { std::fprintf(stderr, "[RANKFX] %s %d -> %d: not shown (%s)\n", r.kind.c_str(), r.old_rank, r.new_rank, mode == 2 ? "off" : "setting"); return; }
    std::fprintf(stderr, "[RANKFX] %s %d -> %d%s\n", r.kind.c_str(), r.old_rank, r.new_rank, r.new_top3 ? " (top 3)" : "");
    ge_draw_toast(toast_text(r).c_str(), 5200);
    if (r.kind != "down") { if (!g_fx) g_fx = std::make_unique<Effect>(); start_effect(*g_fx, r.new_top3, r.old_rank, r.new_rank, r.total, se); }
}
}  // namespace

// Called every frame the title screen / the start menu runs (menu_settings.cpp). `se` plays a sound of the game's menu bank.
void dissidia_rank_notify_tick(const std::function<void(int)>& se) {
    const double now = now_s();
    psp_rank_alive_tick();
    if (const char* sw = std::getenv("PSPRECOMP_TEST_RANK_SESWEEP")) {   // test: play the menu SE ids a-b one after another (3 s apart) to find the fanfare-like ones
        static int a = -1, b = -1, next = -1; static double t0 = 0;
        if (a < 0) { std::sscanf(sw, "%d-%d", &a, &b); next = a; t0 = now + 12.0; }
        if (se && next <= b && now >= t0) { long off = -1; if (const char* dp = std::getenv("PSPRECOMP_AUDIO_DUMP")) { FILE* f = std::fopen(dp, "rb"); if (f) { std::fseek(f, 0, SEEK_END); off = std::ftell(f); std::fclose(f); } }
            std::fprintf(stderr, "[RANKFX] SESWEEP id %d dump_offset %ld\n", next, off); se(next); ++next; t0 = now + 6.0; }
    }
    const bool fresh_menu = now - g_last_menu_tick > 4.0;          // we were away (a battle, loading): the match result may have been rated by now
    g_last_menu_tick = now;
    if (!g_started_poll) { g_started_poll = true; g_next_poll = now + 6.0; }   // the first poll a few seconds after the first menu frame
    if (fresh_menu && g_started_poll && now > 10.0) { g_after_battle_poll[0] = now + 4.0; g_after_battle_poll[1] = now + 30.0; g_have_pending_after = true; }
    if (g_have_pending_after) { for (double& d : g_after_battle_poll) if (d > 0 && now >= d) { d = 0; psp_spectate_cfg::rank_poll_async(); } if (g_after_battle_poll[0] == 0 && g_after_battle_poll[1] == 0) g_have_pending_after = false; }
    if (psp_spectate_cfg::rank_hint_take() || now >= g_next_poll) { g_next_poll = now + 600.0; psp_spectate_cfg::rank_poll_async(); }
    if (g_fx) { if (!step_effect(*g_fx, se)) g_fx.reset(); return; }
    psp_spectate_cfg::RankInfo r;
    if (psp_spectate_cfg::rank_take(&r)) handle_info(r, se, false);
}

// Called every frame from the frame hook: only the test rig (PSPRECOMP_TEST_RANK_FX=1) shows the effect here, anywhere; otherwise it keeps an
// already running effect alive across short gaps and drops it when the menus are gone (the canvas has a 250 ms lifetime in the engine).
void dissidia_rank_notify_frame() {
    static const bool test = std::getenv("PSPRECOMP_TEST_RANK_FX") != nullptr;
    if (g_fx && g_fx->freeze < 0 && now_s() - g_fx->t_start > 2 * kTopSec) g_fx.reset();   // (the menus went away while it ran)
    if (!test) return;
    static const double t0 = now_s(); static bool done = false;
    static const double at = std::getenv("PSPRECOMP_TEST_RANK_AT") ? std::atof(std::getenv("PSPRECOMP_TEST_RANK_AT")) : 2.0;
    psp_rank_alive_tick();
    if (!done && now_s() - t0 >= at) {
        psp_spectate_cfg::rank_poll_async();
        psp_spectate_cfg::RankInfo r;
        if (psp_spectate_cfg::rank_take(&r)) { done = true; handle_info(r, nullptr, true); }
    }
    if (g_fx && !step_effect(*g_fx, nullptr)) g_fx.reset();
}
