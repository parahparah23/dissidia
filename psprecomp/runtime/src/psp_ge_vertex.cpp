#include "psp_spike.h"
#include "psp_memory.h"
#include "psp_ge_vertex.h"
#include "psp_simd.h"
#if defined(PSP_SIMD_X86)
#include <immintrin.h>
#elif defined(PSP_SIMD_NEON)
#include <arm_neon.h>
#endif
#include <cstdlib>
#include <cstddef>
#include <unordered_map>
#include <mutex>
#include "psp_ge.h"
#include "psp_ge_constants.h"
#include "recomp.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <unordered_set>
#include <vector>
#include <cstring>
#include <cmath>
#include <algorithm>

// ---- Matrix helpers (PSP column-major layout) ----
//
// The GE uploads matrices COLUMN-major: world/view are
// 4 columns x 3 rows (translation at flat indices 9,10,11);
// proj is 4 columns x 4 rows. These match PPSSPP's
// Vec3ByMatrix43 / Vec3ByMatrix44.

/// Transform (x,y,z,1) by a 4x3 column-major matrix.
static void vec3_by_matrix43(
    const float m[12], const float v[3], float out[3]
) {
    out[0] = v[0] * m[0] + v[1] * m[3]
           + v[2] * m[6] + m[9];
    out[1] = v[0] * m[1] + v[1] * m[4]
           + v[2] * m[7] + m[10];
    out[2] = v[0] * m[2] + v[1] * m[5]
           + v[2] * m[8] + m[11];
}

/// Transform (x,y,z,1) by a 4x4 column-major matrix.
static void vec3_by_matrix44(
    const float m[16], const float v[3], float out[4]
) {
    out[0] = v[0] * m[0] + v[1] * m[4]
           + v[2] * m[8] + m[12];
    out[1] = v[0] * m[1] + v[1] * m[5]
           + v[2] * m[9] + m[13];
    out[2] = v[0] * m[2] + v[1] * m[6]
           + v[2] * m[10] + m[14];
    out[3] = v[0] * m[3] + v[1] * m[7]
           + v[2] * m[11] + m[15];
}

// ---- Vertex stride calculation ----

namespace {
/// Byte offsets of each vertex component (PSP order: weights, texcoord,
/// colour, normal, position), each aligned to its own element size; the
/// total is aligned to the largest component alignment (PPSSPP
/// VertexDecoder::SetVertexType).
struct VtxLayout {
    int weight_off = 0, tc_off = 0, col_off = 0, nrm_off = 0, pos_off = 0;
    int stride = 0;
    int wt = 0, wcount = 0;
};

VtxLayout vtx_layout(uint32_t vtype) {
    VtxLayout L;
    int off = 0, maxalign = 1;
    auto place = [&](int size, int align) {
        off = (off + align - 1) & ~(align - 1);
        int at = off;
        off += size;
        if (align > maxalign) maxalign = align;
        return at;
    };
    L.wt = ge_vtype_weight(vtype);
    L.wcount = ((vtype >> GE_VTYPE_WEIGHTCOUNT_SHIFT)
                & GE_VTYPE_WEIGHTCOUNT_MASK) + 1;
    switch (L.wt) {
    case 1: L.weight_off = place(L.wcount, 1); break;
    case 2: L.weight_off = place(L.wcount * 2, 2); break;
    case 3: L.weight_off = place(L.wcount * 4, 4); break;
    default: break;
    }
    switch (ge_vtype_tc(vtype)) {
    case GE_VTYPE_TC_8BIT:  L.tc_off = place(2, 1); break;
    case GE_VTYPE_TC_16BIT: L.tc_off = place(4, 2); break;
    case GE_VTYPE_TC_FLOAT: L.tc_off = place(8, 4); break;
    default: break;
    }
    switch (ge_vtype_col(vtype)) {
    case GE_VTYPE_COL_565:
    case GE_VTYPE_COL_5551:
    case GE_VTYPE_COL_4444: L.col_off = place(2, 2); break;
    case GE_VTYPE_COL_8888: L.col_off = place(4, 4); break;
    default: break;
    }
    switch (ge_vtype_nrm(vtype)) {
    case GE_VTYPE_NRM_8BIT:  L.nrm_off = place(3, 1); break;
    case GE_VTYPE_NRM_16BIT: L.nrm_off = place(6, 2); break;
    case GE_VTYPE_NRM_FLOAT: L.nrm_off = place(12, 4); break;
    default: break;
    }
    switch (ge_vtype_pos(vtype)) {
    case GE_VTYPE_POS_8BIT:  L.pos_off = place(3, 1); break;
    case GE_VTYPE_POS_16BIT: L.pos_off = place(6, 2); break;
    case GE_VTYPE_POS_FLOAT: L.pos_off = place(12, 4); break;
    default: break;
    }
    L.stride = (off + maxalign - 1) & ~(maxalign - 1);
    return L;
}
}  // namespace

int ge_vertex_stride(uint32_t vtype) {
    return vtx_layout(vtype).stride;
}

// ---- Inline read helpers ----

static inline uint8_t read_u8(
    uint8_t* rdram, uint32_t addr
) {
    return psp_mem_read<uint8_t>(rdram, addr);
}

static inline int8_t read_s8(
    uint8_t* rdram, uint32_t addr
) {
    return static_cast<int8_t>(
        psp_mem_read<uint8_t>(rdram, addr));
}

static inline uint16_t read_u16(
    uint8_t* rdram, uint32_t addr
) {
    return psp_mem_read<uint16_t>(rdram, addr);
}

static inline int16_t read_s16(
    uint8_t* rdram, uint32_t addr
) {
    return static_cast<int16_t>(
        psp_mem_read<uint16_t>(rdram, addr));
}

static inline uint32_t read_u32(
    uint8_t* rdram, uint32_t addr
) {
    return psp_mem_read<uint32_t>(rdram, addr);
}

static inline float read_float(
    uint8_t* rdram, uint32_t addr
) {
    uint32_t bits = psp_mem_read<uint32_t>(rdram, addr);
    float f;
    std::memcpy(&f, &bits, sizeof(float));
    return f;
}

// ---- Vertex decode ----

extern int g_decode_level;   // psp_simd level for the decode (-1 = psp_simd::level()); tests set it (defined with the GPU-path decode below)
static int decode_level_now();

// ---- SIMD fast path of the CPU decode with pos_color_only (the ray-traced scene capture / fighter mask, psp_ge_draw.cpp decode_pos_color) ----
// Positions and colours only, skinning included. The formats the game draws (indexed or not; 8-bit / 16-bit / float positions; 8-bit /
// 16-bit / float weights; no / 4444 / 8888 / 565 / 5551 colours) are decoded by a kernel specialised on the format; the skinning sum
//     p = sum over the non-zero weights w_k of  w_k * (((x*c0 + y*c1) + z*c2) + c3)        (c_j = column j of the bone's 4x3 matrix)
// is done with one vector per vertex whose lanes are the x, y, z results: every lane runs exactly the scalar loop's IEEE operations in the
// scalar loop's order (no FMA, the same skipped zero weights), so the output is bit for bit the reference's.
// Through-mode, colourless-position and out-of-range draws take the reference loop.
namespace {
#if defined(PSP_SIMD_X86)
using V4 = __m128;
inline V4 v_set1(float f) { return _mm_set1_ps(f); }
inline V4 v_zero() { return _mm_setzero_ps(); }
inline V4 v_load(const float* p) { return _mm_loadu_ps(p); }
inline V4 v_mul(V4 a, V4 b) { return _mm_mul_ps(a, b); }
inline V4 v_add(V4 a, V4 b) { return _mm_add_ps(a, b); }
inline void v_store3(float* o, V4 v) { _mm_storel_pi(reinterpret_cast<__m64*>(o), v); o[2] = _mm_cvtss_f32(_mm_movehl_ps(v, v)); }
// a + w*t where w != 0 (NaN counts as non-zero), else a: the scalar loop's skipped zero weights without a data-dependent branch
inline V4 v_acc(V4 a, float w, V4 t) { const V4 wv = _mm_set1_ps(w); const V4 m = _mm_cmpneq_ps(wv, _mm_setzero_ps()); const V4 n = _mm_add_ps(a, _mm_mul_ps(wv, t)); return _mm_or_ps(_mm_and_ps(m, n), _mm_andnot_ps(m, a)); }
#elif defined(PSP_SIMD_NEON)
using V4 = float32x4_t;
inline V4 v_set1(float f) { return vdupq_n_f32(f); }
inline V4 v_zero() { return vdupq_n_f32(0.0f); }
inline V4 v_load(const float* p) { return vld1q_f32(p); }
inline V4 v_mul(V4 a, V4 b) { return vmulq_f32(a, b); }
inline V4 v_add(V4 a, V4 b) { return vaddq_f32(a, b); }
inline void v_store3(float* o, V4 v) { vst1_f32(o, vget_low_f32(v)); o[2] = vgetq_lane_f32(v, 2); }
inline V4 v_acc(V4 a, float w, V4 t) { const V4 wv = vdupq_n_f32(w); const uint32x4_t nz = vmvnq_u32(vceqq_f32(wv, vdupq_n_f32(0.0f))); return vbslq_f32(nz, vaddq_f32(a, vmulq_f32(wv, t)), a); }
#endif

#if defined(PSP_SIMD_X86) || defined(PSP_SIMD_NEON)
struct PcCtx {
    const uint8_t* vb; const uint32_t* idx; int count, stride, weight_off, col_off, pos_off, wn;
    const float* bones;   // wn matrices of 16 floats: [column j][row r] = m[3j + r], row 3 = 0 (so a column is one 4-float load)
    uint8_t def_col[4];
};

template <int COL> inline void pc_color(const uint8_t* p, const uint8_t* def, uint8_t* c) {
    if (COL == GE_VTYPE_COL_8888) { std::memcpy(c, p, 4); }
    else if (COL == GE_VTYPE_COL_NONE) { std::memcpy(c, def, 4); }
    else {
        uint16_t val; std::memcpy(&val, p, 2);
        if (COL == GE_VTYPE_COL_565) {
            c[0] = uint8_t(((val & 0x1F) * 255) / 31); c[1] = uint8_t((((val >> 5) & 0x3F) * 255) / 63); c[2] = uint8_t((((val >> 11) & 0x1F) * 255) / 31); c[3] = 255;
        } else if (COL == GE_VTYPE_COL_5551) {
            c[0] = uint8_t(((val & 0x1F) * 255) / 31); c[1] = uint8_t((((val >> 5) & 0x1F) * 255) / 31); c[2] = uint8_t((((val >> 10) & 0x1F) * 255) / 31); c[3] = (val & 0x8000) ? 255 : 0;
        } else {
            c[0] = uint8_t(((val & 0xF) * 255) / 15); c[1] = uint8_t((((val >> 4) & 0xF) * 255) / 15); c[2] = uint8_t((((val >> 8) & 0xF) * 255) / 15); c[3] = uint8_t((((val >> 12) & 0xF) * 255) / 15);
        }
    }
}
template <int POS> inline void pc_pos(const uint8_t* p, float* o) {
    if (POS == GE_VTYPE_POS_16BIT) { int16_t v[3]; std::memcpy(v, p, 6); const float k = 1.0f / 32768.0f; o[0] = v[0] * k; o[1] = v[1] * k; o[2] = v[2] * k; }
    else if (POS == GE_VTYPE_POS_8BIT) { const float k = 1.0f / 128.0f; o[0] = static_cast<int8_t>(p[0]) * k; o[1] = static_cast<int8_t>(p[1]) * k; o[2] = static_cast<int8_t>(p[2]) * k; }
    else std::memcpy(o, p, 12);
}

// WT: 0 none, 1 u8, 2 u16, 3 float weights; COL / POS as GE_VTYPE_*
template <int WT, int COL, int POS>
void pc_run(const PcCtx& c, DecodedVertex* out) {
    for (int i = 0; i < c.count; i++) {
        const uint8_t* p = c.vb + size_t(c.idx ? c.idx[size_t(i)] : uint32_t(i)) * size_t(c.stride);
        DecodedVertex& v = out[i];
        v.w = 1.0f; v.has_uv = false; v.has_color = COL != GE_VTYPE_COL_NONE; v.has_normal = false;
        v.uv[0] = 0.0f; v.uv[1] = 0.0f; v.normal[0] = 0.0f; v.normal[1] = 0.0f; v.normal[2] = 1.0f;
        pc_color<COL>(p + c.col_off, c.def_col, v.color);
        float pos[3];
        pc_pos<POS>(p + c.pos_off, pos);
        if (WT == 0) { v.pos[0] = pos[0]; v.pos[1] = pos[1]; v.pos[2] = pos[2]; continue; }
        const uint8_t* wp = p + c.weight_off;
        const V4 vx = v_set1(pos[0]), vy = v_set1(pos[1]), vz = v_set1(pos[2]);
        V4 acc = v_zero();
        for (int k = 0; k < c.wn; k++) {
            float w;
            if (WT == 1) w = wp[k] / 128.0f;
            else if (WT == 2) { uint16_t u; std::memcpy(&u, wp + 2 * k, 2); w = u / 32768.0f; }
            else std::memcpy(&w, wp + 4 * k, 4);
            const float* m = c.bones + 16 * k;
            V4 t = v_mul(vx, v_load(m));
            t = v_add(t, v_mul(vy, v_load(m + 4)));
            t = v_add(t, v_mul(vz, v_load(m + 8)));
            t = v_add(t, v_load(m + 12));
            acc = v_acc(acc, w, t);
        }
        v_store3(v.pos, acc);
    }
}
template <int WT, int POS> bool pc_pick_col(int col, const PcCtx& c, DecodedVertex* out) {
    switch (col) {
    case GE_VTYPE_COL_NONE: pc_run<WT, GE_VTYPE_COL_NONE, POS>(c, out); return true;
    case GE_VTYPE_COL_565: pc_run<WT, GE_VTYPE_COL_565, POS>(c, out); return true;
    case GE_VTYPE_COL_5551: pc_run<WT, GE_VTYPE_COL_5551, POS>(c, out); return true;
    case GE_VTYPE_COL_4444: pc_run<WT, GE_VTYPE_COL_4444, POS>(c, out); return true;
    case GE_VTYPE_COL_8888: pc_run<WT, GE_VTYPE_COL_8888, POS>(c, out); return true;
    }
    return false;
}
template <int WT> bool pc_pick_pos(int pos, int col, const PcCtx& c, DecodedVertex* out) {
    switch (pos) {
    case GE_VTYPE_POS_8BIT: return pc_pick_col<WT, GE_VTYPE_POS_8BIT>(col, c, out);
    case GE_VTYPE_POS_16BIT: return pc_pick_col<WT, GE_VTYPE_POS_16BIT>(col, c, out);
    case GE_VTYPE_POS_FLOAT: return pc_pick_col<WT, GE_VTYPE_POS_FLOAT>(col, c, out);
    }
    return false;
}
#endif
}  // namespace

