// System > Cheats (10 Dec, TODO "cheat menu in Settings", issue #205 "all items unlocked and 99 of all items"): one-time edits of the
// loaded save in RAM; the game writes them to the memory stick at its next save. Every cheat first copies the saves into a backup
// (psp_savebackup, reason "manual": Settings > Saves lists it). Layout (US 012, found by diffing a played save against the
// issue #205 RAM image and matching the JP CWCheat codes, which sit 0x15264 higher):
//   0x08BBE418  equipment:   677 records of 4 bytes (u16 item id, rising; u8 count; u8 flags, 8 = owned), then 0xFFFF fillers
//   0x08BBEEC4  accessories: 590 records, same layout
//   0x08BBFA00  gil (u32);   0x08BBFA0C the table sizes (677, 590, 61, 14) - used to check a save is loaded and the layout matches
//   0x08BBF89C  summonstones: 64 slots of 4 bytes (id, uses, battles to recharge, flags: bit 1 owned), 61 summons in slots 0..60
//   0x08BCCB38  PP (save root 0x08BAED38 + 0x1DE00), 0x08BEE31C KP; the flag field at *0x089D726C (root + 0x1DF88, 4096 bits)
// (summons, PP, KP: as VCKing101/Dissidia012-pc docs/port/cheats.md, checked in that port's game screens).
// The PP Catalogue: update_list_param.bin (menu 0x08A2BD84) lists its items, each with the flag its purchase sets (+0x0E); closing the
// catalogue only ORs those flags in (menu 0x08A2DC10), so buying everything = setting them all (characters and costumes are items too).
// Level 100 + abilities: what the game's own builder does (main 0x088B3EDC) on the existing record (equipment kept): the level byte,
// the abilities of levels 1..100 (table *0x089D7364), then "master all" (0x088B8384) and the abilities mastering teaches
// (0x088B9BA0, table *0x089D728C) until nothing new comes.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "psp_memory.h"
#include "psp_settings.h"
#include "hle/psp_hle_io.h"
#include "../../../runtime/src/hle/psp_savebackup.h"

