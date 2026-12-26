#pragma once
// Effect meshes the game writes anew every frame, already placed in the world (dust, shards, ground shadows, streaks): each is a list of small
// pieces (a sprite, a quad) in a fixed order. A piece that ends leaves the list and the later ones move up, a new one joins at the end, so
// piece 7 is often not what piece 7 was a frame ago. psp_line_up finds what every piece was: the two lists are lined up in order, the way
// that moves everything least from where it should be by now.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

struct PspPiece {
    float p[2][3];    // its first and last vertex
    float uv[2][2];   // their texture coordinates: a piece keeps its picture
    float go[3];      // how far it should go until the next frame (what the pieces did last)
};

struct PspLineUp { std::vector<float> d; std::vector<uint8_t> how; };   // working memory, kept between calls

/// One pass over the pairs at most `reach` places apart; the sum of what the best way costs.
inline float psp_line_up_pass(const PspPiece* a, int na, const PspPiece* b, int nb, float gap, float uvc, int reach, PspLineUp& w) {
    const int W = 2 * reach + 1;
    const float big = 1e20f;
    w.d.assign(size_t(nb + 1) * size_t(W), big); w.how.assign(size_t(nb + 1) * size_t(W), 0);
    const auto at = [&](int j, int i) { return size_t(j) * size_t(W) + size_t(i - j + reach); };   // j of b and i of a lined up so far
    for (int j = 0; j <= nb; j++) for (int i = std::max(0, j - reach), e = std::min(na, j + reach); i <= e; i++) {
        if (!i || !j) { w.d[at(j, i)] = gap * float(i + j); w.how[at(j, i)] = i ? 1 : 2; continue; }
        const PspPiece &p = a[i - 1], &q = b[j - 1];
        float s = 0.f;
        for (int v = 0; v < 2; v++) { const float x = q.p[v][0] - p.p[v][0] - p.go[0], y = q.p[v][1] - p.p[v][1] - p.go[1], z = q.p[v][2] - p.p[v][2] - p.go[2]; s += std::sqrt(x * x + y * y + z * z); }
        s *= 0.5f;
        if (s > 1e-3f && std::fabs(p.uv[0][0] - q.uv[0][0]) + std::fabs(p.uv[0][1] - q.uv[0][1]) + std::fabs(p.uv[1][0] - q.uv[1][0]) + std::fabs(p.uv[1][1] - q.uv[1][1]) > 0.02f) s += uvc;
        const float x = w.d[at(j - 1, i - 1)] + s;
        const float u = i - 1 >= j - reach ? w.d[at(j, i - 1)] + gap : big, l = i <= j - 1 + reach ? w.d[at(j - 1, i)] + gap : big;
        const float m = std::min(x, std::min(u, l));
        w.d[at(j, i)] = m; w.how[at(j, i)] = m == x ? 0 : m == u ? 1 : 2;
    }
    return w.d[at(nb, na)];
}

/// from[j] = the piece of a[0..na) that b[j] was, -1 = it is new.
/// A piece that starts or ends counts as much as moving `gap` metres off the expected way (pairs further off than twice that are no pairs),
/// another picture as much as `uvc` metres.
inline void psp_line_up(const PspPiece* a, int na, const PspPiece* b, int nb, float gap, float uvc, int* from, PspLineUp& w) {
    for (int j = 0; j < nb; j++) from[j] = -1;
    if (na < 1 || nb < 1) return;
    const int more = std::abs(na - nb);
    int reach = more + 3;   // the lists stay close to each other. A way that leaves this band drops or adds at least 2 (reach + 1) - more pieces: when the best one within costs less, it is the best of all
    while (!(psp_line_up_pass(a, na, b, nb, gap, uvc, reach, w) <= gap * float(2 * (reach + 1) - more)) && reach < more + 24) reach = std::min(2 * reach, more + 24);
    for (int i = na, j = nb; i > 0 && j > 0;) {
        const uint8_t h = w.how[size_t(j) * size_t(2 * reach + 1) + size_t(i - j + reach)];
        if (h == 0) { from[j - 1] = i - 1; i--; j--; } else if (h == 1) i--; else j--;
    }
}
