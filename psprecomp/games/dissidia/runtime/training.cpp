// games/dissidia/runtime/training.cpp - Training mode (Battle Mode > Training), a standalone mode that has nothing to do with the tag team code.
//
// Menu: menu_settings.cpp adds a "Training" row under the Battle Mode list; confirming it sets dissidia_training_set(true) and lets the game start
// Quick Battle (1-on-1): the retail Player Select (LOOK / SET), opponent and stage pages and the retail 1v1 battle. Everything here is the layer on
// top of that battle, active only while the flag is set, the battle overlay runs, the battle is a Quick Battle (bs+0x4C == 4), no tag team battle is on
// and the session is not online:
//   - no KO end: a lethal HP hit is capped at HP - 1 (the HP step FUN_08AEFF40 runs with extra HP, as the tag code's KO hold did), a fighter whose HP is
//     nearly gone is refilled; "Infinite" keeps the HP full;
//   - the options panel (Select while the retail pause menu is up) sets CPU action (normal AI / stand / guard), CPU recovery and guard after hitstun,
//     HP, Bravery, EX and assist gauges, summon, hit info, cancel windows, Jecht timing, frame data, hitboxes, input history, quick reset and
//     "reset positions"; the pause menu's own rows (Retry / Leave ...) are the way out;
//   - the overlay: the last Bravery / HP hit and the last move's frame data at the top left, the input history on the right, dodge / dash cancel lamps
//     under you, the hit / hurt / guard spheres over the fighters.
// PSPRECOMP_TRAINING=1 (+ PSPRECOMP_TRAINING_OPTS="v0,v1,...", option ids as in kRows) turns it on without the menu (test aid); PSPRECOMP_TRAINING_OFF=1: no
// Training row, never active. PSPRECOMP_TRAINING_ANYMODE=1: also in battle modes other than Quick Battle (old: Story Mode fights after a Training fight
// ran with the Training options, user 9 Dec).
#include <algorithm>
#include <atomic>
#include <mutex>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "menu_layer.h"
#include "tagteam_hud.h"
#include "psp_ge_draw.h"
#include "psp_memory.h"
#include "psp_runtime.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"

extern FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_menu_lookup(uint32_t vaddr);
bool dissidia_tagteam_menu_mode_on();   // tagteam_menu.cpp: a tag team battle was chosen in the menus
bool psp_adhoc_in_session();
int dissidia_fighter_char_id(uint32_t actor);   // framerate.cpp
std::string dissidia_move_name(uint8_t* rdram, uint32_t actor, uint32_t rec);   // spectate.cpp: the record's in-game ability name
void dissidia_menu_style_list(const std::string& title, const std::string& sub, const std::vector<std::pair<std::string, std::string>>& rows, int sel, const std::string& help, const std::string& footer);   // tagteam_menu.cpp (the menu style)
void dissidia_menu_style_clear();
void dissidia_menu_play_se(uint8_t* rdram, recomp_context* ctx, int id);   // tagteam_menu.cpp

