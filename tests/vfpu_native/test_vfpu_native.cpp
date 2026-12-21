// Differential test for the native VFPU ops the recompiler emits (issue #159; vn::* in recomp.h, source
// psprecomp/crates/psp-emitter/src/vfpu_native.h). Each case runs the exact statement the emitter writes
//     { if (vn::ok(ctx->vfpu_ctrl)) vn::X(...); else vfpu_X(...); }
// against the PPSSPP interpreter run the way the old entry points ran it, and compares bit for bit: VFPU registers,
// control registers (prefixes, CC), GPRs, guest memory. Inputs: random register files with NaN (quiet / signalling,
// random payloads), +-inf, +-0, denormals, small exact values and random bits; random prefixes in 30% of the cases (the
// native code must then step aside).
//   test_vfpu_native [iters] [seed]   random registers and operands, every op x size
//   ... --exhaustive                  additionally every vd/vs/vt (and cond) combination of every size, random data
//   ... --const                       additionally a set of compile-time-constant operand instantiations (as in the
//                                     generated code, where the register numbers are literals)
//   ... --bench                       ns/op: interpreter, runtime fast path (native=1), native statement (native=2)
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
#include <functional>
#include <random>
#include <string>
#include <vector>

void psp_dump_func_ring(const char*) {}
void vfpu_native_config();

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
struct State { recomp_context ctx; uint8_t mem[kMem]; };
static std::mt19937_64 rng;
static uint32_t rnd() { return (uint32_t)rng(); }
static uint32_t rand_float_bits() {
    switch (rnd() % 13) {
    case 0: return 0x00000000; case 1: return 0x80000000; case 2: return 0x7F800000; case 3: return 0xFF800000;
    case 4: return 0x7FC00000 | (rnd() & 0x3FFFFF); case 5: return rnd() & 0x007FFFFF; case 6: return 0x80000000 | (rnd() & 0x007FFFFF);
    case 7: { const float c[] = {1.f, -1.f, 0.5f, 2.f, 3.f, 0.25f}; float f = c[rnd() % 6]; uint32_t u; memcpy(&u, &f, 4); return u; }
    case 8: { float f = (float)(int)(rnd() % 2000 - 1000) / 64.f; uint32_t u; memcpy(&u, &f, 4); return u; }
    case 9: return 0x7F800000 | (1 + (rnd() & 0x3FFFFE)) | (rnd() & 0x80000000);   // signalling NaN, either sign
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

struct Args { int vd, vs, vt, n, cond, rs, off; };
// kind: 0 vector n 1..4, 1 memory, 2 mtv/mfv, 3 4-wide only, 4 matrix n 2..4
struct Op { const char* name; std::function<void(State&, const Args&)> neu, ref; int kind; };
static std::vector<Op> ops;
#define CTX recomp_context* ctx = &s.ctx; uint8_t* rdram = s.mem; (void)rdram;
// The emitter's statements (crates/psp-emitter/src/vfpu.rs), with the operands as variables.
#define BIN(NAME, FN, BASE) ops.push_back({#NAME, [](State& s, const Args& a){ CTX \
        { if (vn::ok(ctx->vfpu_ctrl)) vn::NAME(ctx->vfpu, a.vd, a.vs, a.vt, a.n); else vfpu_##NAME(ctx, rdram, a.vd, a.vs, a.vt, a.n); } }, \
    [](State& s, const Args& a){ MIPSInt::FN(&rbind(&s.ctx, s.mem), MIPSOpcode(vec3(BASE, a.n, a.vd, a.vs, a.vt))); }, 0});
// vadd / vsub / vmul / vscl: taken with any D prefix too (S / T clear).
#define BIND(NAME, FN, BASE) ops.push_back({#NAME, [](State& s, const Args& a){ CTX \
        { if (vn::okst(ctx->vfpu_ctrl)) vn::NAME(ctx->vfpu, ctx->vfpu_ctrl, a.vd, a.vs, a.vt, a.n); else vfpu_##NAME(ctx, rdram, a.vd, a.vs, a.vt, a.n); } }, \
    [](State& s, const Args& a){ MIPSInt::FN(&rbind(&s.ctx, s.mem), MIPSOpcode(vec3(BASE, a.n, a.vd, a.vs, a.vt))); }, 0});
