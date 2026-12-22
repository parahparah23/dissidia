// savetool: inspect / repair Dissidia 012 GameData saves (see ../../docs/savedata.md, "Repairing a damaged character").
//
//   savetool dump  SAVEDIR                       list the 31 character records
//   savetool diff  SAVEDIR_A SAVEDIR_B           records that differ
//   savetool transplant --from SRC --to DST --chars 11[,28] --out OUT
//   savetool verify DIR                          decrypt + hash check
//
// SAVEDIR = a save folder (ULUS10566GameData00) with PARAM.SFO + DISSIDIA.BIN. The save key is NOT part of this tool:
// give --key HEX32 | --key-file FILE | --eboot FILE (your decrypted EBOOT, searched for the key) | env SAVETOOL_KEY /
// SAVETOOL_EBOOT, checked in that order. --save-key FILE stores a found key so the slow search runs once.
#include "psp_savedata_crypto.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <algorithm>
#include <sys/stat.h>
using namespace std;
using V = vector<uint8_t>;
namespace sd = psp_sdcrypto;

static constexpr size_t REC = 0x778;
static constexpr int NREC = 31;
static const char* kNames[34] = {nullptr,
    "Warrior of Light", "Garland", "Firion", "The Emperor", "Onion Knight", "Cloud of Darkness", "Cecil", "Golbez", "Bartz", "Exdeath",
    "Terra", "Kefka", "Cloud", "Sephiroth", "Squall", "Ultimecia", "Zidane", "Kuja", "Tidus", "Jecht", "Shantotto", "Gabranth", "Chaos",
    "Kain", "Gilgamesh", "Tifa", "Laguna", "Yuna", "Prishe", "Vaan", "Lightning", "Feral Chaos", "Aerith"};

static V rf(const string& p) {
    V v; FILE* f = fopen(p.c_str(), "rb"); if (!f) return v;
    uint8_t b[65536]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) v.insert(v.end(), b, b + n);
    fclose(f); return v;
}
static bool wf(const string& p, const V& v) {
    FILE* f = fopen(p.c_str(), "wb"); if (!f) return false;
    bool ok = fwrite(v.data(), 1, v.size(), f) == v.size(); fclose(f); return ok;
}
static uint32_t le(const V& v, size_t o, int n) { uint32_t r = 0; for (int i = 0; i < n; i++) r |= uint32_t(v[o + i]) << (8 * i); return r; }

static bool sfo_find(const V& s, const char* key, size_t* valoff) {
    if (s.size() < 20 || memcmp(s.data(), "\0PSF", 4)) return false;
    uint32_t kt = le(s, 8, 4), dt = le(s, 12, 4), n = le(s, 16, 4);
    for (uint32_t i = 0; i < n && 20 + 16 * (i + 1) <= s.size(); i++) {
        size_t e = 20 + 16 * i; uint16_t ko = le(s, e, 2);
        if (kt + ko < s.size() && !strcmp((const char*)&s[kt + ko], key)) { *valoff = dt + le(s, e + 12, 4); return true; }
    }
    return false;
}

struct Save {
    string dir; V sfo, bin, plain; size_t po = 0, fl = 0; int mode = 0; bool hash_ok = false, decrypted = false;
    bool load(const string& d) {
        dir = d; sfo = rf(d + "/PARAM.SFO"); bin = rf(d + "/DISSIDIA.BIN");
        if (sfo.empty() || bin.empty()) { fprintf(stderr, "%s: PARAM.SFO / DISSIDIA.BIN missing\n", d.c_str()); return false; }
        if (!sfo_find(sfo, "SAVEDATA_PARAMS", &po) || !sfo_find(sfo, "SAVEDATA_FILE_LIST", &fl) || fl + 29 > sfo.size()) {
            fprintf(stderr, "%s: not a save PARAM.SFO\n", d.c_str()); return false; }
        mode = sd::crypt_mode_from_params_flag(sfo[po]);
        return true;
    }
    bool decrypt(const uint8_t key[16]) {
        plain.clear(); hash_ok = false;
        int r = sd::decrypt_file(mode, mode, bin.data(), bin.size(), key, &sfo[fl + 13], plain, &hash_ok);
        decrypted = r == 0; return decrypted && hash_ok;
    }
};

static bool parse_hex(const string& h, uint8_t* k) {
    if (h.size() < 32) return false;
    for (int i = 0; i < 16; i++) { unsigned x; if (sscanf(h.c_str() + 2 * i, "%2x", &x) != 1) return false; k[i] = x; }
    return true;
}

