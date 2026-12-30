#include <map>
#include "psp_env_hot.h"
#include <set>
// games/dissidia/runtime/netplay.cpp - Dissidia's own lock-step battle protocol, seen from the runtime.
//
// What the game exchanges in a Communications (Group Battle) fight (found with PSPRECOMP_NET_TRACE=1, see
// docs/multiplayer.md "Battle protocol"): no state, only pad input. Each frame the battle net object (EBOOT
// FUN_0890D664) sends its packed pad word, with the newest 8 words, in a 36-byte PDP datagram (port 0x67) to every peer
// and waits for all inputs of the frame (returns 1 = wait, 0 = delivered). Every 10 frames it also sends a checksum of
// a few fighter fields.
//
// (This file used to hook that function for an input delay; main's comm_battle.cpp now owns it. It keeps the desync
// check and state dumps for the tag team lock step (tagteam_net.cpp).) Pad slots: [0x089D6008] + 96 x player, words
// +64..+79 (SceCtrlData).
//
// Net object: +0 PDP socket, +16 flags (bit 0 active), +20 checksum callback (ovl FUN_08B136D4), +28 four (frame,
// checksum), +68 local player, +72 next frame, +76 peers (84 B: MAC +0, input window +8, last frame +80), +852 peer
// count, +860 local record (+8 window, +524 send sequence).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include "psp_memory.h"
#include "psp_game_module.h"
#include "psp_netplay.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "recomp.h"
#include "gw.h"
#include "rb_tables.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

uint32_t dissidia_tagteam_fighter_sig();   // tagteam.cpp
bool dissidia_tagteam_roster_host();   // tagteam.cpp
int dissidia_tagteam_extra_actors(uint32_t* out, uint32_t* flags, int max = 4);   // tagteam.cpp
uint32_t dissidia_tagteam_actor_side(uint32_t a);   // tagteam.cpp: the battle side of a fighter actor
uint32_t dissidia_tagteam_chase_sig();   // tagteam.cpp: a hash of the chase controllers
uint32_t dissidia_camera_manager();   // camera.cpp
uint32_t dissidia_tagteam_damage_handler(uint32_t a);   // tagteam.cpp
bool dissidia_ttnet_running();   // tagteam_net.cpp
bool dissidia_comm_link_active();   // comm_battle.cpp
FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
void psp_mem_watch_set(uint32_t addr);   // runtime psp_dispatch.cpp (diagnostic watch)
extern uint32_t g_mem_watch_tag;
uint32_t dissidia_libm_fingerprint();
uint32_t dissidia_simmath_fingerprint();   // net_packs.cpp
namespace {

constexpr uint32_t BATTLE_PTR = 0x089D6A10u;          // battle object: +56 + 4 x side = fighter, +96 the battle clock (float)

uint8_t* g_ram = nullptr;
uint32_t g_perturb_frame = 0xFFFFFFFFu;   // PSPRECOMP_NET_PERTURB=<frame>: nudge fighter 0 on this side only (desync-check test)
int g_shown_delay = -1;

bool ok(uint32_t a) { return a >= 0x08800000u && a < 0x0A000000u; }
uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
float rdf(uint32_t a) { float f; std::memcpy(&f, g_ram + psp_off(a), 4); return f; }
void wrf(uint32_t a, float f) { gw_memcpy(g_ram, g_ram + psp_off(a), &f, 4); }

// ---- the state hashed for the desync check ----
// Per fighter: the fields the game's own checksum uses (origin position) and the ones a desync shows in first (body
// position, current script, motion time, the HP / brave block, the assist gauge), then FNV-1a hashes of the fighter
// struct in 256-byte pieces, so a report says roughly where the difference is.
constexpr uint32_t BLOCK_START = 0x000u, BLOCK_END = 0x1100u, BLOCK = 0x100u;
constexpr int BLOCKS = (BLOCK_END - BLOCK_START) / BLOCK;
struct Field { const char* name; uint32_t off; };
constexpr Field k_fighter_fields[] = {
    {"pos.x", 0x80}, {"pos.y", 0x84}, {"pos.z", 0x88}, {"body.x", 0x110}, {"body.y", 0x114}, {"body.z", 0x118},
    {"script", 0x540}, {"motion_time", 0x1A8}, {"stat10A8", 0x10A8}, {"stat10AC", 0x10AC}, {"hp", 0x10B0}, {"stat10B4", 0x10B4}, {"stat10B8", 0x10B8},
};
constexpr int k_nf = sizeof k_fighter_fields / sizeof k_fighter_fields[0];
constexpr int PER_FIGHTER = k_nf + 2 + BLOCKS;   // + assist gauge (2) + blocks
// PSPRECOMP_NETSYNC_WIDE=1 (diagnostic, both players): also the game's two random sequences and the tag team's extras
// (up to 4: flags, a few fields, the struct hashed in four pieces), which the slot-fighter fields only show once an
// extra has touched a slot fighter.
constexpr Field k_extra_fields[] = {{"pos.x", 0x80}, {"pos.y", 0x84}, {"pos.z", 0x88}, {"script", 0x540}, {"motion_time", 0x1A8}, {"hp", 0x10B0}};
constexpr int k_nxf = sizeof k_extra_fields / sizeof k_extra_fields[0];
constexpr int XPARTS = 4, PER_EXTRA = 1 + k_nxf + XPARTS + 2, NEXTRA = 4;   // (+ the extra's CPU brain and its lock block, hashed)
constexpr uint32_t ACT_BRAIN = 0x5C4u, BRAIN_LEN = 0x800u, ACT_LOCKBLK = 0x5ACu, LB_LEN = 0x600u;
constexpr uint32_t RNG_WORDS[2] = {0x09AF84D0u, 0x09AFB89Cu};   // rand() LCG, effect LCG (framerate.cpp)
constexpr uint32_t CAMCTL_LEN = 0x310u;   // the fighter's camera controller *(actor + 0x5AC) (docs/battle-engine/camera-hud.md 1.1; ctor FUN_08B3C4C8)
constexpr int NVALUES = 1 + 2 * PER_FIGHTER + 1 + 1 + 1 + 1 + 2 + 1 + 2 + 4 + NEXTRA * PER_EXTRA;
constexpr uint32_t EMIT_POOL_PTR = 0x089D4918u, EMIT_SIZE = 0x130u, EMIT_N = 32u, EMIT_LIST = 0x09AFB890u;   // MAGIC_2 emitters: *(0x089D4918) = 32 x 0x130, free stack +0x2600, count +0x2680; active list head / tail, next +0x120 (battle:0x08AD0780 / 0x08AD0978)   // + the tag team's fighters on the stage (count and characters) + the extras + the wide fields
bool wide_on() { static const bool on = [] { const char* e = ENV_HOT("PSPRECOMP_NETSYNC_WIDE"); return e && e[0] == '1'; }(); return on; }
// PSPRECOMP_NETSYNC_RING=1: the raw-word ring and its dump of the first mismatching frame ([NETDUMPX]) without WIDE's
// extra hashed values, so a split that WIDE's own (rng / brain) mismatches would hide, or that needs the normal hash's
// timing to show up, is still dumped word by word.
bool ring_on() { static const bool on = [] { const char* e = ENV_HOT("PSPRECOMP_NETSYNC_RING"); return wide_on() || (e && e[0] == '1'); }(); return on; }
const char* g_names[NVALUES];

void build_names() {
    static std::string store[NVALUES];
    int k = 0;
    store[k++] = "battle_clock";
    for (int f = 0; f < 2; f++) {
        const std::string p = "fighter" + std::to_string(f) + ".";
        for (const Field& fl : k_fighter_fields) store[k++] = p + fl.name;
        store[k++] = p + "assist_gauge";
        store[k++] = p + "assist_bar";
        for (int b = 0; b < BLOCKS; b++) {
            char t[32];
            std::snprintf(t, sizeof t, "block%03X", BLOCK_START + b * BLOCK);
            store[k++] = p + t;
        }
    }
    store[k++] = "tag_fighters";
    store[k++] = "extras";
    store[k++] = "emitters";
    store[k++] = "vitals";
    store[k++] = "fighter0.camctl"; store[k++] = "fighter1.camctl"; store[k++] = "chase";
    store[k++] = "rng"; store[k++] = "fighter0.brain"; store[k++] = "fighter1.brain"; store[k++] = "fighter0.lockblk"; store[k++] = "fighter1.lockblk"; store[k++] = "rng_fx";
    for (int x = 0; x < NEXTRA; x++) {
        const std::string p = "extra" + std::to_string(x) + ".";
        store[k++] = p + "flags";
        for (const Field& fl : k_extra_fields) store[k++] = p + fl.name;
        for (int b = 0; b < XPARTS; b++) store[k++] = p + "part" + std::to_string(b);
        store[k++] = p + "brain"; store[k++] = p + "lockblk";
    }
    for (int i = 0; i < NVALUES; i++) g_names[i] = store[i].c_str();
}

// Fighter bits that differ between the two players by design (who is the local player), left out of the hashes. Found by
// diffing both fighters on the two sides of normal matches (PSPRECOMP_NETSYNC_DUMP); in those matches every gameplay field
// (positions, scripts, HP, gauges) stayed equal, so these are viewer-side only:
//   +0x2F8 a pointer (the two fighters' values swapped), +0x380 bit 21 and +0x490 (0.9 instead of 1.0) on the local
//     fighter only, +0x388 bit 29, +0x4A4 (garbage in frame 1), +0x510 / +0x514 (1.0 on the local fighter a while),
//     +0x5B0 bit 2, +0x700..+0x767 (camera / lock-on, local only), +0xCF4..+0xCFF (view-side slot), +0xD08 (local
//     fighter), +0x1078 byte 1 (pad number), +0xD00 (counter reset by local lock-on).
//
//     Guest pointers (0x08800000..0x09FFFFFF) are left out (heap addresses follow the local view), as is +0x53C (sound
//     thread, per machine). PSPRECOMP_NETSYNC_53C=1: compared.
//   +0x77C / +0x780: oldest / used of the fighter's motion trail ring (+0x76C, FUN_0884BB48; only drawn, FUN_0884B908). A resync leaves the trails
//     per copy (rollback.cpp trail_word), so they are not compared. PSPRECOMP_ROLLBACK_RS_TRAIL_OLD=1: compared.
//   +0xA00..+0xB97: the model's upper body (first bone, count, up to 100 bone numbers: "waist" and everything under it), read from this copy's own
//     model file. A model mod with more bones on one copy made it differ from frame 0 for the whole fight. PSPRECOMP_ROLLBACK_RS_BONES_OLD=1: compared.
uint32_t viewer_mask(uint32_t off) {   // bits of the word at `off` that are hashed
    static const bool w53c = ENV_HOT("PSPRECOMP_NETSYNC_53C") != nullptr;
    if (off == 0x53C && !w53c) return 0;
    // +0x550..+0x55F: a direction vector (x, y, z, 1.0) that differs between the machines for single frames in plain
    // lock step too (docs/tag-team.md, viewer-side list) and heals the next frame, so it is not compared.
    // PSPRECOMP_NETSYNC_550=1: compared.
    static const bool w550 = ENV_HOT("PSPRECOMP_NETSYNC_550") != nullptr;
    if (off >= 0x550 && off < 0x560 && !w550) return 0;
    // +0x3B8: on a parked, eliminated fighter the upper 16 bits are leftovers of FPU registers / stack (like +0x3C4)
    // and differ between arm64 and x86. Only the low 16 bits are compared. PSPRECOMP_NETSYNC_3B8=1: compared in full.
    static const bool w3b8 = ENV_HOT("PSPRECOMP_NETSYNC_3B8") != nullptr;
    if (off == 0x3B8 && !w3b8) return 0xFFFFu;
    // +0x324: the actor's update counter (FUN_08833910 adds 1 per update call). It counts root passes, so it differs
    // with the frame rate and after any re-simulation: never state. PSPRECOMP_NETSYNC_324=1: compared.
    static const bool w324 = ENV_HOT("PSPRECOMP_NETSYNC_324") != nullptr;
    if (off == 0x324 && !w324) return 0;
    static const bool trail_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_TRAIL_OLD") != nullptr;
    if ((off == 0x77C || off == 0x780) && !trail_old) return 0;
    static const bool bones_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_BONES_OLD") != nullptr;
    if (off >= 0xA00 && off < 0xB98 && !bones_old) return 0;
    switch (off) {
    case 0x2F8: case 0x490: case 0x4A4: case 0x510: case 0x514: case 0xD00: case 0xD08: case 0x1078: return 0;
    case 0x5B0: {   // 32 gameplay flags (locked on, jump, EX Mode, controls locked ..), per viewer are only bit 2 (this copy's player) and bit 31 (outside this copy's camera view). PSPRECOMP_ROLLBACK_RS_FLAGS_OLD=1: not compared.
        static const bool f_old = ENV_HOT("PSPRECOMP_ROLLBACK_RS_FLAGS_OLD") != nullptr;
        return f_old ? 0 : ~0x80000004u;
    }
    case 0x380: return ~0x00200000u;
    case 0x388: return ~0x20000000u;
    default: {
        // +0xC40..+0xCF3 (final10: 5-device 5v5, "fighter1.blockC00" differing for 1 to 300 frames at a time between the team-1 humans (B, D) and the team-0 machines, nothing else of the 124 fields
        // differing: two arrays of 5 floats at +0xC40 and +0xC68, the same values on both sides but shifted by two entries, i.e. a history the update pushes one sample per call into, here two calls
        // more on one side): writer / readers NOT yet found, so NOT proven view-side: only with PSPRECOMP_NETSYNC_MASK_C40=1 (diagnostic), default compared.
        static const bool c40_mask = ENV_HOT("PSPRECOMP_NETSYNC_MASK_C40") != nullptr;
        if (c40_mask && off >= 0xC40 && off < 0xCF4) return 0;
        return ((off >= 0x700 && off < 0x768) || (off >= 0xCF4 && off < 0xD00)) ? 0 : ~0u;
    }
    }
}
// The first frames after a slot fighter was rebuilt (mate call-in): word +0x3C4 can hold, for one frame, garbage from
// uninitialised FPU registers / stack, so it is left out of the check for the rebuild frame and the next two.
// framerate.cpp floorq_hook clears the source of the +0x3C4..+0x3C7 garbage; the masks stay until a soak shows they are
// unneeded.
uint32_t g_rb_addr[2] = {0, 0}, g_rb_until[2] = {0, 0}; uint32_t g_hw_frame = 0;
uint32_t hashed_word(uint32_t a, uint32_t off) {
    static const bool rb_old = ENV_HOT("PSPRECOMP_NETSYNC_REBUILD_OLD") != nullptr;
    if (off == 0x3C4u && !rb_old) for (int i = 0; i < 2; i++) if (a && a == g_rb_addr[i] && g_hw_frame <= g_rb_until[i]) return 0;
    const uint32_t w = r32(a + off);
    // +0x3C4 of EVERY fighter holds a float whose upper 16 bits are leftovers of FPU registers / stack the vector
    //   routine of the update does not initialise (final10: 5-device 5v5, extra2 D5C39301 vs CC8AF333 for two frames,
    //   back in line the next: the only part0 word not tied to the motion counters; the same word as the rebuild case
    //   above, here on a parked extra).
    static const bool w3c4_mask = ENV_HOT("PSPRECOMP_NETSYNC_3C4_OLD") == nullptr;
    if (off == 0x3C4u && w3c4_mask) return (ok(w) || psp_guest_user_ok(w, 4)) ? 0 : (w & 0xFFFFu);
    return rbt::fighter_ptr(off, w) ? 0 : w & viewer_mask(off);   // a pointer (also into the high RAM, where a rebuilt fighter's files live) is not compared
}
// The lock block's two cursor fade values (+0x444 and +0x584, 0..0xFF, FF = fully shown; the lock-on cursors' alpha)
// are drawing state: the UI update steps them on every game-loop pass, also on the passes where the lock-step waits for
// a late packet, so a machine that stalled shows one more fade step for a frame or two than the other.
bool lb_fade_word(uint32_t i) {
    static const bool old = ENV_HOT("PSPRECOMP_NETSYNC_LBFADE_OLD") != nullptr;
    return !old && (i == 0x444u || i == 0x584u);
}
uint32_t fnv_plain(uint32_t a, uint32_t n, bool lockblk = false) {   // a block outside the fighter struct (the CPU brain, the lock block): guest pointers left out only
    static const bool nolock = ENV_HOT("PSPRECOMP_NETSYNC_WIDE_NOLOCK") != nullptr; if (lockblk && nolock) return 0;   // diagnostic: a new fighter's lock block holds leftover words, a false alarm of WIDE
    if (!ok(a) || !ok(a + n)) return 0;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i += 4) { uint32_t w = r32(a + i); if (ok(w) || psp_guest_user_ok(w, 4) || (lockblk && (i == 0x124u || lb_fade_word(i)))) w = 0; for (int k = 0; k < 4; k++) { h ^= (w >> (8 * k)) & 0xFFu; h *= 16777619u; } }   // (lock block +0x125: the local player's own block)
    return h;
}
uint32_t fnv(uint32_t a, uint32_t off, uint32_t n) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i += 4) {
        const uint32_t w = hashed_word(a, off + i);
        for (int k = 0; k < 4; k++) { h ^= (w >> (8 * k)) & 0xFFu; h *= 16777619u; }
    }
    return h;
}

