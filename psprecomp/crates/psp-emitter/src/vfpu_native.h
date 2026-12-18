// ---------------------------------------------------------------------------
// Native VFPU ops (issue #159). Pasted into recomp.h by the emitter (crates/psp-emitter/src/vfpu_native.h).
//
// The emitter writes, for the common VFPU ops, straight C++ guarded by vn::ok(ctx->vfpu_ctrl):
//     if (vn::ok(ctx->vfpu_ctrl)) vn::vadd(ctx->vfpu, 0x01, 0x02, 0x03, 4); else vfpu_vadd(ctx, rdram, 0x01, 0x02, 0x03, 4);
// vn::ok is true when no prefix is pending (S == T == 0xE4, D == 0: the state every interpreter op leaves behind, and
// then all of the interpreter's prefix machinery is the identity) and native code is on (PSPRECOMP_VFPU_NATIVE, see
// g_vfpu_native). Otherwise the old call runs (the runtime's fast path or PPSSPP's interpreter), unchanged.
// Every function here is the interpreter's result bit for bit in that state: same register layout (vfpu[mtx*16 + col*4
// + row]), same operation order, the same vfpu_dot for dot products (with the interpreter's NaN / denormal fix-up), no
// contraction (-ffp-contract=off). runtime/tests/vfpu_native checks each one against the interpreter.
// The register numbers are constants in the generated code, so all index arithmetic below folds away.
// ---------------------------------------------------------------------------
extern int g_vfpu_native;  // 0: every VFPU op calls the interpreter (PSPRECOMP_VFPU_NATIVE=0); 1: fast paths only; 2: + native code
float vfpu_native_dot(const float* s, const float* t);  // PPSSPP vfpu_dot + the interpreter's NaN / denormal fix-up
float vfpu_native_dot_raw(const float* s, const float* t);  // PPSSPP vfpu_dot as it is (vcrsp has no fix-up)
extern const float cst_constants[32];  // PPSSPP's vcst table (vfpu_ppsspp)

#if defined(__GNUC__) || defined(__clang__)
#define VN_INL static inline __attribute__((always_inline))
#define VN_LIKELY(x) __builtin_expect(!!(x), 1)
#else
#define VN_INL static inline
#define VN_LIKELY(x) (x)
#endif

