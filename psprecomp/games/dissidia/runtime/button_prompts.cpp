// games/dissidia/runtime/button_prompts.cpp — the game's button symbols drawn as the buttons of the controller in use.
//
// The game draws its prompts, the inline ones in its hints too, from the textures listed in kTextures (its menus, the battle, the
// button games of the EX Bursts), not from its font. As one of them loads, the runtime's texture editor (psp_texpack_set_editor)
// hands its decoded pixels here, and it is drawn again at four times its size: the game's own pixels scaled up (or the texture
// pack's picture at that size), then each PSP symbol painted over in the chosen style (Controls > Button Prompts: Xbox, PlayStation, Nintendo or
// the keyboard's keys; Automatic follows the device player 1 used last, psp_input_prompts()). What is shown is what sends the PSP's
// button with the layout in use. Some symbols are stored as one half, which the game draws twice, once mirrored: a letter that is not its
// own mirror image needs both halves drawn, see Halves. The tutorial's slides, whole pictures of the screen, are drawn again in the same
// way at twice their size, see kSlides. PSPRECOMP_NO_TEXTURE_EDITS=1 keeps the game's own symbols.
//
// The drawing code below (everything in namespace d012bp but the input stand-ins and the entry point's signature) builds on
// VCKing101's port/host/d012_button_prompts.cpp from https://github.com/VCKing101/Dissidia012-pc (commit e7c622d), used under
// the MIT licence:
//
//   MIT License
//
//   Copyright (c) 2026 VCKing101
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
//   files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
//   modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software
//   is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
//   OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
//   LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
//   IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
//
// Their textures' keys are PPSSPP's (quick hash, no address); our PPSSPP-key code gives the same ones (psp_texpack_ppsspp_key),
// and the EU disc's textures are the USA one's.
#include "psp_game_module.h"
#include "psp_runtime.h"
#include "psp_tex_halves.h"
#include "psp_tex_pack.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace d012bp {
namespace {

// Our stand-ins for the types VCKing101's port takes from PortableKit's input layer, filled from psp_input_prompts().
namespace input {
enum class PromptStyle { Psp, Xbox, PlayStation, Nintendo, Keyboard };           // the order of PspPromptStyle
enum class PromptKey { Cross, Circle, Square, Triangle, L, R, Start, Select };   // the PSP's buttons, the order of PspPromptButton
struct ButtonPrompts {
    PromptStyle style = PromptStyle::Psp;
    std::array<int, 8> at{};                                                     // where the button (or what key) is that presses each: PspPromptPos
    std::array<std::string, 8> names;                                            // and what is printed on it
};
}  // namespace input
struct EditedTexture { const char* key; std::uint32_t width, height; };

constexpr std::uint32_t kScale = 4u;  // the drawn texture against the game's
constexpr float S = static_cast<float>(kScale);

enum Sheet : std::size_t {
    kGeneral, kBattle, kLook, kExDefense, kBattleMenu, kSmall, kManual, kLetters, kPages,
    // the button games of the EX Bursts, by their fighters
    kSmallOld, kWarrior, kBartz, kCecil, kGolbez, kPrishe, kYuna, kLightning, kKefka, kTerra, kZidane, kGarland, kCloud, kEmperor, kKain,
    kCustomize, kCollection, kLabyrinth, kCommand, kSummon
};

// By their keys as Dump textures names them (USA and European discs alike).
constexpr EditedTexture kTextures[] = {
    {"00000000c1a4601a0f4147e8", 128u, 128u},  // the icon sheet: SELECT, START, L, R, triangle, circle, square, cross
    {"00000000077b753ce322c2b0", 128u, 128u},  // battle: a large cross, and the upper half of the EX Burst's square
    {"00000000292b5c3bdf76a538", 128u, 128u},  // customization: triangle (LOOK)
    {"00000000f78fbcba7c0a4ec6", 64u, 32u},    // EX defense: small cross, triangle, square, circle
    {"000000004da4c8c7207c3a18", 128u, 32u},   // NEXT: circle, cross
    {"000000002923c51e34372acf", 64u, 64u},    // small cross, triangle, circle, square and an R key
    {"00000000eecbc58d528a24c2", 64u, 32u},    // MANUAL START
    {"00000000f5efd5f2c2280980", 128u, 128u},  // blue and white L and R
    {"000000009e70b4097ca59bf2", 128u, 128u},  // Opponent Info: L R between arrows
    {"00000000fd54e254ba2d8990", 64u, 64u},    // Vaan, Gabranth: 2923c51e... with Japanese words
    {"00000000d2dc8244db5bcf5d", 64u, 64u},    // Warrior of Light, Firion
    {"000000005eb98ea3709687d9", 64u, 64u},    // Bartz
    {"000000000fab63dbf57cc45d", 128u, 64u},   // Cecil
    {"000000007e39461afdcdf4eb", 128u, 64u},   // Golbez
    {"0000000097b826d7a5b30c44", 128u, 64u},   // Prishe
    {"0000000089599aa6065e9c4f", 128u, 64u},   // Yuna
    {"00000000b3d0c7991a0a4da8", 128u, 64u},   // Lightning: circle, cross
    {"000000006ce7d819c19f6483", 128u, 64u},   // Kefka
    {"00000000639bef5a8bcbc49f", 64u, 64u},    // Terra: circle on a disc
    {"000000000685346544b59ff4", 128u, 128u},  // Zidane, Kuja: a round button lying down, up and pressed, a circle on it
    {"00000000cd655e2471064c6e", 64u, 128u},   // Garland: the same
    {"00000000d1fd397d77f4d486", 64u, 128u},   // Cloud, Sephiroth: the same
    {"000000006b74474f704286b8", 128u, 64u},   // the Emperor: cross, square, triangle and the left half of a circle
    {"00000000b200d0af61a57884", 64u, 128u},   // Kain: the left halves of circle, square, cross and triangle
    {"00000000e51b77084959dd20", 128u, 128u},  // customization: triangle twice, circle and square on stars and on discs
    {"00000000b8a1b990f56eb333", 128u, 128u},  // collection: dark red L and R
    {"000000008beaba4c5de57665", 128u, 64u},   // Labyrinth: square (Skill)
    {"000000009e1ff364f80d7ac6", 64u, 32u},    // the RPG battles' command bar: orange L and R, with their shadows
    {"000000007bbf039c67ecaac2", 32u, 32u},    // summons: R + circle
};

// --- Colours ------------------------------------------------------------------

struct Colour {
    float r, g, b, a;
};

constexpr Colour rgb(int r, int g, int b, int a = 255) {
    return {static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), static_cast<float>(a)};
}

constexpr Colour kDark = rgb(0x23, 0x1C, 0x3C);     // a round button's face
constexpr Colour kPill = rgb(0x27, 0x28, 0x3F);     // the SELECT and START pills
constexpr Colour kInk = rgb(0xD8, 0xD4, 0xE2);      // light symbols on them
constexpr Colour kOutline = rgb(0x14, 0x10, 0x26);  // round a symbol drawn on its own
constexpr Colour kKeyInk = rgb(0x23, 0x1C, 0x3C);   // letters on a silver key
constexpr Colour kKeyFace = rgb(0xB8, 0xB5, 0xC8);  // the middle of a silver key's face
constexpr Colour kUnbound = rgb(0x7C, 0x78, 0x8C);  // the PSP's symbol for a button nothing presses

// --- Pixels --------------------------------------------------------------------

std::uint32_t pack(Colour c) {
    const auto byte = [](float v) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 255.0f) + 0.5f); };
    return byte(c.r) | byte(c.g) << 8u | byte(c.b) << 16u | byte(c.a) << 24u;
}

Colour unpack(std::uint32_t p) {
    return rgb(static_cast<int>(p & 0xFFu), static_cast<int>(p >> 8u & 0xFFu), static_cast<int>(p >> 16u & 0xFFu),
               static_cast<int>(p >> 24u));
}

Colour between(Colour a, Colour b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t}; }

struct Point {
    float x, y;
};

struct Segment {
    Point a, b;
};

float distance2(Point p, const Segment &s) {  // squared
    const float dx = s.b.x - s.a.x, dy = s.b.y - s.a.y;
    const float length2 = dx * dx + dy * dy;
    const float t = length2 > 0.0f ? std::clamp(((p.x - s.a.x) * dx + (p.y - s.a.y) * dy) / length2, 0.0f, 1.0f) : 0.0f;
    const float ex = p.x - (s.a.x + t * dx), ey = p.y - (s.a.y + t * dy);
    return ex * ex + ey * ey;
}