int collect(uint32_t* v) {
    const uint32_t battle = r32(BATTLE_PTR);
    int k = 0;
    v[k++] = ok(battle) ? r32(battle + 96) : 0;
    for (int f = 0; f < 2; f++) {
        const uint32_t a = ok(battle) ? r32(battle + 56 + 4 * f) : 0;
        if (!ok(a)) { for (int i = 0; i < PER_FIGHTER; i++) v[k++] = 0; continue; }
        for (const Field& fl : k_fighter_fields) v[k++] = r32(a + fl.off);
        // test aid PSPRECOMP_TEST_BONE_LIST=1 (one copy): its slot fighters' upper body bone list is one bone shorter, as with a model of other bones (0xFFFF marks a list done already)
        static const bool bl_test = ENV_HOT("PSPRECOMP_TEST_BONE_LIST") != nullptr;
        if (const uint32_t n = bl_test ? r32(a + 0xA04u) : 0u; n > 8u && n < 100u && r32(a + 0xA08u + 4u * n) != 0xFFFFu) {
            auto wr = [](uint32_t at, uint32_t v) { std::memcpy(g_ram + psp_off(at), &v, 4); }; wr(a + 0xA04u, n - 1u); wr(a + 0xA04u + 4u * n, 0xFFFFu); std::fprintf(stderr, "[NETSYNC] test: fighter %d has %u upper body bones instead of %u\n", f, n - 1u, n); }
        const uint32_t g = r32(a + 0x52C);
        v[k++] = ok(g) ? r32(g + 0x18) : 0;
        v[k++] = ok(g) ? r32(g + 0x1C) : 0;
        for (int b = 0; b < BLOCKS; b++) v[k++] = fnv(a, BLOCK_START + b * BLOCK, BLOCK);
    }
    v[k++] = dissidia_tagteam_fighter_sig();   // a different number of fighters (or characters) is a desync too
    // The extras' plain gameplay state (side, started / call-in, character, position, script, motion time, HP) of all
    // extras (a 3v3 has up to 8) is always compared, hashed into one value: a difference there may not show in the slot
    // fighters until much later.
    { static const bool xold = ENV_HOT("PSPRECOMP_NETSYNC_EXTRAS_OLD") != nullptr;
      uint32_t h = 0; if (!xold) { static const bool x4 = ENV_HOT("PSPRECOMP_NETSYNC_EXTRAS4_OLD") != nullptr; uint32_t xa[16] = {}, xf[16] = {}; const int nx = dissidia_tagteam_extra_actors(xa, xf, x4 ? 4 : 16); h = 2166136261u;
        auto mix = [&](uint32_t w) { for (int b = 0; b < 4; b++) { h ^= (w >> (8 * b)) & 0xFFu; h *= 16777619u; } };
        // The actor origin +0x80 does not move during moves but the body root (+0x110..+0x118) does, so the body root
        // is compared too.
        static const bool xbody_old = ENV_HOT("PSPRECOMP_NETSYNC_XBODY_OLD") != nullptr;
        for (int x = 0; x < nx; x++) { if (!ok(xa[x])) { mix(0xFFFFFFFFu); continue; } mix(xf[x]); mix(dissidia_tagteam_actor_side(xa[x])); for (const Field& fl : k_extra_fields) mix(r32(xa[x] + fl.off));
            if (!xbody_old) for (uint32_t o = 0x110u; o <= 0x118u; o += 4u) mix(r32(xa[x] + o)); }
        mix(static_cast<uint32_t>(nx)); }
      v[k++] = h; }
    // the projectile emitters' pool. Its free stack held the same 32 objects in another order on two copies (a bullet
    // that died on a different frame on the copy that re-simulated freed its emitter later); the next projectile then
    // took another slot, the hit manager met the hit objects in another order and a hit landed on one copy only
    // (fighter0.block300, 60-1000 frames later).
    { static const bool eold = ENV_HOT("PSPRECOMP_NETSYNC_EMIT_OLD") != nullptr;
      const uint32_t P = r32(EMIT_POOL_PTR); uint32_t h = 0;
      if (!eold && ok(battle) && ok(P) && ok(P + 0x2684u)) {
          h = 2166136261u; auto mix = [&](uint32_t w) { h = (h ^ w) * 16777619u; };
          auto slot = [&](uint32_t e) { return (e >= P && e < P + EMIT_N * EMIT_SIZE && (e - P) % EMIT_SIZE == 0) ? (e - P) / EMIT_SIZE : 0xFFu; };
          const uint32_t n = r32(P + 0x2680u); mix(n);
          for (uint32_t i = 0; i < n && i < EMIT_N; i++) mix(slot(r32(P + 0x2600u + 4u * i)));
          uint32_t e = r32(EMIT_LIST); for (uint32_t i = 0; i < EMIT_N && ok(e); i++) { mix(0x100u | slot(e)); e = r32(e + 0x120u); } }
      v[k++] = h; }
    // the "hp" word +0x10B0 is the maximum. A host whose extra had another ATK split in HP and BRV at once and the
    // check saw it 120 s later, at a break. Hashed now: every fighter's damage taken (status +8) and BRV (status
    // +0x14), and the extras' damage-formula stats (+0x1094, ATK +0x109C, DEF +0x10A0; the slot fighters' are in
    // block1000).
    { static const bool vold = ENV_HOT("PSPRECOMP_NETSYNC_VITALS_OLD") != nullptr; uint32_t h = 0;
      if (!vold && ok(battle)) {
          h = 2166136261u; auto mix = [&](uint32_t w) { h = (h ^ w) * 16777619u; };
          auto vit = [&](uint32_t a) { const uint32_t st = ok(a) ? r32(a + 0x52Cu) : 0u; mix(ok(st) ? r32(st + 0x8u) : 0u); mix(ok(st) ? r32(st + 0x14u) : 0u); };
          vit(r32(battle + 56)); vit(r32(battle + 60));
          uint32_t xa[16] = {}, xf[16] = {}; const int nx = dissidia_tagteam_extra_actors(xa, xf, 16);
          for (int x = 0; x < nx; x++) { vit(xa[x]); if (ok(xa[x])) { mix(r32(xa[x] + 0x1094u)); mix(r32(xa[x] + 0x109Cu)); mix(r32(xa[x] + 0x10A0u)); } } }
      v[k++] = h; }
    // A walk is camera-relative (FUN_08B38A0C rotates the step by the fighter's camera) and each camera controller
    // *(actor + 0x5AC) (0x310 B) is simulated on every copy, so it is gameplay state. Both slot fighters' controllers
    // are compared in a 1v1 (not tag: each viewer's lock cycle drives them), leaving out pointers and +0x124 (+0x125:
    // on-screen camera, per viewer).
    { static const bool cold = ENV_HOT("PSPRECOMP_NETSYNC_CAMCTL_OLD") != nullptr;
      const bool on = !cold && !dissidia_ttnet_running() && ok(battle);
      for (int f = 0; f < 2; f++) { const uint32_t a = on ? r32(battle + 56 + 4 * f) : 0; v[k++] = ok(a) ? fnv_plain(r32(a + ACT_LOCKBLK), CAMCTL_LEN, true) : 0; } }
    v[k++] = dissidia_tagteam_chase_sig();   // every chase controller (issue #227), 0 outside a tag battle
    const bool w = wide_on();
    if (!w) return k;   // (the wide fields are sent only when asked for: both players set PSPRECOMP_NETSYNC_WIDE=1)
    // the finish (battle phase bs+72 >= 4) is presented per viewer (its machine's +0x0C differs, the winner / loser
    // view) and draws rand() on one copy only. The outcome is fixed by then and no gameplay frame follows, so the rand
    // word is compared only while the fight runs (phase <= 3).
    { static const bool rf_old = ENV_HOT("PSPRECOMP_NETSYNC_WIDE_RNGFIN_OLD") != nullptr;
      const uint32_t ph = ok(battle) ? (r32(battle + 72) & 0xFFFFu) : 0xFFFFu;
      v[k++] = (rf_old || ph <= 3u) ? r32(RNG_WORDS[0]) : 0u; }
    for (int f = 0; f < 2; f++) { const uint32_t a = (w && ok(battle)) ? r32(battle + 56 + 4 * f) : 0; v[k++] = ok(a) ? fnv_plain(r32(a + ACT_BRAIN), BRAIN_LEN) : 0; }
    // PSPRECOMP_NETSYNC_WIDE_NOLB=1: the lock blocks left out (0). In a tag-team battle each viewer locks onto its own
    // opponent, so they differ on every frame and hide the other wide fields.
    static const bool nolb = ENV_HOT("PSPRECOMP_NETSYNC_WIDE_NOLB") != nullptr;
    for (int f = 0; f < 2; f++) { const uint32_t a = (w && ok(battle) && !nolb) ? r32(battle + 56 + 4 * f) : 0; v[k++] = ok(a) ? fnv_plain(r32(a + ACT_LOCKBLK), LB_LEN, true) : 0; }
    v[k++] = 0;   // (the effect LCG is per machine until tagteam_net.cpp reseeds it right after this: not compared)
    uint32_t xa[4] = {}, xf[4] = {};
    const int nx = w ? dissidia_tagteam_extra_actors(xa, xf) : 0;
    for (int x = 0; x < NEXTRA; x++) {
        const uint32_t a = x < nx ? xa[x] : 0;
        if (!ok(a)) { for (int i = 0; i < PER_EXTRA; i++) v[k++] = 0; continue; }
        v[k++] = xf[x] | 0x100u;
        for (const Field& fl : k_extra_fields) v[k++] = r32(a + fl.off);
        for (int b = 0; b < XPARTS; b++) v[k++] = fnv(a, b * (BLOCK_END / XPARTS), BLOCK_END / XPARTS);
        v[k++] = fnv_plain(r32(a + ACT_BRAIN), BRAIN_LEN);
        v[k++] = nolb ? 0 : fnv_plain(r32(a + ACT_LOCKBLK), LB_LEN, true);
    }
    return k;
}

void perturb() {
    const uint32_t battle = r32(BATTLE_PTR);
    // PSPRECOMP_NET_PERTURB_EXTRA=<n>: move extra n (spawn order) instead of fighter 0, e.g. the 5th of a 3v3 to prove
    // the extras compare sees past the first 4.
    static const int xi = [] { const char* e = ENV_HOT("PSPRECOMP_NET_PERTURB_EXTRA"); return e && *e ? std::atoi(e) : -1; }();
    uint32_t a = 0;
    if (xi >= 0) { uint32_t xa[16] = {}, xf[16] = {}; const int nx = dissidia_tagteam_extra_actors(xa, xf, 16); a = xi < nx ? xa[xi] : 0;
        if (!ok(a)) { std::fprintf(stderr, "[NETPLAY] PSPRECOMP_NET_PERTURB: no extra %d after frame %u (%d extras)\n", xi, g_perturb_frame, nx); return; } }
    else a = ok(battle) ? r32(battle + 56) : 0;
    if (!ok(a)) return;
    wrf(a + 0x80, rdf(a + 0x80) + 0.25f);
    wrf(a + 0x110, rdf(a + 0x110) + 0.25f);
    if (xi >= 0) std::fprintf(stderr, "[NETPLAY] PSPRECOMP_NET_PERTURB: moved extra %d (%08X) by 0.25 on x after frame %u (this side only)\n", xi, a, g_perturb_frame);
    else std::fprintf(stderr, "[NETPLAY] PSPRECOMP_NET_PERTURB: moved fighter 0 by 0.25 on x after frame %u (this side only)\n", g_perturb_frame);
}

