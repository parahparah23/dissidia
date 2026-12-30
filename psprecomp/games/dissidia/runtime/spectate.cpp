// games/dissidia/runtime/spectate.cpp — publisher for the spectator site (docs/SPECTATOR_PROTOCOL.md v1).
//
// READ ONLY: the game thread (frame_end_hook; real work once per 30 Hz logic tick) copies words out of guest RAM into a
// lock-free ring; a low-priority thread sends UDP and never blocks the game (the ring drops the newest tick when full).
//
// Online matches only, with sharing on and a server set (psp_spectate_cfg.h). The server elects the publisher.
#include "psp_discord.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "psp_spectate_cfg.h"
#include "hle/psp_hle_adhoc.h"
#include "psp_game_module.h"
#include "hle/psp_hle.h"
#include "psp_runtime.h"
#include "recomp.h"
#include "tagteam_result.h"
#include "menu_layer.h"
#include "tagteam_hud.h"
#include "psp_ge_draw.h"
#include "replay_play.h"
#include "watch.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

// ---- other game modules (read only) ----
int dissidia_live_fighters(uint32_t* out, int max);
int dissidia_fighter_char_id(uint32_t actor);
bool dissidia_fighter_human(uint32_t actor);
bool dissidia_fighter_local(uint32_t actor);
int dissidia_spectate_objects(uint32_t* out, int max);
FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
FuncPtr dissidia_ovl_menu_lookup(uint32_t vaddr);
FuncPtr dissidia_ovl_extra_lookup(uint32_t vaddr);
std::string dissidia_player_name();
std::string psp_release_version();
int psp_stage_id();
struct TtSpecFighter { uint32_t actor; uint8_t side, role, started, human; int8_t ch; uint8_t mac[6]; };
int dissidia_tagteam_spectate_fighters(TtSpecFighter* out, int max);
uint32_t dissidia_tagteam_battle_gen();
int dissidia_tagteam_fighter_job(uint32_t actor, int ch, uint8_t adv[3], int* nadv);
bool dissidia_tagteam_roster_pending();
uint32_t dissidia_tagteam_break_handler(uint32_t actor);
bool dissidia_ttnet_running();
bool dissidia_tagteam_decided();
int dissidia_tagteam_forfeit_win_side();
std::string dissidia_roster_name(int char_id);
float dissidia_battle_age();   // framerate.cpp

void dissidia_training_note_bullet(uint32_t bullet);   // training.cpp
namespace {

uint8_t* g_ram = nullptr;
constexpr uint32_t BATTLE_PTR = 0x089D6A10u, OVL_BASE = 0x089DD4C0u, EXB_CTRL = 0x08A405E0u;
bool ok(uint32_t a) { return psp_guest_user_ok(a); }   // (the heap reaches 0x0F.. with the high RAM region, and the GE window)
uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
float rdf(uint32_t a) { float f; std::memcpy(&f, g_ram + psp_off(a), 4); return f; }
uint16_t r16(uint32_t a) { uint16_t v; std::memcpy(&v, g_ram + psp_off(a), 2); return v; }
uint8_t r8(uint32_t a) { return g_ram[psp_off(a)]; }
bool log_on() { static const bool on = ENV_HOT("PSPRECOMP_SPECTATE_LOG") != nullptr; return on; }
// PSPRECOMP_SPECTATE_RECORD=<file>: the first fight is written to a file (the same datagrams, every tick, no network) instead of being sent. Used by
// tools/replay_convert.py; docs/SPECTATOR_PROTOCOL.md "Recording files".
const char* rec_path() { static const char* e = [] { const char* v = std::getenv("PSPRECOMP_SPECTATE_RECORD"); return v && v[0] ? v : nullptr; }(); return e; }
bool g_rec_done = false;
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

}  // namespace
extern std::atomic<int64_t> g_clock_skew_us;   // hle/psp_hle_display.cpp: how far fast-forward has moved the game's clock ahead of the host's
extern std::atomic<bool> g_should_exit;
namespace {
int64_t game_ms() { return now_ms() + g_clock_skew_us.load(std::memory_order_relaxed) / 1000; }   // time as the game sees it (equal to now_ms() without fast-forward)

// ================= SHA-256 / HMAC =================
struct Sha256 {
    uint32_t h[8]; uint64_t len = 0; uint8_t buf[64]; size_t n = 0;
    Sha256() { static const uint32_t i[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}; std::memcpy(h, i, 32); }
    static uint32_t ror(uint32_t x, int c) { return (x >> c) | (x << (32 - c)); }
    void block(const uint8_t* p) {
        static const uint32_t k[64] = {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16) | (uint32_t(p[4 * i + 2]) << 8) | p[4 * i + 3];
        for (int i = 16; i < 64; i++) { const uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10); w[i] = w[i - 16] + s0 + w[i - 7] + s1; }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            const uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + S1 + ch + k[i] + w[i];
            const uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22), mj = (a & b) ^ (a & c) ^ (b & c), t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const uint8_t* p, size_t l) { len += l; while (l) { const size_t c = std::min(l, 64 - n); std::memcpy(buf + n, p, c); n += c; p += c; l -= c; if (n == 64) { block(buf); n = 0; } } }
    void final(uint8_t out[32]) {
        const uint64_t bits = len * 8; const uint8_t one = 0x80, z = 0; update(&one, 1); while (n != 56) update(&z, 1);
        uint8_t b8[8]; for (int i = 0; i < 8; i++) b8[i] = uint8_t(bits >> (56 - 8 * i)); update(b8, 8);
        for (int i = 0; i < 8; i++) { out[4 * i] = uint8_t(h[i] >> 24); out[4 * i + 1] = uint8_t(h[i] >> 16); out[4 * i + 2] = uint8_t(h[i] >> 8); out[4 * i + 3] = uint8_t(h[i]); }
    }
};
void sha256(const uint8_t* p, size_t l, uint8_t out[32]) { Sha256 s; s.update(p, l); s.final(out); }
void hmac256(const uint8_t* key, size_t kl, const uint8_t* p, size_t l, uint8_t out[32]) {
    uint8_t k[64] = {}; if (kl > 64) sha256(key, kl, k); else std::memcpy(k, key, kl);
    uint8_t ip[64], op[64]; for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    Sha256 a; a.update(ip, 64); a.update(p, l); uint8_t d[32]; a.final(d);
    Sha256 b; b.update(op, 64); b.update(d, 32); b.final(out);
}

// ================= byte writers =================
using Buf = std::vector<uint8_t>;
void p8(Buf& b, uint32_t v) { b.push_back(uint8_t(v)); }
void p16(Buf& b, uint32_t v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); }
void p32(Buf& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i))); }
void p64(Buf& b, uint64_t v) { for (int i = 0; i < 8; i++) b.push_back(uint8_t(v >> (8 * i))); }
void pvar(Buf& b, uint64_t v) { while (v >= 0x80) { b.push_back(uint8_t(v) | 0x80); v >>= 7; } b.push_back(uint8_t(v)); }
void pzz(Buf& b, int64_t v) { pvar(b, (uint64_t(v) << 1) ^ uint64_t(v >> 63)); }
void pstr(Buf& b, const std::string& s, size_t max = 255) { const size_t n = std::min(s.size(), max); p8(b, uint32_t(n)); b.insert(b.end(), s.begin(), s.begin() + n); }

// ================= shared state =================
enum { MAXF = 16, MAXEV = 28, RING = 256 };

// ---- the game's own break state (read only) ----
// Retail keeps a fighter's break in its damage handler (vtable 0x08AE7B50, owner +16, state +8): 3 = break reaction
// (BRV zeroed), 4 = refill, 0 once BRV is back to base. A side's handler is *(*0x089D69F8 + 24 + 4 * side); the tag
// team code knows the extras' copies.
constexpr uint32_t PAIR_PTR = 0x089D69F8u, DMG_VT = 0x08AE7B50u;
uint32_t find_handler(uint32_t a) {
    const uint32_t th = dissidia_tagteam_break_handler(a);
    if (ok(th) && r32(th + 4u) == DMG_VT && r32(th + 16u) == a) return th;
    const uint32_t C = r32(PAIR_PTR); if (!ok(C)) return 0;
    for (uint32_t k = 0; k < 2; k++) {   // the battle controller's per side damage handler C + 24 + 4 * side (FUN_08886C88 runs it for the slot fighter)
        const uint32_t h = r32(C + 24u + 4u * k); if (ok(h) && r32(h + 4u) == DMG_VT && r32(h + 16u) == a) return h;
    }
    return 0;
}
enum Ev : uint8_t { E_BRV_BREAK = 1, E_BRV_HIT, E_HP_HIT, E_KO, E_EX_START, E_EX_END, E_EXB_START, E_EXB_END, E_SUMMON, E_ASSIST, E_TAG_IN, E_TAG_OUT, E_WALL, E_CHASE, E_CORE, E_TRAP,
                    E_LEFT, E_PAUSE, E_LOW_HP, E_LOCK, E_START, E_END, E_HP_MOVE, E_SE, E_VOICE, E_BGM, E_MOVE, E_CHASE_END, E_BANTER, E_BANTER_TEXT, E_BANTER_ANIM, E_STAGE_STATE };
enum Fl : uint16_t { F_KO = 1, F_DOWN = 2, F_BROKEN = 4, F_EX = 8, F_EXB = 16, F_SUMMON = 32, F_ASSIST = 64, F_OUT = 128, F_SPEC = 256, F_AIR = 512, F_FROZEN = 1024, F_INVULN = 2048, F_LOCAL = 4096, F_CPU = 8192, F_FORM = 16384 };

inline bool blown_script(uint16_t sc) { return sc == 700 || sc == 701 || sc == 750 || sc == 751; }   // the victim's blow-away scripts (CHASE)
struct FSnap { float x = 0, y = 0, z = 0; uint8_t yaw = 0, ex = 0, assist = 255, target = 0xFF; uint16_t script = 0, motion = 0xFFFF, mtime = 0, flags = 0; uint32_t hp = 0; int16_t brv = 0; };
struct EvRec { uint8_t type, a, b; int32_t value; uint32_t tick; uint8_t nx = 0; char name[32]; };
// Non-fighter battle objects (protocol 0x07 ENTITIES): magi bullets / beams, summoned objects, assists, EX cores. One per slot (the slot is stable while the object lives).
enum { MAXENT = 32 };
enum EntKind : uint8_t { EK_BULLET = 1, EK_BEAM = 2, EK_SUMMON = 3, EK_ASSIST = 4, EK_CORE = 5, EK_OBJECT = 6, EK_STAGE = 7 };   // EK_STAGE: pseudo entity, `type` = the stage BRV (the break bonus)
struct EntSnap { uint8_t owner = 0xFF, kind = 0, gen = 0, state = 0, life = 255, scale = 0, yaw = 0; int8_t pitch = 0; uint16_t type = 0; float x = 0, y = 0, z = 0; };
struct TickEntry { uint32_t tick = 0, gen = 0, emask = 0; uint16_t mask = 0; uint8_t nev = 0, paused = 0; EvRec ev[MAXEV]; FSnap f[MAXF]; EntSnap en[MAXENT]; };

TickEntry g_ring[RING];
std::atomic<uint32_t> g_head{0}, g_tail{0};   // head: next write (game thread), tail: next read (sender)
std::atomic<uint64_t> g_dropped{0};

struct MatchMsg {   // game thread -> sender, under g_mu
    uint32_t gen = 0; uint64_t match_id = 0; Buf header; uint32_t header_rev = 0; uint8_t my_rank = 0;
    bool ended = false; Buf result; uint32_t end_tick = 0;
};
std::mutex g_mu;
MatchMsg g_match;
std::atomic<uint32_t> g_gen{0};
std::atomic<uint32_t> g_cur_tick{0};

// ================= game thread: identity, names =================
// The own friend card: in the save block *SAVE_PTR at +0x1FDD8 ("FRNDCARD"): +32 u32 play time (seconds), +36 u16
// player icon, +74 card message (UTF-16, 76 units). The icon indexes the icon table (*ICON_HDR count at +2; 8 byte
// entries at *ICON_TAB, +2 = N of user_iconNNN.gim). All 0 without a loaded save.
constexpr uint32_t SAVE_PTR = 0x089D712Cu, OWN_CARD = 0x1FDD8u, ICON_HDR = 0x089D7808u, ICON_TAB = 0x089D780Cu;
struct Card { uint16_t icon = 0; uint32_t play_s = 0; std::string message; };
Card own_card() {
    Card c;
    if (!g_ram) return c;
    const uint32_t save = r32(SAVE_PTR);
    if (!ok(save) || r32(save + OWN_CARD) != 0x444E5246u || r32(save + OWN_CARD + 4u) != 0x44524143u) return c;   // "FRNDCARD"
    c.play_s = r32(save + OWN_CARD + 32u);
    const uint32_t hdr = r32(ICON_HDR), tab = r32(ICON_TAB);
    const uint16_t idx = r16(save + OWN_CARD + 36u);
    if (ok(hdr) && ok(tab) && idx < r16(hdr + 2u)) { const uint16_t n = r16(tab + 8u * idx + 2u); if (n >= 1 && n <= 999) c.icon = n; }
    for (uint32_t i = 0; i < 76; i++) {
        uint16_t u = r16(save + OWN_CARD + 74u + 2u * i);
        if (u == 0) break;
        if (u < 0x20 || (u >= 0xD800 && u <= 0xDFFF) || u == 0xFFFF) u = ' ';
        std::string e;
        if (u < 0x80) e += char(u);
        else if (u < 0x800) { e += char(0xC0 | (u >> 6)); e += char(0x80 | (u & 0x3F)); }
        else { e += char(0xE0 | (u >> 12)); e += char(0x80 | ((u >> 6) & 0x3F)); e += char(0x80 | (u & 0x3F)); }
        if (c.message.size() + e.size() > 200) break;   // whole characters only
        c.message += e;
    }
    while (!c.message.empty() && c.message.back() == ' ') c.message.pop_back();
    if (log_on()) std::fprintf(stderr, "[SPECSITE] friend card: icon %u, play time %u s, message '%s'\n", c.icon, c.play_s, c.message.c_str());
    return c;
}
void own_mac(uint8_t m[6]) { psp_adhoc_local_mac(m); }
std::string clean_name(std::string s) { for (char& c : s) if ((unsigned char)c < 0x20) c = ' '; if (s.size() > 24) { size_t n = 24; while (n > 0 && (s[n] & 0xC0) == 0x80) n--; s.resize(n); } while (!s.empty() && s.back() == ' ') s.pop_back(); return s; }
std::string own_name(bool* from_discord) {
    *from_discord = false;
    if (psp_spectate_cfg::name_mode() == 0) {
        std::string u = psp_discord::user(); const size_t p = u.rfind(" (");
        if (p != std::string::npos) u.resize(p);
        u = clean_name(u);
        if (!u.empty()) { *from_discord = true; return u; }
    }
    std::string n = clean_name(dissidia_player_name());
    return n.empty() ? "Player" : n;
}
void mac_hash(const uint8_t mac[6], uint8_t out[8]) { uint8_t b[14]; std::memcpy(b, "DSPC1mac", 8); uint8_t d[32]; Buf t(b, b + 8); t.insert(t.end(), mac, mac + 6); sha256(t.data(), t.size(), d); std::memcpy(out, d, 8); }

struct Player { uint8_t mac[6]; std::string name; bool self = false; };
std::vector<Player> players_sorted_list() {
    std::vector<Player> v;
    if (dissidia_replay_on() || dissidia_watch_active()) {   // a Battle Replay names nobody: two placeholders, one per side (gather() gives the fighters these addresses)
        for (uint8_t k = 1; k <= 2; k++) { Player p{}; p.mac[0] = 2; p.mac[5] = k; p.name = "Player " + std::to_string(k); v.push_back(p); }
        return v;
    }
    Player me{}; own_mac(me.mac); bool d; me.name = own_name(&d); me.self = true; v.push_back(me);
    uint8_t macs[16][6] = {}; char nicks[16][32] = {}; const int n = psp_adhoc_group_macs(macs, nicks, 16);
    for (int i = 0; i < n; i++) { Player p{}; std::memcpy(p.mac, macs[i], 6); p.name = clean_name(nicks[i]); if (p.name.empty()) p.name = "Player"; v.push_back(p); }
    std::sort(v.begin(), v.end(), [](const Player& a, const Player& b) { return std::memcmp(a.mac, b.mac, 6) < 0; });
    return v;
}


// ================= audio requests (SE 0x18 / VOICE 0x19 / BGM 0x1A events, spectator-audio) =================
// Read only. FUN_088A24D4(1, cue, category, 0) is the one sound-request function (1 = effect, 2 = voice; cue = 100 x
// bank + slot). Callers that know the fighter are wrapped to set g_snd_actor; others carry emitter 0xFF.
//
// collect_tick drops repeats within 2 ticks and caps 8 SE and 4 voices per tick (an EX Burst starts six at once). PSPRECOMP_SPECTATE_AUDIO_TEST=1 logs
// [SPECAUDIO] offline.
std::atomic<bool> g_live{false};   // g_live: a match is being published
std::atomic<int> g_viewers{0};     // people watching it on the site right now (the server's ACK)
// "N viewers" in the top left corner while anyone watches. Display only, on its own overlay canvas (never replaces the
// HUD layer), rasterised on the HUD worker. A viewer who drops and returns is not announced again for 30 s.
// PSPRECOMP_SPECTATE_VIEWNOTE_OFF=1: none.
void viewer_note_draw(int n) {
    dissidia_layer_job_post(0, [n] {
        if (n <= 0) { ge_draw_set_game_overlay(nullptr, 0, 0); return; }
        std::lock_guard<std::recursive_mutex> hl(tagteam_hud_mutex());   // (the font cache is the HUD's)
        static dissidia::MenuLayer layer;
        layer.begin_raw(2);
        const std::string s = std::to_string(n) + (n == 1 ? " viewer" : " viewers");
        const float w = layer.text(s, true, 5.2f, 0.f, 0.f, dissidia::LayerColor{255, 255, 255, 1.f}, true), x0 = 4.f, x1 = x0 + w + 13.f;   // top left (the retail HUD uses the top right)
        layer.band(x0, 4.f, x1, 14.f, [](float, float) { return dissidia::LayerColor{14, 18, 50, 0.55f}; });
        layer.glow(x0 + 5.f, 9.f, 2.4f, dissidia::LayerColor{255, 72, 72, 0.95f});
        layer.text(s, true, 5.2f, x0 + 9.5f, 11.2f, dissidia::LayerColor{255, 255, 255, 0.9f});
        const auto img = layer.bake();
        layer.release();   // (drawn again only when the number changes)
        ge_draw_set_game_overlay(img->data(), layer.width(), layer.height());
    });
}
void viewer_note_frame() {   // game thread, every frame
    static const bool off = ENV_HOT("PSPRECOMP_SPECTATE_VIEWNOTE_OFF") != nullptr;
    static const bool old = ENV_HOT("PSPRECOMP_SPECTATE_VIEWNOTE_OLD") != nullptr;   // the 4 s note instead of a count that stays while somebody watches
    static int last = 0, told = 0, shown = 0; static int64_t told_ms = 0, hide_ms = 0;
    if (off) return;
    const bool live = g_live.load(std::memory_order_relaxed);
    static const int test_n = ENV_HOT("PSPRECOMP_SPECTATE_VIEWNOTE_TEST") ? std::atoi(ENV_HOT("PSPRECOMP_SPECTATE_VIEWNOTE_TEST")) : 0;   // test aid: a fixed viewer count
    const int n = test_n > 0 ? test_n : live ? g_viewers.load(std::memory_order_relaxed) : 0;
    if (!old) {   // the count stays on screen as long as at least one person watches, and follows the number
        if (n != shown) {
            if (n > 0 && shown == 0) std::fprintf(stderr, "[SPECSITE] %d watching this match\n", n);
            shown = n; viewer_note_draw(n);
        }
        return;
    }
    if (n == last && !hide_ms) return;
    const int64_t t = now_ms();
    if (!live) { told = 0; told_ms = 0; }
    if (n > last && (n > told || t - told_ms > 30000)) { told = n; told_ms = t; hide_ms = t + 4000; viewer_note_draw(n); std::fprintf(stderr, "[SPECSITE] %d watching this match\n", n); }
    else if (hide_ms && (t >= hide_ms || n == 0)) { hide_ms = 0; viewer_note_draw(0); }   // (nobody watching: gone at once, "0 viewers" is never shown)
    else if (hide_ms && n != last) viewer_note_draw(n);                                    // (someone left while it is up: the number follows)
    last = n;
}
}  // namespace
bool dissidia_nt_quiet(uint32_t actor);   // camera.cpp: NT's sounds are heard for this fighter's scene
namespace {
FuncPtr g_orig_snd = nullptr, g_orig_af[3] = {nullptr, nullptr, nullptr}, g_orig_voice_slot = nullptr, g_orig_bgm_start = nullptr, g_orig_bgm_fade = nullptr;
struct SndReq { uint8_t kind; uint32_t actor, cue; };   // kind: 1 SE, 2 voice, 3 BGM start, 4 BGM stop
SndReq g_snds[48]; std::atomic<int> g_nsnd{0}; uint32_t g_snd_actor = 0, g_step_actor = 0; int g_snd_depth = 0;
bool audio_test() { static const bool t = ENV_HOT("PSPRECOMP_SPECTATE_AUDIO_TEST") != nullptr; return t; }
bool audio_on() { return g_live.load(std::memory_order_relaxed) || audio_test(); }
void snd_queue(uint8_t kind, uint32_t actor, uint32_t cue) { const int k = g_nsnd.load(); if (k >= 48) return; g_snds[k] = SndReq{kind, actor, cue}; g_nsnd.store(k + 1); }
void snd_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    if (const uint32_t k = uint32_t(ctx->r[6]); k == 1 || k == 2) dissidia_watch_note_sound(k, uint32_t(ctx->r[5]));
    if (audio_on()) {
        const uint32_t cat = uint32_t(ctx->r[6]), cue = uint32_t(ctx->r[5]);
        if ((cat == 1 || cat == 2) && cue) { const uint32_t who = g_snd_depth > 0 ? g_snd_actor : g_step_actor; snd_queue(uint8_t(cat), who, cue); if (audio_test()) std::fprintf(stderr, "[SPECAUDIO] request a0=%u cue=%u cat=%u actor=%08X ra=%08X\n", uint32_t(ctx->r[4]), cue, cat, who, uint32_t(ctx->r[31])); }
    }
    if (g_snd_depth > 0 && dissidia_nt_quiet(g_snd_actor)) { ctx->r[2] = 0; return; }   // (0: as with the game's sounds off)
    g_orig_snd(rdram, ctx);
}
template <int I> void actor_first_hook(uint8_t* rdram, recomp_context* ctx) { const uint32_t a = uint32_t(ctx->r[4]); const uint32_t sa = g_snd_actor; g_snd_actor = a; g_snd_depth++; g_orig_af[I](rdram, ctx); g_snd_depth--; g_snd_actor = sa; }   // (actor is the first argument)
void voice_slot_hook(uint8_t* rdram, recomp_context* ctx) { const uint32_t a = uint32_t(ctx->r[4]) - 0xCF0u; const uint32_t sa = g_snd_actor; g_snd_actor = a; g_snd_depth++; g_orig_voice_slot(rdram, ctx); g_snd_depth--; g_snd_actor = sa; }
std::atomic<int> g_bgm_id{-1}; std::atomic<int64_t> g_bgm_ms{0};   // the music now playing (tracked always: the track often starts while the battle loads, before the match is published)
void bgm_start_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    ctx->r[5] = int32_t(dissidia_watch_note_bgm(uint32_t(ctx->r[4]), uint32_t(ctx->r[5]), uint32_t(ctx->r[6]), uint32_t(ctx->r[7])));
    { const uint32_t id = uint32_t(ctx->r[5]); g_bgm_id.store(id < 1024 ? int(id) : -1); g_bgm_ms.store(game_ms()); }   // bgm_entry.bin id (a1; a0 = the sound manager); checked with the test log
    if (audio_on()) {
        const uint32_t id = uint32_t(ctx->r[5]);
        snd_queue(3, 0, id); if (audio_test()) std::fprintf(stderr, "[SPECAUDIO] bgm start a0=%08X a1=%u a2=%u a3=%u ra=%08X\n", uint32_t(ctx->r[4]), id, uint32_t(ctx->r[6]), uint32_t(ctx->r[7]), uint32_t(ctx->r[31]));
    }
    g_orig_bgm_start(rdram, ctx);
}
void bgm_fade_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram; g_bgm_id.store(-1);
    if (audio_on()) { snd_queue(4, 0, 0); if (audio_test()) std::fprintf(stderr, "[SPECAUDIO] bgm fade a1=%u ra=%08X\n", uint32_t(ctx->r[5]), uint32_t(ctx->r[31])); }
    g_orig_bgm_fade(rdram, ctx);
}

