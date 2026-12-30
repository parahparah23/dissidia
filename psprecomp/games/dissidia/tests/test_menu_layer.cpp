// Host test of the menu layers' sprites and memory (runtime/menu_layer.h): a layer shows the same pictures whether it has the painter for itself or
// shares its canvas with other layers (frames inside frames, two threads, trims at any time), and what closed screens held goes back.
// Build and run: tests/run_menu_layer_test.sh
#include "menu_layer.h"
#include "psp_mem_report.h"

#include <cstdio>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

// ---- the renderer's side: remembers every sprite by its id, and what the last frame showed ----
namespace {
struct Pic { int w, h; uint64_t hash; };
std::mutex g_mu; std::unordered_map<uint64_t, Pic> g_pics; size_t g_missing = 0, g_most = 0;
thread_local uint64_t t_shown = 0;
std::atomic<int> g_lists{0}; std::atomic<bool> g_touch{false};   // lists handed over; whether the layer may leave out one that is the same
uint64_t mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0x100000001b3ull; return h ^ (h >> 29); }
int g_failed = 0;
void check(bool ok, const char* what) { if (!ok) { g_failed++; std::printf("FAILED: %s\n", what); } }
}
void ge_draw_layer_sprite_add(uint64_t id, int w, int h, const uint32_t* px) {
    uint64_t k = 1469598103934665603ull; for (size_t i = 0; i < size_t(w) * size_t(h); i++) k = mix(k, px[i]);
    std::lock_guard<std::mutex> lk(g_mu); g_pics[id] = Pic{w, h, k}; g_most = std::max(g_most, g_pics.size());
}
void ge_draw_layer_sprite_drop(uint64_t id) { std::lock_guard<std::mutex> lk(g_mu); g_pics.erase(id); }
void ge_draw_set_game_layer_sprites(int w, int h, const GeLayerQuad* q, int n, const GeLayerMark* m, int nm, uint32_t gen, const GeLayerVertex*, int nmesh, GeLayerLive) {
    std::lock_guard<std::mutex> lk(g_mu); g_lists++; uint64_t k = mix(mix(mix(uint64_t(w), uint64_t(h)), gen), uint64_t(nmesh));
    for (int i = 0; i < n; i++) {
        if (q[i].mark >= nm) { g_missing++; continue; }
        if (q[i].mark >= 0) {   // (what a mark is for the renderer, by value: the struct has unused bytes)
            const GeLayerMark& a = m[q[i].mark]; k = mix(k, uint64_t(a.still) | uint64_t(a.over) << 1 | uint64_t(a.outside) << 2 | 8u);
            const float v[8] = {a.ox, a.oy, a.lift, a.rise, a.size, a.grow, a.cur[0], a.prev[1]}; for (const float x : v) { uint32_t b; std::memcpy(&b, &x, 4); k = mix(k, b); }
        }
        const auto it = g_pics.find(q[i].id); if (it == g_pics.end()) { g_missing++; continue; }
        k = mix(mix(mix(mix(mix(k, uint64_t(q[i].x)), uint64_t(q[i].y)), uint64_t(it->second.w)), uint64_t(it->second.h)), it->second.hash);
    }
    t_shown = k;
}
void ge_draw_set_game_layer_copies(const GeLayerCopy*, int) {}
void ge_draw_set_game_layer(const uint32_t*, int, int) {}
void ge_draw_set_game_layer_rows(const uint32_t*, int, int, const uint8_t*) {}
void ge_draw_set_game_layer_zones(const uint32_t*, int, int, const uint16_t*) {}
void ge_draw_clear_game_layer() {}
uint64_t ge_draw_game_layer_serial() { return 0; }
bool ge_draw_game_layer_touch() { return g_touch; }   // (false: every frame is handed over)
bool psp_font_host_files(std::string*, std::string*) { return false; }

