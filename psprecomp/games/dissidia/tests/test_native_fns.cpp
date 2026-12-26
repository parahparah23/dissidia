// Host test of native_fns.cpp: the native copy, fill and chunk search against the plain loops they stand for, on random memory and random model
// files: same bytes, same write marks, same registers. Also the cases that go to the recompiled function (null page, block border, a copy
// onto its own tail), heads that change between two searches, broken files, and both switches.
//   tests/run_native_fns_test.sh
#include "../runtime/native_fns.cpp"

#include <chrono>
#include <map>
#include <random>
#include <string>

static uint8_t* const g_mem = static_cast<uint8_t*>(std::calloc(PSP_MAP_SIZE, 1));   // the whole mapping; only the pages in use get memory
alignas(64) static uint8_t g_mark[2][PSP_MAP_SIZE / 64 + PSP_MAP_SIZE / 4096];
__thread uint8_t* psp_wmap __attribute__((tls_model("initial-exec"))) = g_mark[0];
static std::map<uint32_t, FuncPtr> g_fns;
static int g_plain_calls = 0, g_checks = 0, g_fails = 0;
void psp_dispatch_register(uint32_t a, FuncPtr f) { g_fns[a] = f; }
FuncPtr psp_dispatch_probe_lookup(uint32_t a) { auto it = g_fns.find(a); return it == g_fns.end() ? nullptr : it->second; }
static void check(bool ok, const char* what, unsigned long long n = 0) { g_checks++; if (!ok && ++g_fails <= 20) std::printf("FAIL %s (%llu)\n", what, n); }

// ---- the plain loops, register by register ----
static void plain_copy(uint8_t* rdram, recomp_context* c) {
    g_plain_calls++;
    c->r[7] = c->r[2] = c->r[4]; c->r[8] = c->r[6]; c->r[4] = c->r[6] = c->r[6] - 1;
    while (c->r[8] != 0) { MEM_B_WRITE(rdram, c->r[7], MEM_B(rdram, c->r[5])); c->r[5]++; c->r[7]++; c->r[8] = c->r[4]; c->r[4] = c->r[6] = c->r[6] - 1; }
}
static void plain_fill(uint8_t* rdram, recomp_context* c) {
    g_plain_calls++;
    c->r[9] = c->r[6]; c->r[7] = c->r[6] = c->r[6] - 1; c->r[8] = c->r[4];
    while (c->r[9] != 0) { c->r[9] = c->r[7]; MEM_B_WRITE(rdram, c->r[8], static_cast<int8_t>(c->r[5])); c->r[8]++; c->r[7] = c->r[6] = c->r[6] - 1; }
    c->r[2] = c->r[4];
}
static void plain_find(uint8_t* rdram, recomp_context* c) {
    g_plain_calls++;
    const uint32_t p = static_cast<uint32_t>(c->r[4]); if (!p) { c->r[2] = 0; return; }
    const uint32_t end = p + MEM_WU(rdram, p + 4u); c->r[3] = MEM_H(rdram, p); c->r[7] = static_cast<int32_t>(end); c->r[8] = -1;
    uint32_t at = c->r[3] < 0 ? end : p + MEM_WU(rdram, p + 8u);
    if (at < end) for (;;) {
        if ((c->r[5] == 0 || c->r[5] == (MEM_HU(rdram, at) & 0x7FFF)) && (c->r[6] = static_cast<int32_t>(static_cast<uint32_t>(c->r[6]) - 1u)) == -1) { c->r[2] = c->r[4] = static_cast<int32_t>(at); return; }
        at += MEM_WU(rdram, at + 4u); c->r[3] = at < end; if (at >= end) break;
    }
    c->r[4] = static_cast<int32_t>(at); c->r[2] = 0;
}

static std::mt19937 rng(7);
static uint32_t rnd(uint32_t n) { return n ? rng() % n : 0u; }
static void put16(uint32_t a, uint16_t v) { std::memcpy(&g_mem[PSP_OFF(a)], &v, 2); }
static void put32(uint32_t a, uint32_t v) { std::memcpy(&g_mem[PSP_OFF(a)], &v, 4); }

static recomp_context g_ctx[2];
static void regs(uint32_t a0, uint32_t a1, uint32_t a2) {
    for (int i = 1; i < 32; i++) g_ctx[0].r[i] = static_cast<int32_t>(rng());
    g_ctx[0].r[4] = static_cast<int32_t>(a0); g_ctx[0].r[5] = static_cast<int32_t>(a1); g_ctx[0].r[6] = static_cast<int32_t>(a2); g_ctx[1] = g_ctx[0];
}
static bool same_regs() { return !std::memcmp(g_ctx[0].r, g_ctx[1].r, sizeof g_ctx[0].r); }