// PSPRECOMP_NETSYNC_DUMP=300,500 (fighter block offsets, hex): log those blocks of both fighters, word by word, for every
// frame ([NETDUMP] lines), to find the field behind a block mismatch by diffing the two players' logs.
std::vector<uint32_t> g_dump_list;
bool g_dump_blocks = false;
void dump_blocks(uint32_t frame) {
    const uint32_t battle = r32(BATTLE_PTR);
    uint32_t xa[4] = {}, xf[4] = {};
    const int nx = wide_on() ? dissidia_tagteam_extra_actors(xa, xf) : 0;   // wide: the extras too (fighter=2.. in spawn order)
    if (wide_on()) std::fprintf(stderr, "[NETDUMP] frame=%u rng %08X %08X\n", frame, r32(RNG_WORDS[0]), r32(RNG_WORDS[1]));
    for (int f = 0; f < 2 + nx; f++) {
        const uint32_t a = f < 2 ? (ok(battle) ? r32(battle + 56 + 4 * f) : 0) : xa[f - 2];
        if (!ok(a)) continue;
        for (uint32_t off : g_dump_list) {
            std::string line;
            char w[12];
            for (uint32_t i = 0; i < BLOCK; i += 4) { std::snprintf(w, sizeof w, " %08X", hashed_word(a, off + i)); line += w; }
            std::fprintf(stderr, "[NETDUMP] frame=%u fighter=%d block=%03X%s\n", frame, f, off, line.c_str());
        }
    }
}

// The first two delivered frames of every battle: this machine's build (does the compiler fuse a * b + c?) and every
// word of both fighters (pointers and viewer-only bits left out, as in the hashes), [NETDUMP0] lines. A DESYNC at frame
// 0 / 1 can then be pinned to the words by diffing the two players' logs (grep NETDUMP0), also when only one of the two
// logs is at hand later.
bool fma_contracted() {   // true when this build fuses a * b - p into one FMA (the exact low part of a * b is left over)
    volatile float xv = 1.0f + 1.0f / 4096.0f;
    volatile float pv = xv * xv;   // rounded product
    const float a = xv, b = xv;
    const float r = a * b - pv;
    return r != 0.0f;
}
void log_build() {
#if defined(__aarch64__)
    const char* arch = "arm64";
#elif defined(__x86_64__)
    const char* arch = "x86_64";
#else
    const char* arch = "other";
#endif
    std::fprintf(stderr, "[NETSYNC] this build: %s, fused multiply-add %s, libm (log only) %08X, sim maths %08X, %s\n", arch, fma_contracted() ? "ON (differs from a PC build)" : "off", dissidia_libm_fingerprint(), dissidia_simmath_fingerprint(),
#ifdef __clang__
                 "clang " __clang_version__
#else
                 "gcc/other"
#endif
    );
}
void dump_start(uint32_t frame) {
    static const bool off = [] { const char* e = ENV_HOT("PSPRECOMP_NETSYNC_F0DUMP"); return e && e[0] == '0'; }();
    if (off || frame > 1) return;
    if (frame == 0) log_build();
    const uint32_t battle = r32(BATTLE_PTR);
    for (int f = 0; f < 2; f++) {
        const uint32_t a = ok(battle) ? r32(battle + 56 + 4 * f) : 0;
        if (!ok(a)) { std::fprintf(stderr, "[NETDUMP0] frame=%u fighter=%d none (battle %08X)\n", frame, f, battle); continue; }
        for (uint32_t off2 = BLOCK_START; off2 < BLOCK_END; off2 += BLOCK) {
            std::string line; char w[12];
            for (uint32_t i = 0; i < BLOCK; i += 4) { std::snprintf(w, sizeof w, " %08X", hashed_word(a, off2 + i)); line += w; }
            std::fprintf(stderr, "[NETDUMP0] frame=%u fighter=%d block=%03X%s\n", frame, f, off2, line.c_str());
        }
    }
}

