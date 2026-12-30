// games/dissidia/runtime/package_mods.cpp — see package_mods.h.
#include "package_mods.h"
#include "psp_env_hot.h"
#include "psp_platform.h"

#include <map>
#include <future>
#include <algorithm>
#include <atomic>
#include <thread>
#include <cctype>
#include <cerrno>
#include <mutex>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace dissidia {

#ifndef DT_DIR   // MinGW's dirent has no d_type
#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#endif

namespace {

const uint32_t* crc_table() {
    static uint32_t t[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i << 24;
            for (int k = 0; k < 8; k++) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : (c << 1);
            t[i] = c;
        }
        init = true;
    }
    return t;
}

uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
void wr32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }

bool scan_old();
bool old_layout();
void walk(const std::string& root, const std::string& rel, std::vector<std::string>* out) {
    std::string dir = rel.empty() ? root : root + "/" + rel;
    DIR* d = ::opendir(dir.c_str());
    if (!d) return;
    // The directory entry says whether a name is a file or a folder, so most names need no stat() of their own. On Android's
    // shared storage a stat() costs about a millisecond, and a voice pack is thousands of files.
    std::vector<std::pair<std::string, unsigned char>> names;
    while (dirent* e = ::readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == ".." || n[0] == '.') continue;
#ifdef _WIN32
        names.push_back({n, DT_UNKNOWN});   // no d_type on Windows: stat below
#else
        names.push_back({n, e->d_type});
#endif
    }
    ::closedir(d);
    std::sort(names.begin(), names.end());
    for (auto& nt : names) {
        const std::string& n = nt.first;
        std::string r = rel.empty() ? n : rel + "/" + n;
        unsigned char t = nt.second;
        if (t != DT_DIR && t != DT_REG) {   // unknown (some file systems) or a link: ask
            struct stat st;
            if (::stat((root + "/" + r).c_str(), &st) != 0) continue;
            t = S_ISDIR(st.st_mode) ? DT_DIR : S_ISREG(st.st_mode) ? DT_REG : DT_UNKNOWN;
        }
        if (t == DT_DIR) {
            // The texture-pack trees (textures/, texpacks/<id>/) are never indexed (see build()): do not walk or stat
            // their thousands of PNGs (3 s on a phone's shared storage).
            if (rel.empty() && (n == "textures" || n == "texpacks" || n == "skins") && !scan_old() && !old_layout()) continue;
            struct stat ms;   // an installed mod folder (hooks_io.cpp mod_roots): its install/ is a root of its own, when it is on
            if (::stat((root + "/" + r + "/mod.json").c_str(), &ms) == 0) continue;
            walk(root, r, out);
        }
        else if (t == DT_REG) out->push_back(r);
    }
}

// File sizes of the scanned files, looked up on several threads (-1 = cannot stat): the file system answers them in parallel.
std::vector<int64_t> stat_sizes(const std::vector<std::string>& paths, unsigned most = 8) {
    std::vector<int64_t> sizes(paths.size(), -1);
    const unsigned n = std::max(1u, std::min(most, std::thread::hardware_concurrency()));
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; (i = next.fetch_add(1)) < paths.size();) {
            struct stat st;
            if (::stat(paths[i].c_str(), &st) == 0) sizes[i] = (int64_t)st.st_size;
        }
    };
    std::vector<std::thread> th;
    for (unsigned i = 1; i < n; ++i) th.emplace_back(work);
    work();
    for (auto& t : th) t.join();
    return sizes;
}

struct Scan { std::vector<std::string> rel; std::vector<int64_t> sizes; };
Scan scan_dir(const std::string& dir, unsigned threads) {
    Scan s;
    walk(dir, "", &s.rel);
    std::vector<std::string> paths;
    paths.reserve(s.rel.size());
    for (const std::string& r : s.rel) paths.push_back(dir + "/" + r);
    s.sizes = stat_sizes(paths, threads);
    return s;
}
std::mutex g_prescan_mu;
std::map<std::string, std::future<Scan>> g_prescan;   // package_mods_prescan(), each used once

