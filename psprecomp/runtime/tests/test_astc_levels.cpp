// psp_astc_levels: the phone pack's .astc files with pre-built mip levels ("PRMP" tail, tools/texpack_astc.py, issue
// #145). The fixture is a 20x12 picture (--min-psnr 0, 6x6 blocks, levels down to 1x1); each level's expected fnv1a64
// comes from the reference decoder (astcenc -dl).
#include "psp_tex_pack.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

std::string psp_io_ms0_host_path() { return "/nonexistent/ms0"; }   // the real one lives in the IO layer

namespace {
const uint8_t kFile[240] = {
    0x13,0xab,0xa1,0x5c,0x06,0x06,0x01,0x14,0x00,0x00,0x0c,0x00,0x00,0x01,0x00,0x00,0xae,0x07,0x89,0x08,0xc8,0x00,0x55,0xff,0xef,0x0f,0x11,0x2e,
    0x01,0x80,0x00,0x00,0x3e,0x84,0x37,0x0c,0xdf,0x4d,0xc1,0x61,0xfc,0x9c,0x2b,0x25,0x8b,0xd1,0x42,0xa0,0x5d,0x84,0x55,0xa3,0xa0,0x11,0xdb,0xb2,
    0x7f,0xab,0x8d,0xdf,0x2b,0x89,0x04,0x00,0x5d,0x84,0xbb,0xa3,0xe0,0x11,0xdb,0x9b,0xf6,0xea,0xad,0x25,0x19,0x89,0x04,0x00,0x32,0x05,0x63,0xae,
    0xc1,0x65,0x83,0xf9,0xa4,0xa9,0x7a,0xc9,0x00,0x1d,0x21,0x04,0x14,0x89,0x83,0x85,0xae,0xee,0x7c,0xe7,0x82,0x4a,0x4a,0x4b,0x6f,0x47,0x47,0x47,
    0x08,0x81,0x5b,0xaf,0xae,0xf1,0x1f,0x2c,0x97,0x1c,0x9c,0x9c,0x70,0x70,0x52,0xc2,0x5d,0x84,0xbb,0x91,0x65,0x11,0x73,0xbf,0xf6,0xda,0x9b,0x25,
    0x19,0xf6,0x04,0x40,0x50,0x52,0x4d,0x50,0x01,0x04,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x02,0xf1,0x01,0x0d,0xd7,0x12,0x33,0xd2,
    0xb6,0xf6,0xf7,0xdf,0x8c,0xff,0x07,0x00,0xdf,0x85,0xdf,0xc6,0x41,0xe7,0x1f,0xff,0xce,0xbf,0x2f,0x7a,0xdf,0xf0,0x31,0x10,0xc2,0x84,0x29,0x39,
    0xfe,0x56,0xff,0xb7,0xf3,0x7f,0x33,0xff,0xb7,0xc3,0x4c,0x00,0x02,0x81,0x71,0x58,0xdd,0xdc,0xb8,0xf2,0xe4,0x1b,0x01,0x00,0x00,0xff,0xf3,0x3f,
    0xfc,0xfd,0xff,0xff,0xff,0xff,0xff,0xff,0x72,0x72,0x6e,0x6e,0x6b,0x6b,0xc0,0xc0};
struct Lv { int w, h; uint64_t fnv; };
const Lv kLevels[5] = {{20, 12, 10491342953607862794ull}, {10, 6, 1518703017524171612ull}, {5, 3, 7829286299455826318ull},
                       {2, 1, 3144701147846635639ull}, {1, 1, 9634358727011350780ull}};
constexpr size_t kLevel0End = 16 + 4 * 2 * 16;   // 20x12 in 6x6 blocks: 4 x 2 blocks

int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, m); g_fail++; } } while (0)

uint64_t fnv(const std::vector<uint8_t>& v) { uint64_t h = 1469598103934665603ull; for (uint8_t b : v) h = (h ^ b) * 1099511628211ull; return h; }

// One level as a plain .astc file (our decoder takes files), decoded.
bool decode_level(const PspAstcLevels& L, int i, int w, int h, std::vector<uint8_t>& px) {
    std::vector<uint8_t> f(16 + L.size[i]);
    const uint8_t hdr[16] = {0x13, 0xab, 0xa1, 0x5c, (uint8_t)L.bx, (uint8_t)L.by, 1, (uint8_t)w, (uint8_t)(w >> 8), 0, (uint8_t)h, (uint8_t)(h >> 8), 0, 1, 0, 0};
    std::memcpy(f.data(), hdr, 16);
    std::memcpy(f.data() + 16, L.data[i], L.size[i]);
    int ow = 0, oh = 0; std::string err;
    return psp_astc_decode_rgba(f.data(), f.size(), px, ow, oh, &err) && ow == w && oh == h;
}
}  // namespace