#if defined(PSP_SIMD_X86) || defined(PSP_SIMD_NEON)
namespace {
// True when the fast kernel decoded the draw into `out` (formats it has no kernel for, through mode and out-of-range guest memory: false, the reference loop runs).
bool decode_poscolor_fast(uint8_t* rdram, const GeState& state, int count, const VtxLayout& L, std::vector<DecodedVertex>& out) {
    const uint32_t vtype = state.vertex_type;
    const int idx_type = ge_vtype_idx(vtype);
    auto range_ok = [](uint32_t addr, uint64_t bytes) { return addr >= 0x00010000U && (uint64_t)(psp_off(addr)) + bytes <= PSP_MEM_SIZE; };
    static thread_local std::vector<uint32_t> idx;
    uint32_t max_idx = uint32_t(count - 1);
    if (idx_type != GE_VTYPE_IDX_NONE) {
        const uint32_t isz = idx_type == GE_VTYPE_IDX_8BIT ? 1u : idx_type == GE_VTYPE_IDX_16BIT ? 2u : 4u;
        if (!range_ok(state.index_addr, uint64_t(count) * isz)) return false;
        const uint8_t* ip = rdram + psp_off(state.index_addr);
        idx.resize(size_t(count));
        max_idx = 0;
        for (int i = 0; i < count; i++) {
            uint32_t v;
            if (isz == 1) v = ip[i]; else if (isz == 2) { uint16_t h; std::memcpy(&h, ip + 2 * i, 2); v = h; } else std::memcpy(&v, ip + 4 * i, 4);
            idx[size_t(i)] = v;
            if (v > max_idx) max_idx = v;
        }
    }
    if (!range_ok(state.vertex_addr, uint64_t(max_idx + 1) * uint64_t(L.stride))) return false;
    const int wn = std::min(L.wcount, 8);
    PcCtx c;
    c.vb = rdram + psp_off(state.vertex_addr);
    c.idx = idx_type != GE_VTYPE_IDX_NONE ? idx.data() : nullptr;
    c.count = count; c.stride = L.stride; c.weight_off = L.weight_off; c.col_off = L.col_off; c.pos_off = L.pos_off; c.wn = wn;
    c.def_col[0] = uint8_t(state.material_ambient & 0xFF); c.def_col[1] = uint8_t((state.material_ambient >> 8) & 0xFF);
    c.def_col[2] = uint8_t((state.material_ambient >> 16) & 0xFF); c.def_col[3] = uint8_t(state.material_alpha & 0xFF);
    alignas(16) float bones[8 * 16];
    if (L.wt != 0) {
        for (int k = 0; k < wn; k++) for (int j = 0; j < 4; j++) {
            const float* m = &state.bone_matrix[k * 12 + 3 * j];
            float* d = bones + 16 * k + 4 * j;
            d[0] = m[0]; d[1] = m[1]; d[2] = m[2]; d[3] = 0.0f;
        }
    }
    c.bones = bones;
    out.resize(size_t(count));
    const int pos = ge_vtype_pos(vtype), col = ge_vtype_col(vtype);
    switch (L.wt) {
    case 0: return pc_pick_pos<0>(pos, col, c, out.data());
    case 1: return pc_pick_pos<1>(pos, col, c, out.data());
    case 2: return pc_pick_pos<2>(pos, col, c, out.data());
    default: return pc_pick_pos<3>(pos, col, c, out.data());
    }
}
bool decoded_same(const DecodedVertex& a, const DecodedVertex& b) {   // field by field (padding is not compared); a NaN equals a NaN
    auto f = [](float x, float y) { uint32_t p, q; std::memcpy(&p, &x, 4); std::memcpy(&q, &y, 4); return p == q || (x != x && y != y); };
    for (int k = 0; k < 3; k++) if (!f(a.pos[k], b.pos[k]) || !f(a.normal[k], b.normal[k])) return false;
    return f(a.w, b.w) && f(a.uv[0], b.uv[0]) && f(a.uv[1], b.uv[1]) && !std::memcmp(a.color, b.color, 4) && a.has_uv == b.has_uv && a.has_color == b.has_color && a.has_normal == b.has_normal;
}
}  // namespace
#endif

void ge_decode_vertices(
    uint8_t* rdram,
    const GeState& state,
    int prim_type,
    int count,
    std::vector<DecodedVertex>& out,
    bool pos_color_only
) {
    psp_spike::Scope pf_spk_(psp_spike::P_VTX);
    uint32_t vtype = state.vertex_type;
    const VtxLayout L = vtx_layout(vtype);
    int stride = L.stride;

    if (stride <= 0 || count <= 0) return;

#if defined(PSP_SIMD_X86) || defined(PSP_SIMD_NEON)
    if (pos_color_only && !(vtype & GE_VTYPE_THROUGH) && decode_level_now() > 0 && decode_poscolor_fast(rdram, state, count, L, out)) {
        if (g_decode_level < 0 && psp_simd::verify_on()) {   // live check: the reference loop on this very draw
            static thread_local std::vector<DecodedVertex> ref;
            g_decode_level = 0;
            ge_decode_vertices(rdram, state, prim_type, count, ref, true);
            g_decode_level = -1;
            bool same = ref.size() == out.size();
            for (size_t i = 0; same && i < ref.size(); i++) same = decoded_same(ref[i], out[i]);
            psp_simd::verify_note("decode_pos_color", same);
        }
        return;
    }
#endif

    int tc_type  = pos_color_only ? GE_VTYPE_TC_NONE : ge_vtype_tc(vtype);
    int col_type = ge_vtype_col(vtype);
    int nrm_type = pos_color_only ? GE_VTYPE_NRM_NONE : ge_vtype_nrm(vtype);
    int pos_type = ge_vtype_pos(vtype);
    int idx_type = ge_vtype_idx(vtype);

    // Read index buffer if indexed
    static thread_local std::vector<uint32_t> indices;
    indices.clear();
    if (idx_type != GE_VTYPE_IDX_NONE) {
        indices.resize(count);
        uint32_t iaddr = state.index_addr;
        for (int i = 0; i < count; i++) {
            switch (idx_type) {
            case GE_VTYPE_IDX_8BIT:
                indices[i] = read_u8(rdram, iaddr);
                iaddr += 1;
                break;
            case GE_VTYPE_IDX_16BIT:
                indices[i] = read_u16(rdram, iaddr);
                iaddr += 2;
                break;
            case GE_VTYPE_IDX_32BIT:
                indices[i] = read_u32(rdram, iaddr);
                iaddr += 4;
                break;
            default:
                indices[i] = i;
                break;
            }
        }
    }

    out.resize(count);
    for (int i = 0; i < count; i++) {
        DecodedVertex& v = out[i];
        // Every field of the vertex is (re)written here, w included: callers
        // reuse `out` across PRIMs (the fast path's thread_local `decoded`), and
        // resize() keeps the old elements. w is only ever set again by the
        // real-MVP branch of ge_transform_vertices, so without this reset a
        // through-mode / NDC-direct vertex inherited the clip w of whatever
        // vertex last used its slot -- e.g. the w=0 "behind the eye" marker
        // rect_clip_to_ndc leaves on a 3D sprite -- and the GPU divided the
        // HUD by it (Dissidia: whole HUD smeared radially to the screen edges
        // while dashing at the EX Core; see DEBUGGING.md "HUD smeared ...").
        v.w = 1.0f;
        v.has_uv = (tc_type != GE_VTYPE_TC_NONE);
        v.has_color = (col_type != GE_VTYPE_COL_NONE);
        v.has_normal = (nrm_type != GE_VTYPE_NRM_NONE);

        // Determine vertex index
        uint32_t vidx = (idx_type != GE_VTYPE_IDX_NONE)
                         ? indices[i]
                         : static_cast<uint32_t>(i);

        uint32_t base = state.vertex_addr
                        + vidx * static_cast<uint32_t>(stride);
        uint32_t offset = 0;

        // Skinning weights (first in the vertex)
        float weights[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        const int wn = std::min(L.wcount, 8);
        if (L.wt != 0) {
            for (int k = 0; k < wn; k++) {
                if (L.wt == 1)
                    weights[k] = read_u8(rdram, base + L.weight_off + k) / 128.0f;
                else if (L.wt == 2)
                    weights[k] = read_u16(rdram, base + L.weight_off + k * 2) / 32768.0f;
                else
                    weights[k] = read_float(rdram, base + L.weight_off + k * 4);
            }
        }

        // Texture coordinates
        offset = L.tc_off;
        // In through mode 8/16-bit texcoords are raw texel units
        // (PPSSPP Step_TcU8Through / Step_TcU16Through); otherwise
        // they are fixed point (/128, /32768).
        const bool through = (state.vertex_type & 0x800000u) != 0;
        if (tc_type == GE_VTYPE_TC_8BIT) {
            float a = static_cast<float>(read_u8(rdram, base + offset));
            float b = static_cast<float>(read_u8(rdram, base + offset + 1));
            v.uv[0] = through ? a : a / 128.0f;
            v.uv[1] = through ? b : b / 128.0f;
            offset += 2;
        } else if (tc_type == GE_VTYPE_TC_16BIT) {
            float a = static_cast<float>(read_u16(rdram, base + offset));
            float b = static_cast<float>(read_u16(rdram, base + offset + 2));
            v.uv[0] = through ? a : a / 32768.0f;
            v.uv[1] = through ? b : b / 32768.0f;
            offset += 4;
        } else if (tc_type == GE_VTYPE_TC_FLOAT) {
            v.uv[0] = read_float(rdram, base + offset);
            v.uv[1] = read_float(rdram, base + offset + 4);
            offset += 8;
        } else {
            v.uv[0] = 0.0f;
            v.uv[1] = 0.0f;
        }

        // Color
        offset = L.col_off;
        if (col_type == GE_VTYPE_COL_565) {
            uint16_t val = read_u16(rdram, base + offset);
            v.color[0] = static_cast<uint8_t>(
                ((val & 0x1F) * 255) / 31);
            v.color[1] = static_cast<uint8_t>(
                (((val >> 5) & 0x3F) * 255) / 63);
            v.color[2] = static_cast<uint8_t>(
                (((val >> 11) & 0x1F) * 255) / 31);
            v.color[3] = 255;
            offset += 2;
        } else if (col_type == GE_VTYPE_COL_5551) {
            uint16_t val = read_u16(rdram, base + offset);
            v.color[0] = static_cast<uint8_t>(
                ((val & 0x1F) * 255) / 31);
            v.color[1] = static_cast<uint8_t>(
                (((val >> 5) & 0x1F) * 255) / 31);
            v.color[2] = static_cast<uint8_t>(
                (((val >> 10) & 0x1F) * 255) / 31);
            v.color[3] = (val & 0x8000) ? 255 : 0;
            offset += 2;
        } else if (col_type == GE_VTYPE_COL_4444) {
            uint16_t val = read_u16(rdram, base + offset);
            v.color[0] = static_cast<uint8_t>(
                ((val & 0xF) * 255) / 15);
            v.color[1] = static_cast<uint8_t>(
                (((val >> 4) & 0xF) * 255) / 15);
            v.color[2] = static_cast<uint8_t>(
                (((val >> 8) & 0xF) * 255) / 15);
            v.color[3] = static_cast<uint8_t>(
                (((val >> 12) & 0xF) * 255) / 15);
            offset += 2;
        } else if (col_type == GE_VTYPE_COL_8888) {
            v.color[0] = read_u8(rdram, base + offset);
            v.color[1] = read_u8(rdram, base + offset + 1);
            v.color[2] = read_u8(rdram, base + offset + 2);
            v.color[3] = read_u8(rdram, base + offset + 3);
            offset += 4;
        } else {
            // No vertex colour: the PSP uses the material ambient colour
            // (GE_CMD_MATERIALAMBIENT, 0xBBGGRR) with GE_CMD_MATERIALALPHA —
            // this is how untextured fade quads get their colour and alpha.
            v.color[0] = static_cast<uint8_t>(state.material_ambient & 0xFF);
            v.color[1] = static_cast<uint8_t>((state.material_ambient >> 8) & 0xFF);
            v.color[2] = static_cast<uint8_t>((state.material_ambient >> 16) & 0xFF);
            v.color[3] = static_cast<uint8_t>(state.material_alpha & 0xFF);
        }

        // Normal
        offset = L.nrm_off;
        if (nrm_type == GE_VTYPE_NRM_8BIT) {
            v.normal[0] = read_s8(rdram, base + offset)
                          / 127.0f;
            v.normal[1] = read_s8(rdram, base + offset + 1)
                          / 127.0f;
            v.normal[2] = read_s8(rdram, base + offset + 2)
                          / 127.0f;
            offset += 3;
        } else if (nrm_type == GE_VTYPE_NRM_16BIT) {
            v.normal[0] = read_s16(rdram, base + offset)
                          / 32767.0f;
            v.normal[1] = read_s16(rdram, base + offset + 2)
                          / 32767.0f;
            v.normal[2] = read_s16(rdram, base + offset + 4)
                          / 32767.0f;
            offset += 6;
        } else if (nrm_type == GE_VTYPE_NRM_FLOAT) {
            v.normal[0] = read_float(rdram, base + offset);
            v.normal[1] = read_float(rdram,
                                     base + offset + 4);
            v.normal[2] = read_float(rdram,
                                     base + offset + 8);
            offset += 12;
        } else {
            v.normal[0] = 0.0f;
            v.normal[1] = 0.0f;
            v.normal[2] = 1.0f;
        }

        // Position
        offset = L.pos_off;
        if (pos_type == GE_VTYPE_POS_8BIT) {
            // Through: raw pixels; otherwise fixed point /128.
            const float k = through ? 1.0f : (1.0f / 128.0f);
            v.pos[0] = read_s8(rdram, base + offset) * k;
            v.pos[1] = read_s8(rdram, base + offset + 1) * k;
            v.pos[2] = through ? static_cast<float>(read_u8(rdram, base + offset + 2))
                               : read_s8(rdram, base + offset + 2) * k;
        } else if (pos_type == GE_VTYPE_POS_16BIT) {
            // Through: raw pixels (z unsigned); otherwise fixed point /32768.
            const float k = through ? 1.0f : (1.0f / 32768.0f);
            v.pos[0] = read_s16(rdram, base + offset) * k;
            v.pos[1] = read_s16(rdram, base + offset + 2) * k;
            v.pos[2] = through ? static_cast<float>(read_u16(rdram, base + offset + 4))
                               : read_s16(rdram, base + offset + 4) * k;
        } else if (pos_type == GE_VTYPE_POS_FLOAT) {
            v.pos[0] = read_float(rdram, base + offset);
            v.pos[1] = read_float(rdram,
                                  base + offset + 4);
            v.pos[2] = read_float(rdram,
                                  base + offset + 8);
        } else {
            v.pos[0] = 0.0f;
            v.pos[1] = 0.0f;
            v.pos[2] = 0.0f;
        }

        // Skinning: sum_j w_j * (Bone_j * pos) (PPSSPP Step_WeightsU8 +
        // skinning in the software transform). Applied before the world
        // matrix; bone matrices are 4x3 column-major like the world matrix.
        if (L.wt != 0 && !through) {
            float p[3] = {0, 0, 0}, n[3] = {0, 0, 0};
            for (int k = 0; k < wn; k++) {
                const float w = weights[k];
                if (w == 0.0f) continue;
                const float* m = &state.bone_matrix[k * 12];
                float tp[3];
                vec3_by_matrix43(m, v.pos, tp);
                p[0] += w * tp[0]; p[1] += w * tp[1]; p[2] += w * tp[2];
                if (v.has_normal) {
                    n[0] += w * (v.normal[0] * m[0] + v.normal[1] * m[3] + v.normal[2] * m[6]);
                    n[1] += w * (v.normal[0] * m[1] + v.normal[1] * m[4] + v.normal[2] * m[7]);
                    n[2] += w * (v.normal[0] * m[2] + v.normal[1] * m[5] + v.normal[2] * m[8]);
                }
            }
            v.pos[0] = p[0]; v.pos[1] = p[1]; v.pos[2] = p[2];
            if (v.has_normal) { v.normal[0] = n[0]; v.normal[1] = n[1]; v.normal[2] = n[2]; }
        }
    }

    (void)prim_type;  // Used by caller for primitive assembly
}

// ---- Transform ----

// Degenerate-matrix detection. These compensate for
// guest-side broken matrix uploads (open issue, FPU/VFPU
// dataflow family): view arrives all-zero and proj arrives
// NaN/Inf or with a collapsed diagonal. Remove the fallbacks
// once the guest uploads sane matrices.

/// True if every element of the view matrix is zero.
static bool ge_view_matrix_all_zero(const GeState& state) {
    for (int i = 0; i < 12; i++) {
        if (state.view_matrix[i] != 0.0f) return false;
    }
    static bool warned = false;
    if (!warned) {
        warned = true;
        std::fprintf(stderr,
            "[GE] view matrix all-zero -- NDC-direct "
            "fallback engaged\n");
    }
    return true;
}

/// True if the proj matrix is non-finite or has a
/// collapsed X/Y diagonal (column-major indices 0 and 5).
static bool ge_proj_matrix_degenerate(const GeState& state) {
    bool bad = std::fabs(state.proj_matrix[0]) < 1e-6f
            || std::fabs(state.proj_matrix[5]) < 1e-6f;
    for (int i = 0; i < 16 && !bad; i++) {
        if (!std::isfinite(state.proj_matrix[i])) bad = true;
    }
    if (bad) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            std::fprintf(stderr,
                "[GE] proj matrix degenerate -- NDC-direct "
                "fallback engaged\n");
        }
    }
    return bad;
}

