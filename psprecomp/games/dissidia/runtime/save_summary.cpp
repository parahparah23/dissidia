// What a Dissidia 012 GameData save holds, in one line for the cloud conflict screen. The save is encrypted with the
// game's sceUtilitySavedata key, remembered at first use, so summaries exist from then on. 31 character records of
// 0x778 bytes: id at +0 (1..32, 23 unused), level +1, u32 experience +4, ability slots +0x10..+0x6F (0xFF = empty).
//
// Result: "chars=<characters with a level>;maxlv=<highest level>;maxname=<its owner>;sumlv=<all levels added>;exp=<all experience>;abil=<abilities>"
#include "../../../runtime/src/hle/psp_savedata_crypto.h"
#include "../../../runtime/src/hle/psp_savemgr.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
constexpr size_t kRec = 0x778;
constexpr int kNRec = 31;
const char* const kNames[34] = {nullptr,
    "Warrior of Light", "Garland", "Firion", "The Emperor", "Onion Knight", "Cloud of Darkness", "Cecil", "Golbez", "Bartz", "Exdeath",
    "Terra", "Kefka", "Cloud", "Sephiroth", "Squall", "Ultimecia", "Zidane", "Kuja", "Tidus", "Jecht", "Shantotto", "Gabranth", "Chaos",
    "Kain", "Gilgamesh", "Tifa", "Laguna", "Yuna", "Prishe", "Vaan", "Lightning", "Feral Chaos", "Aerith"};

std::vector<uint8_t> read_file(const std::string& p) {
    std::vector<uint8_t> v;
    if (FILE* f = std::fopen(p.c_str(), "rb")) {
        uint8_t b[65536];
        size_t n;
        while ((n = std::fread(b, 1, sizeof b, f)) > 0) v.insert(v.end(), b, b + n);
        std::fclose(f);
    }
    return v;
}
uint32_t le(const std::vector<uint8_t>& v, size_t o, int n) {
    uint32_t r = 0;
    for (int i = 0; i < n; i++) r |= uint32_t(v[o + size_t(i)]) << (8 * i);
    return r;
}
bool sfo_find(const std::vector<uint8_t>& s, const char* key, size_t* valoff) {
    if (s.size() < 20 || std::memcmp(s.data(), "\0PSF", 4)) return false;
    const uint32_t kt = le(s, 8, 4), dt = le(s, 12, 4), n = le(s, 16, 4);
    for (uint32_t i = 0; i < n && 20 + 16 * (i + 1) <= s.size(); i++) {
        const size_t e = 20 + 16 * i;
        const uint16_t ko = uint16_t(le(s, e, 2));
        if (kt + ko < s.size() && !std::strcmp(reinterpret_cast<const char*>(&s[kt + ko]), key)) { *valoff = dt + le(s, e + 12, 4); return true; }
    }
    return false;
}
long find_table(const std::vector<uint8_t>& p) {
    for (size_t o = 0; o + kRec * 4 <= p.size(); o++)
        if (p[o] == 1 && p[o + kRec] == 2 && p[o + 2 * kRec] == 3 && p[o + 3 * kRec] == 4 && p[o + 0xC6] == 1) return long(o);
    return -1;
}
}  // namespace

std::string dissidia_save_summary(const std::string& dir) {
    uint8_t key[16];
    if (!psp_sdcrypto::remembered_key(key)) return "";
    const std::vector<uint8_t> sfo = read_file(dir + "/PARAM.SFO"), bin = read_file(dir + "/DISSIDIA.BIN");
    size_t po = 0, fl = 0;
    if (sfo.empty() || bin.empty() || !sfo_find(sfo, "SAVEDATA_PARAMS", &po) || !sfo_find(sfo, "SAVEDATA_FILE_LIST", &fl) || fl + 29 > sfo.size()) return "";
    const int mode = psp_sdcrypto::crypt_mode_from_params_flag(sfo[po]);
    std::vector<uint8_t> plain;
    bool hash_ok = false;
    if (psp_sdcrypto::decrypt_file(mode, mode, bin.data(), bin.size(), key, &sfo[fl + 13], plain, &hash_ok) != 0 || !hash_ok) return "";
    const long t = find_table(plain);
    if (t < 0 || size_t(t) + kRec * kNRec > plain.size()) return "";
    int chars = 0, maxlv = 0, maxid = 0, abil = 0;
    unsigned long sumlv = 0, exp = 0;
    for (int i = 0; i < kNRec; i++) {
        const uint8_t* r = &plain[size_t(t) + size_t(i) * kRec];
        if (r[1] == 0 || r[1] > 120) continue;   // locked / empty (a damaged record reads 0)
        chars++;
        sumlv += r[1];
        exp += le(plain, size_t(t) + size_t(i) * kRec + 4, 4);
        if (r[1] > maxlv) { maxlv = r[1]; maxid = r[0]; }
        for (int k = 0x10; k < 0x70; k++) abil += r[k] != 0xFF;
    }
    char buf[200];
    std::snprintf(buf, sizeof buf, "chars=%d;maxlv=%d;maxname=%s;sumlv=%lu;exp=%lu;abil=%d", chars, maxlv,
                  maxid >= 1 && maxid <= 33 ? kNames[maxid] : "?", sumlv, exp, abil);
    return buf;
}
