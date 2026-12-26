#pragma once
// psp_tex_halves.h: symbols the game stores as one half of a mirror image, in a picture the game module draws again.
//
// The game draws such a symbol as two 2D pieces that read the same part of a texture, the second one mirrored. In a redrawn picture
// (psp_texpack_set_editor) the symbol may be something that is not its own mirror image, a letter for example. The module then names, while
// it draws, the half and what each of the two pieces is to read, and the runtime changes the pieces' texture coordinates on their way to
// the GPU (psp_ge_draw.cpp). Only the drawing changes, nothing in the game's memory.
#include <algorithm>
#include <cmath>

// Boxes are x0, y0, x1, y1 in the game's pixels; `own` and `other` as they stand on the screen (x0 > x1: read right to left).
struct PspTexHalf {
    float box[4];     // the half that both pieces show
    float own[4];     // what the piece drawn as it is stored is to read
    float other[4];   // and what the mirrored one is to read
    bool lower;       // the mirrored piece lies below (the half is a top one), else to the right
};
constexpr int PSP_TEX_HALVES_MAX = 4;

// One piece of the game's: `n` vertices with pos (x to the right, y down) and uv (in the texture's pixels); 2 are a sprite's corners. Returns 0
// when it does not show `h`'s box, 1 when it shows it as stored, 2 when mirrored. With `read`, uv is changed to what the piece is to read,
// upright also where the game turns the piece over.
template <typename Vertex> int psp_tex_half_piece(const PspTexHalf& h, Vertex* v, int n, bool read) {
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f}, m[4] = {};   // the box read; the middle of x, y, u, v
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < 2; k++) { lo[k] = std::min(lo[k], v[i].uv[k]); hi[k] = std::max(hi[k], v[i].uv[k]); }
        const float q[4] = {v[i].pos[0], v[i].pos[1], v[i].uv[0], v[i].uv[1]};
        for (int k = 0; k < 4; k++) m[k] += q[k] / float(n);
    }
    constexpr float edge = 0.6f;   // (coordinates at the pixels' centres count as the box)
    const float bw = h.box[2] - h.box[0], bh = h.box[3] - h.box[1];
    if (lo[0] < h.box[0] - edge || lo[1] < h.box[1] - edge || hi[0] > h.box[2] + edge || hi[1] > h.box[3] + edge) return 0;
    if (hi[0] - lo[0] < 0.5f * bw || hi[1] - lo[1] < 0.5f * bh) return 0;
    float xx = 0.f, xy = 0.f, yy = 0.f, ux = 0.f, uy = 0.f, vx = 0.f, vy = 0.f;
    for (int i = 0; i < n; i++) {
        const float x = v[i].pos[0] - m[0], y = v[i].pos[1] - m[1], a = v[i].uv[0] - m[2], b = v[i].uv[1] - m[3];
        xx += x * x; xy += x * y; yy += y * y; ux += a * x; uy += a * y; vx += b * x; vy += b * y;
    }
    // How u changes to the right and v downwards, as the piece lies on the screen (it may be turned); a sprite is upright.
    float ur = ux, ud = 0.f, vr = 0.f, vd = vy;
    if (n > 2) {
        if (xx * yy - xy * xy <= 1e-4f * xx * yy) return 0;   // squeezed to a line
        ur = ux * yy - uy * xy; ud = uy * xx - ux * xy; vr = vx * yy - vy * xy; vd = vy * xx - vx * xy;
    }
    if (!(std::fabs(ur) > 0.2f * std::fabs(ud) && std::fabs(vd) > 0.2f * std::fabs(vr))) return 0;   // turned by a quarter
    const bool fu = ur < 0.f, fv = vd < 0.f, second = h.lower ? fv : fu;
    if (read) {
        const float* to = second ? h.other : h.own;
        for (int i = 0; i < n; i++) {
            const float a = (v[i].uv[0] - h.box[0]) / bw, b = (v[i].uv[1] - h.box[1]) / bh;
            v[i].uv[0] = to[0] + (fu ? 1.f - a : a) * (to[2] - to[0]);
            v[i].uv[1] = to[1] + (fv ? 1.f - b : b) * (to[3] - to[1]);
        }
    }
    return second ? 2 : 1;
}

/// For the module's editor, while it runs: the halves in this picture. The game's pieces read them once the runtime has met both of one half
/// among the draws; until then they show `box` the game's way. `drawn` false: `own` and `other` lie where the game's own symbol is, so they
/// are not in the picture yet; the editor is asked for it again when the pieces are met (psp_texpack_edit_halves_met).
void psp_texpack_edit_halves(const PspTexHalf* h, int n, bool drawn);
bool psp_texpack_edit_halves_met();
/// The texture binder's side: before the editor runs, and the list it left (at most PSP_TEX_HALVES_MAX).
void psp_texpack_halves_begin(bool met);
int psp_texpack_halves_take(PspTexHalf* out, bool& drawn);
