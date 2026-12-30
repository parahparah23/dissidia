// The animated settings screen (SettingsView, see psp_savedata_dialog.h). Included at the end of psp_savedata_dialog.cpp so it can
// use that file's painter, fonts and theme; nothing here is used by anything else.
//
// Look: the game's menu language. Lavender filigree background, silver chevron bars, a royal-blue selection bar with a gold marker, navy
// header tabs and hint bar, gold corner ornaments, Cinzel headings. When a game theme is installed its background, button glyphs, fonts
// and corner ornaments are used; the rest is drawn procedurally so it scales to any row height.

namespace {

const SetRect R_BACK{392, 8, 78, 20};
// The panels of a 480 x 272 canvas; a taller canvas (Canvas::dh, the settings screen on a tall window) stretches them: the category list
// and the settings list grow, the description panel grows a little and moves down, the hint bar stays at the bottom (layout_for).
const SetRect R0_SIDE{10, 43, 108, 201};
const SetRect R0_LIST{126, 43, 344, 138};
const SetRect R0_DETAIL{126, 186, 344, 59};   // four lines: 7 of 8 descriptions fit whole, the rest open (help_open_)
// without the category sidebar (SetScene::hide_side) the list and the description panel take its place
const SetRect R0_LIST_W{10, 43, 460, 138};
const SetRect R0_DETAIL_W{10, 186, 460, 59};
const SetRect R0_FOOT{10, 249, 460, 21};
SetRect R_SIDE = R0_SIDE, R_LIST = R0_LIST, R_DETAIL = R0_DETAIL, R_LIST_W = R0_LIST_W, R_DETAIL_W = R0_DETAIL_W, R_FOOT = R0_FOOT;
int g_layout_dh = SCREEN_H;
void layout_for(int dh) {
    g_layout_dh = dh;
    const float ex = float(dh - SCREEN_H), el = ex, ed = 0.f;   // extra height: all to the list (the description opens over it when it needs more)
    R_SIDE = R0_SIDE; R_SIDE.h += ex;
    R_LIST = R0_LIST; R_LIST.h += el;
    R_LIST_W = R0_LIST_W; R_LIST_W.h += el;
    R_DETAIL = R0_DETAIL; R_DETAIL.y += el; R_DETAIL.h += ed;
    R_DETAIL_W = R0_DETAIL_W; R_DETAIL_W.y += el; R_DETAIL_W.h += ed;
    R_FOOT = R0_FOOT; R_FOOT.y += ex;
}
// Ten rows on a 272 canvas; touch keeps the taller rows (a finger needs them). Set per frame in SettingsView::render.
float ROW_PITCH = 15.5f, HEAD_H = 12.5f;
constexpr float LIST_PAD = 3.f, DETAIL_BODY_Y = 18.5f, DETAIL_LINE_H = 9.5f;

const Col C_INK = rgb(30, 38, 150), C_DIM = rgb(104, 112, 172), C_NAVY = rgb(26, 28, 88), C_RED = rgb(176, 44, 70);
const Col C_SILVER = rgb(206, 210, 234), C_WHITE = rgb(255, 255, 255);

inline float ease_out(float t) { t = clamp01(t); return 1.f - (1.f - t) * (1.f - t) * (1.f - t); }
inline float ease_io(float t) { t = clamp01(t); return t * t * (3.f - 2.f * t); }
inline float seg(float p, float lo, float hi) { return ease_out((p - lo) / (hi - lo)); }
inline Col with_a(Col c, float a) { c.a *= a; return c; }
inline Col col_mix(Col a, Col b, float t) { return mix(a, b, clamp01(t)); }

// Category icons, drawn on a 12x12 unit cell centred on (cx, cy).
void draw_icon(Painter& P, int icon, float cx, float cy, Col k) {
    const float t = 0.8f;
    switch (icon) {
    case 0:   // display: a screen on a stand
        P.rrect(cx - 5.5f, cy - 4.5f, 11.f, 7.5f, 1.2f, k);
        P.rrect(cx - 4.6f, cy - 3.6f, 9.2f, 5.7f, 0.8f, Col{k.r * 0.2f + 0.7f, k.g * 0.2f + 0.7f, k.b * 0.1f + 0.85f, 0.f});
        P.segment(cx, cy + 3.f, cx, cy + 5.f, t, k);
        P.segment(cx - 3.f, cy + 5.2f, cx + 3.f, cy + 5.2f, t, k);
        break;
    case 1: {   // graphics: a cut crystal
        Poly d; d.add(cx, cy - 6.f); d.add(cx + 5.f, cy - 1.5f); d.add(cx, cy + 6.f); d.add(cx - 5.f, cy - 1.5f);
        P.poly(d, 0.f, k);
        const Col hi = with_a(C_WHITE, 0.75f);
        P.segment(cx - 5.f, cy - 1.5f, cx + 5.f, cy - 1.5f, 0.45f, hi);
        P.segment(cx - 1.8f, cy - 1.5f, cx, cy - 6.f, 0.45f, hi);
        P.segment(cx + 1.8f, cy - 1.5f, cx, cy - 6.f, 0.45f, hi);
        P.segment(cx - 1.8f, cy - 1.5f, cx, cy + 6.f, 0.45f, hi);
        P.segment(cx + 1.8f, cy - 1.5f, cx, cy + 6.f, 0.45f, hi);
        break;
    }
    case 2:   // image: a sun
        P.ring(cx, cy, 2.6f, 1.5f, k);
        for (int i = 0; i < 8; ++i) {
            const float a = float(i) * 0.7853982f;
            P.segment(cx + std::cos(a) * 4.4f, cy + std::sin(a) * 4.4f, cx + std::cos(a) * 6.f, cy + std::sin(a) * 6.f, 0.55f, k);
        }
        break;
    case 3: {   // effects: a four-point sparkle
        Poly s;
        s.add(cx, cy - 6.5f); s.add(cx + 1.5f, cy - 1.5f); s.add(cx + 6.5f, cy); s.add(cx + 1.5f, cy + 1.5f);
        s.add(cx, cy + 6.5f); s.add(cx - 1.5f, cy + 1.5f); s.add(cx - 6.5f, cy); s.add(cx - 1.5f, cy - 1.5f);
        P.poly(s, 0.f, k);
        break;
    }
    case 4:   // controls: a pad
        P.rrect(cx - 6.f, cy - 3.2f, 12.f, 7.f, 3.2f, k);
        P.segment(cx - 3.6f, cy - 0.2f, cx - 1.2f, cy - 0.2f, 0.5f, C_WHITE);
        P.segment(cx - 2.4f, cy - 1.4f, cx - 2.4f, cy + 1.f, 0.5f, C_WHITE);
        P.ring(cx + 2.4f, cy - 1.f, 0.5f, 0.9f, C_WHITE);
        P.ring(cx + 4.2f, cy + 0.6f, 0.5f, 0.9f, C_WHITE);
        break;
    case 5:   // network: a globe
        P.ring(cx, cy, 5.2f, 1.f, k);
        P.ring(cx, cy, 2.3f, 0.8f, Col{k.r, k.g, k.b, k.a * 0.9f});
        P.segment(cx - 5.2f, cy, cx + 5.2f, cy, 0.4f, k);
        P.segment(cx, cy - 5.2f, cx, cy + 5.2f, 0.4f, k);
        break;
    case 6:   // cloud
        P.rrect(cx - 6.f, cy - 0.5f, 12.f, 5.f, 2.5f, k);
        P.rrect(cx - 3.6f, cy - 4.2f, 6.f, 6.f, 3.f, k);
        P.rrect(cx + 0.4f, cy - 3.f, 5.f, 5.f, 2.5f, k);
        break;
    case 7:   // system: a gear
        for (int i = 0; i < 8; ++i) {
            const float a = float(i) * 0.7853982f;
            P.segment(cx + std::cos(a) * 4.4f, cy + std::sin(a) * 4.4f, cx + std::cos(a) * 6.2f, cy + std::sin(a) * 6.2f, 1.1f, k);
        }
        P.ring(cx, cy, 3.6f, 2.1f, k);
        break;
    case 8:   // drivers: a chip
        P.rrect(cx - 3.8f, cy - 3.8f, 7.6f, 7.6f, 1.2f, k);
        for (int i = -1; i <= 1; ++i) {
            P.segment(cx + float(i) * 2.6f, cy - 6.f, cx + float(i) * 2.6f, cy - 3.8f, 0.45f, k);
            P.segment(cx + float(i) * 2.6f, cy + 3.8f, cx + float(i) * 2.6f, cy + 6.f, 0.45f, k);
            P.segment(cx - 6.f, cy + float(i) * 2.6f, cx - 3.8f, cy + float(i) * 2.6f, 0.45f, k);
            P.segment(cx + 3.8f, cy + float(i) * 2.6f, cx + 6.f, cy + float(i) * 2.6f, 0.45f, k);
        }
        break;
    case 10:  // mods: building blocks, one lifted out
        P.rrect(cx - 6.f, cy - 1.f, 5.6f, 5.6f, 0.9f, k);
        P.rrect(cx - 0.2f, cy - 1.f, 5.6f, 5.6f, 0.9f, k);
        P.rrect(cx - 6.f, cy + 4.9f - 0.6f, 5.6f, 2.2f, 0.9f, Col{k.r, k.g, k.b, k.a * 0.55f});
        P.rrect(cx - 3.2f, cy - 6.6f, 5.6f, 5.0f, 0.9f, k);
        break;
    case 11: {   // saves: a memory card (outline with a cut corner), its label and contacts; one colour, so it reads selected or not
        const float x0 = cx - 4.6f, x1 = cx + 4.6f, y0 = cy - 6.f, y1 = cy + 6.f;
        P.segment(x0, y0, x1 - 2.4f, y0, t, k);
        P.segment(x1 - 2.4f, y0, x1, y0 + 2.4f, t, k);
        P.segment(x1, y0 + 2.4f, x1, y1, t, k);
        P.segment(x1, y1, x0, y1, t, k);
        P.segment(x0, y1, x0, y0, t, k);
        P.rrect(cx - 2.9f, cy - 3.6f, 5.2f, 3.4f, 0.6f, k);
        for (int i = 0; i < 3; ++i) P.segment(cx - 2.4f + float(i) * 2.4f, cy + 1.9f, cx - 2.4f + float(i) * 2.4f, cy + 4.2f, 0.55f, k);
        break;
    }
    case 12:  // cheats: a key
        P.ring(cx - 2.8f, cy, 2.6f, 1.1f, k);
        P.segment(cx - 0.2f, cy, cx + 5.4f, cy, 1.1f, k);
        P.segment(cx + 3.6f, cy, cx + 3.6f, cy + 2.6f, 0.9f, k);
        P.segment(cx + 5.2f, cy, cx + 5.2f, cy + 2.0f, 0.9f, k);
        break;
    default:  // debug: a bug
        P.rrect(cx - 2.8f, cy - 3.2f, 5.6f, 8.f, 2.8f, k);
        P.rrect(cx - 1.8f, cy - 5.6f, 3.6f, 3.f, 1.6f, k);
        for (int i = -1; i <= 1; ++i) {
            P.segment(cx - 2.8f, cy + float(i) * 2.6f + 0.6f, cx - 5.8f, cy + float(i) * 3.2f + 0.6f, 0.45f, k);
            P.segment(cx + 2.8f, cy + float(i) * 2.6f + 0.6f, cx + 5.8f, cy + float(i) * 3.2f + 0.6f, 0.45f, k);
        }
        break;
    }
}

// A chevron-ended bar (the game's bars have pointed ends): an analytic distance field, much cheaper per pixel than a general polygon.
struct ChevSd {
    float cx, cy, hw, hh, tip, len;
    float operator()(float px, float py) const {
        const float ax = std::fabs(px - cx), ay = std::fabs(py - cy);
        return std::max(ay - hh, ((ax - hw) * hh + ay * tip) / len);
    }
};
inline ChevSd chev_sd(float x, float y, float w, float h, float tip, float s) {
    ChevSd d{(x + w / 2.f) * s, (y + h / 2.f) * s, w / 2.f * s, h / 2.f * s, tip * s, 0.f};
    d.len = std::sqrt(d.hh * d.hh + d.tip * d.tip);
    return d;
}
void chev(Painter& P, float x, float y, float w, float h, float tip, float grow, const Ramp& col, float alpha = 1.f) {
    const ChevSd sd = chev_sd(x, y, w, h, tip, P.s);
    const float g = grow * P.s, tips = 2.f / P.s;   // (the distance falls short at the pointed ends: they reach a little further)
    P.shape<true>(x - grow - tips, y - grow, x + w + grow + tips, y + h + grow, [=](float px, float py) { return sd(px, py) - g; }, col, alpha);
}

// A small diamond (the game's crystal marker).
void diamond(Painter& P, float cx, float cy, float r, Col k) {
    Poly d; d.add(cx, cy - r); d.add(cx + r * 0.75f, cy); d.add(cx, cy + r); d.add(cx - r * 0.75f, cy);
    P.poly(d, 0.f, k);
}
// A chevron arrow (">") of two strokes.
void chevron_mark(Painter& P, float cx, float cy, float h, float th, bool right, Col k) {
    const float w = h * 0.55f, d = right ? 1.f : -1.f;
    P.segment(cx - d * w * 0.5f, cy - h, cx + d * w * 0.5f, cy, th, k);
    P.segment(cx + d * w * 0.5f, cy, cx - d * w * 0.5f, cy + h, th, k);
}
// Gold corner ticks around a panel (when the theme has no corner sprites).
void corner_ticks(Painter& P, const SetRect& r, float o, Col k) {
    const float l = 7.f, th = 0.75f;
    const float x0 = r.x - o, y0 = r.y - o, x1 = r.x + r.w + o, y1 = r.y + r.h + o;
    P.segment(x0, y0, x0 + l, y0, th, k); P.segment(x0, y0, x0, y0 + l, th, k);
    P.segment(x1, y0, x1 - l, y0, th, k); P.segment(x1, y0, x1, y0 + l, th, k);
    P.segment(x0, y1, x0 + l, y1, th, k); P.segment(x0, y1, x0, y1 - l, th, k);
    P.segment(x1, y1, x1 - l, y1, th, k); P.segment(x1, y1, x1, y1 - l, th, k);
    diamond(P, x0, y0, 1.7f, k); diamond(P, x1, y0, 1.7f, k); diamond(P, x0, y1, 1.7f, k); diamond(P, x1, y1, 1.7f, k);
}
// A frosted panel: soft shadow, silver rim, translucent white body with a faint vertical gradient.
void glass_panel(Painter& P, const SetRect& r, float radius, float strength = 1.f) {
    P.shadow(r.x, r.y + 1.f, r.w, r.h, radius, 4.f, 0.20f * strength);
    P.rrect(r.x - 0.9f, r.y - 0.9f, r.w + 1.8f, r.h + 1.8f, radius + 0.9f, with_a(rgb(168, 176, 218), 0.95f * strength));
    P.rrect(r.x, r.y, r.w, r.h, radius, Ramp(rgb(255, 255, 255, 0.70f * strength), rgb(236, 238, 252, 0.60f * strength), r.y, r.y + r.h));
    P.hline(r.x + radius, r.x + r.w - radius, r.y + 0.6f, 0.9f, rgb(255, 255, 255, 0.9f * strength));
}
// A navy chevron plate (header tab / hint bar / button).
void navy_plate(Painter& P, float x, float y, float w, float h, float tip, float lift = 0.f, float alpha = 1.f) {
    chev(P, x, y, w, h, tip, 0.9f, rgb(214, 218, 240, alpha));
    Ramp r(col_mix(rgb(86, 90, 168), C_WHITE, lift), col_mix(rgb(44, 46, 122), C_WHITE, lift * 0.6f), col_mix(rgb(24, 26, 84), C_WHITE, lift * 0.3f), y, y + h);
    chev(P, x, y, w, h, tip, 0.f, r, alpha);
}


// ---- cached panel layers ----------------------------------------------------------------------------------------------
// The frosted panels (shadow, rim, translucent body) are the most expensive shapes on the screen and never change, so each is drawn
// once into a premultiplied RGBA image and composited every frame (at any offset and opacity: the open animation slides them in).
// The alpha is recovered by drawing the panel over black and over white.
const SetRect R0_KB{44, 46, 392, 198};
SetRect R_KB = R0_KB;   // centred on a taller canvas (layout_for_kb)
struct PanelImg { int x0 = 0, y0 = 0, w = 0, h = 0; std::vector<uint32_t> px; };
// What is painted once and kept from picture to picture, for one canvas size only: it is some 20 MB on a large window.
struct KeptImages {
    int scale = 0, dh = 0; uint64_t theme = 0;   // what it was painted for
    std::vector<uint32_t> art;                   // SettingsDraw::backdrop
    PanelImg panel[6];                           // by the numbers of panel_img
};
KeptImages g_kept;
void build_panel_img(PanelImg& out, const SetRect& r, float radius, float strength, int scale) {
    Canvas cb(scale, g_layout_dh), cw(scale, g_layout_dh);   // as tall as the layout (a panel may sit below row 272)
    cb.clear(Canvas::rgba(0, 0, 0));
    cw.clear(Canvas::rgba(255, 255, 255));
    for (Canvas* const c : {&cb, &cw}) paint_kept(*c, [&] { Painter p(*c); glass_panel(p, r, radius, strength); });
    const float m = 10.f, s = float(scale);
    const int x0 = std::max(0, int(std::floor((r.x - m) * s))), y0 = std::max(0, int(std::floor((r.y - m) * s)));
    const int x1 = std::min(cb.w, int(std::ceil((r.x + r.w + m) * s))), y1 = std::min(cb.h, int(std::ceil((r.y + r.h + m) * s)));
    out.x0 = x0; out.y0 = y0; out.w = x1 - x0; out.h = y1 - y0;
    out.px.assign(size_t(out.w) * size_t(out.h), 0);
    for (int y = 0; y < out.h; ++y)
        for (int x = 0; x < out.w; ++x) {
            const uint32_t b = cb.px[size_t(y + y0) * size_t(cb.w) + size_t(x + x0)], w = cw.px[size_t(y + y0) * size_t(cw.w) + size_t(x + x0)];
            const int a = std::clamp(255 - (int((w >> 8) & 255) - int((b >> 8) & 255)), 0, 255);
            out.px[size_t(y) * size_t(out.w) + size_t(x)] = (b & 0x00FFFFFFu) | (uint32_t(a) << 24);
        }
}
const PanelImg& panel_img(int kind, int scale) {
    PanelImg& im = g_kept.panel[kind];
    if (im.px.empty()) {
        const SetRect* const where[6] = {&R_SIDE, &R_LIST, &R_DETAIL, &R_KB, &R_LIST_W, &R_DETAIL_W};
        build_panel_img(im, *where[kind], kind == 3 ? 7.f : 6.f, kind == 0 ? 0.92f : 1.f, scale);
    }
    return im;
}
// Composites a cached panel moved by (dx, dy) pixels with opacity `ga`, inside the rows a Painter may draw.
void blit_panel(Canvas& c, const PanelImg& im, int dx, int dy, float ga) {
    struct { const PanelImg* im; int dx, dy, g256, unused; } const b{&im, dx, dy, int(clamp01(ga) * 256.f + 0.5f), 0};
    if (b.g256 <= 0) return;
    paint_step(c, {im.x0 + dx, im.y0 + dy, im.x0 + dx + im.w, im.y0 + dy + im.h}, [b](Canvas& cv, const PxRect& q) {
        const uint32_t g256 = uint32_t(b.g256);
        const int n = q.x1 - q.x0;
        for (int y = q.y0; y < q.y1; ++y) {
            const uint32_t* const src = &b.im->px[size_t(y - b.dy - b.im->y0) * size_t(b.im->w) + size_t(q.x0 - b.dx - b.im->x0)];
            uint32_t* const dst = &cv.px[size_t(y) * size_t(cv.w) + size_t(q.x0)];
            for (int x = 0; x < n; ++x) {
                const uint32_t sp = src[x], d = dst[x], ia = 255u - (((sp >> 24) * g256) >> 8);
                // (v + 127) / 255 for v up to 255 * 255, without a division
                const auto over = [&](uint32_t s, uint32_t v) { const uint32_t t = v * ia + 127u; return std::min(255u, ((s * g256) >> 8) + ((t + 1u + (t >> 8)) >> 8)); };
                const uint32_t o = 0xFF000000u | over((sp >> 16) & 255u, (d >> 16) & 255u) << 16 | over((sp >> 8) & 255u, (d >> 8) & 255u) << 8 | over(sp & 255u, d & 255u);
                dst[x] = sp >> 24 ? o : d;
            }
        }
    });
}

}  // namespace