namespace {
uint8_t* g_ram = nullptr;
constexpr uint32_t kEquip = 0x08BBE418u, kAcc = 0x08BBEEC4u, kGil = 0x08BBFA00u, kSizes = 0x08BBFA0Cu;
constexpr uint32_t kSummons = 0x08BBF89Cu, kPP = 0x08BCCB38u, kKP = 0x08BEE31Cu, kFlagsPtr = 0x089D726Cu, kChars = 0x08BAFC90u;
constexpr uint32_t kEquipN = 677u, kAccN = 590u, kGilMax = 9999999u;
uint8_t* at(uint32_t a) { return g_ram + (a & 0x07FFFFFFu); }
uint32_t rd(uint32_t a) { uint32_t v; std::memcpy(&v, at(a), 4); return v; }
void wr(uint32_t a, uint32_t v) { std::memcpy(at(a), &v, 4); }
uint16_t rd16(uint32_t a) { uint16_t v; std::memcpy(&v, at(a), 2); return v; }

bool table_ok(uint32_t base, uint32_t n) { int prev = -1; for (uint32_t k = 0; k < n; k++) { const int id = rd16(base + 4u * k); if (id <= prev || id == 0xFFFF) return false; prev = id; } return rd16(base + 4u * n) == 0xFFFF; }
bool save_loaded() {
    if (!g_ram) return false;
    const uint8_t* c0 = at(0x08BAFC90u);   // the first character record (Warrior of Light): filled only once a save is loaded (the tables exist from boot)
    if (c0[0] != 1 || c0[1] < 1 || c0[1] > 100) return false;
    return rd(kSizes) == kEquipN && rd(kSizes + 4u) == kAccN && table_ok(kEquip, kEquipN) && table_ok(kAcc, kAccN);
}
bool g_backed_up = false;   // set by unlock_all: one backup covers all its steps
std::string backup() {
    if (g_backed_up) return "";
    const std::string ms0 = psp_io_ms0_host_path();
    if (ms0.empty()) return "no save folder";
    std::string id;
    const std::string e = psp_savebackup::snapshot(ms0 + "/PSP/SAVEDATA", ms0 + "/PSP/SAVEDATA_BACKUP", psp_savebackup::kManual, {}, &id);
    std::fprintf(stderr, "[CHEATS] saves backed up%s%s%s\n", id.empty() ? "" : " to ", id.c_str(), e.empty() ? "" : (" - ERROR " + e).c_str());
    return e;
}
std::string fill(uint32_t base, uint32_t n, const char* what) {
    if (!save_loaded()) return "Load a save first";
    if (!std::getenv("PSPRECOMP_NO_SAVE")) { const std::string e = backup(); if (!e.empty()) return "Backup failed: " + e; }
    uint32_t changed = 0;
    for (uint32_t k = 0; k < n; k++) { uint8_t* r = at(base + 4u * k); if (r[2] != 99 || !(r[3] & 8)) { r[2] = 99; r[3] = static_cast<uint8_t>(r[3] | 8); changed++; } }
    std::fprintf(stderr, "[CHEATS] %s: %u of %u set to 99\n", what, changed, n);
    return "Done: " + std::to_string(n) + " x99 - save in game to keep";
}
std::string all_equip() { return fill(kEquip, kEquipN, "equipment"); }
std::string all_acc() { return fill(kAcc, kAccN, "accessories"); }
std::string max_gil() {
    if (!save_loaded()) return "Load a save first";
    if (!std::getenv("PSPRECOMP_NO_SAVE")) { const std::string e = backup(); if (!e.empty()) return "Backup failed: " + e; }
    std::fprintf(stderr, "[CHEATS] gil %u -> %u\n", rd(kGil), kGilMax);
    wr(kGil, kGilMax);
    return "Done: 9,999,999 gil - save in game to keep";
}
// update_list_param.bin (the PP Catalogue: 326 items, 5 pages): each item's "bought" flag (record +0x0E), 326 distinct
const uint16_t kCatalogFlags[] = {24, 701, 703, 705, 707, 709, 711, 713, 715, 717, 719, 720, 721, 723, 727, 730, 735, 736, 737, 738, 739, 740, 741, 742, 743, 744, 745, 746, 747, 748, 749, 750, 751, 752, 753, 754, 755, 756, 757, 758, 759, 760, 761, 762, 763, 764, 765, 770, 771, 772, 773, 774, 775, 776, 777, 778, 779, 780, 781, 782, 783, 784, 785, 786, 787, 788, 789, 790, 791, 792, 793, 794, 795, 796, 797, 798, 799, 842, 843, 844, 846, 847, 848, 849, 850, 856, 857, 858, 859, 860, 861, 862, 863, 864, 865, 866, 867, 868, 869, 870, 871, 872, 873, 874, 875, 876, 877, 878, 879, 880, 881, 882, 883, 884, 885, 886, 887, 892, 893, 894, 895, 896, 901, 902, 903, 904, 905, 906, 907, 908, 909, 910, 911, 912, 913, 914, 915, 920, 921, 922, 925, 930, 931, 932, 933, 934, 935, 936, 937, 938, 939, 945, 946, 947, 948, 949, 950, 951, 955, 956, 957, 960, 961, 962, 963, 968, 969, 970, 971, 972, 973, 974, 975, 976, 977, 982, 983, 984, 985, 986, 987, 988, 989, 990, 995, 996, 1001, 1002, 1003, 1004, 1005, 1006, 1007, 1008, 1009, 1014, 1015, 1020, 1021, 1022, 1023, 1024, 1025, 1026, 1027, 1028, 1041, 1042, 1047, 1048, 1049, 1050, 1051, 1052, 1053, 1054, 1055, 1056, 1057, 1058, 1059, 1060, 1061, 1062, 1063, 1064, 1065, 1066, 1067, 1068, 1069, 1070, 1071, 1076, 1077, 1078, 1079, 1080, 1081, 1082, 1083, 1084, 1085, 1086, 1087, 1088, 1089, 1090, 1091, 1092, 1093, 1094, 1095, 1096, 1097, 1098, 1099, 1100, 1101, 1102, 1103, 1104, 1105, 1106, 1107, 1108, 1109, 1110, 1111, 1112, 1113, 1114, 1115, 1116, 1117, 1118, 1119, 1120, 1121, 1122, 1123, 1124, 1125, 1126, 1127, 1128, 1129, 1130, 1131, 1132, 1133, 1134, 1135, 1136, 1137, 1138, 1139, 1140, 1141, 1142, 1143, 1144, 1145, 1146, 1147, 1148, 1149, 1150, 1151, 1152, 1153, 1158, 1271, 1272, 1273, 1274, 1275, 1276, 1277, 1278, 1279, 1280, 1281, 1282, 1283, 1284};

std::string guard() {
    if (!save_loaded()) return "Load a save first";
    if (!std::getenv("PSPRECOMP_NO_SAVE")) { const std::string e = backup(); if (!e.empty()) return "Backup failed: " + e; }
    return std::string();
}
std::string all_summons() {
    std::string e = guard(); if (!e.empty()) return e;
    int n = 0;
    for (uint32_t k = 0; k < 61; k++) { uint8_t* r = at(kSummons + 4u * k); if (r[0] == 0xFF) continue; r[1] = 10; r[3] = 3; n++; }
    std::fprintf(stderr, "[CHEATS] summons: %d owned with 10 uses\n", n);
    return "Done: " + std::to_string(n) + " summons - save in game to keep";
}
std::string max_pp() { std::string e = guard(); if (!e.empty()) return e; std::fprintf(stderr, "[CHEATS] PP %u -> 9999999\n", rd(kPP)); wr(kPP, 9999999u); return "Done: 9,999,999 PP - save in game to keep"; }
std::string max_kp() { std::string e = guard(); if (!e.empty()) return e; std::fprintf(stderr, "[CHEATS] KP %u -> 9999999\n", rd(kKP)); wr(kKP, 9999999u); return "Done: 9,999,999 KP - save in game to keep"; }
std::string catalogue() {
    std::string e = guard(); if (!e.empty()) return e;
    const uint32_t f = rd(kFlagsPtr); if (!psp_guest_user_ok(f, 0x200)) return "Flag field not found";
    int n = 0;
    for (uint16_t b : kCatalogFlags) { uint32_t w = rd(f + (b >> 5) * 4u); const uint32_t m = 1u << (b & 31); if (!(w & m)) { wr(f + (b >> 5) * 4u, w | m); n++; } }
    std::fprintf(stderr, "[CHEATS] PP catalogue: %d of %d items newly bought\n", n, int(sizeof kCatalogFlags / sizeof kCatalogFlags[0]));
    return "Done: every catalogue item - save in game to keep";
}
// --- level 100 + abilities (tables read from RAM; see the head of the file) ---
int16_t rs16(uint32_t a) { return static_cast<int16_t>(rd16(a)); }
uint32_t abil_def(int id) {   // the ability table (*0x089D7294, 0x28-byte rows sorted by id)
    const uint32_t base = rd(0x089D7294u), n = rd(rd(0x089D7290u) + 8u);
    if (!psp_guest_user_ok(base, n * 0x28u)) return 0;
    for (uint32_t i = 0; i < n; i++) if (rs16(base + i * 0x28u) == id) return base + i * 0x28u;
    return 0;
}
int base_id(int id) { const uint32_t d = abil_def(id); if (!d) return -1; const int b = rs16(d + 8u); return b < 0 ? id : b; }   // 0x088B9E28
uint32_t list_find(uint32_t rec, int id) {   // 0x088B8414(rec, id, 1); rec = record + 0x10
    const int want = base_id(id);
    for (uint32_t k = 0; k < 150; k++) { const int v = rs16(rec + 0x3DEu + 6u * k); if (v == want) return rec + 0x3DEu + 6u * k; if (v == -1) break; }
    return 0;
}
bool list_add(uint32_t rec, int id) {   // 0x088B7ED4
    if (list_find(rec, id)) return false;
    for (uint32_t k = 0; k < 150; k++) { const uint32_t e = rec + 0x3DEu + 6u * k; if (rs16(e) == -1) { at(e)[0] = uint8_t(id); at(e)[1] = uint8_t(id >> 8); at(e)[2] = at(e)[3] = at(e)[4] = at(e)[5] = 0; return true; } }
    return false;
}
void master_all(uint32_t rec) {   // 0x088B8384 / 0x088B830C
    for (uint32_t k = 0; k < 150; k++) { const uint32_t e = rec + 0x3DEu + 6u * k; const int id = rs16(e); if (id == -1) break;
        const uint32_t d = abil_def(id); const uint32_t le = d ? list_find(rec, id) : 0; if (!le) continue;
        std::memcpy(at(le + 2u), at(d + 0x12u), 2); at(le + 4u)[0] |= 2; }
}
uint32_t table_row(uint32_t base_ptr, uint32_t count_ptr, int key) {   // 0x10-byte rows {key, count, entries}
    const uint32_t base = rd(base_ptr), n = rd(rd(count_ptr) + 8u);
    if (!psp_guest_user_ok(base, n * 0x10u)) return 0;
    for (uint32_t i = 0; i < n; i++) if (static_cast<int32_t>(rd(base + i * 0x10u)) == key) return base + i * 0x10u;
    return 0;
}
int mastered(uint32_t rec) { int n = 0; for (uint32_t k = 0; k < 150; k++) { const uint32_t e = rec + 0x3DEu + 6u * k; if (rs16(e) == -1) break; if (at(e + 4u)[0] & 2) n++; } return n; }
int learn_round(uint32_t rec, int ch) {   // 0x088B9BA0: an ability whose two prerequisites are mastered (and enough are mastered) is taught
    const uint32_t row = table_row(0x089D728Cu, 0x089D7288u, ch); if (!row) return 0;
    const uint32_t n = rd(row + 4u), ents = rd(row + 8u); if (!psp_guest_user_ok(ents, n * 8u)) return 0;
    int added = 0; const int m = mastered(rec);
    for (uint32_t i = 0; i < n; i++) { const uint32_t e = ents + 8u * i; const int id = rs16(e);
        if (m < rs16(e + 2u) || list_find(rec, id)) continue;
        bool ok2 = true; for (int j = 0; j < 2; j++) { const int pre = rs16(e + 4u + 2u * j); if (pre == -1) continue; const uint32_t le = list_find(rec, pre); if (!le || !(at(le + 4u)[0] & 2)) ok2 = false; }
        if (ok2 && list_add(rec, id)) added++; }
    return added;
}
std::string level100() {
    std::string e = guard(); if (!e.empty()) return e;
    int chars = 0, abil = 0;
    for (uint32_t i = 0; i < 31; i++) {
        const uint32_t r = kChars + i * 0x778u; const int ch = at(r)[0]; if (ch <= 0 || ch > 0x3F) continue;
        const uint32_t rec = r + 0x10u; const int before = [&] { int n = 0; while (n < 150 && rs16(rec + 0x3DEu + 6u * n) != -1) n++; return n; }();
        at(r)[1] = 100;
        if (const uint32_t lv = table_row(0x089D7364u, 0x089D7360u, ch)) {   // the abilities of levels 1..100 (0x088B6DDC rows: level byte, 3 ids)
            const uint32_t n = rd(lv + 4u), ents = rd(lv + 8u);
            if (psp_guest_user_ok(ents, n * 8u)) for (uint32_t k = 0; k < n; k++) if (at(ents + 8u * k)[0] <= 100) for (int j = 0; j < 3; j++) { const int id = rs16(ents + 8u * k + 2u + 2u * j); if (id != -1) list_add(rec, id); }
        }
        for (int guard_n = 0; guard_n < 50; guard_n++) { master_all(rec); if (!learn_round(rec, ch)) break; }
        master_all(rec);
        int after = 0; while (after < 150 && rs16(rec + 0x3DEu + 6u * after) != -1) after++;
        abil += after - before; chars++;
        std::fprintf(stderr, "[CHEATS] char %d: Lv100, abilities %d -> %d, all mastered (%d)\n", ch, before, after, mastered(rec));
    }
    return "Done: " + std::to_string(chars) + " characters, " + std::to_string(abil) + " new abilities - save in game to keep";
}
bool avail() { return save_loaded(); }
}  // namespace