// PSPRECOMP_NETSYNC_WIDE=1: the last 64 frames' words of every fighter (slot fighters, then the extras) are kept; once the desync check
// names the first mismatching frame, that frame's words are logged ([NETDUMPX] lines), so diffing the two players' logs names the words.
constexpr uint32_t CAM_LEN = 0x1000u;
struct Snap { uint32_t frame = 0xFFFFFFFFu; uint32_t rng[2] = {}; int n = 0; uint32_t addr[6] = {}, baddr[6] = {}; uint32_t w[6][BLOCK_END / 4]; uint32_t b[6][BRAIN_LEN / 4]; uint32_t laddr[6] = {}; uint32_t l[6][LB_LEN / 4]; uint32_t haddr[6] = {}; uint32_t h[6][0x380 / 4]; uint32_t cam_at = 0; uint32_t cam[CAM_LEN / 4]; };
Snap g_ring[64];
void dump_snap(uint32_t bad, uint32_t frame);
bool g_ring_dumped = false;
void ring_capture(uint32_t frame) {   // the raw words of the fighters / brains / lock blocks / camera after a frame (dump_snap)
    if (const char* xw = ENV_HOT("PSPRECOMP_NETSYNC_XWATCH")) {   // "<extra index>:[s|k]<hex offset>": watch that word of that extra fighter (re-armed when its address changes); [MEM_WATCH] lines name the writer
        static uint32_t armed = 0; const int xi = std::atoi(xw) & 3; const char* c = std::strchr(xw, ':'); const uint32_t st = c && c[1] == 's', brn = c && c[1] == 'k', off = c ? static_cast<uint32_t>(std::strtoul(c + 1 + st + brn, nullptr, 16)) : 0xD3Cu;
        uint32_t xa2[4] = {}, xf2[4] = {};
        const int nx2 = dissidia_tagteam_extra_actors(xa2, xf2);
        if (st && xi < nx2 && ok(xa2[xi])) xa2[xi] = r32(xa2[xi] + 0x52Cu);   // ("s<hex offset>": of its status block)
        if (brn && xi < nx2 && ok(xa2[xi])) xa2[xi] = r32(xa2[xi] + ACT_BRAIN);   // ("k<hex offset>": of its CPU brain; not b, a hex digit)
        if (xi < nx2 && ok(xa2[xi]) && xa2[xi] + off != armed) { armed = xa2[xi] + off; ::psp_mem_watch_set(armed); std::fprintf(stderr, "[XWATCH] frame %u: watching %08X (extra %d fighter %08X +%X)\n", frame, armed, xi, xa2[xi], off); }
    }
    Snap& r = g_ring[frame % 64];
    r.frame = frame; r.n = 0;
    for (int i = 0; i < 2; i++) r.rng[i] = r32(RNG_WORDS[i]);
    const uint32_t battle = r32(BATTLE_PTR);
    uint32_t xa[4] = {}, xf[4] = {};
    const int nx = dissidia_tagteam_extra_actors(xa, xf);
    for (int f = 0; f < 2 + nx && f < 6; f++) {
        const uint32_t a = f < 2 ? (ok(battle) ? r32(battle + 56 + 4 * f) : 0) : xa[f - 2];
        r.addr[r.n] = a;
        for (uint32_t o = 0; o < BLOCK_END; o += 4) r.w[r.n][o / 4] = ok(a) ? r32(a + o) : 0;   // (raw: pointers and viewer-only words included, the diff tells them apart)
        const uint32_t br = ok(a) ? r32(a + ACT_BRAIN) : 0; r.baddr[r.n] = br;
        for (uint32_t o = 0; o < BRAIN_LEN; o += 4) r.b[r.n][o / 4] = (ok(br) && ok(br + BRAIN_LEN)) ? r32(br + o) : 0;
        const uint32_t lb = ok(a) ? r32(a + ACT_LOCKBLK) : 0; r.laddr[r.n] = lb;
        for (uint32_t o = 0; o < LB_LEN; o += 4) r.l[r.n][o / 4] = (ok(lb) && ok(lb + LB_LEN)) ? r32(lb + o) : 0;
        const uint32_t dh = ok(a) ? dissidia_tagteam_damage_handler(a) : 0, st = ok(a) ? r32(a + 0x52Cu) : 0; r.haddr[r.n] = dh;   // the damage handler (break state, its timers), then the status block at 0x340
        for (uint32_t o = 0; o < 0x380u; o += 4) r.h[r.n][o / 4] = o < 0x310u ? (ok(dh) ? r32(dh + o) : 0) : (o >= 0x340u && o < 0x36Cu && ok(st)) ? r32(st + o - 0x340u) : 0;
        r.n++;
    }
    r.cam_at = dissidia_camera_manager();
    for (uint32_t o = 0; o < CAM_LEN; o += 4) r.cam[o / 4] = (ok(r.cam_at) && ok(r.cam_at + CAM_LEN)) ? r32(r.cam_at + o) : 0;
}
void ring_frame(uint32_t frame) {
    if (!ring_on()) return;
    ::g_mem_watch_tag = frame;
    if (const char* lw = ENV_HOT("PSPRECOMP_NETSYNC_LBWATCH")) {   // "<slot>:<hex offset>": watch that word of the slot fighter's lock block (re-armed when the block changes)
        static uint32_t armed = 0; const int sl = std::atoi(lw) & 1; const char* c = std::strchr(lw, ':'); const uint32_t off = c ? static_cast<uint32_t>(std::strtoul(c + 1, nullptr, 16)) : 0x280u;
        const uint32_t bt = r32(BATTLE_PTR), a = ok(bt) ? r32(bt + 56 + 4 * sl) : 0, lb = ok(a) ? r32(a + ACT_LOCKBLK) : 0;
        if (ok(lb) && lb + off != armed) { armed = lb + off; ::psp_mem_watch_set(armed); std::fprintf(stderr, "[LBWATCH] frame %u: watching %08X (slot %d lock block %08X +%X)\n", frame, armed, sl, lb, off); }
    }
    if (const char* aw = ENV_HOT("PSPRECOMP_NETSYNC_ACTWATCH")) {   // "<slot>:<hex offset>:<from frame>": watch that word of the slot fighter from that lock-step frame on (re-armed when its address changes)
        static uint32_t armed = 0; const int sl = std::atoi(aw) & 1; const char* c = std::strchr(aw, ':'); const uint32_t off = c ? static_cast<uint32_t>(std::strtoul(c + 1, nullptr, 16)) : 0x3C4u;
        const char* c2 = c ? std::strchr(c + 1, ':') : nullptr; const uint32_t from = c2 ? static_cast<uint32_t>(std::strtoul(c2 + 1, nullptr, 0)) : 0u;
        const uint32_t bt = r32(BATTLE_PTR), a = ok(bt) ? r32(bt + 56 + 4 * sl) : 0;
        if (frame >= from && ok(a) && a + off != armed) { armed = a + off; ::psp_mem_watch_set(armed); std::fprintf(stderr, "[ACTWATCH] frame %u: watching %08X (slot %d fighter %08X +%X)\n", frame, armed, sl, a, off); }
    }
    {   // [D00LOG] (WIDE only, rate-limited): every word of each fighter's +0xD04..+0xDFF block that changes, with the frame, so a desync there is dated and its word named on each copy
        static uint32_t prev[6][0xFC / 4]; static uint32_t pa[6]; static int logged = 0;
        const uint32_t bt2 = r32(BATTLE_PTR); uint32_t xa3[4] = {}, xf3[4] = {};
        const int nx3 = dissidia_tagteam_extra_actors(xa3, xf3);
        for (int f = 0; f < 2 + nx3 && f < 6; f++) {
            const uint32_t a = f < 2 ? (ok(bt2) ? r32(bt2 + 56 + 4 * f) : 0) : xa3[f - 2];
            if (!ok(a)) continue;
            for (uint32_t o = 4; o < 0x100; o += 4) {
                const uint32_t v = r32(a + 0xD00 + o);
                if (pa[f] == a && v != prev[f][(o - 4) / 4] && (o < 8 || o >= 0x38) && logged < 400) { logged++; std::fprintf(stderr, "[D00LOG] frame %u fighter %d %08X +%03X: %08X -> %08X (+180 %08X +3C6 %08X +D00 %08X)\n", frame, f, a, 0xD00 + o, prev[f][(o - 4) / 4], v, r32(a + 0x180), r32(a + 0x3C4), r32(a + 0xD00)); }
                prev[f][(o - 4) / 4] = v;
            }
            pa[f] = a;
        }
    }
    if (frame == 0) g_ring_dumped = false;
    ring_capture(frame);
    if (const char* df = ENV_HOT("PSPRECOMP_NETSYNC_DUMPFRAME")) {   // dump frames N-2..N of THIS copy once (a copy that sees no mismatch itself, to diff against the one that does)
        static bool done = false; const uint32_t n = static_cast<uint32_t>(std::strtoul(df, nullptr, 0));
        if (!done && frame == n + 1) { done = true; for (uint32_t back = 3; back-- > 0;) dump_snap(n - back, frame); }
    }
    const uint32_t bad = psp_netplay_first_mismatch();
    if (g_ring_dumped || bad == 0xFFFFFFFFu) return;
    g_ring_dumped = true;
    for (uint32_t back = 3; back-- > 0;) {   // the first mismatching frame and the two before it
    const uint32_t fr = bad >= back ? bad - back : bad;
    if (back && fr == bad) continue;
    dump_snap(fr, frame);
    }
}
void dump_snap(uint32_t bad, uint32_t frame) {
    const Snap& b = g_ring[bad % 64];
    if (b.frame != bad) { std::fprintf(stderr, "[NETDUMPX] frame=%u not in the ring any more (now %u)\n", bad, frame); return; }
    std::fprintf(stderr, "[NETDUMPX] frame=%u rng %08X %08X fighters %d\n", bad, b.rng[0], b.rng[1], b.n);
    for (int f = 0; f < b.n; f++)
        for (uint32_t o = 0; o < BLOCK_END; o += BLOCK) {
            std::string line; char t[12];
            for (uint32_t i = 0; i < BLOCK; i += 4) { std::snprintf(t, sizeof t, " %08X", b.w[f][(o + i) / 4]); line += t; }
            std::fprintf(stderr, "[NETDUMPX] frame=%u fighter=%d addr=%08X block=%03X%s\n", bad, f, b.addr[f], o, line.c_str());
        }
    for (int f = 0; f < b.n; f++)
        for (uint32_t o = 0; o < BRAIN_LEN; o += BLOCK) {
            std::string line; char t[12];
            for (uint32_t i = 0; i < BLOCK; i += 4) { std::snprintf(t, sizeof t, " %08X", b.b[f][(o + i) / 4]); line += t; }
            std::fprintf(stderr, "[NETDUMPX] frame=%u fighter=%d addr=%08X block=B%03X%s\n", bad, f, b.baddr[f], o, line.c_str());
        }
    for (int f = 0; f < b.n; f++)
        for (uint32_t o = 0; o < LB_LEN; o += BLOCK) {
            std::string line; char t[12];
            for (uint32_t i = 0; i < BLOCK; i += 4) { std::snprintf(t, sizeof t, " %08X", b.l[f][(o + i) / 4]); line += t; }
            std::fprintf(stderr, "[NETDUMPX] frame=%u fighter=%d addr=%08X block=A%03X%s\n", bad, f, b.laddr[f], o, line.c_str());
        }
    for (int f = 0; f < b.n; f++) {
        std::string line; char t[12]; for (uint32_t w : b.h[f]) { std::snprintf(t, sizeof t, " %08X", w); line += t; }
        std::fprintf(stderr, "[NETDUMPX] frame=%u fighter=%d addr=%08X block=D000%s\n", bad, f, b.haddr[f], line.c_str());
    }
    for (uint32_t o = 0; o < CAM_LEN; o += BLOCK) {   // the camera manager (fighter=9)
        std::string line; char t[12];
        for (uint32_t i = 0; i < BLOCK; i += 4) { std::snprintf(t, sizeof t, " %08X", b.cam[(o + i) / 4]); line += t; }
        std::fprintf(stderr, "[NETDUMPX] frame=%u fighter=9 addr=%08X block=C%03X%s\n", bad, b.cam_at, o, line.c_str());
    }
}

}  // namespace
namespace {
// ---- desync exchange + host patch ("resync") ----
// On a mismatch each machine broadcasts the differing fields' 256-byte blocks for that frame and the two before ('RX',
// channel CH_RESYNC) and logs all versions ([NETDUMP]). The host plans a patch ('RP', frame now + 2 x input delay + 4)
// and sends its bytes ('RD'); members copy only hashed words, never guest pointers ([RESYNC]). A failed patch is
// retried wider; no full resync yet.
//
// PSPRECOMP_NETSYNC_EXCHANGE=0 / _PATCH=0 / _FULLRESYNC=0 turn a part off.
// PSPRECOMP_NETSYNC_TEST_CORRUPT=<frame>:<fighter>:<hex word offset>[:<every n frames>] flips bits on THIS copy only.
constexpr uint16_t CH_RESYNC = 5;
bool rs_env(const char* n) { const char* e = std::getenv(n); return !(e && e[0] == '0'); }
struct RawSnap { uint32_t frame = 0xFFFFFFFFu; int n = 0; uint32_t addr[6] = {}; uint32_t w[6][BLOCK_END / 4]; };
RawSnap g_raw[16];
struct RsChunk { uint8_t rf; uint16_t off, len, name; };
struct RsPlan { uint32_t id = 0, fp = 0; std::vector<RsChunk> ch; std::vector<std::vector<uint8_t>> data; bool have_data = false, applied = false, result_done = false, sent_d = false; int resent = 0; int resent_p = 0; uint32_t bad_seen = 0; };
RsPlan g_plan; uint32_t g_plan_seq = 0; int64_t g_last_plan_ms = 0, g_last_x_ms = 0; int g_x_events = 0;
std::vector<uint16_t> g_patch_fields; int g_patch_fails = 0; int64_t g_fail_t[3] = {0, 0, 0}; bool g_widen = false, g_full_logged = false;
std::vector<uint64_t> g_logged_local;   // (frame, rf, off) keys whose local line was logged
int64_t rs_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string rs_mac(const uint8_t* m) { char b[24]; std::snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]); return b; }
uint32_t rs_live_addr(int rf) {
    const uint32_t bt = r32(BATTLE_PTR);
    if (rf < 2) return ok(bt) ? r32(bt + 56 + 4 * rf) : 0;
    uint32_t xa[4] = {}, xf[4] = {};
    const int nx = dissidia_tagteam_extra_actors(xa, xf);
    return (rf - 2 < nx) ? xa[rf - 2] : 0;
}
void raw_fill(uint32_t frame) {
    RawSnap& r = g_raw[frame % 16]; r.frame = frame; r.n = 0;
    const int nf = wide_on() ? 6 : 2;
    uint32_t xa[4] = {}, xf[4] = {}; const int nx = wide_on() ? dissidia_tagteam_extra_actors(xa, xf) : 0;
    const uint32_t bt = r32(BATTLE_PTR);
    for (int f = 0; f < nf && f < 2 + nx; f++) {
        const uint32_t a = f < 2 ? (ok(bt) ? r32(bt + 56 + 4 * f) : 0) : xa[f - 2];
        r.addr[f] = a;
        for (uint32_t o = 0; o < BLOCK_END; o += 4) r.w[f][o / 4] = ok(a) ? r32(a + o) : 0;
        r.n = f + 1;
    }
}
// hash field index -> the ring fighter and byte range it covers (false: not a plain fighter struct range: gauges, brains, lock blocks, rng)
bool field_range(int idx, int* rf, uint32_t* lo, uint32_t* hi) {
    if (idx >= 1 && idx < 1 + 2 * PER_FIGHTER) {
        const int f = (idx - 1) / PER_FIGHTER, i = (idx - 1) % PER_FIGHTER;
        *rf = f;
        if (i < k_nf) { *lo = k_fighter_fields[i].off & ~(BLOCK - 1); *hi = *lo + BLOCK; return true; }
        if (i < k_nf + 2) return false;
        *lo = BLOCK_START + (i - k_nf - 2) * BLOCK; *hi = *lo + BLOCK; return true;
    }
    const int e0 = 1 + 2 * PER_FIGHTER + 12;
    if (idx >= e0 && idx < e0 + NEXTRA * PER_EXTRA) {
        const int x = (idx - e0) / PER_EXTRA, i = (idx - e0) % PER_EXTRA;
        *rf = 2 + x;
        if (i >= 1 && i < 1 + k_nxf) { *lo = k_extra_fields[i - 1].off & ~(BLOCK - 1); *hi = *lo + BLOCK; return true; }
        const int p = i - 1 - k_nxf;
        if (p >= 0 && p < XPARTS) { *lo = p * (BLOCK_END / XPARTS); *hi = *lo + BLOCK_END / XPARTS; return true; }
    }
    return false;
}
// Special single-word chunks (patch only, not in the exchange): off 0xC000 = the battle clock (battle +96), 0x8000 | 0x18 / 0x1C = the fighter's assist gauge / bar (status object at fighter +0x52C)
bool special_chunk(int idx, RsChunk* c) {
    if (idx == 0) { *c = {0, 0xC000, 4, 0}; return true; }
    if (idx >= 1 && idx < 1 + 2 * PER_FIGHTER) { const int f = (idx - 1) / PER_FIGHTER, i = (idx - 1) % PER_FIGHTER; if (i == k_nf || i == k_nf + 1) { *c = {(uint8_t)f, (uint16_t)(0x8000 | (i == k_nf ? 0x18 : 0x1C)), 4, (uint16_t)idx}; return true; } }
    return false;
}
uint32_t chunk_addr(const RsChunk& c) {   // guest address of the chunk's first byte now (0 = not there)
    if (c.off == 0xC000) { const uint32_t bt = r32(BATTLE_PTR); return ok(bt) ? bt + 96 : 0; }
    const uint32_t a = rs_live_addr(c.rf);
    if (!ok(a)) return 0;
    if (c.off & 0x8000) { const uint32_t g = r32(a + 0x52C); return ok(g) ? g + (c.off & 0xFF) : 0; }
    return a + c.off;
}
void add_chunks(const uint16_t* fields, int n, std::vector<RsChunk>& out) {
    for (int i = 0; i < n; i++) {
        int rf; uint32_t lo, hi; RsChunk sc;
        if (special_chunk(fields[i], &sc)) { bool dup = false; for (const RsChunk& c : out) if (c.rf == sc.rf && c.off == sc.off) dup = true; if (!dup && out.size() < 48) out.push_back(sc); continue; }
        if (!field_range(fields[i], &rf, &lo, &hi)) continue;
        for (uint32_t o = lo; o < hi; o += BLOCK) {
            const uint16_t len = (uint16_t)std::min<uint32_t>(BLOCK, hi - o);
            bool dup = false; for (const RsChunk& c : out) if (c.rf == rf && c.off == o) dup = true;
            if (!dup && out.size() < 48) out.push_back({(uint8_t)rf, (uint16_t)o, len, fields[i]});
        }
    }
}
void rs_send(const std::vector<uint8_t>& b) { static const uint8_t all[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff}; psp_adhoc_side_send(all, CH_RESYNC, b.data(), (int)b.size()); }
void rs_put32(std::vector<uint8_t>& b, uint32_t v) { for (int k = 0; k < 4; k++) b.push_back((uint8_t)(v >> (8 * k))); }
void rs_put16(std::vector<uint8_t>& b, uint16_t v) { b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8)); }
uint32_t rs_get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t rs_get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
// [NETDUMP] frame F field X [fighter rf +off] local|peer <id>: words, a word that differs from `ref` marked '*'
void log_chunk(uint32_t frame, int name, int rf, uint32_t off, const uint32_t* w, int nw, const char* who, const uint32_t* ref) {
    std::string line; char t[16];
    for (int i = 0; i < nw; i++) { std::snprintf(t, sizeof t, ref && ref[i] != w[i] ? " *%08X" : " %08X", w[i]); line += t; }
    std::fprintf(stderr, "[NETDUMP] frame %u field %s fighter %d +0x%03X %s:%s\n", frame, (name >= 0 && name < NVALUES && g_names[name]) ? g_names[name] : "?", rf, off, who, line.c_str());
}
void send_exchange(const PspNetMismatch& ev) {
    std::vector<RsChunk> ch; add_chunks(ev.fields, ev.count, ch);
    int sent = 0;
    for (uint32_t back = 3; back-- > 0;) {
        if (ev.frame < back) continue;
        const uint32_t fr = ev.frame - back; const RawSnap& r = g_raw[fr % 16];
        if (r.frame != fr) continue;
        for (const RsChunk& c : ch) {
            if (c.rf >= r.n || c.off >= 0x8000) continue;
            std::vector<uint8_t> b = {'R', 'X', 1}; rs_put32(b, fr); b.push_back(c.rf); rs_put16(b, c.off); rs_put16(b, c.len); rs_put16(b, c.name); rs_put32(b, r.addr[c.rf]);
            const uint8_t* p = reinterpret_cast<const uint8_t*>(&r.w[c.rf][c.off / 4]); b.insert(b.end(), p, p + c.len);
            rs_send(b); sent++;
            const uint64_t key = ((uint64_t)fr << 24) | ((uint64_t)c.rf << 16) | c.off;
            if (std::find(g_logged_local.begin(), g_logged_local.end(), key) == g_logged_local.end()) { g_logged_local.push_back(key); log_chunk(fr, c.name, c.rf, c.off, &r.w[c.rf][c.off / 4], c.len / 4, "local", nullptr); }
        }
    }
    std::fprintf(stderr, "[NETDUMP] frame %u: sent %d raw block(s) of %d differing field(s) to every peer (mismatch vs %s)\n", ev.frame, sent, ev.count, rs_mac(ev.mac).c_str());
}
void on_exchange(const uint8_t* src, const uint8_t* d, int n) {
    if (n < 18 + 4) return;
    const uint32_t fr = rs_get32(d + 3); const int rf = d[7]; const uint16_t off = rs_get16(d + 8), len = rs_get16(d + 10), name = rs_get16(d + 12);
    if (len == 0 || len > BLOCK || (len & 3) || n < 18 + len || off + len > BLOCK_END || rf >= 6) return;
    uint32_t w[BLOCK / 4]; std::memcpy(w, d + 18, len);
    const RawSnap& r = g_raw[fr % 16];
    const bool have = r.frame == fr && rf < r.n;
    const uint64_t key = ((uint64_t)fr << 24) | ((uint64_t)rf << 16) | off;
    if (have && std::find(g_logged_local.begin(), g_logged_local.end(), key) == g_logged_local.end()) { g_logged_local.push_back(key); log_chunk(fr, name, rf, off, &r.w[rf][off / 4], len / 4, "local", nullptr); }
    log_chunk(fr, name, rf, off, w, len / 4, ("peer " + rs_mac(src)).c_str(), have ? &r.w[rf][off / 4] : nullptr);
}
// copy the host's chunk into the live fighter: unmasked words only, never a pointer; returns the number of words changed
int apply_chunk(const RsChunk& c, const uint8_t* host) {
    if (c.off >= 0x8000) { const uint32_t at = chunk_addr(c); uint32_t hv; std::memcpy(&hv, host, 4); if (!at || r32(at) == hv) return 0; gw_memcpy(g_ram, g_ram + psp_off(at), &hv, 4); return 1; }
    const uint32_t a = rs_live_addr(c.rf); if (!ok(a)) return 0;
    int changed = 0;
    for (uint32_t i = 0; i < c.len; i += 4) {
        const uint32_t off = c.off + i, mask = viewer_mask(off); if (!mask) continue;
        uint32_t hv; std::memcpy(&hv, host + i, 4); const uint32_t lv = r32(a + off);
        if (rbt::fighter_ptr(off, hv) || rbt::fighter_ptr(off, lv)) continue;
        const uint32_t nv = (lv & ~mask) | (hv & mask);
        if (nv != lv) { gw_memcpy(g_ram, g_ram + psp_off((a + off)), &nv, 4); changed++; }
    }
    return changed;
}
void send_plan(const RsPlan& p) {
    std::vector<uint8_t> b = {'R', 'P', 1}; rs_put32(b, p.id); rs_put32(b, p.fp); rs_put16(b, (uint16_t)p.ch.size());
    for (const RsChunk& c : p.ch) { b.push_back(c.rf); rs_put16(b, c.off); rs_put16(b, c.len); rs_put16(b, c.name); }
    rs_send(b);
}
void send_data(const RsPlan& p) {
    for (size_t i = 0; i < p.ch.size(); i++) { std::vector<uint8_t> b = {'R', 'D', 1}; rs_put32(b, p.id); rs_put16(b, (uint16_t)i); b.insert(b.end(), p.data[i].begin(), p.data[i].end()); rs_send(b); }
}
// A piece as add_chunks makes it: one word by itself, or a part of a fighter's block.
bool chunk_ok(const RsChunk& c) { return c.off >= 0x8000 ? c.len == 4 : c.len && c.len <= BLOCK && !(c.len & 3) && c.off + c.len <= BLOCK_END; }
void rs_pump(uint32_t frame) {
    uint8_t src[6], buf[0x1000]; int n;
    while ((n = psp_adhoc_side_recv(CH_RESYNC, src, buf, sizeof buf)) >= 0) {
        if (n < 3 || buf[0] != 'R' || buf[2] != 1) continue;
        if (buf[1] == 'X') { on_exchange(src, buf, n); continue; }
        if (buf[1] == 'P' && n >= 13) {
            const uint32_t id = rs_get32(buf + 3), fp = rs_get32(buf + 7); const int cnt = rs_get16(buf + 11);
            if (id == g_plan.id || n < 13 + 7 * cnt || cnt > 48 || dissidia_tagteam_roster_host()) continue;
            RsPlan p; p.id = id; p.fp = fp;
            for (int i = 0; i < cnt; i++) { const uint8_t* q = buf + 13 + 7 * i; p.ch.push_back({q[0], rs_get16(q + 1), rs_get16(q + 3), rs_get16(q + 5)}); }
            if (!std::all_of(p.ch.begin(), p.ch.end(), chunk_ok)) continue;
            p.data.assign(p.ch.size(), {});
            g_plan = std::move(p);
            std::fprintf(stderr, "[RESYNC] plan %u from %s: patch at frame %u (now %u), %d chunk(s)%s\n", id, rs_mac(src).c_str(), fp, frame, cnt, fp <= frame ? " - TOO LATE" : "");
            continue;
        }
        if (buf[1] == 'D' && n >= 9) {
            const uint32_t id = rs_get32(buf + 3); const size_t i = rs_get16(buf + 7);
            if (id != g_plan.id || i >= g_plan.ch.size() || g_plan.applied || n < 9 + g_plan.ch[i].len) continue;
            g_plan.data[i].assign(buf + 9, buf + 9 + g_plan.ch[i].len);
            g_plan.have_data = true;
        }
    }
}
bool plan_complete(const RsPlan& p) { for (const auto& d : p.data) if (d.empty()) return false; return !p.data.empty(); }
void rs_frame_start(uint32_t frame) {   // before the frame's hash: pump, apply / send the patch
    static const bool x_on = rs_env("PSPRECOMP_NETSYNC_EXCHANGE"), p_on = rs_env("PSPRECOMP_NETSYNC_PATCH"), f_on = rs_env("PSPRECOMP_NETSYNC_FULLRESYNC");
    if (!x_on && !p_on) return;
    if (!psp_netplay_sync_check()) return;
    rs_pump(frame);
    const bool host = dissidia_tagteam_roster_host();
    if (g_plan.id && g_plan.fp == frame && !g_plan.applied) {
        if (host) {   // our own bytes at the start of frame Fp go out (again on the next frames), nothing is changed here
            if (!g_plan.sent_d) {
                for (size_t i = 0; i < g_plan.ch.size(); i++) { const RsChunk& c = g_plan.ch[i]; const uint32_t a = chunk_addr(c); g_plan.data[i].assign(c.len, 0); if (a) for (uint32_t k = 0; k < c.len; k += 4) { const uint32_t v = r32(a + k); std::memcpy(&g_plan.data[i][k], &v, 4); } }
                g_plan.sent_d = true; send_data(g_plan);
                std::fprintf(stderr, "[RESYNC] plan %u: host sent its copy of %zu chunk(s) for frame %u\n", g_plan.id, g_plan.ch.size(), frame);
            }
            g_plan.applied = true;
        } else {
            const int64_t t0 = rs_ms();
            while (!plan_complete(g_plan) && rs_ms() - t0 < 800) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); rs_pump(frame); }
            if (!plan_complete(g_plan)) std::fprintf(stderr, "[RESYNC] plan %u: the host's data did not arrive within 800 ms: frame %u NOT patched\n", g_plan.id, frame);
            else {
                int words = 0; for (size_t i = 0; i < g_plan.ch.size(); i++) words += apply_chunk(g_plan.ch[i], g_plan.data[i].data());
                std::fprintf(stderr, "[RESYNC] plan %u: patch applied at frame %u: %zu chunk(s), %d word(s) changed (waited %lld ms)\n", g_plan.id, frame, g_plan.ch.size(), words, (long long)(rs_ms() - t0));
            }
            g_plan.applied = true;
        }
    } else if (g_plan.id && !host && !g_plan.applied && g_plan.fp < frame) { g_plan.applied = true; std::fprintf(stderr, "[RESYNC] plan %u: frame %u already passed (now %u): NOT patched\n", g_plan.id, g_plan.fp, frame); }
    if (host && g_plan.id && g_plan.sent_d && g_plan.resent < 3 && frame > g_plan.fp) { g_plan.resent++; send_data(g_plan); }
    if (host && g_plan.id && frame < g_plan.fp && g_plan.resent_p < 4) { g_plan.resent_p++; send_plan(g_plan); }
    // the patch's result: the first NETSYNC mismatch of a frame >= Fp means it did not hold
    PspNetMismatch ev;
    while (psp_netplay_take_mismatch(&ev)) {
        const int64_t now = rs_ms();
        if (x_on && g_x_events < 12 && now - g_last_x_ms >= 1000) { g_last_x_ms = now; g_x_events++; send_exchange(ev); }
        if (!host && g_plan.id && g_plan.applied && !g_plan.result_done && ev.frame >= g_plan.fp) { g_plan.result_done = true; std::fprintf(stderr, "[RESYNC] plan %u: patch frame %u did NOT hold on this machine: frame %u differs again (%d field(s))\n", g_plan.id, g_plan.fp, ev.frame, ev.count); }
        if (!host || !p_on) continue;
        if (g_plan.id && !g_plan.result_done && ev.frame < g_plan.fp) continue;   // still the old split (before the patch frame)
        if (g_plan.id && !g_plan.result_done) {
            g_plan.result_done = true; g_patch_fails++;
            for (int i = 2; i > 0; i--) g_fail_t[i] = g_fail_t[i - 1];
            g_fail_t[0] = now;
            std::fprintf(stderr, "[RESYNC] plan %u: patch frame %u did NOT hold: frame %u differs again (%d field(s)); failures %d\n", g_plan.id, g_plan.fp, ev.frame, ev.count, g_patch_fails);
            if (g_fail_t[2] && now - g_fail_t[2] < 5000) {
                g_widen = true;
                if (!g_full_logged) { g_full_logged = true; std::fprintf(stderr, "[RESYNC] full: 3 patches failed within %lld ms: a full resync (compressed RAM snapshot) is %s; widening the patch to every block of both fighters instead\n", (long long)(now - g_fail_t[2]), f_on ? "NOT built in this version" : "off (PSPRECOMP_NETSYNC_FULLRESYNC=0)"); }
            }
        }
        if (g_plan.id && !g_plan.result_done) continue;
        if (now - g_last_plan_ms < 1000) continue;   // at most one plan a second
        for (int i = 0; i < ev.count; i++) if (std::find(g_patch_fields.begin(), g_patch_fields.end(), ev.fields[i]) == g_patch_fields.end()) g_patch_fields.push_back(ev.fields[i]);
        std::vector<uint16_t> fl = g_patch_fields;
        if (g_widen) { for (int f = 0; f < 2; f++) for (int b = 0; b < BLOCKS; b++) fl.push_back((uint16_t)(1 + f * PER_FIGHTER + k_nf + 2 + b)); }
        RsPlan p; p.id = ++g_plan_seq; p.fp = frame + 2 * psp_netplay_input_delay() + 4; add_chunks(fl.data(), (int)fl.size(), p.ch);
        if (p.ch.empty()) { std::fprintf(stderr, "[RESYNC] mismatch at frame %u: none of its %d field(s) is a patchable fighter block\n", ev.frame, ev.count); continue; }
        p.data.assign(p.ch.size(), {}); g_last_plan_ms = now; g_plan = std::move(p);
        std::fprintf(stderr, "[RESYNC] plan %u: mismatch at frame %u (%d field(s), first %s): host patches frame %u, %zu chunk(s)\n", g_plan.id, ev.frame, ev.count, ev.count ? g_names[ev.fields[0]] : "?", g_plan.fp, g_plan.ch.size());
        send_plan(g_plan); g_plan.resent_p = 1;
    }
    static const uint32_t hold = std::max(30u, 6u * static_cast<uint32_t>(psp_netplay_check_every()));   // 6 checks, or 30 frames
    if (g_plan.id && g_plan.applied && !g_plan.result_done && frame >= g_plan.fp + hold) {
        g_plan.result_done = true; g_patch_fails = 0; g_widen = false; g_patch_fields.clear();
        std::fprintf(stderr, "[RESYNC] plan %u: result OK: NETSYNC matches for the %u frames after patch frame %u\n", g_plan.id, hold, g_plan.fp);
    }
}
void rs_test_corrupt(uint32_t frame) {
    static const char* e = ENV_HOT("PSPRECOMP_NETSYNC_TEST_CORRUPT"); if (!e) return;
    unsigned fr = 0, fi = 0, off = 0, every = 0;
    if (std::sscanf(e, "%u:%u:%x:%u", &fr, &fi, &off, &every) < 3) return;
    if (frame < fr || (frame != fr && (!every || (frame - fr) % every))) return;
    const uint32_t a = rs_live_addr(fi); if (!ok(a)) return;
    const uint32_t v = r32(a + off) ^ 0x00400000u; gw_memcpy(g_ram, g_ram + psp_off((a + off)), &v, 4);
    std::fprintf(stderr, "[RESYNC] TEST_CORRUPT: frame %u fighter %u +0x%X flipped (this copy only)\n", frame, fi, off);
}
void rs_reset() { g_plan = RsPlan(); g_plan_seq = 0; g_patch_fields.clear(); g_patch_fails = 0; g_widen = false; g_full_logged = false; g_x_events = 0; g_last_x_ms = 0; g_last_plan_ms = 0; g_logged_local.clear(); for (RawSnap& r : g_raw) r.frame = 0xFFFFFFFFu; for (int64_t& t : g_fail_t) t = 0; }

}  // namespace

