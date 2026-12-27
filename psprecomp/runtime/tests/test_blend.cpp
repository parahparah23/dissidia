// The rules for frames in between that need no renderer: which piece of an effect mesh was which a frame ago (psp_pieces.h), what a 2D draw was
// (psp_flat.h) and how the axes of an object that turns are blended (psp_turn.h).
#include "psp_flat.h"
#include "psp_pieces.h"
#include "psp_turn.h"

#include <cstdio>
#include <random>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static PspPiece piece(float x, float y, float z, float u) {
    PspPiece p{};
    p.p[0][0] = x; p.p[0][1] = y; p.p[0][2] = z; p.p[1][0] = x + 0.1f; p.p[1][1] = y + 0.1f; p.p[1][2] = z;
    p.uv[0][0] = u; p.uv[1][0] = u + 0.25f; p.uv[1][1] = 0.25f;
    return p;
}
static float cost_of(const PspPiece& p, const PspPiece& q, float uvc) {
    float s = 0.f;
    for (int v = 0; v < 2; v++) { float d = 0.f; for (int j = 0; j < 3; j++) { const float x = q.p[v][j] - p.p[v][j] - p.go[j]; d += x * x; } s += std::sqrt(d); }
    s *= 0.5f;
    if (s > 1e-3f && std::fabs(p.uv[0][0] - q.uv[0][0]) + std::fabs(p.uv[1][0] - q.uv[1][0]) > 0.02f) s += uvc;
    return s;
}

static void test_pieces() {
    PspLineUp w;
    std::vector<PspPiece> a, b; std::vector<int> f(64);
    for (int i = 0; i < 12; i++) a.push_back(piece(float(i), 0.f, 0.f, 0.f));
    // all move on a little: every piece is itself
    b = a; for (auto& p : b) for (auto& v : p.p) v[1] += 0.05f;
    psp_line_up(a.data(), 12, b.data(), 12, 0.75f, 0.1f, f.data(), w);
    for (int i = 0; i < 12; i++) CHECK(f[size_t(i)] == i);
    // the fifth ends, the later ones move up
    b.erase(b.begin() + 4);
    psp_line_up(a.data(), 12, b.data(), 11, 0.75f, 0.1f, f.data(), w);
    for (int i = 0; i < 11; i++) CHECK(f[size_t(i)] == (i < 4 ? i : i + 1));
    // two new ones join at the end
    b.push_back(piece(40.f, 0.f, 0.f, 0.f)); b.push_back(piece(44.f, 0.f, 0.f, 0.f));
    psp_line_up(a.data(), 12, b.data(), 13, 0.75f, 0.1f, f.data(), w);
    for (int i = 0; i < 11; i++) CHECK(f[size_t(i)] == (i < 4 ? i : i + 1));
    CHECK(f[11] == -1 && f[12] == -1);
    // fast ones are found by where they should be: each is nearer to its neighbour's old place than to its own
    b = a; for (auto& p : b) for (auto& v : p.p) v[0] += 0.9f;
    std::vector<PspPiece> c = a; for (auto& p : c) p.go[0] = 0.9f;
    psp_line_up(c.data(), 12, b.data(), 12, 0.75f, 0.1f, f.data(), w);
    for (int i = 0; i < 12; i++) CHECK(f[size_t(i)] == i);
    // nothing there before or now
    psp_line_up(a.data(), 0, b.data(), 12, 0.75f, 0.1f, f.data(), w);
    for (int i = 0; i < 12; i++) CHECK(f[size_t(i)] == -1);
    psp_line_up(a.data(), 12, b.data(), 0, 0.75f, 0.1f, f.data(), w);
}