bool parse_hex8(const std::string& s, uint32_t* out) {
    if (s.size() != 8) return false;
    uint32_t v = 0;
    for (char ch : s) {
        int d = std::isdigit((unsigned char)ch) ? ch - '0'
              : (ch >= 'a' && ch <= 'f') ? ch - 'a' + 10
              : (ch >= 'A' && ch <= 'F') ? ch - 'A' + 10 : -1;
        if (d < 0) return false;
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return true;
}

bool scan_old() { static const bool o = ENV_HOT("PSPRECOMP_MODS_SCAN_OLD") != nullptr; return o; }
// PSPRECOMP_MODS_OLD2GIB=1: the layout before reproduces the frozen Customization screen.
bool old_layout() { static const bool o = ENV_HOT("PSPRECOMP_MODS_OLD2GIB") != nullptr; return o; }
uint64_t max_package_bytes() { return old_layout() ? ~0ull >> 1 : kMaxPackageBytes; }
bool lazy_old() { static const bool o = ENV_HOT("PSPRECOMP_MODS_LAZY_OLD") != nullptr; return o; }

int64_t pread_all(const std::string& file, uint8_t* dest, uint32_t n, int64_t off) {
    int fd = ::open(file.c_str(), O_RDONLY | O_BINARY);
    if (fd < 0) {
        std::fprintf(stderr, "[MODS] open failed: %s errno=%d (%s) off=%lld len=%u\n", file.c_str(), errno, std::strerror(errno),
                     (long long)off, n);
        return -1;
    }
    int64_t got = 0;
    int rerr = 0;
    while (got < n) {
        ssize_t r = psp_plat::pread_(fd, dest + got, n - got, off + got);
        if (r < 0) rerr = errno;
        if (r <= 0) break;
        got += r;
    }
    ::close(fd);
    if (got < n)
        std::fprintf(stderr, "[MODS] short read: %s got=%lld want=%u off=%lld errno=%d\n", file.c_str(), (long long)got, n,
                     (long long)off, rerr);
    static const bool trace = ENV_HOT("PSPRECOMP_PKG_TRACE") != nullptr;
    if (trace) {   // each served loose file once: path and size
        static std::mutex mtx;
        static std::set<std::string> seen;
        std::lock_guard<std::mutex> lk(mtx);
        if (seen.insert(file).second) {
            struct stat st;
            std::fprintf(stderr, "[MODS] serve %s size=%lld\n", file.c_str(), ::stat(file.c_str(), &st) == 0 ? (long long)st.st_size : -1LL);
        }
    }
    return got;
}

}  // namespace

uint32_t package_crc(const std::string& bytes) {
    const uint32_t* T = crc_table();
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : bytes) c = (c << 8) ^ T[(c >> 24) ^ b];
    return ~c;
}

bool is_fighter_model_asset(const std::string& n) {
    // obj/p_<code>_<digit>p.gmo or obj/p_<code>_<digit>p_a.gmo, <code> = 3 letters + 3 digits (sev100, gst130)
    if (n.size() < 19 || n.compare(0, 6, "obj/p_") != 0) return false;
    for (int k = 6; k < 9; k++) if (n[k] < 'a' || n[k] > 'z') return false;
    for (int k = 9; k < 12; k++) if (n[k] < '0' || n[k] > '9') return false;
    if (n[12] != '_' || n[13] < '1' || n[13] > '9' || n[14] != 'p') return false;
    const std::string rest = n.substr(15);
    return rest == ".gmo" || rest == "_a.gmo";
}

std::string normalize_asset_path(const std::string& rel) {
    std::string p;
    for (char ch : rel) p.push_back(ch == '\\' ? '/' : (char)std::tolower((unsigned char)ch));
    size_t i = 0;
    while (i < p.size() && (p[i] == '/' || (p[i] == '.' && i + 1 < p.size() && p[i + 1] == '/'))) i += (p[i] == '/') ? 1 : 2;
    return p.substr(i);
}

bool PackageIndex::parse(const uint8_t* d, size_t len, std::string* err) {
    if (len < 16) { if (err) *err = "index shorter than header"; return false; }
    magic = rd32(d); tag = rd32(d + 4); uint32_t n = rd32(d + 8); reserved = rd32(d + 12);
    if (magic != kIndexMagic) { if (err) *err = "bad index magic"; return false; }
    if (16 + (uint64_t)n * 12 > len) { if (err) *err = "index truncated"; return false; }
    entries.resize(n);
    for (uint32_t i = 0; i < n; i++) {
        entries[i].crc = rd32(d + 16 + 12 * i);
        entries[i].sector = rd32(d + 20 + 12 * i);
        entries[i].size_flags = rd32(d + 24 + 12 * i);
    }
    return true;
}

std::vector<uint8_t> PackageIndex::serialize() const {
    std::vector<uint8_t> o(16 + entries.size() * 12);
    wr32(&o[0], magic); wr32(&o[4], tag); wr32(&o[8], (uint32_t)entries.size()); wr32(&o[12], reserved);
    for (size_t i = 0; i < entries.size(); i++) {
        wr32(&o[16 + 12 * i], entries[i].crc);
        wr32(&o[20 + 12 * i], entries[i].sector);
        wr32(&o[24 + 12 * i], entries[i].size_flags);
    }
    return o;
}