std::vector<std::vector<SetKey>> settings_keyboard(bool shift, bool symbols) {
    static const char* const L0 = "1234567890";
    static const char* const L1[2] = {"qwertyuiop", "QWERTYUIOP"};
    static const char* const L2[2] = {"asdfghjkl-", "ASDFGHJKL_"};
    static const char* const L3[2] = {"zxcvbnm.:/", "ZXCVBNM,;\\"};
    static const char* const S1 = "@#$%&*()[]";
    static const char* const S2 = ":;,.?!=+-_";
    static const char* const S3 = "/\\~^<>|\"'`";
    const char* rows[4] = {L0, symbols ? S1 : L1[shift], symbols ? S2 : L2[shift], symbols ? S3 : L3[shift]};
    std::vector<std::vector<SetKey>> out;
    for (int r = 0; r < 4; ++r) {
        std::vector<SetKey> row;
        for (int i = 0; i < 10; ++i) {
            SetKey k;
            k.ch = rows[r][i];
            k.label = std::string(1, k.ch);
            row.push_back(k);
        }
        out.push_back(std::move(row));
    }
    std::vector<SetKey> bot(7);
    bot[0].label = symbols ? "abc" : (shift ? "SHIFT" : "Shift"); bot[0].kind = 1;
    bot[1].label = symbols ? "ABC" : "#+="; bot[1].kind = 2;
    bot[2].label = "Space"; bot[2].kind = 3; bot[2].ch = ' ';
    bot[3].label = "Paste"; bot[3].kind = 7;   // the clipboard's text (Ctrl+V on a keyboard)
    bot[4].label = "Delete"; bot[4].kind = 4;
    bot[5].label = "Done"; bot[5].kind = 5;
    bot[6].label = "Cancel"; bot[6].kind = 6;
    out.push_back(std::move(bot));
    return out;
}

void SettingsView::set_open(bool open) { open_ = open; }
void SettingsView::page_changed(int dir) { page_dir_ = dir; page_p_ = 0.f; rows_reset_ = moving_ = true; }
void SettingsView::bump(int id) { if (const auto it = anim_.find(id); it != anim_.end()) { it->second.pulse = 1.f; moving_ = true; } }

namespace {
struct SettingsDraw {
    SettingsView& V;
    const SetScene& S;
    Canvas& c;
    Painter P;
    const SdTheme* T = nullptr;
    std::shared_ptr<const SdTheme> keep;
    FT_Face body = nullptr, bodyb = nullptr, cinzel = nullptr;
    float fs = 1.f;
    float e_hdr = 1, e_side = 1, e_list = 1, e_detail = 1, e_foot = 1;
    SetRect side, list, detail, foot, back;
    float list_scroll = 0;
    std::vector<float> ry, rh;
    float content_h = 0;

    SettingsDraw(SettingsView& v, const SetScene& s, Canvas& cv) : V(v), S(s), c(cv), P(cv) {
        const Fonts& F = fonts();
        keep = theme();
        T = keep.get();
        cinzel = F.cinzel ? F.cinzel : F.bodyb;
        body = F.body; bodyb = F.bodyb ? F.bodyb : F.body;
        if (T) {
            ThemeFaces& TF = theme_faces(*T);
            body = TF.reg ? TF.reg : F.body;
            bodyb = TF.bold ? TF.bold : (TF.reg ? TF.reg : F.bodyb);
            fs = T->font_scale;
        }
    }

    // -- layout ------------------------------------------------------------------------------------------------------
    void compute_rows() {
        ry.clear(); rh.clear();
        float y = LIST_PAD;
        for (const SetRow& r : S.rows) {
            const float h = r.kind == SetKind::Header ? HEAD_H : ROW_PITCH;
            ry.push_back(y); rh.push_back(h);
            y += h;
        }
        content_h = y + LIST_PAD;
    }
    static SetRect shifted(const SetRect& r, float dx, float dy) { return {r.x + dx, r.y + dy, r.w, r.h}; }
    static float cat_pitch(size_t n) { return std::clamp((R_SIDE.h - 8.f) / float(std::max<size_t>(1, n)), 16.f, 24.f); }   // the list scrolls only past 12 categories
    // The description of the selected row, wrapped. Done in step(): the bands draw from copies of the view.
    void wrap_help() {
        const int n = int(S.rows.size());
        std::string text;
        if (n > 0 && S.sel >= 0 && S.sel < n && !S.focus_tabs) {
            const std::string& h = S.rows[size_t(S.sel)].help;
            const size_t nl = h.find('\n');
            text = nl == std::string::npos ? h : h.substr(nl + 1);
        }
        const SetRect& d = S.hide_side ? R_DETAIL_W : R_DETAIL;
        const std::string key = text + "#" + std::to_string(c.scale) + (T ? "t" : "p") + (S.hide_side ? "w" : "");
        if (V.help_key_ != key) {
            V.help_key_ = key;
            V.help_open_ = false;
            V.help_lines_.clear();
            for (size_t a = 0; a < text.size();) {   // every line of the text starts a line of the panel
                const size_t e = std::min(text.find('\n', a), text.size());
                if (e > a) for (std::string& l : wrap_text(P, body, 8.2f * fs, text.substr(a, e - a), d.w - 28.f, 60)) V.help_lines_.push_back(std::move(l));
                a = e + 1;
            }
        }
        V.help_more_ = float(V.help_lines_.size()) * DETAIL_LINE_H * fs > d.h - DETAIL_BODY_Y - 2.f;
        if (!V.help_more_) V.help_open_ = false;
        V.help_p_ = clamp01(V.help_p_ + (V.help_open_ ? 1.f : -1.f) * lastdt / 0.14f);
    }

    // -- state that moves ----------------------------------------------------------------------------------------------
    void step(float dt) {
        SettingsView& v = V;
        const float open_rate = v.open_ ? 1.f / 1.20f : 1.f / 0.70f;
        bool moves = false;   // something is not where it is going yet
        const auto ease = [&](float& x, float to, float rate, float snap) {
            x += (to - x) * (1.f - std::exp(-dt * rate));
            if (std::fabs(to - x) < snap) x = to; else moves = true;
        };
        v.p_open_ = clamp01(v.p_open_ + (v.open_ ? 1.f : -1.f) * dt * open_rate);
        // the iris opens first (p 0 .. 0.4); only then do the panels slide in one after the other (p 0.4 .. 1)
        const float p = clamp01((v.p_open_ - 0.40f) / 0.60f);
        e_hdr = seg(p, 0.00f, 0.55f); e_side = seg(p, 0.10f, 0.65f); e_list = seg(p, 0.20f, 0.80f);
        e_detail = seg(p, 0.30f, 0.90f); e_foot = seg(p, 0.35f, 1.00f);
        v.page_p_ = clamp01(v.page_p_ + dt / 0.45f);
        compute_rows();
        wrap_help();
        const float list_h = R_LIST.h;   // (same height without the sidebar)
        v.scroll_max_ = std::max(0.f, content_h - list_h);
        const int n = int(S.rows.size());
        const int sel = std::clamp(S.sel, 0, std::max(0, n - 1));
        // scroll target
        if (v.rows_reset_ || !v.glide_init_) {
            v.manual_scroll_ = false;
        }
        if (!v.manual_scroll_ && n > 0) {
            float want_top = ry[size_t(sel)], bot = ry[size_t(sel)] + rh[size_t(sel)];
            if (sel > 0 && S.rows[size_t(sel) - 1].kind == SetKind::Header) want_top = ry[size_t(sel) - 1];
            float t = v.scroll_target_;
            if (want_top - 2.f < t) t = want_top - 2.f;
            if (bot + 2.f > t + list_h) t = bot + 2.f - list_h;
            bool first_sel = true;
            for (int i = 0; i < sel; ++i) if (S.rows[size_t(i)].selectable()) first_sel = false;
            if (first_sel) t = 0.f;
            v.scroll_target_ = t;
        }
        if (std::fabs(v.fling_v_) > 2.f) {
            v.scroll_target_ += v.fling_v_ * dt;
            v.fling_v_ *= std::exp(-dt * 3.2f);
            if (v.scroll_target_ < 0.f || v.scroll_target_ > v.scroll_max_) v.fling_v_ = 0.f;
        } else v.fling_v_ = 0.f;
        v.scroll_target_ = std::clamp(v.scroll_target_, 0.f, v.scroll_max_);
        if (v.rows_reset_ || !v.glide_init_) v.scroll_ = v.scroll_target_;
        else ease(v.scroll_, v.scroll_target_, 16.f, 0.05f);
        // highlight glide (content space) and category glide
        const float hl = n > 0 ? ry[size_t(sel)] : 0.f;
        if (v.rows_reset_ || !v.glide_init_) v.sel_y_ = hl;
        else ease(v.sel_y_, hl, 22.f, 0.02f);
        {   // the category list scrolls like the rows when there are more categories than fit
            const float vis = R_SIDE.h - 8.f, cp = cat_pitch(S.cats.size());
            v.cat_scroll_max_ = std::max(0.f, float(S.cats.size()) * cp - vis);
            if (S.cat != v.cat_follow_) { v.cat_follow_ = S.cat; v.cat_manual_ = false; }
            if (!v.cat_manual_) {
                float t = v.cat_scroll_t_;
                const float top = float(S.cat) * cp, bot = top + cp;
                if (top - 2.f < t) t = top - 2.f;
                if (bot + 2.f > t + vis) t = bot + 2.f - vis;
                v.cat_scroll_t_ = t;
            }
            v.cat_scroll_t_ = std::clamp(v.cat_scroll_t_, 0.f, v.cat_scroll_max_);
            if (!v.glide_init_) v.cat_scroll_ = v.cat_scroll_t_;
            else ease(v.cat_scroll_, v.cat_scroll_t_, 16.f, 0.02f);
        }
        v.translucent_ = clamp01(v.p_open_ / 0.42f) < 0.999f;
        v.dlg_p_ = clamp01(v.dlg_p_ + (S.dlg.active ? 1.f : -1.f) * dt / 0.16f);
        ease(v.tab_focus_, S.focus_tabs ? 1.f : 0.f, 18.f, 0.002f);
        const float cat_t = float(S.cat);
        if (!v.glide_init_) v.cat_y_ = cat_t;
        else ease(v.cat_y_, cat_t, 16.f, 0.001f);
        // per-row animation memory
        for (const SetRow& r : S.rows) {
            if (r.id < 0 || r.kind == SetKind::Header) continue;
            const std::string sig = r.value + (r.on ? "|1|" : "|0|") + std::to_string(r.cur) + "|" + std::to_string(r.steps);
            const float kt = r.on ? 1.f : 0.f;
            const float ft = r.steps > 1 ? float(r.cur) / float(r.steps - 1) : 0.f;
            const auto [it, fresh] = v.anim_.try_emplace(r.id);
            SettingsView::RowAnim& a = it->second;
            if (v.rows_reset_ || fresh) {
                a.knob = kt; a.fill = ft; a.pulse = 0.f;
            } else {
                if (a.last_val != sig) a.pulse = 1.f;
                ease(a.knob, kt, 20.f, 0.004f);
                ease(a.fill, ft, 20.f, 0.002f);
                a.pulse = std::max(0.f, a.pulse - dt * 2.6f);
                moves |= a.pulse > 0.f;
            }
            a.last_val = sig;
        }
        v.rows_reset_ = false;
        v.glide_init_ = true;
        v.kb_p_ = clamp01(v.kb_p_ + (S.kb.active ? 1.f : -1.f) * dt / 0.18f);
        v.moving_ = moves || v.opening_or_closing() || v.page_p_ < 1.f || v.fling_v_ != 0.f || S.kb.active || v.kb_p_ > 0.f || v.dlg_p_ != (S.dlg.active ? 1.f : 0.f);
        list_scroll = v.scroll_;
    }

