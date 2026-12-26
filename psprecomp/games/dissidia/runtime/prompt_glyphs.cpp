// games/dissidia/runtime/prompt_glyphs.cpp — see prompt_glyphs.h.
#include "prompt_glyphs.h"
#include <algorithm>
#include <cmath>

namespace dissidia {

void layer_round_box(MenuLayer& L, float x0, float y0, float x1, float y1, float rad, LayerColor top, LayerColor bot) {
    L.note(0x52524354u); for (float v : {x0, y0, x1, y1, rad, top.r, top.g, top.b, top.a, bot.r, bot.g, bot.b, bot.a, L.opacity, L.PX(0.f), L.PY(0.f), L.S()}) L.notef(v);
    if (!L.want_raster()) return;
    const float S = L.S(), px0 = L.PX(x0), py0 = L.PY(y0), px1 = L.PX(x1), py1 = L.PY(y1), pr = std::max(0.5f, rad * S);
    const int ix0 = std::max(0, static_cast<int>(px0) - 1), ix1 = std::min(L.width() - 1, static_cast<int>(px1) + 1);
    const int iy0 = std::max(0, static_cast<int>(py0) - 1), iy1 = std::min(L.height() - 1, static_cast<int>(py1) + 1);
    const float cx = (px0 + px1) * 0.5f, cy = (py0 + py1) * 0.5f, hw = (px1 - px0) * 0.5f - pr, hh = (py1 - py0) * 0.5f - pr;
    for (int y = iy0; y <= iy1; y++) {
        const float k = std::clamp((static_cast<float>(y) + 0.5f - py0) / std::max(1.f, py1 - py0), 0.f, 1.f);
        const LayerColor c{top.r + (bot.r - top.r) * k, top.g + (bot.g - top.g) * k, top.b + (bot.b - top.b) * k, top.a + (bot.a - top.a) * k};
        for (int x = ix0; x <= ix1; x++) {
            const float qx = std::max(0.f, std::fabs(static_cast<float>(x) + 0.5f - cx) - hw), qy = std::max(0.f, std::fabs(static_cast<float>(y) + 0.5f - cy) - hh);
            const float a = std::clamp(pr + 0.5f - std::hypot(qx, qy), 0.f, 1.f) * c.a;
            if (a > 0.003f) L.blend(x, y, c.r, c.g, c.b, a);
        }
    }
}

void layer_disc(MenuLayer& L, float cx, float cy, float r, LayerColor c, float ring) {
    L.note(0x44495343u); for (float v : {cx, cy, r, c.r, c.g, c.b, c.a, ring, L.opacity, L.PX(0.f), L.PY(0.f), L.S()}) L.notef(v);
    if (!L.want_raster()) return;
    const float S = L.S(), pcx = L.PX(cx), pcy = L.PY(cy), pr = r * S, pt = ring * S;
    const int x0 = std::max(0, static_cast<int>(pcx - pr - 2)), x1 = std::min(L.width() - 1, static_cast<int>(pcx + pr + 2));
    const int y0 = std::max(0, static_cast<int>(pcy - pr - 2)), y1 = std::min(L.height() - 1, static_cast<int>(pcy + pr + 2));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float d = std::hypot(static_cast<float>(x) + 0.5f - pcx, static_cast<float>(y) + 0.5f - pcy);
        float a = std::clamp(pr + 0.5f - d, 0.f, 1.f);
        if (pt > 0.f) a = std::min(a, std::clamp(d - (pr - pt) + 0.5f, 0.f, 1.f));
        a *= c.a; if (a > 0.003f) L.blend(x, y, c.r, c.g, c.b, a);
    }
}