#define UN(NAME, SUB) ops.push_back({#NAME, [](State& s, const Args& a){ CTX \
        { if (vn::ok(ctx->vfpu_ctrl)) vn::NAME(ctx->vfpu, a.vd, a.vs, a.n); else vfpu_##NAME(ctx, rdram, a.vd, a.vs, a.n); } }, \
    [](State& s, const Args& a){ MIPSInt::Int_VV2Op(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | ((uint32_t)(SUB) << 16), a.n, a.vd, a.vs))); }, 0});
#define MEM(NAME, FN, MAJOR, SH) ops.push_back({#NAME, [](State& s, const Args& a){ CTX \
        { if (!(vn::on() && vn::NAME(ctx->vfpu, rdram, ctx->r[a.rs], a.vd, (int16_t)a.off))) vfpu_##NAME(ctx, rdram, a.vd, a.rs, (int16_t)a.off); } }, \
    [](State& s, const Args& a){ uint8_t vt = a.vd; uint32_t op = ((uint32_t)(MAJOR) << 26) | ((uint32_t)a.rs << 21) | ((uint32_t)(vt & 0x1F) << 16) | \
       ((uint32_t)(uint16_t)a.off & 0xFFFCu) | SH; MIPSInt::FN(&rbind(&s.ctx, s.mem), MIPSOpcode(op)); }, 1});

