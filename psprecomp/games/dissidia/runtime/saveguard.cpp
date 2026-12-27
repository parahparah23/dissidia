// games/dissidia/runtime/saveguard.cpp - keeps a character's save record from being damaged by tag / FFA code before the save is written.
//
// After an FFA with a human reserve the autosave can hold a reserve's record with level 0 and another character's
// ability ids (likely the retail post-battle booking of the synthetic FFA team rows; not pinned down), so the save is
// guarded instead:
//   - after a save loads (or is written) the 31 character records at 0x08BAFC90 (0x778 bytes each, byte 0 = charId, byte 1 = level, +0x3C0..+0x600 the ability list)
//     are snapshotted;
//   - before the next save is written every record is compared with its snapshot: a record that lost its level (or got a bad level), changed its id, or now carries
//     another character's ability list is put back from the snapshot, with a loud [SAVEGUARD] line. Normal progress (exp, stats, a level-up, new abilities) is kept.
//   - a battle of our lobby (dissidia_loadout_guard_begin, at its setup) may not change what a character wears: the 5
//     loadouts and the learned abilities of all 31 records are kept, and put back before a save in that battle and when the battle is left. Only
//     retail's own changes stay: the accessories the result says wore out (dissidia_loadout_guard_wear) and the summonstone. PSPRECOMP_LOADOUTGUARD_OLD=1: off.
//   - no character may wear an item the save does not own (owned_check): checked before a save is written and once a second outside battles, in all 5 sets.
//     The owned items are lists of {u16 id, s8 count, u8 flags} sorted by id. PSPRECOMP_OWNGUARD_OLD=1: off. PSPRECOMP_OWNGUARD_TEST=1: test aid, puts an item with
//     count 0 on every character, once.
// PSPRECOMP_SAVEGUARD_TEST=<charId>: test aid, damages that record (level 0 + another character's ability list) right
// after a load and runs the check.
#include <cstdint>
#include "psp_env_hot.h"
#include "psp_memory.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern void (*g_psp_savedata_hook)(uint8_t* rdram, uint32_t param, uint32_t mode, bool after, int32_t result);
void dissidia_net_records_put_back(uint8_t* rdram, bool release);   // roster.cpp: a received pack's characters as before the pack
std::vector<std::string> dissidia_xmod_active_dirs();   // xdelta_mods.cpp
void dissidia_tagteam_intro_unhold(uint8_t* ram);   // tagteam.cpp: the held BANTER INTRO out of the save

