// Differential test + microbenchmark: the vfpu_* entry points with fast paths (psp_vfpu_fast.h, via psp_vfpu_ops.cpp)
// vs the PPSSPP interpreter, bit for bit over VFPU and control registers, GPRs and guest memory. Usage: test_vfpu_fast
// [iters_per_op] [seed] [--bench]
#define PSP_VFPU_CTRL_FROM_PPSSPP 1
#include "psp_vfpu.h"
#include "recomp.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/InterpreterVFPU.h"
#include "Core/MemMap.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <functional>
#include <vector>
#include <string>

void psp_dump_func_ring(const char*) {}

static const uint32_t kVfpu0 = 24u << 26, kVfpu1 = 25u << 26, kVfpu2 = 27u << 26, kVfpu4 = 52u << 26, kVfpu5 = 60u << 26;
static uint32_t sz_bits(int n) { return (uint32_t)((((n - 1) & 1) << 7) | ((((n - 1) >> 1) & 1) << 15)); }
static uint32_t vec3(uint32_t b, int n, int vd, int vs, int vt) { return b | sz_bits(n) | ((uint32_t)vt << 16) | ((uint32_t)vs << 8) | (uint32_t)vd; }
static uint32_t vec2(uint32_t b, int n, int vd, int vs) { return b | sz_bits(n) | ((uint32_t)vs << 8) | (uint32_t)vd; }

static MIPSState& rbind(recomp_context* ctx, uint8_t* rdram) {
    static MIPSState st;
    st.r = reinterpret_cast<u32*>(ctx->r);
    st.v = ctx->vfpu;
    st.vfpuCtrl = ctx->vfpu_ctrl;
    Memory::g_rdram = rdram;
    currentMIPS = &st;
    return st;
}

constexpr size_t kMem = 1 << 12;
struct State {
    recomp_context ctx;
    uint8_t mem[kMem];
};
static std::mt19937_64 rng;
static uint32_t rnd() { return (uint32_t)rng(); }

static uint32_t rand_float_bits() {
    switch (rnd() % 12) {
    case 0: return 0x00000000; case 1: return 0x80000000; case 2: return 0x7F800000; case 3: return 0xFF800000;
    case 4: return 0x7FC00000 | (rnd() & 0x3FFFFF); case 5: return rnd() & 0x007FFFFF; case 6: return 0x80000000 | (rnd() & 0x007FFFFF);
    case 7: { const float c[] = {1.f, -1.f, 0.5f, 2.f, 3.f, 0.25f}; float f = c[rnd() % 6]; uint32_t u; memcpy(&u, &f, 4); return u; }
    case 8: { float f = (float)(int)(rnd() % 2000 - 1000) / 64.f; uint32_t u; memcpy(&u, &f, 4); return u; }
    default: return rnd();
    }
}
static void randomize(State& s, bool allow_prefix) {
    memset(&s.ctx, 0, sizeof s.ctx);
    for (int i = 0; i < 128; i++) { uint32_t u = rand_float_bits(); memcpy(&s.ctx.vfpu[i], &u, 4); }
    for (int i = 0; i < 16; i++) s.ctx.vfpu_ctrl[i] = rnd();
    s.ctx.vfpu_ctrl[VFPU_CTRL_SPREFIX] = 0xE4; s.ctx.vfpu_ctrl[VFPU_CTRL_TPREFIX] = 0xE4; s.ctx.vfpu_ctrl[VFPU_CTRL_DPREFIX] = 0;
    if (allow_prefix && rnd() % 100 < 30) {
        if (rnd() & 1) s.ctx.vfpu_ctrl[VFPU_CTRL_SPREFIX] = rnd() & 0xFFFFF;
        if (rnd() & 1) s.ctx.vfpu_ctrl[VFPU_CTRL_TPREFIX] = rnd() & 0xFFFFF;
        if (rnd() & 1) s.ctx.vfpu_ctrl[VFPU_CTRL_DPREFIX] = rnd() & 0xFFF;
        if (rnd() % 4 == 0) s.ctx.vfpu_ctrl[VFPU_CTRL_SPREFIX] = 0xE4 ^ (1u << (rnd() % 20));
    }
    for (int i = 1; i < 32; i++) s.ctx.r[i] = (int32_t)rnd();
    for (size_t i = 0; i < kMem; i += 4) { uint32_t u = rand_float_bits(); memcpy(s.mem + i, &u, 4); }
}
static bool same(const State& a, const State& b) {
    return !memcmp(a.ctx.vfpu, b.ctx.vfpu, sizeof a.ctx.vfpu) && !memcmp(a.ctx.vfpu_ctrl, b.ctx.vfpu_ctrl, sizeof a.ctx.vfpu_ctrl) &&
           !memcmp(a.ctx.r, b.ctx.r, sizeof a.ctx.r) && !memcmp(a.mem, b.mem, kMem);
}

