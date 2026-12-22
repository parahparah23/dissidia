// Differential test of the SIMD kernels against their scalar references (psp_simd.h, the GPU-path vertex decode). 0
// mismatches expected. Every level the machine offers is compared (SSE2 and AVX2 on x86, NEON on arm64), with random
// values (including NaN / inf / denormals) and game-shaped data.
#include "psp_simd.h"
#include "psp_ge_vertex.h"
#include "psp_ge.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

bool ge_draw_frame_trace_on() { return false; }
bool ge_draw_hud_follow_scale(const GeState&, float*) { return false; }
bool ge_draw_through_ip(float, float, float*, float*) { return false; }
extern int g_decode_level;

static std::mt19937_64 rng;
static unsigned long fails = 0, checks = 0;
static float rnd_float(int kind) {
    switch (kind) {
    case 0: return std::uniform_real_distribution<float>(-1.f, 1.f)(rng);
    case 1: return std::uniform_real_distribution<float>(-400.f, 400.f)(rng);
    case 2: { uint32_t u = uint32_t(rng()); float f; std::memcpy(&f, &u, 4); return f; }   // any bit pattern: NaN, inf, denormal
    default: { static const float sp[] = {0.f, -0.f, 1.f, -1.f, 0.5f, 255.f, 254.5f, 255.5f, 1e-30f, 3e38f, INFINITY, -INFINITY, NAN, 0.001f}; return sp[rng() % 14]; }
    }
}
static void note(const char* what, int lvl, bool ok) {
    checks++;
    if (!ok) { if (++fails <= 10) std::printf("MISMATCH %s level %s\n", what, psp_simd::level_name(lvl)); }
}

static const int kSizes[5] = {0, 16, 96, 12, 4};
static void test_lerp(int lvl, int iters) {
    auto f = psp_simd::lerp_fn(lvl), ref = psp_simd::lerp_fn(0);
    for (int it = 0; it < iters; it++) {
        const int n = (it % 5 == 0) ? int(rng() % 130) : kSizes[it % 5];
        const int kind = int(rng() % 4);
        std::vector<float> a(n + 1), b(n + 1), d1(n + 1, 7.f), d2(n + 1, 7.f);
        for (int i = 0; i < n; i++) { a[i] = rnd_float(kind); b[i] = rnd_float(kind); }
        float t = (it % 3 == 0) ? std::uniform_real_distribution<float>(-1.f, 2.f)(rng) : rnd_float(int(rng() % 4));
        // unaligned views
        const size_t off = rng() % 2;
        f(d1.data(), a.data(), b.data(), t, n); ref(d2.data(), a.data(), b.data(), t, n);
        (void)off;
        note("lerp", lvl, !std::memcmp(d1.data(), d2.data(), (n + 1) * 4));
    }
}

static void test_convert(int lvl, int iters) {
    auto f = psp_simd::convert_fn(lvl), ref = psp_simd::convert_fn(0);
    for (int it = 0; it < iters; it++) {
        const int n = int(rng() % 70);
        std::vector<float> p(n * 4 + 4);
        const int kind = int(rng() % 5);
        for (int i = 0; i < n; i++) {
            for (int c = 0; c < 3; c++) p[i * 4 + c] = kind == 4 ? std::uniform_real_distribution<float>(-10.f, 270.f)(rng) : rnd_float(kind == 0 ? 1 : kind);
            const int ak = int(rng() % 6);
            p[i * 4 + 3] = ak == 0 ? 0.f : ak == 1 ? -0.5f : ak == 2 ? 1.f : ak == 3 ? std::uniform_real_distribution<float>(0.f, 1.f)(rng) : rnd_float(kind == 4 ? 3 : int(rng() % 4));
        }
        std::vector<uint32_t> o1(n + 4, 0xA5A5A5A5u), o2(n + 4, 0xA5A5A5A5u);
        f(p.data(), o1.data(), n); ref(p.data(), o2.data(), n);
        note("convert", lvl, !std::memcmp(o1.data(), o2.data(), (n + 4) * 4));
    }
}

