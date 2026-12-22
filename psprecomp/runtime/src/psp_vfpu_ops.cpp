// VFPU op entry points called by the recompiled code.
//
// The semantics are PPSSPP's: every op builds the PSP opcode word from the decoded fields the emitter passes and runs
// PPSSPP's interpreter function on a view of the live recomp_context (vendored in vfpu_ppsspp/, see the README there).
//
// tests/run_vfpu_semantics.sh checks these entry points against the interpreter, bit for bit.
#define PSP_VFPU_CTRL_FROM_PPSSPP 1  // MIPS.h below declares VFPU_CTRL_*
#include "psp_vfpu.h"
#include "psp_tls.h"
#include "recomp.h"

#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/InterpreterVFPU.h"
#include "Core/MemMap.h"
#include "psp_vfpu_fast.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#endif

// ---------------------------------------------------------------------------
// PSPRECOMP_VFPU_NATIVE: 2 (default) = the recompiled code's native VFPU ops (vn::*, recomp.h) + the fast paths below;
// 1 = fast paths only; 0 = PPSSPP's interpreter for every VFPU op. Read once at the first context init (main /
// scheduler), after the env file is applied.
// ---------------------------------------------------------------------------
int g_vfpu_native = 2;
static bool g_vstats = false;
void vfpu_native_config() {
    static bool done = false;
    if (done) return;
    done = true;
    if (const char* e = std::getenv("PSPRECOMP_VFPU_NATIVE")) {
        const int v = std::atoi(e);
        g_vfpu_native = v < 0 ? 0 : v > 2 ? 2 : v;
    }
    const char* st = std::getenv("PSPRECOMP_VFPU_STATS");
    g_vstats = st && st[0] && st[0] != '0';
    std::fprintf(stderr, "[VFPU] native=%d (PSPRECOMP_VFPU_NATIVE: 2 native code + fast paths, 1 fast paths, 0 interpreter)%s\n",
                 g_vfpu_native, g_vstats ? " stats on" : "");
}

// PSPRECOMP_VFPU_AB=A,B[,ms] (measurement aid): the VFPU mode alternates between A and B (0/1/2 as
// PSPRECOMP_VFPU_NATIVE) every ms (default 1000) of wall time, switched at a game-frame end, and the game thread's
// logic time per frame (the [PERF] "logic" figure) is summed per mode: [VFPU_AB] lines every 10 s.
static int g_ab_mode[2] = {-1, -1};
static double g_ab_ms = 1000;
void vfpu_ab_frame(double logic_ms) {
    static bool init = false, on = false;
    static int cur = 0;
    static double sum[2] = {0, 0};
    static long cnt[2] = {0, 0};
    static auto t_sw = std::chrono::steady_clock::now(), t_pr = t_sw;
    if (!init) {
        init = true;
        if (const char* e = std::getenv("PSPRECOMP_VFPU_AB")) {
            double ms = 1000;
            if (std::sscanf(e, "%d,%d,%lf", &g_ab_mode[0], &g_ab_mode[1], &ms) >= 2 && g_ab_mode[0] >= 0 && g_ab_mode[0] <= 2 &&
                g_ab_mode[1] >= 0 && g_ab_mode[1] <= 2) {
                on = true;
                g_ab_ms = ms > 10 ? ms : 1000;
                g_vfpu_native = g_ab_mode[0];
                std::fprintf(stderr, "[VFPU_AB] alternating native=%d / native=%d every %.0f ms\n", g_ab_mode[0], g_ab_mode[1], g_ab_ms);
            }
        }
    }
    if (!on) return;
    sum[cur] += logic_ms;
    cnt[cur]++;
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration<double, std::milli>(now - t_sw).count() >= g_ab_ms) {
        cur ^= 1;
        g_vfpu_native = g_ab_mode[cur];
        t_sw = now;
    }
    if (now - t_pr >= std::chrono::seconds(10)) {
        t_pr = now;
        std::fprintf(stderr, "[VFPU_AB] native=%d: %ld frames, logic %.4f ms/frame | native=%d: %ld frames, logic %.4f ms/frame (cumulative)\n",
                     g_ab_mode[0], cnt[0], cnt[0] ? sum[0] / cnt[0] : 0.0, g_ab_mode[1], cnt[1], cnt[1] ? sum[1] / cnt[1] : 0.0);
    }
}

float vfpu_native_dot(const float* s, const float* t) {
    union { float f; uint32_t u; } d;
    d.f = vfpu_dot(s, t);
    if (my_isnan(d.f)) d.u = 0x7f800001;
    else if ((d.u & 0x7F800000) == 0) d.u &= 0xFF800000;
    return d.f;
}