struct Args { int vd, vs, vt, n, cond, rs, off, imm; };
struct Op {
    const char* name;
    std::function<void(State&, const Args&)> neu, ref;
    int kind;  // 0 vec(n 1..4), 1 mem, 2 mov-to/from, 3 quad-only
    bool bench;
};
#define P(s) (&(s).ctx), (s).mem
static std::vector<Op> ops;
#define BIN(NAME, FN, BASE) ops.push_back({#NAME, [](State& s, const Args& a){ vfpu_##NAME(P(s), a.vd, a.vs, a.vt, a.n); }, \
   [](State& s, const Args& a){ MIPSInt::FN(&rbind(&s.ctx, s.mem), MIPSOpcode(vec3(BASE, a.n, a.vd, a.vs, a.vt))); }, 0, true});
#define UN(NAME, SUB) ops.push_back({#NAME, [](State& s, const Args& a){ vfpu_##NAME(P(s), a.vd, a.vs, a.n); }, \
   [](State& s, const Args& a){ MIPSInt::Int_VV2Op(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | ((uint32_t)(SUB) << 16), a.n, a.vd, a.vs))); }, 0, true});
#define MEM(NAME, FN, MAJOR, SH) ops.push_back({#NAME, [](State& s, const Args& a){ vfpu_##NAME(P(s), a.vd, a.rs, a.off); }, \
   [](State& s, const Args& a){ uint8_t vt = a.vd; uint32_t op = ((uint32_t)(MAJOR) << 26) | ((uint32_t)a.rs << 21) | ((uint32_t)(vt & 0x1F) << 16) | \
       ((uint32_t)(uint16_t)a.off & 0xFFFCu) | SH; MIPSInt::FN(&rbind(&s.ctx, s.mem), MIPSOpcode(op)); }, 1, true});

static void init_ops() {
    BIN(vadd, Int_VecDo3, kVfpu0 | (0u << 23)) BIN(vsub, Int_VecDo3, kVfpu0 | (1u << 23)) BIN(vmul, Int_VecDo3, kVfpu1 | (0u << 23))
    BIN(vdot, Int_VDot, kVfpu1 | (1u << 23)) BIN(vscl, Int_VScl, kVfpu1 | (2u << 23))
    UN(vmov, 0) UN(vabs, 1) UN(vneg, 2) UN(vrcp, 16) UN(vrsq, 17) UN(vsqrt, 22)
    ops.push_back({"vcmp", [](State& s, const Args& a){ vfpu_vcmp(P(s), a.vs, a.vt, a.cond, a.n); },
        [](State& s, const Args& a){ uint32_t op = (kVfpu2 | sz_bits(a.n) | ((uint32_t)a.vt << 16) | ((uint32_t)a.vs << 8)) & ~0x7Fu;
            MIPSInt::Int_Vcmp(&rbind(&s.ctx, s.mem), MIPSOpcode(op | (a.cond & 0xF))); }, 0, true});
    ops.push_back({"vcmov", [](State& s, const Args& a){ vfpu_vcmov(P(s), a.vd, a.vs, a.cond, a.n); },
        [](State& s, const Args& a){ uint8_t cc = a.cond; uint32_t op = (52u << 26) | (21u << 21) | sz_bits(a.n) | ((uint32_t)(cc & 7) << 16) |
            ((uint32_t)((cc >> 3) & 1) << 19) | ((uint32_t)a.vs << 8) | a.vd; MIPSInt::Int_Vcmov(&rbind(&s.ctx, s.mem), MIPSOpcode(op)); }, 0, true});
    ops.push_back({"vzero", [](State& s, const Args& a){ vfpu_vzero(P(s), a.vd, a.n); },
        [](State& s, const Args& a){ MIPSInt::Int_VVectorInit(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | (6u << 16), a.n, a.vd, 0))); }, 0, true});
    ops.push_back({"vone", [](State& s, const Args& a){ vfpu_vone(P(s), a.vd, a.n); },
        [](State& s, const Args& a){ MIPSInt::Int_VVectorInit(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | (7u << 16), a.n, a.vd, 0))); }, 0, true});
    ops.push_back({"vidt", [](State& s, const Args& a){ vfpu_vidt(P(s), a.vd, a.n); },
        [](State& s, const Args& a){ MIPSInt::Int_Vidt(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | (3u << 16), a.n, a.vd, 0))); }, 0, true});
    ops.push_back({"vtfm4", [](State& s, const Args& a){ vfpu_vtfm4(P(s), a.vd, a.vs, a.vt); },
        [](State& s, const Args& a){ MIPSInt::Int_Vtfm(&rbind(&s.ctx, s.mem), MIPSOpcode(vec3(kVfpu5 | (3u << 23), 4, a.vd, a.vs, a.vt))); }, 3, true});
    MEM(lv_s, Int_SV, 50, ((uint32_t)(vt >> 5) & 3)) MEM(sv_s, Int_SV, 58, ((uint32_t)(vt >> 5) & 3))
    MEM(lv_q, Int_SVQ, 54, ((uint32_t)(vt >> 5) & 1)) MEM(sv_q, Int_SVQ, 62, ((uint32_t)(vt >> 5) & 1))
    ops.push_back({"mtv", [](State& s, const Args& a){ vfpu_mtv(&s.ctx, a.rs, a.vd); },
        [](State& s, const Args& a){ uint8_t d; MIPSInt::Int_Mftv(&rbind(&s.ctx, &d), MIPSOpcode((18u << 26) | (7u << 21) | ((uint32_t)a.rs << 16) | (a.vd & 0x7F))); }, 2, true});
    ops.push_back({"mfv", [](State& s, const Args& a){ vfpu_mfv(&s.ctx, a.rs, a.vd); },
        [](State& s, const Args& a){ uint8_t d; MIPSInt::Int_Mftv(&rbind(&s.ctx, &d), MIPSOpcode((18u << 26) | (3u << 21) | ((uint32_t)a.rs << 16) | (a.vd & 0x7F))); }, 2, true});
}

