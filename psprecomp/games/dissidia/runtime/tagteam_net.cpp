// games/dissidia/runtime/tagteam_net.cpp - the N-player lock-step of a Communications Mode tag battle (docs/tag-team.md
// "Multiplayer: N-player lock-step").
//
// Retail (docs/multiplayer.md "Battle protocol", docs/tag-team.md "Multiplayer: players and slots"): only the two
// machines whose players are on the stage run the lock-step (EBOOT FUN_0890D664: read the pad, send one 16-bit input
// word per frame to the peer, deliver a frame when every player's word for it is here); the other members are
// spectators (FUN_0890DF58) that get the fighters' input history in batches every 30 frames, so they run up to ~30
// frames behind.
//
// In a tag battle this file replaces that dispatcher on EVERY machine of the group with one protocol:
//   - every member samples its own pad each frame (the game's own sceCtrl read and packing, FUN_0890CE58) and sends its input words
//     (the newest 8, like retail) straight to every other member on a side channel: no machine forwards anyone's input;
//   - "streams" are the fighters' input paths: stream 0 / 1 = the slot fighters (the game's pad slots 0 / 1), stream 2 + n = tag
//     extra n (a pad slot of ours, tagteam.cpp gives it to the extra's private controller object). Each stream has a driver schedule
//     (from frame F: player MAC, or nobody = the AI / no input), decided from battle state only (tagteam.cpp), so every machine has the
//     same schedule;
//   - frame F is delivered when the words for F of the players who drive a stream at F are here (the others are not waited for), then
//     every stream's word is unpacked (FUN_0890D090) into its pad slot. Same code path for every driven fighter, so a partner's driver
//     gets the same delay as a slot fighter's.
// Input delay (psp_netplay_input_delay) and the desync check (netplay.cpp) apply as for the retail lock-step.
//
// Rollback: a driver's word that is not here when its frame is due is predicted (that player's newest real word) and
// the frame delivered anyway, up to PSPRECOMP_ROLLBACK_MAX (8) frames ahead of the newest all-real frame. A late
// differing word makes rollback.cpp restore to that frame and re-run the root passes. Tag battles use it only with
// PSPRECOMP_TTROLLBACK=1 (Rollback netcode "All modes"). See docs/multiplayer.md "Rollback netcode".
//
// Test switches:
//   PSPRECOMP_TTLOCK=0              keep the game's own lock-step (tag battles then have no human partners)
//   PSPRECOMP_TTLOCK_LOG=1          log the lock-step (start, drivers, calls / waits every 5 s, [TTSYNC] every fighter every 30 frames)
//   PSPRECOMP_TTLOCK_PADTEST=1      single player: tag extras flagged human are driven by the local pad (mirror of the player)
//   PSPRECOMP_TTLOCK_FOLLOW=1       the camera follows the extra this machine drives (splits the battle today: camera-dependent movement)
//   PSPRECOMP_TTLOCK_SHORTWAIT_MS=<ms>  how long a frame waits for a late word before the game waits a whole frame (default 25, 0 = no short wait)
//   PSPRECOMP_TTLOCK_BOUND=0        a slow machine's lead also grows for late reports (the old rule; default: not when it is the bottleneck itself)
//   PSPRECOMP_TTLOCK_PROBE=0        the lead is shortened only while every player holds 3+ of our words (default: also after 10 s with no late report: probe down)
//   PSPRECOMP_TTLOCK_SHORTEN=0      no shortening of the lead (default: on, see g_shrink_cur)
//   PSPRECOMP_TTLOCK_CAP_OLD=1      the lead may grow to 5 frames (default: at most 1 above the start delay Auto picked from the ping)
//   PSPRECOMP_TTLOCK_STARTLEAD_OLD=1   held calls before the first frame and in the first 5 s make the lead longer than the start delay (the battle then starts with 5 frames or more)
//   PSPRECOMP_TTLOCK_ADAPT=0        the input lead grows with every wait and never gets shorter (the old behaviour);
//   PSPRECOMP_TTLOCK_SHRINK_MIN=<n> words of ours every other player must hold ahead for 3 s before the lead is shortened by one (default 3)
//   PSPRECOMP_TTLOCK_TIMEOUT=<s>    seconds without a needed peer's input before this machine leaves the battle (default 10, 0 = wait forever)
//   PSPRECOMP_TTLOCK_LAT=1          log every delivered frame in which a stream's buttons change ([TTLAT], for the latency measurement)
//   PSPRECOMP_TTNET_LOWHP=<slot>:<frame>   test aid: that slot fighter's live HP -> 1 at that lock-step frame
//   PSPRECOMP_TTPAUSE_OFF=1         no pause menu / forfeit in an online tag battle (Start does nothing, as before)
#include "lock_input.h"
#include "psp_ge_draw.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "psp_game_module.h"
#include "psp_runtime.h"
#include "psp_netplay.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "net_pause.h"
#include <algorithm>
#include <unistd.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

int dissidia_split_stream_player(int stream);   // tagteam.cpp: split screen: the local player (1..3) whose controller drives this input stream, -1 = none
bool psp_input_local_pad(int p, uint32_t* buttons, uint32_t* analog);   // runtime psp_event_loop.cpp
void dissidia_input_turn_stick(uint8_t* lx, uint8_t* ly);   // input.cpp
bool dissidia_split_paused();   // tagteam.cpp: the pause menu is open
void dissidia_start_note(uint32_t ctrls);   // tagteam.cpp: a START press is kept for the next START check
bool dissidia_split_fight();   // tagteam.cpp: several local players, the fight is running (also in an EX Burst)
bool dissidia_tagteam_stream_out(int s);
uint32_t dissidia_tagteam_tagmenu_buttons(int s, uint32_t buttons);   // tagteam.cpp: the tag-in menu (Teams mode) reads every stream's synced buttons; SELECT + faces are kept from the game while held        // tagteam.cpp: that stream's fighter is out for good and parked (FFA): its pad word is neutral
bool dissidia_tagteam_ffa_battle();            // tagteam.cpp: this battle is a Free-for-all (the host's roster: the same on every machine)
bool dissidia_tagteam_decided();               // tagteam.cpp: the battle is decided (a side has nobody left; made from lock-step state, the same frame on every machine)
bool dissidia_tagteam_rebuild_hold();          // tagteam.cpp: a due rebuild's files are not in on this copy (the frame waits)
bool dissidia_tagteam_comms_battle();          // tagteam.cpp: a Communications Mode tag battle (every machine of the group agrees)
bool dissidia_tagteam_slot_driver_mac(int side, uint8_t mac[6]);   // tagteam.cpp: the owner of side's stage row in the host's roster
int dissidia_tagteam_player_macs(uint8_t (*out)[6], int max);      // tagteam.cpp: every owner of a player's row in it (0: no roster yet)
bool dissidia_tagteam_roster_host();           // tagteam.cpp: this machine is the room's host (its roster decides the battle)
void tagteam_hud_netcode(int mode, int ping_ms, int delay);   // tagteam_hud.cpp: the netcode badge
bool dissidia_tagteam_roster_ready();          // tagteam.cpp: this machine has the battle's agreed roster
int dissidia_tagteam_roster_pack(uint8_t* out, int max);
bool dissidia_tagteam_roster_adopt(const uint8_t* d, int n);
bool dissidia_tagteam_gear_pending();                                   // tagteam.cpp: the host offers the CPU builder's gear snapshot and has not decided the mode yet
int dissidia_tagteam_gear_chunk(int idx, uint8_t* out, int max);        // 'T' 'G' chunk idx of the snapshot (0 = none)
int dissidia_tagteam_gear_chunks();
bool dissidia_tagteam_gear_rx(const uint8_t* d, int n, uint32_t* hash); // a member: a chunk came in; true = the snapshot is complete and valid
bool dissidia_tagteam_gear_ack_ok(const uint8_t* d, int n);             // the host: a 'TK' for this snapshot
void dissidia_tagteam_gear_decide(bool all_acked);
bool dissidia_tagteam_gear_timed_out();
uint32_t dissidia_tagteam_battle_gen();
int dissidia_tagteam_fighters(uint32_t* out, int max);   // tagteam.cpp: every fighter of the battle (slots, extras)        // tagteam.cpp: +1 per battle setup
void dissidia_netplay_ls_reset(); void dissidia_netplay_note_rebuild(int slot, uint32_t frame);
double g_ls_wait_us = 0; uint32_t g_ls_waits = 0;   // lock-step wait time (read by netplay.cpp's [ONLINEPROF] line)
void dissidia_netplay_frame_delivered(uint32_t frame);   // netplay.cpp: desync check / dumps for a delivered frame
void dissidia_netplay_frame_delivered_rb(uint32_t frame);   // netplay.cpp: the stall watch only (a rollback battle's desync check runs on confirmed frames)
void dissidia_netplay_submit_confirmed(uint32_t frame, const uint32_t* v, int n);
bool dissidia_rb_predict_ok(uint32_t floor);              // rollback.cpp
bool dissidia_rb_ready();                                  // rollback.cpp: tracking, warm-up over
bool dissidia_rb_in_root_pass();                           // rollback.cpp: the calling code runs inside a pass of the root task list
void dissidia_rb_note_barrier(uint32_t frame);
bool dissidia_tagteam_rb_unsettled();
const char* dissidia_tagteam_rb_unsettled_why();
bool dissidia_tagteam_rb_xas_soon(int frames);
bool dissidia_tagteam_rb_finish_near();
bool dissidia_tagteam_rb_intro_due();
bool dissidia_tagteam_rb_intro_window();
bool dissidia_tagteam_rb_intro_fire();                       // tagteam.cpp: an intro timer runs in this frame (no lead)
bool dissidia_tagteam_rb_intro_fire_old();
uint32_t dissidia_comm_test_summon_taken();   // comm_battle.cpp: the frame the TEST_SUMMON request was taken in, 0 = not yet
bool dissidia_tagteam_slot_hp0();         // tagteam.cpp: the same test without the opt-out (MISPREDICT_KO test aid)   // tagteam.cpp: a slot fighter at HP 0 in the battle phase (the next pass may end the rollback engine)
void dissidia_rb_fw_dump(uint32_t frame);
void dissidia_rb_full_scan_next();                         // rollback.cpp: the next gameplay pass scans every page (tag events)
void dissidia_spectate_frame_confirmed(uint32_t frame);     // spectate.cpp: the spectator publisher reads confirmed state only
int dissidia_tagteam_extra_actors(uint32_t* out, uint32_t* flags, int max);   // tagteam.cpp
uint32_t dissidia_tagteam_exsphere(int k);   // tagteam.cpp
extern uint32_t g_mem_watch_tag;   // runtime psp_dispatch.cpp: the frame [MEM_WATCH] lines name
void psp_mem_watch_set(uint32_t addr);                     // runtime psp_dispatch.cpp: diagnostic write watch                  // rollback.cpp: diagnostic (FWORDS)                       // tagteam.cpp: a tag event (KO, call-in, rebuild, swap) is in flight              // rollback.cpp: no rollback across this frame (lock step until the words before it are real)
bool dissidia_rb_resim_active();
bool dissidia_rb_vals(uint32_t frame, std::vector<uint32_t>* v);
uint32_t dissidia_rb_barrier();
float dissidia_battle_age();                               // framerate.cpp
void dissidia_battle_age_set(float a);
bool dissidia_tagteam_rb_gate();                          // tagteam.cpp: the battle proper runs (not the intro / start loads)
uint32_t dissidia_tagteam_rb_sig();
uint32_t dissidia_tagteam_rb_unsaved_sig();
bool dissidia_tagteam_tagin_due(uint32_t F);                 // tagteam.cpp: a deferred tag-in runs in frame F
bool dissidia_rb_fight_on();
uint32_t dissidia_rb_battle_phase();
bool dissidia_tagteam_rebuild_due_soon(); bool dissidia_tagteam_rebuild_pending();                    // tagteam.cpp: test aid MISPREDICT_REBUILD (a held rebuild's finish is due within two frames)
int dissidia_tagteam_tmenu_sel(int s);                       // tagteam.cpp: the bench place a stream's open tag menu has chosen (-1: none / closed)                        // tagteam.cpp: host-side state that changes at discrete events
void dissidia_tagteam_rb_host_save(std::vector<uint8_t>* out);
void dissidia_tagteam_rb_host_load(const std::vector<uint8_t>& in);
void dissidia_netplay_note_delay(int delay);
void dissidia_tagteam_forfeit_apply(const uint8_t* mac, uint32_t frame);   // tagteam.cpp: a player forfeits at this lock-step frame (same on every machine)
uint32_t dissidia_camera_manager();                      // camera.cpp
void dissidia_netbuild_local(char* out, size_t n, int* proto);                               // net_packs.cpp: this build's id (git commit) and netcode version
void dissidia_netbuild_note(const uint8_t mac[6], int proto, const char* commit);            // a member's build id (from the roster exchange)
std::string dissidia_netbuild_text(const uint8_t mac[6]);                                    // "" = the same build, else the notice text naming both

