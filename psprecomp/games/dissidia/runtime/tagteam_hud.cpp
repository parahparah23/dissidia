// games/dissidia/runtime/tagteam_hud.cpp - the tag team battle's own HUD, drawn in the game's style on the game layer (menu_layer.h,
// ge_draw_set_game_layer) at the output resolution:
//   - a compact panel for each fighter who is not on the game's big panel: the character's face strip (the menus' "face in name" picture,
//     menu/jp/common/chara_face_in_name/p_<code>_face_in_name.gim, as on the Customization screen), the name in the game's bold face, a thin
//     HP bar in the retail HUD's blues and the HP / BRV numbers;
//   - the reserve of each side: the face strips of the members still to come, the next one in front;
//   - the "NAME JOINS THE BATTLE" banner.
// The data is handed in by tagteam.cpp (tagteam_hud_draw, once per tick) and drawn by tagteam_layer_frame (once per frame, with the
// effects of tagteam_fx.cpp on the same layer).
#include "tagteam_hud.h"
#include "psp_memory.h"
#include <algorithm>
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
#include "psp_ge_draw.h"
#include "psp_runtime.h"
#include "hle/psp_hle_io.h"
#include "../../../runtime/src/hle/psp_savedata_dialog.h"
#define ENV_ONCE(name) ([]() -> const char* { static const char* e = std::getenv(name); return e; }())   // read once per call site (getenv per frame showed up in perf)