// ================= the move-name banner (HP_MOVE event) =================
// FUN_08856D70(manager, fighter, text bank object, string index, variant) is where the game starts its navy name banner
// ("Gungnir") for an HP attack (plya +0x21 / event op 0x1D). Read only: the string is copied out of the fighter's text
// bank (bank+4 = the decoded string table: OFF4 or plain layout, UTF-16) and queued; collect_tick turns it into an
// HP_MOVE event for the fighter.
FuncPtr g_orig_banner = nullptr;
struct Banner { uint32_t actor; uint8_t n; char name[32]; };
Banner g_banners[8]; std::atomic<int> g_nban{0};   // g_live: a match is being published   // game thread only (hook and collect_tick run on the same thread)
void put_utf8(std::string& out, uint32_t c) { if (c < 0x80) out += char(c); else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 63)); } else { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 63)); out += char(0x80 | (c & 63)); } }
// One record (byte length at `len_at`, `lw` bytes wide; the code units follow). The game scrambles the table
// (text/mess_text.py KEY, unit i of record n XOR KEY[(n + i) % 16]): try stored and descrambled forms and use whichever
// reads as text (every unit below U+0250).
std::string record_text(uint32_t rec, uint32_t lw, int idx) {
    static const uint16_t KEY[16] = {0xED98, 0x90AB, 0x5E28, 0x8442, 0x32B1, 0x2DDA, 0xA657, 0xC8BF, 0x0033, 0x579A, 0xF227, 0x4B4C, 0x36A7, 0x927D, 0x739D, 0x84CE};
    const uint32_t len = lw == 4 ? r32(rec) : r16(rec), words = len / 2; std::string best;
    if (len < 4 || len > 400 || !ok(rec)) return best;
    for (int pass = 0; pass < 2; pass++) {
        std::string t; bool good = true;
        for (uint32_t i = 0; i < words; i++) { uint32_t c = r16(rec + lw + 2 * i); if (pass) c ^= KEY[(uint32_t(idx) + i) & 15]; if (c == 0) break; if (c >= 0x250 || (c < 0x20)) { good = false; break; } put_utf8(t, c); }
        if (good && !t.empty()) return t;
    }
    return best;
}
// Text bank (FUN_0887AD78 / FUN_0887A800): blob at bank+4 is "OFF4" or plain (u16 count, u16 starts; 2-byte length).
// Character banks are plain with LEB128 glyph codes: space 0x20, A..Z 0x60..0x79, a..z 0x7A..0x93, 0x12D '!', digits
// 0x56..0x5F (a guess).
//
// Codes below 0x20 are layout codes (0x1C style + 1 number, 0x1E button icon + 3); 0 ends.
std::string glyph_record(uint32_t rec) {
    std::string t; const uint32_t len = r16(rec); if (len < 2 || len > 400) return t;
    uint32_t i = 0; const uint32_t base = rec + 2;
    auto num = [&](uint32_t& v) { v = 0; for (int sh = 0; sh < 28 && i < len; sh += 7) { const uint8_t b = r8(base + i++); v |= uint32_t(b & 0x7F) << sh; if (!(b & 0x80)) return true; } return false; };
    while (i < len) {
        uint32_t c; if (!num(c)) break;
        if (c == 0) break;
        if (c < 0x20) { uint32_t skip = c == 0x1C ? 1 : c == 0x1E ? 3 : 0, d; if (c == 0x1E) break; while (skip--) if (!num(d)) break; continue; }
        if (c == 0x20) t += ' ';
        else if (c >= 0x60 && c <= 0x79) t += char('A' + (c - 0x60));
        else if (c >= 0x7A && c <= 0x93) t += char('a' + (c - 0x7A));
        else if (c >= 0x56 && c <= 0x5F) t += char('0' + (c - 0x56));
        else if (c == 0x12D) t += '!';
        else t += '?';
    }
    return t;
}
std::string banner_text(uint32_t bank, int idx, size_t maxlen = 32) {
    std::string out;
    if (!ok(bank) || idx < 0) return out;
    const uint32_t count = r32(bank), blob = r32(bank + 4);
    if (!ok(blob) || int(count) <= idx || count > 4096) return out;
    const uint32_t magic = r32(blob);
    if (magic == 0x3446464Fu) out = record_text(blob + r32(blob + 8 + 4u * uint32_t(idx)) * 4u, 4, idx);   // OFF4
    else out = glyph_record(blob + uint32_t(r16(blob + 2 + 2u * uint32_t(idx))) * 2u);   // the character banks (plain layout)
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.size() > maxlen) { size_t n = maxlen; while (n > 0 && (out[n] & 0xC0) == 0x80) n--; out.resize(n); }
    return out;
}
void banner_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool test = ENV_HOT("PSPRECOMP_SPECTATE_BANNER_TEST") != nullptr;   // offline log of the banners (test rigs)
    if (g_ram && (g_live.load(std::memory_order_relaxed) || test)) {
        const uint32_t actor = uint32_t(ctx->r[5]), bank = uint32_t(ctx->r[6]); const int idx = int(ctx->r[7]);
        const int k = g_nban.load();
        if (ok(actor) && ok(bank) && idx >= 0 && k < 8) {
            std::string t = banner_text(bank, idx);
            if (test) { const uint32_t blob = r32(bank + 4); std::fprintf(stderr, "[SPECSITE] banner raw: bank %08X count %u blob %08X magic %08X script %u ", bank, r32(bank), blob, r32(blob), r32(actor + 0x180u) & 0xFFFF);
                const uint32_t off = r32(blob) == 0x3446464Fu ? r32(blob + 8 + 4u * uint32_t(idx)) * 4u : r32(blob) == 0x38465455u ? uint32_t(r16(blob + 8 + 2u * uint32_t(idx))) * 2u : uint32_t(r16(blob + 2 + 2u * uint32_t(idx))) * 2u;
                for (int k = 0; k < 24; k++) std::fprintf(stderr, "%02X ", r8(blob + off + k)); std::fprintf(stderr, "\n");
                static uint32_t dumped[8]; static int nd = 0; bool seen = false; for (int q = 0; q < nd; q++) seen |= dumped[q] == bank; if (!seen && nd < 8) { dumped[nd++] = bank; std::fprintf(stderr, "[SPECSITE] bank blob %08X:", blob); for (int k = 0; k < 400; k++) std::fprintf(stderr, " %02X", r8(blob + k)); std::fprintf(stderr, "\n"); } }
            static const bool raw = ENV_HOT("PSPRECOMP_SPECTATE_BANNER_RAW") != nullptr;   // test rigs: name an undecoded banner "Move <index>" so the event path can be exercised
            if (!t.empty() && (t.back() == '!' || t.find("tap") != std::string::npos)) t.clear();   // prompts ("Bravery Break!", "Rapidly tap ..") are not move titles
            if (t.empty() && raw) t = "Move " + std::to_string(idx);
            static struct { uint32_t actor; int idx; int64_t ms; } last[8]; static int lsn = 0; bool dup = false; const int64_t nowm = game_ms();   // the same banner again within 1.5 s (the event fires per step) is one title
            for (auto& l : last) if (l.actor == actor && l.idx == idx && nowm - l.ms < 1500) dup = true;
            if (!dup) { last[lsn++ & 7] = {actor, idx, nowm}; }
            if (!t.empty() && !dup) { Banner& b = g_banners[k]; b.actor = actor; b.n = uint8_t(t.size()); std::memcpy(b.name, t.data(), t.size()); g_nban.store(test && !g_live.load() ? 0 : k + 1);
                if (log_on() || test) std::fprintf(stderr, "[SPECSITE] banner actor %08X idx %d '%s'\n", actor, idx, t.c_str()); }
        }
    }
    g_orig_banner(rdram, ctx);
}

// ================= banter lines (BANTER 0x1D / BANTER_TEXT 0x1E events) =================
// Intro banter and tag-in lines are not sound requests: a streamed voice/<lang>/battle .at3 is loaded by FUN_08B0D7F4
// and started by FUN_08B0D938. Read only: the start is wrapped and the line's name, speaker and caption queued with the
// tick, always (the intro precedes publishing).
//
// collect_tick drains them as events, `value` = ticks since the line started.
FuncPtr g_orig_lload = nullptr, g_orig_lplay = nullptr;
// A loaded line: obj / actor, and (read right after the load) the line's file stem + caption; `played` once FUN_08B0D938 started it; `snap` = the speaker's script / motion / motion time
// sampled when the first line of the battle was played (the retail intro's pose: the unplayed line of the recording player has no play moment of its own).
struct LineObj { uint32_t obj, actor; std::string name, text; uint32_t tick = 0, lf = 0; bool played = false, named = false, snapped = false; uint16_t sscript = 0, smotion = 0xFFFF, smt = 0; };
LineObj g_lobj[16]; unsigned g_lobj_n = 0;
struct BanterQ { uint32_t actor; int32_t tick; uint8_t kind, ch, n; char name[28]; std::string text; bool unplayed = false, has_anim = false; uint16_t ascript = 0, amotion = 0xFFFF, amt = 0; };
std::vector<BanterQ> g_bq;   // game thread only
float g_last_age = 0.f; uint32_t g_battles_seen = 1, g_done_battle = 0;   // battles seen (the age restarts); the one whose match was ended (no second match for the same battle)
uint32_t g_frame = 0;   // frame counter (dissidia_spectate_frame)
bool g_unplayed_done = false;   // the loaded-but-silent lines were queued for this battle
constexpr uint32_t CAPTION_BANK = 0x09B6C2B0u;
bool banter_test() { static const bool t = ENV_HOT("PSPRECOMP_SPECTATE_BANTER_TEST") != nullptr; return t; }
uint32_t actor_of_line(uint32_t obj) { for (unsigned i = 0; i < 16; i++) if (g_lobj[i].obj == obj) return g_lobj[i].actor; return 0; }
}  // namespace
void dissidia_spectate_line_note_load(uint32_t obj, uint32_t actor) {   // also called by tagteam.cpp's debug wrapper of the same function (its wrapper replaces ours)
    if (!g_ram || !ok(obj)) return;
    LineObj n; n.obj = obj; n.actor = actor; n.tick = uint32_t(dissidia_battle_age() / 2.f); n.lf = g_frame;
    for (unsigned i = 0; i < 16; i++) if (g_lobj[i].obj == obj) { g_lobj[i] = n; return; }   // (a reloaded object is a new line: not played yet)
    g_lobj[g_lobj_n++ & 15u] = n;
}
void dissidia_spectate_line_note_loaded(uint32_t obj);   // after the load: the line's stem + caption
namespace {
LineObj g_lkind[8]; unsigned g_lkind_n = 0;   // actor -> kind of the line it is about to play (tagteam.cpp's entrances; any other speaker is the retail intro's: kind 0)
}  // namespace
void dissidia_spectate_line_expect(uint32_t actor, int kind) {
    for (unsigned i = 0; i < 8; i++) if (g_lkind[i].obj == actor) { g_lkind[i].actor = uint32_t(kind); return; }
    g_lkind[g_lkind_n++ & 7u] = LineObj{actor, uint32_t(kind)};
}
namespace {
std::string line_stem(uint32_t np) { std::string nm; for (uint32_t k = 0; k < 27 && r8(np + k) >= 0x20 && r8(np + k) < 0x7F; k++) nm += char(r8(np + k)); return nm; }
uint8_t kind_of_actor(uint32_t actor) { for (unsigned i = 0; i < 8; i++) if (g_lkind[i].obj == actor) { const uint8_t k = uint8_t(g_lkind[i].actor); g_lkind[i].obj = 0; return k; } return 0; }   // (one shot)
void line_load_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    uint32_t ovl; std::memcpy(&ovl, rdram + psp_off(OVL_BASE), 4);
    if (ovl != 1u) { if (FuncPtr f = ovl == 2u ? dissidia_ovl_menu_lookup(0x08B0D7F4u) : ovl == 3u ? dissidia_ovl_extra_lookup(0x08B0D7F4u) : nullptr) f(rdram, ctx); return; }
    const uint32_t obj = uint32_t(ctx->r[4]), actor = uint32_t(ctx->r[5]), kind = uint32_t(ctx->r[6]);
    dissidia_spectate_line_note_load(obj, actor);
    g_orig_lload(rdram, ctx);
    dissidia_spectate_line_note_loaded(obj);
    if (banter_test()) { const uint32_t np = ok(obj) ? r32(obj + 12u) : 0; std::fprintf(stderr, "[SPECBANTER] load tick %.0f obj %08X actor %08X (char %d) kind %u line %s\n", dissidia_battle_age() / 2.f, obj, actor, ok(actor) ? dissidia_fighter_char_id(actor) : -1, kind, ok(np) ? reinterpret_cast<const char*>(g_ram + psp_off(np)) : "(none)"); }
}
}  // namespace
void dissidia_spectate_line_note_loaded(uint32_t obj) {
    if (!g_ram || !ok(obj)) return;
    for (unsigned i = 0; i < 16; i++) if (g_lobj[i].obj == obj) {
        LineObj& l = g_lobj[i]; const uint32_t np = r32(obj + 12u); if (!ok(np)) return;
        l.name = line_stem(np); const uint32_t tid = r16(np + 16u); l.text = tid ? banner_text(CAPTION_BANK, int(tid), 120) : std::string(); l.named = !l.name.empty();
        if (banter_test()) std::fprintf(stderr, "[SPECBANTER] loaded obj %08X tick %u line %s text id %u '%s'\n", obj, l.tick, l.name.c_str(), tid, l.text.c_str());
    }
}
namespace {
void snap_actor(uint32_t a, uint16_t& sc, uint16_t& mo, uint16_t& mt);
std::string fighters_anim() { std::string r; char b[96]; for (unsigned i = 0; i < 16; i++) if (g_lobj[i].obj && g_lobj[i].actor) { uint16_t sc, mo, mt; snap_actor(g_lobj[i].actor, sc, mo, mt); std::snprintf(b, sizeof b, "%08X:s%u/m%u/t%u ", g_lobj[i].actor, sc, mo, mt); r += b; } return r; }
void snap_actor(uint32_t a, uint16_t& sc, uint16_t& mo, uint16_t& mt) { sc = ok(a) ? uint16_t(r32(a + 0x180u) & 0xFFFF) : 0; mo = ok(a) ? r16(a + 0x17Eu) : 0xFFFF; const float f = ok(a) ? rdf(a + 0x1A8u) : 0.f; mt = std::isfinite(f) ? uint16_t(std::max(0.f, std::min(65535.f, f * 4.f))) : 0; }
}  // namespace
void dissidia_spectate_line_note_play(uint32_t obj, uint32_t ra) {   // the game starts the streamed line `obj` (the hook below, and tagteam.cpp's entrances, which call the function directly)
    if (!g_ram) return;
    if (banter_test()) std::fprintf(stderr, "[SPECBANTER] play call tick %.0f obj %08X ra %08X\n", dissidia_battle_age() / 2.f, obj, ra);
    if (ok(obj) && ok(r32(obj + 12u))) {
        const uint32_t np = r32(obj + 12u), tid = r16(np + 16u), actor = actor_of_line(obj);
        for (unsigned i = 0; i < 16; i++) if (g_lobj[i].obj == obj) g_lobj[i].played = true;
        // the first line played in the battle: sample the speakers of every loaded line (the retail intro pose of the ones that will not speak)
        for (unsigned i = 0; i < 16; i++) { LineObj& l = g_lobj[i]; if (l.obj && !l.snapped && !l.played && l.actor) { snap_actor(l.actor, l.sscript, l.smotion, l.smt); l.snapped = true; } }
        std::string nm = line_stem(np);
        if (!nm.empty()) {
            std::string tx = tid ? banner_text(CAPTION_BANK, int(tid), 120) : std::string();
            const uint32_t tick = uint32_t(dissidia_battle_age() / 2.f);
            if (banter_test()) std::fprintf(stderr, "[SPECBANTER] play tick %u obj %08X actor %08X (char %d) line %s text id %u '%s'\n", tick, obj, actor, ok(actor) ? dissidia_fighter_char_id(actor) : -1, nm.c_str(), tid, tx.c_str());
            bool dup = false; for (const BanterQ& q : g_bq) if (q.tick == tick && q.actor == actor && q.n == nm.size() && !std::memcmp(q.name, nm.data(), q.n)) dup = true;
            if (!dup && g_bq.size() < 24) { BanterQ q{}; q.actor = actor; q.tick = int32_t(tick); q.kind = kind_of_actor(actor); { const int cc = ok(actor) ? dissidia_fighter_char_id(actor) : 0; q.ch = uint8_t(cc > 0 && cc < 64 ? cc : 0); } q.n = uint8_t(nm.size()); std::memcpy(q.name, nm.data(), nm.size()); q.text = tx; q.has_anim = ok(actor); if (q.has_anim) snap_actor(actor, q.ascript, q.amotion, q.amt); g_bq.push_back(q);
                if (banter_test()) std::fprintf(stderr, "[SPECBANTER] speaker anim tick %u actor %08X script %u motion %u mt %u (all fighters: %s)\n", tick, actor, q.ascript, q.amotion, q.amt, fighters_anim().c_str()); }
        }
    }
}
namespace {
void line_play_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    uint32_t ovl; std::memcpy(&ovl, rdram + psp_off(OVL_BASE), 4);
    if (ovl != 1u) { if (FuncPtr f = ovl == 2u ? dissidia_ovl_menu_lookup(0x08B0D938u) : ovl == 3u ? dissidia_ovl_extra_lookup(0x08B0D938u) : nullptr) f(rdram, ctx); return; }
    dissidia_spectate_line_note_play(uint32_t(ctx->r[4]), uint32_t(ctx->r[31]));
    g_orig_lplay(rdram, ctx);
}