// Signed distance to a box centred on `c`, half `hw` by `hh`, its corners
// rounded by `r`.
float round_box(Point p, Point c, float hw, float hh, float r) {
    const float qx = std::fabs(p.x - c.x) - hw + r, qy = std::fabs(p.y - c.y) - hh + r;
    const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

// The picture being drawn, in its own pixels; boxes are given in the game's
// pixels (native) and scaled.
class Canvas {
public:
    Canvas(std::uint32_t width, std::uint32_t height, std::uint32_t *pixels)
        : width_(static_cast<int>(width)), height_(static_cast<int>(height)), pixels_(pixels) { clip(); }

    // Everything drawn from now on stays inside this box of the game's pixels.
    void clip(float x0, float y0, float x1, float y1) {
        cx0_ = std::max(0, static_cast<int>(x0 * S)); cy0_ = std::max(0, static_cast<int>(y0 * S));
        cx1_ = std::min(width_, static_cast<int>(x1 * S)); cy1_ = std::min(height_, static_cast<int>(y1 * S));
    }
    void clip() { cx0_ = cy0_ = 0; cx1_ = width_; cy1_ = height_; }

    // What is drawn round `from` (pixels) lands round `to` from now on, `sx` by `sy` times its size.
    void view(Point from, Point to, float sx, float sy) { from_ = from; to_ = to; sx_ = sx; sy_ = sy; edge_ = std::sqrt(sx * sy); }
    void view() { view({0.0f, 0.0f}, {0.0f, 0.0f}, 1.0f, 1.0f); }

    // Everything drawn from now on is this much larger all round (pixels): its border.
    void grow(float by) { grow_ = by; }
    float grown() const { return grow_; }

    // Paints `colour` wherever `distance` (signed, in pixels, at a pixel's
    // centre) is inside, smoothed over a pixel, within the box (pixels).
    template <typename Distance>
    void fill(float x0, float y0, float x1, float y1, Colour colour, Distance distance) {
        const int ix0 = std::max(cx0_, static_cast<int>(std::floor((x0 - grow_ - from_.x) * sx_ + to_.x)) - 1);
        const int iy0 = std::max(cy0_, static_cast<int>(std::floor((y0 - grow_ - from_.y) * sy_ + to_.y)) - 1);
        const int ix1 = std::min(cx1_, static_cast<int>(std::ceil((x1 + grow_ - from_.x) * sx_ + to_.x)) + 1);
        const int iy1 = std::min(cy1_, static_cast<int>(std::ceil((y1 + grow_ - from_.y) * sy_ + to_.y)) + 1);
        const float ax = 1.0f / sx_, ay = 1.0f / sy_;
        const std::uint32_t solid = pack(colour);
        for (int y = iy0; y < iy1; ++y)
            for (int x = ix0; x < ix1; ++x) {
                const float d = distance(Point{(static_cast<float>(x) + 0.5f - to_.x) * ax + from_.x, (static_cast<float>(y) + 0.5f - to_.y) * ay + from_.y}) - grow_;
                const float coverage = std::clamp(0.5f - d * edge_, 0.0f, 1.0f);
                if (coverage >= 1.0f && colour.a >= 255.0f) pixels_[static_cast<std::size_t>(y) * width_ + x] = solid;
                else if (coverage > 0.0f) blend(x, y, colour, coverage);
            }
    }

    // A box of the game's pixels made transparent, through the view.
    void clear(float x0, float y0, float x1, float y1) {
        const auto px = [&](float x) { return static_cast<int>((x * S - from_.x) * sx_ + to_.x); };
        const auto py = [&](float y) { return static_cast<int>((y * S - from_.y) * sy_ + to_.y); };
        for (int y = std::max(cy0_, py(y0)); y < std::min(cy1_, py(y1)); ++y)
            for (int x = std::max(cx0_, px(x0)); x < std::min(cx1_, px(x1)); ++x) pixels_[static_cast<std::size_t>(y) * width_ + x] = 0u;
    }

    // A symbol's box made transparent, with what the scaling has spread of it over the empty pixels round it.
    void clear_symbol(const std::uint32_t *native, float x0, float y0, float x1, float y1) {
        clear(x0, y0, x1, y1);
        const int half = static_cast<int>(kScale) / 2, step = static_cast<int>(kScale), line = width_ / step;
        const int bx0 = static_cast<int>(x0 * S), by0 = static_cast<int>(y0 * S), bx1 = static_cast<int>(x1 * S), by1 = static_cast<int>(y1 * S);
        for (int y = std::max(0, by0 - half); y < std::min(height_, by1 + half); ++y)
            for (int x = std::max(0, bx0 - half); x < std::min(width_, bx1 + half); ++x)
                if ((x < bx0 || x >= bx1 || y < by0 || y >= by1) && native[y / step * line + x / step] >> 24u == 0u) pixels_[static_cast<std::size_t>(y) * width_ + x] = 0u;
    }

    // What lies in an ellipse (the game's pixels) painted over: every row runs from the colour left of it to the one right of it.
    void wipe(Point c, float rx, float ry) {
        for (int y = std::max(cy0_, static_cast<int>((c.y - ry) * S)); y < std::min(cy1_, static_cast<int>((c.y + ry) * S)); ++y) {
            const float dy = (static_cast<float>(y) + 0.5f - c.y * S) / (ry * S);
            const float half = rx * S * std::sqrt(std::max(0.0f, 1.0f - dy * dy));
            const int x0 = std::max(cx0_, static_cast<int>(c.x * S - half)), x1 = std::min(cx1_ - 1, static_cast<int>(c.x * S + half));
            std::uint32_t *row = pixels_ + static_cast<std::size_t>(y) * width_;
            const Colour a = unpack(row[x0]), b = unpack(row[x1]);
            for (int x = x0 + 1; x < x1; ++x) row[x] = pack(between(a, b, static_cast<float>(x - x0) / static_cast<float>(x1 - x0)));
        }
    }

    // What lies in a box of the game's pixels (through the view) painted over with what is round it: every pixel is the mean of the four met going
    // left, right, up and down from it, the nearer the more.
    void patch(float bx0, float by0, float bx1, float by1) {
        const int x0 = std::max(1, static_cast<int>((bx0 * S - from_.x) * sx_ + to_.x)), x1 = std::min(width_ - 1, static_cast<int>((bx1 * S - from_.x) * sx_ + to_.x));
        const int y0 = std::max(1, static_cast<int>((by0 * S - from_.y) * sy_ + to_.y)), y1 = std::min(height_ - 1, static_cast<int>((by1 * S - from_.y) * sy_ + to_.y));
        const std::uint32_t *above = pixels_ + static_cast<std::size_t>(y0 - 1) * width_, *below = pixels_ + static_cast<std::size_t>(y1) * width_;
        for (int y = y0; y < y1; ++y) {
            std::uint32_t *row = pixels_ + static_cast<std::size_t>(y) * width_;
            const Colour left = unpack(row[x0 - 1]), right = unpack(row[x1]);
            for (int x = x0; x < x1; ++x) {
                const Colour up = unpack(above[x]), down = unpack(below[x]);
                const float l = 1.0f / static_cast<float>(x - x0 + 1), r = 1.0f / static_cast<float>(x1 - x), u = 1.0f / static_cast<float>(y - y0 + 1), d = 1.0f / static_cast<float>(y1 - y);
                const float n = 1.0f / (l + r + u + d);
                const auto mean = [&](float a, float b, float c, float e) { return (a * l + b * r + c * u + e * d) * n; };
                row[x] = pack({mean(left.r, right.r, up.r, down.r), mean(left.g, right.g, up.g, down.g), mean(left.b, right.b, up.b, down.b), mean(left.a, right.a, up.a, down.a)});
            }
        }
    }

    // What lies above the line y = `axis`, drawn again with its mirror image below it, through the view and inside the clip; to empty ground.
    void mirrored(float axis) {
        for (int y = cy0_; y < cy1_; ++y)
            for (int x = cx0_; x < cx1_; ++x) {
                const float fx = (static_cast<float>(x) + 0.5f - to_.x) / sx_ + from_.x - 0.5f;
                const float fy = axis * S - std::fabs((static_cast<float>(y) + 0.5f - to_.y) / sy_ + from_.y - axis * S) - 0.5f;
                const int ix = static_cast<int>(std::floor(fx)), iy = std::clamp(static_cast<int>(fy + 0.5f), 0, height_ - 1);
                if (ix < 0 || ix + 1 >= width_) continue;
                const Colour a = unpack(pixels_[static_cast<std::size_t>(iy) * width_ + ix]), b = unpack(pixels_[static_cast<std::size_t>(iy) * width_ + ix + 1]);
                pixels_[static_cast<std::size_t>(y) * width_ + x] = pack(between(a, b, fx - static_cast<float>(ix)));
            }
    }

    // `colour` over the pixel at `coverage`, straight alpha as the texture keeps it.
    void blend(int x, int y, Colour colour, float coverage) {
        std::uint32_t &p = pixels_[static_cast<std::size_t>(y) * width_ + x];
        const Colour d = unpack(p);
        const float sa = colour.a / 255.0f * coverage, da = d.a / 255.0f;
        const float oa = sa + da * (1.0f - sa);
        if (oa <= 0.0f) {
            p = 0u;
            return;
        }
        const auto mix = [&](float s, float t) { return (s * sa + t * da * (1.0f - sa)) / oa; };
        p = pack({mix(colour.r, d.r), mix(colour.g, d.g), mix(colour.b, d.b), oa * 255.0f});
    }

private:
    int width_, height_;
    int cx0_ = 0, cy0_ = 0, cx1_ = 0, cy1_ = 0;
    Point from_{0.0f, 0.0f}, to_{0.0f, 0.0f};
    float sx_ = 1.0f, sy_ = 1.0f, edge_ = 1.0f, grow_ = 0.0f;
    std::uint32_t *pixels_;
};

// Strokes of `radius` along segments (pixels).
void strokes(Canvas &canvas, const std::vector<Segment> &segments, float radius, Colour colour) {
    if (segments.empty()) return;
    float x0 = segments.front().a.x, y0 = segments.front().a.y, x1 = x0, y1 = y0;
    for (const Segment &s : segments) {
        x0 = std::min({x0, s.a.x, s.b.x});
        y0 = std::min({y0, s.a.y, s.b.y});
        x1 = std::max({x1, s.a.x, s.b.x});
        y1 = std::max({y1, s.a.y, s.b.y});
    }
    struct Near { Segment s; float x0, x1; };
    std::vector<Near> near;  // those that can reach the row being drawn, and from where to where in it
    float row = -1e9f;
    const float reach = radius + canvas.grown() + 3.0f;
    canvas.fill(x0 - radius, y0 - radius, x1 + radius, y1 + radius, colour, [&](Point p) {
        if (p.y != row) {
            row = p.y;
            near.clear();
            for (const Segment &s : segments)
                if (std::min(s.a.y, s.b.y) - row < reach && row - std::max(s.a.y, s.b.y) < reach) near.push_back({s, std::min(s.a.x, s.b.x) - reach, std::max(s.a.x, s.b.x) + reach});
        }
        float d = 1e18f;
        for (const Near &n : near)
            if (p.x > n.x0 && p.x < n.x1) d = std::min(d, distance2(p, n.s));
        return std::sqrt(d) - radius;
    });
}

void disc(Canvas &canvas, Point c, float r, Colour colour) {
    canvas.fill(c.x - r, c.y - r, c.x + r, c.y + r, colour, [&](Point p) {
        return std::sqrt((p.x - c.x) * (p.x - c.x) + (p.y - c.y) * (p.y - c.y)) - r;
    });
}

void ring(Canvas &canvas, Point c, float r, float thickness, Colour colour) {
    const float outer = r + thickness / 2.0f;
    canvas.fill(c.x - outer, c.y - outer, c.x + outer, c.y + outer, colour, [&](Point p) {
        return std::fabs(std::sqrt((p.x - c.x) * (p.x - c.x) + (p.y - c.y) * (p.y - c.y)) - r) - thickness / 2.0f;
    });
}

void box(Canvas &canvas, Point c, float hw, float hh, float r, Colour colour) {
    canvas.fill(c.x - hw, c.y - hh, c.x + hw, c.y + hh, colour, [&](Point p) { return round_box(p, c, hw, hh, r); });
}

void box_outline(Canvas &canvas, Point c, float hw, float hh, float r, float thickness, Colour colour) {
    const float t = thickness / 2.0f;
    canvas.fill(c.x - hw - t, c.y - hh - t, c.x + hw + t, c.y + hh + t, colour,
                [&](Point p) { return std::fabs(round_box(p, c, hw, hh, r)) - t; });
}

// --- Letters ---------------------------------------------------------------------

// A letter as strokes along its centre lines, in units of its height: y 0 at
// the top, 1 at the foot; x from 0 to `width`.
struct Glyph {
    float width;
    std::vector<std::vector<Point>> lines;
};

void arc(std::vector<Point> &line, float cx, float cy, float rx, float ry, float from, float to, int steps = 14) {
    constexpr float kDegrees = 3.14159265f / 180.0f;
    for (int i = 0; i <= steps; ++i) {
        const float t = (from + (to - from) * static_cast<float>(i) / static_cast<float>(steps)) * kDegrees;
        line.push_back({cx + rx * std::cos(t), cy + ry * std::sin(t)});
    }
}

// A bowl on the right of a stem, from (0, top) to (0, bottom).
std::vector<Point> bowl(float top, float bottom, float reach) {
    const float r = (bottom - top) / 2.0f;
    std::vector<Point> line{{0.0f, top}, {reach - r, top}};
    arc(line, reach - r, top + r, r, r, -90.0f, 90.0f);
    line.push_back({0.0f, bottom});
    return line;
}

// The stadium of O and 0, `w` wide.
std::vector<Point> stadium(float w) {
    const float r = w / 2.0f;
    std::vector<Point> o;
    arc(o, r, r, r, r, 180.0f, 360.0f);
    arc(o, r, 1.0f - r, r, r, 0.0f, 180.0f);
    o.push_back(o.front());
    return o;
}

// The further signs and marked letters that have a key of their own on European keyboards.
void add_european(std::map<char32_t, Glyph> &g) {
    const auto set = [&](char32_t ch, float width, std::vector<std::vector<Point>> lines) { g[ch] = {width, std::move(lines)}; };
    set('<', 0.42f, {{{0.42f, 0.18f}, {0.0f, 0.5f}, {0.42f, 0.82f}}});
    set('>', 0.42f, {{{0.0f, 0.18f}, {0.42f, 0.5f}, {0.0f, 0.82f}}});
    set('^', 0.4f, {{{0.0f, 0.34f}, {0.2f, 0.06f}, {0.4f, 0.34f}}});
    set('~', 0.5f, {{{0.0f, 0.58f}, {0.13f, 0.44f}, {0.37f, 0.58f}, {0.5f, 0.44f}}});
    set('!', 0.0f, {{{0.0f, 0.0f}, {0.0f, 0.62f}}, {{0.0f, 1.0f}}});
    set(0xA1u, 0.0f, {{{0.0f, 0.38f}, {0.0f, 1.0f}}, {{0.0f, 0.0f}}});
    set(':', 0.0f, {{{0.0f, 0.36f}}, {{0.0f, 0.88f}}});
    set('"', 0.24f, {{{0.0f, 0.0f}, {0.0f, 0.3f}}, {{0.24f, 0.0f}, {0.24f, 0.3f}}});
    set('_', 0.46f, {{{0.0f, 1.0f}, {0.46f, 1.0f}}});
    set('|', 0.0f, {{{0.0f, -0.05f}, {0.0f, 1.05f}}});
    set('(', 0.2f, {{{0.2f, 0.0f}, {0.03f, 0.28f}, {0.03f, 0.72f}, {0.2f, 1.0f}}});
    set(')', 0.2f, {{{0.0f, 0.0f}, {0.17f, 0.28f}, {0.17f, 0.72f}, {0.0f, 1.0f}}});
    set('{', 0.26f, {{{0.26f, 0.0f}, {0.12f, 0.08f}, {0.12f, 0.4f}, {0.0f, 0.5f}, {0.12f, 0.6f}, {0.12f, 0.92f}, {0.26f, 1.0f}}});
    set('}', 0.26f, {{{0.0f, 0.0f}, {0.14f, 0.08f}, {0.14f, 0.4f}, {0.26f, 0.5f}, {0.14f, 0.6f}, {0.14f, 0.92f}, {0.0f, 1.0f}}});
    set('&', 0.58f, {{{0.58f, 1.0f}, {0.14f, 0.36f}, {0.12f, 0.16f}, {0.24f, 0.0f}, {0.38f, 0.1f}, {0.36f, 0.28f}, {0.06f, 0.6f}, {0.02f, 0.82f},
                      {0.18f, 1.0f}, {0.36f, 0.96f}, {0.58f, 0.6f}}});
    set(0xB4u, 0.14f, {{{0.14f, 0.0f}, {0.0f, 0.22f}}});                      // acute
    set(0xA8u, 0.3f, {{{0.0f, 0.1f}}, {{0.3f, 0.1f}}});                       // diaeresis
    set(0xB2u, 0.32f, {{{0.0f, 0.1f}, {0.16f, 0.0f}, {0.3f, 0.12f}, {0.0f, 0.5f}, {0.32f, 0.5f}}});   // superscript 2
    {
        std::vector<Point> ring;
        arc(ring, 0.16f, 0.16f, 0.16f, 0.16f, 0.0f, 360.0f);
        set(0xB0u, 0.32f, {ring});                                            // degree, ordinal
        g[0xBAu] = g[0xB0u];
        std::vector<Point> sharp{{0.0f, 1.0f}, {0.0f, 0.24f}};
        arc(sharp, 0.23f, 0.24f, 0.23f, 0.24f, 180.0f, 380.0f);
        sharp.push_back({0.26f, 0.46f});
        arc(sharp, 0.24f, 0.72f, 0.28f, 0.28f, -60.0f, 110.0f);
        set(0xDFu, 0.52f, {sharp});                                           // sharp s
    }
    auto lines = g['S'].lines;
    lines.push_back({{0.26f, -0.1f}, {0.26f, 1.1f}});
    set('$', g['S'].width, lines);
    lines = g['O'].lines;
    lines.push_back({{0.0f, 1.0f}, {0.6f, 0.0f}});
    set(0xD8u, 0.6f, lines);                                                  // O with a stroke
    set(0xC6u, 0.84f, {{{0.0f, 1.0f}, {0.34f, 0.0f}, {0.84f, 0.0f}}, {{0.42f, 0.0f}, {0.42f, 1.0f}, {0.84f, 1.0f}}, {{0.1f, 0.68f}, {0.42f, 0.68f}},
                       {{0.42f, 0.48f}, {0.78f, 0.48f}}});                    // AE
    // Letters with a mark: the letter made lower, the mark above it (a cedilla below).
    static constexpr struct { char32_t c; char letter, mark; } kMarked[] = {
        {0xC0u, 'A', '`'}, {0xC1u, 'A', '\''}, {0xC2u, 'A', '^'}, {0xC3u, 'A', '~'}, {0xC4u, 'A', ':'}, {0xC5u, 'A', 'o'}, {0xC7u, 'C', ','},
        {0xC8u, 'E', '`'}, {0xC9u, 'E', '\''}, {0xCAu, 'E', '^'}, {0xCBu, 'E', ':'}, {0xCCu, 'I', '`'}, {0xCDu, 'I', '\''}, {0xCEu, 'I', '^'},
        {0xCFu, 'I', ':'}, {0xD1u, 'N', '~'}, {0xD2u, 'O', '`'}, {0xD3u, 'O', '\''}, {0xD4u, 'O', '^'}, {0xD5u, 'O', '~'}, {0xD6u, 'O', ':'},
        {0xD9u, 'U', '`'}, {0xDAu, 'U', '\''}, {0xDBu, 'U', '^'}, {0xDCu, 'U', ':'}, {0xDDu, 'Y', '\''}, {0x10Du, 'C', 'v'}, {0x11Bu, 'E', 'v'},
        {0x11Fu, 'G', 'v'}, {0x131u, 'I', 0}, {0x151u, 'O', '"'}, {0x159u, 'R', 'v'}, {0x15Fu, 'S', ','}, {0x161u, 'S', 'v'}, {0x16Fu, 'U', 'o'},
        {0x171u, 'U', '"'}, {0x17Eu, 'Z', 'v'}};
    for (const auto &m : kMarked) {
        Glyph marked = g[static_cast<char32_t>(m.letter)];
        const float c = marked.width / 2.0f;
        const bool below = m.mark == ',';
        if (m.mark != 0)
            for (auto &line : marked.lines)
                for (Point &q : line) q.y = below ? q.y * 0.76f : 0.36f + q.y * 0.64f;
        switch (m.mark) {
        case '`': marked.lines.push_back({{c - 0.12f, -0.02f}, {c + 0.05f, 0.11f}}); break;
        case '\'': marked.lines.push_back({{c + 0.12f, -0.02f}, {c - 0.05f, 0.11f}}); break;
        case '^': marked.lines.push_back({{c - 0.17f, 0.11f}, {c, -0.02f}, {c + 0.17f, 0.11f}}); break;
        case 'v': marked.lines.push_back({{c - 0.17f, -0.02f}, {c, 0.11f}, {c + 0.17f, -0.02f}}); break;
        case '~': marked.lines.push_back({{c - 0.21f, 0.11f}, {c - 0.09f, 0.0f}, {c + 0.09f, 0.1f}, {c + 0.21f, -0.02f}}); break;
        case ':': marked.lines.push_back({{c - 0.17f, 0.05f}}); marked.lines.push_back({{c + 0.17f, 0.05f}}); break;
        case '"': marked.lines.push_back({{c, -0.02f}, {c - 0.12f, 0.11f}}); marked.lines.push_back({{c + 0.24f, -0.02f}, {c + 0.12f, 0.11f}}); break;
        case 'o': {
            std::vector<Point> ring;
            arc(ring, c, 0.04f, 0.09f, 0.08f, 0.0f, 360.0f, 10);
            marked.lines.push_back(ring);
            break;
        }
        case ',': marked.lines.push_back({{c, 0.78f}, {c + 0.05f, 0.9f}, {c - 0.1f, 1.02f}}); break;
        default: break;
        }
        g[m.c] = marked;
    }
}

// The symbols that can stand in a line of text, as characters of their own (as_text): the shapes in the order of Psp, the arrows clockwise from
// up, and Xbox's Menu and View.
constexpr char32_t kShapeText = 0xE000u, kArrowText = 0xE004u, kMenuText = 0xE008u, kViewText = 0xE009u;

void add_symbols(std::map<char32_t, Glyph> &g) {
    std::vector<Point> circle;
    arc(circle, 0.42f, 0.5f, 0.42f, 0.42f, 0.0f, 360.0f, 24);
    g[kShapeText] = {0.76f, {{{0.0f, 0.12f}, {0.76f, 0.88f}}, {{0.76f, 0.12f}, {0.0f, 0.88f}}}};
    g[kShapeText + 1u] = {0.84f, {circle}};
    g[kShapeText + 2u] = {0.76f, {{{0.0f, 0.12f}, {0.76f, 0.12f}, {0.76f, 0.88f}, {0.0f, 0.88f}, {0.0f, 0.12f}}}};
    g[kShapeText + 3u] = {0.92f, {{{0.46f, 0.04f}, {0.92f, 0.86f}, {0.0f, 0.86f}, {0.46f, 0.04f}}}};
    g[kArrowText] = {0.6f, {{{0.3f, 1.0f}, {0.3f, 0.0f}}, {{0.0f, 0.32f}, {0.3f, 0.0f}, {0.6f, 0.32f}}}};
    g[kArrowText + 1u] = {0.9f, {{{0.0f, 0.5f}, {0.9f, 0.5f}}, {{0.58f, 0.2f}, {0.9f, 0.5f}, {0.58f, 0.8f}}}};
    g[kArrowText + 2u] = {0.6f, {{{0.3f, 0.0f}, {0.3f, 1.0f}}, {{0.0f, 0.68f}, {0.3f, 1.0f}, {0.6f, 0.68f}}}};
    g[kArrowText + 3u] = {0.9f, {{{0.9f, 0.5f}, {0.0f, 0.5f}}, {{0.32f, 0.2f}, {0.0f, 0.5f}, {0.32f, 0.8f}}}};
    g[kMenuText] = {0.8f, {{{0.0f, 0.16f}, {0.8f, 0.16f}}, {{0.0f, 0.5f}, {0.8f, 0.5f}}, {{0.0f, 0.84f}, {0.8f, 0.84f}}}};
    g[kViewText] = {0.88f, {{{0.6f, 0.2f}, {0.6f, 0.06f}, {0.0f, 0.06f}, {0.0f, 0.62f}, {0.14f, 0.62f}},
                            {{0.28f, 0.36f}, {0.88f, 0.36f}, {0.88f, 0.94f}, {0.28f, 0.94f}, {0.28f, 0.36f}}}};
}

// The capitals, digits and signs keys are named with (the keyboard style),
// by character; null for one not drawn.
const Glyph *glyph(char32_t c) {
    static const std::map<char32_t, Glyph> glyphs = [] {
        std::map<char32_t, Glyph> g;
        const auto set = [&](char32_t ch, float width, std::vector<std::vector<Point>> lines) { g[ch] = {width, std::move(lines)}; };
        set('A', 0.62f, {{{0.0f, 1.0f}, {0.31f, 0.0f}, {0.62f, 1.0f}}, {{0.105f, 0.66f}, {0.515f, 0.66f}}});
        set('B', 0.56f, {{{0.0f, 0.0f}, {0.0f, 1.0f}}, bowl(0.0f, 0.47f, 0.52f), bowl(0.47f, 1.0f, 0.56f)});
        {
            std::vector<Point> c;  // C: the stadium open at the right
            arc(c, 0.3f, 0.3f, 0.3f, 0.3f, -28.0f, -180.0f, 12);
            arc(c, 0.3f, 0.7f, 0.3f, 0.3f, 180.0f, 28.0f, 12);
            set('C', 0.57f, {c});
        }
        {
            std::vector<Point> d{{0.0f, 0.0f}, {0.2f, 0.0f}};  // D: a stem and one bowl
            arc(d, 0.2f, 0.5f, 0.36f, 0.5f, -90.0f, 90.0f, 16);
            d.push_back({0.0f, 1.0f});
            d.push_back({0.0f, 0.0f});
            set('D', 0.56f, {d});
        }
        set('E', 0.46f, {{{0.46f, 0.0f}, {0.0f, 0.0f}, {0.0f, 1.0f}, {0.46f, 1.0f}}, {{0.0f, 0.5f}, {0.4f, 0.5f}}});
        set('F', 0.46f, {{{0.46f, 0.0f}, {0.0f, 0.0f}, {0.0f, 1.0f}}, {{0.0f, 0.48f}, {0.38f, 0.48f}}});
        {
            std::vector<Point> gg;  // G: C with a bar turned in
            arc(gg, 0.3f, 0.3f, 0.3f, 0.3f, -28.0f, -180.0f, 12);
            arc(gg, 0.3f, 0.7f, 0.3f, 0.3f, 180.0f, 0.0f, 12);
            gg.push_back({0.6f, 0.53f});
            gg.push_back({0.34f, 0.53f});
            set('G', 0.6f, {gg});
        }
        set('H', 0.56f, {{{0.0f, 0.0f}, {0.0f, 1.0f}}, {{0.56f, 0.0f}, {0.56f, 1.0f}}, {{0.0f, 0.5f}, {0.56f, 0.5f}}});
        set('I', 0.0f, {{{0.0f, 0.0f}, {0.0f, 1.0f}}});
        {
            std::vector<Point> j{{0.44f, 0.0f}};  // J: down and hooked left
            arc(j, 0.22f, 0.72f, 0.22f, 0.28f, 0.0f, 180.0f, 12);
            set('J', 0.44f, {j});
        }
        set('K', 0.54f, {{{0.0f, 0.0f}, {0.0f, 1.0f}}, {{0.52f, 0.0f}, {0.0f, 0.62f}}, {{0.2f, 0.44f}, {0.54f, 1.0f}}});
        set('L', 0.44f, {{{0.0f, 0.0f}, {0.0f, 1.0f}, {0.44f, 1.0f}}});
        set('M', 0.66f, {{{0.0f, 1.0f}, {0.0f, 0.0f}, {0.33f, 0.62f}, {0.66f, 0.0f}, {0.66f, 1.0f}}});
        set('N', 0.56f, {{{0.0f, 1.0f}, {0.0f, 0.0f}, {0.56f, 1.0f}, {0.56f, 0.0f}}});
        set('O', 0.6f, {stadium(0.6f)});
        set('P', 0.52f, {{{0.0f, 1.0f}, {0.0f, 0.0f}}, bowl(0.0f, 0.54f, 0.52f)});
        set('Q', 0.6f, {stadium(0.6f), {{0.34f, 0.74f}, {0.62f, 1.02f}}});
        set('R', 0.56f, {{{0.0f, 1.0f}, {0.0f, 0.0f}}, bowl(0.0f, 0.52f, 0.52f), {{0.24f, 0.52f}, {0.56f, 1.0f}}});
        {
            std::vector<Point> sl;  // S: two bowls meeting at the middle
            arc(sl, 0.26f, 0.25f, 0.26f, 0.25f, -25.0f, -270.0f, 20);
            arc(sl, 0.26f, 0.75f, 0.26f, 0.25f, -90.0f, 155.0f, 20);
            set('S', 0.52f, {sl});
        }
        set('T', 0.5f, {{{0.0f, 0.0f}, {0.5f, 0.0f}}, {{0.25f, 0.0f}, {0.25f, 1.0f}}});
        {
            std::vector<Point> u{{0.0f, 0.0f}, {0.0f, 0.7f}};
            arc(u, 0.28f, 0.7f, 0.28f, 0.3f, 180.0f, 0.0f, 14);
            u.push_back({0.56f, 0.0f});
            set('U', 0.56f, {u});
        }
        set('V', 0.58f, {{{0.0f, 0.0f}, {0.29f, 1.0f}, {0.58f, 0.0f}}});
        set('W', 0.78f, {{{0.0f, 0.0f}, {0.19f, 1.0f}, {0.39f, 0.28f}, {0.59f, 1.0f}, {0.78f, 0.0f}}});
        set('X', 0.58f, {{{0.0f, 0.0f}, {0.58f, 1.0f}}, {{0.58f, 0.0f}, {0.0f, 1.0f}}});
        set('Y', 0.58f, {{{0.0f, 0.0f}, {0.29f, 0.52f}, {0.58f, 0.0f}}, {{0.29f, 0.52f}, {0.29f, 1.0f}}});
        set('Z', 0.5f, {{{0.02f, 0.0f}, {0.5f, 0.0f}, {0.0f, 1.0f}, {0.5f, 1.0f}}});
        set('0', 0.54f, {stadium(0.54f)});
        set('1', 0.3f, {{{0.0f, 0.22f}, {0.3f, 0.0f}, {0.3f, 1.0f}}});
        {
            std::vector<Point> two;  // 2: a hook over the top, then down to the foot
            arc(two, 0.25f, 0.27f, 0.25f, 0.27f, 200.0f, 385.0f, 18);
            two.push_back({0.0f, 1.0f});
            two.push_back({0.52f, 1.0f});
            set('2', 0.52f, {two});
        }
        {
            std::vector<Point> top, bottom;  // 3: two bowls open at the left
            arc(top, 0.25f, 0.26f, 0.25f, 0.26f, -160.0f, 90.0f, 16);
            arc(bottom, 0.25f, 0.76f, 0.27f, 0.24f, -90.0f, 160.0f, 16);
            set('3', 0.52f, {top, bottom});
        }
        set('4', 0.56f, {{{0.4f, 1.0f}, {0.4f, 0.0f}, {0.0f, 0.68f}, {0.56f, 0.68f}}});
        {
            std::vector<Point> five{{0.48f, 0.0f}, {0.06f, 0.0f}, {0.03f, 0.46f}};
            arc(five, 0.26f, 0.7f, 0.26f, 0.3f, -120.0f, 160.0f, 16);
            set('5', 0.52f, {five});
        }
        {
            std::vector<Point> loop;  // 6: a stroke down into a loop
            arc(loop, 0.26f, 0.72f, 0.26f, 0.28f, 0.0f, 360.0f, 20);
            set('6', 0.52f, {{{0.44f, 0.0f}, {0.04f, 0.62f}}, loop});
        }
        set('7', 0.5f, {{{0.0f, 0.0f}, {0.5f, 0.0f}, {0.16f, 1.0f}}});
        {
            std::vector<Point> top, bottom;
            arc(top, 0.26f, 0.25f, 0.22f, 0.25f, 0.0f, 360.0f, 18);
            arc(bottom, 0.26f, 0.74f, 0.26f, 0.26f, 0.0f, 360.0f, 18);
            set('8', 0.52f, {top, bottom});
        }
        {
            std::vector<Point> loop;  // 9: a loop with a stroke down from it
            arc(loop, 0.26f, 0.28f, 0.26f, 0.28f, 0.0f, 360.0f, 20);
            set('9', 0.52f, {loop, {{0.5f, 0.4f}, {0.12f, 1.0f}}});
        }
        set('-', 0.36f, {{{0.0f, 0.55f}, {0.36f, 0.55f}}});
        set('=', 0.42f, {{{0.0f, 0.38f}, {0.42f, 0.38f}}, {{0.0f, 0.68f}, {0.42f, 0.68f}}});
        set('+', 0.5f, {{{0.0f, 0.5f}, {0.5f, 0.5f}}, {{0.25f, 0.25f}, {0.25f, 0.75f}}});
        set('*', 0.5f, {{{0.25f, 0.15f}, {0.25f, 0.65f}}, {{0.03f, 0.27f}, {0.47f, 0.53f}}, {{0.03f, 0.53f}, {0.47f, 0.27f}}});
        set('[', 0.24f, {{{0.24f, 0.0f}, {0.0f, 0.0f}, {0.0f, 1.0f}, {0.24f, 1.0f}}});
        set(']', 0.24f, {{{0.0f, 0.0f}, {0.24f, 0.0f}, {0.24f, 1.0f}, {0.0f, 1.0f}}});
        set('/', 0.42f, {{{0.42f, 0.0f}, {0.0f, 1.0f}}});
        set('\\', 0.42f, {{{0.0f, 0.0f}, {0.42f, 1.0f}}});
        set('#', 0.56f, {{{0.18f, 0.05f}, {0.12f, 0.95f}}, {{0.44f, 0.05f}, {0.38f, 0.95f}},
                         {{0.0f, 0.34f}, {0.56f, 0.34f}}, {{0.0f, 0.66f}, {0.56f, 0.66f}}});
        set(';', 0.1f, {{{0.08f, 0.4f}}, {{0.08f, 0.84f}, {0.0f, 1.06f}}});
        set(',', 0.08f, {{{0.08f, 0.84f}, {0.0f, 1.06f}}});
        set('.', 0.0f, {{{0.0f, 1.0f}}});
        set('\'', 0.0f, {{{0.0f, 0.0f}, {0.0f, 0.3f}}});
        set('`', 0.14f, {{{0.0f, 0.0f}, {0.14f, 0.22f}}});
        {
            std::vector<Point> q;  // ?: a hook and a dot
            arc(q, 0.25f, 0.25f, 0.25f, 0.25f, -170.0f, 60.0f, 14);
            q.push_back({0.25f, 0.68f});
            set('?', 0.5f, {q, {{0.25f, 1.0f}}});
        }
        add_european(g);
        add_symbols(g);
        return g;
    }();
    const auto it = glyphs.find(c);
    return it == glyphs.end() ? nullptr : &it->second;
}

// The next character of UTF-8 text, small letters as capitals; `i` moves behind it.
char32_t next_capital(std::string_view s, std::size_t &i) {
    const auto lead = static_cast<unsigned char>(s[i++]);
    char32_t c = lead;
    if (lead >= 0xC0u) {
        const int more = lead >= 0xF0u ? 3 : lead >= 0xE0u ? 2 : 1;
        c = lead & (0x3Fu >> more);
        for (int k = 0; k < more && i < s.size(); ++k) c = c << 6u | (static_cast<unsigned char>(s[i++]) & 0x3Fu);
    }
    const bool small = (c >= U'a' && c <= U'z') || (c >= 0xE0u && c <= 0xFEu && c != 0xF7u);
    return small ? c - 32u : c;
}

struct TextStyle {
    Colour fill;
    float weight = 0.19f;          // stroke thickness against the letters' height
    float outline = 0.0f;          // a border round each stroke, in pixels
    Colour outline_colour = kOutline;
};

// `text` centred on `centre` (pixels), letters `height` pixels tall stroke edge to stroke edge, squeezed sideways to at
// most `max_width`. With `min_squeeze`, letters that would be squeezed more are made smaller instead, so long words
// stay legible.
void text(Canvas &canvas, std::string_view text, Point centre, float height, float max_width, const TextStyle &style,
          float min_squeeze = 0.0f) {
    // In units of the letters' height between the strokes' centre lines; the
    // gap between letters grows with the stroke.
    const float gap = 0.2f + style.weight / (1.0f - style.weight);
    std::vector<const Glyph *> letters;
    for (std::size_t i = 0; i < text.size();)
        if (const Glyph *g = glyph(next_capital(text, i))) letters.push_back(g);
    if (letters.empty()) letters.push_back(glyph('?'));  // nothing of the name can be drawn
    float total = 0.0f;
    for (std::size_t i = 0; i < letters.size(); ++i) {
        total += letters[i]->width;
        if (i + 1u < letters.size()) total += gap;
    }
    if (min_squeeze > 0.0f && total > 0.0f)
        height = std::min(height, max_width / (total * (1.0f - style.weight) * min_squeeze + style.weight));
    const float radius = style.weight * height / 2.0f;
    const float cap = height - 2.0f * radius;  // between the strokes' centre lines
    if (cap <= 0.0f) return;
    const float squeeze = total > 0.0f ? std::min(1.0f, (max_width - 2.0f * radius) / (total * cap)) : 1.0f;
    float x = centre.x - total * cap * squeeze / 2.0f;
    const float top = centre.y - cap / 2.0f;
    std::vector<Segment> segments;
    for (const Glyph *g : letters) {
        for (const std::vector<Point> &line : g->lines) {
            for (std::size_t i = 0; i < line.size(); ++i) {
                const Point a{x + line[i].x * cap * squeeze, top + line[i].y * cap};
                const Point b = i + 1u < line.size() ? Point{x + line[i + 1u].x * cap * squeeze, top + line[i + 1u].y * cap}
                                                     : a;
                segments.push_back({a, b});
            }
        }
        x += (g->width + gap) * cap * squeeze;
    }
    if (style.outline > 0.0f) strokes(canvas, segments, radius + style.outline, style.outline_colour);
    strokes(canvas, segments, radius, style.fill);
}

// --- Buttons -------------------------------------------------------------------

using input::PromptKey;
enum class Psp { Cross, Circle, Square, Triangle };

// What a face button looks like in a style: a letter, or a PlayStation shape.
struct Face {
    char letter;  // 0: the shape
    Psp shape;
    Colour colour;
};

// The face button at a place of the pad (PspPromptPos: south, east, west, north), as the style shows it.
Face face_at(input::PromptStyle style, int place) {
    const auto at = static_cast<std::size_t>(place) & 3u;
    static constexpr Face kXbox[] = {{'A', Psp::Cross, rgb(0x72, 0xCC, 0x4E)},
                                     {'B', Psp::Circle, rgb(0xF2, 0x55, 0x4E)},
                                     {'X', Psp::Square, rgb(0x4C, 0xA0, 0xF2)},
                                     {'Y', Psp::Triangle, rgb(0xF7, 0xCA, 0x3C)}};
    static constexpr Face kNintendo[] = {{'B', Psp::Cross, kInk}, {'A', Psp::Circle, kInk},
                                         {'Y', Psp::Square, kInk}, {'X', Psp::Triangle, kInk}};
    static constexpr Face kPlayStation[] = {{0, Psp::Cross, rgb(0x92, 0xB8, 0xF2)},
                                            {0, Psp::Circle, rgb(0xF2, 0x6E, 0x72)},
                                            {0, Psp::Square, rgb(0xEC, 0xA0, 0xD8)},
                                            {0, Psp::Triangle, rgb(0x50, 0xD8, 0xB4)}};
    switch (style) {
    case input::PromptStyle::Xbox: return kXbox[at];
    case input::PromptStyle::Nintendo: return kNintendo[at];
    default: return kPlayStation[at];
    }
}

// A face symbol centred on `c` (pixels) for a button of radius `r`. One on
// its own (`plain`) gets a dark border so it reads on any background.
void draw_face(Canvas &canvas, const Face &f, Point c, float r, bool plain) {
    if (f.letter != 0) {
        const char letter[2] = {f.letter, 0};
        TextStyle style{f.colour};
        style.weight = 0.22f;
        if (plain) style.outline = 0.12f * r;
        text(canvas, letter, c, 1.3f * r, 4.0f * r, style);
        return;
    }
    const float a = 0.6f * r, w = std::max(1.5f, 0.24f * r);
    switch (f.shape) {
    case Psp::Cross:
        strokes(canvas, {{{c.x - a, c.y - a}, {c.x + a, c.y + a}}, {{c.x - a, c.y + a}, {c.x + a, c.y - a}}}, w / 2.0f,
                f.colour);
        break;
    case Psp::Circle: ring(canvas, c, a - w / 2.0f, w, f.colour); break;
    case Psp::Square: {
        const float b = 0.86f * a - w / 2.0f;
        box_outline(canvas, c, b, b, 0.1f * b, w, f.colour);
        break;
    }
    case Psp::Triangle: {
        const float b = 1.08f * a;
        const Point top{c.x, c.y - b}, right{c.x + 0.98f * b, c.y + 0.72f * b}, left{c.x - 0.98f * b, c.y + 0.72f * b};
        strokes(canvas, {{top, right}, {right, left}, {left, top}}, w / 2.0f, f.colour);
        break;
    }
    }
}

// What presses one of the PSP's buttons, as it is shown: one of the pad's face buttons, its own Start or Select, a word printed on a
// key or button, or an arrow. None: nothing presses it (its PSP symbol, greyed).
struct KeyCap {
    enum class Kind { None, Face, Start, Select, Word, Arrow } kind = Kind::None;
    int at = 0;        // Face: its place; Arrow: 0 up, 1 right, 2 down, 3 left
    std::string word;  // Word, and what Start and Select are called
};

KeyCap cap_for(const input::ButtonPrompts &prompts, PromptKey key) {
    const auto i = static_cast<std::size_t>(key);
    const int at = prompts.at[i];
    KeyCap cap;
    cap.word = prompts.names[i];
    if (at >= PSP_POS_SOUTH && at <= PSP_POS_NORTH) { cap.kind = KeyCap::Kind::Face; cap.at = at; }
    else if (at == PSP_POS_START) cap.kind = KeyCap::Kind::Start;
    else if (at == PSP_POS_SELECT) cap.kind = KeyCap::Kind::Select;
    else if (at >= PSP_POS_UP && at <= PSP_POS_LEFT) { cap.kind = KeyCap::Kind::Arrow; cap.at = at - PSP_POS_UP; }
    else if (at == PSP_POS_NAMED && !cap.word.empty()) cap.kind = KeyCap::Kind::Word;
    return cap;
}

// Whether `key` is shown as a key: always in the keyboard style, on a pad when it is not on a face button.
bool as_key(const input::ButtonPrompts &prompts, PromptKey key) {
    const KeyCap::Kind kind = cap_for(prompts, key).kind;
    return prompts.style == input::PromptStyle::Keyboard || (kind != KeyCap::Kind::Face && kind != KeyCap::Kind::None);
}

// The symbol for one of the PSP's four face buttons where the pad has it on a face button too; greyed when nothing presses it.
Face face(const input::ButtonPrompts &prompts, PromptKey key) {
    const KeyCap cap = cap_for(prompts, key);
    if (cap.kind == KeyCap::Kind::Face) return face_at(prompts.style, cap.at);
    return {0, static_cast<Psp>(key), kUnbound};
}

// Whether the PSP's own symbol for `key` is right as it is: the shapes on a PlayStation pad with the usual layout, L and R on Nintendo's.
bool psp_symbol_fits(const input::ButtonPrompts &prompts, PromptKey key) {
    const KeyCap cap = cap_for(prompts, key);
    if (cap.kind == KeyCap::Kind::Face) {
        const Face f = face_at(prompts.style, cap.at);
        return f.letter == 0 && static_cast<PromptKey>(f.shape) == key;
    }
    return cap.kind == KeyCap::Kind::Word && ((key == PromptKey::L && cap.word == "L") || (key == PromptKey::R && cap.word == "R"));
}

// Whether what presses `key` is its own mirror image: upside down (`over`), else left to right.
bool own_mirror(const input::ButtonPrompts &prompts, PromptKey key, bool over) {
    const KeyCap cap = cap_for(prompts, key);
    const auto letters = [&](std::string_view word) {
        return word.find_first_not_of(over ? "CDEHIOX0" : "AHIMOTUVWXY08") == std::string_view::npos && (over || std::equal(word.begin(), word.end(), word.rbegin()));
    };
    switch (cap.kind) {
    case KeyCap::Kind::Face: {
        const Face f = face_at(prompts.style, cap.at);
        return f.letter != 0 ? letters({&f.letter, 1u}) : !over || f.shape != Psp::Triangle;
    }
    case KeyCap::Kind::Word: return letters(cap.word);
    case KeyCap::Kind::Arrow: return over == ((cap.at & 1) != 0);
    case KeyCap::Kind::None: return key < PromptKey::Triangle || (key == PromptKey::Triangle && !over);
    default: return prompts.style == input::PromptStyle::Nintendo || (prompts.style == input::PromptStyle::Xbox && cap.kind == KeyCap::Kind::Start);
    }
}

// The game's silver L/R key (a box of its pixels) drawn again, blank; `over`: on top of what is there; `slim`: with thinner sides.
void silver_key_body(Canvas &canvas, float x0, float y0, float x1, float y1, bool over = false, bool slim = false) {
    if (!over) canvas.clear(x0, y0, x1, y1);
    const float w = x1 - x0, h = y1 - y0;
    const Point c{(x0 + x1) / 2.0f * S, (y0 + y1) / 2.0f * S};
    box(canvas, c, (w / 2.0f - 0.4f) * S, (h / 2.0f - 0.4f) * S, 2.2f * S, rgb(0x22, 0x1D, 0x38, 0xC0));
    // The face, light at the top and darker below.
    const float top = (y0 + 1.2f) * S, bottom = (y1 - 1.4f) * S, side = slim ? 1.0f : 1.3f, ends = slim ? 1.3f : 1.6f;
    const Point face_c{c.x, (top + bottom) / 2.0f};
    const float hw = (w / 2.0f - side) * S, hh = (bottom - top) / 2.0f;
    for (int y = static_cast<int>(top); y < static_cast<int>(std::ceil(bottom)); ++y) {
        const float t = std::clamp((static_cast<float>(y) + 0.5f - top) / std::max(1.0f, bottom - top), 0.0f, 1.0f);
        const Colour row = rgb(static_cast<int>(0xE2 + (0x8E - 0xE2) * t), static_cast<int>(0xE0 + (0x8B - 0xE0) * t),
                               static_cast<int>(0xEC + (0xA4 - 0xEC) * t));
        canvas.fill(face_c.x - hw, static_cast<float>(y), face_c.x + hw, static_cast<float>(y + 1), row, [&](Point p) {
            if (p.y < static_cast<float>(y) || p.y > static_cast<float>(y + 1)) return 1.0f;
            return round_box(p, face_c, hw, hh, 1.2f * S);
        });
    }
    strokes(canvas, {{{(x0 + ends) * S, (y1 - 1.6f) * S}, {(x1 - ends) * S, (y1 - 1.6f) * S}}}, 0.3f * S,
            rgb(0xDA, 0xD8, 0xE4));
}

// The game's silver L/R key (a box of its pixels), drawn again with `label`.
void silver_key(Canvas &canvas, float x0, float y0, float x1, float y1, std::string_view label, bool over = false) {
    silver_key_body(canvas, x0, y0, x1, y1, over);
    const float w = x1 - x0, h = y1 - y0;
    const Point c{(x0 + x1) / 2.0f * S, (y0 + y1) / 2.0f * S};
    TextStyle style{kKeyInk};
    style.weight = 0.17f;
    text(canvas, label, {c.x, c.y - 0.2f * S}, (h - 6.4f) * S, (w - 6.0f) * S, style);
}

// Xbox's Menu button (three lines) and View button (two windows), centred on
// `c` (pixels) for a pill `h` pixels tall.
void menu_icon(Canvas &canvas, Point c, float h, Colour colour) {
    const float a = 0.26f * h, r = std::max(0.75f, 0.05f * h);
    for (int d = -1; d <= 1; ++d) {
        const float y = c.y + static_cast<float>(d) * a * 0.85f;
        strokes(canvas, {{{c.x - 1.05f * a, y}, {c.x + 1.05f * a, y}}}, r, colour);
    }
}

void view_icon(Canvas &canvas, Point c, float h, Colour colour, Colour behind) {
    const float a = 0.2f * h, t = std::max(1.5f, 0.075f * h);
    box_outline(canvas, {c.x - 0.35f * a, c.y - 0.3f * a}, 0.9f * a - t / 2.0f, 0.75f * a - t / 2.0f, 0.2f * a, t, colour);
    const Point front{c.x + 0.35f * a, c.y + 0.3f * a};
    box(canvas, front, 0.9f * a, 0.75f * a, 0.2f * a, behind);
    box_outline(canvas, front, 0.9f * a - t / 2.0f, 0.75f * a - t / 2.0f, 0.2f * a, t, colour);
}

void plus_minus(Canvas &canvas, Point c, float size, bool plus, Colour colour) {
    const float a = size / 2.0f, r = 0.1f * size;
    std::vector<Segment> bars{{{c.x - a, c.y}, {c.x + a, c.y}}};
    if (plus) bars.push_back({{c.x, c.y - a}, {c.x, c.y + a}});
    strokes(canvas, bars, r, colour);
}

// The pad's own Start or Select button, centred on `c`: a word on a PlayStation pad, plus or minus on Nintendo's, else Xbox's icons, each
// at its own height (pixels); `behind` is the colour it is drawn on.
void start_select(Canvas &canvas, input::PromptStyle style, const KeyCap &cap, Point c, float word_height, float max_width, float sign_height,
                  float icon_height, Colour ink, Colour behind, float min_squeeze = 0.0f) {
    const bool start = cap.kind == KeyCap::Kind::Start;
    switch (style) {
    case input::PromptStyle::PlayStation: {
        TextStyle word{ink};
        word.weight = 0.2f;
        text(canvas, cap.word, c, word_height, max_width, word, min_squeeze);
        break;
    }
    case input::PromptStyle::Nintendo: plus_minus(canvas, c, sign_height, start, ink); break;
    default:
        if (start) menu_icon(canvas, c, icon_height, ink);
        else view_icon(canvas, c, icon_height, ink, behind);
        break;
    }
}

// An arrow pointing `direction` (0 up, then clockwise), centred on `c`, `h` long.
void arrow(Canvas &canvas, Point c, float h, int direction, float radius, Colour colour) {
    const auto turn = [&](float x, float y) {
        switch (direction) {
        case 1: return Point{c.x - y, c.y + x};
        case 2: return Point{c.x - x, c.y - y};
        case 3: return Point{c.x + y, c.y - x};
        default: return Point{c.x + x, c.y + y};
        }
    };
    const float a = 0.5f * h, b = 0.3f * h;
    const Point tip = turn(0.0f, -a);
    strokes(canvas, {{turn(0.0f, a), tip}, {turn(-b, -a + b), tip}, {turn(b, -a + b), tip}}, radius, colour);
}

// What presses `key`, centred on `c` (pixels) in a space `height` tall and `max_width` wide, in one ink; `behind` is the colour under it.
void key_content(Canvas &canvas, const input::ButtonPrompts &prompts, PromptKey key, Point c, float height, float max_width, TextStyle style,
                 Colour behind) {
    const KeyCap cap = cap_for(prompts, key);
    switch (cap.kind) {
    case KeyCap::Kind::Word: text(canvas, cap.word, c, height, max_width, style, 0.8f); return;
    case KeyCap::Kind::Arrow: {
        const float radius = style.weight * height / 2.0f;
        if (style.outline > 0.0f) arrow(canvas, c, height, cap.at, radius + style.outline, style.outline_colour);
        arrow(canvas, c, height, cap.at, radius, style.fill);
        return;
    }
    case KeyCap::Kind::Start:
    case KeyCap::Kind::Select: start_select(canvas, prompts.style, cap, c, height, max_width, 0.9f * height, 1.7f * height, style.fill, behind, 0.8f); return;
    case KeyCap::Kind::Face: {
        Face f = face_at(prompts.style, cap.at);
        f.colour = style.fill;
        if (f.letter != 0) text(canvas, std::string_view(&f.letter, 1u), c, height, max_width, style);
        else draw_face(canvas, f, c, 0.6f * height, style.outline > 0.0f);
        return;
    }
    case KeyCap::Kind::None: {
        style.fill = kUnbound;
        static constexpr const char *kNames[] = {"L", "R", "START", "SELECT"};
        if (key >= PromptKey::L) text(canvas, kNames[static_cast<int>(key) - static_cast<int>(PromptKey::L)], c, height, max_width, style, 0.8f);
        else draw_face(canvas, {0, static_cast<Psp>(key), style.fill}, c, 0.6f * height, style.outline > 0.0f);
        return;
    }
    }
}

// What presses `key` as text: its letter or word, anything else as one of the symbols above.
std::string as_text(const input::ButtonPrompts &prompts, PromptKey key) {
    const auto symbol = [](char32_t c) {   // UTF-8 (all of them have three bytes)
        return std::string{static_cast<char>(0xE0u | c >> 12u), static_cast<char>(0x80u | (c >> 6u & 0x3Fu)), static_cast<char>(0x80u | (c & 0x3Fu))};
    };
    const KeyCap cap = cap_for(prompts, key);
    switch (cap.kind) {
    case KeyCap::Kind::Face: {
        const Face f = face_at(prompts.style, cap.at);
        return f.letter != 0 ? std::string(1u, f.letter) : symbol(kShapeText + static_cast<char32_t>(f.shape));
    }
    case KeyCap::Kind::Word: return cap.word;
    case KeyCap::Kind::Arrow: return symbol(kArrowText + static_cast<char32_t>(cap.at));
    case KeyCap::Kind::None: {
        static constexpr const char *kNames[] = {"L", "R", "START", "SELECT"};
        return key >= PromptKey::L ? kNames[static_cast<int>(key) - static_cast<int>(PromptKey::L)] : symbol(kShapeText + static_cast<char32_t>(key));
    }
    default: break;
    }
    const bool start = cap.kind == KeyCap::Kind::Start;
    if (prompts.style == input::PromptStyle::PlayStation) return cap.word;
    return prompts.style == input::PromptStyle::Nintendo ? (start ? "+" : "-") : symbol(start ? kMenuText : kViewText);
}

// A key in a box of the game's pixels: its silver key with what presses `key` on it.
void key_in_box(Canvas &canvas, const input::ButtonPrompts &prompts, PromptKey key, float x0, float y0, float x1, float y1, bool over = false, bool slim = false) {
    silver_key_body(canvas, x0, y0, x1, y1, over, slim);
    const float w = x1 - x0, h = y1 - y0;
    // The face's middle, a little above the box's: the key's lip is below.
    const Point c{(x0 + x1) / 2.0f * S, ((y0 + y1) / 2.0f - 0.1f * h / 7.0f) * S};
    TextStyle style{kKeyInk};
    style.weight = 0.17f;
    key_content(canvas, prompts, key, c, (0.54f * h) * S, (w - (slim ? 3.2f : 4.4f)) * S, style, kKeyFace);
}

// --- What the sheets are made of -------------------------------------------------------
//
// Each of these draws one place of a sheet, for a pad or for the keyboard: the face buttons as the pad's symbols, everything else (a
// key, or a pad's button that is no face button) on the game's own silver key, the one its L and R already have.

// A round button. As a symbol: its face (centre and radius in the game's pixels) painted over, the rim and glow stay the game's. As a
// key: `hw` by `hh` either side of `middle`, the size of the game's L and R where there is room, the button and its glow cleared from
// `reach` round it.
struct RoundSpot {
    PromptKey key;
    Point centre;
    float r;
    Point middle;
    float hw, hh, reach;
};

void round_button(Canvas &canvas, const input::ButtonPrompts &prompts, const RoundSpot &spot) {
    if (as_key(prompts, spot.key)) {
        const Point m = spot.middle;
        canvas.clear(m.x - spot.reach, m.y - spot.reach, m.x + spot.reach, m.y + spot.reach);
        key_in_box(canvas, prompts, spot.key, m.x - spot.hw, m.y - spot.hh, m.x + spot.hw, m.y + spot.hh);
        return;
    }
    const Point c{spot.centre.x * S, spot.centre.y * S};
    disc(canvas, c, spot.r * S, kDark);
    draw_face(canvas, face(prompts, spot.key), c, 0.82f * spot.r * S, false);
}

// A circle or square over an icon (its middle and radius, the game's pixels), in its ink on ground of its shape; a key lies over the icon in a box
// of its own.
void badge(Canvas &canvas, const input::ButtonPrompts &prompts, PromptKey key, Point c, float r, Colour ink, Colour behind, float x0, float y0, float x1, float y1) {
    if (psp_symbol_fits(prompts, key)) return;
    if (as_key(prompts, key)) {
        key_in_box(canvas, prompts, key, x0, y0, x1, y1, true);
        return;
    }
    Face f = face(prompts, key);
    if (cap_for(prompts, key).kind == KeyCap::Kind::Face) f.colour = ink;
    box(canvas, {c.x * S, c.y * S}, r * S, r * S, (key == PromptKey::Square ? 0.4f : 1.0f) * r * S, behind);
    draw_face(canvas, f, {c.x * S, c.y * S}, r * S, false);
}

// A symbol on its own, the old one cleared from its box (the game's pixels). `small`: the game shows all of the box but a pixel on every side.
void plain_button(Canvas &canvas, const input::ButtonPrompts &prompts, PromptKey key, float x0, float y0, float x1, float y1, bool small = false) {
    canvas.clear(x0, y0, x1, y1);
    if (as_key(prompts, key)) {
        const float in = small ? 0.6f : 0.0f;
        key_in_box(canvas, prompts, key, x0 + in, y0 + 0.5f, x1 - in, y1 - 0.5f, false, small);
        return;
    }
    const float r = std::min(x1 - x0, y1 - y0) / 2.0f * 0.92f;
    draw_face(canvas, face(prompts, key), {(x0 + x1) / 2.0f * S, (y0 + y1) / 2.0f * S}, r * S, true);
}

// The game's silver L or R key (a box of its pixels). The new one is as wide as the game's own in that box: the text beside it starts right after.
void shoulder_key(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, std::uint32_t width, PromptKey key, float x0, float y0, float x1, float y1) {
    int first = static_cast<int>(x1), last = static_cast<int>(x0) - 1;
    for (int y = static_cast<int>(y0); y < static_cast<int>(y1); ++y)
        for (int x = static_cast<int>(x0); x < static_cast<int>(x1); ++x)
            if (unpack(native[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)]).a > 100.0f) { first = std::min(first, x); last = std::max(last, x); }
    if (last - first + 1 >= 10) {
        canvas.clear(x0, y0, x1, y1);
        x0 = static_cast<float>(first);
        x1 = static_cast<float>(last + 1);
    }
    const KeyCap cap = cap_for(prompts, key);
    if (prompts.style != input::PromptStyle::Keyboard && cap.kind == KeyCap::Kind::Word && cap.word.size() <= 3u) silver_key(canvas, x0, y0, x1, y1, cap.word);
    else key_in_box(canvas, prompts, key, x0, y0, x1, y1);
}