namespace {
constexpr uint32_t kTab = 0x08BAFC90u, kStride = 0x778u, kChars = 31u, kAbil = 0x3C0u, kAbilEnd = 0x600u;
std::vector<uint8_t> g_snap;   // kChars records as of the last load / save; empty = none
inline uint8_t* rec(uint8_t* ram, uint32_t i) { return ram + psp_off((kTab + i * kStride)); }
bool table_sane(uint8_t* ram) { return rec(ram, 0)[0] == 1 && rec(ram, 1)[0] == 2 && rec(ram, 2)[0] == 3; }
void take(uint8_t* ram) { g_snap.assign(rec(ram, 0), rec(ram, 0) + kChars * kStride); }
// the ability list's low bytes (the high byte is the owner's id, which a relabelled clone changes)
bool same_list(const uint8_t* a, const uint8_t* b, int* n) {
    int cnt = 0;
    for (uint32_t o = kAbil; o < kAbilEnd; o += 2) { if (a[o] != b[o]) return false; if (a[o]) cnt++; }
    *n = cnt; return cnt >= 3;
}
void check_and_restore(uint8_t* ram);
constexpr uint32_t kSet0 = 0x10u, kSetSize = 0xC6u, kSets = 5u, kSetAcc = 0xA2u, kSetStone = 0xBAu, kCurSet = 0x773u, kAbilList = 0x3EEu, kAbilN = 150u;
std::vector<uint8_t> g_loadouts;   // the kChars records at the setup of the running lobby battle; empty = none running
void loadout_check(uint8_t* ram) {
    if (g_loadouts.empty() || !table_sane(ram)) return;
    for (uint32_t i = 0; i < kChars; i++) {
        uint8_t* c = rec(ram, i); const uint8_t* s = g_loadouts.data() + i * kStride;
        if (c[0] != s[0] || s[1] == 0) continue;   // (another id: check_and_restore)
        int n = 0;
        for (uint32_t k = 0; k < kSets; k++) for (uint32_t o = 0; o < kSetStone; o += 2) {
            uint8_t* a = c + kSet0 + kSetSize * k + o; const uint8_t* b = s + kSet0 + kSetSize * k + o;
            if (a[0] == b[0] && a[1] == b[1]) continue;
            a[0] = b[0]; a[1] = b[1]; n++;
        }
        if (c[kCurSet] != s[kCurSet]) { c[kCurSet] = s[kCurSet]; n++; }
        // The learned abilities (150 x {s16 id, u16 AP, u16 flags}, -1 = end): a battle adds AP and teaches abilities of the character's own (or general, 0x40nn).
        bool bad = false; uint32_t k = 0;
        for (; k < kAbilN && !bad; k++) {
            const uint8_t* b = s + kAbilList + 6u * k; const uint8_t* a = c + kAbilList + 6u * k;
            if (b[0] == 0xFF && b[1] == 0xFF) break;
            bad = a[0] != b[0] || a[1] != b[1] || (a[2] | a[3] << 8) < (b[2] | b[3] << 8) || (b[4] & ~a[4]) != 0;
        }
        for (; k < kAbilN && !bad; k++) { const uint8_t* a = c + kAbilList + 6u * k; if (a[0] == 0xFF && a[1] == 0xFF) break; bad = a[1] != s[0] && a[1] != 0x40u; }
        if (bad) { std::memcpy(c + kAbilList, s + kAbilList, 6u * kAbilN); std::fprintf(stderr, "[SAVEGUARD] !!! the battle damaged char %u's learned abilities in the save; put back as at the battle's start\n", s[0]); }
        if (n) std::fprintf(stderr, "[SAVEGUARD] !!! the battle changed char %u's loadout in the save (%d values); put back as at the battle's start\n", s[0], n);
    }
}
constexpr uint32_t kOwnEquip = kTab + 0xE788u, kOwnAcc = kTab + 0xF234u, kSetEquip = 0x9Au, kIds = 1024u;
bool owned_list(uint8_t* ram, uint32_t at, int8_t* cnt) {   // counts by id (an id the list lacks: 0, or with an ISO patch on, not ours to judge: Emendatus keeps the items it adds elsewhere); false = the list is not there (no save loaded)
    std::memset(cnt, dissidia_xmod_active_dirs().empty() ? 0 : 0x7F, kIds); int last = -1, n = 0;
    for (const uint8_t* p = ram + psp_off(at); n < static_cast<int>(kIds); p += 4, n++) {
        const int id = p[0] | p[1] << 8; if (id <= last || id >= static_cast<int>(kIds)) break;
        cnt[id] = static_cast<int8_t>(p[2]); last = id; }
    return n >= 100;
}
void owned_check(uint8_t* ram) {
    static const bool off = ENV_HOT("PSPRECOMP_OWNGUARD_OLD") != nullptr; static bool test = ENV_HOT("PSPRECOMP_OWNGUARD_TEST") != nullptr;
    static int8_t cnt[2][kIds];
    if ((off && !test) || !table_sane(ram) || !owned_list(ram, kOwnEquip, cnt[0]) || !owned_list(ram, kOwnAcc, cnt[1])) return;
    if (test) { int id = 1; while (id < 590 && cnt[1][id] > 0) id++;
        for (uint32_t i = 0; i < kChars; i++) { uint8_t* a = rec(ram, i) + kSet0 + kSetAcc; a[0] = static_cast<uint8_t>(id); a[1] = static_cast<uint8_t>(id >> 8); }
        test = false; std::fprintf(stderr, "[OWNGUARD] TEST: accessory %d (owned %d) on every character\n", id, cnt[1][id]); }
    int bad = 0;
    for (uint32_t i = 0; i < kChars; i++) for (uint32_t k = 0; k < kSets; k++) {
        uint8_t* w = rec(ram, i) + kSet0 + kSetSize * k + kSetEquip;   // 4 equipment, then 10 accessories (s16, -1 = empty)
        for (int j = 0; j < 14; j++) {
            const int id = static_cast<int16_t>(w[2 * j] | w[2 * j + 1] << 8); if (id < 0) continue;
            const int first = j < 4 ? 0 : 4; int same = 1;
            for (int q = first; q < j; q++) same += (w[2 * q] | w[2 * q + 1] << 8) == id;
            if (id >= static_cast<int>(kIds) ? !dissidia_xmod_active_dirs().empty() : same <= cnt[j >= 4][id]) continue;
            bad++; if (off) continue;
            std::fprintf(stderr, "[OWNGUARD] !!! char %u set %c wore %s %d, which the save does not own: taken off\n", rec(ram, i)[0], 'A' + static_cast<int>(k), j < 4 ? "equipment" : "accessory", id);
            w[2 * j] = w[2 * j + 1] = 0xFF; }
    }
    if (off || ENV_HOT("PSPRECOMP_OWNGUARD_TEST")) { static int said = -1; if (said != bad) std::fprintf(stderr, "[OWNGUARD] %d item(s) not owned%s\n", bad, off ? ", left on" : " taken off"); said = bad; }
}
void hook(uint8_t* ram, uint32_t param, uint32_t mode, bool after, int32_t result) {
    static const bool off = ENV_HOT("PSPRECOMP_SAVEGUARD") && ENV_HOT("PSPRECOMP_SAVEGUARD")[0] == '0';
    if (!ram || mode >= 8u) return;
    const bool is_save = (mode == 1u || mode == 3u || mode == 5u);
    if (!after && is_save) dissidia_tagteam_intro_unhold(ram);
    if (off) return;
    if (!after && !is_save) return;
    if (after && result != 0) return;
    {   // the request's data buffer must hold the live record table (listload / save use the game's own save block at 0x08BAFC40; autoload goes through a temporary buffer)
        const uint32_t buf = *reinterpret_cast<uint32_t*>(ram + psp_off((param + 0x74u))), sz = *reinterpret_cast<uint32_t*>(ram + psp_off((param + 0x7Cu)));
        if (buf > kTab || kTab + kChars * kStride > buf + sz) return; }
    if (!table_sane(ram)) return;
    // only the main game data (saveName "GameData.."; the dialog's request struct: +0x4C): ExtGameData / FCard / Quest loads must not take a damaged table as the baseline
    if (std::memcmp(ram + psp_off((param + 0x4Cu)), "GameData", 8) != 0) return;
    if (after) { take(ram);   // a save that loaded / was written: the new baseline
        if (const char* t = ENV_HOT("PSPRECOMP_SAVEGUARD_TEST")) { if (after && !is_save) {   // test aid: right after the load damage the record the way the Deck save was damaged and run the check
            const uint32_t id = static_cast<uint32_t>(std::atoi(t)), other = id == 24u ? 23u : 24u;
            if (id >= 1 && id <= kChars) { uint8_t* r = rec(ram, id - 1); const uint8_t* o = rec(ram, other - 1);
                std::memcpy(r, o, kStride); r[0] = static_cast<uint8_t>(id); r[1] = 0;
                for (uint32_t k = kAbil; k < kAbilEnd; k += 2) if (r[k + 1] == other) r[k + 1] = static_cast<uint8_t>(id);
                std::fprintf(stderr, "[SAVEGUARD] TEST: record of char %u damaged on purpose (level 0, char %u's abilities)\n", id, other);
                check_and_restore(ram); std::fprintf(stderr, "[SAVEGUARD] TEST: char %u level now %u\n", id, rec(ram, id - 1)[1]); } } }
        return; }
    loadout_check(ram);
    dissidia_net_records_put_back(ram, false);   // a received pack never changes the save (its characters gain nothing in that room)
    owned_check(ram);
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
uint32_t dissidia_loadout_hash(uint8_t* ram);
void dissidia_loadout_guard_begin(uint8_t* ram) {
    if (table_sane(ram) && !ENV_HOT("PSPRECOMP_LOADOUTGUARD_OLD")) { g_loadouts.assign(rec(ram, 0), rec(ram, 0) + kChars * kStride); std::fprintf(stderr, "[SAVEGUARD] battle setup: loadouts and abilities %08X\n", dissidia_loadout_hash(ram)); } else g_loadouts.clear();
}
void dissidia_loadout_guard_wear(uint8_t* ram, uint16_t id, uint16_t repl) {   // the booking wore out item id: retail put repl (or nothing) in its place, also on others when none is left
    for (uint32_t i = 0; i < kChars && !g_loadouts.empty(); i++) for (uint32_t k = 0; k < kSets; k++) for (uint32_t o = 0; o < 20u; o += 2) {
        const uint8_t* a = rec(ram, i) + kSet0 + kSetSize * k + kSetAcc + o; uint8_t* b = g_loadouts.data() + i * kStride + kSet0 + kSetSize * k + kSetAcc + o;
        const uint16_t now = static_cast<uint16_t>(a[0] | a[1] << 8);
        if ((b[0] | b[1] << 8) == id && (now == 0xFFFFu || now == repl)) { b[0] = a[0]; b[1] = a[1]; }
    }
}
void dissidia_loadout_guard_test(uint8_t* ram) {   // test aid PSPRECOMP_LOADOUTGUARD_TEST=1 (savebook_hook): the damage of a wrong booking: every character gets the next one's gear and abilities
    if (!ENV_HOT("PSPRECOMP_LOADOUTGUARD_TEST")) return;
    const std::vector<uint8_t> t(rec(ram, 0), rec(ram, 0) + kChars * kStride);
    for (uint32_t i = 0; i < kChars; i++) std::memcpy(rec(ram, i) + kSet0, t.data() + ((i + 1) % kChars) * kStride + kSet0, kAbilList + 6u * kAbilN - kSet0);
    std::fprintf(stderr, "[SAVEGUARD] TEST: every record carries another character's loadouts and abilities\n");
}
uint32_t dissidia_loadout_hash(uint8_t* ram) {   // all loadouts and learned ability ids (test log)
    uint32_t h = 2166136261u; for (uint32_t i = 0; i < kChars; i++) { const uint8_t* c = rec(ram, i);
        for (uint32_t o = kSet0; o < kAbilList; o++) if ((o - kSet0) % kSetSize < kSetStone) h = (h ^ c[o]) * 16777619u;
        for (uint32_t k = 0; k < kAbilN; k++) h = (((h ^ c[kAbilList + 6u * k]) * 16777619u) ^ c[kAbilList + 6u * k + 1u]) * 16777619u; }
    return h;
}
void dissidia_saveguard_frame(uint8_t* ram) {   // every frame end: the battle overlay (id 1) is gone = the battle was left, the player may change his gear again
    if (ram[psp_off(0x089DD4C0u)] == 1) return;
    static uint32_t tick = 0; if (g_loadouts.empty()) { if (++tick % 60u == 0) owned_check(ram); return; }
    const uint32_t was = dissidia_loadout_hash(ram); loadout_check(ram);
    std::fprintf(stderr, "[SAVEGUARD] battle left: loadouts and abilities %08X -> %08X\n", was, dissidia_loadout_hash(ram));
    g_loadouts.clear();
}
void dissidia_saveguard_init() { g_psp_savedata_hook = hook; }