// tagteam_net.cpp (the tag battle's own lock-step, which replaces FUN_0890D664 there): a frame was delivered (state = the start of it).
static uint32_t g_ls_frame = 0;
uint32_t dissidia_netplay_ls_frame() { return g_ls_frame; }   // the last delivered lock-step frame (0 = none yet); tagteam.cpp's KOLIST test aid keys on it with PSPRECOMP_TAGTEAM_KOLIST_LSFRAME=1
void dissidia_netplay_note_rebuild(int slot, uint32_t frame) { const uint32_t bt = r32(BATTLE_PTR), a = ok(bt) ? r32(bt + 56 + 4 * (slot & 1)) : 0; g_rb_addr[slot & 1] = a; g_rb_until[slot & 1] = frame + 2; }
// A rollback's re-simulated frame (tagteam_net.cpp): the frame being simulated, as at its delivery. g_hw_frame too, as
// the delivery sets it: the hashes of a re-simulated frame mask the rebuilt fighter's +0x3C4 by that frame's number,
// not by the newest frame played.
void dissidia_netplay_ls_set(uint32_t frame) { g_ls_frame = frame; g_hw_frame = frame; }
void dissidia_netplay_ls_reset() { rs_reset(); g_ls_frame = 0; g_rb_addr[0] = g_rb_addr[1] = 0; }   // a new lock-step battle starts (tagteam_net.cpp): no delivered frame yet
int psp_dispatch_get_recent_funcs(uint32_t* out, int max);   // runtime psp_dispatch.cpp (needs PSPRECOMP_FUNC_TRACE=1)
// PSPRECOMP_STALL_DUMP=1 (diagnostic, final10b: all five copies stopped delivering frames at 9811 for 35-100 s): a thread logs, once a second while no lock-step frame has been
// delivered for 3 s, the game threads' last function entries (with PSPRECOMP_FUNC_TRACE=1), so the log says where the main thread sits.
static std::atomic<int64_t> g_wd_ms{0}; static std::atomic<uint32_t> g_wd_frame{0};
static int64_t wd_now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void stall_watch_start() {
    static bool started = false; if (started || !ENV_HOT("PSPRECOMP_STALL_DUMP")) return; started = true;
    std::thread([] {
        int64_t last_dump = 0; int dumps = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            const int64_t t = g_wd_ms.load(); if (!t) continue;
            const int64_t el = wd_now() - t;
            if (el < 3000) { last_dump = 0; dumps = 0; continue; }
            if (wd_now() - last_dump < 2000 || dumps >= 12) continue;
            last_dump = wd_now(); dumps++;
            uint32_t f[64]; const int n = psp_dispatch_get_recent_funcs(f, 64);
            std::string l; char b[16]; for (int i = std::max(0, n - 40); i < n; i++) { std::snprintf(b, sizeof b, " %08X", f[i]); l += b; }
            std::fprintf(stderr, "[STALL] no lock-step frame for %.1f s after frame %u; recent functions (oldest first):%s\n", el / 1000.0, g_wd_frame.load(), l.c_str());
        }
    }).detach();
}
// A rollback battle (tagteam_net.cpp): the stall watch only; the check's values are submitted for confirmed frames (rollback.cpp's state after the frame).
void dissidia_netplay_frame_delivered_rb(uint32_t frame) { g_ls_frame = frame; g_hw_frame = frame; stall_watch_start(); g_wd_frame = frame; g_wd_ms = wd_now(); }
// A tag rollback battle checks confirmed frames (values kept by rollback.cpp per pass) and never ran ring_frame, so the
// WIDE dump of the first mismatching frame was missing there. rollback.cpp now captures the raw words after every pass
// of a frame (a re-simulated pass overwrites the guessed one), numbered like the check (frame + 1), and the dump runs
// here once a confirmed frame was found to differ.
void dissidia_netplay_ring_capture(uint32_t frame) { if (ring_on()) ring_capture(frame); }
void dissidia_netplay_submit_confirmed(uint32_t frame, const uint32_t* v, int n) {
    if (psp_netplay_sync_check() && frame % static_cast<uint32_t>(psp_netplay_check_every()) == 0) psp_netplay_submit_state(frame, v, n);
    if (!ring_on() || g_ring_dumped) return;
    const uint32_t bad = psp_netplay_first_mismatch();
    if (bad == 0xFFFFFFFFu) return;
    g_ring_dumped = true;
    for (uint32_t back = 3; back-- > 0;) { if (bad < back) continue; dump_snap(bad - back, frame); }
}
void dissidia_netplay_frame_delivered(uint32_t frame) {
    g_ls_frame = frame; g_hw_frame = frame;
    stall_watch_start(); g_wd_frame = frame; g_wd_ms = wd_now();
    if (!g_ram) return;
    // The check's hashes (2 fighters x 4352 words, byte-wise FNV, plus a 339 B packet to everyone) are taken every 10th
    // frame (PSPRECOMP_NETSYNC_EVERY). Every machine uses the frame number, so the compared frames agree; a difference
    // is found late by at most the interval minus one.
    static const uint32_t every = static_cast<uint32_t>(psp_netplay_check_every());
    static double cost_us = 0; static uint32_t cost_n = 0;
    using SC = std::chrono::steady_clock; auto lap = [](SC::time_point& t) { const auto n = SC::now(); const double us = std::chrono::duration<double, std::micro>(n - t).count(); t = n; return us; };
    static double a_rs = 0, a_hash = 0, a_dump = 0, a_raw = 0, a_ring = 0; static uint32_t a_n = 0; static SC::time_point a_t0 = SC::now(); static double w0 = 0; static uint32_t k0 = 0;
    SC::time_point tl = SC::now();
    rs_test_corrupt(frame);
    rs_frame_start(frame);
    a_rs += lap(tl);
    if (psp_netplay_sync_check() && (frame % every) != 0) dump_start(frame);
    else if (psp_netplay_sync_check()) {
        const auto t0 = std::chrono::steady_clock::now();
        uint32_t vals[NVALUES]; const int n = collect(vals); psp_netplay_submit_state(frame, vals, n); dump_start(frame);
        cost_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        if (++cost_n >= 300) { std::fprintf(stderr, "[NETSYNC] cost: %.0f us per checked frame (every %u frame(s), %u checked)\n", cost_us / cost_n, every, cost_n); cost_us = 0; cost_n = 0; }
    }
    a_hash += lap(tl);
    if (g_dump_blocks) dump_blocks(frame);
    a_dump += lap(tl);
    raw_fill(frame);
    a_raw += lap(tl);
    ring_frame(frame);
    a_ring += lap(tl);
    a_n++;
    // [ONLINEPROF] (timing only, every 30 s of an online lock-step battle): per delivered frame the lock-step wait for
    // a peer's input (sleep loop in tagteam_net.cpp), the resync pump / patch, the NETSYNC hash + submit, the block
    // dump, the raw snapshot (resync data) and the state ring; compare with the PERF line's logic avg (it includes the
    // wait).
    if (std::chrono::duration<double>(SC::now() - a_t0).count() >= 30.0) {
        static const bool off = ENV_HOT("PSPRECOMP_ONLINEPROF") && ENV_HOT("PSPRECOMP_ONLINEPROF")[0] == '0';
        extern double g_ls_wait_us; extern uint32_t g_ls_waits;
        if (!off && a_n) std::fprintf(stderr, "[ONLINEPROF] %u frames in 30 s: lockstep wait %.2f ms/frame (%u waits, %.2f ms each) | resync pump %.3f hash+submit %.3f dump %.3f raw snapshot %.3f ring %.3f ms/frame\n", a_n, (g_ls_wait_us - w0) / 1000.0 / a_n, g_ls_waits - k0, g_ls_waits > k0 ? (g_ls_wait_us - w0) / 1000.0 / (g_ls_waits - k0) : 0.0, a_rs / 1000.0 / a_n, a_hash / 1000.0 / a_n, a_dump / 1000.0 / a_n, a_raw / 1000.0 / a_n, a_ring / 1000.0 / a_n);
        a_rs = a_hash = a_dump = a_raw = a_ring = 0; a_n = 0; a_t0 = SC::now(); w0 = g_ls_wait_us; k0 = g_ls_waits;
    }
    if (frame == g_perturb_frame) perturb();
}
// The state-hash values of a 1-on-1 (or any) battle, for rollback.cpp: the same fields the desync check compares. Returns the count (0 = no battle).
int dissidia_state_values(uint32_t* v, int max) { if (max < NVALUES || !ok(r32(BATTLE_PTR))) return 0; return collect(v); }
const char* dissidia_state_name(int i) { return i >= 0 && i < NVALUES ? g_names[i] : "?"; }
int dissidia_state_max() { return NVALUES; }
void dissidia_netsync_log_build() { log_build(); }   // the rollback link logs this at every battle start (a first mismatch between two kinds of device: which build each ran)

