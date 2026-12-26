#include "psp_spike.h"
#include "psp_tex_pack.h"
#include "psp_platform.h"
#include "psp_mem_report.h"
#include "hle/psp_hle_io.h"

#include <zlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <set>
#include <cstdlib>
#include <cstring>
#include <list>
#include <filesystem>
#include <map>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace {

PspTexPackDirFn g_provider = nullptr;
PspTexPackDirsFn g_extra_provider = nullptr;

// ---- xxHash64 (stable across runs/platforms; little-endian word reads) ----
constexpr uint64_t P1 = 11400714785074694791ull, P2 = 14029467366897019727ull,
                   P3 = 1609587929392839161ull,  P4 = 9650029242287828579ull,
                   P5 = 2870177450012600261ull;
inline uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
inline uint64_t rd64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
inline uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
inline uint64_t xround(uint64_t acc, uint64_t in) { acc += in * P2; return rotl(acc, 31) * P1; }
inline uint64_t xmerge(uint64_t acc, uint64_t v) { return (acc ^ xround(0, v)) * P1 + P4; }

uint64_t xxh64(const uint8_t* p, size_t len, uint64_t seed) {
    const uint8_t* end = p + len;
    uint64_t h;
    if (len >= 32) {
        uint64_t v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        const uint8_t* lim = end - 32;
        do {
            v1 = xround(v1, rd64(p)); v2 = xround(v2, rd64(p + 8));
            v3 = xround(v3, rd64(p + 16)); v4 = xround(v4, rd64(p + 24));
            p += 32;
        } while (p <= lim);
        h = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18);
        h = xmerge(h, v1); h = xmerge(h, v2); h = xmerge(h, v3); h = xmerge(h, v4);
    } else {
        h = seed + P5;
    }
    h += len;
    while (p + 8 <= end) { h ^= xround(0, rd64(p)); h = rotl(h, 27) * P1 + P4; p += 8; }
    if (p + 4 <= end) { h ^= (uint64_t)rd32(p) * P1; h = rotl(h, 23) * P2 + P3; p += 4; }
    while (p < end) { h ^= (*p++) * P5; h = rotl(h, 11) * P1; }
    h ^= h >> 33; h *= P2; h ^= h >> 29; h *= P3; h ^= h >> 32;
    return h;
}

// ---- State ----
struct Rec {
    int w = 0, h = 0, fmt = 0, clut_fmt = -1;
    uint32_t addr = 0;
    uint64_t seen = 0;
};

struct State {
    bool inited = false;
    bool dump = false, replace = false, upscale_on = false;
    int upscale = 0;               // 2..4
    int repl_filter = 0;
    std::string dir, dump_dir, index_path;
    std::unordered_set<uint64_t> pack;       // ids with <id>.png in the pack dir (or an extra dir)
    std::unordered_map<uint64_t, std::string> extra_dir;   // ids found only in an extra dir: that dir
    std::unordered_set<uint64_t> astc;       // ids whose file is <id>.astc (no <id>.png beside it): the phone pack
    std::unordered_set<uint64_t> bad;        // replacement files that failed to load
    std::map<uint64_t, Rec> seen;            // sorted -> stable index file
    bool dirty = false;
    std::chrono::steady_clock::time_point last_flush = std::chrono::steady_clock::now();
    size_t dump_count = 0, dump_max = 50000, dumped_new = 0;
    struct UpEntry { std::vector<uint8_t> px; int w, h; };
    std::unordered_map<uint64_t, UpEntry> up_cache;
    size_t up_bytes = 0;
    size_t up_budget = 192u << 20;
    // Decoded replacement pixels (LRU), so a texture-cache miss does not re-read and re-decode the PNG on the render
    // thread (a visible hitch). PSPRECOMP_TEXPACK_CACHE_MB, default a thirty-second of the RAM, 128 to 384 MB. astc:
    // holds the .astc file itself (blocks for the GPU, issue #145) instead; px is then empty.
    struct ReplEntry { std::vector<uint8_t> px; int w, h; std::list<uint64_t>::iterator lru; std::vector<uint8_t> astc; };
    std::unordered_map<uint64_t, ReplEntry> repl_cache;
    std::list<uint64_t> repl_lru;              // front = most recently used
    size_t repl_bytes = 0;
    size_t repl_budget = 384u << 20;
    double slow_ms = 4.0;                      // log replacement loads slower than this (PSPRECOMP_TEXPACK_SLOW_MS)
};
State g;

bool is_dir(const std::string& p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool file_exists(const std::string& p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0;
}
void mkdir_p(const std::string& p) {
    for (size_t i = 1; i <= p.size(); i++)
        if (i == p.size() || p[i] == '/') psp_plat::mkdir_(p.substr(0, i).c_str(), 0755);
}

bool parse_hex16(const char* s, uint64_t* out) {
    if (std::strlen(s) != 16) return false;
    uint64_t v = 0;
    for (int i = 0; i < 16; i++) {
        char c = s[i];
        int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10
              : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) return false;
        v = (v << 4) | (uint64_t)d;
    }
    *out = v;
    return true;
}

const char* fmt_name(int f) {
    switch (f) {
    case 0: return "5650"; case 1: return "5551"; case 2: return "4444"; case 3: return "8888";
    case 4: return "CLUT4"; case 5: return "CLUT8"; case 6: return "CLUT16"; case 7: return "CLUT32";
    case 8: return "DXT1"; case 9: return "DXT3"; case 10: return "DXT5";
    }
    return "?";
}
const char* clut_name(int f) {
    switch (f) { case 0: return "5650"; case 1: return "5551"; case 2: return "4444"; case 3: return "8888"; }
    return "-";
}

void load_index() {
    FILE* f = std::fopen(g.index_path.c_str(), "r");
    if (!f) return;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        char idb[32], dims[32], fm[16], cf[16];
        unsigned addr = 0;
        unsigned long long seen = 0;
        if (std::sscanf(line, "%16s %31s %15s %15s %x %llu", idb, dims, fm, cf, &addr, &seen) < 6) continue;
        uint64_t id;
        int w, h;
        if (!parse_hex16(idb, &id) || std::sscanf(dims, "%dx%d", &w, &h) != 2) continue;
        Rec r;
        r.w = w; r.h = h; r.addr = addr; r.seen = seen;
        for (int k = 0; k <= 10; k++) if (!std::strcmp(fmt_name(k), fm)) r.fmt = k;
        r.clut_fmt = -1;
        for (int k = 0; k <= 3; k++) if (!std::strcmp(clut_name(k), cf)) r.clut_fmt = k;
        g.seen[id] = r;
    }
    std::fclose(f);
}

