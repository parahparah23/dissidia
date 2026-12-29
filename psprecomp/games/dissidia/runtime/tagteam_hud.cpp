// games/dissidia/runtime/tagteam_hud.cpp - the tag team battle's own HUD, drawn in the game's style on the game layer (menu_layer.h,
// ge_draw_set_game_layer) at the output resolution:
//   - a compact panel for each fighter who is not on the game's big panel: the character's face strip (the menus' "face in name" picture,
//     menu/jp/common/chara_face_in_name/p_<code>_face_in_name.gim, as on the Customization screen), the name in the game's bold face, a thin
//     HP bar in the retail HUD's blues and the HP / BRV numbers;
//   - the reserve of each side: the face strips of the members still to come, the next one in front;
//   - the "NAME JOINS THE BATTLE" banner.
// The data is handed in by tagteam.cpp (tagteam_hud_draw, once per tick) and drawn by tagteam_layer_frame (once per frame, with the
// effects of tagteam_fx.cpp on the same layer).
#include "psp_touch.h"
#include "tagteam_hud.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <thread>
#include <condition_variable>
#include <mutex>
#include "gim_decode.h"
#include "menu_layer.h"
#include "package_mods.h"
#include "chara_art.h"
#include "prompt_glyphs.h"
#include "psp_ge_draw.h"
#include "psp_vr.h"
#include "psp_runtime.h"
#include "hle/psp_hle_io.h"
#include "../../../runtime/src/hle/psp_savedata_dialog.h"
#define ENV_ONCE(name) ([]() -> const char* { static const char* e = std::getenv(name); return e; }())   // read once per call site (getenv per frame showed up in perf)

std::string dissidia_mods_dir();   // hooks_io.cpp
int dissidia_ex_cores(float (*P)[3], int max);   // framerate.cpp
const dissidia::GimImage* dissidia_user_icon(int n);   // tagteam_result.cpp
int dissidia_ttnet_pause_menu(int* sel);   // tagteam_net.cpp: the online pause menu (0 closed, 1 menu, 2 forfeit confirm, 3 forfeit sent)
void dissidia_menu_draw_hand(dissidia::MenuLayer& L, float x, float y, float a);   // menu_settings.cpp

void psp_split_get(int* n, int* view);   // psp_render_queue.cpp: split screen, the view being made
bool dissidia_rb_glide(uint32_t actor, float out[3]);   // rollback.cpp
namespace {

using dissidia::LayerColor;
dissidia::MenuLayer g_layer("hud", true);
struct HudInit { HudInit() { g_layer.incremental = false; } } g_hud_init;
bool g_layer_shown = false;
std::vector<TagHudFighter> g_fighters;
std::vector<TagHudReserve> g_reserves;
std::vector<TagHudOverhead> g_overhead; int g_overhead_style = 0; bool g_hide_panels = false;
const uint8_t* g_hud_ram = nullptr;
float (*g_top_fn)(uint32_t) = nullptr;
float top_of(uint32_t a) { return g_top_fn ? g_top_fn(a) : 2.05f; }
bool smooth_old();
// The parts over the fighters are painted once at this place of the layer and shown where the fighter is in every picture (MenuLayer::begin_mark).
constexpr float kMarkX = 240.f, kMarkY = 136.f;
bool marks_on() { return g_layer.has_marks() && !smooth_old(); }
bool g_marks_over = false;   // the ones that lie over the HUD do so in this frame (not over the pause menu or the tag-in menu)
double g_vig_t0 = -10.0, g_vig_dur = 0.4; float g_vig_str = 0.f; int g_vig_side = 0;
float g_pic_shift = 0.f, g_pic_w = 480.f;   // widescreen: shift of the 480 layout on the wide canvas, canvas width
// With Spread HUD on, the side panels and reserve rows go toward the screen edges by the same share as the retail HUD's
// sides (Spread Amount); side 0 is yours (left).
float spread_dx(int side) {
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_SPREAD_OLD") != nullptr;
    if (old || g_pic_shift <= 0.f || !ge_draw_wide_hud()) return 0.f;
    const float d = g_pic_shift * static_cast<float>(ge_draw_wide_hud_amount()) / 100.f;
    return side == 0 ? -d : d;
}
// the lock-on screen pulse (red-orange edges)
bool g_intro_running = false;
TagHudLockInd g_lockind; std::map<uint32_t, double> g_lock_new; double g_lock_me_new = -10.0;   // actor -> wall-clock time it newly locked on
std::string g_banner;
struct NetBadge { int mode = 0, ping = -1, delay = 0; } g_netbadge;   // online battle netcode badge at the top (0 = off, 1 = lock step, 2 = rollback)
std::string g_spec_label;   // ffa-spectate: "Spectating NAME - L: next" (view only, this machine)
struct Notice { std::string text; int kind; double until, start; };   // wall-clock seconds
std::vector<Notice> g_notices;
TagHudMenu g_tagmenu;   // the tag-in menu's strip
float g_bigcd[2] = {-1.f, -1.f}; int g_bigcd_s[2] = {0, 0}; std::map<uint32_t, float> g_cd_was; std::map<uint32_t, double> g_cd_ready;   // the big panels' team cooldowns; per panel key: last value, when it ran out

// ---- HP damage indicator (PSPRECOMP_TAGTEAM_HPDMG: 0 off, 1 panel number + trail + feed (default), 2 + a floating number at the fighter;
// PSPRECOMP_TAGTEAM_HPFEED=0 hides the feed line). Presentation only (wall clock, nothing in the simulation reads it). ----
struct HitRec { TagHudHit h; double t0; };
std::vector<HitRec> g_hits;
uint32_t g_big[2] = {0, 0};
int hpdmg_mode() { static const int m = [] { const char* e = ENV_ONCE("PSPRECOMP_TAGTEAM_HPDMG"); return e ? std::atoi(e) : 1; }(); return m; }
bool hpfeed_on() { static const bool b = [] { const char* e = ENV_ONCE("PSPRECOMP_TAGTEAM_HPFEED"); return !(e && std::atoi(e) == 0); }(); return b; }
constexpr double kNumLife = 1.2, kFeedLife = 2.3, kTrailLife = 1.0;
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---- the characters' face strips (128 x 32 GIM; the picture is the top 26 rows) ----
struct Face { bool tried = false; dissidia::GimImage img, flipped, soft[2]; };   // flipped: the strip mirrored (the enemy side's panels face the other way); soft: the eyes with both ends fading out, [1] mirrored
std::map<std::string, Face> g_faces;
const dissidia::GimImage* face(const std::string& code) {
    if (code.empty()) return nullptr;
    Face& f = g_faces[code];
    if (!f.tried) {
        f.tried = true;
        std::vector<uint8_t> b;
        const std::string path = "menu/jp/common/chara_face_in_name/p_" + code + "_face_in_name.gim";
        if (dissidia::read_asset(psp_path_to_host("disc0:/PSP_GAME/USRDIR/DATA"), dissidia_mods_dir(), path, &b) && !b.empty()) {
            std::string err;
            if (!dissidia::gim_decode(b.data(), b.size(), 0, &f.img, &err)) std::fprintf(stderr, "[TAGHUD] %s: %s\n", path.c_str(), err.c_str());
        } else std::fprintf(stderr, "[TAGHUD] %s: not read\n", path.c_str());
    }
    return f.img.w > 0 ? &f.img : nullptr;
}
// The eyes of a face strip with both ends fading out (the panels). Made once per character and side.
const dissidia::GimImage* soft_face(const std::string& code, bool mirror) {
    const dissidia::GimImage* g = face(code); if (!g || g->w < 96 || g->h < 26) return g;
    dissidia::GimImage& o = g_faces[code].soft[mirror ? 1 : 0];
    if (o.w == 0) {
        o = *g; o.w = 96; o.h = 26; o.rgba.assign(96u * 26u, 0u);
        int c0 = 96, c1 = 0;   // the columns the portrait fills (some end in a straight cut before the strip does): the fades start there
        for (int xx = 0; xx < 96; xx++) { int op = 0; for (int yy = 0; yy < 26; yy++) op += (g->rgba[static_cast<size_t>(yy) * static_cast<size_t>(g->w) + static_cast<size_t>(xx)] >> 24) > 100u; if (op >= 6) { c0 = std::min(c0, xx); c1 = std::max(c1, xx + 1); } }
        if (c1 <= c0) { c0 = 0; c1 = 96; }
        const float in = std::min(22.f, 0.3f * static_cast<float>(c1 - c0)), out = std::min(34.f, 0.42f * static_cast<float>(c1 - c0));
        for (int yy = 0; yy < 26; yy++) for (int xx = 0; xx < 96; xx++) {
            const uint32_t p = g->rgba[static_cast<size_t>(yy) * static_cast<size_t>(g->w) + static_cast<size_t>(xx)]; auto ease = [](float t) { t = std::clamp(t, 0.f, 1.f); return t * t * (3.f - 2.f * t); };
            const float k = ease((static_cast<float>(xx - c0) + 0.5f) / in) * ease((static_cast<float>(c1 - xx) - 0.5f) / out) * (1.f - 0.45f * ease((static_cast<float>(yy) - 14.f) / 12.f));
            o.rgba[static_cast<size_t>(yy) * 96u + static_cast<size_t>(mirror ? 95 - xx : xx)] = (p & 0xFFFFFFu) | (static_cast<uint32_t>(static_cast<float>(p >> 24) * k + 0.5f) << 24);
        }
    }
    return &o;
}
// the face strip with its right end fading out (the strip's own art fades to the menu's plate; over the battle it ends softly)
void draw_face(const std::string& code, float x, float y, float w, float h, float alpha, bool mirror, bool keep_aspect = false) {   // keep_aspect: only the part of the strip at the frame's own aspect, from the portrait's end (no squashed faces, no strip art)
    const dissidia::GimImage* g = face(code);
    if (!g) { g_layer.band(x, y, x + w, y + h, [&](float, float) { return LayerColor{40, 44, 70, 0.7f * alpha}; }); return; }
    const int sh = std::min(g->h, 26);
    const int sw = keep_aspect ? std::clamp(static_cast<int>(sh * w / std::max(h, 1.f) + 0.5f), 1, g->w) : g->w;
    if (mirror && !ENV_ONCE("PSPRECOMP_TAGTEAM_HUDFLIP_OFF")) {   // the right-side panels' portraits face the other way (a pre-mirrored copy: negative sizes draw nothing)
        Face& fc = g_faces[code];
        if (fc.flipped.w == 0) {
            fc.flipped = fc.img; const int W = fc.img.w;
            for (int yy = 0; yy < fc.img.h; yy++) for (int xx = 0; xx < W; xx++) fc.flipped.rgba[static_cast<size_t>(yy) * W + xx] = fc.img.rgba[static_cast<size_t>(yy) * W + (W - 1 - xx)];
        }
        g_layer.image(fc.flipped.rgba.data(), fc.flipped.w, fc.flipped.h, fc.flipped.w - sw, 0, sw, sh, x, y, w, h, alpha);
        return;
    }
    g_layer.image(g->rgba.data(), g->w, g->h, 0, 0, sw, sh, x, y, w, h, alpha);
}

// ---- pieces in the retail HUD's colours ----
const LayerColor kPlate{14, 16, 40, 0.62f}, kEdgeL{120, 170, 255, 0.95f}, kEdgeR{255, 120, 110, 0.95f};
void plate(float x0, float y0, float x1, float y1, float a, bool right) {   // a dark plate fading towards the screen centre
    g_layer.band(x0, y0, x1, y1, [&](float x, float) {
        const float t = right ? (x1 - x) / (x1 - x0) : (x - x0) / (x1 - x0);
        return LayerColor{kPlate.r, kPlate.g, kPlate.b, kPlate.a * a * (1.f - 0.65f * t)};
    });
}
void hp_bar(float x, float y, float w, float frac, bool right, float a) {   // the retail HP bar: cyan to deep blue, a light top line
    frac = std::clamp(frac, 0.f, 1.f);
    g_layer.band(x, y, x + w, y + 3.2f, [&](float, float) { return LayerColor{20, 24, 44, 0.85f * a}; });
    const float fx0 = right ? x + w * (1.f - frac) : x, fx1 = right ? x + w : x + w * frac;
    const bool low = frac < 0.25f;
    g_layer.band(fx0, y, fx1, y + 3.2f, [&](float xx, float yy) {
        const float t = (xx - x) / std::max(1.f, w), top = yy < y + 1.f ? 1.f : 0.f;
        if (low) return LayerColor{255.f, 150.f + 40.f * top, 60.f + 60.f * top, a};
        return LayerColor{40.f + 60.f * t + 80.f * top, 170.f + 50.f * t + 40.f * top, 255.f, a};
    });
}
void shadow_text(const std::string& s, bool bold, float em, float x, float base, LayerColor c) {
    for (const auto& o : {std::pair<float, float>{0.5f, 0.5f}, {0.5f, 0.f}, {0.f, 0.5f}, {-0.4f, 0.f}, {0.f, -0.4f}})
        g_layer.text(s, bold, em, x + o.first, base + o.second, LayerColor{10, 10, 30, 0.8f * c.a});
    g_layer.text(s, bold, em, x, base, c);
}
float text_w(const std::string& s, bool bold, float em) { return g_layer.text(s, bold, em, 0, 0, LayerColor{0, 0, 0, 0}, true); }

// the EX gauge as the retail HUD's vertical tube (purple, filling from the bottom), at the panel's outer edge. Full: gold with a glow (as retail);
// EX Mode (the gauge drains): pulsing magenta.
void ex_tube(float x, float y0, float y1, float frac, bool full, bool exmode, float a, double t) {
    frac = std::clamp(frac, 0.f, 1.f);
    const float w = 3.4f, h = y1 - y0, fy = y1 - h * frac;
    g_layer.band(x, y0, x + w, y1, [&](float xx, float) { const float e = std::fabs(xx - (x + w / 2.f)) / (w / 2.f); return LayerColor{26, 18, 52, (0.85f - 0.25f * e) * a}; });
    const float pulse = exmode ? 0.5f + 0.5f * static_cast<float>(std::sin(t * 9.0)) : 0.f;
    g_layer.band(x + 0.4f, fy, x + w - 0.4f, y1 - 0.3f, [&](float xx, float yy) {
        const float e = std::fabs(xx - (x + w / 2.f)) / (w / 2.f), k = (yy - fy) / std::max(1.f, y1 - fy), hi = 1.f - e;
        if (exmode) return LayerColor{230.f + 25.f * hi, 90.f + 120.f * pulse * hi, 230.f + 25.f * hi, a};
        if (full) return LayerColor{255.f, 170.f + 70.f * hi, 40.f + 120.f * hi, a};   // full: gold, as the retail tube
        return LayerColor{120.f + 60.f * hi - 30.f * k, 60.f + 60.f * hi - 20.f * k, 210.f + 45.f * hi, a};
    });
    if (full || exmode) {   // glow around the full tube
        const float ga = exmode ? 0.25f + 0.35f * pulse : 0.35f;
        g_layer.band(x - 1.2f, fy - 1.f, x + w + 1.2f, y1 + 0.5f, [&](float xx, float) { const float d = std::min(std::fabs(xx - x), std::fabs(xx - (x + w))); return LayerColor{255.f, exmode ? 120.f : 200.f, exmode ? 255.f : 80.f, (xx >= x && xx <= x + w) ? 0.f : ga * a * (1.f - std::min(1.f, d / 1.2f))}; });
    }
}
// the assist gauge as the retail HUD's two chevrons under the HP bar (each a level of 5000), dark red to orange; a full level brightens
void assist_chevrons(float x, float y, float w, float frac, bool right, bool has, float a) {
    frac = std::clamp(frac, 0.f, 1.f);
    const float h = 2.8f, gap = 1.6f, sw = (w - gap) / 2.f, sl = 1.6f;   // slant
    for (int s = 0; s < 2; s++) {
        const float sx = x + s * (sw + gap);
        const int lev = right ? 1 - s : s;   // levels fill from the panel's outer edge
        const float lf = std::clamp(frac * 2.f - lev, 0.f, 1.f);
        auto inside = [&](float xx, float yy) { const float d = (yy - y) / h * sl; const float l = right ? sx + sl - d : sx + d, r = l + sw - sl; return xx >= l && xx <= r; };
        g_layer.band(sx, y, sx + sw, y + h, [&](float xx, float yy) { return inside(xx, yy) ? LayerColor{18, 18, 36, 0.85f * a} : LayerColor{0, 0, 0, 0}; });
        if (lf <= 0.f) continue;
        const float fx0 = right ? sx + sw * (1.f - lf) : sx, fx1 = right ? sx + sw : sx + sw * lf, lit = lf >= 1.f ? 1.f : 0.f;
        g_layer.band(fx0, y, fx1, y + h, [&](float xx, float yy) {
            if (!inside(xx, yy)) return LayerColor{0, 0, 0, 0};
            const float t = (xx - sx) / sw, top = yy < y + 0.9f ? 1.f : 0.f, k = right ? 1.f - t : t;
            const float aa = (has ? 1.f : 0.45f) * a;
            return LayerColor{190.f + 50.f * k + 15.f * top + 10.f * lit, 40.f + 70.f * k + 60.f * top + 70.f * lit, 30.f + 20.f * top + 40.f * lit, aa};
        });
    }
}


// "-1234": pops in (scale 1.25 -> 1.0 in 0.15 s), holds 0.6 s, drifts up and fades (0.4 s). Anchor x is the number's
// near edge (left, or right when `right`); y is the baseline at rest.
void dmg_number(const TagHudHit& h, double age, float ax, float y, bool right, float em0, float rise_px) {
    const float t = static_cast<float>(age);
    const bool old = ENV_ONCE("PSPRECOMP_TAGTEAM_PANEL_SHAKE_OLD") != nullptr;   // =1: made anew in every frame
    const auto steps = [&](float v, float n) { return old ? v : std::ceil(v * n) / n; };   // (every new look is nine new GPU sprites)
    const float pop = t < 0.15f ? 1.25f - 0.25f * (old ? t / 0.15f : std::floor(t / 0.05f) / 3.f) : 1.f;
    const float fin = steps(std::min(1.f, t / 0.05f), 2.f), fout = t > 0.75f ? steps(std::max(0.f, 1.f - (t - 0.75f) / 0.4f), 6.f) : 1.f, a = fin * fout;
    if (a <= 0.01f) return;
    float dy = -rise_px * (t > 0.75f ? (t - 0.75f) / 0.4f : 0.f) - 1.5f * std::min(1.f, t / 0.15f); const float up = dy; const bool moved = !old && g_layer.nudge(0.f, up); if (moved) dy = 0.f;
    const float em = em0 * pop;
    const std::string s = "-" + std::to_string(h.dmg);
    const float w = text_w(s, true, em), x = right ? ax - w : ax, by = y + dy;
    const LayerColor edge = h.ko ? LayerColor{255, 60, 40, 0.95f * a} : LayerColor{255, 110, 40, 0.9f * a};
    for (const auto& o : {std::pair<float, float>{0.8f, 0.f}, {-0.8f, 0.f}, {0.f, 0.8f}, {0.f, -0.8f}, {0.6f, 0.6f}, {-0.6f, 0.6f}, {0.6f, -0.6f}, {-0.6f, -0.6f}})
        g_layer.text(s, true, em, x + o.first, by + o.second, edge);
    g_layer.text(s, true, em, x, by, h.ko ? LayerColor{255, 236, 200, a} : LayerColor{255, 255, 255, a});
    if (moved) g_layer.nudge(0.f, -up);
}
// the hits of one victim that are still showing a number, oldest first; k = index for stacking
void hit_numbers_at(uint32_t victim, double tnow, float ax, float y, bool right, float em, float rise) {
    if (!victim || hpdmg_mode() <= 0) return;
    int k = 0;
    for (const HitRec& r : g_hits) if (r.h.victim == victim && tnow - r.t0 < kNumLife) { dmg_number(r.h, tnow - r.t0, ax, y - 0.75f * em * k, right, em, rise); k++; }
}
// the lost chunk as a lighter trail on a panel's HP bar: waits 0.35 s, then shrinks away (retail's delayed bar)
void hp_trail(uint32_t victim, double tnow, float x, float y, float w, float cur_frac, bool right, float a, float h = 3.2f) {
    if (!victim || hpdmg_mode() <= 0) return;
    const HitRec* last = nullptr; int from = 0;
    for (const HitRec& r : g_hits) if (r.h.victim == victim && tnow - r.t0 < kTrailLife) { if (!last) from = r.h.hp_before; from = std::max(from, r.h.hp_before); last = &r; }
    if (!last) return;
    const float age = static_cast<float>(tnow - last->t0), p = std::clamp((age - 0.35f) / 0.55f, 0.f, 1.f), e = p * p * (3.f - 2.f * p);
    const float hi = std::clamp((float(from) + (float(last->h.hp_after) - float(from)) * e) / float(std::max(1, last->h.hp_max)), 0.f, 1.f), lo = std::clamp(cur_frac, 0.f, 1.f);
    if (hi <= lo) return;
    const float x0 = right ? x + w * (1.f - hi) : x + w * lo, x1 = right ? x + w * (1.f - lo) : x + w * hi;
    const float fa = a * (age < 0.9f ? 1.f : (1.f - (age - 0.9f) / 0.1f));
    g_layer.band(x0, y, x1, y + h, [&](float, float yy) { return LayerColor{255.f, 236.f - 30.f * (yy - y) / h, 205.f, 0.95f * fa}; });
}
// a short red wash over a panel at the moment of the hit
void hit_wash(uint32_t victim, double tnow, float x0, float y0, float x1, float y1, float a) {
    if (!victim || hpdmg_mode() <= 0) return;
    for (const HitRec& r : g_hits) if (r.h.victim == victim && tnow - r.t0 < 0.3) {
        const float k = 1.f - static_cast<float>(tnow - r.t0) / 0.3f;
        g_layer.band(x0, y0, x1, y1, [&](float, float) { return LayerColor{255, 70, 50, 0.3f * k * a}; });
    }
}
// the feed: the newest hits as small lines "ATT > VICTIM  -1234" (side coloured names), top centre, 3 lines at most, 2.3 s each
void hit_feed(double tnow, float top) {   // top: below the job-power bars shown along the top edge (they used to cover the feed)
    if (hpdmg_mode() <= 0 || !hpfeed_on()) return;
    std::vector<const HitRec*> live;
    for (const HitRec& r : g_hits) if (tnow - r.t0 < kFeedLife) live.push_back(&r);
    if (live.size() > 3) live.erase(live.begin(), live.end() - 3);
    const float em = 9.4f, cx = 240.f, step = 10.5f; float y = top + 22.f + step * (static_cast<int>(live.size()) - 1);
    // newest at the bottom, older lines above, top centre under the retail top bar
    for (size_t i = live.size(); i-- > 0; y -= step) {
        const HitRec& r = *live[i]; const float age = static_cast<float>(tnow - r.t0);
        const float a0 = std::min(std::min(1.f, age / 0.12f), std::clamp((static_cast<float>(kFeedLife) - age) / 0.5f, 0.f, 1.f));
        const bool old = ENV_ONCE("PSPRECOMP_TAGTEAM_PANEL_SHAKE_OLD") != nullptr; const float a = old ? a0 : std::ceil(a0 * 6.f) / 6.f;   // (the fade in steps, the slide by whole pixels: no new GPU sprites in every frame)
        if (a0 <= 0.01f) continue;
        const float slide = (1.f - a0) * 6.f; const bool moved = !old && g_layer.nudge(slide, 0.f);
        const LayerColor ca = r.h.aside == 0 ? kEdgeL : kEdgeR, cv = r.h.vside == 0 ? kEdgeL : kEdgeR;
        const std::string an = r.h.aname, vn = r.h.vname, arrow = " > ", num = "  -" + std::to_string(r.h.dmg), ko = r.h.ko ? "  KO" : "";
        const float wa = an.empty() ? 0.f : text_w(an, true, em) + text_w(arrow, true, em), wv = text_w(vn, true, em), wn = text_w(num, true, em), wk = ko.empty() ? 0.f : text_w(ko, true, em);
        const float tw = wa + wv + wn + wk, x0 = cx - tw / 2.f + (moved ? 0.f : slide);
        g_layer.band(x0 - 8.f, y - 0.84f * em, x0 + tw + 8.f, y + 0.27f * em, [&](float x, float) { const float d = std::fabs(x - (x0 + tw / 2.f)) / (tw / 2.f + 8.f); return LayerColor{14, 16, 40, 0.55f * a * (1.f - std::pow(d, 3.f))}; });
        float x = x0;
        if (!an.empty()) { shadow_text(an, true, em, x, y, LayerColor{ca.r, ca.g, ca.b, a}); x += text_w(an, true, em); shadow_text(arrow, true, em, x, y, LayerColor{190, 195, 215, a}); x += text_w(arrow, true, em); }
        shadow_text(vn, true, em, x, y, LayerColor{cv.r, cv.g, cv.b, a}); x += wv;
        shadow_text(num, true, em, x, y, LayerColor{255, 214, 150, a}); x += wn;
        if (!ko.empty()) shadow_text(ko, true, em, x, y, LayerColor{255, 90, 80, a});
        if (moved) g_layer.nudge(-slide, 0.f);
    }
}
// the optional floating number at the fighter in the 3D view (HPDMG=2)
void hit_floating(double tnow) {
    if (hpdmg_mode() < 2) return;
    for (const HitRec& r : g_hits) {
        const double age = tnow - r.t0; if (age >= 1.1 || !r.h.have_pos) continue;
        const float p[3] = {r.h.pos[0], r.h.pos[1] + (r.h.victim ? top_of(r.h.victim) : 2.05f) + 0.05f, r.h.pos[2]};
        TagHudHit h = r.h; const float w = text_w("-" + std::to_string(h.dmg), true, 8.f), up = static_cast<float>(age) * 14.f;
        if (marks_on()) {   // it stays where the hit was and rises
            GeLayerMark m; for (int i = 0; i < 3; i++) m.cur[i] = m.prev[i] = p[i];
            m.over = g_marks_over; m.lift = -up; m.rise = -14.f / 30.f; m.show[0] = m.show[2] = m.show[3] = 10.f; m.show[1] = 8.f;
            g_layer.begin_mark(m, kMarkX, kMarkY); dmg_number(h, age, kMarkX - w / 2.f, kMarkY, false, 8.f, 0.f); g_layer.end_mark();
            continue;
        }
        float sx, sy; if (!tagteam_fx_project(p, sx, sy)) continue;
        if (sx < 10.f - g_pic_shift || sx > 470.f + g_pic_shift || sy < 8.f || sy > 262.f) continue;
        dmg_number(h, age, sx - w / 2.f, sy - up, false, 8.f, 0.f);
    }
}

// "R+O", the press for a manual summon, in the words of the device in use.
std::string summon_press() {
    const auto word = [](int b) { const std::string w = dissidia::prompt_word(b); return w == "Circle" ? std::string("O") : w == "Cross" ? std::string("X") : w; };
    return word(PSP_BTN_R) + "+" + word(PSP_BTN_CIRCLE);
}
// the summon orb as the retail HUD draws it (a red jewel with a small label: "R+O" yellow for a manual stone, a purple "A" badge for an AUTO one); greyed when the use is spent
void stone_orb(float cx, float cy, bool autoStone, bool used, float a) {
    const float r = 3.6f;
    g_layer.band(cx - r - 0.6f, cy - r - 0.6f, cx + r + 0.6f, cy + r + 0.6f, [&](float xx, float yy) {
        const float dx = xx - cx, dy = yy - cy, d = std::sqrt(dx * dx + dy * dy); if (d > r + 0.5f) return LayerColor{0, 0, 0, 0};
        if (d > r - 0.5f) return LayerColor{used ? 70.f : 40.f, used ? 70.f : 20.f, used ? 78.f : 30.f, 0.95f * a};
        const float hl = std::clamp(1.f - std::sqrt((dx + 1.1f) * (dx + 1.1f) + (dy + 1.1f) * (dy + 1.1f)) / 3.f, 0.f, 1.f);
        if (used) return LayerColor{90.f + 40.f * hl, 90.f + 40.f * hl, 100.f + 40.f * hl, 0.8f * a};
        return LayerColor{200.f + 55.f * hl, 40.f + 110.f * hl, 40.f + 110.f * hl, a};
    });
    if (autoStone) { g_layer.band(cx + 1.6f, cy + 1.6f, cx + 5.4f, cy + 5.4f, [&](float, float) { return LayerColor{used ? 90.f : 150.f, used ? 90.f : 70.f, used ? 100.f : 235.f, 0.95f * a}; });
        shadow_text("A", true, 3.4f, cx + 2.3f, cy + 4.9f, LayerColor{255, 255, 255, 0.95f * a}); }
    else {
        const std::string t = summon_press(); const float w0 = text_w("R+O", true, 3.0f), w = text_w(t, true, 3.0f), em = w > 11.f ? 33.f / w : 3.0f;   // (centred where the PSP's label sits, at most 11 wide)
        shadow_text(t, true, em, cx - 3.6f + (w0 - std::min(w, 11.f)) / 2.f, cy + 7.2f, used ? LayerColor{150, 150, 160, 0.9f * a} : LayerColor{255, 226, 90, a});
    }
}

constexpr double kLethalPulse = 4.65;   // rad/s of the lethal-BRV glow (retail's shimmer, period 1.35 s, measured from window shots of the big panel)
// one compact panel: 112 x 24 design units (31 with the gauges), plus the EX tube at its outer edge
struct PanelFx { int brv = -1; double brv_t0 = -10.0; };   // per actor: the last BRV seen and when it last dropped (BRV-damage shake)
std::map<uint32_t, PanelFx> g_panel_fx;
// A partner's panel shakes a little when it takes BRV damage, and harder (with a red/white flash) on HP damage.
void panel_shake(const TagHudFighter& f, double tnow, float& dx, float& dy, float& hpk) {
    dx = dy = hpk = 0.f;
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_PANELFX_OFF")) return;
    PanelFx& fx = g_panel_fx[f.id];
    static const bool drift_old = ENV_HOT("PSPRECOMP_TAGTEAM_PANEL_SHAKE_OLD") != nullptr;
    if (f.brv >= 0) { if (fx.brv - f.brv >= (drift_old ? 1 : std::max(4, fx.brv / 60)) && f.hp > 0) fx.brv_t0 = tnow; fx.brv = f.brv; }   // (a hit: Bravery over the base value drifts down by itself, a little every frame)
    float amp = 0.f, dur = 0.28f, age = 99.f;
    if (tnow - fx.brv_t0 < dur) { age = static_cast<float>(tnow - fx.brv_t0); amp = 1.1f; }
    for (const HitRec& r : g_hits) if (r.h.victim == f.id && tnow - r.t0 < 0.5) { const float ag = static_cast<float>(tnow - r.t0); if (ag < age || amp < 3.6f) { age = ag; amp = 3.6f; dur = 0.5f; hpk = 1.f - ag / 0.5f; } }
    if (amp <= 0.f || age >= dur) return;
    const float k = 1.f - age / dur;
    dx = amp * k * std::sin(age * 120.f); dy = amp * 0.6f * k * std::sin(age * 97.f + 1.f);
}
// The team's tag-in cooldown: a small ring that drains with the time left, the seconds inside; when it runs out a green
// ring widens and fades (the ready cue). key: the panel's actor. PSPRECOMP_TAGTEAM_CDRING_OFF=1: none.
void arc_ring(float cx, float cy, float r, float t, float frac, LayerColor c) {   // a ring drawn clockwise from 12 o'clock over frac of the turn
    g_layer.note(0x41524352u); for (float v : {cx, cy, r, t, frac, c.r, c.g, c.b, c.a, g_layer.opacity}) g_layer.notef(v);
    if (!g_layer.want_raster() || frac <= 0.f) return;
    const float S = g_layer.S(), pcx = g_layer.PX(cx), pcy = g_layer.PY(cy), pr = r * S, pt = std::max(1.f, t * S), lim = frac * 6.2831853f;
    const int x0 = std::max(0, static_cast<int>(pcx - pr - 2)), x1 = std::min(g_layer.width() - 1, static_cast<int>(pcx + pr + 2));
    const int y0 = std::max(0, static_cast<int>(pcy - pr - 2)), y1 = std::min(g_layer.height() - 1, static_cast<int>(pcy + pr + 2));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float dx = static_cast<float>(x) + 0.5f - pcx, dy = static_cast<float>(y) + 0.5f - pcy, d = std::hypot(dx, dy);
        float ang = std::atan2(dx, -dy); if (ang < 0.f) ang += 6.2831853f; if (ang > lim) continue;
        const float a = std::clamp(pt * 0.5f + 0.5f - std::fabs(d - (pr - pt * 0.5f)), 0.f, 1.f) * c.a;
        if (a > 0.003f) g_layer.blend(x, y, c.r, c.g, c.b, a);
    }
}
void disc_fill(float cx, float cy, float r, LayerColor c);
void cd_ring(uint32_t key, float frac, int secs, float cx, float cy, double tnow) {
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_CDRING_OFF")) return;
    const auto w = g_cd_was.find(key); if (w != g_cd_was.end() && w->second > 0.f && frac <= 0.f) g_cd_ready[key] = tnow; g_cd_was[key] = frac;
    if (frac > 0.f) {
        const float r = 6.f;
        disc_fill(cx, cy, r, LayerColor{12, 14, 30, 0.7f});
        arc_ring(cx, cy, r, 1.6f, frac, LayerColor{255, 196, 90, 0.95f});
        const std::string t = std::to_string(std::max(1, secs)); const float em = 6.f;
        g_layer.text(t, true, em, cx - text_w(t, true, em) / 2.f, cy + em * 0.36f, LayerColor{255, 235, 200, 1.f});
        return;
    }
    const auto rd = g_cd_ready.find(key); if (rd == g_cd_ready.end()) return;
    const float age = static_cast<float>(tnow - rd->second); if (age > 0.7f) { g_cd_ready.erase(rd); return; }
    arc_ring(cx, cy, 6.f + 6.f * age, 1.4f, 1.f, LayerColor{120, 255, 160, 0.9f * (1.f - age / 0.7f)});
}
void panel_old(const TagHudFighter& f, float x, float y, double tnow) {
    const bool right = f.side != 0, ko = f.hp <= 0, gauges = f.ex >= 0.f || f.assist >= 0.f;
    const float w = 112.f, a = ko ? 0.55f : 1.f, H = gauges ? 31.f : 24.f;
    { float dx, dy, hpk; panel_shake(f, tnow, dx, dy, hpk); x += dx; y += dy;
      if (hpk > 0.f) g_layer.band(x - 1.5f, y - 1.5f, x + w + 1.5f, y + H + 1.5f, [&](float, float) { return LayerColor{255, 60, 40, 0.45f * hpk}; }); }   // the stronger HP-hit flash under the panel's own wash
    if (!ko && !ENV_ONCE("PSPRECOMP_TAGTEAM_PANELFX_OFF") && f.hp_max > 0 && float(f.hp) / float(f.hp_max) <= 0.25f) {   // low HP: a red glow around the box, pulsing faster the lower it is
        const float fr = float(f.hp) / float(f.hp_max), ph = 0.5f + 0.5f * static_cast<float>(std::sin(tnow * (4.f + 6.f * (1.f - fr / 0.25f))));
        for (int k = 4; k >= 1; k--) g_layer.band(x - k * 1.1f, y - k * 1.1f, x + w + k * 1.1f, y + H + k * 1.1f, [&](float, float) { return LayerColor{255, 40, 30, (0.10f + 0.16f * ph) * (1.f - k * 0.18f)}; });
    }
    plate(x, y, x + w, y + H, 1.f, right);
    cd_ring(f.id, f.tag_cd, f.tag_cd_s, right ? x - 8.f : x + w + 8.f, y + H / 2.f, tnow);
    g_layer.band(right ? x + w - 1.2f : x, y, right ? x + w : x + 1.2f, y + H, [&](float, float) { const LayerColor c = right ? kEdgeR : kEdgeL; return LayerColor{c.r, c.g, c.b, c.a * a}; });
    if (f.ex >= 0.f) ex_tube(right ? x + w + 1.f : x - 4.4f, y + 0.5f, y + H - 0.5f, ko ? 0.f : f.ex, !ko && f.ex >= 0.999f, !ko && f.ex_mode, a, tnow);
    const float fw = 52.f, fh = 13.f, fx = right ? x + w - 2.f - fw : x + 2.f;
    draw_face(f.code, fx, y + 1.5f, fw, fh, a, right);
    // BRV beside the face, HP number at the bar's end
    if (ko) { shadow_text("KO", true, 7.f, right ? fx - 3.f - text_w("KO", true, 7.f) : fx + fw + 3.f, y + 11.2f, LayerColor{255, 110, 100, 1.f}); }
    else if (f.brv >= 0) {
        const std::string b = std::to_string(f.brv);
        const float bw = g_layer.serif_caps(b, 7.6f, 1.f, 0.2f, 0, 0, LayerColor{0, 0, 0, 0}, true);
        const float bx = right ? fx - 3.f - bw : fx + fw + 3.f;
        g_layer.serif_caps(b, 7.6f, 1.f, 0.2f, bx + 0.5f, y + 12.f, LayerColor{10, 10, 30, 0.8f});
        if (f.lethal && f.brv > 0) {   // lethal BRV (>= the HP of this fighter's own target, an HP attack would KO): the number glows purple and shimmers, as the retail big panel's
            const float ph = 0.5f + 0.5f * static_cast<float>(std::sin(tnow * kLethalPulse)), r = 0.9f + 0.7f * ph;   // soft halo radius breathes with the pulse
            for (int ring = 0; ring < 2; ring++) {
                const float rr = r * (ring ? 1.9f : 1.f), al = (ring ? 0.16f : 0.34f) * (0.55f + 0.45f * ph);
                for (int k = 0; k < 8; k++) { const float an = k * 0.7853982f; g_layer.serif_caps(b, 7.6f, 1.f, 0.2f, bx + rr * std::cos(an), y + 11.5f + rr * std::sin(an), LayerColor{120, 70, 235, al}); }
            }
            g_layer.serif_caps(b, 7.6f, 1.f, 0.2f, bx, y + 11.5f, LayerColor{180.f + 30.f * ph, 145.f + 60.f * ph, 255.f, 1.f});
        } else
        g_layer.serif_caps(b, 7.6f, 1.f, 0.2f, bx, y + 11.5f, (f.brv == 0 || f.broken) ? LayerColor{255, 120, 110, 1.f} : LayerColor{255, 236, 190, 1.f});
        if (f.broken && !(f.break_flash >= 0.f && f.break_flash < 1.f)) {   // in break status: a steady "BREAK" beside the number until the BRV is back at base
            const float pw = text_w("BREAK", true, 6.0f), px = right ? bx - 3.f - pw : bx + bw + 3.f;
            const float pulse = 0.8f + 0.2f * static_cast<float>(std::sin(tnow * 5.0));
            shadow_text("BREAK", true, 6.0f, px, y + 11.5f, LayerColor{255, 96, 76, pulse});
        }
    }
    // HP bar over the whole panel width, filling from the outer edge (as the retail slot panels). With the gauges the
    // HP number sits on the row under it beside the half-length assist chevrons (mirrored on the enemy's panel);
    // without them it ends the bar row.
    const float bx0 = x + 2.f, bw0 = w - 4.f;
    hp_bar(bx0, y + 18.6f, bw0, ko ? 0.f : float(f.hp) / float(std::max(1, f.hp_max)), right, a);
    hp_trail(f.id, tnow, bx0, y + 18.6f, bw0, ko ? 0.f : float(f.hp) / float(std::max(1, f.hp_max)), right, a);
    hit_wash(f.id, tnow, x, y, x + w, y + H, a);
    // the damage number beside the panel's inner edge (the EX tube sits at the outer one), level with the HP bar
    hit_numbers_at(f.id, tnow, right ? x - 5.f : x + w + 5.f, y + 12.f, right, 13.f, 8.f);
    const std::string hp = ko ? "0" : std::to_string(std::max(0, f.hp));
    const float hw = text_w(hp, true, 6.2f);
    if (!gauges) shadow_text(hp, true, 6.2f, right ? bx0 : x + w - 2.f - hw, y + 23.f, LayerColor{230, 238, 255, a});
    else {
        const float aw = bw0 * 0.5f - 6.f;   // half the former chevron length (the old gauge was the panel's width less 26)
        const float ax = right ? x + w - 2.f - aw : bx0;
        if (f.assist >= 0.f) assist_chevrons(ax, y + 24.6f, aw, ko ? 0.f : f.assist, right, f.has_assist, a);
        shadow_text(hp, true, 6.2f, right ? bx0 : x + w - 2.f - hw, y + 29.3f, LayerColor{230, 238, 255, a});
    }
    if (f.stone >= 0 && !ko) stone_orb(right ? x + 5.5f : x + w - 5.5f, y + 4.6f, f.stone_auto, f.stone_used, a);   // the member's summon orb at the panel's inner top corner
    if (!ko && (f.ex_mode || f.ex >= 0.999f)) {   // "EX" at the panel's far end of the BRV row: gold = the gauge is full (EX Mode ready), pulsing magenta = in EX Mode
        const float pulse = f.ex_mode ? 0.85f + 0.15f * static_cast<float>(std::sin(tnow * 9.0)) : 1.f;
        const std::string t = f.ex_mode ? "EX MODE" : "EX";
        const float em = f.ex_mode ? 5.0f : 6.0f, tw = text_w(t, true, em);
        shadow_text(t, true, em, right ? x + 3.f : x + w - 3.f - tw, y + 11.2f, f.ex_mode ? LayerColor{255, 150, 245, pulse} : LayerColor{255, 214, 110, 1.f});
    }
    if (!ko && f.break_flash >= 0.f && f.break_flash < 1.f) {   // this fighter's own break: the panel flashes red and
        // shakes, "BREAK" pops over its BRV number, shards fly off it (the retail break animation, scaled down to the small panel)
        const float t = f.break_flash, al = t < 0.1f ? t / 0.1f : (t > 0.75f ? (1.f - t) / 0.25f : 1.f), em = 9.6f + 3.f * (1.f - std::min(1.f, t * 5.f));
        const float fl = std::max(0.f, 1.f - t * 3.5f);
        g_layer.band(x, y, x + w, y + H, [&](float, float) { return LayerColor{255, 70, 50, 0.55f * fl * a}; });
        const std::string bt = "BREAK";
        const float bwid = text_w(bt, true, em), shk = t < 0.4f ? 0.9f * std::sin(t * 140.f) * (1.f - t / 0.4f) : 0.f;
        const float bx = (right ? fx - 3.f - bwid : fx + fw + 3.f) + shk, by = y + 11.6f;
        g_layer.band(bx - 2.f, by - em * 0.78f, bx + bwid + 2.f, by + 2.f, [&](float, float) { return LayerColor{20, 8, 18, 0.7f * al}; });
        g_layer.text(bt, true, em, bx + 0.6f, by + 0.6f, LayerColor{10, 10, 30, 0.85f * al});
        g_layer.text(bt, true, em, bx, by, LayerColor{255, 96, 76, al});
        for (int i = 0; i < 7; i++) {   // shards
            const float ang = i * 0.9f + 0.4f, d = 3.f + t * 26.f * (0.6f + 0.1f * (i % 4)), sa = std::max(0.f, 1.f - t * 1.3f);
            const float cx = bx + bwid * 0.5f + std::cos(ang) * d * 1.6f, cy = by - 3.f + std::sin(ang) * d * 0.7f;
            g_layer.band(cx - 1.2f, cy - 0.7f, cx + 1.2f, cy + 0.7f, [&](float, float) { return LayerColor{255, 190.f - 12.f * i, 150.f, 0.9f * sa * a}; });
        }
    }
}