static void init_ops() {
    BIND(vadd, Int_VecDo3, kVfpu0 | (0u << 23)) BIND(vsub, Int_VecDo3, kVfpu0 | (1u << 23)) BIND(vmul, Int_VecDo3, kVfpu1 | (0u << 23))
    BIN(vdot, Int_VDot, kVfpu1 | (1u << 23)) BIND(vscl, Int_VScl, kVfpu1 | (2u << 23))
    BIN(vdiv, Int_VecDo3, kVfpu0 | (7u << 23))
    BIN(vmin, Int_Vminmax, kVfpu2 | (2u << 23)) BIN(vmax, Int_Vminmax, kVfpu2 | (3u << 23))
    UN(vmov, 0) UN(vabs, 1) UN(vneg, 2)
    ops.push_back({"vocp", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vocp(ctx->vfpu, a.vd, a.vs, a.n); else vfpu_vocp(ctx, rdram, a.vd, a.vs, a.n); } },
        [](State& s, const Args& a){ MIPSInt::Int_Vocp(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | (2u << 21) | (4u << 16), a.n, a.vd, a.vs))); }, 0});
    ops.push_back({"vcst", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vcst(ctx->vfpu, a.vd, a.vt & 31, a.n); else vfpu_vcst(ctx, rdram, a.vd, a.vt & 31, a.n); } },
        [](State& s, const Args& a){ MIPSInt::Int_Vcst(&rbind(&s.ctx, s.mem), MIPSOpcode(kVfpu4 | (3u << 21) | ((uint32_t)(a.vt & 31) << 16) | sz_bits(a.n) | a.vd)); }, 0});
    ops.push_back({"vcrsp", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vcrsp(ctx->vfpu, a.vd, a.vs, a.vt); else vfpu_vcrsp(ctx, rdram, a.vd, a.vs, a.vt); } },
        [](State& s, const Args& a){ MIPSInt::Int_CrossQuat(&rbind(&s.ctx, s.mem), MIPSOpcode(vec3(kVfpu5 | (5u << 23), 3, a.vd, a.vs, a.vt))); }, 5});
    ops.push_back({"vcmp", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vcmp(ctx->vfpu, ctx->vfpu_ctrl, a.vs, a.vt, a.cond & 0xF, a.n); else vfpu_vcmp(ctx, rdram, a.vs, a.vt, a.cond, a.n); } },
        [](State& s, const Args& a){ uint32_t op = (kVfpu2 | sz_bits(a.n) | ((uint32_t)a.vt << 16) | ((uint32_t)a.vs << 8)) & ~0x7Fu;
            MIPSInt::Int_Vcmp(&rbind(&s.ctx, s.mem), MIPSOpcode(op | (a.cond & 0xF))); }, 0});
    ops.push_back({"vcmov", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vcmov(ctx->vfpu, ctx->vfpu_ctrl, a.vd, a.vs, a.cond & 0xF, a.n); else vfpu_vcmov(ctx, rdram, a.vd, a.vs, a.cond, a.n); } },
        [](State& s, const Args& a){ uint8_t cc = a.cond; uint32_t op = (52u << 26) | (21u << 21) | sz_bits(a.n) | ((uint32_t)(cc & 7) << 16) |
            ((uint32_t)((cc >> 3) & 1) << 19) | ((uint32_t)a.vs << 8) | a.vd; MIPSInt::Int_Vcmov(&rbind(&s.ctx, s.mem), MIPSOpcode(op)); }, 0});
    ops.push_back({"vzero", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vfill(ctx->vfpu, a.vd, a.n, 0.0f); else vfpu_vzero(ctx, rdram, a.vd, a.n); } },
        [](State& s, const Args& a){ MIPSInt::Int_VVectorInit(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | (6u << 16), a.n, a.vd, 0))); }, 0});
    ops.push_back({"vone", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vfill(ctx->vfpu, a.vd, a.n, 1.0f); else vfpu_vone(ctx, rdram, a.vd, a.n); } },
        [](State& s, const Args& a){ MIPSInt::Int_VVectorInit(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | (7u << 16), a.n, a.vd, 0))); }, 0});
    ops.push_back({"vidt", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vidt(ctx->vfpu, a.vd, a.n); else vfpu_vidt(ctx, rdram, a.vd, a.n); } },
        [](State& s, const Args& a){ MIPSInt::Int_Vidt(&rbind(&s.ctx, s.mem), MIPSOpcode(vec2(kVfpu4 | (3u << 16), a.n, a.vd, 0))); }, 0});
    ops.push_back({"vtfm4", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vtfm4(ctx->vfpu, a.vd, a.vs, a.vt); else vfpu_vtfm4(ctx, rdram, a.vd, a.vs, a.vt); } },
        [](State& s, const Args& a){ MIPSInt::Int_Vtfm(&rbind(&s.ctx, s.mem), MIPSOpcode(vec3(kVfpu5 | (3u << 23), 4, a.vd, a.vs, a.vt))); }, 3});
    ops.push_back({"vmmul", [](State& s, const Args& a){ CTX
            { if (vn::ok(ctx->vfpu_ctrl)) vn::vmmul(ctx->vfpu, a.vd, a.vs, a.vt, a.n); else vfpu_vmmul(ctx, rdram, a.vd, a.vs, a.vt, a.n); } },
        [](State& s, const Args& a){ MIPSInt::Int_Vmmul(&rbind(&s.ctx, s.mem), MIPSOpcode(vec3(kVfpu5 | (0u << 23), a.n, a.vd, a.vs, a.vt))); }, 4});
    MEM(lv_s, Int_SV, 50, ((uint32_t)(vt >> 5) & 3)) MEM(sv_s, Int_SV, 58, ((uint32_t)(vt >> 5) & 3))
    MEM(lv_q, Int_SVQ, 54, ((uint32_t)(vt >> 5) & 1)) MEM(sv_q, Int_SVQ, 62, ((uint32_t)(vt >> 5) & 1))
    ops.push_back({"mtv", [](State& s, const Args& a){ CTX
            { if (vn::on()) std::memcpy(&ctx->vfpu[vn::ix(1, a.vd & 0x7F, 0)], &ctx->r[a.rs], 4); else vfpu_mtv(ctx, a.rs, a.vd); } },
        [](State& s, const Args& a){ uint8_t d; MIPSInt::Int_Mftv(&rbind(&s.ctx, &d), MIPSOpcode((18u << 26) | (7u << 21) | ((uint32_t)a.rs << 16) | (a.vd & 0x7F))); }, 2});
    ops.push_back({"mfv", [](State& s, const Args& a){ CTX
            if (a.rs != 0) { if (vn::on()) std::memcpy(&ctx->r[a.rs], &ctx->vfpu[vn::ix(1, a.vd & 0x7F, 0)], 4); else vfpu_mfv(ctx, a.rs, a.vd); }
            else vfpu_mfv(ctx, a.rs, a.vd); },   // the emitter writes the plain call for rt == 0
        [](State& s, const Args& a){ uint8_t d; MIPSInt::Int_Mftv(&rbind(&s.ctx, &d), MIPSOpcode((18u << 26) | (3u << 21) | ((uint32_t)a.rs << 16) | (a.vd & 0x7F))); }, 2});
}