void init_once() {
    if (g.inited) return;
    g.inited = true;
    const char* e;
    g.dump = (e = std::getenv("PSPRECOMP_TEX_DUMP")) && e[0] == '1';
    if (const char* m = std::getenv("PSPRECOMP_TEX_DUMP_MAX")) g.dump_max = (size_t)std::strtoull(m, nullptr, 10);
    if ((e = std::getenv("PSPRECOMP_TEX_UPSCALE")) && std::strlen(e) == 5 && !std::strncmp(e, "xbrz", 4) &&
        e[4] >= '2' && e[4] <= '4') {
        g.upscale = e[4] - '0';
        g.upscale_on = true;
    }
    if ((e = std::getenv("PSPRECOMP_TEX_REPLACE_FILTER"))) {
        if (!std::strcmp(e, "linear")) g.repl_filter = 1;
        else if (!std::strcmp(e, "nearest")) g.repl_filter = 2;
    }
    bool want_replace = !((e = std::getenv("PSPRECOMP_TEX_REPLACE")) && e[0] == '0');
    if ((e = std::getenv("PSPRECOMP_TEXPACK_CACHE_MB")) && e[0]) g.repl_budget = (size_t)std::strtoull(e, nullptr, 10) << 20;
    else if (const int64_t ram = psp_mem::system_ram(); ram > 0) g.repl_budget = (size_t)std::clamp(ram / 32, int64_t(128) << 20, int64_t(384) << 20);
    if ((e = std::getenv("PSPRECOMP_TEXPACK_SLOW_MS")) && e[0]) g.slow_ms = std::atof(e);

    if ((e = std::getenv("PSPRECOMP_TEXPACK")) && e[0]) {
        g.dir = e;
    } else if (g_provider) {
        g.dir = g_provider();
    } else {
        std::string ms0 = psp_io_ms0_host_path();
        while (ms0.size() > 1 && ms0.back() == '/') ms0.pop_back();
        size_t slash = ms0.find_last_of('/');
        g.dir = (slash == std::string::npos ? std::string(".") : ms0.substr(0, slash)) + "/mods/textures";
    }
    while (g.dir.size() > 1 && g.dir.back() == '/') g.dir.pop_back();
    g.dump_dir = g.dir + "/dump";
    if ((e = std::getenv("PSPRECOMP_TEX_DUMP_DIR")) && e[0]) g.dump_dir = e;   // keep dumps out of the pack
    g.index_path = g.dir + "/textures.txt";

    if (g.dump) {
        mkdir_p(g.dump_dir);
        load_index();
        std::fprintf(stderr, "[TEXPACK] dump on: %s (cap %zu)\n", g.dump_dir.c_str(), g.dump_max);
    }
    std::vector<std::string> extra = g_extra_provider ? g_extra_provider() : std::vector<std::string>{};
    if (want_replace && (is_dir(g.dir) || !extra.empty())) {
        auto scan = [](const std::string& dir, bool main) {
            DIR* d = opendir(dir.c_str());
            if (!d) return;
            while (dirent* de = readdir(d)) {
                size_t n = std::strlen(de->d_name);
                const bool png = n == 20 && !std::strcmp(de->d_name + 16, ".png");
                const bool astc = n == 21 && !std::strcmp(de->d_name + 16, ".astc");
                if (!png && !astc) continue;
                std::string stem(de->d_name, 16);
                uint64_t id;
                if (!parse_hex16(stem.c_str(), &id)) continue;
                bool supplies = true;   // this folder is where the id is read from
                if (main) { g.pack.insert(id); g.extra_dir.erase(id); }
                else if ((supplies = g.pack.insert(id).second)) g.extra_dir[id] = dir;
                if (!supplies) continue;
                // a .png wins over an .astc of the same id in the same folder (desktop packs, a half-converted folder)
                if (png) g.astc.erase(id);
                else if (!file_exists(dir + "/" + stem + ".png")) g.astc.insert(id);
            }
            closedir(d);
        };
        scan(g.dir, true);
        for (auto& x : extra) {
            while (x.size() > 1 && x.back() == '/') x.pop_back();
            scan(x, false);
            std::fprintf(stderr, "[TEXPACK] mod folder pack %s\n", x.c_str());
        }
        g.replace = true;
        std::fprintf(stderr, "[TEXPACK] replacement pack %s: %zu texture(s)%s\n", g.dir.c_str(),
                     g.pack.size(), (g.pack.empty() && !g.dump && !g.upscale_on) ? " (empty: ids not computed)" : "");
    }
    if (g.upscale_on) std::fprintf(stderr, "[TEXPACK] built-in upscaler: %dx\n", g.upscale);
}

}  // namespace

void psp_texpack_set_dir_provider(PspTexPackDirFn fn) { g_provider = fn; }
void psp_texpack_set_extra_dirs_provider(PspTexPackDirsFn fn) { g_extra_provider = fn; }

bool psp_texpack_active() {
    init_once();
    return g.dump || g.upscale_on || (g.replace && !g.pack.empty());
}

int psp_texpack_replace_filter() { init_once(); return g.repl_filter; }

uint64_t psp_texpack_make_id(const uint8_t* raw, size_t raw_len, int fmt, int w, int h,
                             int clut_bits, const uint8_t* clut_rgba) {
    uint64_t raw_h = xxh64(raw, raw_len, 0);
    uint64_t clut_h = 0;
    if (clut_bits && clut_rgba) {
        // Only the palette entries the texels reference, as (index, RGBA).
        bool used[256] = {};
        if (clut_bits == 8) {
            for (size_t i = 0; i < raw_len; i++) used[raw[i]] = true;
        } else {
            for (size_t i = 0; i < raw_len; i++) { used[raw[i] & 15] = true; used[raw[i] >> 4] = true; }
        }
        uint8_t buf[256 * 5];
        size_t n = 0;
        for (int i = 0; i < 256; i++)
            if (used[i]) { buf[n++] = (uint8_t)i; std::memcpy(buf + n, clut_rgba + i * 4, 4); n += 4; }
        clut_h = xxh64(buf, n, 1);
    }
    uint64_t rec[5] = {raw_h, clut_h, (uint64_t)(unsigned)fmt, (uint64_t)(unsigned)w, (uint64_t)(unsigned)h};
    uint8_t b[sizeof rec];
    std::memcpy(b, rec, sizeof rec);
    return xxh64(b, sizeof b, 0x70737074u);
}

// ---------------------------------------------------------------- watches ----
namespace {
struct Watched { bool seen = false; int w = 0, h = 0; std::vector<uint8_t> rgba; };
std::mutex g_watch_mu;
std::map<uint64_t, Watched> g_watch;
std::atomic<bool> g_watch_any{false};
}  // namespace

void psp_texpack_watch(uint64_t id) {
    std::lock_guard<std::mutex> lk(g_watch_mu);
    g_watch[id];
    g_watch_any = true;
}
void psp_texpack_unwatch(uint64_t id) {
    std::lock_guard<std::mutex> lk(g_watch_mu);
    g_watch.erase(id);
    g_watch_any = !g_watch.empty();
}
bool psp_texpack_watching() { return g_watch_any.load(std::memory_order_relaxed); }
bool psp_texpack_is_watched(uint64_t id) {
    if (!g_watch_any.load(std::memory_order_relaxed)) return false;
    std::lock_guard<std::mutex> lk(g_watch_mu);
    return g_watch.count(id) != 0;
}
bool psp_texpack_watched(uint64_t id, std::vector<uint8_t>& rgba, int& w, int& h) {
    std::lock_guard<std::mutex> lk(g_watch_mu);
    auto it = g_watch.find(id);
    if (it == g_watch.end() || !it->second.seen || it->second.rgba.empty()) return false;
    rgba = it->second.rgba; w = it->second.w; h = it->second.h;
    return true;
}
void psp_texpack_watch_store(uint64_t id, const uint8_t* rgba, int w, int h) {
    std::lock_guard<std::mutex> lk(g_watch_mu);
    auto it = g_watch.find(id);
    if (it == g_watch.end()) return;
    it->second.seen = true;
    it->second.w = rgba ? w : 0; it->second.h = rgba ? h : 0;
    if (rgba) it->second.rgba.assign(rgba, rgba + size_t(w) * size_t(h) * 4); else it->second.rgba.clear();
}

// ---------------------------------------------------------------- PNG ----

namespace {
void put32be(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x);
}
void put_chunk(std::vector<uint8_t>& out, const char* type, const uint8_t* data, size_t len) {
    put32be(out, (uint32_t)len);
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    if (len) out.insert(out.end(), data, data + len);
    uLong crc = crc32(0, out.data() + start, (uInt)(4 + len));
    put32be(out, (uint32_t)crc);
}
inline int paeth(int a, int b, int c) {
    int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}
}  // namespace

bool psp_png_encode_rgba(const char* path, const uint8_t* rgba, int w, int h) {
    if (w <= 0 || h <= 0) return false;
    // Sub filter per row: cheap and noticeably smaller than filter 0 for textures.
    const size_t rb = (size_t)w * 4;
    std::vector<uint8_t> raw((rb + 1) * h);
    for (int y = 0; y < h; y++) {
        uint8_t* d = raw.data() + (size_t)y * (rb + 1);
        const uint8_t* s = rgba + (size_t)y * rb;
        d[0] = 1;
        for (size_t i = 0; i < rb; i++) d[1 + i] = (uint8_t)(s[i] - (i >= 4 ? s[i - 4] : 0));
    }
    uLongf clen = compressBound((uLong)raw.size());
    std::vector<uint8_t> comp(clen);
    if (compress2(comp.data(), &clen, raw.data(), (uLong)raw.size(), 6) != Z_OK) return false;
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    uint8_t ihdr[13];
    ihdr[0] = w >> 24; ihdr[1] = w >> 16; ihdr[2] = w >> 8; ihdr[3] = w;
    ihdr[4] = h >> 24; ihdr[5] = h >> 16; ihdr[6] = h >> 8; ihdr[7] = h;
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    put_chunk(out, "IHDR", ihdr, 13);
    put_chunk(out, "IDAT", comp.data(), clen);
    put_chunk(out, "IEND", nullptr, 0);
    std::string tmp = std::string(path) + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) { std::remove(tmp.c_str()); return false; }
    return std::rename(tmp.c_str(), path) == 0;
}