// The square of a friend card icon the round badge shows {x, y, side}. The pictures are a photo with black or clear borders (its
// face fills the badge) or a sprite on a clear ground, often off the middle (the whole sprite fits in).
std::array<float, 3> icon_square(const dissidia::GimImage& g, int n) {
    static std::map<int, std::array<float, 3>> seen; if (const auto it = seen.find(n); it != seen.end()) return it->second;
    auto px = [&](int x, int y) { return g.rgba[static_cast<size_t>(y) * static_cast<size_t>(g.w) + static_cast<size_t>(x)]; };
    int x0 = g.w, y0 = g.h, x1 = 0, y1 = 0, solid = 0;
    for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) if (const uint32_t p = px(x, y); (p >> 24) > 128u && std::max({p & 255u, (p >> 8) & 255u, (p >> 16) & 255u}) >= 24u) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + 1); y1 = std::max(y1, y + 1); }
    if (x1 <= x0) return seen[n] = {0.f, 0.f, static_cast<float>(g.w)};
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) solid += (px(x, y) >> 24) > 128u;
    const float w = static_cast<float>(x1 - x0), h = static_cast<float>(y1 - y0); const bool photo = static_cast<float>(solid) > 0.93f * w * h;
    const float side = photo ? std::min(w, h) : std::max(w, h) * 1.12f;
    return seen[n] = {static_cast<float>(x0) + (w - side) * 0.5f, static_cast<float>(y0) + (h - side) * (photo ? 0.35f : 0.5f), side};   // (0.35: a face is in the upper part)
}
// A round badge: the player's friend card icon, else his number on red (blue = your side).
void hud_badge(float bx, float y, float r, int num, uint16_t icon, float a, bool blue, LayerColor rim, float rim_w) {
    const float s = g_layer.S();
    auto round = [&](float rad, auto colour) {
        g_layer.band(bx - rad - 0.5f, y - rad - 0.5f, bx + rad + 0.5f, y + rad + 0.5f, [&](float xx, float yy) {
            LayerColor c = colour(std::clamp((yy - y + rad) / (2.f * rad), 0.f, 1.f), xx, yy); c.a *= std::clamp((rad - std::hypot(xx - bx, yy - y)) * s + 0.5f, 0.f, 1.f); return c; });
    };
    round(r + r * 0.18f, [&](float, float, float) { return LayerColor{10, 4, 12, 0.6f * a}; });
    round(r + rim_w, [&](float, float, float) { return rim; });
    const dissidia::GimImage* ic = icon ? dissidia_user_icon(icon) : nullptr;
    const std::array<float, 3> sq = ic ? icon_square(*ic, icon) : std::array<float, 3>{}; const float step = sq[2] / (2.f * r);   // icon pixels per unit
    const int box = std::max(1, static_cast<int>(step / s + 0.5f));   // icon pixels per screen pixel, averaged
    round(r - 0.1f, [&](float v, float xx, float yy) {
        if (!ic) return blue ? LayerColor{66.f - 30.f * v, 128.f - 50.f * v, 240.f - 60.f * v, a} : LayerColor{226.f - 60.f * v, 40.f - 22.f * v, 62.f - 26.f * v, a};
        const int ix = static_cast<int>(std::floor(sq[0] + (xx - bx + r) * step - 0.5f * static_cast<float>(box - 1))), iy = static_cast<int>(std::floor(sq[1] + (yy - y + r) * step - 0.5f * static_cast<float>(box - 1)));
        float c[3] = {}, sum = 0.f;
        for (int j = iy; j < iy + box; j++) for (int i = ix; i < ix + box; i++) {
            if (i < 0 || j < 0 || i >= ic->w || j >= ic->h) continue;
            const uint32_t p = ic->rgba[static_cast<size_t>(j) * static_cast<size_t>(ic->w) + static_cast<size_t>(i)]; const float pa = static_cast<float>(p >> 24) / 255.f;
            for (int q = 0; q < 3; q++) c[q] += static_cast<float>((p >> (8 * q)) & 255u) * pa; sum += pa; }
        const float n2 = static_cast<float>(box * box), under = 1.f - sum / n2;   // (a sprite stands on a dark ground: a red one would be lost on red)
        return LayerColor{c[0] / n2 + 30.f * under, c[1] / n2 + 24.f * under, c[2] / n2 + 44.f * under, a}; });
    if (!ic) { const std::string n = std::to_string(num); const float ne = r * 1.48f; g_layer.text(n, true, ne, bx - text_w(n, true, ne) * 0.5f, y + ne * 0.36f, LayerColor{255, 255, 255, a}); }
}
// The Bravery in slanted, staggered serif numerals from x `left` (each em / 2 wide). Every digit stands in its own cell of one width: the same digit at the same
// place is the same GPU sprite, whatever the rest of the number is. glow > 0: a purple halo of that reach (lethal).
void brv_digits(const std::string& b, float em, float left, float base, LayerColor ink, float glow = 0.f) {
    const float cell = em * 0.5f, a = ink.a, k = em / 12.5f; g_layer.serif_slant = 0.24f;
    for (size_t i = 0; i < b.size(); i++) {   // old-style figures: 0 1 2 small, 3 4 5 7 9 hang down
        const char ch = b[i]; const std::string d(1, ch); const float de = ch <= '2' ? em * 0.78f : em, yb = base + ((ch >= '3' && ch != '6' && ch != '8') ? em * 0.12f : 0.f);
        const float dx = left + cell * static_cast<float>(i) + (cell - g_layer.serif_caps(d, de, 1.f, 0.f, 0, 0, LayerColor{0, 0, 0, 0}, true)) * 0.5f - em * 0.06f;
        g_layer.serif_caps(d, de, 1.f, 0.f, dx + 0.7f * k, yb + 0.7f * k, LayerColor{8, 8, 24, 0.85f * a}); g_layer.serif_caps(d, de, 1.f, 0.f, dx - 0.35f * k, yb - 0.25f * k, LayerColor{8, 8, 24, 0.45f * a});
        if (glow > 0.f) for (int q = 0; q < 8; q++) { const float an = static_cast<float>(q) * 0.7853982f; g_layer.serif_caps(d, de, 1.f, 0.f, dx + glow * std::cos(an), yb + glow * std::sin(an), LayerColor{120, 70, 235, 0.3f * a}); }
        g_layer.serif_caps(d, de, 1.f, 0.f, dx, yb, ink);
    }
    g_layer.serif_slant = 0.f;
}
// A fighter who is not on a big panel, after Dissidia NT (user, 25 Dec, with a picture): a white blade line, under it the eyes fading out into the dark, the fighter's
// number (online: the player's friend card icon) at the outer end, the Bravery in slanted numerals running into the thin HP line (blue: your side, red: the other,
// always filled from the left), at the line's inner end the badge of the one he is locked on to. What NT does not have stands small under the line: HP, EX, assist.
// 112 x 26 design units; u = the distance from the outer edge. PSPRECOMP_TAGTEAM_PANEL_OLD=1: the boxes from before (panel_old).
void panel(const TagHudFighter& f, float x, float y, double tnow) {
    const bool right = f.side != 0, ko = f.hp <= 0; const float w = 112.f, a = ko ? 0.55f : 1.f, frac = ko ? 0.f : std::clamp(static_cast<float>(f.hp) / static_cast<float>(std::max(1, f.hp_max)), 0.f, 1.f);
    float dx, dy, hpk; panel_shake(f, tnow, dx, dy, hpk); static const bool shake_old = ENV_HOT("PSPRECOMP_TAGTEAM_PANEL_SHAKE_OLD") != nullptr;   // =1: every part made anew in every frame of a shake
    if (shake_old || !g_layer.nudge(dx * g_layer.S() / static_cast<float>(g_layer.scale()), dy * g_layer.S() / static_cast<float>(g_layer.scale()))) { x += dx; y += dy; }
    struct End { ~End() { g_layer.anchor_end(); } } end_;
    if (hpdmg_mode() > 0) for (const HitRec& h : g_hits) if (h.h.victim == f.id && f.id) hpk = std::max(hpk, 1.f - static_cast<float>(tnow - h.t0) / 0.3f);
    const float brk = !ko && f.break_flash >= 0.f && f.break_flash < 1.f ? f.break_flash : -1.f; if (brk >= 0.f) hpk = std::max(hpk, 1.f - brk * 3.5f);
    auto steps = [](float v, float n) { return std::round(std::clamp(v, 0.f, 1.f) * n) / n; };   // (pulses move in steps: every new look is a new GPU sprite)
    auto wave = [&](double speed) { return steps(0.5f + 0.5f * static_cast<float>(std::sin(tnow * speed)), 6.f); };
    auto X = [&](float u) { return right ? x + w - u : x + u; };
    auto part = [&](float u0, float v0, float u1, float v1, auto c) { if (u1 > u0) g_layer.band(right ? x + w - u1 : x + u0, y + v0, right ? x + w - u0 : x + u1, y + v1, [&](float xx, float yy) { return c(right ? x + w - xx : xx - x, yy - y); }); };
    auto label = [&](const std::string& t, float em, float u, float v, LayerColor c) { shadow_text(t, true, em, right ? X(u) - text_w(t, true, em) : X(u), y + v, c); };   // from u inwards
    // the dark ground, red for a moment when he is hit
    const float red = steps(hpk, 5.f);
    part(-9.f, 0.6f, w + 2.f, 28.f, [&](float u, float v) {
        auto soft = [](float t) { t = std::clamp(t, 0.f, 1.f); return t * t * (3.f - 2.f * t); };
        const float eu = soft((u + 9.f) / 26.f) * soft((w + 2.f - u) / 60.f), ev = std::min(1.f, (v - 0.6f) / 1.5f) * soft((28.f - v) / 11.f);
        return LayerColor{8.f + 200.f * red, 7.f + 30.f * red, 16.f + 20.f * red, (0.66f * a + 0.1f * red) * std::max(0.f, eu) * std::max(0.f, ev)}; });
    if (const dissidia::GimImage* g = soft_face(f.code, right)) g_layer.image(g->rgba.data(), g->w, g->h, 0, 0, g->w, g->h, right ? X(68.f) : X(68.f - 58.f), y + 1.4f, 58.f, 15.7f, a);
    // the blade: thick at the outer end, out to nothing
    part(-7.f, 0.f, 84.f, 2.4f, [&](float u, float v) { const float t = (u + 7.f) / 91.f, h = 1.7f * (1.f - t) + 0.35f, cut = std::clamp((u + 7.f) * 0.9f - v * 2.2f, 0.f, 1.f);
        return LayerColor{238, 240, 250, 0.92f * a * cut * std::clamp((h - v) * 2.5f, 0.f, 1.f) * std::min(1.f, (1.f - t) * 2.2f)}; });
    if (f.icon) hud_badge(X(7.5f), y + 9.4f, 6.2f, f.num, f.icon, a, !right, LayerColor{236, 238, 248, 0.9f * a}, 0.5f);
    else if (f.num > 0) { const std::string n = std::to_string(f.num); g_layer.text(n, true, 14.f, X(7.f) - text_w(n, true, 14.f) * 0.5f + 0.5f, y + 14.9f, LayerColor{8, 8, 20, 0.6f * a}); g_layer.text(n, true, 14.f, X(7.f) - text_w(n, true, 14.f) * 0.5f, y + 14.4f, LayerColor{186, 190, 204, 0.85f * a}); }
    // the HP line
    const float ly = y + 17.3f, lh = 2.2f;
    if (!ko && frac <= 0.25f) { const float g = 0.18f + 0.3f * wave(4.f + 6.f * (1.f - frac * 4.f)); g_layer.band(x - 3.f, ly - 3.4f, x + w + 3.f, ly + lh + 3.4f, [&](float xx, float yy) {
        const float d = 1.f - std::min(1.f, std::fabs(yy - ly - lh * 0.5f) / (lh * 0.5f + 3.4f)), e = std::min({1.f, (xx - x + 3.f) / 6.f, (x + w + 3.f - xx) / 6.f}); return LayerColor{255, 50, 36, g * d * std::max(0.f, e)}; }); }   // low HP: it glows, faster the lower it is
    g_layer.band(x - 0.7f, ly - 0.7f, x + w + 0.7f, ly + lh + 0.7f, [&](float, float) { return LayerColor{6, 6, 14, 0.8f * a}; });
    g_layer.band(x, ly + lh * 0.3f, x + w, ly + lh * 0.7f, [&](float, float) { return right ? LayerColor{120, 34, 46, a} : LayerColor{34, 62, 120, a}; });
    if (frac > 0.f) {
        const float fx = x + w * std::max(frac, 0.02f);
        g_layer.band(x, ly, fx, ly + lh, [&](float, float yy) { const float v = (yy - ly) / lh; return right ? LayerColor{232.f - 60.f * v, 62.f - 38.f * v, 78.f - 38.f * v, a} : LayerColor{96.f - 52.f * v, 160.f - 58.f * v, 255.f - 34.f * v, a}; });
        g_layer.band(fx - 0.9f, ly, fx, ly + lh, [&](float, float) { return right ? LayerColor{255, 206, 204, a} : LayerColor{214, 234, 255, a}; });
    }
    hp_trail(f.id, tnow, x, ly, w, frac, false, a, lh);
    if (f.tgt_num > 0 && !ko) hud_badge(X(w + 5.f), ly + lh * 0.5f, 4.6f, f.tgt_num, f.tgt_icon, a, f.tgt_side == 0,
        !f.tgt_icon ? LayerColor{236, 238, 248, 0.9f * a} : f.tgt_side == 0 ? LayerColor{84, 150, 255, a} : LayerColor{240, 66, 80, a}, f.tgt_icon ? 0.9f : 0.4f);   // (an icon: the side's colour is its ring)
    // under the line: HP, EX (gold: full, magenta pulse: EX Mode), assist
    label(ko ? "0" : std::to_string(std::max(0, f.hp)), 6.8f, 1.f, 25.8f, right ? LayerColor{255, 176, 178, a} : LayerColor{176, 208, 255, a});
    if (f.ex >= 0.f) {
        const bool full = !ko && f.ex >= 0.999f, mode = !ko && f.ex_mode; const float ph = mode ? wave(9.0) : 0.f, e = ko ? 0.f : steps(f.ex, 50.f), u0 = 40.f, u1 = 66.f, v0 = 21.6f, v1 = 24.4f, sl = 1.6f;
        const LayerColor c = mode ? LayerColor{255, 120.f + 90.f * ph, 245, a} : full ? LayerColor{255, 208, 96, a} : LayerColor{158, 104, 240, a};
        label("EX", 5.4f, 31.f, 25.2f, LayerColor{c.r, c.g, c.b, (full || mode ? 1.f : 0.75f) * a});
        if (full || mode) part(u0 - 2.f, v0 - 2.f, u1 + 2.f, v1 + 2.f, [&](float u, float v) { const float d = std::max({u0 - u, u - u1, v0 - v, v - v1, 0.f}); return LayerColor{c.r, c.g, c.b, 0.4f * a * std::max(0.f, 1.f - d / 2.f)}; });
        part(u0, v0, u1, v1, [&](float u, float v) { const float t = (v - v0) / (v1 - v0), q = u - sl * t; if (q < u0 || q > u1 - sl) return LayerColor{0, 0, 0, 0};
            const float k = 1.f - 0.35f * t; return q <= u0 + (u1 - sl - u0) * e && e > 0.f ? LayerColor{c.r * k, c.g * k, c.b * k, a} : LayerColor{26, 18, 48, 0.85f * a}; });
    }
    if (f.assist >= 0.f) assist_chevrons(right ? X(w - 2.f) : X(71.f), y + 21.6f, w - 73.f, ko ? 0.f : steps(f.assist, 50.f), right, f.has_assist, a);
    // the Bravery (or KO) over the inner end of the line
    const float em = 20.f, base = 15.6f;
    if (ko) label("KO", 13.f, 78.f, 14.6f, LayerColor{255, 96, 88, 1.f});
    else if (f.brv >= 0 && !(brk >= 0.f)) {
        const std::string b = std::to_string(f.brv); const float bw = em * 0.5f * static_cast<float>(b.size()), left = right ? x + 3.f : x + w - 3.f - bw; const bool lethal = f.lethal && f.brv > 0; const float ph = lethal ? wave(kLethalPulse) : 0.f;
        if (f.broken) shadow_text("BREAK", true, 7.f, right ? left + bw + 3.f : left - 3.f - text_w("BREAK", true, 7.f), y + 14.8f, LayerColor{255, 96, 76, 0.75f + 0.25f * wave(5.0)});   // until the BRV is back at base
        brv_digits(b, em, left, y + base, lethal ? LayerColor{190.f + 30.f * ph, 160.f + 60.f * ph, 255, 1.f} : (f.brv == 0 || f.broken) ? LayerColor{255, 116, 110, 1.f} : LayerColor{252, 252, 255, 1.f}, lethal ? 1.1f + 0.9f * ph : 0.f);
    }
    if (f.stone >= 0 && !ko) stone_orb(X(w + 6.f), y + 4.2f, f.stone_auto, f.stone_used, a);
    cd_ring(f.id, f.tag_cd, f.tag_cd_s, X(w + 19.f), y + 12.f, tnow);
    hit_numbers_at(f.id, tnow, X(w + 13.f), y + 13.f, right, 13.f, 8.f);
    if (brk >= 0.f) {   // his own break: "BREAK" pops where the Bravery stands, shards fly off it (the retail animation, small)
        const float t = brk, al = t < 0.1f ? t / 0.1f : (t > 0.75f ? (1.f - t) / 0.25f : 1.f), be = 13.f + 4.f * (1.f - std::min(1.f, t * 5.f)), bwid = text_w("BREAK", true, be), shk = t < 0.4f ? 0.9f * std::sin(t * 140.f) * (1.f - t / 0.4f) : 0.f;
        const float bx = (right ? x + 3.f : x + w - 3.f - bwid) + shk, by = y + 14.6f;
        shadow_text("BREAK", true, be, bx, by, LayerColor{255, 96, 76, al});
        for (int i = 0; i < 7; i++) {
            const float ang = static_cast<float>(i) * 0.9f + 0.4f, d = 3.f + t * 26.f * (0.6f + 0.1f * static_cast<float>(i % 4)), sa = std::max(0.f, 1.f - t * 1.3f), cx = bx + bwid * 0.5f + std::cos(ang) * d * 1.6f, cy = by - 4.f + std::sin(ang) * d * 0.7f;
            g_layer.band(cx - 1.2f, cy - 0.7f, cx + 1.2f, cy + 0.7f, [&](float, float) { return LayerColor{255, 190.f - 12.f * static_cast<float>(i), 150.f, 0.9f * sa}; });
        }
    }
}