// One copy / fill both ways on the same memory: [lo, hi) are the bytes looked at.
static void both(uint32_t fn, FuncPtr plain, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t lo, uint32_t hi, const char* what, unsigned long long k) {
    static std::vector<uint8_t> was, got; const uint32_t o = PSP_OFF(lo), n = PSP_OFF(hi - 1u) + 1u - o;
    regs(a0, a1, a2); was.assign(g_mem + o, g_mem + o + n);
    const uint32_t l0 = o >> 6, l1 = (o + n - 1u) >> 6;
    for (int w = 0; w < 2; w++) { std::memset(g_mark[w] + l0, 0, l1 - l0 + 1u); std::memset(g_mark[w] + PSP_WMAP_PG + (o >> 12), 0, ((o + n - 1u) >> 12) - (o >> 12) + 1u); }
    psp_wmap = g_mark[0]; g_fns[fn](g_mem, &g_ctx[0]); got.assign(g_mem + o, g_mem + o + n);
    std::memcpy(&g_mem[o], was.data(), n); psp_wmap = g_mark[1]; plain(g_mem, &g_ctx[1]); g_plain_calls--;
    check(!std::memcmp(got.data(), &g_mem[o], n), what, k); check(same_regs(), "registers", k);
    check(!std::memcmp(g_mark[0] + l0, g_mark[1] + l0, l1 - l0 + 1u) && !std::memcmp(g_mark[0] + PSP_WMAP_PG + (o >> 12), g_mark[1] + PSP_WMAP_PG + (o >> 12), ((o + n - 1u) >> 12) - (o >> 12) + 1u), "write marks", k);
    psp_wmap = g_mark[0];
}
static void find_both(uint32_t p, uint32_t type, uint32_t k, const char* what) {
    regs(p, type, k); g_fns[0x089B49F4u](g_mem, &g_ctx[0]); plain_find(g_mem, &g_ctx[1]); g_plain_calls--; check(same_regs(), what, k);
}
// A model file: a head, `skip` bytes, then n chunks of a few types
static uint32_t make_file(uint32_t p, int n, bool shorthead) {
    uint32_t at = p + (shorthead ? 8u : 16u) + 4u * rnd(8); const uint32_t first = at;
    for (int i = 0; i < n; i++) { const uint32_t size = 8u + 4u * rnd(60), type = 1u + rnd(5), flag = rnd(2) ? 0x8000u : 0u; put16(at, static_cast<uint16_t>(type | flag)); put16(at + 2u, 16); put32(at + 4u, size); at += size; }
    put16(p, shorthead ? 0x8003u : 0x0003u); put16(p + 2u, 16); put32(p + 4u, at - p); put32(p + 8u, first - p);
    return at;
}