    // -- background ---------------------------------------------------------------------------------------------------
    // The artwork behind everything at the canvas' size. It never changes, and scaling it is dear: it is kept.
    const std::vector<uint32_t>& backdrop() {
        std::vector<uint32_t>& kept = g_kept.art;
        if (!kept.empty()) return kept;
        if (T && T->background.valid()) {
            Canvas art(c.scale, c.dh);
            art.clear(Canvas::rgba(200, 204, 232));
            // a taller canvas: the artwork covers it (its height, cropped at the sides), not squashed
            const float bw = c.dh == SCREEN_H ? float(SCREEN_W) : float(SCREEN_W) * float(c.dh) / float(SCREEN_H);
            paint_kept(art, [&] { draw_sprite(art, T->background, (float(SCREEN_W) - bw) / 2.f, 0, bw, float(c.dh), 1.f, true); });
            kept.swap(art.px);
            return kept;
        }
        // no game theme (a host test): the painted background
        const std::vector<uint32_t>& b0 = background(c.scale);   // 480 x 272: stretched down a taller canvas (a soft gradient)
        const int h0 = SCREEN_H * c.scale;
        kept.resize(c.px.size());
        for (int y = 0; y < c.h; ++y) std::memcpy(&kept[size_t(y) * size_t(c.w)], &b0[size_t(std::min(h0 - 1, y * h0 / c.h)) * size_t(c.w)], size_t(c.w) * 4);
        return kept;
    }
    // Paints what this picture shows and is not kept yet: the panels (panel_img) while the artwork is made, for both take longer than a picture.
    void keep_images() {
        const int k0 = S.hide_side ? 4 : 0, k1 = S.hide_side ? 5 : 2;
        bool missing = false;
        for (int k = k0; k <= k1; ++k) missing |= g_kept.panel[k].px.empty();
        std::thread th;
        if (missing && !S.test.active) try { th = std::thread([&] { for (int k = k0; k <= k1; ++k) panel_img(k, c.scale); }); } catch (const std::system_error&) {}   // (none to be had: panel_img paints them where they are shown)
        backdrop();
        if (th.joinable()) th.join();
    }
    void draw_background() {
        const uint32_t* const art = backdrop().data();
        paint_step(c, {0, 0, c.w, c.h}, [art](Canvas& cv, const PxRect& q) {
            for (int y = q.y0; y < q.y1; ++y) std::memcpy(&cv.px[size_t(y) * size_t(cv.w) + size_t(q.x0)], art + size_t(y) * size_t(cv.w) + size_t(q.x0), size_t(q.x1 - q.x0) * 4);
        });
        const float t = float(V.amb_t_);
        // a slow diagonal sheen crossing the screen (a soft white band, added per pixel)
        {
            const float cyc = 8.f, ph = std::fmod(t, cyc) / cyc;
            const float u = ph / 0.55f, x0 = -120.f + u * 720.f, amp = 0.17f * std::sin(u * 3.14159f) * (1.f - V.calm_), hw = 40.f;
            if (ph < 0.55f && amp > 0.f) {
                const float s = P.s, dh = float(c.dh);
                const int step = CELL * c.scale;
                for (int ya = 0; ya < c.h; ya += step) {   // in slices: each touches only the squares the band crosses there
                    const auto mid = [=](int y) { return x0 - 130.f * ((float(y) + 0.5f) / s) / dh; };   // the band's middle on a row
                    const int yb = std::min(c.h, ya + step);
                    P.paint({std::max(0, int((mid(yb - 1) - hw) * s)), ya, int((mid(ya) + hw) * s) + 1, yb}, [=](Canvas& cv, const PxRect& q) {
                        for (int y = q.y0; y < q.y1; ++y) {
                            const float cx = mid(y);
                            uint32_t* const row = &cv.px[size_t(y) * size_t(cv.w)];
                            const int xa = std::max(q.x0, int((cx - hw) * s)), xb = std::min(q.x1, int((cx + hw) * s) + 1);
                            for (int x = xa; x < xb; ++x) {
                                const float d = 1.f - std::fabs((float(x) + 0.5f) / s - cx) / hw, a = amp * d * d;
                                if (d > 0.f && a > 0.f) blend_run(row + x, 1, 255.f, 255.f, 255.f, a);
                            }
                        }
                    });
                }
            }
        }
        // drifting crystal motes
        for (int i = 0; i < 26; ++i) {
            const float h1 = std::fmod(std::sin(float(i) * 12.9898f) * 43758.5453f, 1.f), h2 = std::fmod(std::sin(float(i) * 78.233f) * 12345.678f, 1.f);
            const float a1 = std::fabs(h1), a2 = std::fabs(h2);
            const float speed = 3.f + a2 * 7.f, size = 1.1f + a1 * 2.2f;
            const float x = std::fmod(a1 * 520.f + t * speed * 0.6f + std::sin(t * 0.4f + float(i)) * 6.f, 500.f) - 10.f;
            const float y = std::fmod(a2 * 300.f - t * speed + 600.f + float(c.dh) * 2.f, float(c.dh) + 18.f) - 8.f;
            const float tw = 0.5f + 0.5f * std::sin(t * (1.2f + a1) + float(i) * 1.7f);
            const Col k = (i % 4 == 0) ? rgb(246, 220, 140, 0.55f * tw) : rgb(255, 255, 255, 0.55f * tw);
            diamond(P, x, y, size, k);
        }
    }

    // -- header ----------------------------------------------------------------------------------------------------------
    void draw_header() {
        const float dy = -(1.f - e_hdr) * 22.f;
        P.ga = e_hdr;
        const SetRect bk = shifted(R_BACK, 0, dy);
        back = bk;
        float end = 16.f;
        FT_Face tf = cinzel ? cinzel : bodyb;
        end = themed_title(P, tf, 16.f, 27.f + dy, S.title, rgb(255, 255, 255), rgb(46, 44, 120));
        float x = end + 10.f;
        for (size_t i = 0; i < S.crumbs.size(); ++i) {
            chevron_mark(P, x + 2.f, 22.f + dy, 3.4f, 0.9f, true, rgb(150, 156, 206));
            x += 9.f;
            const bool last = i + 1 == S.crumbs.size();
            x += P.text(bodyb, 10.5f * fs, x, 26.f + dy, S.crumbs[i], last ? C_NAVY : rgb(86, 94, 160), 150.f) + 7.f;
        }
        // silver band under the heading
        for (int row = 0; row < 4; ++row) {
            static const float ay[4] = {0.95f, 0.75f, 0.45f, 0.25f};
            static const uint8_t lum[4] = {250, 214, 168, 128};
            const Col k = rgb(lum[row], lum[row] + (255 - lum[row]) / 4, 255, ay[row]);
            const float xe = float(SCREEN_W * c.scale), all = P.ga;
            const int y0 = int((36.f + dy + float(row)) * float(c.scale)), y1 = int((36.f + dy + float(row) + 1.f) * float(c.scale));
            P.paint({0, y0, c.w, y1}, [=](Canvas& cv, const PxRect& q) {
                for (int yy = q.y0; yy < q.y1; ++yy)
                    for (int xx = q.x0; xx < q.x1; ++xx) {
                        const float a = k.a * (1.f - 0.65f * float(xx) / xe) * all;
                        if (a > 0.f) blend_run(&cv.px[size_t(yy) * size_t(cv.w) + size_t(xx)], 1, k.r * 255.f, k.g * 255.f, k.b * 255.f, a);
                    }
            });
        }
        // top right: the project name; inside a sub-menu a Back button
        if (!S.in_sub) {
            FT_Face nf = bodyb;
            const float tw = P.text_width(nf, 9.f * fs, S.brand);
            const bool tap_close = S.device != 0;   // mouse / touch: the plate is a visible Close button (it always closed the menu; nothing said so)
            const float cw = P.text_width(nf, 9.f * fs, "Close");
            const float pw = tap_close ? std::max(R_BACK.w, cw + 34.f) : std::max(R_BACK.w, tw + 30.f);
            const SetRect nb = shifted(SetRect{470.f - pw, R_BACK.y, pw, R_BACK.h}, 0, dy);
            back = nb;
            navy_plate(P, nb.x, nb.y, nb.w, nb.h, nb.h * 0.5f, (tap_close && S.hover_back) ? 0.28f : 0.f);
            if (tap_close) {
                draw_cross(P, nb.x + 14.f, nb.y + nb.h / 2, 2.4f, 1.2f, C_WHITE);
                themed_hint(P, nf, 9.f * fs, nb.x + 22.f, nb.y + nb.h / 2 + 3.3f, "Close", C_WHITE);
            } else {
                themed_hint(P, nf, 9.f * fs, nb.x + (nb.w - tw) / 2.f, nb.y + nb.h / 2 + 3.3f, S.brand.c_str(), C_WHITE);
            }
            P.ga = 1.f;
            return;
        }
        const bool hot = S.hover_back;
        navy_plate(P, bk.x, bk.y, bk.w, bk.h, bk.h * 0.5f, hot ? 0.28f : 0.f);
        const char* label = "Back";
        float lx = bk.x + 14.f;
        if (S.device == 0) {   // the pad button that does it
            lx += draw_btn(P, bodyb, fs, S.confirm_cross ? S.btn.circle : S.btn.cross, lx, bk.y + bk.h / 2, C_WHITE) + 3.f;
        } else {   // a cross to tap
            draw_cross(P, lx + 3.f, bk.y + bk.h / 2, 2.4f, 1.2f, C_WHITE);
            lx += 11.f;
        }
        themed_hint(P, bodyb, 9.f * fs, lx, bk.y + bk.h / 2 + 3.3f, label, C_WHITE);
        P.ga = 1.f;
    }

    // -- sidebar ---------------------------------------------------------------------------------------------------------

    // -- sidebar ---------------------------------------------------------------------------------------------------------
    void draw_sidebar() {
        const float dx = -(1.f - e_side) * 44.f;
        P.ga = e_side;
        side = shifted(R_SIDE, dx, 0);
        blit_panel(c, panel_img(0, c.scale), int(std::lround(dx * P.s)), 0, P.ga);
        const int n = int(S.cats.size());
        V.g_.cats.assign(size_t(n), SetRect{});
        if (n == 0) { P.ga = 1.f; return; }
        const float pitch = cat_pitch(S.cats.size());
        const float ix = side.x + 4.f, iw = side.w - 8.f, ih = pitch - 2.5f, y0 = side.y + 4.f - V.cat_scroll_;
        V.g_.side = side;
        P.clip(side.y + 2.f, side.y + side.h - 2.f);
        // the selection bar glides between categories
        const float hy = y0 + V.cat_y_ * pitch;
        {
            const float tf = V.tab_focus_, ga0 = P.ga;
            chev(P, ix, hy, iw, ih, 5.f, 0.9f, rgb(214, 218, 240));
            P.ga = ga0 * (0.14f + 0.86f * tf);   // the category you are inside: the silver bar with a blue tint and dark text (white on the half-faded blue was unreadable)
            Ramp rp(rgb(104, 118, 255), rgb(40, 48, 222), rgb(20, 22, 150), hy, hy + ih);
            chev(P, ix, hy, iw, ih, 5.f, 0.f, rp);
            P.ga = ga0;
            chev(P, ix + 2.f, hy + 1.f, iw - 4.f, ih * 0.42f, 4.f, 0.f, rgb(255, 255, 255, 0.26f));
            const float pulse = 0.5f + 0.5f * std::sin(float(V.amb_t_) * 3.2f);
            diamond(P, ix + 7.f, hy + ih / 2.f, 2.5f + 0.5f * pulse, rgb(250, 220, 120));
        }
        for (int i = 0; i < n; ++i) {
            const SetRect r{ix, y0 + float(i) * pitch, iw, ih};
            V.g_.cats[size_t(i)] = r;
            const float sf = clamp01(1.f - std::fabs(float(i) - V.cat_y_));
            if (S.hover_cat == i && S.device == 1 && sf < 0.5f) {
                chev(P, r.x, r.y, r.w, r.h, 5.f, 0.f, rgb(120, 134, 255, 0.20f));
            }
            const Col fg = col_mix(C_INK, C_WHITE, sf * V.tab_focus_);
            draw_icon(P, S.cats[size_t(i)].icon, r.x + 17.f, r.y + r.h / 2.f, fg);
            P.text(bodyb, 9.2f * fs, r.x + 28.f, r.y + r.h / 2.f + 3.3f, S.cats[size_t(i)].name, fg, r.w - 32.f);
        }
        P.unclip();
        if (V.cat_scroll_max_ > 0.5f) {   // more categories above / below
            const float bl = std::max(0.5f + 0.5f * std::sin(float(V.amb_t_) * 5.f), V.calm_), cxm = side.x + side.w / 2.f;
            if (V.cat_scroll_ > 1.f) { Poly t; t.add(cxm, side.y + 3.f); t.add(cxm + 4.f, side.y + 8.f); t.add(cxm - 4.f, side.y + 8.f); P.poly(t, 0.f, rgb(226, 160, 40, 0.4f + 0.6f * bl)); }
            if (V.cat_scroll_ < V.cat_scroll_max_ - 1.f) { Poly t; t.add(cxm, side.y + side.h - 3.f); t.add(cxm + 4.f, side.y + side.h - 8.f); t.add(cxm - 4.f, side.y + side.h - 8.f); P.poly(t, 0.f, rgb(226, 160, 40, 0.4f + 0.6f * bl)); }
        }
        P.ga = 1.f;
    }