void dissidia_input_sync_heading(uint32_t pad, uint32_t word);   // input.cpp (a word without the valid bit: no analog heading for that pad this frame)
void dissidia_input_turn_stick(uint8_t* lx, uint8_t* ly);        // input.cpp
void dissidia_input_heading_save();                              // input.cpp (a rollback re-simulation brackets its pad writes with these)
void dissidia_input_heading_restore();
std::string psp_adhoc_peer_nick(const uint8_t* mac);   // psp_hle_adhoc.cpp
void dissidia_netspeed_held(const std::string& who);   // framerate.cpp: a pass held for this player (the SLOW icon's blame)
void dissidia_l30_slip_ms(double ms);                   // framerate.cpp: push this copy's frame schedule back
uint32_t dissidia_lock_pad(int player, uint32_t raw);   // lockhold.cpp
namespace {
constexpr uint32_t NET_DISPATCH = 0x0890C5BCu;   // EBOOT: per-frame lock-step update (a0 = net object; +64: 0 = FUN_0890D664, 1 = FUN_0890DF58)
constexpr uint32_t NET_PACK = 0x0890CE58u;       // EBOOT: (net object, SceCtrlData*) -> 16-bit input word
constexpr uint32_t NET_UNPACK = 0x0890D090u;     // EBOOT: (net object, SceCtrlData* out, word)
constexpr uint32_t CTRL_READ = 0x089C5AA8u;      // sceCtrlReadBufferPositive (the game's import stub)
constexpr uint32_t PAD_UPDATE = 0x08871E24u;     // EBOOT: a pad slot's per-frame update (a0 = slot; +80 == 1: take the SceCtrlData at +64 instead of the local pad)
constexpr uint32_t CTRL_UPDATE_ALL = 0x08872D88u;   // EBOOT: (pad manager) the two controller objects' per-frame update, FUN_088725A0 each (after the pad slots')
constexpr uint32_t CTRL_UPDATE = 0x088725A0u;       // EBOOT: a controller object's per-frame update: held / pressed / released from its pad slot (+0x40)
constexpr uint32_t PAD_SLOTS_PTR = 0x089D6008u;  // the pad manager: two 96-byte pad slots
constexpr uint32_t BATTLE_PTR = 0x089D6A10u;
constexpr uint32_t OFF_FLAGS = 16, OFF_MODE = 64, OFF_LOCAL_IDX = 68, OFF_FRAME = 72, OFF_PEERS = 76, OFF_PEER_COUNT = 852;
constexpr uint16_t CH_INPUT = 2, CH_ROSTER = 3, CH_RB = 4;   // CH_ROSTER: the host's roster ('TR') and the members' acknowledgement ('TA')
uint32_t g_tm_sent = 0; std::chrono::steady_clock::time_point g_tm_t0;   // the host's netcode choice messages this battle (logged at the lock-step start)
constexpr int MAX_STREAMS = 12, RING = 512, WINDOW = 8, MAX_LEAD = 4;
// A packet carries the words from the first one its receiver lacks (its 'want', below), at most WINDOW_MAX; without a
// want the newest WINDOW. There is no resend: a word that left every packet before the receiver had it would be lost
// for good and everyone would wait for ever.
// The frames of ours still on their way to a player and back must fit: 16 was half a second, so at a ping over ~500 ms every player's fight ran at 16 frames per ping (700 ms: 21
// frames a second, the SLOW icon on for good, whatever the device). 32 = a second. PSPRECOMP_TTLOCK_WINDOW16_OLD=1 = 16 as before.
constexpr int WINDOW_MAX = 32;
static int window_max() { static const int n = std::getenv("PSPRECOMP_TTLOCK_WINDOW16_OLD") ? 16 : WINDOW_MAX; return n; }
using Mac = std::array<uint8_t, 6>;

// A stream's word per frame: the game's own 16-bit input word (8-way stick bits + buttons) in the low half, and from an
// analog heading in the high half (bit 28 valid, bits 16-21 / 22-27 = the stick direction x / y as round(31 * unit) +
// 32), quantised on the sender so every machine gets the same numbers. input.cpp turns it into the walk direction of
// the slot fighters (smooth analog walking online). Bit 29: R2 (pad bit 0x0800), which the game's 16-bit word has no room
// for (it packs SELECT there) and a mod's battle code reads.
constexpr uint32_t WORD_R2 = 1u << 29, PAD_R2 = 0x0800u;
using Word = uint32_t;
bool g_heading_old = false;
uint8_t* g_ram = nullptr;
FuncPtr g_orig_dispatch = nullptr, g_orig_pad_update = nullptr, g_orig_ctrl_all = nullptr, g_ctrl_update = nullptr, g_pack = nullptr, g_unpack = nullptr, g_ctrl_read = nullptr;
uint32_t g_pu_calls = 0, g_ca_calls = 0;   // pad updates / controller updates per delivered frame (log)
bool g_enabled = true, g_log = false, g_padtest = false, g_lat = false, g_log2 = false;

bool ok(uint32_t a, uint32_t n = 4) { return a >= 0x08800000u && a + n < 0x0A000000u; }
uint32_t rd(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
void wr(uint32_t a, uint32_t v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
// PSPRECOMP_ORBDIG=2: everything the sphere / EX Core update reads or keeps, logged on every pass (start and end,
// gameplay / drawn-only / replayed) as the words that changed since the previous line ([ORBX] f<frame> <kind><s|e>
// name:old>new ...): the crystal manager's switches (+0x00/+0x60/+0xB4/+0xD8.. bytes; +0xDA = stopped, +0xDB = its
// Update ran this frame), its vertex double buffer, the actor list head, the frame step / slow-motion object / timer,
// the three RNG words, the sphere pool header (scan cursors +0x70.., buckets, lists), a count of spheres per state, the
// fighters' sphere entries (point, intake range, core flag, ...) and the fighters' credit counters / state words, the
// EX Core manager (manager +0x16C) and its cores (state, counters).
int orbdig_level() { static const int l = [] { const char* e = ENV_HOT("PSPRECOMP_ORBDIG"); return e ? std::atoi(e) : 0; }(); return l; }
void orb_watch(uint32_t frame, char kind, bool end) {
    if (!g_ram) return;
    std::vector<std::pair<std::string, uint32_t>> v; v.reserve(160);
    auto add = [&](const char* n, uint32_t a) { v.emplace_back(n, ok(a, 4) ? rd(a) : 0xFFFFFFFFu); };
    auto addv = [&](const std::string& n, uint32_t val) { v.emplace_back(n, val); };
    const uint32_t mgr = rd(0x08ABBDF8u); if (!ok(mgr, 0x200)) return;
    add("m00", mgr); add("m60", mgr + 0x60u); add("mB4", mgr + 0xB4u); add("mB4+C", mgr + 0xC0u); add("mB4+18", mgr + 0xCCu); add("mB4+1C", mgr + 0xD0u); add("mD8", mgr + 0xD8u);
    add("mA8", mgr + 0xA8u); add("m1A4+8", mgr + 0x1ACu); add("m1A4+C", mgr + 0x1B0u);
    { const uint32_t g = rd(0x089D4958u); addv("actors", ok(g, 0x10) ? rd(g + 0xCu) : 0xFFFFFFFFu); }
    add("step", 0x089D5EACu); { const uint32_t so = rd(0x089D5EA8u); addv("slow0", ok(so, 12) ? rd(so) : 0); addv("slow4", ok(so, 12) ? rd(so + 4u) : 0); addv("slow8", ok(so, 12) ? rd(so + 8u) : 0); }
    { const uint32_t tm = rd(0x089D69E0u); addv("tm18", ok(tm, 0x20) ? rd(tm + 0x18u) : 0); }
    add("rng", 0x09AF84D0u); add("rng2", 0x09AFB89Cu); add("rng3", 0x09B6B824u);
    const uint32_t pool = mgr + 0xDCu;
    for (uint32_t o = 0; o < 0x80u; o += 4) { char n[16]; std::snprintf(n, sizeof n, "h%02X", o); add(n, pool + o); }
    { const uint32_t base = rd(pool + 8u), cnt = rd(pool + 4u); uint32_t hist[8] = {};
      if (ok(base, 4) && cnt > 0 && cnt <= 2048u && ok(base, cnt * 0x74u)) for (uint32_t i = 0; i < cnt; i++) { const uint32_t st = rd(base + i * 0x74u + 4u) & 0xFFFFu; hist[st < 8 ? st : 0]++; }
      for (int k = 1; k < 8; k++) { char n[8]; std::snprintf(n, sizeof n, "st%d", k); addv(n, hist[k]); } }
    { const uint32_t fe = mgr + 0x1B8u, fb = rd(fe + 8u), fn = rd(fe + 4u); addv("fents", fn);
      if (ok(fb, 4) && fn > 0 && fn <= 12u && ok(fb, fn * 0x48u)) for (uint32_t i = 0; i < fn; i++) {
        const uint32_t e = fb + i * 0x48u; char n[24];
        for (uint32_t o = 0; o < 0x48u; o += 4) { std::snprintf(n, sizeof n, "e%u+%02X", i, o); add(n, e + o); }
        const uint32_t f = rd(e + 0x38u);
        if (ok(f, 0x1300)) { static const uint32_t fo[] = {0x100, 0x104, 0x108, 0x380, 0x384, 0x388, 0x38C, 0x3A0, 0x490, 0x542, 0x5B0, 0x5B4, 0x10C8, 0x12A4};
          for (uint32_t o : fo) { std::snprintf(n, sizeof n, "f%u+%X", i, o); add(n, f + o); } }
      } }
    { const uint32_t cm = mgr + 0x16Cu; for (uint32_t o = 0; o < 0x38u; o += 4) { char n[16]; std::snprintf(n, sizeof n, "c%02X", o); add(n, cm + o); }
      const uint32_t cb = rd(cm + 0x30u), cn = rd(cm + 0x2Cu);
      if (ok(cb, 4) && cn > 0 && cn <= 16u && ok(cb, cn * 0xE0u)) for (uint32_t i = 0; i < cn; i++) {
        static const uint32_t co[] = {0x10, 0x14, 0x20, 0x2C, 0x30, 0x34, 0x38, 0x48, 0x54, 0x5C, 0xD4, 0xD8}; char n[24];
        for (uint32_t o : co) { std::snprintf(n, sizeof n, "k%u+%02X", i, o); add(n, cb + i * 0xE0u + o); } } }
    static std::vector<std::pair<std::string, uint32_t>> last;
    std::string out; bool fresh = last.size() != v.size();
    for (size_t i = 0; i < v.size(); i++) {
        if (!fresh && last[i].first == v[i].first && last[i].second == v[i].second) continue;
        if (!fresh && last[i].first != v[i].first) { fresh = true; break; }
        char b[64]; std::snprintf(b, sizeof b, " %s:%X>%X", v[i].first.c_str(), fresh ? 0u : last[i].second, v[i].second); out += b;
    }
    if (fresh) { out.clear(); for (auto& p : v) { char b[64]; std::snprintf(b, sizeof b, " %s=%X", p.first.c_str(), p.second); out += b; } }
    if (!out.empty()) std::fprintf(stderr, "[ORBX] f%u %c%c%s%s\n", frame, kind, end ? 'e' : 's', fresh ? " FULL" : "", out.c_str());
    last = std::move(v);
}
// Diagnostic PSPRECOMP_ORBDIG=1: at the start of every pass (kind p = first, r = re-simulated) a digest of the sphere
// pool (CRYSTAL_MANAGER *(0x08ABBDF8) + 0xDC, array of 0x74-byte particles, state s16 at +4), the particle RNG word
// 0x09B6B824 and the frame step 0x089D5EAC. Diff the two copies' [ORBDIG] lines to find where the spheres first part.
void orb_digest(uint32_t frame, char kind) {
    static const bool on = ENV_HOT("PSPRECOMP_ORBDIG") != nullptr;
    if (!on || !g_ram) return;
    const uint32_t mgr = rd(0x08ABBDF8u); if (!ok(mgr, 0x200)) return;
    const uint32_t pool = mgr + 0xDCu, base = rd(pool + 8u), cnt = rd(pool + 4u);
    auto fnv = [](uint32_t h, uint32_t w) { for (int i = 0; i < 4; i++) { h ^= (w >> (8 * i)) & 0xFFu; h *= 16777619u; } return h; };
    uint32_t hh = 2166136261u, ha = 2166136261u, hp = 2166136261u; int act = 0;
    for (uint32_t o = 0; o < 0x80u; o += 4) hh = fnv(hh, rd(pool + o));
    if (ok(base, 4) && cnt > 0 && cnt <= 2048u && ok(base, cnt * 0x74u)) for (uint32_t i = 0; i < cnt; i++) {
        const uint32_t p = base + i * 0x74u; const uint32_t st = rd(p + 4u) & 0xFFFFu; if (st == 0) continue; act++;
        ha = fnv(ha, i); for (uint32_t o = 0; o < 0x74u; o += 4) ha = fnv(ha, rd(p + o));
        hp = fnv(hp, i); hp = fnv(hp, st); for (uint32_t o = 8; o < 0x14u; o += 4) hp = fnv(hp, rd(p + o));
    }
    std::fprintf(stderr, "[ORBDIG] f%u %c rng3 %08X dt %08X act %d hdr %08X all %08X pos %08X\n", frame, kind, rd(0x09B6B824u), rd(0x089D5EACu), act, hh, ha, hp);
    if (orbdig_level() >= 2) orb_watch(frame, kind, false);
    // PSPRECOMP_ORBDIG_DUMP=<from>-<to>: every word of every live sphere at the start of the passes of those frames (p / r passes only; [ORBW] f<frame> <kind> <index>: 29 words)
    static uint32_t dlo = 1, dhi = 0;
    static const bool dparsed = [] { if (const char* e = ENV_HOT("PSPRECOMP_ORBDIG_DUMP")) std::sscanf(e, "%u-%u", &dlo, &dhi); return true; }();
    (void)dparsed;
    if (kind != 'd' && frame >= dlo && frame <= dhi && ok(base, 4) && cnt > 0 && cnt <= 2048u && ok(base, cnt * 0x74u)) for (uint32_t i = 0; i < cnt; i++) {
        const uint32_t p = base + i * 0x74u; if ((rd(p + 4u) & 0xFFFFu) == 0) continue;
        char b[29 * 9 + 1]; int n = 0; for (uint32_t o = 0; o < 0x74u; o += 4) n += std::snprintf(b + n, sizeof b - n, " %08X", rd(p + o));
        std::fprintf(stderr, "[ORBW] f%u %c %u%s\n", frame, kind, i, b);
    }
    // Also the fighters' entries (manager +0x1B8: array *(+8) of *(+4) 0x48-byte entries; +4 target point = fighter
    // +0x100, +0x10 intake range,
    // +0x14 core flag, +0x38 fighter): [ORBF] f<frame> <kind> <index> <fighter> x y z range flag14
    if (kind != 'd' && frame >= dlo && frame <= dhi) {
        const uint32_t fe = mgr + 0x1B8u, fb = rd(fe + 8u), fn = rd(fe + 4u);
        if (ok(fb, 4) && fn > 0 && fn <= 12u && ok(fb, fn * 0x48u)) for (uint32_t i = 0; i < fn; i++) {
            const uint32_t e = fb + i * 0x48u;
            std::fprintf(stderr, "[ORBF] f%u %c %u %08X %08X %08X %08X %08X %02X\n", frame, kind, i, rd(e + 0x38u), rd(e + 4u), rd(e + 8u), rd(e + 0xCu), rd(e + 0x10u), rd(e + 0x14u) & 0xFFu);
        }
    }
}
std::string mac_str(const Mac& m) { char b[24]; std::snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]); return b; }

struct Ring { uint32_t tag[RING] = {}; Word w[RING] = {}; uint32_t newest = 0; int64_t heard_us = 0;   // tag = frame + 1 (0 = empty)
    bool has(uint32_t f) const { return tag[f % RING] == f + 1; }
    void put(uint32_t f, Word v) { tag[f % RING] = f + 1; w[f % RING] = v; if (f + 1 > newest) newest = f + 1; } };
struct Sched { uint32_t from; bool human; Mac mac; };
struct Stream { std::vector<Sched> s; uint32_t pad = 0, ctrl = 0, gen = 0; Word last = 0; bool gone = false; };   // gone: the battle's memory went back to the heap (stale_pad)

// ---- state of the running battle ----
bool g_running = false;
uint32_t g_gen = 0xFFFFFFFFu, g_obj = 0, g_F = 0, g_seq = 0, g_waits = 0, g_delivered = 0;
Mac g_me{};
Ring g_local;
std::map<Mac, Ring> g_remote;
Stream g_streams[MAX_STREAMS];
uint32_t g_wait_since = 0; bool g_wait_logged = false;
bool g_decided_logged = false;
std::vector<Mac> g_gear_acked; uint32_t g_gear_calls = 0;   // the host: members that hold the CPU gear snapshot
std::vector<Mac> g_roster_acked; uint32_t g_roster_calls = 0; bool g_roster_wait_logged = false;   // the host: members that have its roster
// The input lead (frames the own input runs ahead of the battle = the input delay the player feels). The pad is also
// sampled in a call that waits, so each wait lengthens the lead. The faster machine soon waits now and then for good,
// and its own lead only gives the OTHER players time. So each packet tells its receiver how many of its words the
// sender holds ("slack", tail 'S' + count), used both ways:
//  - a wait does not make the lead longer while every other player reports at least 2 of our words in hand (our lead is not the reason);
//  - when every other player has held at least g_shrink_min of ours for 3 s without a wait, one pad sample is left out: one frame shorter;
// - the tail's third byte says how often in its last 5 s the sender held a frame LATE_MS or longer for OUR word;
//   g_late_min (2) or more lengthens the lead by one frame. - a machine that keeps holding frames for a player with 3
//   or more of its words in hand, while mostly holding at most one of theirs, is AHEAD: it gives up one frame (one 33
//   ms wait) instead of reporting late.
//
// The floor is the Network Delay setting (1 with Auto). PSPRECOMP_TTLOCK_ADAPT=0 turns this off.
struct Report { int64_t ms; int have, late; };
constexpr int64_t LATE_MS = 8;
std::map<std::array<uint8_t, 6>, std::deque<int64_t>> g_late;   // when we had to hold a frame LATE_MS or longer for that player's word (last 5 s)
std::map<std::array<uint8_t, 6>, std::deque<Report>> g_mine;   // what we reported to every player in the last 2 s: how many of ITS words we held
std::map<std::array<uint8_t, 6>, std::deque<Report>> g_slack;   // the last 3 s of every player's reports
std::chrono::steady_clock::time_point g_quiet_t0;                // the last wait or change of the lead
int g_floor = 2, g_start = 2, g_shrink_min = 3, g_shrink_s = 10, g_shrink_cur = 10, g_late_min = 2; bool g_adapt = true, g_shorten = true, g_bound_ok = true, g_probe = true; uint32_t g_shrinks = 0, g_kept = 0, g_grows = 0, g_slips = 0;
// When the lead was last made longer. A report counts the holds of the sender's last 5 s, so the next lengthening waits
// until those holds are out of the reports (5 s + the trip): with only the 2.5 s quiet rule the same two holds made the
// lead longer twice.
int64_t g_grow_ms = -1000000;
// A dip must not stay in the lead.
//  - When THIS machine is the slow one (it delivers under 29.3 frames a second and has not waited itself in the last 4 s), the others hold
//    for our words however far ahead we sample: a longer lead only adds input delay, the fight simply runs slower for everyone (as on
//    the PSP). Late reports then do not lengthen the lead (PSPRECOMP_TTLOCK_BOUND=0: they do, as before).
// - Shortening is on: after 10 s in which every player held 3+ of our words and nobody waited, one frame shorter,
//   repeatedly. A lengthening within 40 s of a shortening doubles that quiet time (up to 80 s), 60 s without one sets
//   it back to 10 s.
int64_t now_ms();
int64_t g_shrunk_ms = -1000000, g_shrink_ok_ms = 0;
struct Sec { int64_t ms; uint32_t delivered, waits; };
std::deque<Sec> g_secs;
bool self_bound() {
    const int64_t t = now_ms();
    if (g_secs.empty() || t - g_secs.back().ms >= 1000) { g_secs.push_back({t, g_delivered, g_waits}); while (g_secs.size() > 6) g_secs.pop_front(); }
    if (g_secs.size() < 5 || t - g_secs.front().ms > 6000) return false;
    const Sec& a = g_secs.front(); const Sec& b = g_secs.back(); const double dt = (b.ms - a.ms) / 1000.0;
    return dt >= 3.5 && (b.delivered - a.delivered) < 29.3 * dt && b.waits == a.waits;
}
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void slack_reset() { g_slack.clear(); g_late.clear(); g_mine.clear(); g_quiet_t0 = std::chrono::steady_clock::now(); }
int late_count(const std::array<uint8_t, 6>& m) {   // holds for that player's words in the last 5 s
    auto it = g_late.find(m); if (it == g_late.end()) return 0;
    const int64_t from = now_ms() - 5000; while (!it->second.empty() && it->second.front() < from) it->second.pop_front();
    return static_cast<int>(std::min<size_t>(it->second.size(), 255));
}
// the reports of one player in the last `ms`: how many and the smallest (false: none)
bool slack_of(const std::array<uint8_t, 6>& m, int64_t ms, int* count, int* least) {
    auto it = g_slack.find(m); if (it == g_slack.end()) return false;
    const int64_t from = now_ms() - ms; int n = 0, mn = 255;
    for (auto r = it->second.rbegin(); r != it->second.rend() && r->ms >= from; ++r) { n++; mn = std::min(mn, r->have); }
    *count = n; *least = mn; return n > 0;
}
// no report of that player in the last `ms` said that our words were late there (a player who holds none of our words ahead, because it runs right at
// the edge of what we send, is still not hurt by our lead: the lead is probed down then, and goes up again by the late reports if it was needed)
bool late_free(const std::array<uint8_t, 6>& m, int64_t ms) {
    auto it = g_slack.find(m); if (it == g_slack.end()) return false;
    const int64_t from = now_ms() - ms;
    for (auto r = it->second.rbegin(); r != it->second.rend() && r->ms >= from; ++r) if (r->late > 0) return false;
    return true;
}
std::string slack_text() {   // log: every player's reports of the last 3 s (how many / the smallest)
    std::string t; for (auto& [m, q] : g_slack) { int n = 0, mn = 0; if (!slack_of(m, 3000, &n, &mn)) continue; char b[64]; std::snprintf(b, sizeof b, "; %02x:%02x holds %d+ of ours (%d reports)", m[4], m[5], mn, n); t += b; }
    return t;
}
// This machine runs ahead of that player: it has had 3 or more of our words in hand for a second, and we had at most one of its
// words in hand in at least half of our packets of the last 2 s.
bool ahead_of(const std::array<uint8_t, 6>& m) {
    int c = 0, least = 0;
    if (!slack_of(m, 1000, &c, &least) || c < 10 || least < 3) return false;
    auto it = g_mine.find(m); if (it == g_mine.end()) return false;
    const int64_t from = now_ms() - 2000; int n = 0, low = 0;
    for (auto r = it->second.rbegin(); r != it->second.rend() && r->ms >= from; ++r) { n++; if (r->have <= 1) low++; }
    return n >= 20 && low * 2 >= n;
}
// The pace of the delivered frames (the smoothness the player sees): the time between two deliveries, per 5 s and over the battle.
struct Pace { int64_t last_us = 0; double sum = 0, sq = 0; uint32_t n = 0, hitches = 0; double max = 0;
    void add(int64_t us) { if (last_us) { const double d = (us - last_us) / 1000.0; sum += d; sq += d * d; n++; if (d > max) max = d; if (d > 50.0) hitches++; } last_us = us; }
    double sd() const { if (n < 2) return 0; const double m = sum / n; return std::sqrt(std::max(0.0, sq / n - m * m)); } };
Pace g_pace5, g_pace;
int64_t g_shortwait_us = 25000; uint32_t g_shortwaits = 0;   // the short wait for a late word before a frame is given up (PSPRECOMP_TTLOCK_SHORTWAIT_MS); frames it saved
double g_timeout_s = 10.0;   // a peer that sends nothing for this long (wall clock) while the lock-step needs its input has left: PSPRECOMP_TTLOCK_TIMEOUT
std::chrono::steady_clock::time_point g_wait_t0;
// ---- The pause menu (Start) and the forfeit ----
// Start opens a small menu on THIS machine only; the battle does not stop, and this player's input word is neutral
// while it is open. "Forfeit" (YES / NO, NO first) sends a frame number: from that lock-step frame every machine treats
// the player as gone (dissidia_tagteam_forfeit_apply) and his own machine leaves the battle.
constexpr uint32_t kBtnStart = 0x8u, kBtnUp = 0x10u, kBtnRight = 0x20u, kBtnDown = 0x40u, kBtnLeft = 0x80u, kBtnCircle = 0x2000u, kBtnCross = 0x4000u;
constexpr uint32_t kForfeitLead = 30;   // frames between the YES press and the frame every machine applies it on (a human that drives nothing is not waited for)
bool g_pm_off = false;
// Leave watchdog (forfeit / lost peer): F_QUIT is set and retail's own leave (battle phase -> 8) is expected within a
// moment. If the battle is still running kLeaveWatch dispatcher calls later, the phase is set to 8 here.
// PSPRECOMP_TTPAUSE_LEAVE_TEST=1: test aid, the quit flag is not set at all (retail never leaves).
uint32_t g_leave_gen = 0; bool g_leaving = false; uint32_t g_leave_calls = 0; bool g_leave_forced = false;
constexpr uint32_t kLeaveWatch = 90;
int g_pm_state = 0, g_pm_sel = 0;   // state: 0 closed, 1 menu, 2 confirm (sel 0 = NO, 1 = YES), 3 forfeit sent (waiting for its frame)
uint32_t g_pm_prev = 0, g_pm_mask = 0; int g_pm_stick_prev = 0;
uint32_t g_my_forfeit = 0;                  // the lock-step frame this player's forfeit takes effect on (0 = none)
std::map<Mac, uint32_t> g_forfeit_at;       // every player's announced forfeit frame (also ours)
std::vector<Mac> g_forfeit_done;
// The streams' driver schedules are host-side state the battle code changes inside a frame (KO hands a stream to the
// AI, a spawn names its driver): with rollback each change is journalled, and restoring a frame's host state undoes the
// later ones. A forfeit's change is made by the delivery, which a re-simulation does not repeat, so it is kept apart
// and put back after every revert.
struct SchedChange { uint64_t seq; int stream; std::vector<Sched> before; uint32_t pad, ctrl, gen; };
std::deque<SchedChange> g_sj; uint64_t g_sj_seq = 0;
std::vector<std::pair<int, Sched>> g_sched_forfeit;   // (stream, the AI entry from the forfeit frame) of every forfeit applied
struct LowHp { uint32_t slot, frame; bool done; }; std::vector<LowHp> g_lowhp;   // PSPRECOMP_TTNET_LOWHP=<slot>:<frame>[,<slot>:<frame>...]
void lowhp_apply(const LowHp& l, bool resim);   // below (the test aid's HP write: on its frame, live and when a rollback re-simulates that frame)

// The pad objects keep game-loop-rate state: FUN_08871BD0 (pads) and FUN_088725A0 (controllers) count auto-repeat
// timers down and clear pressed / released edges once per update. The loop also updates while the lock-step waits, so
// that state would differ per machine; in a lock-step battle they update once per DELIVERED frame
// (PSPRECOMP_TTLOCK_PADEVERY=1: every iteration).
struct Seen { uint32_t gen = 0xFFFFFFFFu, n = 0xFFFFFFFFu; };
std::map<uint32_t, Seen> g_seen; bool g_padevery = false;
bool stale_update(uint32_t obj) {   // true: no frame was delivered since this object's last update (skip it)
    // Once the battle is decided (or outside a Comm battle) the lock-step is over: pads and controllers update every loop again, so the
    // retail finish / results / menus always see the buttons (determinism only matters up to the decision).
    if (!g_running || g_padevery || dissidia_tagteam_decided() || !dissidia_tagteam_comms_battle() || dissidia_rb_resim_active()) return false;   // (a re-simulated frame updates every pad once)
    Seen& s = g_seen[obj]; const uint32_t gen = dissidia_tagteam_battle_gen();
    const bool stale = s.gen == gen && s.n == g_delivered; s.gen = gen; s.n = g_delivered; return stale;
}

bool driver_at(int s, uint32_t f, Mac* m) {   // the stream's driver at frame f (false = nobody: the AI or no input)
    const Sched* cur = nullptr;
    for (const Sched& e : g_streams[s].s) if (e.from <= f) cur = &e;
    if (!cur || !cur->human) return false;
    *m = cur->mac; return true;
}
const Ring* ring_of(const Mac& m) { if (m == g_me) return &g_local; auto it = g_remote.find(m); return it == g_remote.end() ? nullptr : &it->second; }

// The players whose words this battle can wait for. Every other member only watches: its lateness is its own (it runs
// a trip behind), so it does not count for the input lead. Empty while there is no roster: everyone counts.
std::vector<Mac> g_players; bool g_players_known = false;
void players_from_roster() {
    if (g_players_known || !dissidia_tagteam_roster_ready()) return;
    g_players_known = true;
    uint8_t macs[16][6]; const int n = dissidia_tagteam_player_macs(macs, 16);
    for (int i = 0; i < n; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); g_players.push_back(m); }
}
bool is_player(const Mac& m) {
    if (g_players.empty() || std::find(g_players.begin(), g_players.end(), m) != g_players.end()) return true;
    for (int s = 0; s < MAX_STREAMS; s++) { Mac d; if (driver_at(s, g_F, &d) && d == m) return true; }
    return false;
}

// ---- rollback state (see the header comment) ----
bool g_rbt_cfg = false, g_rbt_cfg_base = false;               // rollback for tag battles: PSPRECOMP_TTROLLBACK=1 turns it on (PSPRECOMP_ROLLBACK=0 turns it off too)
uint32_t g_rb_max = 8, g_rb_delay = 0; // frames this copy may run ahead of the newest all-real frame; the input delay with rollback (0: the prediction hides the latency)
uint32_t g_rb_floor = 0;               // the first frame not every driver's word of which is real
uint32_t g_noguess_ring[64] = {};             // per frame (mod 64): the frame number, top bit = delivered with guesses forbidden
uint32_t g_noguess_F = 0xFFFFFFFFu;          // the newest frame delivered with guesses forbidden (a tag event in flight, HP-0 finish, intro line due)
// diagnostic PSPRECOMP_TTRB_SNAP (below, in the delivery): the ring of guest-RAM snapshots; a rollback from frame F drops those of frames >= F (re-simulated since)
constexpr int SNAP_RING = 32;
std::vector<uint8_t> g_snap[SNAP_RING]; uint32_t g_snap_f[SNAP_RING]; int g_snap_at = 0;
const bool g_snap_f_init = [] { for (uint32_t& f : g_snap_f) f = 0xFFFFFFFFu; return true; }();
// diagnostic PSPRECOMP_TTRB_TRACEW=<slot>:<hex off>[><hex off2>],...: those words after every pass (live and
// re-simulated), logged once the frame is final (every word up to it real: no rollback can redo it) as [TRACEW]
// f=<frame> <words>, so the two copies' lines diff to the first frame a word differs.
std::map<uint32_t, std::vector<uint32_t>> g_trw;
const std::vector<std::array<uint32_t, 5>>& trw_spec() {   // {slot, off, derefs, off2, off3}
    static const std::vector<std::array<uint32_t, 5>> v = [] { std::vector<std::array<uint32_t, 5>> r; const char* e = ENV_HOT("PSPRECOMP_TTRB_TRACEW"); if (!e) return r;
        std::string t(e); size_t p = 0; while (p < t.size()) { size_t q = t.find(',', p); if (q == std::string::npos) q = t.size(); const std::string it = t.substr(p, q - p); p = q + 1;
            unsigned sl = 0, off = 0; const bool xtra = !it.empty() && it[0] == 'x', sph = !it.empty() && it[0] == 's', abs = !it.empty() && it[0] == 'a';
            if (abs) { if (std::sscanf(it.c_str() + 1, "%x", &off) != 1) continue; sl = 0x400u; }   /* a<hex>: an absolute guest address */
            else if (std::sscanf(it.c_str() + ((xtra || sph) ? 1 : 0), "%u:%x", &sl, &off) != 2) continue;
            if (xtra) sl |= 0x100u; /* x<n>: the n-th tag extra */ if (sph) sl |= 0x200u; /* s<n>: the n-th EX Force sphere */
            unsigned o[2] = {}; uint32_t nd = 0; size_t g = it.find('>');   // up to two dereferences: <item>>off2>off3
            while (g != std::string::npos && nd < 2 && std::sscanf(it.c_str() + g + 1, "%x", &o[nd]) == 1) { nd++; g = it.find('>', g + 1); }
            r.push_back({sl, off, nd, o[0], o[1]}); }
        return r; }();
    return v;
}
void trw_note(uint32_t f) {   // the words now = the state after frame f
    const auto& sp = trw_spec(); if (sp.empty()) return;
    const uint32_t bs = rd(BATTLE_PTR); std::vector<uint32_t> v;
    uint32_t xa[4] = {}, xf[4] = {}; const int nx = dissidia_tagteam_extra_actors(xa, xf, 4);
    for (const auto& e : sp) { uint32_t a = (e[0] & 0x400u) ? 0u : (e[0] & 0x200u) ? dissidia_tagteam_exsphere(static_cast<int>(e[0] & 0xFFu)) : (e[0] & 0x100u) ? ((e[0] & 0xFFu) < static_cast<uint32_t>(nx) ? xa[e[0] & 0xFFu] : 0u) : ok(bs, 0x100) ? rd(bs + 56u + 4u * (e[0] & 1u)) : 0;
        if ((e[0] & 0x400u) || ok(a)) a += e[1]; if (e[2] >= 1 && ok(a)) a = rd(a) + e[3]; if (e[2] >= 2 && ok(a)) a = rd(a) + e[4]; v.push_back(ok(a) ? rd(a) : 0xDEADDEADu); }
    g_trw[f] = std::move(v);
}
void trw_flush(uint32_t below) {   // frames < below are final
    for (auto it = g_trw.begin(); it != g_trw.end() && it->first < below;) {
        std::string l; char b[16]; for (uint32_t w : it->second) { std::snprintf(b, sizeof b, " %08X", w); l += b; }
        std::fprintf(stderr, "[TRACEW] f=%u%s\n", it->first, l.c_str()); it = g_trw.erase(it);
    }
}
void snap_drop_from(uint32_t f) { for (int i = 0; i < SNAP_RING; i++) if (g_snap_f[i] != 0xFFFFFFFFu && g_snap_f[i] >= f) g_snap_f[i] = 0xFFFFFFFFu; }
uint32_t g_mp_pend = 0xFFFFFFFFu;          // test (MISPREDICT): the oldest deliberately mispredicted frame whose rollback is not due yet
// A test aid's "<frame>[:<n>]", or "summon+<frames>[:<n>]": that long after TEST_SUMMON's request was taken (-1 until then).
struct TestFrame { bool rel = false; long f = -1, n = 0;
    long at() const { if (!rel) return f; const uint32_t t = dissidia_comm_test_summon_taken(); return t ? static_cast<long>(t) + f : -1; } };
TestFrame test_frame(const char* name) {
    TestFrame t; const char* e = std::getenv(name); if (!e) return t;
    t.rel = !std::strncmp(e, "summon+", 7); std::sscanf(e + (t.rel ? 7 : 0), "%ld:%ld", &t.f, &t.n); return t; }
uint32_t mp_depth() { static const uint32_t d = ENV_HOT("PSPRECOMP_TTRB_MISPREDICT_DEPTH") ? static_cast<uint32_t>(std::max(1, std::atoi(ENV_HOT("PSPRECOMP_TTRB_MISPREDICT_DEPTH")))) : 1u; return d; }
bool g_hp0_start = false;             // a slot fighter was at HP 0 when the frame running now was delivered (dissidia_ttrb_ko_this_frame)
bool g_frame_wrong = false;           // the live frame was played with a MISPREDICT test guess (a known wrong word; the re-simulation has the real one)
bool g_frame_guessed = false;         // the frame being simulated (live or re-simulated) has a guessed word (test aids: dissidia_ttrb_frame_guessed)
uint32_t g_rb_from = 0xFFFFFFFFu;      // a late real word differed from the prediction: re-simulate from this frame
// a deferred tag-in that came due in a pass with guessed words (a re-simulation runs the frames after the late word on
// the guesses it still has) was held there (tagteam.cpp TAGIN_HOLD): this frame is re-simulated, with the tag-in, once
// every word up to it is real (hold_promote), so no later rollback crosses the rebuild.
uint32_t g_tagin_hold = 0xFFFFFFFFu;
void rb_floor_update();
void hold_promote() { if (g_tagin_hold == 0xFFFFFFFFu) return; rb_floor_update(); if (g_rb_floor > g_tagin_hold) { g_rb_from = std::min(g_rb_from, g_tagin_hold); std::fprintf(stderr, "[TTLOCK] held tag-in of frame %u: every word up to it is real now, re-simulating from it\n", g_tagin_hold); g_tagin_hold = 0xFFFFFFFFu; } }
uint32_t g_hash_next = 0;              // next confirmed frame whose state values go to the desync check
bool g_rs_busy = false;                // a resync is running on this (non-host) copy (rollback.cpp)
uint32_t g_rs_frame = 0xFFFFFFFFu;     // a resync from the state after this frame is due
uint32_t g_rs_ignore = 0;              // desync reports about frames below this belong to a state a resync already replaced
int64_t g_rs_last_ms = -100000;
int64_t g_mm_host_ms = -100000;   // the last check that differed with the host (rollback.cpp's by-design learning waits until the copies agree again)
bool g_standdown = false;              // the battle is decided and confirmed: the rollback engine lets go
// Time sync and automatic input delay of a rollback tag battle. Each window packet carries the sender's frame and, for
// its receiver, how late the receiver's frames arrive at the sender (smoothed, x 256, for time sync) and the sustained
// lateness (smaller of the last two per-second maxima, for input delay). Per other player:
struct TsPeer {
    uint32_t their_frame = 0; bool have_local = false, have_remote = false;
    double local = 0, remote = 0;      // how late its frames arrive here / mine arrive there (frames, smoothed)
    int late_cur = -1000, late_prev = -1000; int64_t late_sec_ms = 0;   // its frames' lateness here: this second's and the last second's maximum
    int peer_late = -1;                // the sustained lateness of mine there (-1: not reported yet)
    int64_t heard_ms = 0;
    uint32_t want = 0; bool has_want = false;   // the first of this copy's words it lacks (from its rollback floor or its frame on)
};
std::map<Mac, TsPeer> g_ts;
int64_t g_battle_ms0 = 0;   // when this copy's lock-step of the battle began (reset)
// The sampling limit that keeps every word in our packets until every member has it: the lowest member want + WINDOW_MAX (see WINDOW_MAX). A member not heard
// yet lacks everything (want 0) for the first 30 s of the battle (the start barrier's limit); one silent for 5 s (paused / leaving) or that forfeited does not count.
uint32_t want_cap() {
    static const bool old = ENV_HOT("PSPRECOMP_TTLOCK_WANT_OLD") != nullptr;
    if (old) return 0xFFFFFFFFu;
    uint8_t macs[16][6]; const int n = psp_adhoc_group_macs(macs, nullptr, 16);
    const int64_t t = now_ms(); const bool early = t - g_battle_ms0 < 30000;
    uint32_t c = 0xFFFFFFFFu;
    for (int i = 0; i < n && i < 16; i++) {
        Mac m; std::memcpy(m.data(), macs[i], 6);
        if (g_forfeit_at.count(m)) continue;
        auto it = g_ts.find(m);
        if (it != g_ts.end() && it->second.has_want) { if (t - it->second.heard_ms < 5000) c = std::min(c, it->second.want + static_cast<uint32_t>(window_max())); }
        else if (early) c = std::min(c, static_cast<uint32_t>(window_max()));
    }
    return c;
}
bool g_ts_slipping = false; double g_ts_slipped_ms = 0;
uint32_t g_ev_delay = 0, g_ev_delay_F = 0;   // the input delay a tag event window raised (rbt_event_delay_step)
uint32_t g_rbt_delay = 0, g_rbt_delay_next = 0; int64_t g_rbt_delay_lower_ms = 0; bool g_rbt_proper = false; uint32_t g_rbt_delay_told = 0;
uint64_t g_rbt_rollbacks = 0, g_rbt_frames = 0, g_rbt_predicted = 0, g_rbt_decided_waits = 0, g_rbt_rebuild_holds = 0;
std::map<uint32_t, std::map<Mac, Word>> g_pred;                 // frame -> player -> the word predicted for it
std::map<uint32_t, std::array<Word, MAX_STREAMS>> g_used;       // frame -> the word every stream's pad got
std::map<uint32_t, uint32_t> g_used_out;                        // frame -> bit s: stream s's player was out when that frame was played (dissidia_tagteam_stream_out)
bool g_pads_changed = false;
uint32_t g_F_real = 0; float g_age_real = 0.f;
std::deque<std::pair<Mac, std::vector<uint8_t>>> g_rs_in;           // resync messages from the other players (payload after the 'R' 'B' 1 header)
// each copy took the tag rollback switch from its own settings, so a room with "All modes" on one machine and "1-on-1"
// on the others ran rollback on one copy and lock-step on the rest (0 rollbacks: it waited for every word anyway) and
// split at the first tag switch.
bool agree_old() { static const bool o = ENV_HOT("PSPRECOMP_TTRB_AGREE_OLD") != nullptr; return o; }
bool rb_can_local() { const char* e = std::getenv("PSPRECOMP_ROLLBACK"); return !(e && e[0] == '0'); }
std::map<Mac, std::pair<int, int>> g_peer_rb;   // build id trailer: (can, wants); a member without one runs an older build
std::set<Mac> g_peer_old;   // members whose build id came without the trailer (an older build: it cannot roll back)
int g_agree = -1; uint32_t g_agree_gen = ~0u; bool g_agree_told = false; uint32_t g_tm_hgen = ~0u;   // g_tm_hgen: the host's battle number of the choice taken last (a member)   // the battle's netcode as the host decided (-1: not yet); g_agree_gen: for which battle
std::chrono::steady_clock::time_point g_agree_t0; bool g_agree_t0_set = false;
bool host_wants_rb() { static const bool ffa_rb = ENV_HOT("PSPRECOMP_TAGTEAM_FFA_ROLLBACK") != nullptr; return g_rbt_cfg_base && (ffa_rb || !dissidia_tagteam_ffa_battle()); }
void agree_apply() {
    if (agree_old() || g_agree < 0 || g_agree_gen != dissidia_tagteam_battle_gen()) return;
    g_rbt_cfg = g_agree != 0;
    if (!g_agree_told) { g_agree_told = true;
        std::fprintf(stderr, "[TTLOCK] netcode for this battle (the host's choice): %s (this copy's own setting: %s)\n", g_agree ? "rollback" : "lock step", host_wants_rb() ? "rollback" : "lock step");
        if (g_agree && !host_wants_rb()) psp_net_notice("ttrb_agree", 6, "This battle uses rollback netcode (the host's setting)");
        else if (!g_agree && host_wants_rb()) psp_net_notice("ttrb_agree", 6, "This battle uses lock-step netcode: a player has rollback off for this mode");
    }
}
bool rb_battle() { return g_rbt_cfg && g_running && dissidia_tagteam_comms_battle(); }
bool frame_real(uint32_t f) {   // every driver's word for f is a real one
    for (int s = 0; s < MAX_STREAMS; s++) { Mac m; if (!driver_at(s, f, &m)) continue; const Ring* r = ring_of(m); if (!r || !r->has(f)) return false; }
    return true;
}
Word pred_word(const Mac& m, uint32_t f) {   // that player's newest real word before f, repeated
    const Ring* r = ring_of(m);
    for (uint32_t k = 1; r && k < 64 && k <= f; k++) if (r->has(f - k)) return r->w[(f - k) % RING];
    return 0;
}
void rb_floor_update() { while (g_rb_floor < g_F && frame_real(g_rb_floor)) g_rb_floor++; }
// Can every missing driver of frame f be predicted (it has sent something before)?
bool predictable(uint32_t f) {
    for (int s = 0; s < MAX_STREAMS; s++) { Mac m; if (!driver_at(s, f, &m)) continue; const Ring* r = ring_of(m); if (!r) return false; if (r->has(f)) continue; if (r->newest == 0) return false; }
    return true;
}
// A late word that, normalised as the delivery does, gives every stream it drives the word that frame already used
// starts no rollback (e.g. a player who is out drives nothing). Re-simulations are not memory-exact, so needless ones
// move this copy's memory off the others'. PSPRECOMP_TTRB_UNUSED_OLD=1: any wrong guess rolls back.
uint64_t g_rb_unused = 0;
void set_used_out(uint32_t f, int s, bool out) { uint32_t& o = g_used_out[f]; o = (o & ~(1u << s)) | (out ? 1u << s : 0u); }
bool word_unused(const Mac& m, uint32_t f, Word w) {
    static const bool old = ENV_HOT("PSPRECOMP_TTRB_UNUSED_OLD") != nullptr;
    if (old) return false;
    auto u = g_used.find(f); if (u == g_used.end()) return false;   // (not delivered yet: nothing to roll back anyway)
    for (int s = 0; s < MAX_STREAMS; s++) {
        Mac d; if (!g_streams[s].pad || !driver_at(s, f, &d) || d != m) continue;
        static const bool now_old = ENV_HOT("PSPRECOMP_TTRB_OUTNOW_OLD") != nullptr;
        const bool out_now = dissidia_tagteam_stream_out(s); const auto o = g_used_out.find(f); const bool out_then = o != g_used_out.end() && ((o->second >> s) & 1u);
        if (w && out_now && !out_then && w != u->second[s] && !u->second[s]) std::fprintf(stderr, "[TTRB] late word of %s for frame %u (%04X) is from before he went out: %s\n", mac_str(m).c_str(), f, w, now_old ? "dropped (OUTNOW_OLD)" : "rolled back");
        const Word e = (w && (now_old ? out_now : out_then)) ? 0 : w;
        if (e != u->second[s]) return false;
    }
    if (g_rb_unused++ < 10) std::fprintf(stderr, "[TTRB] late word of %s for frame %u differs from the guess but changes no stream the game reads: no rollback (%llu so far)\n", mac_str(m).c_str(), f, (unsigned long long)g_rb_unused);
    return true;
}