// Cheap pre-filter score: decrypt only the first 4 KB (no hash check); a wrong key gives noise, the right one a
// plaintext with many zero bytes. Returns the zero-byte count (0 = reject).
static int quick_score(const Save& s, const uint8_t* key) {
    size_t n = min<size_t>(s.bin.size(), 0x1010); V p; bool ok;
    if (sd::decrypt_file(s.mode, s.mode, s.bin.data(), n, key, nullptr, p, &ok) != 0) return 0;
    int z = 0; for (uint8_t b : p) z += b == 0;
    return z > int(p.size()) / 16 ? z : 0;
}

struct KeyOpts { string key, keyfile, eboot, savekey; };
static bool find_key(const KeyOpts& o, Save& s, uint8_t key[16]) {
    string hex = o.key;
    if (hex.empty() && !o.keyfile.empty()) { V v = rf(o.keyfile); hex.assign(v.begin(), v.end()); }
    if (hex.empty() && getenv("SAVETOOL_KEY")) hex = getenv("SAVETOOL_KEY");
    if (!hex.empty()) {
        if (!parse_hex(hex, key)) { fprintf(stderr, "bad key (need 32 hex digits)\n"); return false; }
        if (!s.decrypt(key)) { fprintf(stderr, "this key does not decrypt %s (hash check failed)\n", s.dir.c_str()); return false; }
        return true;
    }
    string eb = o.eboot; if (eb.empty() && getenv("SAVETOOL_EBOOT")) eb = getenv("SAVETOOL_EBOOT");
    if (eb.empty()) { fprintf(stderr, "no key: give --key, --key-file or --eboot (see --help)\n"); return false; }
    V e = rf(eb); if (e.empty()) { fprintf(stderr, "cannot read %s\n", eb.c_str()); return false; }
    fprintf(stderr, "searching %s (%zu bytes) for the save key...\n", eb.c_str(), e.size());
    // The key is 16 bytes somewhere in the game's own data. Rank every offset by how "plain" a 4 KB prefix decrypts
    // (many zero bytes), then run the full hash check on the best candidates.
    vector<pair<int, size_t>> cand;
    for (size_t i = 0; i + 16 <= e.size(); i += 4) {
        int z = 0; for (int k = 0; k < 16; k++) z += e[i + k] == 0; if (z > 6) continue;
        int sc = quick_score(s, &e[i]); if (sc > 0) cand.push_back({sc, i});
    }
    sort(cand.rbegin(), cand.rend());
    for (size_t c = 0; c < cand.size() && c < 64; c++) {
        size_t i = cand[c].second;
        if (!s.decrypt(&e[i])) continue;
        memcpy(key, &e[i], 16); fprintf(stderr, "key found at offset 0x%zx\n", i);
        if (!o.savekey.empty()) {
            string h; char b[3]; for (int k = 0; k < 16; k++) { snprintf(b, 3, "%02x", key[k]); h += b; }
            h += "\n"; FILE* f = fopen(o.savekey.c_str(), "w"); if (f) { fputs(h.c_str(), f); fclose(f); chmod(o.savekey.c_str(), 0600); }
        }
        return true;
    }
    fprintf(stderr, "key not found in %s\n", eb.c_str()); return false;
}

// Record table: 31 records of 0x778 bytes, ids 1..32 ascending (23 is unused), id at +0, level at +1.
static long find_table(const V& p) {
    for (size_t o = 0; o + REC * 4 <= p.size(); o++)
        if (p[o] == 1 && p[o + REC] == 2 && p[o + 2 * REC] == 3 && p[o + 3 * REC] == 4 && p[o + 0xC6] == 1) return long(o);
    return -1;
}
static bool tableOf(const Save& s, long& t) {
    t = find_table(s.plain);
    if (t < 0 || size_t(t) + REC * NREC > s.plain.size()) { fprintf(stderr, "%s: character table not found\n", s.dir.c_str()); return false; }
    return true;
}
static const uint8_t* rec(const Save& s, long t, int i) { return &s.plain[t + i * REC]; }
static const char* nameOf(int id) { return id >= 1 && id <= 33 ? kNames[id] : "?"; }
// fields (empirical): +1 level, +4 u32 exp, +0x10..+0x6F ability/slot bytes (0xFF = empty)
static int abilityCount(const uint8_t* r) { int n = 0; for (int i = 0x10; i < 0x70; i++) n += r[i] != 0xFF; return n; }