float vfpu_native_dot_raw(const float* s, const float* t) { return vfpu_dot(s, t); }

// ---------------------------------------------------------------------------
// PSPRECOMP_VFPU_STATS=1: per entry point x vector size x prefix state (0 none pending, 1 S/T only, 2 D set): calls,
// calls that reached the interpreter, and time spent in the entry (rdtsc); a table every 10 s on stderr ([VSTAT]).
// Only the runtime entry points are seen: ops the generated code runs natively (native=2) never get here, so take the
// histogram with PSPRECOMP_VFPU_NATIVE=1.
// ---------------------------------------------------------------------------
namespace {
constexpr int kVsMax = 128;
struct VsRow { std::atomic<uint64_t> calls[5][3], interp[5][3], ticks[5][3]; };
VsRow g_vs[kVsMax];
const char* g_vs_name[kVsMax];
std::atomic<int> g_vs_n{0};
thread_local int t_vs_cur = -1, t_vs_n = 0, t_vs_cls = 0;
inline uint64_t vs_now() {
#if defined(__x86_64__) || defined(__i386__)
    return __rdtsc();
#else
    return (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count();
#endif
}
int vs_reg(const char* name) {
    static std::mutex m;
    std::lock_guard<std::mutex> l(m);
    int i = g_vs_n.load();
    if (i >= kVsMax) return kVsMax - 1;
    g_vs_name[i] = name;
    g_vs_n.store(i + 1);
    return i;
}
void vs_dump() {
    static uint64_t t0_tsc = vs_now();
    static auto t0 = std::chrono::steady_clock::now();
    static auto last = t0;
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(10)) return;
    last = now;
    const double ns = std::chrono::duration<double, std::nano>(now - t0).count();
    const double tsc_per_ns = (double)(vs_now() - t0_tsc) / (ns > 0 ? ns : 1);
    uint64_t tot = 0;
    const int n = g_vs_n.load();
    for (int i = 0; i < n; i++)
        for (int z = 0; z < 5; z++)
            for (int c = 0; c < 3; c++) tot += g_vs[i].ticks[z][c].load(std::memory_order_relaxed);
    std::fprintf(stderr, "[VSTAT] t=%.0fs total %.1f ms in VFPU entries (cumulative)\n", ns / 1e9, tot / tsc_per_ns / 1e6);
    for (int i = 0; i < n; i++)
        for (int z = 0; z < 5; z++)
            for (int c = 0; c < 3; c++) {
                const uint64_t k = g_vs[i].calls[z][c].load(std::memory_order_relaxed);
                if (!k) continue;
                const uint64_t tk = g_vs[i].ticks[z][c].load(std::memory_order_relaxed);
                std::fprintf(stderr, "[VSTAT] %-8s n=%d pfx=%d calls %10llu interp %10llu ms %8.2f\n", g_vs_name[i], z, c,
                             (unsigned long long)k, (unsigned long long)g_vs[i].interp[z][c].load(std::memory_order_relaxed),
                             tk / tsc_per_ns / 1e6);
            }
}
struct VStat {
    int id; uint64_t t; bool on;
    VStat(int i, int n, const uint32_t* c) : id(i), on(g_vstats && i >= 0) {
        if (!on) return;
        t_vs_cur = i;
        t_vs_n = (unsigned)n < 5u ? n : 0;
        t_vs_cls = c[2] ? 2 : (c[0] != 0xE4u || c[1] != 0xE4u) ? 1 : 0;
        g_vs[i].calls[t_vs_n][t_vs_cls].fetch_add(1, std::memory_order_relaxed);
        t = vs_now();
    }
    ~VStat() {
        if (!on) return;
        g_vs[id].ticks[t_vs_n][t_vs_cls].fetch_add(vs_now() - t, std::memory_order_relaxed);
        t_vs_cur = -1;
        vs_dump();
    }
};
}  // namespace
#define VSTAT(NAME, N)                                                                           \
    static int vs_id_ = -1;                                                                      \
    if (g_vstats && vs_id_ < 0) vs_id_ = vs_reg(#NAME);                                          \
    VStat vs_(vs_id_, (N), ctx->vfpu_ctrl)
#define FAST_ON (g_vfpu_native != 0)

namespace {

inline MIPSState& bind(recomp_context* ctx, uint8_t* rdram) {
    if (g_vstats && t_vs_cur >= 0) g_vs[t_vs_cur].interp[t_vs_n][t_vs_cls].fetch_add(1, std::memory_order_relaxed);
    static thread_local PSP_TLS_FAST MIPSState st;
    st.r = reinterpret_cast<u32*>(ctx->r);
    st.v = ctx->vfpu;
    st.vfpuCtrl = ctx->vfpu_ctrl;
    Memory::g_rdram = rdram;
    currentMIPS = &st;
    return st;
}

inline uint32_t sz_bits(int n) {
    return (uint32_t)((((n - 1) & 1) << 7) | ((((n - 1) >> 1) & 1) << 15));
}

constexpr uint32_t kVfpu0 = 24u << 26;   // vadd/vsub/vdiv
constexpr uint32_t kVfpu1 = 25u << 26;   // vmul/vdot/vscl/vhdp/vcrs/vdet
constexpr uint32_t kVfpu2 = 27u << 26;   // vcmp/vmin/vmax/vscmp/vsge/vslt
constexpr uint32_t kVfpu4 = 52u << 26;   // unary, conversions, constants
constexpr uint32_t kVfpu5 = 60u << 26;   // matrix ops, vrot
constexpr uint32_t kVfpu6 = 55u << 26;   // vpfx*, viim, vfim

inline uint32_t vec3(uint32_t base, int n, int vd, int vs, int vt) {
    return base | sz_bits(n) | ((uint32_t)vt << 16) | ((uint32_t)vs << 8) | (uint32_t)vd;
}
inline uint32_t vec2(uint32_t base, int n, int vd, int vs) {
    return base | sz_bits(n) | ((uint32_t)vs << 8) | (uint32_t)vd;
}

}  // namespace

#define BIN_OP(NAME, FN, BASE)                                                                   \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t vt,    \
                     uint8_t size) {                                                             \
        VSTAT(NAME, size);                                                                       \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(vec3(BASE, size, vd, vs, vt)));                \
    }