void layer_lines(MenuLayer& L, const std::vector<float>& seg, float thick, LayerColor c) {
    L.note(0x53454753u); for (float v : seg) L.notef(v); for (float v : {thick, c.r, c.g, c.b, c.a, L.opacity, L.PX(0.f), L.PY(0.f), L.S()}) L.notef(v);
    if (!L.want_raster() || seg.size() < 4) return;
    const float pt = std::max(1.f, thick * L.S());
    std::vector<float> p(seg.size()); float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (size_t i = 0; i + 1 < seg.size(); i += 2) { p[i] = L.PX(seg[i]); p[i + 1] = L.PY(seg[i + 1]); bx0 = std::min(bx0, p[i]); bx1 = std::max(bx1, p[i]); by0 = std::min(by0, p[i + 1]); by1 = std::max(by1, p[i + 1]); }
    const int x0 = std::max(0, static_cast<int>(bx0 - pt - 1)), x1 = std::min(L.width() - 1, static_cast<int>(bx1 + pt + 1));
    const int y0 = std::max(0, static_cast<int>(by0 - pt - 1)), y1 = std::min(L.height() - 1, static_cast<int>(by1 + pt + 1));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float qx = static_cast<float>(x) + 0.5f, qy = static_cast<float>(y) + 0.5f; float dmin = 1e9f;
        for (size_t i = 0; i + 3 < p.size(); i += 4) {
            const float ax = p[i], ay = p[i + 1], vx = p[i + 2] - ax, vy = p[i + 3] - ay, l2 = vx * vx + vy * vy;
            const float t = l2 > 0.f ? std::clamp(((qx - ax) * vx + (qy - ay) * vy) / l2, 0.f, 1.f) : 0.f;
            dmin = std::min(dmin, std::hypot(qx - (ax + t * vx), qy - (ay + t * vy)));
        }
        const float a = std::clamp(pt * 0.5f + 0.5f - dmin, 0.f, 1.f) * c.a;
        if (a > 0.003f) L.blend(x, y, c.r, c.g, c.b, a);
    }
}

namespace {

const char* const kPspWord[PSP_BTN_COUNT] = {"Cross", "Circle", "Square", "Triangle", "L", "R", "Start", "Select"};   // the order of PspPromptButton

// What to draw for a button: a face button at a place of the pad, an arrow, or a word on a key (`pill`: the pad's own Start or Select, a dark pill).
struct Cap { int style = 0, pos = 0; std::string word; bool pill = false, unbound = false; };
Cap cap_of(int button) {
    const PspPrompts p = psp_input_prompts();
    const int b = std::clamp(button, 0, PSP_BTN_COUNT - 1);
    Cap c;
    c.style = p.style; c.pos = p.button[b].pos; c.word = p.button[b].name;
    if (c.pos == PSP_POS_NONE) {   // nothing presses it: the PSP's own symbol, greyed
        c.style = PSP_PROMPT_PSP; c.unbound = true;
        c.pos = b <= PSP_BTN_TRIANGLE ? b : b == PSP_BTN_START ? PSP_POS_START : b == PSP_BTN_SELECT ? PSP_POS_SELECT : PSP_POS_NAMED;   // (the face buttons and their places count alike)
        c.word = kPspWord[b];
    }
    c.pill = c.pos == PSP_POS_START || c.pos == PSP_POS_SELECT;
    return c;
}
bool is_face(const Cap& c) { return c.pos >= PSP_POS_SOUTH && c.pos <= PSP_POS_NORTH; }
bool is_arrow(const Cap& c) { return c.pos >= PSP_POS_UP && c.pos <= PSP_POS_LEFT; }
float word_em(const Cap& c, float r) { return c.pill ? 1.24f * r : r * (c.word.size() > 2 ? 0.8f : 1.05f); }
float word_pad(const Cap& c, float r) { return c.pill ? 1.6f * r : 0.8f * r; }
float cap_width(MenuLayer& L, const Cap& c, float r) {
    if (is_face(c) || is_arrow(c)) return 2.f * r;
    return std::max(c.pill ? 2.4f * r : 2.f * r, L.text(c.word, true, word_em(c, r), 0, 0, LayerColor{0, 0, 0, 0}, true) + word_pad(c, r));
}

}  // namespace

std::string prompt_word(int button) {
    const Cap c = cap_of(button);
    if (c.style == PSP_PROMPT_PSP || c.word.empty()) return kPspWord[std::clamp(button, 0, PSP_BTN_COUNT - 1)];
    if (c.pill && c.word == "+") return "Plus";
    if (c.pill && c.word == "-") return "Minus";
    return c.word;
}

std::string prompt_text(const std::string& text) {
    static const char* const kMark[PSP_BTN_COUNT] = {"cross", "circle", "square", "triangle", "l", "r", "start", "select"};
    std::string out;
    for (size_t i = 0; i < text.size();) {
        const size_t e = text[i] == '{' ? text.find('}', i) : std::string::npos;
        int b = -1;
        if (e != std::string::npos) for (int k = 0; k < PSP_BTN_COUNT; ++k) if (!text.compare(i + 1, e - i - 1, kMark[k])) b = k;
        if (b < 0) { out += text[i++]; continue; }
        out += prompt_word(b);
        i = e + 1;
    }
    return out;
}

float prompt_glyph_width(MenuLayer& L, int button, float r) { return cap_width(L, cap_of(button), r); }