/// Compose model->world->view->proj for one position and return its NDC
/// (post perspective-divide). Mirrors the real transform path below.
static void ge_compose_mvp_ndc(
    const GeState& state, const float pos[3], float ndc[3]
) {
    float wpos[3], vpos[3], clip[4];
    vec3_by_matrix43(state.world_matrix, pos, wpos);
    vec3_by_matrix43(state.view_matrix, wpos, vpos);
    vec3_by_matrix44(state.proj_matrix, vpos, clip);
    if (std::fabs(clip[3]) > 1e-6f) {
        ndc[0] = clip[0] / clip[3];
        ndc[1] = clip[1] / clip[3];
        ndc[2] = clip[2] / clip[3];
    } else {
        ndc[0] = clip[0];
        ndc[1] = clip[1];
        ndc[2] = clip[2];
    }
}

/// Generic collapsed-MVP detector. The real transform inputs (guest-uploaded
/// matrices) are still wrong (FPU/VFPU dataflow family, open issue): they
/// now arrive non-zero but numerically broken, so neither the all-zero nor
/// the diagonal-degenerate gate above fires, yet the composed MVP crushes a
/// whole primitive onto a few-pixel sliver at screen center -- a black screen.
///
/// Detection is GENERIC (no game constants). It transforms the prim's
/// vertices through the real MVP and compares the post-transform NDC footprint
/// against the pre-transform model-space footprint, using two independent
/// signals that must BOTH hold so legitimately-small geometry is never
/// mis-flagged:
///
///   1. ABSOLUTE: the prim's NDC footprint is below a few-pixel "effectively
///      invisible" ceiling (NDC_INVISIBLE_MAX). A correctly-rendered visible
///      element is larger than this.
///   2. RELATIVE: the shrink ratio (NDC extent per unit of model spread) is
///      far below any plausible projection (RATIO_MIN). A genuinely-small but
///      correctly-transformed element keeps a normal ratio (its small NDC
///      matches its small model), so it fails this and is left alone; only a
///      meaningfully-spread prim that the MVP crushes to a sliver fails both.
///
/// A non-finite composed NDC always counts as collapsed. Measured values:
/// broken Patapon title prims read model spread ~28 -> NDC extent ~0.02
/// (ratio ~0.0007); a healthy 1:1 ortho maps 480 model units -> NDC 2.0
/// (ratio ~0.0042) and never trips the absolute ceiling.
static bool ge_mvp_collapses(
    const GeState& state, const std::vector<DecodedVertex>& verts
) {
    if (verts.size() < 2) return false;

    // ~8 px on a 480-wide target (8 * 2/480). A real visible element spans
    // more; a crushed prim is far below this.
    constexpr float NDC_INVISIBLE_MAX = 8.0f * 2.0f / 480.0f;  // ~0.0333
    // Minimum plausible NDC-per-model-unit. A healthy 1:1 ortho is ~0.0042;
    // the broken title is ~0.0007. 0.002 sits ~3x under healthy and ~3x over
    // broken -- a wide guard band either way.
    constexpr float RATIO_MIN = 0.002f;
    // Below this model spread the input is genuinely tiny, so a small NDC is
    // correct (the ratio test would be noisy on a near-zero denominator).
    constexpr float MODEL_SPREAD_MIN = 4.0f;

    float ndc_min[2] = {1e30f, 1e30f};
    float ndc_max[2] = {-1e30f, -1e30f};
    float mdl_min[3] = {1e30f, 1e30f, 1e30f};
    float mdl_max[3] = {-1e30f, -1e30f, -1e30f};
    bool non_finite = false;

    for (const auto& v : verts) {
        float ndc[3];
        ge_compose_mvp_ndc(state, v.pos, ndc);
        for (int k = 0; k < 2; k++) {
            if (!std::isfinite(ndc[k])) { non_finite = true; continue; }
            if (ndc[k] < ndc_min[k]) ndc_min[k] = ndc[k];
            if (ndc[k] > ndc_max[k]) ndc_max[k] = ndc[k];
        }
        for (int k = 0; k < 3; k++) {
            if (v.pos[k] < mdl_min[k]) mdl_min[k] = v.pos[k];
            if (v.pos[k] > mdl_max[k]) mdl_max[k] = v.pos[k];
        }
    }

    float mdl_spread = 0.0f;
    for (int k = 0; k < 3; k++)
        mdl_spread = std::max(mdl_spread, mdl_max[k] - mdl_min[k]);
    float ndc_extent = std::max(ndc_max[0] - ndc_min[0],
                                ndc_max[1] - ndc_min[1]);
    float ratio = (mdl_spread > 1e-6f) ? (ndc_extent / mdl_spread) : 1.0f;

    bool collapsed =
        non_finite
        || (mdl_spread > MODEL_SPREAD_MIN
            && ndc_extent < NDC_INVISIBLE_MAX
            && ratio < RATIO_MIN);
    if (collapsed) {
        static bool warned = false;
        if (!warned) {
            warned = true;
            std::fprintf(stderr,
                "[GE] composed MVP collapses prim (model spread %.3f -> "
                "NDC extent %.5f, ratio %.5f) -- NDC-direct fallback "
                "engaged\n", mdl_spread, ndc_extent, ratio);
        }
    }
    return collapsed;
}

// Widescreen state for the draw being transformed (see psp_ge_vertex.h).
static float g_wide_x = 1.0f;
static bool g_wide_cover = false, g_wide_extend = false;
static float g_fb_u_scale = 1.0f, g_fb_u_off = 0.0f, g_fb_u_remap = 1.0f;   // remap: the shader's declared-width / 480 factor
void ge_set_wide(float wx, bool cover, bool extend_fb) { g_wide_x = wx; g_wide_cover = cover; g_wide_extend = extend_fb; }
static float g_tall_through = 1.0f, g_tall_through_t = 0.0f, g_tall_xf = 1.0f, g_tall_xf_t = 0.0f;
void ge_set_tall(float through_s, float through_t, float xf_s, float xf_t) { g_tall_through = through_s; g_tall_through_t = through_t; g_tall_xf = xf_s; g_tall_xf_t = xf_t; }
static int g_hud_top_rows = 0, g_hud_bottom_rows = 0;
static float g_hud_top_t = 0.0f, g_hud_bottom_t = 0.0f;
static bool g_tall_cover_tex = false;
void ge_set_tall_cover_textured(bool on) { g_tall_cover_tex = on; }
void ge_set_tall_hud(int top_rows, float top_t, int bottom_rows, float bottom_t) { g_hud_top_rows = top_rows; g_hud_top_t = top_t; g_hud_bottom_rows = bottom_rows; g_hud_bottom_t = bottom_t; }
// Widescreen HUD sides (ge_set_wide_hud, configured by the game module through ge_draw_set_hud_sides and friends)
static int g_whud_top = 0, g_whud_bottom = 0;
static float g_whud_shift = 0.0f;
static int g_whud_span = 16;                 // a draw reaching this far past x 240 on both sides stays centred
static bool g_whud_keep_vram = false;        // VRAM-textured draws (rendered at run time) never move
static int g_whud_box_h = 0;                 // a top-strip draw across the middle at least this tall is a box: what lies inside stays with it
static float g_whud_box[2][4] = {{0, 0, -1, -1}, {0, 0, -1, -1}};   // this frame's and the last frame's box: x0, y0, x1, y1 (x1 < x0 = none)
struct WhudPiece { uint64_t id; float u0, u1, v0, v1; float min_row; float max_dx; bool glide; };
static WhudPiece g_whud_pieces[16];
static int g_whud_npieces = 0;
uint64_t ge_texture_id_at(uint32_t addr);   // psp_ge_texture.cpp
bool ge_screen_space_3d(const GeState& st);
static float g_whud_k_top = 1.0f, g_whud_k_bottom = 1.0f;   // the part of the shift the top / bottom strip takes (Spread HUD mode and amount)
void ge_set_wide_hud(int top_rows, int bottom_rows, float shift, float k_top, float k_bottom) {
    g_whud_top = top_rows; g_whud_bottom = bottom_rows; g_whud_shift = shift; g_whud_k_top = k_top; g_whud_k_bottom = k_bottom;
}
static uint64_t g_whud_prev_id = 0; static float g_whud_prev_sx = 0.0f, g_whud_prev_x[2] = {0.0f, 0.0f};   // the last HUD-strip draw: texture, shift, x range (pre-shift)
static float whud_side(float x, bool upper) { return (x < 240.0f ? -g_whud_shift : g_whud_shift) * (upper ? g_whud_k_top : g_whud_k_bottom); }
void ge_wide_hud_config(int span, int box_min_h, bool keep_vram) { g_whud_span = span; g_whud_box_h = box_min_h; g_whud_keep_vram = keep_vram; }
void ge_wide_hud_add_centre_piece(uint64_t id, int u0, int u1, int v0, int v1, int min_row, int max_dx) {
    if (g_whud_npieces < 16) g_whud_pieces[g_whud_npieces++] = {id, float(u0), float(u1), float(v0), float(v1), float(min_row), float(max_dx), false};
}
void ge_wide_hud_add_glide_piece(uint64_t id, int u0, int u1, int v0, int v1, int dx0, int dx1) {
    if (g_whud_npieces < 16) g_whud_pieces[g_whud_npieces++] = {id, float(u0), float(u1), float(v0), float(v1), float(dx0), float(dx1), true};
}
static uint64_t g_whud_tall_id[8];
static float g_whud_tall_row[8];
static int g_whud_ntall = 0;
void ge_wide_hud_add_top_tex(uint64_t id, int max_row) { if (g_whud_ntall < 8) { g_whud_tall_row[g_whud_ntall] = float(max_row); g_whud_tall_id[g_whud_ntall++] = id; } }
// Textures drawn in the middle of the screen recently (between the HUD strips) are not HUD: their draws in a strip stay centred
// (prompts and popups that follow a fighter). Registered ids (pieces, top-strip textures, anchored effects) are exempt.
struct WhudFree { uint64_t id; uint32_t frame; };
static WhudFree g_whud_free[32];
static uint32_t g_whud_frame = 0;
static int g_whud_free_frames = 0;           // 0 = off
static float g_whud_mid_row = 0.0f, g_whud_mid_dx = 0.0f;   // bottom-strip draws starting above this row this close to the middle stay
static uint64_t g_whud_anchored[4];
static int g_whud_nanchored = 0;
static float g_whud_anchor_pt[2] = {0, 0};
static uint32_t g_whud_anchor_frame = 0;
static float g_whud_anchor_last[4] = {0, 0, -1, -1};
void ge_wide_hud_config_free(int free_frames, int mid_row, int mid_dx) { g_whud_free_frames = free_frames; g_whud_mid_row = float(mid_row); g_whud_mid_dx = float(mid_dx); }
void ge_wide_hud_add_anchored_tex(uint64_t id) { if (g_whud_nanchored < 4) g_whud_anchored[g_whud_nanchored++] = id; }
static uint64_t g_whud_known[8];   // other HUD textures (the anchors): never 'free'
static int g_whud_nknown = 0;
static std::atomic<bool> g_whud_restrict{false};
static uint64_t g_whud_restrict_ids[16];
static int g_whud_nrestrict = 0;
void ge_wide_hud_restrict(bool on) { g_whud_restrict.store(on, std::memory_order_relaxed); }
void ge_wide_hud_set_restrict_ids(const uint64_t* ids, int n) {
    g_whud_nrestrict = std::clamp(n, 0, 16);
    for (int i = 0; i < g_whud_nrestrict; i++) g_whud_restrict_ids[i] = ids[i];
}
static bool whud_restricted_out(uint64_t id) {   // restricted mode and not one of the textures that may move
    if (!g_whud_restrict.load(std::memory_order_relaxed)) return false;
    for (int i = 0; i < g_whud_nrestrict && id; i++) if (g_whud_restrict_ids[i] == id) return false;
    return true;
}
void ge_wide_hud_add_known(uint64_t id) { if (g_whud_nknown < 8) g_whud_known[g_whud_nknown++] = id; }
static bool whud_registered(uint64_t id) {
    for (int i = 0; i < g_whud_nknown; i++) if (g_whud_known[i] == id) return true;
    for (int i = 0; i < g_whud_npieces; i++) if (g_whud_pieces[i].id == id) return true;
    for (int i = 0; i < g_whud_ntall; i++) if (g_whud_tall_id[i] == id) return true;
    for (int i = 0; i < g_whud_nanchored; i++) if (g_whud_anchored[i] == id) return true;
    return false;
}
static void whud_mark_free(uint64_t id) {
    int slot = 0;
    for (int i = 0; i < 32; i++) {
        if (g_whud_free[i].id == id) { slot = i; break; }
        if (g_whud_free[i].frame < g_whud_free[slot].frame) slot = i;
    }
    g_whud_free[slot] = {id, g_whud_frame};
}
static bool whud_is_free(uint64_t id) {
    for (int i = 0; i < 32; i++) if (g_whud_free[i].id == id) return g_whud_frame - g_whud_free[i].frame <= uint32_t(g_whud_free_frames);
    return false;
}
// An anchored effect radiates from one point (a Bravery number): the point is the bbox corner its draws share.
static bool whud_anchor(float minx, float miny, float maxx, float maxy, float* pt) {
    const float cs[4][2] = {{minx, miny}, {maxx, miny}, {minx, maxy}, {maxx, maxy}};
    auto near = [](const float* a, const float* b) { return std::fabs(a[0] - b[0]) <= 3.0f && std::fabs(a[1] - b[1]) <= 3.0f; };
    bool found = false;
    if (g_whud_frame - g_whud_anchor_frame <= 30)
        for (const auto& c : cs) if (near(c, g_whud_anchor_pt)) { found = true; break; }
    if (!found && g_whud_anchor_last[2] >= g_whud_anchor_last[0]) {
        const float* l = g_whud_anchor_last;
        const float ls[4][2] = {{l[0], l[1]}, {l[2], l[1]}, {l[0], l[3]}, {l[2], l[3]}};
        for (const auto& c : cs) for (const auto& d : ls) if (!found && near(c, d)) { g_whud_anchor_pt[0] = c[0]; g_whud_anchor_pt[1] = c[1]; found = true; }
    }
    g_whud_anchor_last[0] = minx; g_whud_anchor_last[1] = miny; g_whud_anchor_last[2] = maxx; g_whud_anchor_last[3] = maxy;
    if (!found) return false;
    g_whud_anchor_frame = g_whud_frame;
    pt[0] = g_whud_anchor_pt[0]; pt[1] = g_whud_anchor_pt[1];
    return true;
}
void ge_wide_hud_new_frame() {
    g_whud_frame++; std::memcpy(g_whud_box[1], g_whud_box[0], sizeof g_whud_box[0]); g_whud_box[0][0] = 0.0f; g_whud_box[0][2] = -1.0f; }
