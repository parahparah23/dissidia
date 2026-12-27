// Far-distance stand-ins: memory for more than a couple of fighters, models of more than 16 parts, two files with equal rows.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <fstream>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <sys/stat.h>
#endif
#include "hle/psp_hle.h"
#include "psp_ge.h"
#include "psp_ge_vertex.h"
#include "psp_memory.h"
#include "psp_model_lod.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static GeState g_st;
uint32_t g_ge_state_gen = 0;
const GeState& ge_get_state() { return g_st; }
GeState& ge_get_state_mut() { return g_st; }
static int xhi = 0, host = 0;
uint32_t psp_kmem_bump_alloc_xhi(uint32_t size, const char*, bool, bool) { static uint32_t at = 0x09000000u; const uint32_t a = at; at += (size + 0xFFFu) & ~0xFFFu; xhi++; return a; }
uint32_t psp_kmem_bump_alloc_named(uint32_t, const char*) { host++; return 0; }   // the host heap is full

static int emitted = 0;
static void emit(uint8_t*, int, int) { emitted++; }
static float bone_was = -1, bone_now = -1;
static void bones(uint8_t*, int, int) { bone_was = psp_model_lod_prev_bones()[9]; bone_now = g_st.bone_matrix[9]; }
static int rays_emitted = 0;
static void rays(uint8_t*, int, int) { rays_emitted++; }

// one part, one mesh of `count` vertices whose bytes are `fill`, one bone, one stand-in triangle
static std::string file(int n, uint16_t part, uint32_t count, uint8_t fill) {
    std::vector<uint8_t> f;
    auto put = [&](auto v) { const auto* p = reinterpret_cast<const uint8_t*>(&v); f.insert(f.end(), p, p + sizeof v); };
    f.insert(f.end(), {'D', 'L', 'O', 'D'});
    const uint32_t hdr = 28 + 92 + 52 + 32;
    for (uint32_t v : {hdr, 1u, 1u, 1u, 1u, 0u}) put(v);
    put(part); put(uint16_t(0)); put(0x123u); put(count); put(16u);
    f.insert(f.end(), 64, fill); put(uint8_t(1)); f.insert(f.end(), 11, 0);
    put(0); for (int i = 0; i < 12; i++) put(i % 4 == 0 && i < 9 ? 1.f : 0.f);
    put(part); put(uint16_t(0xFFFF)); put(0x123u); put(3u); put(uint8_t(1)); f.insert(f.end(), 11, 0); put(0u); put(48u);
    CHECK(f.size() == hdr);
    f.insert(f.end(), 48, fill);
    const std::string p = "test_model_lod_" + std::to_string(n) + ".lod";
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(f.data()), std::streamsize(f.size()));
    return p;
}

