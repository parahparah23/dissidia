// Retail-mode VFPU arithmetic, cross-architecture: runs vfpu_* as PPSSPP-compatible mode does over seeded random states
// and prints one hash per op; hashes must match on x86-64 and aarch64 (tests/vfpu_retail/run.sh). NaNs are
// canonicalised unless RAWNAN=1. On x86 with SSE4.1 it also checks against PPSSPP JIT's SSE instructions.
//
// Usage: test_vfpu_retail [iters_per_op] [seed] [--nomodel]
#define PSP_VFPU_CTRL_FROM_PPSSPP 1
#include "psp_vfpu.h"
#include "recomp.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/InterpreterVFPU.h"
#include "Core/MemMap.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>
#include <functional>
#if defined(__x86_64__)
#include <immintrin.h>
#endif

void psp_dump_func_ring(const char*) {}
bool psp_vfpu_set_accurate_dot(bool on);
bool psp_vfpu_set_dot_pairwise(bool on);
bool psp_vfpu_set_ppsspp_jit(bool on);

static std::mt19937_64 rng;
static uint32_t rnd() { return (uint32_t)rng(); }
static uint32_t rand_float_bits() {
    switch (rnd() % 14) {
    case 0: return 0; case 1: return 0x80000000u; case 2: return 0x7F800000u; case 3: return 0xFF800000u;
    case 4: return rnd() & 0x007FFFFFu; case 5: return 0x80000000u | (rnd() & 0x007FFFFFu);          // denormals (FTZ / DAZ matter)
    case 6: return (rnd() % 24u) << 23 | (rnd() & 0x7FFFFFu);                                         // tiny: products underflow
    case 7: { const float c[] = {1.f, -1.f, 0.5f, 2.f, 3.f, 0.25f}; float f = c[rnd() % 6]; uint32_t u; memcpy(&u, &f, 4); return u; }
    case 8: { float f = (float)(int)(rnd() % 2000 - 1000) / 64.f; uint32_t u; memcpy(&u, &f, 4); return u; }
    case 9: { uint32_t e = 110 + rnd() % 36; return ((rnd() & 1) << 31) | (e << 23) | (rnd() & 0x7FFFFFu); }   // game-like magnitudes
    case 10: { uint32_t e = 120 + rnd() % 14; return ((rnd() & 1) << 31) | (e << 23) | (rnd() & 0x7FFFFFu); }
    case 11: { uint32_t e = 126 + rnd() % 4; return ((rnd() & 1) << 31) | (e << 23) | (rnd() & 0x7FFFFFu); }
    default: return rnd();
    }
}
static bool is_nan_bits(uint32_t u) { return (u & 0x7F800000u) == 0x7F800000u && (u & 0x007FFFFFu); }

constexpr size_t kMem = 1 << 12;
struct State { recomp_context ctx; uint8_t mem[kMem]; };
static void randomize(State& s, bool allow_nan) {
    memset(&s.ctx, 0, sizeof s.ctx);
    for (int i = 0; i < 128; i++) { uint32_t u = rand_float_bits(); if (!allow_nan && is_nan_bits(u)) u &= 0xFF7FFFFFu & ~0x00400000u; if (!allow_nan && is_nan_bits(u)) u = 0x3F800000u; memcpy(&s.ctx.vfpu[i], &u, 4); }
    s.ctx.vfpu_ctrl[VFPU_CTRL_SPREFIX] = 0xE4; s.ctx.vfpu_ctrl[VFPU_CTRL_TPREFIX] = 0xE4; s.ctx.vfpu_ctrl[VFPU_CTRL_DPREFIX] = 0;
    if (rnd() % 100 < 25) {
        if (rnd() & 1) s.ctx.vfpu_ctrl[VFPU_CTRL_SPREFIX] = rnd() & 0xFFFFF;
        if (rnd() & 1) s.ctx.vfpu_ctrl[VFPU_CTRL_TPREFIX] = rnd() & 0xFFFFF;
        if (rnd() & 1) s.ctx.vfpu_ctrl[VFPU_CTRL_DPREFIX] = rnd() & 0xFFF;
    }
}
static uint64_t fnv(uint64_t h, const void* p, size_t n) { const uint8_t* b = (const uint8_t*)p; for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001B3ull; } return h; }

