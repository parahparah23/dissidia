// games/dissidia/runtime/netplay.cpp - Dissidia's own lock-step battle protocol, seen from the runtime (issue #66).
//
// What the game exchanges in a Communications (Group Battle) fight (found with PSPRECOMP_NET_TRACE=1, see
// docs/multiplayer.md "Battle protocol"): no state, only pad input. Every frame the battle's net object (EBOOT
// FUN_0890D664, a0 = the object) reads the pad itself (sceCtrlReadBufferPositive), packs it into a 16-bit input word
// and sends one 36-byte PDP datagram (port 0x67) to every peer with the newest 8 input words (redundancy against loss),
// then waits until every player's input for the frame it is about to run has arrived, and copies the inputs into
// the pad manager's per-player slots. It returns 0 when it delivered a frame (the battle then runs one update) and
// 1 when an input is missing (the battle waits). Every 10 frames it also sends a checksum of a few fighter fields.
//
// (This file used to hook that function for an input delay; main's comm_battle.cpp now owns it. What stays here is the
// desync check + state dumps that the tag team's lock-step (tagteam_net.cpp) uses.)
// Net object (heap): +0 PDP socket id, +16 flags (bit 0 active), +20 checksum callback (ovl FUN_08B136D4), +28 four
// (frame, checksum) pairs, +68 local player index, +72 the frame being delivered next, +76 peer records (84 bytes:
// MAC at +0, +8 the received input window, +80 the last frame delivered with its input), +852 peer count, +860 the
// local record (+8 its input window, +524 the newest local input frame = the send sequence). Pad slots: [0x089D6008] + 96 x player, words +64..+79 (SceCtrlData).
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
uint32_t dissidia_camera_manager();   // camera.cpp
bool dissidia_ttnet_running();   // tagteam_net.cpp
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
// struct in 256-byte pieces, so a report says roughly where the difference is. Plus the battle clock.
constexpr uint32_t BLOCK_START = 0x000u, BLOCK_END = 0x1100u, BLOCK = 0x100u;
constexpr int BLOCKS = (BLOCK_END - BLOCK_START) / BLOCK;
struct Field { const char* name; uint32_t off; };
constexpr Field k_fighter_fields[] = {
    {"pos.x", 0x80}, {"pos.y", 0x84}, {"pos.z", 0x88}, {"body.x", 0x110}, {"body.y", 0x114}, {"body.z", 0x118},
    {"script", 0x540}, {"motion_time", 0x1A8}, {"stat10A8", 0x10A8}, {"stat10AC", 0x10AC}, {"hp", 0x10B0}, {"stat10B4", 0x10B4}, {"stat10B8", 0x10B8},
};
constexpr int k_nf = sizeof k_fighter_fields / sizeof k_fighter_fields[0];
constexpr int PER_FIGHTER = k_nf + 2 + BLOCKS;   // + assist gauge (2) + blocks
// PSPRECOMP_NETSYNC_WIDE=1 (diagnostic, both players): also the game's two random sequences and the tag team's extras (up to 4: flags, a few
// fields, the struct hashed in four pieces), which the slot-fighter fields only show once an extra has touched a slot fighter. Off = zeros.
constexpr Field k_extra_fields[] = {{"pos.x", 0x80}, {"pos.y", 0x84}, {"pos.z", 0x88}, {"script", 0x540}, {"motion_time", 0x1A8}, {"hp", 0x10B0}};
constexpr int k_nxf = sizeof k_extra_fields / sizeof k_extra_fields[0];
constexpr int XPARTS = 4, PER_EXTRA = 1 + k_nxf + XPARTS + 2, NEXTRA = 4;   // (+ the extra's CPU brain and its lock block, hashed)
constexpr uint32_t ACT_BRAIN = 0x5C4u, BRAIN_LEN = 0x800u, ACT_LOCKBLK = 0x5ACu, LB_LEN = 0x600u;
constexpr uint32_t RNG_WORDS[2] = {0x09AF84D0u, 0x09AFB89Cu};   // rand() LCG, effect LCG (framerate.cpp)
constexpr uint32_t CAMCTL_LEN = 0x310u;   // the fighter's camera controller *(actor + 0x5AC) (docs/battle-engine/camera-hud.md 1.1; ctor FUN_08B3C4C8)
constexpr int NVALUES = 1 + 2 * PER_FIGHTER + 1 + 1 + 2 + 2 + 4 + NEXTRA * PER_EXTRA;   // + the tag team's fighters on the stage (count and characters) + the extras (9 Dec, always on) + the wide fields
bool wide_on() { static const bool on = [] { const char* e = std::getenv("PSPRECOMP_NETSYNC_WIDE"); return e && e[0] == '1'; }(); return on; }
// PSPRECOMP_NETSYNC_RING=1 (11 Dec): the raw-word ring and its dump of the first mismatching frame ([NETDUMPX]) without WIDE's extra hashed values,
// so a split that WIDE's own (rng / brain) mismatches would hide, or that needs the normal hash's timing to show up, is still dumped word by word.
bool ring_on() { static const bool on = [] { const char* e = std::getenv("PSPRECOMP_NETSYNC_RING"); return wide_on() || (e && e[0] == '1'); }(); return on; }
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
    store[k++] = "fighter0.camctl"; store[k++] = "fighter1.camctl";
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
//   fighter only, +0x388 bit 29, +0x4A4 (garbage in the first frame), +0x510 / +0x514 (1.0 on the local fighter for a
//   while), +0x5B0 bit 2, +0x700..+0x767 data only the local fighter fills (camera / lock-on), +0xCF4..+0xCFF a
//   (pointer, id, pointer) slot of a view-side object, +0xD08 (local fighter), +0x1078 byte 1 (pad number).
// +0xD00: a float frame counter (+2 per frame) that the local player's lock-on resets on its target; with the tag team's lock
// cycle (L onto a fighter other than the slot opponent) it reset on one machine only (21 Nov, FFA online, play2: 45 frames of
// fighter1 +0xD00 only, every other word of the block and every hit / KO the same on both copies over 12726 frames).
// Words holding a guest pointer (0x08800000..0x09FFFFFF) are left out as well: effect and HUD objects are allocated for the
// local view, so the heap addresses (and whether a slot holds one at all) differ between the players (+0xCF4..+0xCFC).
// +0x53C: written by the sound thread (memory watch, tag QA 3 Dec: changed while that thread ran FUN_08992C28, stack 0BFEDEB0), its upper half a voice / sound
// timing value; per machine like the voices themselves (EN / JP). It differed alone (every other word equal) in ffa rollback runs. PSPRECOMP_NETSYNC_53C=1: compared.
uint32_t viewer_mask(uint32_t off) {   // bits of the word at `off` that are hashed
    static const bool w53c = std::getenv("PSPRECOMP_NETSYNC_53C") != nullptr;
    if (off == 0x53C && !w53c) return 0;
    // +0x550..+0x55F: a direction vector (x, y, z, 1.0) that differs between the machines for single frames in plain lock-step too (docs/tag-team.md, viewer-side list)
    // and heals the next frame; the remaining tag rollback QA failures were nearly all this word alone (3 Dec). PSPRECOMP_NETSYNC_550=1: compared.
    static const bool w550 = std::getenv("PSPRECOMP_NETSYNC_550") != nullptr;
    if (off >= 0x550 && off < 0x560 && !w550) return 0;
    // +0x3B8 (user-approved 7 Dec): the upper 16 bits are leftovers of FPU registers / stack (like +0x3C4) on a parked, eliminated fighter: 98150040 on arm64 vs 0C150040 on x86 from frame 14290 for 34 frames
    // (reports fdbe203f / 359f29f6, fighter1.block300), nothing else differing. Only the low 16 bits are compared. PSPRECOMP_NETSYNC_3B8=1: compared in full.
    static const bool w3b8 = std::getenv("PSPRECOMP_NETSYNC_3B8") != nullptr;
    if (off == 0x3B8 && !w3b8) return 0xFFFFu;
    // +0x324: the actor's update counter (FUN_08833910 adds 1 per update call; no other load of it in the code, 10 Dec). It counts root passes, so it
    // differs with the frame rate (30 Hz logic's drawn-only passes, lock-step wait passes) and after any re-simulation: never state. PSPRECOMP_NETSYNC_324=1: compared.
    static const bool w324 = std::getenv("PSPRECOMP_NETSYNC_324") != nullptr;
    if (off == 0x324 && !w324) return 0;
    switch (off) {
    case 0x2F8: case 0x490: case 0x4A4: case 0x510: case 0x514: case 0x5B0: case 0xD00: case 0xD08: case 0x1078: return 0;
    case 0x380: return ~0x00200000u;
    case 0x388: return ~0x20000000u;
    default: {
        // +0xC40..+0xCF3 (final10: 5-device 5v5, "fighter1.blockC00" differing for 1 to 300 frames at a time between the team-1 humans (B, D) and the team-0 machines, nothing else of the 124 fields
        // differing: two arrays of 5 floats at +0xC40 and +0xC68, the same values on both sides but shifted by two entries, i.e. a history the update pushes one sample per call into, here two calls
        // more on one side): writer / readers NOT yet found, so NOT proven view-side: only with PSPRECOMP_NETSYNC_MASK_C40=1 (diagnostic), default compared.
        static const bool c40_mask = std::getenv("PSPRECOMP_NETSYNC_MASK_C40") != nullptr;
        if (c40_mask && off >= 0xC40 && off < 0xCF4) return 0;
        return ((off >= 0x700 && off < 0x768) || (off >= 0xCF4 && off < 0xD00)) ? 0 : ~0u;
    }
    }
}
// The first frames after a slot fighter was rebuilt (the mate's call-in): word +0x3C4 holds, for one frame, a float a vector routine of the first update writes from FPU registers /
// stack the new fighter's constructor has not initialised (found 26 Nov, docs "Batch eighty-two": 0x781200F0 vs 0xF81200F0, only bit 31 differs, the same guest code path on both
// machines, back to the real value the next frame, about 1 run in 10). Not simulation state: left out of the check for the rebuild frame and the next two.
// PSPRECOMP_NETSYNC_REBUILD_OLD=1: compared.
// (11 Dec: the source of +0x3C4..+0x3C7 garbage is found and fixed: the ground step FUN_0883B470 copied the floor query's stack struct, left untouched on a miss;
// framerate.cpp floorq_hook clears it. The masks here stay until a soak shows they are no longer needed.)
uint32_t g_rb_addr[2] = {0, 0}, g_rb_until[2] = {0, 0}; uint32_t g_hw_frame = 0;
uint32_t hashed_word(uint32_t a, uint32_t off) {
    static const bool rb_old = std::getenv("PSPRECOMP_NETSYNC_REBUILD_OLD") != nullptr;
    if (off == 0x3C4u && !rb_old) for (int i = 0; i < 2; i++) if (a && a == g_rb_addr[i] && g_hw_frame <= g_rb_until[i]) return 0;
    const uint32_t w = r32(a + off);
    // +0x3C4 of EVERY fighter holds a float whose upper 16 bits are leftovers of FPU registers / stack the vector routine of the update does not initialise (final10: 5-device 5v5, extra2
    // D5C39301 vs CC8AF333 for two frames, back in line the next: the only part0 word not tied to the motion counters; the same word as the rebuild case above, here on a parked extra).
    // NOT proven non-simulation (writer / readers not found): off by default, PSPRECOMP_NETSYNC_MASK_3C4=1 compares only the low 16 bits (diagnostic).
    static const bool w3c4_mask = std::getenv("PSPRECOMP_NETSYNC_3C4_OLD") == nullptr;   // 6 Dec (user-approved): on by default (desync a8e6ece1: F41000C0 vs 001000C0); PSPRECOMP_NETSYNC_3C4_OLD=1 compares the full word again
    if (off == 0x3C4u && w3c4_mask) return (ok(w) || psp_guest_user_ok(w, 4)) ? 0 : (w & 0xFFFFu);
    return (ok(w) || psp_guest_user_ok(w, 4)) ? 0 : w & viewer_mask(off);   // a pointer (also into the high RAM, where a rebuilt fighter's files live) is not compared
}
// The lock block's two cursor fade values (+0x444 and +0x584, 0..0xFF, FF = fully shown; the lock-on cursors' alpha) are drawing state: the UI update steps them on
// every game-loop pass, also on the passes where the lock-step waits for a late packet, so a machine that stalled shows one more fade step for a frame or two than the
// other (30 Nov: mp_div_team3_lan desktop runs, "fighter1.lockblk" E5 vs FF at the frame the lock moved, back in line two frames later). PSPRECOMP_NETSYNC_LBFADE_OLD=1: compared.
bool lb_fade_word(uint32_t i) {
    static const bool old = std::getenv("PSPRECOMP_NETSYNC_LBFADE_OLD") != nullptr;
    return !old && (i == 0x444u || i == 0x584u);
}
uint32_t fnv_plain(uint32_t a, uint32_t n, bool lockblk = false) {   // a block outside the fighter struct (the CPU brain, the lock block): guest pointers left out only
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
        const uint32_t g = r32(a + 0x52C);
        v[k++] = ok(g) ? r32(g + 0x18) : 0;
        v[k++] = ok(g) ? r32(g + 0x1C) : 0;
        for (int b = 0; b < BLOCKS; b++) v[k++] = fnv(a, BLOCK_START + b * BLOCK, BLOCK);
    }
    v[k++] = dissidia_tagteam_fighter_sig();   // a different number of fighters (or characters) is a desync too
    // 9 Dec (v0.1.36 FFA desync, first flagged at frame 4314): a human-driven extra was on side 1 on two machines and side 0 on the third from the
    // battle start; the slot-fighter fields only showed it 140 s later, once he touched a slot fighter. The extras' plain gameplay state (side,
    // started / call-in, character, position, script, motion time, HP) is now always compared, hashed into one value. PSPRECOMP_NETSYNC_EXTRAS_OLD=1
    // (both players): 0 here, as before.
    // 11 Dec (x19_team3, split first flagged at 4271 when a team mate took slot 0): only the first 4 extras were hashed, and a 3v3 has up to 8,
    // so the mate (the 5th or later) was never compared. All of them now; PSPRECOMP_NETSYNC_EXTRAS4_OLD=1 (all players): the first 4 only.
    { static const bool xold = std::getenv("PSPRECOMP_NETSYNC_EXTRAS_OLD") != nullptr;
      uint32_t h = 0; if (!xold) { static const bool x4 = std::getenv("PSPRECOMP_NETSYNC_EXTRAS4_OLD") != nullptr; uint32_t xa[16] = {}, xf[16] = {}; const int nx = dissidia_tagteam_extra_actors(xa, xf, x4 ? 4 : 16); h = 2166136261u;
        auto mix = [&](uint32_t w) { for (int b = 0; b < 4; b++) { h ^= (w >> (8 * b)) & 0xFFu; h *= 16777619u; } };
        // 12 Dec (FFA forced-rollback split, fv r0: an extra's body root +0x110..+0x118 was set on one copy and 0 on the other 2+ frames before its target
        // choice +0x304 split and the hash first flagged it): the actor origin +0x80 does not move during moves, the body root does, so it is compared
        // too. PSPRECOMP_NETSYNC_XBODY_OLD=1 (all players): origin only, as before.
        static const bool xbody_old = std::getenv("PSPRECOMP_NETSYNC_XBODY_OLD") != nullptr;
        for (int x = 0; x < nx; x++) { if (!ok(xa[x])) { mix(0xFFFFFFFFu); continue; } mix(xf[x]); mix(dissidia_tagteam_actor_side(xa[x])); for (const Field& fl : k_extra_fields) mix(r32(xa[x] + fl.off));
            if (!xbody_old) for (uint32_t o = 0x110u; o <= 0x118u; o += 4u) mix(r32(xa[x] + o)); }
        mix(static_cast<uint32_t>(nx)); }
      v[k++] = h; }
    // 11 Dec (fault_corrupt_learn / _300 / _20_load: resyncs that repaired every hashed value split again 1-100 frames later, on fighter0.pos first): a walk is
    // camera-relative (walker input FUN_08B38A0C rotates the step by the fighter's camera), and each fighter's camera controller *(actor + 0x5AC) (0x310 B:
    // eye / look-at springs, the mode objects and their yaw) is simulated on every copy, so it is gameplay state; it was hashed only under WIDE. Now both slot
    // fighters' controllers are compared in a 1v1 (not in a tag battle: each viewer's lock cycle drives its controllers there, docs/tag-team.md), the pointers and
    // +0x124 (+0x125: "this is the on-screen camera", per viewer) left out. PSPRECOMP_NETSYNC_CAMCTL_OLD=1 (both players): 0, as before.
    { static const bool cold = std::getenv("PSPRECOMP_NETSYNC_CAMCTL_OLD") != nullptr;
      const bool on = !cold && !dissidia_ttnet_running() && ok(battle);
      for (int f = 0; f < 2; f++) { const uint32_t a = on ? r32(battle + 56 + 4 * f) : 0; v[k++] = ok(a) ? fnv_plain(r32(a + ACT_LOCKBLK), CAMCTL_LEN, true) : 0; } }
    const bool w = wide_on();
    if (!w) return k;   // (the wide fields are sent only when asked for: both players set PSPRECOMP_NETSYNC_WIDE=1)
    // 11 Dec (WIDE 2v2 internet runs, 3 of 4 split on `rng` for one frame between the retail match-ending finish start and the lock-step standing down): the finish
    // (battle phase bs+72 >= 4) is presented per viewer (its machine's +0x0C differs, the winner / loser view) and draws rand() on one copy only. The outcome is fixed
    // by then and no gameplay frame follows, so the rand word is compared only while the fight runs (phase <= 3). PSPRECOMP_NETSYNC_WIDE_RNGFIN_OLD=1: always.
    { static const bool rf_old = std::getenv("PSPRECOMP_NETSYNC_WIDE_RNGFIN_OLD") != nullptr;
      const uint32_t ph = ok(battle) ? (r32(battle + 72) & 0xFFFFu) : 0xFFFFu;
      v[k++] = (rf_old || ph <= 3u) ? r32(RNG_WORDS[0]) : 0u; }
    for (int f = 0; f < 2; f++) { const uint32_t a = (w && ok(battle)) ? r32(battle + 56 + 4 * f) : 0; v[k++] = ok(a) ? fnv_plain(r32(a + ACT_BRAIN), BRAIN_LEN) : 0; }
    // PSPRECOMP_NETSYNC_WIDE_NOLB=1: the lock blocks left out (0). In a tag-team battle each viewer locks onto its own opponent, so they differ on every frame (10 Dec, FFA LAN runs, 303 of 303 frames)
    // and hide the other wide fields.
    static const bool nolb = std::getenv("PSPRECOMP_NETSYNC_WIDE_NOLB") != nullptr;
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
    // PSPRECOMP_NET_PERTURB_EXTRA=<n> (11 Dec, manual test hook): move extra n (spawn order) instead of fighter 0, e.g. the 5th
    // of a 3v3 to prove the extras compare sees past the first 4.
    static const int xi = [] { const char* e = std::getenv("PSPRECOMP_NET_PERTURB_EXTRA"); return e && *e ? std::atoi(e) : -1; }();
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