int main() {
    std::vector<uint8_t> ram(128u << 20);
    std::vector<std::string> files;
    for (int i = 0; i < 12; i++) files.push_back(file(i, i == 5 ? 18 : 0, 30, uint8_t(i + 1)));   // same format and count, other vertices
    for (const auto& p : files) psp_model_lod_add(p);
#ifndef _WIN32
    const char* const slow = "test_model_lod_slow.lod";   // opening it blocks until somebody writes: a disk that takes its time
    std::remove(slow); CHECK(mkfifo(slow, 0600) == 0);
    psp_model_lod_add(slow);
#endif
    psp_model_lod_preload();
    psp_model_lod_set_enabled(true);
    g_st.vertex_type = 0x123; g_st.index_addr = 0;
    g_st.proj_matrix[5] = 1.f; g_st.proj_matrix[15] = 100.f;   // far away
    uint32_t frame = 10;
    bool skip = true;
    g_st.vertex_addr = 0x08900000u; std::memset(ram.data() + psp_off(g_st.vertex_addr), 1, 64);
#ifndef _WIN32
    CHECK(!psp_model_lod_draw(ram.data(), frame, 3, 30, emit, nullptr, &skip) && emitted == 0);   // does not wait for the files (a hang here: it does)
    { std::ofstream open(slow); }   // (nothing written: the reader may be gone already)
    std::remove(slow);
#endif
    for (int i = 0; i < 5000 && !psp_model_lod_draw(ram.data(), frame, 3, 30, emit, nullptr, &skip); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    frame++;
    for (int i = 0; i < 12; i++, frame++) {
        g_st.vertex_addr = 0x08900000u + uint32_t(i) * 0x100u;
        std::memset(ram.data() + psp_off(g_st.vertex_addr), i + 1, 64);
        emitted = 0;
        CHECK(psp_model_lod_draw(ram.data(), frame, 3, 30, emit, nullptr, &skip));
        CHECK(emitted == 1);
    }
    CHECK(xhi == 12 && host == 0);
    g_st.vertex_addr = 0x08900000u;   // the address now holds another fighter's mesh, then nobody's
    std::memset(ram.data() + psp_off(g_st.vertex_addr), 7, 64);
    CHECK(psp_model_lod_draw(ram.data(), ++frame, 3, 30, emit, nullptr, &skip));
    std::memset(ram.data() + psp_off(g_st.vertex_addr), 99, 64);
    CHECK(!psp_model_lod_draw(ram.data(), ++frame, 3, 30, emit, nullptr, &skip));
    CHECK(!psp_model_lod_draw(ram.data(), frame, 3, 31, emit, nullptr, &skip));
    // near: drawn in full; the rays get the stand-in when asked, and the full draw is then not captured for them
    std::memset(ram.data() + psp_off(g_st.vertex_addr), 7, 64);
    g_st.proj_matrix[15] = 1.f; emitted = 0;
    CHECK(!psp_model_lod_draw(ram.data(), ++frame, 3, 30, emit, nullptr, &skip) && !skip && emitted == 0 && rays_emitted == 0);
    CHECK(!psp_model_lod_draw(ram.data(), ++frame, 3, 30, emit, rays, &skip) && skip && emitted == 0 && rays_emitted == 1);
    CHECK(psp_model_lod_rays());   // a switch of its own, on by default
    psp_model_lod_set_rays(false); CHECK(!psp_model_lod_rays()); psp_model_lod_set_rays(true);
    g_st.proj_matrix[15] = 100.f;   // far with "Simple When Far" off: the full model, the rays still get the stand-in
    psp_model_lod_set_enabled(false);
    CHECK(!psp_model_lod_draw(ram.data(), ++frame, 3, 30, emit, rays, &skip) && skip && emitted == 0 && rays_emitted == 2);
    psp_model_lod_set_enabled(true);
     // far: drawn as the stand-in, whose own draw is what the rays capture
    CHECK(psp_model_lod_draw(ram.data(), ++frame, 3, 30, emit, rays, &skip) && !skip && emitted == 1 && rays_emitted == 2);
    // frame replay: the stand-in's bones on the frame before; its own again when that is long ago
    g_st.bone_matrix[0] = g_st.bone_matrix[4] = g_st.bone_matrix[8] = 1.f;
    for (float x : {1.f, 2.f, 3.f}) { g_st.bone_matrix[9] = x; psp_model_lod_draw(ram.data(), ++frame, 3, 30, bones, nullptr, &skip); CHECK(bone_now == x && (x == 1.f || bone_was == x - 1.f)); }
    frame += 10; g_st.bone_matrix[9] = 9.f; psp_model_lod_draw(ram.data(), frame, 3, 30, bones, nullptr, &skip); CHECK(bone_was == 9.f && !psp_model_lod_prev_bones());
    // near fighters seen for the first time together: one in full per frame, the others not at all in the first frame (no bones yet)
    // and as stand-ins until their turn; then all in full
    g_st.proj_matrix[15] = 1.f; frame += 1000;
    for (int f = 0; f < 5; f++, frame++) {
        int full = 0; emitted = 0;
        for (int i = 0; i < 4; i++) {
            g_st.vertex_addr = 0x08910000u + uint32_t(i) * 0x100u;
            std::memset(ram.data() + psp_off(g_st.vertex_addr), i + 1, 64);
            const bool standin = psp_model_lod_draw(ram.data(), frame, 3, 30, emit, nullptr, &skip);
            CHECK(standin == (i > f));   // in full once, in full from then on
            full += !standin;
        }
        CHECK(full == std::min(f + 1, 4));
        CHECK(emitted == (f == 0 ? 0 : 4 - full));
    }
    psp_model_lod_set_enabled(false); frame += 1000;   // stand-ins off: never one
    for (int i = 0; i < 4; i++) { g_st.vertex_addr = 0x08910000u + uint32_t(i) * 0x100u; CHECK(!psp_model_lod_draw(ram.data(), frame, 3, 30, emit, nullptr, &skip)); }
    psp_model_lod_set_enabled(true);
    for (const auto& p : files) std::remove(p.c_str());
    std::printf(failures ? "%d failed\n" : "ok\n", failures);
    return failures != 0;
}