static std::string unlock_all() {
    std::string e = guard(); if (!e.empty()) return e;
    g_backed_up = true;
    // The catalogue first: it unlocks the characters, which the level-100 step then covers.
    std::string (*const steps[])() = {catalogue, level100, all_equip, all_acc, all_summons, max_gil, max_pp, max_kp};
    int bad = 0;
    for (auto f : steps) { const std::string m = f(); if (m.rfind("Done", 0) != 0) { bad++; std::fprintf(stderr, "[CHEATS] unlock all: %s\n", m.c_str()); } }
    g_backed_up = false;
    return bad ? "Partly done - see the log; save in game to keep" : "Done: everything unlocked - save in game to keep";
}

void dissidia_cheats_register() {
    psp_settings_add_cheat({"Unlock Everything", "Every cheat below in one go: PP Catalogue, all characters Lv100 mastered, all items, summons, max gil / PP / KP. (Summons, PP and KP found by VCKing101, Dissidia012-pc, github.com/VCKing101/Dissidia012-pc.)", unlock_all, avail});
    psp_settings_add_cheat({"All Equipment x99", "Every weapon, shield, helm and armour, 99 of each.", all_equip, avail});
    psp_settings_add_cheat({"All Accessories x99", "Every accessory, 99 of each.", all_acc, avail});
    psp_settings_add_cheat({"Max Gil", "Sets your gil to 9,999,999.", max_gil, avail});
    psp_settings_add_cheat({"Max PP", "Sets your PP to 9,999,999. (Found by VCKing101, Dissidia012-pc, github.com/VCKing101/Dissidia012-pc.)", max_pp, avail});
    psp_settings_add_cheat({"Max KP", "Sets your KP to 9,999,999. (Found by VCKing101, Dissidia012-pc, github.com/VCKing101/Dissidia012-pc.)", max_kp, avail});
    psp_settings_add_cheat({"All Summons", "Every summonstone, with 10 uses. (Found by VCKing101, Dissidia012-pc, github.com/VCKing101/Dissidia012-pc.)", all_summons, avail});
    psp_settings_add_cheat({"Complete PP Catalogue", "Buys every PP Catalogue item: characters, costumes, modes, music, icons...", catalogue, avail});
    psp_settings_add_cheat({"All Characters Lv100", "Every character to level 100 with every ability learned and mastered (equipment is kept).", level100, avail});
}