// a side's reserve: face strips of the members still to come (next one first), small, under the x1.0 counters
struct ResGeo { std::string code; float x, y, w, h; }; std::vector<ResGeo> g_res_geo;   // this frame's left reserve strip (the menu opens out of it)
void reserve_old(const TagHudReserve& r) {
    const int n = static_cast<int>(std::min(r.names.size(), static_cast<size_t>(5)));
    if (n <= 0) return;
    const bool right = r.side != 0;
    const float fw = 40.f, fh = 10.f, gap = 2.f, y = 22.f;
    const float label_w = text_w(r.label, true, 5.6f);
    const float total = label_w + 3.f + n * (fw + gap);
    float x = right ? 480.f - 4.f - total : 4.f;
    plate(x - 2.f, y - 1.5f, x + total + 1.f, y + fh + 1.5f, 0.9f, right);
    shadow_text(r.label, true, 5.6f, x, y + 7.2f, LayerColor{200, 210, 240, 0.95f});
    x += label_w + 3.f;
    for (int i = 0; i < n; i++) {
        const std::string code = i < static_cast<int>(r.codes.size()) ? r.codes[i] : std::string();
        draw_face(code, x, y, fw, fh, i == 0 ? 1.f : 0.6f, right);
        if (i == 0) g_layer.band(x, y + fh, x + fw, y + fh + 0.8f, [&](float, float) { const LayerColor c = right ? kEdgeR : kEdgeL; return c; });
        x += fw + gap;
    }
    if (r.countdown >= 0.f) {   // the next member's call-in wait, under the strip
        char b[32]; std::snprintf(b, sizeof b, "NEXT IN %d", static_cast<int>(std::ceil(r.countdown)));
        const std::string t = b; const float tw = text_w(t, true, 6.4f), tx = right ? 480.f - 4.f - tw : 4.f + 2.f, ty = y + fh + 9.f;
        plate(right ? tx - 4.f : tx - 3.f, ty - 7.f, right ? tx + tw + 3.f : tx + tw + 5.f, ty + 2.2f, 0.9f, right);
        shadow_text(t, true, 6.4f, tx, ty, r.countdown < 5.f ? LayerColor{255, 214, 120, 1.f} : LayerColor{235, 240, 255, 1.f});
    }
}

void rrect(float x0, float y0, float x1, float y1, float rad, LayerColor top, LayerColor bot);   // (below)
void rframe(float x0, float y0, float x1, float y1, float rad, float thick, LayerColor c);
LayerColor team_colour(int team, bool right) {   // the lobby's team colours (A blue, B red, C green, D orange, E purple, F teal); no team: the side's
    static const LayerColor k[6] = {{60, 130, 245, 1.f}, {235, 70, 80, 1.f}, {60, 190, 100, 1.f}, {240, 170, 40, 1.f}, {165, 80, 210, 1.f}, {40, 180, 190, 1.f}};
    return team >= 0 ? k[team % 6] : right ? LayerColor{235, 80, 80, 1.f} : LayerColor{70, 140, 245, 1.f};
}
// The reserve row: translucent team-colour glass, a label chip, the next fighter's face larger and framed ("NEXT"), the
// others after it, the tag-in cooldown ring at the outer end. Your rows on the left, other teams' on the right.
bool res_name_old() { static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_RESERVE_NAME_OLD") != nullptr; return old; }   // =1: the player's name / "TEAM A" in the chip
bool res_badge(const TagHudReserve& r) { return r.num > 0 && !res_name_old(); }
// Three rows fit above the fighter panels (and in the headset's piece, tagteam_vr_pieces); more go into a second column
// further in (dx), with fewer faces a row. Returns the row's width.
const int kResRows = ENV_ONCE("PSPRECOMP_TAGTEAM_RESERVE_COL_OLD") ? 99 : 3;   // =1: one column, over the fighter panels
// A tall window: the rows at the picture's top are free (the game's icons go to the window's edge) and the touch controls come up high: the reserves,
// the mini map and the panels move up by this much.
float tall_lift() { return ge_draw_tall_rows() > 312 ? 19.f : 0.f; }
float reserve(const TagHudReserve& r, int row, int rows, float dx, double tnow) {
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_RESERVE_LOOK_OLD")) { if (row == 0) { reserve_old(r); if (r.side == 0) { /* (geometry for the menu: the old strip's faces) */ } } return 0.f; }
    const int n = std::min(static_cast<int>(r.names.size()), rows <= kResRows ? 5 : r.cd > 0.f ? 1 : 2);
    if (n <= 0 && r.cd <= 0.f) return 0.f;
    const bool right = r.side != 0; const LayerColor tc = team_colour(r.team, right);
    const float h = 19.f, y = 21.f - tall_lift() + (row % kResRows) * (h + 3.f), pad = 4.f, gap = 3.f, nfw = 36.f, nfh = 15.f, fw = 28.f, fh = 12.f, em = 5.6f;   // (the portrait end of the strip: about 2.3 : 1)
    const bool badge = res_badge(r); const std::string letter = !badge && !res_name_old() && r.label.size() == 6 && r.label.compare(0, 5, "TEAM ") == 0 ? r.label.substr(5) : "";   // "TEAM A": just A, round as the badges
    const float chip_w = badge || !letter.empty() ? 14.f : text_w(r.label, true, em) + 9.f, ring_w = r.cd > 0.f ? 15.f : 0.f;
    float W = pad + chip_w + 5.f; for (int i = 0; i < n; i++) W += (i == 0 ? nfw : fw) + gap; W += ring_w + pad - (n ? gap : 0.f);
    const float x0 = right ? 480.f - 5.f - W - dx : 5.f + dx, x1 = x0 + W;
    rrect(x0, y, x1, y + h, 6.f, LayerColor{16, 22, 52, 0.55f}, LayerColor{6, 8, 22, 0.45f});
    rframe(x0, y, x1, y + h, 6.f, 0.7f, LayerColor{tc.r, tc.g, tc.b, 0.5f});
    g_layer.band(x0 + 6.f, y + 0.6f, x1 - 6.f, y + 1.2f, [&](float xx, float) { const float d = std::fabs(xx - (x0 + x1) / 2.f) / (W / 2.f); return LayerColor{255, 255, 255, 0.28f * (1.f - d * d)}; });
    float cur = right ? x1 - pad : x0 + pad;   // from the outer edge inwards: chip, NEXT, the rest, the ring
    auto take = [&](float w) { const float x = right ? cur - w : cur; cur = right ? cur - w - gap : cur + w + gap; return x; };
    if (badge) { hud_badge(take(chip_w) + chip_w * 0.5f, y + h * 0.5f, 6.2f, r.num, r.icon, 1.f, !right, LayerColor{236, 238, 248, 0.9f}, 0.5f); cur += right ? -2.f : 2.f; }
    else if (!letter.empty()) { const float bx = take(chip_w) + chip_w * 0.5f, by = y + h * 0.5f; rrect(bx - 6.7f, by - 6.7f, bx + 6.7f, by + 6.7f, 6.7f, LayerColor{236, 238, 248, 0.9f}, LayerColor{236, 238, 248, 0.9f});
        rrect(bx - 6.1f, by - 6.1f, bx + 6.1f, by + 6.1f, 6.1f, LayerColor{tc.r, tc.g, tc.b, 1.f}, LayerColor{tc.r * 0.7f, tc.g * 0.7f, tc.b * 0.7f, 1.f});
        shadow_text(letter, true, 9.2f, bx - text_w(letter, true, 9.2f) * 0.5f, by + 3.3f, LayerColor{255, 255, 255, 1.f}); cur += right ? -2.f : 2.f; }
    else { const float cx = take(chip_w); rrect(cx, y + 4.5f, cx + chip_w, y + h - 4.5f, 4.f, LayerColor{tc.r, tc.g, tc.b, 0.9f}, LayerColor{tc.r * 0.7f, tc.g * 0.7f, tc.b * 0.7f, 0.9f});
      shadow_text(r.label, true, em, cx + 4.5f, y + h / 2.f + em * 0.36f, LayerColor{255, 255, 255, 1.f}); cur += right ? -2.f : 2.f; }
    for (int i = 0; i < n; i++) {
        const bool next = i == 0; const float w = next ? nfw : fw, hh = next ? nfh : fh, fx = take(w), fy = y + (h - hh) / 2.f;
        const std::string code = i < static_cast<int>(r.codes.size()) ? r.codes[static_cast<size_t>(i)] : std::string();
        draw_face(code, fx, fy, w, hh, next ? 1.f : 0.72f, right, true);
        rframe(fx, fy, fx + w, fy + hh, 2.f, next ? 0.8f : 0.5f, next ? LayerColor{255, 255, 255, 0.85f} : LayerColor{255, 255, 255, 0.28f});
        if (next) shadow_text("NEXT", true, 4.6f, right ? fx + w - 2.f - text_w("NEXT", true, 4.6f) : fx + 2.f, fy + hh - 1.6f, LayerColor{255, 230, 140, 1.f});
        if (r.side == 0 && row == 0) g_res_geo.push_back({code, fx + spread_dx(0), fy, w, hh});   // (where it is on the screen at the plain shift: the menu draws there)
    }
    if (r.cd > 0.f || g_cd_ready.count(0xC0000000u | static_cast<uint32_t>(r.team & 0xFF) | (right ? 0x100u : 0u))) { const float rx = take(12.f); cd_ring(0xC0000000u | static_cast<uint32_t>(r.team & 0xFF) | (right ? 0x100u : 0u), r.cd, r.cd_s, rx + 6.f, y + h / 2.f, tnow); }
    if (r.countdown >= 0.f) {   // (the older modes: the next member's call-in wait, under the row)
        char b[32]; std::snprintf(b, sizeof b, "NEXT IN %d", static_cast<int>(std::ceil(r.countdown))); const std::string t = b; const float tw = text_w(t, true, 6.f);
        const float tx = right ? x1 - tw - 8.f : x0 + 2.f; rrect(tx, y + h + 2.f, tx + tw + 8.f, y + h + 11.f, 4.f, LayerColor{16, 22, 52, 0.6f}, LayerColor{6, 8, 22, 0.5f});
        shadow_text(t, true, 6.f, tx + 4.f, y + h + 9.f, r.countdown < 5.f ? LayerColor{255, 214, 120, 1.f} : LayerColor{235, 240, 255, 1.f});
    }
    return W;
}

// The online pause menu (Start in a Communications tag battle; the battle goes on): a card in the game's menu look with Resume / Forfeit, then the YES / NO confirm.
void pause_menu(int state, int sel) {
    g_layer.band(0.f, 0.f, 480.f, 272.f, [&](float, float) { return LayerColor{8, 10, 36, 0.38f}; });
    const float x0 = 140.f, x1 = 340.f, y0 = 78.f, y1 = state == 3 ? 150.f : 190.f;
    g_layer.band(x0 + 1.5f, y0 + 2.f, x1 + 2.5f, y1 + 3.f, [&](float, float) { return LayerColor{20, 20, 70, 0.30f}; });
    g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
        const float e = std::min({x - x0, x1 - x, y - y0, y1 - y}), t = (y - y0) / (y1 - y0);
        if (e < 1.f) return LayerColor{120, 124, 188, 1.f};
        if (e < 2.2f) return LayerColor{255, 255, 255, 1.f};
        return LayerColor{244 - 12 * t, 246 - 12 * t, 255 - 6 * t, 0.97f};
    });
    g_layer.band(x0 + 2.2f, y0 + 2.2f, x1 - 2.2f, y0 + 20.f, [&](float x, float y) {   // the navy title ribbon
        const float t = (y - y0 - 2.2f) / 17.8f, fade = x > x1 - 50.f ? std::max(0.f, 1.f - (x - (x1 - 50.f)) / 47.8f) : 1.f;
        return LayerColor{20 + 40 * (1 - t), 22 + 38 * (1 - t), 96 + 56 * (1 - t), fade};
    });
    const std::string title = state == 2 ? "FORFEIT THE MATCH?" : state == 3 ? "FORFEIT" : "PAUSE";
    shadow_text(title, true, 9.f, x0 + 12.f, y0 + 15.f, LayerColor{255, 255, 255, 1.f});
    if (state == 3) {
        const std::string t = "Leaving the match...";
        g_layer.text(t, true, 7.6f, (x0 + x1) / 2.f - text_w(t, true, 7.6f) / 2.f, y0 + 46.f, LayerColor{40, 42, 65, 1.f});
        return;
    }
    const std::string a = state == 2 ? "NO" : "Resume", b = state == 2 ? "YES" : "Forfeit";
    for (int i = 0; i < 2; i++) {
        const float ry = y0 + 28.f + 26.f * static_cast<float>(i), rh = 20.f, rx0 = x0 + 22.f, rx1 = x1 - 12.f; const bool on = sel == i;
        const float pt = 8.f;
        g_layer.band(rx0, ry, rx1, ry + rh, [&](float x, float yy) {
            const float dx = std::min(x - rx0, rx1 - x), half = rh / 2.f * (dx >= pt ? 1.f : 0.45f + 0.55f * dx / pt), dy = std::fabs(yy - (ry + rh / 2.f));
            const float m = std::clamp((half - dy) * 2.f, 0.f, 1.f), v = (yy - ry) / rh, t = std::clamp((x - rx0) / (rx1 - rx0), 0.f, 1.f);
            if (on) { float r = 63 + 71 * t * t, g = 53 + 83 * t * t, bl = 174 + 33 * t * t; if (v < 0.22f) { r += 34; g += 36; bl += 14; } return LayerColor{r, g, bl, m}; }
            if (std::min(dy / std::max(half, 0.01f), 1.f) > 0.86f) return LayerColor{128, 126, 164, m};
            return LayerColor{248 - 40 * v, 249 - 40 * v, 255 - 26 * v, m};
        });
        const std::string& t = i == 0 ? a : b;
        shadow_text(t, true, 8.4f, rx0 + 16.f, ry + rh / 2.f + 3.f, on ? LayerColor{255, 255, 255, 1.f} : LayerColor{40, 42, 65, 1.f});
        if (on) dissidia_menu_draw_hand(g_layer, rx0 - 20.f, ry + rh / 2.f - 12.f, 1.f);
    }
    const std::string hint = dissidia::prompt_text(state == 2 ? "{cross}: select   {circle}: back" : "{cross}: select   {start}: resume");
    g_layer.text(hint, true, 6.2f, (x0 + x1) / 2.f - text_w(hint, true, 6.2f) / 2.f, y1 - 8.f, LayerColor{70, 74, 130, 1.f});
}

void banner(const std::string& t, float em = 10.f, float y = 50.f) {
    const float tw = text_w(t, true, em), cx = 240.f;
    g_layer.band(cx - tw / 2.f - 40.f, y - 9.f, cx + tw / 2.f + 40.f, y + 5.f, [&](float x, float yy) {
        const float d = std::fabs(x - cx) / (tw / 2.f + 40.f), fade = 1.f - std::pow(d, 3.f);
        float r = 63, g = 53, b = 174; if (yy < y - 8.f) { r += 40; g += 45; b += 30; }
        return LayerColor{r, g, b, 0.85f * fade};
    });
    shadow_text(t, true, em, cx - tw / 2.f, y + 2.5f, LayerColor{255, 255, 255, 1.f});
}

// a notice. A fall ("NAME IS DOWN"): a dark plate with a red edge under the join banner. View only.
void netbadge(double t) {
    if (g_netbadge.mode == 0 || ENV_ONCE("PSPRECOMP_NETBADGE_OFF")) return;
    const bool rb = g_netbadge.mode == 2;
    const LayerColor acc = rb ? LayerColor{96, 232, 184, 1.f} : LayerColor{255, 188, 92, 1.f};
    const std::string t1 = rb ? "ROLLBACK NETCODE" : "LOCK-STEP NETCODE";
    std::string t2; if (g_netbadge.ping >= 0) t2 = std::to_string(g_netbadge.ping / 5 * 5) + " ms"; if (g_netbadge.delay > 0) t2 += (t2.empty() ? "" : "  ") + std::string("+") + std::to_string(g_netbadge.delay) + "F DELAY";
    const float em1 = 6.4f, em2 = 5.8f, w1 = text_w(t1, true, em1), w2 = t2.empty() ? 0.f : text_w(t2, true, em2);
    const float dot = 7.f, gap = t2.empty() ? 0.f : 9.f, padl = 6.f, padr = 8.f, w = padl + dot + 4.f + w1 + gap + w2 + padr, x0 = 240.f - w / 2.f, x1 = 240.f + w / 2.f, y0 = 2.5f, y1 = 14.5f;
    rrect(x0 - 0.6f, y0 - 0.6f, x1 + 0.6f, y1 + 0.6f, 6.6f, LayerColor{acc.r, acc.g, acc.b, 0.22f}, LayerColor{acc.r, acc.g, acc.b, 0.08f});   // rim
    rrect(x0, y0, x1, y1, 6.f, LayerColor{34, 38, 62, 0.86f}, LayerColor{10, 11, 22, 0.86f});                                                   // glass
    rrect(x0 + 3.f, y0 + 0.6f, x1 - 3.f, y0 + 4.2f, 3.f, LayerColor{255, 255, 255, 0.10f}, LayerColor{255, 255, 255, 0.f});                     // top sheen
    // the halo's pulse in 12 steps (a new GPU sprite every frame before); each step comes back within the layer's
    // 90-frame sprite life.
    static const bool pulse_old = ENV_HOT("PSPRECOMP_NETBADGE_PULSE_OLD") != nullptr;
    const float br0 = 0.5f + 0.5f * static_cast<float>(std::sin(t * 2.4)), br = pulse_old ? br0 : std::round(br0 * 11.f) / 11.f, cx = x0 + padl + dot / 2.f, cy = (y0 + y1) / 2.f;
    rrect(cx - 4.2f, cy - 4.2f, cx + 4.2f, cy + 4.2f, 4.2f, LayerColor{acc.r, acc.g, acc.b, 0.10f + 0.16f * br}, LayerColor{acc.r, acc.g, acc.b, 0.10f + 0.16f * br});   // halo
    rrect(cx - 2.3f, cy - 2.3f, cx + 2.3f, cy + 2.3f, 2.3f, LayerColor{std::min(255.f, acc.r + 40.f), std::min(255.f, acc.g + 20.f), std::min(255.f, acc.b + 20.f), 1.f}, acc);
    const float tx = x0 + padl + dot + 4.f;
    shadow_text(t1, true, em1, tx, cy + 2.3f, LayerColor{248, 250, 255, 1.f});
    if (!t2.empty()) {
        const float dx = tx + w1 + gap / 2.f;
        rrect(dx - 0.35f, y0 + 3.f, dx + 0.35f, y1 - 3.f, 0.3f, LayerColor{255, 255, 255, 0.28f}, LayerColor{255, 255, 255, 0.28f});
        shadow_text(t2, true, em2, tx + w1 + gap, cy + 2.1f, LayerColor{170, 182, 210, 1.f});
    }
    rrect(240.f - w * 0.3f, y1 - 1.1f, 240.f + w * 0.3f, y1 - 0.4f, 0.35f, LayerColor{acc.r, acc.g, acc.b, 0.75f}, LayerColor{acc.r, acc.g, acc.b, 0.75f});   // accent line
}
void notice(const Notice& n, float y, double t) {
    const float fin = static_cast<float>(std::clamp((t - n.start) / 0.25, 0.0, 1.0)), fout = static_cast<float>(std::clamp((n.until - t) / 0.5, 0.0, 1.0)), a = std::min(fin, fout);
    if (n.kind == 0) {
        const float em = 8.4f, tw = text_w(n.text, true, em), cx = 240.f, hw = tw / 2.f + 26.f;
        g_layer.band(cx - hw, y - 7.f, cx + hw, y + 4.2f, [&](float x, float) { const float d = std::fabs(x - cx) / hw; return LayerColor{14, 16, 40, 0.72f * a * (1.f - std::pow(d, 3.f))}; });
        g_layer.band(cx - hw, y - 7.f, cx + hw, y - 6.2f, [&](float x, float) { const float d = std::fabs(x - cx) / hw; return LayerColor{255, 110, 100, 0.9f * a * (1.f - std::pow(d, 2.f))}; });
        shadow_text(n.text, true, em, cx - tw / 2.f, y + 2.f, LayerColor{255, 255, 255, a});
        return;
    }
    const float em = 9.f, h = 19.f;
    std::vector<std::pair<std::string, bool>> seg; { bool hi = false; std::string cur; for (char c : n.text) { if (c == '|') { if (!cur.empty()) seg.push_back({cur, hi}); cur.clear(); hi = !hi; } else cur += c; } if (!cur.empty()) seg.push_back({cur, hi}); }
    float tw = 0.f; for (const auto& sg : seg) tw += text_w(sg.first, true, em);
    g_layer.band(0.f, y, 480.f, y + h, [&](float, float yy) { const float k = (yy - y) / h; return LayerColor{18.f + 8.f * (1.f - k), 28.f + 14.f * (1.f - k), 96.f - 30.f * k, 0.92f * a}; });
    g_layer.band(0.f, y + h - 1.f, 480.f, y + h, [&](float, float) { return LayerColor{110, 150, 255, 0.85f * a}; });
    g_layer.band(0.f, y, 480.f, y + 0.8f, [&](float, float) { return LayerColor{150, 180, 255, 0.55f * a}; });
    float x = 240.f - tw / 2.f;
    for (const auto& sg : seg) { shadow_text(sg.first, true, em, x, y + 13.f, sg.second ? LayerColor{90, 215, 255, a} : LayerColor{255, 255, 255, a}); x += text_w(sg.first, true, em); }
}

// The tag-in menu's strip: translucent glass over the bottom of the picture, a header with the SELECT button, then one
// card per bench place in pick order with its face button in the Controls > Button Prompts style. A blocked menu or
// card says so; after SELECT is released a toast reports the result. Wall clock only: the simulation reads none of it.
struct TmAnim { double open_t = -10.0, close_t = -10.0, sel_t = -10.0; TagHudMenu last; int prev_sel = -1; int res_kind = -1; std::string res_text; double res_t = -10.0; };
TmAnim g_tm;
std::vector<TagHudMenu> g_locklists; std::array<TmAnim, 4> g_lm;   // the lock-on lists (a closed one stays for its closing animation)
float ease_out(float k) { k = std::clamp(k, 0.f, 1.f); return 1.f - (1.f - k) * (1.f - k) * (1.f - k); }
float ease_back(float k) { k = std::clamp(k, 0.f, 1.f); const float c = 1.7f; return 1.f + (c + 1.f) * std::pow(k - 1.f, 3.f) + c * std::pow(k - 1.f, 2.f); }
// rounded rectangle, vertical gradient top -> bottom (design units), anti-aliased corners
void rrect(float x0, float y0, float x1, float y1, float rad, LayerColor top, LayerColor bot) { dissidia::layer_round_box(g_layer, x0, y0, x1, y1, rad, top, bot); }
// rounded rectangle outline (thick in design units)
void rframe(float x0, float y0, float x1, float y1, float rad, float thick, LayerColor c) {
    g_layer.note(0x5246524Du); for (float v : {x0, y0, x1, y1, rad, thick, c.r, c.g, c.b, c.a, g_layer.opacity}) g_layer.notef(v);
    if (!g_layer.want_raster()) return;
    const float S = g_layer.S(), px0 = g_layer.PX(x0), py0 = g_layer.PY(y0), px1 = g_layer.PX(x1), py1 = g_layer.PY(y1), pr = std::max(0.5f, rad * S), pt = std::max(1.f, thick * S);
    const int ix0 = std::max(0, static_cast<int>(px0 - pt) - 1), ix1 = std::min(g_layer.width() - 1, static_cast<int>(px1 + pt) + 1);
    const int iy0 = std::max(0, static_cast<int>(py0 - pt) - 1), iy1 = std::min(g_layer.height() - 1, static_cast<int>(py1 + pt) + 1);
    const float cx = (px0 + px1) * 0.5f, cy = (py0 + py1) * 0.5f, hw = (px1 - px0) * 0.5f - pr, hh = (py1 - py0) * 0.5f - pr;
    for (int y = iy0; y <= iy1; y++) for (int x = ix0; x <= ix1; x++) {
        const float qx = std::max(0.f, std::fabs(static_cast<float>(x) + 0.5f - cx) - hw), qy = std::max(0.f, std::fabs(static_cast<float>(y) + 0.5f - cy) - hh);
        const float d = std::hypot(qx, qy) - pr;   // 0 on the edge
        const float a = std::clamp(pt * 0.5f + 0.5f - std::fabs(d), 0.f, 1.f) * c.a;
        if (a > 0.003f) g_layer.blend(x, y, c.r, c.g, c.b, a);
    }
}
void disc(float cx, float cy, float r, LayerColor c, float ring_t = 0.f) { dissidia::layer_disc(g_layer, cx, cy, r, c, ring_t); }   // ring_t > 0: a ring of that thickness
void disc_fill(float cx, float cy, float r, LayerColor c) { disc(cx, cy, r, c); }
void segs(const std::vector<float>& seg, float thick, LayerColor c) { dissidia::layer_lines(g_layer, seg, thick, c); }   // line segments (pairs of points, design units)
void centred_text(const std::string& s, bool bold, float em, float cx, float base, LayerColor c) { g_layer.text(s, bold, em, cx - text_w(s, bold, em) * 0.5f, base, c); }
// The face button of a bench place, in pick order (PspPromptButton); its symbol is what the device in use has for it (prompt_glyphs.h).
constexpr int kPickButton[4] = {PSP_BTN_TRIANGLE, PSP_BTN_CIRCLE, PSP_BTN_CROSS, PSP_BTN_SQUARE};
float select_w(float h) { return dissidia::prompt_glyph_width(g_layer, PSP_BTN_SELECT, h / 2); }
// SELECT, `h` tall, from x on; returns its width
float select_glyph(float x, float cy, float h) {
    const float w = select_w(h);
    dissidia::prompt_glyph(g_layer, PSP_BTN_SELECT, x + w / 2, cy, h / 2);
    return w;
}
// ---- the summon cards and the KO band: the characters' half-body pictures on slanted glass in the sides' colours ----
using ArtRef = std::shared_ptr<const dissidia::CharaArt>;
// A card's parts are painted before it moves, at their place of rest and unseen: what is first painted at the screen's edge stays cut off there. One portrait a
// frame; pictures that are still being read are waited for a moment, one that comes later is left out.
struct CardPaint { int n = 0; double from = -1.0; ArtRef a, b;
    bool step(double t, const std::string& ca, const std::string& cb) {   // true: still painting
        if (n >= 3) return false;
        if (from < 0.0) from = t;
        if (!a) a = dissidia::chara_art(ca);
        if (!b) b = dissidia::chara_art(cb);
        if (n > 0 || (a && (b || cb.empty())) || t - from > 0.25) n++;
        return n < 3; } };