// The game's dark SELECT or START pill (a box of its pixels).
void pill(Canvas &canvas, const input::ButtonPrompts &prompts, PromptKey key, float x0, float y0, float x1, float y1) {
    canvas.clear(x0, y0, x1, y1);
    const float w = x1 - x0, h = y1 - y0;
    const Point c{(x0 + x1) / 2.0f * S, (y0 + y1) / 2.0f * S};
    box(canvas, c, (w / 2.0f - 0.5f) * S, (h / 2.0f - 0.5f) * S, (h - 1.0f) / 2.0f * S, rgb(255, 255, 255, 0x45));
    box(canvas, c, (w / 2.0f - 1.3f) * S, (h / 2.0f - 1.3f) * S, (h - 2.6f) / 2.0f * S, kPill);
    const KeyCap cap = cap_for(prompts, key);
    if (cap.kind == KeyCap::Kind::Start || cap.kind == KeyCap::Kind::Select) {
        start_select(canvas, prompts.style, cap, c, 0.42f * h * S, (w - 5.0f) * S, 0.5f * h * S, h * S, kInk, kPill);
        return;
    }
    if (cap.kind == KeyCap::Kind::Face) {
        draw_face(canvas, face(prompts, key), c, 0.4f * h * S, false);
        return;
    }
    TextStyle style{kInk};
    style.weight = 0.2f;
    key_content(canvas, prompts, key, c, 0.46f * h * S, (w - 6.0f) * S, style, kPill);
}