std::string dissidia_mods_dir();   // hooks_io.cpp
int dissidia_ttnet_pause_menu(int* sel);   // tagteam_net.cpp: the online pause menu (0 closed, 1 menu, 2 forfeit confirm, 3 forfeit sent)
void dissidia_menu_draw_hand(dissidia::MenuLayer& L, float x, float y, float a);   // menu_settings.cpp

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
double g_vig_t0 = -10.0, g_vig_dur = 0.4; float g_vig_str = 0.f; int g_vig_side = 0;
float g_pic_shift = 0.f, g_pic_w = 480.f;   // widescreen: shift of the 480 layout on the wide canvas, canvas width
// 18 Dec (user: "when spread ui is on can we move the tag team hud to the sides of the screen on ultrawide"): with Spread HUD on, the side panels and reserve rows go
// toward the screen edges by the same share as the retail HUD's sides (Spread Amount); side 0 (yours) left. PSPRECOMP_TAGTEAM_SPREAD_OLD=1: kept by the 480 middle (old).
float spread_dx(int side) {
    static const bool old = std::getenv("PSPRECOMP_TAGTEAM_SPREAD_OLD") != nullptr;
    if (old || g_pic_shift <= 0.f || !ge_draw_wide_hud()) return 0.f;
    const float d = g_pic_shift * static_cast<float>(ge_draw_wide_hud_amount()) / 100.f;
    return side == 0 ? -d : d;
}
// the lock-on screen pulse (red-orange edges)
bool g_intro_running = false;
TagHudLockInd g_lockind; std::map<uint32_t, double> g_lock_new; double g_lock_me_new = -10.0;   // actor -> wall-clock time it newly locked on
std::string g_banner;
std::string g_spec_label;   // ffa-spectate: "Spectating NAME - L: next" (view only, this machine)
struct Notice { std::string text; int kind; double until, start; };   // wall-clock seconds
std::vector<Notice> g_notices;
TagHudMenu g_tagmenu;   // 16 Dec: the tag-in menu's strip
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
struct Face { bool tried = false; dissidia::GimImage img, flipped; };   // flipped: the strip mirrored (the enemy side's panels face the other way)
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
// the face strip with its right end fading out (the strip's own art fades to the menu's plate; over the battle it ends softly)
void draw_face(const std::string& code, float x, float y, float w, float h, float alpha, bool mirror, bool keep_aspect = false) {   // keep_aspect (16 Dec, the reserve rows): only the part of the strip at the frame's own aspect, from the portrait's end (no squashed faces, no strip art)
    const dissidia::GimImage* g = face(code);
    if (!g) { g_layer.band(x, y, x + w, y + h, [&](float, float) { return LayerColor{40, 44, 70, 0.7f * alpha}; }); return; }
    const int sh = std::min(g->h, 26);
    const int sw = keep_aspect ? std::clamp(static_cast<int>(sh * w / std::max(h, 1.f) + 0.5f), 1, g->w) : g->w;
    if (mirror && !ENV_ONCE("PSPRECOMP_TAGTEAM_HUDFLIP_OFF")) {   // 2 Dec (user 27 Nov): the right-side panels' portraits face the other way (a pre-mirrored copy: negative sizes draw nothing)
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


// "-1234": pops in (scale 1.25 -> 1.0 in 0.15 s), holds 0.6 s, drifts up and fades (0.4 s). White with a red-orange edge (the retail HP numbers' look).
// anchor x: the number's near edge (left edge, or right edge when `right`); y: baseline at rest.
void dmg_number(const TagHudHit& h, double age, float ax, float y, bool right, float em0, float rise_px) {
    const float t = static_cast<float>(age);
    const float pop = t < 0.15f ? 1.25f - 0.25f * (t / 0.15f) : 1.f;
    const float fin = std::min(1.f, t / 0.05f), fout = t > 0.75f ? std::max(0.f, 1.f - (t - 0.75f) / 0.4f) : 1.f, a = fin * fout;
    if (a <= 0.01f) return;
    const float dy = -rise_px * (t > 0.75f ? (t - 0.75f) / 0.4f : 0.f) - 1.5f * std::min(1.f, t / 0.15f);
    const float em = em0 * pop;
    const std::string s = "-" + std::to_string(h.dmg);
    const float w = text_w(s, true, em), x = right ? ax - w : ax, by = y + dy;
    const LayerColor edge = h.ko ? LayerColor{255, 60, 40, 0.95f * a} : LayerColor{255, 110, 40, 0.9f * a};
    for (const auto& o : {std::pair<float, float>{0.8f, 0.f}, {-0.8f, 0.f}, {0.f, 0.8f}, {0.f, -0.8f}, {0.6f, 0.6f}, {-0.6f, 0.6f}, {0.6f, -0.6f}, {-0.6f, -0.6f}})
        g_layer.text(s, true, em, x + o.first, by + o.second, edge);
    g_layer.text(s, true, em, x, by, h.ko ? LayerColor{255, 236, 200, a} : LayerColor{255, 255, 255, a});
}
// the hits of one victim that are still showing a number, oldest first; k = index for stacking
void hit_numbers_at(uint32_t victim, double tnow, float ax, float y, bool right, float em, float rise) {
    if (!victim || hpdmg_mode() <= 0) return;
    int k = 0;
    for (const HitRec& r : g_hits) if (r.h.victim == victim && tnow - r.t0 < kNumLife) { dmg_number(r.h, tnow - r.t0, ax, y - 0.75f * em * k, right, em, rise); k++; }
}
// the lost chunk as a lighter trail on a panel's HP bar: waits 0.35 s, then shrinks away (retail's delayed bar)
void hp_trail(uint32_t victim, double tnow, float x, float y, float w, float cur_frac, bool right, float a) {
    if (!victim || hpdmg_mode() <= 0) return;
    const HitRec* last = nullptr; int from = 0;
    for (const HitRec& r : g_hits) if (r.h.victim == victim && tnow - r.t0 < kTrailLife) { if (!last) from = r.h.hp_before; from = std::max(from, r.h.hp_before); last = &r; }
    if (!last) return;
    const float age = static_cast<float>(tnow - last->t0), p = std::clamp((age - 0.35f) / 0.55f, 0.f, 1.f), e = p * p * (3.f - 2.f * p);
    const float hi = std::clamp((float(from) + (float(last->h.hp_after) - float(from)) * e) / float(std::max(1, last->h.hp_max)), 0.f, 1.f), lo = std::clamp(cur_frac, 0.f, 1.f);
    if (hi <= lo) return;
    const float x0 = right ? x + w * (1.f - hi) : x + w * lo, x1 = right ? x + w * (1.f - lo) : x + w * hi;
    const float fa = a * (age < 0.9f ? 1.f : (1.f - (age - 0.9f) / 0.1f));
    g_layer.band(x0, y, x1, y + 3.2f, [&](float, float yy) { return LayerColor{255.f, 236.f - 30.f * (yy - y) / 3.2f, 205.f, 0.95f * fa}; });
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
    const float em = 9.4f, cx = 240.f, step = 10.5f; float y = top + 22.f + step * (static_cast<int>(live.size()) - 1);   // (20 Nov: bigger, was 7.4 / 8 px)
    // newest at the bottom, older lines above, top centre under the retail top bar
    for (size_t i = live.size(); i-- > 0; y -= step) {
        const HitRec& r = *live[i]; const float age = static_cast<float>(tnow - r.t0);
        const float a = std::min(std::min(1.f, age / 0.12f), std::clamp((static_cast<float>(kFeedLife) - age) / 0.5f, 0.f, 1.f));
        if (a <= 0.01f) continue;
        const LayerColor ca = r.h.aside == 0 ? kEdgeL : kEdgeR, cv = r.h.vside == 0 ? kEdgeL : kEdgeR;
        const std::string an = r.h.aname, vn = r.h.vname, arrow = " > ", num = "  -" + std::to_string(r.h.dmg), ko = r.h.ko ? "  KO" : "";
        const float wa = an.empty() ? 0.f : text_w(an, true, em) + text_w(arrow, true, em), wv = text_w(vn, true, em), wn = text_w(num, true, em), wk = ko.empty() ? 0.f : text_w(ko, true, em);
        const float tw = wa + wv + wn + wk, x0 = cx - tw / 2.f + (1.f - a) * 6.f;
        g_layer.band(x0 - 8.f, y - 0.84f * em, x0 + tw + 8.f, y + 0.27f * em, [&](float x, float) { const float d = std::fabs(x - (x0 + tw / 2.f)) / (tw / 2.f + 8.f); return LayerColor{14, 16, 40, 0.55f * a * (1.f - std::pow(d, 3.f))}; });
        float x = x0;
        if (!an.empty()) { shadow_text(an, true, em, x, y, LayerColor{ca.r, ca.g, ca.b, a}); x += text_w(an, true, em); shadow_text(arrow, true, em, x, y, LayerColor{190, 195, 215, a}); x += text_w(arrow, true, em); }
        shadow_text(vn, true, em, x, y, LayerColor{cv.r, cv.g, cv.b, a}); x += wv;
        shadow_text(num, true, em, x, y, LayerColor{255, 214, 150, a}); x += wn;
        if (!ko.empty()) shadow_text(ko, true, em, x, y, LayerColor{255, 90, 80, a});
    }
}
// the optional floating number at the fighter in the 3D view (HPDMG=2)
void hit_floating(double tnow) {
    if (hpdmg_mode() < 2) return;
    for (const HitRec& r : g_hits) {
        const double age = tnow - r.t0; if (age >= 1.1 || !r.h.have_pos) continue;
        const float p[3] = {r.h.pos[0], r.h.pos[1] + (r.h.victim ? top_of(r.h.victim) : 2.05f) + 0.05f, r.h.pos[2]}; float sx, sy; if (!tagteam_fx_project(p, sx, sy)) continue;
        if (sx < 10.f || sx > 470.f || sy < 8.f || sy > 262.f) continue;
        TagHudHit h = r.h; const float w = text_w("-" + std::to_string(h.dmg), true, 8.f);
        dmg_number(h, age, sx - w / 2.f, sy - static_cast<float>(age) * 14.f, false, 8.f, 0.f);
    }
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
    else shadow_text("R+O", true, 3.0f, cx - 3.6f, cy + 7.2f, used ? LayerColor{150, 150, 160, 0.9f * a} : LayerColor{255, 226, 90, a});
}

constexpr double kLethalPulse = 4.65;   // rad/s of the lethal-BRV glow (retail's shimmer, period 1.35 s, measured from window shots of the big panel)
// one compact panel: 112 x 24 design units (31 with the gauges), plus the EX tube at its outer edge
struct PanelFx { int brv = -1; double brv_t0 = -10.0; };   // per actor: the last BRV seen and when it last dropped (BRV-damage shake)
std::map<uint32_t, PanelFx> g_panel_fx;
// 2 Dec (user 27 Nov): a partner's panel shakes a little when it takes BRV damage, and harder (with a red/white flash) on HP damage
void panel_shake(const TagHudFighter& f, double tnow, float& dx, float& dy, float& hpk) {
    dx = dy = hpk = 0.f;
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_PANELFX_OFF")) return;
    PanelFx& fx = g_panel_fx[f.id];
    if (f.brv >= 0) { if (fx.brv > f.brv && f.hp > 0) fx.brv_t0 = tnow; fx.brv = f.brv; }
    float amp = 0.f, dur = 0.28f, age = 99.f;
    if (tnow - fx.brv_t0 < dur) { age = static_cast<float>(tnow - fx.brv_t0); amp = 1.1f; }
    for (const HitRec& r : g_hits) if (r.h.victim == f.id && tnow - r.t0 < 0.5) { const float ag = static_cast<float>(tnow - r.t0); if (ag < age || amp < 3.6f) { age = ag; amp = 3.6f; dur = 0.5f; hpk = 1.f - ag / 0.5f; } }
    if (amp <= 0.f || age >= dur) return;
    const float k = 1.f - age / dur;
    dx = amp * k * std::sin(age * 120.f); dy = amp * 0.6f * k * std::sin(age * 97.f + 1.f);
}
// The team's tag-in cooldown (16 Dec, #232: "cooldowns visible to all"): a small ring that drains with the time left, the seconds inside; when it runs out a
// green ring widens and fades (the ready cue). key: the panel's actor. PSPRECOMP_TAGTEAM_CDRING_OFF=1: none.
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
void panel(const TagHudFighter& f, float x, float y, double tnow) {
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
    // (2 Dec, user 27 Nov: no name on the small panels - long ones such as Cloud of Darkness overflowed; the face strip says who it is)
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
    // HP bar over the whole panel width, filling from the outer edge (as the retail slot panels). With the gauges the HP number sits on the row under it beside the
    // half-length assist chevrons (native layout: our side: assist at the left, HP number at the right of the box; the enemy's panel mirrored); without them it ends the bar row.
    const float bx0 = x + 2.f, bw0 = w - 4.f;
    hp_bar(bx0, y + 18.6f, bw0, ko ? 0.f : float(f.hp) / float(std::max(1, f.hp_max)), right, a);
    hp_trail(f.id, tnow, bx0, y + 18.6f, bw0, ko ? 0.f : float(f.hp) / float(std::max(1, f.hp_max)), right, a);
    hit_wash(f.id, tnow, x, y, x + w, y + H, a);
    // the damage number beside the panel's inner edge (the EX tube sits at the outer one), level with the HP bar
    hit_numbers_at(f.id, tnow, right ? x - 5.f : x + w + 5.f, y + 12.f, right, 13.f, 8.f);   // (20 Nov: bigger, was 10)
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
    if (!ko && f.break_flash >= 0.f && f.break_flash < 1.f) {   // this fighter's own break (never on the big panel of the player: user, 18 + 20 Nov): the panel flashes red and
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
// The reserve row (16 Dec, user: "the reserve list needs to look high quality"; "show enemy reserve(s) on the other side"; "the tag-in wait timer next
// to all reserves"): translucent glass in the team's colour, a label chip, the next fighter's face strip larger and framed ("NEXT"), the others after it,
// the team's tag-in cooldown ring at the outer end. Your rows on the left, the other teams' on the right, stacked (row). PSPRECOMP_TAGTEAM_RESERVE_LOOK_OLD=1: the old strip.
void reserve(const TagHudReserve& r, int row, double tnow) {
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_RESERVE_LOOK_OLD")) { if (row == 0) { reserve_old(r); if (r.side == 0) { /* (geometry for the menu: the old strip's faces) */ } } return; }
    const int n = static_cast<int>(std::min(r.names.size(), static_cast<size_t>(5)));
    if (n <= 0 && r.cd <= 0.f) return;
    const bool right = r.side != 0; const LayerColor tc = team_colour(r.team, right);
    const float h = 19.f, y = 21.f + row * (h + 3.f), pad = 4.f, gap = 3.f, nfw = 36.f, nfh = 15.f, fw = 28.f, fh = 12.f, em = 5.6f;   // (the portrait end of the strip: about 2.3 : 1)
    const float chip_w = text_w(r.label, true, em) + 9.f, ring_w = r.cd > 0.f ? 15.f : 0.f;
    float W = pad + chip_w + 5.f; for (int i = 0; i < n; i++) W += (i == 0 ? nfw : fw) + gap; W += ring_w + pad - (n ? gap : 0.f);
    const float x0 = right ? 480.f - 5.f - W : 5.f, x1 = x0 + W;
    rrect(x0, y, x1, y + h, 6.f, LayerColor{16, 22, 52, 0.55f}, LayerColor{6, 8, 22, 0.45f});
    rframe(x0, y, x1, y + h, 6.f, 0.7f, LayerColor{tc.r, tc.g, tc.b, 0.5f});
    g_layer.band(x0 + 6.f, y + 0.6f, x1 - 6.f, y + 1.2f, [&](float xx, float) { const float d = std::fabs(xx - (x0 + x1) / 2.f) / (W / 2.f); return LayerColor{255, 255, 255, 0.28f * (1.f - d * d)}; });
    float cur = right ? x1 - pad : x0 + pad;   // from the outer edge inwards: chip, NEXT, the rest, the ring
    auto take = [&](float w) { const float x = right ? cur - w : cur; cur = right ? cur - w - gap : cur + w + gap; return x; };
    { const float cx = take(chip_w); rrect(cx, y + 4.5f, cx + chip_w, y + h - 4.5f, 4.f, LayerColor{tc.r, tc.g, tc.b, 0.9f}, LayerColor{tc.r * 0.7f, tc.g * 0.7f, tc.b * 0.7f, 0.9f});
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
    const std::string hint = state == 2 ? "Cross: select   Circle: back" : "Cross: select   Start: resume";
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

// a notice. A fall ("NAME IS DOWN"): a dark plate with a red edge under the join banner. The job powers: the game's own result-screen bar ("Party
// received strong powers of the Warrior." across the top: a navy bar, white text, the |marked| words in cyan), fading in and out.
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

// The tag-in menu's strip (16 Dec, #232; user: "very high quality with animations and transparent", "the controller icons from the automatic controller
// settings", "obvious if the player cannot tag in"). Translucent glass over the bottom of the picture, centred: a header (the SELECT button as the pad in use
// shows it), then one card per bench place in pick order, each with its face button drawn in the prompt style of Controls > Button Prompts (Automatic: the
// device player 1 used last, psp_input_prompts). Opens with a slide up and fade (cards one after another), the chosen card lifts and glows, its frame slides
// between cards; a blocked menu turns red with "CAN'T TAG IN" and its reason, a blocked card is greyed and crossed out. After SELECT is let go a toast says
// what became of the request (waits / tagged in / refused with a shake / you were chosen). Wall clock only: nothing in the simulation reads any of it.
// PSPRECOMP_TAGTEAM_TAGMENU_LOOK_OLD=1: the first strip (opaque boxes, button names as words, no animation).
struct TmAnim { double open_t = -10.0, close_t = -10.0, sel_t = -10.0; TagHudMenu last; int prev_sel = -1; int res_kind = -1; std::string res_text; double res_t = -10.0; };
TmAnim g_tm;
float ease_out(float k) { k = std::clamp(k, 0.f, 1.f); return 1.f - (1.f - k) * (1.f - k) * (1.f - k); }
float ease_back(float k) { k = std::clamp(k, 0.f, 1.f); const float c = 1.7f; return 1.f + (c + 1.f) * std::pow(k - 1.f, 3.f) + c * std::pow(k - 1.f, 2.f); }
// rounded rectangle, vertical gradient top -> bottom (design units), anti-aliased corners
void rrect(float x0, float y0, float x1, float y1, float rad, LayerColor top, LayerColor bot) {
    g_layer.note(0x52524354u); for (float v : {x0, y0, x1, y1, rad, top.r, top.g, top.b, top.a, bot.r, bot.g, bot.b, bot.a, g_layer.opacity}) g_layer.notef(v);
    if (!g_layer.want_raster()) return;
    const float S = g_layer.S(), px0 = g_layer.PX(x0), py0 = g_layer.PY(y0), px1 = g_layer.PX(x1), py1 = g_layer.PY(y1), pr = std::max(0.5f, rad * S);
    const int ix0 = std::max(0, static_cast<int>(px0) - 1), ix1 = std::min(g_layer.width() - 1, static_cast<int>(px1) + 1);
    const int iy0 = std::max(0, static_cast<int>(py0) - 1), iy1 = std::min(g_layer.height() - 1, static_cast<int>(py1) + 1);
    const float cx = (px0 + px1) * 0.5f, cy = (py0 + py1) * 0.5f, hw = (px1 - px0) * 0.5f - pr, hh = (py1 - py0) * 0.5f - pr;
    for (int y = iy0; y <= iy1; y++) {
        const float k = std::clamp((static_cast<float>(y) + 0.5f - py0) / std::max(1.f, py1 - py0), 0.f, 1.f);
        const LayerColor c{top.r + (bot.r - top.r) * k, top.g + (bot.g - top.g) * k, top.b + (bot.b - top.b) * k, top.a + (bot.a - top.a) * k};
        for (int x = ix0; x <= ix1; x++) {
            const float qx = std::max(0.f, std::fabs(static_cast<float>(x) + 0.5f - cx) - hw), qy = std::max(0.f, std::fabs(static_cast<float>(y) + 0.5f - cy) - hh);
            const float a = std::clamp(pr + 0.5f - std::hypot(qx, qy), 0.f, 1.f) * c.a;
            if (a > 0.003f) g_layer.blend(x, y, c.r, c.g, c.b, a);
        }
    }
}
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
void disc(float cx, float cy, float r, LayerColor c, float ring_t = 0.f) {   // ring_t > 0: a ring of that thickness
    g_layer.note(0x44495343u); for (float v : {cx, cy, r, c.r, c.g, c.b, c.a, ring_t, g_layer.opacity}) g_layer.notef(v);
    if (!g_layer.want_raster()) return;
    const float S = g_layer.S(), pcx = g_layer.PX(cx), pcy = g_layer.PY(cy), pr = r * S, pt = ring_t * S;
    const int x0 = std::max(0, static_cast<int>(pcx - pr - 2)), x1 = std::min(g_layer.width() - 1, static_cast<int>(pcx + pr + 2));
    const int y0 = std::max(0, static_cast<int>(pcy - pr - 2)), y1 = std::min(g_layer.height() - 1, static_cast<int>(pcy + pr + 2));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float d = std::hypot(static_cast<float>(x) + 0.5f - pcx, static_cast<float>(y) + 0.5f - pcy);
        float a = std::clamp(pr + 0.5f - d, 0.f, 1.f);
        if (pt > 0.f) a = std::min(a, std::clamp(d - (pr - pt) + 0.5f, 0.f, 1.f));
        a *= c.a; if (a > 0.003f) g_layer.blend(x, y, c.r, c.g, c.b, a);
    }
}
void disc_fill(float cx, float cy, float r, LayerColor c) { disc(cx, cy, r, c); }
void segs(const std::vector<float>& seg, float thick, LayerColor c) {   // line segments (pairs of points, design units)
    g_layer.note(0x53454753u); for (float v : seg) g_layer.notef(v); for (float v : {thick, c.r, c.g, c.b, c.a, g_layer.opacity}) g_layer.notef(v);
    if (!g_layer.want_raster() || seg.size() < 4) return;
    const float pt = std::max(1.f, thick * g_layer.S());
    std::vector<float> p(seg.size()); float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (size_t i = 0; i + 1 < seg.size(); i += 2) { p[i] = g_layer.PX(seg[i]); p[i + 1] = g_layer.PY(seg[i + 1]); bx0 = std::min(bx0, p[i]); bx1 = std::max(bx1, p[i]); by0 = std::min(by0, p[i + 1]); by1 = std::max(by1, p[i + 1]); }
    const int x0 = std::max(0, static_cast<int>(bx0 - pt - 1)), x1 = std::min(g_layer.width() - 1, static_cast<int>(bx1 + pt + 1));
    const int y0 = std::max(0, static_cast<int>(by0 - pt - 1)), y1 = std::min(g_layer.height() - 1, static_cast<int>(by1 + pt + 1));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float qx = static_cast<float>(x) + 0.5f, qy = static_cast<float>(y) + 0.5f; float dmin = 1e9f;
        for (size_t i = 0; i + 3 < p.size(); i += 4) {
            const float ax = p[i], ay = p[i + 1], vx = p[i + 2] - ax, vy = p[i + 3] - ay, l2 = vx * vx + vy * vy;
            const float t = l2 > 0.f ? std::clamp(((qx - ax) * vx + (qy - ay) * vy) / l2, 0.f, 1.f) : 0.f;
            dmin = std::min(dmin, std::hypot(qx - (ax + t * vx), qy - (ay + t * vy)));
        }
        const float a = std::clamp(pt * 0.5f + 0.5f - dmin, 0.f, 1.f) * c.a;
        if (a > 0.003f) g_layer.blend(x, y, c.r, c.g, c.b, a);
    }
}
void centred_text(const std::string& s, bool bold, float em, float cx, float base, LayerColor c) { g_layer.text(s, bold, em, cx - text_w(s, bold, em) * 0.5f, base, c); }
// A PSP face button (0 Triangle, 1 Circle, 2 Cross, 3 Square) as the pad in use shows it, a round button of radius r at (cx, cy). dim: greyed.
void face_glyph(int f, float cx, float cy, float r, bool dim) {
    const PspPrompts P = psp_input_prompts();
    g_layer.note(0x46474C59u); g_layer.note(static_cast<uint64_t>(P.style)); g_layer.note(static_cast<uint64_t>(P.cross | P.circle << 4 | P.square << 8 | P.triangle << 12));
    const int pos = f == 0 ? P.triangle : f == 1 ? P.circle : f == 2 ? P.cross : P.square;   // PspPromptPos of the pad button that sends it
    auto grey = [&](LayerColor c) { if (!dim) return c; const float l = 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; return LayerColor{l * 0.7f, l * 0.7f, l * 0.7f, c.a}; };
    if (P.style == PSP_PROMPT_KEYBOARD) {
        static const int kIdx[4] = {3, 1, 0, 2};   // key_names order: cross, circle, square, triangle
        std::string k = P.key_names[kIdx[f]]; if (k.empty()) k = "?"; if (k.size() > 5) k = k.substr(0, 5);
        const float em = r * (k.size() > 2 ? 0.8f : 1.05f), w = std::max(2.f * r, text_w(k, true, em) + r * 0.8f);
        rrect(cx - w / 2, cy - r, cx + w / 2, cy + r, r * 0.35f, grey(LayerColor{235, 236, 242, 0.95f}), grey(LayerColor{170, 172, 186, 0.95f}));
        centred_text(k, true, em, cx, cy + em * 0.36f, LayerColor{35, 28, 60, 1.f});
        return;
    }
    if (P.style == PSP_PROMPT_XBOX || P.style == PSP_PROMPT_NINTENDO) {
        static const char* kX[4] = {"A", "B", "X", "Y"}, *kN[4] = {"B", "A", "Y", "X"};   // by position: south, east, west, north
        static const LayerColor kXc[4] = {{96, 186, 64, 1.f}, {226, 72, 64, 1.f}, {64, 130, 226, 1.f}, {236, 190, 50, 1.f}};
        const bool x = P.style == PSP_PROMPT_XBOX; const std::string L = (x ? kX : kN)[pos & 3];
        disc(cx, cy, r, grey(x ? LayerColor{30, 32, 38, 0.95f} : LayerColor{52, 52, 58, 0.95f}));
        disc(cx, cy, r, grey(x ? kXc[pos & 3] : LayerColor{210, 210, 220, 0.9f}), r * 0.16f);
        centred_text(L, true, r * 1.15f, cx, cy + r * 0.42f, grey(x ? kXc[pos & 3] : LayerColor{245, 245, 250, 1.f}));
        return;
    }
    // PSP / PlayStation: the shapes in their colours on a dark button
    static const LayerColor kPs[4] = {{64, 214, 170, 1.f}, {255, 92, 104, 1.f}, {110, 160, 255, 1.f}, {240, 130, 210, 1.f}};
    const LayerColor c = grey(kPs[f]); const float s = r * 0.5f, t = r * 0.17f;
    disc(cx, cy, r, grey(LayerColor{28, 26, 44, 0.95f})); disc(cx, cy, r, LayerColor{c.r, c.g, c.b, 0.35f}, r * 0.1f);
    if (f == 0) { const float h = s * 1.1f; segs({cx, cy - h, cx + h, cy + h * 0.7f, cx + h, cy + h * 0.7f, cx - h, cy + h * 0.7f, cx - h, cy + h * 0.7f, cx, cy - h}, t, c); }
    else if (f == 1) disc(cx, cy, s * 1.05f, c, t);
    else if (f == 2) segs({cx - s, cy - s, cx + s, cy + s, cx - s, cy + s, cx + s, cy - s}, t, c);
    else segs({cx - s, cy - s, cx + s, cy - s, cx + s, cy - s, cx + s, cy + s, cx + s, cy + s, cx - s, cy + s, cx - s, cy + s, cx - s, cy - s}, t, c);
}
std::string select_word() { const PspPrompts P = psp_input_prompts(); std::string w = P.style == PSP_PROMPT_XBOX ? "VIEW" : P.style == PSP_PROMPT_NINTENDO ? "-" : P.style == PSP_PROMPT_KEYBOARD ? std::string(P.key_names[7]) : "SELECT"; return w.empty() ? std::string("SELECT") : w; }
float select_w(float h) { return std::max(h * 1.2f, text_w(select_word(), true, h * 0.62f) + h * 0.8f); }
// SELECT as the pad in use names it (a pill with its word); returns its width
float select_glyph(float x, float cy, float h) {
    const PspPrompts P = psp_input_prompts(); g_layer.note(0x53454C47u); g_layer.note(static_cast<uint64_t>(P.style));
    std::string w = P.style == PSP_PROMPT_XBOX ? "VIEW" : P.style == PSP_PROMPT_NINTENDO ? "-" : P.style == PSP_PROMPT_KEYBOARD ? std::string(P.key_names[7]) : "SELECT";
    if (w.empty()) w = "SELECT";
    const float em = h * 0.62f, pw = std::max(h * 1.2f, text_w(w, true, em) + h * 0.8f);
    if (P.style == PSP_PROMPT_KEYBOARD) rrect(x, cy - h / 2, x + pw, cy + h / 2, h * 0.2f, LayerColor{235, 236, 242, 0.95f}, LayerColor{170, 172, 186, 0.95f});
    else rrect(x, cy - h / 2, x + pw, cy + h / 2, h / 2, LayerColor{50, 52, 74, 0.95f}, LayerColor{30, 30, 50, 0.95f});
    centred_text(w, true, em, x + pw / 2, cy + em * 0.36f, P.style == PSP_PROMPT_KEYBOARD ? LayerColor{35, 28, 60, 1.f} : LayerColor{225, 225, 240, 1.f});
    return pw;
}
bool tagmenu_active(double tnow) { return g_tagmenu.on || tnow - g_tm.close_t < 0.2 || (g_tm.res_kind >= 0 && (g_tm.res_kind == 0 || tnow - g_tm.res_t < 2.2)); }
void tagmenu_draw_old() {
    const TagHudMenu& m = g_tagmenu; if (!m.on) return;
    static const char* btn[4] = {"TRIANGLE", "CIRCLE", "CROSS", "SQUARE"};
    const float y0 = 176.f, h = 40.f, bw = 104.f, gap = 6.f; const int n = std::max(1, std::min(4, static_cast<int>(m.names.size())));
    const float tw = n * bw + (n - 1) * gap, x0 = 240.f - tw / 2.f;
    g_layer.band(x0 - 6.f, y0 - 16.f, x0 + tw + 6.f, y0 + h + 4.f, [&](float, float) { return LayerColor{10, 16, 40, 0.72f}; });
    const std::string head = m.block.empty() ? std::string("TAG-IN: pick, then let go of SELECT") : "TAG-IN: " + m.block;
    shadow_text(head, true, 8.f, 240.f - text_w(head, true, 8.f) / 2.f, y0 - 5.f, m.block.empty() ? LayerColor{255, 255, 255, 1.f} : LayerColor{255, 150, 120, 1.f});
    if (m.names.empty()) { const std::string t = "nobody on the bench"; shadow_text(t, false, 8.f, 240.f - text_w(t, false, 8.f) / 2.f, y0 + 22.f, LayerColor{200, 200, 200, 1.f}); return; }
    for (int k = 0; k < n; k++) {
        const float x = x0 + k * (bw + gap); const bool lit = k == m.sel;
        g_layer.band(x, y0, x + bw, y0 + h, [&](float, float yy) { const float q = (yy - y0) / h; return lit ? LayerColor{60.f + 40.f * (1.f - q), 120.f + 50.f * (1.f - q), 230.f, 0.95f} : LayerColor{30.f, 40.f + 10.f * (1.f - q), 80.f, 0.9f}; });
        shadow_text(btn[k], true, 7.f, x + 4.f, y0 + 9.f, LayerColor{150, 200, 255, 1.f});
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
void tagmenu_draw(double tnow) {
    static const bool old = ENV_ONCE("PSPRECOMP_TAGTEAM_TAGMENU_LOOK_OLD") != nullptr;
    if (old) { tagmenu_draw_old(); return; }
    tagmenu_toast(tnow);
    const bool open = g_tagmenu.on; const float closing = open ? 0.f : static_cast<float>(tnow - g_tm.close_t) / 0.16f;
    if (!open && closing >= 1.f) return;
    const TagHudMenu& m = open ? g_tagmenu : g_tm.last;
    const float oa = static_cast<float>(tnow - g_tm.open_t), vis = open ? ease_out(oa / 0.2f) : 1.f - ease_out(closing);
    const bool blocked = !m.block.empty();
    const int n = std::min(4, static_cast<int>(m.names.size()));
    const float bw = 100.f, ch = 54.f, gap = 6.f, pad = 8.f, headh = 16.f;
    const std::string hint = blocked ? "CAN'T TAG IN: " + m.block : m.sel >= 0 ? "let go to tag in" : "pick who comes in";
    const float hint_w = blocked ? text_w(hint, true, 8.5f) + 10.f : text_w(hint, false, 7.5f);
    const float tw = n > 0 ? n * bw + (n - 1) * gap : 170.f, pw = std::max(tw, select_w(11.f) + 5.f + text_w("TAG-IN", true, 9.f) + 12.f + hint_w + 4.f);
    const float x0 = 240.f - tw / 2.f, px0 = 240.f - pw / 2.f, px1 = 240.f + pw / 2.f, y1 = 236.f - (1.f - vis) * 14.f, cy0 = y1 - pad - ch, y0 = cy0 - headh - 4.f;
    const float prev = g_layer.opacity; g_layer.opacity = prev * vis;
    const float t = static_cast<float>(tnow), pulse = 0.5f + 0.5f * std::sin(t * 5.5f);
    // the glass: translucent, a light top edge, red when no tag is allowed
    rrect(px0 - pad, y0 - pad + 2.f, px1 + pad, y1, 9.f, blocked ? LayerColor{70, 16, 22, 0.58f} : LayerColor{18, 26, 62, 0.52f}, blocked ? LayerColor{30, 8, 14, 0.48f} : LayerColor{6, 8, 22, 0.42f});
    rframe(px0 - pad, y0 - pad + 2.f, px1 + pad, y1, 9.f, 0.8f, blocked ? LayerColor{255, 90, 80, 0.55f + 0.35f * pulse} : LayerColor{140, 180, 255, 0.45f});
    g_layer.band(px0 - pad + 8.f, y0 - pad + 2.6f, px1 + pad - 8.f, y0 - pad + 3.3f, [&](float x, float) { const float d = std::fabs(x - 240.f) / (pw / 2.f + pad); return LayerColor{255, 255, 255, 0.35f * (1.f - d * d)}; });
    // header: [SELECT] TAG-IN   ...   hint / CAN'T TAG IN: reason
    float hx = px0; const float hy = y0 + headh / 2.f - 2.f;
    hx += select_glyph(hx, hy, 11.f) + 5.f;
    shadow_text("TAG-IN", true, 9.f, hx, hy + 3.4f, LayerColor{255, 255, 255, 1.f}); hx += text_w("TAG-IN", true, 9.f) + 8.f;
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
        const ResGeo* o = nullptr; for (const ResGeo& r : g_res_geo) if (!code.empty() && r.code == code) { o = &r; break; }
        if (!o && !g_res_geo.empty()) o = &g_res_geo.front();
        const float e = open ? ease_out((oa - 0.035f * k) / 0.3f) : 1.f - ease_out(closing);
        const float x = x0 + k * (bw + gap), lit = selpos >= 0.f ? std::max(0.f, 1.f - std::fabs(selpos - k)) : 0.f;
        const bool kb = blocked || (ks < m.blocked.size() && !m.blocked[ks].empty());
        const float ty = cy0 - 3.f * lit;
        const float ox = o ? o->x : x + bw / 2.f - 20.f, oy = o ? o->y : ty + ch / 2.f - 5.f, ow = o ? o->w : 40.f, oh = o ? o->h : 10.f;
        const float rx0 = ox + (x - ox) * e, ry0 = oy + (ty - oy) * e, rx1 = rx0 + ow + (bw - ow) * e, ry1 = ry0 + oh + (ch - oh) * e;
        const float cp = g_layer.opacity; g_layer.opacity = prev * std::clamp(0.4f + e, 0.f, 1.f);
        LayerColor top = kb ? LayerColor{60, 54, 62, 0.5f} : LayerColor{40.f + 40.f * lit, 60.f + 70.f * lit, 120.f + 110.f * lit, 0.5f + 0.3f * lit};
        LayerColor bot = kb ? LayerColor{26, 22, 28, 0.5f} : LayerColor{14.f + 20.f * lit, 20.f + 40.f * lit, 50.f + 80.f * lit, 0.48f + 0.3f * lit};
        if (lit > 0.01f && !kb && e > 0.95f) for (int g = 3; g >= 1; g--) rframe(rx0 - g * 1.2f, ry0 - g * 1.2f, rx1 + g * 1.2f, ry1 + g * 1.2f, 7.f + g, 1.2f, LayerColor{120, 200, 255, (0.12f + 0.1f * pulse) * lit});
        rrect(rx0, ry0, rx1, ry1, 2.f + 5.f * e, top, bot);
        rframe(rx0, ry0, rx1, ry1, 2.f + 5.f * e, 0.8f, kb ? LayerColor{255, 90, 80, 0.5f} : LayerColor{255.f, 255.f, 255.f, 0.25f + 0.65f * lit});
        // the face strip: from the reserve's size to its place on the card
        const float fx0 = rx0 + (24.f * e), fy0 = ry0 + 4.f * e, fw = ow + (bw - 28.f - ow) * e, fh = oh + (14.f - oh) * e;
        draw_face(code, fx0, fy0, fw, fh, kb ? 0.45f : 1.f, false);
        g_layer.opacity = prev * std::clamp((e - 0.55f) / 0.45f, 0.f, 1.f);   // the card's words come in at the end of the morph
        g_layer.band(rx0 + 6.f, ry0 + 1.2f, rx1 - 6.f, ry0 + 1.8f, [&](float, float) { return LayerColor{255, 255, 255, 0.18f + 0.2f * lit}; });
        face_glyph(k, rx0 + 12.f, ry0 + 12.f, 8.f, kb);
        if (kb) segs({rx0 + 5.f, ry0 + 5.f, rx0 + 19.f, ry0 + 19.f, rx0 + 5.f, ry0 + 19.f, rx0 + 19.f, ry0 + 5.f}, 1.6f, LayerColor{255, 70, 60, 0.95f});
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

}  // namespace
// 16 Dec (menu redesign): the face strips for the online menus (tagteam_menu.cpp draws them on its own layer); mirrored = the strip facing the other way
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
    g_tagmenu = m; }
void tagteam_hud_team_cd(float l, int ls, float r, int rs) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_bigcd[0] = l; g_bigcd_s[0] = ls; g_bigcd[1] = r; g_bigcd_s[1] = rs; }
void tagteam_hud_tagmenu_result(int kind, const std::string& text) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    if (kind == 0 && g_tm.res_kind == 0 && g_tm.res_text == text) return;
    g_tm.res_kind = kind; g_tm.res_text = text; g_tm.res_t = now_s(); }
void tagteam_hud_notice(const std::string& text, int kind, float secs) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    const double t = now_s();
    for (const Notice& n : g_notices) if (n.text == text && n.until > t) return;   // the same message is not stacked twice
    g_notices.push_back({text, kind, t + secs, t});
    if (g_notices.size() > 6) g_notices.erase(g_notices.begin());
}
void tagteam_hud_hp_hit(const TagHudHit& h) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    if (hpdmg_mode() <= 0 || h.dmg <= 0) return;
    g_hits.push_back({h, now_s()});
    if (g_hits.size() > 24) g_hits.erase(g_hits.begin());
}
void tagteam_hud_big_panels(uint32_t l, uint32_t r) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_big[0] = l; g_big[1] = r; }
void tagteam_hud_clear() { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_hits.clear(); g_notices.clear(); g_banner.clear(); }