#define BIN_OPF(NAME, FN, BASE, FAST)                                                            \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t vt,    \
                     uint8_t size) {                                                             \
        VSTAT(NAME, size);                                                                       \
        if ((unsigned)(size - 1) < 4u && FAST_ON && FAST) return;                                           \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(vec3(BASE, size, vd, vs, vt)));                \
    }
#define UN_OPF(NAME, FN, BASE, FAST)                                                             \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t size) {\
        VSTAT(NAME, size);                                                                       \
        if ((unsigned)(size - 1) < 4u && FAST_ON && FAST) return;                                           \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(vec2(BASE, size, vd, vs)));                    \
    }
#define INIT_OPF(NAME, FN, BASE, FAST)                                                           \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t size) {            \
        VSTAT(NAME, size);                                                                       \
        if ((unsigned)(size - 1) < 4u && FAST_ON && FAST) return;                                           \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(vec2(BASE, size, vd, 0)));                     \
    }
#define FV ctx->vfpu
#define FC ctx->vfpu_ctrl
#define UN_OP(NAME, FN, BASE)                                                                    \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t size) {\
        VSTAT(NAME, size);                                                                       \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(vec2(BASE, size, vd, vs)));                    \
    }
#define IMM_OP(NAME, FN, BASE)                                                                   \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t imm5,  \
                     uint8_t size) {                                                             \
        VSTAT(NAME, size);                                                                       \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(vec2(BASE, size, vd, vs) | ((uint32_t)imm5 << 16))); \
    }
#define INIT_OP(NAME, FN, BASE)                                                                  \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t size) {            \
        VSTAT(NAME, size);                                                                       \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(vec2(BASE, size, vd, 0)));                     \
    }

// ---- binary
BIN_OPF(vadd, Int_VecDo3, kVfpu0 | (0u << 23), vfpu_fast::vecdo3<0>(FV, FC, vd, vs, vt, size))
BIN_OPF(vsub, Int_VecDo3, kVfpu0 | (1u << 23), vfpu_fast::vecdo3<1>(FV, FC, vd, vs, vt, size))
BIN_OP(vdiv, Int_VecDo3, kVfpu0 | (7u << 23))
BIN_OPF(vmul, Int_VecDo3, kVfpu1 | (0u << 23), vfpu_fast::vecdo3<8>(FV, FC, vd, vs, vt, size))
BIN_OPF(vdot, Int_VDot, kVfpu1 | (1u << 23), vfpu_fast::vdot(FV, FC, vd, vs, vt, size))
BIN_OPF(vscl, Int_VScl, kVfpu1 | (2u << 23), vfpu_fast::vscl(FV, FC, vd, vs, vt, size))
BIN_OP(vhdp, Int_VHdp, kVfpu1 | (4u << 23))
BIN_OP(vcrs, Int_Vcrs, kVfpu1 | (5u << 23))
BIN_OP(vdet, Int_Vdet, kVfpu1 | (6u << 23))
BIN_OP(vmin, Int_Vminmax, kVfpu2 | (2u << 23))
BIN_OP(vmax, Int_Vminmax, kVfpu2 | (3u << 23))
BIN_OP(vscmp, Int_Vscmp, kVfpu2 | (5u << 23))
BIN_OP(vsge, Int_Vsge, kVfpu2 | (6u << 23))
BIN_OP(vslt, Int_Vslt, kVfpu2 | (7u << 23))