// MANUAL START: the START on the badge's silver key replaced by the style's
// button. The key's face behind the old letters is filled first, in the
// game's pixels (fill_manual_face, before scaling).
void fill_manual_face(std::vector<std::uint32_t> &native, std::uint32_t width) {
    for (std::uint32_t y = 8u; y < 16u; ++y) {
        const std::uint32_t face = native[y * width + 19u];
        for (std::uint32_t x = 21u; x < 57u; ++x) native[y * width + x] = face;
    }
}

void manual_badge(Canvas &canvas, const input::ButtonPrompts &prompts) {
    const Point c{39.0f * S, 12.0f * S};
    const KeyCap cap = cap_for(prompts, PromptKey::Start);
    if (cap.kind == KeyCap::Kind::Start || cap.kind == KeyCap::Kind::Select) {
        start_select(canvas, prompts.style, cap, c, 5.6f * S, 33.0f * S, 6.0f * S, 8.8f * S, kKeyInk, kKeyFace);
        return;
    }
    TextStyle style{kKeyInk};
    style.weight = 0.2f;
    key_content(canvas, prompts, PromptKey::Start, c, 6.0f * S, 33.0f * S, style, kKeyFace);
}

// The brightest third of a box's solid pixels, averaged: a letter's colour.
Colour letter_colour(const std::uint32_t *native, std::uint32_t width, int x0, int y0, int x1, int y1) {
    std::vector<Colour> solid;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const Colour c = unpack(native[static_cast<std::size_t>(y) * width + x]);
            if (c.a > 200.0f) solid.push_back(c);
        }
    if (solid.empty()) return kInk;
    std::sort(solid.begin(), solid.end(), [](const Colour &a, const Colour &b) { return a.r + a.g + a.b > b.r + b.g + b.b; });
    const std::size_t n = std::max<std::size_t>(1u, solid.size() / 3u);
    Colour sum{0.0f, 0.0f, 0.0f, 255.0f};
    for (std::size_t i = 0; i < n; ++i) {
        sum.r += solid[i].r;
        sum.g += solid[i].g;
        sum.b += solid[i].b;
    }
    return {sum.r / static_cast<float>(n), sum.g / static_cast<float>(n), sum.b / static_cast<float>(n), 255.0f};
}