// The first two delivered frames of every battle: this machine's build (does the compiler fuse a * b + c?) and every word of both
// fighters (pointers and viewer-only bits left out, as in the hashes), [NETDUMP0] lines. A DESYNC at frame 0 / 1 can then be pinned
// to the words by diffing the two players' logs (grep NETDUMP0), also when only one of the two logs is at hand later.
// PSPRECOMP_NETSYNC_F0DUMP=0 turns it off.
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
    static const bool off = [] { const char* e = std::getenv("PSPRECOMP_NETSYNC_F0DUMP"); return e && e[0] == '0'; }();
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
struct Snap { uint32_t frame = 0xFFFFFFFFu; uint32_t rng[2] = {}; int n = 0; uint32_t addr[6] = {}, baddr[6] = {}; uint32_t w[6][BLOCK_END / 4]; uint32_t b[6][BRAIN_LEN / 4]; uint32_t laddr[6] = {}; uint32_t l[6][LB_LEN / 4]; uint32_t cam_at = 0; uint32_t cam[CAM_LEN / 4]; };
Snap g_ring[64];
void dump_snap(uint32_t bad, uint32_t frame);
bool g_ring_dumped = false;
void ring_capture(uint32_t frame) {   // the raw words of the fighters / brains / lock blocks / camera after a frame (dump_snap)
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
        r.n++;
    }
    r.cam_at = dissidia_camera_manager();
    for (uint32_t o = 0; o < CAM_LEN; o += 4) r.cam[o / 4] = (ok(r.cam_at) && ok(r.cam_at + CAM_LEN)) ? r32(r.cam_at + o) : 0;
}
void ring_frame(uint32_t frame) {
    if (!ring_on()) return;
    ::g_mem_watch_tag = frame;
    if (const char* lw = std::getenv("PSPRECOMP_NETSYNC_LBWATCH")) {   // "<slot>:<hex offset>": watch that word of the slot fighter's lock block (re-armed when the block changes)
        static uint32_t armed = 0; const int sl = std::atoi(lw) & 1; const char* c = std::strchr(lw, ':'); const uint32_t off = c ? static_cast<uint32_t>(std::strtoul(c + 1, nullptr, 16)) : 0x280u;
        const uint32_t bt = r32(BATTLE_PTR), a = ok(bt) ? r32(bt + 56 + 4 * sl) : 0, lb = ok(a) ? r32(a + ACT_LOCKBLK) : 0;
        if (ok(lb) && lb + off != armed) { armed = lb + off; ::psp_mem_watch_set(armed); std::fprintf(stderr, "[LBWATCH] frame %u: watching %08X (slot %d lock block %08X +%X)\n", frame, armed, sl, lb, off); }
    }
    if (const char* aw = std::getenv("PSPRECOMP_NETSYNC_ACTWATCH")) {   // "<slot>:<hex offset>:<from frame>": watch that word of the slot fighter from that lock-step frame on (re-armed when its address changes)
        static uint32_t armed = 0; const int sl = std::atoi(aw) & 1; const char* c = std::strchr(aw, ':'); const uint32_t off = c ? static_cast<uint32_t>(std::strtoul(c + 1, nullptr, 16)) : 0x3C4u;
        const char* c2 = c ? std::strchr(c + 1, ':') : nullptr; const uint32_t from = c2 ? static_cast<uint32_t>(std::strtoul(c2 + 1, nullptr, 0)) : 0u;
        const uint32_t bt = r32(BATTLE_PTR), a = ok(bt) ? r32(bt + 56 + 4 * sl) : 0;
        if (frame >= from && ok(a) && a + off != armed) { armed = a + off; ::psp_mem_watch_set(armed); std::fprintf(stderr, "[ACTWATCH] frame %u: watching %08X (slot %d fighter %08X +%X)\n", frame, armed, sl, a, off); }
    }
    if (const char* xw = std::getenv("PSPRECOMP_NETSYNC_XWATCH")) {   // "<extra index>:<hex offset>": watch that word of that extra fighter (re-armed when its address changes); [MEM_WATCH] lines name the writer
        static uint32_t armed = 0; const int xi = std::atoi(xw) & 3; const char* c = std::strchr(xw, ':'); const uint32_t off = c ? static_cast<uint32_t>(std::strtoul(c + 1, nullptr, 16)) : 0xD3Cu;
        uint32_t xa2[4] = {}, xf2[4] = {};
        const int nx2 = dissidia_tagteam_extra_actors(xa2, xf2);
        if (xi < nx2 && ok(xa2[xi]) && xa2[xi] + off != armed) { armed = xa2[xi] + off; ::psp_mem_watch_set(armed); std::fprintf(stderr, "[XWATCH] frame %u: watching %08X (extra %d fighter %08X +%X)\n", frame, armed, xi, xa2[xi], off); }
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
    if (const char* df = std::getenv("PSPRECOMP_NETSYNC_DUMPFRAME")) {   // dump frames N-2..N of THIS copy once (a copy that sees no mismatch itself, to diff against the one that does)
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
    for (uint32_t o = 0; o < CAM_LEN; o += BLOCK) {   // the camera manager (fighter=9)
        std::string line; char t[12];
        for (uint32_t i = 0; i < BLOCK; i += 4) { std::snprintf(t, sizeof t, " %08X", b.cam[(o + i) / 4]); line += t; }
        std::fprintf(stderr, "[NETDUMPX] frame=%u fighter=9 addr=%08X block=C%03X%s\n", bad, b.cam_at, o, line.c_str());
    }
}

}  // namespace
namespace {
// ---- desync exchange + host patch ("resync") ----
// On a mismatch (psp_netplay_take_mismatch) each machine broadcasts the raw bytes of the differing fields' 256-byte blocks for the mismatching frame and the two before
// it ('RX' messages on side channel CH_RESYNC) and every machine logs all versions side by side ([NETDUMP] lines, differing words marked with '*'), so one player's log
// has the whole picture. The room host also repairs the state: it announces a plan ('RP': patch frame Fp = now + 2 x input delay + 4, the chunks) and at the start of Fp
// sends its own bytes of those chunks ('RD'); every member waits for them at the start of Fp (at most 800 ms), copies only the words the hash covers (viewer_mask) and
// never a word holding a guest pointer, and the next NETSYNC must match ([RESYNC] lines). The state a member cannot repair this way (a patch that does not hold) is
// left to the full resync, which is NOT built yet (docs: "Desync recovery"): the host then plans a wider patch again (all blocks of both fighters), at most one a second.
// Env: PSPRECOMP_NETSYNC_EXCHANGE=0 / _PATCH=0 / _FULLRESYNC=0 turn a part off. Test: PSPRECOMP_NETSYNC_TEST_CORRUPT=<frame>:<fighter>:<hex word offset>[:<every n frames>]
// flips bits of that word on THIS copy only (at that frame, then every n frames).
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
    const int e0 = 1 + 2 * PER_FIGHTER + 7;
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
        if (ok(hv) || psp_guest_user_ok(hv, 4) || ok(lv) || psp_guest_user_ok(lv, 4)) continue;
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
    if (g_plan.id && g_plan.applied && !g_plan.result_done && frame >= g_plan.fp + 30) {
        g_plan.result_done = true; g_patch_fails = 0; g_widen = false; g_patch_fields.clear();
        std::fprintf(stderr, "[RESYNC] plan %u: result OK: NETSYNC matches for the 30 frames after patch frame %u\n", g_plan.id, g_plan.fp);
    }
}
void rs_test_corrupt(uint32_t frame) {
    static const char* e = std::getenv("PSPRECOMP_NETSYNC_TEST_CORRUPT"); if (!e) return;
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
// A rollback's re-simulated frame (tagteam_net.cpp): the frame being simulated, as at its delivery. g_hw_frame too, as the delivery sets it (10 Dec): the hashes of a
// re-simulated frame mask the rebuilt fighter's +0x3C4 by that frame's number, not by the newest frame played.
void dissidia_netplay_ls_set(uint32_t frame) { g_ls_frame = frame; g_hw_frame = frame; }
void dissidia_netplay_ls_reset() { rs_reset(); g_ls_frame = 0; g_rb_addr[0] = g_rb_addr[1] = 0; }   // a new lock-step battle starts (tagteam_net.cpp): no delivered frame yet
int psp_dispatch_get_recent_funcs(uint32_t* out, int max);   // runtime psp_dispatch.cpp (needs PSPRECOMP_FUNC_TRACE=1)
// PSPRECOMP_STALL_DUMP=1 (diagnostic, final10b: all five copies stopped delivering frames at 9811 for 35-100 s): a thread logs, once a second while no lock-step frame has been
// delivered for 3 s, the game threads' last function entries (with PSPRECOMP_FUNC_TRACE=1), so the log says where the main thread sits.
static std::atomic<int64_t> g_wd_ms{0}; static std::atomic<uint32_t> g_wd_frame{0};
static int64_t wd_now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void stall_watch_start() {
    static bool started = false; if (started || !std::getenv("PSPRECOMP_STALL_DUMP")) return; started = true;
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
// (10 Dec) A tag rollback battle checks confirmed frames (values kept by rollback.cpp per pass) and never ran ring_frame, so the WIDE dump of the first
// mismatching frame was missing there. rollback.cpp now captures the raw words after every pass of a frame (a re-simulated pass overwrites the guessed one),
// numbered like the check (frame + 1), and the dump runs here once a confirmed frame was found to differ.
void dissidia_netplay_ring_capture(uint32_t frame) { if (ring_on()) ring_capture(frame); }
void dissidia_netplay_submit_confirmed(uint32_t frame, const uint32_t* v, int n) {
    if (psp_netplay_sync_check()) psp_netplay_submit_state(frame, v, n);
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
    // The check's hashes (2 fighters x 4352 words, byte-wise FNV, plus a ~640 B packet) are taken every PSPRECOMP_NETSYNC_EVERY-th frame (default 1 = every frame; measured ~0.1% of a frame, so the saving is not worth halving detection; 2+ was for a phone
    // that is the online-only work of every logic frame; a difference is found at most one frame later). Every machine uses the frame number, so the compared
    // frames agree (an older build sends every frame: its extra frames are ignored). PSPRECOMP_NETSYNC_EVERY=1: every frame (the old behaviour).
    static const uint32_t every = [] { const char* e = std::getenv("PSPRECOMP_NETSYNC_EVERY"); const int v = e ? std::atoi(e) : 1; return static_cast<uint32_t>(v < 1 ? 1 : v > 30 ? 30 : v); }();
    static double cost_us = 0; static uint32_t cost_n = 0;
    using SC = std::chrono::steady_clock; auto lap = [](SC::time_point& t) { const auto n = SC::now(); const double us = std::chrono::duration<double, std::micro>(n - t).count(); t = n; return us; };
    static double a_rs = 0, a_hash = 0, a_dump = 0, a_raw = 0, a_ring = 0; static uint32_t a_n = 0; static SC::time_point a_t0 = SC::now(); static double w0 = 0; static uint32_t k0 = 0;
    SC::time_point tl = SC::now();
    rs_test_corrupt(frame);
    rs_frame_start(frame);
    a_rs += lap(tl);
    if (psp_netplay_sync_check() && (frame % every) == 0) {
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
    // [ONLINEPROF] (timing only, every 30 s of an online lock-step battle): per delivered frame the lock-step wait for a peer's input (sleep loop in tagteam_net.cpp), the resync pump / patch,
    // the NETSYNC hash + submit, the block dump, the raw snapshot (resync data) and the state ring; compare with the PERF line's logic avg (it includes the wait). PSPRECOMP_ONLINEPROF=0: off
    if (std::chrono::duration<double>(SC::now() - a_t0).count() >= 30.0) {
        static const bool off = std::getenv("PSPRECOMP_ONLINEPROF") && std::getenv("PSPRECOMP_ONLINEPROF")[0] == '0';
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

void dissidia_netplay_install(uint8_t* rdram) {
    g_ram = rdram;
    if (const char* e = std::getenv("PSPRECOMP_NETSYNC_DUMP"); e && *e) {
        for (const char* p = e; *p;) {
            char* end = nullptr;
            const unsigned long v = std::strtoul(p, &end, 16);
            if (end == p) break;
            if (v < BLOCK_END) g_dump_list.push_back(static_cast<uint32_t>(v) & ~(BLOCK - 1));
            p = *end ? end + 1 : end;
        }
        g_dump_blocks = !g_dump_list.empty();
    }
    if (const char* e = std::getenv("PSPRECOMP_NET_PERTURB"); e && *e) g_perturb_frame = static_cast<uint32_t>(std::strtoul(e, nullptr, 0));
    // No hook on the game's lock-step (FUN_0890D664) any more: plain online battles run on comm_battle.cpp's pad link; this module
    // only keeps the desync check and the state dumps for the tag team's own lock-step (tagteam_net.cpp).
    build_names();
    psp_netplay_set_fields(g_names, NVALUES);
    psp_netplay_set_mode_hook([]() -> std::string { return dissidia_ttnet_running() ? "tag team" : "1v1"; });
}
// The bits of an actor word at `off` the check compares (viewer_mask: 0 = a by-design per-copy word; rollback.cpp's resync keeps such words as they are).
uint32_t dissidia_netsync_viewer_mask(uint32_t off) { return viewer_mask(off); }
bool dissidia_netsync_camctl_on() { return std::getenv("PSPRECOMP_NETSYNC_CAMCTL_OLD") == nullptr && !dissidia_ttnet_running(); }   // rollback.cpp: the camera controllers are checked state (1v1)