namespace {

using dissidia::LayerColor;
uint8_t* g_ram = nullptr; recomp_context* g_ctx = nullptr;
uint32_t rd(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
uint32_t rdh(uint32_t a) { return static_cast<uint32_t>(g_ram[psp_off(a)]) | (static_cast<uint32_t>(g_ram[psp_off((a + 1))]) << 8); }
uint8_t rdb(uint32_t a) { return g_ram[psp_off(a)]; }
void wr(uint32_t a, uint32_t v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
float rdf(uint32_t a) { float v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
void wrf(uint32_t a, float v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
bool ok(uint32_t a, uint32_t n) { return psp_guest_user_ok(a, n); }

constexpr uint32_t HP_STEP = 0x08AEFF40u;     // battle overlay: the HP damage step (a1 = message: +0 the victim, +4 -> (+0 the attacker))
constexpr uint32_t PAUSE_OPEN = 0x08B1DE34u;  // battle overlay: opens the pause list
constexpr uint32_t PLACE = 0x088359A8u;       // EBOOT: place an actor (a0 = actor, a1 = vec4, a2 = 1)
constexpr uint32_t PLAY_SCRIPT = 0x0882FA10u; // EBOOT: play a script on the motion controller (a0 = actor + 0x130, a1 = script, a2 = 0)
constexpr uint32_t SET_STATE = 0x08834C10u;   // EBOOT: fighter state change (a0 = actor, a1 = state id, a2 = arg) (docs/battle-engine/states.md)
constexpr uint32_t START_FALL = 0x08834900u;  // EBOOT: free fall from rest (state 1)
constexpr uint32_t AIRBORNE = 0x088374B0u;    // EBOOT: airborne predicate (v0)
constexpr uint32_t DODGE_GROUND = 0x08A56A5Cu; // battle overlay: dodge back / neutral (turns to the target, state 5, script 400) (FUN_08B2D84C's no-stick choice)
constexpr uint32_t DODGE_AIR = 0x08A54CD0u;    // battle overlay: air dodge (state 8, script 440)
constexpr uint32_t START_BLOCK = 0x08A5B2B4u; // battle overlay: block, script 470 ground / 471 air, state 0x15 (what R does)
constexpr uint32_t OVL_BASE = 0x089DD4C0u;    // (its word = the resident overlay id: 1 = battle, 2 = menu)
constexpr uint32_t BS_PTR = 0x089D6A10u;      // the battle scene object bs; bs+0x4C = battle mode (3 Story, 4 Quick Battle; docs/battle-engine/modes.md)
constexpr uint32_t BTN_SELECT = 0x1u, BTN_START = 0x8u, BTN_UP = 0x10u, BTN_RIGHT = 0x20u, BTN_DOWN = 0x40u, BTN_LEFT = 0x80u, BTN_L = 0x100u, BTN_R = 0x200u,
                   BTN_TRIANGLE = 0x1000u, BTN_CIRCLE = 0x2000u, BTN_CROSS = 0x4000u, BTN_SQUARE = 0x8000u;
constexpr int JECHT_CHAR = 20;

enum Opt { O_CPU, O_HP_YOU, O_HP_CPU, O_BRV_YOU, O_BRV_CPU, O_EX, O_ASSIST, O_SUMMON, O_INFO, O_RECOVER, O_STUNGUARD, O_CANCEL, O_JECHT, O_FRAMES, O_HITBOX, O_INPUTS, O_QRESET, O_DODGESPD, O_AIRREC, O_COUNT };   // (new rows go at the end: PSPRECOMP_TRAINING_OPTS keeps its order; panel_ids() places them)
struct Row { const char* label; int n; const char* vals[5]; const char* help; };
const Row kRows[O_COUNT] = {
    {"CPU ACTION", 4, {"Normal AI", "Stand", "Guard", "Dodge"}, "What the opponent does. Normal AI: fights as usual (strength is set on the opponent page). Stand: does nothing. Guard: blocks whenever it can. Dodge: dodges your attacks (see DODGE SPEED)."},
    {"YOUR HP", 2, {"Refill at 0", "Infinite"}, "Refill at 0: your HP refills instead of you being KO'd. Infinite: your HP never drops."},
    {"CPU HP", 2, {"Refill at 0", "Infinite"}, "Refill at 0: the opponent's HP refills instead of a KO. Infinite: their HP never drops."},
    {"YOUR BRV", 5, {"Normal", "Base value", "0", "3000", "9999"}, "Your Bravery. Normal: as in a real fight. Base value: kept at your starting Bravery. 0 / 3000 / 9999: fixed at that value."},
    {"CPU BRV", 5, {"Normal", "Base value", "0", "3000", "9999"}, "The opponent's Bravery. Normal: as in a real fight. Base value: kept at their starting Bravery. 0: always in Break. 3000 / 9999: fixed at that value."},
    {"EX GAUGE", 2, {"Normal", "Always full"}, "Always full: your EX gauge stays full, so you can enter EX Mode at any time."},
    {"ASSIST GAUGE", 2, {"Normal", "Always full"}, "Always full: your assist gauge stays full, so you can call your assist again right away."},
    {"SUMMON", 2, {"Normal", "Always ready"}, "Always ready: your summon can be used again right after each use."},
    {"HIT INFO", 2, {"Off", "On"}, "Top left: the Bravery and HP damage of the last hit. Pause to see who hit whom and how often HP was refilled."},
    {"CPU RECOVERY", 3, {"Game", "Human", "Fastest"}, "How soon the opponent moves again after a hit, once the game allows it. Game: the hit animation plays out in full. Human: after a short, human reaction time. Fastest: on the first possible frame."},
    {"CPU AFTER HITSTUN", 3, {"Nothing", "Guard", "Dodge"}, "What the opponent does the moment a hit lets them act. Nothing. Guard: blocks. Dodge: dodges. Shows whether your combo or string has gaps."},
    {"CANCEL WINDOWS", 3, {"Off", "You", "Both"}, "During an attack, lamps under the fighter light up while it can be cancelled into a dodge (R + Cross) or a dash (R + Triangle). Both: the opponent's lamps too."},
    {"JECHT TIMING", 2, {"Off", "On"}, "Jecht only: the screen edge flashes green when the next timed press opens, and each press is rated GOOD, TOO EARLY or TOO LATE."},
    {"FRAME DATA", 2, {"Off", "On"}, "Top left: your last attack's startup, total length and advantage on hit or guard. Pause for the full breakdown. Frames are 1/60 s."},
    {"HITBOXES", 3, {"Off", "Attacks", "Attacks + body"}, "Shows hit spheres. Red: attacks and projectiles while they can hit. Yellow: guard. Attacks + body: also the blue spheres where a fighter can be hit."},
    {"INPUT HISTORY", 2, {"Off", "On"}, "Right side: your recent stick directions and buttons, with how many frames (1/60 s) each was held."},
    {"QUICK RESET", 2, {"Off", "Select"}, "Select: press Select during the fight to put both fighters back at their starting spots."},
    {"DODGE SPEED", 4, {"Perfect", "Fast", "Human", "Slow"}, "How fast the opponent dodges. Perfect: just before each hit comes out. Fast / Human / Slow: about 0.13 / 0.3 / 0.6 s after your attack starts, so quick attacks can land."},
    {"CPU AIR RECOVERY", 4, {"Off", "Slow", "Human", "Fastest"}, "When knocked flying, the opponent presses Cross to recover in mid-air, as a player can. Off: never. Slow / Human / Fastest: about 0.6 / 0.25 / 0 s into the fall. Hits that land before then are true combos."},
};
constexpr int ROW_RESET = O_COUNT;   // the panel's last row: RESET POSITIONS

bool g_chosen = false, g_env_done = false;
int g_opt[O_COUNT] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 2, 2};   // CPU RECOVERY Human, DODGE SPEED Human, CPU AIR RECOVERY Human
std::atomic<uint32_t> g_raw{0};
std::atomic<int64_t> g_panel_beat{0};   // steady ms of the last panel draw: the pad filter lets go of a panel nobody draws
std::atomic<bool> g_panel{false}, g_battle_seen{false}, g_fight_on{false}, g_reset_req{false};
std::atomic<int> g_inject_cross{0};   // after choosing the row: one Cross for the retail list (the confirm that chose it was consumed)
int g_row = 0; uint32_t g_prev_pad = 0; bool g_panel_clear = false;
bool g_paused = false, g_hooked = false; uint32_t g_pc = 0;
bool g_spots_ok = false; float g_spot[2][3] = {};
int g_brv_prev[2] = {-1, -1}; int g_refills = 0;
struct Hit { std::string who; int n = 0; bool have = false; uint64_t seq = 0; } g_hit_brv, g_hit_hp; uint64_t g_hit_seq = 0;   // seq: which one came last
FuncPtr g_prev_hp = nullptr, g_prev_pause = nullptr; FuncPtr g_orig_hp = nullptr, g_orig_pause = nullptr;
uint32_t g_you = 0, g_cpu = 0;   // this fight's fighters (frame end)
float g_last_age = -1.f;          // the fight's age at the last gameplay tick seen
std::map<uint32_t, int> g_startup;   // CPU ACTION Dodge: the first hit tick seen for each of your moves (action record)
// projectile hitboxes (add_bullets): {bullet, frame last updated}; the frame counts running frames only
std::mutex g_bul_mu; std::vector<std::pair<uint32_t, uint32_t>> g_bullets;   // {bullet, frame last updated}
std::atomic<uint32_t> g_bul_frame{0};
uint32_t g_rng = 0x9E3779B9u;
int rnd(int lo, int hi) { g_rng = g_rng * 1664525u + 1013904223u; return lo + static_cast<int>((g_rng >> 8) % static_cast<uint32_t>(hi - lo + 1)); }   // reaction delays
float g_clock = 0.f;              // Training's own fight clock: the age's forward steps only (the age restarts after a pause, a summon / assist cut-in)

bool env_on() {
    if (!g_env_done) { g_env_done = true;
        if (std::getenv("PSPRECOMP_TRAINING")) { g_chosen = true; if (const char* o = std::getenv("PSPRECOMP_TRAINING_OPTS")) { const char* q = o; for (int i = 0; i < O_COUNT && *q; i++) { g_opt[i] = std::atoi(q); const char* c = std::strchr(q, ','); if (!c) break; q = c + 1; } } } }
    return g_chosen;
}
bool battle_overlay() { return g_ram && rd(OVL_BASE) == 1; }
// The battle mode (docs/battle-engine/modes.md): Training is a Quick Battle (4). Story Mode (3), Arcade (10) ... never get the Training layer, even if the
// flag outlived the Training fight (user 9 Dec: "going to training mode then story mode made the opponents use training mode settings").
bool quick_battle() {
    static const bool any = std::getenv("PSPRECOMP_TRAINING_ANYMODE") != nullptr;
    if (any) return true;
    const uint32_t bs = rd(BS_PTR);
    return ok(bs, 0x50) && rd(bs + 0x4Cu) == 4u;
}
bool active() {
    static const bool off = std::getenv("PSPRECOMP_TRAINING_OFF") != nullptr;
    return !off && env_on() && g_ram && battle_overlay() && quick_battle() && !dissidia_tagteam_menu_mode_on() && !psp_adhoc_in_session();
}
bool is_cpu(uint32_t a) { const uint32_t br = rd(a + 0x5C4u); return ok(br, 0x60) && static_cast<int32_t>(rd(br + 0x54u)) == 0; }
int cpu_index(const uint32_t f[4]) { for (int i = 0; i < 4; i++) if (f[i] && ok(f[i], 0x12D0) && is_cpu(f[i])) return i; return -1; }
int hp_eff(uint32_t a) { const uint32_t st = rd(a + 0x52Cu); if (!ok(st, 0x40)) return 0; const int32_t d = static_cast<int32_t>(rd(st + 0x8u)); return static_cast<int32_t>(rd(st + 0xCu)) - (d > 0 ? d : 0); }
void refill(uint32_t a) { const uint32_t st = rd(a + 0x52Cu); if (!ok(st, 0x40)) return; wr(st + 0xCu, rd(a + 0x10B0u)); wr(st + 0x8u, 0); wr(st + 0x20u, 0); wr(st + 0x0u, rd(st + 0x0u) & 0xFFFFu); }
int script_of(uint32_t a) { return static_cast<int16_t>(rd(a + 0x180u) & 0xFFFFu); }

// ---- fighter flags (the per-tick flag block actor+0x190.., set by the move's timeline events; docs/moves-and-events.md, archive/event-ops A / D / K) ----
bool in_action(uint32_t a) { return (rd(a + 0x380u) & 8u) != 0; }                                   // FUN_088377C0
bool can_act(uint32_t a) { return (rdb(a + 0x190u) & 1u) || (rdb(a + 0x193u) & 1u); }              // 0x0005 / 0x041E (act now)
bool in_reaction(uint32_t a) { const int s = script_of(a); return s >= 500 && s <= 798; }           // FUN_08838074: a hit reaction
bool blocking(uint32_t a) { const int s = script_of(a); return s == 470 || s == 471 || (rd(a + 0x384u) & 0x20000u); }   // FUN_08837310
// The dodge gate FUN_08B3A5BC: in an action only with 0x0028 / 0x0059 (+0x194 bit 4), 0x041E (+0x193 bit 1) or +0x384 0x40 / 0x80; out of one with can_act.
bool dodge_open(uint32_t a) { return in_action(a) ? ((rdb(a + 0x194u) & 4u) || (rdb(a + 0x193u) & 1u) || (rd(a + 0x384u) & 0xC0u)) : (rdb(a + 0x190u) & 1u); }
// The dash gates FUN_08B2FBCC / FUN_08B305E8: 0x016C's dash-cancel bit (+0x197 0x40), or 0x041E / 0x0158 (+0x193 bit 1); out of an action with can_act.
bool dash_open(uint32_t a) { return (rdb(a + 0x197u) & 0x40u) || (rdb(a + 0x193u) & 1u) || (!in_action(a) && (rdb(a + 0x190u) & 1u)); }
// The block gate FUN_08837B9C: (can_act or +0x198 bit 2) and not already blocking, or a guard just stopped a hit (+0x384 0x40000) out of an action.
bool block_gate(uint32_t a) { return (((rdb(a + 0x190u) & 1u) || (rdb(a + 0x198u) & 2u)) && !blocking(a)) || ((rd(a + 0x384u) & 0x40000u) && !in_action(a)); }

// Calls a game function with a0 .. a2 on a scratch stack (the frame end runs between game ticks; the context is put back).
FuncPtr lookup(uint32_t addr) { FuncPtr f = addr >= OVL_BASE ? dissidia_ovl_battle_lookup(addr) : nullptr; if (!f) f = psp_dispatch_probe_lookup(addr); return f; }
uint32_t call(uint32_t addr, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0) {
    FuncPtr fn = lookup(addr); if (!fn || !g_ctx) return 0;
    const recomp_context saved = *g_ctx; const uint32_t sp0 = static_cast<uint32_t>(g_ctx->r[29]); g_ctx->r[29] = static_cast<int32_t>(sp0 - 0x100u);
    g_ctx->f[12] = 0.f; g_ctx->f[13] = 0.f;
    g_ctx->r[4] = static_cast<int32_t>(a0); g_ctx->r[5] = static_cast<int32_t>(a1); g_ctx->r[6] = static_cast<int32_t>(a2);
    fn(g_ram, g_ctx); const uint32_t v0 = static_cast<uint32_t>(g_ctx->r[2]); *g_ctx = saved; return v0;
}

// The HP damage step: nothing is lethal (the retail KO latch is inside this step); the damage is capped at HP - 1 and booked for the overlay.
void hp_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram; g_ctx = ctx;
    const uint32_t m = static_cast<uint32_t>(ctx->r[5]);
    const uint32_t a = ok(m, 8) ? rd(m) : 0u, st = ok(a, 0x12D0) ? rd(a + 0x52Cu) : 0u;
    if (!active() || !ok(st, 0x40)) { g_orig_hp(rdram, ctx); return; }
    const int hp0 = static_cast<int>(rd(st + 0xCu)), pd0 = static_cast<int>(rd(st + 0x8u));
    wr(st + 0xCu, static_cast<uint32_t>(hp0 + 1000000));
    g_orig_hp(rdram, ctx);
    wr(st + 0xCu, static_cast<uint32_t>(hp0));
    const int taken = static_cast<int>(rd(st + 0x8u));
    if (taken >= hp0) { const uint32_t keep = static_cast<uint32_t>(hp0 > 1 ? hp0 - 1 : 0); wr(st + 0x8u, keep); wr(st + 0x20u, keep); wr(st + 0x0u, (rd(st + 0x0u) & 0xFFFFu) | (keep << 16)); }
    const int dmg = std::min(taken, hp0) - std::max(pd0, 0);
    if (dmg > 0) { g_hit_hp.who = is_cpu(a) ? "YOU > CPU" : "CPU > YOU"; g_hit_hp.n = dmg; g_hit_hp.have = true; g_hit_hp.seq = ++g_hit_seq; }
}
void pause_hook(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram; g_ctx = ctx;
    if (active()) { g_paused = true; g_pc = static_cast<uint32_t>(ctx->r[4]); std::fprintf(stderr, "[TRAIN] pause opened (control %08X, battle time %.2f retry %u)\n", g_pc, rdf(rd(BS_PTR) + 0x60u), rd(rd(BS_PTR) + 0x64u)); }
    g_orig_pause(rdram, ctx);
}
// The hooks sit on battle overlay addresses (one hook per address; the tag team code installs its own when a tag battle starts): installed when a Training battle runs and taken
// out (the previous entry back) when it is over.
void hooks_install() {
    if (g_hooked) return;
    g_orig_hp = dissidia_ovl_battle_lookup(HP_STEP); g_orig_pause = dissidia_ovl_battle_lookup(PAUSE_OPEN);
    if (!g_orig_hp || !g_orig_pause) { std::fprintf(stderr, "[TRAIN] battle functions not found\n"); return; }
    g_prev_hp = psp_dispatch_probe_lookup(HP_STEP); g_prev_pause = psp_dispatch_probe_lookup(PAUSE_OPEN);
    psp_dispatch_register(HP_STEP, hp_hook); psp_dispatch_register(PAUSE_OPEN, pause_hook);
    g_hooked = true; std::fprintf(stderr, "[TRAIN] hooks installed\n");
}
void hooks_remove() {
    if (!g_hooked) return;
    if (g_prev_hp) psp_dispatch_register(HP_STEP, g_prev_hp); else psp_dispatch_register(HP_STEP, g_orig_hp);
    if (g_prev_pause) psp_dispatch_register(PAUSE_OPEN, g_prev_pause); else psp_dispatch_register(PAUSE_OPEN, g_orig_pause);
    g_hooked = false; std::fprintf(stderr, "[TRAIN] hooks removed\n");
}

// ---- options panel: rows shown (Jecht's row only when you play Jecht), at most kVisible at once ----
constexpr int kVisible = 11;   // rows 40 + 16 * i: the 12th would sit under the help box (gs_footer, y 222)
std::vector<int> panel_ids() {
    std::vector<int> v;
    const bool jecht = g_you && dissidia_fighter_char_id(g_you) == JECHT_CHAR;
    // grouped (9 Dec, user: "group the CPU settings together"): the CPU, then you, then the displays, then the resets. The ids keep their order
    // (PSPRECOMP_TRAINING_OPTS and the saved values follow the enum, not the panel). PSPRECOMP_TRAINING_ROWS_OLD=1: enum order.
    static const bool old = std::getenv("PSPRECOMP_TRAINING_ROWS_OLD") != nullptr;
    static const int kOrder[] = { O_CPU, O_DODGESPD, O_RECOVER, O_AIRREC, O_STUNGUARD, O_HP_CPU, O_BRV_CPU,
                                  O_HP_YOU, O_BRV_YOU, O_EX, O_ASSIST, O_SUMMON,
                                  O_INFO, O_FRAMES, O_CANCEL, O_HITBOX, O_INPUTS, O_JECHT, O_QRESET };
    static_assert(sizeof(kOrder) / sizeof(kOrder[0]) == O_COUNT, "every option once");
    for (int k = 0; k < O_COUNT; k++) {
        const int i = old ? k : kOrder[k];
        if ((i == O_JECHT && !jecht) || (i == O_DODGESPD && g_opt[O_CPU] != 3)) continue;   // DODGE SPEED only while CPU ACTION is Dodge
        if (old && i == O_DODGESPD) continue;
        v.push_back(i);
        if (old && i == O_CPU && g_opt[O_CPU] == 3) v.push_back(O_DODGESPD);
    }
    v.push_back(ROW_RESET);
    return v;
}

// ---- frame data of your last move (ages are battle ticks: 1/60 s; with 30 Hz logic a gameplay frame is 2 of them) ----
struct Move {
    bool on = false, done = false;
    uint32_t rec = 0; float t0 = 0.f;
    int first = -1, last = -1, active = 0, free_at = -1, dodge_at = -1, dash_at = -1;
    bool hit = false, guarded = false;
    float free_age = -1.f;   // battle age when you could act again
    float cpu_free_age = -1.f; bool adv_done = false; int adv = 0;
};
Move g_mv, g_shown;   // the move running, the last finished one (what the overlay shows)
// one of the owner's projectiles has its hit object out (bullet +104 owner, +256 hit object): spells count as active for the frame data
bool bullet_hit_out(uint32_t owner) {
    static const bool old = std::getenv("PSPRECOMP_TRAINING_BULLETS_OLD") != nullptr;
    if (old) return false;
    std::lock_guard<std::mutex> lk(g_bul_mu);
    const uint32_t f = g_bul_frame.load();
    for (const auto& b : g_bullets) if (f - b.second <= 1u && ok(b.first, 0x110) && rd(b.first + 104u) == owner && ok(rd(b.first + 256u), 0xD0)) return true;
    return false;
}
void move_tick(uint32_t H, uint32_t C, float age, float dt) {
    const bool inact = in_action(H);
    const uint32_t rec = rd(H + 0x101Cu);
    // a new action: another record (a chain step is a new action: FUN_08B382B8 puts its record at +0x101C), or the same move pressed again (an action
    // starting after the last one ended; before, a repeat of the same move was never counted: PSPRECOMP_TRAINING_REPEAT_OLD=1)
    static bool prev_inact = false; static const bool repeat_old = std::getenv("PSPRECOMP_TRAINING_REPEAT_OLD") != nullptr;
    const bool restart = !repeat_old && inact && !prev_inact && g_mv.on && g_mv.done;
    prev_inact = inact;
    if (inact && (!g_mv.on || rec != g_mv.rec || restart)) {
        if (g_mv.on && !g_mv.done) { if (g_mv.free_at < 0) g_mv.free_at = static_cast<int>(age - g_mv.t0); g_mv.done = true; g_mv.free_age = age; g_shown = g_mv; }
        g_mv = Move(); g_mv.on = true; g_mv.rec = rec; g_mv.t0 = age;
    }
    {   // PSPRECOMP_TRAINING_LOG=1: the fields the frame data is read from, every tick
        static const bool lg = std::getenv("PSPRECOMP_TRAINING_LOG") != nullptr;
        if (lg) { const uint32_t set = rd(H + 0x48Cu); std::fprintf(stderr, "[TRAINLOG] age %.0f scr %d 380 %08X rec %08X hitset %d 190 %02X%02X%02X%02X%02X%02X%02X%02X cpu scr %d\n", age, script_of(H), rd(H + 0x380u), rec,
            ok(set, 12) ? static_cast<int>(rdh(set + 4u)) : -1, rdb(H + 0x190u), rdb(H + 0x191u), rdb(H + 0x192u), rdb(H + 0x193u), rdb(H + 0x194u), rdb(H + 0x195u), rdb(H + 0x196u), rdb(H + 0x197u), C ? script_of(C) : -1); }
    }
    if (!g_mv.on) return;
    const int t = static_cast<int>(age - g_mv.t0);
    if (!g_mv.done) {
        const uint32_t set = rd(H + 0x48Cu);   // the kind-4 (hit) volume set: holds only the spheres active this tick (docs/archive/hit-contact)
        if ((ok(set, 12) && rdh(set + 4u) > 0) || bullet_hit_out(H)) { if (g_mv.first < 0) g_mv.first = t; g_mv.last = t; g_mv.active += static_cast<int>(dt); }
        if (g_mv.dodge_at < 0 && inact && dodge_open(H)) g_mv.dodge_at = t;
        if (g_mv.dash_at < 0 && inact && dash_open(H)) g_mv.dash_at = t;
        if (rd(H + 0x380u) & 0x100u) g_mv.hit = true;                          // "my hit landed" (FUN_08838734)
        if (C && blocking(C) && (rd(C + 0x384u) & 0x40000u)) g_mv.guarded = true;   // his guard volume stopped an attack
        if (!inact || (rdb(H + 0x190u) & 1u) || (rdb(H + 0x193u) & 1u)) {     // free again: out of the action, or can_act / act now
            g_mv.free_at = t; g_mv.done = true; g_mv.free_age = age;
            if (g_mv.first >= 0) g_startup[g_mv.rec] = g_mv.first;
            std::fprintf(stderr, "[TRAIN] move %08X '%s': first %d last %d active %d free %d dodge %d dash %d hit %d guarded %d\n", g_mv.rec, dissidia_move_name(g_ram, H, g_mv.rec).c_str(), g_mv.first, g_mv.last, g_mv.active, g_mv.free_at, g_mv.dodge_at, g_mv.dash_at, g_mv.hit, g_mv.guarded);
        }
    }
    // frame advantage: who of the two can act first after the move connected (hit or guard)
    if (g_mv.done && (g_mv.hit || g_mv.guarded) && !g_mv.adv_done && C) {
        const bool cfree = !in_reaction(C) && (!in_action(C) || can_act(C) || (rd(C + 0x384u) & 0x40000u));
        if (cfree && g_mv.cpu_free_age < 0.f) g_mv.cpu_free_age = age;
        if (g_mv.cpu_free_age >= 0.f) { g_mv.adv = static_cast<int>(g_mv.cpu_free_age - g_mv.free_age); g_mv.adv_done = true; }
        else if (age - g_mv.free_age > 360.f) g_mv.adv_done = true;   // (6 s: no answer)
    }
    if (g_mv.done) g_shown = g_mv;
}
std::vector<std::string> frame_lines() {
    std::vector<std::string> v;
    const Move& m = g_shown;
    if (!m.on) { v.push_back("FRAMES  -"); return v; }
    char b[96];
    if (m.first >= 0) std::snprintf(b, sizeof b, "HIT ON f%d   ACTIVE %df", m.first + 1, m.active); else std::snprintf(b, sizeof b, "NO HIT VOLUME");
    v.push_back(b);
    if (m.done) {
        const int rec = m.first >= 0 ? std::max(0, m.free_at - (m.last + 2)) : m.free_at;
        std::snprintf(b, sizeof b, "RECOVERY %df   TOTAL %df", rec, m.free_at); v.push_back(b);
    } else v.push_back("RECOVERY ...");
    if (m.hit || m.guarded) {
        if (m.adv_done && m.cpu_free_age >= 0.f) std::snprintf(b, sizeof b, "ON %s  %+df", m.guarded ? "GUARD" : "HIT", m.adv);
        else std::snprintf(b, sizeof b, "ON %s  ...", m.guarded ? "GUARD" : "HIT");
        v.push_back(b);
    }
    std::string c = "CANCEL  DODGE ";
    c += m.dodge_at >= 0 ? "f" + std::to_string(m.dodge_at + 1) : "-";
    c += "  DASH ";
    c += m.dash_at >= 0 ? "f" + std::to_string(m.dash_at + 1) : "-";
    v.push_back(c);
    return v;
}

// the unpaused HUD: the last move in one line (startup, total, advantage)
std::string frame_short() {
    const Move& m = g_shown;
    if (!m.on) return std::string();
    char b[96]; std::string v;
    if (m.first >= 0) { std::snprintf(b, sizeof b, "STARTUP %df", m.first + 1); v = b; }
    if (m.done) { std::snprintf(b, sizeof b, "%sTOTAL %df", v.empty() ? "" : "   ", m.free_at); v += b; }
    if ((m.hit || m.guarded) && m.adv_done && m.cpu_free_age >= 0.f) { std::snprintf(b, sizeof b, "   %s %+df", m.guarded ? "GUARD" : "HIT", m.adv); v += b; }
    return v;
}

// ---- input history (right side): one row per change of stick direction / buttons, with the 1/60 s it lasted ----
struct InRow { int dir = 5; uint32_t btn = 0; int frames = 0; };
std::vector<InRow> g_hist;   // newest first
constexpr uint32_t HIST_BTNS = BTN_CROSS | BTN_CIRCLE | BTN_SQUARE | BTN_TRIANGLE | BTN_L | BTN_R | BTN_START | BTN_SELECT;
int stick_dir(uint32_t buttons, uint32_t analog) {   // numpad notation: 8 up, 2 down, 4 left, 6 right, 5 neutral
    int dx = static_cast<int>(analog & 255u) - 128, dy = static_cast<int>((analog >> 8) & 255u) - 128;
    if (buttons & BTN_LEFT) dx = -127;
    if (buttons & BTN_RIGHT) dx = 127;
    if (buttons & BTN_UP) dy = -127;
    if (buttons & BTN_DOWN) dy = 127;
    if (dx * dx + dy * dy < 48 * 48) return 5;
    const float ang = std::atan2(static_cast<float>(-dy), static_cast<float>(dx));   // 0 = right, counter-clockwise
    const int oct = static_cast<int>(std::lround(ang / 0.785398f + 8.f)) % 8;   // 0 R, 1 UR, 2 U, 3 UL, 4 L, 5 DL, 6 D, 7 DR
    static const int kNum[8] = {6, 9, 8, 7, 4, 1, 2, 3};
    return kNum[oct];
}
void hist_tick(float dt) {
    uint32_t b = 0, a = 0x8080; psp_ctrl_last_sample(&b, &a);
    b |= g_raw.load(std::memory_order_relaxed);
    const InRow now{stick_dir(b, a), b & HIST_BTNS, 0};
    if (g_hist.empty() || g_hist.front().dir != now.dir || g_hist.front().btn != now.btn) { g_hist.insert(g_hist.begin(), now); if (g_hist.size() > 20) g_hist.pop_back(); }
    g_hist.front().frames += static_cast<int>(dt);
}

// ---- CPU recovery / guard after hitstun: on the first tick his hit reaction lets him act ----
bool g_cpu_was_react = false;
// may the CPU dodge now: not in a hit reaction, and out of an action, or its can_act / act-now / dodge-cancel window open (what the dodge gate FUN_08B3A5BC reads)
bool dodging(uint32_t C) { const int sc = script_of(C); return sc == 400 || sc == 410 || sc == 440 || sc == 460; }   // the dodge motions (states 5..8)
// The game's dodge gate FUN_08B3A5BC (docs/archive/event-ops/B.md): yes at once with +0x194 bit 4 (dodge_cancel) or +0x193 bit 1 (act now); otherwise no in a
// hit reaction (scripts 500..798), and else dodge_open (in an action: +0x384 0x40 / 0x80; out of one: can_act). 9 Dec, user: "dodges that cannot be performed
// in-game is not helpful": before, any moment out of an action passed (a fall with no control too) and a reaction's can_act tick (+0x190) did as well.
// PSPRECOMP_TRAINING_DODGEGATE_OLD=1: the old test.
bool game_dodge_ok(uint32_t C) {
    if ((rdb(C + 0x194u) & 4u) || (rdb(C + 0x193u) & 1u)) return true;
    return !in_reaction(C) && dodge_open(C);
}
bool may_dodge(uint32_t C) {
    static const bool old = std::getenv("PSPRECOMP_TRAINING_DODGEGATE_OLD") != nullptr;
    if (old) return !in_reaction(C) && !dodging(C) && (!in_action(C) || can_act(C) || dodge_open(C));
    return !dodging(C) && game_dodge_ok(C);
}
void dodge_now(uint32_t C) { call(call(AIRBORNE, C) ? DODGE_AIR : DODGE_GROUND, C); }
// CPU AFTER HITSTUN: Guard (1) blocks, Dodge (2) dodges; in_react: called on the reaction's own can_act tick (the reaction script still running)
bool after_hitstun(uint32_t C, bool in_react, const char* why) {
    const int from = script_of(C);
    if (g_opt[O_STUNGUARD] == 1 && block_gate(C)) { call(START_BLOCK, C); std::fprintf(stderr, "[TRAIN] CPU guards after hitstun%s (from script %d to %d)\n", why, from, script_of(C)); return true; }
    if (g_opt[O_STUNGUARD] == 2 && may_dodge(C)) { dodge_now(C); std::fprintf(stderr, "[TRAIN] CPU dodges after hitstun%s (from script %d to %d)\n", why, from, script_of(C)); return true; }
    return false;
}
void cpu_tick(uint32_t C) {
    const bool react = in_reaction(C);
    if (static const bool cl = std::getenv("PSPRECOMP_TRAINING_CPULOG") != nullptr; cl) {   // per tick: the CPU's script, state, flag bytes +0x190.., airborne
        const uint32_t st = rd(C + 0x3A4u);
        std::fprintf(stderr, "[TRAINCPU] clk %.0f scr %d state %d 190 %02X %02X %02X %02X %02X %02X %02X %02X 380 %08X 384 %08X air %d\n", g_clock, script_of(C), ok(st, 4) ? static_cast<int>(rd(st)) : -1,
                     rdb(C + 0x190u), rdb(C + 0x191u), rdb(C + 0x192u), rdb(C + 0x193u), rdb(C + 0x194u), rdb(C + 0x195u), rdb(C + 0x196u), rdb(C + 0x197u), rd(C + 0x380u), rd(C + 0x384u), call(AIRBORNE, C) ? 1 : 0);
    }
    // In the air the game gives no control back until the fighter lands (a stagger 561: state 23 for ~9 ticks, then the plain fall state 1 with the
    // reaction script still running until the landing). Fastest: once the reaction is down to the plain fall (its stun part is over), the CPU is put
    // in the normal fall (script 101, can_act open), as the game does itself after a launch (551 -> 101); with Guard after hitstun he then blocks on
    // the next tick the block gate allows. PSPRECOMP_TRAINING_AIRREC_OLD=1: only when the game opens can_act (not in the air).
    static const bool airrec_old = std::getenv("PSPRECOMP_TRAINING_AIRREC") == nullptr;   // 9 Dec: off (the game gives no control there); PSPRECOMP_TRAINING_AIRREC=1 = the forced air recovery
    static int guard_after_fall = 0;
    // a reaction the game ended by itself without a can_act tick in it (a launch 550 / 551 -> the fall 101 in the air): Guard after hitstun blocks then too
    if (g_opt[O_STUNGUARD] && g_cpu_was_react && !react && guard_after_fall == 0) guard_after_fall = 60;   // 9 Dec: 12 ran out during a long landing (102)
    if (guard_after_fall > 0) {
        guard_after_fall--;
        if (!in_reaction(C) && !blocking(C) && after_hitstun(C, false, ", airborne exit")) guard_after_fall = 0;
    }
    // CPU RECOVERY: 0 Game (only Guard / Dodge after hitstun act, on the reaction's can_act tick), 1 Human (the recovery point, then 10..18 ticks of reaction
    // time, ~0.17..0.3 s; Guard / Dodge after hitstun wait the same), 2 Fastest (at the recovery point). The recovery point: the reaction's can_act tick, or in
    // the air the tick the reaction is down to the plain fall (state 1).
    const int rmode = g_opt[O_RECOVER];
    // Air recovery out of a blow-away fall (9 Dec, user: Kain's Lance Burst > dodge > Lance Barrage loop kept hitting after late dodges). A player gets
    // out of the fall 701 / 751 by pressing Cross: the controller FUN_08B3526C starts the aerial hop (state 0x18, script 300, FUN_08A573CC) when the
    // fighter has it (measured: Lightning out 10 ticks into 701; R does nothing there; the game's own exit is 60 ticks in). The CPU's brain is skipped, so
    // Training presses Cross on his AI pad (brain +0x530, command bits at +0xC: +4 now, +0xC previous; command 0x0D = Cross: jump / special, ai.md 3)
    // and the game decides whether it may happen. Its own row, CPU AIR RECOVERY (9 Dec, user): Off; Slow 30..40 ticks into the fall; Human 10..18; Fastest the first tick.
    // PSPRECOMP_TRAINING_AIRPAD_OLD=1: no press.
    {
        static const bool old = std::getenv("PSPRECOMP_TRAINING_AIRPAD_OLD") != nullptr;
        static bool pressed = false; static float due = -1.f; static uint32_t fall_from = 0;
        const uint32_t brain = rd(C + 0x5C4u), bits = brain + 0x530u + 0xCu;
        if (pressed && ok(brain, 0x600)) { wr(bits + 0xCu, rd(bits + 4u)); wr(bits + 4u, rd(bits + 4u) & ~(1u << 0x0D)); pressed = false; }
        const int sc = script_of(C);
        if (sc != 701 && sc != 751) { due = -1.f; fall_from = 0; }
        else if (!old && g_opt[O_AIRREC] && ok(brain, 0x600)) {
            if (due < 0.f) { const int a = g_opt[O_AIRREC]; due = g_clock + (a == 1 ? static_cast<float>(rnd(30, 40)) : a == 2 ? static_cast<float>(rnd(10, 18)) : 0.f); fall_from = 1; }
            if (g_clock >= due && fall_from == 1) {
                if (g_opt[O_CPU] == 0) wr(bits + 8u, rd(bits + 8u) | (1u << 0x0D));   // his brain runs: its step moves +8 (next frame) to +4 and keeps the edge itself
                else { wr(bits, 1u); wr(bits + 0xCu, rd(bits + 0xCu) & ~(1u << 0x0D)); wr(bits + 4u, rd(bits + 4u) | (1u << 0x0D)); pressed = true; }
                fall_from = 2;
                std::fprintf(stderr, "[TRAIN] CPU presses Cross in the blow-away fall (script %d, %s)\n", sc, kRows[O_AIRREC].vals[g_opt[O_AIRREC]]);
            }
        }
    }
    static float ready_at = -1.f;
    if (!react) ready_at = -1.f;
    bool air_point = false;
    if (react && !airrec_old && rmode && !can_act(C)) { const uint32_t st = rd(C + 0x3A4u); air_point = ok(st, 4) && rd(st) == 1u && call(AIRBORNE, C); }
    const bool point = react && (can_act(C) || air_point);
    bool go = false;
    // Guard / Dodge after hitstun: on the first tick the game's gates allow, like a maximum-strength CPU (measured 9 Dec: strength 9 acts on the
    // tick the reaction hands back control, 550 -> 101 -> air dodge one logic tick later); CPU RECOVERY's Human delay is for the recovery alone.
    // PSPRECOMP_TRAINING_STUNDELAY_OLD=1: they waited for the Human delay too.
    static const bool stundelay_old = std::getenv("PSPRECOMP_TRAINING_STUNDELAY_OLD") != nullptr;
    if (react && !stundelay_old && g_opt[O_STUNGUARD] && can_act(C) && after_hitstun(C, true, "")) { ready_at = -1.f; g_cpu_was_react = react; return; }
    if (point) {
        if (rmode == 1) { if (ready_at < 0.f) ready_at = g_clock + static_cast<float>(rnd(10, 18)); go = g_clock >= ready_at; }
        else go = true;
    }
    if (go && air_point) {
        const int from = script_of(C);
        call(PLAY_SCRIPT, C + 0x130u, 101, 0);   // the normal fall motion (0x65): its events open can_act
        if (static_cast<int>(rd(rd(C + 0x3A4u))) != 1) call(START_FALL, C);
        if (g_opt[O_STUNGUARD]) guard_after_fall = 12;
        std::fprintf(stderr, "[TRAIN] CPU recovers in the air%s (from script %d to %d)\n", rmode == 1 ? " (human delay)" : "", from, script_of(C));
        ready_at = -1.f;
        g_cpu_was_react = react;
        return;
    }
    if (go && can_act(C) && (rmode || g_opt[O_STUNGUARD])) {
        if (g_opt[O_STUNGUARD] && after_hitstun(C, true, "")) {}
        else if (rmode) {
            const int from = script_of(C);
            if (call(AIRBORNE, C)) call(START_FALL, C);
            else { call(PLAY_SCRIPT, C + 0x130u, 1, 0); call(SET_STATE, C, 0, 0); }
            std::fprintf(stderr, "[TRAIN] CPU recovers%s (from script %d to %d)\n", rmode == 1 ? " (human delay)" : " at once", from, script_of(C));
        }
        ready_at = -1.f;
    }
    g_cpu_was_react = react;
    // CPU action Guard: his brain is skipped (dissidia_training_ai_skip); the block (FUN_08A5B2B4, what R does: script 470 / 471, state 0x15) is started whenever the
    // block gate lets him. PSPRECOMP_TRAINING_GUARD_OLD=1: only the guard script, every 20 frames, as before.
    // (Jump was tried the same way: action 560 only reaches the take-off script 102 and falls back, the launch needs the pad input the brain no longer gives: not offered.)
    // CPU action Dodge (brain skipped as for Stand): each of your moves is dodged a few ticks before its hit comes out (the startup seen the last time that
    // move ran; a move not seen yet: at once), or the tick its hit volume is out, whichever is first; one dodge per move (a chain step is a new move).
    if (g_opt[O_CPU] == 3 && g_you) {
        static uint32_t done_rec = 0; static float done_t0 = -1.f;
        // a long move (its hit volume out again after the first dodge ended): dodge again while the volume is out
        const bool again = g_mv.on && !g_mv.done && g_mv.rec == done_rec && g_mv.t0 == done_t0 && g_mv.last == static_cast<int>(g_clock - g_mv.t0);
        if (again && g_opt[O_DODGESPD] == 0 && may_dodge(C) && !in_action(C)) { dodge_now(C); std::fprintf(stderr, "[TRAIN] CPU dodges your move %08X again at tick %d (hit volume out)\n", g_mv.rec, g_mv.last); }
        if (g_mv.on && !g_mv.done && !(g_mv.rec == done_rec && g_mv.t0 == done_t0)) {
            const int t = static_cast<int>(g_clock - g_mv.t0);
            const auto it = g_startup.find(g_mv.rec);
            // DODGE SPEED: Perfect = 8 ticks before the learned startup; Fast / Human / Slow = a reaction time after your move starts (rolled once per move)
            static uint32_t react_rec = 0; static float react_t0 = -1.f; static int react_ticks = 0;
            if (g_mv.rec != react_rec || g_mv.t0 != react_t0) { react_rec = g_mv.rec; react_t0 = g_mv.t0; const int sp = g_opt[O_DODGESPD]; react_ticks = sp == 1 ? 8 : sp == 2 ? rnd(14, 22) : rnd(30, 40); }
            const bool due = g_opt[O_DODGESPD] == 0 ? ((it == g_startup.end()) || t >= it->second - 8 || g_mv.first >= 0) : t >= react_ticks;
            if (due && g_opt[O_DODGESPD] != 0 && g_mv.hit > 0) { done_rec = g_mv.rec; done_t0 = g_mv.t0; }   // too slow: it hit him first, no late dodge for it
            else if (due && may_dodge(C)) {
                dodge_now(C); done_rec = g_mv.rec; done_t0 = g_mv.t0;
                std::fprintf(stderr, "[TRAIN] CPU dodges your move %08X at tick %d (startup %d)\n", g_mv.rec, t, it == g_startup.end() ? -1 : it->second);
            }
        }
    }
    if (g_opt[O_CPU] == 2) {
        static const bool old = std::getenv("PSPRECOMP_TRAINING_GUARD_OLD") != nullptr;
        if (!old) { if (!blocking(C) && block_gate(C)) call(START_BLOCK, C); }
        else {
            static uint32_t n = 0; n++;
            const int sc = script_of(C);
            if (sc != 470 && (sc == 1 || n % 10u == 0)) call(PLAY_SCRIPT, C + 304u, 470, 0);
        }
    }
}

int64_t steady_now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void panel_draw() {
    const std::vector<int> ids = panel_ids();
    const int n = static_cast<int>(ids.size());
    g_row = std::clamp(g_row, 0, n - 1);
    const int top = std::clamp(g_row - kVisible / 2, 0, std::max(0, n - kVisible));
    std::vector<std::pair<std::string, std::string>> rows;
    for (int i = top; i < std::min(n, top + kVisible); i++) {
        const int id = ids[static_cast<size_t>(i)];
        if (id == ROW_RESET) rows.push_back({"RESET POSITIONS", ""}); else rows.push_back({kRows[id].label, kRows[id].vals[std::clamp(g_opt[id], 0, kRows[id].n - 1)]});
    }
    const int id = ids[static_cast<size_t>(g_row)];
    std::string sub = "Options";
    if (top > 0 || top + kVisible < n) sub += "  (" + std::to_string(g_row + 1) + " / " + std::to_string(n) + ")";
    dissidia_menu_style_list("TRAINING", sub, rows, g_row - top, id == ROW_RESET ? "Puts both fighters back at their starting spots for this fight." : kRows[id].help,
                             "Up/Down: row   Left/Right: change   Cross: choose   Circle: back");
}

}  // namespace

// ---- API ----
void dissidia_training_set(bool on) { if (g_chosen != on || !g_env_done) std::fprintf(stderr, "[TRAIN] Training %s\n", on ? "chosen" : "off"); g_chosen = on; g_env_done = true; }
bool dissidia_training_chosen() { return env_on(); }
void dissidia_training_set_opt(int row, int val) { if (row >= 0 && row < O_COUNT && val >= 0 && val < kRows[row].n) { g_opt[row] = val; std::fprintf(stderr, "[TRAIN] %s = %s (script)\n", kRows[row].label, kRows[row].vals[val]); } }
void dissidia_training_inject_cross() { g_inject_cross.store(9, std::memory_order_relaxed); }
// framerate.cpp's Jecht combo helper runs while this is true (the Debug menu's "Jecht Combo Timing" does the same in any fight)
bool dissidia_training_jecht_timing() { return g_opt[O_JECHT] && g_fight_on.load(std::memory_order_relaxed) && g_you && dissidia_fighter_char_id(g_you) == JECHT_CHAR; }

// The pad filter (framerate.cpp, every poll): the panel takes the pad while it is open; the row's confirm is replayed once as a fresh Cross for the retail list;
// QUICK RESET takes Select during the fight.
void dissidia_tagteam_inject_log(const char* who, uint32_t before, uint32_t after, const char* why);   // tagteam_menu.cpp: the always-on [INJECT] line
static uint32_t training_pad_inner(uint32_t raw);
uint32_t dissidia_training_pad(uint32_t raw) { const uint32_t out = training_pad_inner(raw); dissidia_tagteam_inject_log("training pad filter", raw, out, "Training row: Cross for the Battle Mode list (INJECT_OLD)"); return out; }
static uint32_t training_pad_inner(uint32_t raw) {
    g_raw.store(raw, std::memory_order_relaxed);
    static int hold = 0;
    static bool sel_prev = false;
    if (const int il = g_inject_cross.load(std::memory_order_relaxed); il > 0) { g_inject_cross.store(il - 1, std::memory_order_relaxed); raw = (il >= 3 && il <= 5) ? (raw | BTN_CROSS) : (raw & ~BTN_CROSS); }
    if (g_panel.load(std::memory_order_relaxed)) {
        // a panel the frame hook no longer services (nothing draws it or reads its buttons) must not eat the pad for good (PSPRECOMP_TRAINING_PANELWATCH_OLD=1: old)
        static const bool watch_old = std::getenv("PSPRECOMP_TRAINING_PANELWATCH_OLD") != nullptr;
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!watch_old && now - g_panel_beat.load(std::memory_order_relaxed) > 1500) { g_panel = false; std::fprintf(stderr, "[TRAIN] options panel not drawn for 1.5 s: closed, the pad is free again\n"); }
        else { hold = 12; return 0u; }
    }
    if (hold > 0) { hold--; return 0u; }
    if (g_fight_on.load(std::memory_order_relaxed) && g_opt[O_QRESET] && !g_paused) {
        const bool sel = (raw & BTN_SELECT) != 0;
        if (sel && !sel_prev) g_reset_req = true;
        sel_prev = sel;
        raw &= ~BTN_SELECT;
    } else sel_prev = (raw & BTN_SELECT) != 0;
    return raw;
}

// the CPU brain tick (framerate.cpp): true = skip it, the opponent thinks no more (Guard is started in the frame hook instead)
bool dissidia_training_ai_skip(uint32_t brain) {
    if (!g_ram || !g_battle_seen.load(std::memory_order_relaxed) || g_opt[O_CPU] == 0 || !active()) return false;
    const uint32_t owner = rd(brain + 4u);
    const bool skip = ok(owner, 0x12D0) && is_cpu(owner) && ok(brain, 0x60) && static_cast<int32_t>(rd(brain + 0x54u)) == 0;
    // test aid PSPRECOMP_TRAINING_AIREACT=1 (with CPU ACTION Stand): his own brain runs while he is in a hit reaction and for 3 s after one, so what the
    // game's AI does out of a reaction can be measured at any strength (a strength-9 brain blocks most hits when it runs all the time)
    static const bool aireact = std::getenv("PSPRECOMP_TRAINING_AIREACT") != nullptr;
    if (skip && aireact) { static const float win = static_cast<float>(std::atoi(std::getenv("PSPRECOMP_TRAINING_AIREACT")) > 1 ? std::atoi(std::getenv("PSPRECOMP_TRAINING_AIREACT")) : 180); static float last = -1e9f; if (in_reaction(owner)) last = g_clock; if (g_clock - last < win) return false; }
    if (!skip && ok(brain, 0x60) && static_cast<int32_t>(rd(brain + 0x54u)) == 0) { static int n = 0; if (n++ < 40) std::fprintf(stderr, "[TRAIN] Stand: CPU brain %08X NOT skipped (owner %08X ok %d cpu %d)\n", brain, owner, ok(owner, 0x12D0) ? 1 : 0, ok(owner, 0x12D0) && is_cpu(owner) ? 1 : 0); }
    return skip;
}

// every frame end (framerate.cpp): f = the fighters of the running fight, idle = frames since a fighter last stepped (the pause menu), age = ticks the fight has run
void dissidia_training_frame_end(uint8_t* rdram, recomp_context* ctx, const uint32_t f[4], int idle, float age) {
    g_ram = rdram; g_ctx = ctx;
    if (idle == 0) g_bul_frame.fetch_add(1);   // projectile hitboxes: bullets not updated for 3 running frames are dropped (a pause keeps them)
    if (!env_on() && !g_hooked) { g_fight_on = false; return; }
    const bool act = active() && age > 0.f;
    if (!act && !(g_paused && active())) {
        g_fight_on = false;
        if (g_hooked && !battle_overlay()) hooks_remove();
        if (g_panel.load()) { g_panel = false; }
        if (g_battle_seen.load() && !active()) { g_battle_seen = false; g_paused = false; g_spots_ok = false; g_you = g_cpu = 0; }
        if (g_panel_clear) { g_panel_clear = false; dissidia_menu_style_clear(); }
        return;
    }
    if (!g_hooked) hooks_install();
    if (g_paused && (!ok(g_pc, 16) || rd(g_pc + 4u) == 0 || rd(g_pc + 12u) == 0)) { g_paused = false; std::fprintf(stderr, "[TRAIN] pause closed (battle time %.2f)\n", rdf(rd(BS_PTR) + 0x60u)); }   // the pause control: +4 open, +12 the owner (both 0 when it is closed)
    (void)idle;
    // the fighters: framerate.cpp drops a fighter that has not stepped for 3600 frames (30 s at 120 fps), so a long pause keeps the ones of this fight
    // (before, the panel then went undrawn while it still took the pad: the game looked frozen; PSPRECOMP_TRAINING_KEEPFIGHTERS_OLD=1: old)
    static const bool keep_old = std::getenv("PSPRECOMP_TRAINING_KEEPFIGHTERS_OLD") != nullptr;
    uint32_t H = 0, C = 0;
    if (const int ci = cpu_index(f); ci >= 0) {
        for (int i = 0; i < 4; i++) if (f[i] && f[i] != f[ci] && ok(f[i], 0x12D0)) { H = f[i]; C = f[ci]; break; }
    }
    if (!H && !keep_old && g_paused && g_battle_seen.load() && g_you && g_cpu && ok(g_you, 0x12D0) && ok(g_cpu, 0x12D0)) { H = g_you; C = g_cpu; }
    if (!H) return;
    {   // a new fight without the layer going inactive in between (Retry / Rematch, a harness's second fight). The fight age (framerate.cpp) restarts after
        // every pause, so the scene's own counters decide (docs/battle-engine/scene.md): bs+0x64 the retry count (+1 on a retry), bs+0x60 the battle time,
        // which only grows during one fight (bs_set_mode resets it). PSPRECOMP_TRAINING_NEWFIGHT_OLD=1: the old age-drop test.
        static const bool nf_old = std::getenv("PSPRECOMP_TRAINING_NEWFIGHT_OLD") != nullptr;
        if (nf_old) {
            static float prev_age = 0.f;
            if (age > 1.5f) {
                if (age + 4.f < prev_age && g_battle_seen.load()) { g_battle_seen = false; std::fprintf(stderr, "[TRAIN] new fight (age %.0f after %.0f)\n", age, prev_age); }
                prev_age = age;
            }
        } else if (const uint32_t bs = rd(BS_PTR); ok(bs, 0x70)) {
            static uint32_t prev_bs = 0, prev_retry = 0; static float prev_t = 0.f;
            const uint32_t retry = rd(bs + 0x64u); const float t = rdf(bs + 0x60u);
            if (g_battle_seen.load() && (bs != prev_bs || retry != prev_retry || t + 0.01f < prev_t)) {
                g_battle_seen = false; std::fprintf(stderr, "[TRAIN] new fight (scene %08X retry %u time %.2f, before %08X retry %u time %.2f)\n", bs, retry, t, prev_bs, prev_retry, prev_t);
            }
            prev_bs = bs; prev_retry = retry; prev_t = t;
        }
    }
    g_you = H; g_cpu = C; g_fight_on = true;
    if (!g_battle_seen.load()) {
        g_battle_seen = true; g_spots_ok = false; g_refills = 0; g_hit_brv = Hit(); g_hit_hp = Hit(); g_brv_prev[0] = g_brv_prev[1] = -1;
        g_mv = Move(); g_shown = Move(); g_hist.clear(); g_last_age = -1.f; g_cpu_was_react = false;
        const uint32_t bs = rd(BS_PTR);
        std::fprintf(stderr, "[TRAIN] battle: you %08X (char %d), CPU %08X, battle mode %d\n", H, dissidia_fighter_char_id(H), C, ok(bs, 0x50) ? static_cast<int>(rd(bs + 0x4Cu)) : -1);
    }
    // ---- the options panel: Select in the pause menu ----
    const uint32_t b = g_raw.load(std::memory_order_relaxed), pressed = b & ~g_prev_pad; g_prev_pad = b;
    bool drew = false;
    if (g_paused && !g_panel.load() && (pressed & BTN_SELECT)) { g_panel = true; g_panel_beat = steady_now_ms(); g_row = 0; dissidia_menu_play_se(rdram, ctx, 2); std::fprintf(stderr, "[TRAIN] options panel open\n"); }
    if (g_panel.load()) {
        if (!g_paused) { g_panel = false; g_panel_clear = true; }
        else {
            const std::vector<int> ids = panel_ids();
            const int n = static_cast<int>(ids.size());
            if (pressed & BTN_UP) { g_row = (g_row + n - 1) % n; dissidia_menu_play_se(rdram, ctx, 1); }
            if (pressed & BTN_DOWN) { g_row = (g_row + 1) % n; dissidia_menu_play_se(rdram, ctx, 1); }
            g_row = std::clamp(g_row, 0, n - 1);
            const int id = ids[static_cast<size_t>(g_row)];
            if (id != ROW_RESET) {
                const Row& r = kRows[id]; int v = g_opt[id];
                if (pressed & (BTN_RIGHT | BTN_CROSS)) { v = (v + 1) % r.n; g_opt[id] = v; dissidia_menu_play_se(rdram, ctx, 1); std::fprintf(stderr, "[TRAIN] %s = %s\n", r.label, r.vals[v]); }
                if (pressed & BTN_LEFT) { v = (v + r.n - 1) % r.n; g_opt[id] = v; dissidia_menu_play_se(rdram, ctx, 1); std::fprintf(stderr, "[TRAIN] %s = %s\n", r.label, r.vals[v]); }
            } else if (pressed & BTN_CROSS) { g_reset_req = true; g_panel = false; g_panel_clear = true; dissidia_menu_play_se(rdram, ctx, 2); std::fprintf(stderr, "[TRAIN] reset positions requested\n"); }
            if (pressed & BTN_CIRCLE) { g_panel = false; g_panel_clear = true; dissidia_menu_play_se(rdram, ctx, 1); std::fprintf(stderr, "[TRAIN] options panel closed\n"); }
            if (g_panel.load()) { panel_draw(); drew = true; g_panel_beat = steady_now_ms(); }
        }
    }
    if (!drew && g_panel_clear && !g_panel.load()) { g_panel_clear = false; dissidia_menu_style_clear(); }
    if (g_reset_req.load() && g_spots_ok) {
        g_reset_req = false;
        for (int i = 0; i < 2; i++) {
            const uint32_t a = i == 0 ? H : C; FuncPtr place = lookup(PLACE);
            if (!place) continue;
            const recomp_context saved = *ctx; const uint32_t sp0 = static_cast<uint32_t>(ctx->r[29]); ctx->r[29] = static_cast<int32_t>(sp0 - 0x100u); const uint32_t vec = sp0 - 0xC0u;
            wrf(vec, g_spot[i][0]); wrf(vec + 4, g_spot[i][1]); wrf(vec + 8, g_spot[i][2]); wrf(vec + 12, 1.0f);
            ctx->r[4] = static_cast<int32_t>(a); ctx->r[5] = static_cast<int32_t>(vec); ctx->r[6] = 1; place(rdram, ctx); *ctx = saved;
        }
        dissidia_menu_play_se(rdram, ctx, 2);
        std::fprintf(stderr, "[TRAIN] positions reset%s\n", g_paused ? " (paused)" : "");
    }
    if (g_paused) { g_last_age = -1.f; return; }   // (nothing else runs in the pause; the tick clock starts again after it)

    // ---- per gameplay tick (the age moves only on gameplay frames: 2 ticks each with 30 Hz logic) ----
    // (PSPRECOMP_TRAINING_CLOCK_OLD=1: the frame data timed on the raw age, which went negative across a cut-in)
    static const bool clock_old = std::getenv("PSPRECOMP_TRAINING_CLOCK_OLD") != nullptr;
    const float dt = (g_last_age < 0.f || age < g_last_age) ? 0.f : age - g_last_age;
    const bool tick = dt > 0.f;
    g_last_age = age;
    if (tick) {
        g_clock += dt;
        move_tick(H, C, clock_old ? age : g_clock, dt);
        hist_tick(dt);
        cpu_tick(C);
    }

    // ---- per frame: gauges, HP, Bravery, the numbers of the last hit ----
    for (int i = 0; i < 2; i++) {
        const uint32_t a = i == 0 ? H : C, st = rd(a + 0x52Cu); if (!ok(st, 0x40)) continue;
        const bool you = i == 0;
        const int hpmax = std::max(1, static_cast<int>(rd(a + 0x10B0u)));
        const int cur = static_cast<int>(rdh(st + 0x14u));
        if (g_brv_prev[i] >= 0 && g_brv_prev[i] > cur) { const uint32_t o = you ? C : H; const uint32_t os = rd(o + 0x52Cu); const int on = ok(os, 0x40) ? static_cast<int>(rdh(os + 0x14u)) : 0;
            if (on > g_brv_prev[1 - i] && g_brv_prev[1 - i] >= 0) { g_hit_brv.who = you ? "CPU > YOU" : "YOU > CPU"; g_hit_brv.n = g_brv_prev[i] - cur; g_hit_brv.have = true; g_hit_brv.seq = ++g_hit_seq; } }
        const int hm = g_opt[you ? O_HP_YOU : O_HP_CPU];
        if (hm == 1) { if (hp_eff(a) < hpmax || static_cast<int32_t>(rd(st + 0x8u)) != 0) refill(a); }
        else if (hp_eff(a) <= std::max(1, hpmax / 50)) { refill(a); g_refills++; }
        const int bm = g_opt[you ? O_BRV_YOU : O_BRV_CPU];
        if (bm > 0) { const uint32_t v = bm == 1 ? (rd(st + 0x14u) >> 16) : bm == 2 ? 0u : bm == 3 ? 3000u : 9999u; wr(st + 0x14u, (rd(st + 0x14u) & 0xFFFF0000u) | (v & 0xFFFFu)); }
        g_brv_prev[i] = static_cast<int>(rdh(st + 0x14u));
        if (you) {
            if (g_opt[O_EX]) wrf(st + 0x18u, 10000.f);
            if (g_opt[O_ASSIST] && rd(a + 0x1108u)) wrf(st + 0x1Cu, 10000.f);
            if (g_opt[O_SUMMON]) { gw_b(g_ram, psp_off((a + 0x10CEu))) = 0; gw_b(g_ram, psp_off((a + 0x10CFu))) = 0; }
        }
    }
    // ---- start spots and "reset positions" ----
    // (taken when both fighters stand idle after the intro: script 1; at the latest 7 s into the fight)
    if (!g_spots_ok && age > 30.f && ((script_of(H) == 1 && script_of(C) == 1) || age > 420.f)) {
        for (int i = 0; i < 2; i++) { const uint32_t a = i == 0 ? H : C; g_spot[i][0] = rdf(a + 0x80u); g_spot[i][1] = rdf(a + 0x84u); g_spot[i][2] = rdf(a + 0x88u); }
        g_spots_ok = true; std::fprintf(stderr, "[TRAIN] start spots: you %.1f %.1f %.1f, CPU %.1f %.1f %.1f\n", g_spot[0][0], g_spot[0][1], g_spot[0][2], g_spot[1][0], g_spot[1][1], g_spot[1][2]);
    }
}

// ---- the overlay: called every frame end after the above; drawn on its own game layer ----
namespace {
dissidia::MenuLayer g_layer("training", true); std::atomic<bool> g_layer_up{false};

// Projects a world point to design units across the picture's width g_pic_w (480, or the widescreen width: the stored projection is the one the
// runtime draws with, already widened, so its x range spans the whole wide picture) minus g_pic_x0 (the canvas start); false behind the camera.
float g_pic_w = 480.f, g_pic_x0 = 0.f;
bool project(const float V[12], const float P[16], const float p[3], float& sx, float& sy, float* w = nullptr) {
    const float v[3] = {p[0] * V[0] + p[1] * V[3] + p[2] * V[6] + V[9], p[0] * V[1] + p[1] * V[4] + p[2] * V[7] + V[10], p[0] * V[2] + p[1] * V[5] + p[2] * V[8] + V[11]};
    float c[4];
    for (int i = 0; i < 4; i++) c[i] = P[i] * v[0] + P[4 + i] * v[1] + P[8 + i] * v[2] + P[12 + i];
    if (c[3] <= 0.05f) return false;
    sx = (c[0] / c[3] * 0.5f + 0.5f) * g_pic_w - g_pic_x0; sy = (0.5f - c[1] / c[3] * 0.5f) * 272.f;
    if (w) *w = c[3];
    return std::isfinite(sx) && std::isfinite(sy);
}
struct Circle { float x, y, r; int kind; };   // kind 0 hit, 1 hurt, 2 guard
struct Scene {
    float W = 480.f;                 // canvas width in design units (wider on a widescreen picture: the info at its left edge, the inputs at its right)
    bool full = false;               // the paused (full) info, with its title
    std::vector<std::string> info;   // top left
    struct Lamps { bool dodge = false, dash = false; float x = 240.f, y = 200.f; };
    std::vector<Lamps> lamps;   // cancel lamps: you, and with CANCEL WINDOWS Both the CPU (9 Dec, user)
    std::vector<Circle> circles;
    std::vector<InRow> hist;
};
// The spheres of one volume set (docs/archive/hit-contact: set +4 u16 count of the spheres active this tick, elements at +12, 28 bytes: +4 radius, +0x10 centre
// in world space), moved by the renderer's interpolation offset of the fighter (its feet as drawn minus +0x80).
void add_spheres(Scene& s, const float V[12], const float P[16], uint32_t actor, uint32_t off, int kind) {
    const uint32_t set = rd(actor + off);
    if (!ok(set, 12)) return;
    const int n = std::min<int>(static_cast<int>(rdh(set + 4u)), 24);
    float d[3] = {0, 0, 0}; float drawn[3];
    if (tagteam_hud_pos(actor, drawn)) { d[0] = drawn[0] - rdf(actor + 0x80u); d[1] = drawn[1] - rdf(actor + 0x84u); d[2] = drawn[2] - rdf(actor + 0x88u); if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 4.f) d[0] = d[1] = d[2] = 0.f; }
    float right[3] = {V[0], V[3], V[6]}; const float rl = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]); if (rl > 1e-6f) for (float& c : right) c /= rl;
    for (int i = 0; i < n; i++) {
        const uint32_t e = set + 12u + 28u * static_cast<uint32_t>(i);
        if (!ok(e, 28)) break;
        const float r = rdf(e + 4u);
        const float c[3] = {rdf(e + 0x10u) + d[0], rdf(e + 0x14u) + d[1], rdf(e + 0x18u) + d[2]};
        if (!(r > 0.f && r < 20.f) || !std::isfinite(c[0])) continue;
        const float edge[3] = {c[0] + right[0] * r, c[1] + right[1] * r, c[2] + right[2] * r};
        float sx, sy, ex, ey;
        if (!project(V, P, c, sx, sy) || !project(V, P, edge, ex, ey)) continue;
        const float sr = std::hypot(ex - sx, ey - sy);
        if (sr < 0.5f || sr > 400.f) continue;
        s.circles.push_back({sx, sy, sr, kind});   // (480 units: the overlay adds the wide offset)
    }
}