// Plain L or R letters (a box of the game's pixels) as what presses them, in the old letters' colour. False when they are right already.
bool shoulder_letters(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, std::uint32_t width, PromptKey key,
                      int x0, int y0, int x1, int y1, Colour outline = rgb(0x10, 0x0C, 0x30, 160)) {
    if (psp_symbol_fits(prompts, key)) return false;
    const Colour colour = letter_colour(native, width, x0, y0, x1, y1);
    canvas.clear(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1));
    const float w = static_cast<float>(x1 - x0), h = static_cast<float>(y1 - y0);
    TextStyle style{colour};
    style.weight = 0.16f;
    style.outline = 0.3f * S;
    style.outline_colour = outline;
    const Point c{(static_cast<float>(x0) + w / 2.0f) * S, (static_cast<float>(y0) + h / 2.0f) * S};
    const KeyCap cap = cap_for(prompts, key);
    if (prompts.style != input::PromptStyle::Keyboard && cap.kind == KeyCap::Kind::Word && cap.word.size() <= 3u)
        text(canvas, cap.word, c, (h - 2.6f) * S, (w - 1.4f) * S, style);
    else
        key_content(canvas, prompts, key, c, (h - 2.6f) * S, (w - 1.4f) * S, style, style.outline_colour);
    return true;
}

// The command bar's L and R: pale yellow with an orange edge, their shadows below them.
void command_letters(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native) {
    static constexpr struct { PromptKey key; float x0, x1, c, shadow; } kLetters[] = {{PromptKey::L, 47.0f, 56.0f, 51.2f, 54.2f}, {PromptKey::R, 56.0f, 64.0f, 60.0f, 61.0f}};
    for (const auto &l : kLetters) {
        if (psp_symbol_fits(prompts, l.key)) continue;
        canvas.clear_symbol(native, l.x0, 0.0f, l.x1, 8.0f);
        canvas.clear_symbol(native, l.shadow - 3.2f, 8.0f, l.shadow + 3.0f, 14.0f);
    }
    for (const auto &l : kLetters) {
        if (psp_symbol_fits(prompts, l.key)) continue;
        const std::string word = as_text(prompts, l.key);
        TextStyle style{rgb(0xFE, 0xFF, 0xBD)};
        style.weight = 0.16f;
        style.outline = 0.7f * S;
        style.outline_colour = rgb(0xFF, 0x66, 0x00);
        text(canvas, word, {l.c * S, 4.0f * S}, 5.4f * S, 6.0f * S, style, 0.8f);
        TextStyle shadow{rgb(0x39, 0x30, 0x46)};
        shadow.weight = style.weight;
        text(canvas, word, {l.shadow * S, 11.0f * S}, 5.4f * S, 6.0f * S, shadow, 0.8f);
    }
}

// R + circle (a box of the game's pixels) in one line, in the old letters' colour with their black border.
void chord(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, std::uint32_t width, int x0, int y0, int x1, int y1) {
    TextStyle style{letter_colour(native, width, x0, y0, x1, y1)};
    style.weight = 0.18f;
    style.outline = 0.8f * S;
    style.outline_colour = rgb(0, 0, 0);
    canvas.clear(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1));
    text(canvas, as_text(prompts, PromptKey::R) + "+" + as_text(prompts, PromptKey::Circle), {static_cast<float>(x0 + x1) / 2.0f * S, static_cast<float>(y0 + y1) / 2.0f * S},
         (static_cast<float>(y1 - y0) - 2.0f) * S, (static_cast<float>(x1 - x0) - 1.8f) * S, style, 0.62f);
}

// The bare symbols of the EX Bursts' button games. The game draws them over the fight and tints them, so what replaces one keeps its ink
// and gets a border; `c` is the point the game puts on the button's middle. A key fills the symbol's box as a cap in that ink.
struct BareSpot {
    PromptKey key;
    float x0, y0, x1, y1;
    Point c;
};

Colour shade(Colour c, float f) { return {c.r * f, c.g * f, c.b * f, c.a}; }

void ink_key(Canvas &canvas, const input::ButtonPrompts &prompts, const BareSpot &spot, Colour ink, Colour border) {
    const float w = spot.x1 - spot.x0, h = spot.y1 - spot.y0;
    const Point c{(spot.x0 + spot.x1) / 2.0f * S, (spot.y0 + spot.y1) / 2.0f * S};
    box(canvas, c, (w / 2.0f - 0.2f) * S, (h / 2.0f - 0.2f) * S, 2.6f * S, border);
    box(canvas, c, (w / 2.0f - 0.8f) * S, (h / 2.0f - 0.8f) * S, 2.0f * S, shade(ink, 0.55f));
    const Point top{c.x, c.y - 0.5f * S};
    box(canvas, top, (w / 2.0f - 0.8f) * S, (h / 2.0f - 1.3f) * S, 2.0f * S, ink);
    TextStyle style{kKeyInk};
    style.weight = 0.18f;
    key_content(canvas, prompts, spot.key, top, 0.58f * h * S, (w - 4.0f) * S, style, ink);
}

// One of them, inside the canvas' clip; letters are `height` of the game's pixels tall.
void bare_symbol(Canvas &canvas, const input::ButtonPrompts &prompts, const BareSpot &s, float height, Colour colour, Colour border) {
    if (as_key(prompts, s.key)) {
        ink_key(canvas, prompts, s, colour, border);
        return;
    }
    Face f = face(prompts, s.key);
    if (cap_for(prompts, s.key).kind == KeyCap::Kind::Face) f.colour = colour;
    const Point c{s.c.x * S, s.c.y * S};
    TextStyle style{f.colour};
    style.weight = 0.2f;
    style.outline = 0.55f * S;
    style.outline_colour = border;
    if (f.letter != 0) text(canvas, std::string_view(&f.letter, 1u), c, height * S, (s.x1 - s.x0 - 1.5f) * S, style);
    else draw_face(canvas, f, c, 0.74f * height * S, true);
}

// False when every symbol is right as it is.
bool bare_buttons(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, std::uint32_t width,
                  std::initializer_list<BareSpot> spots, float height, const Colour *ink = nullptr, Colour border = kOutline) {
    if (std::all_of(spots.begin(), spots.end(), [&](const BareSpot &s) { return psp_symbol_fits(prompts, s.key); })) return false;
    for (const BareSpot &s : spots) {
        const Colour colour = ink ? *ink : letter_colour(native, width, static_cast<int>(s.x0), static_cast<int>(s.y0), static_cast<int>(s.x1), static_cast<int>(s.y1));
        canvas.clear_symbol(native, s.x0, s.y0, s.x1, s.y1);
        canvas.clip(s.x0, s.y0, s.x1, s.y1);
        bare_symbol(canvas, prompts, s, height, colour, border);
        canvas.clip();
    }
    return true;
}

// The symbols a sheet holds as one half (psp_tex_halves.h). What is its own mirror image is drawn over the half. Of anything else both halves are
// drawn, on empty ground, and the runtime has the game's two pieces read them once it has met both (`met`); until then the PSP's symbol is seen.
struct Halves {
    bool met = false;
    bool drawn = true;   // false: there is no empty ground, the halves take the symbol's place when they are met
    int n = 0;
    PspTexHalf part[PSP_TEX_HALVES_MAX] = {};
    void add(const PspTexHalf &h) { if (n < PSP_TEX_HALVES_MAX) part[n++] = h; }
};

// A bare symbol stored as its left half: `s` is the whole symbol, the game's mirror line runs through its middle. The halves go to `left` and
// `right` (where the symbol's middle lies there), or without them both into the old one's place, each half as wide.
void bare_half(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, std::uint32_t width, const BareSpot &s, float height,
               Halves &halves, const Point *left = nullptr, const Point *right = nullptr) {
    const Point c{s.c.x * S, s.c.y * S};
    const float w = s.c.x - s.x0, up = s.c.y - s.y0, down = s.y1 - s.c.y, middle = s.x0 + w / 2.0f;
    const Colour colour = letter_colour(native, width, static_cast<int>(s.x0), static_cast<int>(s.y0), static_cast<int>(s.c.x), static_cast<int>(s.y1));
    PspTexHalf piece{{s.x0, s.y0, s.c.x, s.y1}, {s.x0, s.y0, s.c.x, s.y1}, {s.c.x, s.y0, s.x0, s.y1}, false};
    const auto symbol = [&](float x0, float y0, float x1, float y1) {
        canvas.clip(x0, y0, x1, y1);
        bare_symbol(canvas, prompts, s, height, colour, kOutline);
        canvas.clip();
    };
    if (own_mirror(prompts, s.key, false)) {   // (named too: the game turns some of them upside down, which a letter is not to follow)
        canvas.clear_symbol(native, s.x0, s.y0, s.c.x + 1.0f, s.y1);
        symbol(s.x0, s.y0, s.c.x + 1.0f, s.y1);   // (it goes on for a pixel beyond the line, for the filter)
    } else if (left && right) {
        canvas.view(c, {left->x * S, left->y * S}, 1.0f, 1.0f);
        symbol(left->x - w - 0.5f, left->y - up, left->x + 0.5f, left->y + down);
        canvas.view(c, {right->x * S, right->y * S}, 1.0f, 1.0f);
        symbol(right->x - 0.5f, right->y - up, right->x + w + 0.5f, right->y + down);
        piece = {{s.x0, s.y0, s.c.x, s.y1}, {left->x - w, left->y - up, left->x, left->y + down}, {right->x, right->y - up, right->x + w, right->y + down}, false};
    } else if (halves.met) {
        canvas.clear_symbol(native, s.x0, s.y0, s.c.x + 1.0f, s.y1);
        canvas.view(c, {middle * S, c.y}, 0.5f, 1.0f);
        symbol(s.x0, s.y0, s.c.x + 1.0f, s.y1);
        piece = {{s.x0, s.y0, s.c.x, s.y1}, {s.x0, s.y0, middle, s.y1}, {middle, s.y0, s.c.x, s.y1}, false};
    } else {
        halves.drawn = false;
    }
    canvas.view();
    halves.add(piece);
}

// What stands for the Square of the mark below, round `c`: a pad's symbol, or the name of a key as large as the frame's inside.
void mark_symbol(Canvas &canvas, const input::ButtonPrompts &prompts, Point c, Colour light) {
    const bool framed = as_key(prompts, PromptKey::Square);
    const float height = framed ? 11.5f : prompts.style == input::PromptStyle::PlayStation ? 31.0f : 27.0f;   // (the shapes are 0.72 of it)
    const auto pass = [&](float grow, float shift, Colour colour) {
        TextStyle style{colour};
        style.weight = 0.13f;
        canvas.grow(grow * S);
        key_content(canvas, prompts, PromptKey::Square, {c.x + shift * S, c.y + shift * S}, height * S, (framed ? 16.5f : 30.0f) * S, style, colour);
        canvas.grow(0.0f);
    };
    const float edge = framed ? 0.6f : 1.1f;
    pass(edge + 1.6f, 0.0f, rgb(0, 0, 0, 0x48));
    pass(edge + 0.8f, 0.0f, rgb(0, 0, 0, 0x90));
    pass(edge, 0.0f, rgb(0x5B, 0x64, 0xC2));
    pass(0.0f, framed ? -0.2f : -0.4f, light);
}