static void mem_args(State& A, Args& a) {   // keep base + offset inside the test memory; sometimes misaligned
    a.rs = 1 + rnd() % 31;
    a.off = (int16_t)(rnd() & 0xFFFC) | (rnd() % 8 == 0 ? (rnd() & 3) : 0);
    if (rnd() % 16 == 0) a.off |= 4;
    uint32_t target = (rnd() % (kMem / 16 - 1)) * 16 + (rnd() % 8 == 0 ? (rnd() & 3) * 4 : 0);
    A.ctx.r[a.rs] = (int32_t)(target - (uint32_t)(int32_t)(int16_t)(a.off & 0xFFFC));
}
static Args rand_args(int kind) {
    Args a{};
    a.vd = rnd() & 0x7F; a.vs = rnd() & 0x7F; a.vt = rnd() & 0x7F; a.n = 1 + rnd() % 4; a.cond = rnd() & 0xF;
    if (kind == 3) a.n = 4;
    if (kind == 4) a.n = 2 + rnd() % 3;
    if (kind == 5) a.n = 3;
    if (kind == 2) a.rs = rnd() % 32;
    return a;
}

static State *A, *B;
static long g_bad = 0, g_total = 0;
static bool run_case(const Op& op, Args a, bool prefix) {
    randomize(*A, prefix);
    if (op.kind == 1) mem_args(*A, a);
    memcpy(B, A, sizeof(State));
    op.neu(*A, a);
    op.ref(*B, a);
    g_total++;
    if (same(*A, *B)) return true;
    if (g_bad < 10)
        fprintf(stderr, "MISMATCH %s vd=%d vs=%d vt=%d n=%d cond=%d rs=%d off=%d S=%05X T=%05X D=%03X\n", op.name, a.vd, a.vs, a.vt, a.n,
                a.cond, a.rs, a.off, B->ctx.vfpu_ctrl[0], B->ctx.vfpu_ctrl[1], B->ctx.vfpu_ctrl[2]);
    g_bad++;
    return false;
}