bool psp_png_decode_rgba(const uint8_t* d, size_t len, std::vector<uint8_t>& rgba, int& W, int& H,
                         std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (len < 8 || std::memcmp(d, sig, 8)) return fail("not a PNG");
    size_t pos = 8;
    uint32_t w = 0, h = 0;
    int depth = 0, ctype = -1, interlace = 0;
    std::vector<uint8_t> idat, plte, trns;
    bool seen_end = false;
    while (pos + 12 <= len && !seen_end) {
        uint32_t clen = (d[pos] << 24) | (d[pos + 1] << 16) | (d[pos + 2] << 8) | d[pos + 3];
        const uint8_t* type = d + pos + 4;
        const uint8_t* body = d + pos + 8;
        if ((size_t)clen > len - pos - 12) return fail("truncated chunk");
        if (!std::memcmp(type, "IHDR", 4) && clen >= 13) {
            w = (body[0] << 24) | (body[1] << 16) | (body[2] << 8) | body[3];
            h = (body[4] << 24) | (body[5] << 16) | (body[6] << 8) | body[7];
            depth = body[8]; ctype = body[9]; interlace = body[12];
        } else if (!std::memcmp(type, "PLTE", 4)) plte.assign(body, body + clen);
        else if (!std::memcmp(type, "tRNS", 4)) trns.assign(body, body + clen);
        else if (!std::memcmp(type, "IDAT", 4)) idat.insert(idat.end(), body, body + clen);
        else if (!std::memcmp(type, "IEND", 4)) seen_end = true;
        pos += 12 + clen;
    }
    if (!w || !h || w > 16384 || h > 16384 || (uint64_t)w * h * 4 > (256u << 20)) return fail("bad size");
    if (interlace) return fail("interlaced PNG not supported (re-save without Adam7)");
    int ch;
    switch (ctype) { case 0: ch = 1; break; case 2: ch = 3; break; case 3: ch = 1; break;
                     case 4: ch = 2; break; case 6: ch = 4; break; default: return fail("bad colour type"); }
    if (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16) return fail("bad depth");
    if (ctype == 3 && plte.empty()) return fail("missing PLTE");
    const size_t bits_pp = (size_t)ch * depth;
    const size_t rb = (w * bits_pp + 7) / 8;
    const size_t bpp = std::max<size_t>(1, bits_pp / 8);
    const size_t expect = (rb + 1) * h;
    std::vector<uint8_t> raw(expect);
    uLongf dl = (uLongf)expect;
    if (uncompress(raw.data(), &dl, idat.data(), (uLong)idat.size()) != Z_OK || dl != expect)
        return fail("IDAT inflate failed");
    // Unfilter in place.
    for (uint32_t y = 0; y < h; y++) {
        uint8_t* row = raw.data() + (size_t)y * (rb + 1);
        const uint8_t* prev = y ? row - (rb + 1) + 1 : nullptr;
        uint8_t ft = row[0];
        uint8_t* p = row + 1;
        for (size_t i = 0; i < rb; i++) {
            int a = i >= bpp ? p[i - bpp] : 0, b = prev ? prev[i] : 0, c = (prev && i >= bpp) ? prev[i - bpp] : 0;
            int add = 0;
            switch (ft) {
            case 0: break; case 1: add = a; break; case 2: add = b; break;
            case 3: add = (a + b) >> 1; break; case 4: add = paeth(a, b, c); break;
            default: return fail("bad filter");
            }
            p[i] = (uint8_t)(p[i] + add);
        }
    }
    rgba.assign((size_t)w * h * 4, 0);
    auto sample = [&](const uint8_t* p, size_t idx) -> int {   // idx-th sample in the row, raw value
        if (depth == 8) return p[idx];
        if (depth == 16) return (p[idx * 2] << 8) | p[idx * 2 + 1];
        size_t bit = idx * depth;
        return (p[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1);
    };
    const int maxv = (1 << depth) - 1;
    auto to8 = [&](int v) -> uint8_t { return depth == 8 ? (uint8_t)v : (uint8_t)((v * 255 + maxv / 2) / maxv); };
    int trns_gray = -1, trns_rgb[3] = {-1, -1, -1};
    if (ctype == 0 && trns.size() >= 2) trns_gray = (trns[0] << 8) | trns[1];
    if (ctype == 2 && trns.size() >= 6) for (int k = 0; k < 3; k++) trns_rgb[k] = (trns[k * 2] << 8) | trns[k * 2 + 1];
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* p = raw.data() + (size_t)y * (rb + 1) + 1;
        uint8_t* o = rgba.data() + (size_t)y * w * 4;
        for (uint32_t x = 0; x < w; x++, o += 4) {
            switch (ctype) {
            case 0: { int v = sample(p, x); o[0] = o[1] = o[2] = to8(v); o[3] = (v == trns_gray) ? 0 : 255; break; }
            case 2: { int r = sample(p, x * 3), gg = sample(p, x * 3 + 1), b = sample(p, x * 3 + 2);
                      o[0] = to8(r); o[1] = to8(gg); o[2] = to8(b);
                      o[3] = (r == trns_rgb[0] && gg == trns_rgb[1] && b == trns_rgb[2]) ? 0 : 255; break; }
            case 3: { size_t i = (size_t)sample(p, x);
                      if (i * 3 + 2 < plte.size()) { o[0] = plte[i * 3]; o[1] = plte[i * 3 + 1]; o[2] = plte[i * 3 + 2]; }
                      o[3] = i < trns.size() ? trns[i] : 255; break; }
            case 4: { uint8_t v = to8(sample(p, x * 2)); o[0] = o[1] = o[2] = v; o[3] = to8(sample(p, x * 2 + 1)); break; }
            case 6: o[0] = to8(sample(p, x * 4)); o[1] = to8(sample(p, x * 4 + 1));
                    o[2] = to8(sample(p, x * 4 + 2)); o[3] = to8(sample(p, x * 4 + 3)); break;
            }
        }
    }
    W = (int)w; H = (int)h;
    return true;
}

// ----------------------------------------------------- pack operations ----