void tagteam_hud_set_banner(const std::string& t) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_banner = t; }
void tagteam_hud_spectate(const std::string& t) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_spec_label = t; }
void tagteam_hud_overhead(const std::vector<TagHudOverhead>& bars, int style, bool hide_panels) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_overhead = bars; g_overhead_style = style; g_hide_panels = hide_panels; }
void tagteam_hud_set_ram(const uint8_t* rdram) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_hud_ram = rdram; }
void tagteam_hud_set_intro(bool r) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_intro_running = r; }
void tagteam_hud_set_top_fn(float (*fn)(uint32_t)) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex()); g_top_fn = fn; }
void tagteam_hud_lockind(const TagHudLockInd& li) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    const double t = now_s();
    // Spectating (the human is out for good, the label is up): a lock-on of the fighter he watches is not his own, so no screen pulse and no flash on the indicators
    // (view only; they re-fired all the time in a 4-way FFA and every one forced the whole layer to be rastered: ~4x the layer cost). PSPRECOMP_TAGTEAM_SPECFX_OLD=1: old.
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
// ---- View smoothing (26 Nov, hudsmooth) ----
// The HUD is drawn once per rendered frame, but the fighters' positions in guest memory change only on gameplay frames (30 Hz) while the 3D
// view the points are projected with (ge_draw_last_view_proj) is the frame-interpolated one of the last list the renderer drew. A marker on
// a fighter moved with the interpolated camera and stepped with the fighter: at 120 fps it crawled back 3 frames and jumped on the 4th.
// A fighter's position is now blended the way the renderer blends the scene: between its positions at the gameplay frame before the list's
// and the list's own, by the list's phase (ge_draw_last_view_proj_tag). Animation phases (pulse, bob) run on a clock that advances by
// the elapsed frame time x the battle's slow-motion rate. View only. PSPRECOMP_TAGTEAM_HUDSMOOTH_OLD=1 = the old behaviour.
struct PosRec { uint32_t gen; float p[3]; };
std::map<uint32_t, std::vector<PosRec>> g_poshist;   // per actor: its position at the last few gameplay frames (oldest first)
uint32_t g_view_gen = 0; bool g_view_on = false;     // the gameplay frame the frame being drawn belongs to (tagteam_hud_view)
float g_anim_t = 0.f, g_anim_rate = 1.f; double g_anim_wall = -1.0;
bool smooth_old() { static const bool o = ENV_ONCE("PSPRECOMP_TAGTEAM_HUDSMOOTH_OLD") != nullptr; return o; }
int smooth_mode() { static const int m = [] { const char* e = ENV_ONCE("PSPRECOMP_INTERP"); return e && e[0] ? std::atoi(e) : 1; }(); return m; }   // the renderer's own switch: 0 off, 2 extrapolate
bool raw_pos(uint32_t actor, float p[3]) {
    if (!g_hud_ram || !actor) return false;
    std::memcpy(p, g_hud_ram + psp_off((actor + 0x80u)), 12);
    return true;
}
void track_pos(uint32_t actor) {   // once per frame for every actor the HUD follows: records its position under this gameplay frame
    if (!g_view_on || smooth_old()) return;
    PosRec r; r.gen = g_view_gen; if (!raw_pos(actor, r.p)) return;
    auto& h = g_poshist[actor];
    if (!h.empty() && h.back().gen == r.gen) { std::memcpy(h.back().p, r.p, 12); return; }
    if (!h.empty() && h.back().gen > r.gen) h.clear();   // a new battle: the numbering restarted
    h.push_back(r); if (h.size() > 8) h.erase(h.begin());
}
}  // namespace
bool tagteam_hud_pos(uint32_t actor, float p[3]) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    if (!raw_pos(actor, p)) return false;
    if (!g_view_on || smooth_old() || smooth_mode() == 0) return true;
    uint32_t rg = 0; float ph = -1.f;
    if (!ge_draw_last_view_proj_tag(&rg, &ph) || !(ph > -1.0f)) return true;
    track_pos(actor);
    auto it = g_poshist.find(actor); if (it == g_poshist.end()) return true;
    const std::vector<PosRec>& h = it->second;
    const PosRec* cur = nullptr; const PosRec* prv = nullptr;
    for (const PosRec& r : h) { if (r.gen == rg) cur = &r; else if (r.gen + 1 == rg) prv = &r; }
    if (!cur) return true;                       // that list's gameplay frame is not recorded (too old / not followed then): the newest position
    std::memcpy(p, cur->p, 12);
    if (!prv) return true;
    const float dx = cur->p[0] - prv->p[0], dy = cur->p[1] - prv->p[1], dz = cur->p[2] - prv->p[2];
    if (dx * dx + dy * dy + dz * dz > 9.0f) return true;   // a teleport (the renderer does not blend over 3 m either)
    const float t = smooth_mode() == 2 ? 1.0f + ph : ph;
    for (int i = 0; i < 3; i++) p[i] = prv->p[i] + (cur->p[i] - prv->p[i]) * t;
    return true;
}
void tagteam_hud_follow_target(uint32_t actor, bool has_target) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());   // the lock-on ring's target: its position for this gameplay frame and the one before go to the renderer (psp_ge_draw.cpp)
    static uint32_t s_last = 0;
    if (!g_view_on || smooth_old()) { s_last = 0; return; }
    if (!actor) { s_last = 0; if (has_target) ge_draw_set_follow_world(g_view_gen, nullptr, nullptr); return; }
    if (actor != s_last) { g_poshist.erase(actor); s_last = actor; }   // a new target (fighter -> core -> fighter): no earlier position is blended with, the history starts here
    track_pos(actor);
    auto it = g_poshist.find(actor); if (it == g_poshist.end() || it->second.empty() || it->second.back().gen != g_view_gen) return;
    const std::vector<PosRec>& h = it->second; const PosRec& c = h.back();
    const PosRec* pv = h.size() >= 2 && h[h.size() - 2].gen + 1 == c.gen ? &h[h.size() - 2] : nullptr;
    ge_draw_set_follow_world(c.gen, pv ? pv->p : nullptr, c.p);
}
void tagteam_hud_view(bool on, uint32_t gen, float slow_rate) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    g_view_on = on; g_view_gen = gen; g_anim_rate = std::clamp(slow_rate, 0.f, 1.f);
}
namespace {
// One bar over a fighter's head (2.05 m above the feet): the retail HP bar's colours on a dark plate, the target's bravery above it.
void overhead_bar(const TagHudOverhead& o) {
    if (!g_hud_ram || !o.actor) return;
    float pos[3]; if (!tagteam_hud_pos(o.actor, pos)) return;
    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) || std::fabs(pos[0]) > 1000.f || std::fabs(pos[2]) > 1000.f) return;   // (a fighter parked away from the stage)
    const float head[3] = {pos[0], pos[1] + top_of(o.actor), pos[2]};
    float x, y; if (!tagteam_fx_project(head, x, y)) return;
    if (g_overhead_style == 3) return;   // the game's own panels, half size (tagteam.cpp npanel)
    if (g_overhead_style == 2) {   // the mini status panel: 64 x 19 above the head, the target's at 150 / 256 of full strength, the others at 70 / 256 (plugin v0.61)
        const float w = 64.f, h = 19.f, x0 = x - w * 0.5f, y0 = y - h;
        if (x0 + w < 0.f || x0 > 480.f || y0 + h < 0.f || y0 > 272.f) return;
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
    // Every enemy gets the same full bar and its bravery (user: "every enemy should have it"); the lock target's is a little brighter and drawn last.
    const float w = 36.f, a = o.target ? 1.f : 0.55f;   // the other enemies more see-through (user: "the sub target should be more transparent")
    if (x < -w || x > 480.f + w || y < 0.f || y > 272.f) return;
    const float x0 = x - w * 0.5f;
    g_layer.band(x0 - 1.f, y - 1.f, x0 + w + 1.f, y + 4.2f, [&](float, float) { return LayerColor{14, 16, 40, 0.7f * a}; });
    hp_bar(x0, y, w, static_cast<float>(o.hp) / static_cast<float>(std::max(1, o.hp_max)), false, a);
    if (o.brv >= 0) {
        const std::string b = std::to_string(o.brv);
        shadow_text(b, true, 7.f, x - text_w(b, true, 7.f) * 0.5f, y - 2.f, o.target ? LayerColor{255, 236, 170, a} : LayerColor{235, 225, 200, a});
    }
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
// ---- lock-on indicator: who has the player as their target ----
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
void lockind_draw(double tnow) {
    const TagHudLockInd& li = g_lockind;
    if (li.by.empty() || !li.me) return;
    const double anim = smooth_old() ? tnow : static_cast<double>(g_anim_t);   // pulse and bob: the clock that follows the game's slow motion
    const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(anim * 6.0));
    // -- on each enemy that is locked on: an eye over its head (above the overhead bar when there is one); off to the side of the screen: at the edge
    for (uint32_t a : li.by) {
        float pos[3]; if (!world_pos(a, pos)) continue;
        const float head[3] = {pos[0], pos[1] + top_of(a), pos[2]};
        float x, y; if (!tagteam_fx_project(head, x, y)) continue;
        static const float up[4] = {7.f, 19.f, 30.f, 23.f};   // above: nothing / the HP bar + BRV / the mini panel / the PPSSPP panel
        const float dy = up[std::clamp(li.oh_style, 0, 3)];
        float ex = x, ey = y - dy; bool edge = false;
        if (ex < 12.f) { ex = 12.f; edge = true; } else if (ex > 468.f) { ex = 468.f; edge = true; }
        if (ey < 30.f) ey = 30.f;
        if (ey > 252.f) { ey = 252.f; edge = true; }
        const float age = lock_age(a, tnow), fl = age < 0.6f ? 1.f - age / 0.6f : 0.f;
        const float pop = age < 0.18f ? 1.35f - 0.35f * (age / 0.18f) : 1.f;
        if (ENV_ONCE("PSPRECOMP_TAGTEAM_LOCKIND_DBG")) {   // test aid: a small green cross where the enemy's body centre (0.9 m up) projects: the retail lock-on ring should be centred on it
            const float bc[3] = {pos[0], pos[1] + 0.9f, pos[2]}; float bx, by; if (tagteam_fx_project(bc, bx, by)) { g_layer.band(bx - 4.f, by - 0.5f, bx + 4.f, by + 0.5f, [&](float, float) { return LayerColor{80, 255, 80, 1.f}; }); g_layer.band(bx - 0.5f, by - 4.f, bx + 0.5f, by + 4.f, [&](float, float) { return LayerColor{80, 255, 80, 1.f}; }); }
        }
        eye_icon(ex, ey, (edge ? 12.f : 14.f) * pop, edge ? 0.8f : 0.95f, pulse, fl);
    }
    // -- on the player: a pulsing red-orange chevron over its head, "xN" with more than one (no floor ring: removed 25 Nov, user)
    float me[3]; if (!world_pos(li.me, me)) return;
    const float head[3] = {me[0], me[1] + top_of(li.me) + 0.3f, me[2]};
    float hx, hy; const bool ok_head = tagteam_fx_project(head, hx, hy);
    if (ok_head && hx > -20.f && hx < 500.f && hy > -20.f && hy < 292.f) {
        const float bob = 1.5f * static_cast<float>(std::sin(anim * 5.0)), cx = hx, tipy = hy + bob, wd = 10.f, ht = 8.f, th = 4.8f;   // a V (pointing down at the player): its centre is the lowest
        const float a = 0.95f;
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
        if (li.by.size() > 1) {
            const std::string s = "x" + std::to_string(li.by.size());
            shadow_text(s, true, 9.f, cx + wd + 4.f, tipy - 3.f, LayerColor{255, 214, 150, 1.f});
        }
    }
}
}  // namespace