// Compile-time-constant operands, as the generated code has them.
template <int VD, int VS, int VT, int N, int COND>
static long const_cases(long iters) {
    long bad = 0;
    for (long it = 0; it < iters; it++) {
        for (int k = 0; k < 12; k++) {
            randomize(*A, true);
            memcpy(B, A, sizeof(State));
            recomp_context* ctx = &A->ctx; uint8_t* rdram = A->mem;
            Args a{VD, VS, VT, N, COND, 0, 0};
            const char* nm = "";
            switch (k) {
            case 0: nm = "vadd"; { if (vn::okst(ctx->vfpu_ctrl)) vn::vadd(ctx->vfpu, ctx->vfpu_ctrl, VD, VS, VT, N); else vfpu_vadd(ctx, rdram, VD, VS, VT, N); } break;
            case 1: nm = "vsub"; { if (vn::okst(ctx->vfpu_ctrl)) vn::vsub(ctx->vfpu, ctx->vfpu_ctrl, VD, VS, VT, N); else vfpu_vsub(ctx, rdram, VD, VS, VT, N); } break;
            case 2: nm = "vmul"; { if (vn::okst(ctx->vfpu_ctrl)) vn::vmul(ctx->vfpu, ctx->vfpu_ctrl, VD, VS, VT, N); else vfpu_vmul(ctx, rdram, VD, VS, VT, N); } break;
            case 3: nm = "vdot"; { if (vn::ok(ctx->vfpu_ctrl)) vn::vdot(ctx->vfpu, VD, VS, VT, N); else vfpu_vdot(ctx, rdram, VD, VS, VT, N); } break;
            case 4: nm = "vscl"; { if (vn::okst(ctx->vfpu_ctrl)) vn::vscl(ctx->vfpu, ctx->vfpu_ctrl, VD, VS, VT, N); else vfpu_vscl(ctx, rdram, VD, VS, VT, N); } break;
            case 5: nm = "vcmp"; { if (vn::ok(ctx->vfpu_ctrl)) vn::vcmp(ctx->vfpu, ctx->vfpu_ctrl, VS, VT, COND, N); else vfpu_vcmp(ctx, rdram, VS, VT, COND, N); } break;
            case 6: nm = "vcmov"; { if (vn::ok(ctx->vfpu_ctrl)) vn::vcmov(ctx->vfpu, ctx->vfpu_ctrl, VD, VS, COND, N); else vfpu_vcmov(ctx, rdram, VD, VS, COND, N); } break;
            case 7: nm = "vtfm4"; { if (vn::ok(ctx->vfpu_ctrl)) vn::vtfm4(ctx->vfpu, VD, VS, VT); else vfpu_vtfm4(ctx, rdram, VD, VS, VT); } break;
            case 9: nm = "vdiv"; { if (vn::ok(ctx->vfpu_ctrl)) vn::vdiv(ctx->vfpu, VD, VS, VT, N); else vfpu_vdiv(ctx, rdram, VD, VS, VT, N); } break;
            case 10: nm = "vmax"; { if (vn::ok(ctx->vfpu_ctrl)) vn::vmax(ctx->vfpu, VD, VS, VT, N); else vfpu_vmax(ctx, rdram, VD, VS, VT, N); } break;
            case 11: nm = "vcrsp"; { if (vn::ok(ctx->vfpu_ctrl)) vn::vcrsp(ctx->vfpu, VD, VS, VT); else vfpu_vcrsp(ctx, rdram, VD, VS, VT); } break;
            case 8: nm = "vmmul"; if (N < 2) continue; { if (vn::ok(ctx->vfpu_ctrl)) vn::vmmul(ctx->vfpu, VD, VS, VT, N); else vfpu_vmmul(ctx, rdram, VD, VS, VT, N); } break;
            }
            for (auto& op : ops)
                if (!strcmp(op.name, nm)) op.ref(*B, a);
            g_total++;
            if (!same(*A, *B)) {
                if (g_bad < 10) fprintf(stderr, "MISMATCH const %s vd=%d vs=%d vt=%d n=%d cond=%d\n", nm, VD, VS, VT, N, COND);
                g_bad++; bad++;
            }
        }
    }
    return bad;
}

