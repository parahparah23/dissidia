#pragma once
#include "psp_ge.h"
#include "psp_ge_constants.h"
#include <cstdint>
#include <vector>

/// Decoded vertex in a uniform format for GL upload.
/// All PSP vertex formats are converted to this before rendering.
struct DecodedVertex {
    float pos[3];       // Position (x, y, z)
    float w = 1.0f;     // Clip-space w (transform mode); 1 otherwise
    float uv[2];        // Texture coordinates (u, v)
    uint8_t color[4];   // RGBA color
    float normal[3];    // Normal vector
    bool has_uv;
    bool has_color;
    bool has_normal;
};

/// Compute the byte stride of one PSP vertex based on VTYPE bitfield.
int ge_vertex_stride(uint32_t vtype);

/// Decode `count` vertices from rdram at state.vertex_addr using
/// the vertex format described by state.vertex_type. If index bits
/// are set in VTYPE, reads the index buffer from state.index_addr.
/// pos_color_only: texture coordinates and normals are left out (has_uv / has_normal false), for callers that only need
/// positions and colours (the ray-traced scene capture, psp_ge_draw.cpp rt_capture).
void ge_decode_vertices(
    uint8_t* rdram,
    const GeState& state,
    int prim_type,
    int count,
    std::vector<DecodedVertex>& out,
    bool pos_color_only = false
);

/// Apply world*view*proj matrix to positions and tex scale/offset
/// to UVs. Through-mode vertices are mapped to NDC directly.
void ge_transform_vertices(
    std::vector<DecodedVertex>& verts,
    const GeState& state
);

// ---- Game-module degenerate-matrix fallback (issue #47 Phase 5 seam) ----
// When the guest uploads broken matrices (view all-zero; proj NaN/Inf or collapsed diagonal; open issue), a game module
// installs a game-tuned fallback (world position in, NDC out; default: passthrough with one-time warnings). Widescreen,
// set per draw: `wx` scales x so 480 px sit in the middle (1 = off); `cover` stretches a full-screen through draw with
// no render-target texture.
//
// `extend_fb` covers full width for a full-screen draw with a render-target texture without stretching the picture (u
// scaled by 1/wx about its centre, edges clamped). `u_scale`/`u_off`: u' = u * u_scale + u_off, keeping 0..480 in the
// middle of a wide render target (1, 0 = off).
void ge_set_wide(float wx, bool cover, bool extend_fb);
void ge_set_fb_u(float u_scale, float u_off, float shader_remap);
// Tall render target (taller than 272 PSP pixels, see g_tall_px in psp_ge_draw.cpp; the buffer's viewport is its whole
// height): a 2D draw's NDC y becomes y * through_s + through_t, which puts it in the PSP's band (one that covers the
// whole screen untextured, a fade, is stretched over the whole height instead); a 3D draw's clip y becomes y * xf_s +
// xf_t * w (draw_tall_y).
void ge_set_tall(float through_s, float through_t, float xf_s, float xf_t);
// The game's HUD zones (ge_draw_set_hud_zones): a 2D draw entirely in the top `top_rows` PSP rows uses through_t =
// top_t, one entirely in the bottom `bottom_rows` rows uses bottom_t. 0 rows = no zone.
void ge_set_tall_hud(int top_rows, float top_t, int bottom_rows, float bottom_t);
// Whether a textured 2D draw covering the whole screen (not a render-target read) is also stretched over the whole
// height, not only an untextured one (in battle: the darkening a summon or super move lays over the picture).
void ge_set_tall_cover_textured(bool on);
// Widescreen HUD sides (ge_draw_set_hud_sides): a 2D draw in the HUD zones moves by -shift NDC if its middle is left of
// x 240, else +shift. It stays centred if it reaches `span` px past 240 on both sides, lies in a box (top-strip draw
// across the middle, at least `box_min_h` rows, this frame or last) or is a registered centre piece.
//
// A glide piece gets no shift with its middle within `dx0` of 240 and all of it from `dx1` on. shift 0 = off.
// ge_wide_hud_new_frame (once per presented frame) moves this frame's box to "last frame".
void ge_set_wide_hud(int top_rows, int bottom_rows, float shift, float k_top = 1.0f, float k_bottom = 1.0f);   // shift = to the edges; k = the part of it each strip takes
void ge_wide_hud_config(int span, int box_min_h, bool keep_vram);   // keep_vram: VRAM-textured draws never move
void ge_wide_hud_add_centre_piece(uint64_t id, int u0, int u1, int v0, int v1, int min_row, int max_dx);   // id: texture content id
void ge_wide_hud_add_glide_piece(uint64_t id, int u0, int u1, int v0, int v1, int dx0, int dx1);
// A texture whose draws belong to the top zone when they start above row `max_row` (messages stacked under the top
// strip).
void ge_wide_hud_add_top_tex(uint64_t id, int max_row);
// A texture drawn between the strips in the last `free_frames` frames is not HUD (0 = off); a bottom-strip draw
// starting above `mid_row` within `mid_dx` px of the middle stays centred (0 = off). An anchored texture's draws take
// the side of the point they radiate from (shared bbox corner; HUD only when it is in the bottom strip).
void ge_wide_hud_config_free(int free_frames, int mid_row, int mid_dx);
void ge_wide_hud_add_anchored_tex(uint64_t id);
void ge_wide_hud_restrict(bool on);   // only the ids below move (ge_draw_hud_sides_restrict)
void ge_wide_hud_set_restrict_ids(const uint64_t* ids, int n);
void ge_wide_hud_add_known(uint64_t id);   // a HUD texture that is never 'free' (it can fly through the middle: the Bravery orb)
void ge_wide_hud_new_frame();
bool ge_soft_focus();            // PSPRECOMP_SOFT_FOCUS / settings 'soft_focus' (default off)
void ge_set_soft_focus(bool on);