    // -- list ------------------------------------------------------------------------------------------------------------
    // The controls on the right of a row. Fills `gr`'s hit rectangles and returns the x the label must stay left of.
    float draw_controls(const SetRow& r, const SetRect& rr, float sf, Col fg, Col dim, SetGeom::Row& gr, bool hover, int part) {
        const float cy = rr.y + rr.h / 2.f, xr = rr.x + rr.w - 11.f;
        const float vs = 8.8f * fs;
        const auto ait = V.anim_.find(r.id);
        const SettingsView::RowAnim* const anim = ait == V.anim_.end() ? nullptr : &ait->second;
        const float pulse = anim ? anim->pulse : 0.f;
        const Col vcol = col_mix(fg, rgb(236, 170, 40), pulse * 0.9f);
        const Col arrow_on = fg, arrow_off = with_a(fg, 0.28f);
        auto arrow = [&](float cx, bool right, bool can, bool hot) {
            if (hot && can) P.rrect(cx - 6.5f, cy - 7.f, 13.f, 14.f, 4.f, with_a(sf > 0.5f ? C_WHITE : rgb(90, 104, 255), 0.22f));
            menu_arrow(P, cx, cy, right, can ? arrow_on : arrow_off);
        };
        switch (r.kind) {
        case SetKind::Toggle: {
            const float pw = 27.f, ph = 12.f, px = xr - pw + 2.f, py = cy - ph / 2.f;
            const float k = anim ? anim->knob : (r.on ? 1.f : 0.f);
            if (pulse > 0.f) P.rrect(px, py, pw, ph, ph / 2.f, with_a(rgb(255, 214, 110), 0.55f * pulse), 1.2f + 2.4f * (1.f - pulse));
            const Col off_t = rgb(176, 182, 210), off_b = rgb(140, 146, 184), on_t = rgb(112, 130, 255), on_b = rgb(34, 44, 214);
            P.rrect(px, py, pw, ph, ph / 2.f, with_a(rgb(70, 78, 150), 0.75f), 0.8f);
            P.rrect(px, py, pw, ph, ph / 2.f, Ramp(col_mix(off_t, on_t, k), col_mix(off_b, on_b, k), py, py + ph));
            const float kx = px + 6.f + k * (pw - 12.f);
            P.shadow(kx - 4.6f, cy - 4.2f, 9.2f, 9.2f, 4.6f, 1.6f, 0.35f);
            P.rrect(kx - 4.6f, cy - 4.6f, 9.2f, 9.2f, 4.6f, Ramp(rgb(255, 255, 255), rgb(222, 226, 244), cy - 4.6f, cy + 4.6f));
            gr.inc = gr.dec = SetRect{px, py, pw, ph};
            float left = px - 5.f;
            if (!r.value.empty() && r.value != "On" && r.value != "Off") {
                const float w = P.text(bodyb, vs, px - 6.f, cy + 3.2f, r.value, vcol, 130.f, 1);
                left -= w + 6.f;
            }
            return left;
        }
        case SetKind::Slider: {
            const float tw = 60.f;
            const float inc_x = xr - 3.f, trk_r = inc_x - 8.f, trk_l = trk_r - tw, dec_x = trk_l - 8.f;
            arrow(dec_x, false, r.can_dec, hover && part == 1);
            arrow(inc_x, true, r.can_inc, hover && part == 2);
            const float f = anim ? anim->fill : 0.f;
            P.rrect(trk_l, cy - 1.6f, tw, 3.2f, 1.6f, with_a(sf > 0.5f ? rgb(210, 216, 255) : rgb(150, 160, 204), 0.65f));
            if (r.steps > 1 && r.steps <= 9)
                for (int i = 0; i < r.steps; ++i) {
                    const float tx = trk_l + tw * float(i) / float(r.steps - 1);
                    P.segment(tx, cy - 3.f, tx, cy + 3.f, 0.35f, with_a(sf > 0.5f ? C_WHITE : rgb(90, 100, 170), 0.55f));
                }
            const float fx = trk_l + tw * f;
            if (fx > trk_l + 0.5f) P.rrect(trk_l, cy - 1.6f, fx - trk_l, 3.2f, 1.6f, Ramp(rgb(250, 214, 110), rgb(226, 160, 40), cy - 1.6f, cy + 1.6f));
            if (pulse > 0.f) P.rrect(fx - 4.f, cy - 4.f, 8.f, 8.f, 4.f, with_a(rgb(255, 214, 110), 0.5f * pulse), 1.f + 2.f * (1.f - pulse));
            P.rrect(fx - 3.6f, cy - 3.6f, 7.2f, 7.2f, 3.6f, with_a(rgb(70, 78, 150), 0.9f), 0.7f);
            P.rrect(fx - 3.6f, cy - 3.6f, 7.2f, 7.2f, 3.6f, Ramp(rgb(255, 255, 255), rgb(214, 218, 242), cy - 3.6f, cy + 3.6f));
            gr.dec = SetRect{dec_x - 6.5f, rr.y, 13.f, rr.h};
            gr.inc = SetRect{inc_x - 6.5f, rr.y, 13.f, rr.h};
            gr.track = SetRect{trk_l - 3.f, rr.y, tw + 6.f, rr.h};
            float left = dec_x - 8.f;
            if (!r.value.empty()) {
                const float w = P.text(bodyb, vs, left, cy + 3.2f, r.value, vcol, 96.f, 1);
                left -= w + 6.f;
            }
            return left;
        }
        case SetKind::Choice: {
            float x = xr - 3.f;
            arrow(x, true, r.can_inc, hover && part == 2);
            gr.inc = SetRect{x - 6.5f, rr.y, 13.f, rr.h};
            x -= 9.f;
            const float w = P.text(bodyb, vs, x, cy + 3.2f, r.value, vcol, 150.f, 1);
            x -= w + 8.f;
            arrow(x, false, r.can_dec, hover && part == 1);
            gr.dec = SetRect{x - 6.5f, rr.y, 13.f, rr.h};
            return x - 9.f;
        }
        case SetKind::Action: case SetKind::Danger: {
            const Col ring = r.kind == SetKind::Danger ? col_mix(C_RED, rgb(255, 214, 214), sf) : col_mix(rgb(214, 160, 50), rgb(255, 232, 150), sf);
            P.ring(xr - 3.f, cy, 4.6f, 1.1f, ring);
            Poly t; t.add(xr - 1.6f, cy); t.add(xr - 4.4f, cy - 2.2f); t.add(xr - 4.4f, cy + 2.2f);
            P.poly(t, 0.f, ring);
            float left = xr - 12.f;
            if (!r.value.empty()) {
                const float w = P.text(bodyb, vs, left, cy + 3.2f, r.value, r.kind == SetKind::Danger ? col_mix(C_RED, C_WHITE, sf) : vcol, 150.f, 1);
                left -= w + 6.f;
            }
            return left;
        }
        case SetKind::Progress: {   // a bar (the setup wizard's install progress) with the percentage on its right
            const float pw = 34.f, bw = 200.f, bh = 8.f;
            P.text(bodyb, vs, xr, cy + 3.2f, r.value, vcol, pw, 1);
            const float bar_r = xr - pw - 6.f, bar_l = bar_r - bw, by = cy - bh / 2.f;
            P.rrect(bar_l, by, bw, bh, bh / 2.f, with_a(sf > 0.5f ? rgb(210, 216, 255) : rgb(176, 182, 210), 0.9f));
            P.rrect(bar_l, by, bw, bh, bh / 2.f, with_a(rgb(70, 78, 150), 0.75f), 0.8f);
            const float fw = std::max(bh, bw * clamp01(r.progress));
            if (r.progress > 0.001f) P.rrect(bar_l, by, fw, bh, bh / 2.f, Ramp(rgb(250, 214, 110), rgb(226, 160, 40), by, by + bh));
            return bar_l - 10.f;
        }
        case SetKind::Submenu: {
            if (!r.disabled) {
                chevron_mark(P, xr - 2.f, cy, 4.2f, 1.3f, true, fg);
                chevron_mark(P, xr - 6.f, cy, 4.2f, 1.3f, true, with_a(fg, 0.55f));
            }
            float left = r.disabled ? xr : xr - 14.f;
            if (!r.value.empty()) {
                const float w = P.text(bodyb, vs, left, cy + 3.2f, r.value, dim, 130.f, 1);
                left -= w + 6.f;
            }
            return left;
        }
        case SetKind::Text: {
            P.segment(xr - 5.f, cy + 3.6f, xr - 0.6f, cy - 0.9f, 0.95f, fg);
            diamond(P, xr - 5.8f, cy + 4.4f, 1.5f, fg);
            float left = xr - 11.f;
            const float w = P.text(bodyb, vs, left, cy + 3.2f, r.value.empty() ? "-" : r.value, r.value.empty() ? dim : vcol, 150.f, 1);
            return left - w - 6.f;
        }
        default: {   // Info
            float left = xr;
            if (!r.value.empty()) {
                // a fact, not a control: regular weight, quiet label. A long one ends in " ..." before the label; the help below shows it whole.
                const float room = std::max(40.f, xr - rr.x - 11.f - P.text_width(bodyb, 9.4f * fs, r.label) - 12.f);
                std::string v = r.value;
                while (!v.empty() && P.text_width(body, vs, v == r.value ? v : v + " ...") > room) { while (!v.empty() && (v.back() & 0xC0) == 0x80) v.pop_back(); if (!v.empty()) v.pop_back(); }
                if (v != r.value) v += " ...";
                const float w = P.text(body, vs, xr, cy + 3.2f, v, vcol, room, 1);
                left -= w + 6.f;
            }
            return left;
        }
        }
    }

    static constexpr float VIEW_W = 122.f;
    // A picture with transparency, scaled to a box.
    void blit(const std::vector<uint8_t>& px, int pw, int ph, float x, float y, float w, float h) {
        const int X0 = int(std::lround(x * P.s)), Y0 = int(std::lround(y * P.s)), W = std::max(1, int(std::lround(w * P.s))), H = std::max(1, int(std::lround(h * P.s)));
        if (pw < 1 || ph < 1 || px.size() < size_t(pw) * size_t(ph) * 4) return;
        const int n = std::clamp((pw + W - 1) / W, 1, 4);   // points per pixel each way when it gets smaller
        for (int j = 0; j < H; j++)
            for (int i = 0; i < W; i++) {
                float s[4] = {0, 0, 0, 0};
                for (int k = 0; k < n * n; k++) {
                    const int u = std::min(pw - 1, ((i * n + k % n) * 2 + 1) * pw / (2 * n * W)), v = std::min(ph - 1, ((j * n + k / n) * 2 + 1) * ph / (2 * n * H));
                    const uint8_t* q = &px[(size_t(v) * size_t(pw) + size_t(u)) * 4];
                    for (int c4 = 0; c4 < 3; c4++) s[c4] += float(q[c4]) * float(q[3]);
                    s[3] += float(q[3]);
                }
                if (s[3] > 0.f) P.put(X0 + i, Y0 + j, {s[0] / s[3] / 255.f, s[1] / s[3] / 255.f, s[2] / s[3] / 255.f, 1.f}, s[3] / (255.f * float(n * n)));
            }
    }
    void draw_view(const SetRect& r) {
        P.rrect(r.x - 0.8f, r.y - 0.8f, r.w + 1.6f, r.h + 1.6f, 3.8f, with_a(GOLD, 0.9f));
        P.rrect(r.x, r.y, r.w, r.h, 3.f, Ramp(rgb(92, 100, 178), rgb(26, 28, 88), r.y, r.y + r.h));
        const float w = r.w - 4.f, h = r.h - 4.f;
        V.g_.view_w = int(std::lround(w * P.s)); V.g_.view_h = int(std::lround(h * P.s));
        if (S.view_px && S.view_w == V.g_.view_w && S.view_h == V.g_.view_h) blit(*S.view_px, S.view_w, S.view_h, r.x + 2.f, r.y + 2.f, w, h);
        else if (!S.view_note.empty()) P.text(body, 8.2f * fs, r.x + r.w / 2.f, r.y + r.h / 2.f + 3.f, S.view_note, rgb(214, 220, 255), r.w - 8.f, 2);
    }