// Projectiles (9 Dec, user: "projectiles dont show hitbox"): bullets are not actors; spectate.cpp's hook of the bullet update FUN_08AD2AF4 hands each one
// here. A bullet owns one hit object at +256 while its hit window is open (docs/archive/projectile-flight 4: +144 centre, +176 radius, +180 half height,
// +184 shape 3 sphere / 1 upright column); drawn like an attack sphere (red), a column as three circles bottom / middle / top.
// PSPRECOMP_TRAINING_BULLETS_OLD=1: not drawn.
void add_bullets(Scene& s, const float V[12], const float P[16]) {
    static const bool old = std::getenv("PSPRECOMP_TRAINING_BULLETS_OLD") != nullptr;
    if (old) return;
    std::vector<uint32_t> live;
    { std::lock_guard<std::mutex> lk(g_bul_mu); const uint32_t f = g_bul_frame.load();
      g_bullets.erase(std::remove_if(g_bullets.begin(), g_bullets.end(), [f](const auto& b) { return f - b.second > 3u; }), g_bullets.end());
      for (const auto& b : g_bullets) live.push_back(b.first); }
    float right[3] = {V[0], V[3], V[6]}; const float rl = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]); if (rl > 1e-6f) for (float& c : right) c /= rl;
    for (uint32_t b : live) {
        if (!ok(b, 0x110)) continue;
        const uint32_t h = rd(b + 256u);
        if (!ok(h, 0xD0)) continue;
        const uint32_t shape = rd(h + 184u);
        const float r = rdf(h + 176u), hh = rdf(h + 180u);
        const float c0[3] = {rdf(h + 144u), rdf(h + 148u), rdf(h + 152u)};
        if ((shape != 1u && shape != 3u) || !(r > 0.f && r < 30.f) || !std::isfinite(c0[0])) continue;
        const float span = (shape == 1u && hh > r) ? hh - r : 0.f;
        for (const float dy : {0.f, -span, span}) {
            if (dy != 0.f && span == 0.f) continue;
            const float c[3] = {c0[0], c0[1] + dy, c0[2]};
            const float edge[3] = {c[0] + right[0] * r, c[1] + right[1] * r, c[2] + right[2] * r};
            float sx, sy, ex, ey;
            if (!project(V, P, c, sx, sy) || !project(V, P, edge, ex, ey)) continue;
            const float sr = std::hypot(ex - sx, ey - sy);
            if (sr < 0.5f || sr > 400.f) continue;
            s.circles.push_back({sx, sy, sr, 0});
        }
    }
}