void prompt_glyph(MenuLayer& L, int button, float cx, float cy, float r, bool dim, float max_w) {
    const Cap c = cap_of(button);
    dim |= c.unbound;
    const auto grey = [&](LayerColor k) { if (!dim) return k; const float l = 0.3f * k.r + 0.59f * k.g + 0.11f * k.b; return LayerColor{l * 0.7f, l * 0.7f, l * 0.7f, k.a}; };
    const auto word = [&](const std::string& s, float em, LayerColor k) { L.text(s, true, em, cx - L.text(s, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true) * 0.5f, cy + em * 0.36f, k); };
    if (!is_face(c)) {   // a key, as wide as its word
        float w = cap_width(L, c, r), em = word_em(c, r);
        if (max_w > 0.f && w > max_w) { em *= std::max(0.3f, (max_w - word_pad(c, r) * 0.5f) / (w - word_pad(c, r) * 0.5f)); w = max_w; }
        if (c.pill) layer_round_box(L, cx - w / 2, cy - r, cx + w / 2, cy + r, r, grey(LayerColor{50, 52, 74, 0.95f}), grey(LayerColor{30, 30, 50, 0.95f}));
        else layer_round_box(L, cx - w / 2, cy - r, cx + w / 2, cy + r, r * 0.35f, grey(LayerColor{235, 236, 242, 0.95f}), grey(LayerColor{170, 172, 186, 0.95f}));
        const LayerColor ink = c.pill ? grey(LayerColor{225, 225, 240, 1.f}) : LayerColor{35, 28, 60, 1.f};
        if (is_arrow(c)) {
            static constexpr float kX[4] = {0, 1, 0, -1}, kY[4] = {-1, 0, 1, 0};
            const float dx = kX[c.pos - PSP_POS_UP] * r * 0.55f, dy = kY[c.pos - PSP_POS_UP] * r * 0.55f, tx = cx + dx, ty = cy + dy;
            layer_lines(L, {cx - dx, cy - dy, tx, ty, tx, ty, tx - dx * 0.7f - dy * 0.7f, ty - dy * 0.7f - dx * 0.7f, tx, ty, tx - dx * 0.7f + dy * 0.7f, ty - dy * 0.7f + dx * 0.7f}, r * 0.2f, ink);
        } else word(c.word, em, ink);
        return;
    }
    if (c.style == PSP_PROMPT_XBOX || c.style == PSP_PROMPT_NINTENDO) {
        static constexpr LayerColor kXbox[4] = {{96, 186, 64, 1.f}, {226, 72, 64, 1.f}, {64, 130, 226, 1.f}, {236, 190, 50, 1.f}};   // by place
        const bool x = c.style == PSP_PROMPT_XBOX;
        layer_disc(L, cx, cy, r, grey(x ? LayerColor{30, 32, 38, 0.95f} : LayerColor{52, 52, 58, 0.95f}));
        layer_disc(L, cx, cy, r, grey(x ? kXbox[c.pos] : LayerColor{210, 210, 220, 0.9f}), r * 0.16f);
        const float em = r * 1.15f;
        L.text(c.word, true, em, cx - L.text(c.word, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true) * 0.5f, cy + r * 0.42f, grey(x ? kXbox[c.pos] : LayerColor{245, 245, 250, 1.f}));
        return;
    }
    // PSP / PlayStation: the shapes in their colours on a dark button
    static constexpr LayerColor kShape[4] = {{110, 160, 255, 1.f}, {255, 92, 104, 1.f}, {240, 130, 210, 1.f}, {64, 214, 170, 1.f}};   // by place: cross, circle, square, triangle
    const LayerColor k = grey(kShape[c.pos]); const float s = r * 0.5f, t = r * 0.17f;
    layer_disc(L, cx, cy, r, grey(LayerColor{28, 26, 44, 0.95f})); layer_disc(L, cx, cy, r, LayerColor{k.r, k.g, k.b, 0.35f}, r * 0.1f);
    switch (c.pos) {
    case PSP_POS_SOUTH: layer_lines(L, {cx - s, cy - s, cx + s, cy + s, cx - s, cy + s, cx + s, cy - s}, t, k); break;
    case PSP_POS_EAST: layer_disc(L, cx, cy, s * 1.05f, k, t); break;
    case PSP_POS_WEST: layer_lines(L, {cx - s, cy - s, cx + s, cy - s, cx + s, cy - s, cx + s, cy + s, cx + s, cy + s, cx - s, cy + s, cx - s, cy + s, cx - s, cy - s}, t, k); break;
    default: { const float h = s * 1.1f; layer_lines(L, {cx, cy - h, cx + h, cy + h * 0.7f, cx + h, cy + h * 0.7f, cx - h, cy + h * 0.7f, cx - h, cy + h * 0.7f, cx, cy - h}, t, k); break; }
    }
}

}  // namespace dissidia