    void draw_list() {
        const float dx = (1.f - e_list) * 44.f;
        const float base_ga = e_list;
        P.ga = base_ga;
        list = shifted(S.hide_side ? R_LIST_W : R_LIST, dx, 0);
        blit_panel(c, panel_img(S.hide_side ? 4 : 1, c.scale), int(std::lround(dx * P.s)), 0, P.ga);
        corner_ticks(P, list, 2.4f, with_a(GOLD, 0.9f));
        V.g_.list = list;
        V.g_.rows.clear();
        const int n = int(S.rows.size());
        const float pe = ease_out(V.page_p_), pdx = float(V.page_dir_) * (1.f - pe) * 26.f;
        const float body_ga = base_ga * (0.15f + 0.85f * pe);
        P.ga = body_ga;
        P.clip(list.y + 1.5f, list.y + list.h - 1.5f);
        const float vw = S.view ? VIEW_W : 0.f;
        const float rx = list.x + 5.f + pdx, rw = list.w - 10.f - vw - (V.scroll_max_ > 0.f ? 6.f : 0.f);
        if (S.view) draw_view(SetRect{list.x + list.w - vw, list.y + 5.f, vw - 5.f, list.h - 10.f});
        const int sel = std::clamp(S.sel, 0, std::max(0, n - 1));
        // selection bar (glides)
        float hl_c = -1e9f;
        const float lf = 1.f - V.tab_focus_;
        if (n > 0 && S.rows[size_t(sel)].selectable() && lf > 0.02f) {
            const float ga_l = P.ga;
            P.ga = ga_l * lf;
            const float hy = list.y + V.sel_y_ - list_scroll + 0.5f, hh = ROW_PITCH - 1.5f;
            hl_c = hy + hh / 2.f;
            chev(P, rx, hy, rw, hh, 6.f, 0.9f, rgb(214, 218, 240));
            Ramp rp(rgb(104, 118, 255), rgb(40, 48, 222), rgb(20, 22, 150), hy, hy + hh);
            chev(P, rx, hy, rw, hh, 6.f, 0.f, rp);
            chev(P, rx + 2.f, hy + 1.f, rw - 4.f, hh * 0.42f, 4.f, 0.f, rgb(255, 255, 255, 0.24f));
            {   // light sweep crossing the bar
                const ChevSd q = chev_sd(rx, hy, rw, hh, 6.f, P.s);
                const float cyc = 2.4f, u = std::fmod(float(V.amb_t_), cyc) / cyc;
                if (u < 0.55f) {
                    const float at = rx - 14.f + (u / 0.55f) * (rw + 28.f), reach = 7.f + 0.35f * hh + 1.f;   // it leans: 0.7 along for every unit down
                    const float sx = at * P.s, ym = (hy + hh / 2.f) * P.s, hw = 7.f * P.s;
                    P.shape<true>(std::max(rx - 1.f, at - reach), hy, std::min(rx + rw + 1.f, at + reach), hy + hh, [=](float px, float py) { return std::max(q(px, py), std::fabs(px - sx - (py - ym) * 0.7f) - hw); },
                                  rgb(255, 255, 255, 0.30f * (1.f - V.calm_)));
                }
            }
            const float pl = 0.5f + 0.5f * std::sin(float(V.amb_t_) * 3.6f);
            diamond(P, rx + 8.f, hy + hh / 2.f, 2.6f + 0.5f * pl, rgb(250, 220, 120));
            P.ga = ga_l;
            if (lf < 0.5f) hl_c = -1e9f;
        }
        for (int i = 0; i < n; ++i) {
            const SetRow& r = S.rows[size_t(i)];
            const float y = list.y + ry[size_t(i)] - list_scroll;
            if (y + rh[size_t(i)] < list.y || y > list.y + list.h) continue;
            const SetRect rr{rx, y, rw, rh[size_t(i)]};
            const float cy = y + rh[size_t(i)] / 2.f;
            if (r.kind == SetKind::Header) {
                diamond(P, rr.x + 9.f, cy + 1.f, 2.4f, with_a(GOLD, 0.95f));
                const float w = P.text(bodyb, 7.8f * fs, rr.x + 17.f, cy + 3.2f, r.label, C_DIM, rr.w - 40.f);
                const float x0 = rr.x + 17.f + w + 6.f, x1 = rr.x + rr.w - 6.f;
                const int nseg = 14;
                for (int k = 0; k < nseg; ++k) {
                    Col kc = rgb(150, 160, 210, 0.75f * (1.f - float(k) / float(nseg)));
                    P.hline(x0 + (x1 - x0) * float(k) / float(nseg), x0 + (x1 - x0) * float(k + 1) / float(nseg), cy + 1.f, 0.7f, kc);
                }
                continue;
            }
            const float sf = ease_io(clamp01(1.f - std::fabs(cy - hl_c) / (ROW_PITCH * 0.85f)));
            const bool hov = S.hover_row == i && S.device == 1;
            if (hov && sf < 0.6f) {
                chev(P, rr.x, rr.y + 0.5f, rr.w, rr.h - 1.5f, 6.f, 0.f, rgb(110, 124, 255, 0.16f));
            }
            if (S.press_row == i && sf < 0.9f) {
                chev(P, rr.x, rr.y + 0.5f, rr.w, rr.h - 1.5f, 6.f, 0.f, rgb(60, 70, 220, 0.22f));
            }
            if (sf < 0.2f && i + 1 < n && S.rows[size_t(i) + 1].kind != SetKind::Header && i != sel - 1)
                P.hline(rr.x + 10.f, rr.x + rr.w - 10.f, y + rr.h - 0.4f, 0.6f, rgb(190, 196, 228, 0.7f));
            P.ga = body_ga * (r.disabled ? 0.45f : 1.f);
            const Col fg0 = r.kind == SetKind::Danger ? C_RED : C_INK;
            const Col fg = col_mix(fg0, C_WHITE, sf), dim = col_mix(C_DIM, rgb(214, 220, 255), sf);
            SetGeom::Row gr;
            gr.idx = i;
            gr.r = rr;
            const float left = draw_controls(r, rr, sf, fg, dim, gr, hov, S.hover_part);
            const float lx = rr.x + 17.f + (r.pic ? rr.h + 2.f : 0.f);
            if (r.pic) blit(*r.pic, r.pic_w, r.pic_h, lx - rr.h - 2.f, rr.y + 0.5f, rr.h - 1.5f, rr.h - 1.5f);
            P.text(bodyb, 9.4f * fs, lx, cy + 3.5f, r.label, r.kind == SetKind::Info ? dim : fg, std::max(30.f, left - lx));
            P.ga = body_ga;
            V.g_.rows.push_back(gr);
        }
        // fades where more rows continue
        if (V.scroll_max_ > 0.5f) {
            if (list_scroll > 1.f) P.rrect(list.x + 2.f, list.y + 1.5f, list.w - 4.f, 7.f, 0.f, Ramp(rgb(255, 255, 255, 0.85f), rgb(255, 255, 255, 0.f), list.y, list.y + 8.5f));
            if (list_scroll < V.scroll_max_ - 1.f) P.rrect(list.x + 2.f, list.y + list.h - 8.5f, list.w - 4.f, 7.f, 0.f, Ramp(rgb(255, 255, 255, 0.f), rgb(255, 255, 255, 0.85f), list.y + list.h - 8.5f, list.y + list.h));
        }
        P.unclip();
        P.ga = base_ga;
        if (V.scroll_max_ > 0.5f) {   // scroll bar
            const SetRect tr{list.x + list.w - 8.f - vw, list.y + 6.f, 3.5f, list.h - 12.f};
            const float th = std::max(16.f, tr.h * list.h / content_h);
            const float ty = tr.y + (tr.h - th) * (list_scroll / V.scroll_max_);
            P.rrect(tr.x, tr.y, tr.w, tr.h, 1.75f, rgb(140, 150, 204, 0.40f));
            P.rrect(tr.x - 0.5f, ty - 0.5f, tr.w + 1.f, th + 1.f, 2.25f, rgb(214, 218, 240));
            P.rrect(tr.x, ty, tr.w, th, 1.75f, Ramp(rgb(104, 118, 255), rgb(30, 38, 200), ty, ty + th));
            V.g_.scroll_track = SetRect{tr.x - 5.f, tr.y - 4.f, tr.w + 10.f, tr.h + 8.f};
            V.g_.scroll_thumb = SetRect{tr.x - 5.f, ty - 2.f, tr.w + 10.f, th + 4.f};
        }
        P.ga = 1.f;
    }

    // -- description ----------------------------------------------------------------------------------------------------
    void draw_detail() {
        const float dy = (1.f - e_detail) * 26.f;
        P.ga = e_detail;
        const SetRect base = shifted(S.hide_side ? R_DETAIL_W : R_DETAIL, 0, dy);
        // Four lines of description. A longer one ends with "..." and opens upwards over the list when asked (help_open_).
        const float line_h = DETAIL_LINE_H * fs, size = 8.2f * fs;
        const float grow = ease_out(V.help_p_) * std::max(0.f, std::min(float(V.help_lines_.size()) * line_h + DETAIL_BODY_Y + 4.f, base.y + base.h - 48.f) - base.h);
        detail = SetRect{base.x, base.y - grow, base.w, base.h + grow};
        V.g_.detail = detail;
        if (grow > 0.5f) {
            P.shadow(detail.x, detail.y, detail.w, detail.h, 6.f, 5.f, 0.30f);
            P.rrect(detail.x, detail.y, detail.w, detail.h, 6.f, rgb(150, 158, 214));
            P.rrect(detail.x + 0.8f, detail.y + 0.8f, detail.w - 1.6f, detail.h - 1.6f, 5.2f, Ramp(rgb(248, 249, 255), rgb(226, 230, 248), detail.y, detail.y + detail.h));
        } else blit_panel(c, panel_img(S.hide_side ? 5 : 2, c.scale), 0, int(std::lround(dy * P.s)), P.ga);
        if (T && T->corner[0].valid()) {
            const SdSprite* q = T->corner;
            const float o = 3.5f, px = detail.x, py = detail.y, pw = detail.w, ph = detail.h;
            draw_sprite(c, q[0], px - o, py - o, float(q[0].w), float(q[0].h), e_detail);
            draw_sprite(c, q[1], px + pw + o - float(q[1].w), py - o, float(q[1].w), float(q[1].h), e_detail);
            draw_sprite(c, q[2], px - o, py + ph + o - float(q[2].h), float(q[2].w), float(q[2].h), e_detail);
            draw_sprite(c, q[3], px + pw + o - float(q[3].w), py + ph + o - float(q[3].h), float(q[3].w), float(q[3].h), e_detail);
        } else corner_ticks(P, detail, 2.4f, with_a(GOLD, 0.9f));
        const int n = int(S.rows.size());
        if (n == 0 || S.sel < 0 || S.sel >= n) { P.ga = 1.f; return; }
        const SetRow& r = S.rows[size_t(S.sel)];
        if (r.help.empty() || S.focus_tabs) { P.ga = 1.f; return; }
        const float x0 = detail.x + 14.f, x1 = detail.x + detail.w - 14.f;
        // title (the row's own label, so the panel is plainly about that row): crystal marker, label, chips
        diamond(P, x0 + 2.f, detail.y + 9.6f, 3.2f, rgb(236, 190, 70));
        diamond(P, x0 + 1.5f, detail.y + 8.8f, 1.2f, rgb(255, 250, 220));
        float chip_w = 0.f;
        auto chip = [&](const std::string& txt, Col hi, Col lo, Col edge, Col ink) {
            const float bw = P.text_width(bodyb, 7.f * fs, txt) + 11.f;
            const float bx = x1 - chip_w - bw, by = detail.y + 3.6f;
            P.rrect(bx - 0.7f, by - 0.7f, bw + 1.4f, 11.4f, 5.7f, edge);
            P.rrect(bx, by, bw, 10.f, 5.f, Ramp(hi, lo, by, by + 10.f));
            P.text(bodyb, 7.f * fs, bx + bw / 2.f, by + 7.3f, txt, ink, 0, 2);
            chip_w += bw + 6.f;
        };
        if (!r.badge.empty()) chip(r.badge, rgb(252, 226, 140), rgb(226, 172, 56), rgb(150, 112, 30), rgb(70, 44, 8));
        if (!r.cost.empty()) {   // estimated performance cost, left of the other chip: green (cheap) to red (expensive)
            const int lvl = r.cost == "None" ? 0 : r.cost == "Low" ? 1 : r.cost == "Medium" ? 2 : r.cost == "High" ? 3 : 4;
            const Col hi[5] = {rgb(176, 226, 190), rgb(176, 226, 190), rgb(250, 226, 140), rgb(250, 190, 120), rgb(246, 150, 140)};
            const Col lo[5] = {rgb(120, 190, 140), rgb(120, 190, 140), rgb(226, 178, 60), rgb(228, 132, 52), rgb(216, 84, 76)};
            const Col edge[5] = {rgb(70, 130, 90), rgb(70, 130, 90), rgb(150, 112, 30), rgb(160, 84, 24), rgb(140, 40, 36)};
            chip("Cost: " + r.cost, hi[lvl], lo[lvl], edge[lvl], rgb(30, 40, 30));
        }
        P.text(bodyb, 10.f * fs, x0 + 11.f, detail.y + 12.8f, r.label, C_NAVY, x1 - x0 - 11.f - chip_w);
        {
            const int nseg = 20;
            const float ly = detail.y + 16.6f;
            for (int k = 0; k < nseg; ++k)
                P.hline(x0 + (x1 - x0) * float(k) / float(nseg), x0 + (x1 - x0) * float(k + 1) / float(nseg), ly, 0.8f,
                        rgb(226, 182, 80, 0.85f * (1.f - float(k) / float(nseg))));
        }
        // body: whole lines only; the last one that fits ends with "..." while more follow
        const float by0 = detail.y + DETAIL_BODY_Y, by1 = detail.y + detail.h - 2.f;
        const int fit = std::max(1, int((by1 - by0) / line_h + 0.05f)), total = int(V.help_lines_.size());
        const Col tc = rgb(46, 54, 116);
        for (int k = 0; k < total && k < fit; ++k) {
            std::string l = V.help_lines_[size_t(k)];
            if (k == fit - 1 && total > fit && grow < 0.5f) {
                while (!l.empty() && P.text_width(body, size, l + " ...") > x1 - x0 - 10.f) { while (!l.empty() && (l.back() & 0xC0) == 0x80) l.pop_back(); if (!l.empty()) l.pop_back(); }
                l += " ...";
            }
            P.text(body, size, x0, by0 + 7.f + float(k) * line_h, l, tc);
        }
        if (V.help_more_) {   // more to read: the mark points the way it opens / closes
            const float my = by1 - 3.f, up = V.help_open_ ? -1.f : 1.f;
            Poly tri; tri.add(x1 - 4.f, my - 2.2f * up); tri.add(x1 - 7.4f, my + 1.6f * up); tri.add(x1 - 0.6f, my + 1.6f * up);
            P.poly(tri, 0.f, rgb(214, 150, 36));
        }
        P.ga = 1.f;
    }

    // -- hint bar --------------------------------------------------------------------------------------------------------
    struct Hint { int kind; std::string text; };   // kind: icon id
    void keycap(float x, float cy, const std::string& t, float& w) { w = draw_btn(P, bodyb, fs, {SdButton::Cap, t}, x, cy, C_WHITE); }
    // drawn as vectors: the game's own button sprites are only ~20 px and look soft scaled up
    float pad_btn(float x, float cy, const SdButton& b) { return draw_btn(P, bodyb, fs, b, x, cy, C_WHITE); }
    void draw_footer() {
        const float dy = (1.f - e_foot) * 26.f;
        P.ga = e_foot;
        foot = shifted(R_FOOT, 0, dy);
        navy_plate(P, foot.x + 2.f, foot.y, foot.w - 4.f, foot.h, foot.h * 0.5f);
        const float cy = foot.y + foot.h / 2.f, ty = cy + 3.2f, ts = 8.4f * fs;
        float x = foot.x + 22.f, rx = foot.x + foot.w - 22.f;
        auto label = [&](const char* t) { const float w = P.text(bodyb, ts, x, ty, t, C_WHITE); x += w + 14.f; };
        auto label_r = [&](const char* t, float gw) {   // right-aligned: text then the glyph to its left
            const float w = P.text_width(bodyb, ts, t);
            P.text(bodyb, ts, rx - w, ty, t, C_WHITE);
            rx -= w + 3.f + gw;
        };
        const SdButton &ok = S.confirm_cross ? S.btn.cross : S.btn.circle, &cancel = S.confirm_cross ? S.btn.circle : S.btn.cross;
        if (S.kb.active) {
            if (S.device == 0) {
                x += pad_btn(x, cy, ok) + 3.f; label("Press key");
                x += pad_btn(x, cy, cancel) + 3.f; label("Delete");
                x += pad_btn(x, cy, S.btn.start) + 3.f; label("Done");
            } else {
                float w; keycap(x, cy, "Enter", w); x += w + 3.f; label("Done");
                keycap(x, cy, "Esc", w); x += w + 3.f; label("Cancel");
                keycap(x, cy, "Backspace", w); x += w + 3.f; label("Delete");
            }
            P.ga = 1.f;
            return;
        }
        // What Confirm does on the selected row ("" = nothing), and whether left / right change it.
        const SetRow* cur = !S.focus_tabs && S.sel >= 0 && S.sel < int(S.rows.size()) ? &S.rows[size_t(S.sel)] : nullptr;
        const SetKind ck = cur ? cur->kind : SetKind::Submenu;
        const char* act = !cur ? "Open" : cur->disabled ? "" : ck == SetKind::Submenu ? "Open" : ck == SetKind::Text ? "Edit" : ck == SetKind::Toggle ? "Switch"
                        : (ck == SetKind::Action || ck == SetKind::Danger) ? "Select" : "";
        const bool changes = cur && !cur->disabled && (ck == SetKind::Choice || ck == SetKind::Slider || ck == SetKind::Toggle);
        const char* more = V.help_more_ ? (V.help_open_ ? "Less" : "More") : "";
        if (S.device == 0) {
            if (act[0]) { x += pad_btn(x, cy, ok) + 3.f; label(act); }
            x += pad_btn(x, cy, cancel) + 3.f; label((S.in_sub || !S.focus_tabs) ? "Back" : "Close");
            if (more[0]) { x += pad_btn(x, cy, S.btn.triangle) + 3.f; label(more); }
            if (!S.hide_side) { x += pad_btn(x, cy, S.btn.l) + 2.f; x += pad_btn(x, cy, S.btn.r) + 3.f; label("Category"); }
            // right: d-pad glyphs
            const float dk = 0.78f;
            if (false) {
                auto pad = [&](const SdSprite& g, float gx) {
                    draw_sprite(c, g, gx, cy - dk * float(g.h) / 2.f, dk * float(g.w), dk * float(g.h), e_foot);
                    return dk * float(g.w);
                };
                const float w1 = dk * float(T->dpad_left.w + T->dpad_right.w), w2 = dk * float(T->dpad_up.w + T->dpad_down.w);
                label_r("Change", w1);
                float gx = rx; gx += pad(T->dpad_left, gx); pad(T->dpad_right, gx);
                rx -= 14.f;
                label_r("Choose", w2);
                gx = rx; gx += pad(T->dpad_up, gx); pad(T->dpad_down, gx);
            } else {
                if (changes) {
                    label_r("Change", 14.f);
                    menu_arrow(P, rx + 3.f, cy, false, C_WHITE); menu_arrow(P, rx + 11.f, cy, true, C_WHITE);
                    rx -= 14.f;
                }
                label_r("Choose", 14.f);
                for (int k = 0; k < 2; ++k) {   // up / down triangles
                    Poly tri;
                    const float tx = rx + 3.f + float(k) * 8.f;
                    if (k == 0) { tri.add(tx, cy - 3.6f); tri.add(tx + 3.6f, cy + 2.6f); tri.add(tx - 3.6f, cy + 2.6f); }
                    else { tri.add(tx, cy + 3.6f); tri.add(tx + 3.6f, cy - 2.6f); tri.add(tx - 3.6f, cy - 2.6f); }
                    P.poly(tri, 0.f, C_WHITE);
                }
            }
        } else if (S.device == 1) {
            float w;
            if (act[0]) { keycap(x, cy, "Enter", w); x += w + 3.f; label(act); }
            keycap(x, cy, "Esc", w); x += w + 3.f; label((S.in_sub || !S.focus_tabs) ? "Back" : "Close");
            if (more[0]) { keycap(x, cy, "I", w); x += w + 3.f; label(more); }
            if (!S.hide_side) { keycap(x, cy, "Q", w); x += w + 2.f; keycap(x, cy, "E", w); x += w + 3.f; label("Category"); }
            if (changes) {
                label_r("Change", 14.f);
                menu_arrow(P, rx + 3.f, cy, false, C_WHITE); menu_arrow(P, rx + 11.f, cy, true, C_WHITE);
            }
        } else {
            label("Tap to choose");
            label("Drag to scroll");
            label(more[0] ? "Tap the description for more" : "Slide a bar to adjust");
        }
        P.ga = 1.f;
    }