static void run(const char* mode) {
    g_fns = {{0x08935524u, plain_copy}, {0x08935828u, plain_fill}, {0x089B49F4u, plain_find}};
    dissidia_native_fns_install();
    const int c0 = g_checks, f0 = g_fails; g_plain_calls = 0;
    // random copies and fills, all through a window of 64 KB at different mirrors of the memory
    for (int k = 0; k < 40000; k++) {
        const uint32_t base = 0x08900000u + (rnd(4) == 0 ? 0x40000000u : 0u), n = rnd(3) ? rnd(200) : rnd(20000), a = base + rnd(0x8000u);
        const uint32_t b = 0x08900000u + (rnd(2) ? rnd(0x8000u) : (a - base) + rnd(64));
        if (k % 64 == 0) for (uint32_t i = 0; i < 0x10000u; i += 4) put32(0x08900000u + i, rng());
        both(0x08935524u, plain_copy, a, b, n, 0x08900000u, 0x08910000u, "copy", static_cast<unsigned long long>(k));
        const uint32_t v = rng(), m = rnd(2) ? n : rnd(4);
        both(0x08935828u, plain_fill, a, v, m, 0x08900000u, 0x08910000u, "fill", static_cast<unsigned long long>(k));
    }
    // null page: reads give 0, writes are dropped; a range over the border of two 128 MB blocks
    both(0x08935524u, plain_copy, 0x08900000u, 0x0000FFF0u, 64, 0x08900000u, 0x08901000u, "copy from the null page", 0);
    both(0x08935524u, plain_copy, 0x0000FFF0u, 0x08900000u, 64, 0x08900000u, 0x08901000u, "copy to the null page", 0);
    both(0x08935828u, plain_fill, 0x0000FFF0u, 5, 64, 0x08010000u, 0x08011000u, "fill from the null page on", 0);
    for (uint32_t d : {1u, 31u, 64u, 700u}) {
        both(0x08935828u, plain_fill, 0x10000000u - d, 0x5A, 1000, 0x0FFFF000u, 0x10001000u, "fill over a block border", d);
        both(0x08935524u, plain_copy, 0x10000000u - d, 0x08900000u, 1000, 0x0FFFF000u, 0x10001000u, "copy over a block border", d);
        both(0x08935524u, plain_copy, 0x08900000u, 0x10000000u - d, 1000, 0x08900000u, 0x08901000u, "copy from over a block border", d);
    }
    // searches: every index of every type, forwards, backwards and at random, in several files at once, with changes in between
    for (int r = 0; r < 60; r++) {
        uint32_t file[3], n[3];
        for (int f = 0; f < 3; f++) { n[f] = rnd(5) ? rnd(300) : rnd(3); file[f] = 0x08A00000u + 0x40000u * static_cast<uint32_t>(f) + 16u * rnd(200); if (rnd(5) == 0) file[f] += 0x40000000u; make_file(file[f], static_cast<int>(n[f]), rnd(8) == 0); }
        for (uint32_t t = 0; t < 8; t++) for (uint32_t k = 0; k < n[0] + 3u; k++) find_both(file[0], t, k, "search, forwards");
        for (int k = 0; k < 3000; k++) {
            const uint32_t f = rnd(3), t = rnd(7), i0 = rnd(n[f] + 2u); find_both(file[f], t, i0, "search, at random");
            if (k % 50 == 0 && n[f] && MEM_H(g_mem, file[f]) >= 0) {   // a chunk gets another type, a flag, another head size, or is joined with the one after it; the file ends sooner
                uint32_t at = file[f] + MEM_WU(g_mem, file[f] + 8u); const uint32_t end = file[f] + MEM_WU(g_mem, file[f] + 4u);
                for (uint32_t i = rnd(n[f]); i && at + MEM_WU(g_mem, at + 4u) < end; i--) at += MEM_WU(g_mem, at + 4u);
                const uint32_t size = MEM_WU(g_mem, at + 4u);
                switch (rnd(5)) { case 0: put16(at, static_cast<uint16_t>(1u + rnd(5))); break; case 1: put16(at, static_cast<uint16_t>(MEM_HU(g_mem, at) ^ 0x8000u)); break; case 2: put16(at + 2u, static_cast<uint16_t>(rng())); break;
                    case 3: if (at + size < end) put32(at + 4u, size + MEM_WU(g_mem, at + size + 4u)); break; default: put32(file[f] + 4u, at + size - file[f]); }
                find_both(file[f], t, i0, "search after a change");
            }
        }
    }
    // broken files: a chunk of size 0 (the search only comes back when the chunk is there), one that goes over the end, a file in the null page
    make_file(0x08A00000u, 40, false); { uint32_t at = 0x08A00000u + MEM_WU(g_mem, 0x08A00008u); for (int i = 0; i < 20; i++) at += MEM_WU(g_mem, at + 4u); put32(at + 4u, 0); put16(at, 5); }
    for (uint32_t k = 0; k < 24; k++) find_both(0x08A00000u, 0, k, "search, a chunk of size 0");
    make_file(0x08A00000u, 40, false); put32(0x08A00004u, MEM_WU(g_mem, 0x08A00004u) - 20u); for (uint32_t t = 0; t < 7; t++) for (uint32_t k = 0; k < 42; k++) find_both(0x08A00000u, t, k, "search, the last chunk is cut");
    find_both(0, 1, 0, "search, no file"); find_both(0x100u, 1, 0, "search in the null page"); find_both(0x08A00000u, 0x9001u, 0, "search, impossible type"); find_both(0x08A00000u, 1, 0x80000000u, "search, negative index");
    make_file(0x08B00000u, 9000, false); for (uint32_t k = 0; k < 9002; k += 97) find_both(0x08B00000u, 0, k, "search in a very long file");
    std::printf("%s: %d checks, %d failures, %d calls went to the recompiled functions\n", mode, g_checks - c0, g_fails - f0, g_plain_calls);
}

int main() {
    if (!g_mem) { std::printf("no memory\n"); return 1; }
    if (std::getenv("PSPRECOMP_NATIVE_FNS_OLD") || std::getenv("PSPRECOMP_NATIVE_FNS_CHECK")) { run("with a switch"); return g_fails != 0; }
    run("native");
    // the time of the searches a model load makes: 257 chunks, 108 of the wanted type, 19732 searches
    make_file(0x08C00000u, 257, false); uint32_t at = 0x08C00000u + MEM_WU(g_mem, 0x08C00008u); for (int i = 0; i < 257; i++) { put16(at, static_cast<uint16_t>(i % 5 < 2 ? 12 : 7)); at += MEM_WU(g_mem, at + 4u); }
    double ms[2];
    for (int w = 0; w < 2; w++) {
        const auto t = std::chrono::steady_clock::now(); uint64_t s = 0;
        for (uint32_t k = 0; k < 19732; k++) { g_ctx[0].r[4] = 0x08C00000; g_ctx[0].r[5] = 12; g_ctx[0].r[6] = static_cast<int32_t>(k % 100u); (w ? plain_find : g_fns[0x089B49F4u])(g_mem, &g_ctx[0]); s += static_cast<uint32_t>(g_ctx[0].r[2]); }
        ms[w] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() + (s == 1 ? 1 : 0);
    }
    std::printf("19732 searches: %.1f ms, the plain loop %.1f ms\n%d checks, %d failures\n", ms[0], ms[1], g_checks, g_fails);
    return g_fails != 0;
}