const IndexEntry* PackageIndex::find(uint32_t crc) const {
    auto it = std::lower_bound(entries.begin(), entries.end(), crc,
                               [](const IndexEntry& e, uint32_t c) { return e.crc < c; });
    return (it != entries.end() && it->crc == crc) ? &*it : nullptr;
}

void package_mods_prescan(const std::string& dir) {
    std::lock_guard<std::mutex> l(g_prescan_mu);
    if (!g_prescan.count(dir)) g_prescan.emplace(dir, std::async(std::launch::async, scan_dir, dir, 3u)   /* 8 threads held up the graphics start beside it by 0.3 s (RP6) */);
}

bool PackageMods::build(const std::vector<uint8_t>& original_index, uint64_t package_size,
                        const std::string& mods_dir, std::string* log, std::string* err,
                        uint32_t index_capacity, const std::vector<std::string>& extra_dirs) {
    overrides_.clear();
    duplicates_.clear();
    lazy_crcs_.clear(); lazy_lo_ = lazy_hi_ = lazy_next_ = 0;
    patched_ = original_index;
    package_size_ = package_size;
    PackageIndex idx;
    if (!idx.parse(original_index.data(), original_index.size(), err)) return false;
    auto note = [&](const std::string& s) { if (log) { *log += s; *log += '\n'; } };

    // mods_dir first, then the extra directories (the voice pack): an asset found in an earlier one wins
    struct Src { std::string dir, rel; };
    std::vector<Src> files;
    std::vector<int64_t> file_sizes;
    {
        std::vector<std::string> dirs{mods_dir};
        dirs.insert(dirs.end(), extra_dirs.begin(), extra_dirs.end());
        for (const std::string& d : dirs) {
            std::future<Scan> ready;
            {
                std::lock_guard<std::mutex> l(g_prescan_mu);
                if (auto it = g_prescan.find(d); it != g_prescan.end()) { ready = std::move(it->second); g_prescan.erase(it); }
            }
            Scan r = ready.valid() ? ready.get() : scan_dir(d, 8);
            for (auto& x : r.rel) files.push_back({d, std::move(x)});
            file_sizes.insert(file_sizes.end(), r.sizes.begin(), r.sizes.end());
        }
    }
    if (files.empty()) return true;

    uint64_t next_virtual = (package_size + kSectorSize - 1) / kSectorSize;   // sectors
    uint32_t orig_count = (uint32_t)idx.entries.size();
    uint32_t added = 0;
    std::vector<IndexEntry> new_entries;

    for (size_t fi = 0; fi < files.size(); ++fi) {
        const Src& src = files[fi];
        const std::string& rel = src.rel;
        if (file_sizes[fi] < 0) continue;
        struct { int64_t st_size; } st{file_sizes[fi]};
        std::string norm = normalize_asset_path(rel);
        uint32_t crc = 0;
        std::string asset = norm;
        // by_crc/<8 hex digits>[.anything]
        if (norm.compare(0, 7, "by_crc/") == 0 && norm.find('/', 7) == std::string::npos) {
            std::string stem = norm.substr(7);
            stem = stem.substr(0, stem.find('.'));
            if (!parse_hex8(stem, &crc)) { note("[MODS] skip (bad by_crc name): " + rel); continue; }
        } else {
            if (norm.find('/') == std::string::npos &&
                (norm.compare(0, 6, "readme") == 0 || norm == "roster.txt" || norm == "retail_moves.txt" || norm == "abilities.add")) continue;   // roster.cpp config
            // textures/… is the texture-pack tree (psp_tex_pack.cpp serves it by xxhash id); the game never
            // requests those paths, and a dump of 1,000+ PNGs would otherwise flood the package index below.
            if (norm.compare(0, 9, "textures/") == 0) continue;
            // texpacks/<id>/... is the installed texture packs (psp_texpacks.h, psp_tex_pack.cpp serves them by name):
            // not game paths either. Indexing them would make thousands of NEW entries that push real overrides past 2
            // GiB (max_package_bytes()).
            if (norm.compare(0, 9, "texpacks/") == 0 && !old_layout()) continue;
            // dlc/<hash>.edat is a mod folder's build of a DLC file (dlc_mod.cpp serves it at its memory-stick path,
            // and only to a player who has that DLC): not a package path. As a NEW entry it only changed the package
            // index and the mods fingerprint of the players who have the mod installed.
            if (norm.compare(0, 4, "dlc/") == 0 && !ENV_HOT("PSPRECOMP_DLC_OVERRIDE_OLD")) continue;
            crc = package_crc(norm);
        }
        if (st.st_size <= 0 || (uint64_t)st.st_size > kSizeMask) { note("[MODS] skip (size out of range): " + rel); continue; }
        {
            auto sk = skipped_.find(src.dir);
            if (sk != skipped_.end() && sk->second.count(norm)) { note("[MODS] skip (its mod is off): " + rel); continue; }
        }
        std::string kind = norm;
        if (size_limit_ && st.st_size > (4 << 20) && norm.compare(0, 7, "by_crc/") == 0) {   // a model named by its checksum has the same limit (retail's are under 3 MB)
            char magic[4] = {};
            std::ifstream(src.dir + "/" + rel, std::ios::binary).read(magic, 4);
            if (!std::memcmp(magic, "OMG.", 4)) kind = "obj/" + norm.substr(7);
        }
        if (const uint32_t lim = size_limit_ ? size_limit_(kind, (uint32_t)st.st_size) : 0u; lim && (uint64_t)st.st_size > lim) {
            note("[MODS] skip (" + std::to_string(st.st_size) + " B, the game has room for " + std::to_string(lim) + " B): " + rel);
            too_big_.push_back({norm, src.dir + "/" + rel, (uint32_t)st.st_size, lim});
            continue;
        }
        bool dup = false;
        for (auto& o : overrides_)
            if (o.crc == crc) {
                note("[MODS] skip (duplicate of " + o.file + "): " + rel);
                duplicates_.push_back({crc, asset, o.file, src.dir + "/" + rel});
                dup = true;
            }
        if (dup) continue;

        Override ov;
        ov.crc = crc; ov.asset = asset; ov.file = src.dir + "/" + rel; ov.size = (uint32_t)st.st_size;
        uint64_t need = (ov.size + kSectorSize - 1) / kSectorSize;
        const IndexEntry* e = idx.find(crc);
        if (e) {
            uint32_t flags = e->flags();
            const uint32_t old_size = e->size();
            IndexEntry ne = *e;
            const bool keep = keep_retail_ && keep_retail_(norm);
            if (keep) { ov.has_retail = true; ov.retail = *e; }
            if (need <= e->sectors() && !keep) {
                ov.start = (uint64_t)e->sector * kSectorSize;
                ov.span = (uint64_t)e->sectors() * kSectorSize;
                // sectors() may be 0 for an empty original; keep at least `need`
                if (ov.span < need * kSectorSize) ov.span = need * kSectorSize;
            } else if (asset.compare(0, 4, "obj/") == 0 && !old_layout() && !lazy_old()) {
                // a model file: placed after every other override, below (statically when all fit, else lazily)
                ov.relocated = true;
                ov.idx_flags = flags;
                ov.start = kUnplaced;
                ov.span = need * kSectorSize;
                note("[MODS] override " + asset + " (" + std::to_string(ov.size) + " B, was " + std::to_string(old_size) + " B, relocated)");
                overrides_.push_back(ov);
                continue;
            } else {
                if ((next_virtual + need) * kSectorSize > max_package_bytes()) {   // no room below 2 GiB: the retail file stays
                    note("[MODS] skip (no room below 2 GiB in the package for " + std::to_string(ov.size) + " B): " + asset);
                    continue;
                }
                ov.relocated = true;
                ne.sector = (uint32_t)next_virtual;
                ov.start = next_virtual * kSectorSize;
                ov.span = need * kSectorSize;
                next_virtual += need;
            }
            ne.size_flags = (flags << 28) | ov.size;
            // patch in place in the original-order table
            for (auto& x : idx.entries) if (x.crc == crc) x = ne;
            note("[MODS] override " + asset + " (" + std::to_string(ov.size) + " B, was " +
                 std::to_string(old_size) + " B" + (ov.relocated ? ", relocated" : "") + ")");
        } else {
            // read from disk by the runtime, never asked for by the game: the live-lighting pictures
            // (psp_fx_shader.cpp), the mouth shapes (.face), NT scenes' camera (.scenes, .shots, .share) and sounds (.sounds) and far stand-ins (.lod) next to a model (hooks_io.cpp). As
            // NEW entries they would waste index slots and virtual sectors.
            auto ends = [&](const char* x) { const size_t n = std::strlen(x); return norm.size() > n && norm.compare(norm.size() - n, n, x) == 0; };
            if (!lazy_old() && (norm.compare(0, 11, "fx_shaders/") == 0 || ends(".face") || ends(".lod") || ends(".scenes") || ends(".shots") || ends(".sounds") || ends(".share"))) continue;
            if ((next_virtual + need) * kSectorSize > 0xFFFFF800ull) {
                note("[MODS] skip (virtual PACKAGE.BIN past 4 GiB, the game cannot address it): " + rel);
                continue;
            }
            ov.is_new = true; ov.relocated = true;
            IndexEntry ne;
            // the sector is given below, after the real overrides and only to the entries that are kept (dropped ones used to
            // take virtual space too)
            ne.crc = crc; ne.sector = 0; ne.size_flags = (1u << 28) | ov.size;   // flags=1: see README
            ov.start = 0; ov.span = need * kSectorSize;
            if (old_layout()) { ne.sector = (uint32_t)next_virtual; ov.start = next_virtual * kSectorSize; next_virtual += need; }
            new_entries.push_back(ne);
            added++;
            note("[MODS] NEW entry " + asset + " crc=" + [&]{ char b[16]; std::snprintf(b, sizeof b, "%08x", crc); return std::string(b); }() +
                 " (" + std::to_string(ov.size) + " B) — only reachable if the game requests this path");
        }
        overrides_.push_back(ov);
    }

    if (!new_entries.empty()) {
        uint64_t total = 16 + (uint64_t)(orig_count + new_entries.size()) * 12;
        size_t room = index_capacity > 16 + (uint64_t)orig_count * 12
            ? (size_t)((index_capacity - 16 - (uint64_t)orig_count * 12) / 12) : 0;
        if (total > index_capacity) {
            // Keep the first `room` new entries (scan order) and drop only the excess, loudly: dropping
            // everything made a whole roster vanish because of unrelated files in the mods tree.
            note("[MODS] WARNING: too many NEW entries for the game's index buffer (" + std::to_string(total) +
                 " > " + std::to_string(index_capacity) + " B): keeping the first " + std::to_string(room) +
                 " of " + std::to_string(new_entries.size()) + " and dropping the rest");
            std::vector<uint32_t> kept_crc;
            for (size_t i = 0; i < new_entries.size() && i < room; i++) kept_crc.push_back(new_entries[i].crc);
            std::vector<Override> keep;
            for (auto& o : overrides_) {
                if (!o.is_new) { keep.push_back(o); continue; }
                bool k = false; for (uint32_t c : kept_crc) k |= c == o.crc;
                if (k) keep.push_back(o); else note("[MODS]   dropped NEW entry " + o.file);
            }
            overrides_ = keep;
            new_entries.resize(std::min(new_entries.size(), room));
        }
        {   // virtual sectors of the kept NEW entries, after every real override and below 2 GiB (max_package_bytes())
            std::map<uint32_t, size_t> at;
            for (size_t i = 0; i < overrides_.size(); i++) if (overrides_[i].is_new) at[overrides_[i].crc] = i;
            std::vector<IndexEntry> placed;
            std::set<uint32_t> gone;
            for (IndexEntry& n : new_entries) {
                Override& o = overrides_[at[n.crc]];
                if (old_layout()) { placed.push_back(n); continue; }
                const uint64_t need = o.span / kSectorSize;
                if ((next_virtual + need) * kSectorSize > max_package_bytes()) {
                    note("[MODS]   dropped NEW entry (no room below 2 GiB in the package) " + o.file);
                    gone.insert(n.crc);
                    continue;
                }
                n.sector = (uint32_t)next_virtual;
                o.start = next_virtual * kSectorSize;
                next_virtual += need;
                placed.push_back(n);
            }
            if (!gone.empty()) {
                std::vector<Override> keep;
                for (auto& o : overrides_) if (!(o.is_new && gone.count(o.crc))) keep.push_back(o);
                overrides_ = keep;
            }
            new_entries = placed;
        }
        for (auto& n : new_entries) idx.entries.push_back(n);
        std::sort(idx.entries.begin(), idx.entries.end(),
                  [](const IndexEntry& a, const IndexEntry& b) { return a.crc < b.crc; });
    }
    {   // the model files: after every other override, each at its own place when they all fit below 2 GiB, else lazily (bind)
        uint64_t want = 0; size_t n = 0;
        for (const auto& o : overrides_) if (o.start == kUnplaced) { want += o.span / kSectorSize; n++; }
        const uint64_t lim = max_package_bytes() / kSectorSize;
        const bool fits = next_virtual + want <= lim;
        if (!fits) {
            lazy_lo_ = lazy_next_ = next_virtual; lazy_hi_ = lim;
            note("[MODS] " + std::to_string(n) + " model files (" + std::to_string(want * kSectorSize >> 20) + " MB) do not fit the " +
                 std::to_string((lim - std::min(lim, next_virtual)) * kSectorSize >> 20) + " MB left below 2 GiB: each gets a place there when the game looks it up");
        }
        for (auto& o : overrides_) {
            if (o.start != kUnplaced) continue;
            const uint64_t need = o.span / kSectorSize;
            if (fits) { o.start = next_virtual * kSectorSize; next_virtual += need; }
            else {
                o.lazy = true; lazy_crcs_.insert(o.crc);
                if (lazy_next_ + need <= lazy_hi_) { o.start = lazy_next_ * kSectorSize; lazy_next_ += need; }   // the first ones, as they come
            }
            IndexEntry ne; ne.crc = o.crc; ne.sector = o.start == kUnplaced ? 0u : (uint32_t)(o.start / kSectorSize);
            ne.size_flags = (o.idx_flags << 28) | o.size;
            for (auto& x : idx.entries) if (x.crc == o.crc) x = ne;
        }
        if (!fits && lazy_next_ >= lazy_hi_) lazy_next_ = lazy_lo_;
    }
    {   // the whole virtual area the served files lie in has to be reachable (see max_package_bytes())
        uint64_t top = 0;
        for (const auto& o : overrides_) if (o.start != kUnplaced) top = std::max<uint64_t>(top, o.start + o.span);
        if (top > max_package_bytes()) note("[MODS] WARNING: the overrides reach " + std::to_string(top) + " B, past the 2 GiB the game can address");
        else if (top > 0) note("[MODS] served files end at package offset " + std::to_string(top) + " B (the game addresses up to " + std::to_string(max_package_bytes()) + " B)");
    }
    std::sort(overrides_.begin(), overrides_.end(),
              [](const Override& a, const Override& b) { return a.start < b.start; });
    patched_ = idx.serialize();
    return true;
}