// ---- drawing helpers on the layer (pixel loops; each one hashes its parameters for the frame cache first) ----
float clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
void ring(float cx, float cy, float r, float thick, LayerColor c, float fill_a) {
    g_layer.note(0x52494E47u); g_layer.notef(cx); g_layer.notef(cy); g_layer.notef(r); g_layer.notef(thick); g_layer.notef(c.r); g_layer.notef(c.g); g_layer.notef(c.b); g_layer.notef(c.a); g_layer.notef(fill_a);
    if (!g_layer.want_raster()) return;
    const float S = g_layer.S(), pcx = g_layer.PX(cx), pcy = g_layer.PY(cy), pr = r * S, pt = std::max(1.2f, thick * S);
    const int x0 = std::max(0, static_cast<int>(pcx - pr - pt - 1)), x1 = std::min(g_layer.width() - 1, static_cast<int>(pcx + pr + pt + 1));
    const int y0 = std::max(0, static_cast<int>(pcy - pr - pt - 1)), y1 = std::min(g_layer.height() - 1, static_cast<int>(pcy + pr + pt + 1));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float d = std::hypot(static_cast<float>(x) + 0.5f - pcx, static_cast<float>(y) + 0.5f - pcy);
        float a = clamp01(pt * 0.5f + 0.5f - std::fabs(d - pr)) * c.a;
        if (fill_a > 0.f && d < pr) a = std::max(a, fill_a * clamp01(pr - d));
        if (a > 0.003f) g_layer.blend(x, y, c.r, c.g, c.b, a);
    }
}
// polyline strokes (pairs of points, design units)
void strokes(const std::vector<float>& seg, float thick, LayerColor c) {
    g_layer.note(0x53454753u); for (float v : seg) g_layer.notef(v); g_layer.notef(thick); g_layer.notef(c.r); g_layer.notef(c.g); g_layer.notef(c.b); g_layer.notef(c.a);
    if (!g_layer.want_raster() || seg.size() < 4) return;
    const float S = g_layer.S(), pt = std::max(1.2f, thick * S);
    float bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    std::vector<float> p(seg.size());
    for (size_t i = 0; i + 1 < seg.size(); i += 2) { p[i] = g_layer.PX(seg[i]); p[i + 1] = g_layer.PY(seg[i + 1]); bx0 = std::min(bx0, p[i]); bx1 = std::max(bx1, p[i]); by0 = std::min(by0, p[i + 1]); by1 = std::max(by1, p[i + 1]); }
    const int x0 = std::max(0, static_cast<int>(bx0 - pt - 1)), x1 = std::min(g_layer.width() - 1, static_cast<int>(bx1 + pt + 1));
    const int y0 = std::max(0, static_cast<int>(by0 - pt - 1)), y1 = std::min(g_layer.height() - 1, static_cast<int>(by1 + pt + 1));
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
        const float qx = static_cast<float>(x) + 0.5f, qy = static_cast<float>(y) + 0.5f;
        float dmin = 1e9f;
        for (size_t i = 0; i + 3 < p.size(); i += 4) {
            const float ax = p[i], ay = p[i + 1], vx = p[i + 2] - ax, vy = p[i + 3] - ay, l2 = vx * vx + vy * vy;
            const float t = l2 > 0.f ? clamp01(((qx - ax) * vx + (qy - ay) * vy) / l2) : 0.f;
            dmin = std::min(dmin, std::hypot(qx - (ax + t * vx), qy - (ay + t * vy)));
        }
        const float a = clamp01(pt * 0.5f + 0.5f - dmin) * c.a;
        if (a > 0.003f) g_layer.blend(x, y, c.r, c.g, c.b, a);
    }
}
// a PSP button icon centred at (x, y), size h (design units); returns its width
float button_icon(uint32_t bit, float x, float y, float h) {
    const float r = h * 0.42f, t = h * 0.13f;
    switch (bit) {
        case BTN_CIRCLE: ring(x, y, r, t, LayerColor{255, 96, 110, 1.f}, 0.f); return h;
        case BTN_CROSS: strokes({x - r, y - r, x + r, y + r, x - r, y + r, x + r, y - r}, t, LayerColor{120, 170, 255, 1.f}); return h;
        case BTN_SQUARE: strokes({x - r, y - r, x + r, y - r, x + r, y - r, x + r, y + r, x + r, y + r, x - r, y + r, x - r, y + r, x - r, y - r}, t, LayerColor{255, 140, 220, 1.f}); return h;
        case BTN_TRIANGLE: { const float tr = r * 1.1f; strokes({x, y - tr, x + tr, y + tr * 0.75f, x + tr, y + tr * 0.75f, x - tr, y + tr * 0.75f, x - tr, y + tr * 0.75f, x, y - tr}, t, LayerColor{90, 230, 170, 1.f}); return h; }
        default: break;
    }
    const char* name = bit == BTN_L ? "L" : bit == BTN_R ? "R" : bit == BTN_START ? "ST" : "SE";
    const float w = g_layer.text(name, true, h * 0.75f, 0.f, 0.f, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(name, true, h * 0.75f, x - w * 0.5f, y + h * 0.27f, LayerColor{235, 235, 235, 1.f});
    return std::max(h, w + 2.f);
}
void dir_icon(int dir, float x, float y, float h) {
    const LayerColor c{255, 230, 120, 1.f};
    if (dir == 5) { ring(x, y, h * 0.12f, h * 0.12f, LayerColor{200, 200, 200, 0.8f}, 0.8f); return; }
    static const float kDx[10] = {0, -1, 0, 1, -1, 0, 1, -1, 0, 1}, kDy[10] = {0, 1, 1, 1, 0, 0, 0, -1, -1, -1};
    float dx = kDx[dir], dy = kDy[dir]; const float l = std::hypot(dx, dy); dx /= l; dy /= l;
    const float r = h * 0.42f, tipx = x + dx * r, tipy = y + dy * r, tailx = x - dx * r, taily = y - dy * r, hw = h * 0.28f;
    const float bx = tipx - dx * hw, by = tipy - dy * hw;
    strokes({tailx, taily, tipx, tipy, tipx, tipy, bx - dy * hw, by + dx * hw, tipx, tipy, bx + dy * hw, by - dx * hw}, h * 0.13f, c);
}
}  // namespace