void tagteam_hud_draw(const std::vector<TagHudFighter>& fighters, const std::vector<TagHudReserve>& reserves) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    g_fighters = fighters; g_reserves = reserves;
    // 16 Dec (device test: "reserve hud is flashing sometimes"; the KO-order log of the rows did not change): every change of the rows the HUD gets, from any
    // path, and every hide that drops shown rows, with the time, so a device log shows a flip (PSPRECOMP_TAGTEAM_LOG=1)
    static const bool lg = ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") != nullptr;
    if (lg) { static std::string last; std::string now; for (const TagHudReserve& r : reserves) { now += r.side ? " R" : " L"; now += std::to_string(r.team) + ":"; for (const std::string& n : r.names) now += " " + n; }
        if (now != last) { last = now; std::fprintf(stderr, "[RESHUD] %.2f s rows:%s\n", now_s(), now.empty() ? " (none)" : now.c_str()); } }
}
void tagteam_hud_hide() { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_LOG") && !g_reserves.empty()) std::fprintf(stderr, "[RESHUD] %.2f s hide (the rows dropped)\n", now_s()); g_tagmenu = TagHudMenu(); g_bigcd[0] = g_bigcd[1] = -1.f; g_cd_was.clear(); g_cd_ready.clear(); g_hits.clear(); g_fighters.clear(); g_reserves.clear(); g_overhead.clear(); g_banner.clear(); g_spec_label.clear(); g_notices.clear(); g_lockind = TagHudLockInd(); g_lock_new.clear(); g_vig_t0 = -10.0; }

bool tagteam_fx_draw(dissidia::MenuLayer& layer);   // tagteam_fx.cpp

// once per frame: the HUD and the effects on the game layer
namespace {
std::map<std::string, double> g_lap_acc;   // PSPRECOMP_TTPROF: every lap's total ms
struct Lap {   // PSPRECOMP_TAGTEAM_HITCH: where a slow layer frame spends its time
    std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now(); bool on = ENV_ONCE("PSPRECOMP_TAGTEAM_HITCH") != nullptr || ENV_ONCE("PSPRECOMP_TTPROF") != nullptr; std::string acc;
    void lap(const char* n) { if (!on) return; const auto now = std::chrono::steady_clock::now(); const double ms = std::chrono::duration<double, std::milli>(now - t).count(); t = now; g_lap_acc[n] += ms; if (ms >= 3.0) { char b[64]; std::snprintf(b, sizeof b, " %s=%.1f", n, ms); acc += b; } }
    ~Lap() { if (on && !acc.empty()) std::fprintf(stderr, "[LAYERLAP]%s\n", acc.c_str()); }
};
}
std::recursive_mutex& tagteam_hud_mutex() { static std::recursive_mutex* m = new std::recursive_mutex; return *m; }
void tagteam_hud_lap_report(int frames) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());   // PSPRECOMP_TTPROF: layer frame laps, ms per frame
    std::fprintf(stderr, "[TTPROF] layer laps ms/frame:"); for (auto& kv : g_lap_acc) std::fprintf(stderr, " %s=%.3f", kv.first.c_str(), kv.second / std::max(1, frames)); std::fprintf(stderr, "\n"); g_lap_acc.clear();
}
void tagteam_layer_frame(bool in_battle) { std::lock_guard<std::recursive_mutex> hl_(tagteam_hud_mutex());
    Lap L;
    if (!in_battle) { tagteam_hud_hide(); }
    const double tnow = now_s();
    if (in_battle && ENV_ONCE("PSPRECOMP_TAGTEAM_VIG_TEST") && tnow - g_vig_t0 > 0.2) { g_vig_t0 = tnow - 0.08; g_vig_str = 1.f; g_vig_dur = 3.0; g_vig_side = 0; }   // test aid: the lock-on pulse held at its peak
    { const double dt = g_anim_wall < 0 ? 0.0 : std::min(0.1, std::max(0.0, tnow - g_anim_wall)); g_anim_wall = tnow; g_anim_t += static_cast<float>(dt * g_anim_rate); }
    for (const TagHudOverhead& o : g_overhead) track_pos(o.actor);
    if (g_lockind.me) { track_pos(g_lockind.me); for (uint32_t a : g_lockind.by) track_pos(a); }
    g_notices.erase(std::remove_if(g_notices.begin(), g_notices.end(), [&](const Notice& n) { return n.until <= tnow; }), g_notices.end());
    g_hits.erase(std::remove_if(g_hits.begin(), g_hits.end(), [&](const HitRec& r) { return tnow - r.t0 >= kFeedLife + 0.1; }), g_hits.end());
    int pm_sel = 0; const int pm = dissidia_ttnet_pause_menu(&pm_sel);
    const bool any = pm != 0 || !g_fighters.empty() || !g_hits.empty() || !g_reserves.empty() || !g_overhead.empty() || !g_lockind.by.empty() || vig_active(tnow) || !g_banner.empty() || !g_spec_label.empty() || !g_notices.empty() || tagmenu_active(tnow) || g_bigcd[0] > 0.f || g_bigcd[1] > 0.f || !g_cd_ready.empty();
    // Widescreen: the canvas spans the whole picture and the 480 wide layout is shifted to its middle (as the runtime centred the old 480 canvas),
    // so the lock-on pulse can reach the real screen corners (PSPRECOMP_TAGTEAM_VIG_WIDE_OLD=1: the 480 canvas)
    static const bool vig_wide_old = ENV_ONCE("PSPRECOMP_TAGTEAM_VIG_WIDE_OLD") != nullptr;
    const float canvas_w = (!vig_wide_old && ge_draw_widescreen()) ? static_cast<float>(std::max(480, ge_draw_widescreen_width())) : 480.f;
    g_layer.design_w = static_cast<int>(canvas_w); g_pic_shift = (canvas_w - 480.f) * 0.5f; g_pic_w = canvas_w;
    if (ENV_ONCE("PSPRECOMP_TAGTEAM_LOG")) { static float l0 = -1e9f, l1 = -1e9f; const float d0 = spread_dx(0), d1 = spread_dx(1); if (d0 != l0 || d1 != l1) { l0 = d0; l1 = d1; std::fprintf(stderr, "[TTSPREAD] side panels / reserves moved by %.1f (left) %.1f (right), canvas %.0f wide\n", d0, d1, canvas_w); } }
    L.lap("prep"); g_layer.begin(std::max(2, psp_sddialog::output_scale())); L.lap("begin");
    g_layer.set_shift(g_pic_shift);
    if (any) {
        for (const TagHudOverhead& o : g_overhead) if (!o.target) overhead_bar(o);   // (under the panels; the target's bar last, on top of the others)
        for (const TagHudOverhead& o : g_overhead) if (o.target) overhead_bar(o);
        L.lap("overhead"); int row[2] = {0, 0};
        for (const TagHudFighter& f : g_fighters) {
            if (g_hide_panels || g_intro_running) break;   // (not in the banters / intro) Settings > Debug > Hide Tag Team UI
            const int s = f.side != 0;
            const bool g = f.ex >= 0.f || f.assist >= 0.f;   // with the gauges a panel is 31 high (rows 34 apart) and its EX tube sits outside it
            // Smaller and a little see-through (user, 22 Nov: "the side HUD is too big and distracting"): the stack is zoomed to kSideZoom about the
            // panels' outer bottom corner (above the retail big panel), so it keeps its place at the screen edge.
            constexpr float kSideZoom = 0.68f;
            g_layer.set_zoom(kSideZoom, s == 0 ? 0.f : 480.f, 173.f); g_layer.opacity = 0.85f; g_layer.set_shift(g_pic_shift + spread_dx(s));
            panel(f, s == 0 ? (g ? 9.f : 4.f) : 480.f - (g ? 9.f : 4.f) - 112.f, 142.f - (g ? 34.f : 27.f) * row[s]++, tnow);
            g_layer.set_zoom(1.f, 0.f, 0.f); g_layer.opacity = 1.f; g_layer.set_shift(g_pic_shift);
        }
        L.lap("panels"); g_layer.set_shift(0.f); vig_draw(tnow); g_layer.set_shift(g_pic_shift); L.lap("vig"); lockind_draw(tnow); L.lap("lockind");
        L.lap("panels"); g_res_geo.clear(); { int row[2] = {0, 0}; for (const TagHudReserve& r : g_reserves) { const float op = g_layer.opacity; if (g_tagmenu.on && r.side == 0 && !ENV_ONCE("PSPRECOMP_TAGTEAM_TAGMENU_LOOK_OLD")) g_layer.opacity = 0.3f; g_layer.set_shift(g_pic_shift + spread_dx(r.side)); reserve(r, row[r.side != 0]++, tnow); g_layer.set_shift(g_pic_shift); g_layer.opacity = op; } } L.lap("reserves");
        if (hpdmg_mode() > 0 && !g_hits.empty()) {   // fighters on the retail big panels (bottom corners, number beside the BRV): ours sits next to the retail pulse
            for (int s = 0; s < 2; s++) {
                bool small = false; for (const TagHudFighter& f : g_fighters) if (f.id == g_big[s]) small = true;
                if (!small) hit_numbers_at(g_big[s], tnow, s == 0 ? 148.f : 332.f, 243.f, s != 0, 14.f, 9.f);   // (was 11)
            }
            hit_floating(tnow);
            { float top = 0.f; for (const Notice& n : g_notices) if (n.kind != 0) top += 19.f; hit_feed(tnow, top); }
        }
        L.lap("hits"); if (!g_hide_panels && !g_intro_running) { cd_ring(g_big[0] ? g_big[0] : 1u, g_bigcd[0], g_bigcd_s[0], 186.f, 214.f, tnow); cd_ring(g_big[1] ? g_big[1] : 2u, g_bigcd[1], g_bigcd_s[1], 294.f, 214.f, tnow); } tagmenu_draw(tnow); if (!g_banner.empty()) banner(g_banner); if (!g_spec_label.empty()) banner(g_spec_label, 8.f, g_banner.empty() ? 46.f : 70.f); L.lap("banner");
        { float yd = 70.f, yj = 0.f;   // falls under the join banner, job powers along the top edge
          for (const Notice& n : g_notices) { if (n.kind == 0) { notice(n, yd, tnow); yd += 13.f; } else { notice(n, yj, tnow); yj += 19.f; } } }
    }
    if (pm) pause_menu(pm, pm_sel);
    L.lap("notices"); const bool fx = tagteam_fx_draw(g_layer); L.lap("fx");
    if (!any && !fx) { if (g_layer_shown) { g_layer.clear(); g_layer_shown = false; } return; }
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