namespace {
// Decoded-PNG LRU shared by the id packs and the PPSSPP packs (cache id = the texture id, or a hash of the file name).
// ---- Asynchronous decode (render thread never blocks on a PNG) ----
// psp_texpack_set_async(true): a replacement that is not in the decoded cache is read + decoded on a small worker pool and the
// lookup answers "no replacement yet" (the caller shows the game's own texture and remembers psp_texpack_take_pending()); the
// finished image is handed over by the next lookup of the same id. repl_cache itself stays render-thread only.
struct AsyncDone { std::vector<uint8_t> px; int w = 0, h = 0; bool ok = false; std::string err; double ms = 0; size_t fsz = 0; std::vector<uint8_t> astc; };
// What the caller can take as GPU blocks: an .astc file is kept compressed (not decoded) when the GPU samples ASTC and
// the file needs no mip levels it does not have; the rule is the texture binder's own (psp_ge_texture.cpp: mips when
// the replacement is more than 2x the original, or with anisotropic filtering).
struct Want { bool astc = false; int orig_w = 0, orig_h = 0; bool mips_always = false; int max_w = 0; };
struct AsyncJob { uint64_t id; std::string path; Want want; };
std::atomic<bool> g_gpu_astc{false};

bool astc_usable(const PspAstcLevels& L, const Want& w) {
    if (L.levels > 1) return true;
    return !w.mips_always && L.w <= 2 * w.orig_w && L.h <= 2 * w.orig_h;
}
struct Async {
    std::mutex mu; std::condition_variable cv;
    std::deque<AsyncJob> q; std::unordered_set<uint64_t> inflight;
    std::unordered_map<uint64_t, AsyncDone> done;
    bool started = false;
};
std::atomic<bool> g_async_on{false};
Async* g_async = nullptr;
thread_local uint64_t t_pending = 0;

// Half the size: the mean of each four pixels, colours weighted by their alpha.
void halve(std::vector<uint8_t>& px, int& w, int& h) {
    const int nw = w / 2, nh = h / 2;
    std::vector<uint8_t> out((size_t)nw * nh * 4);
    for (int y = 0; y < nh; y++) {
        const uint8_t* a = px.data() + (size_t)y * 2 * w * 4;
        const uint8_t* b = a + (size_t)w * 4;
        uint8_t* to = out.data() + (size_t)y * nw * 4;
        for (int x = 0; x < nw; x++, a += 8, b += 8, to += 4) {
            const uint32_t sum = (uint32_t)a[3] + a[7] + b[3] + b[7];
            for (int c = 0; c < 3; c++)
                to[c] = sum ? (uint8_t)((a[c] * a[3] + a[4 + c] * a[7] + b[c] * b[3] + b[4 + c] * b[7] + sum / 2) / sum) : 0;
            to[3] = (uint8_t)((sum + 2) / 4);
        }
    }
    px.swap(out); w = nw; h = nh;
}

bool read_decode(const std::string& path, AsyncDone& d, const Want& want = Want{}) {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<uint8_t> file;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fseek(f, 0, SEEK_END);
        long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (n > 0) { file.resize((size_t)n); if (std::fread(file.data(), 1, file.size(), f) != file.size()) file.clear(); }
        std::fclose(f);
    }
    d.err = "unreadable"; d.fsz = file.size();
    if (want.astc && psp_astc_is(file.data(), file.size())) {
        PspAstcLevels L;
        if (psp_astc_levels(file.data(), file.size(), L, &d.err) && astc_usable(L, want)) {
            if (L.tail_bad) std::fprintf(stderr, "[TEXPACK] %s: its mip levels are damaged (level 0 used)\n", path.c_str());
            d.w = L.w; d.h = L.h; d.astc = std::move(file); d.ok = true;
            d.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            return true;
        }
    }
    d.ok = !file.empty() && (psp_astc_is(file.data(), file.size()) ? psp_astc_decode_rgba(file.data(), file.size(), d.px, d.w, d.h, &d.err)
                                                                   : psp_png_decode_rgba(file.data(), file.size(), d.px, d.w, d.h, &d.err));
    if (d.ok && want.max_w > 0)
        while (d.w > want.max_w && d.h > 1) halve(d.px, d.w, d.h);
    d.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return d.ok;
}

void async_worker() {
    Async* a = g_async;
    for (;;) {
        AsyncJob j;
        {
            std::unique_lock<std::mutex> lk(a->mu);
            a->cv.wait(lk, [&] { return !a->q.empty(); });
            j = std::move(a->q.front()); a->q.pop_front();
        }
        AsyncDone d;
        read_decode(j.path, d, j.want);
        std::lock_guard<std::mutex> lk(a->mu);
        a->inflight.erase(j.id);
        a->done[j.id] = std::move(d);
    }
}

void async_start() {
    if (g_async) return;
    g_async = new Async();   // (leaked: workers outlive static destruction)
    int n = 2;
    if (const char* e = std::getenv("PSPRECOMP_TEXPACK_THREADS")) n = std::max(1, std::min(8, std::atoi(e)));
    for (int i = 0; i < n; i++) std::thread(async_worker).detach();
}

// A cached .astc kept as blocks, asked for as pixels (the caller cannot take blocks this time): decoded here, on this thread.
bool astc_to_rgba(const std::vector<uint8_t>& f, std::vector<uint8_t>& rgba, int& w, int& h) {
    std::string err;
    return psp_astc_decode_rgba(f.data(), f.size(), rgba, w, h, &err);
}

// Decoded-PNG LRU shared by the id packs and the PPSSPP packs (cache id = the texture id, or a hash of the file name).
// With want.astc an .astc file may come back as blocks (out.astc, out.rgba empty).
bool load_cached(uint64_t id, const std::string& path, PspTexReplacement& out, const Want& want) {
    out.rgba.clear(); out.astc.clear();
    if (auto c = g.repl_cache.find(id); c != g.repl_cache.end()) {
        g.repl_lru.splice(g.repl_lru.begin(), g.repl_lru, c->second.lru);
        out.w = c->second.w; out.h = c->second.h;
        if (c->second.astc.empty()) { out.rgba = c->second.px; return true; }
        if (want.astc) {   // (the rule again: the mips this caller needs may have changed, e.g. anisotropic filtering turned on)
            PspAstcLevels L; std::string err;
            if (psp_astc_levels(c->second.astc.data(), c->second.astc.size(), L, &err) && astc_usable(L, want)) { out.astc = c->second.astc; return true; }
        }
        return astc_to_rgba(c->second.astc, out.rgba, out.w, out.h);
    }
    AsyncDone d;
    bool have = false;
    if (g_async_on.load(std::memory_order_relaxed)) {
        async_start();
        std::lock_guard<std::mutex> lk(g_async->mu);
        if (auto it = g_async->done.find(id); it != g_async->done.end()) { d = std::move(it->second); g_async->done.erase(it); have = true; }
        else {
            if (g.bad.count(id)) return false;
            if (g_async->inflight.insert(id).second) { g_async->q.push_back({id, path, want}); g_async->cv.notify_one(); }
            t_pending = id;
            return false;
        }
    }
    if (!have) read_decode(path, d, want);
    if (d.ok) {
        out.w = d.w; out.h = d.h;
        const bool blocks = !d.astc.empty();
        if (d.ms >= g.slow_ms)
            std::fprintf(stderr, "[TEXPACK] slow load %s: %dx%d, %zu B %s, %.1f ms%s (cached now, %zu MB in cache)\n",
                         path.c_str(), d.w, d.h, d.fsz, blocks ? "astc (GPU)" : "file", d.ms, have ? " (worker)" : "",
                         (g.repl_bytes + d.px.size() + d.astc.size()) >> 20);
        const size_t sz = d.px.size() + d.astc.size();
        if (sz <= g.repl_budget) {
            while (g.repl_bytes + sz > g.repl_budget && !g.repl_lru.empty()) {
                auto old_it = g.repl_cache.find(g.repl_lru.back());
                g.repl_bytes -= old_it->second.px.size() + old_it->second.astc.size();
                g.repl_cache.erase(old_it);
                g.repl_lru.pop_back();
            }
            g.repl_lru.push_front(id);
            g.repl_cache[id] = State::ReplEntry{d.px, d.w, d.h, g.repl_lru.begin(), d.astc};
            g.repl_bytes += sz;
            static std::atomic<int64_t>& own = psp_mem::owner("texture pack");
            own.store((int64_t)g.repl_bytes, std::memory_order_relaxed);
        }
        if (!blocks) { out.rgba = std::move(d.px); return true; }
        if (want.astc) { out.astc = std::move(d.astc); return true; }
        return astc_to_rgba(d.astc, out.rgba, out.w, out.h);   // (a worker result made for another caller)
    }
    std::fprintf(stderr, "[TEXPACK] bad replacement %s: %s (using original)\n", path.c_str(), d.err.c_str());
    g.bad.insert(id);
    return false;
}

bool load_png_cached(uint64_t id, const std::string& path, std::vector<uint8_t>& rgba, int& w, int& h) {
    PspTexReplacement r;
    if (!load_cached(id, path, r, Want{})) return false;
    rgba = std::move(r.rgba); w = r.w; h = r.h;
    return true;
}
}  // namespace

void psp_texpack_set_async(bool on) { g_async_on.store(on, std::memory_order_relaxed); }
uint64_t psp_texpack_take_pending() { const uint64_t p = t_pending; t_pending = 0; return p; }
bool psp_texpack_pending_ready(uint64_t id) {
    if (g.repl_cache.count(id) || g.bad.count(id)) return true;
    if (!g_async) return true;
    std::lock_guard<std::mutex> lk(g_async->mu);
    return g_async->done.count(id) != 0;
}