// The text and the screen places are worked out here (game thread state); the raster and the publish run on the HUD worker (PSPRECOMP_TAGTEAM_HUDTHREAD_OFF=1: here).
void dissidia_training_overlay(bool paused_hint) {
    const bool show = active() && g_battle_seen.load() && !g_panel.load();
    if (!show) { if (g_layer_up.exchange(false)) dissidia_layer_job_post(1, [] { g_layer.begin(2); g_layer.publish(); }); return; }
    Scene s;
    // widescreen: the canvas spans the whole picture (the runtime lays a canvas wider than 480:272 over it), PSPRECOMP_TRAINING_WIDE_OLD=1: centred 480
    static const bool wide_old = std::getenv("PSPRECOMP_TRAINING_WIDE_OLD") != nullptr;
    if (!wide_old && ge_draw_widescreen()) s.W = static_cast<float>(std::max(480, ge_draw_widescreen_width()));
    // projected points: the picture's width, and where the canvas starts on it (a centred 480 canvas on a wide picture with WIDE_OLD)
    // (PSPRECOMP_TRAINING_WIDEPROJ_OLD=1: the 9 Dec mapping, 480 units shifted to the middle: squeezed towards the centre on ultrawide)
    static const bool wproj_old = std::getenv("PSPRECOMP_TRAINING_WIDEPROJ_OLD") != nullptr;
    const float pic_w = ge_draw_widescreen() ? static_cast<float>(std::max(480, ge_draw_widescreen_width())) : 480.f;
    g_pic_w = wproj_old ? 480.f : pic_w; g_pic_x0 = wproj_old ? -(s.W - 480.f) * 0.5f : (pic_w - s.W) * 0.5f;
    // Unpaused: only the last hit's damage and the last move in one line. Paused: everything, with the hints (PSPRECOMP_TRAINING_HUDFULL_OLD=1: always everything)
    static const bool full_old = std::getenv("PSPRECOMP_TRAINING_HUDFULL_OLD") != nullptr;
    s.full = paused_hint || full_old;
    if (s.full) {
        if (g_opt[O_INFO]) {
            s.info.push_back(g_hit_brv.have ? "BRV HIT  " + g_hit_brv.who + "  " + std::to_string(g_hit_brv.n) : "BRV HIT  -");
            s.info.push_back(g_hit_hp.have ? "HP HIT  " + g_hit_hp.who + "  " + std::to_string(g_hit_hp.n) : "HP HIT  -");
            s.info.push_back("REFILLED  " + std::to_string(g_refills));
        }
        if (g_opt[O_FRAMES]) for (std::string& l : frame_lines()) s.info.push_back(std::move(l));
        if (dissidia_training_jecht_timing()) s.info.push_back("JECHT TIMING ON");
        s.info.push_back("Select: Training options");
        if (g_opt[O_QRESET]) s.info.push_back("Select in the fight: reset positions");
    } else {
        if (g_opt[O_INFO]) {
            const Hit& h = g_hit_hp.have && g_hit_hp.seq >= g_hit_brv.seq ? g_hit_hp : g_hit_brv;
            if (h.have) s.info.push_back(std::string(&h == &g_hit_hp ? "HP " : "BRV ") + std::to_string(h.n));
        }
        if (g_opt[O_FRAMES]) { std::string l = frame_short(); if (!l.empty()) s.info.push_back(std::move(l)); }
    }
    const uint32_t H = g_you, C = g_cpu;
    float V[12], P[16];
    const bool view = !paused_hint && ge_draw_last_view_proj(V, P);
    for (const uint32_t a : {H, C}) {
        if (!g_opt[O_CANCEL] || !a || !in_action(a) || (a == C && g_opt[O_CANCEL] != 2)) continue;
        Scene::Lamps l; l.dodge = dodge_open(a); l.dash = dash_open(a);
        float feet[3];
        if (view && tagteam_hud_pos(a, feet)) { float x, y; if (project(V, P, feet, x, y)) { l.x = std::clamp(x, 50.f, s.W - 50.f); l.y = std::clamp(y + 12.f, 20.f, 225.f); } }
        else if (a == C) continue;   // the CPU's lamps only where he stands
        s.lamps.push_back(l);
    }
    if (view && std::getenv("PSPRECOMP_TRAINING_PROJLOG")) { static int n = 0; if (n++ % 120 == 0) std::fprintf(stderr, "[TRAINPROJ] P0 %.4f P5 %.4f P8 %.4f P12 %.4f aspect %.3f pic_w %.0f canvas %.0f\n", P[0], P[5], P[8], P[12], P[0] != 0.f ? P[5] / P[0] : 0.f, pic_w, s.W); }
    if (g_opt[O_HITBOX] && view) {
        for (uint32_t a : {H, C}) {
            if (!a || !ok(a, 0x12D0)) continue;
            if (g_opt[O_HITBOX] == 2) { add_spheres(s, V, P, a, 0x46Cu, 1); add_spheres(s, V, P, a, 0x470u, 1); }
            add_spheres(s, V, P, a, 0x474u, 2);
            add_spheres(s, V, P, a, 0x48Cu, 0);
        }
        add_bullets(s, V, P);
    }
    if (g_opt[O_INPUTS]) s.hist.assign(g_hist.begin(), g_hist.begin() + std::min<size_t>(g_hist.size(), 18));
    g_layer_up = true;
    dissidia_layer_job_post(1, [s = std::move(s)] {
        g_layer.design_w = static_cast<int>(s.W);
        g_layer.begin(2);
        // text with a dark shadow (no background boxes)
        auto stext = [](const std::string& t, float em, float x, float y, LayerColor c) {
            g_layer.text(t, true, em, x + 0.7f, y + 0.7f, LayerColor{0, 0, 0, 0.85f * c.a});
            g_layer.text(t, true, em, x, y, c);
        };
        // hit / hurt / guard spheres (under the text)
        for (const Circle& c : s.circles) {
            const LayerColor col = c.kind == 0 ? LayerColor{255, 60, 60, 0.95f} : c.kind == 2 ? LayerColor{255, 220, 60, 0.85f} : LayerColor{80, 170, 255, 0.8f};
            ring(c.x, c.y, c.r, c.kind == 0 ? 1.4f : 1.0f, col, c.kind == 0 ? 0.22f : 0.08f);
        }
        // top left: hit info and frame data
        if (!s.info.empty()) {
            const float px = 8.f, py = 70.f; const int nl = static_cast<int>(s.info.size());
            float y = py + 8.f;
            if (s.full) { stext("TRAINING", 5.4f, px, y, LayerColor{110, 232, 240, 1.f}); y += 9.5f; }
            for (int i = 0; i < nl; i++, y += 9.5f) stext(s.info[static_cast<size_t>(i)], 5.2f, px, y, LayerColor{255, 255, 255, 1.f});
        }
        // cancel lamps under you
        for (const Scene::Lamps& lp : s.lamps) {
            const float w = 34.f, h = 10.f, gap = 4.f, x0 = lp.x - w - gap * 0.5f, y0 = lp.y;
            const struct { const char* t; bool on; float x; } L[2] = {{"DODGE", lp.dodge, x0}, {"DASH", lp.dash, x0 + w + gap}};
            for (const auto& l : L) {
                const LayerColor bg = l.on ? LayerColor{40, 200, 90, 0.85f} : LayerColor{30, 30, 40, 0.55f};
                g_layer.band(l.x, y0, l.x + w, y0 + h, [&](float, float) { return bg; });
                const float tw = g_layer.text(l.t, true, 5.f, 0.f, 0.f, LayerColor{0, 0, 0, 0}, true);
                g_layer.text(l.t, true, 5.f, l.x + (w - tw) * 0.5f, y0 + 7.2f, l.on ? LayerColor{255, 255, 255, 1.f} : LayerColor{150, 150, 160, 1.f});
            }
        }
        // input history, right side
        if (!s.hist.empty()) {
            const float x1 = s.W - 4.f, rowh = 10.5f, y0 = 44.f;
            const int n = static_cast<int>(s.hist.size());
            // a dark band behind the rows that fades out towards the middle of the screen (no hard box edge on that side)
            g_layer.band(x1 - 96.f, y0 - 3.f, s.W, y0 + rowh * float(n) + 2.f, [&](float x, float) {
                const float t = clamp01((x - (x1 - 96.f)) / 30.f);
                return LayerColor{8, 10, 24, 0.72f * t * t * (3.f - 2.f * t)};
            });
            for (int i = 0; i < n; i++) {
                const InRow& r = s.hist[static_cast<size_t>(i)];
                const float cy = y0 + rowh * (float(i) + 0.5f), alpha = i == 0 ? 1.f : 0.9f;
                const std::string fr = r.frames > 99 ? "99+" : std::to_string(r.frames);
                stext(fr, 5.f, x1 - 72.f, cy + 2.f, LayerColor{220, 220, 230, alpha});
                dir_icon(r.dir, x1 - 54.f, cy, 8.f);
                float x = x1 - 44.f;
                for (uint32_t bit : {BTN_CROSS, BTN_CIRCLE, BTN_SQUARE, BTN_TRIANGLE, BTN_L, BTN_R, BTN_START, BTN_SELECT}) if (r.btn & bit) { const float w = button_icon(bit, x + 4.f, cy, 8.f); x += w + 1.f; if (x > x1 - 6.f) break; }
            }
        }
        g_layer.publish();
    });
}
bool dissidia_training_paused() { return g_paused; }

void dissidia_training_note_bullet(uint32_t bullet) {
    if (!(g_opt[O_HITBOX] || g_opt[O_FRAMES] || g_opt[O_CPU] == 3) || !g_fight_on.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lk(g_bul_mu);
    const uint32_t f = g_bul_frame.load();
    for (auto& b : g_bullets) if (b.first == bullet) { b.second = f; return; }
    if (g_bullets.size() < 64) g_bullets.push_back({bullet, f});
}