    // -- question dialog (restart now / later) -----------------------------------------------------------------------------
    void draw_dialog() {
        const float p = ease_out(V.dlg_p_);
        V.g_.dlg_btns.clear();
        if (p <= 0.001f) return;
        const SetDialog& D = S.dlg;
        P.ga = 1.f;
        P.rrect(0, 0, float(SCREEN_W), float(c.dh), 0.f, rgb(12, 14, 46, 0.55f * p));
        P.ga = p;
        // Sized to its content: three buttons make it wider, long text wraps and makes it taller (up to most of the screen).
        const int n = int(D.buttons.size());
        const float bw = n >= 3 ? 104.f : 118.f, gap = 14.f, bh = 22.f;
        // A QR code (the Google sign-in link) takes the left of the box: the text is set beside it.
        const bool has_qr = D.qr_n > 0 && int(D.qr.size()) >= D.qr_n * D.qr_n;
        const float qm = has_qr ? std::max(1.f, std::floor(std::min(float(c.dh) - 110.f, 150.f) / float(D.qr_n + 8))) : 0.f;   // design units per module
        const float qside = has_qr ? qm * float(D.qr_n + 8) : 0.f;   // with the 4-module quiet zone all round (white)
        const float w = std::min(float(SCREEN_W) - 20.f, std::max(has_qr ? 400.f : 300.f, float(n) * bw + float(std::max(0, n - 1)) * gap + 36.f));
        const float tw_ = has_qr ? w - qside - 36.f : w - 28.f;   // the text column
        std::vector<std::string> lines;
        {
            size_t a = 0;
            while (a <= D.text.size()) {
                size_t b = D.text.find('\n', a);
                if (b == std::string::npos) b = D.text.size();
                for (const std::string& l : wrap_text(P, body, 8.8f * fs, D.text.substr(a, b - a), tw_, 12)) lines.push_back(l);
                a = b + 1;
            }
        }
        const float max_h = float(c.dh) - 40.f;
        const int max_lines = std::max(1, int((max_h - 34.f - bh - 22.f) / 12.5f));
        if (int(lines.size()) > max_lines) { lines.resize(size_t(max_lines)); lines.back() += " ..."; }
        const float h = std::max(has_qr ? qside + 34.f + bh + 22.f : 124.f, 34.f + float(lines.size()) * 12.5f + bh + 22.f);
        const float x = (float(SCREEN_W) - w) / 2.f, y = (float(c.dh) - h) / 2.f + (1.f - p) * 12.f;
        P.shadow(x, y, w, h, 8.f, 6.f, 0.35f);
        P.rrect(x, y, w, h, 8.f, rgb(236, 238, 252));
        P.rrect(x + 1.f, y + 1.f, w - 2.f, h - 2.f, 7.f, Ramp(rgb(248, 249, 255), rgb(222, 226, 246), y, y + h));
        navy_plate(P, x + 24.f, y - 10.f, w - 48.f, 22.f, 11.f, 0.f);
        P.text(bodyb, 9.6f * fs, x + w / 2.f, y + 5.2f, D.title, C_WHITE, 0, 2);
        float ly = y + 34.f;
        if (has_qr) {
            const float qx = std::floor(x + 14.f), qy = std::floor(y + 30.f);
            P.rrect(qx - 1.f, qy - 1.f, qside + 2.f, qside + 2.f, 2.f, rgb(120, 126, 170));
            P.rrect(qx, qy, qside, qside, 1.5f, rgb(255, 255, 255));
            for (int my = 0; my < D.qr_n; ++my)
                for (int mx = 0; mx < D.qr_n; ++mx)
                    if (D.qr[size_t(my) * size_t(D.qr_n) + size_t(mx)]) P.rrect(qx + qm * float(mx + 4), qy + qm * float(my + 4), qm, qm, 0.f, rgb(0, 0, 0));
            const float cx = x + 14.f + qside + 10.f + tw_ / 2.f;
            for (const std::string& l : lines) { P.text(body, 8.8f * fs, cx, ly, l, C_INK, tw_, 2); ly += 12.5f; }
        } else
        for (const std::string& l : lines) { P.text(body, 8.8f * fs, x + w / 2.f, ly, l, C_INK, w - 24.f, 2); ly += 12.5f; }
        const float by = y + h - bh - 12.f;
        float bx = x + (w - (float(n) * bw + float(n - 1) * gap)) / 2.f;
        for (int i = 0; i < n; ++i) {
            const SetRect r{bx, by, bw, bh};
            V.g_.dlg_btns.push_back(r);
            const bool sel = i == D.sel, hov = i == D.hover;
            if (sel) {
                chev(P, r.x, r.y, r.w, r.h, 6.f, 0.9f, rgb(214, 218, 240));
                Ramp rp(rgb(104, 118, 255), rgb(40, 48, 222), rgb(20, 22, 150), r.y, r.y + r.h);
                chev(P, r.x, r.y, r.w, r.h, 6.f, 0.f, rp);
                chev(P, r.x + 2.f, r.y + 1.f, r.w - 4.f, r.h * 0.42f, 4.f, 0.f, rgb(255, 255, 255, 0.24f));
            } else {
                chev(P, r.x, r.y, r.w, r.h, 6.f, 0.9f, rgb(190, 196, 228));
                chev(P, r.x + 0.8f, r.y + 0.8f, r.w - 1.6f, r.h - 1.6f, 5.f, 0.f, hov ? rgb(206, 212, 250) : rgb(232, 235, 250));
            }
            P.text(bodyb, 9.2f * fs, r.x + r.w / 2.f, r.y + r.h / 2.f + 3.3f, D.buttons[size_t(i)], sel ? C_WHITE : C_INK, r.w - 8.f, 2);
            bx += bw + gap;
        }
        P.ga = 1.f;
    }

    // -- text entry --------------------------------------------------------------------------------------------------------
    void draw_keyboard() {
        const float p = ease_out(V.kb_p_);
        V.g_.keys.clear();
        if (p <= 0.001f) return;
        P.ga = 1.f;
        P.rrect(0, 0, float(SCREEN_W), float(c.dh), 0.f, rgb(12, 14, 46, 0.60f * p));
        P.ga = p;
        const SetRect pn = shifted(R_KB, 0, (1.f - p) * 26.f);
        blit_panel(c, panel_img(3, c.scale), 0, int(std::lround((1.f - p) * 26.f * P.s)), P.ga);
        corner_ticks(P, pn, 2.6f, with_a(GOLD, 0.95f));
        navy_plate(P, pn.x + 14.f, pn.y - 9.f, 168.f, 19.f, 9.5f);
        P.text(bodyb, 10.f * fs, pn.x + 14.f + 84.f, pn.y + 4.4f, S.kb.title, C_WHITE, 150.f, 2);
        // the text field
        const SetRect fld{pn.x + 14.f, pn.y + 18.f, pn.w - 28.f, 22.f};
        V.g_.kb_field = fld;
        P.rrect(fld.x, fld.y, fld.w, fld.h, 4.f, rgb(150, 160, 210), 0.9f);
        P.rrect(fld.x, fld.y, fld.w, fld.h, 4.f, Ramp(rgb(255, 255, 255), rgb(236, 238, 252), fld.y, fld.y + fld.h));
        std::string shown = S.kb.secret ? std::string(S.kb.text.size(), '*') : S.kb.text;
        // keep the end visible
        float tw = P.text_width(bodyb, 10.f * fs, shown);
        while (tw > fld.w - 22.f && shown.size() > 3) { shown.erase(shown.begin()); tw = P.text_width(bodyb, 10.f * fs, "..." + shown); }
        if (tw > fld.w - 22.f || (S.kb.text.size() > shown.size() && !S.kb.secret)) shown = "..." + shown;
        P.clip(fld.y + 1.f, fld.y + fld.h - 1.f);
        const float tw2 = P.text(bodyb, 10.f * fs, fld.x + 8.f, fld.y + 15.2f, shown, C_NAVY);
        P.unclip();
        if (std::fmod(float(V.amb_t_), 1.0f) < 0.55f) P.segment(fld.x + 9.f + tw2, fld.y + 5.f, fld.x + 9.f + tw2, fld.y + fld.h - 5.f, 0.55f, C_INK);
        // keys
        auto keys = settings_keyboard(S.kb.shift, S.kb.symbols);
        const float gx0 = pn.x + 14.f, gw = pn.w - 28.f, kh = 21.f, gap = 3.5f, gy0 = pn.y + 48.f;
        for (size_t r = 0; r < keys.size(); ++r) {
            const float y = gy0 + float(r) * (kh + gap);
            if (r < 4) {
                const float kw = (gw - 9.f * gap) / 10.f;
                for (size_t k = 0; k < keys[r].size(); ++k) keys[r][k].r = SetRect{gx0 + float(k) * (kw + gap), y, kw, kh};
            } else {
                const float ws[7] = {44.f, 44.f, 0.f, 46.f, 46.f, 46.f, 46.f};
                float fixed = 0.f;
                for (float w : ws) fixed += w;
                const float space = gw - fixed - 6.f * gap;
                float x = gx0;
                for (size_t k = 0; k < keys[r].size(); ++k) {
                    const float w = k == 2 ? space : ws[k];
                    keys[r][k].r = SetRect{x, y, w, kh};
                    x += w + gap;
                }
            }
        }
        const int fr = std::clamp(S.kb.row, 0, int(keys.size()) - 1);
        const int fc = std::clamp(S.kb.col, 0, int(keys[size_t(fr)].size()) - 1);
        const SetRect fk = keys[size_t(fr)][size_t(fc)].r;
        if (V.kb_p_ < 0.05f || V.kb_fw_ < 1.f) { V.kb_fx_ = fk.x + fk.w / 2.f; V.kb_fy_ = fk.y + fk.h / 2.f; V.kb_fw_ = fk.w; }
        else {
            const float k = 1.f - std::exp(-lastdt * 24.f);
            V.kb_fx_ += (fk.x + fk.w / 2.f - V.kb_fx_) * k;
            V.kb_fy_ += (fk.y + fk.h / 2.f - V.kb_fy_) * k;
            V.kb_fw_ += (fk.w - V.kb_fw_) * k;
        }
        for (size_t r = 0; r < keys.size(); ++r)
            for (size_t k = 0; k < keys[r].size(); ++k) {
                const SetKey& key = keys[r][k];
                const bool on = (key.kind == 1 && (S.kb.shift || S.kb.symbols)) || (key.kind == 2 && S.kb.symbols);
                Col top = rgb(255, 255, 255), bot = rgb(222, 226, 246), edge = rgb(160, 168, 214);
                if (key.kind == 5) { top = rgb(255, 232, 150); bot = rgb(226, 172, 56); edge = rgb(160, 116, 30); }
                else if (key.kind == 6 || key.kind == 4 || key.kind == 7) { top = rgb(236, 238, 250); bot = rgb(200, 206, 236); }
                else if (on) { top = rgb(255, 232, 150); bot = rgb(230, 180, 70); edge = rgb(160, 116, 30); }
                P.rrect(key.r.x, key.r.y, key.r.w, key.r.h, 4.f, edge, 0.7f);
                P.rrect(key.r.x, key.r.y, key.r.w, key.r.h, 4.f, Ramp(top, bot, key.r.y, key.r.y + key.r.h));
                P.text(bodyb, (key.kind == 0 ? 10.f : 8.2f) * fs, key.r.x + key.r.w / 2.f, key.r.y + key.r.h / 2.f + 3.5f, key.label, key.kind == 5 ? rgb(70, 44, 8) : C_INK, key.r.w - 4.f, 2);
            }
        {   // focus: a royal bar that glides from key to key
            const float w = V.kb_fw_, h = kh, x = V.kb_fx_ - w / 2.f, y = V.kb_fy_ - h / 2.f;
            P.rrect(x, y, w, h, 4.f, rgb(214, 218, 240), 1.0f);
            P.rrect(x, y, w, h, 4.f, Ramp(rgb(104, 118, 255), rgb(40, 48, 222), rgb(20, 22, 150), y, y + h));
            P.rrect(x + 1.f, y + 1.f, w - 2.f, h * 0.42f, 3.f, rgb(255, 255, 255, 0.26f));
            const SetKey& key = keys[size_t(fr)][size_t(fc)];
            P.text(bodyb, (key.kind == 0 ? 10.f : 8.2f) * fs, V.kb_fx_, V.kb_fy_ + 3.5f, key.label, C_WHITE, w - 4.f, 2);
        }
        V.g_.keys = keys;
        P.ga = 1.f;
    }

