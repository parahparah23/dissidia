// Host test for stage_models.cpp: a finer model keeps the game's points, stays closed, stays inside its limits and leaves the rest alone.
#include "../runtime/stage_models.h"
#include <cmath>
#include <cstdio>
#include <cstring>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

struct P3 { float x, y, z; };
static P3 sub(P3 a, P3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static float dot(P3 a, P3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static P3 cross(P3 a, P3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static float dist(P3 a, P3 b) { return std::sqrt(dot(sub(a, b), sub(a, b))); }
static P3 world(const StageModelDraw& d, const GeGpuVertex& v) { const float* m = d.world; const float* p = v.pos; return {m[0] * p[0] + m[3] * p[1] + m[6] * p[2] + m[9], m[1] * p[0] + m[4] * p[1] + m[7] * p[2] + m[10], m[2] * p[0] + m[5] * p[1] + m[8] * p[2] + m[11]}; }
static float seg_dist(P3 q, P3 a, P3 b) { const P3 d = sub(b, a); float t = dot(sub(q, a), d) / dot(d, d); t = t < 0 ? 0 : t > 1 ? 1 : t; return dist(q, {a.x + d.x * t, a.y + d.y * t, a.z + d.z * t}); }
static float tri_dist(P3 q, P3 a, P3 b, P3 c) {
    const P3 n = cross(sub(b, a), sub(c, a)); const float l = std::sqrt(dot(n, n)), h = dot(sub(q, a), n) / l;
    const P3 p = {q.x - n.x * h / l, q.y - n.y * h / l, q.z - n.z * h / l};
    if (dot(cross(sub(b, a), sub(p, a)), n) >= 0 && dot(cross(sub(c, b), sub(p, b)), n) >= 0 && dot(cross(sub(a, c), sub(p, c)), n) >= 0) return std::fabs(h);
    return std::fmin(seg_dist(q, a, b), std::fmin(seg_dist(q, b, c), seg_dist(q, c, a)));
}

static StageModelDraw draw(uint64_t tex) { StageModelDraw d; d.tex = tex; d.world[0] = d.world[4] = d.world[8] = 1; d.uvxf[0] = d.uvxf[1] = 1; return d; }
static void tri(StageModelDraw& d, P3 a, P3 b, P3 c) {
    for (const P3 p : {a, b, c}) { GeGpuVertex v{}; v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z; v.uv[0] = p.x; v.uv[1] = p.y; v.color[0] = uint8_t(40 + 100 * p.y); v.color[3] = 255; d.tris.push_back(v); }
}
// An 8-sided tower of radius 1 from y 0 to 1, facing out; with `caps` it is closed.
static P3 ring(int k, float y) { const float a = float(k) * 0.785398163f; return {std::cos(a), y, std::sin(a)}; }
static StageModelDraw tower(bool caps) {
    StageModelDraw d = draw(1);
    for (int k = 0; k < 8; k++) {
        const P3 a = ring(k, 0), b = ring(k + 1, 0), c = ring(k + 1, 1), e = ring(k, 1);
        tri(d, a, c, b); tri(d, a, e, c);
        if (caps) { tri(d, {0, 1, 0}, c, e); tri(d, {0, 0, 0}, a, b); }
    }
    return d;
}
static std::vector<P3> points(const StageModelDraw& d) { std::vector<P3> r; for (const auto& v : d.out) r.push_back(world(d, v)); return r; }
// Every edge of a closed surface is used once in each direction.
static bool closed(const std::vector<P3>& p) {
    std::vector<int> id(p.size());
    for (size_t i = 0; i < p.size(); i++) { id[i] = int(i); for (size_t j = 0; j < i; j++) if (dist(p[i], p[j]) < 1e-4f) { id[i] = id[j]; break; } }
    for (size_t i = 0; i < p.size(); i++) {
        const int a = id[i], b = id[i - i % 3 + (i + 1) % 3]; int same = 0, back = 0;
        for (size_t j = 0; j < p.size(); j++) { const int c = id[j], e = id[j - j % 3 + (j + 1) % 3]; same += c == a && e == b; back += c == b && e == a; }
        if (same != 1 || back != 1) return false;
    }
    return true;
}
static bool has(const std::vector<P3>& p, P3 q) { for (const P3 x : p) if (dist(x, q) < 1e-5f) return true; return false; }

int main() {
    {   // a closed model: stays closed, keeps the game's points, becomes round, faces out, stays in its budget
        std::vector<StageModelDraw> d = {tower(true)}; StageModelStyle st; st.max_out = 0.2f;
        const int made = stage_model_refine(d, st); const auto p = points(d[0]);
        CHECK(made > 32 && size_t(made) == p.size() / 3 && made <= st.budget);
        CHECK(closed(p));
        for (const auto& v : d[0].tris) CHECK(has(p, world(d[0], v)));
        float rmin = 9, rmax = 0, ymin = 9, ymax = -9;
        for (const P3 q : p) { if (q.y < 1e-4f || q.y > 1 - 1e-4f) { const float r = std::hypot(q.x, q.z); rmax = std::fmax(rmax, r); float e = 9; for (int k = 0; k < 8; k++) e = std::fmin(e, seg_dist({q.x, 0, q.z}, ring(k, 0), ring(k + 1, 0))); if (r > 0.9f && e > 1e-3f) rmin = std::fmin(rmin, r); } ymin = std::fmin(ymin, q.y); ymax = std::fmax(ymax, q.y); }
        CHECK(rmin > 0.99f && rmin < 2 && rmax < 1.01f);   // the rims are the circle through the game's eight points (flat sides: 0.924)
        CHECK(ymin > -1e-4f && ymax < 1 + 1e-4f);       // the flat top and bottom stay at their height
        for (size_t i = 0; i < p.size(); i += 3) { const P3 n = cross(sub(p[i + 1], p[i]), sub(p[i + 2], p[i])), c = {p[i].x + p[i + 1].x + p[i + 2].x, 0, p[i].z + p[i + 1].z + p[i + 2].z}; if (std::fabs(n.y) < 0.5f * std::sqrt(dot(n, n))) CHECK(dot(n, c) > 0); }
        for (size_t i = 0; i < d[0].out.size(); i++) { CHECK(std::fabs(d[0].out[i].uv[0] - p[i].x) < 0.1f); CHECK(std::fabs(d[0].out[i].uv[1] - p[i].y) < 0.1f); CHECK(std::abs(int(d[0].out[i].color[0]) - int(40 + 100 * p[i].y)) <= 1); CHECK(d[0].out[i].color[3] == 255); }

        std::vector<StageModelDraw> again = {tower(true)}; stage_model_refine(again, st);   // the same draws give the same mesh
        CHECK(again[0].out.size() == d[0].out.size() && !std::memcmp(again[0].out.data(), d[0].out.data(), d[0].out.size() * sizeof(GeGpuVertex)));

        std::vector<StageModelDraw> small = {tower(true)}; st.budget = 150;                 // fewer pieces rather than more triangles than allowed
        const int few = stage_model_refine(small, st); CHECK(few > 32 && few <= 150 && closed(points(small[0])));
    }
    {   // the limit on how far a point may leave the game's surface
        std::vector<StageModelDraw> d = {tower(true)}; StageModelStyle st; st.max_out = 0.02f;
        stage_model_refine(d, st); float far = 0;
        for (const P3 q : points(d[0])) { float best = 9; for (size_t i = 0; i < d[0].tris.size(); i += 3) best = std::fmin(best, tri_dist(q, world(d[0], d[0].tris[i]), world(d[0], d[0].tris[i + 1]), world(d[0], d[0].tris[i + 2]))); far = std::fmax(far, best); }
        CHECK(far > 0.01f && far < 0.0201f);
    }
    {   // a floor that is not part of the model lies along the tower's foot: the foot stays the lines it was, the open top rim is rounded
        std::vector<StageModelDraw> d = {tower(false), draw(2)};
        for (int k = 0; k < 8; k++) tri(d[1], {0, 0, 0}, ring(k + 1, 0), ring(k, 0));
        StageModelStyle st; st.max_out = 0.2f;
        CHECK(stage_model_refine(d, st, [](const StageModelDraw& x, size_t, const float*) { return x.tex == 1; }) > 0);
        CHECK(d[1].out.empty());
        int foot = 0, top = 0;
        for (const P3 q : points(d[0])) { float e = 9; for (int k = 0; k < 8; k++) e = std::fmin(e, std::fmin(seg_dist(q, ring(k, 0), ring(k + 1, 0)), seg_dist(q, ring(k, 1), ring(k + 1, 1)))); if (q.y < 1e-4f) { CHECK(e < 1e-4f); foot++; } if (q.y > 1 - 1e-4f && e > 0.01f) top++; }
        CHECK(foot > 0 && top > 0);
        for (const P3 q : points(d[0])) if (q.y < 1e-4f) { bool corner = false; for (int k = 0; k < 8; k++) corner = corner || dist(q, ring(k, 0)) < 1e-4f; CHECK(corner); }   // no point of its own on a kept line
    }
    {   // the draw's own matrix: the same model, twice as large and moved, in halved numbers
        std::vector<StageModelDraw> a = {tower(true)}, b = {tower(true)}; StageModelStyle st;
        for (auto& v : a[0].tris) for (float& x : v.pos) x = x * 2 + 3;   // a: the same world points without a matrix
        b[0].world[0] = b[0].world[4] = b[0].world[8] = 2; b[0].world[9] = b[0].world[10] = b[0].world[11] = 3;
        stage_model_refine(a, st); stage_model_refine(b, st); const auto pa = points(a[0]), pb = points(b[0]);
        CHECK(pa.size() == pb.size() && !pa.empty()); for (size_t i = 0; i < pa.size() && i < pb.size(); i++) CHECK(dist(pa[i], pb[i]) < 1e-4f);
    }
    {   // `level`: a rising, turning strip (stairs with a rail) is swept round but every point keeps the height the flat triangle had there
        std::vector<StageModelDraw> d = {draw(1)}; StageModelStyle st; st.level = true; st.max_out = 0.2f;
        const auto at = [](int k, float r) { const float a = float(k) * 0.5f; return P3{r * std::cos(a), float(k) * 0.3f, r * std::sin(a)}; };
        for (int k = 0; k < 6; k++) { tri(d[0], at(k, 2), at(k + 1, 3), at(k + 1, 2)); tri(d[0], at(k, 2), at(k, 3), at(k + 1, 3)); }
        CHECK(stage_model_refine(d, st) > 12); const auto p = points(d[0]); float rmax = 0;
        for (size_t i = 0; i < p.size(); i++) { CHECK(std::fabs(p[i].y - d[0].out[i].uv[1]) < 1e-4f); rmax = std::fmax(rmax, std::hypot(p[i].x, p[i].z)); }
        CHECK(rmax > 3.0f * std::cos(0.25f) + 0.05f && rmax < 3.02f);
    }
    {   // a picture painted flat on a round top (a ring on a disc) stays where it was in the world: the picture coordinates follow the new outline
        std::vector<StageModelDraw> d = {tower(true)}; StageModelStyle st; st.max_out = 0.2f;
        for (auto& v : d[0].tris) { v.uv[0] = v.pos[0]; v.uv[1] = v.pos[2]; }
        stage_model_refine(d, st); const auto p = points(d[0]); int n = 0; float rmax = 0;
        for (size_t i = 0; i < p.size(); i += 3) if (p[i].y > 0.999f && p[i + 1].y > 0.999f && p[i + 2].y > 0.999f) for (size_t k = i; k < i + 3; k++) {
            const float r = std::hypot(p[k].x, p[k].z), off = std::hypot(d[0].out[k].uv[0] - p[k].x, d[0].out[k].uv[1] - p[k].z); n++; rmax = std::fmax(rmax, r);
            CHECK(off < (r < 0.92f ? 1e-4f : 0.08f) && std::hypot(d[0].out[k].uv[0], d[0].out[k].uv[1]) < 1.0001f);   // inside the old outline exactly; past it the outline's own picture
        }
        CHECK(n > 24 && rmax > 0.99f);
    }
    {   // a step that stands on a wider round step: its foot lies on the lower step's flat top, which only slides along itself; the foot gets its own round shape
        std::vector<StageModelDraw> d = {tower(true), tower(false)}; StageModelStyle st; st.max_out = 0.2f;
        for (auto& v : d[0].tris) { v.pos[0] *= 2; v.pos[2] *= 2; }
        for (auto& v : d[1].tris) v.pos[1] += 1;
        stage_model_refine(d, st); float rmin = 9, rmax = 0; int n = 0;
        for (const P3 q : points(d[1])) if (q.y < 1.0001f) { const float r = std::hypot(q.x, q.z); rmin = std::fmin(rmin, r); rmax = std::fmax(rmax, r); n++; }
        CHECK(n > 16 && rmin > 0.99f && rmax < 1.01f);
    }
    {   // planks end in the middle of a rail's edges: where the rail becomes a sweep the planks' border goes with it, on the rail's own lines
        std::vector<StageModelDraw> d = {draw(1), draw(1)}; StageModelStyle st; st.level = true; st.max_out = 0.2f;
        const auto at = [](float k, float r) { const float a = k * 0.5f; return P3{r * std::cos(a), k * 0.3f, r * std::sin(a)}; };
        const auto mid = [&](int k) { const P3 a = at(float(k), 3), b = at(float(k + 1), 3); return P3{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2}; };
        for (int k = 0; k < 6; k++) {
            tri(d[0], at(float(k), 3), at(float(k + 1), 3.2f), at(float(k + 1), 3)); tri(d[0], at(float(k), 3), at(float(k), 3.2f), at(float(k + 1), 3.2f));   // the rail
            tri(d[1], at(float(k), 2), mid(k), at(float(k), 3)); tri(d[1], at(float(k), 2), at(float(k + 1), 2), mid(k)); tri(d[1], at(float(k + 1), 2), at(float(k + 1), 3), mid(k));   // two planks to each piece of rail
        }
        stage_model_refine(d, st); const auto rail = points(d[0]), plank = points(d[1]);
        CHECK(!rail.empty() && !plank.empty());
        float bow = 0, gap = 0; int on = 0;
        for (const P3 q : rail) if (std::hypot(q.x, q.z) < 3.1f) { float e = 9; for (int k = 0; k < 6; k++) e = std::fmin(e, seg_dist(q, at(float(k), 3), at(float(k + 1), 3))); bow = std::fmax(bow, e); }
        std::vector<int> id(plank.size());
        for (size_t i = 0; i < plank.size(); i++) { id[i] = int(i); for (size_t j = 0; j < i; j++) if (dist(plank[i], plank[j]) < 1e-4f) { id[i] = id[j]; break; } }
        for (size_t i = 0; i < plank.size(); i++) {   // the planks' border edges (no other plank on them) on the rail's side
            const size_t i2 = i - i % 3 + (i + 1) % 3; int back = 0;
            for (size_t j = 0; j < plank.size(); j++) back += id[j] == id[i2] && id[j - j % 3 + (j + 1) % 3] == id[i];
            if (back || std::hypot(plank[i].x, plank[i].z) < 2.85f || std::hypot(plank[i2].x, plank[i2].z) < 2.85f) continue;
            for (const P3 q : {plank[i], plank[i2]}) { float e = 9; for (size_t j = 0; j < rail.size(); j++) e = std::fmin(e, seg_dist(q, rail[j], rail[j - j % 3 + (j + 1) % 3])); gap = std::fmax(gap, e); on++; }
        }
        if (!(on > 12 && gap < 1e-4f)) std::printf("bow %f on %d gap %f\n", bow, on, gap);
        CHECK(bow > 0.05f); CHECK(on > 12 && gap < 1e-4f);
        for (size_t i = 0; i < plank.size(); i++) CHECK(std::fabs(plank[i].y - (float(d[1].out[i].color[0]) - 40) / 100) < 0.011f);   // the walk stays at its height (the baked colour holds it here)
    }
    {   // a point that lies on a line of a bent wall which itself stays straight (a post's upright edge) stays where it is, at its height
        std::vector<StageModelDraw> d = {draw(1), draw(1)}; StageModelStyle st; st.level = true; st.max_out = 0.2f;
        const auto at = [](float k, float y) { const float a = k * 0.5f; return P3{3 * std::cos(a), y, 3 * std::sin(a)}; };
        for (int k = 0; k < 6; k++) { tri(d[0], at(float(k), 0), at(float(k + 1), 0.5f), at(float(k + 1), 0)); tri(d[0], at(float(k), 0), at(float(k), 0.5f), at(float(k + 1), 0.5f)); }
        const auto out = [&](float k) { const P3 q = at(k, 0.5f); return P3{q.x * 1.1f, q.y, q.z * 1.1f}; };   // the wall's top
        for (int k = 0; k < 6; k++) { tri(d[0], at(float(k), 0.5f), out(float(k + 1)), at(float(k + 1), 0.5f)); tri(d[0], at(float(k), 0.5f), out(float(k)), out(float(k + 1))); }
        const P3 on = at(0, 0.377f);   // on the wall's end
        tri(d[1], on, {on.x * 0.7f, on.y, on.z * 0.7f}, {at(0.4f, 0).x * 0.7f, on.y, at(0.4f, 0).z * 0.7f});
        stage_model_refine(d, st); const auto wall = points(d[0]), p = points(d[1]);
        float bow = 0, e = 9;
        for (const P3 q : wall) bow = std::fmax(bow, std::hypot(q.x, q.z) - 3);
        for (const P3 q : p.empty() ? std::vector<P3>{world(d[1], d[1].tris[0])} : p) e = std::fmin(e, dist(q, on));
        if (e > 1e-3f) std::printf("the point on the post moved %f\n", e);
        CHECK(bow > 0.02f); CHECK(e < 1e-3f);
    }
    {   // shape from the picture's light and dark, and the game's points relaxed: still closed, also where the picture has a seam on every edge
        std::vector<StageModelDraw> flat = {tower(true)}, d = {tower(true)}; StageModelStyle st; st.smooth_deg = 100; st.n = 5; stage_model_refine(flat, st);
        std::vector<uint8_t> luma(32 * 32); for (size_t i = 0; i < luma.size(); i++) luma[i] = uint8_t((i % 32 / 4 + i / 32 / 4) % 2 ? 230 : 20);   // a chessboard
        d[0].luma = luma.data(); d[0].luma_w = d[0].luma_h = 32;
        for (size_t i = 0; i < d[0].tris.size(); i++) { d[0].tris[i].uv[0] += float(i / 3) * 0.37f; d[0].tris[i].uv[1] += float(i / 3) * 0.11f; }
        st.relief = 0.05f; st.relax = 0.5f; stage_model_refine(d, st); const auto p = points(d[0]), q = points(flat[0]);
        CHECK(p.size() == q.size() && closed(p));
        float most = 0, far = 0;
        for (size_t i = 0; i < p.size() && i < q.size(); i++) most = std::fmax(most, dist(p[i], q[i]));
        for (const P3 x : p) { float best = 9; for (size_t i = 0; i < d[0].tris.size(); i += 3) best = std::fmin(best, tri_dist(x, world(d[0], d[0].tris[i]), world(d[0], d[0].tris[i + 1]), world(d[0], d[0].tris[i + 2]))); far = std::fmax(far, best); }
        CHECK(most > 0.02f); CHECK(far < st.max_out + st.relief + 0.10f + 1e-4f);

        std::vector<StageModelDraw> on = {tower(false), draw(2)};   // and next to something that is not the model nothing moves: the foot stays on the floor's lines
        for (int k = 0; k < 8; k++) tri(on[1], {0, 0, 0}, ring(k + 1, 0), ring(k, 0));
        on[0].luma = luma.data(); on[0].luma_w = on[0].luma_h = 32;
        stage_model_refine(on, st, [](const StageModelDraw& x, size_t, const float*) { return x.tex == 1; });
        int foot = 0; for (const P3 x : points(on[0])) if (x.y < 0.02f) { bool corner = false; for (int k = 0; k < 8; k++) corner = corner || dist(x, ring(k, 0)) < 1e-4f; CHECK(corner); foot++; }
        CHECK(foot >= 8);
    }
    {   // a spike keeps its tip, and with `flat_tops` a cap keeps its rim: a square pole with a flat top becomes a round one with a flat top
        std::vector<StageModelDraw> d = {draw(1), draw(1)}; StageModelStyle st; st.smooth_deg = st.corner_deg = 100; st.flat_tops = true;
        const auto c = [](int k, float y) { const float a = float(k) * 1.57079633f; return P3{0.1f * std::cos(a), y, 0.1f * std::sin(a)}; };
        for (int k = 0; k < 4; k++) { tri(d[0], c(k, 0), c(k + 1, 2), c(k + 1, 0)); tri(d[0], c(k, 0), c(k, 2), c(k + 1, 2)); tri(d[1], {0, 2, 0}, c(k + 1, 2), c(k, 2)); }
        stage_model_refine(d, st); float top = 0, rmin = 9; int rim = 0;
        for (const P3 x : points(d[1])) top = std::fmax(top, x.y);
        for (const P3 x : points(d[0])) { top = std::fmax(top, x.y); if (x.y > 1.9999f) { rmin = std::fmin(rmin, std::hypot(x.x, x.z)); rim++; } }
        CHECK(top < 2.0001f); CHECK(rim > 8 && rmin > 0.085f);   // (a square's side is at 0.0707)

        std::vector<StageModelDraw> spike = {draw(1)};
        for (int k = 0; k < 4; k++) { tri(spike[0], c(k, 0), P3{0, 1, 0}, c(k + 1, 0)); }
        st.max_out = 1; stage_model_refine(spike, st); float wide = 0;
        for (const P3 x : points(spike[0])) if (x.y > 0.9f) wide = std::fmax(wide, std::hypot(x.x, x.z));
        CHECK(!spike[0].out.empty() && wide < 0.02f);   // near the tip it is as thin as the game's own (0.01 at this height), not a dome
    }
    {   // built parts: a square pole becomes a round shaft with a foot and a collar, as high as it was
        StageModelDraw d = draw(1);
        const auto sq = [](int k, float y) { const float a = float(k) * 1.570796327f; return P3{0.1f * std::cos(a), y, 0.1f * std::sin(a)}; };
        for (int k = 0; k < 4; k++) { tri(d, sq(k, 0), sq(k + 1, 6), sq(k + 1, 0)); tri(d, sq(k, 0), sq(k, 6), sq(k + 1, 6)); }
        const auto box = [&](P3 lo, float s) {   // something that is no pole and no crescent: left alone
            const auto q = [&](int i) { return P3{lo.x + s * float(i & 1), lo.y + s * float(i >> 1 & 1), lo.z + s * float(i >> 2 & 1)}; };
            static const int kFaces[][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
            for (const int* f : kFaces) { tri(d, q(f[0]), q(f[1]), q(f[2])); tri(d, q(f[0]), q(f[2]), q(f[3])); }
        };
        box({5, 0, 5}, 1);
        for (size_t i = 0; i < 24; i++) d.tris[i].color[0] = uint8_t(100 + 40 * (i / 6));   // each face its own baked light
        std::vector<StageModelDraw> v = {d}; std::vector<size_t> kept;
        CHECK(stage_model_build(v, nullptr, false, &kept) > 100 && v[0].plain && kept.size() == 1 && kept[0] == 36);
        const auto p = points(v[0]); float lo = 9, hi = -9, rmin = 9, rmax = 0, foot = 0, collar = 0; bool box_kept = p.size() > 36;
        for (size_t i = 0; i < 36 && box_kept; i++) box_kept = dist(p[i], world(d, d.tris[24 + i])) < 1e-6f;
        CHECK(box_kept);
        for (size_t i = 36; i < p.size(); i++) {
            const float r = std::hypot(p[i].x, p[i].z); lo = std::fmin(lo, p[i].y); hi = std::fmax(hi, p[i].y);
            if (p[i].y > 2.9f && p[i].y < 3.1f) { rmin = std::fmin(rmin, r); rmax = std::fmax(rmax, r); }
            if (p[i].y < 0.3f) foot = std::fmax(foot, r);
            if (p[i].y > 5.6f) collar = std::fmax(collar, r);
            CHECK(v[0].out[i].uv[0] >= -0.1001f && v[0].out[i].uv[0] <= 0.1001f && v[0].out[i].uv[1] >= -1e-4f && v[0].out[i].uv[1] <= 6.0001f);   // the picture's own part, nothing beside it
        }
        CHECK(std::fabs(lo) < 0.01f && std::fabs(hi - 6) < 0.01f);
        CHECK(rmin > 0.07f && rmax < 0.11f && rmax / rmin < 1.15f);   // round (a square: 1.41), no thicker than 1.5 times the square
        CHECK(foot > 1.4f * rmax && foot < 0.3f && collar > 1.2f * rmax && collar < 0.2f);
        CHECK(closed(std::vector<P3>(p.begin() + 36, p.end())));
        bool one = true;   // a point has one colour, whichever triangle it is a corner of: no saw teeth where two faces' light meets
        for (size_t i = 36; i < p.size(); i++) for (size_t j = i + 1; j < p.size(); j++) if (dist(p[i], p[j]) < 1e-6f && v[0].out[i].color[0] != v[0].out[j].color[0]) one = false;
        CHECK(one);
        std::vector<StageModelDraw> c = {d}; CHECK(stage_model_build(c, nullptr, true) < stage_model_build(v, nullptr, false));   // coarse: fewer
    }
    {   // built parts: the Sanctuary's basin, a bowl on half a circle whose rim rises into two horns at the ends of a leaning front
        StageModelDraw d = draw(1);
        const float R[6] = {1.54f, 1.745f, 1.862f, 1.862f, 1.66f, 1.35f};   // bottom, belly, side, rim, inside, floor; then their heights from the back to a horn
        const float Y[5][6] = {{0.237f, 0.393f, 0.58f, 0.822f, 0.682f, 0.619f}, {0.237f, 0.401f, 0.596f, 0.846f, 0.682f, 0.619f}, {0.237f, 0.416f, 0.635f, 0.931f, 0.713f, 0.619f}, {0.237f, 0.455f, 0.736f, 1.103f, 0.791f, 0.619f}, {0.237f, 0.533f, 0.924f, 1.454f, 0.973f, 0.619f}};
        const auto at = [&](int k, int j) { const float a = float(k) * 0.392699082f, y = Y[std::abs(k)][j]; return P3{R[j] * std::sin(a), y, 0.503f - R[j] * std::cos(a) + (std::abs(k) == 4 ? 0.257f * (y - 0.237f) : 0)}; };
        const auto lip = [&](int i) { const float x = 1.35f * float(i) / 3; return P3{x, 0.619f, 0.602f + 0.214f * (1 - x * x / 1.8225f)}; };
        for (int k = -4; k < 4; k++) {
            for (int j = 0; j < 5; j++) { tri(d, at(k, j), at(k, j + 1), at(k + 1, j + 1)); tri(d, at(k, j), at(k + 1, j + 1), at(k + 1, j)); }
            tri(d, at(k, 5), P3{0, 0.619f, 0.5f}, at(k + 1, 5));
        }
        for (int i = -3; i < 3; i++) { tri(d, lip(i), lip(i + 1), P3{0, 0.619f, 0.5f}); tri(d, at(i < 0 ? -4 : 4, 0), lip(i + 1), lip(i)); }
        for (int k : {-4, 4}) for (int j = 0; j < 5; j++) tri(d, at(k, 0), at(k, j), at(k, j + 1));
        std::vector<StageModelDraw> v = {d}, c = {d};
        const int made = stage_model_build(v), few = stage_model_build(c, nullptr, true);
        CHECK(made > 1000 && made < 6000 && few > 100 && few < 1500 && v[0].plain);
        const auto p = points(v[0]); float horn = 0, side = 0, front = -9, low = 9; bool floor = true, inside = true;
        for (size_t i = 0; i + 2 < p.size(); i += 3) {
            const P3 n = cross(sub(p[i + 1], p[i]), sub(p[i + 2], p[i])), m = {(p[i].x + p[i + 1].x + p[i + 2].x) / 3, (p[i].y + p[i + 1].y + p[i + 2].y) / 3, (p[i].z + p[i + 1].z + p[i + 2].z) / 3};
            const float r = std::hypot(m.x, m.z - 0.503f);
            if (r < 1.25f && m.z < 0.6f && m.y > 0.5f) floor = floor && std::fabs(m.y - 0.619f) < 0.02f && n.y > 0;   // people stand on it
            if (m.z < 0.3f && r > 1.83f) inside = inside && dot(n, {m.x, 0, m.z - 0.503f}) > 0;   // the hull faces out
        }
        for (const P3 x : p) { horn = std::fmax(horn, x.y); side = std::fmax(side, std::fabs(x.x)); front = std::fmax(front, x.z); low = std::fmin(low, x.y); }
        CHECK(floor); CHECK(inside); CHECK(horn < 1.46f && horn > 1.40f); CHECK(side < 1.88f && side > 1.84f && front < 0.84f && front > 0.78f && std::fabs(low - 0.237f) < 0.01f);
        for (const auto& t : d.tris) { float best = 9; for (size_t i = 0; i + 2 < p.size(); i += 3) best = std::fmin(best, tri_dist(world(d, t), p[i], p[i + 1], p[i + 2])); CHECK(best < 0.07f); }   // the same basin
    }
    {   // built parts: a crescent of diamonds between two arcs keeps its tips and outline and gets a lens for a cross-section, thin at the tips
        StageModelDraw d = draw(1); const float Ro = 1.319f, Co = 0.67f, Ri = 1.337f, Ci = 1.087f, T = 0.055f;
        const P3 tip[2] = {{-1.31f, 0.819f, 0}, {1.31f, 0.819f, 0}};
        const auto at = [&](float a, bool outer) { return outer ? P3{Ro * std::sin(a), Co - Ro * std::cos(a), 0} : P3{Ri * std::sin(a * 0.86f), Ci - Ri * std::cos(a * 0.86f), 0}; };
        P3 q[7][4];
        for (int k = 0; k < 7; k++) { const float a = (float(k) - 3) * 0.48f; const P3 o = at(a, true), i = at(a, false), m = {(o.x + i.x) / 2, (o.y + i.y) / 2, 0}; q[k][0] = o; q[k][1] = {m.x, m.y, T}; q[k][2] = i; q[k][3] = {m.x, m.y, -T}; }
        for (int k = 0; k < 6; k++) for (int j = 0; j < 4; j++) { tri(d, q[k][j], q[k + 1][j], q[k + 1][(j + 1) % 4]); tri(d, q[k][j], q[k + 1][(j + 1) % 4], q[k][(j + 1) % 4]); }
        for (int j = 0; j < 4; j++) { tri(d, tip[0], q[0][j], q[0][(j + 1) % 4]); tri(d, tip[1], q[6][(j + 1) % 4], q[6][j]); }
        std::vector<StageModelDraw> v = {d};
        CHECK(stage_model_build(v) > 100 && v[0].plain);
        const auto p = points(v[0]); CHECK(closed(p));
        float tips[2] = {9, 9}, thick_mid = 0, thick_tip = 0;
        for (const P3 x : p) {
            for (int k = 0; k < 2; k++) tips[k] = std::fmin(tips[k], dist(x, tip[k]));
            const float ro = std::hypot(x.x, x.y - Co), ri = std::hypot(x.x, x.y - Ci);
            CHECK(ro < Ro + 0.02f && ri > Ri - 0.02f);   // inside the outline
            if (std::fabs(x.x) < 0.2f) thick_mid = std::fmax(thick_mid, std::fabs(x.z));
            if (x.y > 0.6f) thick_tip = std::fmax(thick_tip, std::fabs(x.z));
        }
        CHECK(tips[0] < 0.01f && tips[1] < 0.01f);
        CHECK(thick_mid > 0.8f * T && thick_mid < 1.01f * T && thick_tip < 0.6f * T);
    }
    {   // the stage's rules: a stage without a known model is left alone, and so is everything that is not a model
        std::vector<StageModelDraw> d = {tower(true), tower(false)}; d[1].tex = 0;
        d[0].out = d[0].tris; stage_models(d);
        CHECK(d[0].out.empty() && d[1].out.empty());
    }
    std::printf(fails ? "%d checks failed\n" : "stage_models: ok\n", fails);
    return fails != 0;
}