int main(int argc, char** argv) {
    long iters = argc > 1 && argv[1][0] != '-' ? atol(argv[1]) : 1000000;
    uint64_t seed = argc > 2 && argv[2][0] != '-' ? strtoull(argv[2], 0, 0) : 12345;
    bool bench = false, exhaustive = false, cst = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--bench")) bench = true;
        if (!strcmp(argv[i], "--exhaustive")) exhaustive = true;
        if (!strcmp(argv[i], "--const")) cst = true;
    }
    vfpu_native_config();
    if (g_vfpu_native != 2) { fprintf(stderr, "PSPRECOMP_VFPU_NATIVE must be 2 (default) for this test\n"); return 2; }
    rng.seed(seed);
    init_ops();
    A = new State; B = new State;
    for (auto& op : ops) {
        const long before = g_bad;
        for (long it = 0; it < iters; it++) run_case(op, rand_args(op.kind), true);
        printf("%-6s random      %9ld cases, %ld mismatches\n", op.name, iters, g_bad - before);
    }
    if (exhaustive) {
        for (auto& op : ops) {
            const long before = g_bad, t0 = g_total;
            if (op.kind == 1 || op.kind == 2) {   // every vt / rs, many offsets
                for (int vt = 0; vt < 128; vt++)
                    for (int k = 0; k < 2000; k++) { Args a = rand_args(op.kind); a.vd = vt; if (op.kind == 2) a.rs = k % 32; run_case(op, a, false); }
            } else {
                const int n0 = op.kind == 3 ? 4 : op.kind == 4 ? 2 : op.kind == 5 ? 3 : 1;
                const int n1 = op.kind == 5 ? 3 : 4;
                const bool one_src = !strcmp(op.name, "vmov") || !strcmp(op.name, "vabs") || !strcmp(op.name, "vneg") || !strcmp(op.name, "vcmov") ||
                                     !strcmp(op.name, "vocp");
                const bool is_cst = !strcmp(op.name, "vcst");
                const bool no_src0 = false; (void)no_src0;
                const bool no_src = !strcmp(op.name, "vzero") || !strcmp(op.name, "vone") || !strcmp(op.name, "vidt");
                const bool is_cmp = !strcmp(op.name, "vcmp");
                for (int n = n0; n <= n1; n++)
                    for (int x = 0; x < 128; x++)
                        for (int y = 0; y < (no_src ? 1 : 128); y++)
                            for (int z = 0; z < (is_cst ? 32 : no_src || one_src ? (one_src ? 16 : 1) : 128); z++) {
                                if (is_cst && y) break;
                                Args a{};
                                a.n = n;
                                if (is_cmp) { a.vs = x; a.vt = y; a.cond = z & 15; if (z >= 16) continue; }
                                else if (one_src) { a.vd = x; a.vs = y; a.cond = z; }
                                else { a.vd = x; a.vs = y; a.vt = z; }
                                if (no_src) a.vd = x;
                                if (is_cst) { a.vd = x; a.vt = z; }
                                run_case(op, a, false);
                            }
            }
            printf("%-6s exhaustive  %9ld cases, %ld mismatches\n", op.name, g_total - t0, g_bad - before);
        }
    }
    if (cst) {
        long b = 0, t0 = g_total;
        const long k = iters / 50 + 1;
        b += const_cases<0x00, 0x04, 0x08, 4, 2>(k);  b += const_cases<0x05, 0x04, 0x24, 1, 1>(k);
        b += const_cases<0x14, 0x28, 0x0C, 4, 6>(k);  b += const_cases<0x30, 0x30, 0x10, 3, 3>(k);
        b += const_cases<0x61, 0x40, 0x21, 2, 5>(k);  b += const_cases<0x7F, 0x7E, 0x3D, 3, 8>(k);
        b += const_cases<0x22, 0x22, 0x22, 4, 14>(k); b += const_cases<0x1C, 0x3C, 0x5C, 2, 13>(k);
        b += const_cases<0x0B, 0x6B, 0x4B, 1, 11>(k); b += const_cases<0x20, 0x00, 0x60, 4, 9>(k);
        printf("const  instantiations %9ld cases, %ld mismatches\n", g_total - t0, b);
    }
    printf("TOTAL %ld cases, %ld mismatches\n", g_total, g_bad);
    if (bench) {
        printf("\nbench (clean prefixes, realistic registers, 4-wide, ns/op: interp = PPSSPP interpreter, fast = native=1 entry call, native = emitted statement)\n");
        using clk = std::chrono::steady_clock;
        for (auto& op : ops) {
            randomize(*A, false);
            for (int i = 0; i < 128; i++) { float f = 0.37f * (i + 1) - 20.f; memcpy(&A->ctx.vfpu[i], &f, 4); }
            for (int i = 1; i < 32; i++) A->ctx.r[i] = 0x100;
            Args a{}; a.vd = 0x14; a.vs = 0x28; a.vt = 0x0c; a.n = op.kind == 4 ? 3 : 4; a.cond = 2; a.rs = 5; a.off = 0x40;
            const long N = 2000000;
            double t[3];
            for (int which = 0; which < 3; which++) {
                g_vfpu_native = which == 2 ? 2 : 1;
                auto t0 = clk::now();
                for (long i = 0; i < N; i++) { which ? op.neu(*A, a) : op.ref(*A, a); asm volatile("" ::: "memory"); }
                t[which] = std::chrono::duration<double, std::nano>(clk::now() - t0).count() / N;
            }
            g_vfpu_native = 2;
            printf("%-6s interp %6.2f  fast %6.2f  native %6.2f\n", op.name, t[0], t[1], t[2]);
        }
    }
    return g_bad != 0;
}