static Args rand_args(int kind) {
    Args a{};
    a.vd = rnd() & 0x7F; a.vs = rnd() & 0x7F; a.vt = rnd() & 0x7F; a.n = 1 + rnd() % 4; a.cond = rnd() & 0xF;
    if (kind == 3) a.n = 4;
    if (kind == 1) {
        a.rs = 1 + rnd() % 31; a.off = (int16_t)(rnd() & 0xFFFC) | (rnd() % 8 == 0 ? (rnd() & 3) : 0);
        if (rnd() % 16 == 0) a.off |= 4;   // exercises 16-byte misalignment fallback
        a.vd &= 0x7F;
    }
    if (kind == 2) a.rs = rnd() % 32;
    return a;
}

int main(int argc, char** argv) {
    long iters = argc > 1 && argv[1][0] != '-' ? atol(argv[1]) : 1000000;
    uint64_t seed = argc > 2 && argv[2][0] != '-' ? strtoull(argv[2], 0, 0) : 12345;
    bool bench = false;
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--bench")) bench = true;
    rng.seed(seed);
    init_ops();
    auto* A = new State; auto* B = new State;
    long total_bad = 0, total = 0;
    for (auto& op : ops) {
        long bad = 0;
        for (long it = 0; it < iters; it++) {
            randomize(*A, true);
            Args a = rand_args(op.kind);
            if (op.kind == 1) {   // keep addresses inside the test memory: rs := base so that base+off lands in [0,kMem)
                uint32_t target = (rnd() % (kMem / 16 - 1)) * 16 + (rnd() % 8 == 0 ? (rnd() & 3) * 4 : 0);
                A->ctx.r[a.rs] = (int32_t)(target - (uint32_t)(int32_t)(int16_t)(a.off & 0xFFFC));
            }
            memcpy(B, A, sizeof(State));
            op.neu(*A, a);
            op.ref(*B, a);
            if (!same(*A, *B)) {
                if (bad < 2 && getenv("DBG")) { for (int i=0;i<128;i++) if (A->ctx.vfpu[i]!=B->ctx.vfpu[i] && memcmp(&A->ctx.vfpu[i],&B->ctx.vfpu[i],4)) fprintf(stderr,"  idx %d new %08x ref %08x\n",i,*(uint32_t*)&A->ctx.vfpu[i],*(uint32_t*)&B->ctx.vfpu[i]); }
                if (bad < 3) fprintf(stderr, "MISMATCH %s vd=%d vs=%d vt=%d n=%d cond=%d S=%05X T=%05X D=%03X\n", op.name, a.vd, a.vs, a.vt, a.n, a.cond,
                    B->ctx.vfpu_ctrl[0], B->ctx.vfpu_ctrl[1], B->ctx.vfpu_ctrl[2]);
                bad++;
            }
            total++;
        }
        printf("%-7s %ld iters, %ld mismatches\n", op.name, iters, bad);
        total_bad += bad;
    }
    printf("TOTAL %ld cases, %ld mismatches\n", total, total_bad);
    if (bench) {
        printf("\nbench (clean prefixes, realistic registers, ns/op, old = interpreter path / new = entry point)\n");
        using clk = std::chrono::steady_clock;
        for (auto& op : ops) {
            randomize(*A, false);
            for (int i = 0; i < 128; i++) { float f = 0.37f * (i + 1) - 20.f; memcpy(&A->ctx.vfpu[i], &f, 4); }
            for (int i = 1; i < 32; i++) A->ctx.r[i] = 0x100;
            Args a{}; a.vd = 0x14; a.vs = 0x28; a.vt = 0x0c; a.n = 4; a.cond = 2; a.rs = 5; a.off = 0x40;
            const long N = 4000000;
            double t[2];
            for (int which = 0; which < 2; which++) {
                auto t0 = clk::now();
                for (long i = 0; i < N; i++) { which ? op.neu(*A, a) : op.ref(*A, a); asm volatile("" ::: "memory"); }
                t[which] = std::chrono::duration<double, std::nano>(clk::now() - t0).count() / N;
            }
            printf("%-7s old %6.2f  new %6.2f\n", op.name, t[0], t[1]);
        }
    }
    return total_bad != 0;
}