using GeDegenerateFallbackFn = void (*)(const float wpos[3], float out[3]);
void ge_vertex_set_degenerate_fallback(GeDegenerateFallbackFn fn);

// ---- GPU transform path (vertex-shader skinning / lighting / MVP) ----

/// One model-space vertex for the GPU transform path. Skinning weights are
/// only meaningful when the vertex type has weights (first `wcount` entries).
struct GeGpuVertex {
    float pos[3];
    float normal[3];
    float uv[2];
    uint8_t color[4];
    float weights[8];
};
static_assert(sizeof(GeGpuVertex) == 68, "GeGpuVertex layout is shared with the VAO setup");

/// The decode cache's copy of a draw's decoded vertices (decoded and stored on a miss): nullptr when not cached (fewer
/// than 512 vertices, PSPRECOMP_DECODE_CACHE=0, memory out of range). *id is the entry's serial;
/// ge_decode_cache_generation() changes when entries are dropped, so drop per-entry data then. The pointer is valid
/// until the next call.
const struct GeGpuVertex* ge_decode_vertices_gpu_cached(uint8_t* rdram, const struct GeState& state, int count, uint64_t* id);
uint64_t ge_decode_cache_generation();

/// Decode `count` non-through vertices (honouring the index buffer) into model-space GeGpuVertex records with no CPU
/// skinning / lighting / transform; weights only for weighted vertex types. Returns false (nothing written) if guest
/// memory is out of range; the caller then takes the CPU path, which reproduces the NULL-page semantics.
/// once: made for this one draw, not kept in the decode cache.
bool ge_decode_vertices_gpu(
    uint8_t* rdram, const GeState& state, int count, GeGpuVertex* out, bool once = false);

/// The model-space position of a draw's first vertex; false when guest memory is out of range.
bool ge_first_vertex_pos(uint8_t* rdram, const GeState& state, float out[3]);

/// A hash of a draw's first, middle and last vertex as the game wrote them: did it write them anew? 0 = not known (indexed, out of range).
uint64_t ge_vertex_probe(const uint8_t* rdram, const GeState& state, int count);

/// True when the real MVP path can run on the GPU for this draw: matrices are
/// sane and no game-module degenerate-matrix fallback is installed (such a
/// fallback needs the CPU world-space position).
bool ge_gpu_transform_ok(const GeState& state);

// ---- Spline patches (GE cmd 0x06, sceGuDrawSpline) ----

/// Tessellate a GE spline surface: `cps` holds ucount x vcount control points, u fastest. Each direction is a cubic
/// B-spline with knots i - 3; an open edge (type bit 0 = first, bit 1 = last) clamps that end. n points give (n - 3) *
/// div + 1 vertices; `out` gets nu x nv. Returns false (out untouched) for counts outside 4..255, a division < 1 or too
/// few points.
bool ge_spline_tessellate(const std::vector<DecodedVertex>& cps, int ucount, int vcount, int utype, int vtype,
                          int udiv, int vdiv, std::vector<DecodedVertex>& out, int* nu, int* nv);