bool PackageMods::add_override(const std::string& asset, const std::string& file, uint32_t size, IndexEntry* out) {
    return add_override(asset, file, size, out, nullptr);
}

bool PackageMods::add_override(const std::string& asset, const std::string& file, uint32_t size, IndexEntry* out, OverrideUndo* undo) {
    PackageIndex idx;
    std::string err;
    if (patched_.empty() || !idx.parse(patched_.data(), patched_.size(), &err) || size == 0 || size > kSizeMask) return false;
    const std::string norm = normalize_asset_path(asset);
    if (const uint32_t lim = size_limit_ ? size_limit_(norm, size) : 0u; lim && size > lim) return false;
    const uint32_t crc = package_crc(norm);
    IndexEntry* e = nullptr;
    for (auto& x : idx.entries) if (x.crc == crc) e = &x;
    if (!e) return false;
    if (!lazy_active()) {   // checked before anything changes: a refused add leaves no undo behind (the lazy window checks in bind)
        uint64_t n = (package_size_ + kSectorSize - 1) / kSectorSize;
        for (const auto& o : overrides_) if (o.crc != crc) n = std::max<uint64_t>(n, (o.start + o.span + kSectorSize - 1) / kSectorSize);
        for (const auto& x : idx.entries) n = std::max<uint64_t>(n, (uint64_t)x.sector + x.sectors());
        if ((n + (size + kSectorSize - 1) / kSectorSize) * kSectorSize > max_package_bytes()) return false;
    }
    if (undo) {
        *undo = OverrideUndo{};
        undo->crc = crc;
        undo->entry = *e;
        for (const auto& o : overrides_) if (o.crc == crc) { undo->had = true; undo->prev = o; }
    }
    overrides_.erase(std::remove_if(overrides_.begin(), overrides_.end(), [crc](const Override& o) { return o.crc == crc; }),
                     overrides_.end());
    uint64_t next = (package_size_ + kSectorSize - 1) / kSectorSize;
    for (const auto& o : overrides_) next = std::max<uint64_t>(next, (o.start + o.span + kSectorSize - 1) / kSectorSize);
    for (const auto& x : idx.entries) next = std::max<uint64_t>(next, (uint64_t)x.sector + x.sectors());
    if (lazy_active()) {   // the lazy window reaches 2 GiB: the pack's file is placed in it like the model files
        Override ov;
        ov.crc = crc; ov.asset = norm; ov.file = file; ov.size = size; ov.relocated = true; ov.lazy = true;
        ov.idx_flags = e->flags(); ov.start = kUnplaced;
        ov.span = (uint64_t)((size + kSectorSize - 1) / kSectorSize) * kSectorSize;
        overrides_.push_back(ov);
        lazy_crcs_.insert(crc);
        if (!bind(crc, out)) { overrides_.pop_back(); lazy_crcs_.erase(crc); if (undo) { if (undo->had) { overrides_.push_back(undo->prev); std::sort(overrides_.begin(), overrides_.end(), [](const Override& a, const Override& b) { return a.start < b.start; }); } if (undo->had && undo->prev.lazy) lazy_crcs_.insert(crc); *undo = OverrideUndo{}; } return false; }
        *e = *out;
        patched_ = idx.serialize();
        return true;
    }
    if ((next + (size + kSectorSize - 1) / kSectorSize) * kSectorSize > max_package_bytes()) return false;   // would lie past 2 GiB (max_package_bytes())
    Override ov;
    ov.crc = crc; ov.asset = norm; ov.file = file; ov.size = size; ov.relocated = true;
    ov.start = next * kSectorSize;
    ov.span = (uint64_t)((size + kSectorSize - 1) / kSectorSize) * kSectorSize;
    e->sector = (uint32_t)next;
    e->size_flags = (e->flags() << 28) | size;
    *out = *e;
    overrides_.push_back(ov);
    std::sort(overrides_.begin(), overrides_.end(), [](const Override& a, const Override& b) { return a.start < b.start; });
    patched_ = idx.serialize();
    return true;
}