// psp_astc_encode: what a phone makes of a mod's PNGs. Every level close to a box-filtered picture, sharp ones in smaller blocks.
static void test_encode() {
    static const int kSizes[][3] = {{160, 96, 0}, {37, 21, 0}, {64, 64, 1}};   // width, height, noise
    for (const int* s : kSizes) {
        const int w = s[0], h = s[1];
        std::vector<uint8_t> px(size_t(w) * h * 4), f, back;
        uint32_t r = 7;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            uint8_t* p = &px[size_t(y * w + x) * 4];
            r = r * 1664525u + 1013904223u;
            p[0] = p[1] = p[2] = uint8_t(127.5 * x / w + 127.5 * y / h + 0.5); p[3] = 255;
            if (s[2]) { p[0] = uint8_t(r >> 24); p[1] = uint8_t(r >> 16); p[2] = uint8_t(r >> 8); }
        }
        CHECK(psp_astc_encode(px.data(), w, h, 40.0, 0x1122334455667788ull, f), "encode");
        CHECK(psp_astc_source(f.data(), f.size()) == 0x1122334455667788ull, "the source comes back");
        PspAstcLevels L;
        CHECK(psp_astc_levels(f.data(), f.size(), L, nullptr) && !L.tail_bad && L.w == w && L.h == h, "it is a file with levels");
        CHECK(L.bx == (s[2] ? 4 : 6), "noise takes the small blocks, a gradient the large ones");
        int lw = w, lh = h;
        for (int i = 0; i < L.levels; i++, lw = lw > 1 ? lw >> 1 : 1, lh = lh > 1 ? lh >> 1 : 1) {
            CHECK(decode_level(L, i, lw, lh, back), "a level decodes");
            double off = 0;   // mean difference from the exact ramp (the smallest levels are too steep for a block of 6x6)
            for (int y = 0; !s[2] && y < lh; y++) for (int x = 0; x < lw; x++) {
                const uint8_t* p = &back[size_t(y * lw + x) * 4];
                const double v = 127.5 * ((x + 0.5) / lw - 0.5 / w + (y + 0.5) / lh - 0.5 / h);
                for (int c = 0; c < 3; c++) off += std::fabs(p[c] - v) / (3.0 * lw * lh);
                CHECK(p[3] == 255, "it stays opaque");
            }
            if (off > (lw < 12 ? 6.0 : 2.0)) { std::fprintf(stderr, "level %d (%dx%d): off by %.1f\n", i, lw, lh, off); g_fail++; }
        }
        CHECK(lw == 1 && lh == 1, "levels go down to 1x1");
    }
    CHECK(psp_astc_source(kFile, sizeof kFile) == 0, "a file of the tool has no source");
}