void vfpu_vcmp(recomp_context* ctx, uint8_t* rdram, uint8_t vs, uint8_t vt, uint8_t cond,
               uint8_t size) {
    VSTAT(vcmp, size);
    if ((unsigned)(size - 1) < 4u && FAST_ON && vfpu_fast::vcmp(ctx->vfpu, ctx->vfpu_ctrl, vs, vt, cond, size)) return;
    uint32_t op = (kVfpu2 | sz_bits(size) | ((uint32_t)vt << 16) | ((uint32_t)vs << 8)) & ~0x7Fu;
    MIPSInt::Int_Vcmp(&bind(ctx, rdram), MIPSOpcode(op | (cond & 0xF)));
}

// cc = imm3 | (tf << 3), as the emitter packs it.
void vfpu_vcmov(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t cc,
                uint8_t size) {
    VSTAT(vcmov, size);
    if ((unsigned)(size - 1) < 4u && FAST_ON && vfpu_fast::vcmov(ctx->vfpu, ctx->vfpu_ctrl, vd, vs, cc, size)) return;
    uint32_t op = (52u << 26) | (21u << 21) | sz_bits(size) | ((uint32_t)(cc & 7) << 16) |
                  ((uint32_t)((cc >> 3) & 1) << 19) | ((uint32_t)vs << 8) | vd;
    MIPSInt::Int_Vcmov(&bind(ctx, rdram), MIPSOpcode(op));
}

// ---- unary
#define VV2(NAME, SUB) UN_OP(NAME, Int_VV2Op, kVfpu4 | ((uint32_t)(SUB) << 16))
#define VV2F(NAME, SUB) UN_OPF(NAME, Int_VV2Op, kVfpu4 | ((uint32_t)(SUB) << 16), vfpu_fast::vv2<SUB>(FV, FC, vd, vs, size))
VV2F(vmov, 0)
VV2F(vabs, 1)
VV2F(vneg, 2)
VV2(vsat0, 4)
VV2(vsat1, 5)
VV2F(vrcp, 16)
VV2F(vrsq, 17)
VV2(vsin, 18)
VV2(vcos, 19)
VV2(vexp2, 20)
VV2(vlog2, 21)
VV2F(vsqrt, 22)
VV2(vasin, 23)
VV2(vnrcp, 24)
VV2(vnsin, 26)
VV2(vrexp2, 28)

#define VV3(NAME, FN, SUB) UN_OP(NAME, FN, kVfpu4 | (2u << 21) | ((uint32_t)(SUB) << 16))
VV3(vsrt1, Int_Vsrt1, 0)
VV3(vsrt2, Int_Vsrt2, 1)
VV3(vbfy1, Int_Vbfy, 2)
VV3(vbfy2, Int_Vbfy, 3)
VV3(vocp, Int_Vocp, 4)
VV3(vsocp, Int_Vsocp, 5)
VV3(vfad, Int_Vfad, 6)
VV3(vavg, Int_Vavg, 7)
VV3(vsrt3, Int_Vsrt3, 8)
VV3(vsrt4, Int_Vsrt4, 9)
VV3(vsgn, Int_Vsgn, 10)

// Format conversions: sub-op in bits 16-20 under major group 1.
#define VX(NAME, FN, SUB) UN_OP(NAME, FN, kVfpu4 | (1u << 21) | ((uint32_t)(SUB) << 16))
VX(vf2h, Int_Vf2h, 18)
VX(vh2f, Int_Vh2f, 19)
VX(vuc2i, Int_Vx2i, 24)
VX(vc2i, Int_Vx2i, 25)
VX(vus2i, Int_Vx2i, 26)
VX(vs2i, Int_Vx2i, 27)
VX(vi2uc, Int_Vi2x, 28)
VX(vi2c, Int_Vi2x, 29)
VX(vi2us, Int_Vi2x, 30)
VX(vi2s, Int_Vi2x, 31)

