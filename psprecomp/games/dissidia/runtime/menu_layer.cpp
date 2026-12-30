#include <algorithm>
#include "psp_env_hot.h"
// games/dissidia/runtime/menu_layer.cpp — see menu_layer.h.
#include "menu_layer.h"
#include "psp_simd.h"
#include "psp_ge_draw.h"
#include "psp_mem_report.h"
#include "psp_platform.h"
#include "psp_spike.h"
#include "hle/psp_hle_font.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_MULTIPLE_MASTERS_H
#include <tuple>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>
#include <mutex>
#include <system_error>
#include <thread>

extern const unsigned char psp_ui_font_bodyb[];   // runtime/assets/embed_fonts.cmake (Crimson Text SemiBold)
extern const unsigned long psp_ui_font_bodyb_len;
extern const unsigned char psp_ui_font_cinzel[];
extern const unsigned long psp_ui_font_cinzel_len;
extern const unsigned char psp_sans_regular[], psp_sans_bold[];   // Noto Sans: the game text's face where the host has none
extern const unsigned long psp_sans_regular_len, psp_sans_bold_len;

namespace dissidia {

namespace {

struct Faces {
    FT_Library lib = nullptr;
    FT_Face reg = nullptr, bold = nullptr, serif = nullptr, roman = nullptr;
    std::vector<uint8_t> reg_bytes, bold_bytes;
};
bool read_file(const std::string& p, std::vector<uint8_t>* out) {
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out->resize(n > 0 ? size_t(n) : 0);
    const bool ok = n > 0 && std::fread(out->data(), 1, out->size(), f) == out->size();
    std::fclose(f);
    return ok;
}
// The game's text is drawn by sceFont from these host files (psp_hle_font): the same faces make an added label match.
Faces& faces() {
    static Faces f;
    static std::once_flag once;
    std::call_once(once, [] {
        if (FT_Init_FreeType(&f.lib)) { f.lib = nullptr; return; }
        FT_New_Memory_Face(f.lib, psp_ui_font_bodyb, FT_Long(psp_ui_font_bodyb_len), 0, &f.serif);
        if (FT_New_Memory_Face(f.lib, psp_ui_font_cinzel, FT_Long(psp_ui_font_cinzel_len), 0, &f.roman) == 0) { FT_Fixed w = 700 << 16; FT_Set_Var_Design_Coordinates(f.roman, 1, &w); }   // bold (no variable fonts in this FreeType: regular)
        // The same faces sceFont uses (psp_hle_font.cpp ft_init): the embedded Noto Sans on Android / Windows and wherever the host
        // has no font, the host file elsewhere; PSPRECOMP_FONT (a file) wins, PSPRECOMP_FONT=embedded forces Noto.
        std::string reg, bold;
        const char* fenv = ENV_HOT("PSPRECOMP_FONT");
        bool embedded = fenv && !std::strcmp(fenv, "embedded");
#if defined(__ANDROID__) || defined(_WIN32)
        if (!(fenv && *fenv)) embedded = true;
#endif
        if (!embedded && !psp_font_host_files(&reg, &bold)) embedded = true;
        if (embedded) reg.clear(), bold.clear();
        if (!reg.empty() && read_file(reg, &f.reg_bytes)) FT_New_Memory_Face(f.lib, f.reg_bytes.data(), FT_Long(f.reg_bytes.size()), 0, &f.reg);
        if (!bold.empty() && read_file(bold, &f.bold_bytes)) FT_New_Memory_Face(f.lib, f.bold_bytes.data(), FT_Long(f.bold_bytes.size()), 0, &f.bold);
        if (!f.reg) FT_New_Memory_Face(f.lib, psp_sans_regular, FT_Long(psp_sans_regular_len), 0, &f.reg);
        if (!f.bold) FT_New_Memory_Face(f.lib, psp_sans_bold, FT_Long(psp_sans_bold_len), 0, &f.bold);
        if (!f.bold) f.bold = f.reg;
    });
    return f;
}

}  // namespace

namespace {
const bool g_old = ENV_HOT("PSPRECOMP_MENUFPS_OLD") != nullptr;   // every frame rasterised and uploaded in full, as before
const bool g_verify = ENV_HOT("PSPRECOMP_MENUFPS_VERIFY") != nullptr;   // test aid: always rasterise, report a frame whose hash matched the last one but whose pixels did not
const bool g_log = ENV_HOT("PSPRECOMP_MENUFPS_LOG") != nullptr;
const bool g_inc_off = ENV_HOT("PSPRECOMP_MENUFPS_INC_OFF") != nullptr;   // no incremental frames (an animated screen is rasterised whole)
void stat_flush(std::chrono::steady_clock::time_point now);
struct FpsStat { int calls = 0, wet = 0, same = 0, cached = 0, inc = 0; double ms = 0, mx = 0, wet_ms = 0, wet_mx = 0, prims = 0, skipped = 0, area = 0, pub = 0; };
std::map<std::string, FpsStat> g_stats;
std::chrono::steady_clock::time_point g_stat_t{};
void stat_note(const std::string& key, double ms, int kind, int prims = 0, int skipped = 0, double area = 0, double pub = 0) {   // kind 0 rasterised, 1 unchanged, 2 from the cache
    const auto now = std::chrono::steady_clock::now();
    if (g_stat_t.time_since_epoch().count() == 0) g_stat_t = now;
    FpsStat& st = g_stats[key];
    st.calls++; st.ms += ms; st.mx = std::max(st.mx, ms);
    st.pub += pub;
    if (kind == 0) { st.prims += prims; st.skipped += skipped; st.area += area; if (skipped) st.inc++; st.wet++; st.wet_ms += ms; st.wet_mx = std::max(st.wet_mx, ms); } else if (kind == 1) st.same++; else st.cached++;
    stat_flush(now);
}
void stat_flush(std::chrono::steady_clock::time_point now) {
    const double dt = std::chrono::duration<double>(now - g_stat_t).count();
    if (dt < 1.0) return;
    for (auto& kv : g_stats) {
        const FpsStat& s = kv.second; if (!s.calls) continue;
        std::fprintf(stderr, "[MENUFPS] %-22s ticks/s %5.1f  raster %3d (avg %.2f max %.2f ms)  unchanged %3d  cached %3d  layer cost avg %.2f max %.2f ms%s\n", kv.first.c_str(), s.calls / dt, s.wet,
                     s.wet ? s.wet_ms / s.wet : 0.0, s.wet_mx, s.same, s.cached, s.ms / s.calls, s.mx,
                     s.wet ? (std::string("  [prims ") + std::to_string(int(s.prims / s.wet)) + ", skipped " + std::to_string(int(s.skipped / s.wet)) + ", drawn area " + std::to_string(int(s.area * 100 / s.wet)) + "%, publish " + std::to_string(int(s.pub * 100 / s.calls) / 100.0).substr(0, 4) + " ms]").c_str() : "");
    }
    g_stats.clear(); g_stat_t = now;
}
}  // namespace

// ---- memory ----
// The canvas a sprite is painted in: r, g, b, a floats, as large as the largest layer. It holds one primitive, from gpu_gate() to spr_flush(), and is
// all zero otherwise, so all layers and threads share them: there are as many as primitives painted at the same moment (the game thread's, the HUD
// worker's). The memory comes as zero pages, only the parts painted in cost any.
struct SprCanvas { float* px = nullptr; size_t bytes = 0; bool busy = false; int64_t used_ms = 0; };
namespace {
struct Shared {   // (never destroyed: the layers are static objects)
    std::mutex mu; std::vector<SprCanvas*> canvases;
    std::mutex layers_mu; std::vector<MenuLayer*> layers; uint32_t numbers = 0;
};
Shared& shared() { static Shared* s = new Shared; return *s; }
int64_t mono_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void canvas_free(float* px, size_t bytes) {   // on a thread of its own: a full canvas takes the system some milliseconds
    if (!px) return;
    static std::atomic<int64_t>& held = psp_mem::owner("menu canvas"); held -= int64_t(bytes);
    try { std::thread([px, bytes] { psp_plat::free_pages(px, bytes); }).detach(); } catch (const std::system_error&) { psp_plat::free_pages(px, bytes); }
}
const bool g_canvas_verify = std::getenv("PSPRECOMP_MENUGPU_VERIFY") != nullptr;   // test aid: a canvas that is not empty when it is taken is reported
}  // namespace

void MenuLayer::enlist() { Shared& s = shared(); std::lock_guard<std::mutex> lk(s.layers_mu); s.layers.push_back(this); no_ = ++s.numbers; }
MenuLayer::~MenuLayer() {   // (its sprites stay with the renderer: a layer that ends before the process does calls release() first)
    canvas_drop();
    Shared& s = shared(); std::lock_guard<std::mutex> lk(s.layers_mu);
    s.layers.erase(std::remove(s.layers.begin(), s.layers.end(), this), s.layers.end());
}
void MenuLayer::enter() {
    int v = st_.load(std::memory_order_relaxed);
    for (;;) {
        if (v == 2) { std::this_thread::yield(); v = st_.load(std::memory_order_relaxed); }
        else if (st_.compare_exchange_weak(v, 1, std::memory_order_acquire, std::memory_order_relaxed)) return;
    }
}
bool MenuLayer::canvas_take() {   // for the primitive about to be painted; false: no memory
    const size_t need = size_t(w_) * size_t(h_) * 16;
    Shared& s = shared(); std::lock_guard<std::mutex> lk(s.mu);
    SprCanvas* c = nullptr;
    for (SprCanvas* q : s.canvases) if (!q->busy && (!c || q->bytes > c->bytes)) c = q;
    if (!c) { c = new SprCanvas; s.canvases.push_back(c); }
    if (c->bytes < need) {
        canvas_free(c->px, c->bytes);
        c->px = static_cast<float*>(psp_plat::alloc_zeroed(need)); c->bytes = c->px ? need : 0;
        if (!c->px) return false;
        psp_mem::owner("menu canvas") += int64_t(need);
    } else if (g_canvas_verify) {
        size_t n = 0; for (size_t i = 0; i < c->bytes / 4; i++) if (c->px[i] != 0.f) { n++; c->px[i] = 0.f; }
        if (n) std::fprintf(stderr, "[MENUGPU] VERIFY %s: the canvas was not empty (%zu values)\n", name, n);
    }
    c->busy = true; cv_ = c; pix_ = c->px;
    return true;
}
static void canvas_back(SprCanvas* c) { const int64_t t = mono_ms(); std::lock_guard<std::mutex> lk(shared().mu); c->busy = false; c->used_ms = t; }
void MenuLayer::canvas_drop() {
    if (!spr_pend_) return;
    spr_pend_ = false;
    for (int y = px_bb_[1]; y <= px_bb_[3]; y++) if (px_bb_[2] >= px_bb_[0]) std::memset(&pix_[(size_t(y) * size_t(w_) + size_t(px_bb_[0])) * 4], 0, size_t(px_bb_[2] - px_bb_[0] + 1) * 16);
    canvas_back(cv_); cv_ = nullptr; pix_ = nullptr;
}
size_t MenuLayer::spr_drop(size_t most) {
    size_t cost = 0;   // (in sprites; a large one counts as more: the graphics card's memory for it goes too)
    for (auto it = sprites_.begin(); it != sprites_.end() && cost < most; it = sprites_.erase(it)) {
        if (it->second.w <= 0) continue;
        ge_draw_layer_sprite_drop(it->first); cost += 1 + size_t(it->second.w) * size_t(it->second.h) / 65536;
    }
    if (sprites_.empty()) { std::unordered_map<uint64_t, Spr>().swap(sprites_); spr_pub_ = 0; }
    return sprites_.size();
}
void MenuLayer::free_buffers() {
    const auto gone = [](auto& v) { std::decay_t<decltype(v)>().swap(v); };
    gone(px_); gone(out_); gone(snap_); gone(pin_px_); gone(rs_x0_); gone(rs_x1_); gone(ors_x0_); gone(ors_x1_); gone(row_mask_); gone(zone_of_); gone(pin_x0_); gone(pin_x1_);
    cache_.clear(); seen_.clear(); pub_img_.reset(); if (!cv_) pix_ = nullptr;
    px_ok_ = out_ok_ = snap_ok_ = pin_ok_ = inc_ = ors_ok_ = false; pub_key_ = wet_key_ = 0; hot_ = true; streak_ = 0;
}
void MenuLayer::release() { canvas_drop(); free_buffers(); spr_drop(~size_t(0)); holds_ = false; leave(); }
void MenuLayer::trim(int keep_ms) {
    const int64_t now = mono_ms(); Shared& s = shared();
    {
        std::unique_lock<std::mutex> lk(s.mu, std::try_to_lock);
        if (lk) for (SprCanvas* c : s.canvases) if (c->px && !c->busy && now - c->used_ms > keep_ms) { canvas_free(c->px, c->bytes); c->px = nullptr; c->bytes = 0; }
    }
    std::unique_lock<std::mutex> lk(s.layers_mu, std::try_to_lock);
    if (lk) for (MenuLayer* l : s.layers) {
        if (!l->holds_.load(std::memory_order_relaxed) || now - l->shown_ms_.load(std::memory_order_relaxed) <= keep_ms) continue;
        int idle = 0; if (!l->st_.compare_exchange_strong(idle, 2, std::memory_order_acquire)) continue;
        if (now - l->shown_ms_.load(std::memory_order_relaxed) > keep_ms) {   // (published just now otherwise)
            l->free_buffers();
            if (!l->spr_drop(8)) l->holds_.store(false, std::memory_order_relaxed);
        }
        l->st_.store(0, std::memory_order_release);
    }
}

void MenuLayer::clear_px() {   // only what the last frame wrote
    const size_t need = size_t(w_) * size_t(h_) * 4;
    if (g_old || !px_ok_ || px_.size() != need) {
        px_.assign(need, 0.f); out_.assign(size_t(w_) * size_t(h_), 0u); out_bb_[0] = out_bb_[1] = 0; out_bb_[2] = out_bb_[3] = -1; px_ok_ = true; snap_ok_ = false;
        zw_ = ge_layer_zone_w(w_); zone_of_.resize(size_t(w_)); for (int x = 0; x < w_; x++) zone_of_[size_t(x)] = uint8_t(x / zw_);
        rs_x0_.assign(size_t(h_) * kGeLayerZones, w_); rs_x1_.assign(size_t(h_) * kGeLayerZones, -1); ors_x0_.assign(size_t(h_) * kGeLayerZones, w_); ors_x1_.assign(size_t(h_) * kGeLayerZones, -1); ors_ok_ = !g_old; out_ok_ = false;   // (out_ is zero now, the held image is not)
    } else if (rs_x0_.size() == size_t(h_) * kGeLayerZones) {   // only the spans written since the last clear (a superset of what the bounding box says is nonzero)
        for (size_t i = 0; i < rs_x0_.size(); i++) {
            if (rs_x1_[i] < rs_x0_[i]) continue;
            const size_t y = i / kGeLayerZones;
            std::memset(&px_[(y * size_t(w_) + size_t(rs_x0_[i])) * 4], 0, size_t(rs_x1_[i] - rs_x0_[i] + 1) * 16);
            rs_x0_[i] = w_; rs_x1_[i] = -1;
        }
    } else if (px_bb_[2] >= px_bb_[0] && px_bb_[3] >= px_bb_[1])
        for (int y = px_bb_[1]; y <= px_bb_[3]; y++) std::memset(&px_[(size_t(y) * size_t(w_) + size_t(px_bb_[0])) * 4], 0, size_t(px_bb_[2] - px_bb_[0] + 1) * 16);
    px_bb_[0] = sb_[0] = w_; px_bb_[1] = sb_[1] = h_; px_bb_[2] = px_bb_[3] = sb_[2] = sb_[3] = -1;
    pix_ = px_.data();
}

void MenuLayer::restore_rows(const int bb[4]) {   // px_ back to the snapshot inside a rectangle
    if (bb[2] < bb[0] || bb[3] < bb[1] || snap_.size() != px_.size()) return;
    for (int y = bb[1]; y <= bb[3]; y++) { const size_t o = (size_t(y) * size_t(w_) + size_t(bb[0])) * 4; std::memcpy(&px_[o], &snap_[o], size_t(bb[2] - bb[0] + 1) * 16); }
}

void MenuLayer::take_snapshot(size_t k) {   // px_ now holds the state after the first k primitives
    snap_ = px_;
    snap_n_ = k; snap_cum_.assign(cum_.begin(), cum_.begin() + std::ptrdiff_t(k)); snap_ok_ = true;
    sb_[0] = w_; sb_[1] = h_; sb_[2] = sb_[3] = -1;
}

bool MenuLayer::anchor(float x, float y, float margin, float* dx, float* dy, float margin_y) {
    if (margin_y < 0.f) margin_y = margin;
    static const bool old = ENV_HOT("PSPRECOMP_MENU_ANCHOR_OLD") != nullptr;
    mvx_d_ = mvy_d_ = 0.f; mvx_ = mvy_ = 0; *dx = *dy = 0.f;
    const float W = float(w_) / float(s_), H = float(h_) / float(s_);   // the canvas in design units
    if (old || !gpu_ || zk_ != 1.f || x + sx_ < margin || y < margin_y || x > W - margin - sx_ || y > H - margin_y) return false;
    mvx_ = int(std::lround(x * float(s_))); mvy_ = int(std::lround(y * float(s_)));   // (snapped to whole pixels: the part's own coordinates are then the same every frame)
    mvx_d_ = float(mvx_) / float(s_); mvy_d_ = float(mvy_) / float(s_); *dx = x; *dy = y;
    return true;
}
bool MenuLayer::sprites_on() { static const bool v = ENV_HOT("PSPRECOMP_MENUGPU_OLD") == nullptr && !g_old; return v; }
bool MenuLayer::gpu_gate() {
    if (group_) return spr_pend_;   // (its parameters are part of the group's key)
    spr_flush();
    const uint64_t k = ((hh_ ^ (hh_ >> 29)) * 0x9E3779B97F4A7C15ull) ^ (mvx_d_ != 0.f || mvy_d_ != 0.f ? 0x414E43484F52ull : 0ull);   // (an anchored part: relative coordinates)
    hh_ = spr_seed_;   // (each primitive's key is its own parameters, so an unchanged primitive is found again whatever moved before it)
    frame_k_ = (frame_k_ ^ k ^ (uint64_t(mark_ + 1) << 48) ^ (uint64_t(uint32_t(mvx_)) | uint64_t(uint32_t(mvy_)) << 32)) * 0x100000001b3ull; cum_.push_back(k);   // (the shift too: a moved part is a new frame)
    if (auto it = sprites_.find(k); it != sprites_.end()) { spr_use(k, it->second); return false; }
    if (!canvas_take()) return false;
    spr_pend_ = true; spr_k_ = k; spr_mark_ = mark_; spr_mvx_ = mvx_; spr_mvy_ = mvy_;
    px_bb_[0] = w_; px_bb_[1] = h_; px_bb_[2] = px_bb_[3] = -1;
    return true;
}
void MenuLayer::spr_use(uint64_t k, Spr& s) {   // a sprite painted before, in this frame's list
    if (s.used != spr_frame_) { s.used = spr_frame_; s.again = true; }
    if (s.w > 0 && !prime_) quads_.push_back(GeLayerQuad{k, s.x + mvx_, s.y + mvy_, mark_});
}
void MenuLayer::begin_group() {
    if (!gpu_ || group_) return;
    spr_flush();
    group_ = true; frame_k_ = (frame_k_ ^ hh_) * 0x100000001b3ull; hh_ = spr_seed_ ^ 0x47525550u;
    if (!canvas_take()) return;
    spr_pend_ = true; spr_mark_ = mark_; spr_mvx_ = mvx_; spr_mvy_ = mvy_;
    px_bb_[0] = w_; px_bb_[1] = h_; px_bb_[2] = px_bb_[3] = -1;
}
void MenuLayer::end_group() {
    if (!group_) return;
    group_ = false;
    const uint64_t k = (hh_ ^ (hh_ >> 29)) * 0x9E3779B97F4A7C15ull;
    hh_ = spr_seed_; frame_k_ = (frame_k_ ^ k ^ (uint64_t(mark_ + 1) << 48)) * 0x100000001b3ull; cum_.push_back(k);
    if (!spr_pend_) return;
    if (auto it = sprites_.find(k); it != sprites_.end()) { canvas_drop(); spr_use(k, it->second); return; }
    spr_k_ = k; spr_flush();
}
void MenuLayer::spr_flush() {   // the canvas holds only the pending primitive: cut out its box, clear it
    if (!spr_pend_) return;
    spr_pend_ = false;
    Spr sp; sp.used = spr_frame_;
    if (px_bb_[2] >= px_bb_[0] && px_bb_[3] >= px_bb_[1]) {
        sp.x = px_bb_[0]; sp.y = px_bb_[1]; sp.w = px_bb_[2] - px_bb_[0] + 1; sp.h = px_bb_[3] - px_bb_[1] + 1;
        static thread_local std::vector<uint32_t> img; img.resize(size_t(sp.w) * size_t(sp.h));
        for (int y = 0; y < sp.h; y++) {
            float* row = &pix_[(size_t(sp.y + y) * size_t(w_) + size_t(sp.x)) * 4];
            psp_simd::convert_rgba(row, &img[size_t(y) * size_t(sp.w)], sp.w);
            std::memset(row, 0, size_t(sp.w) * 16);
        }
        canvas_back(cv_); cv_ = nullptr; pix_ = nullptr;
        ge_draw_layer_sprite_add(spr_k_, sp.w, sp.h, img.data());
        if (!prime_) quads_.push_back(GeLayerQuad{spr_k_, sp.x, sp.y, spr_mark_});
        sp.x -= spr_mvx_; sp.y -= spr_mvy_;   // (kept relative to its anchor; 0 for an unanchored part)
        spr_new_++; spr_new_px_ += double(sp.w) * double(sp.h); spr_boxes_[uint64_t(sp.w) | uint64_t(sp.h) << 16 | uint64_t(sp.x) << 32 | uint64_t(sp.y) << 48]++;
        if (static const char* nl = ENV_HOT("PSPRECOMP_MENUFPS_NEWLOG"); nl && (!std::strcmp(nl, "1") || !std::strcmp(nl, name))) { static int left = 600; if (left > 0) { left--; std::fprintf(stderr, "[MENUNEW] %s frame %u: new sprite %dx%d at (%d,%d) prim %zu\n", name, (unsigned)spr_frame_, sp.w, sp.h, sp.x, sp.y, cum_.size()); } }   // test aid: which primitives are new each frame
    } else { canvas_back(cv_); cv_ = nullptr; pix_ = nullptr; }
    sprites_[spr_k_] = sp;
    px_bb_[0] = w_; px_bb_[1] = h_; px_bb_[2] = px_bb_[3] = -1;
}
void MenuLayer::mesh(const std::vector<Point>& tri) {
    if (!gpu_ || prime_ || tri.size() < 3) return;
    spr_flush();   // (what was drawn before stays below)
    const size_t first = mesh_.size(), n = tri.size() / 3 * 3; uint64_t k = frame_k_ ^ 0x4D455348ull;
    for (size_t i = 0; i < n; i++) {
        const Point& p = tri[i]; const auto b = [](float v) { return uint8_t(std::clamp(v, 0.f, 255.f) + 0.5f); };
        GeLayerVertex v{PX(p.x), PY(p.y), {b(p.c.r), b(p.c.g), b(p.c.b), b(p.c.a * opacity * 255.f)}};
        uint32_t w[3]; std::memcpy(w, &v, 12); for (uint32_t q : w) { k = (k ^ q) * 0x100000001b3ull; k ^= k >> 29; }
        mesh_.push_back(v);
    }
    frame_k_ = k; quads_.push_back(GeLayerQuad{0, int(first), int(n), mark_});
}
// Nothing to publish as far as the marks go: the ones shown already, and none of them moves.
static bool marks_rest(const std::vector<GeLayerMark>& a, const std::vector<GeLayerMark>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        const GeLayerMark &p = a[i], &q = b[i];
        if (p.ox != q.ox || p.oy != q.oy || p.over != q.over || p.outside != q.outside || p.lift != q.lift || p.size != q.size || p.rise != 0.f || q.rise != 0.f || p.grow != 0.f || q.grow != 0.f) return false;
        for (int k = 0; k < 3; k++) if (p.cur[k] != q.cur[k] || (!p.still && p.prev[k] != p.cur[k]) || (!q.still && q.prev[k] != q.cur[k])) return false;
        for (int k = 0; k < 4; k++) if (p.show[k] != q.show[k] || p.keep[k] != q.keep[k]) return false;
    }
    return true;
}
void MenuLayer::spr_publish() {
    const auto t0 = std::chrono::steady_clock::now();
    end_group(); end_mark();
    run_late();
    spr_flush();
    frame_k_ = (frame_k_ ^ hh_) * 0x100000001b3ull;   // (what was noted outside a primitive: the copies)
    const bool same = !live_ && !pub_live_ && frame_k_ == spr_pub_ && marks_rest(marks_, pub_marks_) && ge_draw_game_layer_serial() == spr_pub_serial_ && ge_draw_game_layer_touch();
    if (!same) {
        ge_draw_set_game_layer_copies(copies_.data(), int(copies_.size()));
        ge_draw_set_game_layer_sprites(w_, h_, quads_.data(), int(quads_.size()), marks_.data(), int(marks_.size()), gen_, mesh_.data(), int(mesh_.size()), live_);
        pub_live_ = bool(live_); live_ = {};
        spr_pub_ = frame_k_; spr_pub_serial_ = ge_draw_game_layer_serial(); pub_marks_ = marks_;
    }
    spr_sweep();
    inframe_ = false;
    {   // every new sprite is a GPU texture; [MENUSPR] every 600 frames per layer
        static const bool off = [] { const char* e = ENV_HOT("PSPRECOMP_MENUSPR_LOG"); return e && e[0] == '0'; }();
        spr_tot_new_ += uint64_t(spr_new_); spr_tot_px_ += uint64_t(spr_new_px_);
        if (!off && ++spr_tot_frames_ >= 600) { std::fprintf(stderr, "[MENUSPR] %s%s%s 600 frames: %llu new sprites (%.1f a frame, %llu px), %zu live\n", name, tag_ ? ":" : "", tag_ ? tag_ : "",
                (unsigned long long)spr_tot_new_, double(spr_tot_new_) / 600.0, (unsigned long long)spr_tot_px_, sprites_.size());
            std::vector<std::pair<uint32_t, uint64_t>> top; for (const auto& kv : spr_boxes_) top.push_back({kv.second, kv.first});
            std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            if (!top.empty()) { std::fprintf(stderr, "[MENUSPR]   most made:"); for (size_t i = 0; i < top.size() && i < 6; i++) std::fprintf(stderr, " %ux%u at (%u,%u) x%u", unsigned(top[i].second & 0xFFFF), unsigned(top[i].second >> 16 & 0xFFFF), unsigned(top[i].second >> 32 & 0xFFFF), unsigned(top[i].second >> 48), top[i].first);
                std::fprintf(stderr, " (%zu boxes)\n", top.size()); }
            spr_boxes_.clear(); spr_tot_new_ = spr_tot_px_ = 0; spr_tot_frames_ = 0; } }
    if (g_log) stat_note(std::string(name) + ":" + (tag_ ? tag_ : "-"), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_begin_).count(), same ? 1 : 0,
                         int(quads_.size()), int(cum_.size()) - spr_new_, spr_new_px_ / (double(w_) * double(h_)), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

// Sprites that were not used for 90 frames go. A moving part leaves one per pose, used in a single frame: those go after 12. With more than
// 4,096 left the ones unused longest go.
void MenuLayer::spr_sweep() {
    holds_.store(true, std::memory_order_relaxed);
    if ((spr_frame_ & 7) == 0)
        for (auto it = sprites_.begin(); it != sprites_.end();) {
            if (it->second.used + (it->second.again ? 90 : 12) < spr_frame_) { if (it->second.w > 0) ge_draw_layer_sprite_drop(it->first); it = sprites_.erase(it); }
            else ++it;
        }
    if (sprites_.size() <= 4096) return;
    std::vector<uint64_t> ages; ages.reserve(sprites_.size()); for (const auto& kv : sprites_) ages.push_back(kv.second.used);
    const size_t surplus = sprites_.size() - 3500; std::nth_element(ages.begin(), ages.begin() + std::ptrdiff_t(surplus), ages.end());
    const uint64_t oldest_kept = std::min(ages[surplus], spr_frame_);   // (never one this frame shows)
    for (auto it = sprites_.begin(); it != sprites_.end();) {
        if (it->second.used < oldest_kept) { if (it->second.w > 0) ge_draw_layer_sprite_drop(it->first); it = sprites_.erase(it); }
        else ++it;
    }
}

bool MenuLayer::gate() {
    if (gpu_) return gpu_gate();
    if (dry_) return false;
    const size_t k = cum_.size();
    cum_.push_back(hh_);
    if (aborted_) return false;
    if (pin_skip_ && k < pin_skip_) { if (hh_ != pin_cum_[k]) { aborted_ = true; pin_ok_ = false; } return false; }   // the pinned ground: its pixels are in px_
    if (inc_ && k < snap_n_) { if (hh_ != snap_cum_[k]) { aborted_ = true; abort_k_ = int(k); } return false; }   // the unchanged start: its pixels are in px_ already
    if (streak_ >= 1 && !fd_done_ && (k >= last_cum_.size() || last_cum_[k] != hh_)) {   // the first primitive that differs from the last frame: from here on it animates
        fd_done_ = true;
        if (k > 0 && !g_inc_off && incremental && snap_cool_ <= 0 && (!snap_ok_ || k >= snap_n_ + 4)) take_snapshot(k);
    }
    return true;
}

void MenuLayer::use_pin(uint64_t key) {   // right after begin(): the pinned ground instead of its first primitives
    pin_skip_ = 0;
    if (gpu_) return;   // (sprites: the ground is its own sprites already)
    if (!pin_ok_ || dry_ || inc_ || !cache_on_ || pin_key_ != key || pin_scale_ != s_ || pin_px_.size() != px_.size() || !cum_.empty()) return;
    for (int y = pin_bb_[1]; y <= pin_bb_[3]; y++) {
        const size_t o = (size_t(y) * size_t(w_) + size_t(pin_bb_[0])) * 4;
        std::memcpy(&px_[o], &pin_px_[o], size_t(pin_bb_[2] - pin_bb_[0] + 1) * 16);
    }
    for (size_t i = 0; i < pin_x0_.size(); i++) if (pin_x1_[i] >= pin_x0_[i]) { rs_x0_[i] = std::min(rs_x0_[i], pin_x0_[i]); rs_x1_[i] = std::max(rs_x1_[i], pin_x1_[i]); }
    px_bb_[0] = std::min(px_bb_[0], pin_bb_[0]); px_bb_[1] = std::min(px_bb_[1], pin_bb_[1]); px_bb_[2] = std::max(px_bb_[2], pin_bb_[2]); px_bb_[3] = std::max(px_bb_[3], pin_bb_[3]);
    sb_[0] = std::min(sb_[0], pin_bb_[0]); sb_[1] = std::min(sb_[1], pin_bb_[1]); sb_[2] = std::max(sb_[2], pin_bb_[2]); sb_[3] = std::max(sb_[3], pin_bb_[3]);
    pin_skip_ = pin_n_;
}

void MenuLayer::pin_here(uint64_t key) {   // the primitives drawn so far are the ground (call it after them, in a frame that rasterised them)
    if (gpu_) return;
    if (pin_skip_) { if (cum_.size() != pin_n_) { aborted_ = true; pin_ok_ = false; } pin_skip_ = 0; return; }   // (this frame took the ground from the pin: it must have drawn exactly the pinned primitives)
    if (!cache_on_ || dry_ || inc_ || aborted_ || cum_.empty()) return;
    if (pin_ok_ && pin_key_ == key && pin_scale_ == s_ && pin_n_ == cum_.size() && pin_cum_.size() == pin_n_ && std::equal(cum_.begin(), cum_.end(), pin_cum_.begin())) return;   // already held
    pin_px_ = px_; pin_cum_ = cum_; pin_n_ = cum_.size(); pin_key_ = key; pin_scale_ = s_; pin_ok_ = true;
    std::memcpy(pin_bb_, px_bb_, sizeof pin_bb_); pin_x0_ = rs_x0_; pin_x1_ = rs_x1_;
}

bool MenuLayer::late_old() { static const bool v = ENV_HOT("PSPRECOMP_MENULATE_OLD") != nullptr; return v; }
void MenuLayer::late(std::function<void()> f) {
    if (!cache_on_ || late_old()) { f(); return; }   // (a hash-only pass queues too: its key must be the drawing pass's)
    late_.push_back(Late{std::move(f), opacity, zk_, zx_, zy_, sx_, mark_});
}
void MenuLayer::run_late() {
    if (late_.empty()) return;
    std::vector<Late> q; q.swap(late_);
    const float op = opacity, zk = zk_, zx = zx_, zy = zy_, sx = sx_;
    for (Late& l : q) { opacity = l.op; zk_ = l.zk; zx_ = l.zx; zy_ = l.zy; sx_ = l.sx; mark_ = l.mark; l.f(); }
    opacity = op; zk_ = zk; zx_ = zx; zy_ = zy; sx_ = sx; mark_ = -1;
}

void MenuLayer::begin_raw(int scale) {
    psp_spike::Scope pf_spk_(psp_spike::P_HUD);
    enter(); canvas_drop(); holds_.store(true, std::memory_order_relaxed);
    cache_on_ = dry_ = false; gpu_ = false; group_ = false; mark_ = -1; marks_.clear(); gen_ = 0;
    s_ = std::max(1, std::min(4, scale));
    const int nw = std::max(480, design_w) * s_, nh = 272 * s_;
    if (nw != w_ || nh != h_) px_ok_ = false;
    w_ = nw; h_ = nh;
    px_ok_ = false; snap_ok_ = false; inc_ = false; inframe_ = false; late_.clear();   // (px_ may be at the snapshot state: a full clear)
    clear_px();
    copies_.clear();
    zk_ = 1.f; zx_ = zy_ = 0.f; sx_ = 0.f; opacity = 1.f;
    hh_ = 0; tag_ = nullptr; t_begin_ = std::chrono::steady_clock::now();
}

void MenuLayer::begin(int scale) {
    psp_spike::Scope pf_spk_(psp_spike::P_HUD);
    enter();
    if (sprites_on()) {
        canvas_drop();   // (begun again without a publish)
        const int sc = std::max(1, std::min(4, scale)), nw = std::max(480, design_w) * sc, nh = 272 * sc;
        if (!gpu_ || nw != w_ || nh != h_) { if (!px_.empty()) free_buffers(); spr_drop(~size_t(0)); }   // a new size, or back from a raw frame: no sprite of another size
        s_ = sc; w_ = nw; h_ = nh;
        gpu_ = true; cache_on_ = true; dry_ = false; inframe_ = true;
        spr_seed_ = (0xcbf29ce484222325ull ^ uint64_t(s_) ^ (uint64_t(w_) << 8) ^ (uint64_t(no_) << 40)) * 0x100000001b3ull; hh_ = spr_seed_; frame_k_ = spr_seed_;   // (the number: two layers never share a sprite, each drops its own)
        spr_frame_++; spr_new_ = 0; spr_new_px_ = 0; quads_.clear(); mesh_.clear(); live_ = {}; cum_.clear(); late_.clear(); copies_.clear(); marks_.clear(); mark_ = -1; group_ = false; gen_ = 0;
        aborted_ = false; pin_skip_ = 0;
        zk_ = 1.f; zx_ = zy_ = 0.f; sx_ = 0.f; opacity = 1.f;
        tag_ = nullptr; t_begin_ = std::chrono::steady_clock::now();
        return;
    }
    if (!frame_cache || g_old) { begin_raw(scale); return; }
    const int sc = std::max(1, std::min(4, scale));
    const bool dry = !hot_ && !g_verify;
    cache_on_ = true; dry_ = dry;
    if (sc != s_ || std::max(480, design_w) * sc != w_) { pin_ok_ = false; px_ok_ = false; snap_ok_ = false; hot_ = true; pub_key_ = 0; cache_.clear(); pub_img_.reset(); out_ok_ = false; dry_ = false; streak_ = 0; }
    s_ = sc; w_ = std::max(480, design_w) * s_; h_ = 272 * s_;
    if (!dry_) {
        if (inframe_) {   // begun again without a publish: what was drawn goes
            if (snap_ok_ && inc_) { restore_rows(px_bb_); px_bb_[0] = sb_[0] = w_; px_bb_[1] = sb_[1] = h_; px_bb_[2] = px_bb_[3] = sb_[2] = sb_[3] = -1; }
            else { px_ok_ = false; snap_ok_ = false; }
        }
        inc_ = snap_ok_ && px_ok_ && px_.size() == size_t(w_) * size_t(h_) * 4;
        if (!inc_) { snap_ok_ = false; clear_px(); }
        inframe_ = true;
    }
    aborted_ = false; fd_done_ = false; pin_skip_ = 0; cum_.clear(); if (snap_cool_ > 0 && !dry_) snap_cool_--; late_.clear();
    copies_.clear();
    zk_ = 1.f; zx_ = zy_ = 0.f; sx_ = 0.f; opacity = 1.f;
    hh_ = 0xcbf29ce484222325ull ^ uint64_t(s_); tag_ = nullptr; t_begin_ = std::chrono::steady_clock::now();
}

void MenuLayer::put(int x, int y, float r, float g, float b, float a) {
    a *= opacity;
    if (a <= 0.f || x < 0 || y < 0 || x >= w_ || y >= h_) return;
    if (a > 1.f) a = 1.f;
    if (!gpu_) rs_hit1(y, x);
    if (x < px_bb_[0]) px_bb_[0] = x;
    if (x > px_bb_[2]) px_bb_[2] = x;
    if (y < px_bb_[1]) px_bb_[1] = y;
    if (y > px_bb_[3]) px_bb_[3] = y;
    if (x < sb_[0]) sb_[0] = x;
    if (x > sb_[2]) sb_[2] = x;
    if (y < sb_[1]) sb_[1] = y;
    if (y > sb_[3]) sb_[3] = y;
    float* p = &pix_[(size_t(y) * size_t(w_) + size_t(x)) * 4];
    if (p[3] <= 0.f || a >= 1.f) { p[0] = r; p[1] = g; p[2] = b; p[3] = a; return; }   // empty pixel / opaque: the same result without the divisions
    const float da = p[3] * (1.f - a), oa = a + da;
    if (oa <= 0.f) return;
    const float inv = 1.f / oa;
    p[0] = (r * a + p[0] * da) * inv; p[1] = (g * a + p[1] * da) * inv; p[2] = (b * a + p[2] * da) * inv; p[3] = oa;
}

void MenuLayer::blend(int x, int y, float r, float g, float b, float a) { if (!dry_) put(x, y, r, g, b, a); }

void MenuLayer::line(float x0, float x1, float y, float thick, LayerColor c) {
    band(x0, y - thick / 2, x1, y + thick / 2, [&](float, float) { return c; });
}

void MenuLayer::glow(float cx, float cy, float rad, LayerColor c) {
    psp_spike::Scope pf_spk_(psp_spike::P_HUD);
    if (cache_on_) { note(2); notef(cx); notef(cy); notef(rad); notef(c.r); notef(c.g); notef(c.b); notef(c.a); note_state(); if (!gate()) return; }
    const int x0 = std::max(0, int(PX(cx - rad))), x1 = std::min(w_, int(PX(cx + rad)) + 1);
    const int y0 = std::max(0, int(PY(cy - rad))), y1 = std::min(h_, int(PY(cy + rad)) + 1);
    for (int y = y0; y < y1; ++y) {
        int lo = x1, hi = -1;
        for (int x = x0; x < x1; ++x) {
            const float dx = IX(x + 0.5f) - cx, dy = IY(y + 0.5f) - cy, d2 = (dx * dx + dy * dy) / (rad * rad);
            if (d2 < 1.f) {
                const float k = 1.f - std::sqrt(d2); float a = c.a * k * k; a *= opacity;   // (as put() does)
                if (a <= 0.f) continue;
                put_nb(x, y, c.r, c.g, c.b, a);
                if (x < lo) lo = x; hi = x;
            }
        }
        if (hi >= 0) row_done(y, lo, hi);
    }
}

void MenuLayer::image(const uint32_t* px, int iw, int ih, int sx, int sy, int sw, int sh, float x, float y, float w, float h, float alpha) {
    psp_spike::Scope pf_spk_(psp_spike::P_HUD);
    if (!px || sw <= 0 || sh <= 0 || w <= 0 || h <= 0) return;
    if (cache_on_) {   // (the source's address, its rectangle, five of its texels: a picture redrawn in place is seen)
        note(3); note(uint64_t(reinterpret_cast<uintptr_t>(px))); note(uint64_t(iw) << 32 | uint32_t(ih)); note(uint64_t(sx) << 48 | uint64_t(sy) << 32 | uint64_t(sw) << 16 | uint64_t(sh));
        notef(x); notef(y); notef(w); notef(h); notef(alpha); note_state();
        for (int k = 0; k < 5; k++) { const int tx = std::min(std::max(sx + (k & 1 ? sw - 1 : 0) + (k == 4 ? -sw / 2 : 0), 0), iw - 1), ty = std::min(std::max(sy + (k & 2 ? sh - 1 : 0) + (k == 4 ? -sh / 2 : 0), 0), ih - 1); note(px[size_t(ty) * size_t(iw) + size_t(tx)]); }
        if (!gate()) return;
    }
    const int x0 = std::max(0, int(PX(x))), x1 = std::min(w_, int(PX(x + w) + 0.999f));
    const int y0 = std::max(0, int(PY(y))), y1 = std::min(h_, int(PY(y + h) + 0.999f));
    auto texel = [&](int tx, int ty, float* out) {
        tx = std::min(std::max(tx, sx), sx + sw - 1); ty = std::min(std::max(ty, sy), sy + sh - 1);
        tx = std::min(std::max(tx, 0), iw - 1); ty = std::min(std::max(ty, 0), ih - 1);
        const uint32_t p = px[size_t(ty) * size_t(iw) + size_t(tx)];
        const float a = float(p >> 24) / 255.f;
        out[0] = float(p & 255) * a; out[1] = float((p >> 8) & 255) * a; out[2] = float((p >> 16) & 255) * a; out[3] = a;   // premultiplied for filtering
    };
    for (int py = y0; py < y1; ++py) {
        int lo = x1, hi = -1;
        for (int pxx = x0; pxx < x1; ++pxx) {
            const float u = sx + (IX(pxx + 0.5f) - x) / w * sw - 0.5f, v = sy + (IY(py + 0.5f) - y) / h * sh - 0.5f;
            const int iu = int(std::floor(u)), iv = int(std::floor(v));
            const float fu = u - iu, fv = v - iv;
            float a[4], b[4], c[4], d[4], o[4];
            texel(iu, iv, a); texel(iu + 1, iv, b); texel(iu, iv + 1, c); texel(iu + 1, iv + 1, d);
            for (int k = 0; k < 4; k++) o[k] = (a[k] * (1 - fu) + b[k] * fu) * (1 - fv) + (c[k] * (1 - fu) + d[k] * fu) * fv;
            if (o[3] <= 0.001f) continue;
            float aa = o[3] * alpha; aa *= opacity;   // (as put() does)
            if (aa <= 0.f) continue;
            put_nb(pxx, py, o[0] / o[3], o[1] / o[3], o[2] / o[3], aa);
            if (pxx < lo) lo = pxx; hi = pxx;
        }
        if (hi >= 0) row_done(py, lo, hi);
    }
}

// Rendered glyph cache: the HUD layer draws every string several times a frame (shadow passes, measuring), and
// rendering each glyph with FreeType every time causes stutter. Key: face, pixel size, glyph index. Caller holds the
// text mutex. PSPRECOMP_GLYPH_CACHE_OFF=1 disables it.
struct CGlyph { std::vector<uint8_t> buf; int rows = 0, width = 0, pitch = 0, left = 0, top = 0; float advance = 0.f; bool ok = false; };
const CGlyph& cached_glyph(FT_Face face, unsigned px, FT_UInt gi) {
    static std::map<std::tuple<FT_Face, unsigned, FT_UInt>, CGlyph> cache; static const bool off = ENV_HOT("PSPRECOMP_GLYPH_CACHE_OFF") != nullptr; static CGlyph tmp;
    const auto key = std::make_tuple(face, px, gi);
    if (!off) { auto it = cache.find(key); if (it != cache.end()) return it->second; }
    CGlyph& c = off ? tmp : cache[key];
    c = CGlyph{};
    if (FT_Load_Glyph(face, gi, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) == 0) {
        const FT_GlyphSlot g = face->glyph;
        c.ok = true; c.rows = int(g->bitmap.rows); c.width = int(g->bitmap.width); c.pitch = g->bitmap.pitch; c.left = g->bitmap_left; c.top = g->bitmap_top; c.advance = g->advance.x / 64.f;
        if (g->bitmap.buffer && c.rows > 0 && c.pitch > 0) c.buf.assign(g->bitmap.buffer, g->bitmap.buffer + size_t(c.rows) * size_t(c.pitch));
    }
    return c;
}

static std::mutex g_text_mu;   // the text faces
float font_outline(uint32_t letter, std::vector<std::vector<std::pair<float, float>>>* loops) {
    std::lock_guard<std::mutex> lk(g_text_mu);
    const FT_Face face = faces().bold; if (!face || FT_Load_Char(face, letter, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP) || face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) return 0.f;
    struct To { std::vector<std::vector<std::pair<float, float>>>& l; float k; std::pair<float, float> at(const FT_Vector* v) const { return {float(v->x) * k, float(v->y) * k}; } } to{*loops, 1.f / float(face->units_per_EM)};
    FT_Outline_Funcs f = {};
    f.move_to = [](const FT_Vector* a, void* p) { To& t = *static_cast<To*>(p); t.l.push_back({t.at(a)}); return 0; };
    f.line_to = [](const FT_Vector* a, void* p) { To& t = *static_cast<To*>(p); t.l.back().push_back(t.at(a)); return 0; };
    f.conic_to = [](const FT_Vector* c, const FT_Vector* a, void* p) {
        To& t = *static_cast<To*>(p); const auto p0 = t.l.back().back(), p1 = t.at(c), p2 = t.at(a);
        for (int i = 1; i <= 4; i++) { const float u = float(i) / 4.f, v = 1.f - u; t.l.back().push_back({v * v * p0.first + 2 * u * v * p1.first + u * u * p2.first, v * v * p0.second + 2 * u * v * p1.second + u * u * p2.second}); }
        return 0; };
    f.cubic_to = [](const FT_Vector* c, const FT_Vector* d, const FT_Vector* a, void* p) {
        To& t = *static_cast<To*>(p); const auto p0 = t.l.back().back(), p1 = t.at(c), p2 = t.at(d), p3 = t.at(a);
        for (int i = 1; i <= 6; i++) { const float u = float(i) / 6.f, v = 1.f - u, a0 = v * v * v, a1 = 3 * u * v * v, a2 = 3 * u * u * v, a3 = u * u * u; t.l.back().push_back({a0 * p0.first + a1 * p1.first + a2 * p2.first + a3 * p3.first, a0 * p0.second + a1 * p1.second + a2 * p2.second + a3 * p3.second}); }
        return 0; };
    FT_Outline_Decompose(&face->glyph->outline, &f, &to);
    return float(face->glyph->advance.x) * to.k;
}
float MenuLayer::text(const std::string& str, bool bold, float em, float x, float baseline, LayerColor c, bool measure_only) {
    psp_spike::Scope pf_spk_(psp_spike::P_HUD);
    Faces& f = faces();
    FT_Face face = bold ? f.bold : f.reg;
    if (!face) return 0.f;
    em = std::max(em, min_em);
    std::lock_guard<std::mutex> lk(g_text_mu);
    const unsigned px = unsigned(std::lround(em * S()));
    if (cache_on_ && !measure_only) { note(4); note(bold); notef(em); notef(x); notef(baseline); notef(c.r); notef(c.g); notef(c.b); notef(c.a); note_state(); uint64_t sh = 1469598103934665603ull; for (unsigned char ch : str) sh = (sh ^ ch) * 1099511628211ull; note(sh); note(str.size()); }
    const bool draw = !measure_only && (!cache_on_ || gate());
    const float pen0 = PX(x); float pen = pen0;
    const int by = int(std::lround(PY(baseline)));
    // A string that is only measured (or skipped): its width is cached on the exact inputs, so the result is bit for bit what the loop gives (a layout that
    // feeds on it, and the frame hash, must not change between a drawn and a skipped call).
    static std::unordered_map<uint64_t, float> wcache; uint64_t wkey = 0;
    if (!draw && !g_old) {
        uint32_t pb; std::memcpy(&pb, &pen0, 4);
        wkey = 1469598103934665603ull; for (unsigned char ch : str) wkey = (wkey ^ ch) * 1099511628211ull;
        wkey = (wkey ^ (uint64_t(px) << 33 | uint64_t(bold) << 32 | pb)) * 1099511628211ull; wkey ^= uint64_t(reinterpret_cast<uintptr_t>(face)) * 0x9E3779B97F4A7C15ull;
        if (auto it = wcache.find(wkey); it != wcache.end()) return it->second;
    }
    FT_Set_Pixel_Sizes(face, 0, FT_UInt(px));   // (kerning below reads the current size)
    FT_UInt prev = 0;
    for (unsigned char ch : str) {
        const FT_UInt gi = FT_Get_Char_Index(face, ch);
        if (prev && gi && FT_HAS_KERNING(face)) { FT_Vector k; FT_Get_Kerning(face, prev, gi, FT_KERNING_DEFAULT, &k); pen += k.x / 64.f; }
        const CGlyph& g = cached_glyph(face, px, gi);
        if (g.ok) {
            if (draw) {
                const int gx = int(std::lround(pen)) + g.left, gy = by - g.top;
                for (int r = 0; r < g.rows; r++)
                    for (int q = 0; q < g.width; q++) {
                        const uint8_t cov = g.buf[size_t(r) * size_t(g.pitch) + size_t(q)];
                        if (cov) put(gx + q, gy + r, c.r, c.g, c.b, c.a * cov / 255.f);
                    }
            }
            pen += g.advance;
        }
        prev = gi;
    }
    const float width = (pen - pen0) / S();
    if (!draw && !g_old) { if (wcache.size() > 16384) wcache.clear(); wcache[wkey] = width; }
    return width;
}

float MenuLayer::serif_caps(const std::string& str, float em, float small, float track, float x, float baseline, LayerColor c, bool measure_only) {
    psp_spike::Scope pf_spk_(psp_spike::P_HUD);
    FT_Face face = faces().serif;
    if (!face) return 0.f;
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    const float pen0 = PX(x); float pen = pen0;
    const int by = int(std::lround(PY(baseline)));
    if (cache_on_ && !measure_only) { note(5); notef(em); notef(serif_slant); notef(small); notef(track); notef(x); notef(baseline); notef(c.r); notef(c.g); notef(c.b); notef(c.a); note_state(); uint64_t sh = 1469598103934665603ull; for (unsigned char ch : str) sh = (sh ^ ch) * 1099511628211ull; note(sh); }
    const bool draw = !measure_only && (!cache_on_ || gate());
    for (unsigned char ch : str) {
        const bool lower = ch >= 'a' && ch <= 'z';
        const unsigned px = unsigned(std::lround(em * (lower ? small : 1.f) * S()));
        FT_Set_Pixel_Sizes(face, 0, FT_UInt(px));
        const FT_UInt gi = FT_Get_Char_Index(face, lower ? ch - 32 : ch);
        const CGlyph& g = cached_glyph(face, px, gi);
        if (g.ok) {
            if (draw) {
                const int gx = int(std::lround(pen)) + g.left, gy = by - g.top;
                for (int r = 0; r < g.rows; r++) {
                    const float sh = serif_slant * float(by - gy - r), fl = std::floor(sh), fr = sh - fl;   // (italic: the row moves right, split between two pixels)
                    const uint8_t* row = &g.buf[size_t(r) * size_t(g.pitch)];
                    for (int q = 0; q <= g.width; q++) {
                        const float cov = (q < g.width ? row[q] * (1.f - fr) : 0.f) + (q > 0 ? row[q - 1] * fr : 0.f);
                        if (cov > 0.f) put(gx + q + int(fl), gy + r, c.r, c.g, c.b, c.a * cov / 255.f);
                    }
                }
            }
            pen += g.advance + track * S();
        }
    }
    return (pen - pen0) / S() - track;
}

namespace {
// The shapes of a logo_word at one size, coverage 0..1: the letters, the rim around them and the soft edge around that.
struct WordMask { int w = 0, h = 0, top = 0, base = 0, pad = 0; std::vector<float> ink, rim, edge; };
const WordMask& word_mask(FT_Face face, const std::string& s, unsigned px, float track, float unit) {
    static std::map<std::tuple<std::string, unsigned, float, float>, WordMask> cache;
    const auto key = std::make_tuple(s, px, track, unit);
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    if (cache.size() > 8) cache.clear();   // (one per window size)
    WordMask& m = cache[key];
    FT_Set_Pixel_Sizes(face, 0, FT_UInt(px));
    float pen = 0.f; int up = 0, down = 0;
    for (unsigned char ch : s) { const CGlyph& g = cached_glyph(face, px, FT_Get_Char_Index(face, ch)); pen += g.advance + track; up = std::max(up, g.top); down = std::max(down, g.rows - g.top); }
    const float R = 0.95f * unit; const int blur = std::max(1, int(std::lround(1.3f * unit)));
    m.pad = int(std::ceil(R)) + 2 * blur + 1; m.w = int(std::ceil(pen - track)) + 2 * m.pad; m.h = up + down + 2 * m.pad; m.top = m.pad; m.base = m.pad + up;
    m.ink.assign(size_t(m.w) * size_t(m.h), 0.f); m.rim = m.ink;
    pen = 0.f;
    for (unsigned char ch : s) {
        const CGlyph& g = cached_glyph(face, px, FT_Get_Char_Index(face, ch));
        for (int r = 0; r < g.rows && !g.buf.empty(); r++) for (int q = 0; q < g.width; q++) {
            const int x = m.pad + int(std::lround(pen)) + g.left + q, y = m.base - g.top + r;
            if (x >= 0 && x < m.w && y >= 0 && y < m.h) { float& p = m.ink[size_t(y) * size_t(m.w) + size_t(x)]; p = std::max(p, g.buf[size_t(r) * size_t(g.pitch) + size_t(q)] / 255.f); }
        }
        pen += g.advance + track;
    }
    const int n = int(std::ceil(R));
    for (int dy = -n; dy <= n; dy++) for (int dx = -n; dx <= n; dx++) {
        const float k = std::min(1.f, R + 0.5f - std::sqrt(float(dx * dx + dy * dy)));
        if (k > 0.f) for (int y = n; y < m.h - n; y++) for (int x = n; x < m.w - n; x++) { float& p = m.rim[size_t(y) * size_t(m.w) + size_t(x)]; p = std::max(p, k * m.ink[size_t(y + dy) * size_t(m.w) + size_t(x + dx)]); }
    }
    m.edge = m.rim; std::vector<float> t(m.edge.size());
    for (int pass = 0; pass < 4; pass++) {   // twice across, twice down
        const int step = pass & 1 ? m.w : 1;
        for (int y = 0; y < m.h; y++) for (int x = 0; x < m.w; x++) {
            float a = 0.f; const int at = pass & 1 ? y : x, end = pass & 1 ? m.h : m.w;
            for (int i = std::max(-blur, -at); i <= std::min(blur, end - 1 - at); i++) a += m.edge[size_t(y * m.w + x + i * step)];
            t[size_t(y * m.w + x)] = a / float(2 * blur + 1);
        }
        m.edge.swap(t);
    }
    return m;
}
}  // namespace

float MenuLayer::logo_word(const std::string& s, float em, float track, float cx, float baseline, float shown, float gleam, bool light) {
    psp_spike::Scope pf_spk_(psp_spike::P_HUD);
    const FT_Face face = faces().roman;
    if (!face || shown <= 0.f) return 0.f;
    std::lock_guard<std::mutex> lk(g_text_mu);
    const float u = S();
    const WordMask& m = word_mask(face, s, unsigned(std::lround(em * u)), track * u, u);
    const float width = float(m.w - 2 * m.pad) / u;
    if (cache_on_) { note(8); notef(em); notef(track); notef(cx); notef(baseline); notef(shown); notef(gleam); note(light); note_state(); for (unsigned char ch : s) note(ch); if (!gate()) return width; }
    const int x0 = int(std::lround(PX(cx))) - m.w / 2, y0 = int(std::lround(PY(baseline))) - m.base;
    const float soft = 26.f * u, edge = shown * (float(m.w) + soft), band = 5.f * u, mid = -3.f * band + gleam * (float(m.w) + 6.f * band);
    for (int y = 0; y < m.h; y++) {
        const float v = std::clamp(float(y - m.top) / float(std::max(1, m.base - m.top)), 0.f, 1.f);   // 0 the letters' top, 1 their foot
        const float lit = std::exp(-(v - 0.46f) * (v - 0.46f) / 0.022f);
        for (int x = 0; x < m.w; x++) {
            const size_t i = size_t(y) * size_t(m.w) + size_t(x);
            if (m.edge[i] < 0.004f) continue;
            const float w = std::clamp((edge - float(x)) / soft, 0.f, 1.f), a = w * w * (3.f - 2.f * w);
            if (gleam >= 0.f) {
                const float d = (float(x) + 0.45f * float(y) - mid) / band, k = std::exp(-d * d) * a;
                if (k > 0.004f && m.rim[i] > 0.f) put(x0 + x, y0 + y, 255, 252, 236, k * (0.55f * m.rim[i] + 0.4f * m.ink[i]));
                continue;
            }
            if (!light) put(x0 + x, y0 + y, 255, 255, 255, a * std::min(1.f, 1.5f * m.edge[i]));
            if (m.rim[i] > 0.f) put(x0 + x, y0 + y, 236.f - 44.f * v, 214.f - 46.f * v, 146.f - 46.f * v, a * m.rim[i]);
            const float g = light ? 205.f + 50.f * lit : 26.f + 128.f * lit;
            if (m.ink[i] > 0.f) put(x0 + x, y0 + y, g + 3.f, g, g - 3.f, a * m.ink[i]);
        }
    }
    return width;
}

// px_ -> out_ (RGBA8) for a rectangle (inclusive pixels). A pixel nothing touched stays 0.
void MenuLayer::convert(int x0, int y0, int x1, int y1) const {
    if (out_.size() != size_t(w_) * size_t(h_)) return;
    x0 = std::max(0, x0); y0 = std::max(0, y0); x1 = std::min(w_ - 1, x1); y1 = std::min(h_ - 1, y1);
    if (x1 < x0) return;
    for (int y = y0; y <= y1; y++)
        psp_simd::convert_rgba(&px_[(size_t(y) * size_t(w_) + size_t(x0)) * 4], &out_[size_t(y) * size_t(w_) + size_t(x0)], x1 - x0 + 1);
}

// px_ -> out_ for whatever differs from the previous out_. For a whole frame whose previous image is described by
// ors_*: row by row over the union of the two spans; else the union of the bounding boxes. The caller sets out_bb_ (and
// the snapshot state) afterwards.
bool MenuLayer::convert_dirty() {
    out_.resize(size_t(w_) * size_t(h_), 0u);
    if (ors_ok_ && !inc_ && !snap_ok_ && !g_old && rs_x0_.size() == size_t(h_) * kGeLayerZones && ors_x0_.size() == rs_x0_.size()) {
        row_mask_.assign(size_t(h_), 0);
        for (size_t i = 0; i < rs_x0_.size(); i++) {
            const bool a = rs_x1_[i] >= rs_x0_[i], b = ors_x1_[i] >= ors_x0_[i];
            if (!a && !b) continue;
            const int y = int(i / kGeLayerZones), x0 = a && b ? std::min(rs_x0_[i], ors_x0_[i]) : a ? rs_x0_[i] : ors_x0_[i], x1 = a && b ? std::max(rs_x1_[i], ors_x1_[i]) : a ? rs_x1_[i] : ors_x1_[i];
            convert(x0, y, x1, y); row_mask_[size_t(y)] |= uint16_t(1u << (i % kGeLayerZones));
        }
        return true;
    }
    const bool e1 = px_bb_[2] >= px_bb_[0] && px_bb_[3] >= px_bb_[1], e2 = out_bb_[2] >= out_bb_[0] && out_bb_[3] >= out_bb_[1];
    if (e1 || e2) convert(e1 && e2 ? std::min(px_bb_[0], out_bb_[0]) : e1 ? px_bb_[0] : out_bb_[0], e1 && e2 ? std::min(px_bb_[1], out_bb_[1]) : e1 ? px_bb_[1] : out_bb_[1],
                          std::max(px_bb_[2], out_bb_[2]), std::max(px_bb_[3], out_bb_[3]));
    return false;
}

std::shared_ptr<const std::vector<uint32_t>> MenuLayer::bake() const {
    if (g_old) {   // the old full conversion
        auto out = std::make_shared<std::vector<uint32_t>>(size_t(w_) * size_t(h_));
        for (size_t i = 0; i < out->size(); i++) {
            const float* p = &px_[i * 4];
            auto ch = [](float v) { return uint32_t(std::min(255.f, std::max(0.f, v + 0.5f))); };
            (*out)[i] = ch(p[0]) | ch(p[1]) << 8 | ch(p[2]) << 16 | uint32_t(std::min(255.f, p[3] * 255.f + 0.5f)) << 24;
        }
        return out;
    }
    // only the rows / columns that were written now or into the last image
    auto* self = const_cast<MenuLayer*>(this);
    self->convert_dirty();
    self->out_bb_[0] = px_bb_[0]; self->out_bb_[1] = px_bb_[1]; self->out_bb_[2] = px_bb_[2]; self->out_bb_[3] = px_bb_[3];
    self->out_ok_ = true;
    self->ors_ok_ = !inc_ && !snap_ok_ && rs_x0_.size() == size_t(h_) * kGeLayerZones; if (ors_ok_) { self->ors_x0_ = rs_x0_; self->ors_x1_ = rs_x1_; }
    return std::make_shared<std::vector<uint32_t>>(out_);
}

void MenuLayer::publish_baked(const std::vector<uint32_t>& img, int w, int h) {
    ge_draw_set_game_layer_copies(nullptr, 0);
    ge_draw_set_game_layer(img.data(), w, h);
}

// With PSPRECOMP_TAGTEAM_LOG=1 every publish is watched for HUD flicker. [HUDGAP]: the battle HUD went more than 120 ms
// without a publish (layer TTL 150 ms). [LAYERFLIP]: two layers took turns on the one game layer within 50 ms, counted
// per second. Logging only.
static void publish_watch(const char* tag) {
    static const bool on = ENV_HOT("PSPRECOMP_TAGTEAM_LOG") != nullptr; if (!on) return;
    using clk = std::chrono::steady_clock; static clk::time_point last_any, last_battle, win0; static std::string last_tag; static int flips = 0; static std::string pair;
    const auto now = clk::now(); const std::string t = tag ? tag : "-";
    if (t == "battle") { if (last_battle.time_since_epoch().count() && now - last_battle > std::chrono::milliseconds(120) && now - last_battle < std::chrono::seconds(3))
            std::fprintf(stderr, "[HUDGAP] the battle HUD was not published for %.0f ms (last layer: %s)\n", std::chrono::duration<double, std::milli>(now - last_battle).count(), last_tag.c_str());
        last_battle = now; }
    if (!last_tag.empty() && t != last_tag && now - last_any < std::chrono::milliseconds(50)) { flips++; pair = last_tag + "/" + t; }
    if (now - win0 > std::chrono::seconds(1)) { if (flips >= 3) std::fprintf(stderr, "[LAYERFLIP] %d layer turns in the last second (%s)\n", flips, pair.c_str()); flips = 0; win0 = now; }
    last_tag = t; last_any = now;
}
void MenuLayer::publish() {
    psp_spike::Scope pf_spk_(psp_spike::P_HUD);
    struct End { MenuLayer* l; ~End() { l->shown_ms_.store(mono_ms(), std::memory_order_relaxed); l->leave(); } } end{this};
    publish_watch(tag_);
    if (gpu_) { spr_publish(); return; }
    run_late();
    if (!cache_on_) {   // not cached (raw / opted out): rasterised and handed over
        if (g_old) { const auto out = bake(); ge_draw_set_game_layer_copies(copies_.data(), int(copies_.size())); ge_draw_set_game_layer(out->data(), w_, h_); }
        else {
            bake();   // (into out_, no copy)
            ge_draw_set_game_layer_copies(copies_.data(), int(copies_.size()));
            ge_draw_set_game_layer(out_.data(), w_, h_);
        }
        if (g_log) stat_note(std::string(name) + ":" + (tag_ ? tag_ : "-"), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_begin_).count(), 0);
        return;
    }
    using clk = std::chrono::steady_clock;
    holds_.store(true, std::memory_order_relaxed);
    const auto t_pub_ = clk::now();
    const uint64_t key = hh_;
    const bool dry = dry_;
    bool rastered = false, same = false, from_cache = false, by_rows = false;
    auto republish = [&](const Cached& c) {
        ge_draw_set_game_layer_copies(c.copies.data(), int(c.copies.size()));
        ge_draw_set_game_layer(c.img->data(), c.w, c.h);
        pub_serial_ = ge_draw_game_layer_serial(); pub_key_ = key; out_ok_ = false; pub_img_ = c.img;
    };
    if (dry) {   // nothing was rasterised: the same state as is shown, a state seen before, or a new one (rasterised on the next frame)
        if (key == pub_key_ && ge_draw_game_layer_serial() == pub_serial_ && ge_draw_game_layer_touch()) same = true;
        else if (auto it = cache_.find(key); it != cache_.end()) { it->second.used = ++tick_; republish(it->second); from_cache = true; }
        else { ge_draw_game_layer_touch(); hot_ = true; wet_key_ = key; }
    } else if (aborted_ || (inc_ && cum_.size() < snap_n_)) {   // the part taken to be unchanged was not: this frame is lost, the next one is drawn whole
        snap_ok_ = false; px_ok_ = false; streak_ = 0; hot_ = true; wet_key_ = 0; ge_draw_game_layer_touch();
        inc_ok_ = 0; drops_ = std::min(drops_ + 1, 6); snap_cool_ = std::min(30 << drops_, snap_cool_max);   // (a screen whose start keeps changing: no snapshot for a while, longer each time)
        if (g_log) std::fprintf(stderr, "[MENUFPS] %s: incremental frame dropped (the unchanged start changed at primitive %d of %zu kept)\n", tag_ ? tag_ : name, abort_k_, snap_n_);
    } else {
        rastered = true;
        // The layer is shared by every screen, so the drop count (which doubles the pause of incremental frames, 30 <<
        // drops) restarts on a new screen (tag) or after 30 good incremental frames in a row.
        if (!late_old()) {
            if (tag_ != last_tag_) { last_tag_ = tag_; drops_ = 0; snap_cool_ = 0; inc_ok_ = 0; }
            else if (inc_ && snap_ok_ && ++inc_ok_ >= 30) { drops_ = 0; inc_ok_ = 0; }
        }
        const bool maskable = out_ok_ && pub_serial_ == ge_draw_game_layer_serial();   // the held image is the last out_, whole
        {   // px_ -> out_: where px_ or the last image differ from the state they are measured against (zero, or the snapshot)
            const bool e1 = px_bb_[2] >= px_bb_[0] && px_bb_[3] >= px_bb_[1];
            last_area_ = e1 ? double(px_bb_[2] - px_bb_[0] + 1) * double(px_bb_[3] - px_bb_[1] + 1) / (double(w_) * double(h_)) : 0.0;
            by_rows = convert_dirty();
            const bool whole = !inc_ && !snap_ok_ && rs_x0_.size() == size_t(h_) * kGeLayerZones;
            ors_ok_ = whole; if (whole) { ors_x0_ = rs_x0_; ors_x1_ = rs_x1_; }
            if (snap_ok_) {   // (restoring the rows costs far less than rasterising the start again, whatever the size of the changing part)
                std::memcpy(out_bb_, sb_, sizeof out_bb_); restore_rows(sb_); px_bb_[0] = sb_[0] = w_; px_bb_[1] = sb_[1] = h_; px_bb_[2] = px_bb_[3] = sb_[2] = sb_[3] = -1;
            } else std::memcpy(out_bb_, px_bb_, sizeof out_bb_);
        }
        ge_draw_set_game_layer_copies(copies_.data(), int(copies_.size()));
        ge_draw_set_game_layer_zones(out_.data(), w_, h_, by_rows && maskable ? row_mask_.data() : nullptr);
        pub_serial_ = ge_draw_game_layer_serial(); out_ok_ = true;
        if (g_verify && key == wet_key_ && key == pub_key_ && pub_img_ && *pub_img_ != out_) std::fprintf(stderr, "[MENUFPS] VERIFY MISMATCH %s: the hash did not change but the pixels did\n", tag_ ? tag_ : name);
        // A state seen before is cached too, not only one seen twice in a row: a slow device sees each pose of an
        // animated screen about once, so otherwise every frame is rasterised.
        static const bool mc_old = ENV_HOT("PSPRECOMP_MENUCACHE_OLD") != nullptr;
        bool again = false; if (!mc_old && key != wet_key_) { if (seen_.size() > 512) seen_.clear(); again = ++seen_[key] >= 2; }
        const bool stable = key == wet_key_ || again;   // the same state twice in a row: settled, so it is kept and the next frames only hash
        streak_ = stable ? 0 : streak_ + 1;
        wet_key_ = key; pub_key_ = key; last_cum_ = cum_;
        if (stable) {
            hot_ = false;
            Cached c; c.img = std::make_shared<std::vector<uint32_t>>(out_); c.w = w_; c.h = h_; c.copies = copies_; c.used = ++tick_;
            pub_img_ = c.img;
            cache_[key] = std::move(c);
            size_t bytes = 0; for (auto& kv : cache_) bytes += kv.second.img->size() * 4;
            const size_t cap = mc_old ? (size_t(64) << 20) : std::max(size_t(64) << 20, out_.size() * 4 * 10);
            while (cache_.size() > 24 || bytes > cap) {   // least recently used goes
                auto old = cache_.end(); for (auto it = cache_.begin(); it != cache_.end(); ++it) if (it->first != key && (old == cache_.end() || it->second.used < old->second.used)) old = it;
                if (old == cache_.end()) break;
                bytes -= old->second.img->size() * 4; cache_.erase(old);
            }
        } else { hot_ = true; if (g_verify) pub_img_ = std::make_shared<std::vector<uint32_t>>(out_); }
    }
    inframe_ = false;
    if (g_log) stat_note(std::string(name) + ":" + (tag_ ? tag_ : "-"), std::chrono::duration<double, std::milli>(clk::now() - t_begin_).count(), rastered ? 0 : from_cache ? 2 : 1, int(cum_.size()), inc_ ? int(snap_n_) : 0, double(last_area_), std::chrono::duration<double, std::milli>(clk::now() - t_pub_).count());
}

void MenuLayer::clear() { pub_key_ = 0; spr_pub_ = 0; inframe_ = false; ge_draw_clear_game_layer(); }

}  // namespace dissidia