    // -- open / close ---------------------------------------------------------------------------------------------------------
    void draw_iris() {
        const float p = clamp01(V.p_open_ / 0.42f);
        if (p >= 0.999f) return;
        const float e = ease_io(p);
        const float cx = float(SCREEN_W) / 2.f, cy = float(c.dh) / 2.f, R = e * (310.f + float(c.dh - SCREEN_H) * 0.6f);
        const float s = float(c.scale);
        const float edge = 14.f;
        const float R2 = R * R, Re2 = (R + edge) * (R + edge);
        // outside the circle the canvas is transparent: the game's own picture shows there (a soft edge `edge` wide)
        paint_step(c, {0, 0, c.w, c.h}, [=](Canvas& cv, const PxRect& q) {
            const auto shade = [](uint32_t& px, float veil) { px = (px & 0x00FFFFFFu) | (uint32_t(std::clamp(int((1.f - veil) * 255.f + 0.5f), 0, 255)) << 24); };
            for (int y = q.y0; y < q.y1; ++y) {
                const float dy = (float(y) + 0.5f) / s - cy, dy2 = dy * dy * 1.6f;
                uint32_t* row = &cv.px[size_t(y) * size_t(cv.w)];
                // columns inside the opening are skipped, columns beyond the soft edge get the flat veil: no sqrt for either
                const int xin0 = dy2 >= R2 ? cv.w : int(std::ceil((cx - std::sqrt(R2 - dy2)) * s - 0.5f));
                const int xin1 = dy2 >= R2 ? cv.w : int(std::floor((cx + std::sqrt(R2 - dy2)) * s - 0.5f));
                const bool flat_all = dy2 >= Re2;
                const int xf0 = flat_all ? cv.w : int(std::floor((cx - std::sqrt(Re2 - dy2)) * s - 0.5f));
                const int xf1 = flat_all ? 0 : int(std::ceil((cx + std::sqrt(Re2 - dy2)) * s - 0.5f));
                for (int x = q.x0; x < q.x1; ++x) {
                    if (x >= xin0 && x <= xin1) { x = xin1; continue; }
                    if (flat_all || x <= xf0 || x >= xf1) { shade(row[x], 1.f); continue; }
                    const float dxp = (float(x) + 0.5f) / s - cx;
                    const float d = std::sqrt(dxp * dxp + dy2);
                    if (d <= R) continue;
                    shade(row[x], clamp01((d - R) / edge));
                }
            }
        });
        // a gold ring riding the rim of the opening
        const float ra = std::sin(clamp01(p) * 3.14159f);
        for (int i = 0; i < 3; ++i) P.ring(cx, cy, R / 1.f * (1.f - 0.012f * float(i)), 1.4f - 0.4f * float(i), rgb(250, 220, 130, 0.65f * ra / float(i + 1)));
    }


    // -- Test Controls: the physical controller of the player, raw (before the game's mapping), and what each control does in the game --
    void draw_test_pad(const SetTest& T_, float y0, float y1) {
        const Col edge = rgb(150, 158, 206), off = rgb(58, 62, 92), glow = rgb(255, 214, 92), lit_txt = rgb(30, 30, 60);
        const float x0 = 10.f, w = float(SCREEN_W) - 20.f;
        const float h = 118.f, ytop = y0 + std::max(0.f, (y1 - y0 - h) / 2.f);   // a taller area: the panel stays centred
        P.rrect(x0, ytop, w, h, 8.f, rgb(14, 16, 36, 0.92f));
        P.rrect(x0 + 1.f, ytop + 1.f, w - 2.f, h - 2.f, 7.f, rgb(22, 24, 52, 0.92f));
        if (!T_.pad) {
            P.text(bodyb, 9.f * fs, x0 + w / 2.f, ytop + h / 2.f - 4.f, "No controller for this player", rgb(255, 150, 150), w - 20.f, 2);
            P.text(body, 7.4f * fs, x0 + w / 2.f, ytop + h / 2.f + 9.f, "Keyboard and touch have no sticks, triggers or pad buttons", rgb(150, 156, 200), w - 20.f, 2);
            return;
        }
        auto pad_bit = [&](int i) { return (T_.pad_buttons >> i & 1u) != 0; };
        auto map_of = [&](int i) -> std::string { return i >= 0 && size_t(i) < T_.pad_map.size() && !T_.pad_map[size_t(i)].empty() ? T_.pad_map[size_t(i)] : std::string("nothing"); };
        P.text(bodyb, 8.f * fs, x0 + 8.f, ytop + 12.f, "Controller (raw, before the game's mapping)", rgb(150, 190, 255), 0, 0);
        char b[96];
        // the sticks: nub + raw values + the click (L3 / R3)
        auto stick = [&](float cx, float cy, int rx, int ry, int click, const char* nm, const std::string& game) {
            const float R = 19.f;
            const bool cl = pad_bit(click);
            P.ring(cx, cy, R + 2.f, 2.f, cl ? glow : edge);
            P.rrect(cx - R, cy - R, 2.f * R, 2.f * R, R, cl ? rgb(70, 62, 30) : rgb(18, 20, 44));
            P.ring(cx, cy, R * 0.5f, 0.8f, rgb(70, 74, 110));
            const float dx = float(rx) / 32768.f, dy = float(ry) / 32768.f;
            const float mag = std::sqrt(dx * dx + dy * dy), k = mag > 1.f ? 1.f / mag : 1.f;
            const float nx = cx + dx * k * (R - 6.f), ny = cy + dy * k * (R - 6.f);
            const bool moved = rx != 0 || ry != 0;
            if (moved) P.segment(cx, cy, nx, ny, 1.2f, rgb(255, 214, 92, 0.7f));
            P.rrect(nx - 7.f, ny - 7.f, 14.f, 14.f, 7.f, moved || cl ? glow : edge);
            P.rrect(nx - 5.5f, ny - 5.5f, 11.f, 11.f, 5.5f, moved || cl ? rgb(255, 232, 150) : off);
            P.text(bodyb, 7.8f * fs, cx, cy - R - 4.f, nm, C_SILVER, 0, 2);
            std::snprintf(b, sizeof b, "X %d   Y %d", rx, ry); P.text(body, 6.8f * fs, cx, cy + R + 10.f, b, rgb(190, 196, 236), 88.f, 2);
            P.text(body, 6.4f * fs, cx, cy + R + 20.f, std::string(click == 7 ? "L3 " : "R3 ") + (cl ? "DOWN" : "up") + " > " + game, cl ? glow : rgb(120, 126, 170), 118.f, 2);
        };
        stick(x0 + 48.f, ytop + 48.f, T_.lrx, T_.lry, 7, "Left stick", map_of(7));
        stick(x0 + 144.f, ytop + 48.f, T_.rx, T_.ry, 8, "Right stick", map_of(8));
        // L2 / R2: analogue bars
        auto trig = [&](float y, int v, const char* nm, const std::string& game) {
            const float bx = x0 + 214.f, bw = 64.f, f = std::max(0.f, std::min(1.f, float(v) / 32767.f));
            const bool on = f > 0.18f;   // the runtime's press threshold (default 6000 / 32767)
            P.text(bodyb, 8.f * fs, bx - 4.f, y + 8.f, nm, on ? glow : C_SILVER, 0, 1);
            P.rrect(bx, y, bw, 10.f, 4.f, edge);
            P.rrect(bx + 1.f, y + 1.f, bw - 2.f, 8.f, 3.f, rgb(18, 20, 44));
            if (f > 0.f) P.rrect(bx + 1.f, y + 1.f, std::max(3.f, (bw - 2.f) * f), 8.f, 3.f, on ? glow : rgb(120, 140, 230));
            std::snprintf(b, sizeof b, "%3d%%", int(f * 100.f + 0.5f));
            P.text(bodyb, 7.4f * fs, bx + bw + 4.f, y + 8.f, b, on ? glow : rgb(190, 196, 236), 0, 0);
            P.text(body, 6.4f * fs, bx, y + 18.f, std::string(on ? "DOWN   " : "") + "game: " + (game.empty() ? std::string("nothing") : "PSP " + game), rgb(120, 126, 170), 150.f, 0);
        };
        trig(ytop + 26.f, T_.lt, "L2", T_.l2_map);
        trig(ytop + 56.f, T_.rt, "R2", T_.r2_map);
        // the other buttons by their SDL names, lit while down
        {
            struct Ch { int id; const char* n; };
            static const Ch rows[3][5] = {{{0, "A"}, {1, "B"}, {2, "X"}, {3, "Y"}, {-1, ""}},
                                          {{9, "LB"}, {10, "RB"}, {4, "Back"}, {5, "Guide"}, {6, "Start"}},
                                          {{11, "Up"}, {12, "Down"}, {13, "Left"}, {14, "Right"}, {-1, ""}}};
            const float cx0 = x0 + 316.f, cw = 26.f, ch = 12.f, g = 2.f;
            for (int r = 0; r < 3; ++r)
                for (int i = 0; i < 5; ++i) {
                    const Ch& e = rows[r][i];
                    if (e.id < 0) continue;
                    const float x = cx0 + float(i) * (cw + g), y = ytop + 20.f + float(r) * (ch + g);
                    const bool on = pad_bit(e.id);
                    P.rrect(x - 1.f, y - 1.f, cw + 2.f, ch + 2.f, 4.f, on ? glow : edge);
                    P.rrect(x, y, cw, ch, 3.f, on ? glow : off);
                    P.text(bodyb, 6.6f * fs, x + cw / 2.f, y + 9.f, e.n, on ? lit_txt : C_SILVER, cw - 2.f, 2);
                }
        }
        // what is down right now, and what the game does with it
        std::string list;
        static const char* const names[21] = {"A", "B", "X", "Y", "Back", "Guide", "Start", "L3", "R3", "LB", "RB", "Up", "Down", "Left", "Right",
                                              "Misc1", "Paddle1", "Paddle2", "Paddle3", "Paddle4", "Touchpad"};
        for (int i = 0; i < 21; ++i) if (pad_bit(i)) { if (!list.empty()) list += "    "; list += std::string(names[i]) + " > " + map_of(i); }
        if (list.empty()) list = "(no button down)";
        P.text(bodyb, 7.6f * fs, x0 + w / 2.f, ytop + h - 24.f, list, list[0] == '(' ? rgb(120, 126, 170) : glow, w - 16.f, 2);
        P.text(body, 6.8f * fs, x0 + w / 2.f, ytop + h - 10.f, "Button > what the game does with it (nothing = ignored).  L / R Buttons = Triggers moves L / R to L2 / R2.", rgb(120, 126, 170), w - 16.f, 2);
    }

