// games/dissidia/runtime/saveguard.cpp - keeps a character's save record from being damaged by tag / FFA code before the save is written.
//
// 30 Nov 2026 (Deck): after an FFA with a human reserve (Kain + Terra) the autosave held Terra's record with level 0 and Kain's ability ids relabelled
// to hers (the output of tagteam.cpp record_for_raw's "made from the side record" clone) - the game then saw Terra as an unlearned character. The exact writer
// was not pinned down (the retail post-battle booking of the synthetic FFA team rows is the suspect), so the save is guarded instead:
//   - after a save loads (or is written) the 31 character records at 0x08BAFC90 (0x778 bytes each, byte 0 = charId, byte 1 = level, +0x3C0..+0x600 the ability list)
//     are snapshotted;
//   - before the next save is written every record is compared with its snapshot: a record that lost its level (or got a bad level), changed its id, or now carries
//     another character's ability list is put back from the snapshot, with a loud [SAVEGUARD] line. Normal progress (exp, stats, a level-up, new abilities) is kept.
// PSPRECOMP_SAVEGUARD=0: off. PSPRECOMP_SAVEGUARD_TEST=<charId>: test aid, damages that record (level 0 + another character's ability list) right after a load and runs the check.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern void (*g_psp_savedata_hook)(uint8_t* rdram, uint32_t param, uint32_t mode, bool after, int32_t result);
void dissidia_net_records_put_back(uint8_t* rdram, bool release);   // roster.cpp: a received pack's characters as before the pack

namespace {
constexpr uint32_t kTab = 0x08BAFC90u, kStride = 0x778u, kChars = 31u, kAbil = 0x3C0u, kAbilEnd = 0x600u;
std::vector<uint8_t> g_snap;   // kChars records as of the last load / save; empty = none
inline uint8_t* rec(uint8_t* ram, uint32_t i) { return ram + ((kTab + i * kStride) & 0x07FFFFFFu); }
bool table_sane(uint8_t* ram) { return rec(ram, 0)[0] == 1 && rec(ram, 1)[0] == 2 && rec(ram, 2)[0] == 3; }
void take(uint8_t* ram) { g_snap.assign(rec(ram, 0), rec(ram, 0) + kChars * kStride); }
// the ability list's low bytes (the high byte is the owner's id, which a relabelled clone changes)
bool same_list(const uint8_t* a, const uint8_t* b, int* n) {
    int cnt = 0;
    for (uint32_t o = kAbil; o < kAbilEnd; o += 2) { if (a[o] != b[o]) return false; if (a[o]) cnt++; }
    *n = cnt; return cnt >= 3;
}
void check_and_restore(uint8_t* ram);
void hook(uint8_t* ram, uint32_t param, uint32_t mode, bool after, int32_t result) {
    static const bool off = std::getenv("PSPRECOMP_SAVEGUARD") && std::getenv("PSPRECOMP_SAVEGUARD")[0] == '0';
    if (off || !ram || mode >= 8u) return;
    const bool is_save = (mode == 1u || mode == 3u || mode == 5u);
    if (!after && !is_save) return;
    if (after && result != 0) return;
    {   // the request's data buffer must hold the live record table (listload / save use the game's own save block at 0x08BAFC40; autoload goes through a temporary buffer)
        const uint32_t buf = *reinterpret_cast<uint32_t*>(ram + ((param + 0x74u) & 0x07FFFFFFu)), sz = *reinterpret_cast<uint32_t*>(ram + ((param + 0x7Cu) & 0x07FFFFFFu));
        if (buf > kTab || kTab + kChars * kStride > buf + sz) return; }
    if (!table_sane(ram)) return;
    // only the main game data (saveName "GameData.."; the dialog's request struct: +0x4C): ExtGameData / FCard / Quest loads must not take a damaged table as the baseline
    if (std::memcmp(ram + ((param + 0x4Cu) & 0x07FFFFFFu), "GameData", 8) != 0) return;
    if (after) { take(ram);   // a save that loaded / was written: the new baseline
        if (const char* t = std::getenv("PSPRECOMP_SAVEGUARD_TEST")) { if (after && !is_save) {   // test aid: right after the load damage the record the way the Deck save was damaged and run the check
            const uint32_t id = static_cast<uint32_t>(std::atoi(t)), other = id == 24u ? 23u : 24u;
            if (id >= 1 && id <= kChars) { uint8_t* r = rec(ram, id - 1); const uint8_t* o = rec(ram, other - 1);
                std::memcpy(r, o, kStride); r[0] = static_cast<uint8_t>(id); r[1] = 0;
                for (uint32_t k = kAbil; k < kAbilEnd; k += 2) if (r[k + 1] == other) r[k + 1] = static_cast<uint8_t>(id);
                std::fprintf(stderr, "[SAVEGUARD] TEST: record of char %u damaged on purpose (level 0, char %u's abilities)\n", id, other);
                check_and_restore(ram); std::fprintf(stderr, "[SAVEGUARD] TEST: char %u level now %u\n", id, rec(ram, id - 1)[1]); } } }
        return; }
    dissidia_net_records_put_back(ram, false);   // 16 Dec: a received pack never changes the save (its characters gain nothing in that room)
    if (g_snap.size() != kChars * kStride) { take(ram); return; }   // first save without a load seen: nothing to compare with
    check_and_restore(ram);
    take(ram);
}
void check_and_restore(uint8_t* ram) {
    int fixed = 0;
    for (uint32_t i = 0; i < kChars; i++) {
        uint8_t* c = rec(ram, i); const uint8_t* s = g_snap.data() + i * kStride;
        if (s[0] == 0 || s[1] == 0 || s[1] > 100) continue;   // the baseline itself was not a learned character: nothing to restore
        const char* why = nullptr; int n = 0;
        if (c[0] != s[0]) why = "id changed";
        else if (c[1] == 0 || c[1] > 100) why = "level lost";
        else {
            for (uint32_t j = 0; j < kChars && !why; j++) { if (j == i) continue;
                const uint8_t* o = rec(ram, j); const uint8_t* so = g_snap.data() + j * kStride;
                if (!same_list(c, s, &n) && same_list(c, o, &n) && !same_list(s, so, &n)) why = "carries another character's ability list"; }
        }
        if (!why) continue;
        std::fprintf(stderr, "[SAVEGUARD] !!! record of char %u was damaged before the save (%s: level %u -> %u, id %u -> %u); put back from the snapshot (level %u)\n",
                     s[0], why, s[1], c[1], s[0], c[0], s[1]);
        std::memcpy(c, s, kStride); fixed++;
    }
    if (fixed) std::fprintf(stderr, "[SAVEGUARD] %d record(s) restored before the save was written\n", fixed);
}
}
// called from hooks_main.cpp (also keeps this object linked: it sits in a static library, a bare static initializer would be dropped)
void dissidia_saveguard_init() { g_psp_savedata_hook = hook; }