// Soft focus (the stage-wide blurred copy some stages blend over the picture): default OFF; PSPRECOMP_SOFT_FOCUS=1 / settings "soft_focus=1" enables it.
// The env var is read on first use, because settings.ini is applied to the environment after static initialisation.
static std::atomic<int> g_soft_focus_state{-1};
bool ge_soft_focus() {
    int v = g_soft_focus_state.load();
    if (v < 0) { const char* e = std::getenv("PSPRECOMP_SOFT_FOCUS"); v = (e && e[0] == '1') ? 1 : 0; g_soft_focus_state.store(v); }
    return v != 0;
}
void ge_set_soft_focus(bool on) { g_soft_focus_state.store(on ? 1 : 0); }
void ge_set_fb_u(float u_scale, float u_off, float shader_remap) { g_fb_u_scale = u_scale; g_fb_u_off = u_off; g_fb_u_remap = shader_remap; }

// Game-module degenerate-matrix fallback slot (#47 P5 seam).
static GeDegenerateFallbackFn g_degenerate_fallback = nullptr;

void ge_vertex_set_degenerate_fallback(GeDegenerateFallbackFn fn) {
    g_degenerate_fallback = fn;
}

// ---- Lighting (per-vertex, PSP GE fixed function; PPSSPP VertexShaderGenerator) ----
//
// Lit colour = emissive + ambientGlobal * matAmbient
//            + sum_i att_i * (lightAmb_i * matAmbient + lightDif_i * matDiffuse * max(N.L_i, 0))
// where matAmbient / matDiffuse come from the vertex colour when the matching
// MATERIALUPDATE bit is set, else from the MATERIAL* registers. Alpha is
// ambientAlpha * matAmbientAlpha. Specular is not modelled (rare; would need a
// second colour output). All lights/normals are in world space. Without this a
// title that runs the GE "lit" with a 0.5 global ambient and doubles texture
// output (Square Enix's 0x80 == 1.0 convention) renders every surface 2x too
// bright (saturated white).
static inline float rgb_c(uint32_t c, int ch) {
    return static_cast<float>((c >> (ch * 8)) & 0xFFu) * (1.0f / 255.0f);
}

static void ge_apply_lighting(const GeState& state, DecodedVertex& v,
                              const float wpos[3]) {
    const bool upd_amb = (state.material_update & 1u) && v.has_color;
    const bool upd_dif = (state.material_update & 2u) && v.has_color;
    float vc[4] = {v.color[0] / 255.0f, v.color[1] / 255.0f,
                   v.color[2] / 255.0f, v.color[3] / 255.0f};
    float mamb[4], mdif[3];
    for (int c = 0; c < 3; c++) {
        mamb[c] = upd_amb ? vc[c] : rgb_c(state.material_ambient, c);
        mdif[c] = upd_dif ? vc[c] : rgb_c(state.material_diffuse, c);
    }
    mamb[3] = upd_amb ? vc[3] : static_cast<float>(state.material_alpha & 0xFFu) / 255.0f;

    float out[3];
    for (int c = 0; c < 3; c++)
        out[c] = rgb_c(state.material_emissive, c)
               + rgb_c(state.ambient_color, c) * mamb[c];
    float alpha = (static_cast<float>(state.ambient_alpha & 0xFFu) / 255.0f) * mamb[3];

    // World-space normal (transform by the world matrix, no translation).
    float n[3] = {0, 0, 0};
    const bool have_n = v.has_normal;
    if (have_n) {
        const float* m = state.world_matrix;
        n[0] = v.normal[0] * m[0] + v.normal[1] * m[3] + v.normal[2] * m[6];
        n[1] = v.normal[0] * m[1] + v.normal[1] * m[4] + v.normal[2] * m[7];
        n[2] = v.normal[0] * m[2] + v.normal[1] * m[5] + v.normal[2] * m[8];
        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (len > 1e-8f) { n[0] /= len; n[1] /= len; n[2] /= len; }
    }

    for (int i = 0; i < 4; i++) {
        if (!state.light_enable[i]) continue;
        const int kind = (state.light_type[i] >> 8) & 3;
        float L[3];
        float scale = 1.0f;
        if (kind == 0) {  // directional: position holds the direction to the light
            L[0] = state.light_pos[i][0]; L[1] = state.light_pos[i][1]; L[2] = state.light_pos[i][2];
            const float len = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
            if (len > 1e-8f) { L[0] /= len; L[1] /= len; L[2] /= len; }
        } else {
            L[0] = state.light_pos[i][0] - wpos[0];
            L[1] = state.light_pos[i][1] - wpos[1];
            L[2] = state.light_pos[i][2] - wpos[2];
            const float d = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
            if (d > 1e-8f) { L[0] /= d; L[1] /= d; L[2] /= d; }
            const float att = state.light_att[i][0] + state.light_att[i][1] * d
                            + state.light_att[i][2] * d * d;
            scale = att > 1e-8f ? std::min(1.0f / att, 1.0f) : 1.0f;
            if (kind == 2) {  // spot
                const float* D = state.light_dir[i];
                const float dl = std::sqrt(D[0] * D[0] + D[1] * D[1] + D[2] * D[2]);
                float ang = 0.0f;
                if (dl > 1e-8f)
                    ang = -(L[0] * D[0] + L[1] * D[1] + L[2] * D[2]) / dl;
                if (ang >= state.light_spot_cut[i])
                    scale *= std::pow(std::max(ang, 0.0f), state.light_spot_exp[i]);
                else
                    scale = 0.0f;
            }
        }
        const float dot = have_n
            ? std::max(n[0] * L[0] + n[1] * L[1] + n[2] * L[2], 0.0f) : 0.0f;
        for (int c = 0; c < 3; c++) {
            out[c] += scale * (rgb_c(state.light_amb[i], c) * mamb[c]
                             + rgb_c(state.light_dif[i], c) * mdif[c] * dot);
        }
    }
    for (int c = 0; c < 3; c++)
        v.color[c] = static_cast<uint8_t>(std::min(std::max(out[c], 0.0f), 1.0f) * 255.0f + 0.5f);
    v.color[3] = static_cast<uint8_t>(std::min(std::max(alpha, 0.0f), 1.0f) * 255.0f + 0.5f);
}