// The narrow band psp_line_up starts with must never cost anything: the same sum as the widest one, and the pairs it returns add up to it.
static void test_band() {
    std::mt19937 r(7); const auto rnd = [&](float lo, float hi) { return lo + (hi - lo) * float(r() % 10001) / 10000.f; };
    PspLineUp w;
    for (int n = 0; n < 4000; n++) {
        std::vector<PspPiece> a, b;
        const int na = 1 + int(r() % 60); const float spread = rnd(0.2f, 6.f), step = rnd(0.f, 1.2f), gone = rnd(0.f, 0.4f), gap = rnd(0.3f, 1.5f);
        for (int i = 0; i < na; i++) a.push_back(piece(rnd(0, spread), rnd(0, spread), rnd(0, spread), 0.25f * float(r() % 4)));
        for (auto& p : a) if (rnd(0, 1) >= gone) { b.push_back(p); for (int j = 0; j < 3; j++) { const float m = rnd(-step, step); b.back().p[0][j] += m; b.back().p[1][j] += m; } }
        for (int i = int(r() % 8); i > 0; i--) b.push_back(piece(rnd(0, spread), rnd(0, spread), rnd(0, spread), 0.f));
        const int nb = int(b.size()); if (!nb) continue;
        std::vector<int> f(b.size());
        const float full = psp_line_up_pass(a.data(), na, b.data(), nb, gap, 0.1f, std::abs(na - nb) + 24, w);
        psp_line_up(a.data(), na, b.data(), nb, gap, 0.1f, f.data(), w);
        float sum = 0.f; int last = -1, paired = 0; bool ordered = true;
        for (int j = 0; j < nb; j++) if (f[size_t(j)] >= 0) { ordered = ordered && f[size_t(j)] > last && f[size_t(j)] < na; last = f[size_t(j)]; paired++; sum += cost_of(a[size_t(last)], b[size_t(j)], 0.1f); }
        sum += gap * float(na + nb - 2 * paired);
        CHECK(ordered);
        CHECK(std::fabs(sum - full) < 1e-3f * (1.f + full));
    }
}

