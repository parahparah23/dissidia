// games/dissidia/runtime/menu_layer.h — a small straight-alpha painter for ge_draw_set_game_layer: elements the runtime adds to
// the game's own screens (menu_settings.cpp), drawn with the game's text font (the sceFont host file) and its menu textures.
#pragma once
#include "psp_simd.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "psp_ge_draw.h"

namespace dissidia {

struct LayerColor { float r, g, b, a; };   // 0..255 for r, g, b; 0..1 for a

/// The outline of one letter (Unicode) of the game's bold text font, in font sizes, y up; returns how far the next one stands.
float font_outline(uint32_t letter, std::vector<std::vector<std::pair<float, float>>>* loops);

class MenuLayer {
public:
    // PSPRECOMP_MENUFPS_LOG=1: one line a second per screen.
    MenuLayer() { enlist(); }
    MenuLayer(const char* n, bool cache) : frame_cache(cache), name(n) { enlist(); }
    ~MenuLayer();
    MenuLayer(const MenuLayer&) = delete;
    MenuLayer& operator=(const MenuLayer&) = delete;
    bool frame_cache = false;
    bool incremental = true;     // may keep the unchanged start of an animated screen (off for the battle HUD: its first parts move every frame)
    int snap_cool_max = 1 << 30;  // upper bound of the pause after a dropped incremental frame (30 << drops frames): a screen with a heavy static ground sets it low
    // A static ground (a full-screen picture that every frame starts with): the first frame rasterises it, then pin_here() keeps the pixels; a later frame that
    // is not an incremental one (the first, after a dropped one, during the pause) calls use_pin(key) right after begin() and gets the ground back as a memcpy
    // instead of rasterising it again; the primitives up to the pin are still hashed (and compared with the pinned ones: a mismatch drops the frame).
    void use_pin(uint64_t key);
    void pin_here(uint64_t key);
    float min_em = 0.f;   // text() never draws smaller than this (a screen read from a couch: the menus set 6)
    const char* name = "layer";   // log label (the layer); tag() names the screen drawn this frame
    void tag(const char* t) { tag_ = t; }
    // An animated part (a hand's bob, a light sweep, a glow) drawn mid-frame would make the incremental frame redraw
    // everything after it. late() queues it with the call's layer state (opacity, zoom, shift) and publish() draws the
    // queue last, so only their boxes redraw. Non-cached / raw frames draw it at once.
    void late(std::function<void()> f);
    static bool late_old();
    // every layer published with publish() is a list of sprites, one per primitive, painted once (keyed by its
    // parameter hash) and composited by the GPU (ge_draw_set_game_layer_sprites).
    static bool sprites_on();
    // ---- parts that belong to a point of the scene (a sprite layer only: has_marks(), after begin()) ----
    // What is drawn between begin_mark() and end_mark() goes where the mark's point is in every picture shown, between the game frames too (GeLayerMark,
    // the renderer puts it there). Draw it at one fixed place of the canvas, with the point at (x, y): its sprites are then painted only once.
    bool has_marks() const { return gpu_; }
    void begin_mark(GeLayerMark m, float x, float y) { m.ox = PX(x); m.oy = PY(y); marks_.push_back(m); mark_ = int(marks_.size()) - 1; }
    void end_mark() { mark_ = -1; }
    // Everything between begin_group() and end_group() becomes one sprite: for an effect of many small parts that differ in every frame.
    void begin_group();
    void end_group();
    // The game frame this layer frame belongs to (dissidia_frame_gen): it is shown from that frame's first picture on. Not called: at once.
    void frame_gen(uint32_t gen) { gen_ = gen; }
    // A screen that writes pixels itself (blend): note() its parameters, then draw only if want_raster() (false in a hash-only pass and for the unchanged
    // leading part of an animated screen, whose pixels are already there).
    bool want_raster() { return gate(); }
    void note(uint64_t v) { hh_ = (hh_ ^ v) * 0x100000001b3ull; hh_ ^= hh_ >> 31; }
    void notef(float v) { uint32_t u; std::memcpy(&u, &v, 4); note(u); }
    // A design_w x 272 design-unit layer at `scale` pixels per unit. design_w is 480 (the PSP picture); a layer that follows the screen edges on a
    // widescreen picture sets it to ge_draw_widescreen_width() before begin(): the runtime then lays the wider canvas over the whole picture.
    int design_w = 480;
    void begin(int scale);
    void begin_raw(int scale);   // always rasterised, never cached (a caller that bakes the image itself)
    int scale() const { return s_; }
    // Horizontal gradient band: colour(x) for x in design units, rows [y0, y1) with soft vertical edges.
    template <class F> void band(float x0, float y0, float x1, float y1, F color_at);
    void line(float x0, float x1, float y, float thick, LayerColor c);
    void glow(float cx, float cy, float rad, LayerColor c);   // soft round dot
    // Coloured triangles (three points each, design units), for what moves or bends every frame: no sprite is made of them. The caller feathers its edges (alpha 0 outside).
    // shortcut: drawn in sprite mode only, nothing with PSPRECOMP_MENUGPU_OLD=1; write a rasteriser if that mode is ever shipped again.
    struct Point { float x, y; LayerColor c; };
    void mesh(const std::vector<Point>& tri);
    // Triangles made for every picture shown (GeLayerLive), one per frame, under the marks. Only with has_marks().
    void live(GeLayerLive f) { live_ = std::move(f); }
    // RGBA8 image (straight alpha, w x h), source rect (sx, sy, sw, sh) drawn to (x, y, w, h) design units.
    void image(const uint32_t* px, int iw, int ih, int sx, int sy, int sw, int sh, float x, float y, float w, float h, float alpha);
    // Text in the game's font (bold or regular), em size in design units, left x and baseline y; returns the advance width.
    float text(const std::string& s, bool bold, float em, float x, float baseline, LayerColor c, bool measure_only = false);
    // Serif small capitals (Crimson Text SemiBold, shipped with the runtime): capitals at `em`, lower case as capitals at
    // `small` x em, `track` extra units between letters; the title screen's lettering.
    float serif_caps(const std::string& s, float em, float small, float track, float x, float baseline, LayerColor c, bool measure_only = false);
    // A word in the look of the title's "012" (Cinzel capitals: dark metal with a light band, a gold rim, a soft white edge), centred on cx. `shown` 0..1: a soft edge that
    // wipes it in from the left. gleam 0..1: not the word but a slanted light on its letters, that far across. Returns its width.
    float logo_word(const std::string& s, float em, float track, float cx, float baseline, float shown, float gleam = -1.f, bool light = false);
    // Part of the game's own picture drawn again under the layer (ge_draw_set_game_layer_copies), PSP units.
    void copy(float sx0, float sy0, float sx1, float sy1, float dx0, float dy0, float dx1, float dy1) { if (cache_on_) { note(6); notef(sx0); notef(sy0); notef(sx1); notef(sy1); notef(dx0); notef(dy0); notef(dx1); notef(dy1); } copies_.push_back({sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1}); }
    // publish() in two steps, for a screen that caches its finished image: bake() converts, publish_baked() hands it over (no copies).
    std::shared_ptr<const std::vector<uint32_t>> bake() const;
    int width() const { return w_; }
    int height() const { return h_; }
    static void publish_baked(const std::vector<uint32_t>& img, int w, int h);
    void publish();   // hand the image to the runtime (ge_draw_set_game_layer)
    void clear();     // remove it
    void skip() { leave(); }   // ends a frame that shows nothing (begin() without publish()), so that trim() may look at the layer
    // What a screen holds between its frames (sprites, and in the raster and raw modes whole images) is kept while it is shown and for some seconds
    // after. release(): it goes now (the painting thread, not inside a frame). trim(): once per frame, one thread; takes it from every layer
    // that was not published for a while, a few sprites a call, and gives the painting canvases back when nothing was painted.
    void release();
    static void trim(int keep_ms = 10000);