Word stream_word(int s, uint32_t f, bool* predicted) {
    Mac m; if (!driver_at(s, f, &m)) return 0;
    const Ring* r = ring_of(m);
    if (r && r->has(f)) return r->w[f % RING];
    Word w = pred_word(m, f);
    // test (PSPRECOMP_TTRB_TEST_GUESS=<frame>:<count>): the first <count> frames guessed from <frame> on get a wrong guess (triangle flipped), so their late words make
    // rollbacks at any timing
    static long g0 = -1; static const TestFrame tg = test_frame("PSPRECOMP_TTRB_TEST_GUESS"); const long gn = tg.n;
    if (const long gf = tg.at(); gn && gf >= 0 && static_cast<long>(f) >= gf) { if (g0 < 0) g0 = f; if (static_cast<long>(f) >= g0 && static_cast<long>(f) < g0 + gn) w ^= 0x4000u; }
    g_pred[f][m] = w; if (predicted) *predicted = true; return w;
}

// guest calls on a scratch area below the caller's stack
uint32_t guest_call(recomp_context* ctx, FuncPtr f, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0) {
    const recomp_context saved = *ctx;
    ctx->r[4] = static_cast<int32_t>(a0); ctx->r[5] = static_cast<int32_t>(a1); ctx->r[6] = static_cast<int32_t>(a2);
    ctx->r[29] = static_cast<int32_t>(saved.r[29] - 256);
    f(g_ram, ctx);
    const uint32_t v = static_cast<uint32_t>(ctx->r[2]);
    *ctx = saved;
    return v;
}

void reset(uint32_t obj) {
    dissidia_netplay_ls_reset();
    // Online Free-for-all with rollback can split the copies (at hit / KO frames), so FFA runs plain lock-step unless
    // the Rollback netcode setting is on or PSPRECOMP_TAGTEAM_FFA_ROLLBACK=1.
    { static const bool ffa_rb = ENV_HOT("PSPRECOMP_TAGTEAM_FFA_ROLLBACK") != nullptr; g_rbt_cfg = g_rbt_cfg_base && (ffa_rb || !dissidia_tagteam_ffa_battle()); }
    agree_apply();   // (the host's choice, when it came during the VS page)
    g_running = true; g_obj = obj; g_F = rd(obj + OFF_FRAME); g_seq = g_F; g_waits = 0; g_shortwaits = 0; g_delivered = 0; g_wait_since = 0; g_wait_logged = false; g_decided_logged = false;
    g_local = Ring{}; g_remote.clear(); for (LowHp& l : g_lowhp) l.done = false;
    g_rb_floor = g_F; g_rb_from = 0xFFFFFFFFu; g_tagin_hold = 0xFFFFFFFFu; g_mp_pend = 0xFFFFFFFFu; g_hash_next = 0; g_rs_frame = 0xFFFFFFFFu; g_rs_busy = false; g_rs_ignore = 0; g_standdown = false; g_pred.clear(); g_used.clear(); g_used_out.clear(); g_rs_in.clear(); g_pads_changed = false;
    { PspNetMismatch ev; while (psp_netplay_take_mismatch(&ev)) {} }
    g_ts.clear(); g_battle_ms0 = now_ms(); g_ts_slipping = false; g_ts_slipped_ms = 0; g_rbt_delay = g_rb_delay; g_ev_delay = 0; g_ev_delay_F = 0; g_rbt_delay_next = 0; g_rbt_delay_lower_ms = 0; g_rbt_proper = false; g_rbt_delay_told = 0;
    g_pm_state = 0; g_pm_sel = 0; g_pm_prev = g_pm_mask = 0; g_pm_stick_prev = 0; g_my_forfeit = 0; g_forfeit_at.clear(); g_forfeit_done.clear(); g_sj.clear(); g_sj_seq = 0; g_sched_forfeit.clear();
    for (int k = 0; k < 2; k++) { g_streams[k].s.clear(); g_streams[k].last = 0; }   // the extras' pads (2+) are registered by tagteam.cpp when they are made
    for (int k = 2; k < MAX_STREAMS; k++) if (g_streams[k].gen != dissidia_tagteam_battle_gen()) { g_streams[k].s.clear(); g_streams[k].pad = g_streams[k].ctrl = 0; g_streams[k].last = 0; }
    psp_adhoc_local_mac(g_me.data());
    uint8_t src[6], buf[128]; while (psp_adhoc_side_recv(CH_INPUT, src, buf, sizeof buf) >= 0) {}   // the last battle's leftovers
    { uint8_t rbuf[0x1000]; while (psp_adhoc_side_recv(CH_RB, src, rbuf, sizeof rbuf) >= 0) {} }
    { uint8_t rb[1024]; while (psp_adhoc_side_recv(CH_ROSTER, src, rb, sizeof rb) >= 0) {} }   // (the host sends its roster again until each member answers)
    if (g_tm_sent) { const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_tm_t0).count();
        std::fprintf(stderr, "[TTLOCK] host: the netcode choice went out %u times in %.1f s (%.1f a second)\n", g_tm_sent, secs, secs > 0 ? g_tm_sent / secs : 0.0); g_tm_sent = 0; }
    g_roster_acked.clear(); g_gear_acked.clear(); g_gear_calls = 0; g_roster_calls = 0; g_roster_wait_logged = false;
    g_players.clear(); g_players_known = false; players_from_roster();
    g_start = psp_netplay_pick_delay(reinterpret_cast<const uint8_t (*)[6]>(g_players.data()), static_cast<int>(g_players.size()));   // Network Delay "Auto": this battle's first delay from the ping now
    g_floor = psp_netplay_delay_setting() == PSP_NETPLAY_AUTO_DELAY ? PSP_NETPLAY_MIN_DELAY : g_start;   // the lead never goes below it
    g_shrinks = 0; g_kept = 0; g_grows = 0; g_slips = 0; g_grow_ms = -1000000; g_secs.clear(); g_shrunk_ms = -1000000; g_shrink_ok_ms = 0; g_shrink_cur = g_shrink_s; slack_reset(); g_pace5 = Pace{}; g_pace = Pace{};
    // The slot fighters' first drivers come from the game's own session: on a fighter's machine (+64 = 0) it is player
    // +68 and the peer is the other one; on a spectator's (+64 = 1) peer i is player i. Player k plays slot k (docs:
    // players and slots).
    const uint32_t mode = rd(obj + OFF_MODE), me = rd(obj + OFF_LOCAL_IDX), n = rd(obj + OFF_PEER_COUNT);
    const uint32_t slots = rd(PAD_SLOTS_PTR);
    for (int k = 0; k < 2; k++) g_streams[k].pad = ok(slots, 0x200) ? slots + 96u * static_cast<uint32_t>(k) : 0;
    if (mode == 0 && me < 2) g_streams[me].s.push_back({0, true, g_me});
    for (uint32_t i = 0; i < n && i < 8; i++) {
        Mac m; std::memcpy(m.data(), g_ram + psp_off((obj + OFF_PEERS + 84u * i)), 6);
        const uint32_t p = mode == 0 ? (i < me ? i : i + 1) : i;
        if (p < 2) g_streams[p].s.push_back({0, true, m});
    }
    // The host's roster decides who drives each slot from frame 0 (the owner of the side's stage row), not retail's
    // session order. The same on every machine; logged when the two disagree.
    if (ENV_HOT("PSPRECOMP_TTLOCK_TEST_SWAPDRV")) { std::swap(g_streams[0].s, g_streams[1].s); std::fprintf(stderr, "[TTDRV] test: the session's slot drivers swapped\n"); }   // test aid: a session order that is not the roster's
    { static const bool old = ENV_HOT("PSPRECOMP_TTLOCK_ROSTERDRV_OLD") != nullptr;
      Mac ro[2]; bool rok[2];
      for (int k = 0; k < 2; k++) rok[k] = dissidia_tagteam_slot_driver_mac(k, ro[k].data());
      std::fprintf(stderr, "[TTDRV] battle %u: roster's stage-row owners %s %s\n", dissidia_tagteam_battle_gen(), rok[0] ? mac_str(ro[0]).c_str() : "-", rok[1] ? mac_str(ro[1]).c_str() : "-");
      for (int k = 0; k < 2 && !old; k++) {
          if (!rok[k]) continue;
          const Mac rm = ro[k];
          const bool had = !g_streams[k].s.empty();
          if (had && g_streams[k].s[0].mac == rm) continue;
          std::fprintf(stderr, "[TTDRV] battle %u: slot %d is driven by %s (the owner of its stage row in the roster), not %s (retail's session order)\n",
                       dissidia_tagteam_battle_gen(), k, mac_str(rm).c_str(), had ? mac_str(g_streams[k].s[0].mac).c_str() : "-");
          g_streams[k].s.clear(); g_streams[k].s.push_back({0, true, rm});
      } }
    std::fprintf(stderr, "[TTDRV] battle %u: slot drivers %s %s\n", dissidia_tagteam_battle_gen(), g_streams[0].s.empty() ? "-" : mac_str(g_streams[0].s[0].mac).c_str(), g_streams[1].s.empty() ? "-" : mac_str(g_streams[1].s[0].mac).c_str());
    std::fprintf(stderr, "[TTLOCK] battle %u: own lock-step from frame %u (game object %08X: %s, local player %u, %u peer(s)); slot 0 %s, slot 1 %s; input delay %d\n",
                 dissidia_tagteam_battle_gen(), g_F, obj, mode == 0 ? "fighter" : "spectator", me, n,
                 g_streams[0].s.empty() ? "-" : mac_str(g_streams[0].s[0].mac).c_str(), g_streams[1].s.empty() ? "-" : mac_str(g_streams[1].s[0].mac).c_str(), g_start);
    for (int k = 0; k < 2; k++) if (g_streams[k].pad && rd(g_streams[k].pad + 80u) != 1u) {
        std::fprintf(stderr, "[TTLOCK] pad slot %d was not in lock-step mode (+80 = %u): set\n", k, rd(g_streams[k].pad + 80u));
        wr(g_streams[k].pad + 80u, 1u);
    }
}

void ts_late_note(TsPeer& p, int late) {
    const int64_t t = now_ms();
    if (p.late_sec_ms == 0) p.late_sec_ms = t;
    while (t - p.late_sec_ms >= 1000) { p.late_prev = p.late_cur; p.late_cur = -1000; p.late_sec_ms += 1000; if (t - p.late_sec_ms > 3000) p.late_sec_ms = t; }
    p.late_cur = std::max(p.late_cur, late);
}
int ts_late_here(const TsPeer& p) { return std::min(p.late_cur, p.late_prev); }

// Why frames are held: every 5 s of a battle a [TTWAIT] line gives, per reason, the frames held a
// whole game frame ("held"), the frames a short wait saved ("short") and the ms waited in the short-wait loop.
enum { WR_OWN, WR_ROSTER, WR_PENDING, WR_LOCKSTEP, WR_OUTSIDE, WR_EVENT, WR_INTRO, WR_STRICT, WR_BARRIER, WR_DEPTH, WR_UNHEARD, WR_OTHER, WR_SLIP, WR_N };
const char* const g_ww_name[WR_N] = {"own-input", "roster", "pending", "lockstep", "outside", "tag-event", "intro-lead", "strict", "barrier", "depth", "unheard", "other", "slip"};
uint64_t g_ww_held[WR_N] = {}, g_ww_short[WR_N] = {}; double g_ww_ms[WR_N] = {}; int64_t g_ww_t = 0;
std::map<std::string, std::pair<int, double>> g_ww_event;   // the tag-event waits by condition (rb_unsettled_impl's name): count, ms
void tt_wait_report() {
    const int64_t t = now_ms();
    if (g_ww_t == 0) { g_ww_t = t; return; }
    if (t - g_ww_t < 5000) return;
    g_ww_t = t;
    std::string o; uint64_t any = 0;
    for (int i = 0; i < WR_N; i++) { if (!g_ww_held[i] && !g_ww_short[i]) continue; any++; char b[96]; std::snprintf(b, sizeof b, " %s %llu/%llu/%.0fms", g_ww_name[i], (unsigned long long)g_ww_held[i], (unsigned long long)g_ww_short[i], g_ww_ms[i]); o += b; }
    if (!g_ww_event.empty()) { o += " | tag-event by cause:"; for (const auto& [w, c] : g_ww_event) { char b[96]; std::snprintf(b, sizeof b, " %s %d/%.0fms", w.empty() ? "?" : w.c_str(), c.first, c.second); o += b; } g_ww_event.clear(); }
    std::fprintf(stderr, "[TTWAIT] frame %u (held/short/ms, 5 s):%s\n", g_F, any ? o.c_str() : " none");
    std::memset(g_ww_held, 0, sizeof g_ww_held); std::memset(g_ww_short, 0, sizeof g_ww_short); for (double& d : g_ww_ms) d = 0;
}

// The latest player's lateness (frames) and who: what he reports, and at least the one-way trip by the ping. A copy stopped at the guess limit gets no further than that many frames before our
// word is there, so he never reports more, and the input delay stayed at 0 to 2 at a ping of 700 ms. PSPRECOMP_TTRB_DELAY_PING_OLD=1 = the reports only.
int worst_late(Mac* who = nullptr) {
    static const bool old = ENV_HOT("PSPRECOMP_TTRB_DELAY_PING_OLD") != nullptr;
    const int64_t t = now_ms(); int worst = -1;
    for (auto& [m, p] : g_ts) {
        if (t - p.heard_ms >= 3000) continue;
        int late = p.peer_late;
        if (!old && late >= 0) { const int ping = psp_adhoc_ping_stats(reinterpret_cast<const uint8_t (*)[6]>(m.data()), 1, nullptr, nullptr); if (ping > 0) late = std::max(late, (ping * 30 + 1999) / 2000); }
        if (late > worst) { worst = late; if (who) *who = m; }
    }
    return worst;
}

// The input delay of a rollback tag battle (as comm_battle.cpp rb_auto_delay): none while every other player gets this
// copy's words in time to guess at most g_rb_max - 2 frames ahead, else what the latest needs, at most 8. Up at once,
// down by one after 3 s of lower need. PSPRECOMP_ROLLBACK_DELAY_AUTO=0 / PSPRECOMP_TTRB_DELAY_AUTO=0: fixed
// PSPRECOMP_ROLLBACK_DELAY (0).
void rbt_delay_step() {
    static const bool off = (ENV_HOT("PSPRECOMP_ROLLBACK_DELAY_AUTO") && ENV_HOT("PSPRECOMP_ROLLBACK_DELAY_AUTO")[0] == '0') || (ENV_HOT("PSPRECOMP_TTRB_DELAY_AUTO") && ENV_HOT("PSPRECOMP_TTRB_DELAY_AUTO")[0] == '0');
    const int64_t t = now_ms();
    Mac wm{}; const int worst = worst_late(&wm);
    const uint32_t need = off || worst < 0 ? g_rb_delay : static_cast<uint32_t>(std::clamp(worst - (static_cast<int>(g_rb_max) - 2), static_cast<int>(g_rb_delay), 8));
    auto tell = [&]() {
        const std::string who = psp_adhoc_peer_nick(wm.data());
        if (g_rbt_delay > g_rbt_delay_told) psp_net_notice("rb_delay", 10, "Slow connection to %s (ping %d ms): input delay is now %u frame%s", who.empty() ? "a player" : who.c_str(),
                                                           psp_adhoc_ping_stats(reinterpret_cast<const uint8_t (*)[6]>(wm.data()), 1, nullptr, nullptr), g_rbt_delay, g_rbt_delay == 1 ? "" : "s");
        else if (g_rbt_delay == 0 && g_rbt_delay_told > 0) psp_net_notice("rb_delay", 0, "Connections are steady again: no input delay");
        if (g_rbt_delay > g_rbt_delay_told || g_rbt_delay == 0) g_rbt_delay_told = g_rbt_delay;
    };
    if (!g_rbt_proper) {   // the rollback engine just got ready: the first choice
        g_rbt_proper = true; g_rbt_delay = need; g_rbt_delay_next = g_F + 30;
        std::fprintf(stderr, "[TTLOCK] frame %u: rollback ready, input delay %u (the latest player gets this copy's words %d frames late)\n", g_F, need, worst);
        if (need > 0) { ge_draw_net_icon(1, 300, true); tell(); }
    } else if (g_F >= g_rbt_delay_next) {
        g_rbt_delay_next = g_F + 30;
        if (need > g_rbt_delay) { std::fprintf(stderr, "[TTLOCK] frame %u: input delay %u -> %u (this copy's words arrive %d frames late at %s)\n", g_F, g_rbt_delay, need, worst, mac_str(wm).c_str()); g_rbt_delay = need; g_rbt_delay_lower_ms = 0; ge_draw_net_icon(1, 300, true); tell(); }
        else if (need < g_rbt_delay) {
            if (g_rbt_delay_lower_ms == 0) g_rbt_delay_lower_ms = t;
            else if (t - g_rbt_delay_lower_ms >= 3000) { std::fprintf(stderr, "[TTLOCK] frame %u: input delay %u -> %u\n", g_F, g_rbt_delay, g_rbt_delay - 1); g_rbt_delay--; g_rbt_delay_lower_ms = need < g_rbt_delay ? t : 0; tell(); }
        } else g_rbt_delay_lower_ms = 0;
    }
    if (g_rbt_delay > 0) { ge_draw_net_icon(1, 300); if (worst >= 0) { const std::string n = psp_adhoc_peer_nick(wm.data()), who = n.empty() ? mac_str(wm).substr(12) : n; ge_draw_net_icon_blame(1, who.c_str()); } else ge_draw_net_icon_blame(1, nullptr); }   // (the name under it: the player this copy's words reach latest)
}

// A tag event's frames (call-in loads, entrance, KO swap, HP-0 finish, intro timers) are not guessed
// (rb_unsettled_impl, tagteam.cpp): each waits for every player's word. So while such a window is open the input delay
// is raised at once to how late this copy's words reach the latest player, then drops by one every 2 frames.
// PSPRECOMP_TTRB_EVDELAY_OLD=1: off.
// An assist change is known beforehand, so there the delay rises before the window opens, one frame of it every 2 frames:
// the words of the window's first frame are then already with everyone, and nobody waits (it was a stop of 100 ms and more
// at 120 ms ping). PSPRECOMP_TTRB_EVDELAY_AHEAD=0: only once the window is open.
void rbt_event_delay_step() {
    static const bool old = ENV_HOT("PSPRECOMP_TTRB_EVDELAY_OLD") != nullptr;
    static const bool event_predict = ENV_HOT("PSPRECOMP_TTRB_EVENT_PREDICT") != nullptr;
    if (old || !g_rbt_proper) { g_ev_delay = 0; return; }
    const bool win = (!event_predict && dissidia_tagteam_rb_unsettled()) || dissidia_tagteam_rb_finish_near() || dissidia_tagteam_rb_intro_window();
    if (win) {
        const int worst = worst_late();
        const uint32_t want = static_cast<uint32_t>(std::clamp(worst, 0, 8));
        if (want > g_ev_delay) { static int nlog = 0; if (nlog++ < 40) std::fprintf(stderr, "[TTLOCK] frame %u: tag event window: input delay %u -> %u for it (this copy's words arrive %d frames late)\n", g_F, std::max(g_rbt_delay, g_ev_delay), std::max(g_rbt_delay, want), worst); g_ev_delay = want; }
        g_ev_delay_F = g_F;
        return;
    }
    static const bool ahead = !(ENV_HOT("PSPRECOMP_TTRB_EVDELAY_AHEAD") && ENV_HOT("PSPRECOMP_TTRB_EVDELAY_AHEAD")[0] == '0');
    if (ahead && !event_predict) {
        const uint32_t want = static_cast<uint32_t>(std::clamp(worst_late(), 0, 8));
        // (the last step has to be `want` frames old when the window opens: 2 frames for each step still missing, then `want` + 1)
        const uint32_t missing = want > g_ev_delay ? want - g_ev_delay : 0;
        if (want > 0 && dissidia_tagteam_rb_xas_soon(static_cast<int>(2 * missing + want + 1))) {
            if (missing && g_F >= g_ev_delay_F + 2) { g_ev_delay++; g_ev_delay_F = g_F; }
            return;
        }
    }
    if (g_ev_delay > 0 && g_F >= g_ev_delay_F + 2) { g_ev_delay--; g_ev_delay_F = g_F; }
}

// Time sync of a rollback tag battle (as comm_battle.cpp's): half the difference between how late a player's frames
// arrive here and how late ours arrive there is how far this copy runs ahead. Ahead of anyone by more than 0.75 frame:
// 3 ms later per frame (on the 30 Hz schedule, at 30 on the vertical sync grid) until within 0.25.
// PSPRECOMP_ROLLBACK_TIMESYNC=0 / PSPRECOMP_TTRB_TIMESYNC=0: off.
void rbt_time_sync() {
    static const bool off = (ENV_HOT("PSPRECOMP_ROLLBACK_TIMESYNC") && ENV_HOT("PSPRECOMP_ROLLBACK_TIMESYNC")[0] == '0') || (ENV_HOT("PSPRECOMP_TTRB_TIMESYNC") && ENV_HOT("PSPRECOMP_TTRB_TIMESYNC")[0] == '0');
    if (off) return;
    const int64_t t = now_ms();
    double adv = -1e9; Mac am{};
    for (auto& [m, p] : g_ts) if (p.have_local && p.have_remote && t - p.heard_ms < 2000) { const double a = (p.local - p.remote) / 2.0; if (a > adv) { adv = a; am = m; } }
    if (adv < -1e8) return;
    static int nlog = 0;
    static const int lead_log = ENV_HOT("PSPRECOMP_TEST_TS_LOG") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_TS_LOG")) : 0;   // test aid: the lead every N frames
    if (lead_log > 0 && g_F % static_cast<uint32_t>(lead_log) == 0) std::fprintf(stderr, "[TTLOCK] frame %u: time sync: lead %.2f frames\n", g_F, adv);
    if (!g_ts_slipping && adv > 0.75) { g_ts_slipping = true; if (nlog++ < 40) std::fprintf(stderr, "[TTLOCK] frame %u: time sync: this copy runs %.2f frames ahead of %s: slowing down\n", g_F, adv, mac_str(am).c_str()); }
    else if (g_ts_slipping && adv < 0.25) { g_ts_slipping = false; if (nlog++ < 40) std::fprintf(stderr, "[TTLOCK] frame %u: time sync: even (%.2f frames ahead; %.0f ms slipped so far)\n", g_F, adv, g_ts_slipped_ms); }
    if (!g_ts_slipping) return;
    { const std::string n = psp_adhoc_peer_nick(am.data()); dissidia_netspeed_held(n.empty() ? mac_str(am).substr(12) : n); }   // (slowed down for that player: the SLOW icon's name, as a held pass)
    const double ms = 3.0;
    g_ts_slipped_ms += ms;
    dissidia_l30_slip_ms(ms);
}