struct SumCard { TagHudWho who, by; bool self = false, left = false; double t0 = -10.0, seen = -10.0; CardPaint paint; };
SumCard g_sum;
struct KoCard { TagHudWho who, by; double t0 = -10.0; CardPaint paint; };   // t0 < 0: waits
std::vector<KoCard> g_ko;
constexpr double kSumOut = 0.22, kKoIn = 0.30, kKoOut = 0.26, kKoLong = 3.6, kKoShort = 1.7;   // (short: another one waits)
const LayerColor kGold{255, 205, 110, 1.f};
bool sum_active(double t) { return t - g_sum.seen < 0.12 + kSumOut; }
LayerColor card_colour(const TagHudWho& w) { return w.ally ? LayerColor{64, 150, 255, 1.f} : LayerColor{255, 72, 84, 1.f}; }
LayerColor mix(LayerColor a, LayerColor b, float k);   // (below)
// A slanted plate made of GPU triangles: the corners (x0 at the top, x0 + sl at the bottom), a colour at each corner, soft side edges.
void slant(float x0, float x1, float y0, float y1, float sl, LayerColor tl, LayerColor tr, LayerColor bl, LayerColor br) {
    const float f = 0.7f / std::max(1.f, g_layer.S()); using P = dissidia::MenuLayer::Point; std::vector<P> v;
    const auto clear = [](LayerColor c) { c.a = 0.f; return c; };
    const auto quad = [&](P a, P b, P c, P d) { v.insert(v.end(), {a, b, c, b, d, c}); };   // a b over c d
    quad({x0, y0, tl}, {x1, y0, tr}, {x0 + sl, y1, bl}, {x1 + sl, y1, br});
    quad({x0 - f, y0, clear(tl)}, {x0, y0, tl}, {x0 + sl - f, y1, clear(bl)}, {x0 + sl, y1, bl});
    quad({x1, y0, tr}, {x1 + f, y0, clear(tr)}, {x1 + sl, y1, br}, {x1 + sl + f, y1, clear(br)});
    quad({x0, y0 - f, clear(tl)}, {x1, y0 - f, clear(tr)}, {x0, y0, tl}, {x1, y0, tr});
    quad({x0 + sl, y1, bl}, {x1 + sl, y1, br}, {x0 + sl, y1 + f, clear(bl)}, {x1 + sl, y1 + f, clear(br)});
    g_layer.mesh(v);
}
void slant_h(float x0, float x1, float y0, float y1, float sl, LayerColor l, LayerColor r) { slant(x0, x1, y0, y1, sl, l, r, l, r); }
// A bright edge with a soft glow on both sides.
void lit_line(float x0, float x1, float y, float th, LayerColor l, LayerColor r, float dy = 0.f) {
    using P = dissidia::MenuLayer::Point; std::vector<P> v; const auto fade = [](LayerColor c, float k) { c.a *= k; return c; };
    const auto strip = [&](float a, float b, float ka, float kb) { const P p[4] = {{x0, y + a, fade(l, ka)}, {x1, y + dy + a, fade(r, ka)}, {x0, y + b, fade(l, kb)}, {x1, y + dy + b, fade(r, kb)}}; v.insert(v.end(), {p[0], p[1], p[2], p[1], p[3], p[2]}); };
    strip(-th * 0.5f - 3.f, -th * 0.5f, 0.f, 0.32f); strip(th * 0.5f, th * 0.5f + 3.f, 0.32f, 0.f); g_layer.mesh(v); v.clear();
    l = mix(l, LayerColor{255, 255, 255, l.a}, 0.55f); r = mix(r, LayerColor{255, 255, 255, r.a}, 0.55f);
    const float f = 0.7f / std::max(1.f, g_layer.S()); strip(-th * 0.5f - f, -th * 0.5f, 0.f, 1.f); strip(-th * 0.5f, th * 0.5f, 1.f, 1.f); strip(th * 0.5f, th * 0.5f + f, 1.f, 0.f); g_layer.mesh(v);
}
// The picture with its head's middle at (cx, cy) and the head `head` high, inside (x0, y0, x1, y1): one sprite. face_right: turned to look that way.
// mask(x, y): its own shape on top; tint: the light around him; grey 0..1: a fallen one.
template <class M> void half_body(const dissidia::CharaArt& a, float cx, float cy, float head, bool face_right, float x0, float y0, float x1, float y1, LayerColor tint, float grey, M mask) {
    const float w = head / a.hs; const bool flip = face_right != a.looks_right;
    const float need = w * g_layer.S(); size_t m = 0; while (m + 1 < a.mip.size() && static_cast<float>(a.mip[m + 1].w) >= need * 0.9f) m++;
    const dissidia::GimImage& g = a.mip[m]; const float W = static_cast<float>(g.w), H = static_cast<float>(g.h), k = W / w, kh = static_cast<float>(a.halo.w) / w;
    const auto alpha = [&](const dissidia::GimImage& i, float u, float v) {   // bilinear, clear outside
        const int iu = static_cast<int>(std::floor(u)), iv = static_cast<int>(std::floor(v)); const float fu = u - static_cast<float>(iu), fv = v - static_cast<float>(iv);
        const auto p = [&](int x, int y) { return x < 0 || y < 0 || x >= i.w || y >= i.h ? 0.f : static_cast<float>(i.rgba[static_cast<size_t>(y) * static_cast<size_t>(i.w) + static_cast<size_t>(x)] >> 24); };
        return ((p(iu, iv) * (1 - fu) + p(iu + 1, iv) * fu) * (1 - fv) + (p(iu, iv + 1) * (1 - fu) + p(iu + 1, iv + 1) * fu) * fv) / 255.f; };
    g_layer.note(reinterpret_cast<uintptr_t>(&a)); g_layer.notef(cx); g_layer.notef(cy); g_layer.notef(head); g_layer.note(flip);
    g_layer.band(std::max(x0, cx - (flip ? 1.f - a.hx : a.hx) * w - 4.f), std::max(y0, cy - a.hy * w - 4.f), std::min(x1, cx + (flip ? a.hx : 1.f - a.hx) * w + 4.f), std::min(y1, cy + (H / W - a.hy) * w), [&](float x, float y) {
        const float dx = (flip ? cx - x : x - cx) + a.hx * w, rim = std::min(dx, w - dx) / w, ma = mask(x, y) * std::clamp(rim / 0.05f, 0.f, 1.f); if (ma <= 0.f) return LayerColor{0, 0, 0, 0.f};   // (a hand or a weapon that ends at the picture's side fades out)
        const float dy = y - cy + a.hy * w, u = dx * k - 0.5f, v = dy * k - 0.5f;
        const int iu = static_cast<int>(std::floor(u)), iv = static_cast<int>(std::floor(v)); const float fu = u - static_cast<float>(iu), fv = v - static_cast<float>(iv);
        float c[4] = {};
        for (int q = 0; q < 4; q++) {
            const int tx = iu + (q & 1), ty = iv + (q >> 1); if (tx < 0 || ty < 0 || tx >= g.w || ty >= g.h) continue;
            const uint32_t p = g.rgba[static_cast<size_t>(ty) * static_cast<size_t>(g.w) + static_cast<size_t>(tx)]; const float wt = ((q & 1) ? fu : 1.f - fu) * ((q >> 1) ? fv : 1.f - fv) * static_cast<float>(p >> 24) / 255.f;
            c[0] += static_cast<float>(p & 255u) * wt; c[1] += static_cast<float>((p >> 8) & 255u) * wt; c[2] += static_cast<float>((p >> 16) & 255u) * wt; c[3] += wt;
        }
        if (grey > 0.f && c[3] > 0.f) { const float l = (0.30f * c[0] + 0.59f * c[1] + 0.11f * c[2]) * 0.82f; for (int q = 0; q < 3; q++) c[q] += (l - c[q]) * grey; }
        if (c[3] < 0.996f) {   // behind him: the light in his colour, and his shadow
            const float lit = std::clamp(rim / 0.2f, 0.f, 1.f), gl = lit * lit * std::min(1.f, alpha(a.halo, dx * kh - 0.5f, dy * kh - 0.5f) * 1.5f) * 0.55f, sh = std::min(1.f, alpha(a.halo, (dx - (flip ? -3.f : 3.f)) * kh - 0.5f, (dy - 4.f) * kh - 0.5f) * 1.3f) * 0.5f;
            const float under = gl + sh * (1.f - gl), rest = 1.f - c[3];
            c[0] += tint.r * gl * rest; c[1] += tint.g * gl * rest; c[2] += tint.b * gl * rest; c[3] += under * rest;
        }
        if (c[3] <= 0.003f) return LayerColor{0, 0, 0, 0.f};
        return LayerColor{c[0] / c[3], c[1] / c[3], c[2] / c[3], c[3] * ma};
    });
}
float spaced(const std::string& s, float em, float track, float x, float base, LayerColor c, bool measure = false) {   // letters with room between them; returns the width
    float w = 0.f;
    for (char ch : s) { const std::string l(1, ch); if (!measure) shadow_text(l, true, em, x + w, base, c); w += text_w(l, true, em) + track; }
    return w - track;
}
// A label line (gold, with the player's nickname after it) over the badge and the name. dir 1: from x to the right, -1: to the left. room: how wide it may get.
void who_text(const TagHudWho& w, const std::string& label, float x, float base, int dir, float room, float em, float lem) {
    const float r = em * 0.42f, gap = 3.f; float e = em; while (e > em * 0.5f && text_w(w.name, true, e) + 2.f * r + gap > room) e -= 0.5f;
    const float nw = text_w(w.name, true, e), lw = spaced(label, lem, lem * 0.22f, 0, 0, kGold, true), pw = w.player.empty() ? 0.f : text_w(w.player, true, lem) + 6.f;
    const bool badge = w.num > 0 || w.icon; const float bx = badge ? 2.f * r + gap : 0.f;
    const float lx = dir > 0 ? x : x - lw - pw, ly = base - em * 0.98f;
    spaced(label, lem, lem * 0.22f, lx, ly, kGold); if (!w.player.empty()) shadow_text(w.player, true, lem, lx + lw + 6.f, ly, LayerColor{232, 238, 255, 1.f});
    const float nx = dir > 0 ? x + bx : x - bx - nw;
    if (badge) hud_badge(dir > 0 ? x + r : x - r, base - em * 0.33f, r, w.num, w.icon, 1.f, w.ally, LayerColor{255, 255, 255, 1.f}, 0.6f);
    shadow_text(w.name, true, e, nx, base, LayerColor{255, 255, 255, 1.f});
}
void chevrons(float x, float y, float s, int n, bool left, LayerColor c, double t) {   // a light runs through them
    using P = dissidia::MenuLayer::Point; std::vector<P> v; const float d = left ? -1.f : 1.f, th = s * 0.34f;
    for (int i = 0; i < n; i++) {
        const float ph = static_cast<float>(t * 1.6) - static_cast<float>(i) / static_cast<float>(n); LayerColor q = c; q.a = 0.35f + 0.65f * std::pow(0.5f + 0.5f * std::cos((ph - std::floor(ph)) * 6.2832f), 2.f);
        const float cx = x + d * (static_cast<float>(i) - static_cast<float>(n - 1) * 0.5f) * s * 1.15f;
        for (int h = -1; h <= 1; h += 2) { const float yy = y + static_cast<float>(h) * s, a = cx - d * s * 0.4f, b = cx + d * s * 0.4f; const P p[4] = {{a, yy, q}, {a + d * th * 1.5f, yy, q}, {b, y, q}, {b + d * th * 1.5f, y, q}}; v.insert(v.end(), {p[0], p[1], p[2], p[1], p[3], p[2]}); }
    }
    g_layer.mesh(v);
}
const float kPixel = 0.51f;   // (prime: a part that moves is another sprite than one at rest, so these never rest exactly)
void card_move(float dx) { g_layer.anchor_end(); g_layer.nudge(dx, kPixel); }