// ================= the attack being performed (BRV_MOVE event) =================
// Read only, from the game's own data (nothing is shipped): the fighter's current plya record (actor +0x1020, else +0x101C; u16 action id at +0) is a step of one
// command of the character's comb (moveset +0x8C: u16 6, u16 count, u32 offsets; command block {u16 id, u16 steps, u16 prereqs..., steps of 8 bytes {u16 action, ...}} at +8),
// the command id is the 'ablt' record's +0xC (records at *0x089D7294, 0x28 bytes, count at *0x089D7290 +8, owner charId at +0x1B, ability id u16 at +0, type u8 at +0x16:
// 0 brave, 1 HP), whose +2 is the name's record in the ability-name table (ability.bin, text object 0x09B49108, plain layout UTF-16 with the scramble key, like the banner texts).
struct MoveInfo { int cmd = -1, step = 0, ability = 0, type = 0; std::string name; };
bool move_log() { static const bool on = ENV_HOT("PSPRECOMP_SPECTATE_MOVE_LOG") != nullptr; return on; }
bool move_of(uint32_t actor, int ch, int act, MoveInfo& m) {
    const uint32_t ms = r32(actor + 0x390u); if (!ok(ms)) return false;
    const uint32_t comb = r32(ms + 0x8Cu); if (!ok(comb)) return false;
    const int n = int16_t(r16(comb + 2u)); if (n <= 0 || n > 256) return false;
    for (int i = 0; i < n && m.cmd < 0; i++) {
        const uint32_t blk = comb + r32(comb + 4u + 4u * uint32_t(i)); if (!ok(blk)) continue;
        const int ns = int16_t(r16(blk + 2u)); if (ns <= 0 || ns > 16) continue;
        for (int k = 0; k < ns; k++) if (r16(blk + 8u + 8u * uint32_t(k)) == uint16_t(act)) { m.cmd = int16_t(r16(blk)); m.step = k; break; }
    }
    if (m.cmd < 0) return false;
    const uint32_t blk = r32(0x089D7290u), recs = r32(0x089D7294u); if (!ok(blk) || !ok(recs)) return false;
    const uint32_t cnt = r32(blk + 8u); if (cnt == 0 || cnt > 0x1000u) return false;
    for (uint32_t r = 0; r < cnt; r++) {
        const uint32_t a = recs + 0x28u * r;
        if (int16_t(r16(a + 0xCu)) != m.cmd || int(int8_t(r8(a + 0x1Bu))) != ch) continue;
        m.ability = r16(a); m.type = r8(a + 0x16u);
        const uint32_t tab = 0x09B49108u, blob = r32(tab + 4u), idx = r16(a + 2u);
        if (ok(blob) && r32(tab) > idx) {
            if (r32(blob) == 0x3446464Fu) m.name = record_text(blob + r32(blob + 8u + 4u * idx) * 4u, 4, int(idx));
            else m.name = record_text(blob + uint32_t(r16(blob + 2u + 2u * idx)) * 2u, 2, int(idx));
        }
        while (!m.name.empty() && m.name.back() == ' ') m.name.pop_back();
        if (m.name.size() > 32) { size_t k = 32; while (k > 0 && (m.name[k] & 0xC0) == 0x80) k--; m.name.resize(k); }
        return true;
    }
    return false;
}

// Training's frame data names the move: the plya record's in-game ability name (read only; empty when the record is no command step, e.g. dodge, guard)
std::string move_name_impl(uint8_t* rdram, uint32_t actor, uint32_t rec) {
    if (!rdram || !ok(actor) || !ok(rec)) return {};
    if (!g_ram) g_ram = rdram;
    MoveInfo m; const int ch = dissidia_fighter_char_id(actor);
    if (!move_of(actor, ch, int(r16(rec)), m)) return {};
    return m.name;
}