// Nobody waits for the copy of a player who is out of the match, so its hitches added up: it watched the fight seconds late (60 to 160 frames in four tag battles), was past the host's
// 96 undo records (every repair refused), and the time sync above slowed the fight for everyone meanwhile. A copy more than 12 frames behind the newest frame heard of plays 11 to 17 ms
// sooner per frame until it is within 2. (A copy the others do wait for is never that far behind.) PSPRECOMP_TTLOCK_CATCHUP_OLD=1: off. Check mp_rb_out_catchup.
void catch_up() {
    static const bool old = ENV_HOT("PSPRECOMP_TTLOCK_CATCHUP_OLD") != nullptr;
    if (old) return;
    static bool on = false; static uint32_t gen = 0, from = 0; static int64_t t0 = 0; static int nlog = 0;
    if (gen != g_gen) { gen = g_gen; on = false; }
    const int64_t t = now_ms(); uint32_t newest = 0;
    for (auto& [m, p] : g_ts) if (p.have_local && t - p.heard_ms < 2000 && !g_forfeit_at.count(m)) newest = std::max(newest, p.their_frame);
    const int64_t behind = static_cast<int64_t>(newest) - static_cast<int64_t>(g_F);
    if (!on && behind > 12) { on = true; from = g_F; t0 = t; if (nlog++ < 40) std::fprintf(stderr, "[TTLOCK] frame %u: %lld frames behind the others: catching up\n", g_F, (long long)behind); }
    else if (on && behind <= 2) { on = false; if (nlog++ < 40) std::fprintf(stderr, "[TTLOCK] frame %u: caught up (%u frames in %lld ms)\n", g_F, g_F - from, (long long)(t - t0)); }
    if (on) dissidia_l30_slip_ms(behind > 60 ? -16.6 : -11.0);
}

void receive() {
    uint8_t src[6], buf[8 + 4 * WINDOW_MAX + 64]; int n;
    while ((n = psp_adhoc_side_recv(CH_INPUT, src, buf, sizeof buf)) >= 0) {
        if (n < 10 || buf[0] != 'T' || buf[1] != 'L' || (buf[2] != 1 && buf[2] != 2)) continue;
        const int cnt = buf[3], st = buf[2] == 2 ? 4 : 2; uint32_t first; std::memcpy(&first, buf + 4, 4);
        if (cnt <= 0 || cnt > WINDOW_MAX || n < 8 + st * cnt) continue;
        if (first > g_F + 256u) continue;   // not this battle (a far-ahead frame number: the previous battle's packets)
        Mac m; std::memcpy(m.data(), src, 6);
        const int fo = (n >= 8 + st * cnt + 3 && buf[8 + st * cnt] == 'S') ? 8 + st * cnt + 3 : 8 + st * cnt;   // forfeit word: after the 'S' trailer (or right after the words from a build without it)
        if (n >= fo + 4 + 10 && buf[fo + 4] == 'Y') {   // time sync / input delay tail (see TsPeer)
            TsPeer& p = g_ts[m]; uint32_t tf; int32_t rem; std::memcpy(&tf, buf + fo + 5, 4); std::memcpy(&rem, buf + fo + 9, 4);
            if (tf > p.their_frame || !p.have_local) {
                p.their_frame = tf;
                const double late = static_cast<double>(static_cast<int64_t>(g_F) - static_cast<int64_t>(tf));
                p.local = p.have_local ? p.local * 0.95 + late * 0.05 : late; p.have_local = true;
                ts_late_note(p, static_cast<int>(late));
            }
            p.remote = rem / 256.0; p.have_remote = true; p.peer_late = buf[fo + 13]; p.heard_ms = now_ms();
            if (n >= fo + 4 + 14) { uint32_t wa; std::memcpy(&wa, buf + fo + 14, 4); if (!p.has_want || wa > p.want) p.want = wa; p.has_want = true; }
        }
        if (n >= fo + 4) { uint32_t ff; std::memcpy(&ff, buf + fo, 4); if (ff && !g_forfeit_at.count(m)) { g_forfeit_at[m] = ff; std::fprintf(stderr, "[TTPAUSE] %s forfeits at lock-step frame %u (this machine is at %u)\n", mac_str(m).c_str(), ff, g_F); } }
        Ring& r = g_remote[m]; r.heard_us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        for (int i = 0; i < cnt; i++) {
            Word w = 0; std::memcpy(&w, buf + 8 + st * i, st);
            if (first + i + RING <= g_F) continue;
            const uint32_t f = first + i;
            if (g_rbt_cfg && !r.has(f)) {   // a word this copy had to guess: right or wrong
                auto pf = g_pred.find(f);
                if (pf != g_pred.end()) { auto pm = pf->second.find(m); if (pm != pf->second.end()) { if (pm->second != w && word_unused(m, f, w)) { pm->second = w; }
                    else if (pm->second != w) { g_rb_from = std::min(g_rb_from, f); static int nl = 0; if (nl++ < 40) std::fprintf(stderr, "[TTLOCK] late word of %s for frame %u: %04X, guessed %04X (this copy is at frame %u, floor %u)\n", mac_str(m).c_str(), f, w, pm->second, g_F, g_rb_floor); } pf->second.erase(pm); } }
            }
            r.put(f, w);
        }
        if (n >= 8 + st * cnt + 2 && buf[8 + st * cnt] == 'S') { auto& q = g_slack[m]; const int64_t t = now_ms(); q.push_back({t, buf[8 + st * cnt + 1], n >= 8 + st * cnt + 3 ? buf[8 + st * cnt + 2] : 0}); while (!q.empty() && q.front().ms < t - 1000ll * std::max(3, g_shrink_cur)) q.pop_front(); }   // how many of OUR words that player holds
    }
}

// Resync messages (rollback.cpp): 'R' 'B' 1 + payload. Only the host takes requests (kinds 0 / 2 / 4 / 6 / 10), only the others take its answers (1 / 3 / 5 / 11).
// PSPRECOMP_TTRB_OWNPAGES_DROP_OLD=1: kind 10 (pages only that player has written) is dropped, as before 27 Dec: each repair waited 3 s for it and left those pages wrong.
void rb_receive() {
    uint8_t src[6], buf[0x1000]; int n;
    const bool host = dissidia_tagteam_roster_host();
    static const bool own_drop = ENV_HOT("PSPRECOMP_TTRB_OWNPAGES_DROP_OLD") != nullptr;
    while ((n = psp_adhoc_side_recv(CH_RB, src, buf, sizeof buf)) >= 0) {
        if (n < 5 || buf[0] != 'R' || buf[1] != 'B' || buf[2] != 1) continue;
        const uint8_t kind = buf[3]; const bool request = kind == 0 || kind == 2 || kind == 4 || kind == 6 || (kind == 10 && !own_drop);
        if (request != host) continue;
        Mac m; std::memcpy(m.data(), src, 6);
        if (g_rs_in.size() > 1024) g_rs_in.pop_front();
        g_rs_in.emplace_back(m, std::vector<uint8_t>(buf + 3, buf + n));
    }
}

// The host's roster: the host sends it to every member that has not acknowledged it (every 6th call); a member takes
// the first one and answers every copy with 'TA' (the host may not have seen the last answer). A member delivers no
// lock-step frame before it has it.
Mac g_roster_from{}; bool g_roster_from_set = false;   // the MAC the host's roster ('TR') came from = the host
void roster_step() {
    uint8_t src[6], rb[2048]; int n;
    {   // a member's late 'TA' / 'TK' answers keep arriving during a battle (the host sends until each answers), so the
        // host's ack lists were full again when the NEXT battle's VS page began (they were only cleared at the
        // lock-step start): the host thought the member had the new roster, never sent it ("roster 1" at once), the
        // member waited 10 s with no line-up.
        static uint32_t gen = ~0u; if (gen != dissidia_tagteam_battle_gen() && !ENV_HOT("PSPRECOMP_TTNET_ROSTERGEN_OLD")) { gen = dissidia_tagteam_battle_gen(); g_roster_acked.clear(); g_gear_acked.clear(); g_gear_calls = 0; g_roster_calls = 0; g_roster_wait_logged = false; }
    }
    const bool host = dissidia_tagteam_roster_host();
    static uint32_t tv_calls = 0;
    // Test aid PSPRECOMP_TTNET_TEST_TV_DELAY=<s>: a member sends its build id only <s> seconds into the battle's setup (a copy that loads slowly: 10 copies on one
    // machine, a phone on mobile data).
    static const int tv_delay = ENV_HOT("PSPRECOMP_TTNET_TEST_TV_DELAY") ? std::atoi(ENV_HOT("PSPRECOMP_TTNET_TEST_TV_DELAY")) : 0;
    static uint32_t tv_gen = ~0u; static std::chrono::steady_clock::time_point tv_t0;
    if (tv_gen != dissidia_tagteam_battle_gen()) { tv_gen = dissidia_tagteam_battle_gen(); tv_t0 = std::chrono::steady_clock::now(); if (tv_delay && !host) std::fprintf(stderr, "[TTLOCK] test: TV_DELAY: this copy's build id goes out %d s into the battle setup\n", tv_delay); }
    const bool tv_held = tv_delay && !host && std::chrono::steady_clock::now() - tv_t0 < std::chrono::seconds(tv_delay);
    if (!tv_held && (tv_calls++ % 30) == 0) {   // every member tells every other member its build id ('TV' u16 netcode version u8 len commit; older builds ignore it)
        char c[40]; int pr = 0; dissidia_netbuild_local(c, sizeof c, &pr);
        uint8_t tv[4 + 32 + 3]; const size_t cl = std::min<size_t>(std::strlen(c), 32);
        tv[0] = 'T'; tv[1] = 'V'; tv[2] = static_cast<uint8_t>(pr & 0xFF); tv[3] = static_cast<uint8_t>(cl); std::memcpy(tv + 4, c, cl);
        tv[4 + cl] = 'R'; tv[5 + cl] = rb_can_local() ? 1 : 0; tv[6 + cl] = host_wants_rb() ? 1 : 0;   // (the netcode agreement: older builds read only up to the commit)
        uint8_t macs[16][6]; const int k = psp_adhoc_group_macs(macs, nullptr, 16);
        for (int i = 0; i < k && i < 16; i++) psp_adhoc_side_send(macs[i], CH_ROSTER, tv, static_cast<int>(4 + cl + 3));
    }
    while ((n = psp_adhoc_side_recv(CH_ROSTER, src, rb, sizeof rb)) >= 0) {
        if (n >= 4 && rb[0] == 'T' && rb[1] == 'V' && n >= 4 + rb[3]) {   // a member's build id: log it, say so on screen when it is not this build
            char c[40]; const size_t cl = std::min<size_t>(rb[3], sizeof c - 1); std::memcpy(c, rb + 4, cl); c[cl] = 0;
            dissidia_netbuild_note(src, rb[2], c);
            { Mac pm; std::memcpy(pm.data(), src, 6); if (n >= 4 + rb[3] + 3 && rb[4 + rb[3]] == 'R') { g_peer_rb[pm] = {rb[5 + rb[3]], rb[6 + rb[3]]}; g_peer_old.erase(pm); } else { g_peer_rb.erase(pm); g_peer_old.insert(pm); } }
            static std::map<Mac, std::string> told; Mac m; std::memcpy(m.data(), src, 6);
            const std::string t = dissidia_netbuild_text(src);
            if (told[m] != t) { told[m] = t; if (!t.empty()) { std::fprintf(stderr, "[BUILD] tag battle with %s: %s\n", mac_str(m).c_str(), t.c_str()); psp_net_notice("ttbuild", 20, "%s", t.c_str()); } }
            continue;
        }
        if (n >= 2 && rb[0] == 'T' && rb[1] == 'G') {   // the host's CPU gear snapshot (a chunk): once complete, answer 'TK' + hash to every copy
            uint32_t h = 0;
            if (!host && dissidia_tagteam_gear_rx(rb, n, &h)) { uint8_t k[6] = {'T', 'K'}; std::memcpy(k + 2, &h, 4); psp_adhoc_side_send(src, CH_ROSTER, k, 6); }
            continue; }
        if (n >= 6 && rb[0] == 'T' && rb[1] == 'K') {
            Mac m; std::memcpy(m.data(), src, 6);
            if (host && dissidia_tagteam_gear_ack_ok(rb, n) && std::find(g_gear_acked.begin(), g_gear_acked.end(), m) == g_gear_acked.end()) { g_gear_acked.push_back(m); std::fprintf(stderr, "[CPUGEAR] frame %u: %s has the host's gear snapshot\n", g_F, mac_str(m).c_str()); }
            continue; }
        if (n >= 2 && rb[0] == 'T' && rb[1] == 'A') { Mac m; std::memcpy(m.data(), src, 6); if (host && std::find(g_roster_acked.begin(), g_roster_acked.end(), m) == g_roster_acked.end()) { g_roster_acked.push_back(m); std::fprintf(stderr, "[TTLOCK] frame %u: %s has the roster\n", g_F, mac_str(m).c_str()); } continue; }
        if (n >= 3 && rb[0] == 'T' && rb[1] == 'M' && !host && !agree_old()) {   // the host's netcode for this battle
            // 'TM' said nothing about which battle it was for, so a member that reached the next battle while the host
            // still sent the last one's choice took that one, and the real choice then switched rollback / lock step in
            // the middle of the fight.
            static const bool tmgen_old = ENV_HOT("PSPRECOMP_TTLOCK_TMGEN_OLD") != nullptr;
            const uint32_t mg = dissidia_tagteam_battle_gen(); const int v = rb[2] ? 1 : 0;
            if (!tmgen_old && n >= 7) { uint32_t h; std::memcpy(&h, rb + 3, 4);
                // (this battle has its choice: a later one is for another battle. Not when that choice was the last battle's, taken after 3 s from a host still loading: his real one replaces it as long as no frame has been played)
                static uint32_t fb_mg = ~0u;
                if (g_agree_gen == mg && g_agree >= 0 && !(fb_mg == mg && h != g_tm_hgen && (!g_running || g_delivered == 0))) continue;
                static uint32_t ig_mg = ~0u; static std::chrono::steady_clock::time_point ig_t0;   // (a leftover stops the moment the host moves on; one that goes on 3 s is this battle's: a host that restarted counts from 1 again)
                if (h == g_tm_hgen) { if (ig_mg != mg) { ig_mg = mg; ig_t0 = std::chrono::steady_clock::now(); std::fprintf(stderr, "[TTLOCK] the host's netcode choice for its battle %u (the last one) ignored: waiting for this battle's\n", h); }
                    if (std::chrono::steady_clock::now() - ig_t0 < std::chrono::seconds(3)) continue;
                    fb_mg = mg; }
                else fb_mg = ~0u;
                g_tm_hgen = h; g_agree_gen = mg; g_agree = v; g_agree_told = false; agree_apply(); continue; }
            if (g_agree_gen != mg || g_agree != v) { g_agree_gen = mg; g_agree = v; g_agree_told = false; agree_apply(); }
            continue;
        }
        if (n >= 5 && rb[0] == 'T' && rb[1] == 'R' && !host) {
            std::memcpy(g_roster_from.data(), src, 6); g_roster_from_set = true;   // (who the host is: a member asks only it for a resync)
            if (dissidia_tagteam_roster_adopt(rb, n)) std::fprintf(stderr, "[TTLOCK] frame %u: the host's roster is here\n", g_F);
            if (dissidia_tagteam_roster_ready()) { const uint8_t a[2] = {'T', 'A'}; psp_adhoc_side_send(src, CH_ROSTER, a, 2); }
        }
    }
    if (host && !agree_old()) {   // the host: decide once every member's build id said whether it can roll back (6 s without one: lock step), then tell everyone
        const uint32_t gen = dissidia_tagteam_battle_gen();
        if (g_agree_gen != gen) { g_agree_gen = gen; g_agree = -1; g_agree_told = false; g_agree_t0 = std::chrono::steady_clock::now(); }
        uint8_t macs[16][6]; const int k = psp_adhoc_group_macs(macs, nullptr, 16);
        if (g_agree < 0) {
            // The frames wait for this choice anyway, so the host waits until every member has said whether it can roll
            // back: a member whose build id came without the flag is an older build (lock step at once); only a member
            // that sent nothing for 60 s counts as not able.
            static const bool wait_old = ENV_HOT("PSPRECOMP_TTRB_AGREE_WAIT_OLD") != nullptr;
            bool all = true, can = true, known = true;
            for (int i = 0; i < k && i < 16; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); auto it = g_peer_rb.find(m); if (it == g_peer_rb.end()) { all = false; if (!g_peer_old.count(m)) known = false; } else can = can && it->second.first; }
            const bool late = std::chrono::steady_clock::now() - g_agree_t0 > std::chrono::seconds(wait_old ? 6 : 60);
            if (all || late || (known && !wait_old)) { g_agree = (host_wants_rb() && can && all) ? 1 : 0;
                std::fprintf(stderr, "[TTLOCK] host: %s for this battle (host wants %d, every member can %d%s)\n", g_agree ? "rollback" : "lock step", host_wants_rb() ? 1 : 0, can && all ? 1 : 0,
                             all ? "" : known && !wait_old ? ", a member runs an older build" : wait_old ? ", a member sent no rollback flag in 6 s" : ", a member sent no rollback flag in 60 s");
                agree_apply(); }
        }
        // the choice went to every member on every call (~150 a second on the VS page), and a member reads its roster
        // channel only until its own roster is in: its side queue filled with 'TM' in ~28 s and the ready barrier's
        // messages were dropped.
        static const bool spam_old = ENV_HOT("PSPRECOMP_TTRB_AGREE_SPAM_OLD") != nullptr;
        static std::chrono::steady_clock::time_point tm_last{}; static uint32_t tm_gen = ~0u;
        const auto tnow = std::chrono::steady_clock::now();
        if (g_agree >= 0 && (spam_old || tm_gen != gen || tnow - tm_last >= std::chrono::milliseconds(100))) { if (tm_gen != gen) { g_tm_sent = 0; g_tm_t0 = tnow; } tm_gen = gen; tm_last = tnow; g_tm_sent++;
            static const bool tmgen_old = ENV_HOT("PSPRECOMP_TTLOCK_TMGEN_OLD") != nullptr;
            uint8_t tm[7] = {'T', 'M', static_cast<uint8_t>(g_agree)}; std::memcpy(tm + 3, &gen, 4); for (int i = 0; i < k && i < 16; i++) psp_adhoc_side_send(macs[i], CH_ROSTER, tm, tmgen_old ? 3 : 7); }
    }
    if (host && dissidia_tagteam_gear_pending()) {   // the CPU gear snapshot goes to every member first; the roster (with the mode) follows once all have it or the wait ran out
        uint8_t macs[16][6]; const int k = psp_adhoc_group_macs(macs, nullptr, 16);
        bool all = true; for (int i = 0; i < k && i < 16; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); if (std::find(g_gear_acked.begin(), g_gear_acked.end(), m) == g_gear_acked.end()) all = false; }
        if (all) dissidia_tagteam_gear_decide(true);
        else if (dissidia_tagteam_gear_timed_out()) dissidia_tagteam_gear_decide(false);
        else if ((g_gear_calls++ % 2) == 0) {
            const int cnt = dissidia_tagteam_gear_chunks(); uint8_t gb[512 + 16];
            for (int i = 0; i < k && i < 16; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); if (std::find(g_gear_acked.begin(), g_gear_acked.end(), m) != g_gear_acked.end()) continue;
                for (int c = 0; c < cnt; c++) { const int len = dissidia_tagteam_gear_chunk(c, gb, sizeof gb); if (len > 0) psp_adhoc_side_send(macs[i], CH_ROSTER, gb, len); } }
        }
    }
    if (!host || (g_roster_calls++ % 2) != 0) return;
    uint8_t out[5 + 56 * 16 + 32 + 2 + 8 * 16 + 1 + 132]; const int len = dissidia_tagteam_roster_pack(out, sizeof out);
    if (len <= 0) return;
    uint8_t macs[16][6]; const int k = psp_adhoc_group_macs(macs, nullptr, 16);
    for (int i = 0; i < k && i < 16; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); if (std::find(g_roster_acked.begin(), g_roster_acked.end(), m) == g_roster_acked.end()) psp_adhoc_side_send(macs[i], CH_ROSTER, out, len); }
}

void send_window() {
    if (g_seq == 0) return;
    static const bool want_old = ENV_HOT("PSPRECOMP_TTLOCK_WANT_OLD") != nullptr;
    const int st = g_heading_old ? 2 : 4;
    const uint32_t newest_first = g_seq > WINDOW ? g_seq - WINDOW : 0, oldest_first = g_seq > static_cast<uint32_t>(window_max()) ? g_seq - static_cast<uint32_t>(window_max()) : 0;
    const uint32_t base = g_rbt_cfg ? std::min(g_rb_floor, g_F) : g_F;   // our own want: the frames from here on still need every driver's real word
    uint8_t macs[16][6]; const int n = psp_adhoc_group_macs(macs, nullptr, 16);
    for (int i = 0; i < n && i < 16; i++) {
        Mac m; std::memcpy(m.data(), macs[i], 6);
        uint32_t first = newest_first;
        if (!want_old) {
            auto t = g_ts.find(m);
            if (t == g_ts.end() || !t->second.has_want) first = oldest_first;   // not heard yet (late, or still loading): as far back as a packet goes
            else if (t->second.want < first) first = std::max(t->second.want, oldest_first);
        }
        const int cnt = static_cast<int>(g_seq - first);
        uint8_t b[8 + 4 * WINDOW_MAX + 3 + 4 + 10 + 4]; b[0] = 'T'; b[1] = 'L'; b[2] = g_heading_old ? 1 : 2; b[3] = static_cast<uint8_t>(cnt); std::memcpy(b + 4, &first, 4);
        for (int k = 0; k < cnt; k++) { const Word w = g_local.w[(first + k) % RING]; std::memcpy(b + 8 + st * k, &w, st); }
        // trailer: 'S' + held count + late count (3 bytes), then this player's forfeit frame (4 bytes, only once
        // confirmed); older receivers ignore both
        const int len = 8 + st * cnt + 3 + 4 + 10 + 4;
        std::memcpy(b + 8 + st * cnt + 3, &g_my_forfeit, 4);
        b[8 + st * cnt + 7] = 'Y'; std::memcpy(b + 8 + st * cnt + 8, &g_F, 4);
        // the tail: how many of the receiver's words we hold from our current frame on (its room to shorten its input lead)
        int have = 0; const Ring* rr = ring_of(m); if (rr) while (have < 200 && rr->has(g_F + static_cast<uint32_t>(have))) have++;
        { uint32_t wa = base; if (rr) while (wa < g_F + 200u && rr->has(wa)) wa++; std::memcpy(b + 8 + st * cnt + 17, &wa, 4); }
        b[8 + st * cnt] = 'S'; b[8 + st * cnt + 1] = static_cast<uint8_t>(have); { auto& q = g_mine[m]; const int64_t t = now_ms(); q.push_back({t, have, 0}); while (!q.empty() && q.front().ms < t - 2000) q.pop_front(); }
        b[8 + st * cnt + 2] = static_cast<uint8_t>(g_adapt && ahead_of(m) ? 0 : late_count(m));
        {   // the receiver's frames: how late they arrive here
            auto t = g_ts.find(m);
            const int32_t loc = t != g_ts.end() && t->second.have_local ? static_cast<int32_t>(std::lround(t->second.local * 256.0)) : 0;
            std::memcpy(b + 8 + st * cnt + 12, &loc, 4);
            b[8 + st * cnt + 16] = static_cast<uint8_t>(std::clamp(t != g_ts.end() ? ts_late_here(t->second) : 0, 0, 255));
        }
        {   // test: PSPRECOMP_TEST_TTLOCK_MUTE_MS=N: a member (not the roster host) sends no input for its first N ms of the battle (a peer that is not listening yet)
            static const int mute = ENV_HOT("PSPRECOMP_TEST_TTLOCK_MUTE_MS") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_TTLOCK_MUTE_MS")) : 0;
            if (mute > 0 && !dissidia_tagteam_roster_host() && now_ms() - g_battle_ms0 < mute) { static uint32_t told = 0xFFFFFFFFu; if (told != g_gen) { told = g_gen; std::fprintf(stderr, "[TTLOCK] test: no input goes out for %d ms\n", mute); } continue; }
        }
        psp_adhoc_side_send(macs[i], CH_INPUT, b, len);
    }
}

// The pause menu's state machine, fed with the pad this sample read (edges). Returns true while this player's input must be neutral.
bool pause_step(uint32_t btn, uint32_t ly) {
    const uint32_t pressed = btn & ~g_pm_prev; g_pm_prev = btn;
    const int stick = ly < 64 ? -1 : ly > 192 ? 1 : 0;
    const bool su = stick < 0 && g_pm_stick_prev >= 0, sd = stick > 0 && g_pm_stick_prev <= 0; g_pm_stick_prev = stick;
    const bool up = (pressed & kBtnUp) || su, down = (pressed & kBtnDown) || sd;
    if (g_pm_state == 0) {
        g_pm_mask &= btn;   // held buttons that closed the menu stay out of the game until released
        if ((pressed & kBtnStart) && g_F > 30 && !dissidia_tagteam_decided()) { g_pm_state = 1; g_pm_sel = 0; g_pm_mask |= btn; std::fprintf(stderr, "[TTPAUSE] frame %u: menu open (the battle goes on, this player's input is neutral)\n", g_F); return true; }
        else return false;
    }
    g_pm_mask |= btn;
    if (g_pm_state == 1) {
        if (up || down) g_pm_sel ^= 1;
        else if (pressed & kBtnCross) { if (g_pm_sel == 0) { g_pm_state = 0; std::fprintf(stderr, "[TTPAUSE] frame %u: resume\n", g_F); } else { g_pm_state = 2; g_pm_sel = 0; } }
        else if (pressed & (kBtnCircle | kBtnStart)) { g_pm_state = 0; std::fprintf(stderr, "[TTPAUSE] frame %u: menu closed\n", g_F); }
    } else if (g_pm_state == 2) {
        if (up || down || (pressed & (kBtnLeft | kBtnRight))) g_pm_sel ^= 1;
        else if (pressed & kBtnCross) {
            if (g_pm_sel == 1) { g_pm_state = 3; g_my_forfeit = g_seq + kForfeitLead; g_forfeit_at[g_me] = g_my_forfeit; std::fprintf(stderr, "[TTPAUSE] frame %u: FORFEIT confirmed, takes effect at lock-step frame %u\n", g_F, g_my_forfeit); }
            else { g_pm_state = 1; g_pm_sel = 1; }
        } else if (pressed & kBtnCircle) { g_pm_state = 1; g_pm_sel = 1; }
        else if (pressed & kBtnStart) { g_pm_state = 0; }
    }
    return true;
}