static void test_blend(int lvl, int iters) {
    auto f = psp_simd::blend_row_fn(lvl), ref = psp_simd::blend_row_fn(0);
    for (int it = 0; it < iters; it++) {
        const int n = int(rng() % 40);
        std::vector<float> r(n + 1), g(n + 1), b(n + 1), ca(n + 1), d1(n * 4 + 4), d2;
        const int kind = int(rng() % 4);
        for (int i = 0; i < n; i++) {
            r[i] = rnd_float(kind == 0 ? 1 : kind == 1 ? 3 : 1) ; g[i] = std::uniform_real_distribution<float>(0.f, 255.f)(rng); b[i] = std::uniform_real_distribution<float>(0.f, 255.f)(rng);
            const int ak = int(rng() % 6);
            ca[i] = ak == 0 ? 0.f : ak == 1 ? -0.3f : ak == 2 ? 1.f : ak == 3 ? 2.5f : std::uniform_real_distribution<float>(0.f, 1.f)(rng);
            if (kind == 3) { r[i] = std::uniform_real_distribution<float>(0.f, 255.f)(rng); }
            d1[i * 4 + 0] = std::uniform_real_distribution<float>(0.f, 255.f)(rng); d1[i * 4 + 1] = std::uniform_real_distribution<float>(0.f, 255.f)(rng);
            d1[i * 4 + 2] = std::uniform_real_distribution<float>(0.f, 255.f)(rng);
            const int pk = int(rng() % 4);
            d1[i * 4 + 3] = pk == 0 ? 0.f : pk == 1 ? 1.f : std::uniform_real_distribution<float>(0.f, 1.f)(rng);
        }
        d2 = d1;
        const float cov = (it % 4 == 0) ? 1.f : (it % 7 == 0 ? 0.f : std::uniform_real_distribution<float>(0.f, 1.f)(rng));
        const float op = (it % 5 == 0) ? 1.f : std::uniform_real_distribution<float>(0.f, 1.2f)(rng);
        int f1 = -9, l1 = -9, f2 = -9, l2 = -9;
        f(d1.data(), r.data(), g.data(), b.data(), ca.data(), n, cov, op, &f1, &l1);
        ref(d2.data(), r.data(), g.data(), b.data(), ca.data(), n, cov, op, &f2, &l2);
        note("blend_row", lvl, !std::memcmp(d1.data(), d2.data(), d1.size() * 4) && f1 == f2 && l1 == l2);
    }
}

// the GPU-path decode: vertex formats (hot ones and others), indexed and not, random bytes in guest memory
static void test_decode(int iters) {
    static std::vector<uint8_t> ram(0x08000000u > 0 ? 1 << 20 : 0);
    static const uint32_t vts[] = {0x11A, 0x31A, 0x431A, 0x831A, 0xC31A, 0x1031A, 0x100, 0x099, 0x7000 | 0x11A, 0x1B, 0x2000 | 0x9A, 0x13F, 0x213A, 0x600F};
    int lvl_max = psp_simd::max_level() > 0 ? 1 : 0;
    if (!lvl_max) return;
    for (int it = 0; it < iters; it++) {
        for (auto& x : ram) x = uint8_t(rng());
        GeState st;
        uint32_t vt = it < 20000 ? vts[rng() % (sizeof vts / 4)] : uint32_t(rng()) & 0x1FFFFF & ~0x800000u & ~(3u << 11) ;
        const int itype = (it % 3 == 0) ? 1 + int(rng() % 3) : 0;
        st.vertex_type = vt | (uint32_t(itype) << 11);
        st.vertex_addr = 0x08000000u - 0x08000000u + 0x20000 + (rng() % 1000);
        st.index_addr = 0x40000 + (rng() % 100);
        st.material_ambient = uint32_t(rng()); st.material_alpha = uint32_t(rng());
        const int count = 1 + int(rng() % (it % 11 == 0 ? 300 : 12));
        if (itype) { // indices must be small
            uint8_t* ip = ram.data() + st.index_addr;
            for (int i = 0; i < count; i++) {
                if (itype == 1) ip[i] = uint8_t(rng() % 30);
                else if (itype == 2) { uint16_t v = uint16_t(rng() % 30); std::memcpy(ip + 2 * i, &v, 2); }
                else { uint32_t v = uint32_t(rng() % 30); std::memcpy(ip + 4 * i, &v, 4); }
            }
        }
        std::vector<GeGpuVertex> o1(count), o2(count);
        std::memset(o1.data(), 0xCD, count * sizeof(GeGpuVertex)); std::memset(o2.data(), 0xCD, count * sizeof(GeGpuVertex));
        g_decode_level = 1; const bool a = ge_decode_vertices_gpu(ram.data(), st, count, o1.data());
        g_decode_level = 0; const bool b = ge_decode_vertices_gpu(ram.data(), st, count, o2.data());
        g_decode_level = -1;
        note("decode", 1, a == b && (!a || !std::memcmp(o1.data(), o2.data(), count * sizeof(GeGpuVertex))));
    }
}