static float len(const float* p) { return std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]); }
static void blend(float* m, const float* a, const float* b, int stride, float t) { for (int i = 0; i < 3 * stride; i++) m[i] = a[i] + (b[i] - a[i]) * t; psp_turn_axes(m, a, b, stride, t); }
static void test_turn() {
    for (int stride : {3, 4}) for (int deg = 0; deg <= 180; deg += 5) {
        float a[12] = {}, b[12] = {}, m[12]; const float c = std::cos(float(deg) * 0.0174532925f), s = std::sin(float(deg) * 0.0174532925f);
        a[0] = 2.f; a[stride + 1] = 1.f; a[2 * stride + 2] = 0.5f;                                                              // three sizes
        b[0] = 3.f * c; b[2] = -3.f * s; b[stride + 1] = 1.f; b[2 * stride] = 0.5f * s; b[2 * stride + 2] = 0.5f * c;             // turned about y, the first axis grown
        blend(m, a, b, stride, 0.f); for (int i = 0; i < 3 * stride; i++) CHECK(std::fabs(m[i] - a[i]) < 1e-5f);
        blend(m, a, b, stride, 1.f); for (int i = 0; i < 3 * stride; i++) CHECK(std::fabs(m[i] - b[i]) < 1e-5f);
        for (float t = 0.1f; t < 0.95f; t += 0.1f) {
            blend(m, a, b, stride, t);
            CHECK(std::fabs(m[stride + 1] - 1.f) < 1e-6f);                                                                        // did not turn
            CHECK(std::fabs(len(m) - (2.f + t)) < (deg < 10 ? 0.01f : 1e-3f));
            CHECK(std::fabs(len(m + 2 * stride) - 0.5f) < (deg < 10 ? 0.002f : 1e-3f));
        }
    }
    float a[9] = {0, 0, 0, 0, 1, 0, 0, 0, 1}, b[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, m[9];                                           // an axis without a length (a thing that opens)
    blend(m, a, b, 3, 0.5f); CHECK(std::fabs(m[0] - 0.5f) < 1e-6f);
}

// A screen of 2D draws: each a box at (x, y) of w x h PSP pixels.
struct Box { float x, y, w = 8.f, h = 12.f; int look = 0; int alpha = 255; uint64_t kind = 1; };
static std::vector<PspFlatVtx> corners(const Box& b) {
    std::vector<PspFlatVtx> v(6);
    const float x[2] = {b.x, b.x + b.w}, y[2] = {b.y, b.y + b.h}; const int cx[6] = {0, 1, 1, 0, 1, 0}, cy[6] = {0, 0, 1, 0, 1, 1};
    for (int i = 0; i < 6; i++) v[size_t(i)] = {x[cx[i]] / 240.f - 1.f, 1.f - y[cy[i]] / 136.f, {255, 255, 255, uint8_t(b.alpha)}};
    return v;
}
struct Shown { bool way; float x, y, w; int alpha; };   // where it was on the frame before, as far as the pictures in between show it
struct FlatScreen {
    PspFlatDraws d; uint32_t list = 0;
    std::vector<Shown> frame(const std::vector<Box>& b, bool known = true) {
        d.next_frame(known); list++;
        const std::vector<Shown> r = draw(b, true);
        list++;
        const std::vector<Shown> again = draw(b, false);   // the same list once more for the next picture
        CHECK(r.size() == again.size());
        for (size_t i = 0; i < r.size(); i++) CHECK(r[i].way == again[i].way && r[i].x == again[i].x && r[i].alpha == again[i].alpha);
        return r;
    }
    std::vector<Shown> draw(const std::vector<Box>& b, bool rec) {
        std::vector<Shown> r;
        for (const Box& q : b) {
            const auto v = corners(q);
            const PspFlatVtx* o = d.add(q.kind, uint64_t(q.look), v.data(), uint32_t(v.size()), list, rec);
            r.push_back(o ? Shown{true, (o[0].x + 1.f) * 240.f, (1.f - o[0].y) * 136.f, (o[1].x - o[0].x) * 240.f, o[0].c[3]} : Shown{false, q.x, q.y, q.w, q.alpha});
        }
        return r;
    }
};
static bool near(float a, float b) { return std::fabs(a - b) < 0.01f; }
static void test_flat() {
    const auto number = [](float x, float y, const char* s) { std::vector<Box> b; for (; *s; s++, x += 8.f) b.push_back({x, y, 8.f, 12.f, *s}); return b; };
    {   // a number that rises: every digit on its way from where it was, also equal ones, and one that has just changed
        FlatScreen s;
        CHECK(!s.frame(number(100, 80, "1000"))[0].way);
        auto r = s.frame(number(100, 77, "1000"));
        for (int i = 0; i < 4; i++) CHECK(r[size_t(i)].way && near(r[size_t(i)].x, 100.f + 8.f * float(i)) && near(r[size_t(i)].y, 80.f));
        r = s.frame(number(100, 74, "1234"));
        for (int i = 0; i < 4; i++) CHECK(r[size_t(i)].way && near(r[size_t(i)].y, 77.f));
        CHECK(!s.frame(number(100, 74, "1234"))[2].way);   // it stops
    }
    {   // sideways by just the width of a digit: the digits are not taken for their neighbours
        FlatScreen s;
        s.frame(number(100, 80, "1123"));
        auto r = s.frame(number(107, 80, "1123"));
        for (int i = 0; i < 4; i++) CHECK(r[size_t(i)].way && near(r[size_t(i)].x, 100.f + 8.f * float(i)));
        r = s.frame(number(114, 80, "1123"));
        for (int i = 0; i < 4; i++) CHECK(r[size_t(i)].way && near(r[size_t(i)].x, 107.f + 8.f * float(i)));
    }
    {   // a cursor that goes to the next line jumps; something that keeps going fast is followed from its second step on, and stops at once
        FlatScreen s;
        s.frame({{20, 40}}); CHECK(!s.frame({{20, 56}})[0].way); CHECK(!s.frame({{20, 56}})[0].way); CHECK(!s.frame({{20, 40}})[0].way);
        s.frame({{20, 40}}); CHECK(!s.frame({{50, 40}})[0].way);
        auto r = s.frame({{82, 40}}); CHECK(r[0].way && near(r[0].x, 50.f));
        r = s.frame({{110, 41}}); CHECK(r[0].way && near(r[0].x, 82.f));
        CHECK(!s.frame({{60, 41}})[0].way);   // turns round
        CHECK(!s.frame({{400, 200}})[0].way);
    }
    {   // the first of three equal icons goes away: the others stay where they are; a new one is not taken for an old one far away
        FlatScreen s;
        s.frame({{10, 10}, {10, 24}, {10, 38}});
        auto r = s.frame({{10, 24}, {10, 38}}); CHECK(!r[0].way && !r[1].way);
        r = s.frame({{10, 24}, {10, 38}, {300, 200}}); CHECK(!r[0].way && !r[1].way && !r[2].way);
    }
    {   // a gauge fills: only its end moves. Another draw of the same shape and picture kind but another texture does not matter
        FlatScreen s;
        s.frame({{50, 250, 60, 6, 0, 255, 7}, {50, 250, 60, 6, 0, 255, 8}});
        const auto r = s.frame({{50, 250, 64, 6, 0, 255, 7}, {50, 250, 60, 6, 0, 255, 8}});
        CHECK(r[0].way && near(r[0].x, 50.f) && near(r[0].w, 60.f) && !r[1].way);
    }
    {   // a fade goes along, blinking does not; colours of a thing that moves and blinks are those of now
        FlatScreen s;
        s.frame({{0, 0, 480, 272, 0, 200}});
        auto r = s.frame({{0, 0, 480, 272, 0, 160}}); CHECK(r[0].way && r[0].alpha == 200);
        s.frame({{0, 0, 480, 272, 0, 255}});
        r = s.frame({{0, 0, 480, 272, 0, 0}}); CHECK(r[0].alpha == 0);
        r = s.frame({{4, 0, 480, 272, 0, 255}}); CHECK(r[0].way && r[0].alpha == 255 && near(r[0].x, 0.f));
    }
    {   // a digit with a pulsing glow on it, two draws in one place: neither is taken for the other when a spark is drawn earlier than before
        FlatScreen s;
        s.frame({{82, 216, 26, 36, 3, 252}, {82, 216, 26, 36, 3, 124}, {120, 220, 5, 5, 9, 190}});
        const auto r = s.frame({{120, 220, 5, 5, 9, 190}, {82, 216, 26, 36, 3, 252}, {82, 216, 26, 36, 3, 133}});
        CHECK(!r[0].way && !r[1].way && r[2].way && r[2].alpha == 124);
    }
    {   // the frame before is not the one before this (a pause, a cut): everything as it is
        FlatScreen s;
        s.frame({{20, 40}}); CHECK(!s.frame({{22, 40}}, false)[0].way); CHECK(s.frame({{24, 40}})[0].way);
    }
    {   // many of many kinds, all moving: all found (the tables grow)
        FlatScreen s; std::vector<Box> b;
        for (int i = 0; i < 3000; i++) b.push_back({float(i % 60) * 8.f, float(i / 60) * 5.f, 7.f, 5.f, i % 11, 255, uint64_t(1 + i % 700)});
        s.frame(b); for (Box& q : b) q.x += 1.f;
        int n = 0; const auto r = s.frame(b);
        for (size_t i = 0; i < b.size(); i++) n += r[i].way && near(r[i].x, b[i].x - 1.f) && near(r[i].y, b[i].y);
        CHECK(n == 3000);
    }
}

int main() {
    test_pieces(); test_band(); test_flat(); test_turn();
    if (g_fail) { std::printf("%d checks failed\n", g_fail); return 1; }
    std::printf("all blend tests passed\n");
    return 0;
}