// ================= game thread: projectiles and other objects (read only) =================
// Magi bullets are not actors: the battle overlay's bullet update FUN_08AD2AF4(bullet) runs once per bullet per step (docs/archive/projectile-flight: +0 pos, +0x20 dir,
// +0x64 emitter (+0x24 its magi record, u16 id at +0), +0x68 owner actor, +0x78 age, +0x80 state 0 birth / 1 flight / 2
// death, +0xB8 size, +0xE8 lifetime). The hook only notes the bullet's address; collect_tick reads those seen in the
// last two ticks. Actors of kind != 0 are noted via dissidia_spectate_note_actor.
struct Trk { uint32_t ptr = 0, seen = 0; uint8_t cls = 0; };   // cls 1 bullet, 2 actor
Trk g_trk[96]; uint32_t g_epoch = 2;
void trk_note(uint32_t ptr, uint8_t cls) {
    int free_i = -1, old_i = 0;
    for (int i = 0; i < 96; i++) {
        if (g_trk[i].ptr == ptr && g_trk[i].cls == cls) { g_trk[i].seen = g_epoch; return; }
        if (free_i < 0 && (!g_trk[i].ptr || g_trk[i].seen + 3 < g_epoch)) free_i = i;
        if (g_trk[i].seen < g_trk[old_i].seen) old_i = i;
    }
    Trk& t = g_trk[free_i >= 0 ? free_i : old_i]; t.ptr = ptr; t.cls = cls; t.seen = g_epoch;
}
FuncPtr g_orig_bullet = nullptr;
void bullet_hook(uint8_t* rdram, recomp_context* ctx) {
    uint32_t ovl; std::memcpy(&ovl, rdram + psp_off(OVL_BASE), 4);
    if (ovl != 1u) { if (FuncPtr f = ovl == 2u ? dissidia_ovl_menu_lookup(0x08AD2AF4u) : ovl == 3u ? dissidia_ovl_extra_lookup(0x08AD2AF4u) : nullptr) f(rdram, ctx); return; }
    static const bool test = ENV_HOT("PSPRECOMP_SPECTATE_ENT_TEST") != nullptr;   // offline log of the objects (test rigs)
    if (g_ram && (test || g_live.load(std::memory_order_relaxed))) { const uint32_t b = uint32_t(ctx->r[4]); if (ok(b) && ok(b + 0x110u)) trk_note(b, 1); }
    dissidia_training_note_bullet(uint32_t(ctx->r[4]));   // training.cpp: projectile hitboxes (no-op unless Training draws them)
    g_orig_bullet(rdram, ctx);
}
// ================= the game's own Chase start (CHASE / CHASE_END events) =================
// FUN_08AB6348(chase controller, attacker, opponent, flag) starts a Chase; controller word +0 is non-zero while it
// runs. Read only: the start is queued, collect_tick emits CHASE and watches for CHASE_END. If the hook cannot be
// installed, a state heuristic (blow-away + dash) is used. tagteam.cpp's wrapper forwards to
// dissidia_spectate_chase_note.
FuncPtr g_orig_chase = nullptr; bool g_chase_real = false, g_chase_compare = false;   // PSPRECOMP_SPECTATE_CHASE_COMPARE=1 (test): the game's starts are published, the heuristic only logs where it would have started one
struct ChaseReq { uint32_t ctl, att, opp; };
ChaseReq g_chreq[8]; std::atomic<int> g_nchreq{0};   // game thread only (hook and collect_tick run on the same thread)
}  // namespace
std::string dissidia_move_name(uint8_t* rdram, uint32_t actor, uint32_t rec) { return move_name_impl(rdram, actor, rec); }   // training.cpp
void dissidia_spectate_chase_note(uint32_t ctl, uint32_t att, uint32_t opp) {
    if (!g_chase_real || !g_live.load(std::memory_order_relaxed)) return;
    const int k = g_nchreq.load(); if (k >= 8) return;
    if (k && g_chreq[k - 1].ctl == ctl && g_chreq[k - 1].att == att && g_chreq[k - 1].opp == opp) return;   // (both wrappers saw the same call)
    g_chreq[k] = ChaseReq{ctl, att, opp}; g_nchreq.store(k + 1);
    if (g_chase_compare) std::fprintf(stderr, "[SPECSITE] chase compare: the game starts a chase ctl %08X attacker %08X opponent %08X\n", ctl, att, opp);
}
namespace {
void chase_hook(uint8_t* rdram, recomp_context* ctx) {
    uint32_t ovl; std::memcpy(&ovl, rdram + psp_off(OVL_BASE), 4);
    if (ovl != 1u) { if (FuncPtr f = ovl == 2u ? dissidia_ovl_menu_lookup(0x08AB6348u) : ovl == 3u ? dissidia_ovl_extra_lookup(0x08AB6348u) : nullptr) f(rdram, ctx); return; }
    dissidia_spectate_chase_note(uint32_t(ctx->r[4]), uint32_t(ctx->r[5]), uint32_t(ctx->r[6]));
    g_orig_chase(rdram, ctx);
}
// ================= game thread: the fighters =================
struct FInfo { uint32_t actor = 0; uint8_t team = 0, role = 0, started = 1, human = 0; uint8_t mac[6] = {}; int ch = 0, costume = 0xFF; uint16_t hp_max = 0, brv_base = 0; bool slot = false; };
struct Cur {   // the running match, game thread only
    bool active = false, waiting = false; int64_t wait_ms = 0;
    uint32_t gen = 0, last_tick = 0xFFFFFFFFu, max_tick = 0, header_rev = 0, ordinal = 0, tick0 = 0; int off_frames = 0, decided_frames = 0, burst_hold = 0;
    int nf = 0; uint16_t joined = 0 /* fids that joined mid-match, not yet announced */; FInfo fi[MAXF]; FSnap prev[MAXF]; bool have_prev = false;
    uint16_t prev_mask = 0; int teams = 2; int group_size = 0; uint64_t match_id = 0; uint8_t mode = 0; std::vector<Player> players;
    uint32_t brv_acc[MAXF] = {}, brv_last[MAXF] = {}; uint8_t brv_att[MAXF] = {}; uint8_t last_att[MAXF] = {};
    uint64_t hp_dealt[MAXF] = {}, brv_dealt[MAXF] = {}; uint16_t kos[MAXF] = {};
    bool exb_prev = false; uint8_t exb_a = 0xFF, exb_b = 0xFF; uint8_t slot_char[2] = {0, 0}; uint32_t slot_actor[2] = {0, 0};
    uint32_t b_hdr_ordinal = 0; int winner = -1;
    uint32_t tick_no = 1; uint32_t hp_win[MAXF] = {}; bool broken[MAXF] = {}; uint32_t es_key[MAXENT] = {}; uint8_t es_cls[MAXENT] = {}, es_gen[MAXENT] = {}; uint32_t es_seen[MAXENT] = {}; uint8_t ent_empty_sent = 0;
    struct ChaseP { int att = -1; uint32_t t0 = 0; float d0 = 0; int fast = 0; } chp[MAXF]; uint32_t chp_cool[MAXF] = {};   // CHASE: candidate blow-aways waiting for the attacker's dash (below)
    struct ChaseA { int att = -1; uint32_t last = 0, ctl = 0; } cha[MAXF];   // CHASE / CHASE_END: the chase running on a victim (att < 0 none); `ctl` = the game's chase controller (0 for the state heuristic), `last` = the last tick the heuristic saw life (dash toward the victim, victim blown away)
    int mv_act[MAXF] = {}, mv_cmd[MAXF] = {}; uint32_t hp_hit_tick[MAXF] = {}; uint8_t hp_hit_att[MAXF] = {};   // BRV_MOVE: the fighter's current plya action / comb command; HP_HIT: the last HP hit on a victim and its attacker
    int sw_from[MAXF] = {}; bool sw_pend[MAXF] = {}; int ch_cand[MAXF] = {}, ch_cnt[MAXF] = {};   // the body in a slot can be REBUILT in place (same actor, new character: KO replacement / reserve tag-in): read the actor's own character every tick, a new value must hold 3 ticks   // TAG_IN: a slot fid's character changed (the old one / not announced yet)
    int rawidx[MAXF] = {}; int nraw = 0; uint8_t teammap[256] = {}; int nteam_assigned = 0; bool team_set[256] = {};
} g_cur;
uint32_t g_ordinal = 0; std::string g_ordinal_key;

bool in_fight() { const uint32_t bo = r32(BATTLE_PTR); return ok(bo) && (r32(bo + 0x38u) || r32(bo + 0x3Cu)); }
int actor_costume(uint32_t a) { const uint32_t info = r32(a + 0x2F8u); return ok(info) ? r8(info + 7u) : 0xFF; }

// An online fight's fighters from the pad exchange object *(0x089D8364) + 0x10D8: count at +852, fighter i's MAC at +76
// + 84 * i (= side i). Needed for the opponent's owner with 3+ members (lobby.md "Starting the fight").
//
// Returns 2 (watcher: both, side order), 1 (fighter: the other's MAC in out[0]) or 0.
int fight_macs(uint8_t out[2][6]) {
    static const bool old = ENV_HOT("PSPRECOMP_SPECTATE_FIGHTMAC_OLD") != nullptr;
    if (old || !psp_adhoc_in_session()) return 0;
    const uint32_t net = r32(0x089D8364u);
    if (!ok(net)) return 0;
    const uint32_t x = net + 0x10D8u;
    const uint32_t n = r32(x + 852u);
    if (n != 1u && n != 2u) return 0;
    for (uint32_t i = 0; i < n; i++) {
        std::memcpy(out[i], g_ram + psp_off((x + 76u + 84u * i)), 6);
        if (!(out[i][0] | out[i][1] | out[i][2] | out[i][3] | out[i][4] | out[i][5])) return 0;
    }
    return (n == 2u && !std::memcmp(out[0], out[1], 6)) ? 0 : int(n);
}
int gather(FInfo* out) {   // the fighters of this battle in fid order
    int n = 0;
    if (dissidia_tagteam_battle_gen() && g_ram) {
        TtSpecFighter tf[MAXF]; const int k = dissidia_tagteam_spectate_fighters(tf, MAXF);
        if (k >= 2) {
            for (int i = 0; i < k; i++) {
                FInfo& f = out[n++]; f = FInfo{}; f.actor = tf[i].actor; f.team = tf[i].side; f.role = tf[i].role; f.started = tf[i].started; f.human = tf[i].human; std::memcpy(f.mac, tf[i].mac, 6);
                f.ch = tf[i].ch; f.slot = i < 2;
            }
            return n;
        }
    }
    const uint32_t bo = r32(BATTLE_PTR);
    uint8_t fm[2][6] = {}; const int nfm = fight_macs(fm);
    for (int k = 0; k < 2 && ok(bo); k++) {
        const uint32_t a = r32(bo + 56u + 4u * k); FInfo& f = out[n++]; f = FInfo{}; f.team = uint8_t(k); f.slot = true; f.actor = ok(a) ? a : 0;
        if (f.actor) { f.human = dissidia_fighter_human(a) ? 1 : 0; f.ch = dissidia_fighter_char_id(a); }
        if (f.actor && f.human && (dissidia_replay_on() || dissidia_watch_active())) { f.mac[0] = 2; f.mac[5] = uint8_t(k + 1); }
        else if (f.actor && f.human && nfm == 2) std::memcpy(f.mac, fm[k], 6);   // a watcher: side k is the k-th fighter of the game's own list
        else if (f.actor && f.human && nfm == 1 && !dissidia_fighter_local(a)) std::memcpy(f.mac, fm[0], 6);   // a fighter: the other side is the other fighter
    }
    return n;
}
void fill_static(FInfo& f) {
    if (!f.actor || !ok(f.actor)) return;
    if (f.ch <= 0) f.ch = dissidia_fighter_char_id(f.actor);
    f.costume = actor_costume(f.actor);
    f.hp_max = uint16_t(std::min<uint32_t>(r32(f.actor + 0x10B0u), 65535)); f.brv_base = uint16_t(std::min<uint32_t>(r32(f.actor + 0x10ACu) & 0xFFFF, 65535));
}

// The player (index in the MAC-sorted list) who drives a fighter, 0xFF = CPU / not known.
uint8_t owner_pid(const std::vector<Player>& pl, const FInfo& f) {
    if (!f.human) return 0xFF;
    for (size_t k = 0; k < pl.size(); k++) if (!std::memcmp(pl[k].mac, f.mac, 6) && (f.mac[0] | f.mac[1] | f.mac[2] | f.mac[3] | f.mac[4] | f.mac[5])) return uint8_t(k);
    if (f.actor && dissidia_fighter_local(f.actor)) { for (size_t k = 0; k < pl.size(); k++) if (pl[k].self) return uint8_t(k); }
    else if (f.actor && pl.size() == 2) { for (size_t k = 0; k < 2; k++) if (!pl[k].self) return uint8_t(k); }
    return 0xFF;
}
uint8_t team_of(Cur& c, uint8_t raw_team) {   // teams are numbered by first appearance in fid order, so every client agrees whatever its own slot order is
    if (!c.team_set[raw_team]) { c.team_set[raw_team] = true; c.teammap[raw_team] = uint8_t(c.nteam_assigned++); }
    return c.teammap[raw_team];
}

// The 0x778 character record a fighter was built from (docs/research/vcking101/roster-and-save.md 1.6/1.7): the fighter
// keeps it at actor+0x30C (a pointer, or a copy), the two slot fighters also at the per-side battle setup 0x09AFB8A0 +
// side*0x1060.
uint32_t fighter_record(const FInfo& f) {
    if (!f.actor || !ok(f.actor) || f.ch <= 0) return 0;
    const uint32_t p = r32(f.actor + 0x30Cu);
    if (ok(p) && r8(p) == uint8_t(f.ch) && r8(p + 1u) >= 1u && r8(p + 1u) <= 100u) return p;
    if (r8(f.actor + 0x30Cu) == uint8_t(f.ch) && r8(f.actor + 0x30Du) >= 1u && r8(f.actor + 0x30Du) <= 100u) return f.actor + 0x30Cu;
    const uint32_t bo = r32(BATTLE_PTR);
    for (uint32_t k = 0; k < 2 && ok(bo); k++) {
        const uint32_t sb = 0x09AFB8A0u + k * 0x1060u;
        if (r32(bo + 56u + 4u * k) == f.actor && r8(sb) == uint8_t(f.ch)) return sb;
    }
    return 0;
}
// Match details after the friend card (an older server stops before them): u8 count, then {u8 type, u16 len, bytes}.
//   type 1 rules: u8 judgement (0x09AFDE52: 0 none, 1 Cosmos, 2 Chaos, 3 double, 4 random), 4 bytes rule header 0x09AFDE50, u8 n, s16[n] rule scalers 0x09AFDE6E
//          (referee.md "Global rule scalers").
//   type 2 a fighter's build: u8 fid, u8 level (record +1, or the set's override +0xC5), u8 set, u16 equipment[4] (set +0x9A: weapon, arm, head, body),
//          u8 n, u16 accessory[n] (set +0xA2, n = record +0x775), u8 assist char, u8 assist costume (set +0xB8/+0xB9), u16 summonstone (set +0xBA, 0xFFFF none),
//          u16 ATK (actor +0x109C), u16 DEF (+0x10A0), u32 HP max (+0x10B0), u16 base BRV (+0x10AC), u8 job (0..15, 0xFF none), u8 n, u8 advanced job[n]. IDs 0xFFFF = empty slot.
void put_details(Buf& b, Cur& c) {
    static const bool off = ENV_HOT("PSPRECOMP_SPECTATE_DETAILS_OLD") != nullptr;
    if (off) return;
    std::vector<Buf> ent;
    { Buf t; p8(t, r8(0x09AFDE52u)); for (uint32_t k = 0; k < 4; k++) p8(t, r8(0x09AFDE50u + k)); p8(t, 21); for (uint32_t k = 0; k < 21; k++) p16(t, r16(0x09AFDE6Eu + 2u * k)); t.insert(t.begin(), 1); ent.push_back(t); }
    for (int i = 0; i < c.nf; i++) {
        const FInfo& f = c.fi[i]; const uint32_t rec = fighter_record(f); if (!rec) continue;
        const int set = std::min<int>(4, std::max<int>(0, int8_t(r8(rec + 0x773u)))); const uint32_t s = rec + 0x10u + uint32_t(set) * 0xC6u;
        Buf t; p8(t, 2); p8(t, uint32_t(i)); const uint8_t ov = r8(s + 0xC5u); p8(t, (ov >= 1 && ov <= 100) ? ov : r8(rec + 1u)); p8(t, uint32_t(set));
        for (uint32_t k = 0; k < 4; k++) p16(t, r16(s + 0x9Au + 2u * k));
        const uint32_t na = std::min<uint32_t>(10u, r8(rec + 0x775u)); p8(t, na); for (uint32_t k = 0; k < na; k++) p16(t, r16(s + 0xA2u + 2u * k));
        p8(t, r8(s + 0xB8u)); p8(t, r8(s + 0xB9u)); { const uint8_t st = r8(s + 0xBAu); p16(t, st == 0xFFu ? 0xFFFFu : st); }
        p16(t, r32(f.actor + 0x109Cu) & 0xFFFFu); p16(t, r32(f.actor + 0x10A0u) & 0xFFFFu); p32(t, r32(f.actor + 0x10B0u)); p16(t, r32(f.actor + 0x10ACu) & 0xFFFFu);
        uint8_t adv[3]; int nadv = 0; const int job = dissidia_tagteam_fighter_job(f.actor, f.ch, adv, &nadv);   // the job (group / tag battles) and the team's advanced jobs
        p8(t, job < 0 ? 0xFFu : uint32_t(job)); p8(t, uint32_t(std::max(0, std::min(3, nadv)))); for (int k = 0; k < nadv && k < 3; k++) p8(t, adv[k]);
        ent.push_back(t);
        if (log_on()) { std::fprintf(stderr, "[SPECSITE] build f%d: rec %08X%s lv %u set %d equip", i, rec, rec == f.actor + 0x30Cu ? " (copy)" : "", t[2], set);
            for (uint32_t k = 0; k < 4; k++) std::fprintf(stderr, " %04X", r16(s + 0x9Au + 2u * k));
            std::fprintf(stderr, " acc %u assist %u stone %u atk %u def %u hp %u brv %u job %d adv %d\n", na, r8(s + 0xB8u), r8(s + 0xBAu), r32(f.actor + 0x109Cu), r32(f.actor + 0x10A0u), r32(f.actor + 0x10B0u), r32(f.actor + 0x10ACu) & 0xFFFF, job, nadv); }
    }
    if (const DissidiaReplay* rp = dissidia_replay_info()) {   // type 3: a Battle Replay save played back: u8 kind (1), u32 recorded frames, str date as the save shows it
        Buf t; p8(t, 3); p8(t, 1); p32(t, rp->frames);
        std::string d = rp->detail; const size_t c0 = d.find("Date:"); d = c0 == std::string::npos ? std::string() : d.substr(c0 + 5);
        while (!d.empty() && (unsigned char)d[0] <= ' ') d.erase(0, 1);
        pstr(t, clean_name(d.substr(0, d.find_first_of("\r\n"))), 24); ent.push_back(t);
    }
    p8(b, uint32_t(ent.size()));
    for (const Buf& t : ent) { p8(b, t[0]); p16(b, uint32_t(t.size() - 1)); b.insert(b.end(), t.begin() + 1, t.end()); }
    if (log_on()) { std::fprintf(stderr, "[SPECSITE] rules: judgement %u scalers", r8(0x09AFDE52u)); for (uint32_t k = 0; k < 21; k++) std::fprintf(stderr, " %d", int16_t(r16(0x09AFDE6Eu + 2u * k))); std::fprintf(stderr, "\n"); }
}

// the header payload of the current match (3.2)
Buf build_header(Cur& c) {
    Buf b; p8(b, 1); p8(b, c.mode); p8(b, uint32_t(c.nf)); p8(b, uint32_t(c.teams));
    p16(b, uint32_t(std::max(0, psp_stage_id()))); for (int i = 0; i < 8; i++) p8(b, 255);
    uint8_t d[32]; { Buf t; const std::string k = psp_adhoc_group_key(); t.insert(t.end(), k.begin(), k.end()); sha256(t.data(), t.size(), d); } p64(b, [&] { uint64_t v; std::memcpy(&v, d, 8); return v; }());
    { Buf t; for (int i = 0; i < c.nf; i++) { t.push_back(c.fi[i].team); t.push_back(uint8_t(c.fi[i].ch)); t.push_back(owner_pid(c.players, c.fi[i])); } sha256(t.data(), t.size(), d); }
    p64(b, [&] { uint64_t v; std::memcpy(&v, d, 8); return v; }()); p32(b, c.ordinal); p32(b, uint32_t(std::time(nullptr)));
    p8(b, uint32_t(c.players.size()));
    uint8_t me[6]; own_mac(me); bool disc = false; own_name(&disc);
    for (size_t i = 0; i < c.players.size(); i++) {
        const Player& p = c.players[i]; p8(b, uint32_t(i)); p8(b, uint32_t(i)); uint8_t h[8]; mac_hash(p.mac, h); b.insert(b.end(), h, h + 8);
        p8(b, (p.self ? 1 : 0) | ((p.self && disc) ? 2 : 0)); uint8_t team = 0; for (int f = 0; f < c.nf; f++) if (owner_pid(c.players, c.fi[f]) == uint8_t(i)) { team = c.fi[f].team; break; }
        p8(b, team); pstr(b, p.name, 24);
    }
    for (int i = 0; i < c.nf; i++) {
        const FInfo& f = c.fi[i]; p8(b, uint32_t(i)); p8(b, f.team);
        const uint8_t owner = owner_pid(c.players, f);
        p8(b, owner); p8(b, uint32_t(std::max(0, f.ch))); p8(b, uint32_t(f.costume)); p8(b, f.role); p16(b, f.hp_max); p16(b, f.brv_base); p8(b, 0);
        pstr(b, f.ch > 0 ? dissidia_roster_name(f.ch) : "", 24);
    }
    p8(b, c.header_rev & 0xFF);   // header_rev (a reader that does not know it stops before it)
    { const Card card = dissidia_replay_on() ? Card{} : own_card(); p16(b, card.icon); p32(b, card.play_s); pstr(b, card.message, 200); }   // the sender's friend card (an older server stops before it)
    put_details(b, c);
    return b;
}
uint8_t my_rank(const std::vector<Player>& v) { for (size_t i = 0; i < v.size(); i++) if (v[i].self) return uint8_t(i); return 0; }

uint8_t yaw_of(uint32_t a) {
    const float fx = rdf(a + 0x350u), fz = rdf(a + 0x358u);
    if (!std::isfinite(fx) || !std::isfinite(fz) || fx * fx + fz * fz < 1e-6f) return 0;
    float t = std::atan2(fx, fz) / 6.2831853f; t -= std::floor(t);
    return uint8_t(int(t * 256.f + 0.5f) & 255);
}
int16_t q16(float v) { if (!std::isfinite(v)) return 0; const float s = v * 32.f; return int16_t(std::max(-32768.f, std::min(32767.f, s))); }
uint8_t gq(float v) { if (!std::isfinite(v)) return 0; const float s = v * 0.02f + 0.5f; return uint8_t(std::max(0.f, std::min(200.f, s))); }

uint8_t dir_yaw(float fx, float fz) { if (!std::isfinite(fx) || !std::isfinite(fz) || fx * fx + fz * fz < 1e-8f) return 0; float t = std::atan2(fx, fz) / 6.2831853f; t -= std::floor(t); return uint8_t(int(t * 256.f + 0.5f) & 255); }
bool finite_pos(float x, float y, float z) { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::fabs(x) < 1000.f && std::fabs(z) < 1000.f && y > -500.f && y < 1000.f; }
// A magi bullet / beam (see the tracker above). Returns false when the memory does not look like a live bullet (a recycled address).
bool snap_bullet(uint32_t b, EntSnap& o) {
    const uint32_t st = r32(b + 0x80u); if (st > 2) return false;
    const float x = rdf(b), y = rdf(b + 4u), z = rdf(b + 8u); if (!finite_pos(x, y, z)) return false;
    const uint32_t em = r32(b + 0x64u); const uint32_t rec = ok(em) ? r32(em + 0x24u) : 0u;
    o = EntSnap{}; o.kind = EK_BULLET; o.x = x; o.y = y; o.z = z; o.state = uint8_t(st); o.type = ok(rec) ? r16(rec) : 0xFFFFu;
    const float dx = rdf(b + 0x20u), dy = rdf(b + 0x24u), dz = rdf(b + 0x28u); o.yaw = dir_yaw(dx, dz);
    const float dl = std::sqrt(dx * dx + dy * dy + dz * dz); if (std::isfinite(dl) && dl > 1e-6f) o.pitch = int8_t(std::max(-64.f, std::min(64.f, std::asin(std::max(-1.f, std::min(1.f, dy / dl))) / 1.5707963f * 64.f)));
    const float age = rdf(b + 0x78u), life = rdf(b + 0xE8u); o.life = (std::isfinite(age) && std::isfinite(life) && life > 0.5f && life < 9000.f) ? uint8_t(std::max(0.f, std::min(255.f, age / life * 255.f))) : 255;
    const float sz = rdf(b + 0xB8u); o.scale = std::isfinite(sz) ? uint8_t(std::max(0.f, std::min(255.f, sz * 32.f))) : 0;
    return true;
}
// an assist actor that is out. The leave step (FUN_08B01CEC) hides it and sets the parked bit, a call clears it; its script and place stay those of its last attack
constexpr uint32_t ASSIST_PARKED = 0x1000u;   // actor+0x388
bool assist_out(uint32_t a) { return r8(a + 0x542u) == 1 && !(r32(a + 0x388u) & ASSIST_PARKED) && int16_t(r32(a + 0x180u) & 0xFFFFu) > 1; }
// An actor of another kind: assist (1), summoned object (3), EX core (6), anything else the battle holds.
bool snap_actor_obj(uint32_t a, EntSnap& o) {
    const uint8_t kind = r8(a + 0x542u); if (kind == 0) return false;
    const float x = rdf(a + 0x80u), y = rdf(a + 0x84u), z = rdf(a + 0x88u); if (!finite_pos(x, y, z)) return false;
    if (kind == 1 && ((x == 0.f && y == 0.f && z == 0.f) || !assist_out(a))) return false;   // an assist that is not out (parked at the origin before its first call): not on the stage, not published
    o = EntSnap{}; o.kind = kind == 1 ? EK_ASSIST : kind == 3 ? EK_SUMMON : kind == 6 ? EK_CORE : EK_OBJECT; o.x = x; o.y = y; o.z = z; o.yaw = yaw_of(a); o.state = 1;
    o.type = kind == 1 ? uint16_t(std::max(0, dissidia_fighter_char_id(a))) : uint16_t(r32(a + 0x180u) & 0xFFFFu);
    if (kind == 1) { const uint16_t sc = uint16_t(r32(a + 0x180u) & 0xFFFFu); o.state = uint8_t(sc & 0xFF); o.life = uint8_t(sc >> 8); o.scale = 1; }   // assist: its script id (the viewer animates it); scale 1 marks this encoding
    if (o.kind == EK_OBJECT && o.type == 0xFFFF) return false;   // anonymous stage / system actors (no script): not worth drawing
    return true;
}
void snap_fighter(const FInfo& fi, FSnap& s, const uint32_t* objs, int nobj, uint32_t exb_a, uint32_t exb_b, bool exb_run) {
    const uint32_t a = fi.actor; s = FSnap{};
    s.x = rdf(a + 0x80u); s.y = rdf(a + 0x84u); s.z = rdf(a + 0x88u); s.yaw = yaw_of(a);
    s.script = uint16_t(r32(a + 0x180u) & 0xFFFF);
    s.motion = r16(a + 0x17Eu);   // the p_se script row sits AT actor+0x17C (script id +0x180 follows it); its u16 at +2 is the motion index (roster.cpp ACT_SCRIPT_ROW)
    const float mt = rdf(a + 0x1A8u); s.mtime = std::isfinite(mt) ? uint16_t(std::max(0.f, std::min(65535.f, mt * 4.f))) : 0;
    const uint32_t st = r32(a + 0x52Cu); uint16_t fl = 0;
    if (ok(st)) {
        const int32_t dmg = int32_t(r32(st + 8u)), mx = int32_t(r32(st + 0xCu)); s.hp = uint32_t(std::max(0, mx - std::max(0, dmg)));
        s.brv = int16_t(r32(st + 0x14u) & 0xFFFF); s.ex = gq(rdf(st + 0x18u)); s.assist = r32(a + 0x1108u) ? gq(rdf(st + 0x1Cu)) : 255;
    }
    const bool parked = s.y < -500.f || std::fabs(s.x) >= 1000.f || std::fabs(s.z) >= 1000.f;   // (the tag code parks fighters far away; stage floors can be below 0)
    if (s.hp == 0 && fi.started) fl |= F_KO;
    if (s.script >= 500 && s.script < 800 && s.hp > 0) fl |= F_DOWN;
    // F_BROKEN is latched by collect_tick (a BRV Break), not derived from BRV 0: an HP attack also leaves its attacker at 0 BRV without breaking it
    if (r8(a + 0x5B2u) & 4) fl |= F_EX;
    if ((fi.ch & 0xFF) == 7 && r8(a + 0xD60u) == 1) fl |= F_FORM;   // Cecil's second form (Paladin; 0 = Dark Knight), +0xD60 as the HUD's face strip reads it
    if (exb_run && (a == exb_a || a == exb_b)) fl |= F_EXB;
    for (int i = 0; i < nobj; i++) { const uint32_t o = objs[i]; const uint8_t kind = r8(o + 0x542u);
        if (kind == 3 && r32(o + 0x5D4u) == a) fl |= F_SUMMON; }
    for (const Trk& t : g_trk) if (t.ptr && t.cls != 1 && t.seen + 1 >= g_epoch && ok(t.ptr) && assist_out(t.ptr) && r32(t.ptr + 0x1108u) == a) fl |= F_ASSIST;
    if (parked || !fi.started) fl |= F_OUT;
    if (r32(a + 0x908u) & 2u) fl |= F_FROZEN;
    if (dissidia_fighter_local(a)) fl |= F_LOCAL;
    if (!fi.human) fl |= F_CPU;
    s.flags = fl;
    const uint32_t tg = r32(a + 0x2FCu); s.target = 0xFF;
    (void)tg;
}

// TAG_IN value (SPECTATOR_PROTOCOL.md 5): in-character | out-character << 8 (the character that stood in this fid before, 0 = unchanged / unknown); old viewers ignore it
int32_t tag_in_value(const Cur& c, int i) { return int32_t((c.fi[i].ch & 0xFF) | ((c.sw_pend[i] ? c.sw_from[i] & 0xFF : 0) << 8)); }
void push_ev(TickEntry& e, uint8_t type, int a, int b, int32_t v, uint32_t tick) { if (e.nev < MAXEV) { EvRec& r = e.ev[e.nev++]; r.type = type; r.a = uint8_t(a); r.b = uint8_t(b); r.value = v; r.tick = tick; r.nx = 0; } }

int guess_attacker(const Cur& c, const FSnap* cur, int victim) {   // best effort: the nearest living fighter of another team, preferring one locked on the victim
    int best = -1; float bd = 1e30f;
    for (int i = 0; i < c.nf; i++) {
        if (i == victim || c.fi[i].team == c.fi[victim].team || !(c.prev_mask >> i & 1) || (cur[i].flags & (F_KO | F_OUT))) continue;
        const float dx = cur[i].x - cur[victim].x, dz = cur[i].z - cur[victim].z; float d = dx * dx + dz * dz;
        if (cur[i].target == victim) d *= 0.25f;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

void post_result(Cur& c, uint32_t tick, const FSnap* cur, int end_kind) {
    int team_hp[MAXF] = {}; bool team_alive[MAXF] = {}; bool any_team[MAXF] = {};
    for (int i = 0; i < c.nf; i++) { any_team[c.fi[i].team % MAXF] = true; if (!(cur[i].flags & F_KO) && c.fi[i].started && cur[i].hp > 0) { team_alive[c.fi[i].team % MAXF] = true; team_hp[c.fi[i].team % MAXF] += int(cur[i].hp); } }
    int alive_teams = 0, win = -1, best = -1;
    for (int t = 0; t < MAXF; t++) if (any_team[t]) { if (team_alive[t]) { alive_teams++; win = t; } if (team_hp[t] > best) best = team_hp[t]; }
    if (alive_teams != 1) { win = -1; if (end_kind == 1) end_kind = 2; int bt = -1, bh = -1; bool tie = false; for (int t = 0; t < MAXF; t++) if (any_team[t]) { if (team_hp[t] > bh) { bh = team_hp[t]; bt = t; tie = false; } else if (team_hp[t] == bh) tie = true; } if (!tie) win = bt; else end_kind = 4; }
    // Forfeit is a win for the other team: the tag logic's own verdict decides the winner.
    { const int fw = dissidia_tagteam_forfeit_win_side(); if (fw >= 0 && c.team_set[fw & 1]) { win = c.teammap[fw & 1]; if (end_kind == 2 || end_kind == 4 || end_kind == 5) end_kind = 1; } }
    Buf r; p8(r, 1); p8(r, uint32_t(end_kind)); p8(r, win < 0 ? 0xFF : uint32_t(win)); p32(r, tick); p8(r, uint32_t(c.nf));
    for (int i = 0; i < c.nf; i++) { p8(r, uint32_t(i)); p16(r, std::min<uint32_t>(cur[i].hp, 65535)); p16(r, uint16_t(cur[i].brv)); p16(r, c.kos[i]); p32(r, uint32_t(c.hp_dealt[i])); p32(r, uint32_t(c.brv_dealt[i])); p16(r, 0); p16(r, 0); }
    p8(r, uint32_t(c.players.size()));
    for (size_t k = 0; k < c.players.size(); k++) { int pl = 2; for (int i = 0; i < c.nf; i++) if (c.fi[i].human && !std::memcmp(c.fi[i].mac, c.players[k].mac, 6)) { pl = (win >= 0 && c.fi[i].team == win) ? 1 : 2; break; } p8(r, uint32_t(k)); p8(r, uint32_t(pl)); p32(r, 0); }
    // optional trailer (SPECTATOR_PROTOCOL.md 6, "result extensions"; older readers stop after the player list): ext 1 = per fighter a flags byte (bit0: it started / entered the fight),
    // ext 2 = the planned partners that never entered (FFA result: fid of the fighter they stood behind, charId)
    {
        std::vector<uint8_t> fl(size_t(c.nf), 0); for (int i = 0; i < c.nf; i++) fl[size_t(i)] = c.fi[i].started ? 1 : 0;
        std::vector<std::pair<int, int>> planned;
        FfaResult R; if (dissidia_tagteam_ffa_result(&R) && R.n > 0) {
            bool used[MAXF] = {};
            for (int k = 0; k < R.n; k++) {
                const FfaResRow& w = R.rows[k]; int fid = -1;
                for (int i = 0; i < c.nf && fid < 0; i++) if (!used[i] && c.fi[i].actor && dissidia_tagteam_ffa_actor_key(c.fi[i].actor) == w.key && w.key) fid = i;   // (the body's own key: mirror picks stay apart)
                for (int i = 0; i < c.nf && fid < 0; i++) if (!used[i] && c.fi[i].ch == w.ch && (c.fi[i].human != 0) == !w.cpu) fid = i;
                for (int i = 0; i < c.nf && fid < 0; i++) if (!used[i] && c.fi[i].ch == w.ch) fid = i;
                if (fid < 0) continue; used[fid] = true;
                for (int pc : w.plan) if (planned.size() < 16 && pc > 0 && pc < 256) planned.emplace_back(fid, pc);
                if (w.tag > 0) fl[size_t(fid)] |= 2;   // bit1: a tag-in came in for it
            }
        }
        p8(r, planned.empty() ? 1 : 2);
        p8(r, 1); p16(r, uint32_t(fl.size())); for (uint8_t b : fl) p8(r, b);
        if (!planned.empty()) { p8(r, 2); p16(r, uint32_t(1 + 2 * planned.size())); p8(r, uint32_t(planned.size())); for (const auto& q : planned) { p8(r, uint32_t(q.first)); p8(r, uint32_t(q.second)); } }
    }
    std::lock_guard<std::mutex> l(g_mu); if (g_match.gen == c.gen) { g_match.ended = true; g_match.result = r; g_match.end_tick = tick; }
    c.winner = win;
    std::fprintf(stderr, "[SPECSITE] match %016llx ended at tick %u: end_kind %d winner team %d\n", (unsigned long long)c.match_id, tick, end_kind, win);
}

bool online_now() {
    if (rec_path()) return !g_rec_done;
    static int64_t last = 0; static bool v = false; const int64_t t = now_ms();
    if (t - last < 500) return v; last = t;
    static const bool offline = ENV_HOT("PSPRECOMP_SPECTATE_OFFLINE") != nullptr;   // test aid: publish a single-player fight (fast_start) to the server named by PSPRECOMP_SPECTATE_SERVER
    v = psp_spectate_cfg::enabled() && !psp_spectate_cfg::server().empty() && (offline || (psp_adhoc_in_session() && psp_adhoc_group_size() >= 2));
    return v;
}

void begin_match(Cur& c) { g_nsnd.store(0);
    c.players = players_sorted_list();
    FInfo raw[MAXF]; const int n = gather(raw); for (int i = 0; i < n; i++) fill_static(raw[i]);
    // canonical fighter order: owner (MAC rank), role, character, costume, then the machine's own index; this client's slot 0 is its own fighter, another client's is not
    int ord[MAXF]; for (int i = 0; i < n; i++) ord[i] = i;
    std::stable_sort(ord, ord + n, [&](int x, int y) {
        const auto key = [&](int i) { return std::make_tuple(int(owner_pid(c.players, raw[i])), int(raw[i].role), raw[i].ch); };   // (not the costume: the retail game gives the second look to the opponent on a mirror match, per machine)
        return key(x) < key(y);
    });
    std::memset(c.team_set, 0, sizeof c.team_set); c.nteam_assigned = 0;
    c.nf = n; c.joined = 0; c.nraw = n;
    for (int k = 0; k < n; k++) { c.fi[k] = raw[ord[k]]; c.rawidx[k] = ord[k]; c.fi[k].team = team_of(c, raw[ord[k]].team); }
    c.teams = std::max(2, c.nteam_assigned);
    // Only fights between humans are published (history and ranking are for human games): at least two players'
    // fighters on different teams. Fights against CPUs, co-op included, are not sent (PSPRECOMP_SPECTATE_OFFLINE test
    // rigs send every fight).
    {
        static const bool keep = ENV_HOT("PSPRECOMP_SPECTATE_OFFLINE") != nullptr || ENV_HOT("PSPRECOMP_SPECTATE_CPU_OLD") != nullptr || rec_path() != nullptr;
        int first_team = -1; bool opposed = false; int humans = 0;
        for (int i = 0; i < c.nf; i++) {
            if (owner_pid(c.players, c.fi[i]) == 0xFF) continue;
            humans++;
            if (first_team < 0) first_team = c.fi[i].team; else if (c.fi[i].team != first_team) opposed = true;
        }
        {   // one line per fight: who drives each fighter (the owner is what the site shows and ranks)
            uint8_t fm[2][6] = {}; const int nfm = fight_macs(fm); std::string o;
            for (int i = 0; i < c.nf; i++) { char t[96]; std::snprintf(t, sizeof t, " f%d team %d human %d local %d mac %02x%02x%02x owner %d;", i, c.fi[i].team, c.fi[i].human,
                c.fi[i].actor ? int(dissidia_fighter_local(c.fi[i].actor)) : -1, c.fi[i].mac[3], c.fi[i].mac[4], c.fi[i].mac[5], int(owner_pid(c.players, c.fi[i]))); o += t; }
            std::string pl; for (const Player& p : c.players) { char t[48]; std::snprintf(t, sizeof t, " %02x%02x%02x%s", p.mac[3], p.mac[4], p.mac[5], p.self ? "(me)" : ""); pl += t; }
            std::fprintf(stderr, "[SPECSITE] owners:%s players%s; fight list %d (%02x%02x%02x %02x%02x%02x)\n", o.c_str(), pl.c_str(), nfm, fm[0][3], fm[0][4], fm[0][5], fm[1][3], fm[1][4], fm[1][5]);
        }
        if (!keep && !opposed) {
            std::fprintf(stderr, "[SPECSITE] fight not published: %d human fighter(s), %s (only fights between players are sent)\n", humans, humans >= 2 ? "all on one team" : "the rest are CPUs");
            g_done_battle = g_battles_seen; c.waiting = false; c.active = false; return;
        }
    }
    int set = 0;
    const bool tag = dissidia_tagteam_battle_gen() != 0 && c.nf > 2;
    const int gsz = psp_adhoc_group_size();
    c.mode = !tag ? (gsz >= 3 ? 2 : 1) : (c.teams > 2 ? 5 : (c.nf >= 6 ? 4 : 3));
    c.group_size = gsz;
    const std::string key = psp_adhoc_group_key(); if (key != g_ordinal_key) { g_ordinal_key = key; g_ordinal = 0; }
    c.ordinal = tag ? dissidia_tagteam_battle_gen() : ++g_ordinal;
    uint8_t d[32]; Buf t; const char* tag5 = "DSPC1"; t.insert(t.end(), tag5, tag5 + 5); t.insert(t.end(), key.begin(), key.end());
    for (const Player& p : c.players) t.insert(t.end(), p.mac, p.mac + 6);
    for (int i = 0; i < c.nf; i++) { t.push_back(c.fi[i].team); t.push_back(uint8_t(c.fi[i].ch)); t.push_back(owner_pid(c.players, c.fi[i])); }
    const int st = psp_stage_id(); t.push_back(uint8_t(st)); t.push_back(uint8_t(st >> 8)); for (int i = 0; i < 4; i++) t.push_back(uint8_t(c.ordinal >> (8 * i)));
    sha256(t.data(), t.size(), d); std::memcpy(&c.match_id, d, 8);
    if (const DissidiaReplay* rp = dissidia_replay_info()) c.match_id = rp->hash;   // every conversion of the same save is the same match
    g_nban.store(0); g_nchreq.store(0); g_live.store(true);
    c.gen = g_gen.fetch_add(1) + 1; c.header_rev = 1; c.active = true; c.waiting = false; c.last_tick = 0xFFFFFFFFu; c.max_tick = 0; c.have_prev = false; c.prev_mask = 0; c.off_frames = 0; c.decided_frames = 0; c.burst_hold = 0; c.winner = -1;
    for (int i = 0; i < MAXF; i++) { c.brv_acc[i] = 0; c.hp_dealt[i] = c.brv_dealt[i] = 0; c.kos[i] = 0; c.last_att[i] = 0xFF; c.mv_act[i] = -2; c.mv_cmd[i] = -1; c.hp_hit_tick[i] = 0; c.hp_hit_att[i] = 0xFF; c.chp[i] = Cur::ChaseP{}; c.chp_cool[i] = 0; c.cha[i] = Cur::ChaseA{}; }
    c.exb_prev = false;
    MatchMsg m; m.gen = c.gen; m.match_id = c.match_id; m.header = build_header(c); m.header_rev = c.header_rev; m.my_rank = my_rank(c.players);
    { std::lock_guard<std::mutex> l(g_mu); g_match = std::move(m); }
    g_head.store(g_tail.load());   // old ticks of an earlier match are not wanted
    std::fprintf(stderr, "[SPECSITE] match %016llx begins: mode %d, %d fighter(s), %d team(s), %zu player(s), stage %d, ordinal %u, rank %d\n", (unsigned long long)c.match_id, c.mode, c.nf, c.teams, c.players.size(), st, c.ordinal, my_rank(c.players));
    (void)set;
}

void update_header(Cur& c) {   // a fighter appeared or a slot's character changed: new revision
    c.header_rev++;
    MatchMsg m; { std::lock_guard<std::mutex> l(g_mu); m = g_match; }
    if (m.gen != c.gen) return;
    m.header = build_header(c); m.header_rev = c.header_rev;
    std::lock_guard<std::mutex> l(g_mu); if (g_match.gen == c.gen) g_match = std::move(m);
}

// PSPRECOMP_SPECTATE_ENT_TEST=1 (offline test rigs): log the tracked objects every 10 frames of a fight.
void ent_test_dump() {
    static int fr = 0; fr++;
    { static float px[4] = {}, pz[4] = {}; uint32_t fa[4]; const int nfa = dissidia_live_fighters(fa, 4);   // fast movement (chase dashes ...): the origin (+0x80) against the body point (+0x110) of the same fighter
      for (int q = 0; q < nfa; q++) { const uint32_t a = fa[q]; const float x = rdf(a + 0x80u), z = rdf(a + 0x88u), sp = std::hypot(x - px[q], z - pz[q]);
        if (sp > 0.8f && sp < 60.f) std::fprintf(stderr, "[FASTMOVE] fighter %d frame %d script %u origin %.2f,%.2f (+0x80/88) body %.2f,%.2f (+0x110/118) y80 %.2f y110 %.2f step %.2f\n", q, fr, r32(a + 0x180u) & 0xFFFF, x, z, rdf(a + 0x110u), rdf(a + 0x118u), rdf(a + 0x84u), rdf(a + 0x114u), sp);
        px[q] = x; pz[q] = z; } }
    if (fr % 10) return;
    if (fr % 100 == 0) { uint32_t fa[4]; const int nfa = dissidia_live_fighters(fa, 4); for (int q = 0; q < nfa; q++) { const uint32_t a = fa[q], L = r32(a + 0x5ACu);
        std::fprintf(stderr, "[LOCKDBG] actor %08X +2FC %08X +300 %08X lockblk %08X mode %u idx %u list %08X %08X %08X %08X\n", a, r32(a + 0x2FCu), r32(a + 0x300u), L, ok(L) ? r32(L + 264u) : 0, ok(L) ? r32(L + 272u) : 0, ok(L) ? r32(L + 300u) : 0, ok(L) ? r32(L + 304u) : 0, ok(L) ? r32(L + 308u) : 0, ok(L) ? r32(L + 312u) : 0); } }
    for (const Trk& t : g_trk) {
        if (!t.ptr || t.seen + 1 < g_epoch) continue;
        EntSnap o; const bool okk = t.cls == 1 ? snap_bullet(t.ptr, o) : snap_actor_obj(t.ptr, o); if (!okk) continue;
        const uint32_t own = t.cls == 1 ? r32(t.ptr + 0x68u) : o.kind == EK_ASSIST ? r32(t.ptr + 0x1108u) : o.kind == EK_SUMMON ? r32(t.ptr + 0x5D4u) : 0u;
        const int och = ok(own) ? dissidia_fighter_char_id(own) : -1;
        if (t.cls == 1) { static uint32_t sd[16]; static int nsd = 0; bool seen = false; for (int q = 0; q < nsd; q++) seen |= sd[q] == t.ptr; if (!seen && nsd < 16) { sd[nsd++] = t.ptr; const uint32_t em = r32(t.ptr + 0x64u);
            std::fprintf(stderr, "[ENT] raw bullet %08X em %08X:", t.ptr, em); for (int k = 0; k < 0x110; k += 4) std::fprintf(stderr, " %08X", r32(t.ptr + k)); std::fprintf(stderr, "\n[ENT] raw emitter:"); if (ok(em)) for (int k = 0; k < 0x80; k += 4) std::fprintf(stderr, " %08X", r32(em + k)); std::fprintf(stderr, "\n"); } }
        if (t.cls == 1) std::fprintf(stderr, "[ENT] bullet %08X kind %u type %u owner %08X char %d pos %.2f %.2f %.2f yaw %u pitch %d state %u life %u scale %u age %.1f lifetime %.1f/%u speed %.3f size %.2f flags %02X\n", t.ptr, o.kind, o.type, own, och, o.x, o.y, o.z, o.yaw, o.pitch, o.state, o.life, o.scale, rdf(t.ptr + 0x78u), rdf(t.ptr + 0xE8u), r32(t.ptr + 0xE8u), rdf(t.ptr + 0x8Cu), rdf(t.ptr + 0xB8u), r32(t.ptr + 0x84u) & 0xFF);
        else std::fprintf(stderr, "[ENT] actor %08X kind %u (raw %u) type %u owner %08X char %d pos %.2f %.2f %.2f script %u\n", t.ptr, o.kind, r8(t.ptr + 0x542u), o.type, own, och, o.x, o.y, o.z, r32(t.ptr + 0x180u) & 0xFFFF);
    }
    g_epoch++;
}
// The objects of this tick into `e.en` / `e.emask` (stable slots: a slot keeps its object until it has not been seen for a tick; `gen` changes when a slot is reused).
void collect_ents(Cur& c, TickEntry& e, uint32_t tick) {
    EntSnap snap[96]; uint32_t key[96]; uint8_t cls[96]; int n = 0;
    for (const Trk& t : g_trk) {
        if (!t.ptr || t.seen + 1 < g_epoch || n >= 96) continue;   // seen since the last collected tick or the one before (a bullet frozen by a hit stop stays)
        EntSnap o; if (!(t.cls == 1 ? snap_bullet(t.ptr, o) : snap_actor_obj(t.ptr, o))) continue;
        uint32_t own = t.cls == 1 ? r32(t.ptr + 0x68u) : o.kind == EK_ASSIST ? r32(t.ptr + 0x1108u) : o.kind == EK_SUMMON ? r32(t.ptr + 0x5D4u) : 0u;
        if (t.cls == 1 && ok(own) && r8(own + 0x542u) == 1) own = r32(own + 0x1108u);   // an assist's bullet: its caller's
        for (int j = 0; j < c.nf; j++) if (own && c.fi[j].actor == own) o.owner = uint8_t(j);
        snap[n] = o; key[n] = t.ptr; cls[n] = t.cls; n++;
    }
    // the stage BRV (retail's centre-bottom number, the bonus a break pays): the battle overlay's slot 0x08AE7CA0 points at a 3-word record, word +8 is the current pool (+0 / +4 keep the opening value;
    // found by poking candidates and watching the HUD: 1896 / 1857 / 2175 in the screenshots). Sent as a pseudo entity of kind 7 whose type is the value; read only.
    { const uint32_t rec = r32(0x08AE7CA0u); if (ok(rec) && n < 96) { const uint32_t v = r32(rec + 8u); if (v > 0 && v < 60000u) { EntSnap o; o.kind = EK_STAGE; o.type = uint16_t(v); o.state = 1; snap[n] = o; key[n] = 0x08AE7CA0u; cls[n] = 9; n++; } } }
    // slots: keep the slot of an object seen before, new objects take free slots, nearest-to-fighters first would not matter: the cap drops the later ones
    bool taken[MAXENT] = {}; int slot_of[96]; for (int i = 0; i < n; i++) slot_of[i] = -1;
    for (int i = 0; i < n; i++) for (int k = 0; k < MAXENT; k++) if (c.es_key[k] == key[i] && c.es_cls[k] == cls[i] && c.es_seen[k] + 2 >= c.tick_no) { slot_of[i] = k; taken[k] = true; break; }
    for (int i = 0; i < n; i++) if (slot_of[i] < 0) for (int k = 0; k < MAXENT; k++) if (!taken[k] && (c.es_seen[k] + 2 < c.tick_no || !c.es_key[k])) { slot_of[i] = k; taken[k] = true; c.es_key[k] = key[i]; c.es_cls[k] = cls[i]; c.es_gen[k]++; break; }
    e.emask = 0;
    for (int i = 0; i < n; i++) if (slot_of[i] >= 0) { const int k = slot_of[i]; c.es_seen[k] = c.tick_no; snap[i].gen = c.es_gen[k]; e.en[k] = snap[i]; e.emask |= 1u << k; }
    (void)tick;
}
void collect_tick(Cur& c, uint32_t tick) {
    FInfo now[MAXF]; const int n = gather(now);
    bool changed = false;
    for (int k = 0; k < c.nf; k++) {   // fid k reads the machine's raw fighter rawidx[k]
        const int r = c.rawidx[k]; if (r >= n) continue;
        FInfo& f = c.fi[k]; const FInfo& w = now[r];
        const uint8_t o0 = owner_pid(c.players, f);
        if (w.actor != f.actor) {   // a slot fighter was replaced (tag-in / KO replacement / party battle): new actor
            f.actor = w.actor;
            if (w.actor) { const int ch = w.ch > 0 ? w.ch : dissidia_fighter_char_id(w.actor); if (ch > 0 && ch != f.ch) { if (f.ch > 0) { c.sw_from[k] = f.ch; c.sw_pend[k] = true; } f.ch = ch; fill_static(f); changed = true; } }
        }
        if (w.actor && w.started && !(f.role != 0 && !f.started)) {   // (tagteam's roster keeps the slot's ORIGINAL character id after a rebuild; the actor knows who stands there)
            const int live = dissidia_fighter_char_id(w.actor);
            if (live > 0 && live != f.ch) { if (c.ch_cand[k] == live) c.ch_cnt[k]++; else { c.ch_cand[k] = live; c.ch_cnt[k] = 1; } if (c.ch_cnt[k] >= 3) { if (f.ch > 0) { c.sw_from[k] = f.ch; c.sw_pend[k] = true; } f.ch = live; fill_static(f); changed = true; c.ch_cnt[k] = 0; } }
            else c.ch_cnt[k] = 0;
        }
        f.started = w.started;
        if (w.human || f.role != 0 || o0 == 0xFF) { f.human = w.human; std::memcpy(f.mac, w.mac, 6); }   // a slot keeps its owner while its fighter is CPU-driven for a moment (a KO'd slot rebuilt as the next member)
        else { f.human = 1; }
        if (owner_pid(c.players, f) != o0) changed = true;
        if (f.hp_max == 0 && f.actor) { fill_static(f); if (f.hp_max) changed = true; }
    }
    // a fighter that joined later (a reserve called in: new actor) gets the next fid; the header grows with it (up to MAXF; 5 a side in tag battles)
    for (int r = c.nraw; r < n && c.nf < MAXF; r++) {
        FInfo& f = c.fi[c.nf]; f = now[r]; fill_static(f); f.team = team_of(c, now[r].team); c.rawidx[c.nf] = r; c.joined |= uint16_t(1u << c.nf); c.nf++; changed = true;
        c.teams = std::max(c.teams, std::min(8, c.nteam_assigned));
    }
    if (n > c.nraw) c.nraw = n;
    if (changed) update_header(c);
    uint32_t objs[12]; const int nobj = dissidia_spectate_objects(objs, 12);
    const uint32_t ctl = r32(EXB_CTRL); const bool exb_run = ok(ctl) && r32(ctl + 0x278u) != 0; const uint32_t exb_a = exb_run ? r32(ctl + 0x26Cu) : 0, exb_b = exb_run ? r32(ctl + 0x270u) : 0;
    const uint32_t head = g_head.load(std::memory_order_relaxed);
    if (head - g_tail.load(std::memory_order_acquire) >= RING) { g_dropped++; return; }
    TickEntry& e = g_ring[head % RING]; e.tick = tick; e.gen = c.gen; e.nev = 0; e.paused = 0; e.mask = 0;
    FSnap* cur = e.f; uint16_t mask = 0;
    for (int i = 0; i < c.nf; i++) { if (!c.fi[i].actor || !ok(c.fi[i].actor) || !c.fi[i].started) { cur[i] = FSnap{}; continue; } snap_fighter(c.fi[i], cur[i], objs, nobj, exb_a, exb_b, exb_run); mask |= uint16_t(1u << i); }
    for (int i = 0; i < c.nf; i++) if (mask >> i & 1) { const uint32_t tg = r32(c.fi[i].actor + 0x2FCu); cur[i].target = 0xFF; for (int j = 0; j < c.nf; j++) if ((mask >> j & 1) && c.fi[j].actor == tg) cur[i].target = uint8_t(j); }
    bool hdl_ok[MAXF] = {}, rise[MAXF] = {};   // the game's own break state (damage handler state 3 / 4), else the BRV based fallback latch below
    for (int i = 0; i < c.nf; i++) if (mask >> i & 1) {
        const uint32_t h = find_handler(c.fi[i].actor); const bool was = c.broken[i];
        if (h) { hdl_ok[i] = true; const uint32_t st = r32(h + 8u); c.broken[i] = st == 3u || st == 4u; rise[i] = c.broken[i] && !was; }
        else if (c.broken[i] && c.fi[i].brv_base > 0 && cur[i].brv >= int(c.fi[i].brv_base)) c.broken[i] = false;   // fallback: the break ends when BRV is back at its base
        if (c.broken[i] && cur[i].hp > 0) cur[i].flags |= F_BROKEN;
    }
    if (ENV_HOT("PSPRECOMP_SPECTATE_BREAK_PROBE")) {   // test aid: the damage handler's words per fighter, on change (state +8: 0 normal, 3 break, 4 refill; +36 the break bonus the attacker gets)
        static uint32_t lw[MAXF][8] = {};
        for (int i = 0; i < c.nf; i++) if (mask >> i & 1) { const uint32_t h = find_handler(c.fi[i].actor);
            uint32_t w[8] = {h, ok(h) ? r32(h + 8u) : 99u, ok(h) ? r32(h + 20u) : 0u, ok(h) ? r32(h + 36u) : 0u, ok(h) ? r32(h + 40u) : 0u, ok(h) ? r32(h + 44u) : 0u, ok(h) ? r32(h + 652u) : 0u, uint32_t(uint16_t(cur[i].brv))};
            if (std::memcmp(w, lw[i], sizeof w)) { std::memcpy(lw[i], w, sizeof w); std::fprintf(stderr, "[BRKPROBE] tick %u f%d hdl %08X state %u +20 %08X +36 %u +40 %u +44 %u +652 %u brv %u hp %u\n", tick, i, w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], cur[i].hp); } }
    }
    e.mask = mask;
    collect_ents(c, e, tick); c.tick_no++; g_epoch++;
    // ---- events from the change against the previous tick ----
    if (c.last_tick == 0xFFFFFFFFu) push_ev(e, E_START, 0xFF, 0xFF, 0, tick);
    if (!g_unplayed_done && !g_bq.empty()) {   // the first drain of this battle (the first published tick, or the tick after the first line began): lines that were LOADED but never played (retail's 1v1 intro plays only the enemy's; the recording player's own line is loaded and silent) are
        // published too, flagged "not played in game" (BANTER b bit 7), placed back to back just before the earliest played line (the viewer lays them out in the intro, unplayed lines first)
        g_unplayed_done = true; int32_t first = g_bq[0].tick; for (const BanterQ& q : g_bq) if (q.kind == 0) first = std::min(first, q.tick);
        std::vector<BanterQ> add;
        for (unsigned i = 0; i < 16; i++) {
            const LineObj& l = g_lobj[i]; if (!l.obj || l.played || !l.named || !l.actor || l.tick > 6) continue;
            int fid = -1; for (int j = 0; j < c.nf; j++) if (c.fi[j].actor == l.actor) fid = j;
            if (fid < 0) continue;
            bool dup = false; for (const BanterQ& q : g_bq) if (q.n == l.name.size() && !std::memcmp(q.name, l.name.data(), q.n)) dup = true; if (dup) continue;
            BanterQ q{}; q.actor = l.actor; q.kind = 0; q.unplayed = true; { const int cc = dissidia_fighter_char_id(l.actor); q.ch = uint8_t(cc > 0 && cc < 64 ? cc : 0); }
            q.n = uint8_t(std::min<size_t>(27, l.name.size())); std::memcpy(q.name, l.name.data(), q.n); q.text = l.text; q.has_anim = l.snapped; q.ascript = l.sscript; q.amotion = l.smotion; q.amt = l.smt;
            add.push_back(q);
        }
        int32_t at = first;
        for (size_t k = add.size(); k-- > 0;) { BanterQ& q = add[k]; const float est = std::min(6.f, std::max(2.f, 1.f + float(q.text.size()) / 15.f)); at -= int32_t(est * 30.f) + 15; q.tick = at; }   // (the viewer's own length estimate + a 0.5 s gap)
        for (const BanterQ& q : add) if (g_bq.size() < 24) g_bq.push_back(q);
        std::stable_sort(g_bq.begin(), g_bq.end(), [](const BanterQ& x, const BanterQ& y) { return x.tick < y.tick; });
    }
    {   // banter lines the game started since the last tick (and the ones of the intro, before the match was published): BANTER (line file stem) + BANTER_TEXT (caption chunks), value = ticks since the line started
        int lines = 0;
        while (!g_bq.empty() && lines < 4) {
            BanterQ& q = g_bq.front(); const size_t nch = std::min<size_t>(4, (q.text.size() + 31) / 32);
            if (e.nev + 2 + nch > MAXEV) break;
            int fid = 0xFF; for (int j = 0; j < c.nf; j++) if (q.actor && c.fi[j].actor == q.actor) fid = j;
            const int32_t ago = q.tick > int32_t(tick) ? 0 : int32_t(tick) - q.tick;
            /* b = kind | the speaker's character id << 1 | bit 7 "not played in the game" (the viewer's name plate when the header's character for that slot differs: a rebuilt tag-in body) */
            push_ev(e, E_BANTER, fid, (q.kind & 1) | (q.ch << 1) | (q.unplayed ? 128 : 0), ago, tick); e.ev[e.nev - 1].nx = q.n; std::memcpy(e.ev[e.nev - 1].name, q.name, q.n);
            for (size_t k = 0; k < nch; k++) {
                const std::string part = q.text.substr(k * 32, 32);
                push_ev(e, E_BANTER_TEXT, fid, int(k), ago, tick); e.ev[e.nev - 1].nx = uint8_t(part.size()); std::memcpy(e.ev[e.nev - 1].name, part.data(), part.size());
            }
            if (q.has_anim) { char ab[32]; const int an = std::snprintf(ab, sizeof ab, "%u,%u,%u", q.ascript, q.amotion, q.amt); push_ev(e, E_BANTER_ANIM, fid, 0, ago, tick); e.ev[e.nev - 1].nx = uint8_t(an); std::memcpy(e.ev[e.nev - 1].name, ab, size_t(an)); }
            if (log_on() || banter_test()) std::fprintf(stderr, "[SPECSITE] banter tick %u (%d ticks ago) f%d kind %u%s char %u %s '%s' anim %s%u/%u\n", tick, ago, fid, q.kind, q.unplayed ? " UNPLAYED" : "", q.ch, std::string(q.name, q.n).c_str(), q.text.c_str(), q.has_anim ? "" : "none ", q.ascript, q.amotion);
            g_bq.erase(g_bq.begin()); lines++;
        }
    }
    if (c.have_prev) {
        int hp_att[MAXF]; bool atk_cost[MAXF]; for (int i = 0; i < MAXF; i++) { hp_att[i] = -1; atk_cost[i] = false; }
        for (int i = 0; i < c.nf; i++) {   // an HP attack: the attacker's bravery falls to 0 in the tick the victim's HP drops
            if (!(mask >> i & 1) || !(c.prev_mask >> i & 1) || !(cur[i].brv <= 0 && c.prev[i].brv > 0)) continue;
            for (int j = 0; j < c.nf; j++) if (j != i && c.fi[j].team != c.fi[i].team && (mask >> j & 1) && (c.prev_mask >> j & 1) && cur[j].hp < c.prev[j].hp && hp_att[j] < 0) { hp_att[j] = i; atk_cost[i] = true; break; }
        }
        for (int i = 0; i < c.nf; i++) {
            if (!(mask >> i & 1) || !(c.prev_mask >> i & 1)) continue;
            const FSnap& o = c.prev[i]; const FSnap& s = cur[i];
            if (s.hp < o.hp) {   // an HP attack's damage can land in two stages (the follow-up, 25% of the first, ~8 ticks later at the blow-away -> hit-react change, no BRV change to attribute it): same attacker as the first stage
                const int cont = c.hp_hit_att[i] != 0xFF && tick - c.hp_hit_tick[i] <= 20 && c.hp_hit_att[i] < c.nf && (mask >> c.hp_hit_att[i] & 1) && c.fi[c.hp_hit_att[i]].team != c.fi[i].team ? int(c.hp_hit_att[i]) : -1;
                const int att = hp_att[i] >= 0 ? hp_att[i] : cont >= 0 ? cont : guess_attacker(c, cur, i); push_ev(e, E_HP_HIT, i, att < 0 ? 0xFF : att, int32_t(o.hp - s.hp), tick); c.hp_hit_tick[i] = tick; c.hp_hit_att[i] = att < 0 ? 0xFF : uint8_t(att); if (att >= 0) { c.hp_win[att] = std::max(c.hp_win[att], tick + 60); c.hp_dealt[att] += o.hp - s.hp; c.last_att[i] = uint8_t(att); } }
            if (s.brv + 5 <= o.brv && !atk_cost[i]) {   // (drifts of a few points are not hits)   // (an HP attack resets the ATTACKER's bravery: that is not a hit on it)
                int att = -1; for (int k = 0; k < c.nf && att < 0; k++) if (k != i && (mask >> k & 1) && (c.prev_mask >> k & 1) && c.fi[k].team != c.fi[i].team && cur[k].brv > c.prev[k].brv) att = k;
                if (att < 0) att = guess_attacker(c, cur, i);
                const int32_t stolen = att >= 0 && cur[att].brv > c.prev[att].brv ? int32_t(cur[att].brv - c.prev[att].brv) : int32_t(o.brv - s.brv);
                // fallback only (no damage handler found): a BRV hit by a foe takes the victim from > 0 to 0 and it is not spending its BRV on its own HP attack. The attacker may gain nothing (no stage BRV left).
                if (!hdl_ok[i] && o.brv > 0 && s.brv <= 0 && att >= 0 && tick >= c.hp_win[i]) { push_ev(e, E_BRV_BREAK, i, uint8_t(att), stolen, tick); c.broken[i] = true; }
                c.brv_acc[i] += uint32_t(o.brv - s.brv); c.brv_last[i] = tick; c.brv_att[i] = att < 0 ? 0xFF : uint8_t(att);
                if (att >= 0) { c.brv_dealt[att] += uint32_t(o.brv - s.brv); c.last_att[i] = uint8_t(att); }
            }
            if (rise[i]) { const int att = c.last_att[i] != 0xFF && tick - c.brv_last[i] <= 60 ? c.last_att[i] : guess_attacker(c, cur, i); push_ev(e, E_BRV_BREAK, i, att < 0 ? 0xFF : uint8_t(att), int32_t(std::max(0, o.brv - s.brv)), tick); }
            if ((s.flags & F_KO) && !(o.flags & F_KO)) { int alive = 0; for (int j = 0; j < c.nf; j++) if (j != i && c.fi[j].team == c.fi[i].team && (mask >> j & 1) && !(cur[j].flags & F_KO)) alive++; push_ev(e, E_KO, i, c.last_att[i], alive, tick); c.kos[c.last_att[i] < MAXF ? c.last_att[i] : i]++; }
            if ((s.flags & F_EX) && !(o.flags & F_EX)) push_ev(e, E_EX_START, i, 0xFF, 0, tick);
            if (!(s.flags & F_EX) && (o.flags & F_EX)) push_ev(e, E_EX_END, i, 0xFF, (s.ex < 4) ? 1 : 0, tick);
            if ((s.flags & F_SUMMON) && !(o.flags & F_SUMMON)) push_ev(e, E_SUMMON, i, 0xFF, -1, tick);
            if ((s.flags & F_ASSIST) && !(o.flags & F_ASSIST)) push_ev(e, E_ASSIST, i, 0xFF, 0, tick);
            if ((s.flags & F_OUT) != (o.flags & F_OUT)) { if (s.flags & F_OUT) push_ev(e, E_TAG_OUT, i, 0xFF, (o.flags & F_KO) ? 1 : 0, tick); else if (s.hp > 0) { push_ev(e, E_TAG_IN, i, 0xFF, tag_in_value(c, i), tick); c.sw_pend[i] = false; c.joined &= uint16_t(~(1u << i)); } }   // (hp 0: a parked fallen body stood up for a moment, not a tag-in)
            else if (c.sw_pend[i] && !(s.flags & F_OUT) && s.hp > 0) { push_ev(e, E_TAG_IN, i, 0xFF, tag_in_value(c, i), tick); c.sw_pend[i] = false; }   // the body changed while it stood on the field (no park flip): still announce who is there now
            if (c.fi[i].hp_max && s.hp * 4 <= c.fi[i].hp_max && o.hp * 4 > c.fi[i].hp_max && s.hp > 0) push_ev(e, E_LOW_HP, i, 0xFF, 0, tick);
            if (s.target != o.target && s.target != 0xFF) push_ev(e, E_LOCK, i, s.target, 0, tick);
            {   // CHASE: a foe's blow-away script alone is NOT a chase (700/701 alternate within one blow, partners and
                // stage hits blow fighters away too). A candidate starts when a victim enters a blow-away script
                // (700/701/750/751) with no blow-away in the last 60 ticks and a foe attacker; E_CHASE is emitted only
                // when the attacker then dashes: >= 2 ticks of horizontal speed >= 2.5 within 45 ticks, closing on the
                // victim, from <= 30 units.
                const auto bw = blown_script;
                if ((!g_chase_real || g_chase_compare) && bw(s.script) && !bw(o.script) && tick >= c.chp_cool[i] && c.chp[i].att < 0) {
                    const int att = c.last_att[i] != 0xFF ? c.last_att[i] : guess_attacker(c, cur, i);
                    if (att >= 0 && att < c.nf && (mask >> att & 1) && c.fi[att].team != c.fi[i].team && !(cur[att].flags & (F_OUT | F_KO)))
                        c.chp[i] = Cur::ChaseP{att, tick, std::hypot(cur[att].x - s.x, cur[att].z - s.z), 0};
                }
                if ((!g_chase_real || g_chase_compare) && bw(s.script)) c.chp_cool[i] = tick + 60;
            }
        }
        for (int i = 0; i < c.nf; i++) if ((c.joined >> i & 1) && (mask >> i & 1) && cur[i].hp > 0 && !(cur[i].flags & F_OUT)) { push_ev(e, E_TAG_IN, i, 0xFF, tag_in_value(c, i), tick); c.joined &= uint16_t(~(1u << i)); }
        const auto start_chase = [&](int a, int v, uint32_t ctl) {   // ONE start per chase: a start for the same attacker's chase of this victim that is still running only keeps it alive
            Cur::ChaseA& ch = c.cha[v];
            if (ch.att == a) { ch.last = tick; if (ctl) ch.ctl = ctl; return; }
            if (ch.att >= 0) push_ev(e, E_CHASE_END, uint8_t(ch.att), uint8_t(v), 3, tick);
            push_ev(e, E_CHASE, uint8_t(a), uint8_t(v), 0, tick); ch.att = a; ch.last = tick; ch.ctl = ctl;
        };
        for (int i = 0; i < c.nf; i++) {   // confirm / expire the chase candidates
            Cur::ChaseP& cp = c.chp[i]; if (cp.att < 0) continue;
            const int a = cp.att;
            if (tick - cp.t0 > 45 || !(mask >> a & 1) || !(c.prev_mask >> a & 1) || (cur[a].flags & (F_OUT | F_KO)) || (cur[i].flags & F_KO)) { cp.att = -1; continue; }
            const float sp = std::hypot(cur[a].x - c.prev[a].x, cur[a].z - c.prev[a].z), d = std::hypot(cur[a].x - cur[i].x, cur[a].z - cur[i].z);
            if (sp >= 2.5f && sp < 60.f) cp.fast++;
            if (cp.fast >= 2 && cp.d0 <= 30.f && (d < cp.d0 - 0.5f || d < 4.f)) { if (g_chase_real) std::fprintf(stderr, "[SPECSITE] chase compare: heuristic would start %d -> %d at tick %u\n", a, i, tick); else start_chase(a, i, 0); cp.att = -1; }
        }
        for (int k = 0, nq = g_nchreq.load(); k < nq; k++) {   // the game's own chase starts since the last tick (FUN_08AB6348)
            int a = -1, v = -1; for (int j = 0; j < c.nf; j++) { if (c.fi[j].actor == g_chreq[k].att) a = j; if (c.fi[j].actor == g_chreq[k].opp) v = j; }
            if (a >= 0 && v >= 0 && a != v && (mask >> a & 1) && (mask >> v & 1)) {
                for (int j = 0; j < c.nf; j++) if (c.cha[j].att >= 0 && c.cha[j].ctl == g_chreq[k].ctl && j != v) { push_ev(e, E_CHASE_END, uint8_t(c.cha[j].att), uint8_t(j), 3, tick); c.cha[j].att = -1; }   // the controller moved on to a new pair
                start_chase(a, v, g_chreq[k].ctl);
            }
        }
        g_nchreq.store(0);
        for (int i = 0; i < c.nf; i++) {   // running chases: alive while the attacker keeps dashing at the victim or the victim is still blown away; CHASE_END (v: 0 it petered out, 1 victim KO, 2 attacker KO / out, 3 another attacker took over)
            Cur::ChaseA& ch = c.cha[i]; if (ch.att < 0) continue;
            const int a = ch.att; int why = -1;
            if (cur[i].flags & F_KO) why = 1; else if (!(mask >> a & 1) || (cur[a].flags & (F_OUT | F_KO)) || (cur[i].flags & F_OUT)) why = 2;
            else if (ch.ctl) { if (ok(ch.ctl) && r32(ch.ctl) == 0) why = 0; }   // the game's chase is over (controller state 0)
            else {
                if (blown_script(cur[i].script)) ch.last = tick;
                else if (c.prev_mask >> a & 1) { const float sp = std::hypot(cur[a].x - c.prev[a].x, cur[a].z - c.prev[a].z); if (sp >= 2.5f && sp < 60.f) ch.last = tick; }
                if (tick - ch.last > 45) why = 0;   // 1.5 s without a dash or a blow-away
            }
            if (why >= 0) { push_ev(e, E_CHASE_END, uint8_t(a), uint8_t(i), why, tick); ch.att = -1; }
        }
        for (int i = 0; i < c.nf; i++) if ((mask >> i & 1) && c.fi[i].actor && e.nev < MAXEV) {   // the attack the fighter is performing (BRV_MOVE): its plya action -> comb command -> ablt record -> name
            const uint32_t a = c.fi[i].actor, r2 = r32(a + 0x1020u), rec = ok(r2) ? r2 : r32(a + 0x101Cu); const int act = ok(rec) ? int(r16(rec)) : -1;
            if (act == c.mv_act[i]) continue;
            c.mv_act[i] = act; MoveInfo m;
            if (act >= 0 && move_of(a, c.fi[i].ch, act, m)) {
                if (m.cmd != c.mv_cmd[i] || m.step == 0) {
                    c.mv_cmd[i] = m.cmd;
                    if (!m.name.empty()) { push_ev(e, E_MOVE, i, 0xFF, int32_t(uint32_t(m.ability) | uint32_t(m.type & 0xFF) << 16), tick); e.ev[e.nev - 1].nx = uint8_t(m.name.size()); std::memcpy(e.ev[e.nev - 1].name, m.name.data(), m.name.size());
                        if (move_log()) std::fprintf(stderr, "[SPECMOVE] tick %u f%d ch %d action %d cmd %03X step %d ability %04X type %d '%s'\n", tick, i, c.fi[i].ch, act, m.cmd, m.step, m.ability, m.type, m.name.c_str()); }
                }
            } else c.mv_cmd[i] = -1;
        }
        for (int k = 0, nb = g_nban.load(); k < nb; k++) {   // move-name banners the game started since the last tick
            int fid = -1; for (int j = 0; j < c.nf; j++) if (c.fi[j].actor == g_banners[k].actor) fid = j;
            if (fid >= 0) c.hp_win[fid] = std::max(c.hp_win[fid], tick + 90);
            if (fid >= 0 && e.nev < MAXEV) { push_ev(e, E_HP_MOVE, fid, 0xFF, 0, tick); e.ev[e.nev - 1].nx = g_banners[k].n; std::memcpy(e.ev[e.nev - 1].name, g_banners[k].name, g_banners[k].n); }
        }
        g_nban.store(0);
        {   // audio requests since the last tick (dedupe, rate limit)
            static struct { uint8_t kind; uint32_t cue; int fid; uint32_t tick; } seen[24]; static int sn = 0;
            if (c.last_tick == 0xFFFFFFFFu) { sn = 0; for (auto& q : seen) q.tick = 0; }
            int nse = 0, nvo = 0; bool bgm_dirty = false; const int ns = g_nsnd.load();
            for (int k = 0; k < ns; k++) {
                const SndReq& r = g_snds[k]; int fid = 0xFF;
                if (r.actor) for (int j = 0; j < c.nf; j++) if (c.fi[j].actor == r.actor) fid = j;
                if (r.kind <= 2) {
                    bool dup = false; for (auto& q : seen) if (q.tick && q.kind == r.kind && q.cue == r.cue && q.fid == fid && tick - q.tick <= 2) dup = true;
                    if (dup || (r.kind == 1 && nse >= 8) || (r.kind == 2 && nvo >= 4) || e.nev >= MAXEV) continue;
                    seen[sn++ % 24] = {r.kind, r.cue, fid, tick}; (r.kind == 1 ? nse : nvo)++;
                    push_ev(e, r.kind == 1 ? E_SE : E_VOICE, fid, 0xFF, int32_t(r.cue), tick);
                } else bgm_dirty = true;   // a start / stop: one state event below
            }
            // music state: at the match start, whenever the track changed or stopped, and every 5 s as a beacon (a viewer who joins later or seeks learns the track and how far in it is)
            static uint32_t bgm_last = 0;
            if (c.last_tick == 0xFFFFFFFFu) bgm_last = 0;
            const int bid = g_bgm_id.load();
            if ((bgm_dirty || c.last_tick == 0xFFFFFFFFu || (bid >= 0 && tick - bgm_last >= 150)) && e.nev < MAXEV && (bid >= 0 || bgm_dirty)) {
                const uint32_t el = bid >= 0 ? uint32_t(std::max<int64_t>(0, game_ms() - g_bgm_ms.load()) / 1000) : 0;   // seconds played so far (value = id | seconds << 10)
                push_ev(e, E_BGM, 0xFF, bid >= 0 ? 1 : 0, int32_t(bid >= 0 ? (uint32_t(bid) | (std::min<uint32_t>(el, 200000u) << 10)) : 0u), tick); bgm_last = tick;
            }
            g_nsnd.store(0);
        }
        {   // which parts of the stage are there (docs/battle-engine/stage-objects.md): the game's own flag per stage point, at the match start, on every change (a break, a regrown crystal, an Omega stage's switch) and every 5 s
            static uint8_t was[192]; static uint32_t was_n = 0, last = 0;
            if (c.last_tick == 0xFFFFFFFFu) was_n = 0;
            const uint32_t man = 0x08B632A0u, n = r8(0x08B63290u) && r8(man + 0x34) ? r32(man + 0x38) : 0, at = n ? r32(man + 0x3C) : 0;
            if (n && n <= sizeof was && ok(at) && ok(at + n * 4 - 1) && e.nev < MAXEV) {
                uint8_t now[192]; for (uint32_t i = 0; i < n; i++) now[i] = r32(at + i * 4) != 0;
                if (n != was_n || tick - last >= 150 || std::memcmp(now, was, n)) {
                    push_ev(e, E_STAGE_STATE, 0xFF, 0, int32_t(n), tick);
                    EvRec& r = e.ev[e.nev - 1]; r.nx = uint8_t((n + 5) / 6);   // 6 points per character, '0' + bits, point 0 in the lowest bit
                    for (uint32_t k = 0; k < r.nx; k++) { uint8_t v = 0; for (uint32_t j = 0; j < 6 && k * 6 + j < n; j++) v |= uint8_t(now[k * 6 + j] << j); r.name[k] = char('0' + v); }
                    std::memcpy(was, now, n); was_n = n; last = tick;
                }
            }
        }
        for (int i = 0; i < c.nf; i++) if (c.brv_acc[i] && tick - c.brv_last[i] >= 3) { push_ev(e, E_BRV_HIT, i, c.brv_att[i], int32_t(c.brv_acc[i]), tick); c.brv_acc[i] = 0; }
        if (exb_run != c.exb_prev) {
            int ia = 0xFF, ib = 0xFF; for (int j = 0; j < c.nf; j++) { if (c.fi[j].actor == exb_a) ia = j; if (c.fi[j].actor == exb_b) ib = j; }
            if (exb_run) { c.exb_a = uint8_t(ia); c.exb_b = uint8_t(ib); push_ev(e, E_EXB_START, ia, ib, 0, tick); } else push_ev(e, E_EXB_END, c.exb_a, c.exb_b, 1, tick);
            c.exb_prev = exb_run;
        }
    }
    std::memcpy(c.prev, cur, sizeof(FSnap) * size_t(c.nf)); c.prev_mask = mask; c.have_prev = true; c.last_tick = tick; if (tick > c.max_tick) c.max_tick = tick;
    // decided? (one team wiped): the match ends a few seconds later
    { bool alive[MAXF] = {}, any[MAXF] = {}; for (int i = 0; i < c.nf; i++) { any[c.fi[i].team % MAXF] = true; if ((mask >> i & 1) && !(cur[i].flags & F_KO)) alive[c.fi[i].team % MAXF] = true; }
      int nl = 0, nt = 0; for (int t = 0; t < MAXF; t++) { if (any[t]) { nt++; if (alive[t]) nl++; } } // (tag team battles decide by the tag logic's own state, dissidia_tagteam_decided(), read in dissidia_spectate_frame: only the first c.nf0 fighters are streamed, so the streamed ones all being KO
      // looked like a wiped side while a later called-in extra still stood: match 31 was ended at the first KO (165.8 s
      // of ~370 s).
      static const bool tt_old = ENV_HOT("PSPRECOMP_SPECTATE_TTEND_OLD") != nullptr;
      if (!tt_old && dissidia_tagteam_battle_gen() != 0) {}
      else if (nt >= 2 && nl <= 1) c.decided_frames++; else c.decided_frames = 0; }
    // the ring entry becomes visible to the sender
    if (e.nev) for (int k = 0; k < e.nev; k++) if (log_on() && e.ev[k].type != E_LOCK) std::fprintf(stderr, "[SPECSITE] event %d tick %u a=%d b=%d v=%d\n", e.ev[k].type, tick, e.ev[k].a, e.ev[k].b, e.ev[k].value);
    g_head.store(head + 1, std::memory_order_release);
    g_cur_tick.store(tick);
}

void end_match(Cur& c, int end_kind) {
    if (!c.active) return;
    g_done_battle = g_battles_seen;
    // final entry: MATCH_END event with the last known state
    FSnap cur[MAXF]; std::memcpy(cur, c.prev, sizeof cur);
    static const bool old_end = ENV_HOT("PSPRECOMP_SPECTATE_ENDTICK_OLD") != nullptr;
    const uint32_t tick = c.last_tick == 0xFFFFFFFFu ? 0 : (old_end ? c.last_tick : std::max(c.last_tick, c.max_tick));
    post_result(c, tick, cur, tick < 300 ? 5 : end_kind);
    const uint32_t head = g_head.load(std::memory_order_relaxed);
    if (head - g_tail.load(std::memory_order_acquire) < RING) { TickEntry& e = g_ring[head % RING]; e.tick = tick + 1; e.gen = c.gen; e.nev = 0; e.paused = 0; e.emask = 0; e.mask = c.prev_mask; std::memcpy(e.f, cur, sizeof e.f);
        push_ev(e, E_END, c.winner < 0 ? 0xFF : c.winner, 0xFF, end_kind, tick + 1); g_head.store(head + 1, std::memory_order_release); }
    c.active = false; g_live.store(false);
}

// ================= the sender thread =================
struct Net {
    int sock = -1; sockaddr_storage addr{}; socklen_t alen = 0; std::string addr_for;
    uint64_t pub_id = 0; uint8_t token[16]; uint32_t seq = 0;
    bool welcomed = false; int64_t last_hello = 0, last_ack = 0, last_hb = 0, last_header = 0, last_ticks_sent = 0; int hello_tries = 0; int64_t backoff_until = 0; bool have_id = false; uint32_t key_gen = 0, blocked_gen = 0;
    uint16_t K_max = 4; uint8_t decimate = 1; uint32_t budget_bps = 0; uint8_t bflags = 0, quality = 100; double rtt_ms = 0; int64_t sent_at[256] = {}; uint32_t sent_seq[256] = {}; bool active = false, have_header = false, result_ok = false, want_key = false; uint16_t acked_ev = 0; bool ev_acked_any = false;
};
bool load_identity(Net& n) {   // the key file (psp_spectate_cfg.h), written by the HTTPS registration; false until this install is registered
    const psp_spectate_cfg::Key k = psp_spectate_cfg::key();
    if (!k.have || !k.registered) return false;
    n.pub_id = k.id; std::memcpy(n.token, k.token, 16); return true;
}
bool resolve(Net& n, const std::string& server) {
    if (n.sock >= 0 && n.addr_for == server) return true;
    if (n.sock >= 0) {
#if defined(_WIN32)
        closesocket(n.sock);
#else
        close(n.sock);
#endif
        n.sock = -1;
    }
    std::string host = server, port = "27610"; const size_t c = server.rfind(':'); if (c != std::string::npos && server.find(':') == c) { host = server.substr(0, c); port = server.substr(c + 1); }
    addrinfo hints{}, *res = nullptr; hints.ai_socktype = SOCK_DGRAM; hints.ai_family = AF_UNSPEC;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) return false;
    std::memcpy(&n.addr, res->ai_addr, res->ai_addrlen); n.alen = socklen_t(res->ai_addrlen);
    n.sock = int(socket(res->ai_family, SOCK_DGRAM, 0)); freeaddrinfo(res);
    if (n.sock < 0) return false;
#if defined(_WIN32)
    u_long nb = 1; ioctlsocket(n.sock, FIONBIO, &nb);
#else
    fcntl(n.sock, F_SETFL, fcntl(n.sock, F_GETFL, 0) | O_NONBLOCK);
#endif
    n.addr_for = server; n.welcomed = false; n.hello_tries = 0; n.last_ack = 0;
    return true;
}
Buf datagram(Net& n, uint8_t type, uint64_t match_id, const Buf& payload, bool retrans, size_t pad_to, uint32_t dec) {   // without its tag
    Buf d; d.insert(d.end(), {'D', 'S', 'P', 'C'}); p8(d, 2); p8(d, type); p16(d, (retrans ? 1 : 0) | (((dec - 1) & 15) << 4));   /* flags bits 4..7: decimate - 1 (v1.1 addendum) */ p64(d, n.pub_id); p64(d, match_id); p32(d, n.seq++);
    Buf pl = payload; while (pl.size() + 38 < pad_to) pl.push_back(0);
    p16(d, uint32_t(pl.size())); d.insert(d.end(), pl.begin(), pl.end());
    return d;
}
void send_msg(Net& n, uint8_t type, uint64_t match_id, const Buf& payload, bool retrans = false, size_t pad_to = 0, uint32_t dec = 1) {
    n.sent_at[n.seq & 255] = now_ms(); n.sent_seq[n.seq & 255] = n.seq;   // (the ACK echoes a seq: round trip time)
    Buf d = datagram(n, type, match_id, payload, retrans, pad_to, dec);
    uint8_t mac[32]; hmac256(n.token, 16, d.data(), d.size(), mac); d.insert(d.end(), mac, mac + 8);
    sendto(n.sock, reinterpret_cast<const char*>(d.data()), int(d.size()), 0, reinterpret_cast<sockaddr*>(&n.addr), n.alen);
}

struct Stats { uint64_t bytes = 0, dgrams = 0, ticks = 0, full_ticks = 0; int64_t t0 = 0, last_log = 0; } g_stats;
struct PendEv { uint16_t seq; EvRec e; int sent = 0; };

// one tick record (4.1 full / 4.2 delta)
void enc_full(Buf& b, const TickEntry& t, int nf) {
    pvar(b, t.mask);
    for (int i = 0; i < nf; i++) if (t.mask >> i & 1) { const FSnap& f = t.f[i]; p16(b, uint16_t(q16(f.x))); p16(b, uint16_t(q16(f.y))); p16(b, uint16_t(q16(f.z))); p8(b, f.yaw); p16(b, f.script); p16(b, f.motion); p16(b, f.mtime); pvar(b, f.hp); pzz(b, f.brv); p8(b, f.ex); p8(b, f.assist); p16(b, f.flags); p8(b, f.target); }
}
void enc_delta(Buf& b, const TickEntry& prev, const TickEntry& t, int nf) {
    // a fighter appearing / disappearing between ticks of one datagram is rare; it forces the datagram to be split (handled by the caller: masks must match)
    uint32_t changed = 0; Buf body;
    for (int i = 0; i < nf; i++) if (t.mask >> i & 1) {
        const FSnap& o = prev.f[i]; const FSnap& s = t.f[i]; uint8_t fm = 0; Buf f;
        const int dx = q16(s.x) - q16(o.x), dy = q16(s.y) - q16(o.y), dz = q16(s.z) - q16(o.z);
        if (dx || dy || dz) { fm |= 1; pzz(f, dx); pzz(f, dy); pzz(f, dz); }
        const int dyaw = int8_t(uint8_t(s.yaw - o.yaw)); if (dyaw) { fm |= 2; pzz(f, dyaw); }
        const bool sm = s.script != o.script || s.motion != o.motion; if (sm) { fm |= 4; p16(f, s.script); p16(f, s.motion); }
        const int expect = (!sm) ? (o.mtime + 8) : -1; if (sm || s.mtime != expect) { fm |= 8; p16(f, s.mtime); }
        if (s.hp != o.hp) { fm |= 16; pzz(f, int64_t(s.hp) - int64_t(o.hp)); }
        if (s.brv != o.brv) { fm |= 32; pzz(f, int(s.brv) - int(o.brv)); }
        if (s.ex != o.ex || s.assist != o.assist) { fm |= 64; p8(f, s.ex); p8(f, s.assist); }
        if (s.flags != o.flags || s.target != o.target) { fm |= 128; p16(f, s.flags); p8(f, s.target); }
        // in the changed set when ANYTHING differs, including a plain +8 motion time step (fmask 0): the server carries unchanged fighters over as they were
        if (fm || s.mtime != o.mtime) { changed |= 1u << i; p8(body, fm); body.insert(body.end(), f.begin(), f.end()); }
    }
    pvar(b, changed); b.insert(b.end(), body.begin(), body.end());
}
// ENTITIES (0x07): the objects of a batch of ticks, same first tick / count as the TICKS datagram it follows. First tick full, the others deltas (protocol doc 4.4).
void enc_ent_full(Buf& b, const EntSnap& e) { p8(b, e.owner); p8(b, e.kind); p16(b, e.type); p8(b, e.gen); p16(b, uint16_t(q16(e.x))); p16(b, uint16_t(q16(e.y))); p16(b, uint16_t(q16(e.z))); p8(b, e.yaw); p8(b, uint8_t(e.pitch)); p8(b, e.state); p8(b, e.life); p8(b, e.scale); }
void enc_ents(Buf& b, const TickEntry* t, size_t count) {
    pvar(b, t[0].emask); for (int k = 0; k < MAXENT; k++) if (t[0].emask >> k & 1) enc_ent_full(b, t[0].en[k]);
    for (size_t i = 1; i < count; i++) {
        const TickEntry& pr = t[i - 1]; const TickEntry& c = t[i]; uint32_t changed = 0; Buf body;
        for (int k = 0; k < MAXENT; k++) if (c.emask >> k & 1) {
            const EntSnap& o = pr.en[k]; const EntSnap& s = c.en[k]; const bool had = pr.emask >> k & 1; uint8_t fm = 0; Buf f;
            if (!had || o.gen != s.gen || o.kind != s.kind || o.type != s.type || o.owner != s.owner) { fm = 1; enc_ent_full(f, s); }
            else {
                const int dx = q16(s.x) - q16(o.x), dy = q16(s.y) - q16(o.y), dz = q16(s.z) - q16(o.z); if (dx || dy || dz) { fm |= 2; pzz(f, dx); pzz(f, dy); pzz(f, dz); }
                const int dyaw = int8_t(uint8_t(s.yaw - o.yaw)), dp = int(s.pitch) - int(o.pitch); if (dyaw || dp) { fm |= 4; pzz(f, dyaw); pzz(f, dp); }
                if (s.state != o.state || s.life != o.life || s.scale != o.scale) { fm |= 8; p8(f, s.state); p8(f, s.life); p8(f, s.scale); }
            }
            if (fm || !had) { changed |= 1u << k; p8(body, fm); body.insert(body.end(), f.begin(), f.end()); }
        }
        pvar(b, c.emask); pvar(b, changed); b.insert(b.end(), body.begin(), body.end());
    }
}

void enc_event(Buf& b, const PendEv& p) { p16(b, p.seq); pvar(b, p.e.tick); p8(b, p.e.type); p8(b, p.e.a); p8(b, p.e.b); pzz(b, p.e.value); p8(b, p.e.nx); b.insert(b.end(), p.e.name, p.e.name + p.e.nx); }

// ================= the recording file (PSPRECOMP_SPECTATE_RECORD) =================
// "DSPCREC1", then {u32 length, datagram with a zero tag} ...: HEADER per revision, one TICKS (one full tick, its events) and one ENTITIES per tick, RESULT. Written
// on the game thread, so no tick is lost at any speed.
struct Recorder { FILE* f = nullptr; Net n; uint32_t rev = 0; uint16_t ev = 1; bool ents = false; bool failed = false; uint32_t ticks = 0; } g_rec;
void rec_put(uint8_t type, uint64_t mid, const Buf& payload) {
    Buf d = datagram(g_rec.n, type, mid, payload, false, 0, 1); d.insert(d.end(), 8, 0);
    Buf l; p32(l, uint32_t(d.size()));
    if (std::fwrite(l.data(), 1, 4, g_rec.f) != 4 || std::fwrite(d.data(), 1, d.size(), g_rec.f) != d.size()) g_rec.failed = true;
}
void rec_drain() {
    if (g_rec_done || g_gen.load() == 0) return;
    if (!g_rec.f && !g_rec.failed) {
        g_rec.f = std::fopen(rec_path(), "wb");
        if (!g_rec.f || std::fwrite("DSPCREC1", 1, 8, g_rec.f) != 8) { g_rec.failed = true; std::fprintf(stderr, "[SPECSITE] FAILED: cannot write the recording %s\n", rec_path()); }
    }
    if (!g_rec.f) return;
    std::lock_guard<std::mutex> l(g_mu); const MatchMsg& m = g_match;
    if (m.header_rev != g_rec.rev) { rec_put(0x02, m.match_id, m.header); g_rec.rev = m.header_rev; }
    for (uint32_t tl = g_tail.load(); tl != g_head.load(); g_tail.store(++tl)) {
        const TickEntry& e = g_ring[tl % RING]; if (e.gen != m.gen) continue;
        Buf p; p32(p, e.tick); p8(p, 1); p8(p, 1); p16(p, e.nev ? g_rec.ev : 0); p8(p, e.nev); enc_full(p, e, MAXF);
        for (int k = 0; k < e.nev; k++) enc_event(p, PendEv{g_rec.ev++, e.ev[k]});
        rec_put(0x03, m.match_id, p); g_rec.ticks++;
        if (e.emask || g_rec.ents) { Buf q; p32(q, e.tick); p8(q, 1); enc_ents(q, &e, 1); rec_put(0x07, m.match_id, q); g_rec.ents = e.emask != 0; }
    }
    if (m.ended && !m.result.empty()) {
        rec_put(0x05, m.match_id, m.result);
        if (std::fclose(g_rec.f) != 0) g_rec.failed = true;
        g_rec.f = nullptr; g_rec_done = true;
        std::fprintf(stderr, "[SPECSITE] recording %s: %u ticks, %s\n", g_rec.failed ? "FAILED (write error)" : "complete", g_rec.ticks, rec_path());
    }
}

bool seq_le(uint16_t a, uint16_t b) { return int16_t(uint16_t(b - a)) >= 0; }

void sender_main() {
#if defined(__linux__) || defined(__ANDROID__)
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 19);   // lowest priority: never competes with the game
#elif defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#endif
#if defined(_WIN32)
    { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); }