IMM_OP(vf2in, Int_Vf2i, kVfpu4 | (16u << 21))
IMM_OP(vf2iz, Int_Vf2i, kVfpu4 | (17u << 21))
IMM_OP(vf2iu, Int_Vf2i, kVfpu4 | (18u << 21))
IMM_OP(vf2id, Int_Vf2i, kVfpu4 | (19u << 21))
IMM_OP(vi2f, Int_Vi2f, kVfpu4 | (20u << 21))

void vfpu_vcst(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t imm5, uint8_t size) {
    VSTAT(vcst, size);
    MIPSInt::Int_Vcst(&bind(ctx, rdram),
                      MIPSOpcode(kVfpu4 | (3u << 21) | ((uint32_t)imm5 << 16) | sz_bits(size) | vd));
}

void vfpu_vwbn(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t imm8,
               uint8_t size) {
    MIPSInt::Int_Vwbn(&bind(ctx, rdram),
                      MIPSOpcode(vec2(kVfpu4 | (0x18u << 21), size, vd, vs) | ((uint32_t)imm8 << 16)));
}

void vfpu_vrot(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint16_t imm5,
               uint8_t size) {
    VSTAT(vrot, size);
    MIPSInt::Int_Vrot(&bind(ctx, rdram),
                      MIPSOpcode(vec2(kVfpu5 | (3u << 21), size, vd, vs) | ((uint32_t)(imm5 & 0x1F) << 16)));
}

// ---- init ops
INIT_OPF(vidt, Int_Vidt, kVfpu4 | (3u << 16), vfpu_fast::vidt(FV, FC, vd, size))
INIT_OPF(vzero, Int_VVectorInit, kVfpu4 | (6u << 16), vfpu_fast::vzero_one(FV, FC, vd, size, 0.0f))
INIT_OPF(vone, Int_VVectorInit, kVfpu4 | (7u << 16), vfpu_fast::vzero_one(FV, FC, vd, size, 1.0f))
INIT_OP(vmidt, Int_VMatrixInit, kVfpu5 | (7u << 23) | (3u << 16))
INIT_OP(vmzero, Int_VMatrixInit, kVfpu5 | (7u << 23) | (6u << 16))
INIT_OP(vmone, Int_VMatrixInit, kVfpu5 | (7u << 23) | (7u << 16))

UN_OP(vmmov, Int_Vmmov, kVfpu5 | (3u << 23))
BIN_OP(vmmul, Int_Vmmul, kVfpu5 | (0u << 23))
BIN_OP(vmscl, Int_Vmscl, kVfpu5 | (4u << 23))

// vtfmN: (ins = N-1) N x N matrix times an N-vector; vhtfmN: (ins = N) matrix, vector gets an implicit 1.
#define TFM(NAME, INS, N)                                                                        \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t vt) {  \
        VSTAT(NAME, N);                                                                          \
        if ((N) == 4 && FAST_ON && vfpu_fast::vtfm4(ctx->vfpu, ctx->vfpu_ctrl, vd, vs, vt)) return; \
        MIPSInt::Int_Vtfm(&bind(ctx, rdram), MIPSOpcode(vec3(kVfpu5 | ((uint32_t)(INS) << 23), N, vd, vs, vt))); \
    }
TFM(vtfm2, 1, 2)
TFM(vtfm3, 2, 3)
TFM(vtfm4, 3, 4)
TFM(vhtfm2, 2, 2)
TFM(vhtfm3, 3, 3)

// There is no 4-wide homogeneous form on the PSP (the encoding does not exist); the emitter only
// reaches this for undecodable words, so it behaves as vtfm4.
void vfpu_vhtfm4(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t vt) {
    vfpu_vtfm4(ctx, rdram, vd, vs, vt);
}

void vfpu_vcrsp(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t vt) {
    VSTAT(vcrsp, 3);
    MIPSInt::Int_CrossQuat(&bind(ctx, rdram), MIPSOpcode(vec3(kVfpu5 | (5u << 23), 3, vd, vs, vt)));
}
void vfpu_vqmul(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t vs, uint8_t vt) {
    VSTAT(vqmul, 4);
    MIPSInt::Int_CrossQuat(&bind(ctx, rdram), MIPSOpcode(vec3(kVfpu5 | (5u << 23), 4, vd, vs, vt)));
}