// The mark by a fighter who can start an EX Burst: the PSP's Square as a large bevelled frame round (21, 21), of which the sheet holds what is
// above that line. A pad's symbol takes the frame's place; a key's name is written into it. Drawn whole, it goes to the empty ground right of the
// large cross, a little smaller.
void ex_mark(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, std::uint32_t width, Halves &halves) {
    constexpr PromptKey key = PromptKey::Square;
    if (psp_symbol_fits(prompts, key) || cap_for(prompts, key).kind == KeyCap::Kind::None) return;
    const bool half = own_mirror(prompts, key, true), framed = as_key(prompts, key);
    const Point c{21.0f * S, 21.0f * S};
    const Colour light = letter_colour(native, width, 5, 14, 37, 21);
    const auto symbol = [&] { mark_symbol(canvas, prompts, c, light); };
    if (half) {
        if (!framed) canvas.clear_symbol(native, 1.0f, 1.0f, 41.0f, 22.0f);
        canvas.clip(0.0f, 0.0f, 42.0f, 22.0f);   // (the row below the line repeats the last one, for the filter)
        symbol();
    } else {
        canvas.view(c, {113.0f * S, 19.0f * S}, 0.7f, 0.9f);
        canvas.clip(98.5f, 0.0f, 127.5f, 38.0f);
        if (framed) canvas.mirrored(21.0f);
        symbol();
        canvas.view();
        halves.add({{1.0f, 1.0f, 41.0f, 21.0f}, {99.0f, 1.0f, 127.0f, 19.0f}, {99.0f, 19.0f, 127.0f, 37.0f}, true});
    }
    canvas.clip();
}

// The circle on a round button that lies on the ground (its middle, the game's pixels): what replaces it is seen as flat as the circle was.
void lying_button(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, std::uint32_t width, PromptKey key, Point c) {
    const Colour ink = letter_colour(native, width, static_cast<int>(c.x) - 9, static_cast<int>(c.y) - 4, static_cast<int>(c.x) + 9, static_cast<int>(c.y) + 4);
    canvas.wipe(c, 10.6f, 5.7f);
    const KeyCap cap = cap_for(prompts, key);
    const float flat = cap.kind == KeyCap::Kind::Word && cap.word.size() > 2u ? 0.85f : 0.47f;
    const Point p{c.x * S, c.y * S};
    TextStyle style{ink};
    style.weight = 0.2f;
    canvas.view(p, p, 1.0f, flat);
    key_content(canvas, prompts, key, p, 8.6f / flat * S, 25.0f * S, style, kDark);
    canvas.view();
}

// One sheet; `native` is the game's picture. False when nothing on it has to change.
bool draw_sheet(std::size_t index, Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, std::uint32_t width, Halves &halves) {
    const auto round = [&](PromptKey key, Point centre, float r, Point middle, float hw, float hh, float reach) {
        round_button(canvas, prompts, {key, centre, r, middle, hw, hh, reach});
    };
    const auto plain = [&](PromptKey key, float x0, float y0, float x1, float y1, bool small = false) { plain_button(canvas, prompts, key, x0, y0, x1, y1, small); };
    const auto letters = [&](PromptKey key, int x0, int y0, int x1, int y1) { return shoulder_letters(canvas, prompts, native, width, key, x0, y0, x1, y1); };
    const auto bare = [&](std::initializer_list<BareSpot> spots, float height) { return bare_buttons(canvas, prompts, native, width, spots, height); };
    const auto fits = [&](PromptKey key) { return psp_symbol_fits(prompts, key); };
    switch (index) {
    case kGeneral:
        round(PromptKey::Triangle, {63.0f, 117.0f}, 4.7f, {63.0f, 118.0f}, 9.0f, 7.0f, 9.0f);
        round(PromptKey::Circle, {81.0f, 117.0f}, 4.7f, {81.0f, 118.0f}, 9.0f, 7.0f, 9.0f);
        round(PromptKey::Square, {99.0f, 117.0f}, 4.7f, {99.0f, 118.0f}, 9.0f, 7.0f, 9.0f);
        round(PromptKey::Cross, {117.0f, 117.0f}, 4.7f, {117.0f, 118.0f}, 9.0f, 7.0f, 9.0f);
        pill(canvas, prompts, PromptKey::Select, 3.0f, 92.0f, 34.0f, 106.0f);
        pill(canvas, prompts, PromptKey::Start, 39.0f, 92.0f, 70.0f, 106.0f);
        shoulder_key(canvas, prompts, native, width, PromptKey::L, 18.0f, 111.0f, 36.0f, 125.0f);
        shoulder_key(canvas, prompts, native, width, PromptKey::R, 36.0f, 111.0f, 54.0f, 125.0f);
        return true;
    case kBattle:
        round(PromptKey::Cross, {79.0f, 19.0f}, 12.0f, {79.0f, 19.0f}, 19.0f, 15.0f, 17.0f);
        ex_mark(canvas, prompts, native, width, halves);
        return true;
    case kLook: round(PromptKey::Triangle, {80.5f, 70.5f}, 5.7f, {80.5f, 70.5f}, 9.0f, 7.0f, 8.5f); return true;
    case kExDefense:
        canvas.clear(25.0f, 0.0f, 36.0f, 11.0f);   // (the triangle's scaled edge reaches beyond its box)
        plain(PromptKey::Cross, 14.0f, 1.0f, 24.0f, 11.0f);
        plain(PromptKey::Triangle, 25.0f, 1.0f, 35.0f, 11.0f);
        plain(PromptKey::Square, 14.0f, 12.0f, 24.0f, 22.0f);
        plain(PromptKey::Circle, 25.0f, 12.0f, 35.0f, 22.0f);
        return true;
    case kBattleMenu:
        round(PromptKey::Circle, {104.5f, 23.5f}, 5.7f, {104.5f, 23.5f}, 7.8f, 6.5f, 8.0f);
        round(PromptKey::Cross, {120.5f, 23.5f}, 5.7f, {120.5f, 23.5f}, 7.8f, 6.5f, 8.0f);
        return true;
    case kSmall:
    case kSmallOld:
        plain(PromptKey::Cross, 23.0f, 17.0f, 32.0f, 26.0f, true);
        plain(PromptKey::Triangle, 14.0f, 25.0f, 25.0f, 35.0f, true);
        plain(PromptKey::Circle, 25.0f, 25.0f, 34.0f, 34.0f, true);
        plain(PromptKey::Square, 34.0f, 25.0f, 43.0f, 34.0f, true);
        shoulder_key(canvas, prompts, native, width, PromptKey::R, 46.0f, 30.0f, 64.0f, 42.0f);
        return true;
    case kManual: manual_badge(canvas, prompts); return true;
    case kLetters: {
        const bool a = letters(PromptKey::L, 114, 54, 124, 66), b = letters(PromptKey::R, 114, 68, 125, 80);
        const bool c = letters(PromptKey::L, 116, 80, 127, 93), d = letters(PromptKey::R, 116, 93, 128, 106);
        return a || b || c || d;
    }
    case kPages: {
        const bool a = letters(PromptKey::L, 97, 28, 108, 41), b = letters(PromptKey::R, 108, 28, 118, 41);
        return a || b;
    }
    case kWarrior:
    case kBartz:
        return bare({{PromptKey::Triangle, 36.0f, 1.0f, 51.0f, 16.0f, {43.5f, 8.5f}}, {PromptKey::Circle, 36.0f, 17.0f, 51.0f, 32.0f, {43.5f, 24.5f}},
                     {PromptKey::Square, 1.0f, 28.0f, 16.0f, 43.0f, {8.5f, 35.5f}}, {PromptKey::Cross, 17.0f, 28.0f, 32.0f, 43.0f, {24.5f, 35.5f}}}, 12.4f);
    case kCecil:
    case kGolbez: {
        const float y = index == kCecil ? 48.0f : 49.0f, m = y + 7.5f;
        return bare({{PromptKey::Square, 61.0f, y, 76.0f, y + 15.0f, {68.5f, m}}, {PromptKey::Cross, 78.0f, y, 93.0f, y + 15.0f, {85.5f, m}},
                     {PromptKey::Triangle, 95.0f, y, 110.0f, y + 15.0f, {102.5f, m}}, {PromptKey::Circle, 112.0f, y, 127.0f, y + 15.0f, {119.5f, m}}}, 12.4f);
    }
    case kPrishe:
        return bare({{PromptKey::Triangle, 32.0f, 0.0f, 48.0f, 15.0f, {40.0f, 7.6f}}, {PromptKey::Square, 32.0f, 16.0f, 46.0f, 30.0f, {39.0f, 23.0f}},
                     {PromptKey::Cross, 49.0f, 0.0f, 63.0f, 14.0f, {56.0f, 7.0f}}, {PromptKey::Circle, 49.0f, 16.0f, 63.0f, 30.0f, {56.0f, 23.0f}}}, 12.0f);
    case kYuna:
        return bare({{PromptKey::Triangle, 40.0f, 0.0f, 56.0f, 16.0f, {48.0f, 8.0f}}, {PromptKey::Square, 40.0f, 16.0f, 56.0f, 32.0f, {48.0f, 24.0f}},
                     {PromptKey::Cross, 40.0f, 32.0f, 56.0f, 48.0f, {48.0f, 40.0f}}, {PromptKey::Circle, 40.0f, 48.0f, 56.0f, 64.0f, {48.0f, 56.0f}}}, 12.6f);
    case kLightning:
        return bare({{PromptKey::Circle, 75.0f, 50.0f, 89.0f, 64.0f, {82.0f, 57.0f}}, {PromptKey::Cross, 90.0f, 52.0f, 102.0f, 64.0f, {96.0f, 58.0f}}}, 10.8f);
    case kKefka: {
        const Colour gold = rgb(0xFF, 0xF7, 0xA8);
        return bare_buttons(canvas, prompts, native, width,
                            {{PromptKey::Square, 102.0f, 28.0f, 114.0f, 40.0f, {108.0f, 34.0f}}, {PromptKey::Triangle, 64.0f, 42.0f, 82.0f, 57.0f, {73.0f, 51.3f}},
                             {PromptKey::Cross, 84.0f, 42.0f, 98.0f, 57.0f, {91.0f, 50.0f}}, {PromptKey::Circle, 100.0f, 42.0f, 117.0f, 58.0f, {109.0f, 50.0f}}},
                            10.6f, &gold, rgb(0x82, 0x34, 0x2E));
    }
    case kTerra:
        if (fits(PromptKey::Circle)) return false;
        round(PromptKey::Circle, {13.5f, 13.5f}, 8.6f, {13.5f, 13.5f}, 12.5f, 9.5f, 13.5f);
        return true;
    case kZidane:
    case kGarland:
    case kCloud:
        if (fits(PromptKey::Circle)) return false;
        lying_button(canvas, prompts, native, width, PromptKey::Circle, {28.0f, 16.0f});
        lying_button(canvas, prompts, native, width, PromptKey::Circle, {28.0f, 56.0f});
        return true;
    case kEmperor: {
        const bool drawn = bare({{PromptKey::Cross, 50.0f, 1.0f, 68.0f, 19.0f, {59.0f, 10.0f}}, {PromptKey::Square, 50.0f, 20.0f, 68.0f, 38.0f, {59.0f, 29.0f}},
                                 {PromptKey::Triangle, 50.0f, 39.0f, 68.0f, 57.0f, {59.0f, 48.0f}}}, 14.0f);
        if (fits(PromptKey::Circle)) return drawn;
        const Point left{79.0f, 30.0f}, right{70.0f, 51.0f};
        bare_half(canvas, prompts, native, width, {PromptKey::Circle, 69.0f, 1.0f, 87.0f, 19.0f, {78.0f, 10.0f}}, 14.0f, halves, &left, &right);
        return true;
    }
    case kKain: {
        const BareSpot spots[] = {{PromptKey::Circle, 54.0f, 1.0f, 72.0f, 19.0f, {63.0f, 10.0f}}, {PromptKey::Square, 55.0f, 20.0f, 71.0f, 36.0f, {63.0f, 28.0f}},
                                  {PromptKey::Cross, 54.0f, 37.0f, 72.0f, 55.0f, {63.0f, 46.0f}}, {PromptKey::Triangle, 53.0f, 56.0f, 73.0f, 73.0f, {63.0f, 65.0f}}};
        if (std::all_of(std::begin(spots), std::end(spots), [&](const BareSpot &s) { return fits(s.key); })) return false;
        for (const BareSpot &s : spots) bare_half(canvas, prompts, native, width, s, 13.6f, halves);
        return true;
    }
    case kCustomize: {
        if (fits(PromptKey::Triangle) && fits(PromptKey::Circle) && fits(PromptKey::Square)) return false;
        const Colour red = rgb(0xFE, 0x78, 0x7A), dark = rgb(0x30, 0x00, 0x00);
        for (const float y : {66.0f, 77.0f})
            if (!fits(PromptKey::Triangle)) round(PromptKey::Triangle, {7.0f, y}, 5.0f, {7.0f, y}, 6.0f, 5.0f, 6.0f);
        badge(canvas, prompts, PromptKey::Circle, {17.0f, 97.0f}, 5.2f, red, dark, 12.0f, 91.5f, 27.0f, 103.0f);
        badge(canvas, prompts, PromptKey::Square, {44.0f, 97.0f}, 5.2f, red, dark, 39.0f, 91.5f, 54.0f, 103.0f);
        if (!fits(PromptKey::Circle)) {
            round(PromptKey::Circle, {62.5f, 112.5f}, 6.5f, {62.5f, 112.5f}, 7.5f, 6.0f, 7.5f);
            round(PromptKey::Circle, {91.5f, 112.5f}, 5.5f, {91.5f, 112.5f}, 6.5f, 5.5f, 6.5f);
        }
        if (!fits(PromptKey::Square)) {
            round(PromptKey::Square, {77.5f, 112.5f}, 6.5f, {77.5f, 112.5f}, 7.5f, 6.0f, 7.5f);
            round(PromptKey::Square, {104.5f, 112.5f}, 5.5f, {104.5f, 112.5f}, 6.5f, 5.5f, 6.5f);
        }
        return true;
    }
    case kCollection: {
        const Colour edge = rgb(0x40, 0x00, 0x00, 0x50);
        const bool a = shoulder_letters(canvas, prompts, native, width, PromptKey::L, 114, 54, 124, 65, edge);
        const bool b = shoulder_letters(canvas, prompts, native, width, PromptKey::R, 114, 68, 124, 79, edge);
        return a || b;
    }
    case kLabyrinth:
        if (fits(PromptKey::Square)) return false;
        if (as_key(prompts, PromptKey::Square)) key_in_box(canvas, prompts, PromptKey::Square, 79.5f, 11.0f, 95.5f, 24.0f, true);
        else round(PromptKey::Square, {87.5f, 17.5f}, 6.5f, {87.5f, 17.5f}, 0.0f, 0.0f, 0.0f);
        return true;
    case kCommand:
        if (fits(PromptKey::L) && fits(PromptKey::R)) return false;
        command_letters(canvas, prompts, native);
        return true;
    case kSummon:
        if (fits(PromptKey::R) && fits(PromptKey::Circle)) return false;
        chord(canvas, prompts, native, width, 1, 23, 17, 31);
        return true;
    default: return false;
    }
}

// The game's picture at N (2 or 4) times its size, sampled between its pixels as a linear filter does it: a drawn pixel's centre lies 1, 3, 5
// or 7 eighths (N = 2: 2 or 6) of the way from one of the game's pixels to the next, so whole numbers give the exact result.
template <std::size_t N>
void scale_up(const std::uint32_t *native, std::uint32_t width, std::uint32_t height, std::uint32_t *out) {
    static_assert(N == 2u || N == 4u);
    static constexpr int kStep[4] = {-1, N == 4u ? -1 : 0, 0, 0}, kNext[4] = {N == 4u ? 5 : 6, N == 4u ? 7 : 2, 1, 3};  // the first of the two pixels, and the second one's eighths
    const std::size_t w = width * N, line = w * 4u;
    const int last = static_cast<int>(width) - 1;
    std::vector<std::uint16_t> rows(line * 2u);  // the two rows in use, stretched sideways, in eighths
    int held[2] = {-1, -1};
    const auto stretched = [&](int y) {
        std::uint16_t *const row = rows.data() + static_cast<std::size_t>(y & 1) * line, *to = row;
        if (held[y & 1] == y) return row;
        held[y & 1] = y;
        const auto *from = reinterpret_cast<const std::uint8_t *>(native + static_cast<std::size_t>(y) * width);
        for (std::size_t x = 0; x < w; ++x) {
            const int first = static_cast<int>(x / N) + kStep[x % N], q = kNext[x % N];
            const std::uint8_t *a = from + std::max(first, 0) * 4, *b = from + std::min(first + 1, last) * 4;
            for (int c = 0; c < 4; ++c) *to++ = static_cast<std::uint16_t>(a[c] * (8 - q) + b[c] * q);
        }
        return row;
    };
    auto *to = reinterpret_cast<std::uint8_t *>(out);
    for (std::size_t y = 0; y < height * N; ++y, to += line) {
        const int first = static_cast<int>(y / N) + kStep[y % N];
        const std::uint16_t q = static_cast<std::uint16_t>(kNext[y % N]), p = static_cast<std::uint16_t>(8 - q);
        const std::uint16_t *a = stretched(std::max(first, 0)), *b = stretched(std::min(first + 1, static_cast<int>(height) - 1));
        for (std::size_t i = 0; i < line; ++i) to[i] = static_cast<std::uint8_t>((a[i] * p + b[i] * q + 32) >> 6);
    }
}