// Whom a summon is used on: large, opposite the summon. Whose it is: a small card on the summon's side.
void summon_cards(double t, float L, float R) {
    if (!sum_active(t)) return;
    const bool paint = g_sum.paint.step(t, g_sum.who.code, g_sum.self ? "" : g_sum.by.code); if (paint) g_sum.t0 = t;
    if (static const bool log = ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") != nullptr; log && paint && g_sum.paint.n == 2) std::fprintf(stderr, "[HUDCARD] summon by the %s side: on %s (%s), by %s (%s)\n", g_sum.left ? "left" : "right", g_sum.who.name.c_str(), g_sum.paint.a ? "picture" : "no picture", g_sum.by.name.c_str(), g_sum.paint.b ? "picture" : "no picture");
    const float in = static_cast<float>(t - g_sum.t0), out = static_cast<float>(std::clamp((t - g_sum.seen - 0.12) / kSumOut, 0.0, 1.0));
    const auto slide = [&](float from, float len) { return paint ? 0.f : (1.f - ease_out((in - from) / len)) + out * out * out; };
    if (paint) g_layer.prime(true);
    const bool tl = !g_sum.left; const float s = tl ? 1.f : -1.f, E = tl ? L : R; const auto X = [&](float x) { return E + s * x; };   // x from the target's edge of the screen
    const TagHudWho& w = g_sum.who; const LayerColor c = card_colour(w);
    const auto part = [&](float x0, float x1, float y0, float y1, float sl, LayerColor a0, LayerColor a1, LayerColor b0, LayerColor b1) {   // near edge -> middle
        if (tl) slant(X(x0), X(x1), y0, y1, sl, a0, a1, b0, b1); else slant(X(x1), X(x0), y0, y1, -sl, a1, a0, b1, b0); };
    const auto dim = [](LayerColor q, float k, float a) { return LayerColor{q.r * k, q.g * k, q.b * k, a}; };
    card_move(-s * 210.f * slide(0.f, 0.24f));
    part(-4.f, 196.f, 0.f, 215.f, -46.f, dim(c, 0.30f, 0.90f), dim(c, 0.34f, 0.f), dim(c, 0.12f, 0.30f), dim(c, 0.2f, 0.f));
    for (const auto& b : {std::array<float, 3>{140.f, 15.f, 0.26f}, {165.f, 6.f, 0.36f}, {179.f, 2.f, 0.8f}}) { LayerColor hi = c, lo = c; hi.a = b[2]; lo.a = 0.f; part(b[0], b[0] + b[1], 0.f, 215.f, -46.f, hi, hi, lo, lo); }
    const ArtRef &art = g_sum.paint.a, &by = g_sum.paint.b;
    const auto face = [&] {
        if (art) half_body(*art, X(88.f), 76.f, 52.f, tl, tl ? L : X(196.f), 0.f, tl ? X(196.f) : R, 176.f, c, 0.f, [&](float, float y) { return std::clamp((176.f - y) / 34.f, 0.f, 1.f); }); };
    // the summoner's card, x from the other edge
    const float E2 = tl ? R : L; const auto Y = [&](float x) { return E2 - s * x; }; const LayerColor c2 = card_colour(g_sum.by);
    const float cw = 136.f, cy0 = 141.f, cy1 = 177.f, cs = -6.f;
    const auto small = [&] {
        if (by && !g_sum.self) half_body(*by, Y(46.f), 158.f, 30.f, !tl, std::min(Y(14.f), Y(84.f)), cy0 + 0.4f, std::max(Y(14.f), Y(84.f)), cy1 - 0.4f, c2, 0.f, [&](float x, float y) {
            const float d = (x - E2) * -s, k = (y - cy0) / (cy1 - cy0) * cs * (tl ? -1.f : 1.f); return std::clamp((82.f - d) / 14.f, 0.f, 1.f) * std::clamp((d - 14.5f - k) * 2.f, 0.f, 1.f); }); };
    card_move(-s * 230.f * slide(0.07f, 0.30f)); if (!paint || g_sum.paint.n == 1) face();
    card_move(-s * 210.f * slide(0.10f, 0.28f));
    part(-4.f, 176.f, 150.f, 181.f, -10.f, LayerColor{8, 12, 34, 0.90f}, LayerColor{8, 12, 34, 0.f}, LayerColor{8, 12, 34, 0.90f}, LayerColor{8, 12, 34, 0.f});
    { LayerColor l = c, r = c; r.a = 0.f; if (tl) lit_line(X(-4.f), X(156.f), 150.f, 0.8f, l, r); else lit_line(X(156.f), X(-4.f), 150.f, 0.8f, r, l); }
    who_text(w, g_sum.self ? "USED ON SELF" : "TARGET", X(12.f), 175.f, tl ? 1 : -1, 132.f, 16.5f, 6.6f);
    if (!g_sum.self) {
        card_move(s * 170.f * slide(0.16f, 0.28f));
        const float a = std::min(Y(12.f), Y(12.f + cw)), b = std::max(Y(12.f), Y(12.f + cw)); const float sl = tl ? cs : -cs;
        slant(a, b, cy0, cy1, sl, dim(c2, 0.20f, 0.90f), dim(c2, 0.20f, 0.90f), dim(c2, 0.42f, 0.92f), dim(c2, 0.42f, 0.92f));
        if (!paint || g_sum.paint.n == 2) small();
        lit_line(a, b, cy0, 0.7f, c2, c2); lit_line(a + sl, b + sl, cy1, 0.7f, c2, c2);
        if (tl) who_text(g_sum.by, "SUMMONED BY", a + 5.f, 169.f, 1, 60.f, 13.5f, 5.6f); else who_text(g_sum.by, "SUMMONED BY", b - 5.f, 169.f, -1, 60.f, 13.5f, 5.6f);
    }
    g_layer.anchor_end(); if (paint) g_layer.prime(false);
}

// The knock-out band, low over the fight HUD so that the kill camera's picture stays free: your side's fighter on the left, the two halves run in from both sides.
void ko_band(double t, float L, float R) {
    while (!g_ko.empty()) {   // one at a time; the next one shortens the stay
        KoCard& k = g_ko.front(); if (k.t0 < 0.0) k.t0 = t;
        if (t - k.t0 < (g_ko.size() > 1 ? kKoShort : kKoLong)) break;
        g_ko.erase(g_ko.begin());
    }
    if (g_ko.empty()) return;
    KoCard& k = g_ko.front(); const bool paint = k.paint.step(t, k.who.code, k.by.code); if (paint) k.t0 = t;
    if (static const bool log = ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") != nullptr; log && paint && k.paint.n == 2) std::fprintf(stderr, "[HUDCARD] knock-out: %s (%s), by %s (%s)\n", k.who.name.c_str(), k.paint.a ? "picture" : "no picture", k.by.name.empty() ? "-" : k.by.name.c_str(), k.paint.b ? "picture" : "no picture");
    const double left_s = (g_ko.size() > 1 ? kKoShort : kKoLong) - (t - k.t0);
    const float in = static_cast<float>(t - k.t0), out = static_cast<float>(std::clamp(1.0 - left_s / kKoOut, 0.0, 1.0)), off = paint ? 0.f : (1.f - ease_out((in - 0.05f) / static_cast<float>(kKoIn))) + out * out * out;
    const float lift = tall_lift(), y0 = 171.f - lift, y1 = 202.f - lift, mid = 240.f, half = mid - L; const bool solo = k.by.name.empty();
    const bool fallen_left = k.who.ally || !k.by.ally; const TagHudWho &a = fallen_left ? k.who : k.by, &b = fallen_left ? k.by : k.who;
    const LayerColor ca = card_colour(solo ? k.who : a), cb = card_colour(solo ? k.who : b); const auto dim = [](LayerColor q, float f, float al) { return LayerColor{q.r * f + 6.f, q.g * f + 6.f, q.b * f + 10.f, al}; };
    const ArtRef &pic_a = fallen_left ? k.paint.a : k.paint.b, &pic_b = fallen_left ? k.paint.b : k.paint.a;
    const auto face = [&](bool right) {
        const auto& p = right ? pic_b : pic_a; const TagHudWho& w = right ? b : a; if (!p || w.name.empty()) return;
        const float cx = right ? R - 66.f : L + 66.f, top = y0 - 17.f; const LayerColor c = right ? cb : ca;
        half_body(*p, cx, y0 + 6.5f, 32.f, !right, cx - 58.f, top, cx + 58.f, y1 - 0.4f, c, &w == &k.who ? 0.85f : 0.f, [&](float x, float y) {
            const float e = std::fabs(x - cx); return std::clamp((58.f - e) / 16.f, 0.f, 1.f) * std::clamp((y - top) / 5.f, 0.f, 1.f); }); };
    if (paint) g_layer.prime(true);
    const auto side = [&](bool right) {
        card_move((right ? 1.f : -1.f) * (half + 20.f) * off);
        const LayerColor c = right ? cb : ca, o = right ? ca : cb; const LayerColor edge{255, 225, 170, 1.f};
        LayerColor near_ = dim(c, 0.52f, 0.90f), in_ = mix(dim(c, 0.30f, 0.88f), dim(o, 0.30f, 0.88f), 0.5f);
        if (right) slant_h(mid + 4.f, R + 24.f, y0, y1, -8.f, in_, near_); else slant_h(L - 24.f, mid + 4.f, y0, y1, -8.f, near_, in_);
        for (int i = 0; i < 9; i++) { const float x = mid + (right ? 1.f : -1.f) * (10.f + 8.f * static_cast<float>(i)); const LayerColor q{255, 255, 255, 0.085f * (1.f - static_cast<float>(i) / 9.f)}; slant_h(x, x + 1.2f, y0, y1, -8.f, q, q); }
        for (float y : {y0, y1}) lit_line(right ? mid : L - 24.f, right ? R + 24.f : mid, y, 0.7f, edge, edge);
        if (!paint || k.paint.n == (right ? 2 : 1)) face(right); };
    side(false); side(true);
    const bool a_fell = &a == &k.who;
    card_move(-(half + 20.f) * off); who_text(a, a_fell ? "KNOCKED OUT" : "KO BY", L + 122.f, y1 - 6.f, 1, std::max(60.f, mid - L - 146.f), 14.f, 5.8f);
    if (!solo) {
        card_move((half + 20.f) * off); who_text(b, a_fell ? "KO BY" : "KNOCKED OUT", R - 122.f, y1 - 6.f, -1, std::max(60.f, mid - L - 146.f), 14.f, 5.8f);
        g_layer.anchor_end(); if (off < 0.02f) chevrons(mid, (y0 + y1) * 0.5f, 6.f, 3, a_fell, LayerColor{255, 190, 130, 1.f}, t);
    }
    if (const float sw = (in - 0.38f) / 0.5f; sw > 0.f && sw < 1.f) {   // one light runs over it
        g_layer.anchor_end(); const float x = L + (R - L + 60.f) * sw - 40.f; const LayerColor z{255, 255, 255, 0.f}, m{255, 255, 255, 0.30f}; slant_h(x, x + 14.f, y0, y1, -8.f, z, m); slant_h(x + 14.f, x + 28.f, y0, y1, -8.f, m, z); }
    g_layer.anchor_end(); if (paint) g_layer.prime(false);
}
bool tagmenu_active(double tnow) { for (size_t i = 0; i < g_locklists.size() && i < g_lm.size(); i++) if (g_locklists[i].on || tnow - g_lm[i].close_t < 0.2) return true; return g_tagmenu.on || tnow - g_tm.close_t < 0.2 || (g_tm.res_kind >= 0 && (g_tm.res_kind == 0 || tnow - g_tm.res_t < 2.2)); }
void tagmenu_draw_old() {
    const TagHudMenu& m = g_tagmenu; if (!m.on) return;
    const float y0 = 176.f, h = 40.f, bw = 104.f, gap = 6.f; const int n = std::max(1, std::min(4, static_cast<int>(m.names.size())));
    const float tw = n * bw + (n - 1) * gap, x0 = 240.f - tw / 2.f;
    g_layer.band(x0 - 6.f, y0 - 16.f, x0 + tw + 6.f, y0 + h + 4.f, [&](float, float) { return LayerColor{10, 16, 40, 0.72f}; });
    const std::string head = m.block.empty() ? dissidia::prompt_text("TAG-IN: pick, then let go of {select}") : "TAG-IN: " + m.block;
    shadow_text(head, true, 8.f, 240.f - text_w(head, true, 8.f) / 2.f, y0 - 5.f, m.block.empty() ? LayerColor{255, 255, 255, 1.f} : LayerColor{255, 150, 120, 1.f});
    if (m.names.empty()) { const std::string t = "nobody on the bench"; shadow_text(t, false, 8.f, 240.f - text_w(t, false, 8.f) / 2.f, y0 + 22.f, LayerColor{200, 200, 200, 1.f}); return; }
    for (int k = 0; k < n; k++) {
        const float x = x0 + k * (bw + gap); const bool lit = k == m.sel;
        g_layer.band(x, y0, x + bw, y0 + h, [&](float, float yy) { const float q = (yy - y0) / h; return lit ? LayerColor{60.f + 40.f * (1.f - q), 120.f + 50.f * (1.f - q), 230.f, 0.95f} : LayerColor{30.f, 40.f + 10.f * (1.f - q), 80.f, 0.9f}; });
        shadow_text(dissidia::prompt_word(kPickButton[k]), true, 7.f, x + 4.f, y0 + 9.f, LayerColor{150, 200, 255, 1.f});
        shadow_text(m.names[static_cast<size_t>(k)], true, 9.f, x + 4.f, y0 + 22.f, LayerColor{255, 255, 255, 1.f});
        if (static_cast<size_t>(k) < m.notes.size()) shadow_text(m.notes[static_cast<size_t>(k)], false, 7.f, x + 4.f, y0 + 34.f, LayerColor{210, 220, 240, 1.f});
    }
}
void tagmenu_toast(double tnow) {
    if (g_tm.res_kind < 0 || g_tagmenu.on) return;
    const float age = static_cast<float>(tnow - g_tm.res_t); const int k = g_tm.res_kind;
    if (k != 0 && age > 2.2f) return;
    const float in = ease_back(age / 0.22f), out = k == 0 ? 1.f : 1.f - std::clamp((age - 1.8f) / 0.4f, 0.f, 1.f);
    const float shake = k == 2 ? 7.f * std::sin(age * 46.f) * std::exp(-age * 5.f) : 0.f;
    const std::string head = k == 0 ? "TAG-IN WAITS" : k == 1 ? "TAG-IN" : k == 2 ? "CAN'T TAG IN" : "YOU'RE IN!";
    const LayerColor hc = k == 0 ? LayerColor{255, 210, 110, 1.f} : k == 2 ? LayerColor{255, 120, 110, 1.f} : LayerColor{130, 230, 255, 1.f};
    const float em = 10.f, em2 = 7.5f, w = std::max(text_w(head, true, em), text_w(g_tm.res_text, false, em2)) + 34.f, cx = 240.f + shake, cy = 196.f + (1.f - in) * 10.f;
    const float prev = g_layer.opacity; g_layer.opacity = prev * std::clamp(in, 0.f, 1.f) * out;
    const float pulse = k == 0 ? 0.5f + 0.5f * std::sin(age * 6.f) : 0.f;
    rrect(cx - w / 2, cy - 15.f, cx + w / 2, cy + 15.f, 7.f, LayerColor{hc.r * 0.22f, hc.g * 0.18f, hc.b * 0.25f, 0.62f}, LayerColor{8, 10, 24, 0.55f});
    rframe(cx - w / 2, cy - 15.f, cx + w / 2, cy + 15.f, 7.f, 0.9f, LayerColor{hc.r, hc.g, hc.b, 0.65f + 0.3f * pulse});
    if (k == 2 && age < 0.35f) rrect(cx - w / 2, cy - 15.f, cx + w / 2, cy + 15.f, 7.f, LayerColor{255, 60, 50, 0.45f * (1.f - age / 0.35f)}, LayerColor{255, 60, 50, 0.25f * (1.f - age / 0.35f)});
    shadow_text(head, true, em, cx - text_w(head, true, em) / 2, cy - 1.5f, hc);
    shadow_text(g_tm.res_text, false, em2, cx - text_w(g_tm.res_text, false, em2) / 2, cy + 10.f, LayerColor{235, 235, 245, 1.f});
    g_layer.opacity = prev;
}
// One card window: the tag-in menu (kind 0) or a lock-on enemy list (lock = true), its bottom edge at `bottom`.
// rows: each card's place, for a tap on a touch screen.
void card_window(double tnow, const TagHudMenu& menu, TmAnim& g_tm, bool lock, float bottom, std::vector<float>* rows, std::vector<int>* row_ids) {
    const bool open = menu.on; const float closing = open ? 0.f : static_cast<float>(tnow - g_tm.close_t) / 0.16f;
    if (!open && closing >= 1.f) return;
    const TagHudMenu& m = open ? menu : g_tm.last;
    const float oa = static_cast<float>(tnow - g_tm.open_t), vis = open ? ease_out(oa / 0.2f) : 1.f - ease_out(closing);
    const bool blocked = !m.block.empty();
    const int n = std::min(lock ? 5 : 4, static_cast<int>(m.names.size()));
    const float bw = n > 4 ? 88.f : 100.f, ch = 54.f, gap = 6.f, pad = 8.f, headh = 16.f;
    const std::string hint = lock ? std::string("choose, then let go") : blocked ? "CAN'T TAG IN: " + m.block : m.sel >= 0 ? "let go to tag in" : "pick who comes in";
    const std::string title = lock ? m.title : std::string("TAG-IN");
    const float hint_w = blocked ? text_w(hint, true, 8.5f) + 10.f : text_w(hint, false, 7.5f);
    const float tw = n > 0 ? n * bw + (n - 1) * gap : 170.f, pw = std::max(tw, select_w(11.f) + 5.f + text_w(title, true, 9.f) + 12.f + hint_w + 4.f);
    const float x0 = 240.f - tw / 2.f, px0 = 240.f - pw / 2.f, px1 = 240.f + pw / 2.f, y1 = bottom - (1.f - vis) * 14.f, cy0 = y1 - pad - ch, y0 = cy0 - headh - 4.f;
    const float prev = g_layer.opacity; g_layer.opacity = prev * vis;
    const float t = static_cast<float>(tnow), pulse = 0.5f + 0.5f * std::sin(t * 5.5f);
    // the glass: translucent, a light top edge, red when no tag is allowed
    rrect(px0 - pad, y0 - pad + 2.f, px1 + pad, y1, 9.f, blocked ? LayerColor{70, 16, 22, 0.58f} : LayerColor{18, 26, 62, 0.52f}, blocked ? LayerColor{30, 8, 14, 0.48f} : LayerColor{6, 8, 22, 0.42f});
    rframe(px0 - pad, y0 - pad + 2.f, px1 + pad, y1, 9.f, 0.8f, blocked ? LayerColor{255, 90, 80, 0.55f + 0.35f * pulse} : LayerColor{140, 180, 255, 0.45f});
    g_layer.band(px0 - pad + 8.f, y0 - pad + 2.6f, px1 + pad - 8.f, y0 - pad + 3.3f, [&](float x, float) { const float d = std::fabs(x - 240.f) / (pw / 2.f + pad); return LayerColor{255, 255, 255, 0.35f * (1.f - d * d)}; });
    // header: [SELECT] TAG-IN   ...   hint / CAN'T TAG IN: reason
    float hx = px0; const float hy = y0 + headh / 2.f - 2.f;
    if (lock) { dissidia::prompt_glyph(g_layer, PSP_BTN_L, hx + 5.f, hy, 6.f, false, 16.f); hx += 16.f; }
    else hx += select_glyph(hx, hy, 11.f) + 5.f;
    shadow_text(title, true, 9.f, hx, hy + 3.4f, LayerColor{255, 255, 255, 1.f}); hx += text_w(title, true, 9.f) + 8.f;
    if (blocked) {
        const std::string& r = hint; const float em = 8.5f;
        const float rw = text_w(r, true, em), rx = px1 - rw - 4.f;
        rrect(rx - 5.f, hy - 6.5f, rx + rw + 5.f, hy + 6.5f, 6.f, LayerColor{200, 40, 40, 0.55f + 0.25f * pulse}, LayerColor{140, 20, 24, 0.55f + 0.25f * pulse});
        shadow_text(r, true, em, rx, hy + 3.2f, LayerColor{255, 235, 230, 1.f});
    } else {
        shadow_text(hint, false, 7.5f, px1 - hint_w - 2.f, hy + 3.f, LayerColor{190, 210, 240, 1.f});
    }
    if (n == 0) { centred_text("nobody on the bench", true, 8.5f, 240.f, cy0 + ch / 2 + 3.f, LayerColor{220, 200, 200, 1.f}); g_layer.opacity = prev; return; }
    // the chosen card's frame slides between cards
    float selpos = -1.f;
    if (m.sel >= 0 && m.sel < n) { const float k = ease_out(static_cast<float>(tnow - g_tm.sel_t) / 0.14f); selpos = g_tm.prev_sel >= 0 && g_tm.prev_sel < n ? g_tm.prev_sel + (m.sel - g_tm.prev_sel) * k : static_cast<float>(m.sel); }
    for (int k = 0; k < n; k++) {
        const size_t ks = static_cast<size_t>(k);
        const std::string code = ks < m.codes.size() ? m.codes[ks] : std::string();
        // the card grows out of its face strip in the reserve list (IF KO'D) and shrinks back into it when the menu closes
        const ResGeo* o = nullptr; if (!lock) for (const ResGeo& r : g_res_geo) if (!code.empty() && r.code == code) { o = &r; break; }
        if (!o && !lock && !g_res_geo.empty()) o = &g_res_geo.front();
        const float e = open ? ease_out((oa - 0.035f * k) / 0.3f) : 1.f - ease_out(closing);
        const float x = x0 + k * (bw + gap), lit = selpos >= 0.f ? std::max(0.f, 1.f - std::fabs(selpos - k)) : 0.f;
        const bool kb = blocked || (ks < m.blocked.size() && !m.blocked[ks].empty());
        const float ty = cy0 - 3.f * lit;
        const float ox = o ? o->x : x + bw / 2.f - 20.f, oy = o ? o->y : ty + ch / 2.f - 5.f, ow = o ? o->w : 40.f, oh = o ? o->h : 10.f;
        const float rx0 = ox + (x - ox) * e, ry0 = oy + (ty - oy) * e, rx1 = rx0 + ow + (bw - ow) * e, ry1 = ry0 + oh + (ch - oh) * e;
        const float cp = g_layer.opacity; g_layer.opacity = prev * std::clamp(0.4f + e, 0.f, 1.f);
        LayerColor top = kb ? LayerColor{60, 54, 62, 0.5f} : LayerColor{40.f + 40.f * lit, 60.f + 70.f * lit, 120.f + 110.f * lit, 0.5f + 0.3f * lit};
        LayerColor bot = kb ? LayerColor{26, 22, 28, 0.5f} : LayerColor{14.f + 20.f * lit, 20.f + 40.f * lit, 50.f + 80.f * lit, 0.48f + 0.3f * lit};
        const bool aim = lock && ks < m.aims.size() && m.aims[ks];
        if (aim) {   // he has you as his target: the whole card burns orange
            const float q = 0.65f + 0.35f * pulse;
            top = LayerColor{255.f, 150.f + 40.f * lit, 40.f, 0.92f * q}; bot = LayerColor{205.f, 70.f + 30.f * lit, 0.f, 0.9f * q};
            for (int g = 6; g >= 1; g--) rframe(rx0 - g * 1.1f, ry0 - g * 1.1f, rx1 + g * 1.1f, ry1 + g * 1.1f, 7.f + g, 1.4f, LayerColor{255, 140, 20, (0.10f + 0.075f * (6 - g)) * (0.35f + 0.65f * pulse)});
        }
        if (!aim && lit > 0.01f && !kb && e > 0.95f) for (int g = 3; g >= 1; g--) rframe(rx0 - g * 1.2f, ry0 - g * 1.2f, rx1 + g * 1.2f, ry1 + g * 1.2f, 7.f + g, 1.2f, LayerColor{120, 200, 255, (0.12f + 0.1f * pulse) * lit});
        rrect(rx0, ry0, rx1, ry1, 2.f + 5.f * e, top, bot);
        rframe(rx0, ry0, rx1, ry1, 2.f + 5.f * e, aim ? 1.4f : 0.8f, kb ? LayerColor{255, 90, 80, 0.5f} : aim && lit < 0.5f ? LayerColor{255, 215, 120, 0.95f} : LayerColor{255.f, 255.f, 255.f, 0.25f + 0.65f * lit});
        // the face strip: from the reserve's size to its place on the card
        const float fx0 = rx0 + (24.f * e), fy0 = ry0 + 4.f * e, fw = ow + (bw - 28.f - ow) * e, fh = oh + (14.f - oh) * e;
        draw_face(code, fx0, fy0, fw, fh, kb ? 0.45f : 1.f, false);
        g_layer.opacity = prev * std::clamp((e - 0.55f) / 0.45f, 0.f, 1.f);   // the card's words come in at the end of the morph
        g_layer.band(rx0 + 6.f, ry0 + 1.2f, rx1 - 6.f, ry0 + 1.8f, [&](float, float) { return LayerColor{255, 255, 255, 0.18f + 0.2f * lit}; });
        static const bool list_old = ENV_ONCE("PSPRECOMP_LOCKLIST_OLD") != nullptr;
        if (k < 4 && !(lock && list_old)) dissidia::prompt_glyph(g_layer, kPickButton[k], rx0 + 12.f, ry0 + 12.f, 8.f, kb, 21.f);
        if (rows && open) { rows->insert(rows->end(), {x, cy0 - 3.f, x + bw, cy0 + ch}); row_ids->push_back(lock ? 16 + m.ids[ks] : k); }
        if (kb) segs({rx0 + 5.f, ry0 + 5.f, rx0 + 19.f, ry0 + 19.f, rx0 + 5.f, ry0 + 19.f, rx0 + 19.f, ry0 + 5.f}, 1.6f, LayerColor{255, 70, 60, 0.95f});
        if (aim) { const std::string w = "TARGETING YOU"; const float hw = text_w(w, true, 6.6f) / 2.f + 4.f, cx = (rx0 + rx1) / 2.f;
            rrect(cx - hw, ry0 - 5.5f, cx + hw, ry0 + 3.f, 4.f, LayerColor{255, 225, 130, 1.f}, LayerColor{255, 165, 40, 1.f});
            centred_text(w, true, 6.6f, cx, ry0 + 1.1f, LayerColor{70, 20, 0, 1.f}); }
        const std::string& nm = m.names[ks]; float em = 9.5f; while (em > 6.5f && text_w(nm, true, em) > bw - 10.f) em -= 0.5f;
        shadow_text(nm, true, em, rx0 + 5.f, ry0 + 30.f, kb ? LayerColor{170, 165, 170, 1.f} : LayerColor{255, 255, 255, 1.f});
        // compact stats: the retail HP bar, then HP / BRV numbers (a fighter who never played comes in fresh: a full bar, "FRESH")
        { const int hp = ks < m.hp.size() ? m.hp[ks] : -1, hpm = ks < m.hp_max.size() ? m.hp_max[ks] : -1, brv = ks < m.brv.size() ? m.brv[ks] : -1;
          hp_bar(rx0 + 5.f, ry0 + 33.5f, bw - 10.f, hp < 0 ? 1.f : static_cast<float>(hp) / static_cast<float>(std::max(1, hpm)), false, kb ? 0.45f : 1.f);
          float sx = rx1 - 4.f; const LayerColor lab{150, 170, 210, 1.f}, num = kb ? LayerColor{170, 165, 170, 1.f} : LayerColor{255, 255, 255, 1.f};
          auto stat = [&](const std::string& l, const std::string& v) { const float vw = text_w(v, true, 6.8f), lw = text_w(l, false, 5.4f); sx -= vw; shadow_text(v, true, 6.8f, sx, ry0 + 45.f, num); sx -= lw + 1.f; shadow_text(l, false, 5.4f, sx, ry0 + 45.f, lab); sx -= 4.f; };
          if (hp < 0) stat("", "FRESH"); else { stat("BRV", std::to_string(std::max(0, brv))); stat("HP", std::to_string(hp)); } }
        if (ks < m.blocked.size() && !m.blocked[ks].empty()) shadow_text(m.blocked[ks], true, 6.4f, rx0 + 5.f, ry0 + 52.f, LayerColor{255, 120, 110, 1.f});
        else {
            const std::string who = ks < m.players.size() ? m.players[ks] : std::string();
            const bool you = who == "YOU", cpu = who == "CPU";
            shadow_text(who, true, 6.4f, rx0 + 5.f, ry0 + 45.f, kb ? LayerColor{160, 155, 160, 1.f} : you ? LayerColor{255, 214, 120, 1.f} : cpu ? LayerColor{190, 190, 205, 1.f} : LayerColor{130, 220, 255, 1.f});
        }
        g_layer.opacity = cp;
    }
    g_layer.opacity = prev;
}

void tagmenu_draw(double tnow) {
    static const bool old = ENV_ONCE("PSPRECOMP_TAGTEAM_TAGMENU_LOOK_OLD") != nullptr;
    std::vector<float> rows; std::vector<int> ids;
    // Above the on-screen buttons when they are up (a touch screen), else at the bottom.
    float bottom = psp_touch_enabled() ? 176.f : 236.f;
    if (old) tagmenu_draw_old();
    else {
        tagmenu_toast(tnow);
        card_window(tnow, g_tagmenu, g_tm, false, bottom, &rows, &ids);
        if (g_tagmenu.on) bottom -= 90.f;
    }
    for (size_t i = 0; i < g_locklists.size() && i < g_lm.size(); i++, bottom -= 90.f) card_window(tnow, g_locklists[i], g_lm[i], true, bottom, &rows, &ids);
    psp_touch_set_rows(rows.data(), ids.data(), static_cast<int>(ids.size()));
}
}  // namespace
// The face strips for the online menus (tagteam_menu.cpp draws them on its own layer); mirrored = the strip facing the
// other way
const dissidia::GimImage* dissidia_face_strip(const std::string& code, bool mirrored) {
    const dissidia::GimImage* g = face(code); if (!g || !mirrored) return g;
    Face& fc = g_faces[code];
    if (fc.flipped.w == 0) { fc.flipped = fc.img; const int W = fc.img.w; for (int yy = 0; yy < fc.img.h; yy++) for (int xx = 0; xx < W; xx++) fc.flipped.rgba[static_cast<size_t>(yy) * W + xx] = fc.img.rgba[static_cast<size_t>(yy) * W + (W - 1 - xx)]; }
    return &fc.flipped;
}

void tagteam_hud_tagmenu(const TagHudMenu& m) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    const double t = now_s();
    if (m.on && !g_tagmenu.on) { g_tm.open_t = t; g_tm.prev_sel = -1; g_tm.sel_t = t; if (g_tm.res_kind != 0) g_tm.res_kind = -1; }
    if (!m.on && g_tagmenu.on) { g_tm.close_t = t; g_tm.last = g_tagmenu; }
    if (m.on && g_tagmenu.on && m.sel != g_tagmenu.sel) { g_tm.prev_sel = g_tagmenu.sel; g_tm.sel_t = t; }
    g_tagmenu = m;
    psp_ctrl_set_select_faces_used(!m.on ? 0u : (m.names.empty() ? 0u : 0x1000u) | (m.names.size() > 3 ? 0x8000u : 0u)); }   // SELECT + Triangle / Square pick bench place 1 / 4
void tagteam_hud_team_cd(float l, int ls, float r, int rs) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_bigcd[0] = l; g_bigcd_s[0] = ls; g_bigcd[1] = r; g_bigcd_s[1] = rs; }
void tagteam_hud_locklists(const std::vector<TagHudMenu>& lists) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    const double t = now_s();
    std::vector<TagHudMenu> next = lists;
    for (size_t i = 0; i < g_lm.size(); i++) {
        const bool was = i < g_locklists.size() && g_locklists[i].on, is = i < lists.size() && lists[i].on;
        TmAnim& a = g_lm[i];
        if (is && !was) { a.open_t = t; a.prev_sel = -1; a.sel_t = t; }
        if (!is && was) { a.close_t = t; a.last = g_locklists[i]; if (i >= next.size()) next.resize(i + 1); }
        if (is && was && lists[i].sel != g_locklists[i].sel) { a.prev_sel = g_locklists[i].sel; a.sel_t = t; }
    }
    g_locklists = std::move(next);
}
void tagteam_hud_tagmenu_result(int kind, const std::string& text) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    if (kind == 0 && g_tm.res_kind == 0 && g_tm.res_text == text) return;
    g_tm.res_kind = kind; g_tm.res_text = text; g_tm.res_t = now_s(); }
void tagteam_hud_notice(const std::string& text, int kind, float secs) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    const double t = now_s();
    for (const Notice& n : g_notices) if (n.text == text && n.until > t) return;   // the same message is not stacked twice
    g_notices.push_back({text, kind, t + secs, t});
    if (g_notices.size() > 6) g_notices.erase(g_notices.begin());
}
void tagteam_hud_summon(const TagHudWho& target, const TagHudWho& owner, bool self, bool left) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    const double t = now_s(); if (!sum_active(t) || g_sum.left != left || g_sum.by.code != owner.code || g_sum.by.num != owner.num) g_sum = SumCard{}, g_sum.t0 = t;
    g_sum.who = target; g_sum.by = owner; g_sum.self = self; g_sum.left = left; g_sum.seen = t;
}
void tagteam_hud_ko(const TagHudWho& fallen, const TagHudWho& by) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    for (const KoCard& k : g_ko) if (k.who.code == fallen.code && k.who.num == fallen.num && k.who.ally == fallen.ally) return;   // (a frame played again)
    if (g_ko.size() < 4) g_ko.push_back({fallen, by, -10.0});
}
void tagteam_hud_hp_hit(const TagHudHit& h) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    if (hpdmg_mode() <= 0 || h.dmg <= 0) return;
    g_hits.push_back({h, now_s()});
    if (g_hits.size() > 24) g_hits.erase(g_hits.begin());
}
void tagteam_hud_big_panels(uint32_t l, uint32_t r) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_big[0] = l; g_big[1] = r; }
void tagteam_hud_clear() { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_hits.clear(); g_notices.clear(); g_banner.clear(); g_ko.clear(); g_sum = SumCard(); }

void tagteam_hud_set_banner(const std::string& t) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_banner = t; }
void tagteam_hud_netcode(int mode, int ping_ms, int delay) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_netbadge.mode = mode; g_netbadge.ping = ping_ms; g_netbadge.delay = delay; }
void tagteam_hud_spectate(const std::string& t) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_spec_label = t; }
void tagteam_hud_overhead(const std::vector<TagHudOverhead>& bars, int style, bool hide_panels) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_overhead = bars; g_overhead_style = style; g_hide_panels = hide_panels; }
void tagteam_hud_set_ram(const uint8_t* rdram) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_hud_ram = rdram; }
void tagteam_hud_set_intro(bool r) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_intro_running = r; }
void tagteam_hud_set_top_fn(float (*fn)(uint32_t)) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_top_fn = fn; }
void tagteam_hud_lockind(const TagHudLockInd& li) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    const double t = now_s();
    // Spectating (the human is out for good, the label is up): a lock-on of the fighter he watches is not his own, so
    // no screen pulse and no flash on the indicators (view only; they re-fired all the time in a 4-way FFA and every
    // one forced the whole layer to be rastered: ~4x the layer cost).
    const bool spec_quiet = !g_spec_label.empty() && !ENV_ONCE("PSPRECOMP_TAGTEAM_SPECFX_OLD");
    if (!spec_quiet) for (uint32_t a : li.fresh) { g_lock_new[a] = t; g_lock_me_new = t; }
    if (!spec_quiet && !li.fresh.empty() && !ENV_ONCE("PSPRECOMP_TAGTEAM_LOCKFX_OFF") && g_hud_ram) {   // a new lock-on: a short pulse, stronger / longer for the 2nd and later enemy, brighter on the side the enemy is on
        g_vig_t0 = t; g_vig_str = li.by.size() >= 2 ? 1.f : 0.65f; g_vig_dur = (li.by.size() >= 2 ? 0.65 : 0.45) * (ENV_ONCE("PSPRECOMP_TAGTEAM_LOCKFX_SLOW") ? std::atof(ENV_ONCE("PSPRECOMP_TAGTEAM_LOCKFX_SLOW")) : 1.0); g_vig_side = 0;   // (_SLOW=N: test aid, N times longer)
        float p[3]; std::memcpy(p, g_hud_ram + psp_off((li.fresh[0] + 0x80u)), 12); p[1] += 1.0f; float sx, sy;
        if (std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2])) { if (!tagteam_fx_project(p, sx, sy)) g_vig_side = 2; else if (sx < 100.f) g_vig_side = -1; else if (sx > 380.f) g_vig_side = 1; }   // 2 = behind the camera: the bottom edge
    }
    g_lockind = li;
    if (li.by.empty() || !li.me) g_lock_new.clear();
}


