// games/dissidia/runtime/package_mods.h — loose-file overrides for PACKAGE.BIN.
//
// Pure C++17, no runtime dependencies (host-testable: tests/test_package_mods.cpp).
//
// Package format (verified against the EU disc, see README "Modding: loose files"):
//   PACKAGE_INFO.BIN = 16-byte header { u32 0x20090218, "pack", u32 count, u32 0 }
//                      + count * 12-byte entries { u32 crc, u32 sector, u32 size_flags }
//     crc        = BZip2-style CRC32 (poly 0x04C11DB7, MSB-first, init ~0, final ~)
//                  of the LOWERCASE asset path ("obj/p_fiv100_1p.gmo")
//     sector     = byte offset in PACKAGE.BIN / 2048
//     size_flags = (flags << 28) | byte size          (flags: 0..3, load hints)
//   Entries are sorted by crc ascending and tile PACKAGE.BIN contiguously.
//
// An override file replaces an entry: the index served to the game is patched
// (size, and sector when the new file needs more sectors than the old one),
// and reads of PACKAGE.BIN inside the entry's sector span are served from the
// loose file. Grown entries are relocated to virtual sectors past the real end
// of PACKAGE.BIN so they never alias a neighbour.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace dissidia {

constexpr uint32_t kIndexMagic = 0x20090218u;
constexpr uint32_t kSectorSize = 2048u;
constexpr uint32_t kSizeMask = 0x0FFFFFFFu;
// The game keeps only 20 bits of an entry's sector (offset = sector * 2048, below 2 GiB): a file placed at a virtual
// offset of 2 GiB or more is seeked to with bit 31 lost, so bytes of some retail file are read in its place. Every
// served byte has to lie below this limit.
constexpr uint64_t kMaxPackageBytes = 0x80000000ull;
// The game loads PACKAGE_INFO.BIN into a fixed BSS buffer at 0x09B26BC0 (0x20F8C bytes, from the call
// arguments in FUN_08871938): the retail fallback. hooks_index.cpp moves the buffer to a host-heap block
// of kIndexExtendedBytes (retail entries + kIndexMaxNewEntries) when the patched index no longer fits it.
constexpr uint32_t kIndexBufferBytes = 0x20F8Cu;
constexpr uint32_t kRetailIndexEntries = 11043u;
constexpr uint32_t kIndexMaxNewEntries = 2000u;
constexpr uint32_t kIndexExtendedBytes =
    ((16u + (kRetailIndexEntries + kIndexMaxNewEntries) * 12u) + 0xFFu) & ~0xFFu;   // 0x26400

/// BZip2-style CRC32 of the exact bytes given (callers lowercase first).
uint32_t package_crc(const std::string& bytes);
/// Lowercase, '\\'->'/', strip leading "./" and "/" — the key the game hashes.
std::string normalize_asset_path(const std::string& rel);

struct IndexEntry {
    uint32_t crc = 0;
    uint32_t sector = 0;
    uint32_t size_flags = 0;
    uint32_t size() const { return size_flags & kSizeMask; }
    uint32_t flags() const { return size_flags >> 28; }
    uint32_t sectors() const { return (size() + kSectorSize - 1) / kSectorSize; }
};

struct PackageIndex {
    uint32_t magic = 0, tag = 0, reserved = 0;
    std::vector<IndexEntry> entries;
    bool parse(const uint8_t* data, size_t len, std::string* err);
    std::vector<uint8_t> serialize() const;
    const IndexEntry* find(uint32_t crc) const;   // binary search
};

struct Override {
    uint32_t crc = 0;
    std::string asset;       // normalized asset path, or "by_crc/XXXXXXXX" form
    std::string file;        // loose file on the host
    uint64_t start = 0;      // byte offset in (virtual) PACKAGE.BIN
    uint64_t span = 0;       // bytes reserved (whole sectors)
    uint32_t size = 0;       // file size in bytes
    bool is_new = false;     // crc not present in the original index
    bool relocated = false;  // moved past the real end of PACKAGE.BIN
    bool has_retail = false; // set_keep_retail matched it: `retail` is the untouched retail entry (its bytes are still served)
    IndexEntry retail;
    bool lazy = false;       // placed when the game looks it up (PackageMods::bind); start == kUnplaced until then
    uint32_t idx_flags = 0;  // the entry's flags nibble (a lazy entry is written into the game's index at each placement)
};
constexpr uint64_t kUnplaced = 1ull << 62;   // Override::start of a lazy override without a place (sorts last, matches no read)

/// A fighter's model file (obj/p_<code>_<n>p.gmo, obj/p_<code>_<n>p_a.gmo): what "HD models for the player only" switches.
bool is_fighter_model_asset(const std::string& norm);

/// reader(dest, n, offset) -> bytes read (short at EOF), used for the parts of a
/// PACKAGE.BIN read that are not overridden.
using BaseReader = std::function<int64_t(uint8_t*, uint32_t, int64_t)>;

/// Start listing `dir` and its file sizes on another thread; the next build() that scans `dir` takes the result (the Japanese voice pack: 5,700 files,
/// each a millisecond on Android's shared storage).
void package_mods_prescan(const std::string& dir);

class PackageMods {
public:
    /// Scan mods_dir and build the patched index + redirect table. package_size = size of the real PACKAGE.BIN. False
    /// (with err) if the original index is malformed; true with no overrides if the directory is missing or empty. NEW
    /// entries beyond index_capacity (bytes) are dropped loudly. extra_dirs are scanned after mods_dir, which wins for
    /// an asset in both.
    bool build(const std::vector<uint8_t>& original_index, uint64_t package_size,
               const std::string& mods_dir, std::string* log, std::string* err,
               uint32_t index_capacity = kIndexBufferBytes,
               const std::vector<std::string>& extra_dirs = {});

