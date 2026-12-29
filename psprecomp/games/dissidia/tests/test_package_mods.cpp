// Host test for runtime/package_mods.{h,cpp} against the real PACKAGE_INFO.BIN. tests/run_package_mods_test.sh
// [PACKAGE_INFO.BIN] (default: under $PSPRECOMP_DISC0). Skips (exit 0) with a message when the file is absent: the repo
// ships no game data.
#include "../runtime/package_mods.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

using namespace dissidia;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static std::vector<uint8_t> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
static void spit(const std::string& p, const std::vector<uint8_t>& d) {
    size_t s = p.find_last_of('/');
    std::string dir;
    for (size_t i = 0; i < p.size(); i++) if (p[i] == '/' && i > 0) ::mkdir(p.substr(0, i).c_str(), 0755);
    (void)s; (void)dir;
    std::ofstream f(p, std::ios::binary); f.write((const char*)d.data(), d.size());
}
static uint8_t pat(uint64_t off) { return (uint8_t)((off * 2654435761u) >> 13); }   // fake PACKAGE.BIN content

int main(int argc, char** argv) {
    std::string info_path = argc > 1 ? argv[1] : "";
    if (info_path.empty()) {
        const char* d0 = std::getenv("PSPRECOMP_DISC0");
        info_path = std::string(d0 ? d0 : "/home/claude/recomp/psprecomp_work/disc0") + "/PSP_GAME/USRDIR/DATA/PACKAGE_INFO.BIN";
    }
    std::vector<uint8_t> orig = slurp(info_path);
    if (orig.empty()) { std::printf("SKIP: %s not found\n", info_path.c_str()); return 0; }

    // ---- CRC ----
    CHECK(package_crc("") == 0x00000000u);                    // ~0xFFFFFFFF
    CHECK(package_crc("123456789") == 0xFC891918u);           // CRC-32/BZIP2 check value
    CHECK(normalize_asset_path(".\\OBJ\\P_FIV100_1P.GMO") == "obj/p_fiv100_1p.gmo");

    // ---- index format ----
    PackageIndex idx; std::string err;
    CHECK(idx.parse(orig.data(), orig.size(), &err));
    CHECK(idx.magic == kIndexMagic);
    CHECK(16 + idx.entries.size() * 12 == orig.size());
    CHECK(idx.serialize() == orig);
    bool sorted = true, tiled = true;
    uint64_t end = 0;
    for (size_t i = 0; i + 1 < idx.entries.size(); i++) sorted &= idx.entries[i].crc < idx.entries[i + 1].crc;
    std::vector<IndexEntry> by_sector = idx.entries;
    std::sort(by_sector.begin(), by_sector.end(), [](auto& a, auto& b) { return a.sector < b.sector; });
    for (auto& e : by_sector) { tiled &= (e.sector == end); end = (uint64_t)e.sector + e.sectors(); }
    CHECK(sorted); CHECK(tiled);
    uint64_t package_size = end * kSectorSize;
    std::printf("index: %zu entries, PACKAGE.BIN = %llu bytes (%llu sectors)\n", idx.entries.size(),
                (unsigned long long)package_size, (unsigned long long)end);

    // ---- shipped path list: every line must hash to a real entry ----
    {
        std::string pl = "package_paths.txt";
        const char* cands[] = {"../package_paths.txt", "games/dissidia/package_paths.txt", "package_paths.txt"};
        std::ifstream f; for (auto c : cands) { f.open(c); if (f) break; f.clear(); }
        if (f) {
            std::string line; size_t n = 0, bad = 0; std::vector<char> hit(idx.entries.size(), 0);
            while (std::getline(f, line)) {
                if (line.empty()) continue;
                n++;
                const IndexEntry* e = idx.find(package_crc(line));
                if (!e) { bad++; continue; }
                hit[e - idx.entries.data()] = 1;
            }
            size_t named = 0; for (char h : hit) named += h;
            std::printf("package_paths.txt: %zu paths, %zu unmatched, %zu/%zu entries named (%.1f%%)\n", n, bad, named,
                        idx.entries.size(), 100.0 * named / idx.entries.size());
            CHECK(bad == 0);
            CHECK(idx.find(package_crc("obj/p_fiv100_1p.gmo")) != nullptr);
        } else std::printf("note: package_paths.txt not found from cwd, skipped\n");
    }

    // ---- overrides ----
    char tmpl[] = "/tmp/pkgmods_XXXXXX";
    std::string dir = mkdtemp(tmpl);
    const std::string gmo = "obj/p_fiv100_1p.gmo";
    const std::string objx = "obj/p_fiv100.objx";
    const IndexEntry* eg = idx.find(package_crc(gmo));
    const IndexEntry* eo = idx.find(package_crc(objx));
    CHECK(eg && eo);
    if (!eg || !eo) return 1;
    IndexEntry g0 = *eg, o0 = *eo;
    // neighbour entry by sector
    const IndexEntry* neigh = nullptr;
    for (auto& e : idx.entries) if (e.sector == g0.sector + g0.sectors()) neigh = &e;
    CHECK(neigh != nullptr);

    std::vector<uint8_t> small(g0.size() - 100), big(o0.sectors() * kSectorSize + 5000);
    for (size_t i = 0; i < small.size(); i++) small[i] = (uint8_t)(i * 7 + 1);
    for (size_t i = 0; i < big.size(); i++) big[i] = (uint8_t)(i * 13 + 5);
    std::vector<uint8_t> by(3000, 0xAB), nw(2500, 0xCD);
    spit(dir + "/OBJ/P_FIV100_1P.GMO", small);          // upper-case path: case-insensitive, shrinks in place
    spit(dir + "/obj/p_fiv100.objx", big);               // grows: relocated
    char hexname[64]; std::snprintf(hexname, sizeof hexname, "/by_crc/%08x.bin", neigh->crc);
    spit(dir + hexname, by);                             // by_crc override of the neighbour
    spit(dir + "/obj/p_newchar999_1p.gmo", nw);          // unknown crc: new entry
    spit(dir + "/README.txt", {1, 2, 3});                // ignored

    PackageMods mods; std::string log;
    CHECK(mods.build(orig, package_size, dir, &log, &err));
    {   // listed ahead on another thread (the voice pack at start): the same index and the same log
        package_mods_prescan(dir);
        PackageMods ahead; std::string l2, e2;
        CHECK(ahead.build(orig, package_size, dir, &l2, &e2) && l2 == log && ahead.overrides().size() == mods.overrides().size());
        spit(dir + "/obj/zz_prescan_probe.gmo", std::vector<uint8_t>(64, 1));   // the listing is used once: a later build sees a new file
        PackageMods later; std::string l3;
        CHECK(later.build(orig, package_size, dir, &l3, &e2) && l3 != log);
        (void)!std::system(("rm -f " + dir + "/obj/zz_prescan_probe.gmo").c_str());
    }
    std::printf("%s", log.c_str());
    CHECK(mods.overrides().size() == 4);

    PackageIndex pidx; CHECK(pidx.parse(mods.patched_index().data(), mods.patched_index().size(), &err));
    CHECK(pidx.entries.size() == idx.entries.size() + 1);
    bool psorted = true; for (size_t i = 0; i + 1 < pidx.entries.size(); i++) psorted &= pidx.entries[i].crc < pidx.entries[i + 1].crc;
    CHECK(psorted);
    const IndexEntry* pg = pidx.find(package_crc(gmo));
    const IndexEntry* po = pidx.find(package_crc(objx));
    const IndexEntry* pn = pidx.find(neigh->crc);
    const IndexEntry* pw = pidx.find(package_crc("obj/p_newchar999_1p.gmo"));
    CHECK(pg && po && pn && pw);
    CHECK(pg->sector == g0.sector && pg->size() == small.size() && pg->flags() == g0.flags());
    CHECK(po->sector >= end && po->size() == big.size() && po->flags() == o0.flags());   // relocated past real end
    CHECK(pn->sector == neigh->sector && pn->size() == by.size());
    CHECK(pw->sector >= end && pw->size() == nw.size());
    // nothing else changed
    size_t changed = 0;
    for (auto& e : idx.entries) {
        const IndexEntry* p = pidx.find(e.crc);
        if (!p || p->sector != e.sector || p->size_flags != e.size_flags) changed++;
    }
    CHECK(changed == 3);

    BaseReader base = [&](uint8_t* d, uint32_t n, int64_t o) -> int64_t {
        if (o >= (int64_t)package_size) return 0;
        uint32_t m = (uint32_t)std::min<uint64_t>(n, package_size - o);
        for (uint32_t i = 0; i < m; i++) d[i] = pat(o + i);
        return m;
    };
    auto read_entry = [&](const IndexEntry& e, uint32_t chunk) {
        std::vector<uint8_t> out; std::vector<uint8_t> buf(chunk);
        for (uint32_t pos = 0; pos < e.size(); pos += chunk) {
            uint32_t want = std::min(chunk, e.size() - pos), n = 0;
            if (!mods.read_package((int64_t)e.sector * kSectorSize + pos, want, buf.data(), &n, base)) {
                n = (uint32_t)base(buf.data(), want, (int64_t)e.sector * kSectorSize + pos);
            }
            out.insert(out.end(), buf.begin(), buf.begin() + n);
        }
        return out;
    };
    CHECK(read_entry(*pg, 4096) == small);
    CHECK(read_entry(*pg, 572) == small);          // odd game-style chunking
    CHECK(read_entry(*po, 65536) == big);          // relocated, beyond real EOF
    CHECK(read_entry(*pn, 1000) == by);
    CHECK(read_entry(*pw, 777) == nw);

    // an un-overridden entry reads through (hook declines)
    {
        const IndexEntry* other = nullptr;
        for (auto& e : idx.entries) if (e.crc != g0.crc && e.crc != o0.crc && e.crc != neigh->crc && e.sector > neigh->sector + neigh->sectors() + 5) { other = &e; break; }
        std::vector<uint8_t> b(64); uint32_t n = 0;
        CHECK(!mods.read_package((int64_t)other->sector * kSectorSize, 64, b.data(), &n, base));
    }
    // read spanning: tail of un-overridden entry + into overridden entry's start (gmo's predecessor)
    {
        int64_t start = (int64_t)g0.sector * kSectorSize - 100;
        std::vector<uint8_t> b(300); uint32_t n = 0;
        CHECK(mods.read_package(start, 300, b.data(), &n, base));
        CHECK(n == 300);
        bool ok = true;
        for (int i = 0; i < 100; i++) ok &= (b[i] == pat(start + i));
        for (int i = 0; i < 200; i++) ok &= (b[100 + i] == small[i]);
        CHECK(ok);
    }
    // sector padding after a shrunken file is zero, and neighbour begins untouched
    {
        int64_t tail = (int64_t)g0.sector * kSectorSize + small.size();
        std::vector<uint8_t> b(50); uint32_t n = 0;
        CHECK(mods.read_package(tail, 50, b.data(), &n, base) && n == 50);
        bool z = true; for (auto v : b) z &= (v == 0);
        CHECK(z);
        int64_t nb = (int64_t)neigh->sector * kSectorSize;   // neighbour is overridden by_crc: serves loose file
        (void)nb;
    }
    // index reads
    {
        std::vector<uint8_t> b(40); uint32_t n = 0;
        CHECK(mods.read_index(0, 40, b.data(), &n) && n == 40 && std::memcmp(b.data(), mods.patched_index().data(), 40) == 0);
        CHECK(mods.read_index((int64_t)mods.patched_index().size() + 10, 40, b.data(), &n) && n == 0);
    }
    // empty / missing mods dir: no overrides, index identical
    {
        PackageMods m2; std::string l2;
        CHECK(m2.build(orig, package_size, dir + "/does_not_exist", &l2, &err) && m2.empty());
        CHECK(m2.patched_index() == orig);
    }
    // a file over the size limit is left out (the retail entry stays), one exactly at it is used; add_override obeys it too
    {
        CHECK(small.size() > big.size());   // the replaced .gmo is the file over the limit here
        PackageMods m4; std::string l4; IndexEntry e4;
        const uint32_t lim = (uint32_t)big.size();
        m4.set_size_limit([&](const std::string& a, uint32_t) { return a.compare(0, 4, "obj/") == 0 ? lim : 0u; });
        CHECK(m4.build(orig, package_size, dir, &l4, &err));
        bool gmo = false, objx = false;
        for (const auto& o : m4.overrides()) { gmo |= o.asset == "obj/p_fiv100_1p.gmo"; objx |= o.asset == "obj/p_fiv100.objx"; }
        CHECK(!gmo && objx);
        CHECK(m4.too_big().size() == 1 && m4.too_big()[0].asset == "obj/p_fiv100_1p.gmo" && m4.too_big()[0].limit == lim);
        PackageIndex i4; CHECK(i4.parse(m4.patched_index().data(), m4.patched_index().size(), &err));
        const IndexEntry* r4 = i4.find(package_crc("obj/p_fiv100_1p.gmo"));
        CHECK(r4 && r4->sector == g0.sector && r4->size() == g0.size());
        CHECK(!m4.add_override("obj/p_fiv100_1p.gmo", dir + "/OBJ/P_FIV100_1P.GMO", lim + 1, &e4));
        CHECK(m4.add_override("obj/p_fiv100_1p.gmo", dir + "/OBJ/P_FIV100_1P.GMO", lim, &e4));
    }
    // index capacity: 400 NEW entries overflow the retail buffer (first `room` kept, rest dropped), all fit the extended one
    {
        std::string d2 = dir + "_many";
        (void)!std::system(("rm -rf " + d2 + " && mkdir -p " + d2).c_str());
        for (int i = 0; i < 400; i++) spit(d2 + "/obj/many" + std::to_string(i) + ".gmo", std::vector<uint8_t>(16, (uint8_t)i));
        (void)!std::system(("mkdir -p " + d2 + "/textures && for i in $(seq 1 2000); do : > " + d2 + "/textures/t$i.png; done").c_str());   // never indexed
        const size_t retail_n = idx.entries.size();
        const size_t room = (kIndexBufferBytes - 16 - retail_n * 12) / 12;
        PackageMods small_cap, big_cap; std::string l3, l4;
        CHECK(small_cap.build(orig, package_size, d2, &l3, &err));
        CHECK(small_cap.overrides().size() == room);
        CHECK(small_cap.patched_index().size() <= kIndexBufferBytes);
        CHECK(l3.find("WARNING: too many NEW entries") != std::string::npos);
        CHECK(big_cap.build(orig, package_size, d2, &l4, &err, kIndexExtendedBytes));
        CHECK(big_cap.overrides().size() == 400);
        CHECK(big_cap.patched_index().size() == 16 + (retail_n + 400) * 12);
        CHECK(l4.find("WARNING") == std::string::npos);
        PackageIndex bi; CHECK(bi.parse(big_cap.patched_index().data(), big_cap.patched_index().size(), &err));
        bool bs = true; for (size_t i = 0; i + 1 < bi.entries.size(); i++) bs &= bi.entries[i].crc < bi.entries[i + 1].crc;
        CHECK(bs);
        CHECK(kIndexExtendedBytes >= 16 + (retail_n + kIndexMaxNewEntries) * 12);
        (void)!std::system(("rm -rf " + d2).c_str());
    }
    // nothing may be served from 2 GiB or more (the game keeps 20 bits of a sector: a Customization screen froze when the virtual
    // sectors of 4,282 texture-pack PNGs, then the text override, went past it)
    {
        std::string d3 = dir + "_big";
        (void)!std::system(("rm -rf " + d3 + " && mkdir -p " + d3 + "/texpacks/p1 " + d3 + "/obj").c_str());
        (void)!std::system(("for i in $(seq 1 30); do truncate -s 100M " + d3 + "/texpacks/p1/t$i.png; done").c_str());   // 3 GB of sparse files, never indexed
        std::string l5; PackageMods m5;
        CHECK(m5.build(orig, package_size, d3, &l5, &err, kIndexExtendedBytes));
        CHECK(m5.empty());                                              // texpacks/ is not game data
        (void)!std::system(("for i in $(seq 1 16); do truncate -s 150M " + d3 + "/obj/huge$i.gmo; done").c_str());   // 2.4 GB of NEW entries
        spit(d3 + "/obj/p_fiv100.objx", big);                            // a real override that must be relocated
        PackageMods m6; std::string l6;
        CHECK(m6.build(orig, package_size, d3, &l6, &err, kIndexExtendedBytes));
        uint64_t top = 0; bool reloc = false;
        for (const auto& o : m6.overrides()) { top = std::max<uint64_t>(top, o.start + o.span); if (o.asset == "obj/p_fiv100.objx") reloc = o.relocated; }
        CHECK(top <= kMaxPackageBytes);
        CHECK(reloc);                                                   // the real override got its place before any NEW entry
        CHECK(l6.find("no room below 2 GiB") != std::string::npos);     // and the NEW entries that did not fit were dropped, loudly
        CHECK(m6.overrides().size() > 1 && m6.overrides().size() < 17);
        (void)!std::system(("rm -rf " + d3).c_str());
    }
    // HD Models: Player Only (player_models.cpp): fighter model overrides are relocated even when they fit, and keep the retail entry
    {
        CHECK(is_fighter_model_asset("obj/p_gst130_2p.gmo") && is_fighter_model_asset("obj/p_fiv100_1p_a.gmo"));
        CHECK(!is_fighter_model_asset("obj/p_fiv100.objx") && !is_fighter_model_asset("obj/p_fiv100_1p_w.gmo")
              && !is_fighter_model_asset("obj/p_fiv100_zako.gmo") && !is_fighter_model_asset("map/org50.gmo"));
        std::string d4 = dir + "_keep";
        (void)!std::system(("rm -rf " + d4 + " && mkdir -p " + d4 + "/obj").c_str());
        spit(d4 + "/obj/p_fiv100_1p.gmo", small);                       // would fit in place
        PackageMods m7; std::string l7;
        m7.set_keep_retail(is_fighter_model_asset);
        CHECK(m7.build(orig, package_size, d4, &l7, &err));
        CHECK(m7.overrides().size() == 1);
        if (m7.overrides().size() == 1) {
            const Override& o = m7.overrides()[0];
            CHECK(o.relocated && o.has_retail && o.retail.sector == g0.sector && o.retail.size_flags == g0.size_flags);
            CHECK(o.start >= package_size);                              // the retail bytes are not served from the loose file
        }
        {   // room left in front of the overrides for a file with no index entry (NT scenes on the other side's original model)
            const uint64_t at = (package_size + kSectorSize - 1) / kSectorSize * kSectorSize;
            PackageMods m8; std::string l8;
            m8.set_keep_retail(is_fighter_model_asset);
            CHECK(m8.build(orig, at + (small.size() / kSectorSize + 1) * kSectorSize, d4, &l8, &err));
            CHECK(m8.add_region(at, d4 + "/obj/p_fiv100_1p.gmo", (uint32_t)small.size(), "obj/p_fiv100_1p.gmo"));
            CHECK(!m8.add_region(at, d4 + "/obj/p_fiv100_1p.gmo", (uint32_t)small.size()));   // taken
            std::vector<uint8_t> got(small.size()); uint32_t n = 0;
            CHECK(m8.read_package((int64_t)at, (uint32_t)got.size(), got.data(), &n, [](uint8_t*, uint32_t, int64_t) -> int64_t { return 0; }));
            CHECK(n == small.size() && !std::memcmp(got.data(), small.data(), n));
        }
        (void)!std::system(("rm -rf " + d4).c_str());
    }
    // model files that do not all fit below 2 GiB are placed when the game looks them up (bind): 30 fighter models of 100 MB
    {
        std::vector<std::string> gmos;
        const char* cands[] = {"../package_paths.txt", "games/dissidia/package_paths.txt", "package_paths.txt"};
        std::ifstream f; for (auto c : cands) { f.open(c); if (f) break; f.clear(); }
        for (std::string line; std::getline(f, line) && gmos.size() < 30;)
            if (is_fighter_model_asset(line) && line.find("_a.gmo") == std::string::npos && idx.find(package_crc(line))) gmos.push_back(line);
        if (gmos.size() == 30) {
            std::string d5 = dir + "_lazy";
            (void)!std::system(("rm -rf " + d5 + " && mkdir -p " + d5 + "/obj " + d5 + "/fx_shaders/lit/x").c_str());
            for (size_t i = 0; i < gmos.size(); i++) {
                const std::string p = d5 + "/" + gmos[i];
                std::vector<uint8_t> head(4096, (uint8_t)(i + 1));
                spit(p, head);
                (void)!std::system(("truncate -s 100M " + p).c_str());
            }
            spit(d5 + "/obj/" + gmos[0].substr(4, gmos[0].size() - 8) + ".face", small);   // read from disk by the runtime: never indexed
            spit(d5 + "/fx_shaders/lit/x/0000000000000000_mat.png", small);
            PackageMods m8; std::string l8;
            CHECK(m8.build(orig, package_size, d5, &l8, &err, kIndexExtendedBytes));
            CHECK(m8.lazy_active());
            CHECK(l8.find("do not fit") != std::string::npos);
            CHECK(l8.find("no room below 2 GiB") == std::string::npos);         // nothing left retail
            CHECK(m8.overrides().size() == 30);                                 // no NEW entry for the .face / fx picture
            auto placed_ok = [&] {   // placed ones lie past the package, below 2 GiB, and never overlap
                std::vector<std::pair<uint64_t, uint64_t>> r;
                for (const auto& o : m8.overrides()) if (o.start != kUnplaced) r.push_back({o.start, o.start + o.span});
                std::sort(r.begin(), r.end());
                bool ok = !r.empty();
                for (size_t i = 0; i < r.size(); i++) ok &= r[i].first >= package_size && r[i].second <= kMaxPackageBytes && (i == 0 || r[i - 1].second <= r[i].first);
                return ok;
            };
            CHECK(placed_ok());
            size_t unplaced = 0; for (const auto& o : m8.overrides()) unplaced += o.start == kUnplaced; 
            CHECK(unplaced > 0);
            BaseReader zero = [](uint8_t* d, uint32_t n, int64_t) { std::memset(d, 0, n); return (int64_t)n; };
            for (size_t i = 0; i < gmos.size(); i++) {   // look every one up in turn: each gets a place and reads its own bytes
                IndexEntry e; bool moved = false;
                const uint32_t crc = package_crc(gmos[i]);
                CHECK(m8.is_lazy(crc) && m8.bind(crc, &e, &moved));
                CHECK(e.size() == 100u << 20);
                std::vector<uint8_t> b(4096); uint32_t n = 0;
                CHECK(m8.read_package((int64_t)e.sector * kSectorSize, 4096, b.data(), &n, zero) && n == 4096 && b[0] == (uint8_t)(i + 1) && b[4095] == (uint8_t)(i + 1));
                IndexEntry e2; bool moved2 = true;
                CHECK(m8.bind(crc, &e2, &moved2) && !moved2 && e2.sector == e.sector);   // a second lookup keeps its place
                CHECK(placed_ok());
            }
            // a pack received online over a lazy model, then taken out (mod share): every model still reads its own bytes after
            {
                const std::string pk = d5 + "_pack.gmo";
                spit(pk, std::vector<uint8_t>(4096, 0xEE));
                (void)!std::system(("truncate -s 100M " + pk).c_str());
                const uint32_t c0 = package_crc(gmos[0]);
                IndexEntry e; PackageMods::OverrideUndo u;
                CHECK(m8.bind(c0, &e));   // the model has a place when the pack comes: the undo keeps that place
                CHECK(m8.add_override(gmos[0], pk, 100u << 20, &e, &u));
                std::vector<uint8_t> b(4096); uint32_t n = 0;
                CHECK(m8.read_package((int64_t)e.sector * kSectorSize, 4096, b.data(), &n, zero) && b[0] == 0xEE);
                for (size_t r = 0; r < 2; r++) for (size_t i = 1; i < gmos.size(); i++) { IndexEntry x; CHECK(m8.bind(package_crc(gmos[i]), &x)); }
                CHECK(m8.restore_override(u, &e));
                CHECK(m8.is_lazy(c0));
                for (size_t i = 0; i < gmos.size(); i++) {
                    IndexEntry x; CHECK(m8.bind(package_crc(gmos[i]), &x));
                    CHECK(m8.read_package((int64_t)x.sector * kSectorSize, 4096, b.data(), &n, zero) && b[0] == (uint8_t)(i + 1));
                    CHECK(placed_ok());
                }
                (void)!std::system(("rm -f " + pk).c_str());
            }
            (void)!std::system(("rm -rf " + d5).c_str());
        } else std::printf("SKIP lazy test: %zu fighter models in package_paths.txt\n", gmos.size());
    }
    std::string rm = "rm -rf " + dir; (void)!std::system(rm.c_str());
    if (g_fail == 0) std::printf("ALL PASSED\n"); else std::printf("%d FAILED\n", g_fail);
    return g_fail ? 1 : 0;
}