// A picture (RGBA bytes) of any size as to_w x to_h pixels: each is the mean of what it covers, at least of one pixel's width, which lies between two
// neighbours where the picture is the smaller one.
void resample(const std::uint8_t *px, int w, int h, std::uint8_t *out, int to_w, int to_h) {
    struct Reach { int first, count; std::size_t weights; };
    std::vector<float> weights;
    const auto reaches = [&](int from, int to) {
        std::vector<Reach> r;
        const float step = static_cast<float>(from) / static_cast<float>(to), width = std::max(step, 1.0f);
        for (int i = 0; i < to; ++i) {
            const float a = (static_cast<float>(i) + 0.5f) * step - 0.5f * width, b = a + width;
            const int first = static_cast<int>(std::floor(a + 1e-3f)), last = static_cast<int>(std::ceil(b - 1e-3f));
            r.push_back({first, last - first, weights.size()});
            for (int j = first; j < last; ++j) weights.push_back((std::min(static_cast<float>(j + 1), b) - std::max(static_cast<float>(j), a)) / width);
        }
        return r;
    };
    const std::vector<Reach> across = reaches(w, to_w), down = reaches(h, to_h);
    const std::size_t line = static_cast<std::size_t>(to_w) * 4u;
    std::vector<float> rows(line * 2u), sum(line);   // the two rows of the picture used last, to_w wide
    int held[2] = {-1, -1};
    const auto stretched = [&](int y) {
        float *const row = rows.data() + static_cast<std::size_t>(y & 1) * line, *to = row;
        if (held[y & 1] == y) return row;
        held[y & 1] = y;
        const std::uint8_t *const from = px + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4u;
        for (const Reach &e : across) {
            float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int j = 0; j < e.count; ++j) {
                const std::uint8_t *const v = from + std::clamp(e.first + j, 0, w - 1) * 4;
                for (int i = 0; i < 4; ++i) c[i] += static_cast<float>(v[i]) * weights[e.weights + static_cast<std::size_t>(j)];
            }
            for (float v : c) *to++ = v;
        }
        return row;
    };
    for (const Reach &e : down) {
        std::fill(sum.begin(), sum.end(), 0.5f);
        for (int j = 0; j < e.count; ++j) {
            const float *const row = stretched(std::clamp(e.first + j, 0, h - 1)), k = weights[e.weights + static_cast<std::size_t>(j)];
            for (std::size_t i = 0; i < line; ++i) sum[i] += row[i] * k;
        }
        for (float v : sum) *out++ = static_cast<std::uint8_t>(std::min(v, 255.0f));
    }
}

// --- The tutorial's slides --------------------------------------------------------------
//
// The pages of the tutorial, which the loading screens show too, are pictures of the whole screen with the buttons painted into their writing and
// into photographs of the game. These are the English ones that show any, by their numbers on the disc and their ids (psp_texpack_make_id).
constexpr std::uint32_t kSlideWidth = 480u, kSlideHeight = 272u;
constexpr std::size_t kSlideScale = 2u;   // drawn at twice the game's size, over a texture pack's picture at that one's

constexpr struct { int slide; const char *id; } kSlides[] = {
    {1, "0d21da5273f0cdae"}, {2, "a7e44e068b5c8939"}, {3, "aa1f5aba3a15e5f2"}, {5, "31d886f91d8e26e8"}, {6, "c967193c839a2fb4"}, {8, "0c1804d0a12f35e4"},
    {9, "f9141bf6a03667d4"}, {10, "330baa70fe0ae966"}, {11, "e2e008a3213b8eb2"}, {13, "36f27ff2f8f98335"}, {15, "d75dfd5124d7e8a9"}, {16, "8226f75bf1068b29"},
    {17, "ad5f25c38be87185"}, {18, "56741eb2274a560b"}, {19, "eca695bfd139773c"}, {20, "59ad0c6b9d98787f"}, {34, "acafe48b110a326c"}, {35, "52ef7d4edaf6b064"},
    {36, "959fb59ccbec7c51"}, {37, "6035f55f10464e04"}, {41, "cbf48510ca048094"}, {43, "9c23f9b538b05f26"}, {44, "f456563a113ae738"}, {48, "b42f0c378bb5ab13"},
    {50, "697960c5617b25a0"}, {56, "b8b822fd251c33c1"}, {57, "476b98accdeba37a"}, {58, "05a3535898ee3fc5"}, {59, "351dd44e643721a4"}, {60, "687cbb9ed2db0e80"},
    {61, "8063cfc103720d5c"}, {62, "66c99f01bbfbef46"}};

// A button on one, in the game's pixels: a round one by its middle and the radius of its dark face, a silver key by its middle and half its
// width and height.
struct SlideSpot {
    int slide;
    PromptKey key;
    float x, y, w, h = 0.0f;
};

namespace slides {
constexpr PromptKey X = PromptKey::Cross, O = PromptKey::Circle, Q = PromptKey::Square, T = PromptKey::Triangle, L = PromptKey::L, R = PromptKey::R;
constexpr SlideSpot kSpots[] = {
    {1, O, 181.5f, 12.5f, 8.0f}, {1, O, 107.5f, 39.5f, 6.5f}, {1, O, 143.5f, 236.5f, 8.0f},
    {2, Q, 143.5f, 12.5f, 8.0f}, {2, Q, 264.5f, 235.5f, 8.0f},
    {3, O, 203.5f, 236.5f, 8.0f}, {3, Q, 395.5f, 236.5f, 8.0f},
    {5, R, 376.0f, 40.25f, 7.0f, 5.25f}, {5, Q, 403.5f, 39.5f, 6.5f},
    {6, Q, 96.5f, 40.5f, 6.5f}, {6, Q, 316.5f, 40.5f, 6.5f}, {6, O, 348.5f, 241.5f, 8.0f},
    {8, T, 48.5f, 42.5f, 6.5f},
    {9, X, 364.5f, 228.5f, 8.0f},
    {10, O, 230.5f, 42.5f, 8.0f}, {10, O, 203.5f, 73.5f, 6.5f}, {10, O, 438.5f, 73.5f, 6.5f},
    {11, Q, 96.5f, 64.5f, 6.5f},
    {13, T, 91.5f, 46.5f, 8.0f},
    {15, O, 198.5f, 34.5f, 6.5f}, {15, O, 344.5f, 49.5f, 6.5f}, {15, X, 58.5f, 68.5f, 6.5f}, {15, Q, 395.5f, 170.5f, 6.5f}, {15, X, 416.25f, 101.0f, 6.5f}, {15, X, 142.0f, 153.0f, 7.5f},
    {16, X, 181.5f, 13.5f, 8.0f}, {16, O, 306.5f, 36.5f, 6.5f}, {16, X, 452.5f, 36.5f, 6.5f}, {16, X, 95.5f, 67.5f, 6.5f}, {16, Q, 301.5f, 143.5f, 6.5f}, {16, X, 452.5f, 143.5f, 6.5f},
    {17, R, 75.0f, 73.0f, 9.0f, 7.0f}, {17, X, 106.5f, 72.5f, 8.0f},
    {18, R, 302.0f, 39.0f, 8.0f, 6.0f},
    {19, R, 99.0f, 39.5f, 9.0f, 6.5f}, {19, Q, 132.5f, 39.5f, 8.0f},
    {20, Q, 207.5f, 235.5f, 8.0f},
    {34, R, 139.0f, 44.0f, 8.0f, 6.0f}, {34, T, 176.5f, 44.5f, 8.0f},
    {35, O, 115.5f, 59.5f, 8.0f}, {35, O, 280.0f, 92.0f, 7.5f}, {35, O, 402.0f, 118.0f, 7.5f}, {35, O, 142.5f, 116.5f, 6.5f}, {35, O, 25.25f, 103.75f, 4.25f},
    {36, T, 54.25f, 92.0f, 5.0f}, {36, O, 54.25f, 107.0f, 5.0f}, {36, Q, 54.25f, 121.75f, 5.0f}, {36, X, 54.25f, 136.5f, 5.0f}, {36, L, 129.0f, 236.5f, 9.0f, 6.5f}, {36, R, 179.0f, 236.5f, 9.0f, 6.5f},
    {37, L, 279.0f, 44.5f, 9.0f, 6.5f}, {37, R, 315.0f, 44.5f, 9.0f, 6.5f}, {37, O, 75.0f, 101.5f, 5.0f}, {37, Q, 75.0f, 115.25f, 5.0f}, {37, L, 76.0f, 128.75f, 5.5f, 4.25f},
    {41, L, 53.0f, 12.25f, 9.0f, 6.25f},
    {43, L, 71.0f, 13.25f, 9.0f, 6.25f}, {43, O, 106.5f, 13.5f, 8.0f}, {43, L, 101.0f, 44.25f, 9.0f, 6.25f}, {43, O, 137.5f, 44.5f, 8.0f},
    {44, L, 66.0f, 13.25f, 9.0f, 6.25f}, {44, Q, 99.5f, 13.5f, 8.0f}, {44, L, 99.0f, 44.25f, 9.0f, 6.25f}, {44, Q, 129.5f, 44.5f, 6.5f},
    {48, X, 210.75f, 39.25f, 8.0f}, {48, X, 100.5f, 55.5f, 8.0f}, {48, X, 128.0f, 150.5f, 7.0f},
    {50, L, 89.0f, 215.0f, 9.0f, 6.5f}, {50, O, 120.5f, 215.5f, 6.5f}, {50, L, 314.0f, 215.0f, 9.0f, 6.5f}, {50, Q, 346.5f, 215.5f, 6.5f},
    {56, L, 319.75f, 106.0f, 5.25f, 4.0f}, {56, O, 343.5f, 105.5f, 4.75f}, {56, Q, 366.5f, 105.5f, 4.75f},
    {57, O, 114.5f, 39.5f, 8.0f}, {57, O, 129.5f, 247.5f, 6.5f}, {57, T, 71.5f, 104.25f, 4.75f}, {57, O, 71.5f, 118.0f, 4.75f}, {57, Q, 71.5f, 131.75f, 4.75f}, {57, X, 71.5f, 145.5f, 4.75f},
    {58, Q, 126.5f, 37.5f, 6.5f}, {58, Q, 207.5f, 232.5f, 6.5f}, {58, T, 67.5f, 100.25f, 4.75f}, {58, O, 67.5f, 114.25f, 4.75f}, {58, Q, 67.5f, 128.0f, 4.75f}, {58, X, 67.5f, 142.0f, 4.75f},
    {59, R, 310.0f, 40.25f, 7.0f, 5.25f}, {59, Q, 346.5f, 55.5f, 8.0f}, {59, T, 40.0f, 141.5f, 4.0f}, {59, O, 40.0f, 152.5f, 4.0f}, {59, Q, 40.0f, 163.75f, 4.0f}, {59, X, 40.0f, 175.0f, 4.0f},
    {59, O, 296.25f, 188.0f, 4.5f}, {59, Q, 296.25f, 200.5f, 4.5f}, {59, L, 296.5f, 213.0f, 5.0f, 4.0f},
    {60, T, 132.5f, 42.5f, 8.0f}, {60, T, 67.5f, 115.25f, 4.75f}, {60, O, 67.75f, 129.25f, 4.75f}, {60, Q, 67.75f, 143.25f, 4.75f}, {60, X, 67.75f, 157.25f, 4.75f},
    {61, X, 100.5f, 42.5f, 8.0f}, {61, T, 67.5f, 96.25f, 4.75f}, {61, O, 67.5f, 110.25f, 4.75f}, {61, Q, 67.5f, 124.25f, 4.75f}, {61, X, 67.75f, 138.25f, 4.75f},
    {62, T, 53.5f, 103.25f, 4.75f}, {62, O, 53.5f, 117.25f, 4.75f}, {62, Q, 53.5f, 131.0f, 4.75f}, {62, X, 53.5f, 145.0f, 4.75f}};
}  // namespace slides

// The photograph of the EX Burst's mark on slide 6 (ex_mark): its middle, and its size against the sheet's.
constexpr int kSlideOfMark = 6;
constexpr Point kSlideMark{127.0f, 147.0f};
constexpr float kSlideMarkScale = 0.6f;

// How much of a pixel is the red of the rings drawn round parts of the photographs, 0 to 1.
float ring_red(Colour c) { return std::clamp((c.r - 2.6f * std::max(c.g, c.b) - 40.0f) / 90.0f, 0.0f, 1.0f); }

// A round button's dark face and the ink on it, as the game's picture has them.
void slide_colours(const std::uint32_t *native, const SlideSpot &s, Colour &ground, Colour &ink) {
    std::vector<Colour> px;
    for (int y = static_cast<int>(s.y - s.w); y <= static_cast<int>(s.y + s.w); ++y)
        for (int x = static_cast<int>(s.x - s.w); x <= static_cast<int>(s.x + s.w); ++x) {
            const float dx = static_cast<float>(x) + 0.5f - s.x, dy = static_cast<float>(y) + 0.5f - s.y;
            const Colour c = unpack(native[static_cast<std::size_t>(y) * kSlideWidth + static_cast<std::size_t>(x)]);
            if (dx * dx + dy * dy < 0.7f * s.w * s.w && ring_red(c) <= 0.0f) px.push_back(c);
        }
    ground = kDark;
    ink = kInk;
    if (px.size() < 10u) return;
    std::sort(px.begin(), px.end(), [](const Colour &a, const Colour &b) { return a.r + a.g + a.b < b.r + b.g + b.b; });
    const auto mean = [&](std::size_t from, std::size_t to) {
        Colour sum{0.0f, 0.0f, 0.0f, 255.0f};
        for (std::size_t i = from; i < to; ++i) { sum.r += px[i].r; sum.g += px[i].g; sum.b += px[i].b; }
        const float n = static_cast<float>(to - from);
        return Colour{sum.r / n, sum.g / n, sum.b / n, 255.0f};
    };
    ground = mean(0u, px.size() * 2u / 5u);
    ink = mean(px.size() * 4u / 5u, px.size());
}

// What a button of a slide stands on: the writing's empty ground, an even one, or a photograph. The box (the game's pixels) is what it covers there
// with its rim; `room`: how much wider than that a key may be on either side, on empty ground.
struct SlideGround {
    enum class Kind { Empty, Even, Photo } kind = Kind::Photo;
    int x0, y0, x1, y1;
    float room = 0.0f;
};

SlideGround slide_ground(const std::uint32_t *native, const SlideSpot &s) {
    const float h = s.h == 0.0f ? s.w : s.h;
    SlideGround g;
    g.x0 = static_cast<int>(std::floor(s.x - s.w)); g.x1 = static_cast<int>(std::ceil(s.x + s.w));
    g.y0 = static_cast<int>(std::floor(s.y - h)); g.y1 = static_cast<int>(std::ceil(s.y + h));
    const auto at = [&](int x, int y) {
        return native[static_cast<std::size_t>(std::clamp(y, 0, static_cast<int>(kSlideHeight) - 1)) * kSlideWidth + static_cast<std::size_t>(std::clamp(x, 0, static_cast<int>(kSlideWidth) - 1))];
    };
    const auto empty = [&](int x0, int y0, int x1, int y1) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                if (at(x, y) >> 24u > 8u) return false;
        return true;
    };
    const auto column = [&](int x) { return empty(x, g.y0 - 1, x + 1, g.y1 + 1); };
    const auto line = [&](int y) { return empty(g.x0 - 1, y, g.x1 + 1, y + 1); };
    int left = 0, right = 0, up = 0, down = 0, sides = 0;   // how far the rim goes: to the first empty column or row
    const auto rim = [&](int &n, const auto &is_empty) {
        while (n < 4 && !is_empty(n)) ++n;
        if (n < 4) ++sides;
        else n = 1;
    };
    rim(left, [&](int n) { return column(g.x0 - 1 - n); });
    rim(right, [&](int n) { return column(g.x1 + n); });
    rim(up, [&](int n) { return line(g.y0 - 1 - n); });
    rim(down, [&](int n) { return line(g.y1 + n); });
    if (sides >= 2) {
        g.kind = SlideGround::Kind::Empty;
        g.x0 -= left; g.x1 += right; g.y0 -= up; g.y1 += down;
        int n = 0;
        while (n < 10 && column(g.x0 - 1 - n) && column(g.x1 + n)) ++n;
        g.room = static_cast<float>(std::max(0, n - 2));   // (two stay empty)
        return g;
    }
    // Even: beyond the rim one colour on both sides.
    const auto alike = [&](int xa, int xb, int y, float most) {
        const Colour a = unpack(at(xa, y)), b = unpack(at(xb, y));
        return std::fabs(a.r - b.r) <= most && std::fabs(a.g - b.g) <= most && std::fabs(a.b - b.b) <= most;
    };
    for (int n = 1; n <= 4 && g.kind == SlideGround::Kind::Photo; ++n) {
        const int l = g.x0 - 1 - n, r = g.x1 + n;
        bool even = true;
        for (int y = g.y0 - 1; y <= g.y1 && even; ++y) even = alike(l, r, y, 40.0f) && alike(l, l - 1, y, 24.0f) && alike(r, r + 1, y, 24.0f);
        if (!even) continue;
        g.kind = SlideGround::Kind::Even;
        g.x0 = l + 1; g.x1 = r; g.y0 -= n; g.y1 += n;
    }
    return g;
}