void dissidia_netplay_note_delay(int delay) {
    if (delay == g_shown_delay) return;
    g_shown_delay = delay;
    std::fprintf(stderr, "[NETPLAY] tag lock-step battle: network delay %d frame(s)\n", delay);
}

// The effect-handle pool (FUN_088A7DBC alloc / FUN_088A7E48 free, at *(0x09B4D434): 64 handles of 0x280 bytes, free
// stack at +0xA000, count at +0xA100) is LIFO, and an effect's end callback frees its handle while its owner still
// holds it; the owner polls it next frame (FUN_088A751C: h+204 != 0).
bool dissidia_rb_resim_active();
uint32_t dissidia_ttrb_frame();
char dissidia_rb_line_class(uint32_t guest);
// FUN_089AC3DC(array a0, count a1) releases an array of 36-byte refcounted entries (u16 +0 refcount; at 0 FUN_089AC384
// frees the entry's subtree, which calls 089AC3DC on its own children).
namespace treefree {
constexpr uint32_t FN = 0x089AC3DCu;
FuncPtr g_orig = nullptr;
bool mem(uint32_t a) { return a >= 0x08800000u && a < 0x08000000u + PSP_MEM_SIZE; }   // (the pools reach into the high RAM)
uint16_t r16(uint32_t a) { uint16_t v; std::memcpy(&v, g_ram + psp_off(a), 2); return v; }
void hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t arr = static_cast<uint32_t>(ctx->r[4]); const int32_t cnt = static_cast<int32_t>(ctx->r[5]);
    if (arr && cnt > 0) {
        static int nl = 0;
        const bool bad_cnt = cnt > 4096, bad_arr = !mem(arr) || !mem(arr + 36u * static_cast<uint32_t>(std::min(cnt, 4096)) - 1u);
        int zero = -1; if (!bad_cnt && !bad_arr) for (int i = 0; i < cnt; i++) if (r16(arr + 36u * i) == 0) { zero = i; break; }
        if ((bad_cnt || bad_arr || zero >= 0) && nl++ < 40)
            std::fprintf(stderr, "[TREEFREE] frame %u%s: release of %d entries at %08X%s%s (ra %08X, caller's ra %08X, s0 %08X)\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "",
                         cnt, arr, bad_cnt ? ": count implausible" : bad_arr ? ": array not in RAM" : "", zero >= 0 ? ": an entry's refcount is already 0 (released after its last release)" : "",
                         static_cast<uint32_t>(ctx->r[31]), mem(static_cast<uint32_t>(ctx->r[29]) + 4u) ? r32(static_cast<uint32_t>(ctx->r[29]) + 4u) : 0u, static_cast<uint32_t>(ctx->r[16]));
    }
    g_orig(rdram, ctx);
}
void install() { if (ENV_HOT("PSPRECOMP_TREEFREE_LOG_OFF")) return; if ((g_orig = psp_dispatch_probe_lookup(FN))) psp_dispatch_register(FN, hook); }
}  // namespace treefree
// Diagnostic (PSPRECOMP_FXREC_LOG=1): the effect play records (FUN_088A4D7C start: record +48 end callback, +52 owner
// handle; FUN_088A4FC4 frees a record to its 64-entry stack at *(0x089D6D58)+5120; FUN_088A4EE8(id, record) is the
// effect engine's end call; FUN_088A43EC(record, flags) stops one).
uint32_t fxpool_n();   // (below)
namespace fxrec {
std::set<uint32_t> g_live;   // (live engine instances: start .. free)
FuncPtr g_start = nullptr, g_free = nullptr, g_end = nullptr, g_stop = nullptr;
void line(const char* what, uint32_t rec, uint32_t own, uint32_t ra) {
    std::fprintf(stderr, "[FXREC] f%u%s %s rec %08X owner %08X ra %08X\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", what, rec, own, ra);
}
bool okr(uint32_t a) { return a >= 0x08800000u && a < 0x0A000000u; }
void start(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t own = static_cast<uint32_t>(ctx->r[7]), ra = static_cast<uint32_t>(ctx->r[31]); g_start(rdram, ctx);
    const uint32_t rec = static_cast<uint32_t>(ctx->r[2]); line("start", rec, own, ra);
    if (rec && okr(rec)) g_live.insert(r32(rec + 16));
    if (rec && okr(rec)) { const uint32_t in = r32(rec + 16); if (in >= 0x08800000u && in + 0x160 <= 0x08000000u + PSP_MEM_SIZE)
        std::fprintf(stderr, "[FXREC] f%u%s inst %08X +4 %08X +8 %08X +C %08X +10 %08X %08X %08X +150 %08X +158 %08X h+192 %08X h+200 %08X lines %c%c%c%c%c%c\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "",
                     in, r32(in + 4), r32(in + 8), r32(in + 12), r32(in + 16), r32(in + 20), r32(in + 24), r32(in + 0x150), r32(in + 0x158), r32(own + 192), r32(own + 200),
                     dissidia_rb_line_class(in), dissidia_rb_line_class(in + 64), dissidia_rb_line_class(in + 0x150), dissidia_rb_line_class(in + 0x190), dissidia_rb_line_class(rec), dissidia_rb_line_class(own + 192)); }
    const uint32_t p = r32(0x09B4D434u);   // (the handle pool: another handle still linked to the reused record = a link its end never cleared)
    if (rec && p) for (uint32_t i = 0; i < fxpool_n(); i++) { const uint32_t h = p + i * 0x280u; if (h != own && r32(h + 204) == rec) line("DANGLE: still linked by handle", rec, h, r32(h + 212)); }
}
void fr(uint8_t* rdram, recomp_context* ctx) { const uint32_t rec = static_cast<uint32_t>(ctx->r[4]); if (okr(rec)) g_live.erase(r32(rec + 16)); line("free", rec, okr(rec) ? r32(rec + 52) : 0, static_cast<uint32_t>(ctx->r[31])); g_free(rdram, ctx); }
void end(uint8_t* rdram, recomp_context* ctx) { const uint32_t rec = static_cast<uint32_t>(ctx->r[5]);   // (a0 the engine id, a1 the record)
    line("end", rec, okr(rec) ? r32(rec + 52) : 0, static_cast<uint32_t>(ctx->r[31])); g_end(rdram, ctx); }
void stop(uint8_t* rdram, recomp_context* ctx) { const uint32_t rec = static_cast<uint32_t>(ctx->r[4]); line("stop", rec, okr(rec) ? r32(rec + 52) : 0, static_cast<uint32_t>(ctx->r[31])); g_stop(rdram, ctx); }
FuncPtr g_play = nullptr;   // FUN_088A68FC(handle, ...): a handle starts an effect; its caller names the effect kind (a kind only one copy plays = local-only)
void play(uint8_t* rdram, recomp_context* ctx) {
    char bt[96]; int k = 0, n = 0; const uint32_t sp = static_cast<uint32_t>(ctx->r[29]);   // (a stack scan for code addresses: a rough backtrace)
    for (uint32_t a = sp; a < sp + 768 && n < 6 && a >= 0x08800000u && a + 4 <= 0x08000000u + PSP_MEM_SIZE; a += 4) { const uint32_t v = r32(a); if (v >= 0x08804000u && v < 0x08C00000u && !(v & 3)) { k += std::snprintf(bt + k, sizeof bt - k, " %08X", v); n++; } }
    bt[k] = 0;
    std::fprintf(stderr, "[FXREC] f%u%s play h %08X bt%s\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", (uint32_t)ctx->r[4], bt); g_play(rdram, ctx);
}
FuncPtr g_tind = nullptr;   // FUN_08ACF6B4(indicator, actor): the Target Indicator (indicator +0 its effect handle); logs a handle it creates
void tind(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t ind = static_cast<uint32_t>(ctx->r[4]), act = static_cast<uint32_t>(ctx->r[5]), h0 = okr(ind) ? r32(ind) : 0;
    g_tind(rdram, ctx);
    const uint32_t h1 = okr(ind) ? r32(ind) : 0;
    if (h1 != h0) std::fprintf(stderr, "[FXREC] f%u%s tind actor %08X handle %08X -> %08X\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", act, h0, h1);
}
FuncPtr g_rel = nullptr, g_unrel = nullptr;   // FUN_0894351C / FUN_08943C98(_, obj): +12 bit 0x10000 set / cleared
void bt_of(const recomp_context* ctx, char* bt, size_t n) {
    int k = 0, c = 0; bt[0] = 0; const uint32_t sp = static_cast<uint32_t>(ctx->r[29]);
    for (uint32_t a = sp; a < sp + 256 && c < 5 && a >= 0x08800000u && a + 4 <= 0x08000000u + PSP_MEM_SIZE; a += 4) { const uint32_t v = r32(a); if (v >= 0x08804000u && v < 0x08C00000u && !(v & 3)) { k += std::snprintf(bt + k, n - k, " %08X", v); c++; } }
}
void rel(uint8_t* rdram, recomp_context* ctx) { char bt[64]; bt_of(ctx, bt, sizeof bt); std::fprintf(stderr, "[FXREC] f%u%s set10000 %08X ra %08X bt%s\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", (uint32_t)ctx->r[5], (uint32_t)ctx->r[31], bt); g_rel(rdram, ctx); }
void unrel(uint8_t* rdram, recomp_context* ctx) { char bt[64]; bt_of(ctx, bt, sizeof bt); std::fprintf(stderr, "[FXREC] f%u%s clr10000 %08X ra %08X bt%s\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", (uint32_t)ctx->r[5], (uint32_t)ctx->r[31], bt); g_unrel(rdram, ctx); }
FuncPtr g_iupd = nullptr; std::map<uint32_t, std::pair<uint32_t, bool>> g_iu;   // FUN_0894B48C(_, instance, f12 dt): the engine's per-instance time step; logs skipped frames and dt 0 <-> dt != 0
void iupd(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t in = static_cast<uint32_t>(ctx->r[5]), f = dissidia_ttrb_frame(); const bool z = ctx->f[12] == 0.0f;
    auto it = g_iu.find(in);
    if (it != g_iu.end() && g_live.count(in) && (f > it->second.first + 1 || z != it->second.second))
        std::fprintf(stderr, "[FXREC] f%u%s iupd %08X: last f%u%s, dt %g (t %g)\n", f, dissidia_rb_resim_active() ? " RESIM" : "", in, it->second.first, it->second.second ? " dt0" : "", ctx->f[12], [&] { float t; std::memcpy(&t, g_ram + psp_off(in + 0x15C), 4); return t; }());
    g_iu[in] = {f, z};
    static std::map<uint32_t, std::pair<uint32_t, uint32_t>> fl; const std::pair<uint32_t, uint32_t> now{r32(in + 8), r32(in + 12)};   // (+10 hidden bits, +12 paused, +14 not visible)
    if (g_live.count(in)) { auto [k, fresh] = fl.try_emplace(in, now); if (fresh || k->second != now) { k->second = now; std::fprintf(stderr, "[FXREC] f%u%s iflags %08X +8 %08X +C %08X\n", f, dissidia_rb_resim_active() ? " RESIM" : "", in, now.first, now.second); } }
    g_iupd(rdram, ctx);
}
FuncPtr g_reg = nullptr, g_unreg = nullptr;   // FUN_08941888 / FUN_089418F8: an effect file relocated (offsets to pointers, +12 bit 0x10000) / back to offsets
void reg(uint8_t* rdram, recomp_context* ctx) { std::fprintf(stderr, "[FXREC] f%u%s bank reg a0 %08X a1 %08X a2 %08X ra %08X\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", (uint32_t)ctx->r[4], (uint32_t)ctx->r[5], (uint32_t)ctx->r[6], (uint32_t)ctx->r[31]); g_reg(rdram, ctx); }
void unreg(uint8_t* rdram, recomp_context* ctx) { std::fprintf(stderr, "[FXREC] f%u%s bank unreg a0 %08X a1 %08X a2 %08X ra %08X\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", (uint32_t)ctx->r[4], (uint32_t)ctx->r[5], (uint32_t)ctx->r[6], (uint32_t)ctx->r[31]); g_unreg(rdram, ctx); }
FuncPtr g_halloc = nullptr;   // FUN_08971134(heap, size, ...): the effect engine's heap (+16 bytes used, +28 block table, +36 its entries); 0 = an effect or one of its elements is dropped without a word
void halloc(uint8_t* rdram, recomp_context* ctx) {
    static std::map<uint32_t, uint32_t> peak;
    const uint32_t h = static_cast<uint32_t>(ctx->r[4]), size = static_cast<uint32_t>(ctx->r[5]), ra = static_cast<uint32_t>(ctx->r[31]); g_halloc(rdram, ctx);
    const uint32_t used = r32(h + 16), res = static_cast<uint32_t>(ctx->r[2]); uint32_t& pk = peak[h]; const bool grew = used > pk + 16384u; if (grew) pk = used;
    if (res && !grew) return;
    uint32_t n = 0; const uint32_t tab = r32(h + 28), cap = r32(h + 36);
    if (tab >= 0x08800000u && cap < 65536u) for (uint32_t i = 0; i < cap; i++) n += r32(tab + i * 4) != 0;
    std::fprintf(stderr, "[FXREC] f%u%s heap %08X %s: size %u ra %08X, used %u B (range %08X..%08X), blocks %u of %u\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", h, res ? "peak" : "ALLOC FAILED", size, ra, used, r32(h + 12), r32(h + 8), n, cap);
}
FuncPtr g_elem = nullptr;   // FUN_0894CF98(engine, instance, parent element, node): one element of an effect is created (0 = none)
void elem(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t in = static_cast<uint32_t>(ctx->r[5]), par = static_cast<uint32_t>(ctx->r[6]), node = static_cast<uint32_t>(ctx->r[7]); g_elem(rdram, ctx);
    std::fprintf(stderr, "[FXREC] f%u%s elem inst %08X node %u parent %08X -> %08X\n", dissidia_ttrb_frame(), dissidia_rb_resim_active() ? " RESIM" : "", in, node, par, static_cast<uint32_t>(ctx->r[2]));
}
FuncPtr g_bank = nullptr;   // FUN_08943124(engine, FEP file): an effect file's resources enter the engine's four fixed tables; a full table gives the resource -1 = never drawn
void bank(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t e = static_cast<uint32_t>(ctx->r[4]), fep = static_cast<uint32_t>(ctx->r[5]); g_bank(rdram, ctx);
    static const struct { const char* n; uint32_t tab, cnt, refs; } T[4] = {{"tex", 0xA4, 0x20, 0x30}, {"anm", 0x9C, 0x24, 0x38}, {"mdl", 0xA0, 0x22, 0x34}, {"4th", 0xA8, 0x26, 0x3C}};
    char l[200]; int k = 0; l[0] = 0;
    if (static_cast<uint32_t>(ctx->r[2])) for (const auto& t : T) {
        const uint32_t m = r32(e + t.tab), cap = r32(m + 20), ent = r32(m), cntw = r32(fep + (t.cnt & ~3u)), n = (t.cnt & 2) ? cntw >> 16 : cntw & 0xFFFFu, refs = r32(fep + t.refs); uint32_t used = 0, lost = 0;
        for (uint32_t i = 0; i < cap && i < 8192; i++) used += r32(r32(ent + i * 4)) != 0;
        for (uint32_t i = 0; i < n; i++) lost += r32(r32(refs + i * 4) + 16) == 0xFFFFFFFFu;
        k += std::snprintf(l + k, sizeof l - k, " %s %u/%u (file %u, lost %u)", t.n, used, cap, n, lost);
    }
    std::fprintf(stderr, "[FXREC] bank load %08X -> %08X:%s\n", fep, static_cast<uint32_t>(ctx->r[2]), l);
}
void install() {
    if (!ENV_HOT("PSPRECOMP_FXREC_LOG")) return;
    if ((g_bank = psp_dispatch_probe_lookup(0x08943124u))) psp_dispatch_register(0x08943124u, bank);
    if ((g_elem = psp_dispatch_probe_lookup(0x0894CF98u))) psp_dispatch_register(0x0894CF98u, elem);
    if ((g_halloc = psp_dispatch_probe_lookup(0x08971134u))) psp_dispatch_register(0x08971134u, halloc);
    if ((g_tind = dissidia_ovl_battle_lookup(0x08ACF6B4u))) psp_dispatch_register(0x08ACF6B4u, tind); else std::fprintf(stderr, "[FXREC] 08ACF6B4 not found\n");
    if ((g_rel = psp_dispatch_probe_lookup(0x0894351Cu))) psp_dispatch_register(0x0894351Cu, rel);
    if ((g_unrel = psp_dispatch_probe_lookup(0x08943C98u))) psp_dispatch_register(0x08943C98u, unrel);
    if ((g_iupd = psp_dispatch_probe_lookup(0x0894B48Cu))) psp_dispatch_register(0x0894B48Cu, iupd);
    if ((g_play = psp_dispatch_probe_lookup(0x088A68FCu))) psp_dispatch_register(0x088A68FCu, play);
    if ((g_reg = psp_dispatch_probe_lookup(0x08941888u))) psp_dispatch_register(0x08941888u, reg);
    if ((g_unreg = psp_dispatch_probe_lookup(0x089418F8u))) psp_dispatch_register(0x089418F8u, unreg);
    if ((g_start = psp_dispatch_probe_lookup(0x088A4D7Cu))) psp_dispatch_register(0x088A4D7Cu, start);
    if ((g_free = psp_dispatch_probe_lookup(0x088A4FC4u))) psp_dispatch_register(0x088A4FC4u, fr);
    if ((g_end = psp_dispatch_probe_lookup(0x088A4EE8u))) psp_dispatch_register(0x088A4EE8u, end);
    if ((g_stop = psp_dispatch_probe_lookup(0x088A43ECu))) psp_dispatch_register(0x088A43ECu, stop);
}
}  // namespace fxrec
// [FXREC] flags: live instances whose +8 / +12 bit 0x10000 is set (called at a re-simulation's begin and end)
void dissidia_fxrec_flags(const char* when) {
    static const bool on = ENV_HOT("PSPRECOMP_FXREC_LOG") != nullptr; if (!on) return;
    int n8 = 0, nc = 0; std::string l; char b[40];
    for (uint32_t in : fxrec::g_live) { if (in < 0x08800000u || in + 16 > 0x08000000u + PSP_MEM_SIZE) continue; const bool a = r32(in + 8) & 0x10000u, c = r32(in + 12) & 0x10000u; n8 += a; nc += c; if ((a || c) && l.size() < 200) { std::snprintf(b, sizeof b, " %08X:%X/%X", in, r32(in + 8), r32(in + 12)); l += b; } }
    std::fprintf(stderr, "[FXREC] f%u flags %s: %zu live, +8 bit %d, +C bit %d%s\n", dissidia_ttrb_frame(), when, fxrec::g_live.size(), n8, nc, l.c_str());
}
// The effect cull test FUN_088A6DA0(handle, view) runs every frame for every playing effect against the LOCAL camera (frustum test FUN_08882CBC). Out
// of view it clears the effect's visible flag (FUN_088A4894: instance +14) and, for a kind that says so (h+192 -> +232 +16 == 2), hides it (FUN_088A47E4:
// +10 bit 0, so the per-instance step FUN_0894B48C returns early and the "ended" flag waits) and pauses it
//   (FUN_088A483C: +12 bit 0, the engine walk FUN_08949C94 steps it with dt 0). Fix (online battles): the frustum test
//   inside the cull test reports "in view", so every copy steps every effect alike (off-screen effects are still
//   clipped when drawn).
int dissidia_tagteam_split_views(); void dissidia_split_fx_culled(uint32_t handle);   // tagteam.cpp
namespace fxcull {
FuncPtr g_cull = nullptr, g_frustum = nullptr; int g_in = 0; uint64_t g_kept = 0;
bool online() { return dissidia_ttnet_running() || dissidia_comm_link_active(); }
// Split screen: the same, or an effect outside player 1's camera was missing in the other views too (PSPRECOMP_SPLIT_FXCULL_OLD=1: as before).
bool split() { static const bool old = ENV_HOT("PSPRECOMP_SPLIT_FXCULL_OLD") != nullptr; return !old && dissidia_tagteam_split_views() > 1; }
void cull(uint8_t* rdram, recomp_context* ctx) { const uint32_t h = static_cast<uint32_t>(ctx->r[4]); g_in++; g_cull(rdram, ctx); g_in--; dissidia_split_fx_culled(h); }
void frustum(uint8_t* rdram, recomp_context* ctx) {
    static const bool old = ENV_HOT("PSPRECOMP_FXCULL_OLD") != nullptr;
    if (old || !g_in || !(online() || split())) { g_frustum(rdram, ctx); return; }
    if (g_kept++ == 0) std::fprintf(stderr, "[FXCULL] online battle or split screen: effects count as in view of the camera on every copy (not hidden or paused by the local camera)\n");
    ctx->r[2] = 1;   // the cull test compares the result with 1 (in view)
}
void install() {
    if ((g_cull = psp_dispatch_probe_lookup(0x088A6DA0u))) psp_dispatch_register(0x088A6DA0u, cull);
    if ((g_frustum = psp_dispatch_probe_lookup(0x08882CBCu))) psp_dispatch_register(0x08882CBCu, frustum);
    if (!g_cull || !g_frustum) std::fprintf(stderr, "[FXCULL] cull / frustum function not found\n");
}
}  // namespace fxcull
namespace fxpool {
// Retail has 64 effect handles and 64 play records. A 1v1 stays below that; six fighters used them up, and an effect that gets no handle is dropped without a word
// (FUN_088AA4E0). How many are in use depends on the viewer, so a projectile lost its effect on one copy only and lived on there (NETSYNC: emitters). Team battles make
// both pools over a host block with room for 256 (retail layout: the objects, the free stack, its count). PSPRECOMP_FXPOOL_64_OLD=1 = retail's.
constexpr uint32_t BIG = 256;
struct Pool { const char* what; uint32_t init, fini, alloc, free_, ptr, elem, ctor, dtor; uint32_t block; bool on; FuncPtr o_init, o_fini, o_alloc, o_free; uint32_t low; int drops;
    uint32_t n() const { return on ? BIG : 64u; } uint32_t stack() const { return n() * elem; } uint32_t count() const { return stack() + 4u * n(); } };
Pool g_h{"handles", 0x088A7EE8u, 0x088A7FB8u, 0x088A7DBCu, 0x088A7E48u, 0x09B4D434u, 0x280u, 0x088A6690u, 0x088A68B8u};
Pool g_r{"play records", 0x088A4C4Cu, 0x088A4D04u, 0x088A4F48u, 0x088A4FC4u, 0x089D6D58u, 0x50u, 0x088A43B0u, 0x088A43ECu};
constexpr uint32_t bytes(uint32_t elem) { return BIG * (elem + 4u) + 128u; }
void w32(uint32_t a, uint32_t v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
// the constructor / destructor loop over an array of objects (FUN_08993560 / FUN_0899372C)
void array_call(uint8_t* rdram, recomp_context* ctx, uint32_t fn, const Pool& p, uint32_t each) {
    const recomp_context saved = *ctx; const FuncPtr f = psp_dispatch_probe_lookup(fn);
    ctx->r[4] = static_cast<int32_t>(p.block); ctx->r[5] = BIG; ctx->r[6] = static_cast<int32_t>(p.elem); ctx->r[7] = static_cast<int32_t>(each); ctx->r[8] = ctx->r[9] = 0;
    if (f) f(rdram, ctx);
    *ctx = saved;
}
template <Pool& P> void init_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram; P.on = false; P.low = BIG;
    // test (PSPRECOMP_FXPOOL_TEST_TAKE=<n>): n of each kind are never handed out on this copy, as if its viewer's own effects held them
    static const uint32_t take = ENV_HOT("PSPRECOMP_FXPOOL_TEST_TAKE") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_FXPOOL_TEST_TAKE"))) : 0u;
    if (ctx->r[4] || !P.block) { P.o_init(rdram, ctx); if (const uint32_t p = r32(P.ptr); p && take) w32(p + P.count(), 64u - take); return; }   // (a heap of the caller's own, or no team battles)
    P.on = true; array_call(rdram, ctx, 0x08993560u, P, P.ctor);
    for (uint32_t i = 0; i < BIG; i++) w32(P.block + P.stack() + 4u * i, P.block + (BIG - 1u - i) * P.elem);
    w32(P.block + P.count(), BIG - take); w32(P.ptr, P.block);
}
template <Pool& P> void fini_hook(uint8_t* rdram, recomp_context* ctx) {
    if (P.on && r32(P.ptr) == P.block) { array_call(rdram, ctx, 0x0899372Cu, P, P.dtor); w32(P.ptr, 0); }
    P.on = false; P.o_fini(rdram, ctx);   // (the pointer is 0 now: retail's part frees nothing)
}
template <Pool& P> void alloc_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool log = ENV_HOT("PSPRECOMP_FXPOOL_LOG") != nullptr;
    const uint32_t p = r32(P.ptr);
    if (P.on) { const uint32_t n = r32(p + P.count()); ctx->r[2] = 0; if (n) { w32(p + P.count(), n - 1u); ctx->r[2] = static_cast<int32_t>(r32(p + P.stack() + 4u * (n - 1u))); } }
    else P.o_alloc(rdram, ctx);
    if (!ctx->r[2] && P.drops++ < 20) std::fprintf(stderr, "[FXPOOL] f%u%s empty: all %u %s in use, an effect is dropped\n", dissidia_netplay_ls_frame(), dissidia_rb_resim_active() ? " RESIM" : "", P.n(), P.what);
    const uint32_t n = p ? r32(p + P.count()) : 0;
    if (log && p && n < P.low) { P.low = n; std::fprintf(stderr, "[FXPOOL] f%u%s fewest free %s so far: %u of %u\n", dissidia_netplay_ls_frame(), dissidia_rb_resim_active() ? " RESIM" : "", P.what, n, P.n()); }
}
template <Pool& P> void free_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool old = ENV_HOT("PSPRECOMP_FXPOOL_FIFO_OLD") != nullptr, log = ENV_HOT("PSPRECOMP_FXPOOL_LOG") != nullptr;
    const uint32_t h = static_cast<uint32_t>(ctx->r[4]), p = r32(P.ptr), n0 = p ? r32(p + P.count()) : 0;
    if (!P.on) P.o_free(rdram, ctx);
    else if (h >= p && h < p + P.stack() && n0 < BIG) { w32(p + P.stack() + 4u * n0, h); w32(p + P.count(), n0 + 1u); }
    if (&P != &g_h || !p || !(dissidia_ttnet_running() || dissidia_comm_link_active())) return;
    const uint32_t n = r32(p + P.count());
    if (n != n0 + 1 || n > P.n() || r32(p + P.stack() + 4 * (n - 1)) != h) return;   // (not pushed: the other allocator, or a handle outside the pool)
    if (!old && n > 1) {
        std::vector<uint32_t> s(n);
        std::memcpy(s.data(), g_ram + psp_off(p + P.stack()), 4 * n);
        std::rotate(s.begin(), s.end() - 1, s.end());   // the pushed handle to index 0 (popped last)
        gw_memcpy(g_ram, g_ram + psp_off(p + P.stack()), s.data(), 4 * n);
    }
    if (log) std::fprintf(stderr, "[FXPOOL] f%u free %08X count %u next %08X%s\n", dissidia_netplay_ls_frame(), h, n, r32(p + P.stack() + 4 * (n - 1)), old ? " (LIFO, old)" : "");
}
template <Pool& P> void install_one() {
    const uint32_t a[4] = {P.init, P.fini, P.alloc, P.free_}; FuncPtr* o[4] = {&P.o_init, &P.o_fini, &P.o_alloc, &P.o_free}; const FuncPtr h[4] = {init_hook<P>, fini_hook<P>, alloc_hook<P>, free_hook<P>};
    for (int i = 0; i < 4; i++) if (!(*o[i] = psp_dispatch_probe_lookup(a[i]))) { std::fprintf(stderr, "[FXPOOL] %s: function %08X not found\n", P.what, a[i]); P.block = 0; return; }
    for (int i = 0; i < 4; i++) psp_dispatch_register(a[i], h[i]);
}
void install() { install_one<g_h>(); install_one<g_r>(); }
}  // namespace fxpool
uint32_t fxpool_n() { return fxpool::g_h.n(); }