// The start barrier. Frame 0 is delivered only once every member of the group runs this battle's lock-step (a 'TL'
// packet from it this battle), including members that drive nothing yet; otherwise a slow one could miss the first
// words for ever. 30 s at most (a member that never comes is left behind). PSPRECOMP_TTLOCK_STARTBAR_OLD=1: no barrier.
bool start_barrier_ok() {
    static const bool old = ENV_HOT("PSPRECOMP_TTLOCK_STARTBAR_OLD") != nullptr;
    if (old) return true;
    static uint32_t gen = 0xFFFFFFFFu; static std::chrono::steady_clock::time_point t0; static bool held = false, done = false;
    const uint32_t bg = dissidia_tagteam_battle_gen();
    if (gen != bg) { gen = bg; t0 = std::chrono::steady_clock::now(); held = false; done = false; }
    if (done) return true;
    uint8_t macs[16][6]; char nicks[16][32] = {}; const int n = psp_adhoc_group_macs(macs, nicks, 16);
    std::string missing;
    for (int i = 0; i < n && i < 16 && missing.empty(); i++) { Mac m; std::memcpy(m.data(), macs[i], 6); auto it = g_remote.find(m); if (it == g_remote.end() || it->second.heard_us == 0) missing = nicks[i][0] ? nicks[i] : mac_str(m); }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (missing.empty()) { done = true; if (held) std::fprintf(stderr, "[TTLOCK] start: every member runs the battle after %.1f s\n", s); return true; }
    if (s > 30.0) { done = true; std::fprintf(stderr, "[TTLOCK] start: %s is not in the battle after 30 s: the battle starts without it\n", missing.c_str()); return true; }
    if (!held) { held = true; std::fprintf(stderr, "[TTLOCK] frame 0: waiting for %s to enter the battle (start barrier)\n", missing.c_str()); }
    return false;
}
Word sample_local(recomp_context* ctx) {
    const uint32_t buf = static_cast<uint32_t>(ctx->r[29]) - 64u;   // SceCtrlData scratch (below our callees' frames)
    for (uint32_t o = 0; o < 16; o += 4) wr(buf + o, 0);
    guest_call(ctx, g_ctrl_read, buf, 1);
    if (!g_pm_off) {
        const uint32_t btn = rd(buf + 4), ly = (rd(buf + 8) >> 8) & 0xFFu;
        const bool neutral = pause_step(btn, ly);
        if (neutral) { wr(buf + 4, 0); wr(buf + 8, 0x8080u); }   // buttons up, both stick axes centred
        else if (g_pm_mask) wr(buf + 4, btn & ~g_pm_mask);
    }
    // the analog heading of the stick this word is made from (after the pause menu's neutral, turned by this copy's view as NET_PACK does)
    Word hd = 0;
    // test aid PSPRECOMP_TTLOCK_TEST_WOBBLE=<deg>: a held stick (outside the dead zone) is turned by a different angle in [-deg, +deg] every frame, as a real thumb does
    if (static const char* wob = ENV_HOT("PSPRECOMP_TTLOCK_TEST_WOBBLE"); wob) {
        const uint32_t sv = rd(buf + 8); const float dx = static_cast<float>(sv & 0xFFu) - 127.5f, dy = static_cast<float>((sv >> 8) & 0xFFu) - 127.5f;
        if (std::sqrt(dx * dx + dy * dy) >= 0.3f * 127.5f) {
            static uint32_t lcg = 12345u; lcg = lcg * 1664525u + 1013904223u;
            const float a = (static_cast<float>(lcg >> 8) / 16777216.f * 2.f - 1.f) * static_cast<float>(std::atof(wob)) * 0.0174533f, c = std::cos(a), si = std::sin(a);
            const int nx = std::clamp(static_cast<int>(std::lround(127.5f + dx * c - dy * si)), 0, 255), ny = std::clamp(static_cast<int>(std::lround(127.5f + dx * si + dy * c)), 0, 255);
            wr(buf + 8, (sv & 0xFFFF0000u) | static_cast<uint32_t>(nx) | (static_cast<uint32_t>(ny) << 8));
        }
    }
    if (!g_heading_old) {
        uint8_t lx = static_cast<uint8_t>(rd(buf + 8) & 0xFFu), ly = static_cast<uint8_t>((rd(buf + 8) >> 8) & 0xFFu);
        dissidia_input_turn_stick(&lx, &ly);
        const float dx = lx - 127.5f, dy = ly - 127.5f, len = std::sqrt(dx * dx + dy * dy);
        // the heading moved in ~2 degree steps, so a held stick (thumb wobble, the view turn) changed the word nearly
        // every frame, and with rollback every change on a remote player is a misprediction and a re-simulation.
        static const bool hyst_old = ENV_HOT("PSPRECOMP_TTLOCK_HEADING_HYST_OLD") != nullptr;
        static const float hyst_cos = std::cos((ENV_HOT("PSPRECOMP_TTLOCK_HEADING_HYST") ? static_cast<float>(std::atof(ENV_HOT("PSPRECOMP_TTLOCK_HEADING_HYST"))) : 8.f) * 0.0174533f);
        static Word prev = 0; static float pux = 0.f, puy = 0.f; static uint32_t prev_f = 0;
        if (g_F < prev_f || g_F > prev_f + 2) prev = 0;   // a new battle, or a gap: no kept heading
        prev_f = g_F;
        const bool on = len >= ((prev && !hyst_old) ? 0.15f : 0.2f) * 127.5f;
        if (on) {
            const float ux = dx / len, uy = dy / len;
            if (prev && !hyst_old && ux * pux + uy * puy >= hyst_cos) hd = prev;
            else {
                // 8 bits round a diamond (input.cpp decodes it with exact arithmetic): bits 24..27 are the lock command's
                const float s = std::fabs(ux) + std::fabs(uy);
                const float pa = uy >= 0 ? (ux >= 0 ? uy / s : 1.f - ux / s) : (ux < 0 ? 2.f - uy / s : 3.f + ux / s);
                hd = (1u << 28) | ((static_cast<uint32_t>(std::lround(pa * 64.f)) & 255u) << 16); pux = ux; puy = uy;
            }
        }
        prev = hd;
    }
    // test aid PSPRECOMP_TTLOCK_TEST_LOCKCMD=1: this copy sends a lock command (left, right, nearest in turn) for 8 frames of every 90
    if (static const bool lc = ENV_HOT("PSPRECOMP_TTLOCK_TEST_LOCKCMD") != nullptr; lc && g_F % 90u < 8u) wr(buf + 4, (rd(buf + 4) & ~lockin::CMD_MASK) | ((1u + g_F / 90u % 3u) << lockin::CMD_SHIFT));
    if (!g_heading_old) hd |= rd(buf + 4) & lockin::CMD_MASK;   // (after the heading's hysteresis: the command and R2 are this frame's)
    if (!g_heading_old && (rd(buf + 4) & PAD_R2)) hd |= WORD_R2;
    return (guest_call(ctx, g_pack, g_obj, buf) & 0xFFFFu) | hd;
}

void write_pad(recomp_context* ctx, uint32_t slot, Word w, int stream = -1) {
    const uint32_t buf = static_cast<uint32_t>(ctx->r[29]) - 64u;
    // NET_UNPACK writes only bytes 0..9 of the SceCtrlData (time stamp, buttons, stick bytes), and the copy below puts
    // all of it into the fighter's pad slot (+64..+79). The scratch is cleared first: stack garbage in bytes 10..15
    // differs between a pass and its replay. PSPRECOMP_TTRB_PADBUF_OLD=1: not cleared.
    static const bool padbuf_old = ENV_HOT("PSPRECOMP_TTRB_PADBUF_OLD") != nullptr;
    if (!padbuf_old) for (uint32_t o = 0; o < 16; o += 4) wr(buf + o, 0);
    guest_call(ctx, g_unpack, g_obj, buf, w & 0xFFFFu);
    if (w & WORD_R2) wr(buf + 4, rd(buf + 4) | PAD_R2);
    if (!g_heading_old) wr(buf + 4, rd(buf + 4) | (w & lockin::CMD_MASK));
    dissidia_input_sync_heading(slot, g_heading_old ? 0u : w);
    for (uint32_t o = 0; o < 16; o += 4) wr(slot + 64u + o, rd(buf + o));
    if (stream >= 0) { const uint32_t b = rd(slot + 68u), nb = dissidia_tagteam_tagmenu_buttons(stream, b); if (nb != b) wr(slot + 68u, nb); }
}

// The effect LCG (0x09AFB89C) is drawn from by cosmetic code whose amount depends on the local view, so it differs per
// machine while the gameplay LCG (0x09AF84D0) stays equal, and any simulation code reading it would diverge. Each
// delivered frame seeds it from shared state only: the gameplay LCG and the frame number.
void reseed_fx(uint32_t f) {
    static const bool off = ENV_HOT("PSPRECOMP_TTLOCK_FXRNG_OFF") != nullptr;
    if (off) return;
    // The gameplay LCG gets drawn from per view as well (23 Dec: 66 draws apart after 480 s on the copy of a player who was out and watched), and nothing brought it
    // together again. Each delivered frame starts it from the match's seed (0x09AFDE48, in the host's table, never written in the fight) and the frame number.
    // PSPRECOMP_TTLOCK_SIMRNG_OLD=1: it runs on. Test: PSPRECOMP_TEST_TT_RNGDRAW=<frame>: this copy draws once more there.
    static const bool sim_old = ENV_HOT("PSPRECOMP_TTLOCK_SIMRNG_OLD") != nullptr;
    static const uint32_t extra = ENV_HOT("PSPRECOMP_TEST_TT_RNGDRAW") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_TEST_TT_RNGDRAW"))) : 0xFFFFFFFFu;
    if (!sim_old) { uint32_t s = (rd(0x09AFDE48u) ^ 0x6A09E667u) + f * 2654435761u; s ^= s >> 15; s *= 0x2C1B3C6Du; s ^= s >> 12; s *= 0x297A2D39u; s ^= s >> 15; wr(0x09AF84D0u, s); }
    if (f % 300 == 0) std::fprintf(stderr, "[TTRNG] frame %u starts with the random word %08X\n", f, rd(0x09AF84D0u));
    if (f == extra) wr(0x09AF84D0u, rd(0x09AF84D0u) * 0x343FDu + 0x269EC3u);
    uint32_t h = (rd(0x09AF84D0u) ^ 0x9E3779B9u) + f * 2654435761u; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15; wr(0x09AFB89Cu, h);
}

// Retail's link check (FUN_08907C0C, every frame): the host asks for every member (+4, 0x80 apart, count +0x804), a member only for the host (+0x1644 != 0), and one who left the
// group ends the match on that copy: its link closes and the fight goes on offline, where this player drives the first slot fighter. A player who forfeited has left on purpose and
// the others play on, so he is taken out of the list for the check; a lost link of anybody else is still seen.
FuncPtr g_orig_link_check = nullptr;
void link_check_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool old = ENV_HOT("PSPRECOMP_TTPAUSE_LINKCHECK_OLD") != nullptr;
    const uint32_t root = static_cast<uint32_t>(ctx->r[4]);
    if (old || g_forfeit_done.empty() || g_gen != dissidia_tagteam_battle_gen() || !ok(root, 0x1700)) { g_orig_link_check(rdram, ctx); return; }
    g_ram = rdram;
    const uint32_t n = rd(root + 0x804u);
    if (n == 0 || n > 16) { g_orig_link_check(rdram, ctx); return; }
    std::vector<uint8_t> all(n * 0x80u); for (uint32_t i = 0; i < n * 0x80u; i++) all[i] = rdram[psp_off(root + 4u + i)];
    std::vector<uint32_t> keep;
    for (uint32_t i = 0; i < n; i++) { Mac m; std::memcpy(m.data(), &all[i * 0x80u], 6); if (std::find(g_forfeit_done.begin(), g_forfeit_done.end(), m) == g_forfeit_done.end()) keep.push_back(i); else if (i == 0 && rd(root + 0x1644u) != 0) { keep.clear(); break; } }   // (a member asks for the host alone: when that one forfeited there is nobody to ask for)
    static uint32_t told = 0; if (told != g_gen * 32u + static_cast<uint32_t>(keep.size()) + 1u) { told = g_gen * 32u + static_cast<uint32_t>(keep.size()) + 1u; std::fprintf(stderr, "[TTPAUSE] a player forfeited: the game's link check goes on for %zu of %u member(s)\n", keep.size(), n); }
    if (keep.empty()) return;
    auto put = [&](uint32_t at, uint32_t from) { for (uint32_t k = 0; k < 0x80u; k += 4) { uint32_t w; std::memcpy(&w, &all[from * 0x80u + k], 4); wr(root + 4u + at * 0x80u + k, w); } };
    for (uint32_t i = 0; i < keep.size(); i++) if (keep[i] != i) put(i, keep[i]);
    wr(root + 0x804u, static_cast<uint32_t>(keep.size()));
    g_orig_link_check(rdram, ctx);
    for (uint32_t i = 0; i < keep.size(); i++) if (keep[i] != i) put(i, i);
    wr(root + 0x804u, n);
}