namespace {
// ---- View smoothing ---- Fighter positions change only on gameplay frames (30 Hz), but the view that projects HUD
// points is frame-interpolated. So a fighter's position is blended like the scene, between the previous gameplay frame
// and the list's own by the list's phase (ge_draw_last_view_proj_tag), or markers would stutter. View only.
struct PosRec { uint32_t gen; float p[3]; };
std::map<uint32_t, std::vector<PosRec>> g_poshist;   // per actor: its position at the last few gameplay frames (oldest first)
GeInterpTag g_build_tag; bool g_building = false;      // tagteam_vr_marks: the marks are for the list being built, not for the last one drawn
uint32_t g_view_gen = 0; bool g_view_on = false;     // the gameplay frame the frame being drawn belongs to (tagteam_hud_view)
float g_anim_t = 0.f, g_anim_rate = 1.f; double g_anim_wall = -1.0;
bool smooth_old() { static const bool o = ENV_ONCE("PSPRECOMP_TAGTEAM_HUDSMOOTH_OLD") != nullptr; return o; }
int smooth_mode() { static const int m = [] { const char* e = ENV_ONCE("PSPRECOMP_INTERP"); return e && e[0] ? std::atoi(e) : 1; }(); return m; }   // the renderer's own switch: 0 off, 2 extrapolate
bool raw_pos(uint32_t actor, float p[3]) {
    if (!g_hud_ram || !actor) return false;
    std::memcpy(p, g_hud_ram + psp_off((actor + 0x80u)), 12);
    if (float o[3]; dissidia_rb_glide(actor, o)) for (int i = 0; i < 3; i++) p[i] += o[i];   // (where it is shown after a corrected guess)
    return true;
}
void track_pos(uint32_t actor) {   // once per frame for every actor the HUD follows: records its position under this gameplay frame
    if (!g_view_gen || smooth_old()) return;
    PosRec r; r.gen = g_building ? g_build_tag.gen : g_view_gen; if (!raw_pos(actor, r.p)) return;
    auto& h = g_poshist[actor];
    if (!h.empty() && h.back().gen == r.gen) { std::memcpy(h.back().p, r.p, 12); return; }
    if (!h.empty() && h.back().gen > r.gen) h.clear();   // a new battle: the numbering restarted
    h.push_back(r); if (h.size() > 8) h.erase(h.begin());
}
}  // namespace
// Did it jump from `a` to `b` (one gameplay frame)? Over 3 m, unless it goes on as from `z` to `a` (a fast flight): the renderer's rule (psp_ge_draw.cpp ip_far).
static bool pos_jumped(const float* z, const float* a, const float* b) {
    float dd = 0.f, ee = 0.f;
    for (int i = 0; i < 3; i++) { const float d = b[i] - a[i], e = z ? d - (a[i] - z[i]) : d; dd += d * d; ee += e * e; }
    return dd > 9.0f && !(z && ee < 0.0625f * dd);
}
bool tagteam_hud_jumped(const float* before, const float* was, const float* now) { return pos_jumped(before, was, now); }
void tagteam_hud_track(uint32_t actor) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); track_pos(actor); }
bool tagteam_hud_mark(uint32_t actor, float up, GeLayerMark& m) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    const auto it = g_poshist.find(actor); if (it == g_poshist.end()) return false;
    const PosRec *cur = nullptr, *prv = nullptr, *prv2 = nullptr;
    for (const PosRec& r : it->second) { if (r.gen == g_view_gen) cur = &r; else if (r.gen + 1 == g_view_gen) prv = &r; else if (r.gen + 2 == g_view_gen) prv2 = &r; }
    if (!cur || !std::isfinite(cur->p[0]) || !std::isfinite(cur->p[1]) || !std::isfinite(cur->p[2]) || std::fabs(cur->p[0]) > 1000.f || std::fabs(cur->p[2]) > 1000.f) return false;
    m.still = !prv || pos_jumped(prv2 ? prv2->p : nullptr, prv->p, cur->p);
    for (int i = 0; i < 3; i++) { m.cur[i] = cur->p[i] + (i == 1 ? up : 0.f); m.prev[i] = m.still ? m.cur[i] : prv->p[i] + (i == 1 ? up : 0.f); }
    return true;
}
bool tagteam_hud_pos(uint32_t actor, float p[3]) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    if (!raw_pos(actor, p)) return false;
    if (!g_view_on || smooth_old() || smooth_mode() == 0) return true;
    uint32_t rg = 0; float ph = -1.f;
    if (g_building) { rg = g_build_tag.gen; ph = g_build_tag.phase; } else if (!ge_draw_last_view_proj_tag(&rg, &ph)) return true;
    if (!(ph > -1.0f)) return true;
    track_pos(actor);
    auto it = g_poshist.find(actor); if (it == g_poshist.end()) return true;
    const std::vector<PosRec>& h = it->second;
    const PosRec* cur = nullptr; const PosRec* prv = nullptr; const PosRec* prv2 = nullptr;
    for (const PosRec& r : h) { if (r.gen == rg) cur = &r; else if (r.gen + 1 == rg) prv = &r; else if (r.gen + 2 == rg) prv2 = &r; }
    if (!cur) return true;                       // that list's gameplay frame is not recorded (too old / not followed then): the newest position
    std::memcpy(p, cur->p, 12);
    if (!prv) return true;
    if (pos_jumped(prv2 ? prv2->p : nullptr, prv->p, cur->p)) return true;   // a teleport (the renderer does not blend it either)
    const float t = smooth_mode() == 2 ? 1.0f + ph : ph;
    for (int i = 0; i < 3; i++) p[i] = prv->p[i] + (cur->p[i] - prv->p[i]) * t;
    return true;
}
void tagteam_hud_follow_target(uint32_t actor, bool has_target) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());   // the lock-on ring's target: its position for this gameplay frame and the one before go to the renderer (psp_ge_draw.cpp)
    void psp_split_get(int* n, int* view);   // psp_render_queue.cpp
    static uint32_t s_lasts[4] = {};   // split screen: every view has its own target
    int views = 0, view = 0; psp_split_get(&views, &view);
    uint32_t& s_last = s_lasts[views > 1 ? view & 3 : 0];
    if (!g_view_on || smooth_old()) { s_last = 0; return; }
    if (!actor) { s_last = 0; if (has_target) ge_draw_set_follow_world(g_view_gen, nullptr, nullptr); return; }
    if (actor != s_last) {   // a new target (fighter -> core -> fighter): no earlier position is blended with, the history starts here
        bool followed = false; for (const uint32_t& o : s_lasts) followed = followed || (views > 1 && &o != &s_last && o == actor);
        if (!followed) g_poshist.erase(actor);
        s_last = actor;
    }
    track_pos(actor);
    auto it = g_poshist.find(actor); if (it == g_poshist.end() || it->second.empty() || it->second.back().gen != g_view_gen) return;
    const std::vector<PosRec>& h = it->second; const PosRec& c = h.back();
    const PosRec* pv = h.size() >= 2 && h[h.size() - 2].gen + 1 == c.gen ? &h[h.size() - 2] : nullptr;
    const PosRec* pv2 = pv && h.size() >= 3 && h[h.size() - 3].gen + 2 == c.gen ? &h[h.size() - 3] : nullptr;
    if (pv && pos_jumped(pv2 ? pv2->p : nullptr, pv->p, c.p)) pv = nullptr;
    ge_draw_set_follow_world(c.gen, pv ? pv->p : nullptr, c.p);
}
namespace { void lines_track(); }
bool dissidia_camera_split_matrix(float V[12]);   // camera.cpp
void tagteam_hud_view(bool on, uint32_t gen, float slow_rate) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    g_view_on = on; g_view_gen = gen; g_anim_rate = std::clamp(slow_rate, 0.f, 1.f);
    // (here, while the frame is complete: the layer is drawn on another thread, and the next frame moves them)
    for (const TagHudOverhead& o : g_overhead) track_pos(o.actor);
    if (g_lockind.me) { track_pos(g_lockind.me); for (uint32_t a : g_lockind.by) track_pos(a); }
    for (const TagHudMapDot& d : g_lockind.map) track_pos(d.actor);
    for (const TagHudLink& l : g_lockind.links) { track_pos(l.from); track_pos(l.to); }
    lines_track();   // (one that fades out is no link any more)
}
namespace {
// ---- the overhead HP bar (style 1) ----
// The bottom edge of the bar over a fighter: a fixed gap over the top of its head (hx, hy = the head on the screen), and over the lock-on ring (about 14 units
// around the body) of the lock target. It used to hang down from the head's point, which covered a far fighter's head and cut into the ring.
// PSPRECOMP_TAGTEAM_OHBAR_LOW_OLD=1: old place. A fighter close to the camera, whose head is above the picture, keeps the bar at the top. False: not on the screen.
constexpr float kOhTopMin = 41.f;   // room for the bar, the Bravery and the eye under the top edge
bool overhead_place(uint32_t actor, const float pos[3], bool target, float* hx, float* bottom, float* head_y = nullptr, float* body_y = nullptr, bool at_head = false) {   // at_head: pos is the head
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OHBAR_LOW_OLD") != nullptr;
    const float top = top_of(actor), feet = pos[1] - (at_head ? top : 0.f), head[3] = {pos[0], feet + top, pos[2]}, body[3] = {pos[0], feet + 0.9f, pos[2]};
    float hy, bx, by; if (!tagteam_fx_project(head, *hx, hy) || !tagteam_fx_project(body, bx, by)) return false;
    if (head_y) *head_y = hy; if (body_y) *body_y = by;
    if (old) *bottom = hy + 3.2f;
    else {
        if (by < 0.f || hy > 272.f) return false;
        const float reach = target ? 34.f : 28.f, l = reach - g_pic_shift, r = 480.f + g_pic_shift - reach;   // (a fighter at the edge of the picture: the whole bar stays in it)
        if (*hx > -g_pic_shift && *hx < 480.f + g_pic_shift) *hx = std::clamp(*hx, l, r);
        *bottom = std::max(kOhTopMin, target ? std::min(hy - 4.f, by - 18.f) : hy - 4.f);
    }
    static const bool lg = ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") != nullptr;
    if (lg) { static std::map<uint32_t, double> last; const double t = now_s(); double& l = last[actor]; if (t - l > 1.0) { l = t; std::fprintf(stderr, "[OHBAR] %08X %s: head %.1f body %.1f bar bottom %.1f\n", actor, target ? "target" : "other", hy, by, *bottom); } }
    return true;
}
// The HP just lost stays pale for 0.5 s, then runs out in 1/24 steps (every step is a new GPU sprite, so no smooth run).
float overhead_trail(uint32_t actor, float frac) {
    struct Rec { float frac = -1.f, trail = 0.f, t = 0.f; }; static std::map<uint32_t, Rec> m;
    Rec& r = m[actor];
    if (r.frac < 0.f || frac > r.frac || g_anim_t < r.t) { r.trail = frac; r.t = g_anim_t; }
    else if (frac < r.frac) r.t = g_anim_t;
    r.frac = frac;
    const float left = r.trail - std::max(0.f, g_anim_t - r.t - 0.5f) * 1.2f;
    if (left <= frac) { if (g_anim_t - r.t > 0.5f) r.trail = frac; return frac; }
    return std::min(r.trail, std::max(frac, std::ceil(left * 24.f) / 24.f));
}
// The look (after Dissidia NT): a thin red HP line that thins out where the HP is gone, a round badge with the player's number at its left end, the
// Bravery in slanted, staggered serif numerals above it and the name below it. The lock target's is larger, its badge has a white rim.
LayerColor side_color(bool ally, LayerColor c) { return ally ? LayerColor{c.g, (c.r + c.g) * 0.5f, c.r, c.a} : c; }   // the foes' reds as the blues of the player's side
void overhead_hp(const TagHudOverhead& o, float cx, float bottom) {
    const auto own = [&](LayerColor c) { return side_color(o.ally, c); };
    const float k = o.target ? 1.25f : 1.f, a = o.target ? 1.f : 0.92f, w = 50.f * k, r = 6.2f * k, x0 = cx - w * 0.5f, x1 = x0 + w, y = bottom - 8.4f * k, th = 1.f * k;
    const float bx = x0 + r, lx = bx + r, lw = x1 - lx;   // the line starts at the badge's edge (drawn from its middle, so no gap shows)
    const float frac = std::clamp(static_cast<float>(o.hp) / static_cast<float>(std::max(1, o.hp_max)), 0.f, 1.f), trail = overhead_trail(o.actor, frac);
    auto flat = [&](float u0, float v0, float u1, float v1, LayerColor c) { if (u1 > u0) g_layer.band(u0, v0, u1, v1, [&](float, float) { return c; }); };
    // a soft shade behind the lower half, out to nothing at its edges, so the red reads on snow as on a night stage
    const float sy0 = y - 3.2f * k, sy1 = bottom + 1.2f;
    g_layer.band(bx, sy0, x1 + 3.f, sy1, [&](float xx, float yy) {
        const float ex = std::min({1.f, (x1 + 3.f - xx) / (lw * 0.45f), (xx - bx) / (r * 1.4f)}), ey = std::min({1.f, (yy - sy0) / (2.6f * k), (sy1 - yy) / (2.6f * k)});
        return LayerColor{10, 6, 18, 0.5f * a * std::max(0.f, ex) * std::max(0.f, ey)}; });
    // the line: what is gone is a hair line with a tick at its end; what was just lost is pale; what is left glows
    flat(bx, y - 0.75f * k, x1 + 0.4f, y + 0.75f * k, LayerColor{10, 4, 12, 0.7f * a});
    flat(lx, y - 0.32f * k, x1, y + 0.32f * k, own(LayerColor{170, 48, 62, a}));
    flat(x1 - 0.7f, y - th, x1, y + th, own(LayerColor{226, 70, 84, a}));
    if (trail > frac) flat(lx, y - th, lx + lw * trail, y + th, own(LayerColor{255, 232, 222, a}));
    if (frac > 0.f) {
        const float fx = lx + lw * std::max(frac, 0.03f), gh = 2.8f * k;
        g_layer.band(bx, y - gh, fx, y + gh, [&](float, float yy) { const float d = 1.f - std::min(1.f, std::fabs(yy - y) / gh); return own(LayerColor{255, 40, 64, 0.38f * a * d * d}); });
        g_layer.band(bx, y - th, fx, y + th, [&](float, float yy) { const float d = std::clamp((yy - y + th) / (2.f * th), 0.f, 1.f); return own(LayerColor{255.f - 36.f * d, 104.f - 74.f * d, 116.f - 66.f * d, a}); });
        flat(fx - 0.8f, y - th, fx, y + th, own(LayerColor{255, 214, 210, a}));   // its bright end
    }
    hud_badge(bx, y, r, o.num, o.icon, a, o.ally, o.target ? LayerColor{255, 246, 242, a} : own(LayerColor{255, 150, 156, a}), o.target ? 0.6f : 0.3f);
    if (!o.who.empty()) {
        const float nx = bx + r + 1.6f, room = x1 - nx + 1.f; std::string nm = o.who; float em = o.target ? 7.2f : 6.4f;
        if (const float tw = text_w(nm, false, em); tw > room) em *= std::max(0.78f, room / tw * 0.99f);   // (a long nickname: smaller first)
        if (text_w(nm, false, em) > room) {   // too long: whole letters off the end (UTF-8), then "..."
            while (!nm.empty() && text_w(nm + "...", false, em) > room) { while (!nm.empty() && (static_cast<unsigned char>(nm.back()) & 0xC0) == 0x80) nm.pop_back(); if (!nm.empty()) nm.pop_back(); }
            while (!nm.empty() && nm.back() == ' ') nm.pop_back();
            nm += "...";
        }
        const float by = y + th + em * 0.94f;
        g_layer.text(nm, false, em, nx + 0.45f, by + 0.45f, LayerColor{16, 4, 12, 0.9f * a}); g_layer.text(nm, false, em, nx, by, own(LayerColor{255, 138, 144, a}));
    }
    if (o.brv < 0) return;
    const std::string b = std::to_string(o.brv); const float em = o.target ? 16.f : 12.5f;
    brv_digits(b, em, (bx + r + x1) * 0.5f - em * 0.25f * static_cast<float>(b.size()), y - th - 2.8f * k, o.brv == 0 ? LayerColor{255, 116, 110, a} : LayerColor{252, 252, 255, a});
}
// One bar over a fighter's head.
void overhead_paint(const TagHudOverhead& o, float x, float y) {
    if (g_overhead_style == 2) {   // the mini status panel: 64 x 19 above the head, the target's at 150 / 256 of full strength, the others at 70 / 256 (plugin v0.61)
        const float w = 64.f, h = 19.f, x0 = x - w * 0.5f, y0 = y - h;
        if (x0 + w < -g_pic_shift || x0 > 480.f + g_pic_shift || y0 + h < 0.f || y0 > 272.f) return;
        g_layer.opacity = o.target ? 150.f / 256.f : 70.f / 256.f;
        plate(x0, y0, x0 + w, y0 + h, 1.f, true);
        g_layer.band(x0 + w - 1.f, y0, x0 + w, y0 + h, [&](float, float) { return kEdgeR; });
        std::string nm = o.name; for (char& ch : nm) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        shadow_text(nm, true, 5.6f, x0 + 2.f, y0 + 6.2f, LayerColor{255, 255, 255, 1.f});
        if (o.brv >= 0) {
            const std::string b = std::to_string(o.brv);
            const float bw = g_layer.serif_caps(b, 9.f, 1.f, 0.2f, 0, 0, LayerColor{0, 0, 0, 0}, true), bx = x0 + w - 2.5f - bw;
            g_layer.serif_caps(b, 9.f, 1.f, 0.2f, bx + 0.5f, y0 + 11.5f, LayerColor{10, 10, 30, 0.8f});
            g_layer.serif_caps(b, 9.f, 1.f, 0.2f, bx, y0 + 11.f, o.brv == 0 ? LayerColor{255, 120, 110, 1.f} : LayerColor{255, 236, 190, 1.f});
        }
        hp_bar(x0 + 2.f, y0 + 12.6f, w - 4.f, static_cast<float>(o.hp) / static_cast<float>(std::max(1, o.hp_max)), true, 1.f);
        const std::string hp = std::to_string(std::max(0, o.hp));
        shadow_text(hp, true, 4.8f, x0 + 2.f, y0 + 18.6f, LayerColor{230, 238, 255, 1.f});
        g_layer.opacity = 1.f;
        return;
    }
    overhead_hp(o, x, y);   // (y: the bar's bottom edge)
}
void overhead_bar(const TagHudOverhead& o) {
    if (!g_hud_ram || !o.actor || g_overhead_style == 3) return;   // (3: the game's own panels, half size: tagteam.cpp npanel)
    if (marks_on()) {
        GeLayerMark m; if (!tagteam_hud_mark(o.actor, top_of(o.actor), m)) return;
        if (g_overhead_style == 1) {   // the place overhead_place gives it, in every picture
            float hx, bottom, hy, by; if (!overhead_place(o.actor, m.cur, o.target, &hx, &bottom, &hy, &by, true)) return;
            static const bool low = ENV_HOT("PSPRECOMP_TAGTEAM_OHBAR_LOW_OLD") != nullptr;
            m.lift = low ? 3.2f : o.target ? std::min(-4.f, by - hy - 18.f) : -4.f;
            static std::map<uint32_t, std::pair<uint32_t, float>> last; auto& l = last[o.actor];   // (the distance changes it)
            m.rise = l.first + 1 == g_view_gen && std::fabs(m.lift - l.second) < 20.f ? m.lift - l.second : 0.f; l = {g_view_gen, m.lift};
            if (!low) { m.keep[0] = m.keep[2] = o.target ? 34.f : 28.f; m.keep[1] = kOhTopMin; m.show[0] = m.show[2] = 0.f; m.show[1] = m.lift - (by - hy); m.show[3] = -m.lift; }
        }
        g_layer.begin_mark(m, kMarkX, kMarkY); overhead_paint(o, kMarkX, kMarkY); g_layer.end_mark();
        return;
    }
    float pos[3]; if (!tagteam_hud_pos(o.actor, pos)) return;
    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) || std::fabs(pos[0]) > 1000.f || std::fabs(pos[2]) > 1000.f) return;   // (a fighter parked away from the stage)
    float x, y;
    if (g_overhead_style == 1) {
        if (!overhead_place(o.actor, pos, o.target, &x, &y) || x < -36.f - g_pic_shift || x > 516.f + g_pic_shift || y < 0.f || y > 272.f) return;
        // drawn relative to its anchor, so a moving fighter's bar is the same sprites (MenuLayer::anchor)
        float adx = 0.f, ady = 0.f; g_layer.anchor(x, y, o.target ? 33.5f : 27.5f, &adx, &ady, 30.f);
        overhead_paint(o, x - adx, y - ady);
        g_layer.anchor_end();
        return;
    }
    const float head[3] = {pos[0], pos[1] + top_of(o.actor), pos[2]};
    if (tagteam_fx_project(head, x, y)) overhead_paint(o, x, y);
}
}  // namespace


namespace {
bool vig_active(double tnow) { return tnow - g_vig_t0 < g_vig_dur; }
void vig_draw(double tnow) {
    const float k = static_cast<float>((tnow - g_vig_t0) / g_vig_dur);
    if (k < 0.f || k >= 1.f) return;
    { static int n = 0; if (ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") && n++ % 60 == 0) std::fprintf(stderr, "[LOCKFX] pulse k=%.3f str=%.2f side=%d\n", k, g_vig_str, g_vig_side); }
    const float a0 = 0.55f * g_vig_str * std::pow(1.f - k, 1.6f) * std::min(1.f, static_cast<float>(tnow - g_vig_t0) / 0.05f + 0.3f);   // quick rise, slow fade
    const float wv = 58.f;
    auto strip = [&](float x0, float y0, float x1, float y1, int dir, float boost) {   // dir: 0 left edge, 1 right, 2 top, 3 bottom
        g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
            float d = dir == 0 ? (x - x0) : dir == 1 ? (x1 - x) : dir == 2 ? (y - y0) : (y1 - y);
            d = 1.f - d / (dir < 2 ? wv : wv * 0.6f); if (d <= 0.f) return LayerColor{0, 0, 0, 0};
            return LayerColor{255, 70.f + 50.f * d, 30.f, a0 * boost * d * d};
        });
    };
    const float bl = g_vig_side == -1 ? 1.f : (g_vig_side == 0 ? 0.7f : 0.45f), br = g_vig_side == 1 ? 1.f : (g_vig_side == 0 ? 0.7f : 0.45f);
    const float W = g_pic_w;   // the canvas width: 480, or the whole widescreen picture
    strip(0, 0, wv, 272, 0, bl); strip(W - wv, 0, W, 272, 1, br);
    strip(0, 0, W, wv * 0.6f, 2, 0.5f); strip(0, 272 - wv * 0.6f, W, 272, 3, g_vig_side == 2 ? 1.f : 0.5f);
}
}  // namespace

