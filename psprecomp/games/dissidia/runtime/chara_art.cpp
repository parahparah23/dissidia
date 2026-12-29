// games/dissidia/runtime/chara_art.cpp — see chara_art.h.
#include "chara_art.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include "package_mods.h"
#include "hle/psp_hle_io.h"
#include "psp_tex_pack.h"

std::string dissidia_mods_dir();   // hooks_io.cpp

namespace dissidia {
namespace {

// Where the head is in each picture (middle x, y and height, in 1/240 of the width), found by eye.
struct Head { const char* code; unsigned char x, y, h; bool right; };
const Head kHeads[] = {
    {"eht100", 122, 68, 44, false}, {"eht110", 138, 66, 42, false}, {"eht200", 145, 75, 44, true}, {"fiv100", 150, 65, 44, false}, {"fiv200", 125, 62, 46, false}, {"fiv210", 130, 68, 56, true},
    {"for100", 125, 75, 42, false}, {"for110", 120, 75, 56, false}, {"for200", 122, 73, 62, false}, {"gst100", 128, 85, 58, false}, {"gst110", 132, 72, 48, false}, {"gst120", 132, 68, 46, false},
    {"gst130", 135, 75, 46, false}, {"gst200", 118, 72, 50, true}, {"nin100", 120, 72, 46, false}, {"nin200", 126, 80, 44, true}, {"one100", 128, 85, 44, false}, {"one200", 148, 98, 54, true},
    {"org200", 125, 72, 64, false}, {"org210", 133, 80, 50, true}, {"sev100", 135, 70, 48, false}, {"sev110", 135, 75, 46, false}, {"sev200", 135, 77, 44, true}, {"six100", 155, 85, 42, false},
    {"six200", 130, 90, 46, true}, {"ten100", 132, 75, 44, false}, {"ten110", 138, 75, 42, false}, {"ten200", 114, 70, 46, true}, {"thr100", 135, 105, 44, false}, {"thr200", 157, 86, 42, true},
    {"two100", 150, 85, 46, false}, {"two200", 129, 82, 44, true}};

std::mutex g_mu;
struct Entry { bool done = false; std::shared_ptr<const CharaArt> art; };
std::map<std::string, Entry> g_art;
uint32_t g_gen = 0;

// The texture pack's id of the picture: an 8 bit GIM with 256 RGBA colours (tools/texpack_id.py).
bool pack_picture(const std::vector<uint8_t>& gim, GimImage* out) {
    GimPlane8 p; if (!gim_plane8(gim.data(), gim.size(), &p)) return false;
    const uint64_t id = psp_texpack_make_id(p.texels.data(), p.texels.size(), 5, p.w, p.h, 8, p.clut);
    std::vector<uint8_t> px; int w = 0, h = 0;
    if (!psp_texpack_read_replacement_now(id, px, w, h) || w <= 0 || h <= 0 || px.size() < size_t(w) * size_t(h) * 4) return false;
    out->w = w; out->h = h; out->rgba.resize(size_t(w) * size_t(h)); std::memcpy(out->rgba.data(), px.data(), out->rgba.size() * 4);
    return true;
}
GimImage half(const GimImage& a) {
    GimImage o; o.w = a.w / 2; o.h = a.h / 2; o.rgba.resize(size_t(o.w) * size_t(o.h));
    for (int y = 0; y < o.h; y++) for (int x = 0; x < o.w; x++) {
        uint32_t c[3] = {}, s = 0;
        for (int k = 0; k < 4; k++) { const uint32_t p = a.rgba[size_t(y * 2 + (k >> 1)) * size_t(a.w) + size_t(x * 2 + (k & 1))], pa = p >> 24; s += pa; for (int q = 0; q < 3; q++) c[q] += ((p >> (8 * q)) & 255u) * pa; }
        const uint32_t d = std::max(1u, s);
        o.rgba[size_t(y) * size_t(o.w) + size_t(x)] = (c[0] / d) | (c[1] / d) << 8 | (c[2] / d) << 16 | ((s + 2) / 4) << 24;
    }
    return o;
}
std::shared_ptr<const CharaArt> load(const std::string& code) {
    std::vector<uint8_t> b; const std::string data = psp_path_to_host("disc0:/PSP_GAME/USRDIR/DATA");
    if (!read_asset(data, dissidia_mods_dir(), "menu/jp/character_select/chara2/p_" + code + "_1p.gim", &b) || b.empty()) return nullptr;
    auto a = std::make_shared<CharaArt>(); GimImage img; const bool hd = pack_picture(b, &img);
    if (!hd && !gim_decode(b.data(), b.size(), 0, &img)) return nullptr;
    if (img.w < 64 || img.h < 64) return nullptr;
    const int m = img.w / 25;   // the menu's marks in the upper corners
    for (int y = 0; y < m; y++) for (int x = 0; x < m; x++) img.rgba[size_t(y) * size_t(img.w) + size_t(x)] = img.rgba[size_t(y) * size_t(img.w) + size_t(img.w - 1 - x)] = 0;
    for (const Head& h : kHeads) if (code == h.code) { a->hx = h.x / 240.f; a->hy = h.y / 240.f; a->hs = h.h / 240.f; a->looks_right = h.right; }
    a->mip.push_back(std::move(img));
    while (a->mip.back().w > 64 && a->mip.back().h > 2) a->mip.push_back(half(a->mip.back()));
    a->halo = a->mip.back();
    for (int pass = 0; pass < 2; pass++) {   // a 5 x 5 box twice
        const GimImage s = a->halo;
        for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) {
            uint32_t n = 0;
            for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) if (x + i >= 0 && x + i < s.w && y + j >= 0 && y + j < s.h) n += s.rgba[size_t(y + j) * size_t(s.w) + size_t(x + i)] >> 24;
            a->halo.rgba[size_t(y) * size_t(s.w) + size_t(x)] = (n / 25u) << 24;
        }
    }
    std::fprintf(stderr, "[CHARART] %s: %d x %d%s\n", code.c_str(), a->mip[0].w, a->mip[0].h, hd ? " (texture pack)" : "");
    return a;
}

}  // namespace

std::shared_ptr<const CharaArt> chara_art(const std::string& code) {
    if (code.empty()) return nullptr;
    std::lock_guard<std::mutex> lk(g_mu);
    if (const auto it = g_art.find(code); it != g_art.end()) return it->second.art;
    g_art[code];
    std::thread([code, gen = g_gen] {
        std::shared_ptr<const CharaArt> a = load(code);
        std::lock_guard<std::mutex> l(g_mu);
        if (gen != g_gen) return;
        Entry& e = g_art[code]; e.done = true; e.art = std::move(a);
        if (!e.art) std::fprintf(stderr, "[CHARART] %s: no half-body picture\n", code.c_str());
    }).detach();
    return nullptr;
}
void chara_art_clear() { std::lock_guard<std::mutex> lk(g_mu); g_art.clear(); g_gen++; }

}  // namespace dissidia