// One button of a slide, as what presses it: a round one keeps its dark face and gets the pad's symbol; a key takes its place, or lies over it on a
// photograph.
void slide_button(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, const SlideSpot &s) {
    const KeyCap cap = cap_for(prompts, s.key);
    const bool round = s.h == 0.0f;
    if (round && !as_key(prompts, s.key)) {
        Colour ground, ink;
        slide_colours(native, s, ground, ink);
        Face f = face(prompts, s.key);
        const bool coloured = std::max({ink.r, ink.g, ink.b}) - std::min({ink.r, ink.g, ink.b}) > 70.0f;   // (the game's own colour for one that matters)
        if (cap.kind == KeyCap::Kind::Face) f.colour = coloured ? ink : shade(f.colour, std::clamp((ink.r + ink.g + ink.b) / 570.0f, 0.55f, 1.0f));
        disc(canvas, {s.x * S, s.y * S}, (s.w - 0.25f) * S, ground);
        draw_face(canvas, f, {s.x * S, s.y * S}, 0.82f * s.w * S, false);
        return;
    }
    float hw = round ? s.w + 1.0f : s.w, hh = round ? 0.87f * s.w : s.h;
    const SlideGround g = slide_ground(native, s);
    const float x0 = static_cast<float>(g.x0), y0 = static_cast<float>(g.y0), x1 = static_cast<float>(g.x1), y1 = static_cast<float>(g.y1);
    switch (g.kind) {
    case SlideGround::Kind::Empty:
        canvas.clear(x0 - 0.5f, y0 - 0.5f, x1 + 0.5f, y1 + 0.5f);   // (half a pixel more: what the scaling has spread)
        if (cap.kind == KeyCap::Kind::Word && cap.word.size() > 3u) hw = std::max(hw, std::min(s.x - x0, x1 - s.x) + g.room);
        break;
    case SlideGround::Kind::Even: canvas.patch(x0, y0, x1, y1); break;
    case SlideGround::Kind::Photo:
        if (round) hh = s.w + 0.25f;
        break;
    }
    if (!round && s.h >= 6.0f && prompts.style != input::PromptStyle::Keyboard && cap.kind == KeyCap::Kind::Word && cap.word.size() <= 3u)
        silver_key(canvas, s.x - hw, s.y - hh, s.x + hw, s.y + hh, cap.word, true);
    else
        key_in_box(canvas, prompts, s.key, s.x - hw, s.y - hh, s.x + hw, s.y + hh, true);
}

// The mark on slide 6, as ex_mark draws it.
void slide_mark(Canvas &canvas, const input::ButtonPrompts &prompts, const std::uint32_t *native, float scale) {
    if (psp_symbol_fits(prompts, PromptKey::Square) || cap_for(prompts, PromptKey::Square).kind == KeyCap::Kind::None) return;
    const Point c{kSlideMark.x * S, kSlideMark.y * S};
    if (!as_key(prompts, PromptKey::Square)) canvas.patch(kSlideMark.x - 15.0f, kSlideMark.y - 15.0f, kSlideMark.x + 15.0f, kSlideMark.y + 15.0f);
    canvas.view(c, {c.x * scale, c.y * scale}, scale * kSlideMarkScale, scale * kSlideMarkScale);
    const int x = static_cast<int>(kSlideMark.x), y = static_cast<int>(kSlideMark.y);
    mark_symbol(canvas, prompts, c, letter_colour(native, kSlideWidth, x - 12, y - 12, x + 12, y + 12));
}

} // namespace

int button_prompt_index(const char* key) {
    for (size_t i = 0; i < std::size(kTextures); i++)
        if (!std::strcmp(kTextures[i].key, key)) return static_cast<int>(i);
    return -1;
}

bool button_prompt_size(int width, int height) {
    for (const EditedTexture& t : kTextures)
        if (static_cast<int>(t.width) == width && static_cast<int>(t.height) == height) return true;
    return false;
}

bool draw_button_prompts(std::size_t index, const std::uint32_t *pixels, std::uint32_t width, std::uint32_t height,
                         const input::ButtonPrompts &prompts, std::vector<std::uint32_t> &out, std::uint32_t &out_width,
                         std::uint32_t &out_height, Halves &halves) {
    if (prompts.style == input::PromptStyle::Psp || index >= std::size(kTextures)) return false;
    if (width != kTextures[index].width || height != kTextures[index].height) return false;
    out_width = width * kScale;
    out_height = height * kScale;
    out.resize(static_cast<std::size_t>(out_width) * out_height);
    int bw = 0, bh = 0;
    const std::uint8_t *base = psp_texpack_edit_base(bw, bh);
    if (base && bw > 0 && bh > 0) {   // the texture pack's picture (RGBA bytes = r | g << 8 | b << 16 | a << 24)
        if (static_cast<std::uint32_t>(bw) == out_width && static_cast<std::uint32_t>(bh) == out_height) std::memcpy(out.data(), base, out.size() * 4);
        else resample(base, bw, bh, reinterpret_cast<std::uint8_t *>(out.data()), static_cast<int>(out_width), static_cast<int>(out_height));
        if (index == kManual) {   // START wiped off the key's face before its symbol, at the drawn size
            // the pack's START is taller and wider than the game's (rows 7..16, columns 24..55 in game pixels): each row
            // gets the average of the clean face just left of the S (columns 21..24), so the face keeps its shading
            for (std::uint32_t y = 7u * kScale; y < 16u * kScale; ++y) {
                std::uint32_t sum[4] = {0, 0, 0, 0}, n = 0;
                for (std::uint32_t x = 21u * kScale; x < 24u * kScale; ++x, ++n)
                    for (int c = 0; c < 4; ++c) sum[c] += (out[y * out_width + x] >> (8 * c)) & 0xffu;
                std::uint32_t face = 0;
                for (int c = 0; c < 4; ++c) face |= (sum[c] / n) << (8 * c);
                for (std::uint32_t x = 24u * kScale; x < 55u * kScale; ++x) out[y * out_width + x] = face;
            }
        }
    } else {
        std::vector<std::uint32_t> native(pixels, pixels + static_cast<std::size_t>(width) * height);
        if (index == kManual) fill_manual_face(native, width);
        scale_up<kScale>(native.data(), width, height, out.data());
    }
    Canvas canvas(out_width, out_height, out.data());
    return draw_sheet(index, canvas, prompts, pixels, width, halves);
}

int slide_number(const char *id) {
    for (const auto &s : kSlides)
        if (!std::strcmp(s.id, id)) return s.slide;
    return 0;
}

bool slide_size(int width, int height) { return width == static_cast<int>(kSlideWidth) && height == static_cast<int>(kSlideHeight); }

// `native`: the game's picture; `out` becomes the drawn one (RGBA bytes). False when nothing on it has to change.
bool draw_slide(int slide, const std::uint32_t *native, const input::ButtonPrompts &prompts, std::vector<std::uint8_t> &out, int &out_width, int &out_height) {
    const auto changes = [&](const SlideSpot &s) { return s.slide == slide && !psp_symbol_fits(prompts, s.key); };
    if (prompts.style == input::PromptStyle::Psp || std::none_of(std::begin(slides::kSpots), std::end(slides::kSpots), changes)) return false;
    int bw = 0, bh = 0;
    const std::uint8_t *base = psp_texpack_edit_base(bw, bh);
    // The texture pack's picture at any size from twice the game's, if it is one of the whole screen; else the game's own.
    const bool packed = base && bw >= 2 * static_cast<int>(kSlideWidth) && std::abs(bw * static_cast<int>(kSlideHeight) - bh * static_cast<int>(kSlideWidth)) <= bw;
    out_width = packed ? bw : static_cast<int>(kSlideWidth * kSlideScale);
    out_height = packed ? bh : static_cast<int>(kSlideHeight * kSlideScale);
    out.resize(static_cast<std::size_t>(out_width) * static_cast<std::size_t>(out_height) * 4u);
    auto *const pixels = reinterpret_cast<std::uint32_t *>(out.data());
    if (packed) std::memcpy(pixels, base, out.size());
    else scale_up<kSlideScale>(native, kSlideWidth, kSlideHeight, pixels);
    const float size = static_cast<float>(out_width) / static_cast<float>(kSlideWidth), view = size / S;
    Canvas canvas(static_cast<std::uint32_t>(out_width), static_cast<std::uint32_t>(out_height), pixels);
    canvas.view({0.0f, 0.0f}, {0.0f, 0.0f}, view, view);
    std::vector<std::uint32_t> before;
    for (const SlideSpot &s : slides::kSpots) {
        if (!changes(s)) continue;
        // The rings lie over the buttons: what is drawn there goes under them again.
        const int x0 = std::max(0, static_cast<int>((s.x - 20.0f) * size)), x1 = std::min(out_width, static_cast<int>((s.x + 20.0f) * size));
        const int y0 = std::max(0, static_cast<int>((s.y - 12.0f) * size)), y1 = std::min(out_height, static_cast<int>((s.y + 12.0f) * size));
        before.clear();
        for (int y = y0; y < y1; ++y) before.insert(before.end(), pixels + static_cast<std::size_t>(y) * out_width + x0, pixels + static_cast<std::size_t>(y) * out_width + x1);
        slide_button(canvas, prompts, native, s);
        const std::uint32_t *was = before.data();
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x, ++was)
                if (const float t = ring_red(unpack(*was)); t > 0.0f) {
                    std::uint32_t &p = pixels[static_cast<std::size_t>(y) * out_width + x];
                    p = pack(between(unpack(p), unpack(*was), t));
                }
    }
    if (slide == kSlideOfMark) slide_mark(canvas, prompts, native, view);
    return true;
}

} // namespace d012bp

namespace {

bool g_log = false;

bool keyed(int w, int h) { return d012bp::button_prompt_size(w, h) || d012bp::slide_size(w, h); }

int match(const std::string& key) {
    if (d012bp::button_prompt_index(key.c_str()) >= 0 || d012bp::slide_number(key.c_str())) return psp_input_prompts().style == PSP_PROMPT_PSP ? PSP_TEXEDIT_KEEP : PSP_TEXEDIT_DRAW;
    if (g_log) {   // which keys of these sizes the game loads (to find a sheet whose key differs)
        static std::vector<std::string> seen;
        if (std::find(seen.begin(), seen.end(), key) == seen.end() && seen.size() < 200) {
            seen.push_back(key);
            std::fprintf(stderr, "[PROMPTS] %s: not a prompt sheet\n", key.c_str());
        }
    }
    return PSP_TEXEDIT_NO;
}

// Finished sheets, so one that left the texture cache (or a style the player switches back to) is not drawn again: the render thread's.
struct Finished {
    std::string key;
    PspPrompts prompts;
    std::uint32_t base;   // the pack picture under it (psp_texpack_edit_base_stamp)
    d012bp::Halves halves;
    int w, h;
    std::vector<std::uint32_t> pixels;
    unsigned used;
};
std::vector<Finished> g_finished;
#ifdef __ANDROID__
constexpr std::size_t kFinishedBytes = std::size_t(6) << 20;
#else
constexpr std::size_t kFinishedBytes = std::size_t(12) << 20;
#endif

const Finished* find_finished(const std::string& key, const PspPrompts& p, std::uint32_t base, bool halves_met) {
    static unsigned clock = 0;
    for (Finished& f : g_finished)
        if (f.key == key && f.base == base && (f.halves.drawn || f.halves.met == halves_met) && !std::memcmp(&f.prompts, &p, sizeof p)) { f.used = ++clock; return &f; }
    return nullptr;
}

const Finished& keep_finished(Finished f) {
    std::size_t bytes = f.pixels.size() * 4;
    for (const Finished& o : g_finished) bytes += o.pixels.size() * 4;
    while (bytes > kFinishedBytes && !g_finished.empty()) {
        const auto oldest = std::min_element(g_finished.begin(), g_finished.end(), [](const Finished& a, const Finished& b) { return a.used < b.used; });
        bytes -= oldest->pixels.size() * 4;
        g_finished.erase(oldest);
    }
    f.used = 0;
    for (const Finished& o : g_finished) f.used = std::max(f.used, o.used);
    g_finished.push_back(std::move(f));
    return g_finished.back();
}

d012bp::input::ButtonPrompts prompts_of(const PspPrompts& p) {
    d012bp::input::ButtonPrompts bp;
    bp.style = static_cast<d012bp::input::PromptStyle>(p.style);
    for (size_t i = 0; i < PSP_BTN_COUNT; i++) { bp.at[i] = p.button[i].pos; bp.names[i] = p.button[i].name; }
    return bp;
}

void log_redrawn(const std::string& key, int w, int h, int ow, int oh, int style, std::chrono::steady_clock::time_point t0, bool kept) {
    if (g_log)
        std::fprintf(stderr, "[PROMPTS] redrew %s (%dx%d -> %dx%d) as style %d in %.2f ms%s\n", key.c_str(), w, h, ow, oh, style,
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), kept ? " (kept)" : "");
}

bool edit(const std::string& key, const uint8_t* rgba, int w, int h, std::vector<uint8_t>& out, int& ow, int& oh) {
    const auto t0 = std::chrono::steady_clock::now();
    const PspPrompts p = psp_input_prompts();
    if (d012bp::slide_size(w, h)) {   // (not kept: one is several megabytes, and is seen for a while)
        std::vector<std::uint32_t> px(static_cast<size_t>(w) * h);
        std::memcpy(px.data(), rgba, px.size() * 4);
        if (!d012bp::draw_slide(d012bp::slide_number(key.c_str()), px.data(), prompts_of(p), out, ow, oh)) return false;
        log_redrawn(key, w, h, ow, oh, p.style, t0, false);
        return true;
    }
    const int index = d012bp::button_prompt_index(key.c_str());
    if (index < 0) return false;
    const std::uint32_t base = psp_texpack_edit_base_stamp();
    const bool met = psp_texpack_edit_halves_met();
    const Finished* done = find_finished(key, p, base, met);
    const bool kept = done != nullptr;
    if (!done) {
        const d012bp::input::ButtonPrompts bp = prompts_of(p);
        std::vector<std::uint32_t> px(static_cast<size_t>(w) * h);
        std::memcpy(px.data(), rgba, px.size() * 4);   // RGBA bytes = their r | g << 8 | b << 16 | a << 24
        Finished f{key, p, base, {}, 0, 0, {}, 0};
        f.halves.met = met;
        std::uint32_t dw = 0, dh = 0;
        if (!d012bp::draw_button_prompts(static_cast<size_t>(index), px.data(), static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), bp, f.pixels, dw, dh, f.halves)) return false;
        f.w = static_cast<int>(dw);
        f.h = static_cast<int>(dh);
        done = &keep_finished(std::move(f));
    }
    out.resize(done->pixels.size() * 4);
    std::memcpy(out.data(), done->pixels.data(), out.size());
    if (done->halves.n) psp_texpack_edit_halves(done->halves.part, done->halves.n, done->halves.drawn);
    ow = done->w;
    oh = done->h;
    log_redrawn(key, w, h, ow, oh, p.style, t0, kept);
    return true;
}

}  // namespace

void dissidia_button_prompts_install() {
    const char* e = std::getenv("PSPRECOMP_NO_TEXTURE_EDITS");
    if (e && e[0] && e[0] != '0') { std::fprintf(stderr, "[PROMPTS] off: the game's own button symbols\n"); return; }
    g_log = (e = std::getenv("PSPRECOMP_PROMPTS_LOG")) && e[0] && e[0] != '0';
    psp_texpack_set_editor(keyed, match, edit);
    std::fprintf(stderr, "[PROMPTS] button symbols follow the controller (Controls > Button Prompts)\n");
}