    // -- Test Controls: a PSP drawn with shapes; each control lights while the input reads it ---------------------------------
    void draw_test() {
        const SetTest& T_ = S.test;
        P.ga = 1.f;
        V.g_.test_tabs.clear();
        V.g_.test_views.clear();
        const float dh = float(c.dh), oy = (dh - float(SCREEN_H)) / 2.f;
        const bool stacked = dh >= 380.f;                         // tall: the PSP and the controller panel together; else one view at a time
        const bool show_psp = stacked || T_.view == 0, show_pad = stacked || T_.view == 1;   // a tall canvas: the drawing stays centred
        const Col off = rgb(58, 62, 92), edge = rgb(150, 158, 206), glow = rgb(255, 214, 92), lit_txt = rgb(30, 30, 60);
        auto pressed = [&](uint32_t bit) { return (T_.buttons & bit) != 0; };
        // header: title, the player tabs, Exit
        themed_title(P, cinzel ? cinzel : bodyb, 16.f, 27.f, "Test Controls", rgb(255, 255, 255), rgb(46, 44, 120));   // the Settings heading
        {
            const SetRect ex{392.f, 6.f, 78.f, 19.f};
            V.g_.test_exit = ex;
            navy_plate(P, ex.x, ex.y, ex.w, ex.h, ex.h * 0.5f);
            P.text(bodyb, 9.f * fs, ex.x + ex.w / 2.f, ex.y + 13.f, "Exit", C_WHITE, ex.w - 6.f, 2);
        }
        if (!stacked) {
            static const char* const vn[2] = {"PSP", "Controller"};
            for (int i = 0; i < 2; ++i) {
                const SetRect r{236.f + float(i) * 76.f, 6.f, 72.f, 19.f};   // right of the heading
                V.g_.test_views.push_back(r);
                const bool sel = i == T_.view;
                if (sel) navy_plate(P, r.x, r.y, r.w, r.h, r.h * 0.5f); else P.rrect(r.x, r.y, r.w, r.h, r.h * 0.5f, rgb(208, 212, 238));
                P.text(bodyb, 9.f * fs, r.x + r.w / 2.f, r.y + 13.f, vn[i], sel ? C_WHITE : C_INK, r.w - 6.f, 2);
            }
        }
        const int n = int(T_.players.size());
        const float tw = 92.f, tg = 8.f, tx0 = (float(SCREEN_W) - (float(n) * tw + float(n - 1) * tg)) / 2.f, ty = 36.f;
        for (int i = 0; i < n; ++i) {
            const SetRect r{tx0 + float(i) * (tw + tg), ty, tw, 17.f};
            V.g_.test_tabs.push_back(r);
            const bool sel = i == T_.player;
            if (sel) navy_plate(P, r.x, r.y, r.w, r.h, r.h * 0.5f); else P.rrect(r.x, r.y, r.w, r.h, r.h * 0.5f, rgb(208, 212, 238));
            P.text(bodyb, 9.f * fs, r.x + r.w / 2.f, r.y + 12.f, T_.players[size_t(i)], sel ? C_WHITE : C_INK, r.w - 8.f, 2);
        }
        if (show_psp) {
        // the PSP: shoulders, body, screen
        const float bx = 62.f, by = stacked ? 74.f : 82.f + oy * 0.5f, bw = 356.f, bh = 140.f;
        auto shoulder = [&](float x, uint32_t bit, const char* name) {
            const bool on = pressed(bit);
            P.rrect(x, by - 12.f, 84.f, 16.f, 7.f, on ? glow : edge);
            P.rrect(x + 1.5f, by - 10.5f, 81.f, 13.f, 6.f, on ? glow : rgb(44, 46, 76));
            P.text(bodyb, 9.f * fs, x + 42.f, by - 0.5f, name, on ? lit_txt : C_SILVER, 0, 2);
        };
        shoulder(bx + 8.f, 0x0100, "L");
        shoulder(bx + bw - 92.f, 0x0200, "R");
        P.shadow(bx, by, bw, bh, 26.f, 8.f, 0.40f);
        P.rrect(bx, by, bw, bh, 26.f, edge);
        P.rrect(bx + 2.f, by + 2.f, bw - 4.f, bh - 4.f, 24.f, Ramp(rgb(52, 56, 98), rgb(30, 32, 62), by, by + bh));
        // screen with the live numbers
        const SetRect sc{bx + 82.f, by + 14.f, 192.f, 108.f};
        P.rrect(sc.x - 2.f, sc.y - 2.f, sc.w + 4.f, sc.h + 4.f, 6.f, rgb(110, 116, 170));
        P.rrect(sc.x, sc.y, sc.w, sc.h, 5.f, rgb(14, 16, 36));
        const float cxm = sc.x + sc.w / 2.f;
        P.text(bodyb, 9.f * fs, cxm, sc.y + 14.f, T_.players.empty() ? "" : T_.players[size_t(T_.player)], rgb(150, 190, 255), sc.w - 10.f, 2);
        P.text(body, 7.4f * fs, cxm, sc.y + 25.f, T_.device, rgb(150, 156, 200), sc.w - 10.f, 2);
        if (T_.present) {
            char b[64];
            std::snprintf(b, sizeof b, "Stick  X %3d   Y %3d", T_.lx, T_.ly);
            P.text(bodyb, 9.f * fs, cxm, sc.y + 44.f, b, C_WHITE, sc.w - 8.f, 2);
            const float dx = (float(T_.lx) - 128.f) / 128.f, dy = (float(T_.ly) - 128.f) / 128.f;
            std::snprintf(b, sizeof b, "%+.2f  %+.2f", dx, dy);
            P.text(body, 8.f * fs, cxm, sc.y + 56.f, b, rgb(190, 196, 236), sc.w - 8.f, 2);
            static const struct { uint32_t bit; const char* n; } names[] = {{0x0100, "L"}, {0x0200, "R"}, {0x0010, "Up"}, {0x0040, "Down"}, {0x0080, "Left"}, {0x0020, "Right"},
                {0x4000, "Cross"}, {0x2000, "Circle"}, {0x8000, "Square"}, {0x1000, "Triangle"}, {0x0008, "Start"}, {0x0001, "Select"}};
            std::string list;
            for (auto& nm : names) if (pressed(nm.bit)) { if (!list.empty()) list += "  "; list += nm.n; }
            if (list.empty()) list = "(no button)";
            P.text(bodyb, 8.4f * fs, cxm, sc.y + 76.f, list, glow, sc.w - 8.f, 2);
            P.text(body, 7.2f * fs, cxm, sc.y + 98.f, "PSP input after the game's mapping", rgb(120, 126, 170), sc.w - 8.f, 2);
        } else {
            P.text(bodyb, 8.6f * fs, cxm, sc.y + 62.f, "No controller for this player", rgb(255, 150, 150), sc.w - 8.f, 2);
            P.text(body, 7.4f * fs, cxm, sc.y + 76.f, "Connect one (a second pad", rgb(150, 156, 200), sc.w - 8.f, 2);
            P.text(body, 7.4f * fs, cxm, sc.y + 86.f, "stands in for split screen)", rgb(150, 156, 200), sc.w - 8.f, 2);
        }
        // d-pad
        {
            const float cx = bx + 44.f, cy = by + 46.f;
            struct Arm { float x, y, w, h; uint32_t bit; };
            const Arm arms[4] = {{cx - 8.f, cy - 25.f, 16.f, 19.f, 0x0010}, {cx - 8.f, cy + 6.f, 16.f, 19.f, 0x0040},
                                 {cx - 25.f, cy - 8.f, 19.f, 16.f, 0x0080}, {cx + 6.f, cy - 8.f, 19.f, 16.f, 0x0020}};
            P.rrect(cx - 9.f, cy - 9.f, 18.f, 18.f, 2.f, edge);
            for (const Arm& a : arms) {
                const bool on = pressed(a.bit);
                P.rrect(a.x - 1.f, a.y - 1.f, a.w + 2.f, a.h + 2.f, 4.f, on ? glow : edge);
                P.rrect(a.x, a.y, a.w, a.h, 3.f, on ? glow : off);
            }
            P.rrect(cx - 7.f, cy - 7.f, 14.f, 14.f, 2.f, off);
            auto tri = [&](float x, float y, float dx, float dy, bool on) {   // an arrow head on an arm
                const Col k = on ? lit_txt : C_SILVER;
                P.segment(x + dy * 4.f - dx * 3.f, y + dx * 4.f + dy * 3.f, x + dx * 3.f, y + dy * 3.f, 1.f, k);
                P.segment(x - dy * 4.f - dx * 3.f, y - dx * 4.f + dy * 3.f, x + dx * 3.f, y + dy * 3.f, 1.f, k);
            };
            tri(cx, cy - 16.f, 0, -1, pressed(0x0010)); tri(cx, cy + 16.f, 0, 1, pressed(0x0040));
            tri(cx - 16.f, cy, -1, 0, pressed(0x0080)); tri(cx + 16.f, cy, 1, 0, pressed(0x0020));
        }
        // analog stick (the nub moves with the left stick; it lights while off centre)
        {
            const float cx = bx + 44.f, cy = by + 108.f, R = 17.f;
            P.ring(cx, cy, R + 2.f, 2.f, edge);
            P.rrect(cx - R, cy - R, 2.f * R, 2.f * R, R, rgb(22, 24, 48));
            const float dx = (float(T_.lx) - 128.f) / 128.f, dy = (float(T_.ly) - 128.f) / 128.f;
            const float mag = std::sqrt(dx * dx + dy * dy), cl = mag > 1.f ? 1.f / mag : 1.f;
            const float nx = cx + dx * cl * (R - 5.f), ny = cy + dy * cl * (R - 5.f);
            const bool moved = T_.lx != 128 || T_.ly != 128;
            P.ring(cx, cy, R * 0.5f, 0.8f, rgb(70, 74, 110));
            if (moved) P.segment(cx, cy, nx, ny, 1.2f, rgb(255, 214, 92, 0.7f));
            P.rrect(nx - 7.f, ny - 7.f, 14.f, 14.f, 7.f, moved ? glow : edge);
            P.rrect(nx - 5.5f, ny - 5.5f, 11.f, 11.f, 5.5f, moved ? rgb(255, 232, 150) : off);
        }
        // face buttons
        {
            const float cx = bx + bw - 44.f, cy = by + 46.f, d = 19.f, r = 9.5f;
            struct Fb { float x, y; uint32_t bit; int kind; Col col; };
            const Fb fb[4] = {{cx, cy - d, 0x1000, 0, rgb(72, 214, 130)}, {cx + d, cy, 0x2000, 1, rgb(240, 90, 96)},
                              {cx, cy + d, 0x4000, 2, rgb(96, 150, 255)}, {cx - d, cy, 0x8000, 3, rgb(240, 150, 220)}};
            for (const Fb& f : fb) {
                const bool on = pressed(f.bit);
                const Col sym = on ? lit_txt : f.col;
                P.rrect(f.x - r - 1.f, f.y - r - 1.f, 2.f * r + 2.f, 2.f * r + 2.f, r + 1.f, on ? glow : edge);
                P.rrect(f.x - r, f.y - r, 2.f * r, 2.f * r, r, on ? glow : off);
                switch (f.kind) {
                case 0: P.segment(f.x, f.y - 4.6f, f.x - 4.2f, f.y + 3.2f, 0.9f, sym); P.segment(f.x, f.y - 4.6f, f.x + 4.2f, f.y + 3.2f, 0.9f, sym); P.segment(f.x - 4.2f, f.y + 3.2f, f.x + 4.2f, f.y + 3.2f, 0.9f, sym); break;
                case 1: P.ring(f.x, f.y, 4.4f, 1.8f, sym); break;
                case 2: P.segment(f.x - 3.8f, f.y - 3.8f, f.x + 3.8f, f.y + 3.8f, 0.95f, sym); P.segment(f.x - 3.8f, f.y + 3.8f, f.x + 3.8f, f.y - 3.8f, 0.95f, sym); break;
                default: P.segment(f.x - 3.8f, f.y - 3.8f, f.x + 3.8f, f.y - 3.8f, 0.9f, sym); P.segment(f.x - 3.8f, f.y + 3.8f, f.x + 3.8f, f.y + 3.8f, 0.9f, sym);
                         P.segment(f.x - 3.8f, f.y - 3.8f, f.x - 3.8f, f.y + 3.8f, 0.9f, sym); P.segment(f.x + 3.8f, f.y - 3.8f, f.x + 3.8f, f.y + 3.8f, 0.9f, sym); break;
                }
            }
        }
        // Select / Start
        {
            const float y = by + 118.f;
            auto pill = [&](float cx, uint32_t bit, const char* name) {
                const bool on = pressed(bit);
                P.rrect(cx - 15.f, y - 5.f, 30.f, 10.f, 5.f, on ? glow : edge);
                P.rrect(cx - 14.f, y - 4.f, 28.f, 8.f, 4.f, on ? glow : off);
                P.text(body, 6.4f * fs, cx, y + 13.f, name, C_SILVER, 0, 2);
            };
            pill(bx + bw - 96.f, 0x0001, "SELECT");
            pill(bx + bw - 50.f, 0x0008, "START");
        }
        }   // show_psp
        if (show_pad) draw_test_pad(T_, stacked ? 226.f : 68.f, stacked ? dh - 40.f : dh - 44.f);
        // hints
        {
            // the Settings footer plate; every button is under test here, so the ways out are holds
            navy_plate(P, 12.f, dh - 29.f, float(SCREEN_W) - 24.f, 26.f, 13.f);
            P.text(bodyb, 7.8f * fs, float(SCREEN_W) / 2.f, dh - 18.5f,
                   std::string("Hold START + SELECT: leave") + (T_.keyboard ? "  (or Esc)" : "") + "     Hold L + R: next player" + (T_.keyboard ? "  (or PageDown)" : ""), C_WHITE, float(SCREEN_W) - 60.f, 2);
            P.text(bodyb, 7.8f * fs, float(SCREEN_W) / 2.f, dh - 8.5f, "Hold SELECT + R: PSP / Controller view", C_WHITE, float(SCREEN_W) - 60.f, 2);
            auto bar = [&](float y, float f, Col k) {
                if (f <= 0.f) return;
                const float w = 200.f, x = (float(SCREEN_W) - w) / 2.f;
                P.rrect(x, y, w, 3.f, 1.5f, rgb(190, 196, 228));
                P.rrect(x, y, std::max(3.f, w * std::min(1.f, f)), 3.f, 1.5f, k);
            };
            bar(dh - 34.f, T_.exit_frac, rgb(230, 90, 100));
            bar(dh - 38.f, T_.next_frac > 0.f && T_.exit_frac <= 0.f ? T_.next_frac : 0.f, rgb(60, 80, 230));
            bar(dh - 42.f, T_.view_frac > 0.f && T_.exit_frac <= 0.f ? T_.view_frac : 0.f, rgb(40, 170, 110));
        }
    }

    float lastdt = 0.016f;
    void draw_all() {
        using Clk = std::chrono::steady_clock;
        static thread_local double acc[8] = {}; static thread_local int cnt = 0;
        auto tick = [&](int i, Clk::time_point& t0) { const auto t1 = Clk::now(); acc[i] += std::chrono::duration<double, std::milli>(t1 - t0).count(); t0 = t1; };
        auto t0 = Clk::now();
        V.g_.back = SetRect{};
        if (S.test.active) { draw_background(); draw_test(); return; }
        V.g_.test_tabs.clear(); V.g_.test_exit = SetRect{};
        draw_background(); tick(0, t0);
        draw_header(); tick(1, t0);
        V.g_.back = back;
        if (S.hide_side) { V.g_.cats.clear(); V.g_.side = SetRect{}; side = SetRect{}; }
        else draw_sidebar();
        tick(2, t0);
        draw_list(); tick(3, t0);
        draw_detail(); tick(4, t0);
        draw_footer(); tick(5, t0);
        draw_keyboard();
        draw_dialog();
        draw_iris(); tick(6, t0);
        if (std::getenv("PSPRECOMP_SETTINGS_PROFILE") && ++cnt == 120) {
            std::fprintf(stderr, "[SETTINGS] draw ms: bg %.1f header %.1f side %.1f list %.1f detail %.1f footer %.1f kb+iris %.1f\n", acc[0]/cnt, acc[1]/cnt, acc[2]/cnt, acc[3]/cnt, acc[4]/cnt, acc[5]/cnt, acc[6]/cnt);
            cnt = 0; for (double& a : acc) a = 0;
        }
    }
};

}  // namespace

bool SettingsView::at_rest(const SetScene& s) const { return calm_ >= 1.f && !moving_ && !opening_or_closing() && theme().get() == shown_theme_ && s == shown_; }
void SettingsView::render(Canvas& c, const SetScene& s, double now_ms) {
    const float dt = last_ms_ < 0 ? 0.f : float(std::clamp((now_ms - last_ms_) / 1000.0, 0.0, 0.1));
    last_ms_ = now_ms;
    if (moving_ || !(s == shown_)) busy_ms_ = now_ms;
    shown_ = s; shown_theme_ = theme().get();
    // four seconds after the last change what moves on its own comes to rest (a long help text once it was shown twice, at its start)
    const bool rest = still_ || (now_ms - busy_ms_ > 4000.0 && (help_cyc_ <= 0.f || (help_t_ >= 2.f * help_cyc_ && std::fmod(help_t_, help_cyc_) < 1.2f)));
    calm_ = clamp01(calm_ + (rest ? dt / 0.8f : -dt / 0.25f));
    t_ += dt * (1.f - calm_);
    help_t_ += dt;
    if (t_ - amb_t_ >= 0.025) amb_t_ = t_;
    if (help_t_ - amb_help_ >= 0.025f) amb_help_ = help_t_;
    if (c.dh != g_layout_dh) {   // the canvas height changed (a tall window): stretch the panels
        layout_for(c.dh);
        R_KB = R0_KB; R_KB.y += float(c.dh - SCREEN_H) / 2.f;
    }
    ROW_PITCH = s.device == 2 ? 18.5f : 15.5f; HEAD_H = s.device == 2 ? 15.f : 12.5f;
    SettingsDraw D(*this, s, c);
    D.lastdt = dt;
    D.step(dt);
    static thread_local DrawList steps;
    const uint64_t art_id = uint64_t(reinterpret_cast<uintptr_t>(shown_theme_)) * 31u + g_theme_gen.load() * 0x100000001B3ull, theme_id = art_id + g_glyph_gen.load();
    if (g_kept.scale != c.scale || g_kept.dh != c.dh || g_kept.theme != art_id) {
        g_kept = KeptImages();
        g_kept.scale = c.scale; g_kept.dh = c.dh; g_kept.theme = art_id;
    }
    D.keep_images();
    steps.begin(c, theme_id);
    tl_list = &steps;
    D.draw_all();
    tl_list = nullptr;
    const size_t n = steps.finish(c);
    static const bool prof = std::getenv("PSPRECOMP_SETTINGS_PROFILE") != nullptr;
    if (prof) {
        static double share = 0; static size_t cnt = 0;
        share += double(n) / double(c.px.size());
        if (++cnt == 120) { std::fprintf(stderr, "[SETTINGS] painted %.1f %% of the picture, %zu steps\n", 100.0 * share / 120.0, steps.steps()); share = 0; cnt = 0; }
    }
    static const bool check = std::getenv("PSPRECOMP_SETTINGS_CHECK") != nullptr;   // debug: is it what painting everything gives?
    if (check) {
        Canvas whole(c.scale, c.dh);
        steps.begin(whole, 0);
        tl_list = &steps;
        const SettingsView was = *this;
        SettingsDraw E(*this, s, whole);
        E.lastdt = 0.f; E.compute_rows();
        E.e_hdr = D.e_hdr; E.e_side = D.e_side; E.e_list = D.e_list; E.e_detail = D.e_detail; E.e_foot = D.e_foot; E.list_scroll = D.list_scroll;
        E.draw_all();
        tl_list = nullptr;
        steps.finish(whole);
        *this = was;
        size_t bad = 0;
        for (size_t i = 0; i < whole.px.size(); ++i) bad += whole.px[i] != c.px[i];
        static size_t pics = 0, wrong = 0;
        ++pics; wrong += bad != 0;
        if (bad || pics % 200 == 0) std::fprintf(stderr, "[SETTINGS] check: %zu pictures, %zu wrong, %zu pixels differ now\n", pics, wrong, bad);
    }
}
bool SettingsView::can_wait(const SetScene& s, double now_ms) const {
    if (at_rest(s)) return true;
    return now_ms - last_ms_ < 25.0 && !moving_ && !opening_or_closing() && theme().get() == shown_theme_ && s == shown_;
}
void settings_free_images(std::shared_ptr<Canvas> canvas) {
    KeptImages k = std::move(g_kept);
    g_kept = KeptImages();
    try { std::thread([k = std::move(k), canvas = std::move(canvas)] {}).detach(); } catch (const std::system_error&) {}   // (no thread to be had: they go here)
}
