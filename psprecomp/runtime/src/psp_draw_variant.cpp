// psp_draw_variant.cpp — one variant of a model's alternative draws at a time (see psp_draw_variant.h; file format:
// games/dissidia/tools/ntmod/mouth.py write_face).
#include "psp_draw_variant.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "psp_ge.h"
#include "psp_ge_vertex.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <vector>

namespace {

constexpr int kKey = 64, kProbe = 16;

struct Row {
    uint8_t kind, shape;   // kind 0: shows the marker texture; 1: a mouth copy of `shape`; 2: soft edges only; 3: a brow copy of `shape`
    uint16_t flags;        // 1: soft edges (hair, lashes); 2: no markers in this section, always shape 0
    uint16_t keylen, probelen;
    uint32_t vt, count, probe_off;
    uint8_t key[kKey], probe[kProbe];
    int file;
};
struct File { std::string path; uint16_t mx, my; uint8_t table[256]; uint16_t bx, by; uint8_t brows[256]; };

std::vector<File> g_files;
std::vector<Row> g_rows;
std::unordered_map<uint64_t, std::vector<int>> g_by_draw;   // vertex type and count -> its rows (with every fighter's file loaded: thousands, most draws have none)
std::unordered_map<uint32_t, int> g_va_row;   // vertex address -> row (-1 none), checked again on every use
int g_shape = 0, g_brow = 0;                   // the shapes the last marker draw read
const bool g_log = ENV_HOT("PSPRECOMP_DRAW_VARIANT_LOG") != nullptr;
const bool g_off = [] { const char* e = ENV_HOT("PSPRECOMP_DRAW_VARIANT"); return e && e[0] == '0'; }();
const int g_force = [] { const char* e = ENV_HOT("PSPRECOMP_DRAW_VARIANT_SHAPE"); return e ? std::atoi(e) : -1; }();   // test: always this shape
const int g_force_brow = [] { const char* e = ENV_HOT("PSPRECOMP_DRAW_VARIANT_BROW"); return e ? std::atoi(e) : -1; }();
const bool g_soft_off = [] { const char* e = ENV_HOT("PSPRECOMP_SOFT_EDGES"); return e && e[0] == '0'; }();

template <class T> bool rd(const std::vector<uint8_t>& f, size_t& o, T& v) {
    if (o + sizeof(T) > f.size()) return false;
    std::memcpy(&v, f.data() + o, sizeof(T));
    o += sizeof(T);
    return true;
}

bool read_rows(const std::vector<uint8_t>& f, size_t& o, std::vector<Row>& rows) {
    uint32_t n = 0;
    if (!rd(f, o, n)) return false;
    for (uint32_t i = 0; i < n; i++) {
        Row r{};
        if (!rd(f, o, r.kind) || !rd(f, o, r.shape) || !rd(f, o, r.keylen) || !rd(f, o, r.vt) || !rd(f, o, r.count) ||
            !rd(f, o, r.probe_off) || !rd(f, o, r.probelen) || !rd(f, o, r.flags) || o + kKey + kProbe > f.size()) return false;
        std::memcpy(r.key, f.data() + o, kKey); o += kKey;
        std::memcpy(r.probe, f.data() + o, kProbe); o += kProbe;
        if (r.keylen > kKey || r.probelen > kProbe) return false;
        r.file = int(g_files.size());
        rows.push_back(r);
    }
    return true;
}

bool load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    size_t o = 0;
    uint32_t ver = 0;
    File fl{};
    fl.path = path;
    if (f.size() < 8 || std::memcmp(f.data(), "DFAC", 4) != 0) return false;
    o = 4;
    if (!rd(f, o, ver) || ver != 1 || !rd(f, o, fl.mx) || !rd(f, o, fl.my) || o + 256 > f.size()) return false;
    std::memcpy(fl.table, f.data() + o, 256); o += 256;
    std::vector<Row> rows;
    if (!read_rows(f, o, rows)) return false;
    if (o + 4 <= f.size() && std::memcmp(f.data() + o, "BROW", 4) == 0) {   // the rows for a build with brows and soft edges, in place of the ones above
        o += 4; rows.clear();
        if (!rd(f, o, fl.bx) || !rd(f, o, fl.by) || o + 256 > f.size()) return false;
        std::memcpy(fl.brows, f.data() + o, 256); o += 256;
        if (!read_rows(f, o, rows)) return false;
    }
    g_files.push_back(fl);
    for (const Row& r : rows) { g_by_draw[(uint64_t(r.vt) << 32) | r.count].push_back(int(g_rows.size())); g_rows.push_back(r); }
    std::fprintf(stderr, "[DRAW_VARIANT] %s: %u draws\n", path.c_str(), unsigned(rows.size()));
    return true;
}