    /// Add (or replace) the override of an EXISTING index entry after build (a pack received online): the entry is
    /// moved to fresh virtual sectors past every other override, so nothing already served moves. `out` gets the entry
    /// as it must now read in the game's in-memory index. False if the asset is not in the index.
    bool add_override(const std::string& asset, const std::string& file, uint32_t size, IndexEntry* out);

    /// What add_override replaced, so it can be put back (a pack received online is only for the room it came in).
    struct OverrideUndo { uint32_t crc = 0; IndexEntry entry; bool had = false; Override prev; };
    /// add_override that also fills `undo` with the entry and the override (if any) it replaced.
    bool add_override(const std::string& asset, const std::string& file, uint32_t size, IndexEntry* out, OverrideUndo* undo);
    /// Put back what add_override replaced: the index entry as it was, and the earlier override of that asset (or none).
    /// `out` gets the entry as it must now read in the game's in-memory index. False if the entry is gone.
    bool restore_override(const OverrideUndo& undo, IndexEntry* out);

    /// Model files (obj/) that do not all fit below 2 GiB together are lazy: each gets a place in the virtual
    /// PACKAGE.BIN only when the game looks its entry up, taking the room of the files placed longest ago. is_lazy: is
    /// `crc` such an entry. bind: `out` = its entry as the game's index must read now; `moved` = it was given a new
    /// place.
    bool is_lazy(uint32_t crc) const { return lazy_crcs_.count(crc) != 0; }
    bool bind(uint32_t crc, IndexEntry* out, bool* moved = nullptr);
    bool lazy_active() const { return !lazy_crcs_.empty(); }

    /// Serve the bytes [start, start+size) of PACKAGE.BIN from `file` without an index entry (data an xdelta mod
    /// appended past the last entry, which its code reads by offset). Call after build() with a package_size that
    /// already included the region, so relocated entries were placed past it. False if it overlaps an override.
    bool add_region(uint64_t start, const std::string& file, uint32_t size, const std::string& asset = "<appended data>");

    /// Files of one scanned directory to leave out (normalised asset paths relative to it, as normalize_asset_path
    /// gives them): the files of a mod that is switched off but lies loose in the mods folder. Set before build().
    void set_skipped(const std::string& dir, std::set<std::string> rels) { skipped_[dir] = std::move(rels); }

    /// Overrides of existing entries whose normalised path `keep` accepts are always moved to virtual sectors (even
    /// when they would fit the retail span), so the retail bytes stay readable: Override::retail is their old entry.
    void set_keep_retail(std::function<bool(const std::string&)> keep) { keep_retail_ = std::move(keep); }

    /// The largest file accepted for an asset (0 = no limit): a bigger one is left out and the retail file stays, since the
    /// game reads a model into a block of fixed size without checking. Set before build(); add_override obeys it too.
    void set_size_limit(std::function<uint32_t(const std::string& norm, uint32_t size)> limit) { size_limit_ = std::move(limit); }
    struct TooBig { std::string asset, file; uint32_t size, limit; };
    const std::vector<TooBig>& too_big() const { return too_big_; }

    /// An asset two scanned files both supply: `used` (from the earlier directory) wins over `unused`.
    struct Duplicate { uint32_t crc; std::string asset, used, unused; };
    const std::vector<Duplicate>& duplicates() const { return duplicates_; }

    bool empty() const { return overrides_.empty(); }
    const std::vector<Override>& overrides() const { return overrides_; }
    const std::vector<uint8_t>& patched_index() const { return patched_; }

    /// Serve a PACKAGE_INFO.BIN read from the patched index (always true).
    bool read_index(int64_t off, uint32_t size, uint8_t* dest, uint32_t* nread) const;
    /// Serve a PACKAGE.BIN read. Returns false when [off, off+size) touches no
    /// override (caller does the normal host read).
    bool read_package(int64_t off, uint32_t size, uint8_t* dest, uint32_t* nread,
                      const BaseReader& base) const;

private:
    uint64_t package_size_ = 0;
    std::vector<Override> overrides_;   // sorted by start, non-overlapping
    std::vector<uint8_t> patched_;
    std::map<std::string, std::set<std::string>> skipped_;
    std::vector<Duplicate> duplicates_;
    std::function<bool(const std::string&)> keep_retail_;
    std::function<uint32_t(const std::string&, uint32_t)> size_limit_;
    std::vector<TooBig> too_big_;
    std::set<uint32_t> lazy_crcs_;
    uint64_t lazy_lo_ = 0, lazy_hi_ = 0, lazy_next_ = 0;   // the lazy window and where the next placement goes (sectors)
};

/// Reads one asset by path for the game module's own use (UI theme etc.): a loose file under mods_dir (<mods>/<path> or
/// <mods>/by_crc/<crc>[.bin]) wins, else the entry from <data_dir>/PACKAGE.BIN through PACKAGE_INFO.BIN. The index is
/// parsed once per data_dir. False when the asset is in neither.
bool read_asset(const std::string& data_dir, const std::string& mods_dir, const std::string& asset,
                std::vector<uint8_t>* out);

/// Where the retail entry of `asset` lies in <data_dir>/PACKAGE.BIN (byte offset and size), from PACKAGE_INFO.BIN.
bool asset_location(const std::string& data_dir, const std::string& asset, uint64_t* off, uint32_t* size);

}  // namespace dissidia