int main() {
    test_encode();
    std::string err;
    // the full chain
    PspAstcLevels L;
    CHECK(psp_astc_levels(kFile, sizeof kFile, L, &err), "parse");
    CHECK(L.bx == 6 && L.by == 6 && L.w == 20 && L.h == 12, "header");
    CHECK(L.levels == 5 && !L.tail_bad, "five levels");
    CHECK(psp_astc_gl_format(L.bx, L.by) == 0x93B4u, "GL format 6x6");
    for (int i = 0; i < L.levels && i < 5; i++) {
        CHECK(L.size[i] == psp_astc_level_bytes(6, 6, kLevels[i].w, kLevels[i].h), "level size");
        std::vector<uint8_t> px;
        CHECK(decode_level(L, i, kLevels[i].w, kLevels[i].h, px), "level decode");
        if (fnv(px) != kLevels[i].fnv) { std::fprintf(stderr, "level %d: pixels differ from astcenc's decode\n", i); g_fail++; }
    }
    // level 0 decodes the same with and without the tail (what an older build does with a new file)
    {
        std::vector<uint8_t> a, b; int w = 0, h = 0;
        CHECK(psp_astc_decode_rgba(kFile, sizeof kFile, a, w, h, &err), "decode with tail");
        CHECK(psp_astc_decode_rgba(kFile, kLevel0End, b, w, h, &err), "decode without tail");
        CHECK(a == b && fnv(a) == kLevels[0].fnv, "level 0 unchanged by the tail");
    }
    // a plain file: one level, no complaint
    CHECK(psp_astc_levels(kFile, kLevel0End, L, &err) && L.levels == 1 && !L.tail_bad, "plain file");
    // damaged tails: level 0 still usable, the tail is not
    {
        std::vector<uint8_t> f(kFile, kFile + sizeof kFile);
        CHECK(psp_astc_levels(f.data(), f.size() - 1, L, &err) && L.levels == 1 && L.tail_bad, "cut short");
        f.push_back(0);
        CHECK(psp_astc_levels(f.data(), f.size(), L, &err) && L.levels == 1 && L.tail_bad, "bytes after the last level");
        f.pop_back();
        f[kLevel0End + 4] = 2;
        CHECK(psp_astc_levels(f.data(), f.size(), L, &err) && L.levels == 1 && L.tail_bad, "unknown version");
        f[kLevel0End + 4] = 1; f[kLevel0End + 5] = 3;   // claims fewer levels than there are
        CHECK(psp_astc_levels(f.data(), f.size(), L, &err) && L.levels == 1 && L.tail_bad, "level count");
        f[kLevel0End + 5] = 4; f[kLevel0End] = 'X';
        CHECK(psp_astc_levels(f.data(), f.size(), L, &err) && L.levels == 1 && !L.tail_bad, "other trailing data is ignored");
    }
    // not ASTC / cut inside level 0
    CHECK(!psp_astc_levels(kFile, 40, L, &err), "level 0 cut short");
    const uint8_t png[16] = {0x89, 'P', 'N', 'G'};
    CHECK(!psp_astc_levels(png, sizeof png, L, &err), "not ASTC");
    CHECK(psp_astc_gl_format(12, 12) == 0x93BDu && psp_astc_gl_format(4, 4) == 0x93B0u && psp_astc_gl_format(7, 7) == 0, "GL formats");
    // The pack loader (psp_tex_pack.cpp): blocks for the GPU or pixels, by what the caller and the file allow.
    {
        const char* tmp = std::getenv("TMPDIR");
        const std::string dir = std::string(tmp && tmp[0] ? tmp : "/tmp") + "/test_astc_levels_pack";
        std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str());
        auto put = [&](const char* name, size_t len) { FILE* f = std::fopen((dir + "/" + name).c_str(), "wb"); std::fwrite(kFile, 1, len, f); std::fclose(f); };
        put("00000000000000a1.astc", sizeof kFile);   // with mip levels
        put("00000000000000a2.astc", kLevel0End);      // level 0 only (the first phone pack)
        setenv("PSPRECOMP_TEXPACK", dir.c_str(), 1);
        PspTexReplacement r;
        PspTexWant big{true, 4, 4, false}, near{true, 10, 6, false};   // replacement 5x / 2x the original
        // GPU without ASTC: pixels, whatever the caller allows
        CHECK(psp_texpack_load_replacement_ex(0xa1, big, r) && r.astc.empty() && r.w == 20 && fnv(r.rgba) == kLevels[0].fnv, "no GPU ASTC: pixels");
        psp_texpack_set_gpu_astc(true);
        // (the cache holds a1 as pixels now: it answers with pixels)
        CHECK(psp_texpack_load_replacement_ex(0xa1, big, r) && r.astc.empty() && !r.rgba.empty(), "cached pixels stay pixels");
        CHECK(psp_texpack_load_replacement_ex(0xa2, near, r) && r.rgba.empty() && r.astc.size() == kLevel0End && r.w == 20 && r.h == 12, "level 0 only, 2x: blocks");
        CHECK(psp_texpack_load_replacement_ex(0xa2, PspTexWant{false, 10, 6, false}, r) && r.astc.empty() && fnv(r.rgba) == kLevels[0].fnv, "cached blocks, caller wants pixels");
        PspTexReplacement big_r;
        std::vector<uint8_t> px; int w = 0, h = 0;
        CHECK(psp_texpack_load_replacement(0xa2, px, w, h) && fnv(px) == kLevels[0].fnv, "old entry point: pixels");
        // a fresh run's view: a2 level 0 only with a 5x replacement needs mips it does not have -> pixels
        psp_texpack_files_changed(dir, {0xa1, 0xa2});   // (drops both from the cache)
        CHECK(psp_texpack_load_replacement_ex(0xa2, big, big_r) && big_r.astc.empty() && !big_r.rgba.empty(), "level 0 only, 5x: pixels");
        CHECK(psp_texpack_load_replacement_ex(0xa1, big, r) && r.rgba.empty() && r.astc.size() == sizeof kFile, "mip levels, 5x: blocks");
        CHECK(psp_texpack_load_replacement_ex(0xa1, PspTexWant{true, 10, 6, true}, r) && r.rgba.empty(), "mip levels, anisotropic: blocks");
        psp_texpack_files_changed(dir, {0xa2});
        CHECK(psp_texpack_load_replacement_ex(0xa2, near, r) && !r.astc.empty(), "level 0 only, 2x: blocks (cached so)");
        CHECK(psp_texpack_load_replacement_ex(0xa2, PspTexWant{true, 10, 6, true}, r) && r.astc.empty() && fnv(r.rgba) == kLevels[0].fnv, "cached blocks, now anisotropic: pixels");
        psp_texpack_files_changed(dir, {0xa2});
        CHECK(psp_texpack_load_replacement_ex(0xa2, PspTexWant{true, 10, 6, true}, r) && r.astc.empty(), "level 0 only, anisotropic: pixels");
        psp_texpack_set_gpu_astc(false);
        std::system(("rm -rf " + dir).c_str());
    }
    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::printf("all ASTC level tests passed\n");
    return 0;
}