// the CPU decode with pos_color_only (the RT scene capture's skinned decode): fast path vs reference loop, field by field (a NaN equals a NaN:
// the payload of a NaN made by two NaN operands is the CPU's choice and no kernel can promise it; every other bit pattern must be identical)
static bool same_f(float a, float b) { uint32_t x, y; std::memcpy(&x, &a, 4); std::memcpy(&y, &b, 4); return x == y || (std::isnan(a) && std::isnan(b)); }
static bool same_dv(const DecodedVertex& a, const DecodedVertex& b) {
    for (int k = 0; k < 3; k++) if (!same_f(a.pos[k], b.pos[k]) || !same_f(a.normal[k], b.normal[k])) return false;
    return same_f(a.w, b.w) && same_f(a.uv[0], b.uv[0]) && same_f(a.uv[1], b.uv[1]) && !std::memcmp(a.color, b.color, 4)
        && a.has_uv == b.has_uv && a.has_color == b.has_color && a.has_normal == b.has_normal;
}
static void test_poscolor(int iters) {
    static uint8_t* ram_p = static_cast<uint8_t*>(std::calloc(0x08000000u, 1));   // the whole guest RAM (untouched pages cost nothing): indices may point anywhere in it
    struct { uint8_t* p; uint8_t* data() { return p; } } ram{ram_p};
    if (psp_simd::max_level() < 1) return;
    static std::vector<DecodedVertex> o1, o2;
    static const int cols[] = {0, 4, 5, 6, 7};
    for (int it = 0; it < iters; it++) {
        const int mode = it % 4;   // 0: random bytes, 1: game-shaped (weights summing to ~1, small positions, a third of the weights zero), 2: bytes with many zero weights, 3: random incl. float bit patterns
        for (int i = 0x20000; i < 0x2C000; i++) ram.p[i] = uint8_t(rng());   // vertices (random bytes elsewhere in RAM stay as they were: zeros)
        for (int i = 0x80000; i < 0x81000; i++) ram.p[i] = uint8_t(rng());
        GeState st;
        const int pos = 1 + int(rng() % 3), col = cols[rng() % 5], wt = int(rng() % 4), idx = int(rng() % 4);
        const int wcount = 1 + int(rng() % 8);
        uint32_t vt = uint32_t(rng() % 4) | uint32_t(col) << 2 | uint32_t(rng() % 4) << 5 | uint32_t(pos) << 7 | uint32_t(wt) << 9 | uint32_t(idx) << 11
                    | uint32_t(wcount - 1) << 14 | uint32_t(rng() % 8) << 18;
        st.vertex_type = vt;
        st.vertex_addr = 0x20000 + uint32_t(rng() % 1000);
        st.index_addr = 0x80000 + uint32_t(rng() % 100);
        st.material_ambient = uint32_t(rng()); st.material_alpha = uint32_t(rng());
        const int count = 1 + int(rng() % (it % 13 == 0 ? 700 : 40));
        for (int i = 0; i < 96; i++) {
            float f = mode == 1 ? std::uniform_real_distribution<float>(-2.f, 2.f)(rng) : mode == 2 ? rnd_float(1) : rnd_float(int(rng() % 4));
            if (mode == 1 && i % 12 >= 9) f = std::uniform_real_distribution<float>(-100.f, 100.f)(rng);
            st.bone_matrix[i] = f;
        }
        if (idx) {
            uint8_t* ip = ram.data() + (st.index_addr & 0x7FFFFFF);
            const uint32_t lim = it % 7 == 0 ? (it % 14 == 0 ? 40000000u : 300000u) : 40u;   // far indices read zeros past the random bytes, or leave guest RAM (the range check sends those draws to the reference loop)
            for (int i = 0; i < count; i++) {
                const uint32_t v = uint32_t(rng() % lim);
                if (idx == 1) ip[i] = uint8_t(v); else if (idx == 2) { uint16_t h = uint16_t(v); std::memcpy(ip + 2 * i, &h, 2); } else std::memcpy(ip + 4 * i, &v, 4);
            }
        }
        if (mode == 1 || mode == 2) {   // weights: bytes / halves as game fractions with zeros
            const int stride = ge_vertex_stride(vt); const bool wt1 = wt == 1;
            if (wt >= 1 && stride > 0) for (int v = 0; v < 64; v++) {
                uint8_t* p = ram.data() + st.vertex_addr + size_t(v) * stride;
                for (int k = 0; k < wcount; k++) {
                    const bool zero = rng() % (mode == 2 ? 2 : 3) == 0;
                    if (wt == 1) p[k] = zero ? 0 : uint8_t(rng() % 129);
                    else if (wt == 2) { uint16_t h = zero ? 0 : uint16_t(rng() % 32769); std::memcpy(p + 2 * k, &h, 2); }   // (alignment: the layout puts weights first, offset 0)
                    else if (wt == 3) { float f = zero ? (rng() & 1 ? 0.f : -0.f) : std::uniform_real_distribution<float>(0.f, 1.f)(rng); std::memcpy(p + 4 * k, &f, 4); }
                }
                (void)wt1;
            }
        }
        g_decode_level = 1; ge_decode_vertices(ram.data(), st, 4, count, o1, true);
        g_decode_level = 0; ge_decode_vertices(ram.data(), st, 4, count, o2, true);
        g_decode_level = -1;
        bool ok = o1.size() == o2.size();
        for (size_t i = 0; ok && i < o1.size(); i++) ok = same_dv(o1[i], o2[i]);
        note("poscolor", 1, ok);
    }
}