    void blend(int x, int y, float r, float g, float b, float a);   // pixel space, straight alpha "over" (a cached screen's own loops: note() their parameters, skip them when dry())
    float serif_slant = 0.f;   // serif_caps: italic (units to the right per unit up); set it back to 0
    float opacity = 1.f;   // multiplies every element drawn from now on (a faded group: the overhead mini panels)
    // Zoom about a design-unit point: everything drawn from now on is scaled by k around (ox, oy). Measured widths stay
    // in unzoomed design units, so a layout written for k = 1 shrinks as a whole. set_zoom(1, 0, 0) turns it off.
    void set_zoom(float k, float ox, float oy) { zk_ = k > 0.f ? k : 1.f; zx_ = ox; zy_ = oy; }
    // Shift everything drawn from now on right by d design units (a 480 wide layout centred on a wider canvas); set_shift(0) turns it off.
    void set_shift(float d) { sx_ = d; }
    // a part that follows something on the screen (an overhead bar above a fighter) is drawn relative to its anchor (x,
    // y): anchor() returns the shift in design units (*dx, *dy = x, y) the caller takes off its coordinates; the layer
    // places the part at (x, y) rounded to whole pixels, which is not in the sprite keys, so the part found again after
    // a move is the same GPU texture (it was a new one every pixel the fighter moved).
    bool anchor(float x, float y, float margin, float* dx, float* dy, float margin_y = -1.f);   // margin: the part's reach from its anchor (margin_y: up and down, when it is less)
    // The parts drawn until anchor_end() move by (dx, dy) design units, rounded to whole pixels, without new sprites (a shake); calls add up. False: not in sprite mode, the caller moves them itself.
    bool nudge(float dx, float dy) {
        if (!gpu_) return false;
        mvx_ += int(std::lround(dx * float(s_))); mvy_ += int(std::lround(dy * float(s_))); mvx_d_ = float(mvx_) / float(s_); mvy_d_ = float(mvy_) / float(s_); return true; }
    // prime(true): what is drawn is painted into its sprite and not shown, so that a part which slides in from outside the canvas is painted whole (at its
    // place of rest, moved by a pixel: a moved part has a key of its own) and its cost lies before the moment it is seen.
    void prime(bool on) { if (gpu_) spr_flush(); prime_ = on; }
    void anchor_end() { mvx_d_ = mvy_d_ = 0.f; mvx_ = mvy_ = 0; }
    float PX(float x) const { return (zx_ + (x - zx_) * zk_ + sx_ + mvx_d_) * float(s_); }   // design unit -> pixel
    float PY(float y) const { return (zy_ + (y - zy_) * zk_ + mvy_d_) * float(s_); }
    float IX(float p) const { return zx_ + (p / float(s_) - sx_ - mvx_d_ - zx_) / zk_; }     // pixel -> design unit
    float IY(float p) const { return zy_ + (p / float(s_) - mvy_d_ - zy_) / zk_; }
    float S() const { return float(s_) * zk_; }                              // pixels per design unit
private:
    void note_state() { notef(opacity); notef(zk_); notef(zx_); notef(zy_); notef(sx_); }
    // blend with the opacity already applied, inside the canvas, the bounding boxes already widened
    void put_nb(int x, int y, float r, float g, float b, float a) {
        if (a > 1.f) a = 1.f;
        float* p = &pix_[(size_t(y) * size_t(w_) + size_t(x)) * 4];
        if (p[3] <= 0.f || a >= 1.f) { p[0] = r; p[1] = g; p[2] = b; p[3] = a; return; }
        const float da = p[3] * (1.f - a), oa = a + da, inv = 1.f / oa;
        p[0] = (r * a + p[0] * da) * inv; p[1] = (g * a + p[1] * da) * inv; p[2] = (b * a + p[2] * da) * inv; p[3] = oa;
    }
    bool gate();                       // after a primitive's parameters are hashed: true = rasterise it
    void take_snapshot(size_t k);
    void restore_rows(const int bb[4]);
    void put(int x, int y, float r, float g, float b, float a);   // blend() without the dry check
    struct Spr { int x = 0, y = 0, w = 0, h = 0; uint64_t used = 0; bool again = false; };   // w 0: the primitive drew nothing; again: used in more than one frame
    bool gpu_gate();      // gate() in sprite mode: the previous primitive's pixels become its sprite; true = paint this one into the (clear) canvas
    void spr_flush();
    void spr_use(uint64_t k, Spr& s);
    void spr_publish();
    void spr_sweep();
    bool canvas_take();
    void canvas_drop();   // the pending primitive is given up: its pixels go
    size_t spr_drop(size_t most);   // drops up to that many sprites; returns how many are left
    bool gpu_ = false, spr_pend_ = false, prime_ = false;
    float mvx_d_ = 0.f, mvy_d_ = 0.f; int mvx_ = 0, mvy_ = 0, spr_mvx_ = 0, spr_mvy_ = 0;   // anchor(): the shift (design units / whole pixels); the pending sprite's
    struct SprCanvas* cv_ = nullptr;   // sprite mode: the shared canvas while a primitive of this layer is in it
    float* pix_ = nullptr;             // where the primitives paint: cv_'s pixels, or px_ in the raster and raw modes
    void enlist();
    void enter();   // a frame begins (waits while trim() is at this layer)
    void leave() { st_.store(0, std::memory_order_release); }
    void free_buffers();
    std::atomic<int> st_{0};              // 0 between frames, 1 in a frame, 2 trim() is at work
    std::atomic<int64_t> shown_ms_{0};    // the last publish
    std::atomic<bool> holds_{false};      // there is something to free
    uint32_t no_ = 0;                     // the layer's number, part of its sprites' ids
    uint64_t spr_k_ = 0, spr_seed_ = 0, frame_k_ = 0, spr_frame_ = 0, spr_pub_ = 0, spr_pub_serial_ = 0;
    int spr_new_ = 0; double spr_new_px_ = 0;
    uint64_t spr_tot_new_ = 0, spr_tot_px_ = 0; uint32_t spr_tot_frames_ = 0; std::unordered_map<uint64_t, uint32_t> spr_boxes_;   // [MENUSPR]: sprites made in the last 600 published frames
    std::unordered_map<uint64_t, Spr> sprites_;
    std::vector<GeLayerQuad> quads_; std::vector<GeLayerVertex> mesh_; GeLayerLive live_; bool pub_live_ = false;
    std::vector<GeLayerMark> marks_, pub_marks_;   // this frame's, and the last ones published
    int mark_ = -1, spr_mark_ = -1;                // the mark being drawn for (-1: none), and the pending primitive's
    bool group_ = false;
    uint32_t gen_ = 0;
    void convert(int x0, int y0, int x1, int y1) const;           // px_ -> out_ for the rectangle
    void row_done(int y, int lo, int hi) {   // a row's pixels lo..hi were written by put_nb: the spans and boxes once for the row
        rs_hit(y, lo, hi);
        if (lo < px_bb_[0]) px_bb_[0] = lo; if (hi > px_bb_[2]) px_bb_[2] = hi; if (y < px_bb_[1]) px_bb_[1] = y; if (y > px_bb_[3]) px_bb_[3] = y;
        if (lo < sb_[0]) sb_[0] = lo; if (hi > sb_[2]) sb_[2] = hi; if (y < sb_[1]) sb_[1] = y; if (y > sb_[3]) sb_[3] = y;
    }
    void clear_px();
    // Row spans for clear and convert on whole (not incremental) frames: the x range written since clear_px() (rs_*)
    // and the one the last converted image holds (ors_*), per row and column zone (kGeLayerZones strips of
    // ge_layer_zone_w(w_) pixels), index y * kGeLayerZones + z. Other cases use the bounding boxes.
    void rs_hit1(int y, int x) { const int i = y * kGeLayerZones + zone_of_[size_t(x)]; if (x < rs_x0_[i]) rs_x0_[i] = x; if (x > rs_x1_[i]) rs_x1_[i] = x; }
    void rs_hit(int y, int x0, int x1) {
        if (gpu_) return;   // (a sprite has its box)
        const int zw = zw_; int z = zone_of_[size_t(x0)];
        for (int zl = zone_of_[size_t(x1)]; z <= zl; z++) {
            const int lo = std::max(x0, z * zw), hi = std::min(x1, z * zw + zw - 1), i = y * kGeLayerZones + z;
            if (lo < rs_x0_[i]) rs_x0_[i] = lo; if (hi > rs_x1_[i]) rs_x1_[i] = hi;
        }
    }
    bool convert_dirty();   // px_ -> out_ for what changed; true = by rows (row_mask_ says which rows can differ from the previous out_)
    std::vector<int> rs_x0_, rs_x1_, ors_x0_, ors_x1_;
    std::vector<uint16_t> row_mask_;   // per row: the strips that can differ from the previous out_ (0 = none)
    int zw_ = 1;                       // strip width (ge_layer_zone_w(w_))
    std::vector<uint8_t> zone_of_;     // x -> strip
    bool ors_ok_ = false;   // ors_* describe out_ exactly
    struct Cached { std::shared_ptr<const std::vector<uint32_t>> img; int w = 0, h = 0; std::vector<GeLayerCopy> copies; uint64_t used = 0; };
    // Incremental frames: once a screen animates, px_ is kept at the state after its first snap_n_ primitives (snap_, the part that did not change in the
    // last two frames); the next frame skips those primitives (checked by their running hash) and draws only the rest.
    bool inc_ = false, snap_ok_ = false, aborted_ = false, fd_done_ = false, inframe_ = false;
    int streak_ = 0, snap_cool_ = 0, drops_ = 0, abort_k_ = -1, inc_ok_ = 0; const char* last_tag_ = nullptr; size_t snap_n_ = 0; double last_area_ = 0.0;
    std::vector<uint64_t> cum_, last_cum_, snap_cum_;
    std::vector<float> snap_;
    // the pinned ground
    bool pin_ok_ = false; uint64_t pin_key_ = 0; size_t pin_n_ = 0; int pin_bb_[4] = {0, 0, -1, -1}, pin_scale_ = 0; size_t pin_skip_ = 0;
    std::vector<float> pin_px_; std::vector<uint64_t> pin_cum_; std::vector<int> pin_x0_, pin_x1_;
    int sb_[4] = {0, 0, -1, -1};      // bounding box of what was written since the snapshot
    bool cache_on_ = false, dry_ = false, hot_ = true, out_ok_ = false, px_ok_ = false;
    uint64_t hh_ = 0, pub_key_ = 0, wet_key_ = 0, pub_serial_ = 0, tick_ = 0;
    const char* tag_ = nullptr;
    std::chrono::steady_clock::time_point t_begin_{};
    int px_bb_[4] = {0, 0, -1, -1}, out_bb_[4] = {0, 0, -1, -1};   // x0, y0, x1, y1 (inclusive) of what px_ / out_ hold
    mutable std::vector<uint32_t> out_;
    std::map<uint64_t, Cached> cache_;
    std::map<uint64_t, int> seen_;   // states rasterised before: the second sight is cached even when not twice in a row
    std::shared_ptr<const std::vector<uint32_t>> pub_img_;
    int s_ = 2, w_ = 0, h_ = 0;
    float zk_ = 1.f, zx_ = 0.f, zy_ = 0.f, sx_ = 0.f;
    std::vector<float> px_;   // r, g, b (0..255, not premultiplied), a (0..1); empty in sprite mode
    std::vector<GeLayerCopy> copies_;
    struct Late { std::function<void()> f; float op, zk, zx, zy, sx; int mark; };
    std::vector<Late> late_;
    void run_late();
};

inline const bool g_simd_rows = psp_simd::level() > 0;   // PSPRECOMP_SIMD=0: the scalar per-pixel loops

template <class F> void MenuLayer::band(float x0, float y0, float x1, float y1, F color_at) {
    bool flat = false; LayerColor c0{0, 0, 0, 0};
    if (cache_on_) {   // the frame cache's hash: the rectangle, the layer state, the colour at a 9 x 9 grid
        note(1); notef(x0); notef(y0); notef(x1); notef(y1); note_state();
        flat = true;
        for (int j = 0; j < 9; j++) for (int i = 0; i < 9; i++) {
            const LayerColor c = color_at(x0 + (x1 - x0) * float(i) * 0.125f, y0 + (y1 - y0) * float(j) * 0.125f);
            notef(c.r); notef(c.g); notef(c.b); notef(c.a);
            if (i == 0 && j == 0) c0 = c; else if (c.r != c0.r || c.g != c0.g || c.b != c0.b || c.a != c0.a) flat = false;
        }
        if (!gate()) return;
    }
    const float px0 = PX(x0), px1 = PX(x1), py0 = PY(y0), py1 = PY(y1);
    const int ix0 = std::max(0, int(px0)), ix1 = std::min(w_, int(px1 + 0.999f));
    const int iy0 = std::max(0, int(py0)), iy1 = std::min(h_, int(py1 + 0.999f));
    if (flat && zk_ == 1.f && ix1 > ix0 && iy1 > iy0) {   // one colour all over (a dim, a base): no per-pixel colour, one bounding box update
        const float ca = c0.a * opacity;
        if (ca > 0.f) {
            px_bb_[0] = std::min(px_bb_[0], ix0); px_bb_[1] = std::min(px_bb_[1], iy0); px_bb_[2] = std::max(px_bb_[2], ix1 - 1); px_bb_[3] = std::max(px_bb_[3], iy1 - 1);
            sb_[0] = std::min(sb_[0], ix0); sb_[1] = std::min(sb_[1], iy0); sb_[2] = std::max(sb_[2], ix1 - 1); sb_[3] = std::max(sb_[3], iy1 - 1);
            for (int y = iy0; y < iy1; ++y) {
                const float top = std::min(1.f, std::max(0.f, (y + 1) - py0)), bot = std::min(1.f, std::max(0.f, py1 - y));
                const float a = ca * std::min(top, bot);
                if (a <= 0.f) continue;
                rs_hit(y, ix0, ix1 - 1);
                if (!g_simd_rows) { for (int x = ix0; x < ix1; ++x) put_nb(x, y, c0.r, c0.g, c0.b, a); continue; }
                // the same blend, four pixels at a time (psp_simd::blend_row: a = ca * cov * 1, so a is exactly the value above)
                float pr[64], pg[64], pb[64], pa[64];
                for (int k = 0; k < 64; k++) { pr[k] = c0.r; pg[k] = c0.g; pb[k] = c0.b; pa[k] = ca; }
                const float cov = std::min(top, bot);
                for (int x = ix0; x < ix1; x += 64) {
                    int f, l;
                    psp_simd::blend_row(&pix_[(size_t(y) * size_t(w_) + size_t(x)) * 4], pr, pg, pb, pa, std::min(64, ix1 - x), cov, 1.f, &f, &l);
                }
            }
        }
        return;
    }
    for (int y = iy0; y < iy1; ++y) {
        const float top = std::min(1.f, std::max(0.f, (y + 1) - py0)), bot = std::min(1.f, std::max(0.f, py1 - y));
        const float cov = std::min(top, bot);
        int lo = ix1, hi = -1;
        if (g_simd_rows && ix1 - ix0 >= 4) {   // colours first (the callback order is unchanged), then one vector blend over the row
            const size_t n = size_t(ix1 - ix0);
            static thread_local std::vector<float> pl;
            if (pl.size() < n * 4) pl.resize(n * 4);
            float *pr = pl.data(), *pg = pr + n, *pb = pg + n, *pa = pb + n;
            for (int x = ix0; x < ix1; ++x) {
                const LayerColor c = color_at(IX(x + 0.5f), IY(y + 0.5f));
                const size_t i = size_t(x - ix0); pr[i] = c.r; pg[i] = c.g; pb[i] = c.b; pa[i] = c.a;
            }
            int f, l;
            psp_simd::blend_row(&pix_[(size_t(y) * size_t(w_) + size_t(ix0)) * 4], pr, pg, pb, pa, int(n), cov, opacity, &f, &l);
            if (f >= 0) { lo = ix0 + f; hi = ix0 + l; }
        } else
        for (int x = ix0; x < ix1; ++x) {
            const LayerColor c = color_at(IX(x + 0.5f), IY(y + 0.5f));
            float a = c.a * cov; a *= opacity;   // (as put() does)
            if (a <= 0.f) continue;
            put_nb(x, y, c.r, c.g, c.b, a);
            if (x < lo) lo = x; hi = x;
        }
        if (hi >= 0) row_done(y, lo, hi);
    }
}

}  // namespace dissidia