namespace {
using dissidia::LayerColor; using dissidia::MenuLayer;
struct Rng { uint32_t s; uint32_t operator()(uint32_t n) { s = s * 1664525u + 1013904223u; return (s >> 8) % n; } float f(float a, float b) { return a + (b - a) * float((*this)(10000)) / 10000.f; } };
uint32_t g_tile[64 * 64];
void prim(MenuLayer& L, Rng& r, float dx) {
    const LayerColor c{r.f(0, 255), r.f(0, 255), r.f(0, 255), r.f(0.05f, 1.2f)}; const float x = r.f(-20, 470) + dx, y = r.f(-10, 268);
    switch (r(8)) {
        case 0: L.band(x, y, x + r.f(1, 200), y + r.f(0.4f, 40), [&](float, float) { return c; }); break;
        case 1: { const float w = r.f(5, 300); L.band(x, y, x + w, y + r.f(0.4f, 60), [&](float u, float v) { LayerColor k = c; k.a *= std::min(1.f, std::max(0.f, (u - x) / w)); k.r += v; return k; }); break; }
        case 2: L.glow(x, y, r.f(1, 40), c); break;
        case 3: L.image(g_tile, 64, 64, int(r(20)), int(r(20)), 1 + int(r(40)), 1 + int(r(40)), x, y, r.f(2, 80), r.f(2, 60), r.f(0.1f, 1.f)); break;
        case 4: L.text("Some words " + std::to_string(r(50)), r(2), r.f(4, 14), x, y, c); break;
        case 7: L.logo_word("RECOMPILED", r.f(8, 16), 1.7f, x, y, r.f(0, 1), r(2) ? r.f(0, 1) : -1.f, r(2)); break;
        case 5: L.serif_caps("Settings " + std::to_string(r(9)), r.f(6, 16), 0.8f, 0.5f, x, y, c); break;
        default: L.note(77); L.notef(x); L.notef(y); L.notef(c.r); L.notef(c.a); if (L.want_raster()) for (int i = 0; i < 30; i++) for (int j = 0; j < 40; j++) L.blend(int(L.PX(x)) + j, int(L.PY(y)) + i, c.r, c.g, c.b, c.a * float(i) / 30.f);
    }
}
// Frame `f` of screen `id`: resting parts that change every 40 frames, moving parts, one drawn last. inner: another screen's whole frame in the middle.
template <class F> uint64_t frame(MenuLayer& L, uint32_t id, int f, F inner) {
    L.design_w = id == 2 ? 640 : 480; L.begin(id == 3 ? 2 : 2 + int(id + uint32_t(f / 90)) % 3);
    for (uint32_t i = 0; i < 14; i++) { Rng r{id * 977u + i * 131u + uint32_t(f / 40) * 7919u}; if (i % 7 == 3) L.set_zoom(0.5f + 0.1f * float(r(9)), r.f(0, 480), r.f(0, 272)); L.opacity = i % 5 == 2 ? 0.7f : 1.f; prim(L, r, 0.f); L.set_zoom(1, 0, 0); if (i == 7) inner(); }
    L.opacity = 1.f;
    for (uint32_t i = 0; i < 4; i++) { Rng r{id * 577u + i * 171u}; const float dx = float(f) * 0.31f * float(i + 1); if (i == 1) L.late([&L, r, dx]() mutable { prim(L, r, dx); }); else prim(L, r, dx); }
    for (uint32_t i = 0; i < 3; i++) {   // parts of moving points: single ones, a group of many small ones, one drawn last
        Rng r{id * 377u + i * 191u}; GeLayerMark m; m.still = i == 0; m.over = i == 1; m.cur[0] = float(f); m.prev[1] = float(f - 1); m.size = 1.f + 0.01f * float(f % 9);
        L.begin_mark(m, 240.f, 136.f); prim(L, r, 0.f);
        if (i == 1) { L.begin_group(); for (int j = 0; j < 30; j++) L.glow(240.f + r.f(-60, 60), 136.f + r.f(-60, 60) + 0.4f * float(f % 40), 2.f, LayerColor{200, 220, 255, 0.8f}); L.end_group(); }
        if (i == 2) L.late([&L, r]() mutable { prim(L, r, 0.f); });
        L.end_mark(); prim(L, r, 0.f);
    }
    L.publish(); return t_shown;
}
uint64_t frame(MenuLayer& L, uint32_t id, int f) { return frame(L, id, f, [] {}); }
size_t alive() { std::lock_guard<std::mutex> lk(g_mu); return g_pics.size(); }
int64_t canvas_bytes() { return psp_mem::owner("menu canvas").load(); }
void rest(int keep_ms) { std::this_thread::sleep_for(std::chrono::milliseconds(keep_ms + 5)); for (int i = 0; i < 400; i++) MenuLayer::trim(keep_ms); }
}