void dispatch_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]);
    if (g_leaving && g_leave_gen == dissidia_tagteam_battle_gen() && ok(obj, 0x400) && !g_leave_forced && !ENV_HOT("PSPRECOMP_TTPAUSE_LEAVE_OLD") && ++g_leave_calls >= kLeaveWatch) {
        const uint32_t bs = rd(BATTLE_PTR);
        if (ok(bs, 0x100) && rd(bs + 72u) == 3u) {
            g_leave_forced = true;
            std::fprintf(stderr, "[TTPAUSE] frame %u: retail did not leave %u frames after the quit flag (battle phase %u): the leave is forced (phase 8)\n", g_F, g_leave_calls, rd(bs + 72u));
            wr(obj + OFF_FLAGS, rd(obj + OFF_FLAGS) | 4u);
            if (!ENV_HOT("PSPRECOMP_TTPAUSE_FFHANG_OLD")) {
                // Retail's own leave (watch on bs+72) is FUN_0888A7E0: net-state bit, bs+72 = 7, three phase-change
                // notifications (retail then goes 7 -> 8), and FUN_08908DC4(net object) closes the battle's PDP socket
                // and leaves the group. Writing phase 8 alone skips all that and the peers hang in the next battle.
                std::fprintf(stderr, "[TTPAUSE] the forced leave runs retail's leave step FUN_0888A7E0 and closes the net link (PSPRECOMP_TTPAUSE_FFHANG_OLD=1: phase 8 only)\n");
                if (FuncPtr f = psp_dispatch_probe_lookup(0x08908DC4u)) guest_call(ctx, f, obj);
                if (FuncPtr f = psp_dispatch_probe_lookup(0x0888A7E0u)) guest_call(ctx, f, 0u);
            }
            else wr(bs + 72u, 8u);
        }
    }
    if (!g_enabled || !ok(obj, 0x400) || !(rd(obj + OFF_FLAGS) & 1u) || (rd(obj + OFF_FLAGS) & 4u) || !dissidia_tagteam_comms_battle()) {
        if (g_running) { static int n = 0; const uint32_t bs = rd(BATTLE_PTR); if (n++ < 20) std::fprintf(stderr, "[TTLOCK] frame %u: the lock-step stops: %s (net object %08X flags %08X, battle phase %u)\n", g_F,
            !g_enabled ? "netcode off" : !ok(obj, 0x400) ? "no net object" : !(rd(obj + OFF_FLAGS) & 1u) ? "the net object's open flag is clear" : (rd(obj + OFF_FLAGS) & 4u) ? "the net object's quit flag is set" : "not a Communications tag battle",
            obj, ok(obj, 0x400) ? rd(obj + OFF_FLAGS) : 0u, ok(bs, 0x100) ? rd(bs + 72u) : 0u); }
        g_running = false; g_orig_dispatch(rdram, ctx); return; }
    if (!g_running || g_gen != dissidia_tagteam_battle_gen() || g_obj != obj) { g_gen = dissidia_tagteam_battle_gen(); reset(obj); }
    {   // test: this copy enters the lock-step late, PSPRECOMP_TEST_TTLOCK_LATE_MS=N waits N ms at its first call of a battle
        static const int late_ms = ENV_HOT("PSPRECOMP_TEST_TTLOCK_LATE_MS") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_TTLOCK_LATE_MS")) : 0;
        static uint32_t late_gen = 0xFFFFFFFFu; static int64_t late_t0 = 0;
        if (late_ms > 0 && g_F == 0) {
            if (late_gen != g_gen) { late_gen = g_gen; late_t0 = now_ms(); std::fprintf(stderr, "[TTLOCK] test: this copy enters the lock-step %d ms late\n", late_ms); }
            if (now_ms() - late_t0 < late_ms) { ctx->r[2] = 1; return; }
        }
    }
    // With rollback one frame = one pass of the root task list (the engine records and re-simulates passes). The net
    // update is also called from elsewhere while the game loads; a frame delivered there is never simulated, and only
    // on the machines that load at that moment, so the copies drifted by a frame.
    static uint32_t oc_clock = 0; static int oc_left = 0;   // diagnostic: the battle clock at an outside call and at the next root pass (does the game step in between?)
    auto clock_now = [&]() { const uint32_t bs = rd(BATTLE_PTR); return ok(bs, 0x100) ? rd(bs + 96u) : 0u; };
    // Outside a root pass (the game's loading loop: the root list with mask 2, after a pass answered 'wait'): the game
    // steps the simulation there whether or not a frame is delivered (as the pad link found, comm_battle.cpp). Give it
    // to one copy only (mp_diverge --env-b).
    { static const TestFrame ts = test_frame("PSPRECOMP_TTRB_TEST_STALL"); const long sf = ts.at(), sms = ts.n;
      static uint32_t done_gen = 0xFFFFFFFFu;
      if (sf >= 0 && g_rbt_cfg && done_gen != g_gen && g_F == static_cast<uint32_t>(sf) && dissidia_rb_in_root_pass()) {
          done_gen = g_gen; std::fprintf(stderr, "[TTRB] test: stall of %ld ms at frame %u\n", sms, g_F); std::this_thread::sleep_for(std::chrono::milliseconds(sms)); } }
    // A rebuilt fighter's files are not in on this copy and the rebuild is due (tagteam.cpp
    // dissidia_tagteam_rebuild_hold): this frame waits, so every copy finishes it in the same frame. The window still
    // goes out and comes in. Live passes only (a re-simulation replays frames whose files were in).
    if (!dissidia_rb_resim_active() && dissidia_tagteam_rebuild_hold()) {
        static uint32_t told = 0xFFFFFFFFu; if (told != g_F) { told = g_F; static int n = 0; if (n++ < 40) std::fprintf(stderr, "[TTLOCK] frame %u: a rebuilt fighter's files are not in on this copy: the frame waits for them\n", g_F); }
        g_rbt_rebuild_holds++;
        receive(); if (g_rbt_cfg) rb_floor_update(); send_window(); ctx->r[2] = 1; return;
    }
    static const bool outside_old = ENV_HOT("PSPRECOMP_TTRB_OUTSIDE_OLD") != nullptr;
    const bool outside = g_rbt_cfg && dissidia_rb_ready() && !dissidia_rb_in_root_pass();
    if (outside) { static int n = 0; if (n++ < 40) std::fprintf(stderr, "[TTLOCK] net update outside a root pass at frame %u (rb floor %u, clock %08X): %s\n", g_F, g_rb_floor, clock_now(), outside_old ? "answered without delivering a frame" : "lock step"); oc_clock = clock_now(); oc_left = 1; }
    if (outside && outside_old) { ctx->r[2] = 0; return; }
    if (oc_left && dissidia_rb_in_root_pass()) { oc_left = 0; static int n = 0; if (n++ < 40) std::fprintf(stderr, "[TTLOCK] next root pass at frame %u: clock %08X (outside call saw %08X)\n", g_F, clock_now(), oc_clock); }
    if (dissidia_tagteam_decided()) {
        // Decided: the lock-step ends on every machine (finish, victory pose and rewards are not lock-stepped).
        // Nobody's input is waited for: every fighter gets an empty word and the frame counter runs on. With rollback a
        // decision from a guessed frame stands only once every word before it is real, so the frames first wait for the
        // missing words (the window keeps going out).
        if (g_rbt_cfg && !g_standdown && dissidia_rb_ready()) {
            static int64_t since = 0; if (!since) since = now_ms();
            receive(); rb_floor_update();
            send_window();
            if (g_rb_floor < g_F && now_ms() - since < 8000) { g_rbt_decided_waits++; ctx->r[2] = 1; return; }
            since = 0; g_standdown = true;
            std::fprintf(stderr, "[TTLOCK] frame %u: decision confirmed (every word before it is real), rollback stands down\n", g_F);
        }
        if (!g_decided_logged) { g_decided_logged = true; std::fprintf(stderr, "[TTLOCK] frame %u: the battle is decided, the lock-step stands down (no more waiting for input)\n", g_F); }
        for (int s = 0; s < MAX_STREAMS; s++) if (g_streams[s].pad) { g_streams[s].last = 0; write_pad(ctx, g_streams[s].pad, 0); }
        // A delivered frame like any other: left at the KO frame's value, "the KO is in this frame" stayed true and the finish never started.
        static const bool hp0_old = ENV_HOT("PSPRECOMP_TAGTEAM_DECIDEDHP0_OLD") != nullptr;
        if (!hp0_old) g_hp0_start = dissidia_tagteam_slot_hp0();
        g_wait_since = 0; g_wait_logged = false; g_F++; g_delivered++; g_seq = g_F;
        wr(obj + OFF_FRAME, g_F);
        ctx->r[2] = 0; return;
    }
    const bool rbt = g_rbt_cfg && dissidia_rb_ready();   // rollback engine tracking (the warm-up lock-step is over): no input delay then; before it the lock-step's own lead
    {   // the netcode badge (tagteam_hud.cpp netbadge): once the battle's netcode is settled (agreed, or this copy's own with the opt-out / an older host)
        const bool settled = agree_old() || (g_agree >= 0 && g_agree_gen == dissidia_tagteam_battle_gen()) || !(dissidia_tagteam_roster_host() || (g_roster_from_set && g_peer_rb.count(g_roster_from)));
        tagteam_hud_netcode(settled && dissidia_tagteam_comms_battle() ? (g_rbt_cfg ? 2 : 1) : 0, psp_adhoc_ping_ms(), g_rbt_cfg ? static_cast<int>(g_rbt_delay) : 0);
    }
    if (rbt) rbt_delay_step();
    if (rbt) rbt_event_delay_step();
    const int delay = rbt ? static_cast<int>(std::max(g_rbt_delay, g_ev_delay)) : (g_delivered == 0 ? g_start : g_floor);   // the lead the next frame needs: the battle starts at g_start, later the floor
    dissidia_netplay_note_delay(g_start);
    if (g_log) {   // calls / deliveries / waits per 5 s of wall time
        static uint32_t calls = 0, d0 = 0, w0 = 0; static auto t0 = std::chrono::steady_clock::now(); calls++;
        const auto now = std::chrono::steady_clock::now();
        if (now - t0 > std::chrono::seconds(5)) {
            std::fprintf(stderr, "[TTLOCK] 5 s: %u calls, %u frames delivered, %u waits, frame %u, lead %d, %u late words waited for, lead shortened %u / lengthened %u times, kept at %u waits, %u frames given up (floor %d); pace: %.1f ms between frames, sd %.1f, longest %.0f, %u over 50 ms (battle: sd %.1f, %u over 50 ms)%s\n",
                         calls, g_delivered - d0, g_waits - w0, g_F, static_cast<int>(g_seq - g_F), g_shortwaits, g_shrinks, g_grows, g_kept, g_slips, g_floor,
                         g_pace5.n ? g_pace5.sum / g_pace5.n : 0.0, g_pace5.sd(), g_pace5.max, g_pace5.hitches, g_pace.sd(), g_pace.hitches, slack_text().c_str());
            const int64_t keep_last = g_pace5.last_us; g_pace5 = Pace{}; g_pace5.last_us = keep_last;
            calls = 0; d0 = g_delivered; w0 = g_waits; t0 = now; }
    }
    receive();
    roster_step();
    players_from_roster();
    if (g_rbt_cfg) {
        rb_receive();
        rb_floor_update();
        PspNetMismatch ev;   // the desync check found a difference with another player (frames of confirmed states only): a non-host player asks the host for its version
        while (psp_netplay_take_mismatch(&ev)) {
            { static int nd = 0; static const bool many = ENV_HOT("PSPRECOMP_ROLLBACK_FWORDS") && ENV_HOT("PSPRECOMP_ROLLBACK_FWORDS")[0] == '2';
              if (many) { if (ev.frame && nd++ < 1) for (uint32_t k = 12; k >= 1 && k <= 12; k--) if (ev.frame >= k) dissidia_rb_fw_dump(ev.frame - k); }
              else if (ev.frame && nd++ < 2) dissidia_rb_fw_dump(ev.frame - 1); }   // (PSPRECOMP_ROLLBACK_FWORDS=1: the slot fighters' words of that frame)
            if (!g_roster_from_set || std::memcmp(ev.mac, g_roster_from.data(), 6) == 0) g_mm_host_ms = now_ms();
            if (!rbt || dissidia_tagteam_roster_host() || ev.frame == 0 || ev.frame - 1 < g_rs_ignore || g_rs_frame != 0xFFFFFFFFu || g_rs_busy || now_ms() - g_rs_last_ms < 1500) continue;
            // A member asks only when it differs with the HOST; a difference between two members is the odd one's to
            // fix. PSPRECOMP_TTRB_RS_ANY=1: any difference, as before.
            static const bool rs_any = ENV_HOT("PSPRECOMP_TTRB_RS_ANY") != nullptr;
            if (!rs_any && g_roster_from_set && std::memcmp(ev.mac, g_roster_from.data(), 6) != 0) { static int nm = 0; if (nm++ < 4) std::fprintf(stderr, "[ROLLBACK] check at frame %u differs with %s (not the host): left to that copy's resync\n", ev.frame, mac_str(*reinterpret_cast<const Mac*>(ev.mac)).c_str()); continue; }
            g_rs_last_ms = now_ms(); g_rs_frame = ev.frame - 1;
            std::fprintf(stderr, "[ROLLBACK] check at frame %u differs with %s: asking the host for a resync\n", ev.frame, mac_str(*reinterpret_cast<const Mac*>(ev.mac)).c_str());
        }
    }
    // The lead and the other players' reports (see g_slack above).
    bool shorten = false, keep = false, lengthen = false;
    const uint32_t cap = g_F + static_cast<uint32_t>(std::max(std::max(g_start, g_floor) + 3, 2 + MAX_LEAD));   // the longest lead: 5 frames as before (delay 2 + 3), or 2 above where the battle started
    // The lead now grows at most ONE frame above the start delay (which Auto picks from the measured ping): a hitch
    // stalls the match for its own length, as on the PSP, instead of adding input delay for the rest of it.
    static const bool cap_old = ENV_HOT("PSPRECOMP_TTLOCK_CAP_OLD") != nullptr;
    const uint32_t grow_cap = cap_old ? cap : std::min(cap, g_F + static_cast<uint32_t>(std::max(g_start, g_floor) + 2));
    const bool after_wait = g_wait_since != 0;                       // the last call delivered no frame
    const bool enough = g_seq > g_F + static_cast<uint32_t>(delay);  // the lead the next frame needs is there without a new sample
    if (g_adapt && g_delivered > 0 && !g_slack.empty() && !rbt) {
        bool mine = false;   // only a player who drives a fighter is waited for
        for (int st = 0; st < MAX_STREAMS && !mine; st++) { Mac m; if (driver_at(st, g_F, &m) && m == g_me) mine = true; }
        uint8_t macs[16][6]; const int n = mine ? psp_adhoc_group_macs(macs, nullptr, 16) : 0;
        if (n > 0) {
            const auto since = std::chrono::steady_clock::now() - g_quiet_t0;
            const bool bound = g_bound_ok && self_bound();   // we are the slow one: our lead is not what the others wait for, it can come down
            shorten = g_shorten && enough && !after_wait && since >= std::chrono::seconds(g_shrink_cur) && g_seq >= g_F + static_cast<uint32_t>(g_floor + 1);
            keep = enough && after_wait;
            for (int i = 0; i < n && i < 16; i++) {
                Mac m; std::memcpy(m.data(), macs[i], 6); int cnt = 0, least = 0;
                if (!is_player(m)) continue;
                if (!slack_of(m, 1000ll * g_shrink_cur, &cnt, &least) || cnt < 15 * g_shrink_cur || (least < g_shrink_min && !(g_probe && (bound || late_free(m, 1000ll * g_shrink_cur))))) shorten = false;   // (an older build never reports)
                if (!slack_of(m, 1000, &cnt, &least) || cnt < 10 || least < 2) keep = false;
                auto it = g_slack.find(m);
                if (it != g_slack.end() && !it->second.empty() && now_ms() - it->second.back().ms < 500 && it->second.back().late >= g_late_min) lengthen = true;
            }
            if (bound) lengthen = false;
            lengthen = lengthen && since >= std::chrono::milliseconds(2500) && now_ms() - g_grow_ms >= 5500 && g_seq + 1 < grow_cap;
            if (lengthen) shorten = keep = false;
            if (shorten || lengthen) {
                const int lead = static_cast<int>(g_seq - g_F);
                if (shorten) { g_shrinks++; g_shrunk_ms = now_ms(); if (now_ms() - g_shrink_ok_ms > 60000) g_shrink_cur = g_shrink_s; g_shrink_ok_ms = now_ms(); }
                else { g_grows++; g_grow_ms = now_ms(); if (now_ms() - g_shrunk_ms < 40000) g_shrink_cur = std::min(80, g_shrink_cur * 2); }
                g_quiet_t0 = std::chrono::steady_clock::now();
                if (g_log || g_shrinks + g_grows <= 6) std::fprintf(stderr, "[TTLOCK] frame %u: input lead %d -> %d frames (%s)\n", g_F, lead, lead + (shorten ? -1 : 1),
                                                                    shorten ? "every player held our input well ahead for a while" : "our input kept arriving late at another player");
            }
            if (keep) g_kept++;
        }
    }
    // The battle begins with the lead Auto (or the setting) chose. The calls that wait for the roster, the start barrier
    // or a slow first frame are not a reason for more: until frame 0 only the words `ready` needs are sampled, and in the
    // first 5 s a held call adds none above that lead (the late reports still lengthen it by one). With no ping known yet
    // Auto is only a guess, and every wait counts as before.
    static const bool start_old = std::getenv("PSPRECOMP_TTLOCK_STARTLEAD_OLD") != nullptr;
    uint32_t scap = cap;
    if (g_adapt && !rbt && !start_old && (psp_netplay_delay_setting() != PSP_NETPLAY_AUTO_DELAY || psp_adhoc_ping_ms() >= 0)) {
        const uint32_t chosen = static_cast<uint32_t>(std::max(g_start, g_floor)) + std::min<uint32_t>(g_grows, 1);
        if (g_delivered == 0) scap = std::min(cap, g_F + chosen + 1);
        else if (g_delivered < 150 && after_wait && !lengthen && g_seq > g_F + chosen) keep = true;
    }
    // sample the local pad for frame g_seq (the input runs at most MAX_LEAD - 1 frames ahead beyond the input delay, as retail)
    uint32_t wcap = want_cap();
    // A slow link: our words already run WINDOW_MAX ahead of what a member has, so no new one may be sampled. Answering 'wait' here dropped the game into its loading loop at
    // once (picture frozen, HUD gone, and more frames held there); as for a late word below, wait in this pass until the member catches up.
    static const bool ownwait_old = ENV_HOT("PSPRECOMP_TTLOCK_OWNWAIT_OLD") != nullptr;
    const uint32_t need = g_F + static_cast<uint32_t>(delay) + 1;   // the words this frame needs of us
    if (rbt && !ownwait_old && !enough && need > wcap) {
        const auto t0 = std::chrono::steady_clock::now(); auto sent = t0, now = t0;
        while (need > wcap && now - t0 < std::chrono::milliseconds(outside ? 1500 : 2000)) {
            std::this_thread::sleep_for(std::chrono::microseconds(500));
            receive(); rb_floor_update(); wcap = want_cap();
            now = std::chrono::steady_clock::now();
            if (now - sent >= std::chrono::milliseconds(8)) { send_window(); sent = now; }
        }
        const double ms = std::chrono::duration<double, std::milli>(now - t0).count();
        g_ww_ms[WR_OWN] += ms; g_ls_wait_us += ms * 1000.0; g_ls_waits++; if (need <= wcap) g_ww_short[WR_OWN]++;
    }
    if (!shorten && !keep && g_seq < (rbt ? g_F + static_cast<uint32_t>(delay) + 1 : scap) && g_seq < wcap) {
        const Word w = sample_local(ctx);
        if (g_lat && g_seq > 0 && w != g_local.w[(g_seq - 1) % RING]) std::fprintf(stderr, "[TTLAT] sampled %04X for frame %u while the battle is at frame %u (latency %u frames)\n", w, g_seq, g_F, g_seq - g_F);
        g_local.put(g_seq, w); g_seq++;
        if (lengthen && g_seq < wcap) { g_local.put(g_seq, w); g_seq++; }
        if (rbt) while (g_seq < g_F + static_cast<uint32_t>(delay) + 1 && g_seq < wcap) { g_local.put(g_seq, w); g_seq++; }   // (the input delay rose: the frames it skips repeat this sample, no stall)
    }
    send_window();
    // deliver frame F when the own input has run `delay` frames ahead and every driver's word for F is here
    bool ready = g_seq > g_F + static_cast<uint32_t>(delay);
    int wreason = ready ? -1 : WR_OWN;   // why this frame is held, for the 5 s [TTWAIT] line
    Mac missing{};
    const bool roster = dissidia_tagteam_roster_ready();   // a member waits for the host's roster before its first frame
    if (!roster) { ready = false; wreason = WR_ROSTER; if (!g_roster_wait_logged) { g_roster_wait_logged = true; std::fprintf(stderr, "[TTLOCK] frame %u: waiting for the host's roster\n", g_F); } }
    if (roster && g_F == 0 && !start_barrier_ok()) { ctx->r[2] = 1; return; }
    if (roster && !agree_old() && (dissidia_tagteam_roster_host() || (g_roster_from_set && g_peer_rb.count(g_roster_from))) && (g_agree < 0 || g_agree_gen != dissidia_tagteam_battle_gen())) {   // the battle's netcode is not agreed yet: no frame
        static uint32_t lg = ~0u; if (lg != dissidia_tagteam_battle_gen()) { lg = dissidia_tagteam_battle_gen(); std::fprintf(stderr, "[TTLOCK] frame %u: waiting for the host's netcode choice\n", g_F); }
        ctx->r[2] = 1; return; }   // the start barrier (above): a plain wait, no net pause countdown
    auto drivers_here = [&]() {   // every driver's word for frame F is here (else: who is missing)
        // test (MISPREDICT_INTRO): in an intro timer's own frame the other players' words count as late for 50 ms
        static const bool late_intro = ENV_HOT("PSPRECOMP_TTRB_MISPREDICT_INTRO") != nullptr;
        if (late_intro && rbt && g_rb_from == 0xFFFFFFFFu && dissidia_tagteam_rb_intro_fire()) {
            static uint32_t lf = 0xFFFFFFFFu; static std::chrono::steady_clock::time_point lt;
            if (lf != g_F) { lf = g_F; lt = std::chrono::steady_clock::now(); std::fprintf(stderr, "[TTRB] test: frame %u, an intro timer's own: the other words count as late for 50 ms\n", g_F); }
            if (std::chrono::steady_clock::now() - lt < std::chrono::milliseconds(50)) return false;
        }
        for (int s = 0; s < MAX_STREAMS; s++) {
            Mac m; if (!driver_at(s, g_F, &m)) continue;
            const Ring* r = ring_of(m); if (!r || !r->has(g_F)) { missing = m; return false; }
        }
        return true;
    };
    bool predicted = false;
    static const bool event_predict = ENV_HOT("PSPRECOMP_TTRB_EVENT_PREDICT") != nullptr;   // =1: predict during tag events too (old)
    const bool settled = event_predict || !dissidia_tagteam_rb_unsettled();
    if (rbt && !settled) dissidia_rb_full_scan_next();
    if (rbt && !settled) { static uint64_t n = 0; static const char* last_why = nullptr; ++n; const char* why = dissidia_tagteam_rb_unsettled_why(); const bool new_why = why != last_why; last_why = why; if ((n & (n - 1)) == 0 || new_why) std::fprintf(stderr, "[TTLOCK] frame %u: a tag event is in flight, no prediction (%llu calls so far; %s)\n", g_F, (unsigned long long)n, dissidia_tagteam_rb_unsettled_why()); }
    // The lead frames of an intro timer are not guessed (see dissidia_tagteam_rb_intro_fire): their words are waited
    // for in the pass
    const bool intro_lead = rbt && !dissidia_tagteam_rb_intro_fire_old() && dissidia_tagteam_rb_intro_due() && !dissidia_tagteam_rb_intro_fire();
    // (outside a root pass: every earlier word real too, and no re-simulation pending - a pending one is taken by the
    // next loading pass, so this answers 'wait' at once) the same strict form while a match-ending finish may start
    // (dissidia_tagteam_rb_finish_near): the frames before it are corrected before it runs
    const bool fin_near = rbt && dissidia_tagteam_rb_finish_near();
    const bool intro_due = rbt && !fin_near && dissidia_tagteam_rb_intro_due() && (dissidia_tagteam_rb_intro_fire_old() || dissidia_tagteam_rb_intro_fire());
    // the frame a deferred tag-in runs in starts a rebuild a rollback cannot undo: like the finish, every earlier word
    // real and nothing pending first
    const bool tagin_due = rbt && dissidia_tagteam_tagin_due(g_F);
    const bool strict = outside || fin_near || intro_due || tagin_due;
    // A strict frame is never guessed itself: the word of an intro line's or a tag-in's own frame, late, was guessed,
    // and the correction played the line again. PSPRECOMP_TTRB_STRICT_GUESS_OLD=1 = old.
    static const bool strict_guess_old = ENV_HOT("PSPRECOMP_TTRB_STRICT_GUESS_OLD") != nullptr;
    if (ready && !outside && (!strict || strict_guess_old) && settled && !intro_lead && !drivers_here() && rbt && dissidia_rb_predict_ok(g_rb_floor) && g_F - g_rb_floor < g_rb_max && predictable(g_F)) predicted = true;   // rollback: go on with a guess
    // (MISPREDICT test aids) a deliberately wrong guess stands for a late word: a strict frame waits for every earlier word, so that word is "in" now and its rollback is due
    if (strict && g_mp_pend != 0xFFFFFFFFu) { g_rb_from = std::min(g_rb_from, g_mp_pend); g_mp_pend = 0xFFFFFFFFu; }
    if (strict) hold_promote();
    if (g_noguess_F != 0xFFFFFFFFu && g_noguess_F > g_F) g_noguess_F = 0xFFFFFFFFu;   // (a new battle)
    if (rbt && (!settled || fin_near || intro_due || intro_lead)) g_noguess_F = g_F;
    g_noguess_ring[g_F & 63] = (rbt && (!settled || fin_near || intro_due || intro_lead)) ? (g_F | 0x80000000u) : g_F;   // (the newest frame no guess was allowed in: rollback.cpp's FORCE_BARRIER test only crosses barriers a real rollback can)
    if (fin_near && !outside) { static uint32_t told = 0xFFFFFFFFu; if (told != g_gen) { told = g_gen; std::fprintf(stderr, "[TTLOCK] frame %u: a slot fighter is at HP 0: lock step with every earlier word real until the KO is through\n", g_F); } }
    {   // diagnostic: every frame an intro timer fires in, how it is delivered (mp_rb_intro_replay expects strict; since 661791cd the tag-event window also holds)
        static uint32_t last = 0xFFFFFFFFu;
        if (dissidia_tagteam_rb_intro_fire() && last != g_F) { last = g_F; static int n = 0; if (n++ < 40) std::fprintf(stderr, "[TTINTRO] frame %u: intro timer fires: rbt %d settled %d fin_near %d intro_due %d strict %d outside %d pending %d\n",
            g_F, int(rbt), int(settled), int(fin_near), int(intro_due), int(strict), int(outside), int(g_rb_from != 0xFFFFFFFFu)); }
    }
    if (intro_due && !outside) { static uint64_t n = 0; if ((++n & (n - 1)) == 0) std::fprintf(stderr, "[TTLOCK] frame %u: an intro line is due: lock step with every earlier word real (%llu frames so far)\n", g_F, (unsigned long long)n); }
    auto all_here = [&]() { if (!drivers_here()) return false; if (!strict) return true; rb_floor_update(); return g_rb_floor == g_F && g_rb_from == 0xFFFFFFFFu && g_tagin_hold == 0xFFFFFFFFu; };
    if (strict && (g_rb_from != 0xFFFFFFFFu || g_tagin_hold != 0xFFFFFFFFu)) { if (ready) wreason = WR_PENDING; ready = false; }
    else if (ready && !predicted && !all_here()) {
        // A short wait before the frame is given up, as the pad link of plain battles has (comm_battle.cpp): a word a
        // few ms late costs only its lateness, not a whole 33 ms frame. The own window goes out again every 8 ms
        // meanwhile. PSPRECOMP_TTLOCK_SHORTWAIT_MS (default 25, 0 = no short wait).
        const auto t0 = std::chrono::steady_clock::now(); auto sent = t0;
        const Mac late_one = missing;   // the player whose word is not here
        wreason = !rbt ? WR_LOCKSTEP : outside ? WR_OUTSIDE : !settled ? WR_EVENT : intro_lead ? WR_INTRO : (fin_near || intro_due || (tagin_due && !strict_guess_old)) ? WR_STRICT : !dissidia_rb_predict_ok(g_rb_floor) ? WR_BARRIER
                : g_F - g_rb_floor >= g_rb_max ? WR_DEPTH : !predictable(g_F) ? WR_UNHEARD : WR_OTHER;
        struct WaitWhy { int& r; std::chrono::steady_clock::time_point a = std::chrono::steady_clock::now(); ~WaitWhy() { const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); g_ww_ms[r] += ms; if (r == WR_EVENT) { auto& e = g_ww_event[dissidia_tagteam_rb_unsettled_why()]; e.first++; e.second += ms; } } } wait_why_{wreason};
        ready = false;
        // A rollback battle waits longer before it answers 'wait': that answer drops the game into its loading loop,
        // whose passes step the simulation differently (see above).
        static const int64_t longwait = (ENV_HOT("PSPRECOMP_TTRB_LONGWAIT_MS") ? std::atoi(ENV_HOT("PSPRECOMP_TTRB_LONGWAIT_MS")) : 2000) * 1000;
        const int64_t wait_us = outside ? 1500000 : (rbt && longwait > g_shortwait_us && !outside_old ? longwait : g_shortwait_us);
        struct WaitAcc { std::chrono::steady_clock::time_point a = std::chrono::steady_clock::now(); ~WaitAcc() { g_ls_wait_us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count(); g_ls_waits++; } } wait_acc_;   // timing only (the 30 s [ONLINEPROF] line)
        while (wait_us > 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(500));
            receive();
            if (all_here()) { ready = true; g_shortwaits++; break; }
            // At the guess limit: until one more frame may be guessed, not until this frame's own word is here. That word is a whole trip away, and the other player, at the limit too,
            // waits for ours just as long: 8 frames, half a second of nothing, 8 frames. PSPRECOMP_TTRB_DEPTHWAIT_OLD=1 = as before.
            static const bool depth_old = ENV_HOT("PSPRECOMP_TTRB_DEPTHWAIT_OLD") != nullptr;
            if (wreason == WR_DEPTH && !depth_old) { rb_floor_update(); if (dissidia_rb_predict_ok(g_rb_floor) && g_F - g_rb_floor < g_rb_max && predictable(g_F)) { ready = predicted = true; g_shortwaits++; break; } }
            if (strict && g_rb_from != 0xFFFFFFFFu) break;   // (taken by the next (loading) pass first)
            const auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration_cast<std::chrono::microseconds>(now - t0).count() >= wait_us) break;
            if (std::chrono::duration_cast<std::chrono::microseconds>(now - sent).count() >= 8000) { send_window(); sent = now; }
        }
        // a frame held LATE_MS or longer (or given up) for that player's word: told to it in the next packets (late_count)
        if (!ready || std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() >= LATE_MS) g_late[late_one].push_back(now_ms());
    }
    if (ready && g_adapt && !rbt && g_delivered > 0 && std::chrono::steady_clock::now() - g_quiet_t0 >= std::chrono::milliseconds(2500)) {
        // ahead of a player (see g_slack above): this frame is given up once
        for (auto& [m, q] : g_late) {
            if (late_count(m) < g_late_min || !ahead_of(m)) continue;   // (2 holds in 5 s, as for a longer lead: each hold is a pause, and one frame given up ends them)
            g_slips++; q.clear(); ready = false; missing = m; wreason = WR_SLIP;
            if (g_log || g_slips <= 4) std::fprintf(stderr, "[TTLOCK] frame %u: one frame given up (this copy ran ahead of %s)\n", g_F, mac_str(m).c_str());
            break;
        }
    }
    if (wreason >= 0) { if (ready) g_ww_short[wreason]++; else g_ww_held[wreason]++; }
    tt_wait_report();
    if (!ready) {
        g_waits++; g_quiet_t0 = std::chrono::steady_clock::now();
        if (rbt) ge_draw_net_icon(0, 1500, true);   // the lag spike icon (top-right): a rollback battle held a frame for a player's input
        if (missing != Mac{}) { const std::string n = psp_adhoc_peer_nick(missing.data()), who = n.empty() ? mac_str(missing).substr(12) : n; ge_draw_net_icon_blame(0, who.c_str()); dissidia_netspeed_held(who); }
        else ge_draw_net_icon_blame(0, nullptr);   // (the name under it, and the SLOW icon's count)
        if (!g_wait_since) { g_wait_since = g_delivered + 1; g_wait_t0 = std::chrono::steady_clock::now(); }
        else {
            const auto silent = std::chrono::steady_clock::now() - g_wait_t0;
            const int64_t silent_us = std::chrono::duration_cast<std::chrono::microseconds>(silent).count();
            // Who has been silent longest (the player the others wait for): the oldest last-heard time of the peers.
            std::string who_name; { uint8_t macs[16][6]; char nicks[16][32] = {}; const int n = psp_adhoc_group_macs(macs, nicks, 16); int64_t oldest = INT64_MAX;
                for (int i = 0; i < n && i < 16; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); auto it = g_remote.find(m); const int64_t h = it == g_remote.end() ? 0 : it->second.heard_us; if (h < oldest) { oldest = h; who_name = nicks[i]; } } }
            // Pause on disconnect (net_pause.cpp): the lock-step already holds every copy at this frame; the countdown shows, and the give-up time is its own
            // (default 30 s). Waiting for the host's roster keeps the plain time-out.
            const bool give_up = !roster ? (g_timeout_s > 0 && silent_us > static_cast<int64_t>(g_timeout_s * 1e6)) : !dissidia_net_pause_on_loss(g_F, silent_us, who_name.c_str());
            if (give_up) {
                // A peer that stops sending (left, crashed, long stall): treat it like the pad link does (comm_battle.cpp quit()): the battle
                // is quit for this machine and the game's own leave path takes it back to the lobby.
                if (!roster) std::fprintf(stderr, "[TTLOCK] frame %u: no roster from the host for %.0f s: this machine leaves the battle\n", g_F, g_timeout_s);
                else std::fprintf(stderr, "[TTLOCK] frame %u: nothing from %s for %.0f s: the peer has left, this machine leaves the battle\n", g_F, mac_str(missing).c_str(), silent_us / 1e6);
                if (!roster) psp_net_notice("link_end", 0, "No answer from the host for %.0f s. The battle ends.", g_timeout_s);
                wr(obj + OFF_FLAGS, rd(obj + OFF_FLAGS) | 4u);   // F_QUIT
                wr(obj + 12u, g_F);                               // quit frame
                g_wait_since = 0; g_running = false; g_leaving = true; g_leave_calls = 0; g_leave_forced = false; g_leave_gen = dissidia_tagteam_battle_gen();
                ctx->r[2] = 3; return;
            }
        }
        if (!g_wait_logged && g_waits > 0 && (g_waits % 300) == 0) { g_wait_logged = true; std::fprintf(stderr, "[TTLOCK] frame %u: still waiting for %s's input (%u waits so far)\n", g_F, mac_str(missing).c_str(), g_waits); }
        ctx->r[2] = 1; return;
    }
    g_wait_since = 0; g_wait_logged = false;
    dissidia_net_pause_frame(g_F);   // a delivered frame: an open pause ends here (net_pause.cpp)
    { const int64_t us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); g_pace5.add(us); g_pace.add(us); }
    // A forfeit announced for this frame (or an earlier one this machine only just heard of): applied here, before the frame's words are delivered, on every machine.
    for (const auto& [fm, ff] : g_forfeit_at) {
        if (g_F < ff || std::find(g_forfeit_done.begin(), g_forfeit_done.end(), fm) != g_forfeit_done.end()) continue;
        g_forfeit_done.push_back(fm);
        if (fm == g_me) {   // this player: the game's own leave path (as a lost peer), back to the room
            std::fprintf(stderr, "[TTPAUSE] frame %u: this player forfeits, the battle is left\n", g_F);
            psp_net_notice("link_end", 0, "You forfeited the match.");
            if (!ENV_HOT("PSPRECOMP_TTPAUSE_LEAVE_TEST")) wr(obj + OFF_FLAGS, rd(obj + OFF_FLAGS) | 4u);
            wr(obj + 12u, g_F);
            g_pm_state = 0; g_running = false; g_leaving = true; g_leave_calls = 0; g_leave_forced = false; g_leave_gen = dissidia_tagteam_battle_gen();
            ctx->r[2] = 3; return;
        }
        std::fprintf(stderr, "[TTPAUSE] frame %u: %s forfeits: his fighters are KO'd, his rows are used up\n", g_F, mac_str(fm).c_str());
        dissidia_tagteam_forfeit_apply(fm.data(), g_F);   // (reads his drivers at this frame first)
        for (int s = 0; s < MAX_STREAMS; s++) { Mac m; if (driver_at(s, g_F, &m) && m == fm) { std::vector<Sched>& v = g_streams[s].s; while (!v.empty() && v.back().from >= g_F) v.pop_back(); v.push_back({g_F, false, {}}); g_sched_forfeit.push_back({s, v.back()}); } }
    }
    g_hp0_start = dissidia_tagteam_slot_hp0(); g_frame_guessed = false; g_frame_wrong = false;
    for (int s = 0; s < MAX_STREAMS; s++) {
        Stream& st = g_streams[s]; if (!st.pad) continue;
        bool pr = false;
        Word w = stream_word(s, g_F, &pr);
        {   // test (PSPRECOMP_TTRB_MISPREDICT=<n>): on every n-th frame a remote player's REAL word is replaced by a wrong guess and the frame is re-simulated with the real one at
            // the next pass: rollbacks with corrected pads on fixed frames at no lag (a re-simulation that is not exact then splits the copies, NETSYNC / [FWDUMP] name the word)
            static const TestFrame tmp = test_frame("PSPRECOMP_TTRB_MISPREDICT"); const uint32_t mp = static_cast<uint32_t>(std::max(0l, tmp.at()));
            Mac m{};
            // (PSPRECOMP_TTRB_MISPREDICT_ONE=1: only on the roster host, an asymmetric rollback as real lag makes; PSPRECOMP_TTRB_MISPREDICT_DEPTH=<d>: the rollback is taken d frames later)
            static const bool one = ENV_HOT("PSPRECOMP_TTRB_MISPREDICT_ONE") != nullptr;
            static const bool mp_ko = ENV_HOT("PSPRECOMP_TTRB_MISPREDICT_KO") != nullptr;
            if (mp_ko && dissidia_tagteam_slot_hp0()) { static uint32_t told = 0xFFFFFFFFu; if (told != g_F * 8u + static_cast<uint32_t>(s)) { told = g_F * 8u + static_cast<uint32_t>(s); Mac dm{}; const bool drv = driver_at(s, g_F, &dm);
                std::fprintf(stderr, "[TTRB] test: MISPREDICT_KO window at frame %u stream %d: rbt %d outside %d host %d remote driver %d unsettled %d predict_ok %d (floor %u) depth ok %d\n", g_F, s, rbt, outside, dissidia_tagteam_roster_host(), drv && !(dm == g_me),
                             dissidia_tagteam_rb_unsettled(), dissidia_rb_predict_ok(g_rb_floor), g_rb_floor, g_F - g_rb_floor + mp_depth() < g_rb_max); } }
            // (PSPRECOMP_TTRB_MISPREDICT_INTRO=1: only in the frames around a call-in's intro line timers, and never in a frame delivered strictly for one: mp_rb_intro_replay)
            static const bool mp_intro = ENV_HOT("PSPRECOMP_TTRB_MISPREDICT_INTRO") != nullptr;
            if (mp && rbt && !outside && (!strict || predicted) && (tmp.rel ? g_F == mp : g_F % mp == 0) && (!mp_ko || dissidia_tagteam_slot_hp0()) && (!mp_intro || (dissidia_tagteam_rb_intro_window() && (!dissidia_tagteam_rb_intro_due() || predicted))) && (!one || dissidia_tagteam_roster_host()) && driver_at(s, g_F, &m) && !(m == g_me) && !dissidia_tagteam_rb_unsettled() && dissidia_rb_predict_ok(g_rb_floor) && g_F - g_rb_floor + mp_depth() < g_rb_max) {
                const Word guess = w ^ 0x4000u;   // (triangle: a guard / dodge press that was not there, or one that was missed)
                // (a frame that is already played on a guess - the word is late for real - gets the wrong guess too: the real word's arrival makes the rollback, at the real
                // depth; before, the test went quiet as soon as the copy ran on guesses: ttone4 same_lan, nothing after frame 497)
                const bool was_pr = pr;
                g_pred[g_F][m] = guess; w = guess; pr = true; if (!was_pr) g_mp_pend = std::min(g_mp_pend, g_F);
                g_frame_wrong = true;   // (test aids: this frame is known to be re-simulated with other words)
                static int n = 0; if (n++ < 20) std::fprintf(stderr, "[TTRB] test: frame %u stream %d played with %04X instead of the real word (re-simulated next pass)\n", g_F, s, guess);
            }
        }
        {   // test: once per battle a remote player's SELECT held with a bench place chosen is guessed as let go one
            // frame early, so the tag-in is asked in a guessed pass and the real word (still held) rolls it back: the
            // RP6's tag-in split of on demand.
            static const bool mpt = ENV_HOT("PSPRECOMP_TTRB_MISPREDICT_TAGIN") != nullptr; static uint32_t mpt_gen = ~0u;
            Mac m{};
            if (mpt && dissidia_tagteam_tmenu_sel(s) >= 0) { static int nl = 0; Mac dm{}; const bool drv = driver_at(s, g_F, &dm); if (nl++ < 12) std::fprintf(stderr, "[TTRB] test: MISPREDICT_TAGIN frame %u stream %d: rbt %d outside %d w %04X remote %d unsettled %d (%s) predict_ok %d depth ok %d | rb_battle %d standdown %d gate %d phase %u fight %d\n", g_F, s, rbt, outside, w, drv && !(dm == g_me), dissidia_tagteam_rb_unsettled(), dissidia_tagteam_rb_unsettled_why(), dissidia_rb_predict_ok(g_rb_floor), g_F - g_rb_floor + mp_depth() < g_rb_max, rb_battle(), g_standdown, dissidia_tagteam_rb_gate(), dissidia_rb_battle_phase(), dissidia_rb_fight_on()); }
            if (mpt && rbt && !outside && mpt_gen != dissidia_tagteam_battle_gen() && w && dissidia_tagteam_tmenu_sel(s) >= 0 && driver_at(s, g_F, &m) && !(m == g_me)
                && !dissidia_tagteam_rb_unsettled() && dissidia_rb_predict_ok(g_rb_floor) && g_F - g_rb_floor + mp_depth() < g_rb_max) {
                mpt_gen = dissidia_tagteam_battle_gen();
                const Word guess = 0; const bool was_pr = pr;   // (every button up: the packed word has no plain SELECT bit; the menu's own state says SELECT is held)
                g_pred[g_F][m] = guess; w = guess; pr = true; if (!was_pr) g_mp_pend = std::min(g_mp_pend, g_F);
                g_frame_wrong = true;
                std::fprintf(stderr, "[TTRB] test: frame %u stream %d: SELECT guessed let go one frame early (%04X instead of the real word)\n", g_F, s, guess);
            }
        }
        {   // test: once per rebuild a remote word is guessed wrong in the frames its finish is due, so the finish
            // comes in a guessed pass that the real word rolls back (10-copy z228_41 on demand).
            static const bool mpr = ENV_HOT("PSPRECOMP_TTRB_MISPREDICT_REBUILD") != nullptr;
            Mac m{};
            if (mpr && dissidia_tagteam_rebuild_pending()) { static int nl = 0; Mac dm{}; const bool drv = driver_at(s, g_F, &dm); if (nl++ < 40) std::fprintf(stderr, "[TTRB] test: MISPREDICT_REBUILD frame %u stream %d: rbt %d outside %d remote %d predict_ok %d depth ok %d\n", g_F, s, rbt, outside, drv && !(dm == g_me), dissidia_rb_predict_ok(g_rb_floor), g_F - g_rb_floor + mp_depth() < g_rb_max); }
            if (mpr && rbt && !outside && driver_at(s, g_F, &m) && !(m == g_me) && dissidia_rb_predict_ok(g_rb_floor)
                && g_F - g_rb_floor + mp_depth() < g_rb_max && dissidia_tagteam_rebuild_due_soon()) {
                const Word guess = w ^ 0x4000u; const bool was_pr = pr;
                g_pred[g_F][m] = guess; w = guess; pr = true; if (!was_pr) g_mp_pend = std::min(g_mp_pend, g_F);
                g_frame_wrong = true;
                std::fprintf(stderr, "[TTRB] test: frame %u stream %d: a guessed word where a rebuild's finish is due (MISPREDICT_REBUILD, %04X instead of the real word)\n", g_F, s, guess);
            }
        }
        if (pr) { g_rbt_predicted++; g_frame_guessed = true; }
        const bool out = dissidia_tagteam_stream_out(s); if (out) w = 0;
        g_used[g_F][s] = w; set_used_out(g_F, s, out);
        if (g_lat && w != st.last) std::fprintf(stderr, "[TTLAT] frame %u stream %d word %04X (was %04X)\n", g_F, s, w, st.last);
        st.last = w;
        write_pad(ctx, st.pad, w, s);
    }
    {   // test aid PSPRECOMP_TTLOCK_TESTDIP=<from s>:<to s>:<ms>: every delivered frame between those wall seconds of the battle costs <ms> more (a phone's dip)
        static const char* dip = ENV_HOT("PSPRECOMP_TTLOCK_TESTDIP"); static int64_t t0 = 0; static uint32_t gen = 0xFFFFFFFFu;
        if (dip) { if (gen != g_gen) { gen = g_gen; t0 = now_ms(); } int a = 0, b = 0, ms = 0; if (std::sscanf(dip, "%d:%d:%d", &a, &b, &ms) == 3) { const int64_t el = now_ms() - t0; if (el >= a * 1000ll && el < b * 1000ll) std::this_thread::sleep_for(std::chrono::milliseconds(ms)); } }
    }
    // the spectator publisher (spectate.cpp): the state in memory now (after frame g_F - 1) is confirmed when every earlier word is real and no re-simulation is pending
    if (rbt && g_F > 0) { rb_floor_update(); if (g_rb_floor >= g_F && g_rb_from == 0xFFFFFFFFu) dissidia_spectate_frame_confirmed(g_F - 1); }
    if (rbt && g_F > 0 && !trw_spec().empty()) { trw_note(g_F - 1); trw_flush(std::min(g_rb_floor, g_rb_from)); }   // (diagnostic TRACEW)
    // diagnostic PSPRECOMP_TTRB_POOLLOG=<file>: at every confirmed state, "frame" then per fighter the stack's hash;
    // two copies' files part at the frame the order did
    if (static FILE* pl = [] { const char* e = ENV_HOT("PSPRECOMP_TTRB_POOLLOG"); if (!e) return static_cast<FILE*>(nullptr); std::string f = e;   // ("%p" = the process id: several copies, one setting)
            if (const auto q = f.find("%p"); q != std::string::npos) f.replace(q, 2, std::to_string(getpid())); return std::fopen(f.c_str(), "w"); }(); pl && rbt && g_F > 0 && g_rb_floor >= g_F && g_rb_from == 0xFFFFFFFFu) {
        uint32_t f[8]; const int n = dissidia_tagteam_fighters(f, 8); std::fprintf(pl, "%u", g_F - 1);
        for (int i = 0; i < n; i++) { uint32_t h = 2166136261u; if (ok(f[i] - 0x2B40u, 0x84)) for (uint32_t o = 0; o < 0x84u; o += 4) h = (h ^ rd(f[i] - 0x2B40u + o)) * 16777619u; std::fprintf(pl, " %08X:%08X", f[i], h); }
        // and the projectile emitters (the check's `emitters`): the free stack's and the active list's slot numbers,
        // each active one's age / owner words
        if (const uint32_t P = rd(0x089D4918u); ok(P, 0x2684u)) {
            const auto slot = [&](uint32_t e) { return static_cast<int>(e >= P && e < P + 32u * 0x130u ? (e - P) / 0x130u : 99u); };
            const uint32_t n2 = rd(P + 0x2680u); std::fprintf(pl, " F%u:", n2); for (uint32_t i = 0; i < n2 && i < 32u; i++) std::fprintf(pl, "%d,", slot(rd(P + 0x2600u + 4u * i)));
            std::fprintf(pl, " A:"); uint32_t e = rd(0x09AFB890u); for (int i = 0; i < 32 && ok(e, 0x130u); i++) { std::fprintf(pl, "%d[%08X %08X %08X],", slot(e), rd(e), rd(e + 4u), rd(e + 0x10u)); e = rd(e + 0x120u); }
        }
        std::fputc('\n', pl); std::fflush(pl);
    }
    // diagnostic PSPRECOMP_TTRB_SNAP=<n>: every n-th frame whose state is confirmed here (as for the spectator) the
    // whole guest RAM 0x08800000..0x0A000000 goes into a ring of the last 32 (SNAP_RING); at the first NETSYNC mismatch
    // the ring is written to PSPRECOMP_TTRB_SNAP_DIR (default /tmp) as ttsnap_<pid>_<frame>.bin, so the two copies'
    // memory at the same confirmed frames can be diffed (tools/ttsnap_diff.py).
    if (static const int snap_n = [] { const char* e = ENV_HOT("PSPRECOMP_TTRB_SNAP"); return e ? std::max(1, std::atoi(e)) : 0; }(); snap_n && rbt && g_F > 0) {
        // (PSPRECOMP_TTRB_SNAP_HI=<hex end>: debug, a longer snapshot, e.g. 0BE00000 for the model pool / high RAM the effect instances live in; 56 MB a snapshot)
        constexpr uint32_t SLO = 0x08800000u; static const uint32_t SHI = [] { const char* e = ENV_HOT("PSPRECOMP_TTRB_SNAP_HI"); const uint32_t v = e ? static_cast<uint32_t>(std::strtoul(e, nullptr, 16)) : 0u;
            return v > 0x0A000000u && v <= 0x0BE00000u ? v : 0x0A000000u; }(); static bool flushed = false;
        // (every n-th frame, confirmed or not: a copy that runs ahead on guesses is rarely confirmed at a multiple of n; a later rollback over it drops it, snap_drop_from)
        if (!flushed && g_rb_from == 0xFFFFFFFFu && (g_F - 1) % static_cast<uint32_t>(snap_n) == 0 && g_F - 1 <= psp_netplay_first_mismatch()) {
            auto& b = g_snap[g_snap_at]; b.assign(g_ram + psp_off(SLO), g_ram + psp_off(SHI)); g_snap_f[g_snap_at] = g_F - 1; g_snap_at = (g_snap_at + 1) % SNAP_RING;
        }
        if (!flushed && psp_netplay_first_mismatch() != 0xFFFFFFFFu && g_rb_floor >= g_F) {   // (once every word up to now is real: no rollback can drop a snapshot after this)
            flushed = true;
            const char* dir = ENV_HOT("PSPRECOMP_TTRB_SNAP_DIR"); if (!dir) dir = "/tmp";
            for (int i = 0; i < SNAP_RING; i++) if (g_snap_f[i] != 0xFFFFFFFFu) {
                char fn[512]; std::snprintf(fn, sizeof fn, "%s/ttsnap_%d_%u.bin", dir, static_cast<int>(getpid()), g_snap_f[i]);
                if (FILE* f = std::fopen(fn, "wb")) { std::fwrite(g_snap[i].data(), 1, g_snap[i].size(), f); std::fclose(f); std::fprintf(stderr, "[TTSNAP] wrote %s (state after frame %u, first mismatch %u)\n", fn, g_snap_f[i], psp_netplay_first_mismatch()); }
            }
        }
    }
    psp_netplay_set_rb_owns_repair(rbt);
    if (rbt) dissidia_netplay_frame_delivered_rb(g_F); else dissidia_netplay_frame_delivered(g_F);
    reseed_fx(g_F);
    if (g_log2) {   // [TTSYNC2] every frame: what feeds each fighter's input path (pad words, controller, lock-block camera, camera manager slots), compare across machines
        uint32_t f[8]; const int n = dissidia_tagteam_fighters(f, 8); auto fl = [&](uint32_t a) { float v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; };
        auto hsh = [&](uint32_t a, uint32_t len) { uint32_t h = 2166136261u; for (uint32_t o = 0; o < len; o += 4) h = (h ^ rd(a + o)) * 16777619u; return h; };
        std::string line; char b[256];
        for (int i = 0; i < n; i++) {
            const uint32_t A = f[i], lb = rd(A + 0x5ACu), ct = rd(A + 0x5A0u), pad = ok(ct, 0x50) ? rd(ct + 0x40u) : 0u;
            std::snprintf(b, sizeof b, " | %08X p%.2f,%.2f,%.2f tgt%08X scr%d", A, fl(A + 0x80u), fl(A + 0x84u), fl(A + 0x88u), rd(A + 0x2FCu), static_cast<int16_t>(rd(A + 0x180u) & 0xFFFFu)); line += b;
            { const uint32_t br = rd(A + 0x5C4u); std::snprintf(b, sizeof b, " fg%08X,%08X,%08X br%u", rd(A + 0x380u), rd(A + 0x384u), rd(A + 0x388u), ok(br, 0x60) ? rd(br + 0x54u) : 99u); line += b; }   // module flag words + brain pad mode: the damage step's inputs
            if (ok(pad, 0x60)) { std::snprintf(b, sizeof b, " pad%08X,%08X,%08X,%08X st%.3f,%.3f", rd(pad + 64u), rd(pad + 68u), rd(pad + 72u), rd(pad + 76u), fl(pad + 0x54u), fl(pad + 0x58u)); line += b; }
            if (ok(ct, 0x50)) { std::snprintf(b, sizeof b, " ct%08X", hsh(ct, 0x50)); line += b; if (ENV_HOT("PSPRECOMP_TTLOCK_LOG2_RAW")) { line += " CT"; for (uint32_t o = 0; o < 0x50u; o += 4) { std::snprintf(b, sizeof b, ":%X", rd(ct + o)); line += b; } line += " PAD"; for (uint32_t o = 0; o < 0x60u; o += 4) { std::snprintf(b, sizeof b, ":%X", rd(pad + o)); line += b; } } }
            if (ok(lb, 0x400)) { std::snprintf(b, sizeof b, " lb%08X cam%08X +F8:%08X +FC:%08X", lb, hsh(lb + 0x180u, 0x140u), rd(lb + 0xF8u), rd(lb + 0xFCu)); line += b; }
        }
        const uint32_t mgr = dissidia_camera_manager();
        if (mgr) for (uint32_t k = 0; k < 8; k++) { const uint32_t s = mgr + 0x110u + 0x30u * k, lbk = rd(mgr + 0x6D0u + 4u * k); if (!lbk) continue;
            std::snprintf(b, sizeof b, " | cs%u e%.3f,%.3f,%.3f t%.3f,%.3f,%.3f", k, fl(s), fl(s + 4u), fl(s + 8u), fl(s + 0x10u), fl(s + 0x14u), fl(s + 0x18u)); line += b; }
        std::fprintf(stderr, "[TTSYNC2] frame %u pu%u ca%u rng%08X,%08X%s\n", g_F, g_pu_calls, g_ca_calls, rd(0x09AF84D0u), rd(0x09AFB89Cu), line.c_str());   // the two shared LCGs (gameplay / effects) g_pu_calls = g_ca_calls = 0;
    }
    if (g_log && g_F % 30 == 0) {   // every fighter (extras too) at the start of this frame: compare the machines' [TTSYNC] lines
        uint32_t f[8]; const int n = dissidia_tagteam_fighters(f, 8); uint32_t h = 2166136261u; std::string line; char b[96];
        for (int i = 0; i < n; i++) {
            const uint32_t st = rd(f[i] + 0x52Cu); const uint32_t hp = ok(st, 0x40) ? rd(st + 0xCu) : 0u;
            for (uint32_t v : {rd(f[i] + 0x80u), rd(f[i] + 0x84u), rd(f[i] + 0x88u), hp, rd(f[i] + 0x180u) & 0xFFFFu}) h = (h ^ v) * 16777619u;
            float x, z; std::memcpy(&x, g_ram + psp_off((f[i] + 0x80u)), 4); std::memcpy(&z, g_ram + psp_off((f[i] + 0x88u)), 4);
            std::snprintf(b, sizeof b, " [%.2f,%.2f hp %u sc %d]", x, z, hp, static_cast<int16_t>(rd(f[i] + 0x180u) & 0xFFFFu)); line += b;
        }
        std::fprintf(stderr, "[TTSYNC] frame %u n %d hash %08X rng %08X,%08X%s\n", g_F, n, h, rd(0x09AF84D0u), rd(0x09AFB89Cu), line.c_str());
    }
    for (LowHp& l : g_lowhp) if (!l.done && g_F >= l.frame) { l.done = true; l.frame = g_F; lowhp_apply(l, false); }   // (l.frame = the frame it really went in at: a re-simulation of that frame applies it again)
    if (rbt) {   // the desync check of a rollback battle looks at confirmed frames only: the state after frame f, once every word up to f is real (labelled f + 1 = the state at the start of frame f + 1, as the lock-step labels it)
        if (g_hash_next == 0) g_hash_next = g_F;
        const uint32_t lim = std::min(std::min(g_rb_floor, g_rb_from), g_mp_pend);
        std::vector<uint32_t> v;
        // (not once the battle has left phase 3: the frame that starts retail's finish runs each machine's own win /
        // lose presentation, and the lock-step check does not compare across the finish either.
        // PSPRECOMP_TTRB_HASH_FINISH=1: submitted anyway.)
        static const bool hash_finish = ENV_HOT("PSPRECOMP_TTRB_HASH_FINISH") != nullptr;
        const uint32_t bsp = rd(BATTLE_PTR); const bool fighting = hash_finish || !ok(bsp, 0x100) || rd(bsp + 72u) == 3u;
        while (fighting && g_hash_next < lim && g_hash_next < g_F) { const uint32_t f = g_hash_next++; if (dissidia_rb_vals(f, &v)) dissidia_netplay_submit_confirmed(f + 1, v.data(), static_cast<int>(v.size())); }
        // test aid PSPRECOMP_TTRB_USEDLOG=<file>: every frame's final words (as the game read them, after every
        // correction) when they leave the 64-frame window, "frame s:word ...": two copies' files differ at a frame = a
        // correction one copy never made (else the split is the simulation's)
        if (g_F > 64) { static FILE* ul = [] { const char* e = ENV_HOT("PSPRECOMP_TTRB_USEDLOG"); return e ? std::fopen(e, "w") : nullptr; }();
            if (ul) for (auto it = g_used.begin(); it != g_used.end() && it->first < g_F - 64; ++it) { std::fprintf(ul, "%u", it->first); for (int s = 0; s < MAX_STREAMS; s++) if (g_streams[s].pad) std::fprintf(ul, " %d:%08X", s, static_cast<unsigned>(it->second[s])); std::fputc('\n', ul); }
            if (ul) std::fflush(ul);
            g_pred.erase(g_pred.begin(), g_pred.lower_bound(g_F - 64)); g_used.erase(g_used.begin(), g_used.lower_bound(g_F - 64)); g_used_out.erase(g_used_out.begin(), g_used_out.lower_bound(g_F - 64)); }
    }
    {   // diagnostic (PSPRECOMP_TTRB_UPDCHK=1): a slot fighter's update counter (+0x324) moves by exactly 1 per delivered frame; anything else is logged with the waits and
        // loading-loop calls since the last delivery (an update outside a delivered frame is one a re-simulation never repeats)
        static const bool on = ENV_HOT("PSPRECOMP_TTRB_UPDCHK") != nullptr;
        static uint32_t last[2] = {}, lastF = 0, lastW = 0; static uint64_t lastRb = 0, lastOut = 0, outside_n = 0;
        if (outside) outside_n++;
        const uint32_t bs = rd(BATTLE_PTR);
        if (on && ok(bs, 0x100)) {
            static int total = 0;
            for (uint32_t k = 0; k < 2; k++) { const uint32_t a = rd(bs + 56u + 4u * k); const uint32_t v = ok(a, 0x400) ? rd(a + 0x324u) : 0u;
                if (last[k] && lastF + 1 == g_F && lastRb == g_rbt_rollbacks && v != last[k] + 1u && total < 200) { total++;
                    std::fprintf(stderr, "[UPDCHK] frame %u slot %u (%08X): +0x324 %u -> %u since frame %u (waits %u, loading-loop calls %llu, outside now %d)\n", g_F, k, a, last[k], v, lastF, g_waits - lastW, static_cast<unsigned long long>(outside_n - lastOut), outside ? 1 : 0); }
                last[k] = v; }
            lastF = g_F; lastW = g_waits; lastRb = g_rbt_rollbacks; lastOut = outside_n;
        }
    }
    if (g_mp_pend != 0xFFFFFFFFu && g_F >= g_mp_pend + mp_depth()) { g_rb_from = std::min(g_rb_from, g_mp_pend); g_mp_pend = 0xFFFFFFFFu; }   // (MISPREDICT test: the rollback is due now)
    if (const char* w = ENV_HOT("PSPRECOMP_TTRB_WATCH"); w && w[0] == 'x') {   // "x<extra index>:<hex offset>": the same on an extra (spawn order), armed when it appears, re-armed when its actor changes
        static uint32_t armed = 0; int xi = 0; unsigned off = 0;
        uint32_t xa[4] = {}, xf[4] = {}; const int nx = dissidia_tagteam_extra_actors(xa, xf, 4);
        if (std::sscanf(w + 1, "%d:%x", &xi, &off) == 2 && xi >= 0 && xi < nx && ok(xa[xi], 0x12D0) && xa[xi] + off != armed) {
            armed = xa[xi] + off; psp_mem_watch_set(armed); std::fprintf(stderr, "[TTRB] frame %u: memory watch on extra %d (%08X) +%X = %08X\n", g_F, xi, xa[xi], off, armed); }
    } else if (w && w[0] == '@') { if (g_F == 10) { const uint32_t a = static_cast<uint32_t>(std::strtoul(w + 1, nullptr, 16)); psp_mem_watch_set(a); std::fprintf(stderr, "[TTRB] frame %u: memory watch on %08X\n", g_F, a); } }   // "@<hex address>": a fixed address (overlay data)
    else if (g_F == 10) if (w) {   // diagnostic "<slot>:<hex offset>": a memory watch on that slot fighter's word ([MEM_WATCH] lines name the writer)
        int sl = 0; unsigned off = 0; const uint32_t bs = rd(BATTLE_PTR);
        // ("<slot>:<hex offset>>"<hex offset 2>": the word at offset 2 of the object the fighter's word at offset points to, e.g. 0:52C>14 = the status block's BRV)
        unsigned off2 = 0; const char* gt = std::strchr(w, '>'); const bool deref = gt && std::sscanf(gt + 1, "%x", &off2) == 1;
        if (std::sscanf(w, "%d:%x", &sl, &off) == 2 && ok(bs, 0x100)) { uint32_t a = rd(bs + 56u + 4u * static_cast<uint32_t>(sl & 1)) + off; if (deref) a = rd(a) + off2; psp_mem_watch_set(a); std::fprintf(stderr, "[TTRB] memory watch on slot %d +%X%s = %08X\n", sl, off, deref ? " (pointer)" : "", a); }
    }
    if (outside) { dissidia_rb_note_barrier(g_F + 1); static int n = 0; if (n++ < 20) std::fprintf(stderr, "[TTLOCK] frame %u delivered in lock step outside a root pass (a barrier)\n", g_F); }
    if (rbt && g_rbt_proper) rbt_time_sync();
    if (!outside && !dissidia_rb_resim_active()) catch_up();
    { static uint32_t lastF = 0; if (g_F + 20u < lastF && g_F > 20u) std::fprintf(stderr, "[TTLOCK] RSINV delivery of frame %u after frame %u (resim_end put back %u, in a replay %d)\n", g_F, lastF, g_F_real, dissidia_rb_resim_active() ? 1 : 0); lastF = g_F; }
    g_F++; g_delivered++;
    g_mem_watch_tag = g_F - 1;   // ([MEM_WATCH] lines: the frame this pass simulates; re-simulated ones carry bit 31)
    orb_digest(g_F - 1, 'p');
    wr(obj + OFF_FRAME, g_F);
    if (g_log && g_F % 300 == 0) {
        std::fprintf(stderr, "[TTLOCK] frame %u: lead %d, waits %u, peers:", g_F, static_cast<int>(g_seq - g_F), g_waits);
        for (auto& [m, r] : g_remote) std::fprintf(stderr, " %s@%u", mac_str(m).c_str(), r.newest);
        std::fprintf(stderr, "\n");
    }
    ctx->r[2] = 0;
}