bool fits(uint8_t* rdram, const GeState& st, int count, const Row& r) {
    const uint32_t va = st.vertex_addr;
    return r.vt == (st.vertex_type & 0xFFFFFFu) && r.count == uint32_t(count) && std::memcmp(rdram + psp_off(va), r.key, r.keylen) == 0 &&
           (r.probelen == 0 || std::memcmp(rdram + psp_off(va + r.probe_off), r.probe, r.probelen) == 0);
}

int match(uint8_t* rdram, const GeState& st, int count) {
    const auto rows = g_by_draw.find((uint64_t(st.vertex_type & 0xFFFFFFu) << 32) | uint32_t(count));
    if (rows == g_by_draw.end()) return -1;
    int& known = g_va_row.try_emplace(st.vertex_addr, -1).first->second;
    if (known >= 0 && fits(rdram, st, count, g_rows[size_t(known)])) return known;
    for (int i : rows->second)
        if (fits(rdram, st, count, g_rows[size_t(i)])) return known = i;
    return known = -1;
}

// the marker texel of the bound texture (8-bit indexed; swizzled or not) -> shape, or 0
int read_shape(uint8_t* rdram, const GeState& st, uint32_t mx, uint32_t my, const uint8_t* table) {
    if (st.tex_format != 5) return 0;
    const uint32_t bufw = st.tex_bufw[0] & 0xFFFFu;
    const uint32_t base = (st.tex_addr[0] & 0xFFFFFFu) | (((st.tex_bufw[0] >> 16) & 0xFFu) << 24);
    if (bufw == 0 || mx >= bufw) return 0;
    uint32_t off;
    if (st.tex_mode & 1u)   // swizzled: 16-byte x 8-row blocks
        off = ((my / 8u) * (bufw / 16u) + mx / 16u) * 128u + (my % 8u) * 16u + mx % 16u;
    else
        off = my * bufw + mx;
    const uint8_t s = table[rdram[psp_off(base + off)]];
    return s == 0xFF ? 0 : s;
}

}  // namespace

void psp_draw_variant_add(const std::string& path) {
    for (const File& f : g_files) if (f.path == path) return;
    if (!load(path)) std::fprintf(stderr, "[DRAW_VARIANT] %s: not a usable .face file (ignored)\n", path.c_str());
}

bool psp_draw_variant_any() { return !g_rows.empty(); }

PspDrawVariant psp_draw_variant(uint8_t* rdram, int count) {
    using V = PspDrawVariant;
    if (g_rows.empty() || g_off) return V::Draw;
    const GeState& st = ge_get_state();
    if (st.index_addr != 0 && ge_vtype_idx(st.vertex_type) != GE_VTYPE_IDX_NONE) return V::Draw;
    const int ri = match(rdram, st, count);
    if (ri < 0) return V::Draw;
    const Row& r = g_rows[size_t(ri)];
    if (r.kind == 0) {
        const File& fl = g_files[size_t(r.file)];
        const int s = (r.flags & 2) ? 0 : read_shape(rdram, st, fl.mx, fl.my, fl.table), b = (r.flags & 2) ? 0 : read_shape(rdram, st, fl.bx, fl.by, fl.brows);
        if (g_log && b != g_brow) std::fprintf(stderr, "[DRAW_VARIANT] brow %d -> %d (va %08X)\n", g_brow, b, st.vertex_addr);
        g_brow = b;
        if (g_log && s != g_shape) std::fprintf(stderr, "[DRAW_VARIANT] shape %d -> %d (va %08X)\n", g_shape, s, st.vertex_addr);
        g_shape = s;
    } else if (r.kind == 1 && r.shape != (g_force >= 0 ? g_force : g_shape)) {
        return V::Skip;
    } else if (r.kind == 3 && r.shape != (g_force_brow >= 0 ? g_force_brow : g_brow)) {
        return V::Skip;
    }
    return (r.flags & 1) && !g_soft_off ? V::Soft : V::Draw;
}