// Files updated on disk while the game runs (psp_texpack_files_changed, any thread): applied here, on the thread that owns `g`.
namespace {
std::mutex g_changed_mu;
std::vector<std::pair<uint64_t, std::string>> g_changed;
std::atomic<bool> g_changed_any{false};
std::vector<uint64_t> g_changed_ids;   // for the texture cache (psp_texpack_take_changed_ids)
std::atomic<bool> g_changed_ids_any{false};
void apply_changed() {
    if (!g_changed_any.load(std::memory_order_acquire)) return;
    std::vector<std::pair<uint64_t, std::string>> v;
    { std::lock_guard<std::mutex> lk(g_changed_mu); v.swap(g_changed); g_changed_any = false; }
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path main_dir = fs::weakly_canonical(fs::u8path(g.dir), ec);
    // Resolve each folder once per batch: canonicalising every extra_dir entry (~900 for a large pack) for every
    // changed file hitches on Android storage.
    std::unordered_map<std::string, fs::path> canon;
    auto canon_of = [&](const std::string& s, bool* ok) -> const fs::path& {
        auto it = canon.find(s);
        if (it == canon.end()) { std::error_code e; fs::path p = fs::weakly_canonical(fs::u8path(s), e); if (e) p.clear(); it = canon.emplace(s, std::move(p)).first; }
        *ok = !it->second.empty(); return it->second;
    };
    std::unordered_set<std::string> extra_canon;   // the extra dirs the pack reads from, canonical, built on first need
    bool extra_built = false;
    for (const auto& c : v) {
        const uint64_t id = c.first;
        if (auto it = g.repl_cache.find(id); it != g.repl_cache.end()) { g.repl_bytes -= it->second.px.size() + it->second.astc.size(); g.repl_lru.erase(it->second.lru); g.repl_cache.erase(it); }
        if (auto u = g.up_cache.find(id); u != g.up_cache.end()) { g.up_bytes -= u->second.px.size(); g.up_cache.erase(u); }
        g.bad.erase(id);
        {   // the updater may have put an .astc (phone pack) or a .png there
            char stem[24]; std::snprintf(stem, sizeof stem, "/%016llx", (unsigned long long)id);
            if (file_exists(c.second + stem + ".png")) g.astc.erase(id);
            else if (file_exists(c.second + stem + ".astc")) g.astc.insert(id);
        }
        bool d_ok = false;
        const fs::path d = canon_of(c.second, &d_ok);
        if (!g.dir.empty() && !ec && d_ok && d == main_dir) { g.pack.insert(id); g.extra_dir.erase(id); }
        else if (auto xd = g.extra_dir.find(id); xd != g.extra_dir.end() || !g.pack.count(id)) {
            // an extra dir: only when it is one the pack already reads from
            if (!extra_built) {
                extra_built = true;
                std::unordered_set<std::string> raw; for (const auto& kv : g.extra_dir) raw.insert(kv.second);
                for (const auto& r : raw) { bool ok = false; const fs::path& cp = canon_of(r, &ok); if (ok) extra_canon.insert(cp.string()); }
            }
            if (d_ok && extra_canon.count(d.string())) { g.pack.insert(id); g.extra_dir[id] = c.second; }
        }
    }
    std::fprintf(stderr, "[TEXPACK] %zu updated file(s) applied while running\n", v.size());
}
}  // namespace

void psp_texpack_files_changed(const std::string& dir, const std::vector<uint64_t>& ids) {
    if (ids.empty()) return;
    { std::lock_guard<std::mutex> lk(g_changed_mu); for (uint64_t id : ids) { g_changed.push_back({id, dir}); g_changed_ids.push_back(id); } g_changed_any = true; g_changed_ids_any = true; }
    static const bool old_all = std::getenv("PSPRECOMP_TEXPACK_CHANGED_ALL") != nullptr;   // A/B: the old reload of every texture
    if (old_all) psp_texpack_editor_changed();
    // Only the textures with these ids are looked up again (psp_texpack_take_changed_ids).
}
bool psp_texpack_take_changed_ids(std::vector<uint64_t>& out) {
    {   // test only: PSPRECOMP_TEST_TEXPACK_CHURN=1 reports 64 pack files as updated every 2 s (what a pack update does while playing)
        static const bool churn = std::getenv("PSPRECOMP_TEST_TEXPACK_CHURN") != nullptr;
        static auto last = std::chrono::steady_clock::now();
        if (churn && std::chrono::steady_clock::now() - last > std::chrono::seconds(2) && !g.dir.empty()) {
            last = std::chrono::steady_clock::now();
            static size_t off = 0; std::vector<uint64_t> ids; size_t i = 0;
            for (uint64_t pid : g.pack) { if (i++ < off) continue; if (g.extra_dir.count(pid)) continue; ids.push_back(pid); if (ids.size() == 64) break; }
            off += 64; if (ids.size() < 64) off = 0;
            psp_texpack_files_changed(g.dir, ids);
        }
    }
    if (!g_changed_ids_any.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lk(g_changed_mu); out.swap(g_changed_ids); g_changed_ids.clear(); g_changed_ids_any = false;
    return !out.empty();
}

void psp_texpack_set_gpu_astc(bool on) { g_gpu_astc.store(on, std::memory_order_relaxed); }
bool psp_texpack_gpu_astc() { return g_gpu_astc.load(std::memory_order_relaxed); }

bool psp_texpack_load_replacement_ex(uint64_t id, const PspTexWant& w, PspTexReplacement& out) {
    psp_spike::Scope pf_spk_(psp_spike::P_TEXPACK);
    init_once();
    apply_changed();
    if (!g.replace || !g.pack.count(id) || g.bad.count(id)) return false;
    char name[40];
    const bool is_astc = g.astc.count(id) != 0;
    std::snprintf(name, sizeof name, is_astc ? "/%016llx.astc" : "/%016llx.png", (unsigned long long)id);
    auto xd = g.extra_dir.find(id);
    Want want;
    want.astc = is_astc && w.blocks_ok && g_gpu_astc.load(std::memory_order_relaxed);
    want.orig_w = w.orig_w; want.orig_h = w.orig_h; want.mips_always = w.mips_always; want.max_w = w.max_w;
    const bool ok = load_cached(id, (xd != g.extra_dir.end() ? xd->second : g.dir) + name, out, want);
    static const bool log_ids = std::getenv("PSPRECOMP_TEXPACK_LOG_IDS") != nullptr;   // one line per id the first time it is bound
    if (ok && log_ids) {
        static std::set<uint64_t> seen;
        if (seen.insert(id).second) std::fprintf(stderr, "[TEXPACK] id %016llx HIT %dx%d%s\n", (unsigned long long)id, out.w, out.h, out.astc.empty() ? "" : " (ASTC blocks)");
    }
    return ok;
}

bool psp_texpack_has(uint64_t id) {
    init_once();
    apply_changed();
    return g.replace && g.pack.count(id) && !g.bad.count(id);
}

bool psp_texpack_load_replacement(uint64_t id, std::vector<uint8_t>& rgba, int& w, int& h) {
    PspTexReplacement r;
    if (!psp_texpack_load_replacement_ex(id, PspTexWant{}, r)) return false;
    rgba = std::move(r.rgba); w = r.w; h = r.h;
    return true;
}

namespace { PspTexEditBaseFn g_edit_base; uint32_t g_edit_base_stamp = 0; }   // the render thread's, only set while the editor runs
void psp_texpack_set_edit_base(uint32_t stamp, PspTexEditBaseFn get) { g_edit_base_stamp = get ? (stamp ? stamp : 1u) : 0u; g_edit_base = std::move(get); }
uint32_t psp_texpack_edit_base_stamp() { return g_edit_base_stamp; }
const uint8_t* psp_texpack_edit_base(int& w, int& h) { w = h = 0; return g_edit_base ? g_edit_base(w, h) : nullptr; }

// Any thread: reads + decodes the main pack's file now (no cache, no async worker), for one-off users off the render thread.
// shortcut: reads g.dir/g.replace without the render thread's lock and only the main pack dir; fine once the pack is set up.
bool psp_texpack_read_replacement_now(uint64_t id, std::vector<uint8_t>& rgba, int& w, int& h) {
    if (!g.replace || g.dir.empty()) return false;
    char name[40];
    for (const char* ext : {"png", "astc"}) {   // .png wins over .astc, as in load_index
        std::snprintf(name, sizeof name, "/%016llx.%s", (unsigned long long)id, ext);
        AsyncDone d;
        if (file_exists(g.dir + name) && read_decode(g.dir + name, d)) { rgba = std::move(d.px); w = d.w; h = d.h; return true; }
    }
    return false;
}

// ------------------------------------------------------- PPSSPP compatibility ----

namespace {
constexpr uint32_t X32P1 = 2654435761u, X32P2 = 2246822519u, X32P3 = 3266489917u, X32P4 = 668265263u, X32P5 = 374761393u;
inline uint32_t rotl32(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }
inline uint32_t x32round(uint32_t acc, uint32_t in) { return rotl32(acc + in * X32P2, 13) * X32P1; }
}  // namespace

uint32_t psp_texpack_xxh32(const uint8_t* p, size_t len, uint32_t seed) {
    const uint8_t* end = p + len;
    uint32_t h;
    if (len >= 16) {
        uint32_t v1 = seed + X32P1 + X32P2, v2 = seed + X32P2, v3 = seed, v4 = seed - X32P1;
        const uint8_t* lim = end - 16;
        do {
            v1 = x32round(v1, rd32(p)); v2 = x32round(v2, rd32(p + 4));
            v3 = x32round(v3, rd32(p + 8)); v4 = x32round(v4, rd32(p + 12));
            p += 16;
        } while (p <= lim);
        h = rotl32(v1, 1) + rotl32(v2, 7) + rotl32(v3, 12) + rotl32(v4, 18);
    } else {
        h = seed + X32P5;
    }
    h += (uint32_t)len;
    while (p + 4 <= end) { h += rd32(p) * X32P3; h = rotl32(h, 17) * X32P4; p += 4; }
    while (p < end) { h += (*p++) * X32P5; h = rotl32(h, 11) * X32P1; }
    h ^= h >> 15; h *= X32P2; h ^= h >> 13; h *= X32P3; h ^= h >> 16;
    return h;
}

namespace {
struct Pp {
    bool tried = false, on = false, ignore_addr = false, log = false;
    int kind = 2;                                  // hash = xxh64 (2) | xxh32 (1) | quick (3)
    std::unordered_map<std::string, std::string> files;   // 24 hex chars (lowercase) -> path relative to the pack folder
    std::unordered_multimap<std::string, std::string> by_content, by_key;   // diagnostics only: last 8 / first 16 hex chars -> name
    uint64_t lookups = 0, hits = 0, logged = 0;
};
Pp pp;

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) a++;
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }

void pp_init() {
    if (pp.tried) return;
    pp.tried = true;
    init_once();
    const char* e = std::getenv("PSPRECOMP_TEX_PPSSPP");
    if ((e && e[0] == '0') || !g.replace) return;
    pp.log = (e = std::getenv("PSPRECOMP_TEXPACK_LOG")) && e[0] == '1';
    FILE* f = std::fopen((g.dir + "/textures.ini").c_str(), "r");
    if (!f) return;
    char line[2048];
    std::string section;
    while (std::fgets(line, sizeof line, f)) {
        std::string l = trim(line);
        if (l.empty() || l[0] == '#' || l[0] == ';') continue;
        if (l[0] == '[') { section = lower(l); continue; }
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string k = lower(trim(l.substr(0, eq))), v = trim(l.substr(eq + 1));
        if (section == "[options]") {
            if (k == "hash") { std::string hv = lower(v); pp.kind = hv == "xxh32" ? 1 : hv == "xxh64" ? 2 : hv == "quick" ? 3 : 0; }
            else if (k == "ignoreaddress") pp.ignore_addr = lower(v) == "true" || v == "1";
        } else if (section == "[hashes]") {
            if (k.size() != 24 && !(k.size() > 24 && k[24] == '_')) continue;   // level>0 (mip) entries are not used
            if (k.size() != 24) continue;
            if (lower(v).size() < 5 || lower(v).compare(lower(v).size() - 4, 4, ".png") != 0) continue;
            for (auto& c : v) if (c == '\\') c = '/';
            pp.files.emplace(k, v);
        }
    }
    std::fclose(f);
    if (pp.kind == 0) {
        std::fprintf(stderr, "[TEXPACK] %s/textures.ini uses an unknown hash: PPSSPP compatibility off\n", g.dir.c_str());
        return;
    }
    if (pp.kind == 3) pp.ignore_addr = false;   // PPSSPP refuses ignoreAddress with the quick hash; the wildcard keys do the job
    // Packs list textures they do not ship: drop them now so a lookup does not report a hit and then fail to load. Uses
    // one directory listing instead of an fopen per entry (about 1 ms each on Android shared storage); a name the
    // listing lacks still gets the fopen check.
    std::unordered_set<std::string> present;
    {
        std::vector<std::string> todo{""};
        while (!todo.empty()) {
            const std::string rel = todo.back();
            todo.pop_back();
            DIR* d = opendir((rel.empty() ? g.dir : g.dir + "/" + rel).c_str());
            if (!d) continue;
            while (dirent* de = readdir(d)) {
                const std::string n = de->d_name;
                if (n == "." || n == "..") continue;
                const std::string r = rel.empty() ? n : rel + "/" + n;
                bool is_dir;
#ifdef _WIN32
                struct stat st;   // no d_type on Windows
                is_dir = ::stat((g.dir + "/" + r).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#else
                is_dir = de->d_type == DT_DIR;
#endif
                if (is_dir) todo.push_back(r);
                else present.insert(r);
            }
            closedir(d);
        }
    }
    size_t dangling = 0;
    for (auto it = pp.files.begin(); it != pp.files.end();) {
        bool ok = present.count(it->second) != 0;
        if (!ok) {
            FILE* t = std::fopen((g.dir + "/" + it->second).c_str(), "rb");
            if (t) { std::fclose(t); ok = true; }
        }
        if (ok) ++it;
        else { it = pp.files.erase(it); dangling++; }
    }
    if (dangling) std::fprintf(stderr, "[TEXPACK] %zu pack entr%s to a file the pack does not contain (ignored)\n", dangling, dangling == 1 ? "y points" : "ies point");
    pp.on = !pp.files.empty();
    for (auto& kv : pp.files) {
        pp.by_content.emplace(kv.first.substr(16), kv.first);
        pp.by_key.emplace(kv.first.substr(8, 8), kv.first);
    }
    if (pp.on)
        std::fprintf(stderr, "[TEXPACK] PPSSPP-style pack %s: %zu texture(s), hash=%s%s\n", g.dir.c_str(), pp.files.size(),
                     pp.kind == 2 ? "xxh64" : pp.kind == 3 ? "quick" : "xxh32", pp.ignore_addr ? ", ignoreAddress" : "");
}

int fmt_bpp(int fmt) {
    switch (fmt) {
    case 0: case 1: case 2: case 6: return 16;
    case 3: case 7: return 32;
    case 4: return 4;
    case 5: return 8;
    }
    return 0;
}
}  // namespace

// PPSSPP's StableQuickTexHash (the SSE2 / NEON path): 16-byte aligned data whose size is a multiple of 64 goes through
// a lane mixer, anything else through a plain add/xor over 32-bit words. `aligned` = the guest address is 16-aligned.
uint32_t psp_texpack_quick_hash(const uint8_t* p, size_t size, bool aligned) {
    uint32_t check = 0;
    if (aligned && (size & 0x3f) == 0) {
        uint16_t cur[8] = {}, cur2[8] = {0xc00b, 0x9bd9, 0x4b73, 0xb651, 0x4d9b, 0x4309, 0x0083, 0x0001};
        auto ld16 = [](const uint8_t* q, int j) { return (uint16_t)(q[2 * j] | (q[2 * j + 1] << 8)); };
        auto ld32 = [](const uint8_t* q, int j) { uint32_t v; std::memcpy(&v, q + 4 * j, 4); return v; };
        auto st32 = [](uint16_t* c, int j, uint32_t v) { c[2 * j] = (uint16_t)v; c[2 * j + 1] = (uint16_t)(v >> 16); };
        auto ld32c = [](const uint16_t* c, int j) { return (uint32_t)c[2 * j] | ((uint32_t)c[2 * j + 1] << 16); };
        for (size_t i = 0; i < size; i += 64) {
            const uint8_t *p0 = p + i, *p1 = p + i + 16, *p2 = p + i + 32, *p3 = p + i + 48;
            for (int j = 0; j < 8; j++) cur[j] = (uint16_t)(cur[j] + (uint16_t)(ld16(p0, j) * cur2[j]));
            for (int j = 0; j < 4; j++) st32(cur, j, ld32c(cur, j) ^ ld32(p1, j));
            for (int j = 0; j < 4; j++) st32(cur, j, ld32c(cur, j) + ld32(p2, j));
            for (int j = 0; j < 8; j++) cur[j] = (uint16_t)(cur[j] ^ (uint16_t)(ld16(p3, j) * cur2[j]));
            for (int j = 0; j < 8; j++) cur2[j] = (uint16_t)(cur2[j] + 0x2455);
        }
        for (int j = 0; j < 4; j++) check += ld32c(cur, j) + ld32c(cur2, j);
    } else {
        for (size_t i = 0; i < size / 8; i++) {
            uint32_t a, b; std::memcpy(&a, p + 8 * i, 4); std::memcpy(&b, p + 8 * i + 4, 4);
            check += a; check ^= b;
        }
    }
    return check;
}