namespace {
// ---- target lines (Dissidia NT): an arc to you from each enemy who is locked on to you (not your own lock, nor the others': those are on the mini map) ----
// Blue while he only has you as his target, red from the moment he starts an attack. PSPRECOMP_TAGTEAM_LOCKLINES_OLD=1: the eye and the arrow from before.
bool world_pos(uint32_t actor, float p[3]);   // below
bool lines_old() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_LOCKLINES_OLD") != nullptr; return o; }
struct LineState { double born = 0, seen = 0, last = 0; float red = 0.f; };
std::map<std::pair<uint32_t, uint32_t>, LineState> g_lines_of[4];   // (from, to), for every view of a split screen: with one list each view showed the lines to the other players too
int hud_view() { int n = 0, v = 0; psp_split_get(&n, &v); static const bool old = ENV_HOT("PSPRECOMP_SPLIT_LINES_OLD") != nullptr; return n > 1 && !old ? v & 3 : 0; }   // the view being made (psp_render_queue.cpp)
#define g_lines (g_lines_of[hud_view()])
constexpr double kLineFade = 0.18;
using Pt = dissidia::MenuLayer::Point;
void quad(std::vector<Pt>& v, const Pt& a, const Pt& b, const Pt& c, const Pt& d) { for (const Pt* p : {&a, &b, &c, &b, &d, &c}) v.push_back(*p); }   // a b / c d
struct Knot { float x, y, w, a; };   // a point of a line on the screen: half width, alpha
// A band along the knots whose sides fade out over `soft` units; col at its middle.
void ribbon(std::vector<Pt>& v, const std::vector<Knot>& k, float widen, float soft, LayerColor col) {
    Pt pr[4]; bool have = false;
    for (size_t i = 0; i < k.size(); i++) {
        const Knot &a = k[i ? i - 1 : 0], &b = k[std::min(i + 1, k.size() - 1)];
        float dx = b.x - a.x, dy = b.y - a.y; const float l = std::hypot(dx, dy); if (l < 1e-4f) continue; dx /= l; dy /= l;
        const float in = k[i].w * widen, out = in + soft; const LayerColor c{col.r, col.g, col.b, col.a * k[i].a}, z{col.r, col.g, col.b, 0.f};
        const auto at = [&](float o, LayerColor q) { return Pt{k[i].x - dy * o, k[i].y + dx * o, q}; };
        const Pt now[4] = {at(-out, z), at(-in, c), at(in, c), at(out, z)};
        if (have) for (int j = 0; j < 3; j++) quad(v, pr[j], pr[j + 1], now[j], now[j + 1]);
        std::copy(now, now + 4, pr); have = true;
    }
}
LayerColor mix(LayerColor a, LayerColor b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t}; }
void lines_step(double tnow) {
    const TagHudLockInd& li = g_lockind;
    if (li.lines && li.me && !g_intro_running) for (const TagHudLink& l : li.links) if (l.to == li.me) {
        const auto [it, fresh] = g_lines.try_emplace({l.from, l.to}); LineState& s = it->second;
        if (fresh) { s.born = s.last = tnow; s.red = l.attack ? 1.f : 0.f; }
        s.red += ((l.attack ? 1.f : 0.f) - s.red) * (1.f - std::exp(-static_cast<float>(std::min(0.1, tnow - s.last)) / (l.attack ? 0.04f : 0.15f)));   // red at once, back to blue softly
        s.last = s.seen = tnow;
    }
    for (auto it = g_lines.begin(); it != g_lines.end();) { if (tnow - it->second.seen > kLineFade || !li.me) it = g_lines.erase(it); else ++it; }
}
// The line as it is now: an arc from him over to his target.
struct LineArc {
    float A[3], B[3], rise, bow, reach, alpha, age, sx, sz;
    bool set(const std::pair<uint32_t, uint32_t>& key, const LineState& s, double tnow) {
        if (!world_pos(key.first, A) || !world_pos(key.second, B)) return false;
        age = static_cast<float>(tnow - s.born);
        const float dist = std::sqrt((B[0] - A[0]) * (B[0] - A[0]) + (B[1] - A[1]) * (B[1] - A[1]) + (B[2] - A[2]) * (B[2] - A[2]));
        A[1] += top_of(key.first) + 0.15f; B[1] += top_of(key.second) + 0.15f;
        const float grow = std::min(1.f, age / 0.22f); rise = std::min(6.f, 0.6f + 0.17f * dist); bow = std::min(4.f, 0.11f * dist); reach = 1.f - (1.f - grow) * (1.f - grow);   // it shoots over to the target
        const float near_a = std::clamp((dist - 1.5f) / 2.5f, 0.25f, 1.f);   // (two who stand together: only a hint)
        alpha = near_a * static_cast<float>(1.0 - std::max(0.0, tnow - s.seen - 0.05) / kLineFade);
        // to the side too, his left as he looks at the target: a line straight ahead is an arc and not a pole
        const float hl = std::max(0.5f, std::hypot(B[0] - A[0], B[2] - A[2])); sx = (B[2] - A[2]) / hl; sz = -(B[0] - A[0]) / hl;
        return alpha > 0.01f;
    }
    std::array<float, 3> at(float t) const { const float arc = 4.f * t * (1.f - t); return {A[0] + (B[0] - A[0]) * t + sx * bow * arc, A[1] + (B[1] - A[1]) * t + rise * arc, A[2] + (B[2] - A[2]) * t + sz * bow * arc}; }
    static float body(float t) { return std::min(1.f, (1.f - t) / 0.12f + 0.12f) * (0.35f + 0.65f * t); }   // thin at him, thicker on its way to you, a point at the end
    static float light(float t) { const float flow = std::fmod(static_cast<float>(g_anim_t) * 0.75f, 1.5f), d = (t - flow) / 0.10f; return std::min(1.f, t / 0.06f) * (0.72f + 0.28f * std::exp(-d * d)); }   // a light that runs to the target
};
struct LineTone { LayerColor glow, core, hot; };
LineTone line_tone(const LineState& s, float alpha, float age) {
    const LayerColor base = mix({70, 214, 226, 1.f}, {255, 58, 52, 1.f}, s.red), hot = mix({206, 252, 255, 1.f}, {255, 214, 196, 1.f}, s.red);
    const float flash = age < 0.4f ? 1.f - age / 0.4f : 0.f, g = alpha * (0.30f + 0.12f * s.red + 0.25f * flash);
    return {{base.r, base.g, base.b, g}, {base.r, base.g, base.b, alpha * 0.92f}, {hot.r, hot.g, hot.b, alpha * 0.9f}};
}
void lines_track() { for (const auto& kv : g_lines) { track_pos(kv.first.first); track_pos(kv.first.second); } }
// A line as it is handed to the renderer, which draws it again for every picture between the game frames.
struct LineSnap { GeLayerMark a, b; float age, alpha, red, flow; };
void lines_build(const std::vector<LineSnap>& lines, const float V[12], const float P[16], float t, float rate, std::vector<Pt>& glow, std::vector<Pt>& core) {   // render thread too: only its arguments
    const float dt = (t - 1.f) / 30.f;
    for (const LineSnap& s : lines) {
        float A[3], B[3]; for (int i = 0; i < 3; i++) { A[i] = s.a.still ? s.a.cur[i] : s.a.prev[i] + (s.a.cur[i] - s.a.prev[i]) * t; B[i] = s.b.still ? s.b.cur[i] : s.b.prev[i] + (s.b.cur[i] - s.b.prev[i]) * t; }
        const float age = std::max(0.f, s.age + dt);
        const float dist = std::sqrt((B[0] - A[0]) * (B[0] - A[0]) + (B[1] - A[1]) * (B[1] - A[1]) + (B[2] - A[2]) * (B[2] - A[2]));
        const float rise = std::min(6.f, 0.6f + 0.17f * dist), bow = std::min(4.f, 0.11f * dist), grow = std::min(1.f, age / 0.22f), reach = 1.f - (1.f - grow) * (1.f - grow);   // it shoots over to the target
        const float alpha = s.alpha * std::clamp((dist - 1.5f) / 2.5f, 0.25f, 1.f);   // (two who stand together: only a hint)
        if (alpha <= 0.01f) continue;
        // to the side too, his left as he looks at the target: a line straight ahead is an arc and not a pole
        const float hl = std::max(0.5f, std::hypot(B[0] - A[0], B[2] - A[2])), sx = (B[2] - A[2]) / hl, sz = -(B[0] - A[0]) / hl;
        constexpr int N = 44; std::vector<Knot> k; k.reserve(N + 1);
        float pc[4] = {}; bool have = false; const float flow = std::fmod(s.flow + dt * rate * 0.75f + 1.5f, 1.5f);   // a light that runs to the target
        const auto knot = [&](const float c[4], float t) {
            float x, y; ge_draw_clip_place(c, x, y);
            const float body = std::min(1.f, (1.f - t) / 0.12f + 0.12f) * (0.35f + 0.65f * t);   // thin at him, thicker on its way to you, a point at the end
            const float w = std::clamp(0.105f * P[5] * 136.f / c[3], 0.55f, 2.6f) * body, d = (t - flow) / 0.10f;
            k.push_back({x, y, w, std::min(1.f, t / 0.06f) * (0.72f + 0.28f * std::exp(-d * d))}); };
        const auto flush = [&] {
            if (k.size() < 2) { k.clear(); return; }
            const LayerColor base = mix({70, 214, 226, 1.f}, {255, 58, 52, 1.f}, s.red), hot = mix({206, 252, 255, 1.f}, {255, 214, 196, 1.f}, s.red);
            const float flash = age < 0.4f ? 1.f - age / 0.4f : 0.f, g = alpha * (0.30f + 0.12f * s.red + 0.25f * flash);
            ribbon(glow, k, 1.f, 3.4f + 1.4f * s.red, {base.r, base.g, base.b, g}); ribbon(core, k, 1.f, 0.55f, {base.r, base.g, base.b, alpha * 0.92f}); ribbon(core, k, 0.35f, 0.40f, {hot.r, hot.g, hot.b, alpha * 0.9f});
        };
        for (int i = 0; i <= N; i++) {
            const float t = reach * static_cast<float>(i) / N;
            const float arc = 4.f * t * (1.f - t), w[3] = {A[0] + (B[0] - A[0]) * t + sx * bow * arc, A[1] + (B[1] - A[1]) * t + rise * arc, A[2] + (B[2] - A[2]) * t + sz * bow * arc};
            float v[3], c[4]; for (int j = 0; j < 3; j++) v[j] = w[0] * V[j] + w[1] * V[3 + j] + w[2] * V[6 + j] + V[9 + j];
            for (int j = 0; j < 4; j++) c[j] = P[j] * v[0] + P[4 + j] * v[1] + P[8 + j] * v[2] + P[12 + j];
            constexpr float W = 0.25f;   // (behind the camera: cut there, so the line leaves the picture where it really does)
            if (have && (pc[3] > W) != (c[3] > W)) { const float q = (W - pc[3]) / (c[3] - pc[3]); float m[4]; for (int j = 0; j < 4; j++) m[j] = pc[j] + (c[j] - pc[j]) * q; m[3] = W; knot(m, t); if (c[3] <= W) { flush(); k.clear(); } }
            if (c[3] > W) knot(c, t);
            std::copy(c, c + 4, pc); have = true;
        }
        flush();
    }
}
void lines_draw(double tnow) {
    lines_step(tnow);
    if (g_lines.empty()) return;
    const bool live = marks_on(); std::vector<LineSnap> snaps;
    for (const auto& [key, s] : g_lines) {
        LineSnap l; const float ta = top_of(key.first) + 0.15f, tb = top_of(key.second) + 0.15f;
        if (live) { if (!tagteam_hud_mark(key.first, ta, l.a) || !tagteam_hud_mark(key.second, tb, l.b)) continue; }
        else { if (!world_pos(key.first, l.a.cur) || !world_pos(key.second, l.b.cur)) continue; l.a.cur[1] += ta; l.b.cur[1] += tb; }
        l.age = static_cast<float>(tnow - s.born); l.alpha = static_cast<float>(1.0 - std::max(0.0, tnow - s.seen - 0.05) / kLineFade); l.red = s.red; l.flow = std::fmod(static_cast<float>(g_anim_t) * 0.75f, 1.5f);
        snaps.push_back(l);
    }
    if (snaps.empty()) return;
    static std::atomic<size_t> tris{0};
    if (live) g_layer.live([snaps, rate = g_anim_rate](const float V[12], const float P[16], float t, std::vector<GeLayerVertex>& out) {
        std::vector<Pt> glow, core; lines_build(snaps, V, P, t, rate, glow, core); tris = (glow.size() + core.size()) / 3;
        const auto b = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.f, 255.f) + 0.5f); };
        out.reserve(out.size() + glow.size() + core.size());
        for (const std::vector<Pt>* v : {&glow, &core}) for (const Pt& p : *v) out.push_back({p.x, p.y, {b(p.c.r), b(p.c.g), b(p.c.b), b(p.c.a * 255.f)}});
    });
    else {
        float V[12], P[16]; if (!ge_draw_last_view_proj(V, P)) return;
        dissidia_camera_split_matrix(V);
        std::vector<Pt> glow, core; lines_build(snaps, V, P, 1.f, g_anim_rate, glow, core); tris = (glow.size() + core.size()) / 3;
        g_layer.mesh(glow); g_layer.mesh(core);
    }
    static const bool lg = ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") != nullptr; static double said = 0.0;
    if (lg && tnow - said > 5.0) { said = tnow; std::fprintf(stderr, "[LINES] %zu target lines, %zu triangles\n", g_lines.size(), tris.load()); }
}
// ---- the mini map (Dissidia NT): the camera looks up, you in the middle, the walls at your height, everybody's number and who is locked on to whom ----
bool minimap_draw(double tnow, bool vr_parts) {   // drawn? A headset: in the free middle of the sides' half of the layer (tagteam_vr_pieces)
    const TagHudLockInd& li = g_lockind;
    float V[12], P[16], me[3];
    struct Kept { int side = 1; float cy_s = 0.f, rx = 1.f, rz = 0.f, cut_y = 1e9f; }; static Kept kept[4]; Kept& own = kept[hud_view()];   // (split screen: every view has its own map)
    int& side = own.side; float& cy_s = own.cy_s; if (li.map.empty() || g_intro_running) side = 1, cy_s = 0.f;   // (a new fight chooses again)
    if (li.map.empty() || !li.me || g_intro_running || g_hide_panels || !world_pos(li.me, me) || !ge_draw_last_view_proj(V, P)) return false;
    static const bool lg = ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") != nullptr; static double said = 0.0; constexpr float R = 35.f, kMetres = 26.f, k = R / kMetres;   // units, metres to the rim
    // On the right between the reserve rows and the fighter panels; with no room there (a free-for-all of four or more) on the left. It stays there for the fight: KOs change the rows.
    static const bool side_old = ENV_ONCE("PSPRECOMP_TAGTEAM_MINIMAP_SIDE_OLD") != nullptr;
    int rows[2] = {0, 0}, panels[2] = {0, 0}; for (const TagHudReserve& r : g_reserves) rows[r.side != 0] += !r.names.empty() || r.cd > 0.f ? 1 : 0; for (const TagHudFighter& f : g_fighters) panels[f.side != 0]++;
    const auto at_y = [&](int s) { return rows[s] ? 64.f + 22.f * static_cast<float>(std::min(rows[s], side_old ? 2 : kResRows)) + (s ? 0.f : 10.f) - tall_lift() : 63.f - tall_lift(); };   // (left: room for the countdown under your row)
    const auto free_y = [&](int s) { return panels[s] ? 152.f - 20.4f * static_cast<float>(std::min(panels[s], 5) - 1) - tall_lift() : 173.f; };   // where the panels start (tagteam_layer_frame)
    const auto room = [&](int s) { return free_y(s) - at_y(s) - R; };
    if (side && !side_old && room(1) < 0.f && room(0) > room(1)) side = 0, cy_s = 0.f;
    const float want = at_y(side); if (cy_s == 0.f || std::fabs(cy_s - want) > 60.f) cy_s = want;
    cy_s = std::fabs(cy_s - want) < 0.5f ? want : cy_s + std::clamp(want - cy_s, -1.5f, 1.5f);   // (under the reserve rows)
    if (lg && !vr_parts) { static float w0 = 0.f, f0 = 0.f; static int s0 = -1; const float f = free_y(side); if (w0 != want || f0 != f || s0 != side) { w0 = want; f0 = f; s0 = side; std::fprintf(stderr, "[MINIMAP] on the %s, down to %.0f, the panels start at %.0f\n", side ? "right" : "left", want + R, f); } }
    g_layer.set_shift(vr_parts ? 480.f : g_pic_shift + spread_dx(side)); struct Back { ~Back() { g_layer.set_shift(g_pic_shift); } } back_;
    const float cx = vr_parts ? 240.f : side ? 480.f - 9.f - R : 9.f + R, cy = vr_parts ? 131.f : cy_s;
    float &rx = own.rx, &rz = own.rz; { const float l = std::hypot(V[0], V[6]); if (l > 0.2f) { rx = V[0] / l; rz = V[6] / l; } }   // the camera's right, flat on the ground
    if (const float a = psp_vr::headset() ? psp_vr::stick_turn() : 0.f; a != 0.f) { const float c = std::cos(a), n = std::sin(a), x = rx; rx = x * c - rz * n; rz = rz * c + x * n; }   // where the player looks
    const auto map = [&](float x, float z) { const float dx = x - me[0], dz = z - me[2]; return std::array<float, 2>{(dx * rx + dz * rz) * k, (dx * -rz + dz * rx) * k}; };   // right, down (the camera looks along (rz, -rx))
    // the disc, rings and the view cone never change: one sprite
    float ax = 0.f, ay = 0.f; g_layer.anchor(cx, cy, R + 8.f, &ax, &ay);
    const float ox = cx - ax, oy = cy - ay, s = g_layer.S();
    g_layer.note(0x4D41504Bu);
    g_layer.band(ox - R - 7.f, oy - R - 7.f, ox + R + 7.f, oy + R + 7.f, [&](float x, float y) {
        const float dx = x - ox, dy = y - oy, d = std::hypot(dx, dy); LayerColor c{0, 0, 0, 0};
        const auto over = [&](float r, float g, float b, float a) { const float oa = a + c.a * (1.f - a); if (oa <= 0.f) return; c = {(r * a + c.r * c.a * (1.f - a)) / oa, (g * a + c.g * c.a * (1.f - a)) / oa, (b * a + c.b * c.a * (1.f - a)) / oa, oa}; };
        const auto line = [&](float dd, float w) { return std::clamp((w * 0.5f - std::fabs(dd)) * s + 0.5f, 0.f, 1.f); };
        over(8, 9, 20, 0.62f * std::clamp((R - d) * s + 0.5f, 0.f, 1.f) * (0.72f + 0.28f * d / R));
        const float ang = std::atan2(dx, -dy);   // 0 = up
        if (d < R * 0.62f) over(206, 214, 240, 0.30f * std::clamp((0.44f - std::fabs(ang)) * d * s * 0.7f, 0.f, 1.f) * (1.f - d / (R * 0.62f)) * 1.3f);
        for (int i = 1; i <= 3; i++) over(196, 206, 236, 0.20f * line(d - R * static_cast<float>(i) / 4.f, 0.45f));
        over(214, 222, 246, 0.42f * line(d - R, 0.5f));
        // the crest over the rim: a blade that thins out to both sides, with a diamond
        const float t = std::fabs(ang) / 1.02f; if (t < 1.f) over(226, 232, 250, 0.95f * line(d - R - 2.8f - 1.4f * t * t, 0.45f + 1.9f * (1.f - t) * (1.f - t)));
        const float dm = std::fabs(dx) * 1.5f + std::fabs(dy + R + 3.6f); over(240, 244, 255, 0.95f * std::clamp((2.7f - dm) * s * 0.6f + 0.5f, 0.f, 1.f) * std::clamp((dm - 1.0f) * s * 0.6f + 0.5f, 0.35f, 1.f));
        return c;
    });
    g_layer.anchor_end();
    std::vector<Pt> v;
    const auto seg = [&](float x0, float y0, float x1, float y1, float w, LayerColor a, LayerColor b) {   // a thin line with soft sides
        const float l = std::hypot(x1 - x0, y1 - y0); if (l < 0.05f) return; const float nx = -(y1 - y0) / l, ny = (x1 - x0) / l; const LayerColor a0{a.r, a.g, a.b, 0.f}, b0{b.r, b.g, b.b, 0.f}; const float o = w + 0.35f;
        quad(v, {x0 - nx * o, y0 - ny * o, a0}, {x0, y0, a}, {x1 - nx * o, y1 - ny * o, b0}, {x1, y1, b}); quad(v, {x0, y0, a}, {x0 + nx * o, y0 + ny * o, a0}, {x1, y1, b}, {x1 + nx * o, y1 + ny * o, b0}); };
    // the walls, cut at the height of your chest; the height follows in steps, so a jump does not redraw them
    float& cut_y = own.cut_y; if (std::fabs(me[1] + 1.2f - cut_y) > 1.6f) cut_y = std::round((me[1] + 1.2f) * 2.f) * 0.5f;
    if (const auto walls = ge_draw_stage_outline(cut_y, nullptr, hud_view())) {
        const LayerColor wc{172, 162, 246, 0.85f}; int n = 0;
        for (size_t i = 0; i + 3 < walls->size() && n < 700; i += 4) {
            const auto a = map((*walls)[i], (*walls)[i + 1]), b = map((*walls)[i + 2], (*walls)[i + 3]);
            const float dx = b[0] - a[0], dy = b[1] - a[1], qa = dx * dx + dy * dy, qb = a[0] * dx + a[1] * dy, rr = R - 0.8f, qc = a[0] * a[0] + a[1] * a[1] - rr * rr, D = qb * qb - qa * qc;   // the part inside the disc
            if (qa < 1e-6f || D <= 0.f) continue;
            const float t0 = std::max(0.f, (-qb - std::sqrt(D)) / qa), t1 = std::min(1.f, (-qb + std::sqrt(D)) / qa); if (t0 >= t1) continue;
            seg(cx + a[0] + dx * t0, cy + a[1] + dy * t0, cx + a[0] + dx * t1, cy + a[1] + dy * t1, 0.36f, wc, wc); n++;
        }
        if (lg && tnow - said > 5.0) { said = tnow; std::fprintf(stderr, "[MINIMAP] you at %.1f %.1f %.1f, %zu fighters, %zu wall pieces, %d on the map\n", me[0], me[1], me[2], li.map.size(), walls->size() / 4, n); }
    }
    g_layer.mesh(v); v.clear();
    std::map<uint32_t, std::array<float, 2>> at;
    for (const TagHudMapDot& d : li.map) {
        float p[3]; if (d.actor == li.me) { at[d.actor] = {cx, cy}; continue; } if (!world_pos(d.actor, p)) continue;
        auto q = map(p[0], p[2]); const float l = std::hypot(q[0], q[1]), lim = R - 1.f; if (l > lim) { q[0] *= lim / l; q[1] *= lim / l; }   // further away: on the rim
        at[d.actor] = {cx + q[0], cy + q[1]};
    }
    for (const TagHudLink& l : li.links) {
        const auto a = at.find(l.from), b = at.find(l.to); if (a == at.end() || b == at.end()) continue;
        const LayerColor c = l.attack ? LayerColor{255, 72, 62, 1.f} : LayerColor{104, 226, 236, 0.85f};
        seg(a->second[0], a->second[1], b->second[0], b->second[1], 0.42f, c, {c.r, c.g, c.b, c.a * 0.35f});
    }
    if (const auto t = at.find(li.target); li.target && t != at.end()) for (int i = 0; i < 24; i++) {   // the ring of your target: three arcs, turning slowly
        const float w = static_cast<float>(g_anim_t) * 0.7f; if (i % 8 >= 6) continue;
        const auto on = [&](int j) { const float a = w + static_cast<float>(j) * 6.2831853f / 24.f; return std::array<float, 2>{t->second[0] + 5.4f * std::cos(a), t->second[1] + 5.4f * std::sin(a)}; };
        const auto a = on(i), b = on(i + 1); const LayerColor c{96, 236, 214, 0.95f}; seg(a[0], a[1], b[0], b[1], 0.45f, c, c); }
    g_layer.mesh(v);
    for (int pass = 0; pass < 2; pass++) for (const TagHudMapDot& d : li.map) if ((d.actor == li.me) == (pass == 1)) {   // you last, on top
        const auto q = at.find(d.actor); if (q == at.end()) continue;
        float dx = 0.f, dy = 0.f; g_layer.anchor(q->second[0], q->second[1], 7.f, &dx, &dy);
        hud_badge(q->second[0] - dx, q->second[1] - dy, d.actor == li.me ? 3.9f : 3.5f, d.num, d.icon, 1.f, d.side == 0, d.side == 0 ? LayerColor{120, 172, 255, 1.f} : LayerColor{255, 120, 128, 1.f}, d.icon ? 0.6f : 0.2f);
        g_layer.anchor_end();
    }
    v.clear();
    // the EX cores that are out: a blue diamond with a soft pulse (further away: on the rim), over the numbers: a fighter at the core must not hide it
    float cores[4][3]; const int nc = dissidia_ex_cores(cores, 4);
    for (int i = 0; i < nc; i++) {
        auto q = map(cores[i][0], cores[i][2]); const float l = std::hypot(q[0], q[1]), lim = R - 1.f; if (!std::isfinite(l)) continue; if (l > lim) { q[0] *= lim / l; q[1] *= lim / l; }
        const float x = cx + q[0], y = cy + q[1], pulse = 0.5f + 0.5f * std::sin(static_cast<float>(g_anim_t) * 4.f);
        const auto gem = [&](float r, LayerColor top, LayerColor mid, LayerColor low) { const Pt t{x, y - r * 1.3f, top}, le{x - r, y, mid}, ri{x + r, y, mid}, b{x, y + r * 1.3f, low}; for (const Pt* p : {&t, &le, &ri, &le, &ri, &b}) v.push_back(*p); };
        for (int k = 0; k < 16; k++) { const float r = 5.6f + 1.4f * pulse, a0 = static_cast<float>(k) * 0.3926991f, a1 = a0 + 0.3926991f; const LayerColor in{90, 150, 255, 0.34f + 0.22f * pulse}, out{90, 150, 255, 0.f};
            v.push_back({x, y, in}); v.push_back({x + r * std::cos(a0), y + r * std::sin(a0), out}); v.push_back({x + r * std::cos(a1), y + r * std::sin(a1), out}); }
        gem(3.3f, {10, 14, 44, 0.95f}, {10, 14, 44, 0.95f}, {10, 14, 44, 0.95f}); gem(2.6f, {236, 246, 255, 1.f}, {112, 176, 255, 1.f}, {44, 84, 232, 1.f});
    }
    if (lg) { static int last = 0; if (nc != last) { last = nc; std::fprintf(stderr, "[MINIMAP] %d EX cores on the map\n", nc); } }
    g_layer.mesh(v);
    return true;
}
// ---- lock-on indicator from before: who has the player as their target ----
bool world_pos(uint32_t actor, float p[3]) {
    if (!g_hud_ram || !actor) return false;
    if (!tagteam_hud_pos(actor, p)) return false;
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) && std::fabs(p[0]) < 1000.f && std::fabs(p[2]) < 1000.f;
}
// An eye (almond with an iris) in the game's red-orange: cx, cy = centre, w = width. a = opacity, pulse 0..1 brightens the iris, flash 0..1 a bloom behind.
void eye_icon(float cx, float cy, float w, float a, float pulse, float flash) {
    const float h = w * 0.52f, hw = w * 0.5f, hh = h * 0.5f;
    if (flash > 0.01f) g_layer.glow(cx, cy, w * (0.7f + 1.1f * (1.f - flash)), LayerColor{255, 150, 90, 0.75f * flash * a});
    // dark plate (a slightly larger almond) so the eye reads on any stage
    g_layer.band(cx - hw - 1.5f, cy - hh - 1.5f, cx + hw + 1.5f, cy + hh + 1.5f, [&](float x, float y) {
        const float u = (x - cx) / (hw + 1.2f), cov = (1.f - u * u) * (hh + 1.2f) - std::fabs(y - cy);
        if (std::fabs(u) >= 1.f || cov <= 0.f) return LayerColor{0, 0, 0, 0};
        return LayerColor{14, 10, 24, 0.78f * a * std::min(1.f, cov * 1.5f)};
    });
    g_layer.band(cx - hw, cy - hh, cx + hw, cy + hh, [&](float x, float y) {
        const float u = (x - cx) / hw, dy = y - cy, edge = (1.f - u * u) * hh - std::fabs(dy);
        if (std::fabs(u) >= 1.f || edge <= 0.f) return LayerColor{0, 0, 0, 0};
        const float ca = std::min(1.f, edge * 1.6f) * a;
        const float r = std::sqrt((x - cx) * (x - cx) + dy * dy);
        const float ir = hh * 0.95f, pr = hh * 0.42f;
        if (r < pr) return LayerColor{20, 6, 10, ca};                                       // pupil
        if (r < ir) return LayerColor{255.f, 80.f + 60.f * pulse, 40.f + 30.f * pulse, ca};   // iris: red-orange
        return LayerColor{250, 232, 218, ca};                                                // white of the eye
    });
}
float lock_age(uint32_t a, double tnow) { auto it = g_lock_new.find(a); return it == g_lock_new.end() ? 99.f : static_cast<float>(tnow - it->second); }
// The chevron over the player, its point at (cx, tipy): a V pointing down at him, "xN" beside it with more than one enemy locked on
void chevron(float cx, float tipy, float pulse, size_t enemies) {
    const float wd = 10.f, ht = 8.f, th = 4.8f, a = 0.95f;   // (its centre is the lowest)
    g_layer.band(cx - wd - 1.5f, tipy - ht - 1.5f, cx + wd + 1.5f, tipy + th + 1.5f, [&](float x, float y) {   // dark outline of the chevron
        const float yt = tipy - std::fabs(x - cx) * (ht / wd);
        return (std::fabs(x - cx) <= wd + 1.4f && y >= yt - 1.4f && y <= yt + th + 1.4f) ? LayerColor{14, 10, 24, 0.75f * a} : LayerColor{0, 0, 0, 0};
    });
    g_layer.band(cx - wd, tipy - ht, cx + wd, tipy + th, [&](float x, float y) {
        const float yt = tipy - std::fabs(x - cx) * (ht / wd);
        if (std::fabs(x - cx) > wd || y < yt || y > yt + th) return LayerColor{0, 0, 0, 0};
        const float t = (y - yt) / th;
        return LayerColor{255.f, 90.f + 60.f * pulse - 30.f * t, 45.f + 30.f * pulse, a};
    });
    if (enemies > 1) shadow_text("x" + std::to_string(enemies), true, 9.f, cx + wd + 4.f, tipy - 3.f, LayerColor{255, 214, 150, 1.f});
}
void cross(float x, float y) { const auto green = [](float, float) { return LayerColor{80, 255, 80, 1.f}; }; g_layer.band(x - 4.f, y - 0.5f, x + 4.f, y + 0.5f, green); g_layer.band(x - 0.5f, y - 4.f, x + 0.5f, y + 4.f, green); }
void lockind_draw(double tnow) {
    const TagHudLockInd& li = g_lockind;
    if (li.by.empty() || !li.me) return;
    const double anim = smooth_old() ? tnow : static_cast<double>(g_anim_t);   // pulse and bob: the clock that follows the game's slow motion
    // the pulse in 12 steps, the bob in 0.25-unit steps, the eye and the chevron drawn relative to their anchors
    // (MenuLayer::anchor): a continuous pulse / bob / move made new GPU sprites every frame.
    static const bool steps_old = ENV_HOT("PSPRECOMP_LOCKIND_STEPS_OLD") != nullptr;
    const bool marks = marks_on(), dbg = ENV_ONCE("PSPRECOMP_TAGTEAM_LOCKIND_DBG") != nullptr;
    float pulse0 = 0.5f + 0.5f * static_cast<float>(std::sin(anim * 6.0)), pulse = steps_old ? pulse0 : std::round(pulse0 * 11.f) / 11.f;
    if (marks) pulse = std::round(pulse * 16.f) / 16.f;   // (so that the same sprites come back)
    static const float up[4] = {7.f, marks ? 30.f : 7.f, 30.f, 23.f};   // the eye above: nothing / the HP bar + BRV (without marks: its own place, below) / the mini panel / the PPSSPP panel
    const float dy = up[std::clamp(li.oh_style, 0, 3)];
    // -- on each enemy that is locked on: an eye over its head (above the overhead bar when there is one); off to the side of the screen: at the edge
    for (uint32_t a : li.by) {
        const float age = lock_age(a, tnow), fl = age < 0.6f ? 1.f - age / 0.6f : 0.f;
        const float pop = age < 0.18f ? 1.35f - 0.35f * (age / 0.18f) : 1.f;
        if (marks) {
            GeLayerMark m; m.over = g_marks_over;
            if (dbg && tagteam_hud_mark(a, 0.9f, m)) { g_layer.begin_mark(m, kMarkX, kMarkY); cross(kMarkX, kMarkY); g_layer.end_mark(); }
            if (!tagteam_hud_mark(a, top_of(a), m)) continue;
            m.lift = -dy; m.keep[0] = m.keep[2] = 12.f; m.keep[1] = 30.f; m.keep[3] = 20.f; m.show[0] = m.show[2] = 12.f; m.show[3] = 20.f;
            for (const bool edge : {false, true}) {   // which of the two is shown depends on the picture
                m.outside = edge; g_layer.begin_mark(m, kMarkX, kMarkY); eye_icon(kMarkX, kMarkY, (edge ? 12.f : 14.f) * pop, edge ? 0.8f : 0.95f, pulse, fl); g_layer.end_mark();
            }
            continue;
        }
        float pos[3]; if (!world_pos(a, pos)) continue;
        const float head[3] = {pos[0], pos[1] + top_of(a), pos[2]};
        float x, y; if (!tagteam_fx_project(head, x, y)) continue;
        float ex = x, ey = y - dy; bool edge = false, on_bar = false; const float lo = 12.f - g_pic_shift, hi = 468.f + g_pic_shift;
        if (li.oh_style == 1) for (const TagHudOverhead& o : g_overhead) if (o.actor == a) { float bx, bb; if (overhead_place(a, pos, o.target, &bx, &bb)) { ex = bx; ey = bb - (o.target ? 30.5f : 25.5f); on_bar = true;   // (over the bar and its Bravery)
            for (const TagHudOverhead& q : g_overhead) { float qp[3], qx, qb; if (q.actor != a && world_pos(q.actor, qp) && overhead_place(q.actor, qp, q.target, &qx, &qb) && std::fabs(qx - ex) < 42.f && ey > qb - 32.f && ey < qb + 7.f) { ex = bx + (o.target ? 41.f : 34.f); ey = bb - 8.f; break; } } } }   // (it would cover another fighter's bar: at the end of its own)
        if (ex < lo) { ex = lo; edge = true; } else if (ex > hi) { ex = hi; edge = true; }
        if (ey < 30.f && !on_bar) ey = 30.f;
        if (ey > 252.f) { ey = 252.f; edge = true; }
        if (dbg) {   // test aid: a small green cross where the enemy's body centre (0.9 m up) projects: the retail lock-on ring should be centred on it
            const float bc[3] = {pos[0], pos[1] + 0.9f, pos[2]}; float bx, by; if (tagteam_fx_project(bc, bx, by)) cross(bx, by);
        }
        float adx = 0.f, ady = 0.f; if (!steps_old) g_layer.anchor(ex, ey, 24.f, &adx, &ady, 9.f);
        eye_icon(ex - adx, ey - ady, (edge ? 12.f : 14.f) * pop, edge ? 0.8f : 0.95f, pulse, fl);
        g_layer.anchor_end();
    }
    // -- on the player: a pulsing red-orange chevron over its head, "xN" with more than one
    const float bob = 1.5f * static_cast<float>(std::sin(anim * 5.0));
    if (marks) {
        static float last_bob = 0.f; static uint32_t last_gen = 0;
        GeLayerMark m; if (!tagteam_hud_mark(li.me, top_of(li.me) + 0.3f, m)) return;
        m.over = g_marks_over; m.lift = bob; m.rise = last_gen + 1 == g_view_gen ? bob - last_bob : 0.f; for (float& v : m.show) v = -20.f;
        last_bob = bob; last_gen = g_view_gen;
        g_layer.begin_mark(m, kMarkX, kMarkY); chevron(kMarkX, kMarkY, pulse, li.by.size()); g_layer.end_mark();
        return;
    }
    float me[3]; if (!world_pos(li.me, me)) return;
    const float head[3] = {me[0], me[1] + top_of(li.me) + 0.3f, me[2]};
    float hx, hy;
    if (tagteam_fx_project(head, hx, hy) && hx > -20.f - g_pic_shift && hx < 500.f + g_pic_shift && hy > -20.f && hy < 292.f) chevron(hx, hy + bob, pulse, li.by.size());
}
}  // namespace