bool PackageMods::restore_override(const OverrideUndo& undo, IndexEntry* out) {
    PackageIndex idx;
    std::string err;
    if (patched_.empty() || !idx.parse(patched_.data(), patched_.size(), &err)) return false;
    IndexEntry* e = nullptr;
    for (auto& x : idx.entries) if (x.crc == undo.crc) e = &x;
    if (!e) return false;
    const uint32_t crc = undo.crc;
    overrides_.erase(std::remove_if(overrides_.begin(), overrides_.end(), [crc](const Override& o) { return o.crc == crc; }),
                     overrides_.end());
    const bool prev_lazy = undo.had && undo.prev.lazy;
    if (!prev_lazy) lazy_crcs_.erase(crc);   // the pack's lazy override is gone: back to a plain (or retail) entry
    if (undo.had) {
        overrides_.push_back(undo.prev);
        // a lazy file's saved place may belong to another file by now: it gets a new one when the game looks it up again
        if (prev_lazy) overrides_.back().start = kUnplaced;
        std::sort(overrides_.begin(), overrides_.end(), [](const Override& a, const Override& b) { return a.start < b.start; });
    }
    *e = undo.entry;
    if (prev_lazy) bind(crc, e);
    *out = *e;
    patched_ = idx.serialize();
    return true;
}