uint32_t psp_texpack_ppsspp_content_hash(const uint8_t* mem, size_t mem_len, int fmt, int w, int h, int bufw, int kind, uint32_t guest_addr) {
    const int bpp = fmt_bpp(fmt);
    if (!bpp || w <= 0 || h <= 0 || bufw <= 0) return 0;
    auto hash = [&](const uint8_t* p, size_t n) -> uint32_t {
        if (kind == 3) return psp_texpack_quick_hash(p, n, (((uintptr_t)(p - mem) + guest_addr) & 0xf) == 0);
        return kind == 1 ? psp_texpack_xxh32(p, n, 0xBACD7814u) : (uint32_t)xxh64(p, n, 0xBACD7814ull);
    };
    if (bufw <= w) {
        const size_t total = (size_t)bufw * h + (size_t)(w - bufw);
        const size_t bytes = (size_t)bpp * total / 8;
        return bytes <= mem_len ? hash(mem, bytes) : 0;
    }
    const size_t per_line = (size_t)bpp * w / 8, stride = (size_t)bpp * bufw / 8;
    if (stride * (size_t)(h - 1) + per_line > mem_len) return 0;
    uint32_t result = 0;
    for (int y = 0; y < h; y++) result = (result * 11) ^ hash(mem + (size_t)y * stride, per_line);
    return result;
}

bool psp_texpack_ppsspp_active() { pp_init(); return pp.on; }

std::string psp_texpack_ppsspp_key(const PspPpssppTex& t) {
    const uint32_t dim = t.size_reg & 0xF0F;
    uint64_t cachekey = dim;
    if (t.has_clut) cachekey ^= (uint64_t)(psp_texpack_xxh32(t.clut, t.clut_len, 0xC0108888u) ^ (t.clut_format | 0xC5000000u));
    const uint32_t chash = psp_texpack_ppsspp_content_hash(t.mem, t.mem_len, t.fmt, t.width, t.height, t.bufw, 2 /* xxh64, as PPSSPP's Dump textures */, t.addr);
    char key[40];
    std::snprintf(key, sizeof key, "%016llx%08x", (unsigned long long)(cachekey & 0xFFFFFFFFull), chash);
    return key;
}

namespace {
std::atomic<PspTexEditKeyedFn> g_edit_keyed{nullptr};
std::atomic<PspTexEditMatchFn> g_edit_match{nullptr};
std::atomic<PspTexEditFn> g_edit_fn{nullptr};
std::atomic<unsigned> g_edit_epoch{0}, g_restyle_epoch{0};
}  // namespace
void psp_texpack_set_editor(PspTexEditKeyedFn keyed, PspTexEditMatchFn match, PspTexEditFn edit) { g_edit_keyed = keyed; g_edit_match = match; g_edit_fn = edit; g_edit_epoch++; }
PspTexEditKeyedFn psp_texpack_editor_keyed() { return g_edit_keyed.load(std::memory_order_relaxed); }
PspTexEditMatchFn psp_texpack_editor_match() { return g_edit_match.load(std::memory_order_relaxed); }
PspTexEditFn psp_texpack_editor() { return g_edit_fn.load(std::memory_order_relaxed); }
void psp_texpack_editor_changed() { g_edit_epoch++; }
unsigned psp_texpack_editor_epoch() { return g_edit_epoch.load(std::memory_order_relaxed); }
void psp_texpack_editor_restyled() { g_restyle_epoch++; }
static struct { PspTexHalf h[PSP_TEX_HALVES_MAX]; int n = 0; bool drawn = false, met = false; } g_edit_halves;   // of the edit that runs: the render thread's
bool psp_texpack_edit_halves_met() { return g_edit_halves.met; }
void psp_texpack_edit_halves(const PspTexHalf* h, int n, bool drawn) {
    g_edit_halves.n = std::min(n, PSP_TEX_HALVES_MAX);
    g_edit_halves.drawn = drawn;
    std::copy(h, h + g_edit_halves.n, g_edit_halves.h);
}
void psp_texpack_halves_begin(bool met) { g_edit_halves.n = 0; g_edit_halves.met = met; }
int psp_texpack_halves_take(PspTexHalf* out, bool& drawn) {
    std::copy(g_edit_halves.h, g_edit_halves.h + g_edit_halves.n, out);
    drawn = g_edit_halves.drawn;
    return g_edit_halves.n;
}
unsigned psp_texpack_restyle_epoch() { return g_restyle_epoch.load(std::memory_order_relaxed); }

bool psp_texpack_ppsspp_lookup(const PspPpssppTex& t, std::vector<uint8_t>& rgba, int& w, int& h) {
    pp_init();
    if (!pp.on) return false;
    const uint32_t dim = t.size_reg & 0xF0F;
    uint64_t cachekey = ((uint64_t)(t.addr & 0x3FFFFFFF) << 32) | dim;
    if (t.has_clut) cachekey ^= (uint64_t)(psp_texpack_xxh32(t.clut, t.clut_len, 0xC0108888u) ^ (t.clut_format | 0xC5000000u));   // PPSSPP XORs the raw register word, which carries the GE command byte 0xC5
    const uint32_t chash = psp_texpack_ppsspp_content_hash(t.mem, t.mem_len, t.fmt, t.width, t.height, t.bufw, pp.kind, t.addr);
    char full[40], noaddr[40];
    std::snprintf(full, sizeof full, "%016llx%08x", (unsigned long long)cachekey, chash);
    std::snprintf(noaddr, sizeof noaddr, "%016llx%08x", (unsigned long long)(cachekey & 0xFFFFFFFFull), chash);
    pp.lookups++;
    auto it = pp.files.find(full);
    if (it == pp.files.end()) {
        // PPSSPP's LookupWildcard: progressively zeroed keys (palette only; address only; no address; anything with this content)
        auto key = [&](uint64_t ck, uint32_t hh) { char b[40]; std::snprintf(b, sizeof b, "%016llx%08x", (unsigned long long)ck, hh); return pp.files.find(b); };
        const uint64_t lo = cachekey & 0xFFFFFFFFull, hi = cachekey & ~0xFFFFFFFFull;
        if ((it = key(lo, 0)) == pp.files.end() && (pp.ignore_addr || (it = key(cachekey, 0)) == pp.files.end()) &&
            (it = key(lo, chash)) == pp.files.end() && (pp.ignore_addr || ((it = key(hi, chash)) == pp.files.end() && (it = key(hi, 0)) == pp.files.end())))
            it = key(0, chash);
    }
    const bool hit = it != pp.files.end();
    // The first lookups are always logged (so a log tells whether the pack matches); PSPRECOMP_TEXPACK_LOG=1 logs more.
    static const unsigned log_max = [] { const char* v = std::getenv("PSPRECOMP_TEXPACK_LOG_MAX"); return v ? (unsigned)std::strtoul(v, nullptr, 10) : 0u; }();
    if (pp.logged < (log_max ? log_max : (pp.log ? 400u : 40u))) {
        pp.logged++;
        std::string hint;
        if (!hit) {
            auto c = pp.by_content.find(noaddr + 16);
            auto k = pp.by_key.find(noaddr + 8);
            if (c != pp.by_content.end()) hint += std::string(" [content hash matches ") + c->second + "]";
            if (k != pp.by_key.end()) hint += std::string(" [key matches ") + k->second + "]";
        }
        std::fprintf(stderr, "[TEXPACK] ppsspp %s fmt=%d %dx%d bufw=%d addr=%08X clut=%d %s%s\n", noaddr, t.fmt, t.width, t.height, t.bufw,
                     t.addr, t.has_clut ? 1 : 0, hit ? ("HIT " + it->second).c_str() : "miss", hint.c_str());
    }
    if ((pp.lookups % 500) == 0)
        std::fprintf(stderr, "[TEXPACK] ppsspp: %llu of %llu lookups hit\n", (unsigned long long)pp.hits, (unsigned long long)pp.lookups);
    if (!hit) return false;
    pp.hits++;
    if (pp.log && (pp.hits % 100) == 0)
        std::fprintf(stderr, "[TEXPACK] ppsspp: %llu of %llu lookups hit\n", (unsigned long long)pp.hits, (unsigned long long)pp.lookups);
    // cache id: hash of the key (files can be shared by several keys, the decoded pixels are the same)
    const uint64_t cid = xxh64((const uint8_t*)it->second.data(), it->second.size(), 0x70707373u);
    return load_png_cached(cid, g.dir + "/" + it->second, rgba, w, h);
}