// ---- VR: the same markers as shapes in the world (psp_vr::WorldMark), in HUD pixels from the top of the head, y up ----
namespace {
using Mesh = std::vector<psp_vr::MarkVertex>;
constexpr float kPxAngle = 0.0034f, kPxMetres = 0.012f;   // a pixel of the game's 272 rows with its 50 degree lens; not smaller than this close by
void tri(Mesh& m, float ax, float ay, LayerColor a, float bx, float by, LayerColor b, float cx, float cy, LayerColor c) {
    const auto v = [&](float x, float y, const LayerColor& k) {
        const auto u = [](float f) { return static_cast<uint32_t>(std::clamp(f, 0.f, 255.f)); };
        m.push_back({x, y, 0.f, u(k.r) | u(k.g) << 8 | u(k.b) << 16 | u(k.a * 255.f) << 24});
    };
    v(ax, ay, a); v(bx, by, b); v(cx, cy, c);
}
void box(Mesh& m, float x0, float y0, float x1, float y1, LayerColor low, LayerColor top) { tri(m, x0, y0, low, x1, y0, low, x1, y1, top); tri(m, x0, y0, low, x1, y1, top, x0, y1, top); }
void disc(Mesh& m, float x, float y, float r, LayerColor mid, LayerColor rim) {
    constexpr int n = 20;
    for (int i = 0; i < n; i++) { const float a = 6.2831853f * i / n, b = 6.2831853f * (i + 1) / n; tri(m, x, y, mid, x + r * std::cos(a), y + r * std::sin(a), rim, x + r * std::cos(b), y + r * std::sin(b), rim); }
}
void almond(Mesh& m, float y, float hw, float hh, LayerColor c) {
    constexpr int n = 14;
    for (int i = 0; i < n; i++) {
        const float a = 2.f * i / n - 1.f, b = 2.f * (i + 1) / n - 1.f, ha = hh * (1.f - a * a), hb = hh * (1.f - b * b);
        tri(m, a * hw, y - ha, c, b * hw, y - hb, c, b * hw, y + hb, c); tri(m, a * hw, y - ha, c, b * hw, y + hb, c, a * hw, y + ha, c);
    }
}
void mark_at(std::vector<psp_vr::WorldMark>& out, const float pos[3], float up, Mesh&& m, bool keep = false) {
    out.push_back({{pos[0], pos[1] + up, pos[2]}, 0, kPxMetres, kPxAngle, 1.f, std::move(m), false, keep});
}
// Text as shapes: every letter's triangles once.
struct Letter { Mesh mesh; float wide = 0.f; };
const Letter& letter(uint32_t c) {
    static std::map<uint32_t, Letter> all; const auto [it, fresh] = all.try_emplace(c);
    if (fresh) { std::vector<std::vector<std::pair<float, float>>> l; it->second.wide = dissidia::font_outline(c, &l); psp_vr::mark_shape(std::move(l), 0.008f, it->second.mesh); }
    return it->second;
}
std::vector<uint32_t> letters(const std::string& s) {   // of UTF-8
    std::vector<uint32_t> r;
    for (const char ch : s) { const uint32_t c = static_cast<unsigned char>(ch); if ((c & 0xC0u) != 0x80u) r.push_back(c < 0x80u ? c : c & (c < 0xE0u ? 0x1Fu : c < 0xF0u ? 0x0Fu : 0x07u)); else if (!r.empty()) r.back() = r.back() << 6 | (c & 0x3Fu); }
    return r;
}
float width_of(const std::vector<uint32_t>& t) { float w = 0.f; for (const uint32_t c : t) w += letter(c).wide; return w; }
void name_mark(Mesh& m, const std::string& name, float x, float y, float em, float room, LayerColor c) {   // from x, on the line y; too long: smaller, then cut
    std::vector<uint32_t> t = letters(name);
    if (const float w = width_of(t) * em; w > room) em *= std::max(0.78f, room / w);
    if (width_of(t) * em > room) { while (!t.empty() && (width_of(t) + 3.f * letter('.').wide) * em > room) t.pop_back(); t.insert(t.end(), 3, '.'); }
    const uint32_t rgba = static_cast<uint32_t>(c.r) | static_cast<uint32_t>(c.g) << 8 | static_cast<uint32_t>(c.b) << 16 | static_cast<uint32_t>(c.a * 255.f) << 24;
    for (const uint32_t ch : t) { const Letter& l = letter(ch); for (const psp_vr::MarkVertex& v : l.mesh) m.push_back({x + v.x * em, y + v.y * em, 0.f, rgba}); x += l.wide * em; }
}
void bar_mark(const TagHudOverhead& o, std::vector<psp_vr::WorldMark>& out) {   // overhead_hp's look, whichever style is chosen: the others are panels of the flat picture
    float pos[3]; if (!world_pos(o.actor, pos)) return;
    const auto own = [&](LayerColor c) { return side_color(o.ally, c); };
    const float k = o.target ? 1.15f : 0.95f, a = o.target ? 1.f : 0.85f, w = 44.f * k, r = 5.4f * k, x0 = -w * 0.5f, x1 = w * 0.5f, y = 8.f * k, th = 0.95f * k, bx = x0 + r, lx = bx + r, lw = x1 - lx;
    const float frac = std::clamp(static_cast<float>(o.hp) / static_cast<float>(std::max(1, o.hp_max)), 0.f, 1.f), trail = overhead_trail(o.actor, frac);
    Mesh m; const auto flat = [&](float u0, float u1, float h, LayerColor c) { if (u1 > u0) box(m, u0, y - h, u1, y + h, c, c); };
    box(m, bx, y - 8.f * k, x1 + 1.f, y, LayerColor{10, 6, 18, 0.f}, LayerColor{10, 6, 18, 0.55f * a});   // a shade under the name
    flat(bx, x1 + 0.4f, 0.8f * k, LayerColor{10, 4, 12, 0.7f * a}); flat(lx, x1, 0.35f * k, own(LayerColor{170, 48, 62, a})); flat(x1 - 0.7f, x1, th, own(LayerColor{226, 70, 84, a}));
    if (trail > frac) flat(lx, lx + lw * trail, th, own(LayerColor{255, 232, 222, a}));
    if (frac > 0.f) {
        const float fx = lx + lw * std::max(frac, 0.03f), gh = 2.6f * k; const LayerColor g0 = own(LayerColor{255, 40, 64, 0.f}), g1 = own(LayerColor{255, 40, 64, 0.35f * a});
        box(m, lx, y, fx, y + gh, g1, g0); box(m, lx, y - gh, fx, y, g0, g1);
        box(m, lx, y - th, fx, y + th, own(LayerColor{219, 30, 50, a}), own(LayerColor{255, 104, 116, a})); flat(fx - 0.8f, fx, th, own(LayerColor{255, 214, 210, a}));
    }
    // shortcut: always the number, not the friend card icon (a picture, these are shapes); a small textured mark if players miss it
    static const float white[3] = {1.f, 1.f, 1.f}, zero[3] = {1.f, 0.45f, 0.43f};
    const LayerColor rim = o.target ? LayerColor{255, 246, 242, a} : own(LayerColor{255, 150, 156, a}), dark{10, 4, 12, 0.6f * a}, red = own(LayerColor{205, 30, 50, a});
    disc(m, bx, y, r * 1.2f, dark, dark); disc(m, bx, y, r + (o.target ? 0.6f : 0.3f), rim, rim); disc(m, bx, y, r - 0.1f, red, red);
    if (o.num > 0) psp_vr::mark_number(o.num, bx, y - r * 0.5f, r, white, white, a, m);
    if (!o.who.empty()) { const float em = (o.target ? 6.8f : 6.4f) * k; name_mark(m, o.who, lx + 1.2f, y - th - em * 0.95f, em, x1 - lx - 0.2f, own(LayerColor{255, 168, 172, a})); }
    if (o.brv >= 0) psp_vr::mark_number(o.brv, (lx + x1) * 0.5f, y + th + 2.4f * k, o.target ? 7.6f : 6.f, o.brv ? white : zero, o.brv ? white : zero, a, m);
    mark_at(out, pos, top_of(o.actor), std::move(m));
}
void line_marks(double tnow, std::vector<psp_vr::WorldMark>& out) {   // lines_draw, in the world: the glow, the line, its bright middle
    lines_step(tnow);
    for (const auto& [key, s] : g_lines) {
        LineArc arc; if (!arc.set(key, s, tnow)) continue;
        const LineTone q = line_tone(s, arc.alpha, arc.age); constexpr int N = 22;
        const struct { LayerColor c; float widen, soft; } kind[3] = {{q.glow, 1.f, 3.4f + 1.4f * s.red}, {q.core, 1.f, 0.55f}, {q.hot, 0.35f, 0.4f}};
        for (const auto& b : kind) {
            psp_vr::WorldMark m{{0, 0, 0}, 0, 0.105f, b.soft * kPxAngle, 1.f}; m.line.reserve(N + 1);
            for (int i = 0; i <= N; i++) {
                const float t = arc.reach * static_cast<float>(i) / N; const std::array<float, 3> p = arc.at(t);
                m.line.push_back({{p[0], p[1], p[2]}, LineArc::body(t) * b.widen, static_cast<uint32_t>(b.c.r) | static_cast<uint32_t>(b.c.g) << 8 | static_cast<uint32_t>(b.c.b) << 16 | static_cast<uint32_t>(std::clamp(b.c.a * LineArc::light(t), 0.f, 1.f) * 255.f) << 24});
            }
            out.push_back(std::move(m));
        }
    }
}
}  // namespace
void tagteam_vr_marks(std::vector<psp_vr::WorldMark>& out, const GeInterpTag& tag) {
    static std::vector<psp_vr::WorldMark> last;
    std::unique_lock<std::recursive_mutex> lk(tagteam_hud_mutex(), std::try_to_lock);
    if (!lk) { out.insert(out.end(), last.begin(), last.end()); return; }   // the layer is being drawn: the game does not wait for it
    last.clear();
    g_build_tag = tag; g_building = true; struct Built { ~Built() { g_building = false; } } built_;
    const double tnow = now_s();
    if (!lines_old()) line_marks(tnow, last);
    for (const bool target : {false, true}) for (const TagHudOverhead& o : g_overhead) if (o.target == target) bar_mark(o, last);   // the target's over the others
    const TagHudLockInd& li = g_lockind; float me[3];
    if (lines_old() && !li.by.empty() && li.me) {
        const float pulse = 0.5f + 0.5f * std::sin(g_anim_t * 6.f);
        for (uint32_t a : li.by) {   // eye_icon, on each enemy that is locked on
            float pos[3]; if (!world_pos(a, pos)) continue;
            const float age = lock_age(a, tnow), flash = age < 0.6f ? 1.f - age / 0.6f : 0.f, w = 14.f * (age < 0.18f ? 1.35f - 0.35f * (age / 0.18f) : 1.f), hw = w * 0.5f, hh = w * 0.26f, y = li.oh_style ? 18.f : 7.f;
            Mesh m;
            if (flash > 0.01f) disc(m, 0.f, y, w * (0.7f + 1.1f * (1.f - flash)), LayerColor{255, 150, 90, 0.75f * flash}, LayerColor{255, 150, 90, 0.f});
            almond(m, y, hw + 1.6f, hh + 1.6f, LayerColor{14, 10, 24, 0.78f}); almond(m, y, hw, hh, LayerColor{250, 232, 218, 0.95f});
            const LayerColor iris{255.f, 80.f + 60.f * pulse, 40.f + 30.f * pulse, 0.95f}, pupil{20, 6, 10, 0.95f};
            disc(m, 0.f, y, hh * 0.92f, iris, iris); disc(m, 0.f, y, hh * 0.42f, pupil, pupil);
            mark_at(last, pos, top_of(a), std::move(m), true);
        }
        if (world_pos(li.me, me)) {   // the arrow over the player's fighter, "xN" with more than one
            const float y = -1.5f * std::sin(g_anim_t * 5.f), wd = 10.f, ht = 8.f, th = 4.8f; Mesh m;
            const auto vee = [&](float d, LayerColor low, LayerColor top) {   // d: the edge's width
                for (const float s : {-1.f, 1.f}) { const float x1 = s * (wd + d), y0 = y - th - d, y1 = y0 + ht * (wd + d) / wd, t = th + 2.f * d; tri(m, 0.f, y0, low, x1, y1, low, x1, y1 + t, top); tri(m, 0.f, y0, low, x1, y1 + t, top, 0.f, y0 + t, top); }
            };
            vee(1.4f, LayerColor{14, 10, 24, 0.75f}, LayerColor{14, 10, 24, 0.75f});
            vee(0.f, LayerColor{255.f, 60.f + 60.f * pulse, 45.f + 30.f * pulse, 0.95f}, LayerColor{255.f, 90.f + 60.f * pulse, 45.f + 30.f * pulse, 0.95f});
            if (li.by.size() > 1) {
                const LayerColor c{255, 214, 150, 1.f}; const float x = wd + 5.f;
                for (const float s : {-1.f, 1.f}) { tri(m, x - 2.f, y + s * 2.f - 0.6f, c, x + 2.f, y - s * 2.f - 0.6f, c, x + 2.f, y - s * 2.f + 0.6f, c); tri(m, x - 2.f, y + s * 2.f - 0.6f, c, x + 2.f, y - s * 2.f + 0.6f, c, x - 2.f, y + s * 2.f + 0.6f, c); }
                static const float col[3] = {1.f, 0.84f, 0.59f}; psp_vr::mark_number(static_cast<int>(li.by.size()), x + 6.f, y - 3.f, 7.f, col, col, 1.f, m);
            }
            mark_at(last, me, top_of(li.me) + 0.3f, std::move(m));
        }
    }
    if (hpdmg_mode() >= 2) for (const HitRec& r : g_hits) {   // hit_floating
        const float age = static_cast<float>(tnow - r.t0); if (age >= 1.1f || !r.h.have_pos) continue;
        static const float top[3] = {1.f, 0.6f, 0.5f}, low[3] = {1.f, 0.15f, 0.12f}; Mesh m;
        psp_vr::mark_number(r.h.dmg, 0.f, 6.f + age * 14.f, 10.f, top, low, std::min(1.f, (1.1f - age) / 0.35f), m);
        mark_at(last, r.h.pos, r.h.victim ? top_of(r.h.victim) : 2.05f, std::move(m));
    }
    tagteam_fx_marks(last);
    out.insert(out.end(), last.begin(), last.end());
}

void tagteam_hud_draw(const std::vector<TagHudFighter>& fighters, const std::vector<TagHudReserve>& reserves) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    g_fighters = fighters; g_reserves = reserves;
    // Every change of the rows the HUD gets, from any path, and every hide that drops shown rows, with the time, so a
    // device log shows a flip (PSPRECOMP_TAGTEAM_LOG=1)
    static const bool lg = ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") != nullptr;
    if (lg) { static std::string last; std::string now; for (const TagHudReserve& r : reserves) { now += r.side ? " R" : " L"; now += std::to_string(r.team) + (res_badge(r) ? "#" + std::to_string(r.num) + "/" + std::to_string(r.icon) : "") + ":"; for (const std::string& n : r.names) now += " " + n; }
        if (now != last) { last = now; std::fprintf(stderr, "[RESHUD] %.2f s rows:%s\n", now_s(), now.empty() ? " (none)" : now.c_str()); } }
}
void tagteam_hud_hide() { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") && !g_reserves.empty()) std::fprintf(stderr, "[RESHUD] %.2f s hide (the rows dropped)\n", now_s()); g_tagmenu = TagHudMenu(); g_bigcd[0] = g_bigcd[1] = -1.f; g_cd_was.clear(); g_cd_ready.clear(); g_hits.clear(); g_fighters.clear(); g_reserves.clear(); g_overhead.clear(); g_banner.clear(); g_spec_label.clear(); g_netbadge = NetBadge(); g_notices.clear(); g_lockind = TagHudLockInd(); g_lock_new.clear(); g_vig_t0 = -10.0; }

bool tagteam_fx_draw(dissidia::MenuLayer& layer, bool over);   // tagteam_fx.cpp; over: above the HUD

// once per frame: the HUD and the effects on the game layer
namespace {
std::map<std::string, double> g_lap_acc;   // PSPRECOMP_TTPROF: every lap's total ms
struct Lap {   // PSPRECOMP_TAGTEAM_HITCH: where a slow layer frame spends its time
    std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now(); bool on = ENV_ONCE("PSPRECOMP_TAGTEAM_HITCH") != nullptr || ENV_ONCE("PSPRECOMP_TTPROF") != nullptr; std::string acc;
    void lap(const char* n) { if (!on) return; const auto now = std::chrono::steady_clock::now(); const double ms = std::chrono::duration<double, std::milli>(now - t).count(); t = now; g_lap_acc[n] += ms; if (ms >= 3.0) { char b[64]; std::snprintf(b, sizeof b, " %s=%.1f", n, ms); acc += b; } }
    ~Lap() { if (on && !acc.empty()) std::fprintf(stderr, "[LAYERLAP]%s\n", acc.c_str()); }
};
}
int dissidia_tagteam_split_views();   // tagteam.cpp
std::recursive_mutex& tagteam_hud_mutex() { static std::recursive_mutex* m = new std::recursive_mutex; return *m; }
void tagteam_hud_lap_report(int frames) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());   // PSPRECOMP_TTPROF: layer frame laps, ms per frame
    std::fprintf(stderr, "[TTPROF] layer laps ms/frame:"); for (auto& kv : g_lap_acc) std::fprintf(stderr, " %s=%.3f", kv.first.c_str(), kv.second / std::max(1, frames)); std::fprintf(stderr, "\n"); g_lap_acc.clear();
}
uint32_t psp_input_local_missing();   // psp_event_loop.cpp
// Split screen: this view's player has no controller. For half a second first: a cable that only slipped shows nothing.
bool split_no_pad(double tnow, bool show) {
    int n = 0, v = 0; psp_split_get(&n, &v); if (n < 2) return false;
    static double since[4] = {}; const uint32_t m = psp_input_local_missing(); double& t = since[v & 3];
    if (!(m >> (v & 3) & 1u)) { t = 0.0; return false; }
    if (t == 0.0) t = tnow;
    if (tnow - t < 0.5) return false;
    if (!show) return true;
    int first = 0; while (!(m >> first & 1u)) first++;
    const std::string a = "PLAYER " + std::to_string((v & 3) + 1) + ": NO CONTROLLER";
    const std::string b = !(m & 0x100u) ? "Connect it and go on playing" : first == (v & 3) ? "Press a button on your controller" : "Player " + std::to_string(first + 1) + " presses a button first";
    const float w = std::max(text_w(a, true, 9.f), text_w(b, true, 7.f)) * 0.5f + 14.f;
    rrect(240.f - w, 98.f, 240.f + w, 134.f, 6.f, LayerColor{30, 32, 70, 0.86f}, LayerColor{16, 16, 44, 0.86f});
    centred_text(a, true, 9.f, 240.f, 113.f, LayerColor{255, 210, 110, 1.f}); centred_text(b, true, 7.f, 240.f, 127.f, LayerColor{255, 255, 255, 1.f});
    return true;
}
void tagteam_layer_frame(bool in_battle) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    Lap L;
    if (!in_battle) { tagteam_hud_hide(); }
    const double tnow = now_s();
    if (in_battle && ENV_ONCE("PSPRECOMP_TAGTEAM_VIG_TEST") && tnow - g_vig_t0 > 0.2) { g_vig_t0 = tnow - 0.08; g_vig_str = 1.f; g_vig_dur = 3.0; g_vig_side = 0; }   // test aid: the lock-on pulse held at its peak
    { const double dt = g_anim_wall < 0 ? 0.0 : std::min(0.1, std::max(0.0, tnow - g_anim_wall)); g_anim_wall = tnow; g_anim_t += static_cast<float>(dt * g_anim_rate); }
    g_notices.erase(std::remove_if(g_notices.begin(), g_notices.end(), [&](const Notice& n) { return n.until <= tnow; }), g_notices.end());
    g_hits.erase(std::remove_if(g_hits.begin(), g_hits.end(), [&](const HitRec& r) { return tnow - r.t0 >= kFeedLife + 0.1; }), g_hits.end());
    int pm_sel = 0; const int pm = dissidia_ttnet_pause_menu(&pm_sel);
    const bool no_pad = in_battle && pm == 0 && split_no_pad(tnow, false);
    const bool any = no_pad || pm != 0 || !g_fighters.empty() || !g_hits.empty() || !g_reserves.empty() || !g_overhead.empty() || !g_lockind.by.empty() || !g_lockind.links.empty() || !g_lockind.map.empty() || !g_lines.empty() || vig_active(tnow) || !g_banner.empty() || !g_spec_label.empty() || g_netbadge.mode != 0 || !g_notices.empty() || tagmenu_active(tnow) || g_bigcd[0] > 0.f || g_bigcd[1] > 0.f || !g_cd_ready.empty() || !g_ko.empty() || sum_active(tnow);
    // Widescreen: the canvas spans the whole picture and the 480 wide layout is shifted to its middle (as the runtime
    // centred the old 480 canvas), so the lock-on pulse can reach the real screen corners
    static const bool vig_wide_old = ENV_ONCE("PSPRECOMP_TAGTEAM_VIG_WIDE_OLD") != nullptr;
    // A headset in a fight: the markers stand in the world (tagteam_vr_marks). With the HUD in parts the layer has the sides beside the middle (tagteam_vr_pieces).
    // (hud_split too: after a stall of half a second no scene counts as drawn, and the panels jumped to the flat layout for a moment)
    const bool vr = in_battle && psp_vr::headset() && (psp_vr::scene_drawn() || psp_vr::hud_split()), vr_parts = vr && !pm && psp_vr::hud_split();
    const float canvas_w = vr_parts ? static_cast<float>(psp_vr::kLayerWide) : (!vig_wide_old && ge_draw_widescreen()) ? static_cast<float>(std::max(480, ge_draw_widescreen_width())) : 480.f;
    g_layer.design_w = static_cast<int>(canvas_w); g_pic_shift = vr_parts ? 0.f : (canvas_w - 480.f) * 0.5f; g_pic_w = canvas_w;
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_LOG")) { static float l0 = -1e9f, l1 = -1e9f; const float d0 = spread_dx(0), d1 = spread_dx(1); if (d0 != l0 || d1 != l1) { l0 = d0; l1 = d1; std::fprintf(stderr, "[TTSPREAD] side panels / reserves moved by %.1f (left) %.1f (right), canvas %.0f wide\n", d0, d1, canvas_w); } }
    const int cell = dissidia_tagteam_split_views() > 1 ? ge_draw_split_scale() : 0;   // split screen: a player's part of the window
    L.lap("prep"); g_layer.begin(std::max(2, cell ? cell : psp_sddialog::output_scale())); L.lap("begin");
    g_layer.set_shift(g_pic_shift); g_layer.frame_gen(g_view_gen); g_marks_over = pm == 0 && !tagmenu_active(tnow);
    const auto side_shift = [&](int s) { return vr_parts ? 480.f : g_pic_shift + spread_dx(s); };
    bool map_drawn = false;
    if (any) {
        const bool sum = sum_active(tnow);   // (a summon's cut-in: only its cards, as the game dims its own picture)
        if (!vr && !sum) {
            if (!lines_old()) { lines_draw(tnow); L.lap("lines"); }   // (under everything else)
            for (const TagHudOverhead& o : g_overhead) if (!o.target) overhead_bar(o);   // (under the panels; the target's bar last, on top of the others)
            for (const TagHudOverhead& o : g_overhead) if (o.target) overhead_bar(o);
        }
        L.lap("overhead"); int row[2] = {0, 0}, rows[2] = {0, 0}; for (const TagHudFighter& f : g_fighters) rows[f.side != 0]++;
        for (const TagHudFighter& f : g_fighters) {
            if (g_hide_panels || g_intro_running || sum) break;   // (not in the banters / intro) Settings > Debug > Hide Tag Team UI
            const int s = f.side != 0;
            const bool g = f.ex >= 0.f || f.assist >= 0.f;   // with the gauges a panel is 31 high (rows 34 apart) and its EX tube sits outside it
            // Smaller and a little see-through: the stack is zoomed to kSideZoom about the panels' outer bottom corner
            // (above the retail big panel), so it keeps its place at the screen edge.
            static const bool pold = ENV_HOT("PSPRECOMP_TAGTEAM_PANEL_OLD") != nullptr;
            const float kSideZoom = vr_parts && rows[s] <= (pold && g ? 2 : 3) ? 1.f : 0.68f;   // a headset: full size while they fit their part
            g_layer.set_zoom(kSideZoom, s == 0 ? 0.f : 480.f, 173.f - tall_lift()); g_layer.opacity = vr_parts ? 1.f : 0.85f; g_layer.set_shift(side_shift(s));
            if (!pold) { if (!vr_parts) g_layer.opacity = 0.95f; const float m = 12.f + 5.f * static_cast<float>(std::min(rows[s], 5) - 1 - std::min(row[s], 4)); panel(f, s == 0 ? m : 480.f - m - 112.f, 146.f - tall_lift() - 30.f * static_cast<float>(row[s]), tnow); row[s]++; }   // (each row a little further in than the one above)
            else panel_old(f, s == 0 ? (g ? 9.f : 4.f) : 480.f - (g ? 9.f : 4.f) - 112.f, 142.f - (g ? 34.f : 27.f) * row[s]++, tnow);
            g_layer.set_zoom(1.f, 0.f, 0.f); g_layer.opacity = 1.f; g_layer.set_shift(g_pic_shift);
        }
        L.lap("panels"); if (!vr) { g_layer.set_shift(0.f); vig_draw(tnow); g_layer.set_shift(g_pic_shift); } L.lap("vig"); if (!vr && lines_old() && !sum) { lockind_draw(tnow); L.lap("lockind"); } map_drawn = !sum && minimap_draw(tnow, vr_parts); L.lap("map");
        L.lap("panels"); g_res_geo.clear(); { static const std::vector<TagHudReserve> none; const std::vector<TagHudReserve>& list = sum ? none : g_reserves; float taken = 0.f; int row[2] = {0, 0}, rows[2] = {0, 0}; float dx[2] = {0.f, 0.f}, wide[2] = {0.f, 0.f}; for (const TagHudReserve& r : list) rows[r.side != 0]++; for (const TagHudReserve& r : list) { const float op = g_layer.opacity; if (g_tagmenu.on && r.side == 0 && !ENV_ONCE("PSPRECOMP_TAGTEAM_TAGMENU_LOOK_OLD")) g_layer.opacity = 0.3f; g_layer.set_shift(side_shift(r.side)); const int s = r.side != 0; if (row[s] && row[s] % kResRows == 0) { dx[s] += wide[s] + 3.f; wide[s] = 0.f; } wide[s] = std::max(wide[s], reserve(r, row[s]++, rows[s], dx[s], tnow)); if (s && wide[s] > 0.f) taken = std::max(taken, 5.f + dx[s] + wide[s]); g_layer.set_shift(g_pic_shift); g_layer.opacity = op; }
            static const bool corner_old = ENV_HOT("PSPRECOMP_TAGTEAM_CORNER_OLD") != nullptr;   // =1: the frame rate and the LAG / DELAY / SLOW icons over the other teams' rows
            if (static float told = -1.f; ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") && taken != told) { told = taken; std::fprintf(stderr, "[TTCORNER] the other teams' rows start %.1f of %.0f from the right\n", taken + g_pic_shift - spread_dx(1), g_pic_w); }
            if (!vr_parts && !corner_old) ge_draw_set_corner_taken(taken > 0.f ? (taken + g_pic_shift - spread_dx(1)) / g_pic_w : 0.f, std::max(4.f, 21.f - tall_lift())); } if (vr_parts) g_res_geo.clear(); L.lap("reserves");
        if (hpdmg_mode() > 0 && !g_hits.empty() && !sum) {   // fighters on the retail big panels (bottom corners, number beside the BRV): ours sits next to the retail pulse
            g_layer.set_shift(side_shift(0));
            for (int s = 0; s < 2; s++) {
                bool small = false; for (const TagHudFighter& f : g_fighters) if (f.id == g_big[s]) small = true;
                if (!small) hit_numbers_at(g_big[s], tnow, s == 0 ? 148.f : 332.f, 243.f, s != 0, 14.f, 9.f);   // (was 11)
            }
            g_layer.set_shift(g_pic_shift); if (!vr) hit_floating(tnow);
            { float top = 0.f; for (const Notice& n : g_notices) if (n.kind != 0) top += 19.f; hit_feed(tnow, vr_parts ? std::max(top, 24.f) : top); }   // a headset: the move's name is there, and big enough to read
        }
        L.lap("hits"); if (!g_hide_panels && !g_intro_running) { if (vr_parts) g_layer.set_shift(480.f); cd_ring(g_big[0] ? g_big[0] : 1u, g_bigcd[0], g_bigcd_s[0], 186.f, 214.f, tnow); cd_ring(g_big[1] ? g_big[1] : 2u, g_bigcd[1], g_bigcd_s[1], 294.f, 214.f, tnow); g_layer.set_shift(g_pic_shift); } tagmenu_draw(tnow); if (!g_banner.empty()) banner(g_banner); if (!g_spec_label.empty()) banner(g_spec_label, 8.f, g_banner.empty() ? 46.f : 70.f); netbadge(tnow); L.lap("banner");
        { const float side = vr_parts ? 0.f : g_pic_shift; if (!sum) ko_band(tnow, -side, 480.f + side); summon_cards(tnow, -side, 480.f + side); g_layer.set_shift(g_pic_shift); } L.lap("cards");
        { float yd = 70.f, yj = 0.f;   // falls under the join banner, job powers along the top edge
          for (const Notice& n : g_notices) { if (n.kind == 0) { notice(n, yd, tnow); yd += 13.f; } else { notice(n, yj, tnow); yj += 19.f; } } }
    }
    if (pm) pause_menu(pm, pm_sel);
    if (no_pad) split_no_pad(tnow, true);
    L.lap("notices"); const bool fx = !vr && tagteam_fx_draw(g_layer, g_marks_over); L.lap("fx");
    unsigned drawn = 0;
    if (vr_parts && any) {
        bool team[2] = {}, res[2] = {}; for (const TagHudFighter& f : g_fighters) team[f.side != 0] = !g_hide_panels && !g_intro_running; for (const TagHudReserve& r : g_reserves) res[r.side != 0] = true;
        const bool hits = hpdmg_mode() > 0 && !g_hits.empty();
        if (hits || tagmenu_active(tnow) || !g_banner.empty() || !g_spec_label.empty() || g_netbadge.mode != 0 || !g_notices.empty() || !g_ko.empty() || sum_active(tnow)) drawn |= 1u;
        for (int s = 0; s < 2; s++) drawn |= (team[s] ? 2u << s : 0u) | (res[s] ? 8u << s : 0u) | (hits || g_bigcd[s] > 0.f || !g_cd_ready.empty() ? 32u << s : 0u);
        if (map_drawn) drawn |= 128u;
    }
    tagteam_vr_pieces(drawn);
    if (!any && !fx) { if (g_layer_shown) { g_layer.clear(); g_layer_shown = false; } g_layer.skip(); return; }
    if (vr) ge_draw_set_game_layer_ttl(500);   // a stutter must not make the panels blink
    g_layer.tag(pm ? "pause_menu" : "battle"); g_layer.publish(); L.lap("publish");
    g_layer_shown = true;
}

const uint32_t* dissidia_tagteam_face_px(const std::string& code, int* w, int* h) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());   // the Free-for-all selector's tiles (the menu layer draws them itself)
    const dissidia::GimImage* g = face(code); if (!g) return nullptr; *w = g->w; *h = g->h; return g->rgba.data();
}

// The raster off the game thread (PSPRECOMP_TAGTEAM_HUDTHREAD_OFF=1: in the call, as before). The game thread posts "draw now" (the newest request wins) and goes on; the worker takes
// tagteam_hud_mutex() for the whole draw, so the HUD / fx setters (which take it too) wait only if they come while it draws. View only: nothing in the simulation reads this state.
namespace {
std::mutex g_q_mu; std::condition_variable g_q_cv; int g_q_pending = -1; bool g_q_stop = false; std::function<void()> g_q_job[2];
void hud_worker() {
    for (;;) {
        int v; std::function<void()> jobs[2];
        { std::unique_lock<std::mutex> lk(g_q_mu); g_q_cv.wait(lk, [] { return g_q_pending >= 0 || g_q_stop || g_q_job[0] || g_q_job[1]; }); if (g_q_stop) return; v = g_q_pending; g_q_pending = -1; for (int i = 0; i < 2; i++) jobs[i] = std::move(g_q_job[i]), g_q_job[i] = nullptr; }
        if (v >= 0) tagteam_layer_frame(v != 0);
        for (auto& j : jobs) if (j) j();
    }
}
}
static void hud_worker_start() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::thread(hud_worker).detach();
        std::atexit([] { { std::lock_guard<std::recursive_mutex> hl(tagteam_hud_mutex()); { std::lock_guard<std::mutex> lk(g_q_mu); g_q_stop = true; } } g_q_cv.notify_all(); });
    });
}
void tagteam_layer_frame_async(bool in_battle) {
    static const bool off = ENV_ONCE("PSPRECOMP_TAGTEAM_HUDTHREAD_OFF") != nullptr;
    if (off) { tagteam_layer_frame(in_battle); return; }
    hud_worker_start();
    { std::lock_guard<std::mutex> lk(g_q_mu); g_q_pending = in_battle ? 1 : 0; }
    g_q_cv.notify_one();
}
void dissidia_layer_job_post(int slot, std::function<void()> job) {
    static const bool off = ENV_ONCE("PSPRECOMP_TAGTEAM_HUDTHREAD_OFF") != nullptr;
    if (off || slot < 0 || slot > 1) { job(); return; }
    hud_worker_start();
    { std::lock_guard<std::mutex> lk(g_q_mu); g_q_job[slot] = std::move(job); }
    g_q_cv.notify_one();
}
