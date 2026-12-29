// The F2 mark (psp_mark.h): F2 arms it, the next 3D scene's draws are collected, and the present after it saves the picture and the text.
#include "psp_mark.h"

#include "psp_ge_draw.h"
#include "psp_ge_texture.h"
#include "psp_relief.h"
#include "psp_grass.h"
#include "psp_report.h"
#include "psp_screenfx.h"
#include "psp_settings.h"
#include "psp_tex_pack.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <thread>

std::string psp_git_commit();   // psp_report.cpp
std::string psp_release_version();

namespace {
enum State { kIdle, kArmed, kReady, kCollecting, kSaving };   // kReady: a present went by, so the next scene clear is a frame's first (a frame can clear again before its effects)
std::atomic<int> g_state{kIdle};
std::atomic<int64_t> g_since{0};
std::vector<MarkSurface> g_list;   // render thread
std::string (*g_info)() = nullptr;

int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void line(std::string* s, const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    *s += b;
    *s += '\n';
}

void surface(std::string* s, const MarkSurface& m) {
    line(s, "  %016llx  x %3.0f-%3.0f%%  y %3.0f-%3.0f%%  %5d triangles  %s", (unsigned long long)m.id, m.x0 * 100, m.x1 * 100, m.y0 * 100, m.y1 * 100,
         m.triangles, m.solid ? "solid" : "see-through");
    if (m.centre_w < 1e29f) line(s, "      at the middle: distance %.2f, world %.2f %.2f %.2f", m.centre_w, m.centre[0], m.centre[1], m.centre[2]);
}

std::string describe(int w, int h) {
    std::string s;
    line(&s, "version %s (%s), window %dx%d", psp_release_version().c_str(), psp_git_commit().c_str(), w, h);
    line(&s, "stage id %d", psp_stage_id());
    if (g_info) s += g_info();
    float v[12], p[16];
    if (ge_draw_last_view_proj(v, p)) {
        float eye[3], to[3];
        for (int i = 0; i < 3; ++i) {
            eye[i] = -(v[i * 3] * v[9] + v[i * 3 + 1] * v[10] + v[i * 3 + 2] * v[11]);
            to[i] = eye[i] - 10.f * v[i * 3 + 2];
        }
        line(&s, "camera (debug socket, after DCAM 1): DCAM LOOK %.3f %.3f %.3f %.3f %.3f %.3f", eye[0], eye[1], eye[2], to[0], to[1], to[2]);
    }
    line(&s, "raised surfaces: level %d, grass: level %d, trees: level %d, crystals: level %d", psp_relief_level(), psp_grass_level(), psp_trees_level(), psp_crystals_level());
    s += "saved graphics settings:";
    // only these: settings.ini also holds names and online details
    for (const char* k : {"renderer", "upscale", "hud_scale", "dynamic_res", "hd_textures", "aniso", "post_aa", "bloom", "ssao", "ssr", "contact_shadows", "rt_shadow_level",
                          "rt_refl_level", "rt_refl_fx", "rt_soft", "hdr", "widescreen", "tall_screen", "fov", "fps"}) {
        const std::string val = psp_settings_saved_value(k);
        if (!val.empty()) s += std::string(" ") + k + "=" + val;
    }
    s += "\n\n";
    const int c = psp_mark_centre(g_list);
    if (c >= 0) { s += "in the middle of the screen (texture id):\n"; surface(&s, g_list[size_t(c)]); }
    std::sort(g_list.begin(), g_list.end(), [](const MarkSurface& a, const MarkSurface& b) { return a.centre_w != b.centre_w ? a.centre_w < b.centre_w : a.triangles > b.triangles; });
    line(&s, "\nall %zu surfaces of the 3D scene, those at the middle first (0%% = left / top; a surface may be hidden behind another):", g_list.size());
    for (const MarkSurface& m : g_list) surface(&s, m);
    return s;
}
}  // namespace

void psp_mark_set_info(std::string (*fn)()) { g_info = fn; }

void psp_mark_request() {
    int idle = kIdle;
    g_since.store(now_ms());
    if (g_state.compare_exchange_strong(idle, kArmed)) ge_texture_want_ids(true);
}

std::vector<MarkSurface>* psp_mark_list() { return g_state.load(std::memory_order_relaxed) == kCollecting ? &g_list : nullptr; }

void psp_mark_scene_begin() {
    if (g_state.load(std::memory_order_relaxed) != kReady) return;
    g_list.clear();
    g_state.store(kCollecting);
}

bool psp_mark_due() {
    int st = g_state.load(std::memory_order_relaxed);
    if (st == kArmed) g_state.store(st = kReady);
    if (st == kCollecting && !g_list.empty()) return true;
    if ((st != kReady && st != kCollecting) || now_ms() - g_since.load() < 500) return false;
    g_list.clear();   // a menu: no 3D scene, the picture alone
    return true;
}

void psp_mark_save(std::vector<uint8_t> rgba, int w, int h) {
    g_state.store(kSaving);
    std::thread([text = describe(w, h), rgba = std::move(rgba), w, h]() mutable {
        const std::time_t t = std::time(nullptr);
        char name[40];
        std::strftime(name, sizeof name, "marks/%Y%m%d-%H%M%S", std::localtime(&t));
        std::error_code ec;
        std::filesystem::create_directories("marks", ec);
        for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
        std::ofstream f(std::string(name) + ".txt", std::ios::binary);
        f << text;
        f.close();
        const bool ok = psp_png_encode_rgba((std::string(name) + ".png").c_str(), rgba.data(), w, h) && f;
        std::fprintf(stderr, "[MARK] %s %s.png / .txt\n", ok ? "saved" : "could not write", name);
        ge_draw_toast(((ok ? "Marked: " : "Could not write ") + std::string(name)).c_str(), 2500);
        ge_texture_want_ids(ge_draw_wide_hud() || ge_draw_lock_ring());
        g_state.store(kIdle);
    }).detach();
}