#endif
    Net n;
    std::vector<TickEntry> batch; std::vector<PendEv> pend; uint16_t next_seq = 1; uint32_t cur_gen = 0; uint32_t sent_header_rev = 0; int64_t batch_t0 = 0; bool result_sent_once = false; int64_t result_t0 = 0; bool announced = false; uint32_t bye_gen = 0; int ents_empty_left = 0;
    int64_t ended_at = 0;   // when this thread first saw the end of the match, 0 = it runs
    for (;;) {
        // Silent before the first match and from 30 s after the end of one: the server has closed the match by then and
        // answers nothing more. A RESULT without an answer is repeated for 5 minutes: a server that is just being
        // restarted takes it when it is back. The next match is seen within 200 ms (the ring holds 8 s).
        const bool quiet = cur_gen == 0 || (ended_at && now_ms() - ended_at > (n.result_ok ? 30000 : 300000));
        std::this_thread::sleep_for(std::chrono::milliseconds(quiet ? 200 : 8));
        const int64_t t = now_ms();
        const std::string server = psp_spectate_cfg::server();
        const bool want = psp_spectate_cfg::enabled() && !server.empty();
        // drain the ring regardless (keeps it from filling)
        MatchMsg m; { std::lock_guard<std::mutex> l(g_mu); m = g_match; }
        if (m.gen != cur_gen) { cur_gen = m.gen; if (n.have_id) psp_spectate_cfg::identity_sync_async(); batch.clear(); pend.clear(); sent_header_rev = 0; n.have_header = false; n.result_ok = false; n.ev_acked_any = false; n.active = false; n.last_ticks_sent = 0; result_sent_once = false; announced = false; g_viewers.store(0); ended_at = 0; }
        else if (quiet) continue;
        if (m.ended && !ended_at) ended_at = t;
        const bool over = ended_at && t - ended_at > 30000;
        std::vector<TickEntry> got;
        for (uint32_t tl = g_tail.load(std::memory_order_relaxed); tl != g_head.load(std::memory_order_acquire); tl++) { const TickEntry& e = g_ring[tl % RING]; if (e.gen == cur_gen) got.push_back(e); g_tail.store(tl + 1, std::memory_order_release); }
        if (!want && !server.empty() && n.sock >= 0 && n.have_id && announced && bye_gen != m.gen && m.gen != 0) {   // sharing switched off during a match we told the server about: BYE reason 3 (opt-out)
            Buf bye; p8(bye, 3); send_msg(n, 0x06, m.match_id, bye); bye_gen = m.gen; }
        if (!want || m.gen == 0) { if (n.sock >= 0 && !want) { /* keep the socket; nothing to send */ } continue; }
        if (t < n.backoff_until) continue;
        { const uint32_t kg = psp_spectate_cfg::key_generation();   // identity: registered key file (HTTPS), reloaded after a register / recover
          if (!n.have_id || kg != n.key_gen) {
              if (n.blocked_gen == kg) { psp_spectate_cfg::register_async(true); continue; }   // the server said "register first"
              if (!load_identity(n)) { n.have_id = false; psp_spectate_cfg::register_async(); continue; }
              n.have_id = true; psp_spectate_cfg::identity_sync_async(); n.key_gen = kg; n.welcomed = false; n.hello_tries = 0; n.last_ack = 0; sent_header_rev = 0; n.have_header = false; n.last_hello = 0;
          } }
        if (!resolve(n, server)) { n.backoff_until = t + 30000; continue; }
        // receive
        for (;;) {
            uint8_t rb[1500]; sockaddr_storage from; socklen_t fl = sizeof from; const int r = int(recvfrom(n.sock, reinterpret_cast<char*>(rb), sizeof rb, 0, reinterpret_cast<sockaddr*>(&from), &fl));
            if (r < 38 || std::memcmp(rb, "DSPC", 4) != 0) break;
            const uint8_t type = rb[5]; const uint8_t* pl = rb + 30; const int pn = r - 38;
            if (type == 0x83 && pn >= 1 && (pl[0] == 6 || pl[0] == 1)) {   // the only untagged answers (8 zero tag bytes): 6 = register first, 1 = bad version
                static const uint8_t zero[8] = {}; if (std::memcmp(rb + r - 8, zero, 8) != 0) continue;
                if (pl[0] == 6) { n.blocked_gen = psp_spectate_cfg::key_generation(); psp_spectate_cfg::register_async(true); n.welcomed = false; }
                else n.backoff_until = t + 60000;
                continue;
            }
            uint8_t mac[32]; hmac256(n.token, 16, rb, size_t(r) - 8, mac); if (std::memcmp(mac, rb + r - 8, 8) != 0) continue;
            if (type == 0x81 && pn >= 6) { n.welcomed = true; n.K_max = uint16_t(pl[2] | (pl[3] << 8)); n.decimate = std::max<uint8_t>(1, pl[4]); n.last_ack = t; if (n.K_max < 1 || n.K_max > 4) n.K_max = 4; }
            else if (type == 0x82 && pn >= 13) { n.last_ack = t; n.have_header = pl[0]; n.active = pl[1]; n.want_key = pl[2]; if (pl[3]) n.result_ok = true; n.acked_ev = uint16_t(pl[8] | (pl[9] << 8)); n.ev_acked_any = true; n.K_max = std::max<uint16_t>(1, std::min<uint16_t>(4, uint16_t(pl[10] | (pl[11] << 8)))); n.decimate = std::max<uint8_t>(1, pl[12]);
                if (pn >= 23) { uint32_t bud, echo; std::memcpy(&bud, pl + 13, 4); std::memcpy(&echo, pl + 19, 4); n.budget_bps = bud; n.bflags = pl[17]; n.quality = pl[18];
                    if (n.sent_seq[echo & 255] == echo && n.sent_at[echo & 255]) { const double rtt = double(t - n.sent_at[echo & 255]); n.rtt_ms = n.rtt_ms <= 0 ? rtt : 0.8 * n.rtt_ms + 0.2 * rtt; n.sent_at[echo & 255] = 0; }
                    if (pn >= 24 && (pl[23] & 1)) psp_spectate_cfg::rank_hint_set(); }
                if (pn >= 26) { uint64_t mid = 0; std::memcpy(&mid, rb + 16, 8); if (mid == m.match_id) g_viewers.store(pl[24] | (pl[25] << 8), std::memory_order_relaxed); } }   // rank-change events are waiting on the server (PROTOCOL_V2.md D.6)
            else if (type == 0x83 && pn >= 1) { if (pl[0] != 5 || t >= n.backoff_until) std::fprintf(stderr, "[SPECSITE] server error %d\n", pl[0]); if (pl[0] >= 2 && pl[0] <= 4) n.backoff_until = t + 60000; else if (pl[0] == 5 && !ENV_HOT("PSPRECOMP_SPECSITE_BACKOFF_OLD")) n.backoff_until = t + 5000; }   // (5 = the match is unknown/over: it kept posting every frame after the match ended)
        }
        // events from the new ticks join the pending list
        for (const TickEntry& e : got) for (int k = 0; k < e.nev; k++) { pend.push_back(PendEv{next_seq++, e.ev[k], 0}); }
        if (n.ev_acked_any) pend.erase(std::remove_if(pend.begin(), pend.end(), [&](const PendEv& p) { return seq_le(p.seq, n.acked_ev); }), pend.end());
        if (pend.size() > 200) pend.erase(pend.begin(), pend.begin() + long(pend.size() - 200));
        const bool acking = n.last_ack && t - n.last_ack < 6000;
        if (!acking) pend.erase(std::remove_if(pend.begin(), pend.end(), [](const PendEv& p) { return p.sent >= 3; }), pend.end());   // no ACKs: each event goes out three times only
        const bool active = acking ? n.active : (m.my_rank == 0);
        if (!active) { const uint32_t cutoff = got.empty() ? 0 : got.back().tick; if (!pend.empty() && cutoff > 90) pend.erase(std::remove_if(pend.begin(), pend.end(), [&](const PendEv& p) { return p.e.tick + 90 < cutoff; }), pend.end()); batch.clear(); }
        if (!n.welcomed) { if (t - n.last_hello >= 2000 && n.hello_tries < 5) { n.last_hello = t; n.hello_tries++;
                n.seq = 1;   // a HELLO restarts the server's replay window
                Buf h; p8(h, 2); p8(h, 2); p8(h, 0
#if defined(_WIN32)
                    + 1
#elif defined(__ANDROID__)
                    + 2
#endif
                ); bool d = false; const std::string nm = own_name(&d); p8(h, d ? 1 : 0); pstr(h, psp_release_version(), 32); pstr(h, nm, 24); uint8_t me[6]; own_mac(me); uint8_t mh[8]; mac_hash(me, mh); h.insert(h.end(), mh, mh + 8);
                send_msg(n, 0x01, 0, h, n.hello_tries > 1, 64); }
            else if (n.hello_tries >= 5 && t - n.last_hello >= 60000) n.hello_tries = 0;
            if (!n.welcomed && n.hello_tries >= 1 && !acking) { /* keep collecting events; nothing else until WELCOME (or no server at all: the rank-0 fallback sends anyway below) */ }
        }
        // header (until ACKed; also on a new revision)
        if (!m.header.empty() && !m.ended && (m.header_rev != sent_header_rev || (!n.have_header && t - n.last_header >= 1000) || (active && t - n.last_header >= 2000))) {
            if (m.header_rev != sent_header_rev) n.have_header = false; announced = true; send_msg(n, 0x02, m.match_id, m.header, sent_header_rev == m.header_rev); sent_header_rev = m.header_rev; n.last_header = t;
        }
        // heartbeat
        if (!over && t - n.last_hb >= 1000) { n.last_hb = t; Buf hb; p32(hb, g_cur_tick.load()); p8(hb, m.ended ? 2 : 1); p8(hb, active ? 1 : 0); p16(hb, uint32_t(std::min(65535.0, std::max(0.0, n.rtt_ms + 0.5)))); send_msg(n, 0x04, m.match_id, hb); }
        // ticks
        if (active) {
            for (const TickEntry& e : got) { if (n.decimate > 1 && (e.tick % n.decimate) != 0) continue;   // (events of skipped ticks already joined `pend`) if (!batch.empty() && batch.back().mask != e.mask) { /* mask change: flush first */ }
                batch.push_back(e); if (batch.size() == 1) batch_t0 = t; }
            auto flush = [&](size_t count) {
                if (!count) return; Buf p; p32(p, batch[0].tick); p8(p, uint32_t(count)); p8(p, 1); p16(p, pend.empty() ? 0 : pend.front().seq);
                const size_t ev = std::min<size_t>(pend.size(), 32); p8(p, uint32_t(ev));
                const int nf = 16; enc_full(p, batch[0], nf); for (size_t k = 1; k < count; k++) enc_delta(p, batch[k - 1], batch[k], nf);
                for (size_t k = 0; k < ev; k++) { enc_event(p, pend[k]); pend[k].sent++; }
                send_msg(n, 0x03, m.match_id, p, false, 0, n.decimate); g_stats.bytes += p.size() + 38;
                { bool any = false; for (size_t k = 0; k < count; k++) any |= batch[k].emask != 0;   // objects of these ticks (a few empty batches follow the last object, so the viewer clears)
                  if (any || ents_empty_left > 0) { ents_empty_left = any ? 3 : ents_empty_left - 1; Buf q; p32(q, batch[0].tick); p8(q, uint32_t(count)); enc_ents(q, batch.data(), count); send_msg(n, 0x07, m.match_id, q, false, 0, n.decimate); g_stats.bytes += q.size() + 38; } } g_stats.dgrams++; g_stats.ticks += count; g_stats.full_ticks++; n.last_ticks_sent = t;
                batch.erase(batch.begin(), batch.begin() + long(count));
            };
            // a datagram holds up to K_max ticks with the same fighter mask (delta ticks need the same fighters); flush when full, on a mask change or after 100 ms
            while (!batch.empty()) {
                size_t count = 1; while (count < batch.size() && count < n.K_max && batch[count].mask == batch[0].mask && batch[count].tick == batch[count - 1].tick + n.decimate) count++;   // ticks of one datagram are exactly `decimate` apart
                if (count >= n.K_max || count < batch.size() || t - batch_t0 >= 100 || batch.back().nev) { flush(count); batch_t0 = t; } else break;
            }
            // events with no ticks in flight (match end after the last tick): send them alone
            if (batch.empty() && !pend.empty() && t - n.last_ticks_sent >= 1000 && !got.empty()) { /* handled by next batch */ }
        }
        // result
        if (m.ended && !m.result.empty() && !n.result_ok) { if (!result_sent_once || t - result_t0 >= (over ? 10000 : 1500)) { if (!result_sent_once) result_t0 = t; send_msg(n, 0x05, m.match_id, m.result, result_sent_once); result_sent_once = true; result_t0 = t; } }
        if (m.ended && !n.result_ok && !acking && result_sent_once && t - result_t0 > 5000) { /* no server answering: give up quietly */ }
        if (log_on() && t - g_stats.last_log >= 5000) { if (g_stats.last_log) { const double s = double(t - g_stats.last_log) / 1000.0; std::fprintf(stderr, "[SPECSITE] sender: %s, %llu datagram(s), %.2f KB/s, %llu tick(s), %llu ring drop(s), pending events %zu\n", active ? "ACTIVE" : "standby", (unsigned long long)g_stats.dgrams, double(g_stats.bytes) / 1000.0 / s, (unsigned long long)g_stats.ticks, (unsigned long long)g_dropped.load(), pend.size()); } g_stats.bytes = 0; g_stats.dgrams = 0; g_stats.ticks = 0; g_stats.last_log = t; }
    }
}
std::once_flag g_once;
void start_sender() { std::call_once(g_once, [] { std::thread(sender_main).detach(); }); }

}  // namespace

