// Host test for PackageMods::add_override's undo (restore_override): a pack received online is taken out again when
// its room is over (net_packs.cpp), so the index and the served files must read exactly as before it came.
// Synthetic index and files: needs no game data.   tests/run_package_mods_test.sh runs it.
#include "../runtime/package_mods.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace dissidia;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static void spit(const std::string& p, size_t n, uint8_t fill) {
    std::filesystem::create_directories(std::filesystem::path(p).parent_path());
    std::ofstream f(p, std::ios::binary);
    std::vector<uint8_t> d(n, fill);
    f.write(reinterpret_cast<const char*>(d.data()), (std::streamsize)d.size());
}
static uint8_t base_byte(int64_t off) { return (uint8_t)(off * 7 + 3); }
static std::vector<uint8_t> read(const PackageMods& m, uint64_t off, uint32_t n) {   // what the game reads at a package offset
    std::vector<uint8_t> out(n, 0);
    uint32_t got = 0;
    auto base = [](uint8_t* d, uint32_t k, int64_t o) -> int64_t { for (uint32_t i = 0; i < k; i++) d[i] = base_byte(o + i); return k; };
    if (!m.read_package((int64_t)off, n, out.data(), &got, base)) base(out.data(), n, (int64_t)off);
    return out;
}
static const IndexEntry* entry(const PackageMods& m, uint32_t crc, PackageIndex* keep) {
    std::string err;
    if (!keep->parse(m.patched_index().data(), m.patched_index().size(), &err)) return nullptr;
    return keep->find(crc);
}

int main() {
    const char* tmp = std::getenv("TMPDIR");
    const std::string root = std::string(tmp && *tmp ? tmp : "/tmp") + "/test_package_mods_undo";
    std::filesystem::remove_all(root);
    const std::string mods = root + "/mods", net = root + "/net_cache";

    const std::vector<std::string> names = {"obj/p_a.objx", "obj/p_b.gmo", "voice/c.scd"};
    PackageIndex idx;
    idx.magic = kIndexMagic;
    uint32_t sector = 0;
    for (const std::string& n : names) {
        IndexEntry e;
        e.crc = package_crc(n);
        e.sector = sector;
        e.size_flags = (1u << 28) | 5000u;   // a flag nibble that must survive
        sector += e.sectors();
        idx.entries.push_back(e);
    }
    std::sort(idx.entries.begin(), idx.entries.end(), [](const IndexEntry& a, const IndexEntry& b) { return a.crc < b.crc; });
    const std::vector<uint8_t> original = idx.serialize();
    const uint64_t package_size = (uint64_t)sector * kSectorSize;

    spit(mods + "/obj/p_b.gmo", 7000, 0xB1);   // this player's own mod of p_b (an installed outfit)
    spit(net + "/a.bin", 9000, 0xA2);          // the online pack's two files
    spit(net + "/b.bin", 3000, 0xB2);

    PackageMods m;
    std::string log, err;
    CHECK(m.build(original, package_size, mods, &log, &err));
    const std::vector<uint8_t> built = m.patched_index();
    const size_t built_overrides = m.overrides().size();
    const uint32_t crc_a = package_crc("obj/p_a.objx"), crc_b = package_crc("obj/p_b.gmo"), crc_c = package_crc("voice/c.scd");
    PackageIndex k0;
    const IndexEntry* b0 = entry(m, crc_b, &k0);
    CHECK(b0 && b0->size() == 7000);
    const IndexEntry b_before = b0 ? *b0 : IndexEntry{};
    const std::vector<uint8_t> b_bytes_before = read(m, (uint64_t)b_before.sector * kSectorSize, 7000);
    CHECK(b_bytes_before == std::vector<uint8_t>(7000, 0xB1));

    // the pack goes in
    IndexEntry ea, eb;
    PackageMods::OverrideUndo ua, ub;
    CHECK(m.add_override("obj/p_a.objx", net + "/a.bin", 9000, &ea, &ua));
    CHECK(m.add_override("OBJ\\P_B.GMO", net + "/b.bin", 3000, &eb, &ub));
    CHECK(!ua.had && ua.crc == crc_a);
    CHECK(ub.had && ub.crc == crc_b && ub.prev.file == mods + "/obj/p_b.gmo");
    CHECK(ea.size() == 9000 && ea.flags() == 1 && eb.size() == 3000);
    CHECK(read(m, (uint64_t)ea.sector * kSectorSize, 9000) == std::vector<uint8_t>(9000, 0xA2));
    CHECK(read(m, (uint64_t)eb.sector * kSectorSize, 3000) == std::vector<uint8_t>(3000, 0xB2));
    CHECK(m.patched_index() != built);

    // an asset the index lacks is refused, and leaves nothing to undo
    IndexEntry ex;
    PackageMods::OverrideUndo ux;
    CHECK(!m.add_override("obj/none.gmo", net + "/a.bin", 9000, &ex, &ux));

    // and comes out again (in the other order: the undo does not depend on it)
    IndexEntry ra, rb;
    CHECK(m.restore_override(ub, &rb));
    CHECK(m.restore_override(ua, &ra));
    CHECK(m.patched_index() == built);
    CHECK(m.overrides().size() == built_overrides);
    CHECK(rb.sector == b_before.sector && rb.size_flags == b_before.size_flags);
    PackageIndex k1;
    const IndexEntry* a1 = entry(m, crc_a, &k1);
    CHECK(a1 && a1->size() == 5000 && a1->flags() == 1 && ra.sector == a1->sector);
    CHECK(read(m, (uint64_t)a1->sector * kSectorSize, 5000) == read(PackageMods(), (uint64_t)a1->sector * kSectorSize, 5000));   // retail bytes again
    CHECK(read(m, (uint64_t)b_before.sector * kSectorSize, 7000) == b_bytes_before);   // this player's own mod again
    const IndexEntry* c1 = entry(m, crc_c, &k1);
    CHECK(c1 && c1->size() == 5000);

    // a second room: in and out again, same result
    CHECK(m.add_override("obj/p_a.objx", net + "/a.bin", 9000, &ea, &ua));
    CHECK(m.restore_override(ua, &ra));
    CHECK(m.patched_index() == built);

    std::filesystem::remove_all(root);
    std::printf("%s (test_package_mods_undo)\n", g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