void psp_texpack_flush() {
    if (!g.inited || !g.dump || !g.dirty) return;
    std::string tmp = g.index_path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return;
    std::fprintf(f, "# id size format clut-format first-addr seen\n");
    for (auto& kv : g.seen) {
        const Rec& r = kv.second;
        std::fprintf(f, "%016llx %dx%d %s %s %08x %llu\n", (unsigned long long)kv.first, r.w, r.h,
                     fmt_name(r.fmt), clut_name(r.clut_fmt), r.addr, (unsigned long long)r.seen);
    }
    std::fclose(f);
    std::rename(tmp.c_str(), g.index_path.c_str());
    g.dirty = false;
    g.last_flush = std::chrono::steady_clock::now();
}

void psp_texpack_note(uint64_t id, const PspTexMeta& m, const uint8_t* rgba) {
    init_once();
    if (!g.dump) return;
    auto it = g.seen.find(id);
    static std::unordered_set<uint64_t> done_this_run;
    if (it == g.seen.end()) {
        Rec r; r.w = m.w; r.h = m.h; r.fmt = m.fmt; r.clut_fmt = m.clut_fmt; r.addr = m.addr;
        it = g.seen.emplace(id, r).first;
    }
    it->second.seen++;
    g.dirty = true;
    if (done_this_run.insert(id).second && g.dump_count < g.dump_max) {
        char name[48];
        std::snprintf(name, sizeof name, "/%016llx.png", (unsigned long long)id);
        std::string path = g.dump_dir + name;
        if (!file_exists(path)) {
            if (psp_png_encode_rgba(path.c_str(), rgba, m.w, m.h)) { g.dump_count++; g.dumped_new++; }
        } else {
            g.dump_count++;
        }
        if (g.dump_count == g.dump_max)
            std::fprintf(stderr, "[TEXPACK] dump cap %zu reached (PSPRECOMP_TEX_DUMP_MAX)\n", g.dump_max);
    }
    auto now = std::chrono::steady_clock::now();
    if (g.dirty && now - g.last_flush > std::chrono::seconds(3)) {
        psp_texpack_flush();
        std::fprintf(stderr, "[TEXPACK] %zu distinct texture(s) seen, %zu new PNG(s) written\n", g.seen.size(),
                     g.dumped_new);
    }
}

// --------------------------------------------------------- upscaler ----
// Clean-room edge-directed pixel-art scaler (Scale2x/Scale3x rule family with a
// colour-distance equality test and alpha awareness). Not the xBRZ code (GPL);
// the xbrzN names select the scale factor. 4x = 2x applied twice.

namespace {
struct Px { uint8_t c[4]; };
inline bool near_eq(const uint8_t* a, const uint8_t* b) {
    int da = std::abs(a[3] - b[3]);
    if (da > 24) return false;
    if (a[3] < 8 && b[3] < 8) return true;
    int dr = a[0] - b[0], dg = a[1] - b[1], db = a[2] - b[2];
    // weighted squared distance (red-mean-ish weights), threshold ~ 30/255 per channel
    return 2 * dr * dr + 4 * dg * dg + 3 * db * db < 3 * 30 * 30 * 3;
}

void scale2(const uint8_t* s, int w, int h, uint8_t* d) {
    auto at = [&](int x, int y) { x = std::clamp(x, 0, w - 1); y = std::clamp(y, 0, h - 1); return s + ((size_t)y * w + x) * 4; };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t *B = at(x, y - 1), *D = at(x - 1, y), *E = at(x, y), *F = at(x + 1, y), *H = at(x, y + 1);
            bool bd = near_eq(B, D), bf = near_eq(B, F), dh = near_eq(D, H), hf = near_eq(H, F);
            const uint8_t* o[4] = {
                (bd && !bf && !dh) ? D : E, (bf && !bd && !hf) ? F : E,
                (dh && !bd && !hf) ? D : E, (hf && !dh && !bf) ? F : E};
            for (int k = 0; k < 4; k++)
                std::memcpy(d + (((size_t)(2 * y + (k >> 1)) * 2 * w) + 2 * x + (k & 1)) * 4, o[k], 4);
        }
}

void scale3(const uint8_t* s, int w, int h, uint8_t* d) {
    auto at = [&](int x, int y) { x = std::clamp(x, 0, w - 1); y = std::clamp(y, 0, h - 1); return s + ((size_t)y * w + x) * 4; };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t *A = at(x - 1, y - 1), *B = at(x, y - 1), *C = at(x + 1, y - 1), *D = at(x - 1, y),
                          *E = at(x, y), *F = at(x + 1, y), *G = at(x - 1, y + 1), *H = at(x, y + 1), *I = at(x + 1, y + 1);
            auto eq = [](const uint8_t* p, const uint8_t* q) { return near_eq(p, q); };
            bool bd = eq(D, B), bf = eq(B, F), hd = eq(H, D), hf = eq(H, F);
            bool B_F = !bf, D_H = !hd;   // (placeholders kept for readability below)
            (void)B_F; (void)D_H;
            const uint8_t* o[9];
            o[0] = (bd && !bf && !hd) ? D : E;
            o[1] = ((bd && !bf && !hd && !eq(E, C)) || (bf && !bd && !hf && !eq(E, A))) ? B : E;
            o[2] = (bf && !bd && !hf) ? F : E;
            o[3] = ((hd && !bd && !hf && !eq(E, A)) || (bd && !hd && !bf && !eq(E, G))) ? D : E;
            o[4] = E;
            o[5] = ((bf && !bd && !hf && !eq(E, I)) || (hf && !bf && !hd && !eq(E, C))) ? F : E;
            o[6] = (hd && !hf && !bd) ? D : E;
            o[7] = ((hd && !hf && !bd && !eq(E, I)) || (hf && !hd && !bf && !eq(E, G))) ? H : E;
            o[8] = (hf && !hd && !bf) ? F : E;
            for (int k = 0; k < 9; k++)
                std::memcpy(d + (((size_t)(3 * y + k / 3) * 3 * w) + 3 * x + (k % 3)) * 4, o[k], 4);
        }
}
}  // namespace

void psp_texpack_scale_rgba(const uint8_t* src, int w, int h, int factor, std::vector<uint8_t>& out) {
    if (factor == 2) { out.resize((size_t)w * h * 16); scale2(src, w, h, out.data()); }
    else if (factor == 3) { out.resize((size_t)w * h * 36); scale3(src, w, h, out.data()); }
    else if (factor == 4) {
        std::vector<uint8_t> t((size_t)w * h * 16);
        scale2(src, w, h, t.data());
        out.resize((size_t)w * h * 64);
        scale2(t.data(), w * 2, h * 2, out.data());
    } else { out.assign(src, src + (size_t)w * h * 4); }
}

bool psp_texpack_upscale(uint64_t id, const uint8_t* rgba, int w, int h, std::vector<uint8_t>& out,
                         int& ow, int& oh) {
    init_once();
    if (!g.upscale_on) return false;
    if ((int64_t)w * g.upscale > 8192 || (int64_t)h * g.upscale > 8192) return false;
    auto it = g.up_cache.find(id);
    if (it != g.up_cache.end()) { out = it->second.px; ow = it->second.w; oh = it->second.h; return true; }
    psp_texpack_scale_rgba(rgba, w, h, g.upscale, out);
    ow = w * g.upscale; oh = h * g.upscale;
    if (g.up_bytes + out.size() <= g.up_budget) {
        g.up_bytes += out.size();
        g.up_cache[id] = {out, ow, oh};
    }
    return true;
}