void ge_transform_vertices(
    std::vector<DecodedVertex>& verts,
    const GeState& state
) {
    bool through = ge_vtype_through(state.vertex_type);

    if (through) {
        // Through-mode: map screen coords to NDC [-1,1]
        // PSP screen is 480x272
        //
        // Through-mode UVs arrive in TEXEL units (e.g. 64.0 for a
        // 128-wide texture), but GL samples in normalized [0,1]
        // coords. PPSSPP normalizes by the texture dimensions
        // (GPU/Common/SoftwareTransformCommon.cpp: uscale /=
        // curTextureWidth; vscale /= curTextureHeight). Without
        // this, every content UV >= 1.0 clamps to the bottom-right
        // texel under GL_CLAMP_TO_EDGE -> textured 2D content
        // discards. tex_size[0] packs log2 dims: log2_w | (log2_h<<8).
        const float texw = static_cast<float>(
            1u << (state.tex_size[0] & 0xFFu));
        const float texh = static_cast<float>(
            1u << ((state.tex_size[0] >> 8) & 0xFFu));
        // Widescreen: a through draw is centred (x scaled by wx), except one that covers the whole screen without
        // a render-target texture, which is stretched across the whole width (menu backgrounds, fades).
        float wx = g_wide_x;
        bool drop_soft = false;   // the soft-focus pass with Soft Focus off: moved out of the picture below
        // (a tall target always drops it: the blurred copy only covers the PSP's top band and its edge shows as a dark line across the picture)
        if (g_wide_extend && state.alpha_blend_enable && state.blend_mode == 0x32 && state.texture_enable && !verts.empty() && (!ge_soft_focus() || g_tall_through != 1.0f)) {
            float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f, u0 = 1e9f, u1 = -1e9f;
            for (const auto& v : verts) {
                minx = std::min(minx, v.pos[0]); maxx = std::max(maxx, v.pos[0]); miny = std::min(miny, v.pos[1]); maxy = std::max(maxy, v.pos[1]);
                if (v.has_uv && texw > 0.0f) { const float u = (v.uv[0] * state.tex_scale_u + state.tex_offset_u) / texw * g_fb_u_remap; u0 = std::min(u0, u); u1 = std::max(u1, u); }
            }
            // a screen-covering draw that stretches a part of a render target (the 1/4 size thumbnail) over the whole picture
            drop_soft = minx <= 4.5f && maxx >= 475.5f && miny <= 4.5f && maxy >= 267.5f && u1 > u0 && u1 < 0.5f;
        }
        bool extend_u = false;   // a covering render-target draw: full width, u scaled about its centre (see ge_set_wide)
        if (wx != 1.0f && (g_wide_cover || g_wide_extend) && !verts.empty()) {
            float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
            for (const auto& v : verts) {
                minx = std::min(minx, v.pos[0]); maxx = std::max(maxx, v.pos[0]);
                miny = std::min(miny, v.pos[1]); maxy = std::max(maxy, v.pos[1]);
            }
            bool src_fills = true;   // a render-target source that only fills part of its buffer cannot be stretched past its edge
            if (g_wide_extend && state.texture_enable && texw > 0.0f) {
                float u0 = 1e9f, u1 = -1e9f;
                for (const auto& v : verts) if (v.has_uv) { const float u = (v.uv[0] * state.tex_scale_u + state.tex_offset_u) / texw * g_fb_u_remap; u0 = std::min(u0, u); u1 = std::max(u1, u); }
                src_fills = !(u1 > u0) || (u0 <= 0.02f && u1 >= 0.98f);
            }
            if (minx <= 0.5f && maxx >= 479.5f && miny <= 0.5f && maxy >= 271.5f) {
                static const bool no_extend = [] { const char* v = std::getenv("PSPRECOMP_WIDE_EXTEND"); return v && v[0] == '0'; }();
                extend_u = g_wide_extend && !no_extend && src_fills;   // a partial source (the 1/4 size thumbnail of the whole picture): full width, u unchanged   // PSPRECOMP_WIDE_EXTEND=0: diagnostic, draw these centred as before f36f89c
                if (!(g_wide_extend && no_extend)) wx = 1.0f;
            }
            extern bool ge_draw_frame_trace_on();
            if (ge_draw_frame_trace_on())
                std::fprintf(stderr, "[FTRACE]    through bbox x[%.1f,%.1f] y[%.1f,%.1f] n=%zu cover=%d fbtex=%d wx(in)=%.3f -> %s\n", minx, maxx, miny, maxy,
                             verts.size(), g_wide_cover ? 1 : 0, g_wide_extend ? 1 : 0, g_wide_x, wx == 1.0f ? (extend_u ? "full+u" : "full") : "centred");
            // PSPRECOMP_WIDE_LOG=1: each distinct screen-sized through draw once (to find draws that nearly cover the screen)
            static const bool wide_log = std::getenv("PSPRECOMP_WIDE_LOG") != nullptr;
            static int wide_log_left = 120;
            static std::vector<std::array<int, 7>> wide_seen;
            if (wide_log && wide_log_left > 0 && maxx - minx >= 470.0f && maxx - minx <= 500.0f && maxy - miny >= 200.0f) {
                std::array<int, 7> k = {int(minx), int(maxx), int(miny), int(maxy), g_wide_cover ? 1 : 0, g_wide_extend ? 1 : 0, extend_u ? 1 : 0};
                bool seen = false;
                for (const auto& o : wide_seen) seen |= o == k;
                if (!seen) {
                    wide_seen.push_back(k);
                    wide_log_left--;
                    std::fprintf(stderr, "[WIDE_LOG] x[%.1f,%.1f] y[%.1f,%.1f] n=%zu cover=%d fbtex=%d -> %s\n", minx, maxx, miny, maxy, verts.size(),
                                 g_wide_cover ? 1 : 0, g_wide_extend ? 1 : 0, wx == 1.0f ? (extend_u ? "full width + u extend" : "full width") : "centred");
                }
            }
        }
        const float wide_wx = g_wide_x;
        float fu_scale = g_fb_u_scale, fu_off = g_fb_u_off;
        if (fu_scale < 1.0f && state.texture_enable && texw > 0.0f && !verts.empty()) {
            // reading the wide picture into a narrow target at 1/4 size or less (the game's soft-focus thumbnail): take the whole width, so the
            // stretched-back copy (see extend_u above) lines up with the picture everywhere, sides included
            float u0 = 1e9f, u1 = -1e9f, x0 = 1e9f, x1 = -1e9f;
            for (const auto& v : verts) { if (v.has_uv) { u0 = std::min(u0, v.uv[0]); u1 = std::max(u1, v.uv[0]); } x0 = std::min(x0, v.pos[0]); x1 = std::max(x1, v.pos[0]); }
            const float dest_w = (x1 - x0) * wx, src_w = (u1 - u0) * state.tex_scale_u;
            if (dest_w > 0.5f && src_w >= 3.5f * dest_w) { fu_scale = 1.0f; fu_off = 0.0f; }
        }
        float ty = g_tall_through, tt = g_tall_through_t;   // tall target: the band, unless the draw covers the whole screen untextured (stretched)
        if (ty != 1.0f && (!state.texture_enable || (g_tall_cover_tex && !g_wide_extend)) && !verts.empty()) {
            float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
            for (const auto& v : verts) { minx = std::min(minx, v.pos[0]); maxx = std::max(maxx, v.pos[0]); miny = std::min(miny, v.pos[1]); maxy = std::max(maxy, v.pos[1]); }
            if (minx <= 0.5f && maxx >= 479.5f && miny <= 0.5f && maxy >= 271.5f) { ty = 1.0f; tt = 0.0f; }
        }
        if (ty != 1.0f && (g_hud_top_rows || g_hud_bottom_rows) && !verts.empty()) {   // the game's HUD zones (ge_set_tall_hud)
            float miny = 1e9f, maxy = -1e9f;
            for (const auto& v : verts) { miny = std::min(miny, v.pos[1]); maxy = std::max(maxy, v.pos[1]); }
            if (g_hud_top_rows && maxy <= float(g_hud_top_rows)) tt = g_hud_top_t;
            else if (g_hud_bottom_rows && miny >= float(272 - g_hud_bottom_rows)) tt = g_hud_bottom_t;
        }
        if (!verts.empty()) {   // FOV changed by the game module: the lock-on ring / target pointer move to where the new view puts the fighter
            extern bool ge_draw_hud_follow_scale(const GeState& st, float* k);
            float k = 1.0f;
            if (ge_draw_hud_follow_scale(state, &k)) {
                float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
                for (const auto& v : verts) { minx = std::min(minx, v.pos[0]); maxx = std::max(maxx, v.pos[0]); miny = std::min(miny, v.pos[1]); maxy = std::max(maxy, v.pos[1]); }
                const float cx = 0.5f * (minx + maxx), cy = 0.5f * (miny + maxy);
                const float dx = (240.0f + (cx - 240.0f) * k) - cx, dy = (136.0f + (cy - 136.0f) * k) - cy;
                // the mark's size follows the focal length too (it sizes with the fighter's distance, the game worked it out with its own FOV): about its own centre
                static const float sk = [] { const char* e = std::getenv("PSPRECOMP_FOV_RING_SIZE"); return e && e[0] == '0' ? 0.0f : 1.0f; }();
                const float zs = sk > 0.0f ? k : 1.0f;
                for (auto& v : verts) { v.pos[0] = cx + (v.pos[0] - cx) * zs + dx; v.pos[1] = cy + (v.pos[1] - cy) * zs + dy; }
            }
        }
        if (!verts.empty()) {   // frame interpolation: a 2D draw that follows a fighter moves with the blended 3D scene (psp_ge_draw.cpp)
            extern bool ge_draw_through_ip(float cx, float cy, float* dx, float* dy);
            float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
            for (const auto& v : verts) { minx = std::min(minx, v.pos[0]); maxx = std::max(maxx, v.pos[0]); miny = std::min(miny, v.pos[1]); maxy = std::max(maxy, v.pos[1]); }
            float dx = 0.0f, dy = 0.0f;
            if (ge_draw_through_ip(0.5f * (minx + maxx), 0.5f * (miny + maxy), &dx, &dy)) for (auto& v : verts) { v.pos[0] += dx; v.pos[1] += dy; }
        }
        {   // PSPRECOMP_WIDE_HUD_LOG=2: every distinct 2D draw (texture content id, uv box, rows by 8, side of the middle), once
            static const bool all_log = [] { const char* e = std::getenv("PSPRECOMP_WIDE_HUD_LOG"); return e && e[0] == '2'; }();
            if (all_log && g_wide_x != 1.0f && !verts.empty()) {
                float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f, u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
                for (const auto& v : verts) {
                    minx = std::min(minx, v.pos[0]); maxx = std::max(maxx, v.pos[0]); miny = std::min(miny, v.pos[1]); maxy = std::max(maxy, v.pos[1]);
                    if (v.has_uv) { u0 = std::min(u0, v.uv[0]); u1 = std::max(u1, v.uv[0]); v0 = std::min(v0, v.uv[1]); v1 = std::max(v1, v.uv[1]); }
                }
                const uint32_t tex = state.texture_enable ? (state.tex_addr[0] & 0xFFFFFFu) : 0u;
                const bool vram = state.texture_enable && (((state.tex_bufw[0] >> 16) & 0x3Fu) == 0x04u);
                const uint64_t id = tex ? ge_texture_id_at(tex) : 0;
                const uint64_t key = id ^ (uint64_t(int(u0)) << 8) ^ (uint64_t(int(v0)) << 20) ^ (uint64_t(int(u1)) << 32) ^ (uint64_t(int(v1)) << 44)
                                     ^ (uint64_t(int(miny) / 8 + 64) << 56) ^ (uint64_t(tex) * 0x9E3779B97F4A7C15ull) ^ (minx < 240.0f ? 1u : 2u);
                static std::unordered_set<uint64_t> seen;
                if (seen.size() < 200000 && seen.insert(key).second) {
                    std::fprintf(stderr, "[WHUD2] x[%.0f,%.0f] y[%.0f,%.0f] tex=%06X%s id=%016llX uv[%.0f,%.0f][%.0f,%.0f] a=%d sides=%d\n", minx, maxx, miny, maxy, tex,
                                 vram ? "(vram)" : "", (unsigned long long)id, u0, u1, v0, v1, verts[0].has_color ? int(verts[0].color[3]) : -1, g_whud_shift != 0.0f ? 1 : 0);
                }
            }
        }
        float sx = 0.0f;   // widescreen HUD sides (ge_set_wide_hud): a centred HUD draw moved to the left / right edge
        const bool vram_tex = g_whud_keep_vram && state.texture_enable && (((state.tex_bufw[0] >> 16) & 0x3Fu) == 0x04u);   // rendered at run time
        if (g_whud_shift != 0.0f && wx != 1.0f && !vram_tex && !verts.empty()) {
            float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f, u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
            for (const auto& v : verts) {
                minx = std::min(minx, v.pos[0]); maxx = std::max(maxx, v.pos[0]); miny = std::min(miny, v.pos[1]); maxy = std::max(maxy, v.pos[1]);
                if (v.has_uv) { u0 = std::min(u0, v.uv[0]); u1 = std::max(u1, v.uv[0]); v0 = std::min(v0, v.uv[1]); v1 = std::max(v1, v.uv[1]); }
            }
            const uint32_t tex = state.texture_enable ? (state.tex_addr[0] & 0xFFFFFFu) : 0u;
            const uint64_t tid = tex ? ge_texture_id_at(tex) : 0;   // the texture's content id (its address can change between fights)
            bool zone = (g_whud_top && maxy <= float(g_whud_top)) || (g_whud_bottom && miny >= float(272 - g_whud_bottom));
            for (int i = 0; i < g_whud_ntall && !zone && tid; i++) zone = g_whud_tall_id[i] == tid && g_whud_top && miny < g_whud_tall_row[i];   // further down
            const char* why = "";
            bool anchored = false;
            for (int i = 0; i < g_whud_nanchored && tid; i++) anchored |= g_whud_anchored[i] == tid;
            if (anchored) {   // an effect around a HUD element: the side (and whether it is HUD at all) of the point it radiates from
                float pt[2];
                zone = false;
                if (whud_anchor(minx, miny, maxx, maxy, pt) && g_whud_bottom && pt[1] >= float(272 - g_whud_bottom)) {
                    sx = whud_side(pt[0], false);
                    why = " anchored";
                }
            } else if (!zone && tid && g_whud_free_frames && miny >= float(g_whud_top) && maxy <= float(272 - g_whud_bottom) && !whud_registered(tid)) {
                whud_mark_free(tid);   // drawn entirely between the strips: not HUD (an animation that only crosses into the middle does not count)
            }
            // The HP bars' cover (13 Dec, user: "hit terra 2 times with an hp move but her hp bar still shows full. strangely when I pause the game I can see the hp bar
            // correctly missing hp"): the lost part of a (slanted) HP bar is cut off by huge solid quads of the HUD atlas (rotated squares reaching far past the screen)
            // drawn right after the bar's own pieces; outside the strips they stayed centred while the bar went to the edge, so the bar showed full (the pause menu
            // puts the sides back in the middle). Such a quad reaching into the bottom strip takes the shift of the HUD piece drawn just before it.
            // PSPRECOMP_WIDE_HUD_COVER_OLD=1: the old way.
            static const bool cover_old = std::getenv("PSPRECOMP_WIDE_HUD_COVER_OLD") != nullptr;
            const bool solid = u1 - u0 <= 1.5f && v1 - v0 <= 1.5f;
            bool cover = false;
            if (!cover_old && !anchored && tid && tid == g_whud_prev_id && g_whud_prev_sx != 0.0f && solid && g_whud_bottom && maxy >= float(272 - g_whud_bottom) &&
                (maxx - minx > 480.0f || maxy - miny > 272.0f)) { cover = true; zone = false; sx = g_whud_prev_sx; why = " cover"; }
            const bool was_zone = zone;
            if (zone && tid && g_whud_free_frames && !whud_registered(tid) && whud_is_free(tid)) { zone = false; why = " free"; }
            if (zone && g_whud_mid_dx > 0.0f && miny >= float(272 - g_whud_bottom) && miny < g_whud_mid_row && std::fabs(0.5f * (minx + maxx) - 240.0f) <= g_whud_mid_dx) {
                bool piece = false;   // (the stage Bravery's flying digits are handled below)
                for (int i = 0; i < g_whud_npieces && tid; i++) piece |= g_whud_pieces[i].id == tid;
                if (!piece) { zone = false; why = " mid"; }
            }
            if (zone && whud_restricted_out(tid)) { zone = false; why = " restricted"; }
            if (zone) {
                const float cx = 0.5f * (minx + maxx);
                const bool top = g_whud_top && maxy <= float(g_whud_top);
                auto in_box = [&](const float* b) { return b[2] >= b[0] && minx >= b[0] - 2.0f && maxx <= b[2] + 2.0f && miny >= b[1] - 2.0f && maxy <= b[3] + 2.0f; };
                bool centre = false;
                float frac = 1.0f;   // how much of the shift (glide pieces: less near the middle)
                // The HP bars' cover (13 Dec, user: "hit terra 2 times with an hp move but her hp bar still shows full. strangely when I pause the game I can see the hp bar
                // correctly missing hp"): the lost part of an HP bar is hidden by a solid 256 px wide quad of the HUD atlas drawn right after the bar piece it belongs to,
                // from the HP boundary (sharing that piece's edge) across the middle. As a draw across the middle it stayed centred while its bar went to the edge, so the
                // bar showed full (the pause menu puts the sides back in the middle). Such a quad in the bottom strip goes with the side of the piece it starts from.
                // PSPRECOMP_WIDE_HUD_COVER_OLD=1: centred (the old way).
                const bool edge_cover = !cover_old && !top && tid && tid == g_whud_prev_id && g_whud_prev_sx != 0.0f && solid && maxx - minx >= 200.0f &&
                                        (std::fabs(minx - g_whud_prev_x[1]) <= 1.5f || std::fabs(maxx - g_whud_prev_x[0]) <= 1.5f);
                if (edge_cover) { sx = g_whud_prev_sx; centre = true; why = " cover"; }
                else if (minx < 240.0f - float(g_whud_span) && maxx > 240.0f + float(g_whud_span)) {   // across the middle
                    centre = true; why = " span";
                    if (top && g_whud_box_h > 0 && maxy - miny >= float(g_whud_box_h)) {   // a box (the move name's): its text stays inside it
                        g_whud_box[0][0] = minx; g_whud_box[0][1] = miny; g_whud_box[0][2] = maxx; g_whud_box[0][3] = maxy; why = " box";
                    }
                } else if (top && (in_box(g_whud_box[0]) || in_box(g_whud_box[1]))) {   // (last frame's too: a box drawn after its text)
                    centre = true; why = " in box";
                } else if (tid) {
                    for (int i = 0; i < g_whud_npieces && !centre && frac == 1.0f; i++) {
                        const WhudPiece& p = g_whud_pieces[i];
                        if (p.id != tid || u0 < p.u0 || u1 > p.u1 || v0 < p.v0 || v1 > p.v1) continue;
                        const float dx = std::fabs(cx - 240.0f);
                        if (p.glide) { frac = std::clamp((dx - p.min_row) / std::max(1.0f, p.max_dx - p.min_row), 0.0f, 1.0f); if (frac < 1.0f) why = " glide"; }
                        else if (miny >= p.min_row && dx <= p.max_dx) { centre = true; why = " piece"; }
                    }
                }
                if (!centre) sx = whud_side(cx, miny < 136.0f) * frac;   // (top-strip text stacking lower still counts as top)
            }
            if (!cover) { g_whud_prev_id = zone ? tid : 0; g_whud_prev_sx = sx; g_whud_prev_x[0] = minx; g_whud_prev_x[1] = maxx; }   // (the HP bars' cover above)
            static const bool whud_log = std::getenv("PSPRECOMP_WIDE_HUD_LOG") != nullptr;
            if (whud_log && (was_zone || anchored || cover || (tex && maxy < 140.0f)))
                std::fprintf(stderr, "[WHUD] x[%.1f,%.1f] y[%.1f,%.1f] tex=%06X id=%016llX uv[%.0f,%.0f][%.0f,%.0f] a=%d st=%d -> %s%s\n", minx, maxx, miny, maxy, tex,
                             (unsigned long long)tid, u0, u1, v0, v1,
                             verts[0].has_color ? int(verts[0].color[3]) : -1, state.stencil_test_enable ? 1 : 0,
                             sx < 0 ? "left" : sx > 0 ? "right" : !zone ? "outside" : "centre", why);
        }
        for (auto& v : verts) {
            v.pos[0] = (v.pos[0] / 240.0f - 1.0f) * wx + sx;
            v.pos[1] = (1.0f - v.pos[1] / 136.0f) * ty + tt;
            v.pos[2] = v.pos[2] / 65535.0f;
            v.w = 1.0f;   // already NDC: no perspective divide (see ge_decode_vertices)

            // Apply tex scale/offset, then texel -> [0,1] normalize.
            if (v.has_uv) {
                v.uv[0] = v.uv[0] * state.tex_scale_u
                          + state.tex_offset_u;
                v.uv[1] = v.uv[1] * state.tex_scale_v
                          + state.tex_offset_v;
                if (state.texture_enable) {
                    if (texw > 0.0f) v.uv[0] /= texw;
                    if (texh > 0.0f) v.uv[1] /= texh;
                    v.uv[0] = v.uv[0] * fu_scale + fu_off;   // a wide render target as the texture
                }
            }
        }
        {
            extern bool ge_draw_frame_trace_on();
            if (ge_draw_frame_trace_on() && state.texture_enable && !verts.empty()) {
                std::fprintf(stderr, "[FTRACE]    verts(after):");
                for (size_t i = 0; i < verts.size() && i < 4; i++)
                    std::fprintf(stderr, " (%.3f,%.3f uv %.4f,%.4f)", verts[i].pos[0], verts[i].pos[1], verts[i].has_uv ? verts[i].uv[0] : -1.f, verts[i].has_uv ? verts[i].uv[1] : -1.f);
                std::fprintf(stderr, "  texw=%.0f texh=%.0f tscale=%.3f,%.3f toff=%.3f,%.3f fu=%.3f,%.3f\n", texw, texh, state.tex_scale_u, state.tex_scale_v,
                             state.tex_offset_u, state.tex_offset_v, fu_scale, fu_off);
            }
        }
        if (drop_soft) for (auto& v : verts) { v.pos[0] = 4.0f; v.pos[1] = 4.0f; }   // clipped: nothing is drawn
        if (extend_u && wide_wx > 0.0f) {   // scale u about the draw's centre by 1/wx (clamped texture edge fills the sides)
            float umin = 1e9f, umax = -1e9f;
            for (const auto& v : verts) if (v.has_uv) { umin = std::min(umin, v.uv[0]); umax = std::max(umax, v.uv[0]); }
            // only when the source fills its buffer (u 0..1 after the shader remap): a partial source (the glow chain's 120 x 68 thumbnail) would
            // be read past its edge, so such a draw stays centred (see below)
            if (umax > umin && umin * g_fb_u_remap <= 0.02f && umax * g_fb_u_remap >= 0.98f) {
                const float c = 0.5f * (umin + umax);
                for (auto& v : verts) if (v.has_uv) v.uv[0] = c + (v.uv[0] - c) / wide_wx;
            }
        }
    } else {
        // Transform mode: model -> world -> view -> proj
        // using PSP column-major matrix semantics.
        //
        // FALLBACKS: the guest currently uploads broken
        // matrices (view all-zero; proj NaN/Inf or malformed
        // diagonal) -- open issue, FPU/VFPU dataflow family.
        // Remove these workarounds when that is fixed.
        //
        // An all-zero view with a valid proj can never render
        // correctly through the real path (identity-view is a
        // wrong guess against the title's ortho extents), so an
        // all-zero view ALSO routes to the degenerate fallback.
        // The full real path engages automatically once the guest
        // uploads a non-zero view matrix.
        // The all-zero / diagonal-degenerate gates catch the matrices that
        // are *obviously* broken. ge_mvp_collapses additionally catches the
        // subtler case (#27 family): matrices that arrive non-zero and
        // non-singular but compose into an MVP that maps the whole prim onto
        // a sub-pixel cluster -- a silent black screen the static gates miss.
        bool view_zero = ge_view_matrix_all_zero(state);
        bool proj_bad = ge_proj_matrix_degenerate(state);
        bool mvp_collapsed =
            !view_zero && !proj_bad && ge_mvp_collapses(state, verts);
        bool ndc_direct = view_zero || proj_bad || mvp_collapsed;

        for (auto& v : verts) {
            float wpos[3], vpos[3];
            vec3_by_matrix43(state.world_matrix,
                             v.pos, wpos);
            if (state.lighting_enable) ge_apply_lighting(state, v, wpos);
            if (!ndc_direct) {
                vec3_by_matrix43(state.view_matrix,
                                 wpos, vpos);
            }

            if (ndc_direct) {
                // Bypass proj: emit NDC directly from world-space.
                // The mapping is title-tuned and installs from the
                // game module (#47 P5 seam); without one, pass the
                // world-space position through unchanged.
                if (g_degenerate_fallback != nullptr) {
                    g_degenerate_fallback(wpos, v.pos);
                } else {
                    static bool warned = false;
                    if (!warned) {
                        warned = true;
                        std::fprintf(stderr,
                            "[GE] degenerate-matrix fallback: no game "
                            "fallback installed -- world-space "
                            "passthrough\n");
                    }
                    v.pos[0] = wpos[0];
                    v.pos[1] = wpos[1];
                    v.pos[2] = wpos[2];
                }
                v.pos[0] *= g_wide_x;
                v.pos[1] = v.pos[1] * g_tall_xf + g_tall_xf_t;
                v.w = 1.0f;   // NDC-direct: no perspective divide
            } else {
                float clip[4];
                vec3_by_matrix44(state.proj_matrix,
                                 vpos, clip);

                // Leave in clip space: the GPU does the perspective divide,
                // near/far clipping and perspective-correct interpolation.
                v.pos[0] = clip[0] * g_wide_x;   // widescreen: the wider target shows more to the sides
                v.pos[1] = clip[1] * g_tall_xf + g_tall_xf_t * clip[3];   // tall target (ge_set_tall)
                v.pos[2] = clip[2];
                v.w = clip[3];
            }

            // Apply tex scale/offset
            if (v.has_uv) {
                v.uv[0] = v.uv[0] * state.tex_scale_u
                          + state.tex_offset_u;
                v.uv[1] = v.uv[1] * state.tex_scale_v
                          + state.tex_offset_v;
            }
        }
        // Widescreen HUD sides for a 3D effect drawn in screen space (the shards of a Bravery Break): a small one centred in the
        // bottom strip takes the side of its middle, like a 2D HUD draw (ge_gpu_transform_ok sends these draws here).
        if (g_whud_shift != 0.0f && g_wide_x != 1.0f && g_whud_bottom && ge_screen_space_3d(state) && !verts.empty()) {
            float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
            for (const auto& v : verts) {
                if (std::fabs(v.w - 1.0f) > 1e-3f) return;
                const float x = (v.pos[0] / g_wide_x + 1.0f) * 240.0f, y = (1.0f - v.pos[1]) * 136.0f;
                minx = std::min(minx, x); maxx = std::max(maxx, x); miny = std::min(miny, y); maxy = std::max(maxy, y);
            }
            const float cx = 0.5f * (minx + maxx), cy = 0.5f * (miny + maxy);
            float sx = 0.0f;
            if (maxx - minx < 400.0f && cy >= float(272 - g_whud_bottom) && std::fabs(cx - 240.0f) > float(g_whud_span))   // (the shards spread out from the number's middle)
                sx = whud_side(cx, false);
            if (sx != 0.0f) for (auto& v : verts) v.pos[0] += sx;
            static const bool whud_log = std::getenv("PSPRECOMP_WIDE_HUD_LOG") != nullptr;
            if (whud_log) {
                const uint32_t tex = state.texture_enable ? (state.tex_addr[0] & 0xFFFFFFu) : 0u;
                std::fprintf(stderr, "[WHUD] 3d x[%.1f,%.1f] y[%.1f,%.1f] tex=%06X id=%016llX n=%zu -> %s\n", minx, maxx, miny, maxy, tex,
                             (unsigned long long)(tex ? ge_texture_id_at(tex) : 0), verts.size(), sx < 0 ? "left" : sx > 0 ? "right" : "centre");
            }
        }
    }
}