// An extra's pad after its battle ended (only with PSPRECOMP_TTLOCK_STALEPAD_OLD=1): said once per stream, the checks look for it.
void stale_pad(int s) {
    if (!g_streams[s].gone) return;
    g_streams[s].gone = false; std::fprintf(stderr, "[TTLOCK] STALE PAD: stream %d's pad slot %08X is updated after its battle ended\n", s, g_streams[s].pad);
}
// The game updates its pad slots (edges, stick) in FUN_08871E24; the extras' slots get the same update right after slot 0's, so their
// input is seen at the same point of the frame as a slot fighter's.
// Split screen (offline): a local player's controller into a pad slot; +80 = 1 makes the slot's update read the SceCtrlData at +64 instead of the hardware.
void split_feed(uint32_t slot, int player) {
    uint32_t b = 0, a = 0x8080;
    if (player > 0) { psp_input_local_pad(player, &b, &a); b = dissidia_lock_pad(player, b); } else psp_ctrl_sample_now(&b, &a);   // player 1 on an extra: the main controller
    if (dissidia_tagteam_decided()) { b = 0; a = 0x8080; }   // a mate went on attacking behind the winner, his move's name over the result screen
    wr(slot + 80u, 1u); wr(slot + 68u, b); wr(slot + 72u, a & 0xFFFFu);
}
void pad_update_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    const uint32_t slot = static_cast<uint32_t>(ctx->r[4]);
    if (!g_running && slot == rd(PAD_SLOTS_PTR) + 0x60u) {
        static bool fed = false;
        if (const int p = dissidia_split_stream_player(1); p >= 0) { fed = true; split_feed(slot, p); }
        else if (fed) { fed = false; wr(slot + 80u, 0u); wr(slot + 68u, 0u); wr(slot + 72u, 0x8080u); }   // the battle is over: the game's again
    }
    // Split screen: the pad of player 1's seat (tagteam.cpp g_split_seat; somebody else may sit in it). The game opens the pause menu with this
    // one and reads the menu from it: START of every local player counts, and in the menu everybody's buttons.
    if (!g_running && slot == rd(PAD_SLOTS_PTR)) {
        // (Between the pause menu closing and the views coming back neither is up for a moment: the feed goes on, or a START still held would be let go and pressed again.)
        static bool fed0 = false; static int keep = 0, last = 0; const bool fight = dissidia_split_fight(); if (fight) { keep = 20; last = std::max(0, dissidia_split_stream_player(0)); } else if (keep > 0) keep--;
        const bool on = fight || (keep > 0 && !dissidia_tagteam_decided() && dissidia_split_stream_player(1) != -1); const int p = on ? last : 0;
        const bool paused = on && dissidia_split_paused(); uint32_t others = 0;
        for (int q = 0; on && q < 4; q++) if (q != p) { uint32_t b = 0, a = 0x8080; if (q > 0) psp_input_local_pad(q, &b, &a); else psp_ctrl_sample_now(&b, &a); others |= paused ? b & 0xFFFFu : b & 8u; }
        if (p > 0 || others) { fed0 = true; uint32_t b = 0, a = 0x8080; if (p > 0) { psp_input_local_pad(p, &b, &a); b = dissidia_lock_pad(p, b); } else psp_ctrl_sample_now(&b, &a);
            uint8_t lx = static_cast<uint8_t>(a & 255u), ly = static_cast<uint8_t>((a >> 8) & 255u); dissidia_input_turn_stick(&lx, &ly); a = lx | (static_cast<uint32_t>(ly) << 8);
            if (paused && p > 0) { uint32_t mb = 0, ma = 0x8080; psp_ctrl_sample_now(&mb, &ma); if (a == 0x8080u) a = ma & 0xFFFFu; }
            wr(slot + 80u, 1u); wr(slot + 68u, b | others); wr(slot + 72u, a & 0xFFFFu); }
        else if (fed0) { fed0 = false; wr(slot + 80u, 0u); wr(slot + 68u, 0u); wr(slot + 72u, 0x8080u); }
    }
    if (slot == rd(PAD_SLOTS_PTR)) g_pu_calls++;
    if (stale_update(slot)) { if (slot == rd(PAD_SLOTS_PTR)) for (int s = 2; s < MAX_STREAMS; s++) if (ok(g_streams[s].pad, 0x60)) stale_update(g_streams[s].pad); return; }
    g_orig_pad_update(rdram, ctx);
    const uint32_t slots = rd(PAD_SLOTS_PTR);
    if (slot != slots) return;
    for (int s = 2; s < MAX_STREAMS; s++) {
        const uint32_t p = g_streams[s].pad; if (!ok(p, 0x60)) continue;
        if (!g_running && g_streams[s].gen != dissidia_tagteam_battle_gen()) { g_streams[s].pad = g_streams[s].ctrl = 0; continue; }   // an earlier battle's extra
        if (stale_update(p)) continue;
        stale_pad(s);
        if (!g_running) if (const int pl = dissidia_split_stream_player(s); pl >= 0) split_feed(p, pl);
        if (g_padtest && !g_running) {   // single-player test: the extra mirrors the local pad
            Mac m; if (driver_at(s, 0, &m)) { const uint32_t buf = static_cast<uint32_t>(ctx->r[29]) - 64u; guest_call(ctx, g_ctrl_read, buf, 1); for (uint32_t o = 0; o < 16; o += 4) wr(p + 64u + o, rd(buf + o)); }
        }
        guest_call(ctx, g_orig_pad_update, p);
    }
}
// The game's controller objects (pad manager +192) are updated from their pad slots once per frame (FUN_08872D88); the human-driven
// extras' private controllers get the same update right after them.
void ctrl_all_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    g_ca_calls++;
    const bool stale = stale_update(0x00000001u);   // key 1: the game's own controllers (the extras' are keyed by their address below)
    if (!stale) { g_orig_ctrl_all(rdram, ctx); dissidia_start_note(rd(PAD_SLOTS_PTR) + 192u); }
    {   // test aid (multiplayer determinism): PSPRECOMP_TTX_SHOWN=<slot> marks only that camera slot's lock block as the one this machine SHOWS (+0x125), whatever the game chose:
        // machines that show different slots must still simulate the same (the shown byte is view state)
        static const char* sh = ENV_HOT("PSPRECOMP_TTX_SHOWN");
        const uint32_t mgr = sh ? dissidia_camera_manager() : 0u;
        if (mgr && g_running) for (uint32_t k = 0; k < 8; k++) { const uint32_t lb = rd(mgr + 0x6D0u + 4u * k); if (ok(lb, 0x200)) gw_b(g_ram, psp_off((lb + 0x125u))) = (k == static_cast<uint32_t>(std::atoi(sh))) ? 1 : 0; }
    }
    for (int s = 2; s < MAX_STREAMS; s++) if (ok(g_streams[s].ctrl, 0x50) && ok(g_streams[s].pad, 0x60) && !stale_update(g_streams[s].ctrl)) guest_call(ctx, g_ctrl_update, g_streams[s].ctrl);
}
}  // namespace
void dissidia_orb_digest(uint32_t frame, char kind) { orb_digest(frame, kind); }
void dissidia_orb_pass_end(uint32_t frame, char kind) { if (orbdig_level() >= 2) orb_watch(frame, kind, true); }   // rollback.cpp: after a pass (p live, r replayed)
// PSPRECOMP_ORBDIG: the spheres' hash for rollback.cpp's frame records (high word: every live sphere's 0x74 bytes + the third LCG, low word: state +
// position), logged as [ORBSTOOD] when a frame's state is final (comm_battle.cpp), so the copies' spheres compare on the states that stood.
void dissidia_orb_first(uint32_t frame, uint64_t orb) {   // the spheres after a live first pass (a same-pads replay must give the same [ORBSTOOD])
    static const bool on = ENV_HOT("PSPRECOMP_ORBDIG") != nullptr;
    if (on) std::fprintf(stderr, "[ORBFIRST] f%u all %08X pos %08X stop %u\n", frame, static_cast<uint32_t>(orb >> 32), static_cast<uint32_t>(orb), g_ram && ok(rd(0x08ABBDF8u), 0x200) ? (rd(rd(0x08ABBDF8u) + 0xD8u) >> 16) & 0xFFu : 0u);
}
uint64_t dissidia_orb_hash() {
    static const bool on = ENV_HOT("PSPRECOMP_ORBDIG") != nullptr;
    if (!on || !g_ram) return 0;
    const uint32_t mgr = rd(0x08ABBDF8u); if (!ok(mgr, 0x200)) return 0;
    const uint32_t pool = mgr + 0xDCu, base = rd(pool + 8u), cnt = rd(pool + 4u);
    auto fnv = [](uint32_t h, uint32_t w) { for (int i = 0; i < 4; i++) { h ^= (w >> (8 * i)) & 0xFFu; h *= 16777619u; } return h; };
    uint32_t ha = fnv(2166136261u, rd(0x09B6B824u)), hp = 2166136261u;
    for (uint32_t o = 0; o < 0x80u; o += 4) ha = fnv(ha, rd(pool + o));   // the pool header (lists, buckets, scan cursors) ...
    for (uint32_t o = 0; o < 0x38u; o += 4) ha = fnv(ha, rd(mgr + 0x16Cu + o));   // the EX Core manager's timers / counters
    ha = fnv(ha, rd(mgr + 0xD8u) & 0x00FFFFFFu);   // and the manager's enable / stop bytes (+0xDB, "Update ran", left out: it is cleared on every pass)
    if (ok(base, 4) && cnt > 0 && cnt <= 2048u && ok(base, cnt * 0x74u)) for (uint32_t i = 0; i < cnt; i++) {
        const uint32_t p = base + i * 0x74u; const uint32_t st = rd(p + 4u) & 0xFFFFu; if (st == 0) continue;
        ha = fnv(ha, i); for (uint32_t o = 0; o < 0x74u; o += 4) ha = fnv(ha, rd(p + o));
        hp = fnv(hp, i); hp = fnv(hp, st); for (uint32_t o = 8; o < 0x14u; o += 4) hp = fnv(hp, rd(p + o));
    }
    return (static_cast<uint64_t>(ha) << 32) | hp;
}   // rollback.cpp (1v1 passes)