bool PackageMods::bind(uint32_t crc, IndexEntry* out, bool* moved) {
    if (moved) *moved = false;
    if (!is_lazy(crc)) return false;
    auto find = [&] { return std::find_if(overrides_.begin(), overrides_.end(), [crc](const Override& o) { return o.lazy && o.crc == crc; }); };
    auto it = find();
    if (it == overrides_.end()) return false;
    if (it->start == kUnplaced) {
        const uint64_t need = it->span / kSectorSize;
        if (need > lazy_hi_ - lazy_lo_) return false;
        if (lazy_next_ + need > lazy_hi_) lazy_next_ = lazy_lo_;   // round again: the files placed longest ago give up their place
        const uint64_t a = lazy_next_ * kSectorSize, b = a + need * kSectorSize;
        // shortcut: a file whose place is taken while the game still reads it would read the new file's bytes; one battle loads far
        // less than the window (12 NT fighters ~300 MB of 1.1 GB), so only a file looked up a whole window of loads ago can lose it.
        for (auto& o : overrides_) if (o.lazy && o.start != kUnplaced && o.start < b && a < o.start + o.span) o.start = kUnplaced;
        it->start = a;
        lazy_next_ += need;
        std::sort(overrides_.begin(), overrides_.end(), [](const Override& x, const Override& y) { return x.start < y.start; });
        it = find();
        if (moved) *moved = true;
    }
    out->crc = crc;
    out->sector = (uint32_t)(it->start / kSectorSize);
    out->size_flags = (it->idx_flags << 28) | it->size;
    return true;
}