// A 3D draw whose projection is the PSP screen itself (orthographic, 2/480 by -2/272, no perspective): effects placed in screen
// space, such as the shards of a Bravery Break around a Bravery number.
bool ge_screen_space_3d(const GeState& st) {
    const float* P = st.proj_matrix;
    return P[3] == 0.0f && P[7] == 0.0f && P[11] == 0.0f && std::fabs(P[15] - 1.0f) < 1e-5f
           && std::fabs(P[0] - 2.0f / 480.0f) < 1e-5f && std::fabs(P[5] + 2.0f / 272.0f) < 1e-5f;
}


// ---- GPU-path decode ----

bool ge_gpu_transform_ok(const GeState& state) {
    if (g_degenerate_fallback != nullptr) return false;
    // ultrawide HUD sides look at screen-space effects on the CPU (rare draws; textures with a content id: not the glow passes, which
    // read render targets)
    if (g_whud_npieces && ge_screen_space_3d(state) && state.texture_enable && ge_texture_id_at(state.tex_addr[0]) != 0) return false;
    return !ge_view_matrix_all_zero(state) && !ge_proj_matrix_degenerate(state);
}

template <typename T>
static inline T ld(const uint8_t* p) {
    T v;
    std::memcpy(&v, p, sizeof(T));
    return v;
}

static bool decode_vertices_gpu_uncached(uint8_t* rdram, const GeState& state, int count, GeGpuVertex* out);
int g_decode_level = -1;   // psp_simd level for the decode (-1 = psp_simd::level()); tests set it
static int decode_level_now() { return g_decode_level >= 0 ? g_decode_level : psp_simd::level(); }

