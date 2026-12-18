// psp_draw_variant.cpp — one variant of a model's alternative draws at a time (see psp_draw_variant.h; file format:
// games/dissidia/tools/ntmod/mouth.py write_face).
#include "psp_draw_variant.h"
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
    uint8_t kind, shape;   // kind 0: shows the marker texture; 1: a variant (mouth copy) of `shape`
    uint16_t keylen, probelen;
    uint32_t vt, count, probe_off;
    uint8_t key[kKey], probe[kProbe];
    int file;
};
struct File { std::string path; uint16_t mx, my; uint8_t table[256]; };

std::vector<File> g_files;
std::vector<Row> g_rows;
std::unordered_map<uint32_t, int> g_va_row;   // vertex address -> row (-1 none), checked again on every use
int g_shape = 0;                               // the shape the last marker draw read
const bool g_log = std::getenv("PSPRECOMP_DRAW_VARIANT_LOG") != nullptr;
const bool g_off = [] { const char* e = std::getenv("PSPRECOMP_DRAW_VARIANT"); return e && e[0] == '0'; }();
const int g_force = [] { const char* e = std::getenv("PSPRECOMP_DRAW_VARIANT_SHAPE"); return e ? std::atoi(e) : -1; }();   // test: always this shape

template <class T> bool rd(const std::vector<uint8_t>& f, size_t& o, T& v) {
    if (o + sizeof(T) > f.size()) return false;
    std::memcpy(&v, f.data() + o, sizeof(T));
    o += sizeof(T);
    return true;
}

bool load(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    size_t o = 0;
    uint32_t ver = 0, n = 0;
    File fl;
    fl.path = path;
    if (f.size() < 8 || std::memcmp(f.data(), "DFAC", 4) != 0) return false;
    o = 4;
    if (!rd(f, o, ver) || ver != 1 || !rd(f, o, fl.mx) || !rd(f, o, fl.my) || o + 256 > f.size()) return false;
    std::memcpy(fl.table, f.data() + o, 256); o += 256;
    if (!rd(f, o, n)) return false;
    std::vector<Row> rows;
    for (uint32_t i = 0; i < n; i++) {
        Row r{}; uint16_t pad = 0;
        if (!rd(f, o, r.kind) || !rd(f, o, r.shape) || !rd(f, o, r.keylen) || !rd(f, o, r.vt) || !rd(f, o, r.count) ||
            !rd(f, o, r.probe_off) || !rd(f, o, r.probelen) || !rd(f, o, pad) || o + kKey + kProbe > f.size()) return false;
        std::memcpy(r.key, f.data() + o, kKey); o += kKey;
        std::memcpy(r.probe, f.data() + o, kProbe); o += kProbe;
        if (r.keylen > kKey || r.probelen > kProbe) return false;
        r.file = int(g_files.size());
        rows.push_back(r);
    }
    g_files.push_back(fl);
    g_rows.insert(g_rows.end(), rows.begin(), rows.end());
    std::fprintf(stderr, "[DRAW_VARIANT] %s: %u draws\n", path.c_str(), n);
    return true;
}

bool fits(uint8_t* rdram, const GeState& st, int count, const Row& r) {
    const uint32_t va = st.vertex_addr;
    return r.vt == (st.vertex_type & 0xFFFFFFu) && r.count == uint32_t(count) && std::memcmp(rdram + psp_off(va), r.key, r.keylen) == 0 &&
           (r.probelen == 0 || std::memcmp(rdram + psp_off(va + r.probe_off), r.probe, r.probelen) == 0);
}

int match(uint8_t* rdram, const GeState& st, int count) {
    auto it = g_va_row.find(st.vertex_addr);
    if (it != g_va_row.end() && it->second >= 0 && fits(rdram, st, count, g_rows[size_t(it->second)])) return it->second;
    for (size_t i = 0; i < g_rows.size(); i++)
        if (fits(rdram, st, count, g_rows[i])) { g_va_row[st.vertex_addr] = int(i); return int(i); }
    g_va_row[st.vertex_addr] = -1;
    return -1;
}

// the marker texel of the bound texture (8-bit indexed; swizzled or not) -> shape, or 0
int read_shape(uint8_t* rdram, const GeState& st, const File& fl) {
    if (st.tex_format != 5) return 0;
    const uint32_t bufw = st.tex_bufw[0] & 0xFFFFu;
    const uint32_t base = (st.tex_addr[0] & 0xFFFFFFu) | (((st.tex_bufw[0] >> 16) & 0xFFu) << 24);
    if (bufw == 0 || fl.mx >= bufw) return 0;
    uint32_t off;
    if (st.tex_mode & 1u)   // swizzled: 16-byte x 8-row blocks
        off = ((fl.my / 8u) * (bufw / 16u) + fl.mx / 16u) * 128u + (fl.my % 8u) * 16u + fl.mx % 16u;
    else
        off = fl.my * bufw + fl.mx;
    const uint8_t s = fl.table[rdram[psp_off(base + off)]];
    return s == 0xFF ? 0 : s;
}

}  // namespace

void psp_draw_variant_add(const std::string& path) {
    for (const File& f : g_files) if (f.path == path) return;
    if (!load(path)) std::fprintf(stderr, "[DRAW_VARIANT] %s: not a usable .face file (ignored)\n", path.c_str());
}

bool psp_draw_variant_any() { return !g_rows.empty(); }

bool psp_draw_variant_skip(uint8_t* rdram, int count) {
    if (g_rows.empty() || g_off) return false;
    const GeState& st = ge_get_state();
    if (st.index_addr != 0 && ge_vtype_idx(st.vertex_type) != GE_VTYPE_IDX_NONE) return false;
    const int ri = match(rdram, st, count);
    if (ri < 0) return false;
    const Row& r = g_rows[size_t(ri)];
    if (r.kind == 0) {
        const int s = read_shape(rdram, st, g_files[size_t(r.file)]);
        if (g_log && s != g_shape) std::fprintf(stderr, "[DRAW_VARIANT] shape %d -> %d (va %08X)\n", g_shape, s, st.vertex_addr);
        g_shape = s;
        return false;
    }
    return r.shape != (g_force >= 0 ? g_force : g_shape);
}