static bool open_save(const KeyOpts& ko, const string& dir, Save& s, uint8_t key[16], bool* have_key) {
    if (!s.load(dir)) return false;
    if (*have_key) { if (!s.decrypt(key)) { fprintf(stderr, "%s: hash check failed with the key\n", dir.c_str()); return false; } return true; }
    if (!find_key(ko, s, key)) return false;
    *have_key = true; return true;
}

static int cmd_dump(const KeyOpts& ko, const string& dir) {
    Save s; uint8_t key[16]; bool hk = false; if (!open_save(ko, dir, s, key, &hk)) return 1;
    long t; if (!tableOf(s, t)) return 1;
    printf("%s: hash ok, %zu plain bytes, table at 0x%lx\n", dir.c_str(), s.plain.size(), t);
    printf("%-3s %-18s %5s %10s %5s\n", "id", "name", "level", "exp", "abil");
    for (int i = 0; i < NREC; i++) { const uint8_t* r = rec(s, t, i);
        printf("%-3u %-18s %5u %10u %5d\n", r[0], nameOf(r[0]), r[1], le(s.plain, t + i * REC + 4, 4), abilityCount(r)); }
    return 0;
}

static int cmd_records(const KeyOpts& ko, const string& dir, const string& file) {   // raw 31 records, for external checks
    Save s; uint8_t key[16]; bool hk = false; if (!open_save(ko, dir, s, key, &hk)) return 1;
    long t; if (!tableOf(s, t)) return 1;
    return wf(file, V(s.plain.begin() + t, s.plain.begin() + t + REC * NREC)) ? 0 : 1;
}

static int cmd_diff(const KeyOpts& ko, const string& da, const string& db) {
    Save a, b; uint8_t key[16]; bool hk = false;
    if (!open_save(ko, da, a, key, &hk) || !open_save(ko, db, b, key, &hk)) return 1;
    long ta, tb; if (!tableOf(a, ta) || !tableOf(b, tb)) return 1;
    int nd = 0;
    for (int i = 0; i < NREC; i++) { const uint8_t *x = rec(a, ta, i), *y = rec(b, tb, i);
        if (!memcmp(x, y, REC)) continue; nd++; int bytes = 0; for (size_t k = 0; k < REC; k++) bytes += x[k] != y[k];
        printf("%-3u %-18s A: lv %u exp %u abil %d | B: lv %u exp %u abil %d | %d bytes differ\n", x[0], nameOf(x[0]),
               x[1], le(a.plain, ta + i * REC + 4, 4), abilityCount(x), y[1], le(b.plain, tb + i * REC + 4, 4), abilityCount(y), bytes); }
    size_t ra = ta, rb = tb; // everything outside the table
    bool restsame = a.plain.size() == b.plain.size() && !memcmp(a.plain.data(), b.plain.data(), ra == rb ? ra : 0) && ra == rb &&
        !memcmp(&a.plain[ta + REC * NREC], &b.plain[tb + REC * NREC], a.plain.size() - ta - REC * NREC);
    printf("%d record(s) differ; the rest of the file is %s\n", nd, restsame ? "identical" : "different");
    return nd ? 2 : 0;
}

static int write_save(const string& out, Save& s, const uint8_t key[16], const string& icon_from) {
    V enc; uint8_t h[16];
    if (sd::encrypt_file(s.mode, s.plain.data(), s.plain.size(), key, enc, h)) { fprintf(stderr, "encrypt failed\n"); return 1; }
    memcpy(&s.sfo[s.fl + 13], h, 16);
    if (sd::update_sfo_hash(s.sfo, s.po, s.mode)) { fprintf(stderr, "re-signing PARAM.SFO failed\n"); return 1; }
    mkdir(out.c_str(), 0755);
    if (!wf(out + "/DISSIDIA.BIN", enc) || !wf(out + "/PARAM.SFO", s.sfo)) { fprintf(stderr, "cannot write into %s\n", out.c_str()); return 1; }
    V ic = rf(icon_from + "/ICON0.PNG"); if (!ic.empty()) wf(out + "/ICON0.PNG", ic);
    return 0;
}