// ---- SIMD fast path of the GPU-path decode (issue #159 follow-up). The hot formats (a 4-vertex quad of 16-bit positions, tex coords and
// 4444 colours; the same with 8-bit skinning weights; position-only; 8-bit positions) are decoded by a kernel specialised on the
// format, with the 8/16-bit -> float conversions done by SSE2 / NEON. Every conversion is the scalar one: int -> float is exact, and
// x / 128.0f, x / 32768.0f equal x * (1/128), x * (1/32768) (powers of two), so the output is bit for bit the reference loop's.
namespace {
#if defined(PSP_SIMD_X86)
inline void cvt_i16x3(const uint8_t* p, float k, float* o) {
    uint32_t lo; uint16_t hi; std::memcpy(&lo, p, 4); std::memcpy(&hi, p + 4, 2);
    const __m128i v = _mm_insert_epi16(_mm_cvtsi32_si128(int(lo)), hi, 2);
    const __m128 f = _mm_mul_ps(_mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(v, v), 16)), _mm_set1_ps(k));
    _mm_storel_pi(reinterpret_cast<__m64*>(o), f);
    o[2] = _mm_cvtss_f32(_mm_movehl_ps(f, f));
}
inline void cvt_i8x3(const uint8_t* p, float k, float* o) {
    o[0] = static_cast<int8_t>(p[0]) * k; o[1] = static_cast<int8_t>(p[1]) * k; o[2] = static_cast<int8_t>(p[2]) * k;
}
inline void cvt_u16x2(const uint8_t* p, float k, float* o) {
    uint32_t w; std::memcpy(&w, p, 4);
    const __m128i v = _mm_unpacklo_epi16(_mm_cvtsi32_si128(int(w)), _mm_setzero_si128());
    _mm_storel_pi(reinterpret_cast<__m64*>(o), _mm_mul_ps(_mm_cvtepi32_ps(v), _mm_set1_ps(k)));
}
inline void cvt_u8x2(const uint8_t* p, float k, float* o) {
    o[0] = float(p[0]) * k; o[1] = float(p[1]) * k;
}
inline void cvt_w8(const uint8_t* p, int wn, bool safe8, float* o) {   // wn (<= 8) 8-bit weights / 128, the rest 0; safe8: 8 bytes can be read at p
    __m128i v;
    if (safe8) {
        uint64_t w; std::memcpy(&w, p, 8);
        if (wn < 8) w &= (uint64_t(1) << (8 * wn)) - 1;
        v = _mm_cvtsi64_si128(int64_t(w));
    } else {
        uint64_t w = 0; std::memcpy(&w, p, size_t(wn));
        v = _mm_cvtsi64_si128(int64_t(w));
    }
    const __m128i z = _mm_setzero_si128(), w16 = _mm_unpacklo_epi8(v, z);
    const __m128 k = _mm_set1_ps(1.0f / 128.0f);
    _mm_storeu_ps(o, _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi16(w16, z)), k));
    _mm_storeu_ps(o + 4, _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpackhi_epi16(w16, z)), k));
}
#elif defined(PSP_SIMD_NEON)
// (the bytes go GPR -> vector with vcreate: a memcpy into a stack array and a vld1 from it is a store-forwarding stall on ARM cores,
// which made these kernels slower than the scalar loop)
inline void cvt_i16x3(const uint8_t* p, float k, float* o) {
    uint32_t lo; uint16_t hi; std::memcpy(&lo, p, 4); std::memcpy(&hi, p + 4, 2);
    const float32x4_t f = vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(vreinterpret_s16_u64(vcreate_u64(uint64_t(lo) | (uint64_t(hi) << 32))))), k);
    vst1_f32(o, vget_low_f32(f)); o[2] = vgetq_lane_f32(f, 2);
}
inline void cvt_i8x3(const uint8_t* p, float k, float* o) {
    o[0] = static_cast<int8_t>(p[0]) * k; o[1] = static_cast<int8_t>(p[1]) * k; o[2] = static_cast<int8_t>(p[2]) * k;
}
inline void cvt_u16x2(const uint8_t* p, float k, float* o) {
    uint32_t w; std::memcpy(&w, p, 4);
    const float32x4_t f = vmulq_n_f32(vcvtq_f32_u32(vmovl_u16(vreinterpret_u16_u64(vcreate_u64(w)))), k);
    vst1_f32(o, vget_low_f32(f));
}
inline void cvt_u8x2(const uint8_t* p, float k, float* o) { o[0] = float(p[0]) * k; o[1] = float(p[1]) * k; }
inline void cvt_w8(const uint8_t* p, int wn, bool safe8, float* o) {
    uint64_t w = 0;
    if (safe8) { std::memcpy(&w, p, 8); if (wn < 8) w &= (uint64_t(1) << (8 * wn)) - 1; }
    else for (int i = 0; i < wn; i++) w |= uint64_t(p[i]) << (8 * i);
    const uint16x8_t w16 = vmovl_u8(vreinterpret_u8_u64(vcreate_u64(w)));
    vst1q_f32(o, vmulq_n_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(w16))), 1.0f / 128.0f));
    vst1q_f32(o + 4, vmulq_n_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(w16))), 1.0f / 128.0f));
}
#else
inline void cvt_i16x3(const uint8_t* p, float k, float* o) { for (int i = 0; i < 3; i++) { int16_t v; std::memcpy(&v, p + 2 * i, 2); o[i] = v * k; } }
inline void cvt_i8x3(const uint8_t* p, float k, float* o) { for (int i = 0; i < 3; i++) o[i] = static_cast<int8_t>(p[i]) * k; }
inline void cvt_u16x2(const uint8_t* p, float k, float* o) { for (int i = 0; i < 2; i++) { uint16_t v; std::memcpy(&v, p + 2 * i, 2); o[i] = float(v) * k; } }
inline void cvt_u8x2(const uint8_t* p, float k, float* o) { o[0] = float(p[0]) * k; o[1] = float(p[1]) * k; }
inline void cvt_w8(const uint8_t* p, int wn, bool, float* o) { for (int i = 0; i < 8; i++) o[i] = i < wn ? p[i] * (1.0f / 128.0f) : 0.0f; }
#endif

// WT 0 / 1 (8-bit weights), TC 0 / 1 / 2, COL 0 / 6 (4444), NRM none, POS 1 / 2
template <int WT, int TC, int COL, int POS>
void decode_run(const uint8_t* vb, const uint32_t* idx, int count, int stride, int weight_off, int tc_off, int col_off, int pos_off, int wn,
                const uint8_t* def_col, GeGpuVertex* out) {
    const bool w8ok = weight_off + 8 <= stride;
    for (int i = 0; i < count; i++) {
        const uint8_t* p = vb + size_t(idx ? idx[size_t(i)] : uint32_t(i)) * size_t(stride);
        GeGpuVertex& v = out[i];
        if (WT == 1) cvt_w8(p + weight_off, wn, w8ok, v.weights);
        if (TC == 2) cvt_u16x2(p + tc_off, 1.0f / 32768.0f, v.uv);
        else if (TC == 1) cvt_u8x2(p + tc_off, 1.0f / 128.0f, v.uv);
        else { v.uv[0] = 0.0f; v.uv[1] = 0.0f; }
        if (COL == 6) {
            const uint16_t val = ld<uint16_t>(p + col_off);
            v.color[0] = uint8_t((val & 0xF) * 17); v.color[1] = uint8_t(((val >> 4) & 0xF) * 17);
            v.color[2] = uint8_t(((val >> 8) & 0xF) * 17); v.color[3] = uint8_t(((val >> 12) & 0xF) * 17);   // (n * 255) / 15 == n * 17
        } else std::memcpy(v.color, def_col, 4);
        v.normal[0] = 0.0f; v.normal[1] = 0.0f; v.normal[2] = 1.0f;
        if (POS == 2) cvt_i16x3(p + pos_off, 1.0f / 32768.0f, v.pos);
        else cvt_i8x3(p + pos_off, 1.0f / 128.0f, v.pos);
    }
}
}  // namespace