// ---- random
void vfpu_vrnds(recomp_context* ctx, uint8_t* rdram, uint8_t vs) {
    MIPSInt::Int_Vrnds(&bind(ctx, rdram), MIPSOpcode(kVfpu4 | (1u << 21) | ((uint32_t)vs << 8)));
}
#define RND(NAME, SUB)                                                                           \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vd, uint8_t size) {            \
        MIPSInt::Int_VrndX(&bind(ctx, rdram),                                                    \
                           MIPSOpcode(kVfpu4 | (1u << 21) | ((uint32_t)(SUB) << 16) | sz_bits(size) | vd)); \
    }
RND(vrndi, 1)
RND(vrndf1, 2)
RND(vrndf2, 3)

// ---- immediates, prefixes, control moves
void vfpu_viim(recomp_context* ctx, uint8_t vt, uint16_t imm) {
    uint8_t dummy;
    MIPSInt::Int_Viim(&bind(ctx, &dummy),
                      MIPSOpcode(kVfpu6 | (6u << 23) | ((uint32_t)(vt & 0x7F) << 16) | imm));
}
void vfpu_vfim(recomp_context* ctx, uint8_t vt, uint16_t imm) {
    uint8_t dummy;
    MIPSInt::Int_Viim(&bind(ctx, &dummy),
                      MIPSOpcode(kVfpu6 | (7u << 23) | ((uint32_t)(vt & 0x7F) << 16) | imm));
}

void vfpu_mfv(recomp_context* ctx, int rt_idx, uint8_t vd) {
    VSTAT(mfv, 1);
    if (((rt_idx & ~31) == 0) && rt_idx != 0 && FAST_ON) {  // rt == 0 is a no-op in the interpreter
        std::memcpy(&ctx->r[rt_idx], &vfpu_fast::one(ctx->vfpu, vd & 0x7F), 4);
        return;
    }
    uint8_t dummy;
    MIPSInt::Int_Mftv(&bind(ctx, &dummy),
                      MIPSOpcode((18u << 26) | (3u << 21) | ((uint32_t)rt_idx << 16) | (vd & 0x7F)));
}
void vfpu_mtv(recomp_context* ctx, int rt_idx, uint8_t vd) {
    VSTAT(mtv, 1);
    if ((rt_idx & ~31) == 0 && FAST_ON) {
        std::memcpy(&vfpu_fast::one(ctx->vfpu, vd & 0x7F), &ctx->r[rt_idx], 4);
        return;
    }
    uint8_t dummy;
    MIPSInt::Int_Mftv(&bind(ctx, &dummy),
                      MIPSOpcode((18u << 26) | (7u << 21) | ((uint32_t)rt_idx << 16) | (vd & 0x7F)));
}
void vfpu_mfvc(recomp_context* ctx, int rt_idx, int imm) {
    uint8_t dummy;
    MIPSInt::Int_Mftv(&bind(ctx, &dummy),
                      MIPSOpcode((18u << 26) | (3u << 21) | ((uint32_t)rt_idx << 16) | (uint32_t)(128 + (imm & 15))));
}
void vfpu_mtvc(recomp_context* ctx, int rt_idx, int imm) {
    uint8_t dummy;
    MIPSInt::Int_Mftv(&bind(ctx, &dummy),
                      MIPSOpcode((18u << 26) | (7u << 21) | ((uint32_t)rt_idx << 16) | (uint32_t)(128 + (imm & 15))));
}

// ---- memory
// The rs register holds the base address; offset is the sign-extended immediate.
#define MEM_OP(NAME, FN, MAJOR, LOW, SHIFT_TO_VT) MEM_OPF(NAME, FN, MAJOR, LOW, SHIFT_TO_VT, false)
// Stores: the same, then the written line goes into the write journal (recomp.h psp_wmark; a 16-byte access never spans two 64-byte lines).
#define MEM_OPS(NAME, FN, MAJOR, LOW, SHIFT_TO_VT, FAST)                                         \
    static void vfpu_##NAME##_raw(recomp_context* ctx, uint8_t* rdram, uint8_t vt, uint8_t rs, int16_t offset) { \
        VSTAT(NAME, 0);                                                                          \
        if (FAST_ON && FAST) return;                                                             \
        uint32_t op = ((uint32_t)(MAJOR) << 26) | ((uint32_t)rs << 21) | ((uint32_t)(vt & 0x1F) << 16) | \
                      ((uint32_t)(uint16_t)offset & 0xFFFCu) | (LOW) | SHIFT_TO_VT;              \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(op));                                          \
    }                                                                                            \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vt, uint8_t rs, int16_t offset) { \
        vfpu_##NAME##_raw(ctx, rdram, vt, rs, offset);                                           \
        psp_wmark(((uint32_t)ctx->r[rs & 31] + (uint32_t)(int32_t)(int16_t)(offset & 0xFFFC)) & 0x07FFFFF0u); \
    }