namespace {
bool sched_j_on() { static const bool old = ENV_HOT("PSPRECOMP_TTRB_SCHEDJ_OLD") != nullptr; return !old && g_rbt_cfg && g_running; }
void sched_note(int stream) {
    if (!sched_j_on()) return;
    const Stream& st = g_streams[stream];
    g_sj.push_back({g_sj_seq++, stream, st.s, st.pad, st.ctrl, st.gen});
    while (g_sj.size() > 4096) g_sj.pop_front();   // (far older than any record a rollback can go back to)
}
void sched_revert(uint64_t seq) {   // take back every change made after the host state saved with `seq`
    if (!sched_j_on() || seq > g_sj_seq) return;
    int n = 0;
    static const bool pad_old = ENV_HOT("PSPRECOMP_TTRB_STREAMPAD_OLD") != nullptr;
    while (!g_sj.empty() && g_sj.back().seq >= seq) {
        SchedChange& c = g_sj.back(); Stream& st = g_streams[c.stream];
        st.s = std::move(c.before);
        if (st.pad != c.pad) { static int np = 0; if (np++ < 20) std::fprintf(stderr, "[TTRB] stream %d: pad slot %08X taken back (%08X before)%s\n", c.stream, st.pad, c.pad, pad_old ? ": kept (STREAMPAD_OLD)" : ""); }
        if (!pad_old) { st.pad = c.pad; st.ctrl = c.ctrl; st.gen = c.gen; }
        g_sj.pop_back(); n++;
    }
    g_sj_seq = seq;
    if (!n) return;
    for (const auto& [s, e] : g_sched_forfeit) { std::vector<Sched>& v = g_streams[s].s; while (!v.empty() && v.back().from >= e.from) v.pop_back(); v.push_back(e); }
    static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[TTRB] %d driver schedule change(s) taken back (host state of an earlier frame restored)\n", n);
}
}  // namespace

// ---- interface for tagteam.cpp ----
bool dissidia_ttnet_roster_all_acked() {   // the host: every member has the roster and the gear snapshot (a lone host: yes)
    uint8_t macs[16][6]; const int k = psp_adhoc_group_macs(macs, nullptr, 16);
    for (int i = 0; i < k && i < 16; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); if (std::find(g_roster_acked.begin(), g_roster_acked.end(), m) == g_roster_acked.end()) return false; }
    return !dissidia_tagteam_gear_pending();
}
std::string dissidia_ttnet_roster_ack_text() { char b[64]; std::snprintf(b, sizeof b, "roster %zu, gear %zu, gear sent %u, roster sent %u", g_roster_acked.size(), g_gear_acked.size(), g_gear_calls, g_roster_calls); return b; }
void dissidia_ttnet_roster_pump() { roster_step(); }   // the pre-battle VS page (the lock-step is not running yet): the host's roster goes out / comes in now, so the page can show the real line-up on every machine
bool dissidia_ttnet_running() { return g_running; }
// Tag rollback is configured (PSPRECOMP_TTROLLBACK on, i.e. Rollback netcode "All modes"): framerate.cpp keeps the slowest player's rate then (mixed rates split tag rollback).
bool dissidia_ttnet_rollback_cfg() { return g_rbt_cfg_base || g_rbt_cfg; }
// Our lock-step will run the tag battles of a group (the switch and the game functions; the same on every machine of the group).
bool dissidia_ttnet_enabled() { return g_enabled && g_orig_dispatch && g_pack && g_unpack && g_ctrl_read && g_orig_ctrl_all && g_ctrl_update; }
uint32_t dissidia_ttnet_frame() { return g_running ? g_F : 0; }
// A stream's driver from lock-step frame `from` on (nullptr = nobody: the AI). Decided from battle state, the same on every machine.
void dissidia_ttnet_set_driver(int stream, const uint8_t* mac, uint32_t from) {
    if (stream < 0 || stream >= MAX_STREAMS) return;
    Sched e{from, mac != nullptr, {}}; if (mac) std::memcpy(e.mac.data(), mac, 6);
    sched_note(stream);
    std::vector<Sched>& v = g_streams[stream].s;
    while (!v.empty() && v.back().from >= from) v.pop_back();
    v.push_back(e);
    std::fprintf(stderr, "[TTLOCK] stream %d driven by %s from frame %u%s\n", stream, mac ? mac_str(e.mac).c_str() : "the AI", from, mac && e.mac == g_me ? " (this machine)" : "");
}
// The pad slot (96 bytes, a copy of the game's) a tag extra's controller reads; stream = 2 + the extra's index.
void dissidia_ttnet_set_stream_pad(int stream, uint32_t slot, uint32_t ctrl) {
    if (stream < 2 || stream >= MAX_STREAMS) return;
    g_streams[stream].pad = slot; g_streams[stream].ctrl = ctrl; g_streams[stream].last = 0; g_streams[stream].gen = dissidia_tagteam_battle_gen(); g_streams[stream].gone = false;
    sched_note(stream);
    g_streams[stream].s.clear();
}
// The battle ends (or a new one is set up): the extras' pad slots and controllers go back to the heap with their fighters, so nothing may
// update them any more. They used to be updated until the next battle's lock-step started, through the menus and its loading: the
// auto-repeat timer landed in fighter 1 of the next match, by another amount on every copy (out of step at frame 0).
// PSPRECOMP_TTLOCK_STALEPAD_OLD=1: old.
void dissidia_ttnet_drop_extra_pads() {
    static const bool old = ENV_HOT("PSPRECOMP_TTLOCK_STALEPAD_OLD") != nullptr;
    for (int s = 2; s < MAX_STREAMS; s++) if (g_streams[s].pad) { if (old) g_streams[s].gone = true; else g_streams[s].pad = g_streams[s].ctrl = 0; }
}
// Does this machine drive the stream at frame f (camera / HUD follow the fighter it drives)?
bool dissidia_ttnet_local_drives(int stream, uint32_t f) { Mac m; return stream >= 0 && stream < MAX_STREAMS && driver_at(stream, f, &m) && m == g_me; }
bool dissidia_ttnet_padtest() { return g_padtest; }
// The stream's driver at frame f (first = its first schedule entry: who the battle started with). false = nobody (the AI / no input).
bool dissidia_ttnet_driver_mac(int stream, uint32_t f, bool first, uint8_t* mac) {
    if (stream < 0 || stream >= MAX_STREAMS) return false;
    if (first) { const std::vector<Sched>& v = g_streams[stream].s; if (v.empty() || !v[0].human) return false; std::memcpy(mac, v[0].mac.data(), 6); return true; }
    Mac m; if (!driver_at(stream, f, &m)) return false; std::memcpy(mac, m.data(), 6); return true;
}
void dissidia_ttnet_slot_rebuilt(int slot, int charId) { dissidia_netplay_note_rebuild(slot, g_F); std::fprintf(stderr, "[TTLOCK] slot %d rebuilt as char %d at lock-step frame %u\n", slot, charId, g_F); }
uint32_t dissidia_ttnet_object() { return g_obj; }
// The pause menu for the HUD: 0 closed, 1 menu (sel 0 Resume / 1 Forfeit), 2 forfeit confirm (sel 0 NO / 1 YES), 3 forfeit sent. This machine only (view).
int dissidia_ttnet_pause_menu(int* sel) { if (!g_running || g_pm_off) return 0; if (sel) *sel = g_pm_sel; return g_pm_state; }

// ---- the rollback engine's provider for tag battles (rollback.cpp P_* wrappers): N input streams, one word per driver per frame ----
bool dissidia_ttrb_coming() { return rb_battle() && !g_standdown; }   // (also while the battle's intro runs)
bool dissidia_ttrb_mode() { return dissidia_ttrb_coming() && dissidia_tagteam_rb_gate(); }
uint32_t dissidia_ttrb_frame() { return g_running ? g_F : 0xFFFFFFFFu; }
uint32_t dissidia_ttrb_settled() { return std::min(g_rb_floor, g_rb_from); }   // (rb_from: a correction not run yet)
bool dissidia_ttrb_take(uint32_t* from) {   // a late real word differed from the guess: the frame to re-simulate from (once)
    hold_promote();
    if (g_rb_from == 0xFFFFFFFFu) return false;
    snap_drop_from(g_rb_from); *from = g_rb_from; g_rb_from = 0xFFFFFFFFu; g_rbt_rollbacks++;
    if (g_F >= *from + 6) ge_draw_net_icon(0, 1500, true);   // a correction of 6+ frames shows: the lag spike icon
    return true;
}
// A slot fighter fell in the frame running now, live or re-simulated (tagteam.cpp overchk_hook)
bool dissidia_ttrb_ko_this_frame() { return g_running && !g_hp0_start && dissidia_tagteam_slot_hp0(); }
bool dissidia_ttrb_frame_guessed() { return g_frame_guessed; }
bool dissidia_ttrb_frame_wrong() { return g_frame_wrong; }
// The pass running now has only real words, and every frame before it too (rollback tag battles; true when rollback is
// off). Once the decision is confirmed and the lock step stood down (g_standdown: every word before the deciding frame
// real; from there every fighter gets an empty word on every machine, by rule), nothing is guessed any more: confirmed.
bool dissidia_ttrb_pass_confirmed() {
    if (!g_rbt_cfg || !g_running || g_standdown) return true;
    rb_floor_update();
    static const bool pend_old = ENV_HOT("PSPRECOMP_TTRB_CONFIRM_PENDING_OLD") != nullptr;
    if (!pend_old && ((g_tagin_hold != 0xFFFFFFFFu && g_tagin_hold + 1 < g_F) || (g_rb_from != 0xFFFFFFFFu && g_rb_from + 1 < g_F))) return false;
    if (g_mp_pend != 0xFFFFFFFFu && g_mp_pend < g_F) return false;   // (MISPREDICT test aids: a wrong guess whose rollback is not due yet stands for a word still late)
    return !g_frame_guessed && g_rb_floor + 1 >= g_F;
}
// (tagteam.cpp TAGIN_HOLD) a deferred tag-in is held in the pass delivering frame f
void dissidia_ttnet_tagin_hold(uint32_t f) { g_tagin_hold = std::min(g_tagin_hold, f); }
bool dissidia_ttrb_pads_changed(bool clear) { const bool c = g_pads_changed; if (clear) g_pads_changed = false; return c; }
void dissidia_fxrec_flags(const char* when);
void dissidia_ttrb_resim_begin() { dissidia_fxrec_flags("resim begin"); dissidia_input_heading_save(); g_F_real = g_F; g_age_real = dissidia_battle_age(); }
// A re-simulated frame: the words of every stream (real if they are here by now, else guessed again), as delivered the first time; the frame number and the battle clock as
// they were then (the tag machinery reads them).
namespace {
void lowhp_apply(const LowHp& l, bool resim) {
    const uint32_t bs = rd(BATTLE_PTR), a = ok(bs, 0x100) ? rd(bs + 56 + 4 * l.slot) : 0, st = ok(a, 0x12D0) ? rd(a + 0x52Cu) : 0;
    if (ok(st, 0x40)) { { static const char* hq = ENV_HOT("PSPRECOMP_TTNET_LOWHP_HP"); wr(st + 0xCu, hq ? static_cast<uint32_t>(std::atoi(hq)) : 1u); } std::fprintf(stderr, "[TTNET] LOWHP: slot %u fighter %08X live HP set at lock-step frame %u%s\n", l.slot, a, g_F, resim ? " (re-simulated)" : ""); }
}
}  // namespace
void dissidia_netplay_ls_set(uint32_t frame);   // netplay.cpp
void dissidia_ttrb_resim_pre(recomp_context* ctx, uint32_t f) {
    g_F = f;
    { static const bool fxl = ENV_HOT("PSPRECOMP_FXREC_LOG") != nullptr; if (fxl) std::fprintf(stderr, "[FXREC] resim f%u\n", f); }   // (netplay.cpp fxrec: a replay drops the log from f on)
    g_mem_watch_tag = f | 0x80000000u;
    orb_digest(f, 'r');
    dissidia_netplay_ls_set(f);   // (the frame being simulated: what the delivery set; the KOLIST aid keys on it)
    for (const LowHp& l : g_lowhp) if (l.done && l.frame == f) lowhp_apply(l, true);   // (test aid: a rollback across its frame undid the HP write and never redid it: the copy lost the scripted KO)
    dissidia_battle_age_set(f ? static_cast<float>(f - 1) * 2.0f : 0.f);
    g_hp0_start = dissidia_tagteam_slot_hp0(); g_frame_guessed = false; g_frame_wrong = false;
    for (int s = 0; s < MAX_STREAMS; s++) {
        Stream& st = g_streams[s]; if (!st.pad) continue;
        bool pr = false;
        Word w = stream_word(s, f, &pr);
        if (pr) g_frame_guessed = true;
        const bool out = dissidia_tagteam_stream_out(s); if (out) w = 0;   // (as the delivery does: a player who is out in FFA spectating drives nothing)
        auto& u = g_used[f]; if (u[s] != w) g_pads_changed = true; u[s] = w; set_used_out(f, s, out);
        st.last = w;
        write_pad(ctx, st.pad, w, s);
    }
    reseed_fx(f);
    g_rbt_frames++;
    // The live delivery of frame f ends with g_F = f + 1 (and the net object's frame word), before the battle's tasks
    // of the pass run; a re-simulated pass runs only those tasks, so it must see the same: the tag machinery stamps its
    // events with dissidia_ttnet_frame() (a KO's "stream driven by the AI from frame g_F", the hit-frame counter).
    static const bool f_old = ENV_HOT("PSPRECOMP_TTRB_RESIM_F_OLD") != nullptr;
    if (!f_old) { g_F = f + 1; wr(g_obj + OFF_FRAME, g_F); }
}
void dissidia_tagteam_resim_frame_end();   // tagteam.cpp: the break rules' end-of-frame step, which the game's frame end runs in a live pass
// the clock the next frame starts with, as the live frame end sets it (framerate.cpp LSAGE: lock-step frame x 2): the
// host record of a re-simulated frame held 2 ticks less than its first pass's (the next resim_pre set it right, so only
// the record saw it, but it hid real differences).
void dissidia_ttrb_resim_post(uint32_t f) { dissidia_tagteam_resim_frame_end(); g_F = f + 1; wr(g_obj + OFF_FRAME, g_F); trw_note(f);
    static const bool age_old = ENV_HOT("PSPRECOMP_ROLLBACK_AGE_OLD") != nullptr; if (!age_old) dissidia_battle_age_set(static_cast<float>(f) * 2.0f); }
void dissidia_tagteam_test_brvlast();   // tagteam.cpp (test aid PSPRECOMP_TTRB_TEST_BRVLAST)
void dissidia_ttrb_resim_end() { dissidia_fxrec_flags("resim end"); dissidia_tagteam_test_brvlast(); dissidia_input_heading_restore(); dissidia_netplay_ls_set(g_F_real ? g_F_real - 1 : 0); g_F = g_F_real; wr(g_obj + OFF_FRAME, g_F); dissidia_battle_age_set(g_age_real); }
void dissidia_ttrb_stats(uint64_t* rollbacks, uint64_t* frames, uint64_t* predicted) { *rollbacks = g_rbt_rollbacks; *frames = g_rbt_frames; *predicted = g_rbt_predicted; }
// resync (rollback.cpp): the other players ask the host (roster host) for its memory
bool dissidia_ttrb_rs_take(uint32_t* id) { rb_receive(); if (g_rs_frame == 0xFFFFFFFFu) return false; if ((g_rs_frame & 0x7FFFFFFFu) + 2 >= g_F) return false; /* (waits until the records after its frame are done, as dissidia_comm_rs_take) */ *id = g_rs_frame; g_rs_frame = 0xFFFFFFFFu; g_rs_busy = true; return true; }   // (a non-host's request; the host answers from the messages)
bool dissidia_ttrb_rs_host() { return dissidia_tagteam_roster_host(); }
uint32_t dissidia_ttrb_noguess_frame() { return g_noguess_F; }
// Were all frames a..b (b - a < 64) delivered with guesses allowed? (unknown frames: no)
bool dissidia_ttrb_guessable(uint32_t a, uint32_t b) { if (b < a || b - a >= 64) return false; for (uint32_t f = a; f <= b; f++) if (g_noguess_ring[f & 63] != f) return false; return true; }
// The copies are known to be split: a check differed with the host within the last second (checks run every 10 frames), or a resync is due or running.
bool dissidia_ttrb_rs_mismatch() { return now_ms() - g_mm_host_ms < 1000; }   // a check differed with the host just now
bool dissidia_ttrb_rs_split() { return g_rs_frame != 0xFFFFFFFFu || g_rs_busy || dissidia_ttrb_rs_mismatch(); }
void dissidia_ttrb_rs_request(uint32_t frame) { if (!dissidia_tagteam_roster_host() && g_rs_frame == 0xFFFFFFFFu && !g_rs_busy) g_rs_frame = frame; }
void dissidia_ttrb_rs_send(const uint8_t* to, const uint8_t* data, size_t len) {
    if (len + 3 > 0x1000) return;
    std::vector<uint8_t> b{'R', 'B', 1}; b.insert(b.end(), data, data + len);
    if (to) { psp_adhoc_side_send(to, CH_RB, b.data(), static_cast<int>(b.size())); return; }
    uint8_t macs[16][6]; const int k = psp_adhoc_group_macs(macs, nullptr, 16);
    for (int i = 0; i < k && i < 16; i++) psp_adhoc_side_send(macs[i], CH_RB, b.data(), static_cast<int>(b.size()));
}
bool dissidia_ttrb_rs_poll(std::vector<uint8_t>* out, uint8_t from[6]) {
    if (g_rs_in.empty()) rb_receive();
    if (g_rs_in.empty()) return false;
    *out = std::move(g_rs_in.front().second); std::memcpy(from, g_rs_in.front().first.data(), 6); g_rs_in.pop_front();
    return true;
}
void dissidia_ttrb_rs_finish(uint32_t frame, bool ok) {
    g_rs_frame = 0xFFFFFFFFu; g_rs_busy = false; g_rs_in.clear();
    if (frame == 0xFFFFFFFFu) { g_rs_last_ms = now_ms() + (ok ? -1500 : 2500); return; }   // (nothing changed: no wait after a learning pass / "nothing to patch", 4 s after a failure)
    g_rs_ignore = g_hash_next; g_rs_last_ms = now_ms();   // the reports of the frames up to here were about the state just replaced
    { PspNetMismatch ev; while (psp_netplay_take_mismatch(&ev)) {} }
}
uint32_t dissidia_ttrb_sig() { return dissidia_tagteam_rb_sig(); }
uint32_t dissidia_ttrb_unsaved_sig() { return dissidia_tagteam_rb_unsaved_sig(); }
// [the tag machinery's bytes][u64 the schedule journal's sequence number]
void dissidia_ttrb_host_save(std::vector<uint8_t>* out) {
    dissidia_tagteam_rb_host_save(out);
    const size_t at = out->size(); out->resize(at + 8); std::memcpy(out->data() + at, &g_sj_seq, 8);
}
void dissidia_ttrb_host_load(const std::vector<uint8_t>& in) {
    if (in.size() < 8) { dissidia_tagteam_rb_host_load(in); return; }
    uint64_t seq; std::memcpy(&seq, in.data() + in.size() - 8, 8);
    dissidia_tagteam_rb_host_load(std::vector<uint8_t>(in.begin(), in.end() - 8));
    sched_revert(seq);
}

void dissidia_ttnet_install(uint8_t* rdram) {
    g_ram = rdram;
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK")) g_enabled = std::atoi(e) != 0;
    g_log = ENV_HOT("PSPRECOMP_TTLOCK_LOG") != nullptr;
    g_padtest = ENV_HOT("PSPRECOMP_TTLOCK_PADTEST") != nullptr;
    g_lat = ENV_HOT("PSPRECOMP_TTLOCK_LAT") != nullptr;
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_TIMEOUT")) g_timeout_s = std::atof(e);
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_SHORTWAIT_MS")) g_shortwait_us = std::clamp(std::atoi(e), 0, 100) * 1000ll;
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_ADAPT")) g_adapt = e[0] && e[0] != '0';
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_SHRINK_MIN")) g_shrink_min = std::clamp(std::atoi(e), 1, 250);
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_SHORTEN")) g_shorten = e[0] && e[0] != '0';
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_SHRINK_S")) g_shrink_s = std::clamp(std::atoi(e), 1, 120);
    g_shrink_cur = g_shrink_s;
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_PROBE")) g_probe = !(e[0] == '0');
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_BOUND")) g_bound_ok = !(e[0] == '0');
    if (const char* e = ENV_HOT("PSPRECOMP_TTLOCK_LATE_MIN")) g_late_min = std::clamp(std::atoi(e), 1, 1000);
    g_log2 = ENV_HOT("PSPRECOMP_TTLOCK_LOG2") != nullptr;
    if (const char* e = std::getenv("PSPRECOMP_ROLLBACK")) if (e[0] == '0') g_rbt_cfg = false;
    if (const char* e = ENV_HOT("PSPRECOMP_TTROLLBACK")) g_rbt_cfg = e[0] != '0';
    if (const char* e = std::getenv("PSPRECOMP_ROLLBACK")) if (e[0] == '0') g_rbt_cfg = false;
    g_rbt_cfg_base = g_rbt_cfg;
    if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_MAX")) g_rb_max = static_cast<uint32_t>(std::clamp(std::atoi(e), 1, 30));
    if (const char* e = ENV_HOT("PSPRECOMP_ROLLBACK_DELAY")) g_rb_delay = static_cast<uint32_t>(std::clamp(std::atoi(e), 0, 8));
    g_pm_off = ENV_HOT("PSPRECOMP_TTPAUSE_OFF") != nullptr;
    g_heading_old = ENV_HOT("PSPRECOMP_TTLOCK_HEADING_OLD") != nullptr;
    g_padevery = ENV_HOT("PSPRECOMP_TTLOCK_PADEVERY") != nullptr;
    if (const char* e = ENV_HOT("PSPRECOMP_TTNET_LOWHP")) { for (const char* q = e; q && *q;) { unsigned sl = 0, fr = 0; if (std::sscanf(q, "%u:%u", &sl, &fr) == 2) g_lowhp.push_back({sl, fr, false}); q = std::strchr(q, ','); if (q) q++; } }
    g_orig_dispatch = psp_dispatch_probe_lookup(NET_DISPATCH);
    g_orig_pad_update = psp_dispatch_probe_lookup(PAD_UPDATE);
    g_orig_ctrl_all = psp_dispatch_probe_lookup(CTRL_UPDATE_ALL); g_ctrl_update = psp_dispatch_probe_lookup(CTRL_UPDATE);
    g_pack = psp_dispatch_probe_lookup(NET_PACK); g_unpack = psp_dispatch_probe_lookup(NET_UNPACK); g_ctrl_read = psp_dispatch_probe_lookup(CTRL_READ);
    if (!g_orig_dispatch || !g_orig_pad_update || !g_pack || !g_unpack || !g_ctrl_read || !g_orig_ctrl_all || !g_ctrl_update) { std::fprintf(stderr, "[TTLOCK] lock-step functions not found: the game's own lock-step stays\n"); return; }
    psp_dispatch_register(NET_DISPATCH, dispatch_hook);
    if ((g_orig_link_check = psp_dispatch_probe_lookup(0x08907C0Cu))) psp_dispatch_register(0x08907C0Cu, link_check_hook);
    psp_dispatch_register(PAD_UPDATE, pad_update_hook);
    psp_dispatch_register(CTRL_UPDATE_ALL, ctrl_all_hook);
}