// Diagnostic PSPRECOMP_FXLIST_CHECK=1: every effect holder's list (holders *(0x089D6DC8), next +0x34; head +0x1C, tail
// +0x20; handle next +0x27C) is walked at each step that can change it; the first breaks are logged with the last good
// chain. A holder with head 0 and a tail keeps every later effect for ever: the handles run out.
namespace fxlist {
bool on() { static const bool v = ENV_HOT("PSPRECOMP_FXLIST_CHECK") != nullptr; return v; }
struct Good { std::vector<uint32_t> c; const char* where = ""; uint32_t f = 0; bool rs = false, bad = false; }; std::map<uint32_t, Good> g_good;
std::string chain(const std::vector<uint32_t>& c) { std::string o; char b[40]; for (uint32_t h : c) { std::snprintf(b, sizeof b, " %08X%c", h, dissidia_rb_line_class(h + 0x27Cu)); o += b; } return o; }
void check(const char* where) {
    if (!on()) return;
    const auto ok = [](uint32_t a) { return psp_guest_user_ok(a); };   // (the bigger pool is in high RAM)
    const uint32_t g = r32(0x089D6DC8u); static int nl = 0; if (!ok(g)) return;
    int n = 0;
    for (uint32_t H = r32(g); ok(H) && n < 64; H = r32(H + 0x34u), n++) {
        Good now; now.where = where; now.f = dissidia_ttrb_frame(); now.rs = dissidia_rb_resim_active();
        const uint32_t tail = r32(H + 0x20u); uint32_t last = 0;
        for (uint32_t h = r32(H + 0x1Cu); ok(h) && now.c.size() <= fxpool_n(); h = r32(h + 0x27Cu)) { now.c.push_back(h); last = h; }
        now.bad = last != tail;
        Good& was = g_good[H];
        if (now.bad && !was.bad && nl++ < 30)
            std::fprintf(stderr, "[FXLIST] frame %u%s %s: holder %08X broken: tail %08X, chain%s | last good at frame %u%s %s:%s\n", now.f, now.rs ? " RESIM" : "", where, H, tail, chain(now.c).c_str(), was.f, was.rs ? " RESIM" : "", was.where, chain(was.c).c_str());
        was = now;
    }
}
FuncPtr g_walk = nullptr, g_add = nullptr;
void walk(uint8_t* rdram, recomp_context* ctx) { check("before the effect step"); g_walk(rdram, ctx); check("after the effect step"); }
void add(uint8_t* rdram, recomp_context* ctx) { check("before an effect start"); g_add(rdram, ctx); check("after an effect start"); }
void install() { if (!on()) return; std::fprintf(stderr, "[FXLIST] effect list check on\n"); if ((g_walk = psp_dispatch_probe_lookup(0x088A9C18u))) psp_dispatch_register(0x088A9C18u, walk); if ((g_add = psp_dispatch_probe_lookup(0x088AA4E0u))) psp_dispatch_register(0x088AA4E0u, add); }
}  // namespace fxlist