#define MEM_OPF(NAME, FN, MAJOR, LOW, SHIFT_TO_VT, FAST)                                         \
    void vfpu_##NAME(recomp_context* ctx, uint8_t* rdram, uint8_t vt, uint8_t rs, int16_t offset) { \
        VSTAT(NAME, 0);                                                                          \
        if (FAST_ON && FAST) return;                                                             \
        uint32_t op = ((uint32_t)(MAJOR) << 26) | ((uint32_t)rs << 21) | ((uint32_t)(vt & 0x1F) << 16) | \
                      ((uint32_t)(uint16_t)offset & 0xFFFCu) | (LOW) | SHIFT_TO_VT;              \
        MIPSInt::FN(&bind(ctx, rdram), MIPSOpcode(op));                                          \
    }
MEM_OPF(lv_s, Int_SV, 50, 0, ((uint32_t)(vt >> 5) & 3), vfpu_fast::lv_s(ctx->vfpu, rdram, ctx->r[rs & 31], vt, offset))
MEM_OPS(sv_s, Int_SV, 58, 0, ((uint32_t)(vt >> 5) & 3), vfpu_fast::sv_s(ctx->vfpu, rdram, ctx->r[rs & 31], vt, offset))
MEM_OPF(lv_q, Int_SVQ, 54, 0, ((uint32_t)(vt >> 5) & 1), vfpu_fast::lv_q(ctx->vfpu, rdram, ctx->r[rs & 31], vt, offset))
MEM_OPS(sv_q, Int_SVQ, 62, 0, ((uint32_t)(vt >> 5) & 1), vfpu_fast::sv_q(ctx->vfpu, rdram, ctx->r[rs & 31], vt, offset))
MEM_OP(lvl_q, Int_SVQ, 53, 0, ((uint32_t)(vt >> 5) & 1))
MEM_OP(lvr_q, Int_SVQ, 53, 2, ((uint32_t)(vt >> 5) & 1))
MEM_OPS(svl_q, Int_SVQ, 61, 0, ((uint32_t)(vt >> 5) & 1), false)
MEM_OPS(svr_q, Int_SVQ, 61, 2, ((uint32_t)(vt >> 5) & 1), false)