static int cmd_verify(const KeyOpts& ko, const string& dir) {
    Save s; uint8_t key[16]; bool hk = false; if (!open_save(ko, dir, s, key, &hk)) { printf("FAIL\n"); return 1; }
    V enc; uint8_t h[16]; sd::encrypt_file(s.mode, s.plain.data(), s.plain.size(), key, enc, h);
    V back; bool ok = false; sd::decrypt_file(s.mode, s.mode, enc.data(), enc.size(), key, h, back, &ok);
    long t; bool tab = tableOf(s, t);
    printf("%s: data hash ok, re-encrypt round trip %s, character table %s\n", dir.c_str(), ok && back == s.plain ? "ok" : "FAILED", tab ? "found" : "MISSING");
    return ok && back == s.plain && tab ? 0 : 1;
}

static int cmd_transplant(const KeyOpts& ko, const string& from, const string& to, const string& chars, const string& out) {
    if (from.empty() || to.empty() || chars.empty() || out.empty()) { fprintf(stderr, "need --from, --to, --chars and --out\n"); return 1; }
    if (out == to || out == from) { fprintf(stderr, "--out must be a new folder (never the input)\n"); return 1; }
    Save src, dst; uint8_t key[16]; bool hk = false;
    if (!open_save(ko, to, dst, key, &hk) || !open_save(ko, from, src, key, &hk)) return 1;
    long ts, td; if (!tableOf(src, ts) || !tableOf(dst, td)) return 1;
    size_t pos = 0; int done = 0;
    while (pos <= chars.size()) {
        size_t e = chars.find(',', pos); if (e == string::npos) e = chars.size();
        int id = atoi(chars.substr(pos, e - pos).c_str()); pos = e + 1;
        int i = -1; for (int k = 0; k < NREC; k++) if (rec(dst, td, k)[0] == id && rec(src, ts, k)[0] == id) i = k;
        if (id < 1 || i < 0) { fprintf(stderr, "character id %d not in both saves\n", id); return 1; }
        printf("%s (id %d): lv %u exp %u -> lv %u exp %u\n", nameOf(id), id, rec(dst, td, i)[1], le(dst.plain, td + i * REC + 4, 4),
               rec(src, ts, i)[1], le(src.plain, ts + i * REC + 4, 4));
        memcpy(&dst.plain[td + i * REC], rec(src, ts, i), REC); done++;
    }
    if (!done) return 1;
    Save chk = dst; // keep the intended plain text for the check below
    if (write_save(out, dst, key, to)) return 1;
    Save back; if (!back.load(out) || !back.decrypt(key) || back.plain != chk.plain) { fprintf(stderr, "verification of %s FAILED\n", out.c_str()); return 1; }
    printf("wrote %s (hash ok). Copy DISSIDIA.BIN, PARAM.SFO, ICON0.PNG over the save folder with the game closed.\n", out.c_str());
    return 0;
}

static void usage() {
    puts("usage: savetool [key options] COMMAND ...\n"
         "  dump SAVEDIR | diff A B | transplant --from BACKUP --to SAVE --chars 11[,28] --out DIR | verify DIR | records DIR OUT.bin (raw records)\n"
         "key options: --key HEX32 | --key-file FILE | --eboot DECRYPTED_EBOOT [--save-key FILE]\n"
         "  (env SAVETOOL_KEY / SAVETOOL_EBOOT work too). SAVEDIR holds PARAM.SFO and DISSIDIA.BIN. Work on copies.");
}

int main(int argc, char** argv) {
    KeyOpts ko; vector<string> pos; string from, to, chars, out;
    for (int i = 1; i < argc; i++) {
        string a = argv[i]; auto nxt = [&]() -> string { return i + 1 < argc ? argv[++i] : string(); };
        if (a == "--key") ko.key = nxt(); else if (a == "--key-file") ko.keyfile = nxt(); else if (a == "--eboot") ko.eboot = nxt();
        else if (a == "--save-key") ko.savekey = nxt(); else if (a == "--from") from = nxt(); else if (a == "--to") to = nxt();
        else if (a == "--chars") chars = nxt(); else if (a == "--out") out = nxt();
        else if (a == "-h" || a == "--help") { usage(); return 0; } else pos.push_back(a);
    }
    if (pos.empty()) { usage(); return 1; }
    const string& c = pos[0];
    if (c == "dump" && pos.size() == 2) return cmd_dump(ko, pos[1]);
    if (c == "diff" && pos.size() == 3) return cmd_diff(ko, pos[1], pos[2]);
    if (c == "records" && pos.size() == 3) return cmd_records(ko, pos[1], pos[2]);
    if (c == "verify" && pos.size() == 2) return cmd_verify(ko, pos[1]);
    if (c == "transplant") return cmd_transplant(ko, from, to, chars, out);
    usage(); return 1;
}