// Diagnostic PSPRECOMP_MAGI_SPAWNLOG=1: every FUN_08AD0978(a0 record id, a1 owner) call, the owner's record table
// (*(owner+0x390)+148: {hdr (+8 count), 0xCC-byte records}) lookup, and the result.
namespace magilog {
constexpr uint32_t SPAWN = 0x08AD0978u;
FuncPtr g_orig = nullptr;
void hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t id = static_cast<uint32_t>(ctx->r[4]) & 0xFFFFu, owner = static_cast<uint32_t>(ctx->r[5]);
    uint32_t tb = 0, hdr = 0, base = 0, n = 0; int at = -1;
    if (ok(owner)) { tb = r32(owner + 0x390u) + 148u; if (ok(tb)) { hdr = r32(tb); base = r32(tb + 4u); } if (ok(hdr)) n = r32(hdr + 8u); }
    for (uint32_t i = 0; i < n && i < 2000u; i++) { uint16_t k; if (base + i * 0xCCu < 0x08800000u) break; std::memcpy(&k, g_ram + psp_off(base + i * 0xCCu), 2); if (k == id) { at = static_cast<int>(i); break; } }
    g_orig(rdram, ctx);
    std::fprintf(stderr, "[MAGISPAWN] f%u id %X owner %08X -> %08X (table %08X hdr %08X base %08X n %u, record at %d)\n", dissidia_netplay_ls_frame(), id, owner, static_cast<uint32_t>(ctx->r[2]), tb, hdr, base, n, at);
}
FuncPtr g_free[2] = {};
template <int K> void free_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t a0 = static_cast<uint32_t>(ctx->r[4]), a1 = static_cast<uint32_t>(ctx->r[5]), ra = static_cast<uint32_t>(ctx->r[31]);
    if (a0 != 0x089D0000u && a0) std::fprintf(stderr, "[MAGISPAWN] f%u free%d a0 %08X a1 %08X ra %08X\n", dissidia_netplay_ls_frame(), K, a0, a1, ra);
    g_free[K](rdram, ctx);
}
FuncPtr g_bullet = nullptr, g_balloc = nullptr;
FuncPtr g_node = nullptr;
bool g_in_bullet_ = false;
void node_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t L = static_cast<uint32_t>(ctx->r[4]), id = static_cast<uint32_t>(ctx->r[5]), key = static_cast<uint32_t>(ctx->r[6]);
    g_node(rdram, ctx);
    if (!g_in_bullet_) return;
    std::string o; int n = 0;
    for (uint32_t h = ok(L) ? r32(L + 28u) : 0; h && ok(h) && n < 24; h = r32(h + 636u), n++) {
        const uint32_t res = r32(h + 192u); const bool rok = res >= 0x08800000u && res < 0x0BFFFF00u; char b[128];
        std::snprintf(b, sizeof b, " [%08X res %08X id %X key %08X inst %08X st %u]", h, res, rok ? r32(res + 36u) : 0xFFFFFFFFu, r32(h + 208u), r32(h + 204u), r32(h + 212u));
        o += b;
    }
    std::fprintf(stderr, "[MAGISPAWN]   node lookup list %08X id %X key %08X -> %08X; %d playing:%s\n", L, id, key, static_cast<uint32_t>(ctx->r[2]), n, o.c_str());
}
bool g_in_bullet = false;
constexpr uint32_t RETFN[17] = {0x08AD46F0u, 0x08AD32A8u, 0x08AD3350u, 0x0885A574u, 0x08AD1F70u, 0x08AD5D70u, 0x08AD96F0u, 0x08AD3C24u, 0x08AD3A2Cu, 0x0889BEB0u, 0x08899300u, 0x08B34DB8u, 0x08AD70B0u, 0x088978C4u, 0x08868334u, 0x0883739Cu, 0x08836648u};
FuncPtr g_ret[17] = {};
template <int K> void ret_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t a0 = static_cast<uint32_t>(ctx->r[4]), a1 = static_cast<uint32_t>(ctx->r[5]), ra = static_cast<uint32_t>(ctx->r[31]);
    g_ret[K](rdram, ctx);
    if (g_in_bullet) std::fprintf(stderr, "[MAGISPAWN]   %08X(a0 %08X a1 %08X) ra %08X -> %08X\n", RETFN[K], a0, a1, ra, static_cast<uint32_t>(ctx->r[2]));
}
void balloc_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t sz = static_cast<uint32_t>(ctx->r[4]), ra = static_cast<uint32_t>(ctx->r[31]);
    g_balloc(rdram, ctx);
    std::fprintf(stderr, "[MAGISPAWN] f%u bullet alloc(%X) ra %08X -> %08X\n", dissidia_netplay_ls_frame(), sz, ra, static_cast<uint32_t>(ctx->r[2]));
}
void bullet_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t em = static_cast<uint32_t>(ctx->r[4]);
    g_in_bullet = g_in_bullet_ = true; g_bullet(rdram, ctx); g_in_bullet = g_in_bullet_ = false;
    std::fprintf(stderr, "[MAGISPAWN] f%u bullet of emitter %08X -> %08X (emitter +36 record %08X)\n", dissidia_netplay_ls_frame(), em, static_cast<uint32_t>(ctx->r[2]), ok(em) ? r32(em + 36u) : 0u);
}
void install() {
    if (!ENV_HOT("PSPRECOMP_MAGI_SPAWNLOG")) return;
    if ((g_orig = dissidia_ovl_battle_lookup(SPAWN))) psp_dispatch_register(SPAWN, hook);
    if ((g_free[0] = dissidia_ovl_battle_lookup(0x08AD1968u))) psp_dispatch_register(0x08AD1968u, free_hook<0>);
    if ((g_bullet = dissidia_ovl_battle_lookup(0x08AD052Cu))) psp_dispatch_register(0x08AD052Cu, bullet_hook);
    if ((g_balloc = dissidia_ovl_battle_lookup(0x08AD2F1Cu))) psp_dispatch_register(0x08AD2F1Cu, balloc_hook);
    if ((g_node = psp_dispatch_probe_lookup(0x088AA350u))) psp_dispatch_register(0x088AA350u, node_hook);
    const FuncPtr rh[17] = {ret_hook<0>, ret_hook<1>, ret_hook<2>, ret_hook<3>, ret_hook<4>, ret_hook<5>, ret_hook<6>, ret_hook<7>, ret_hook<8>, ret_hook<9>, ret_hook<10>, ret_hook<11>, ret_hook<12>, ret_hook<13>, ret_hook<14>, ret_hook<15>, ret_hook<16>};
    for (int k = 0; k < 17; k++) { g_ret[k] = RETFN[k] < 0x08A00000u ? psp_dispatch_probe_lookup(RETFN[k]) : dissidia_ovl_battle_lookup(RETFN[k]); if (g_ret[k]) psp_dispatch_register(RETFN[k], rh[k]); }
}
}  // namespace magilog

void dissidia_fxlist_check(const char* where) { fxlist::check(where); }
void dissidia_netplay_install(uint8_t* rdram) {
    g_ram = rdram;
    fxpool::install();
    fxlist::install();
    fxcull::install();
    fxrec::install();
    treefree::install();
    magilog::install();
    if (const char* e = ENV_HOT("PSPRECOMP_NETSYNC_DUMP"); e && *e) {
        for (const char* p = e; *p;) {
            char* end = nullptr;
            const unsigned long v = std::strtoul(p, &end, 16);
            if (end == p) break;
            if (v < BLOCK_END) g_dump_list.push_back(static_cast<uint32_t>(v) & ~(BLOCK - 1));
            p = *end ? end + 1 : end;
        }
        g_dump_blocks = !g_dump_list.empty();
    }
    if (const char* e = ENV_HOT("PSPRECOMP_NET_PERTURB"); e && *e) g_perturb_frame = static_cast<uint32_t>(std::strtoul(e, nullptr, 0));
    // No hook on the game's lock-step (FUN_0890D664) any more: plain online battles run on comm_battle.cpp's pad link; this module
    // only keeps the desync check and the state dumps for the tag team's own lock-step (tagteam_net.cpp).
    build_names();
    psp_netplay_set_fields(g_names, NVALUES);
    psp_netplay_set_mode_hook([]() -> std::string { return dissidia_ttnet_running() ? "tag team" : "1v1"; });
}
// The bits of an actor word at `off` the check compares (viewer_mask: 0 = a by-design per-copy word; rollback.cpp's resync keeps such words as they are).
uint32_t dissidia_netsync_viewer_mask(uint32_t off) { return viewer_mask(off); }
bool dissidia_netsync_camctl_on() { return ENV_HOT("PSPRECOMP_NETSYNC_CAMCTL_OLD") == nullptr && !dissidia_ttnet_running(); }   // rollback.cpp: the camera controllers are checked state (1v1)

// tagteam.cpp, at start-up: one block for both effect pools of team battles (fxpool above)
void dissidia_fxpool_reserve() {
    if (ENV_HOT("PSPRECOMP_FXPOOL_64_OLD") || fxpool::g_h.block) return;
    const uint32_t b = psp_kmem_bump_alloc_named_r2(fxpool::bytes(fxpool::g_h.elem) + fxpool::bytes(fxpool::g_r.elem), "TAGTEAM_FXPOOLS"); if (!b) return;
    fxpool::g_h.block = (b + 63u) & ~63u; fxpool::g_r.block = (fxpool::g_h.block + fxpool::BIG * (fxpool::g_h.elem + 4u) + 4u + 63u) & ~63u;
}
// rollback.cpp: the effect handles in use now and their bytes with the free stack, 0 = none
uint32_t dissidia_fxpool_handles(uint32_t* size) { const uint32_t p = g_ram ? r32(fxpool::g_h.ptr) : 0; *size = fxpool::g_h.count() + 4u; return p; }
uint32_t dissidia_fxpool_records(uint32_t* size) { const uint32_t p = g_ram ? r32(fxpool::g_r.ptr) : 0; *size = fxpool::g_r.count() + 4u; return p; }   // the same for the play records
uint32_t dissidia_fx_handles(uint32_t* n) { *n = fxpool_n(); return g_ram ? r32(fxpool::g_h.ptr) : 0; }   // the effect handles (0x280 bytes each)
