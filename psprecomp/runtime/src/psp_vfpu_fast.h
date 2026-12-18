// Fast paths for the hottest VFPU entry points (issue #159, Steam Deck).
//
// Every vfpu_* op the recompiled code calls normally builds a PSP opcode word and runs PPSSPP's interpreter
// function (see psp_vfpu_ops.cpp). That interpreter handles the S/T/D prefixes generically: per-lane decode of the
// prefix words, RetainInvalidSwizzleST, EatPrefixes, a switch over the vector size in ReadVector/WriteVector, ... In
// the game's code nearly every op runs with NO prefix pending (S == T == 0xE4, D == 0), and in that state all of that
// machinery is the identity. These functions handle exactly that state and return false for everything else
// (the caller then runs the interpreter, unchanged). Results, register state and prefix state are bit-identical to
// the interpreter's; tests/vfpu_fast/ proves it differentially.
//
// With no prefix pending the interpreter's EatPrefixes leaves the control registers as they were (0xE4/0xE4/0), so
// the fast paths touch nothing but the destination registers (and CC for vcmp).
//
// The functions take raw register-file pointers (float vfpu[128], u32 ctrl[16], rdram) so they do not need the
// recomp_context definition.
#pragma once
#include <cstdint>
#include "psp_memory.h"
#include <cstring>

#include "Core/Config.h"
#include "Core/MIPS/MIPS.h"
#include "Common/Math/math_util.h"
#include "Core/MIPS/MIPSVFPUUtils.h"
#include "psp_vfpu_fop.h"  // operand order pinned, the same helpers the interpreter uses