struct Args { int vd, vs, vt, n, imm; };
struct Op { const char* name; std::function<void(State&, const Args&)> fn; int kind; };   // kind 0: n 1..4, 3: quad / triple fixed
#define P(s) (&(s).ctx), (s).mem
static std::vector<Op> ops;
#define B3(N) ops.push_back({#N, [](State& s, const Args& a){ vfpu_##N(P(s), a.vd, a.vs, a.vt, a.n); }, 0});
#define U2(N) ops.push_back({#N, [](State& s, const Args& a){ vfpu_##N(P(s), a.vd, a.vs, a.n); }, 0});
#define IM(N) ops.push_back({#N, [](State& s, const Args& a){ vfpu_##N(P(s), a.vd, a.vs, a.imm, a.n); }, 0});
#define TF(N, K) ops.push_back({#N, [](State& s, const Args& a){ vfpu_##N(P(s), a.vd, a.vs, a.vt); }, K});
#define MM(N) ops.push_back({#N, [](State& s, const Args& a){ vfpu_##N(P(s), a.vd, a.vs, a.vt, a.n < 2 ? 2 : a.n); }, 1});
static void init_ops() {
    B3(vadd) B3(vsub) B3(vmul) B3(vdiv) B3(vdot) B3(vscl) B3(vhdp) B3(vcrs) B3(vmin) B3(vmax)
    U2(vrcp) U2(vrsq) U2(vsqrt) U2(vnrcp) U2(vsin) U2(vcos) U2(vexp2) U2(vlog2) U2(vasin) U2(vfad) U2(vavg) U2(vmov) U2(vabs) U2(vneg)
    IM(vf2in) IM(vf2iz) IM(vf2id) IM(vf2iu) IM(vi2f)
    TF(vtfm2, 2) TF(vtfm3, 3) TF(vtfm4, 4) TF(vhtfm2, 2) TF(vhtfm3, 3) TF(vhtfm4, 4) TF(vcrsp, 3) TF(vqmul, 4)
    MM(vmmul) MM(vmscl)
}