int main() {
    for (uint32_t i = 0; i < 64 * 64; i++) g_tile[i] = i * 2654435761u | (i % 3 ? 0xFF000000u : 0x40000000u);
    constexpr int kFrames = 220; constexpr uint32_t kScreens = 4;
    std::vector<uint64_t> want[kScreens];
    for (uint32_t s = 0; s < kScreens; s++) { MenuLayer L("alone", true); for (int f = 0; f < kFrames; f++) want[s].push_back(frame(L, s, f)); L.release(); }   // one after another: the canvas is each one's own
    rest(0); check(alive() == 0 && canvas_bytes() == 0, "a released layer leaves nothing");

    static MenuLayer L[kScreens] = {{"a", true}, {"b", true}, {"c", true}, {"d", false}};
    size_t bad = 0;
    for (int f = 0; f < kFrames; f++) {
        uint64_t in = 0, got = frame(L[0], 0, f, [&] { if (f % 3 == 0) in = frame(L[1], 1, f); });
        bad += got != want[0][size_t(f)] || (f % 3 == 0 && in != want[1][size_t(f)]);
        if (f % 3) bad += frame(L[1], 1, f) != want[1][size_t(f)];
        if (f % 5 == 2) { L[2].begin(3); Rng r{uint32_t(f)}; prim(L[2], r, 0.f); }   // begun, then given up
        bad += frame(L[2], 2, f) != want[2][size_t(f)];
    }
    std::printf("three layers in turn, frames inside frames: %d frames each, %zu wrong, canvases %.1f MB\n", kFrames, bad, double(canvas_bytes()) / 1048576.0);
    check(bad == 0 && g_missing == 0, "layers that share a canvas show what they show alone");
    const int64_t shared_bytes = canvas_bytes(); check(shared_bytes <= 3 * int64_t(640 * 4) * 272 * 4 * 16, "no more canvases than frames inside each other");

    std::atomic<size_t> wrong{0}; std::atomic<bool> stop{false}; size_t trims = 0;   // two painting threads, and trims that find a layer between two frames now and then
    auto paint = [&](uint32_t a, uint32_t b) { for (int f = 0; f < kFrames; f++) { wrong += frame(L[a], a, f) != want[a][size_t(f)]; if (f % 8 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(3)); wrong += frame(L[b], b, f) != want[b][size_t(f)]; } };
    std::thread t1(paint, 0, 1), t2(paint, 3, 2), t3([&] { while (!stop) { MenuLayer::trim(1); trims++; std::this_thread::sleep_for(std::chrono::microseconds(200)); } });
    t1.join(); t2.join(); stop = true; t3.join();
    std::printf("two threads and %zu trims: %zu of %u frames wrong, %zu sprites missing\n", trims, size_t(wrong), kFrames * 4, g_missing);
    check(wrong == 0 && g_missing == 0, "painting on two threads while trim() runs");

    for (uint32_t s = 0; s < kScreens; s++) frame(L[s], s, 0);
    const size_t before = alive(); MenuLayer::trim(60000); check(alive() == before, "a screen shown just now keeps its sprites");
    rest(20); std::printf("closed: %zu sprites -> %zu, canvases %.1f MB\n", before, alive(), double(canvas_bytes()) / 1048576.0);
    check(alive() == 0 && canvas_bytes() == 0, "closed screens hold nothing");
    bad = 0; for (uint32_t s = 0; s < kScreens; s++) for (int f = 0; f < 3; f++) bad += frame(L[s], s, f) != want[s][size_t(f)];
    check(bad == 0 && g_missing == 0, "a screen opened again shows the same");

    {   // a busy screen: 60 new sprites a frame. Those seen once go soon, and never one of the frame shown
        g_most = 0; MenuLayer H("hud", true);
        for (int f = 0; f < 400; f++) { H.begin(2); for (int i = 0; i < 60; i++) H.glow(float(i * 8), 100.f + 0.013f * float(f * 60 + i), 1.5f, LayerColor{255, 255, 255, 1.f}); H.publish(); }
        const size_t most = g_most; g_most = 0; H.begin(2); for (int i = 0; i < 6000; i++) H.glow(float(i % 480), 0.045f * float(i), 1.f, LayerColor{255, 0, 0, 1.f}); H.publish();
        for (int f = 0; f < 3; f++) { H.begin(2); for (int i = 0; i < 6000; i++) H.glow(float(i % 480), 0.045f * float(i), 1.f, LayerColor{255, 0, 0, 1.f}); H.publish(); }
        std::printf("60 new sprites a frame: at most %zu alive; 6,000 in one frame: %zu missing\n", most, g_missing);
        check(most < 60 * 24 + 200 && g_missing == 0, "one-frame sprites go, shown ones stay"); H.release();
    }
    {   // a part of a moving point: painted once however far it goes, and a frame is handed over only while something moves
        MenuLayer H("marks", true); g_touch = true; const size_t others = alive(); const auto one = [&](int f, bool still, float size) {
            GeLayerMark m; m.still = still; m.cur[0] = m.prev[0] = float(f); if (!still) m.prev[0] = float(f - 1); m.size = size;
            H.begin(2); H.begin_mark(m, 240.f, 136.f); H.glow(240.f, 136.f, 20.f, LayerColor{255, 80, 80, 1.f}); H.end_mark(); H.publish(); };
        g_lists = 0; for (int f = 0; f < 200; f++) one(f, false, 1.f + 0.01f * float(f));
        const int moving = g_lists; const size_t kept = alive() - others;
        g_lists = 0; for (int f = 0; f < 200; f++) one(7, true, 1.f); const int resting = g_lists;
        std::printf("a part of a moving point: %zu sprites in 200 frames, %d lists; at rest %d lists\n", kept, moving, resting);
        check(kept == 1 && moving == 200, "a mark that moves needs no new sprite"); check(resting == 1, "a mark at rest is handed over once");
        H.release(); g_touch = false; check(g_missing == 0, "no sprite missing");
    }
    std::printf(g_failed ? "menu_layer: %d checks FAILED\n" : "menu_layer: all checks passed\n", g_failed);
    return g_failed != 0;
}