// ---- the hooks ----
// Settings > Network > Delete My Shared Matches: HTTP DELETE /api/my/matches on the spectator server with this install's publisher id + token.
// The HTTP address is PSPRECOMP_SPECTATE_HTTP (a base URL incl. the base path, tests), else https://<server host>/watch (the TLS reverse proxy in front of the server).
static std::string delete_my_matches() {
    const psp_spectate_cfg::Key k = psp_spectate_cfg::key(); const std::string base = psp_spectate_cfg::http_base();
    if (base.empty()) return "no spectator server set";
    if (!k.have) return "nothing shared yet";
    return psp_spectate_cfg::http_delete_matches(base, psp_spectate_cfg::id_hex(k), psp_spectate_cfg::token_hex(k));
}
bool dissidia_tagteam_chase_hooked();   // tagteam.cpp: its wrapper of the chase start (FUN_08AB6348) is registered
void dissidia_spectate_install(uint8_t* rdram) {
    g_ram = rdram; psp_spectate_cfg::set_delete_hook(delete_my_matches);
    if ((g_orig_bullet = dissidia_ovl_battle_lookup(0x08AD2AF4u))) psp_dispatch_register(0x08AD2AF4u, bullet_hook);
    if ((g_orig_banner = psp_dispatch_probe_lookup(0x08856D70u))) psp_dispatch_register(0x08856D70u, banner_hook);
    // tagteam.cpp's wrapper of the chase start already passes every start on (dissidia_spectate_chase_note). This
    // registration would replace that wrapper, so tag team would never see a chase start; with it in place this one is
    // not registered.
    if (!ENV_HOT("PSPRECOMP_SPECTATE_CHASE_HEURISTIC") && dissidia_tagteam_chase_hooked() && !ENV_HOT("PSPRECOMP_SPECTATE_CHASEHOOK_OLD")) { g_chase_real = true; g_chase_compare = ENV_HOT("PSPRECOMP_SPECTATE_CHASE_COMPARE") != nullptr; }
    else if (!ENV_HOT("PSPRECOMP_SPECTATE_CHASE_HEURISTIC") && (g_orig_chase = dissidia_ovl_battle_lookup(0x08AB6348u))) { psp_dispatch_register(0x08AB6348u, chase_hook); g_chase_real = true; g_chase_compare = ENV_HOT("PSPRECOMP_SPECTATE_CHASE_COMPARE") != nullptr; }   // the game's own Chase start (the state heuristic stays as the fallback / PSPRECOMP_SPECTATE_CHASE_HEURISTIC=1)
    if (!ENV_HOT("PSPRECOMP_SPECTATE_NOBANTER")) {   // banter lines (the streamed intro / tag-in quotes)
        if ((g_orig_lload = dissidia_ovl_battle_lookup(0x08B0D7F4u))) psp_dispatch_register(0x08B0D7F4u, line_load_hook);
        if ((g_orig_lplay = dissidia_ovl_battle_lookup(0x08B0D938u))) psp_dispatch_register(0x08B0D938u, line_play_hook);
    }
    if (!ENV_HOT("PSPRECOMP_SPECTATE_NOAUDIO")) {   // audio events (chained after tagteam_menu.cpp's own wrapper of the request function)
        if ((g_orig_snd = psp_dispatch_probe_lookup(0x088A24D4u))) psp_dispatch_register(0x088A24D4u, snd_hook);
        if ((g_orig_af[0] = psp_dispatch_probe_lookup(0x0883834Cu))) psp_dispatch_register(0x0883834Cu, actor_first_hook<0>);   // timeline sound op 0x0303
        if ((g_orig_af[1] = psp_dispatch_probe_lookup(0x088384A0u))) psp_dispatch_register(0x088384A0u, actor_first_hook<1>);   // sound op 0x0311
        if ((g_orig_af[2] = psp_dispatch_probe_lookup(0x0883DA88u))) psp_dispatch_register(0x0883DA88u, actor_first_hook<2>);   // footstep / landing surface sound (op 0x060F)
        if ((g_orig_voice_slot = psp_dispatch_probe_lookup(0x0884EA08u))) psp_dispatch_register(0x0884EA08u, voice_slot_hook);
        if ((g_orig_bgm_start = psp_dispatch_probe_lookup(0x0889F234u))) psp_dispatch_register(0x0889F234u, bgm_start_hook);
        if ((g_orig_bgm_fade = psp_dispatch_probe_lookup(0x0889F264u))) psp_dispatch_register(0x0889F264u, bgm_fade_hook);
    }
}