// ---------------------------------------------------------------------------
// One VFPU instruction word, decoded here (the encodings above, as PPSSPP's tables have them), for code that runs in an
// interpreter rather than recompiled (code a mod loads or rewrites at run time; games/dissidia/runtime/xmod_interp.cpp).
// Branches (bvf/bvt) are the caller's: false is returned for them and for words that are not a known VFPU instruction.
// ---------------------------------------------------------------------------
bool psp_vfpu_exec(recomp_context* ctx, uint8_t* rdram, uint32_t w) {
    MIPSState& st = bind(ctx, rdram);
    const MIPSOpcode op(w);
    const uint32_t major = w >> 26, s23 = (w >> 23) & 7, g = (w >> 21) & 0x1F, sub = (w >> 16) & 0x1F;
    switch (major) {
    case 0x18:                                                        // VFPU0
        if (s23 == 0 || s23 == 1 || s23 == 7) { MIPSInt::Int_VecDo3(&st, op); return true; }
        if (s23 == 2) { MIPSInt::Int_Vsbn(&st, op); return true; }
        return false;
    case 0x19:                                                        // VFPU1
        switch (s23) {
            case 0: MIPSInt::Int_VecDo3(&st, op); return true;
            case 1: MIPSInt::Int_VDot(&st, op); return true;
            case 2: MIPSInt::Int_VScl(&st, op); return true;
            case 4: MIPSInt::Int_VHdp(&st, op); return true;
            case 5: MIPSInt::Int_Vcrs(&st, op); return true;
            case 6: MIPSInt::Int_Vdet(&st, op); return true;
            default: return false;
        }
    case 0x1B:                                                        // VFPU3
        switch (s23) {
            case 0: MIPSInt::Int_Vcmp(&st, op); return true;
            case 2: case 3: MIPSInt::Int_Vminmax(&st, op); return true;
            case 5: MIPSInt::Int_Vscmp(&st, op); return true;
            case 6: MIPSInt::Int_Vsge(&st, op); return true;
            case 7: MIPSInt::Int_Vslt(&st, op); return true;
            default: return false;
        }
    case 0x12:                                                        // COP2: mfv / mtv / mfvc / mtvc
        if (g == 3 || g == 7) { MIPSInt::Int_Mftv(&st, op); return true; }
        return false;
    case 0x32: case 0x3A: MIPSInt::Int_SV(&st, op); return true;      // lv.s / sv.s
    case 0x35: case 0x36: case 0x3D: case 0x3E: MIPSInt::Int_SVQ(&st, op); return true;   // lvl/lvr/lv.q, svl/svr/sv.q
    case 0x37:                                                        // VFPU6: prefixes, viim / vfim
        if (((w >> 24) & 3) < 3) { MIPSInt::Int_VPFX(&st, op); return true; }
        MIPSInt::Int_Viim(&st, op);
        return true;
    case 0x3F: return true;                                           // vnop / vsync / vflush
    case 0x34:                                                        // VFPU4
        if (g == 0) {
            if (sub == 3) { MIPSInt::Int_Vidt(&st, op); return true; }
            if (sub == 6 || sub == 7) { MIPSInt::Int_VVectorInit(&st, op); return true; }
            MIPSInt::Int_VV2Op(&st, op);
            return true;
        }
        if (g == 1) {
            if (sub == 0) { MIPSInt::Int_Vrnds(&st, op); return true; }
            if (sub <= 3) { MIPSInt::Int_VrndX(&st, op); return true; }
            if (sub == 18) { MIPSInt::Int_Vf2h(&st, op); return true; }
            if (sub == 19) { MIPSInt::Int_Vh2f(&st, op); return true; }
            if (sub == 22) { MIPSInt::Int_Vsbz(&st, op); return true; }
            if (sub == 23) { MIPSInt::Int_Vlgb(&st, op); return true; }
            if (sub >= 24 && sub <= 27) { MIPSInt::Int_Vx2i(&st, op); return true; }
            if (sub >= 28) { MIPSInt::Int_Vi2x(&st, op); return true; }
            return false;
        }
        if (g == 2) {
            switch (sub) {
                case 0: MIPSInt::Int_Vsrt1(&st, op); return true;
                case 1: MIPSInt::Int_Vsrt2(&st, op); return true;
                case 2: case 3: MIPSInt::Int_Vbfy(&st, op); return true;
                case 4: MIPSInt::Int_Vocp(&st, op); return true;
                case 5: MIPSInt::Int_Vsocp(&st, op); return true;
                case 6: MIPSInt::Int_Vfad(&st, op); return true;
                case 7: MIPSInt::Int_Vavg(&st, op); return true;
                case 8: MIPSInt::Int_Vsrt3(&st, op); return true;
                case 9: MIPSInt::Int_Vsrt4(&st, op); return true;
                case 10: MIPSInt::Int_Vsgn(&st, op); return true;
                case 16: MIPSInt::Int_Vmfvc(&st, op); return true;
                case 17: MIPSInt::Int_Vmtvc(&st, op); return true;
                case 25: case 26: case 27: MIPSInt::Int_ColorConv(&st, op); return true;
                default: return false;
            }
        }
        if (g == 3) { MIPSInt::Int_Vcst(&st, op); return true; }
        if (g >= 16 && g <= 19) { MIPSInt::Int_Vf2i(&st, op); return true; }
        if (g == 20) { MIPSInt::Int_Vi2f(&st, op); return true; }
        if (g == 21) { MIPSInt::Int_Vcmov(&st, op); return true; }
        if (g >= 24) { MIPSInt::Int_Vwbn(&st, op); return true; }
        return false;
    case 0x3C:                                                        // VFPU5: matrices
        switch (s23) {
            case 0: MIPSInt::Int_Vmmul(&st, op); return true;
            case 1: case 2: case 3: MIPSInt::Int_Vtfm(&st, op); return true;
            case 4: MIPSInt::Int_Vmscl(&st, op); return true;
            case 5: MIPSInt::Int_CrossQuat(&st, op); return true;
            case 7:
                if ((w >> 21) & 1) { MIPSInt::Int_Vrot(&st, op); return true; }
                if (sub == 0) { MIPSInt::Int_Vmmov(&st, op); return true; }
                if (sub == 3 || sub == 6 || sub == 7) { MIPSInt::Int_VMatrixInit(&st, op); return true; }
                return false;
            default: return false;
        }
    default:
        return false;
    }
}