// ---- Decode cache --------------------------------------------------------------------------------------------------------
// Characters are skinned on the GPU, so the vertex data a model's draws read stays the same from frame to frame, and the
// decode above (3 index reads, 5 attribute conversions per vertex) was redone for every one of them every frame: on a
// phone the largest single item of a battle frame (13 % with a 40k-triangle mod body). Draws of kDecodeCacheMin+ vertices
// keep their decoded vertices, keyed by what the decode reads (addresses, count, vertex type, the material colour that
// colourless vertices take) and a hash of the source bytes, so any change to the indices or vertices decodes afresh.
// PSPRECOMP_DECODE_CACHE=0 turns it off.
namespace {
constexpr int kDecodeCacheMin = 512;
constexpr size_t kDecodeCacheBudget = size_t(64) << 20;   // bytes of decoded vertices; cleared when over
struct DecodeKey {
    uint32_t vaddr, iaddr, vtype, amb, alpha;
    int count;
    uint64_t h;
    bool operator==(const DecodeKey& o) const {
        return vaddr == o.vaddr && iaddr == o.iaddr && vtype == o.vtype && amb == o.amb && alpha == o.alpha && count == o.count && h == o.h;
    }
};
struct DecodeKeyHash {
    size_t operator()(const DecodeKey& k) const {
        uint64_t x = k.h ^ (uint64_t(k.vaddr) << 32) ^ k.iaddr ^ (uint64_t(k.vtype) << 17) ^ uint64_t(k.count) * 0x9E3779B97F4A7C15ull;
        return size_t(x ^ (x >> 31));
    }
};
struct DecodeEntry { std::vector<GeGpuVertex> v; uint64_t serial = 0; };
struct DecodeCache {
    std::mutex mu;
    std::unordered_map<DecodeKey, DecodeEntry, DecodeKeyHash> map;
    size_t bytes = 0;
    uint64_t hits = 0, misses = 0, serial = 0, generation = 1;
};
DecodeCache& decode_cache() { static DecodeCache c; return c; }
bool decode_cache_on() {
    static const bool on = [] { const char* e = std::getenv("PSPRECOMP_DECODE_CACHE"); return !(e && e[0] == '0'); }();
    return on;
}
inline uint64_t hash_bytes(const uint8_t* p, size_t n, uint64_t h) {
    size_t i = 0;
    // four independent lanes over 32-byte blocks (one serial chain was latency-bound: ~13 % of the RP6 render thread with two NT
    // fighters, ~12 MB of vertices hashed a frame), folded into h; then the tail as before
    if (n >= 64) {
        uint64_t l[4] = {h, h ^ 0x632BE59BD9B4E019ull, h ^ 0x9E3779B97F4A7C15ull, h ^ 0xC2B2AE3D27D4EB4Full};
        for (; i + 32 <= n; i += 32)
            for (int k = 0; k < 4; k++) { uint64_t w; std::memcpy(&w, p + i + 8 * k, 8); l[k] = (l[k] ^ w) * 0x9E3779B97F4A7C15ull; l[k] ^= l[k] >> 29; }
        for (int k = 0; k < 4; k++) { h = (h ^ l[k]) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    }
    for (; i + 8 <= n; i += 8) { uint64_t w; std::memcpy(&w, p + i, 8); h = (h ^ w) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    for (; i < n; i++) { h = (h ^ p[i]) * 0x100000001B3ull; }
    return h;
}
}  // namespace

// The cache entry for this draw (decoded and stored on a miss), nullptr when the draw is not cached. Holds c.mu while it
// works; the returned pointer is valid until the next call (an insert may clear the map).
static const DecodeEntry* decode_cache_entry(uint8_t* rdram, const GeState& state, int count) {
    if (count < kDecodeCacheMin || !decode_cache_on()) return nullptr;
    const uint32_t vtype = state.vertex_type;
    const int stride = vtx_layout(vtype).stride;
    const int idx_type = ge_vtype_idx(vtype);
    if (stride <= 0) return nullptr;
    auto in_ram = [](uint32_t addr, uint64_t bytes) { return addr >= 0x00010000U && (uint64_t)(psp_off(addr)) + bytes <= PSP_MEM_SIZE; };
    uint64_t h = 0xCBF29CE484222325ull;
    uint32_t nverts = (uint32_t)count;
    if (idx_type != GE_VTYPE_IDX_NONE) {
        const uint32_t isz = idx_type == GE_VTYPE_IDX_8BIT ? 1u : idx_type == GE_VTYPE_IDX_16BIT ? 2u : 4u;
        if (!in_ram(state.index_addr, (uint64_t)count * isz)) return nullptr;
        const uint8_t* ip = rdram + psp_off(state.index_addr);
        h = hash_bytes(ip, (size_t)count * isz, h);
        uint32_t mx = 0;
        if (isz == 2) { for (int i = 0; i < count; i++) { uint16_t v; std::memcpy(&v, ip + i * 2, 2); mx = std::max<uint32_t>(mx, v); } }
        else if (isz == 1) { for (int i = 0; i < count; i++) mx = std::max<uint32_t>(mx, ip[i]); }
        else { for (int i = 0; i < count; i++) { uint32_t v; std::memcpy(&v, ip + i * 4, 4); mx = std::max(mx, v); } }
        nverts = mx + 1;
    }
    if (!in_ram(state.vertex_addr, (uint64_t)nverts * stride)) return nullptr;
    h = hash_bytes(rdram + psp_off(state.vertex_addr), (size_t)nverts * stride, h);
    const DecodeKey key{state.vertex_addr, idx_type != GE_VTYPE_IDX_NONE ? state.index_addr : 0u, vtype,
                        state.material_ambient, state.material_alpha, count, h};
    DecodeCache& c = decode_cache();
    auto report = [&] {
        if (((c.hits + c.misses) & 0xFFF) == 0)
            std::fprintf(stderr, "[DECODE_CACHE] %llu hits, %llu misses, %zu entries, %.1f MB\n", (unsigned long long)c.hits,
                         (unsigned long long)c.misses, c.map.size(), c.bytes / 1048576.0);
    };
    auto it = c.map.find(key);
    if (it != c.map.end()) { c.hits++; report(); return &it->second; }
    DecodeEntry e;
    e.v.resize((size_t)count);
    if (!decode_vertices_gpu_uncached(rdram, state, count, e.v.data())) return nullptr;
    c.misses++; report();
    const size_t b = (size_t)count * sizeof(GeGpuVertex);
    if (c.bytes + b > kDecodeCacheBudget) { c.map.clear(); c.bytes = 0; c.generation++; }
    e.serial = ++c.serial;
    c.bytes += b;
    return &c.map.emplace(key, std::move(e)).first->second;
}

bool ge_decode_vertices_gpu(
    uint8_t* rdram, const GeState& state, int count, GeGpuVertex* out
) {
    psp_spike::Scope pf_spk_(psp_spike::P_VTX);
    if (count >= kDecodeCacheMin && decode_cache_on()) {
        DecodeCache& c = decode_cache();
        std::lock_guard<std::mutex> lk(c.mu);
        if (const DecodeEntry* e = decode_cache_entry(rdram, state, count)) {
            std::memcpy(out, e->v.data(), (size_t)count * sizeof(GeGpuVertex));
            return true;
        }
    }
    return decode_vertices_gpu_uncached(rdram, state, count, out);
}

const GeGpuVertex* ge_decode_vertices_gpu_cached(uint8_t* rdram, const GeState& state, int count, uint64_t* id) {
    if (count < kDecodeCacheMin || !decode_cache_on()) return nullptr;
    DecodeCache& c = decode_cache();
    std::lock_guard<std::mutex> lk(c.mu);
    const DecodeEntry* e = decode_cache_entry(rdram, state, count);
    if (!e) return nullptr;
    *id = e->serial;
    return e->v.data();
}

uint64_t ge_decode_cache_generation() {
    DecodeCache& c = decode_cache();
    std::lock_guard<std::mutex> lk(c.mu);
    return c.generation;
}

static bool decode_vertices_gpu_uncached(
    uint8_t* rdram, const GeState& state, int count, GeGpuVertex* out
) {
    const uint32_t vtype = state.vertex_type;
    static thread_local uint32_t memo_vt = ~0u; static thread_local VtxLayout memo_L;   // the same few formats come back draw after draw
    if (memo_vt != vtype) { memo_L = vtx_layout(vtype); memo_vt = vtype; }
    const VtxLayout L = memo_L;
    const int stride = L.stride;
    if (stride <= 0 || count <= 0) return false;
    const int tc_type = ge_vtype_tc(vtype);
    const int col_type = ge_vtype_col(vtype);
    const int nrm_type = ge_vtype_nrm(vtype);
    const int pos_type = ge_vtype_pos(vtype);
    const int idx_type = ge_vtype_idx(vtype);

    auto range_ok = [](uint32_t addr, uint64_t bytes) {
        if (addr < 0x00010000U) return false;
        return (uint64_t)(psp_off(addr)) + bytes <= PSP_MEM_SIZE;
    };

    // Indices.
    static thread_local std::vector<uint32_t> indices;
    uint32_t max_idx = static_cast<uint32_t>(count - 1);
    if (idx_type != GE_VTYPE_IDX_NONE) {
        const uint32_t isz = idx_type == GE_VTYPE_IDX_8BIT ? 1u
                           : idx_type == GE_VTYPE_IDX_16BIT ? 2u : 4u;
        if (!range_ok(state.index_addr, (uint64_t)count * isz)) return false;
        const uint8_t* ip = rdram + psp_off(state.index_addr);
        indices.resize(count);
        max_idx = 0;
        for (int i = 0; i < count; i++) {
            uint32_t v = isz == 1 ? ip[i] : isz == 2 ? ld<uint16_t>(ip + i * 2)
                                                     : ld<uint32_t>(ip + i * 4);
            indices[i] = v;
            if (v > max_idx) max_idx = v;
        }
    }
    if (!range_ok(state.vertex_addr, (uint64_t)(max_idx + 1) * stride)) return false;
    const uint8_t* vb = rdram + psp_off(state.vertex_addr);

    const int wn = std::min(L.wcount, 8);
    const bool skinned = L.wt != 0;

    // Constant colour for colourless vertices: material ambient + alpha.
    uint8_t def_col[4] = {
        static_cast<uint8_t>(state.material_ambient & 0xFF),
        static_cast<uint8_t>((state.material_ambient >> 8) & 0xFF),
        static_cast<uint8_t>((state.material_ambient >> 16) & 0xFF),
        static_cast<uint8_t>(state.material_alpha & 0xFF)};

    static thread_local bool in_verify = false;
    if (!in_verify && g_decode_level < 0 && psp_simd::level() > 0 && psp_simd::verify_on()) {   // live check: the fast path against the reference loop on this very draw
        static thread_local std::vector<GeGpuVertex> ref;
        ref.resize(size_t(count));
        in_verify = true;
        g_decode_level = 0;
        const bool ok = decode_vertices_gpu_uncached(rdram, state, count, ref.data());
        g_decode_level = -1;
        const bool ok2 = decode_vertices_gpu_uncached(rdram, state, count, out);
        in_verify = false;
        if (ok && ok2) {   // (weights are only written for skinned formats: the rest is whatever the buffer held)
            const size_t cmp = ge_vtype_weight(state.vertex_type) ? sizeof(GeGpuVertex) : offsetof(GeGpuVertex, weights);
            bool same = true;
            for (int i = 0; i < count && same; i++) same = !std::memcmp(&ref[size_t(i)], &out[i], cmp);
            psp_simd::verify_note("decode", same);
        }
        return ok2;
    }
    if (decode_level_now() > 0) {
        const uint32_t* ix = idx_type != GE_VTYPE_IDX_NONE ? indices.data() : nullptr;
        const int wn1 = std::max(1, wn);
#define PSP_DEC(WT, TC, COL, POS) decode_run<WT, TC, COL, POS>(vb, ix, count, stride, L.weight_off, L.tc_off, L.col_off, L.pos_off, wn1, def_col, out); return true;
        switch (vtype & 0x7FFu) {   // tc | col | nrm | pos | weight type: the hot formats
        case 0x11A: PSP_DEC(0, 2, 6, 2)
        case 0x31A: PSP_DEC(1, 2, 6, 2)
        case 0x100: PSP_DEC(0, 0, 0, 2)
        case 0x099: PSP_DEC(0, 1, 6, 1)
        default: break;
        }
#undef PSP_DEC
    }
    for (int i = 0; i < count; i++) {
        const uint32_t vidx = (idx_type != GE_VTYPE_IDX_NONE) ? indices[i]
                                                              : static_cast<uint32_t>(i);
        const uint8_t* p = vb + (size_t)vidx * stride;
        GeGpuVertex& v = out[i];

        if (skinned) {
            const uint8_t* wp = p + L.weight_off;
            if (L.wt == 1) {
                for (int k = 0; k < wn; k++) v.weights[k] = wp[k] / 128.0f;
            } else if (L.wt == 2) {
                for (int k = 0; k < wn; k++) v.weights[k] = ld<uint16_t>(wp + k * 2) / 32768.0f;
            } else {
                for (int k = 0; k < wn; k++) v.weights[k] = ld<float>(wp + k * 4);
            }
            for (int k = wn; k < 8; k++) v.weights[k] = 0.0f;
        }

        if (tc_type == GE_VTYPE_TC_8BIT) {
            v.uv[0] = static_cast<float>(p[L.tc_off]) / 128.0f;
            v.uv[1] = static_cast<float>(p[L.tc_off + 1]) / 128.0f;
        } else if (tc_type == GE_VTYPE_TC_16BIT) {
            v.uv[0] = static_cast<float>(ld<uint16_t>(p + L.tc_off)) / 32768.0f;
            v.uv[1] = static_cast<float>(ld<uint16_t>(p + L.tc_off + 2)) / 32768.0f;
        } else if (tc_type == GE_VTYPE_TC_FLOAT) {
            v.uv[0] = ld<float>(p + L.tc_off);
            v.uv[1] = ld<float>(p + L.tc_off + 4);
        } else {
            v.uv[0] = 0.0f;
            v.uv[1] = 0.0f;
        }

        if (col_type == GE_VTYPE_COL_565) {
            const uint16_t val = ld<uint16_t>(p + L.col_off);
            v.color[0] = static_cast<uint8_t>(((val & 0x1F) * 255) / 31);
            v.color[1] = static_cast<uint8_t>((((val >> 5) & 0x3F) * 255) / 63);
            v.color[2] = static_cast<uint8_t>((((val >> 11) & 0x1F) * 255) / 31);
            v.color[3] = 255;
        } else if (col_type == GE_VTYPE_COL_5551) {
            const uint16_t val = ld<uint16_t>(p + L.col_off);
            v.color[0] = static_cast<uint8_t>(((val & 0x1F) * 255) / 31);
            v.color[1] = static_cast<uint8_t>((((val >> 5) & 0x1F) * 255) / 31);
            v.color[2] = static_cast<uint8_t>((((val >> 10) & 0x1F) * 255) / 31);
            v.color[3] = (val & 0x8000) ? 255 : 0;
        } else if (col_type == GE_VTYPE_COL_4444) {
            const uint16_t val = ld<uint16_t>(p + L.col_off);
            v.color[0] = static_cast<uint8_t>(((val & 0xF) * 255) / 15);
            v.color[1] = static_cast<uint8_t>((((val >> 4) & 0xF) * 255) / 15);
            v.color[2] = static_cast<uint8_t>((((val >> 8) & 0xF) * 255) / 15);
            v.color[3] = static_cast<uint8_t>((((val >> 12) & 0xF) * 255) / 15);
        } else if (col_type == GE_VTYPE_COL_8888) {
            std::memcpy(v.color, p + L.col_off, 4);
        } else {
            std::memcpy(v.color, def_col, 4);
        }

        if (nrm_type == GE_VTYPE_NRM_8BIT) {
            v.normal[0] = static_cast<int8_t>(p[L.nrm_off]) / 127.0f;
            v.normal[1] = static_cast<int8_t>(p[L.nrm_off + 1]) / 127.0f;
            v.normal[2] = static_cast<int8_t>(p[L.nrm_off + 2]) / 127.0f;
        } else if (nrm_type == GE_VTYPE_NRM_16BIT) {
            v.normal[0] = ld<int16_t>(p + L.nrm_off) / 32767.0f;
            v.normal[1] = ld<int16_t>(p + L.nrm_off + 2) / 32767.0f;
            v.normal[2] = ld<int16_t>(p + L.nrm_off + 4) / 32767.0f;
        } else if (nrm_type == GE_VTYPE_NRM_FLOAT) {
            v.normal[0] = ld<float>(p + L.nrm_off);
            v.normal[1] = ld<float>(p + L.nrm_off + 4);
            v.normal[2] = ld<float>(p + L.nrm_off + 8);
        } else {
            v.normal[0] = 0.0f;
            v.normal[1] = 0.0f;
            v.normal[2] = 1.0f;
        }

        if (pos_type == GE_VTYPE_POS_8BIT) {
            const float k = 1.0f / 128.0f;
            v.pos[0] = static_cast<int8_t>(p[L.pos_off]) * k;
            v.pos[1] = static_cast<int8_t>(p[L.pos_off + 1]) * k;
            v.pos[2] = static_cast<int8_t>(p[L.pos_off + 2]) * k;
        } else if (pos_type == GE_VTYPE_POS_16BIT) {
            const float k = 1.0f / 32768.0f;
            v.pos[0] = ld<int16_t>(p + L.pos_off) * k;
            v.pos[1] = ld<int16_t>(p + L.pos_off + 2) * k;
            v.pos[2] = ld<int16_t>(p + L.pos_off + 4) * k;
        } else if (pos_type == GE_VTYPE_POS_FLOAT) {
            v.pos[0] = ld<float>(p + L.pos_off);
            v.pos[1] = ld<float>(p + L.pos_off + 4);
            v.pos[2] = ld<float>(p + L.pos_off + 8);
        } else {
            v.pos[0] = v.pos[1] = v.pos[2] = 0.0f;
        }
    }
    return true;
}

// ---- Spline patches ----

namespace {

// Knot vector k[0 .. n+3] of a cubic B-spline with n control points: uniform (i - 3), each "open" end clamped.
void spline_knots(int n, int type, float* k) {
    for (int i = 0; i < n + 4; i++) k[i] = static_cast<float>(i - 3);
    if (type & 1) k[0] = k[1] = k[2] = 0.0f;
    if (type & 2) k[n + 1] = k[n + 2] = k[n + 3] = static_cast<float>(n - 3);
}

// The four non-zero basis functions at t in [0, n-3] (The NURBS Book A2.1 / A2.2). Returns the index of the
// control point N[0] weighs.
int spline_basis(int n, const float* k, float t, float N[4]) {
    int s = n - 1;                                   // t at the end belongs to the last span
    for (int i = 3; i < n; i++)
        if (t >= k[i] && t < k[i + 1]) { s = i; break; }
    float left[4] = {}, right[4] = {};
    N[0] = 1.0f;
    for (int j = 1; j <= 3; j++) {
        left[j] = t - k[s + 1 - j];
        right[j] = k[s + j] - t;
        float saved = 0.0f;
        for (int r = 0; r < j; r++) {
            const float d = right[r + 1] + left[j - r];
            const float tmp = d != 0.0f ? N[r] / d : 0.0f;
            N[r] = saved + right[r + 1] * tmp;
            saved = left[j - r] * tmp;
        }
        N[j] = saved;
    }
    return s - 3;
}

}  // namespace

bool ge_spline_tessellate(const std::vector<DecodedVertex>& cps, int ucount, int vcount, int utype, int vtype,
                          int udiv, int vdiv, std::vector<DecodedVertex>& out, int* nu, int* nv) {
    if (ucount < 4 || vcount < 4 || ucount > 255 || vcount > 255 || udiv < 1 || vdiv < 1) return false;
    if (cps.size() < static_cast<size_t>(ucount) * static_cast<size_t>(vcount)) return false;
    const int NU = (ucount - 3) * udiv + 1, NV = (vcount - 3) * vdiv + 1;
    float ku[260], kv[260];
    spline_knots(ucount, utype, ku);
    spline_knots(vcount, vtype, kv);
    std::vector<float> wu(4 * NU), wv(4 * NV);
    std::vector<int> fu(NU), fv(NV);
    for (int i = 0; i < NU; i++) fu[i] = spline_basis(ucount, ku, static_cast<float>(i) / udiv, &wu[4 * i]);
    for (int i = 0; i < NV; i++) fv[i] = spline_basis(vcount, kv, static_cast<float>(i) / vdiv, &wv[4 * i]);
    const DecodedVertex& c0 = cps[0];
    out.resize(static_cast<size_t>(NU) * NV);
    for (int iv = 0; iv < NV; iv++)
        for (int iu = 0; iu < NU; iu++) {
            float p[3] = {}, uv[2] = {}, col[4] = {}, nrm[3] = {};
            for (int a = 0; a < 4; a++)
                for (int b = 0; b < 4; b++) {
                    const float w = wv[4 * iv + a] * wu[4 * iu + b];
                    if (w == 0.0f) continue;
                    const DecodedVertex& c = cps[static_cast<size_t>(fv[iv] + a) * ucount + (fu[iu] + b)];
                    for (int e = 0; e < 3; e++) { p[e] += w * c.pos[e]; nrm[e] += w * c.normal[e]; }
                    uv[0] += w * c.uv[0]; uv[1] += w * c.uv[1];
                    for (int e = 0; e < 4; e++) col[e] += w * c.color[e];
                }
            DecodedVertex& o = out[static_cast<size_t>(iv) * NU + iu];
            o = c0;
            for (int e = 0; e < 3; e++) o.pos[e] = p[e];
            o.w = 1.0f;
            o.uv[0] = uv[0]; o.uv[1] = uv[1];
            for (int e = 0; e < 4; e++) {
                const float v = col[e] + 0.5f;
                o.color[e] = static_cast<uint8_t>(v <= 0.0f ? 0.0f : v >= 255.0f ? 255.0f : v);
            }
            const float nl = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
            for (int e = 0; e < 3; e++) o.normal[e] = nl > 0.0f ? nrm[e] / nl : c0.normal[e];
        }
    *nu = NU;
    *nv = NV;
    return true;
}