namespace vfpu_fast {

// vfpu index (mtx*16 + col*4 + row) of lane i of an n-lane vector register encoding, as ReadVector/WriteVector
// compute it (n == 1: voffset[reg]).
struct VecIdxTab {
    uint8_t v[5][128][4];
    constexpr VecIdxTab() : v{} {
        for (int n = 1; n <= 4; n++)
            for (int reg = 0; reg < 128; reg++) {
                const int mtx = (reg >> 2) & 7, col = reg & 3, transpose = (reg >> 5) & 1;
                if (n == 1) {
                    v[1][reg][0] = (uint8_t)(mtx * 16 + col * 4 + ((reg >> 5) & 3));
                    continue;
                }
                const int row = n == 3 ? (reg >> 6) & 1 : (reg >> 5) & 2;
                for (int i = 0; i < n; i++)
                    v[n][reg][i] = (uint8_t)(transpose ? mtx * 16 + col + ((row + i) & 3) * 4
                                                       : mtx * 16 + col * 4 + ((row + i) & 3));
            }
    }
};
inline constexpr VecIdxTab kIdx{};

inline bool clean(const uint32_t* c) {
    return (c[VFPU_CTRL_SPREFIX] == 0xE4u) & (c[VFPU_CTRL_TPREFIX] == 0xE4u) & (c[VFPU_CTRL_DPREFIX] == 0u);
}

inline void rd(float* out, const float* v, int n, int reg) {
    if (n == 4 && !(reg & 0x60)) {  // column form, rows 0..3: contiguous
        std::memcpy(out, v + (reg & 0x1C) * 4 + (reg & 3) * 4, 16);
        return;
    }
    const uint8_t* ix = kIdx.v[n][reg];
    for (int i = 0; i < n; i++) out[i] = v[ix[i]];
}
inline void wr(float* v, const float* in, int n, int reg) {
    if (n == 4 && !(reg & 0x60)) {
        std::memcpy(v + (reg & 0x1C) * 4 + (reg & 3) * 4, in, 16);
        return;
    }
    const uint8_t* ix = kIdx.v[n][reg];
    for (int i = 0; i < n; i++) v[ix[i]] = in[i];
}
inline float& one(float* v, int reg) { return v[kIdx.v[1][reg][0]]; }

inline bool args_ok(int a, int b, int c) { return ((a | b | c) & ~0x7F) == 0; }

// S/T prefix pending (possibly), no D prefix: apply_st applies a prefix word to r[0..n) exactly like the interpreter's
// ApplyPrefixST, but only when every non-constant lane names a lane < lim. An out-of-range swizzle makes the
// interpreter substitute "invalid" (and RetainInvalidSwizzleST zero the result); those cases stay in the interpreter.
inline bool apply_st(float* r, uint32_t p, int n, int lim) {
    if (p == 0xE4u) return true;
    float o[4];
    for (int i = 0; i < n; i++) o[i] = r[i];
    uint32_t out[4];
    for (int i = 0; i < n; i++) {
        const int rn = VFPUPrefixSwizzle(p, i);
        uint32_t b;
        if (VFPUPrefixIsConstant(p, i)) {
            std::memcpy(&b, &vfpuPrefixConstants[rn + (VFPUPrefixAbs(p, i) << 2)], 4);
        } else {
            if (rn >= lim) return false;
            std::memcpy(&b, &o[rn], 4);
            if (VFPUPrefixAbs(p, i)) b &= 0x7FFFFFFFu;
        }
        if (VFPUPrefixNegate(p, i)) b ^= 0x80000000u;
        out[i] = b;
    }
    std::memcpy(r, out, n * 4);
    return true;
}
// Reads S and T with their prefixes. False (nothing modified) = leave it to the interpreter. On true the caller must
// finish with eat(c), as the interpreter's EatPrefixes does.
// pn = lanes the prefix is applied over (the vector size, or 4 for vdot whose s/t arrays are zero-padded).
inline bool read_st(const uint32_t* c, const float* v, float* s, float* t, int n, int pn, int vs, int vt) {
    if (c[VFPU_CTRL_DPREFIX] != 0u) return false;
    rd(s, v, n, vs);
    rd(t, v, n, vt);
    return apply_st(s, c[VFPU_CTRL_SPREFIX], pn, pn) && apply_st(t, c[VFPU_CTRL_TPREFIX], pn, pn);
}
inline void eat(uint32_t* c) { c[VFPU_CTRL_SPREFIX] = 0xE4u; c[VFPU_CTRL_TPREFIX] = 0xE4u; c[VFPU_CTRL_DPREFIX] = 0u; }

// ---- memory (no prefix dependence: lv.q writes all lanes whatever D says and leaves D alone)
inline bool lv_s(float* v, uint8_t* rdram, int32_t rsval, uint8_t vt, int16_t offset) {
    const uint32_t addr = (uint32_t)rsval + (uint32_t)(int32_t)(int16_t)(offset & 0xFFFC);
    if (addr & 3) return false;
    std::memcpy(&one(v, vt & 0x7F), rdram + psp_off(addr), 4);
    return true;
}
inline bool sv_s(float* v, uint8_t* rdram, int32_t rsval, uint8_t vt, int16_t offset) {
    const uint32_t addr = (uint32_t)rsval + (uint32_t)(int32_t)(int16_t)(offset & 0xFFFC);
    if (addr & 3) return false;
    std::memcpy(rdram + psp_off(addr), &one(v, vt & 0x7F), 4);
    return true;
}
inline bool lv_q(float* v, uint8_t* rdram, int32_t rsval, uint8_t vt, int16_t offset) {
    const uint32_t addr = (uint32_t)rsval + (uint32_t)(int32_t)(int16_t)(offset & 0xFFFC);
    if (addr & 0xF) return false;
    float t[4];
    std::memcpy(t, rdram + psp_off(addr), 16);
    wr(v, t, 4, vt & 0x3F);
    return true;
}
inline bool sv_q(float* v, uint8_t* rdram, int32_t rsval, uint8_t vt, int16_t offset) {
    const uint32_t addr = (uint32_t)rsval + (uint32_t)(int32_t)(int16_t)(offset & 0xFFFC);
    if (addr & 0xF) return false;
    float t[4];
    rd(t, v, 4, vt & 0x3F);
    std::memcpy(rdram + psp_off(addr), t, 16);
    return true;
}

// ---- control moves
inline void mtv(float* v, int32_t rtval, uint8_t vd, bool& handled) {
    handled = true;
    std::memcpy(&one(v, vd & 0x7F), &rtval, 4);
}

// ---- vadd / vsub / vmul. kind: 0 add, 1 sub, 8 mul
// Which operand's payload wins when both are NaN depends on operand order: fadd/fmul pin it (psp_vfpu_fop.h).
using psp_fop::fadd;
using psp_fop::fmul;

template <int KIND>
inline bool vecdo3(float* v, uint32_t* c, uint8_t vd, uint8_t vs, uint8_t vt, int n) {
    if (!args_ok(vd, vs, vt)) return false;
    float s[4], t[4], d[4];
    if (!read_st(c, v, s, t, n, n, vs, vt)) return false;
    eat(c);
    for (int i = 0; i < n; i++) d[i] = KIND == 0 ? fadd(s[i], t[i]) : KIND == 1 ? s[i] - t[i] : fmul(s[i], t[i]);
    wr(v, d, n, vd);
    return true;
}

inline bool vdot(float* v, uint32_t* c, uint8_t vd, uint8_t vs, uint8_t vt, int n) {
    if (!args_ok(vd, vs, vt) || !g_Config.bAccurateVdot) return false;
    float s[4]{}, t[4]{};
    if (!read_st(c, v, s, t, n, 4, vs, vt)) return false;
    eat(c);
    union { float f; uint32_t u; } d;
    d.f = vfpu_dot(s, t);
    if (my_isnan(d.f)) d.u = 0x7f800001;
    else if ((d.u & 0x7F800000) == 0) d.u &= 0xFF800000;
    one(v, vd) = d.f;
    return true;
}

inline bool vscl(float* v, const uint32_t* c, uint8_t vd, uint8_t vs, uint8_t vt, int n) {
    if (!clean(c) || !args_ok(vd, vs, vt)) return false;
    float s[4], d[4];
    rd(s, v, n, vs);
    const float k = one(v, vt);
    for (int i = 0; i < n; i++) d[i] = fmul(s[i], k);
    wr(v, d, n, vd);
    return true;
}

inline bool vcmp(float* v, uint32_t* c, uint8_t vs, uint8_t vt, uint8_t cond, int n) {
    if (!args_ok(0, vs, vt)) return false;
    cond &= 0xF;
    float s[4], t[4];
    if (!read_st(c, v, s, t, n, n, vs, vt)) return false;
    eat(c);
    int cc = 0, or_val = 0, and_val = 1;
    int affected_bits = (1 << 4) | (1 << 5);
    for (int i = 0; i < n; i++) {
        int r;
        switch (cond) {
        case VC_FL: r = 0; break;
        case VC_EQ: r = s[i] == t[i]; break;
        case VC_LT: r = s[i] < t[i]; break;
        case VC_LE: r = s[i] <= t[i]; break;
        case VC_TR: r = 1; break;
        case VC_NE: r = s[i] != t[i]; break;
        case VC_GE: r = s[i] >= t[i]; break;
        case VC_GT: r = s[i] > t[i]; break;
        case VC_EZ: r = s[i] == 0.0f || s[i] == -0.0f; break;
        case VC_EN: r = my_isnan(s[i]); break;
        case VC_EI: r = my_isinf(s[i]); break;
        case VC_ES: r = my_isnanorinf(s[i]); break;
        case VC_NZ: r = s[i] != 0; break;
        case VC_NN: r = !my_isnan(s[i]); break;
        case VC_NI: r = !my_isinf(s[i]); break;
        default: r = !(my_isnanorinf(s[i])); break;  // VC_NS
        }
        cc |= (r << i);
        or_val |= r;
        and_val &= r;
        affected_bits |= 1 << i;
    }
    c[VFPU_CTRL_CC] = (c[VFPU_CTRL_CC] & ~affected_bits) | ((cc | (or_val << 4) | (and_val << 5)) & affected_bits);
    return true;
}

inline bool vcmov(float* v, const uint32_t* c, uint8_t vd, uint8_t vs, uint8_t cc, int n) {
    if (!clean(c) || !args_ok(vd, vs, 0)) return false;
    const int tf = (cc >> 3) & 1, imm3 = cc & 7;
    float s[4], d[4];
    rd(s, v, n, vs);
    rd(d, v, n, vd);
    const int CC = (int)c[VFPU_CTRL_CC];
    if (imm3 == 6) {
        for (int i = 0; i < n; i++)
            if (((CC >> i) & 1) == !tf) d[i] = s[i];
    } else if (((CC >> imm3) & 1) == !tf) {
        for (int i = 0; i < n; i++) d[i] = s[i];
    }
    wr(v, d, n, vd);
    return true;
}

// ---- unary. sub: 0 vmov, 1 vabs, 2 vneg, 16 vrcp, 17 vrsq, 22 vsqrt
template <int SUB>
inline bool vv2(float* v, const uint32_t* c, uint8_t vd, uint8_t vs, int n) {
    if (!clean(c) || !args_ok(vd, vs, 0)) return false;
    float s[4], d[4];
    rd(s, v, n, vs);
    for (int i = 0; i < n; i++) {
        if (SUB == 0) d[i] = s[i];
        else if (SUB == 1 || SUB == 2) {
            uint32_t u;
            std::memcpy(&u, &s[i], 4);
            u = SUB == 1 ? (u & 0x7FFFFFFFu) : (u ^ 0x80000000u);
            std::memcpy(&d[i], &u, 4);
        } else if (SUB == 16) d[i] = vfpu_rcp(s[i]);
        else if (SUB == 17) d[i] = vfpu_rsqrt(s[i]);
        else d[i] = vfpu_sqrt(s[i]);
    }
    wr(v, d, n, vd);
    return true;
}

inline bool vzero_one(float* v, const uint32_t* c, uint8_t vd, int n, float k) {
    if (!clean(c) || !args_ok(vd, 0, 0)) return false;
    float d[4] = {k, k, k, k};
    wr(v, d, n, vd);
    return true;
}

inline bool vidt(float* v, const uint32_t* c, uint8_t vd, int n) {
    if (!clean(c) || !args_ok(vd, 0, 0)) return false;
    const int offmask = n == 4 || n == 3 ? 3 : 1;
    const int off = vd & offmask;
    float d[4];
    for (int i = 0; i < 4; i++) d[i] = off == (i & offmask) ? 1.0f : 0.0f;
    wr(v, d, n, vd);
    return true;
}

// vtfm4 (4x4 matrix times a 4-vector). Only the 4-wide form; the narrower ones have T-prefix constant wiring.
inline bool vtfm4(float* v, const uint32_t* c, uint8_t vd, uint8_t vs, uint8_t vt) {
    if (!clean(c) || !args_ok(vd, vs, vt) || !g_Config.bAccurateVdot) return false;
    float s[16], t[4];
    {
        MIPSState tmp;
        tmp.v = v;
        ReadMatrix(&tmp, s, M_4x4, vs);
    }
    rd(t, v, 4, vt);
    union { float f[4]; uint32_t u[4]; } d;
    for (int i = 0; i < 4; i++) {
        d.f[i] = vfpu_dot(&s[i * 4], t);
        if (my_isnan(d.f[i])) d.u[i] = 0x7f800001;
        else if ((d.u[i] & 0x7F800000) == 0) d.u[i] &= 0xFF800000;
    }
    wr(v, d.f, 4, vd);
    return true;
}

}  // namespace vfpu_fast