// frame_end_hook (framerate.cpp), every frame, game thread. `running` = a battle is running (not paused / loading); `age` = ticks (1/60 s) since it began.
void dissidia_spectate_step_actor(uint32_t actor) { g_step_actor = actor; }   // (audio: sound requests made while an actor steps belong to it)
void dissidia_spectate_note_actor(uint32_t actor) {   // framerate.cpp's actor step: remember the non-fighter actors (assist, summoned object, core ..) for the entity list
    static const bool test = ENV_HOT("PSPRECOMP_SPECTATE_ENT_TEST") != nullptr;
    if (g_ram && (test || g_live.load(std::memory_order_relaxed)) && ok(actor) && r8(actor + 0x542u) != 0) trk_note(actor, 2);
}
void dissidia_rank_notify_frame();   // rank_fx.cpp
static void spectate_frame(bool running, float age);
void dissidia_spectate_frame(bool running, float age, recomp_context* ctx) {
    dissidia_watch_frame(g_ram, ctx);
    dissidia_replay_frame();
    // A replay's clock is its own frame counter: the battle age starts again when no fighter steps for a while (a long cut-in), and every tick up to the
    // old age would be dropped. (Online matches take their age from the lock-step frame.)
    { uint32_t pos = 0; bool pads = false; if (dissidia_replay_progress(&pos, &pads)) { age = 2.f * float(pos); running = running || pos > 0; } }
    if (dissidia_watch_active() && !rec_path()) return;   // somebody else's match: never published
    spectate_frame(running, age);
    if (!rec_path()) return;
    rec_drain();
    static bool told = false;
    if (!g_rec_done || told || !dissidia_replay_info()) return;
    told = true;
    // A replay played back exactly is decided when its recorded pads end. A fight that goes another way is decided long before that, or not by then.
    uint32_t pos = 0; bool pads = false; dissidia_replay_progress(&pos, &pads);
    std::fprintf(stderr, "[REPLAY] over at frame %u of %u, recorded pads %s\n", pos, dissidia_replay_info()->frames, pads ? "used up" : "left over");
    if (std::getenv("PSPRECOMP_REPLAY_QUIT")) g_should_exit.store(true);
}
static void spectate_frame(bool running, float age) {
    dissidia_rank_notify_frame();
    viewer_note_frame();
    if (!g_ram) return;
    g_frame++;
    if (age + 120.f < g_last_age) { g_battles_seen++; g_bq.clear(); g_unplayed_done = false; for (auto& k : g_lkind) k = LineObj{0, 0}; for (auto& l : g_lobj) if (l.obj && l.lf + 1 < g_frame) l = LineObj{}; }   // (the lines loaded before this frame belong to the last battle; this battle's loads came in the frame its age restarted)   // a new battle began: nothing of the last one's lines is wanted
    g_last_age = age;
    { static const bool ent_test = ENV_HOT("PSPRECOMP_SPECTATE_ENT_TEST") != nullptr; if (ent_test && running && r32(OVL_BASE) == 1 && in_fight()) ent_test_dump(); }
    Cur& c = g_cur;
    if (!c.active && !c.waiting) {
        // A decided match is over for good: the fight is still on screen (finish / result) and the fighter set may
        // change, which must not begin a second "match" for the same fight.
        static const bool old_rb = ENV_HOT("PSPRECOMP_SPECTATE_REBEGIN_OLD") != nullptr;
        if (!old_rb && g_done_battle == g_battles_seen) return;
        if (!running || age <= 0.f || r32(OVL_BASE) != 1 || !in_fight() || !online_now()) return;
        c.waiting = true; c.wait_ms = now_ms();
        if (!rec_path()) start_sender();
        if (!rec_path()) psp_spectate_cfg::register_async();   // first use: get the identity from the server (background thread; no-op once registered)
    }
    const bool fight = r32(OVL_BASE) == 1 && in_fight();
    if (c.waiting) {
        if (!fight) { c.waiting = false; return; }
        FInfo f[MAXF]; const int n = gather(f); int known = 0, humans = 0; for (int i = 0; i < n; i++) { if (f[i].actor && dissidia_fighter_char_id(f[i].actor) > 0) known++; if (f[i].human) humans++; }
        // the fighters' controllers are set during the intro: wait until every player's fighter is known as human (else owners would be unknown), at most 25 s
        const bool ready = known >= 2 && humans >= std::min(psp_adhoc_group_size(), 2) && !dissidia_tagteam_roster_pending();   // (tag battles: the start-of-battle partners come in inside the held intro; the server's fighter count is fixed per match)
        if (n >= 2 && running && age > 0.f && (ready || now_ms() - c.wait_ms > 25000) && (rec_path() || now_ms() - c.wait_ms > 300)) begin_match(c);
        else if (now_ms() - c.wait_ms > 45000) c.waiting = false;
        return;
    }
    if (!c.active) return;
    if (!fight) { if (++c.off_frames > 45) end_match(c, c.decided_frames > 0 ? 1 : (psp_adhoc_group_size() < c.group_size ? 3 : 2)); return; }
    c.off_frames = 0;
    if (dissidia_tagteam_decided()) c.decided_frames = std::max(c.decided_frames, 1) + 1;
    // a burst the winner starts on the beaten foe is part of the fight: the 5 s count from its end (60 s at most)
    if (c.exb_prev && c.decided_frames > 1 && ++c.burst_hold < 1800) c.decided_frames = 1;
    if (c.decided_frames > 150) { end_match(c, 1); return; }
    if (dissidia_replay_result()) { end_match(c, c.winner >= 0 ? 1 : 2); return; }   // the replay's own end menu is up: the fight's clock stands still from here
    if (!running) return;   // paused / cut-in: the state does not move
    const uint32_t tick = uint32_t(age / 2.f);
    if (tick == c.last_tick) return;
    { static const bool old_end = ENV_HOT("PSPRECOMP_SPECTATE_ENDTICK_OLD") != nullptr; if (!old_end && c.last_tick != 0xFFFFFFFFu && tick < c.max_tick) return; }   // the age went back (a left battle): no ticks from the past
    // (the group shrank: a player left)
    const auto t0 = std::chrono::steady_clock::now();
    collect_tick(c, tick);
    static double cost_us = 0, cost_max = 0; static int cost_n = 0;   // PSPRECOMP_SPECTATE_LOG=1: the game thread's cost of one collected tick
    if (log_on()) { const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count(); cost_us += us; cost_max = std::max(cost_max, us);
        if (++cost_n >= 300) { std::fprintf(stderr, "[SPECSITE] game thread: %.1f us per collected tick (max %.0f us, %d ticks)\n", cost_us / cost_n, cost_max, cost_n); cost_us = cost_max = 0; cost_n = 0; } }
}

// For the rollback session: under rollback only confirmed frames may be published. Not wired yet (the lock-step / logic-tick hook above is used).
void dissidia_spectate_frame_confirmed(uint32_t frame) { (void)frame; }