int main(int argc, char** argv) {
    long iters = argc > 1 && argv[1][0] != '-' ? atol(argv[1]) : 200000;
    uint64_t seed = argc > 2 && argv[2][0] != '-' ? strtoull(argv[2], 0, 0) : 7;
    bool model = true;
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--nomodel")) model = false;
    // retail mode exactly as h_AdhocInit sets it
    psp_vfpu_set_accurate_dot(false); psp_vfpu_set_dot_pairwise(true); psp_vfpu_set_ppsspp_jit(true);
#if defined(__x86_64__)
    _mm_setcsr(_mm_getcsr() | 0x8040u);
#elif defined(__aarch64__)
    { uint64_t v; asm volatile("mrs %0, fpcr" : "=r"(v)); asm volatile("msr fpcr, %0" :: "r"(v | (1ull << 24))); }
#endif
    init_ops();
    rng.seed(seed);
    auto* S = new State;
    uint64_t all = 0xCBF29CE484222325ull;
    for (auto& op : ops) {
        uint64_t h = 0xCBF29CE484222325ull;
        for (long it = 0; it < iters; it++) {
            randomize(*S, true);
            Args a{}; a.vd = rnd() & 0x7F; a.vs = rnd() & 0x7F; a.vt = rnd() & 0x7F; a.n = 1 + rnd() % 4; a.imm = rnd() & 31;
            static MIPSState st; st.r = reinterpret_cast<u32*>(S->ctx.r); st.v = S->ctx.vfpu; st.vfpuCtrl = S->ctx.vfpu_ctrl; Memory::g_rdram = S->mem; currentMIPS = &st;
            op.fn(*S, a);
            { uint32_t w[128]; memcpy(w, S->ctx.vfpu, sizeof w); for (auto& x : w) if (!getenv("RAWNAN") && is_nan_bits(x)) x = 0x7FC00000u; h = fnv(h, w, sizeof w); } h = fnv(h, S->ctx.vfpu_ctrl, sizeof S->ctx.vfpu_ctrl);
        }
        printf("HASH %-7s %016llx\n", op.name, (unsigned long long)h);
        all = fnv(all, &h, 8);
    }
    printf("HASH ALL     %016llx\n", (unsigned long long)all);
    long bad = 0;
#if defined(__x86_64__) && defined(__SSE4_1__)
    if (model) {   // what PPSSPP's x86 JIT emits, on clean prefixes, finite inputs, quad / triple / pair fully mapped
        // direct model: single-column registers: vector regs stored as 4 floats of one column
        rng.seed(seed + 2);
        for (long it = 0; it < iters * 4 && !bad; it++) {
            randomize(*S, false);
            static MIPSState st; st.r = reinterpret_cast<u32*>(S->ctx.r); st.v = S->ctx.vfpu; st.vfpuCtrl = S->ctx.vfpu_ctrl; Memory::g_rdram = S->mem; currentMIPS = &st;
            S->ctx.vfpu_ctrl[VFPU_CTRL_SPREFIX] = 0xE4; S->ctx.vfpu_ctrl[VFPU_CTRL_TPREFIX] = 0xE4; S->ctx.vfpu_ctrl[VFPU_CTRL_DPREFIX] = 0;
            const int n = 2 + rnd() % 3;
            // column register c of matrix m (columns: reg = m*4 + c): its lanes are vfpu[m*16 + c*4 + 0..3]
            const int ms = rnd() % 8, cs = rnd() % 4, mt = rnd() % 8, ct = rnd() % 4;
            const int rs = ms * 4 + cs, rt = mt * 4 + ct;
            float s[4], t[4];
            memcpy(s, &S->ctx.vfpu[ms * 16 + cs * 4], 16); memcpy(t, &S->ctx.vfpu[mt * 16 + ct * 4], 16);
            // vdot into a single register elsewhere
            const int md = rnd() % 8, cd = rnd() % 4, rd = md * 4 + cd + 32 * (rnd() % 4);   // single: row index in bits 5-6 selects the lane
            State R = *S;
            vfpu_vdot(P(R), (uint8_t)rd, (uint8_t)rs, (uint8_t)rt, (uint8_t)n);
            __m128 a = _mm_loadu_ps(s), b = _mm_loadu_ps(t);
            float want = _mm_cvtss_f32(n == 2 ? _mm_dp_ps(a, b, 0x31) : n == 3 ? _mm_dp_ps(a, b, 0x71) : _mm_dp_ps(a, b, 0xF1));
            uint32_t wu; memcpy(&wu, &want, 4);
            const int di = vfpu_single_index(rd);
            uint32_t gu; memcpy(&gu, &R.ctx.vfpu[di], 4);
            if (wu != gu && !((wu & 0x7F800000u) == 0 && (gu & 0x7F800000u) == 0)) {   // (a -0 / +0 or denormal result: PSP fixups differ by sign, see Int_VDot)
                if (bad < 3) fprintf(stderr, "MODEL vdot n=%d mismatch: %08x vs DPPS %08x (s=%g %g %g %g t=%g %g %g %g)\n", n, gu, wu, s[0], s[1], s[2], s[3], t[0], t[1], t[2], t[3]);
                bad++;
            }
            {   // vfad / vavg: Comp_Vhoriz's SIMD path (DPPS with ones, +0.0 added for the full quad; vavg = one MULSS by 1/n)
                State Q = *S; vfpu_vfad(P(Q), (uint8_t)rd, (uint8_t)rs, (uint8_t)n);
                const __m128 ones = _mm_set1_ps(1.0f);
                float w = _mm_cvtss_f32(n == 2 ? _mm_dp_ps(a, ones, 0x31) : n == 3 ? _mm_dp_ps(a, ones, 0x71) : _mm_add_ps(_mm_dp_ps(a, ones, 0xF1), _mm_setzero_ps()));
                uint32_t wq, gq; memcpy(&wq, &w, 4); memcpy(&gq, &Q.ctx.vfpu[di], 4);
                if (wq != gq && !(is_nan_bits(wq) && is_nan_bits(gq))) { if (bad < 3) fprintf(stderr, "MODEL vfad n=%d: %08x vs DPPS %08x\n", n, gq, wq); bad++; }
                State V = *S; vfpu_vavg(P(V), (uint8_t)rd, (uint8_t)rs, (uint8_t)n);
                const float tab[4] = {1.0f, 1.0f / 2.0f, 1.0f / 3.0f, 1.0f / 4.0f};
                float w2 = _mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(w), _mm_set_ss(tab[n - 1])));
                memcpy(&wq, &w2, 4); memcpy(&gq, &V.ctx.vfpu[di], 4);
                if (wq != gq && !(is_nan_bits(wq) && is_nan_bits(gq))) { if (bad < 3) fprintf(stderr, "MODEL vavg n=%d: %08x vs %08x\n", n, gq, wq); bad++; }
            }
            if (n == 4) {   // vqmul.q: Comp_VCrossQuat (scalar chain, its own order)
                State Q = *S; const int mt2 = rnd() % 8, ct2 = rnd() % 4; const int rt2 = mt2 * 4 + ct2;
                float t2[4]; memcpy(t2, &Q.ctx.vfpu[mt2 * 16 + ct2 * 4], 16);
                vfpu_vqmul(P(Q), (uint8_t)(md * 4 + cd), (uint8_t)rs, (uint8_t)rt2);
                auto M = [](float x, float y) { return _mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(x), _mm_set_ss(y))); };
                auto A = [](float x, float y) { return _mm_cvtss_f32(_mm_add_ss(_mm_set_ss(x), _mm_set_ss(y))); };
                auto Sb = [](float x, float y) { return _mm_cvtss_f32(_mm_sub_ss(_mm_set_ss(x), _mm_set_ss(y))); };
                float d4[4];
                d4[0] = A(Sb(A(M(s[0], t2[3]), M(s[1], t2[2])), M(s[2], t2[1])), M(s[3], t2[0]));
                d4[1] = Sb(A(A(M(s[1], t2[3]), M(s[2], t2[0])), M(s[3], t2[1])), M(s[0], t2[2]));
                d4[2] = A(A(Sb(M(s[0], t2[1]), M(s[1], t2[0])), M(s[2], t2[3])), M(s[3], t2[2]));
                d4[3] = Sb(Sb(Sb(M(s[3], t2[3]), M(s[1], t2[1])), M(s[2], t2[2])), M(s[0], t2[0]));
                float got[4]; memcpy(got, &Q.ctx.vfpu[(md * 4 + cd) / 4 * 16 + ((md * 4 + cd) & 3) * 4], 16);
                for (int k2 = 0; k2 < 4; k2++) {
                    uint32_t wq, gq; memcpy(&wq, &d4[k2], 4); memcpy(&gq, &got[k2], 4);
                    if (wq != gq && !(is_nan_bits(wq) && is_nan_bits(gq))) { if (bad < 3) fprintf(stderr, "MODEL vqmul lane %d: %08x vs %08x\n", k2, gq, wq); bad++; }
                }
                (void)rt2;
            }
            for (int k = 0; k < 3; k++) {   // vrcp / vrsq / vsqrt (single lane)
                State Q = *S; const uint8_t d2 = (uint8_t)rd, s2 = (uint8_t)rs;
                const int li = vfpu_single_index(rs);
                float x = Q.ctx.vfpu[li], w; uint32_t xu; memcpy(&xu, &x, 4);
                if ((xu & 0x7F800000u) == 0) continue;
                if (k == 0) { vfpu_vrcp(P(Q), d2, s2, 1); w = _mm_cvtss_f32(_mm_div_ss(_mm_set_ss(1.0f), _mm_set_ss(x))); }
                else if (k == 1) { vfpu_vrsq(P(Q), d2, s2, 1); w = _mm_cvtss_f32(_mm_div_ss(_mm_set_ss(1.0f), _mm_sqrt_ss(_mm_set_ss(x)))); }
                else { vfpu_vsqrt(P(Q), d2, s2, 1); w = fabsf(_mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(x)))); }
                uint32_t wq; memcpy(&wq, &w, 4); uint32_t gq; memcpy(&gq, &Q.ctx.vfpu[di], 4);
                if (is_nan_bits(wq) && is_nan_bits(gq)) continue;
                if (wq != gq) { if (bad < 3) fprintf(stderr, "MODEL op%d mismatch x=%08x: %08x vs SSE %08x\n", k, xu, gq, wq); bad++; }
            }
        }
        printf("MODEL vs SSE4.1 (DPPS / DIVSS / SQRTSS): %ld mismatches\n", bad);
    }
#else
    (void)model;
#endif
    return bad != 0;
}