namespace vn {

VN_INL bool ok(const uint32_t* c) {
    return VN_LIKELY((g_vfpu_native == 2) & (c[0] == 0xE4u) & (c[1] == 0xE4u) & (c[2] == 0u));
}
// S and T clear, any D prefix (vadd / vsub / vmul / vscl apply it: saturation, then the write mask; then it is eaten).
VN_INL bool okst(const uint32_t* c) {
    return VN_LIKELY((g_vfpu_native == 2) & (c[0] == 0xE4u) & (c[1] == 0xE4u));
}
// lv / sv / mtv / mfv do not depend on (or eat) a prefix.
VN_INL bool on() { return VN_LIKELY(g_vfpu_native == 2); }

// Operand order pinned (two NaNs: the result is one operand's NaN, chosen by order): a copy of runtime/include/
// psp_vfpu_fop.h, which the interpreter and the runtime fast paths use. Keep the two identical.
#if defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
VN_INL float fadd(float a, float b) { float r; __asm__("fadd %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b)); return r; }
VN_INL float fmul(float a, float b) { float r; __asm__("fmul %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b)); return r; }
#elif (defined(__x86_64__) || defined(__i386__)) && defined(__SSE2__) && (defined(__GNUC__) || defined(__clang__))
VN_INL float fadd(float a, float b) { __asm__("addss %1, %0" : "+x"(a) : "x"(b)); return a; }
VN_INL float fmul(float a, float b) { __asm__("mulss %1, %0" : "+x"(a) : "x"(b)); return a; }
#else
VN_INL float fadd(float a, float b) { return a + b; }
VN_INL float fmul(float a, float b) { return a * b; }
#endif
VN_INL uint32_t bits(float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; }
VN_INL float fbits(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }

// vfpu index of lane i of an n-lane vector register (ReadVector / WriteVector; n == 1: voffset).
VN_INL int ix(int n, int reg, int i) {
    const int mtx = (reg >> 2) & 7, col = reg & 3;
    if (n == 1) return mtx * 16 + col * 4 + ((reg >> 5) & 3);
    const int row = n == 3 ? (reg >> 6) & 1 : (reg >> 5) & 2;
    return ((reg >> 5) & 1) ? mtx * 16 + col + ((row + i) & 3) * 4 : mtx * 16 + col * 4 + ((row + i) & 3);
}
VN_INL void rd(const float* v, float* o, int n, int reg) { for (int i = 0; i < n; i++) o[i] = v[ix(n, reg, i)]; }
VN_INL void wr(float* v, const float* o, int n, int reg) { for (int i = 0; i < n; i++) v[ix(n, reg, i)] = o[i]; }
// ApplyPrefixD (saturation: 1 = [0, 1], 3 = [-1, 1], vfpu_clamp keeps NaN) + WriteVector's write mask + EatPrefixes'
// D reset, for a D prefix that is not 0. S / T are 0xE4 already.
VN_INL float clampf(float x, float lo, float hi) { return x >= hi ? hi : (x <= lo ? lo : x); }
VN_INL void wr_d(float* v, uint32_t* c, float* o, int n, int reg) {
    const uint32_t d = c[2];
    for (int i = 0; i < n; i++) {
        const int sat = (d >> (i * 2)) & 3;
        if (sat == 1) o[i] = clampf(o[i], 0.0f, 1.0f);
        else if (sat == 3) o[i] = clampf(o[i], -1.0f, 1.0f);
    }
    for (int i = 0; i < n; i++)
        if (!((d >> (8 + i)) & 1)) v[ix(n, reg, i)] = o[i];
    c[2] = 0;
}
VN_INL void wr2(float* v, uint32_t* c, float* o, int n, int reg) {
    if (VN_LIKELY(c[2] == 0)) wr(v, o, n, reg);
    else wr_d(v, c, o, n, reg);
}

// ---- vadd / vsub / vmul (Int_VecDo3)
VN_INL void vadd(float* v, uint32_t* c, int vd, int vs, int vt, int n) {
    float s[4], t[4], d[4];
    rd(v, s, n, vs); rd(v, t, n, vt);
    for (int i = 0; i < n; i++) d[i] = fadd(s[i], t[i]);
    wr2(v, c, d, n, vd);
}
VN_INL void vsub(float* v, uint32_t* c, int vd, int vs, int vt, int n) {
    float s[4], t[4], d[4];
    rd(v, s, n, vs); rd(v, t, n, vt);
    for (int i = 0; i < n; i++) d[i] = s[i] - t[i];
    wr2(v, c, d, n, vd);
}
VN_INL void vmul(float* v, uint32_t* c, int vd, int vs, int vt, int n) {
    float s[4], t[4], d[4];
    rd(v, s, n, vs); rd(v, t, n, vt);
    for (int i = 0; i < n; i++) d[i] = fmul(s[i], t[i]);
    wr2(v, c, d, n, vd);
}
// ---- vscl (Int_VScl)
VN_INL void vscl(float* v, uint32_t* c, int vd, int vs, int vt, int n) {
    float s[4], d[4];
    rd(v, s, n, vs);
    const float k = v[ix(1, vt, 0)];
    for (int i = 0; i < n; i++) d[i] = fmul(s[i], k);
    wr2(v, c, d, n, vd);
}
// ---- vdiv (Int_VecDo3 op 7, no prefix)
VN_INL void vdiv(float* v, int vd, int vs, int vt, int n) {
    float s[4], t[4], d[4];
    rd(v, s, n, vs); rd(v, t, n, vt);
    for (int i = 0; i < n; i++) d[i] = s[i] / t[i];
    wr(v, d, n, vd);
}
// ---- vmin / vmax (Int_Vminmax: ordered by vfpu_minmax_key, raw bits move)
VN_INL int32_t mmkey(uint32_t x) {
    if ((x & 0x7F800000u) == 0) return 0;
    return (int32_t)(x ^ ((uint32_t)((int32_t)x >> 31) >> 1));
}
VN_INL void vmin(float* v, int vd, int vs, int vt, int n) {
    float s[4], t[4], d[4];
    rd(v, s, n, vs); rd(v, t, n, vt);
    for (int i = 0; i < n; i++) d[i] = mmkey(bits(s[i])) < mmkey(bits(t[i])) ? s[i] : t[i];
    wr(v, d, n, vd);
}
VN_INL void vmax(float* v, int vd, int vs, int vt, int n) {
    float s[4], t[4], d[4];
    rd(v, s, n, vs); rd(v, t, n, vt);
    for (int i = 0; i < n; i++) d[i] = mmkey(bits(s[i])) > mmkey(bits(t[i])) ? s[i] : t[i];
    wr(v, d, n, vd);
}
// ---- vcst (Int_Vcst, no prefix)
VN_INL void vcst(float* v, int vd, int k, int n) {
    const float x = cst_constants[k & 31];
    const float d[4] = {x, x, x, x};
    wr(v, d, n, vd);
}
// ---- vocp (Int_Vocp, no prefix: s negated by the forced S prefix, t = 1.0 by the forced T prefix)
VN_INL void vocp(float* v, int vd, int vs, int n) {
    float s[4], d[4];
    rd(v, s, n, vs);
    for (int i = 0; i < n; i++) {
        const uint32_t u = bits(s[i]) ^ 0x80000000u;
        const float ns = fbits(u);
        const bool nan = ((u & 0x7F800000u) == 0x7F800000u) && (u & 0x7FFFFFu);
        d[i] = nan ? fbits(u & 0x7FFFFFFFu) : 1.0f + ns;
    }
    wr(v, d, n, vd);
}
// ---- vcrsp.t (Int_CrossQuat, 3 lanes, no prefix). s / t zero-padded; the third lane's T prefix is forced to
// (y, -x, w, z) over the padded quad.
VN_INL void vcrsp(float* v, int vd, int vs, int vt) {
    float s[4] = {0.0f, 0.0f, 0.0f, 0.0f}, t[4] = {0.0f, 0.0f, 0.0f, 0.0f}, d[3];
    rd(v, s, 3, vs); rd(v, t, 3, vt);
    const float t0[4] = {0.0f, t[2], -t[1], 0.0f};
    const float t1[4] = {-t[2], 0.0f, t[0], 0.0f};
    d[0] = vfpu_native_dot_raw(s, t0);
    d[1] = vfpu_native_dot_raw(s, t1);
    const float t2[4] = {t[1], fbits(bits(t[0]) ^ 0x80000000u), t[3], t[2]};
    d[2] = vfpu_native_dot_raw(s, t2);
    wr(v, d, 3, vd);
}
// ---- vdot (Int_VDot: s / t zero-padded to 4 lanes)
VN_INL void vdot(float* v, int vd, int vs, int vt, int n) {
    float s[4] = {0.0f, 0.0f, 0.0f, 0.0f}, t[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    rd(v, s, n, vs); rd(v, t, n, vt);
    v[ix(1, vd, 0)] = vfpu_native_dot(s, t);
}
// ---- vmov / vabs / vneg (Int_VV2Op 0/1/2)
VN_INL void vmov(float* v, int vd, int vs, int n) {
    float s[4];
    rd(v, s, n, vs);
    wr(v, s, n, vd);
}
VN_INL void vabs(float* v, int vd, int vs, int n) {
    float s[4];
    rd(v, s, n, vs);
    for (int i = 0; i < n; i++) s[i] = fbits(bits(s[i]) & 0x7FFFFFFFu);
    wr(v, s, n, vd);
}
VN_INL void vneg(float* v, int vd, int vs, int n) {
    float s[4];
    rd(v, s, n, vs);
    for (int i = 0; i < n; i++) s[i] = fbits(bits(s[i]) ^ 0x80000000u);
    wr(v, s, n, vd);
}
// ---- vzero / vone (Int_VVectorInit), vidt (Int_Vidt)
VN_INL void vfill(float* v, int vd, int n, float k) {
    const float d[4] = {k, k, k, k};
    wr(v, d, n, vd);
}
VN_INL void vidt(float* v, int vd, int n) {
    const int offmask = n == 4 || n == 3 ? 3 : 1;
    const int off = vd & offmask;
    float d[4];
    for (int i = 0; i < 4; i++) d[i] = off == (i & offmask) ? 1.0f : 0.0f;
    wr(v, d, n, vd);
}
// ---- vcmp (Int_Vcmp). cond is a constant in the generated code: the switch folds.
VN_INL void vcmp(const float* v, uint32_t* c, int vs, int vt, int cond, int n) {
    float s[4], t[4];
    rd(v, s, n, vs); rd(v, t, n, vt);
    int cc = 0, or_val = 0, and_val = 1, affected = (1 << 4) | (1 << 5);
    for (int i = 0; i < n; i++) {
        const uint32_t u = bits(s[i]);
        const bool nan = ((u & 0x7F800000u) == 0x7F800000u) && (u & 0x7FFFFFu);
        const bool inf = u == 0x7F800000u || u == 0xFF800000u;
        const bool naninf = (u & 0x7F800000u) == 0x7F800000u;
        int r;
        switch (cond & 0xF) {
        case 0: r = 0; break;                                  // FL
        case 1: r = s[i] == t[i]; break;                       // EQ
        case 2: r = s[i] < t[i]; break;                        // LT
        case 3: r = s[i] <= t[i]; break;                       // LE
        case 4: r = 1; break;                                  // TR
        case 5: r = s[i] != t[i]; break;                       // NE
        case 6: r = s[i] >= t[i]; break;                       // GE
        case 7: r = s[i] > t[i]; break;                        // GT
        case 8: r = s[i] == 0.0f || s[i] == -0.0f; break;      // EZ
        case 9: r = nan; break;                                // EN
        case 10: r = inf; break;                               // EI
        case 11: r = naninf; break;                            // ES
        case 12: r = s[i] != 0; break;                         // NZ
        case 13: r = !nan; break;                              // NN
        case 14: r = !inf; break;                              // NI
        default: r = !naninf; break;                           // NS
        }
        cc |= r << i;
        or_val |= r;
        and_val &= r;
        affected |= 1 << i;
    }
    c[3] = (c[3] & ~(uint32_t)affected) | ((uint32_t)(cc | (or_val << 4) | (and_val << 5)) & (uint32_t)affected);
}
// ---- vcmov (Int_Vcmov); cc = imm3 | (tf << 3) as the emitter packs it
VN_INL void vcmov(float* v, const uint32_t* c, int vd, int vs, int cc, int n) {
    const int tf = (cc >> 3) & 1, imm3 = cc & 7;
    float s[4], d[4];
    rd(v, s, n, vs);
    rd(v, d, n, vd);
    const int CC = (int)c[3];
    if (imm3 == 6) {
        for (int i = 0; i < n; i++)
            if (((CC >> i) & 1) == !tf) d[i] = s[i];
    } else if (((CC >> imm3) & 1) == !tf) {
        for (int i = 0; i < n; i++) d[i] = s[i];
    }
    wr(v, d, n, vd);
}
// ---- vtfm4 (Int_Vtfm, 4x4 matrix times a 4-vector, no prefix)
VN_INL void mread(const float* v, float* m, int side, int reg) {   // ReadMatrix: m[j*4 + i]
    const int mtx = (reg >> 2) & 7, col = reg & 3, transpose = (reg >> 5) & 1;
    const int row = side == 3 ? (reg >> 6) & 1 : (reg >> 5) & 2;
    const float* b = v + mtx * 16;
    for (int j = 0; j < side; j++)
        for (int i = 0; i < side; i++)
            m[j * 4 + i] = transpose ? b[((row + i) & 3) * 4 + ((col + j) & 3)] : b[((col + j) & 3) * 4 + ((row + i) & 3)];
}
VN_INL void mwrite(float* v, const float* m, int side, int reg) {  // WriteMatrix with no write mask
    const int mtx = (reg >> 2) & 7, col = reg & 3, transpose = (reg >> 5) & 1;
    const int row = side == 3 ? (reg >> 6) & 1 : (reg >> 5) & 2;
    float* b = v + mtx * 16;
    for (int j = 0; j < side; j++)
        for (int i = 0; i < side; i++)
            (transpose ? b[((row + i) & 3) * 4 + ((col + j) & 3)] : b[((col + j) & 3) * 4 + ((row + i) & 3)]) = m[j * 4 + i];
}
VN_INL void vtfm4(float* v, int vd, int vs, int vt) {
    float s[16], t[4], d[4];
    mread(v, s, 4, vs);
    rd(v, t, 4, vt);
    for (int i = 0; i < 4; i++) d[i] = vfpu_native_dot(&s[i * 4], t);
    wr(v, d, 4, vd);
}
// ---- vmmul (Int_Vmmul, no prefix): d[a][b] = dot(s row b, t row a), matrices zero-padded to 4x4
VN_INL void vmmul(float* v, int vd, int vs, int vt, int n) {
    float s[16] = {}, t[16] = {}, d[16];
    mread(v, s, n, vs);
    mread(v, t, n, vt);
    for (int a = 0; a < n; a++)
        for (int b = 0; b < n; b++) d[a * 4 + b] = vfpu_native_dot(&s[b * 4], &t[a * 4]);
    mwrite(v, d, n, vd);
}

// ---- memory and moves (no prefix involved). Unaligned addresses go to the interpreter (return false).
VN_INL uint32_t vaddr(int32_t base, int16_t offset) { return (uint32_t)base + (uint32_t)(int32_t)(int16_t)(offset & 0xFFFC); }
VN_INL bool lv_s(float* v, uint8_t* rdram, int32_t base, int vt, int16_t offset) {
    const uint32_t a = vaddr(base, offset);
    if (a & 3) return false;
    std::memcpy(&v[ix(1, vt & 0x7F, 0)], rdram + PSP_OFF(a), 4);
    return true;
}
VN_INL bool sv_s(const float* v, uint8_t* rdram, int32_t base, int vt, int16_t offset) {
    const uint32_t a = vaddr(base, offset);
    if (a & 3) return false;
    std::memcpy(rdram + PSP_OFF(a), &v[ix(1, vt & 0x7F, 0)], 4);
    psp_wmark(PSP_OFF(a));
    return true;
}
VN_INL bool lv_q(float* v, uint8_t* rdram, int32_t base, int vt, int16_t offset) {
    const uint32_t a = vaddr(base, offset);
    if (a & 0xF) return false;
    float t[4];
    std::memcpy(t, rdram + PSP_OFF(a), 16);
    wr(v, t, 4, vt & 0x3F);
    return true;
}
VN_INL bool sv_q(const float* v, uint8_t* rdram, int32_t base, int vt, int16_t offset) {
    const uint32_t a = vaddr(base, offset);
    if (a & 0xF) return false;
    float t[4];
    rd(v, t, 4, vt & 0x3F);
    std::memcpy(rdram + PSP_OFF(a), t, 16);
    psp_wmark(PSP_OFF(a));
    return true;
}

}  // namespace vn