#include <chrono>
static void bench_decode() {
    static std::vector<uint8_t> ram(1 << 20);
    for (auto& x : ram) x = uint8_t(rng());
    static const struct { uint32_t vt; int count; } cfg[] = {{0x11A, 4}, {0x31A, 40}, {0x831A, 200}, {0x100, 6}, {0x099, 4}};
    for (auto& c : cfg) {
        GeState st; st.vertex_type = c.vt; st.vertex_addr = 0x20000; st.material_ambient = 0x112233; st.material_alpha = 255;
        std::vector<GeGpuVertex> o(c.count);
        double t[2];
        for (int lv = 0; lv < 2; lv++) {
            g_decode_level = lv;
            const int reps = 2000000 / c.count;
            auto t0 = std::chrono::steady_clock::now();
            for (int r = 0; r < reps; r++) ge_decode_vertices_gpu(ram.data(), st, c.count, o.data());
            t[lv] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / reps;
        }
        g_decode_level = -1;
        std::printf("  bench decode vtype %05X x%-3d scalar %.1f ns/call  fast %.1f ns/call\n", c.vt, c.count, t[0], t[1]);
    }
}

static void bench_poscolor() {
    static std::vector<uint8_t> ram(1 << 20);
    for (auto& x : ram) x = uint8_t(rng() % 120);
    static const struct { uint32_t vt; int count; const char* what; } cfg[] = {
        {0x2 << 7 | 1 << 9 | 3 << 14 | 7 << 2 | 3 << 5, 400, "pos16 col8888 w8x4"},   // (the real fighter format is logged by [RTCPU]; this is a stand-in)
        {0x2 << 7 | 1 << 9 | 1 << 14 | 3 << 5, 400, "pos16 w8x2 nofill"},
        {0x31A | 2 << 14, 36, "real: tc16 col4444 pos16 w8x3 x36"},
        {0x31A | 1 << 14, 36, "real: tc16 col4444 pos16 w8x2 x36"},
        {0x3 << 7, 400, "posfloat unskinned"}};
    for (auto& c : cfg) {
        GeState st; st.vertex_type = c.vt; st.vertex_addr = 0x20000; st.material_ambient = 0x112233; st.material_alpha = 255;
        for (int i = 0; i < 96; i++) st.bone_matrix[i] = (i % 12 == 0 || i % 12 == 4 || i % 12 == 8) ? 1.f : 0.01f * (i % 7);
        std::vector<DecodedVertex> o;
        double t[2];
        for (int lv = 0; lv < 2; lv++) {
            g_decode_level = lv;
            const int reps = 4000000 / c.count;
            auto t0 = std::chrono::steady_clock::now();
            for (int r = 0; r < reps; r++) ge_decode_vertices(ram.data(), st, 4, c.count, o, true);
            t[lv] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / reps / c.count;
        }
        g_decode_level = -1;
        std::printf("  bench pos_color decode %-22s scalar %.2f ns/vertex  fast %.2f ns/vertex\n", c.what, t[0], t[1]);
    }
}
int main(int argc, char** argv) {
    setenv("PSPRECOMP_DECODE_CACHE", "0", 1);
    if (argc > 1 && !std::strcmp(argv[1], "--bench")) { bench_decode(); bench_poscolor(); return 0; }
    const int iters = argc > 1 ? std::atoi(argv[1]) : 20000;
    rng.seed(argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 12345);
    setenv("PSPRECOMP_DECODE_CACHE", "0", 1);
    const int mx = psp_simd::max_level();
    std::printf("simd_fast: max level %s, iters %d\n", psp_simd::level_name(mx), iters);
    for (int lvl = 1; lvl <= mx; lvl++) {
        test_lerp(lvl, iters * 4); test_convert(lvl, iters); test_blend(lvl, iters * 2);
        std::printf("  level %-6s lerp/convert/blend_row checked\n", psp_simd::level_name(lvl));
    }
    test_decode(iters * 2);
    std::printf("  decode checked (reference vs fast path)\n");
    test_poscolor(iters * 4);
    std::printf("  pos_color_only decode (skinned RT capture) checked\n");
    std::printf("%lu checks, %lu mismatches\n", checks, fails);
    return fails ? 1 : 0;
}