bool PackageMods::add_region(uint64_t start, const std::string& file, uint32_t size, const std::string& asset) {
    if (size == 0 || start % kSectorSize) return false;
    const uint64_t span = (uint64_t)((size + kSectorSize - 1) / kSectorSize) * kSectorSize;
    for (const auto& o : overrides_)
        if (o.start < start + span && start < o.start + o.span) return false;
    Override ov;
    ov.asset = asset; ov.file = file; ov.size = size; ov.start = start; ov.span = span;
    overrides_.push_back(ov);
    std::sort(overrides_.begin(), overrides_.end(), [](const Override& a, const Override& b) { return a.start < b.start; });
    return true;
}

bool PackageMods::read_index(int64_t off, uint32_t size, uint8_t* dest, uint32_t* nread) const {
    if (off < 0 || (uint64_t)off >= patched_.size()) { *nread = 0; return true; }
    uint32_t n = (uint32_t)std::min<uint64_t>(size, patched_.size() - (uint64_t)off);
    std::memcpy(dest, patched_.data() + off, n);
    *nread = n;
    return true;
}

bool PackageMods::read_package(int64_t off, uint32_t size, uint8_t* dest, uint32_t* nread,
                               const BaseReader& base) const {
    if (overrides_.empty() || off < 0 || size == 0) return false;
    const uint64_t lo = (uint64_t)off, hi = lo + size;
    // first override whose end is > lo
    auto it = std::lower_bound(overrides_.begin(), overrides_.end(), lo,
                               [](const Override& o, uint64_t v) { return o.start + o.span <= v; });
    if (it == overrides_.end() || it->start >= hi) return false;

    uint64_t pos = lo;
    uint32_t done = 0;
    while (pos < hi) {
        while (it != overrides_.end() && it->start + it->span <= pos) ++it;
        uint64_t seg_end;
        bool in_ov = (it != overrides_.end() && it->start <= pos);
        if (in_ov) seg_end = std::min<uint64_t>(hi, it->start + it->span);
        else seg_end = (it != overrides_.end()) ? std::min<uint64_t>(hi, it->start) : hi;
        uint32_t n = (uint32_t)(seg_end - pos);
        if (in_ov) {
            uint64_t rel = pos - it->start;
            uint32_t from_file = 0;
            if (rel < it->size) {
                uint32_t want = (uint32_t)std::min<uint64_t>(n, it->size - rel);
                int64_t got = pread_all(it->file, dest + done, want, (int64_t)rel);
                from_file = got > 0 ? (uint32_t)got : 0;
                if (from_file < want) std::memset(dest + done + from_file, 0, want - from_file);
                from_file = want;
            }
            if (from_file < n) std::memset(dest + done + from_file, 0, n - from_file);   // sector padding
        } else {
            int64_t got = base ? base(dest + done, n, (int64_t)pos) : 0;
            if (got < 0) got = 0;
            if ((uint32_t)got < n) { done += (uint32_t)got; break; }   // EOF: short read
        }
        done += n;
        pos += n;
    }
    *nread = done;
    return true;
}

