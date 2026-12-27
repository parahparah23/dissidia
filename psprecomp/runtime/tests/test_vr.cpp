// Eye matrices of the stereo prototype (psp_vr.h).
#undef NDEBUG
#include "psp_vr.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <array>
#include <chrono>
using namespace psp_vr;

static void apply(const float* m, const double* v, double* o) {
    for (int r = 0; r < 4; r++) { o[r] = 0; for (int c = 0; c < 4; c++) o[r] += m[c * 4 + r] * v[c]; }
}

int main() {
    {   // Space Warp without a choice: only on the headset itself, from 90 Hz; a choice wins
        using namespace psp_vr;
        assert(!space_warp_default(true, 0) && !space_warp_default(true, 72) && !space_warp_default(true, 80) && space_warp_default(true, 90) && space_warp_default(true, 120) && !space_warp_default(false, 120));
        assert(!space_warp()); set_space_warp(true); assert(space_warp()); set_space_warp(false); assert(!space_warp());
    }
    test_clock(0);
    // 45 degrees, near 0.5, far 500
    float P[16] = {}; P[5] = 2.4142f; P[0] = P[5] * 272.f / 480.f; P[10] = -1.002f; P[11] = -1.f; P[14] = -1.001f;
    double I[16]; const float zero[5] = {}; head_matrix(zero, I);
    auto ndc_x = [&](const float* m, double x, double z) {
        const double clip[4] = {P[0] * x, 0, 1, -z}; double o[4]; apply(m, clip, o); return o[0] / o[3];
    };
    Config c; float L[16], R[16];
    scene_matrix(c, 0, I, nullptr, P, L); scene_matrix(c, 1, I, nullptr, P, R);
    // same place in both eyes at the screen distance, crossed in front of it, uncrossed behind it
    assert(std::fabs(ndc_x(L, 0.5, -c.screen_dist) - ndc_x(R, 0.5, -c.screen_dist)) < 1e-5);
    assert(ndc_x(L, 0, -2) > ndc_x(R, 0, -2));
    assert(ndc_x(L, 0, -50) < ndc_x(R, 0, -50));
    // a headset (no shift): the offset of a point is IPD * focal length / distance
    c.screen_dist = 0;
    scene_matrix(c, 0, I, nullptr, P, L); scene_matrix(c, 1, I, nullptr, P, R);
    assert(std::fabs((ndc_x(L, 0, -4) - ndc_x(R, 0, -4)) - 0.064 * P[0] / 4) < 1e-5);
    // no eye distance and no head turn: the picture the game drew
    c.ipd = 0;
    scene_matrix(c, 0, I, nullptr, P, L);
    for (double d : {0.6, 5.0, 400.0}) {
        const double in[4] = {0.3 * d, -0.2 * d, 1, d}; double q[4]; apply(L, in, q);
        assert(std::fabs(q[0] - in[0]) < 1e-4 && std::fabs(q[1] - in[1]) < 1e-4 && std::fabs(q[2] - (-P[10] * d + P[14])) < 1e-4 && std::fabs(q[3] - d) < 1e-4);
    }
    // head turned left: what was straight ahead moves right
    const float left[5] = {10, 0, 0, 0, 0}; double H[16]; head_matrix(left, H);
    scene_matrix(c, 0, H, nullptr, P, L);
    assert(ndc_x(L, 0, -10) > 0.1);
    // 3D window: nothing moves in the window's plane, nearer things move against the eye, the farthest as much as it; depth stays the game's
    {
        const float eye[2] = {0.02f, -0.01f}, full1[4] = {1, 0, 1, 0}; float M[16]; double q[4];
        window_matrix(eye, 5.0, P, M);
        for (double d : {2.0, 5.0, 4000.0}) {
            const double in[4] = {0.3 * d, -0.2 * d, 1, d}; apply(M, in, q);
            const double move = q[0] / q[3] - 0.3;
            assert(std::fabs(q[3] - d) < 1e-3 && std::fabs(q[2] - (-P[10] * d + P[14])) < 1e-3 * d);
            assert(d == 5.0 ? std::fabs(move) < 1e-6 : d < 5.0 ? move < -0.02 : std::fabs(move - 0.02) < 1e-4);
            window_matrix_2d(eye, 5.0, float(d), full1, M); const double flat[4] = {0.3, -0.2, 0, 1}; double r[4]; apply(M, flat, r);
            assert(std::fabs(r[0] - q[0] / q[3]) < 1e-6 && std::fabs(r[1] - q[1] / q[3]) < 1e-6);   // 2D at a depth goes along with the 3D there
            window_matrix(eye, 5.0, P, M);
        }
        // a wide screen shows more at the sides, as big as before, and a full-screen fade still covers it
        set_window_size(200, 100); window_matrix(eye, 5.0, P, M); const double at5[4] = {5, 5, 1, 5}; apply(M, at5, q);
        float w, h, pw, ph; window_metres(&w, &h); panel_metres(&pw, &ph);
        assert(std::fabs(q[0] / q[3] - 0.5) < 1e-6 && std::fabs(q[1] / q[3] - 1) < 1e-6 && w == 2 * pw && h == ph);
        window_matrix_2d(eye, 5.0, 0, nullptr, M); const double corner[4] = {1, 1, 0, 1}; apply(M, corner, q); assert(q[0] == 1 && q[1] == 1);
        set_window_size(100, 100);
    }
    // panel: centred, panel_fill wide, and a right-half viewport lands on its right half
    const float full[4] = {1, 0, 1, 0}, half[4] = {0.5f, 0.5f, 1, 0};
    double o[4]; const double corner[4] = {1, 1, 0.25, 1}, mid[4] = {-1, 0, 0, 1};
    panel_matrix(c, 0, I, full, L); apply(L, corner, o);
    assert(std::fabs(o[0] / o[3] - c.panel_fill) < 1e-5 && std::fabs(o[1] / o[3] - c.panel_fill) < 1e-5 && std::fabs(o[2] / o[3] - 0.25) < 1e-5);
    panel_matrix(c, 0, I, half, L); apply(L, mid, o);
    assert(std::fabs(o[0] / o[3]) < 1e-5);
    // headset: an off-centre view, the head 1 m up and turned 90 degrees left; a point 5 m to the left is straight ahead
    Eye e; e.pos[1] = 1; e.quat[1] = std::sqrt(0.5f); e.quat[3] = std::sqrt(0.5f);
    e.fov[0] = std::atan(-1.4f); e.fov[1] = std::atan(0.8f); e.fov[2] = std::atan(0.9f); e.fov[3] = std::atan(-1.3f);
    double M[16]; headset_matrix(e, 1.0, P, M);
    auto at = [&](double x, double y, double z2) { const double v[4] = {x, y, z2, 1}; for (int r = 0; r < 4; r++) { o[r] = 0; for (int k = 0; k < 4; k++) o[r] += M[k * 4 + r] * v[k]; } };
    at(-5, 1, 0);
    assert(std::fabs(o[3] - 5) < 1e-5 && std::fabs(o[0] / o[3] - 0.6 / 2.2) < 1e-5 && std::fabs(o[1] / o[3] - 0.4 / 2.2) < 1e-5);
    // depth: from a fifth of the game's near plane to its far plane, nearer is less
    const double near = P[14] / (P[10] - 1.0) * 0.2, far = P[14] / (P[10] + 1.0), five = o[2] / o[3];
    at(-near, 1, 0); assert(std::fabs(o[2] / o[3] + 1) < 1e-4); assert(five > -1 && five < 1);
    at(-far, 1, 0); assert(std::fabs(o[2] / o[3] - 1) < 1e-4);
    at(-5, 1 + 0.9 * 5, 0); assert(std::fabs(o[1] / o[3] - 1) < 1e-5);            // the top edge of the view
    at(-5, 1, 1.4 * 5); assert(std::fabs(o[0] / o[3] + 1) < 1e-5);                // the left edge (left is +z now)
    // both views in the headset: a level horizon, and the stick follows the viewer
    start_headset(Mode::GameCamera);
    Eyes two; two.valid = true; two.eye[0].pos[0] = two.eye[1].pos[0] = 0; set_eyes(two);
    const double a = 0.35, ca = std::cos(a), sa = std::sin(a);                     // the game's camera looks down by a, from 3 m up
    const float down[12] = {1, 0, 0, 0, float(ca), float(sa), 0, float(-sa), float(ca), 0, float(-3 * ca), float(-3 * sa)};
    set_camera(down);
    eye_matrix(Kind::Scene, 0, P, full, L);
    {   // a matrix kept from before is only used for what it was made from: the projection, the depth range it stands in, the eye, the camera
        const auto made = [&](const float* p) { std::array<float, 16> m; eye_matrix(Kind::Scene, 0, p, full, m.data()); return m; };
        const auto with = [&](float a10, float a14) { std::array<float, 16> q; std::copy(P, P + 16, q.begin()); q[10] = a10; q[14] = a14; return q; };
        const auto first = made(P); assert(made(P) == first);
        for (int i = 1; i < 7; i++) assert(made(with(-1.002f - 0.001f * float(i), -2.f).data()) != first);
        assert(made(P) == first);
        const auto near_ = with(-1.02f, -1.001f), effect = with(-0.9f, -1.001f);   // (an effect's has no range of its own: it goes by the scene's before it)
        const auto one = made(effect.data()); made(near_.data()); const auto other = made(effect.data()); made(P); assert(one != other && made(effect.data()) == one); made(P);
        Eyes aside_ = two; aside_.eye[0].pos[0] = 0.1f; set_eyes(aside_); assert(made(P) != first); set_eyes(two); assert(made(P) == first);
    }
    // world point (0, 3, -10): on the horizon 10 m ahead; the game's camera has it above the middle of its view
    const double vy = ca * 3 + sa * 10 - 3 * ca, vz = sa * 3 - ca * 10 - 3 * sa, in2[4] = {0, P[5] * vy, 1, -vz};
    apply(L, in2, o);
    assert(vy > 1 && std::fabs(o[1] / o[3]) < 1e-5 && std::fabs(o[3] - 10) < 1e-4);
    // 2D next to a fighter at that point lands on the fighter, and only what an eye can see is drawn
    const float ty = float(P[5] * vy / -vz), here[3] = {0, float(vy), float(vz)}, behind[3] = {0, 0, 20}, below[3] = {0, -60, -5};
    tag_matrix(0, P, 0, ty, float(-vz), L);
    const double on[4] = {0, ty, 0, 1}, beside[4] = {0.1, ty, 0, 1}; apply(L, on, o);
    assert(std::fabs(o[1] / o[3]) < 1e-5 && std::fabs(o[3] - 10) < 1e-4);
    apply(L, beside, o); assert(o[0] / o[3] > 0.02);
    assert(sphere_visible(here, 0.1f) && !sphere_visible(behind, 1.f) && sphere_visible(behind, 40.f) && !sphere_visible(below, 1.f));
    toggle_view();
    // two fighters in line with the view, 40 m apart: the viewer stands behind the nearer one
    const float near0[3] = {0, 0, 0}, far0[3] = {0, 0, -40}; note_fighter(near0); note_fighter(far0); set_camera(down);
    const float nv[3] = {0, float(-3 * ca), float(-3 * sa)};   // the nearer one in the game camera's space
    assert(sphere_visible(nv, 0.5f));
    // with the lock-on target known: the arena from behind the player's fighter, facing the target, and the stick turned to match
    auto sees = [&](double x, double y, double z) {   // a world point through the left eye, the game's camera at the origin looking along -z
        const double in5[4] = {P[0] * x, P[5] * y, 1, -z}; eye_matrix(Kind::Scene, 0, P, full, L); apply(L, in5, o); return o[0] / o[3]; };
    const float still[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, me[3] = {0, 0, -10}, east[3] = {8, 0, -10}, north[3] = {0, 0, -30};
    // (a little from the right, so that the fighter does not hide his target)
    auto ahead = [&](double x, double y, double z, double far_, double near_) { const double q = sees(x, y, z); return std::fabs(q) < 0.25 && o[3] > near_ && o[3] < far_; };
    set_duel(me, east, 1); set_camera(still);
    assert(ahead(0, 1, -10, 8.5, 7) && ahead(8, 1, -10, 16.5, 14.5));
    assert(std::fabs(stick_turn() - std::acos(-1.0) / 2) < 0.2);                    // it looks about 90 degrees to the right of the game's camera
    float mid_[3]; assert(lock_target(mid_) && mid_[0] == 8 && mid_[1] == 1);
    {   // the player's eyes in the world: a point there has no depth and no offset in the scene's own matrix; and he stands behind his fighter
        float eye[3], chest[3], foe[3]; assert(sight(still, eye, chest, foe) && foe[0] == east[0] && foe[1] == 1 && chest[0] == me[0] && chest[1] == me[1] + 1 && chest[2] == me[2]);
        sees(eye[0], eye[1], eye[2]); assert(std::fabs(o[0]) < 1e-3 && std::fabs(o[1]) < 1e-3 && std::fabs(o[3]) < 1e-3);
        assert(chest[0] - eye[0] > 3);
    }
    test_clock(800); set_duel(me, north, 2); set_camera(still);                    // a new target: dark first, then facing it
    assert(ahead(8, 1, -10, 16.5, 14.5));
    test_clock(100); set_camera(still);
    assert(ahead(0, 1, -30, 28.5, 26.5) && std::fabs(stick_turn()) < 0.2 && fade() < 1.f);
    const auto watch = [&](const float* foe, int ms) { for (int i = 0; i < ms / 20; i++) { set_duel(me, foe, 2); test_clock(20); set_camera(still); } };   // (the game says where he is in every picture)
    {   // the fighter is in a move: the view waits with its turn, also with one that has just begun, and for the next blow of a combo
        const float south[3] = {0, 0, 20}; const float was = stick_turn();
        const auto go = [&](bool busy, int ms) { for (int i = 0; i < ms / 20; i++) { set_duel(me, south, 2, busy); set_camera(still); test_clock(20); } };
        go(true, 1200); assert(stick_turn() == was && fade() == 1.f && in_move());
        go(false, 120); go(true, 400); assert(stick_turn() == was && fade() == 1.f);
        go(false, 320); go(true, 60); assert(stick_turn() == was || std::fabs(stick_turn()) > 2.5f);   // (begun: called off, or done if it was dark already)
        go(false, 600); assert(std::fabs(stick_turn()) > 2.5f && !in_move());
        go(true, 100); recenter(); go(true, 200); assert(fade() < 1.f);                 // the camera button works at once
        watch(north, 1700);
    }
    {   // an attack: up is towards the opponent, down away from him, wherever he and the game's camera stand
        const float pi = std::acos(-1.f); float x = 0, y = -100, t = 9;
        attack_stick(0, 0, -100, &x, &y); assert(x == 0 && y == -100);                                // he is where the stick points: nothing changes
        x = 30, y = -95; attack_stick(0.1f, 0, -100, &x, &y); assert(x == 30 && y == -95);
        x = 0, y = -100; attack_stick(pi, 0, -100, &x, &y); assert(y > 99);                           // the fighters passed each other: up still means him
        x = 0, y = 100; attack_stick(pi, 0, 100, &x, &y); assert(y < -99);
        x = 0, y = -100; attack_stick(pi / 2, 0, -100, &x, &y); assert(x > 99);                       // he is on the camera's right
        x = 50, y = -80; attack_stick(pi, 100, 0, &x, &y); assert(x == 50 && y == -80);               // to the side: as for walking
        float mx, mz;   // the same at the moment the game decides, in the world: 0 looks along -z, right is +x
        const auto is = [&](float h, float rx, float ry, bool a, float x1, float z1) { meant_direction(h, rx, ry, a, &mx, &mz); return std::fabs(mx - x1) < 0.12f && std::fabs(mz - z1) < 0.12f; };
        assert(is(0, 0, -90, true, 0, -1) && is(0, 0, 90, true, 0, 1) && is(0, 90, 0, false, 1, 0) && is(pi / 2, 0, -90, false, -1, 0) && is(pi, 90, 0, false, -1, 0));
        meant_direction(0, 90, 0, true, &mx, &mz); assert(mz > 0.05f); meant_direction(0, -90, -5, true, &mx, &mz); assert(mz > 0.05f);   // to the side is never towards him
        const float south[3] = {0, 0, 20};
        assert(attack_turn(&t) && std::fabs(t) < 0.02f); set_duel(me, south, 2); assert(attack_turn(&t) && std::fabs(std::fabs(t) - pi) < 0.02f);   // known at once, before the next picture
        set_duel(me, north, 2);
    }
    const float aside[3] = {3, 0, -30}; set_duel(me, aside, 2); set_camera(still);  // a small move of the same target turns nothing
    assert(ahead(0, 1, -30, 28.5, 26.5));
    test_clock(800); const float off_[3] = {42, 0, -38}; set_duel(me, off_, 3); set_camera(still);   // a target 50 m away, to one side: the player's fighter stays in sight
    test_clock(100); set_camera(still);
    assert(ahead(0, 1, -10, 9, 7) && std::fabs(sees(42, 1, -38)) < 0.25);
    {   // the lock moves on several times in a row: one step, to the last of them; a new target that is in view already: none
        const float a1[3] = {0, 0, 20}, a2[3] = {-30, 0, -10}, a3[3] = {4, 0, -30}; int dark = 0; bool was = false;
        const auto run = [&](const float* foe, unsigned id, int ms) { for (int i = 0; i < ms / 20; i++) { set_duel(me, foe, id); set_camera(still); test_clock(20); const bool now = fade() < 0.5f; dark += now && !was; was = now; } };
        test_clock(800); run(a1, 11, 200); run(a2, 12, 160); run(a1, 13, 160); run(north, 2, 1500); assert(dark == 2 && ahead(0, 1, -30, 28.5, 26.5));   // the first at once, then one for the rest
        dark = 0; run(a3, 14, 1000); assert(dark == 0 && ahead(0, 1, -30, 29.5, 25.5));
        run(north, 2, 1000); assert(dark == 0);
        // two taps for the closest enemy: the lock passes over two others first. Not dark until the player is done, then once
        const auto pick = [&](const float* foe, unsigned id, int ms) { for (int i = 0; i < ms / 20; i++) { set_duel(me, foe, id, false, true); set_camera(still); test_clock(20); const bool now = fade() < 1.f; dark += now && !was; was = now; } };
        pick(a1, 21, 240); pick(a2, 22, 260); assert(dark == 0); run(a1, 23, 1500); assert(dark == 1);
        dark = 0; float by[3] = {6, 0, 0};                         // he runs past the player, from one side to the other and beyond, in 0.6 s: one turn, when he is there
        run(north, 2, 1500); dark = 0; for (int i = 0; i <= 30; i++) { const double a = i * 6 * 3.14159265 / 180; by[0] = float(6 * std::sin(a)); by[2] = float(-6 * std::cos(a)); run(by, 2, 20); }
        run(by, 2, 1500); assert(dark == 1);
        run(a1, 23, 1500); dark = 1;
        pick(a2, 24, 500); run(north, 2, 1500); assert(dark == 2 && ahead(0, 1, -30, 28.5, 26.5));
    }
    {   // a summon holds the fight: the game's camera stands still and says nothing for seconds, and the others stand far apart. The view stays at the player's fighter
        const float a1[3] = {60, 0, 40}, a2[3] = {-20, 12, 60};
        const auto held = [&](int ms) { for (int i = 0; i < ms / 20; i++) { test_clock(20); note_fighter(me); note_fighter(a1); note_fighter(a2); set_camera(still); } };
        const double was = sees(0, 1, -10), far_ = o[3];
        held(1400); assert(std::fabs(sees(0, 1, -10) - was) < 0.02 && std::fabs(o[3] - far_) < 0.2);
        end_duel(); held(700); assert(std::fabs(sees(0, 1, -10) - was) > 0.02 || std::fabs(o[3] - far_) > 0.2);   // it says there is no player's fighter: not held any longer
        set_duel(me, north, 2); set_camera(still);
    }
    set_duel(me, nullptr, 0); set_camera(still);                                   // no lock: the same heading
    assert(ahead(0, 1, -30, 28.5, 26.5) && !lock_target(mid_));
    {   // no lock and four fighters far apart: the view stays near the player's own
        const float a1[3] = {60, 0, 40}, a2[3] = {-20, 12, 60};
        for (int i = 0; i < 150; i++) { set_duel(me, nullptr, 0); note_fighter(me); note_fighter(a1); note_fighter(a2); set_camera(still); test_clock(20); }
        sees(0, 1, -10); assert(o[3] > 4 && o[3] < 16 && std::fabs(o[0] / o[3]) < 0.8);
        for (int i = 0; i < 300; i++) { set_duel(me, north, 2); set_camera(still); test_clock(20); }
        set_duel(me, nullptr, 0); set_camera(still);
    }
    // any pad's right stick in view 2: one step per push, the game does not see it
    const float st0 = stick_turn();
    assert(arena_stick(1, 0) && arena_stick(1, 0)); set_camera(still);
    assert(std::fabs(std::remainder(stick_turn() - st0 - 30 * std::acos(-1.0) / 180, 2 * std::acos(-1.0))) < 1e-3);
    assert(arena_stick(0, 0) && arena_stick(-1, 0)); set_camera(still);
    assert(std::fabs(stick_turn() - st0) < 1e-3 && arena_stick(0, 0));
    set_menu(true); assert(!arena_stick(1, 0)); set_menu(false);
    assert(arena_stick(1, 0) && arena_stick(0, 0)); set_camera(still);             // the camera button: back behind the fighter, in the dark
    recenter(); set_camera(still); test_clock(100); set_camera(still);
    assert(std::fabs(std::remainder(stick_turn() - st0, 2 * std::acos(-1.0))) < 1e-3);
    {   // the headset's forward is off: 90 degrees to the left, or a metre away; a small look aside or down is not
        const float h = std::sqrt(0.5f), here[3] = {0.1f, 1, 0}, away[3] = {0, 0, 1}, left[4] = {0, h, 0, h}, down[4] = {-h, 0, 0, h}, aside[4] = {0, 0.17f, 0, 0.985f};
        float at[3], turn[4];
        assert(!forward_off(here, down, at, turn) && !forward_off(here, aside, at, turn) && forward_off(away, aside, at, turn) && at[2] == 1);
        Eye a, b; b.pos[0] = 0.05f; b.quat[1] = std::sin(0.1f); b.quat[3] = std::cos(0.1f);       // 5 cm and 11 degrees in one picture: fast, but a head
        assert(!head_jumped(a, b, 0.014)); b.pos[0] = 0.5f; assert(head_jumped(a, b, 0.014)); b.pos[0] = 0;
        b.quat[1] = b.quat[3] = h; assert(head_jumped(a, b, 0.014) && !head_jumped(a, b, 0.2));    // 90 degrees: only after a long stop
        assert(forward_off(here, left, at, turn) && std::fabs(turn[1] - h) < 1e-5 && std::fabs(turn[3] - h) < 1e-5 && turn[0] == 0 && turn[2] == 0);
    }
    // the floating HUD: 10 degrees left and 20 down of where the player faces, turned towards them
    float hp[3], hq[4]; hud_place(10, -20, 2, hp, hq);
    assert(hp[0] < -0.3f && hp[1] < -0.6f && hp[2] < -1.8f && std::fabs(std::hypot(hp[0], hp[1], hp[2]) - 2) < 1e-5);
    // its face (+z of its own axes) points back at the player
    const double fz[3] = {2.0 * (hq[0] * hq[2] + hq[3] * hq[1]), 2.0 * (hq[1] * hq[2] - hq[3] * hq[0]), 1 - 2.0 * (hq[0] * hq[0] + hq[1] * hq[1])};
    for (int i = 0; i < 3; i++) assert(std::fabs(fz[i] + hp[i] / 2) < 1e-5);
    // the lines before a fight: the player stands near the fighter of the shot, rests there, and goes along when he goes
    auto scene = [&](std::initializer_list<Man> m, const float v[12]) { set_men(m.begin(), int(m.size())); set_camera(v); };
    set_men(nullptr, 0); set_burst(true); begin_picture(); assert(eyes_now().burst && !eyes_now().window);
    for (int i = 0; i < 5; i++) scene({{{0, -1, -5}, -1}}, still);
    assert(ahead(0, 0.4f, -5, 5.6, 2.9));
    double w0; { const double in8[4] = {0, P[5], 1, 5}; eye_matrix(Kind::Scene, 0, P, full, L); apply(L, in8, o); w0 = o[3]; }
    scene({{{0.25f, -1, -5}, -1}}, still); { const double in8[4] = {0, P[5], 1, 5}; eye_matrix(Kind::Scene, 0, P, full, L); apply(L, in8, o); assert(o[3] == w0); }   // a step aside: no move
    for (float z = -5; z >= -40; z -= 3) scene({{{0, -1, z}, -1}}, still);
    assert(ahead(0, 0.4f, -38, 8, 2) && stick_turn() == 0.f && fade() == 1.f);
    {   // a fighter 1 m under his floor and a camera at its height still leave the player's eyes kEyes above the floor; a cut: at once, never through black
        const float jump[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, -50, 0, 0};
        const Man low[2] = {{{0, -1, -5}, 0}, {{50, -1, -5}, 7}}; set_men(low, 2); begin_picture(); set_camera(jump); set_camera(jump); set_camera(still); set_camera(still);
        sees(0, kEyes, -5); assert(o[3] > 2.9 && o[3] < 5.6 && std::fabs(o[1] / o[3]) < 1e-3 && fade() == 1.f);   // that height is on the player's horizon
        float y = 0; assert(floor_at(1, -5, &y) && y == 0 && floor_at(50, -4, &y) && y == 7 && !floor_at(10, -5, &y));
        Man six[6]; for (int i = 0; i < 6; i++) six[i] = {{20.f * i, 0, 0}, float(i)}; set_men(six, 6); assert(floor_at(100, 0, &y) && y == 5);   // a free-for-all: the sixth counts too
        set_men(nullptr, 0); assert(!floor_at(1, -5, &y));
    }
    {   // who speaks is known: the player sits before him, whatever stands nearer to the game's camera, stays through its cuts, and nobody blocks the view
        const Man two[3] = {{{0, 0, -5}, 0}, {{30, 0, 0}, 0}, {{31, 0, 1.4f}, 0}};   // the third stands right in front of the speaker, a little to one side
        Speaker s; s.id = 7; s.pos[0] = 30; s.fwd[1] = 1; s.height = 1.6f; set_men(two, 3); set_speaker(s); show_made(made()); begin_picture(); set_camera(still);
        assert(ahead(30, 1.4, 0, 3.2, 2.4)); const double at = o[3];
        assert(std::fabs(sees(31, 1.4, 1.4)) > 0.3 || o[3] < 0);
        const float jump[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, -50, 0, 0};
        for (const float* v : {jump, jump, still, still}) set_camera(v);
        assert(ahead(30, 1.4, 0, 3.2, 2.4) && std::fabs(o[3] - at) < 1e-3);
        s.id = 8; s.pos[0] = 0; s.pos[2] = -5; set_speaker(s); show_made(made()); set_camera(still); assert(ahead(0, 1.4, -5, 3.2, 2.4));
        s.pos[0] = 12; set_speaker(s); show_made(made()); set_camera(still); assert(ahead(12, 1.4, -5, 3.2, 2.4)); s.pos[0] = 0; set_speaker(s); show_made(made()); set_camera(still);   // put somewhere else: seen from the front there at once
        s.id = 9; s.clear[0] = s.clear[1] = 0.3f; set_speaker(s); show_made(made()); set_camera(still); { float e0[3], e2[3]; seat_before(s, 0, e0); seat_before(s, 2, e2);   // a rock there: further round
            sees(e2[0], 1.4, e2[2]); assert(std::fabs(o[3]) < 0.05); sees(e0[0], 1.4, e0[2]); assert(std::fabs(o[3]) + std::fabs(o[0]) > 0.3); }
        set_speaker({}); show_made(made()); set_men(nullptr, 0);
    }
    set_burst(true, true); begin_picture(); assert(eyes_now().window && !eyes_now().burst && burst() && fade() == 1.f);   // an EX Burst: the 3D window in every view
    set_burst(false); begin_picture();
    {   // view 1 with comfort: a small turn or a shake of the game's camera does not reach the player, a big turn is one step in the dark
        set_view(Mode::GameCamera);
        const float man[3] = {0, 0, 0};
        auto cam = [&](double deg, double y) {   // 5 m behind him, turned about him
            const double w = deg * std::acos(-1.0) / 180, c = std::cos(w), n = std::sin(w);
            const float v[12] = {float(c), 0, float(n), 0, 1, 0, float(-n), 0, float(c), 0, float(-y), -5};
            set_duel(man, nullptr, 0); set_camera(v); };
        auto turned = [&] { return std::fabs(stick_turn()) * 180 / std::acos(-1.0); };   // between the game's camera and the player's heading
        cam(0, 1.5); assert(turned() < 0.1);
        cam(15, 1.8); assert(std::fabs(turned() - 15) < 0.1 && fade() < 1.f);
        test_clock(750);
        cam(40, 1.5); assert(std::fabs(turned() - 40) < 0.1);
        test_clock(220); cam(40, 1.5); test_clock(100); cam(40, 1.5); assert(turned() < 0.1 && fade() < 0.1f);   // (once the camera rests)
        set_comfort(Comfort::Edges); cam(80, 1.5); assert(stick_turn() == 0.f && fade() == 1.f); set_comfort(Comfort::Off); cam(80, 1.5); assert(stick_turn() == 0.f); set_comfort(Comfort::Full);
    }
    {   // comfort: the edges darken while the player is moved, more when it is faster, and only then
        const auto wait = [] { test_clock(10); };
        double x = 0; float z = 0;
        // the fighter runs to the side at `speed`, the game's camera behind him, turning at `turn` degrees per second; the highest and the last darkness
        const auto run = [&](double speed, double turn, int pictures) {
            static double heading = 0; float top = 0; auto t = clock_now();
            for (int i = 0; i < pictures; i++) {
                wait(); const auto n = clock_now(); const double dt = std::chrono::duration<double>(n - t).count(); t = n;
                x += speed * dt; heading += turn * dt * std::acos(-1.0) / 180;
                const float c = float(std::cos(heading)), s = float(std::sin(heading)), man[3] = {float(x), 0, z}, foe[3] = {float(x), 0, z - 6};
                const float v[12] = {c, 0, s, 0, 1, 0, -s, 0, c, -c * float(x), -1.5f, -s * float(x) - 5};
                set_duel(man, foe, 1); set_camera(v); top = std::max(top, edges());
            }
            return top; };
        set_view(Mode::GameCamera); run(0, 0, 200);                                     // (the checks above moved the view)
        for (Mode m : {Mode::GameCamera, Mode::Arena}) {
            set_view(m); run(0, 0, 60); assert(edges() == 0.f && run(0, 0, 20) == 0.f);
            run(6, 0, 60); const float slow = edges(); run(20, 0, 60); const float fast = edges();
            assert(slow > 0.02f && slow < 0.6f && fast > slow + 0.2f);
            set_comfort(Comfort::Off); assert(edges() == 0.f); set_comfort(Comfort::Full);
            set_burst(true); assert(edges() == 0.f); set_burst(false);
            run(0, 0, 80); assert(edges() > 0.02f && edges() < fast);                     // it eases out
            run(0, 0, 300); assert(edges() == 0.f);
        }
        orbit(30, 1); assert(run(0, 0, 10) == 0.f);                                     // a step is no movement
        // at most one step in the dark per 0.7 s, however the game's camera turns; its own turns darken the edges when only those are on
        set_view(Mode::GameCamera); run(0, 0, 5); int steps = 0; bool was = false; const auto t0 = clock_now(); float top = 0;
        while (clock_now() - t0 < std::chrono::milliseconds(2300)) { run(0, 200, 1); const bool dark = fade() < 1.f; steps += dark && !was; was = dark; top = std::max(top, edges()); }
        assert(steps >= 2 && steps <= 4 && top == 0.f);
        set_comfort(Comfort::Edges); run(0, 100, 60); assert(edges() > 0.5f && fade() == 1.f); set_comfort(Comfort::Full);
    }
    {   // the dark ring lies around straight ahead in each eye, whatever the eye's own field of view, and covers its corners
        Eyes q; q.valid = true; q.eye[0] = e; q.eye[0].quat[1] = 0; q.eye[0].quat[3] = 1; set_eyes(q);
        std::vector<MarkVertex> few, many; edge_mesh(0.1f, few); edge_mesh(1.f, many);
        const auto inner = [](const std::vector<MarkVertex>& v) { float r = 9; for (const auto& p : v) if (p.rgba) r = std::min(r, std::hypot(p.x, p.y)); return r; };
        assert(inner(many) < inner(few) && inner(many) > 0.5f);
        eye_matrix(Kind::Edges, 0, P, full, L); double M2[16]; headset_matrix(q.eye[0], 1.0, P, M2);
        for (const auto& p : many) {
            const double in7[4] = {p.x, p.y, 0, 1}; apply(L, in7, o);
            double w[4]; for (int r = 0; r < 4; r++) w[r] = M2[r] * p.x + M2[4 + r] * (p.y + 1) - M2[8 + r] + M2[12 + r];   // the same direction as a point of the room (the eye is 1 m up)
            assert(std::fabs(o[0] / o[3] - w[0] / w[3]) < 1e-4 && std::fabs(o[1] / o[3] - w[1] / w[3]) < 1e-4);
        }
        // recording for replay: after a cut of the game's camera nothing may be left out until the viewer's new place is found
        float shot[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, -1, -5};
        const auto shows = [] { for (int i = 0; i < 9; i++) show_made(made()); };
        set_camera(shot); rebase_camera(shot); test_clock(400); shows(); assert(rebase_camera(shot));
        shot[9] = 6; assert(!rebase_camera(shot)); test_clock(100); assert(!rebase_camera(shot)); test_clock(250); assert(!rebase_camera(shot)); shows(); assert(rebase_camera(shot));   // (a hitch: time alone is not enough)
        // a white flash becomes a dim grey, evenly; black, grey below it and strong colours stay
        uint8_t white[4] = {255, 255, 255, 200}, black[4] = {0, 0, 0, 255}, red[4] = {255, 40, 0, 90};
        dim_flash(white); dim_flash(black); dim_flash(red);
        assert(white[0] < 100 && white[0] == white[2] && white[3] == 200 && !black[0] && black[3] == 255 && red[0] == 255 && red[1] == 40);
        set_comfort(Comfort::Off); uint8_t full_[4] = {255, 255, 255, 255}; dim_flash(full_); assert(full_[0] == 255); set_comfort(Comfort::Full);
    }
    // a singular matrix is refused
    double z[16] = {}, inv[16]; assert(!invert(z, inv));
    {   // HUD parts: cells do not overlap; a part keeps its place on its surface, `lift` brings it nearer
        const HudPart p[4] = {{0, 0, 480, 272, 0, 0, 2, 240, 136, 0.005f, 0}, {0, 180, 232, 92, 20, -20, 2, 116, 226, 0.004f, 0}, {248, 180, 232, 92, -20, -20, 2, 364, 226, 0.004f, 0}, {0, 180, 232, 92, 20, -20, 2, 16, 226, 0.004f, 0.1f}};
        set_hud_parts(p, 4);
        int x[4], y[4]; for (int i = 0; i < 4; i++) hud_cell(i, &x[i], &y[i]);
        assert(hud_rows() == 272 + 92 + 92 && x[1] == 0 && y[1] == 272 && x[2] == 232 && y[2] == 272 && x[3] == 0 && y[3] == 364);
        float a[3], b[3], qa[4], qb[4], sz[2]; hud_part_place(p[1], a, qa, sz); hud_part_place(p[3], b, qb, sz);
        const float d = std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
        assert(std::fabs(d - std::sqrt(0.4f * 0.4f + 0.1f * 0.1f)) < 1e-4f && std::fabs(sz[0] - 0.928f) < 1e-5f);   // 100 pixels to the side and 10 cm nearer
    }
    {   // around the 3D window: low parts under it, the others above it, turned nowhere; the numbers of a part at its place, but nearer
        const HudPart p[3] = {{0, 180, 232, 92, 20, -20, 2, 104, 208, 0.004f, 0}, {0, 0, 240, 140, 20, 1, 2, 104, 70, 0.004f, 0}, {0, 180, 232, 92, 20, -20, 2, 104, 208, 0.004f, 0.06f}};
        Eyes e = eyes_now(); e.valid = e.window = true; show(e);
        float w, h, a[3], b[3], c[3], q[4], sa[2], sb[2], sc[2]; window_metres(&w, &h);
        hud_part_place(p[0], a, q, sa); hud_part_place(p[1], b, q, sb); hud_part_place(p[2], c, q, sc);
        assert(q[3] == 1 && a[1] + sa[1] / 2 < -h / 2 && b[1] + sb[1] / 2 > h / 2 + 0.1f && a[0] < 0 && std::fabs(sa[0] - w * 232 / 480) < 1e-5);
        assert(c[2] > a[2] && std::fabs(c[0] / c[2] - a[0] / a[2]) < 1e-5 && std::fabs(c[1] / c[2] - a[1] / a[2]) < 1e-5);
        const HudPart mid{196, 86, 88, 90, -21, 14, 1.9f, 240, 131, 0.0036f, 0, 0, 0, false, 0, false, -82}; hud_part_place(mid, a, q, sa);   // from the middle of the picture: a row of its own, clear of it
        assert(a[1] - sa[1] / 2 > h / 2 && std::fabs(a[0]) < 1e-5);
        e.window = false; show(e);
    }
    {   // HUD size and distance: a bigger part grows and stays as far from the middle, both of a surface keep their places; further away it looks the same
        const HudPart left{0, 180, 232, 92, 20, -19, 1.6f, 104, 208, 0.0036f, 0}, digits{20, 140, 216, 132, 20, -19, 1.6f, 104, 208, 0.0036f, 0.06f};
        struct Seen { float right, top, width, gap, dist; };
        const auto seen = [&](int size, int dist) {   // degrees from the middle to the part's near edges, how wide it looks, the digits' place on the panel in widths
            set_hud_size(size); set_hud_distance(dist);
            const HudPart q = hud_sized(left); float a[3], b[3], r[4], sz[2], sb[2]; hud_part_place(left, a, r, sz); hud_part_place(digits, b, r, sb);
            const float deg = 180 / std::acos(-1.f), half = std::atan((232 - 104) * q.size / q.dist) * deg, up = std::atan((208 - 180) * q.size / q.dist) * deg;
            return Seen{q.yaw - half, -q.pitch - up, sz[0] / q.dist, std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])) / sz[0], q.dist}; };
        const Seen was = seen(100, 100), big = seen(120, 100), small = seen(70, 100), far_ = seen(100, 175), all = seen(120, 175);
        assert(std::fabs(was.dist - 1.6f) < 1e-6f && std::fabs(was.width - 232 * 0.0036f / 1.6f) < 1e-5f);
        assert(std::fabs(big.width / was.width - 1.2f) < 1e-4f && std::fabs(small.width / was.width - 0.7f) < 1e-4f && std::fabs(far_.width - was.width) < 1e-5f && std::fabs(far_.dist - 2.8f) < 1e-5f);
        for (const Seen& v : {big, small, far_, all}) assert(v.right > was.right - 1e-3f && v.top > was.top - 1e-3f && std::fabs(v.gap - was.gap) < 1e-4f);
        set_hud_size(500); assert(hud_size() == 120); set_hud_size(100); set_hud_distance(100);
    }
    {   // a menu in layers: a picture of its own, nobody's place in it is taken, and from the middle of the room each layer covers just what the flat panel does
        const HudPart p[4] = {{0, 0, 480, 272, 0, 0, 2, 240, 136, 0.005f, 0}, {0, 180, 232, 92, 20, -20, 2, 116, 226, 0.004f, 0}, {0, 0, 480, 272, 0, 0, 0, 0, 0, 0, 0, true}, {240, 0, 240, 136, 0, 0, 0, 0, 0, 0, 0.25f, true}};
        set_hud_parts(p, 4); assert(menu_layer0() == 2 && hud_rows() == 272 + 92);
        begin_picture(); assert(!eyes_now().layers);
        set_menu_layers(true); assert(!eyes_now().layers); begin_picture(); assert(eyes_now().layers && hud_rows() == 272 + 136);   // only from picture to picture
        int x, y; hud_cell(2, &x, &y); assert(x == 0 && y == 0); hud_cell(3, &x, &y); assert(x == 0 && y == 272);
        float w, h, a[3], b[3], q[4], sa[2], sb[2]; panel_metres(&w, &h); set_hud_size(120); set_hud_distance(175); hud_part_place(p[2], a, q, sa); hud_part_place(p[3], b, q, sb); set_hud_size(100); set_hud_distance(100);   // (those are for fights)
        const float far0 = config().panel_dist, near0 = 0.75f * far0;
        assert(std::fabs(a[2] + far0) < 1e-5f && std::fabs(sa[0] - w) < 1e-5f && std::fabs(sa[1] - h) < 1e-5f && std::fabs(b[2] + near0) < 1e-5f && q[3] == 1.f);
        assert(std::fabs((b[0] - sb[0] / 2) / near0) < 1e-5f && std::fabs((b[0] + sb[0] / 2) / near0 - w / 2 / far0) < 1e-5f && std::fabs((b[1] + sb[1] / 2) / near0 - h / 2 / far0) < 1e-5f);   // the upper right quarter
        set_menu_layers(true, 1); hud_part_place(p[2], a, q, sa); hud_part_place(p[3], b, q, sb); set_menu_layers(true);                  // the second layer at the panel's place, the first behind it, each still covering the same
        assert(std::fabs(b[2] + far0) < 1e-5f && std::fabs(a[2] + 1.25f * far0) < 1e-5f && std::fabs(sa[0] - 1.25f * w) < 1e-5f);
        set_menus_3d(false); begin_picture(); assert(!eyes_now().layers); set_menus_3d(true);
        set_menu_layers(false); begin_picture(); assert(!eyes_now().layers);
        set_menu_layers(true); no_menu_layers(); begin_picture(); assert(!eyes_now().layers);                                          // a 3D model
        set_menu_layers(true); test_clock(550); begin_picture(); assert(!eyes_now().layers);   // the menu is gone and nobody said so
    }
    {   // text stands just before the nearest fighter ahead, at once after a cut, softly otherwise, and looks as large as ever
        const double two[2][3] = {{0.5, 0, -4}, {0, 0, 3}}, side[1][3] = {{9, 0, -2}};
        assert(text_distance(2.0, two, 1, 2.5, 0.001) > 3.6 && text_distance(3.0, two, 1, 2.5, 0.001) < 3.01);
        double d = 3.0; for (int i = 0; i < 300; i++) d = text_distance(d, two, 2, 2.5, 0.014);
        assert(std::fabs(d - 0.9 * std::hypot(0.5, 4)) < 0.01);
        for (int i = 0; i < 300; i++) d = text_distance(d, side, 1, 2.5, 0.014);
        assert(std::fabs(d - 2.5) < 0.01);
        HudPart p{0, 0, 480, 272, 0, 3, 5.f, 240, 136, 0.01f, 0}; p.follow = true; const HudPart q = hud_sized(p);
        assert(std::fabs(q.size / q.dist - p.size / p.dist) < 1e-6f);
    }
    {   // pieces of a menu: their own cells from the top again, and where the room says; the room goes dark when nobody renews it
        const HudPart p[4] = {{0, 0, 480, 272, 0, 0, 2, 240, 136, 0.005f, 0}, {60, 0, 184, 272, 0, 0, 0, 0, 0, 0, 0, 2, 0}, {0, 0, 480, 272, 0, 0, 0, 0, 0, 0, 0, 1}, {0, 0, 480, 272, 0, 0, 0, 0, 0, 0, 0.1f, 1}};
        set_hud_parts(p, 4); assert(menu_layer0() == 2);
        int x, y; hud_cell(1, &x, &y); assert(x == 0 && y == 0); hud_cell(2, &x, &y); assert(x == 0 && y == 0); hud_cell(3, &x, &y); assert(y == 272);
        assert(!room_frame(false));
        set_room([](Room& r) { r.sky = "x"; r.fade = 1; r.piece[0].width = 2; r.piece[0].pos[2] = -7; r.piece[0].yaw = 90; });
        const Room* r = room_frame(false); assert(r && r->light > 0.99f && room_shown() == r && room_fade() == 1);
        float a[3], q[4], s[2]; hud_part_place(p[1], a, q, s); assert(a[2] == -7 && s[0] == 2 && std::fabs(s[1] - 2 * 272.f / 184) < 1e-5f && std::fabs(q[1] - std::sqrt(0.5f)) < 1e-5f);
        {   // the panel in a piece's plane: its pixels lie on the piece's. The piece looks along x, so its picture's left is nearer or farther only
            float b[3], bq[4], bs[2]; assert(!room_panel(b, bq, bs));
            set_room([](Room& r) { r.sky = "x"; r.fade = 1; r.panel = 1; r.piece[0].width = 1.84f; r.piece[0].pos[2] = -7; r.piece[0].yaw = 90; });
            room_frame(false); assert(room_panel(b, bq, bs) && std::fabs(bs[0] - 4.8f) < 1e-5f && std::fabs(b[0]) < 1e-5f && std::fabs(b[1]) < 1e-5f && std::fabs(b[2] + 7 + 0.88f) < 1e-5f);
            room_frame(true); assert(!room_panel(b, bq, bs));
        }
        test_clock(550); r = room_frame(false); assert(r && r->light < 0.6f);
        test_clock(300); assert(!room_frame(false) && !room_shown());
        set_room([](Room& r) { r.sky = "x"; }); assert(room_frame(false)); room_away(); assert(!room_shown());   // straight into a fight
    }
    {   // marks in the world: digits as wide as their count, centred, the face towards the viewer; they go away when nobody renews them
        std::vector<MarkVertex> one, four;
        const auto width = [](const std::vector<MarkVertex>& v) { float a = 9, b = -9, y0 = 9, y1 = -9; for (const auto& p : v) { a = std::min(a, p.x); b = std::max(b, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); assert(p.z <= 0); } assert(y0 > -0.7f && y1 < 0.7f); return b - a; };
        mark_mesh({{0, 0, 0}, 8, 1, 0, 1}, one); mark_mesh({{0, 0, 0}, 8888, 1, 0, 1}, four);
        assert(one.size() && one.size() % 3 == 0 && four.size() == 4 * one.size());
        assert(width(four) > 3.f * width(one));
        assert(width(one) > 0.65f && width(one) < 0.8f);   // the dark edge lies outside the digit, not inside
        const WorldMark m{{1, 2, 3}, 5, 1, 0, 1}; set_world_marks(&m, 1); assert(world_marks().size() == 1);
        test_clock(300); assert(world_marks().empty());
    }
    {   // a mark with its own shape in the 3D window: its foot where the scene has that point, upright and to scale over it, at the edge when it is outside
        set_burst(true, true); begin_picture(); assert(eyes_now().window);
        const float view[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, -2, -6};   // the camera 2 m up, 6 m back
        WorldMark m{{1, 1, 0}, 0, 1, 0, 1}; m.upright = true; m.mesh = {{0, 0, 0, ~0u}}; float M[16], W[16], eye[2]; double q[4], r[4];
        for (int e = 0; e < 2; e++) {
            assert(mark_matrix(e, view, P, m, M)); window_place(e, eye); window_matrix(eye, window_plane(), P, W);
            for (double up : {0.0, 1.5}) {
                const double v[4] = {0, up, 0, 1}, c[4] = {P[0] * 1, P[5] * (up - 1), 1, 6}; apply(M, v, q); apply(W, c, r);
                assert(std::fabs(q[0] / q[3] - r[0] / r[3]) < 1e-5 && std::fabs(q[1] / q[3] - r[1] / r[3]) < 1e-5);
            }
        }
        m.pos[0] = 40; const double o0[4] = {0, 0, 0, 1};
        mark_matrix(0, view, P, m, M); apply(M, o0, q); assert(q[0] / q[3] > 1.5);
        m.keep = true; mark_matrix(0, view, P, m, M); apply(M, o0, q); assert(std::fabs(q[0] / q[3] - 0.95) < 0.1);
        m.pos[2] = 20; assert(!mark_matrix(0, view, P, m, M));   // behind the camera
        std::vector<MarkVertex> own; mark_mesh(m, own); assert(own.size() == 1);
        // a line: its places are where the scene has them, in the window and in the room, and a side of it stands across the view
        WorldMark l{{0, 0, 0}, 0, 0.1f, 0.01f, 1}; for (int i = 0; i < 5; i++) l.line.push_back({{-4.f + 2.f * i, 2, 0}, 1, 0x80FFFFFFu});
        const float at[3] = {0, 2, 6}; std::vector<MarkVertex> t; line_mesh(l, at, t); assert(t.size() == 4 * 18);
        float y0 = 9, y1 = -9; for (const auto& v : t) { assert(std::fabs(v.z) < 1e-5f); y0 = std::min(y0, v.y); y1 = std::max(y1, v.y); if (std::fabs(v.y - 2) > 0.1f) assert(v.rgba >> 24 == 0); } assert(y1 - y0 > 0.2f && y1 - y0 < 0.4f);
        for (int room = 0; room < 2; room++) {
            if (room) { set_burst(false); begin_picture(); assert(!eyes_now().window); set_camera(view); }
            WorldMark p{{1, 1.5f, 0}, 0, 1, 0, 1}; p.mesh = {{0, 0, 0, ~0u}};   // a mark at the same place
            for (int e = 0; e < 2; e++) { assert(mark_matrix(e, view, P, l, M) && mark_matrix(e, view, P, p, W)); const double v[4] = {1, 1.5, 0, 1}, o[4] = {0, 0, 0, 1}; apply(M, v, q); apply(W, o, r);
                assert(std::fabs(q[0] / q[3] - r[0] / r[3]) < 1e-4 && std::fabs(q[1] / q[3] - r[1] / r[3]) < 1e-4); }
        }
        std::vector<MarkVertex> hole; mark_shape({{{0, 0}, {4, 0}, {4, 4}, {0, 4}}, {{1, 1}, {1, 3}, {3, 3}, {3, 1}}}, 0.01f, hole);   // a square with a square hole
        double area = 0; for (size_t i = 0; i + 2 < hole.size(); i += 3) area += 0.5 * std::fabs((hole[i + 1].x - hole[i].x) * (hole[i + 2].y - hole[i].y) - (hole[i + 2].x - hole[i].x) * (hole[i + 1].y - hole[i].y)); assert(std::fabs(area - 12) < 1e-4);
        set_burst(false); begin_picture();
    }
    {   // a summon: its 3D 4 m before the game's camera and the 2D over it stand at the same place, for both eyes
        for (int eye = 0; eye < 2; eye++) {
            float m3[16], m2[16]; shot_matrix(eye, false, P, m3); shot_matrix(eye, true, P, m2);
            const double solid[4] = {P[0] * 1.0, P[5] * 0.5, 1, 4}, sheet[4] = {P[0] * 0.25, P[5] * 0.125, 0, 1}; double p[4], q[4];
            apply(m3, solid, p); apply(m2, sheet, q);
            assert(p[3] > 1 && std::fabs(p[0] / p[3] - q[0] / q[3]) < 1e-5 && std::fabs(p[1] / p[3] - q[1] / q[3]) < 1e-5 && std::fabs(p[3] - q[3]) < 1e-5);
        }
    }
    {   // display rates: a step up or down the headset's list, and nothing it does not have
        assert(next_rate(0, 1) == 0 && rate() == 0);
        const float hz[] = {90, 72, 120, 80.001f}; report_rates(hz, 4); report_rate(72);
        assert(rate() == 72 && next_rate(0, 1) == 72 && next_rate(72, 1) == 80 && next_rate(120, 1) == 120 && next_rate(120, -1) == 90 && next_rate(72, -1) == 72);
        set_rate(144); assert(wanted_rate() == 0 && rate() == 72);
        set_rate(90); assert(wanted_rate() == 90 && rate() == 90);
    }
    {   // a flat effect: seen from the game's camera it stays as it is; from the side it turns round its own middle, upright, to face the viewer
        double stage[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, t[16]; const float at[3] = {0, 0, -10};
        const double front[3] = {0, 0, 0}, side[3] = {10, 0, -10}, above[3] = {0, 10, -10};
        assert(sheet_turn(stage, front, at, t)); for (int i = 0; i < 16; i++) assert(std::fabs(t[i] - stage[i]) < 1e-6);
        assert(sheet_turn(stage, side, at, t));
        const double mid[4] = {0, 0, -10, 1}, right[4] = {1, 0, -10, 1}, top[4] = {0, 1, -10, 1}; double p[4];
        float tf[16]; for (int i = 0; i < 16; i++) tf[i] = float(t[i]);
        const auto put = [&](const double* v) { ::apply(tf, v, p); };
        put(mid); assert(std::fabs(p[0]) < 1e-6 && std::fabs(p[2] + 10) < 1e-6);
        put(right); assert(std::fabs(p[0]) < 1e-6 && std::fabs(p[2] + 11) < 1e-6);   // its right is the viewer's right, who looks along -x
        put(top); assert(std::fabs(p[1] - 1) < 1e-6);
        assert(!sheet_turn(stage, above, at, t));
        // a 3D sprite 8 m away, half a metre to each side: it lands where the 3D there does, as big, seen from any side
        set_view(Mode::GameCamera); set_burst(false); begin_picture();
        for (double turn : {0.0, 1.0}) {
            const float v43[12] = {float(std::cos(turn)), 0, float(std::sin(turn)), 0, 1, 0, float(-std::sin(turn)), 0, float(std::cos(turn)), 0, 0, 0}; set_camera(v43);
            float c4[4][4] = {{-0.5f, -0.5f, 0, 1}, {0.5f, -0.5f, 0, 1}, {0.5f, 0.5f, 0, 1}, {-0.5f, 0.5f, 0, 1}}; float* const c[4] = {c4[0], c4[1], c4[2], c4[3]};
            for (auto& q : c4) { q[0] *= P[0] / 8; q[1] *= P[5] / 8; }
            stand_sprite(P, 8, c); float x = 0, y = 0, w = 0; for (auto& q : c4) { x += q[0] / 4; y += q[1] / 4; w += q[3] / 4; }
            assert(std::fabs(x) < 1e-4 && std::fabs(y) < 1e-4 && std::fabs(w - 8) < 1e-4 && std::fabs(c4[2][1] - c4[1][1] - P[5]) < 0.02);
        }
    }
    {   // the head's own camera: the eyes stand where they are, and going through it lands a point where the eye's own matrix does
        double F[2][4][4]; const double yaw = 0.7, c = std::cos(yaw), d = std::sin(yaw);
        for (int e = 0; e < 2; e++) {   // eyes 6 cm apart around (3, 2, 5), turned, each with its own lopsided projection
            const double at[3] = {3 + (e ? 0.03 : -0.03) * c, 2, 5 - (e ? 0.03 : -0.03) * d}, v[3][3] = {{c, 0, -d}, {0, 1, 0}, {d, 0, c}};
            double s[3][4]; for (int i = 0; i < 3; i++) { for (int k = 0; k < 3; k++) s[i][k] = v[i][k]; s[i][3] = -(v[i][0] * at[0] + v[i][1] * at[1] + v[i][2] * at[2]); }
            for (int k = 0; k < 4; k++) { F[e][0][k] = 0.9 * s[0][k] + (e ? -0.1 : 0.1) * s[2][k]; F[e][1][k] = 1.1 * s[1][k]; F[e][2][k] = -0.2 * (k == 3) + 0.01 * s[2][k]; F[e][3][k] = -s[2][k]; }
        }
        float view[12], proj[16], m[2][16], pos[2][3]; assert(head_camera(F, view, proj, m, pos));
        assert(std::fabs(pos[0][0] - (3 - 0.03 * c)) < 1e-4 && std::fabs(pos[1][2] - (5 - 0.03 * d)) < 1e-4 && std::fabs(pos[1][1] - 2) < 1e-4);
        const double X[4] = {1, 2.5, -4, 1};
        for (int e = 0; e < 2; e++) {
            double q[4], h[4], got[4], want[4];
            for (int i = 0; i < 3; i++) q[i] = view[i] * X[0] + view[3 + i] * X[1] + view[6 + i] * X[2] + view[9 + i]; q[3] = 1;
            ::apply(proj, q, h); ::apply(m[e], h, got);
            for (int i = 0; i < 4; i++) want[i] = F[e][i][0] * X[0] + F[e][i][1] * X[1] + F[e][i][2] * X[2] + F[e][i][3];
            {   // one eye alone: nothing but turned and moved, the eye itself in the middle, straight ahead along -z
                float v1[12], p1[16]; double a[4], b[4]; assert(eye_camera(F[e], v1, p1));
                for (int i = 0; i < 3; i++) { a[i] = v1[i] * X[0] + v1[3 + i] * X[1] + v1[6 + i] * X[2] + v1[9 + i]; assert(std::fabs(v1[i] * pos[e][0] + v1[3 + i] * pos[e][1] + v1[6 + i] * pos[e][2] + v1[9 + i]) < 1e-4); } a[3] = 1;
                ::apply(p1, a, b); for (int i = 0; i < 4; i++) assert(std::fabs(b[i] - want[i]) < 1e-3);
                assert(std::fabs(std::hypot(a[0], a[1], a[2]) - std::hypot(X[0] - pos[e][0], X[1] - pos[e][1], X[2] - pos[e][2])) < 1e-4 && std::fabs(p1[3]) + std::fabs(p1[7]) + std::fabs(p1[15]) < 1e-4 && std::fabs(p1[11] + 1) < 1e-4);
            }
            want[0] = 0.5 * (want[0] + (e ? 1 : -1) * want[3]);
            for (int i = 0; i < 4; i++) assert(std::fabs(got[i] - want[i]) < 1e-3);
        }
        for (auto& r : F[0]) for (double& x : r) x = 0;
        assert(!head_camera(F, view, proj, m, pos) && !eye_camera(F[0], view, proj));
    }
    std::puts("vr matrices ok");
}