// framerate.cpp, every frame end
void dissidia_cheats_frame(uint8_t* rdram) {
    g_ram = rdram;
    // test aids: PSPRECOMP_TEST_RAMDUMP=path[:frames] writes the save's RAM image (0x08BAFC90 + 256 KB) once after frames (default 600);
    // PSPRECOMP_TEST_CHEATS=equip,acc,gil applies those cheats once the save is loaded (then the dump, if asked, shows them)
    static const char* tc = std::getenv("PSPRECOMP_TEST_CHEATS"); static bool tc_done = false; static int tc_tick = 0;
    if (tc && !tc_done && ++tc_tick >= 600 && save_loaded()) {   // (600 frames: the game unpacks the save into these tables a while after reading it)
        tc_done = true; if (std::strstr(tc, "all")) unlock_all(); if (std::strstr(tc, "equip")) all_equip(); if (std::strstr(tc, "acc")) all_acc(); if (std::strstr(tc, "gil")) max_gil(); if (std::strstr(tc, "pp")) max_pp(); if (std::strstr(tc, "kp")) max_kp(); if (std::strstr(tc, "summon")) all_summons(); if (std::strstr(tc, "cat")) catalogue(); if (std::strstr(tc, "lv")) level100(); }
    static const char* dump = std::getenv("PSPRECOMP_TEST_RAMDUMP");
    static int tick = 0;
    if (dump && tick >= 0) {
        const char* c = std::strrchr(dump, ':'); const int when = c ? std::atoi(c + 1) : 600;
        if (++tick >= when) { tick = -1; const std::string p(dump, c ? size_t(c - dump) : std::strlen(dump));
            if (FILE* f = std::fopen(p.c_str(), "wb")) { std::fwrite(at(0x08BAFC90u), 1, 0x40000u, f); std::fclose(f); std::fprintf(stderr, "[CHEATS] RAM image written to %s\n", p.c_str()); } }
    }
}