namespace {

bool read_whole_file(const std::string& path, std::vector<uint8_t>* out) {
    struct stat st;
    if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) return false;
    out->resize((size_t)st.st_size);
    int64_t got = pread_all(path, out->data(), (uint32_t)st.st_size, 0);
    if (got != st.st_size) { out->clear(); return false; }
    return true;
}

bool first_existing(const std::string& dir, const char* a, const char* b, std::string* found) {
    struct stat st;
    for (const char* n : {a, b}) {
        std::string p = dir + "/" + n;
        if (::stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode)) { *found = p; return true; }
    }
    return false;
}

}  // namespace

bool asset_location(const std::string& data_dir, const std::string& asset, uint64_t* off, uint32_t* size) {
    std::string info;
    if (!first_existing(data_dir, "PACKAGE_INFO.BIN", "package_info.bin", &info)) return false;
    std::vector<uint8_t> raw;
    std::string err;
    PackageIndex idx;
    if (!read_whole_file(info, &raw) || !idx.parse(raw.data(), raw.size(), &err)) return false;
    const IndexEntry* e = idx.find(package_crc(normalize_asset_path(asset)));
    if (!e || e->size() == 0) return false;
    *off = uint64_t(e->sector) * kSectorSize;
    *size = e->size();
    return true;
}

bool read_asset(const std::string& data_dir, const std::string& mods_dir, const std::string& asset,
                std::vector<uint8_t>* out) {
    const std::string norm = normalize_asset_path(asset);
    const uint32_t crc = package_crc(norm);
    if (!mods_dir.empty()) {
        char hex[32];
        std::snprintf(hex, sizeof hex, "by_crc/%08x", crc);
        std::string by_crc = std::string(hex) + ".bin";
        if (read_whole_file(mods_dir + "/" + norm, out)) return true;
        if (read_whole_file(mods_dir + "/" + hex, out)) return true;
        if (read_whole_file(mods_dir + "/" + by_crc, out)) return true;
    }
    static std::mutex mtx;   // (the installer thread reads disc files too)
    std::lock_guard<std::mutex> lk(mtx);
    static std::string cached_dir;
    static PackageIndex idx;
    static std::string pkg_file;
    if (cached_dir != data_dir) {
        cached_dir.clear();
        idx = PackageIndex();
        std::string info;
        if (!first_existing(data_dir, "PACKAGE_INFO.BIN", "package_info.bin", &info)) return false;
        if (!first_existing(data_dir, "PACKAGE.BIN", "package.bin", &pkg_file)) return false;
        std::vector<uint8_t> raw;
        std::string err;
        if (!read_whole_file(info, &raw) || !idx.parse(raw.data(), raw.size(), &err)) return false;
        cached_dir = data_dir;
    }
    const IndexEntry* e = idx.find(crc);
    if (!e || e->size() == 0) return false;
    out->resize(e->size());
    int64_t got = pread_all(pkg_file, out->data(), e->size(), (int64_t)e->sector * kSectorSize);
    if (got != (int64_t)e->size()) { out->clear(); return false; }
    return true;
}

}  // namespace dissidia
