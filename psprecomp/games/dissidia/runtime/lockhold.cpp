// games/dissidia/runtime/lockhold.cpp - the lock-on controls of a battle (docs/tag-team.md "Lock-on").
//
// The trigger gestures are resolved on the player's own machine (lock_input.h) into a command in his pad word; here the
// simulation acts on it: switch to the enemy on the left / right, lock the nearest enemy, lock the EX / summon core,
// pick an enemy of the list. Holding L (~0.4 s, no other button) opens the list: the D-pad or the right stick moves,
// letting go locks, a card's face button locks at once. The enemies that have you as target come first
// (PSPRECOMP_LOCKLIST_OLD=1: battle order, D-pad only, a face button closes the list as part of a combo). PSPRECOMP_LOCKON_OLD=1: the earlier controls (hold L = EX core, two L taps = nearest, Dodge / Dash on the
// triggers).
//
// Lock-step safe (online): everything is read from the fighter's controller object and its pad slot (both fed from the
// synced input) and counted in gameplay steps (battle age changes), never from the local pad or the wall clock.
// PSPRECOMP_TAGTEAM_LOCKHOLD_OFF=1 turns it off, PSPRECOMP_LOCKHOLD_LOG=1 logs.
#include "psp_memory.h"
#include "psp_env_hot.h"
#include "psp_game_module.h"
#include "psp_runtime.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include "lock_input.h"
#include "psp_touch.h"
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <string>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

extern FuncPtr ovl_battle_lookup(uint32_t vaddr);
float dissidia_battle_age();                    // framerate.cpp
uint32_t dissidia_tagteam_battle_gen();          // tagteam.cpp
void dissidia_tagteam_lockhold_core(uint32_t owner);   // tagteam.cpp: keeps the tag team's lock cycle state in step (selector now on the EX core)

bool dissidia_tagteam_lock_closest(uint32_t owner);   // tagteam.cpp: the lock goes to the closest standing enemy; false = fewer than two of them (or not locked), nothing changed
bool dissidia_tagteam_human_extra(uint32_t actor);   // tagteam.cpp: a started extra driven by a human (online)
bool dissidia_tagteam_extra_lpress(uint32_t actor);   // tagteam.cpp: the press of a human-driven extra's L (clears its stale lock override)
uint32_t dissidia_tagteam_lock_current(uint32_t owner);   // tagteam.cpp: the enemy his lock cycle is on (0: not a tag battle)
uint32_t dissidia_tagteam_lock_nearest(uint32_t owner);
int dissidia_tagteam_lock_enemies(uint32_t owner, uint32_t* out, int* ids);   // standing enemies (max 6); ids: their place among the fighters
bool dissidia_tagteam_lock_aims(uint32_t e, uint32_t owner);   // e has owner as his target
void dissidia_tagteam_lock_state(uint32_t owner, uint32_t target);   // keeps the tag team's lock cycle state with the selector (target 0: the EX core)
namespace {
constexpr uint32_t ACT_BRAIN = 0x5C4u, ACT_LOCKBLK = 0x5ACu, ACT_CTRL = 0x5A0u, LOCK_NEAREST_CORE = 0x08B40A50u, LOCK_MODE = 0x08B3B3ECu;
constexpr uint32_t LOCK_REFRESH = 0x08B306D8u, ACT_AIM = 0x2FCu;   // (fighter, 0): takes or drops his aim target (+0x2FC) by the lock block's mode
bool lockon_old() { static const bool o = ENV_HOT("PSPRECOMP_LOCKON_OLD") != nullptr; return o; }
constexpr uint32_t BTN_L = 0x10000u;   // the controller's own held word (+0, a 64-bit mask in the game's bit order: L 0x10000, R 0x20000, Square 0x8000 ..., not the PSP SceCtrl mask)
// L held as a MODIFIER (an assist call or any other L + button input) is no hold: another button (R, Triangle / Circle
// / Cross / Square in the game's order) pressed while L is down cancels this hold.
constexpr uint32_t BTN_OTHER = 0x20000u | 0xF000u;
constexpr float HOLD_AGE = 24.f;   // 0.4 s in battle-age units (1/60 s)
constexpr float TAP2_AGE = 15.f;   // 0.25 s, from a tap's release to the next press

uint8_t* g_r = nullptr;
uint32_t rd(uint32_t a) { uint32_t v; std::memcpy(&v, g_r + psp_off(a), 4); return v; }
void wr(uint32_t a, uint32_t v) { static const bool old = ENV_HOT("PSPRECOMP_LOCKHOLD_GW_OLD") != nullptr;
    if (old) std::memcpy(g_r + psp_off(a), &v, 4); else gw_memcpy(g_r, g_r + psp_off(a), &v, 4); }
bool ok(uint32_t a, uint32_t n) { return psp_guest_user_ok(a, n); }
bool env(const char* n) { return std::getenv(n) != nullptr; }

uint32_t call2(recomp_context* ctx, uint32_t addr, uint32_t a0, uint32_t a1) {
    FuncPtr f = ovl_battle_lookup(addr);
    if (!f) return 0;
    const recomp_context saved = *ctx;
    ctx->r[4] = static_cast<int32_t>(a0); ctx->r[5] = static_cast<int32_t>(a1); ctx->r[6] = 0;
    f(g_r, ctx);
    const uint32_t v = static_cast<uint32_t>(ctx->r[2]);
    *ctx = saved;
    return v;
}

struct Hold { int calls = 0; float last = -1.f, age = 0.f; bool fired = false, swallow = false; uint32_t gen = ~0u; bool ldown = false; float tap_at = 0.f; int taps = 0;
    uint32_t cmd = 0, dpad = 0, cursor = 0; bool list = false, moved = false; uint32_t order[6] = {}; };   // order: the list's fighters as sorted when it opened; cmd / dpad: the last step's, to see changes; cursor: the list's lit enemy   // ldown: EXTRAL below; taps: quick clean taps in a row, tap_at: age of the last release
std::map<uint32_t, Hold> g_hold;   // by fighter
FuncPtr g_orig_lhandler = nullptr;
constexpr uint32_t LOCK_L_HANDLER = 0x08B3AFD4u;   // the lock block's L toggle, called by the character handler when L is released (a0 = lock block, +248 = its fighter)

// After a hold that moved the lock to the EX core the release of that L must not toggle the lock again (retail's
// release would take the lock off the core / cycle it on).
void lhandler_hook(uint8_t* rdram, recomp_context* ctx) {
    g_r = rdram;
    const uint32_t L = static_cast<uint32_t>(ctx->r[4]);
    static const bool lg = (ENV_HOT("PSPRECOMP_LOCKHOLD_LOG") != nullptr);
    const uint32_t h1 = ok(L, 0x200) ? rd(L + 304u) : 0u;
    const bool mine = ok(L, 0x200) && g_hold.count(rd(L + 248u));   // (the log is for the pad-driven fighters; CPU fighters call it all the time)
    if (lg && mine && ok(h1, 0x40)) std::fprintf(stderr, "[LOCKHOLD] t=%.2f L handler: mode %u selector %u swallow %d\n", dissidia_battle_age() / 60.0f, rd(L + 264u), rd(h1 + 28u), ok(L, 0x200) && g_hold.count(rd(L + 248u)) ? g_hold[rd(L + 248u)].swallow : -1);
    if (ok(L, 0x200)) { auto it = g_hold.find(rd(L + 248u)); if (it != g_hold.end() && it->second.swallow) { it->second.swallow = false; return; } }
    g_orig_lhandler(rdram, ctx);
    if (lg && mine && ok(h1, 0x40)) std::fprintf(stderr, "[LOCKHOLD] t=%.2f   -> mode %u selector %u\n", dissidia_battle_age() / 60.0f, rd(L + 264u), rd(h1 + 28u));
}

bool lock_log() { static const bool o = ENV_HOT("PSPRECOMP_LOCKHOLD_LOG") || ENV_HOT("PSPRECOMP_TAGTEAM_LOG"); return o; }

// Lock commands. e: an enemy fighter (0 = the retail foe, a plain 1 v 1).
void lock_to(recomp_context* ctx, uint32_t owner, uint32_t e, bool core) {
    const uint32_t L = rd(owner + ACT_LOCKBLK), h1 = ok(L, 0x200) ? rd(L + 304u) : 0u;
    if (!ok(h1, 0x40) || rd(L + 264u) > 1u) return;
    if (core && !call2(ctx, LOCK_NEAREST_CORE, h1, L)) {   // no core out: the lock stays as it is
        if (lock_log()) std::fprintf(stderr, "[LOCKON] no EX core out, nothing changes\n");
        return;
    }
    if (dissidia_tagteam_human_extra(owner)) dissidia_tagteam_extra_lpress(owner);
    if (rd(L + 264u) == 0u) call2(ctx, LOCK_MODE, L, 1u);
    const uint32_t foe = dissidia_tagteam_lock_current(owner);
    dissidia_tagteam_lock_state(owner, core ? 0u : (e ? e : foe));
    if (core) wr(h1 + 28u, 2);
    else if (!foe) wr(h1 + 28u, 0);   // (no tag battle: the foe is the only one)
    // Retail's L release does this right after the toggle. Without it a lock taken from "off" moves the camera only: the
    // fighter keeps no aim target, and the towards / away moves come out as the neutral one.
    static const bool aim_old = ENV_HOT("PSPRECOMP_LOCKHOLD_AIM_OLD") != nullptr;
    if (!aim_old) call2(ctx, LOCK_REFRESH, owner, 0u);
    if (lock_log()) std::fprintf(stderr, "[LOCKON] %08X locks %s%08X (mode %u selector %u) aim %08X\n", owner, core ? "the EX core " : "on ", core ? 0u : (e ? e : foe), rd(L + 264u), rd(h1 + 28u), rd(owner + ACT_AIM));
}

// The next standing enemy clockwise (right) / anticlockwise from the one locked, seen from the fighter (the lock-on
// camera looks from him at it). Positions only, so every copy picks the same one.
uint32_t lock_side(uint32_t owner, bool right) {
    uint32_t f[6]; int ids[6]; const int n = dissidia_tagteam_lock_enemies(owner, f, ids);
    const uint32_t cur = dissidia_tagteam_lock_current(owner);
    if (!n || !cur) { if (lock_log()) std::fprintf(stderr, "[LOCKON] %s: no tag battle enemies, nothing to switch to\n", right ? "right" : "left"); return 0; }
    const uint32_t L = rd(owner + ACT_LOCKBLK), h1 = ok(L, 0x200) ? rd(L + 304u) : 0u;
    const bool on_cur = ok(h1, 0x40) && rd(L + 264u) == 1u && rd(h1 + 28u) != 2u;
    const auto pos = [](uint32_t a, uint32_t o) { const uint32_t v = rd(a + o); float x; std::memcpy(&x, &v, 4); return x; };
    const float mx = pos(owner, 0x80u), mz = pos(owner, 0x88u), fx = pos(cur, 0x80u) - mx, fz = pos(cur, 0x88u) - mz;
    uint32_t best = 0; float bp = 0.f;
    for (int i = 0; i < n; i++) {
        if (f[i] == cur) continue;
        const float dx = pos(f[i], 0x80u) - mx, dz = pos(f[i], 0x88u) - mz;
        const float x = dx * fx + dz * fz, y = dz * fx - dx * fz;   // ahead, to the right
        const float s = (x < 0 ? -x : x) + (y < 0 ? -y : y); if (s == 0.f) continue;
        const float p = y >= 0 ? (x >= 0 ? y / s : 1.f - x / s) : (x < 0 ? 2.f - y / s : 3.f + x / s);   // 0..4 clockwise from the lock
        if (!best || (right ? p < bp : p > bp)) { best = f[i]; bp = p; }
    }
    if (!best && !on_cur) best = cur;   // one enemy only, the lock elsewhere (off, the core): back to him
    if (lock_log()) std::fprintf(stderr, "[LOCKON] %s of %08X: %08X -> %08X (%d standing)\n", right ? "right" : "left", owner, cur, best, n);
    return best;
}

void lock_command(recomp_context* ctx, uint32_t owner, uint32_t cmd, Hold& h) {
    if (lock_log()) std::fprintf(stderr, "[LOCKON] t=%.2f owner %08X command %u\n", dissidia_battle_age() / 60.0f, owner, cmd);
    if (cmd == lockin::LEFT || cmd == lockin::RIGHT) { if (const uint32_t e = lock_side(owner, cmd == lockin::RIGHT)) lock_to(ctx, owner, e, false); }
    else if (cmd == lockin::NEAREST) {
        if (lock_log()) {   // distances, for the check
            uint32_t f[6]; int ids[6]; const int n = dissidia_tagteam_lock_enemies(owner, f, ids); std::string d;
            const auto pos = [](uint32_t a) { float x; const uint32_t v = rd(a); std::memcpy(&x, &v, 4); return x; };
            for (int i = 0; i < n; i++) { const float x = pos(f[i] + 0x80u) - pos(owner + 0x80u), z = pos(f[i] + 0x88u) - pos(owner + 0x88u); char b[40]; std::snprintf(b, sizeof b, " %08X=%.1f", f[i], std::sqrt(x * x + z * z)); d += b; }
            std::fprintf(stderr, "[LOCKON] nearest of %08X: %08X of%s\n", owner, dissidia_tagteam_lock_nearest(owner), d.c_str());
        }
        lock_to(ctx, owner, dissidia_tagteam_lock_nearest(owner), false);
    }
    else if (cmd == lockin::CORE) lock_to(ctx, owner, 0, true);
    else if (cmd >= lockin::PICK) {
        uint32_t f[6]; int ids[6]; const int n = dissidia_tagteam_lock_enemies(owner, f, ids);
        for (int i = 0; i < n; i++) if (ids[i] == static_cast<int>(cmd - lockin::PICK)) { lock_to(ctx, owner, f[i], false); h.list = false; }
    }
}

bool list_old() { static const bool o = ENV_HOT("PSPRECOMP_LOCKLIST_OLD") != nullptr; return o; }
// The list's cards: sorted once, when it opens, so that no card moves under the thumb; who falls goes, who comes in is last.
int list_cards(uint32_t owner, const Hold& h, uint32_t* f, int* ids) {
    uint32_t e[6]; int ei[6]; const int n = dissidia_tagteam_lock_enemies(owner, e, ei); int m = 0;
    for (const uint32_t o : h.order) for (int i = 0; i < n; i++) if (o && e[i] == o) { f[m] = o; ids[m++] = ei[i]; e[i] = 0; }
    for (int i = 0; i < n; i++) if (e[i]) { f[m] = e[i]; ids[m++] = ei[i]; }
    return m;
}
void list_open(uint32_t owner, Hold& h) {
    h.list = true; h.moved = false; h.cursor = dissidia_tagteam_lock_current(owner);
    for (uint32_t& o : h.order) o = 0;
    uint32_t e[6]; int ids[6]; const int n = dissidia_tagteam_lock_enemies(owner, e, ids); int m = 0;
    for (const bool aims : {true, false}) for (int i = 0; i < n; i++) if ((list_old() || dissidia_tagteam_lock_aims(e[i], owner)) == aims) h.order[m++] = e[i];
    if (lock_log()) { std::string t; for (int k = 0; k < m; k++) for (int i = 0; i < n; i++) if (e[i] == h.order[k]) t += " " + std::to_string(ids[i]) + (dissidia_tagteam_lock_aims(e[i], owner) ? "!" : ""); std::fprintf(stderr, "[LOCKON] list of %08X opens:%s\n", owner, t.c_str()); }
}

// The list while it is open: the D-pad (and the right stick, dissidia_lock_pad) moves; closed by letting go (locks the lit one if it was moved to).
void list_step(recomp_context* ctx, uint32_t owner, Hold& h, uint32_t pad, bool held) {
    uint32_t f[6]; int ids[6]; const int n = list_cards(owner, h, f, ids);
    if (!n) { h.list = false; return; }
    int at = -1; for (int i = 0; i < n; i++) if (f[i] == h.cursor) at = i;
    if (at < 0) { const uint32_t cur = dissidia_tagteam_lock_current(owner); at = 0; for (int i = 0; i < n; i++) if (f[i] == cur) at = i; h.moved = false; }   // (the lit one fell)
    const uint32_t edge = pad & ~h.dpad & (padmap::K_UP | padmap::K_DOWN | padmap::K_LEFT | padmap::K_RIGHT);
    if (edge) { at = (at + (edge & (padmap::K_RIGHT | padmap::K_DOWN) ? 1 : n - 1)) % n; h.moved = true; }
    h.cursor = f[at];
    if (!held) { h.list = false; if (lock_log()) std::fprintf(stderr, "[LOCKON] list closed, %s %08X\n", h.moved ? "lock on" : "nothing chosen, lit", h.cursor); if (h.moved) lock_to(ctx, owner, h.cursor, false); }
}
}

// What this machine's players see of their lists (tagteam.cpp lock_list_view, every HUD update) and their right stick.
namespace {
struct Shown { int ids[4] = {-1, -1, -1, -1}; int64_t until = 0; uint32_t faces = 0, taken = 0; };   // the first four cards; the face buttons held; those that belong to the list until they are let go
Shown g_shown[4]; std::mutex g_shown_mu; bool g_stick_taken = false; uint32_t g_stick_dir = 0;
int64_t ms_now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// Triangle, Circle, Cross, Square (PSP bits 12..15) lock the enemy of card 1..4 and do not reach the game; the right stick is the D-pad.
int list_pad(int player, uint32_t* raw) {
    std::lock_guard<std::mutex> lk(g_shown_mu);
    Shown& s = g_shown[player]; const bool open = ms_now() < s.until; int pick = -1;
    const uint32_t faces = *raw & 0xF000u, edge = faces & ~s.faces;
    if (open) { for (int k = 0; k < 4; k++) if ((edge >> (12 + k)) & 1u) pick = s.ids[k]; s.taken |= faces; }
    s.faces = faces; s.taken &= faces; *raw &= ~s.taken;
    if (player == 0) {
        float x = 0.f, y = 0.f; const bool out = psp_ctrl_right_stick(&x, &y);
        g_stick_taken = out && (open || g_stick_taken);
        if (g_stick_taken) g_rstick_consumed_until_ms.store(ms_now() + 100, std::memory_order_relaxed);   // (its own D-pad bits would count twice)
        const float ax = std::fabs(x), ay = std::fabs(y), m = std::fmax(ax, ay);
        static bool held = false; if (m < 0.3f) held = false; else if (!open) held = true;   // (a stick already out for the camera when the list opens: not a move)
        if (!open || m < 0.3f) g_stick_dir = 0; else if (m > 0.5f && !g_stick_dir && !held) g_stick_dir = ax >= ay ? (x > 0 ? padmap::K_RIGHT : padmap::K_LEFT) : (y > 0 ? padmap::K_UP : padmap::K_DOWN);
        *raw |= g_stick_dir;
    }
    return pick;
}
}
void dissidia_lockhold_shown(int player, const int* ids, int n) {
    if (list_old() || player < 0 || player > 3) return;
    std::lock_guard<std::mutex> lk(g_shown_mu);
    Shown& s = g_shown[player]; for (int k = 0; k < 4; k++) s.ids[k] = k < n ? ids[k] : -1;
    s.until = ms_now() + 100;
}
bool dissidia_lock_list_stick() { std::lock_guard<std::mutex> lk(g_shown_mu); return g_stick_taken; }   // camera.cpp: the right stick moves in the list, not the camera

// The host side: this machine's pad before the game reads it (player 0: the button filter; 1..3: split screen).
uint32_t dissidia_lock_pad(int player, uint32_t raw) {
    // a tap on a TAG-IN card (SELECT held) is that card's face button (Triangle, Circle, Cross, Square: PSP bits 12..15)
    if (player == 0) { const int k = psp_touch_row_held(0, 4); if (k >= 0 && (raw & padmap::K_SELECT)) raw |= 0x1000u << k; }
    if (lockon_old() || player < 0 || player > 3) return raw;
    static lockin::State st[4];
    static std::mutex mu;
    std::lock_guard<std::mutex> lk(mu);
    int row = player == 0 ? psp_touch_take_tap(16, 24) : -1;
    if (const int pick = list_pad(player, &raw); pick >= 0) row = 16 + pick;
    // test aid: a scripted pad runs in game time, faster than the clock the thumb is timed with
    static const bool game_time = ENV_HOT("PSPRECOMP_LOCKON_GAMETIME") != nullptr;
    const int64_t now = game_time ? static_cast<int64_t>(dissidia_battle_age() * (1000.0 / 60.0))
                                  : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return lockin::step(st[player], raw, now, row < 0 ? -1 : row - 16);
}
// The list the HUD shows for this fighter (view only): how many cards, 0 = closed.
int dissidia_lockhold_list(uint32_t owner, uint32_t* cursor, uint32_t* f, int* ids) {
    const auto it = g_hold.find(owner);
    if (it == g_hold.end() || !it->second.list || it->second.gen != dissidia_tagteam_battle_gen()) return 0;
    *cursor = it->second.cursor; return list_cards(owner, it->second, f, ids);
}

// Called from the brain tick hook for every brain (owner = its fighter). Only a pad-driven fighter is looked at.
void dissidia_lockhold_tick(uint8_t* rdram, recomp_context* ctx, uint32_t owner) {
    static const bool off = (ENV_HOT("PSPRECOMP_TAGTEAM_LOCKHOLD_OFF") != nullptr);
    if (off || !owner) return;
    g_r = rdram;
    if ((ENV_HOT("PSPRECOMP_LOCKHOLD_LOG") != nullptr)) { static int n = 0; if (n++ < 12 && ok(owner, 0x12D0)) { const uint32_t b = rd(owner + ACT_BRAIN); std::fprintf(stderr, "[LOCKHOLD] tick owner %08X kind %u brain %08X mode54 %u\n", owner, g_r[psp_off((owner + 0x542u))], b, ok(b, 0x60) ? rd(b + 0x54u) : 99u); } }
    if (!ok(owner, 0x12D0) || g_r[psp_off((owner + 0x542u))] != 0) return;   // not a fighter
    const uint32_t brain = rd(owner + ACT_BRAIN);
    if (!ok(brain, 0x60) || rd(brain + 0x54u) == 0u) return;                      // not pad-driven
    const uint32_t ctrl = rd(owner + ACT_CTRL);
    if (!ok(ctrl, 0x50)) return;
    Hold& h = g_hold[owner]; const uint32_t gen = dissidia_tagteam_battle_gen();
    if (h.gen != gen) { h = Hold(); h.gen = gen; }
    static const bool lg = (ENV_HOT("PSPRECOMP_LOCKHOLD_LOG") != nullptr);
    if (lg) { static uint32_t last[12]; static int n = 0; uint32_t cur[12]; for (int i = 0; i < 12; i++) cur[i] = rd(ctrl + 4u * i);
        if (std::memcmp(cur, last, sizeof cur) && n++ < 300) { std::memcpy(last, cur, sizeof cur); std::fprintf(stderr, "[LOCKHOLD] ctrl %08X:", ctrl); for (int i = 0; i < 12; i++) std::fprintf(stderr, " %08X", cur[i]); std::fprintf(stderr, "\n"); } }
    if (lg) { const uint32_t L0 = rd(owner + ACT_LOCKBLK), h0 = ok(L0, 0x200) ? rd(L0 + 304u) : 0u; static uint32_t lk = ~0u; const uint32_t key = ok(h0, 0x40) ? (rd(L0 + 264u) << 8 | rd(h0 + 28u)) : 0xFFFFu; if (key != lk && ok(h0, 0x40)) { lk = key; std::fprintf(stderr, "[LOCKHOLD] t=%.2f owner %08X lock mode %u selector %u target %08X\n", dissidia_battle_age() / 60.0f, owner, rd(L0 + 264u), rd(h0 + 28u), rd(owner + 0x2FCu)); } }
    if (lg) { const uint32_t L1 = rd(owner + ACT_LOCKBLK), h2 = ok(L1, 0x200) ? rd(L1 + 304u) : 0u; static int lastc = -1; if (ok(h2, 0x40)) { const int c = call2(ctx, LOCK_NEAREST_CORE, h2, L1) != 0; if (c != lastc) { lastc = c; std::fprintf(stderr, "[LOCKHOLD] t=%.2f EX core out: %d (ctrl L %d)\n", dissidia_battle_age() / 60.0f, c, (rd(ctrl) & BTN_L) ? 1 : 0); } } }
    if ((ENV_HOT("PSPRECOMP_LOCKHOLD_TESTCORE") != nullptr)) {   // test aid: log the EX cores' state words (+1364: 0 idle, 1 appearing, 2 out)
        static std::map<uint32_t, uint32_t> sv;
        const uint32_t w = rd(0x089D4958u);
        for (uint32_t pp = ok(w, 0x80) ? rd(w + 12u) : 0u, n = 0; ok(pp, 0x600) && n < 80; pp = rd(pp + 0x4A0u), n++) {
            if (g_r[psp_off((pp + 0x542u))] != 6) continue;
            const uint32_t st = rd(pp + 1364u), f = rd(pp + 1360u);
            if (!sv.count(pp) || sv[pp] != (st << 8 | (f & 0xFF))) { sv[pp] = st << 8 | (f & 0xFF); std::fprintf(stderr, "[LOCKHOLD] t=%.2f core %08X +1364 %u +1360 %08X\n", dissidia_battle_age() / 60.0f, pp, st, f); }
        }
    }
    if (lg) { static std::map<uint32_t, int> sl; const int sc = static_cast<int16_t>(rd(owner + 0x180u)); if (!sl.count(owner) || sl[owner] != sc) { sl[owner] = sc; std::fprintf(stderr, "[LOCKHOLD] t=%.2f script %d aim %08X\n", dissidia_battle_age() / 60.0f, sc, rd(owner + ACT_AIM)); } }
    if (!g_orig_lhandler) { g_orig_lhandler = ovl_battle_lookup(LOCK_L_HANDLER); if (g_orig_lhandler) psp_dispatch_register(LOCK_L_HANDLER, lhandler_hook); }
    // The hook runs more than once for a fighter within one gameplay step, so the hold advances by the change of the
    // battle age (one per logic step) and each step is looked at once; counting calls would turn a short tap into a
    // hold.
    const float now = dissidia_battle_age();
    if (h.last >= 0.f && now < h.last) { h = Hold(); h.gen = gen; }   // the age restarted (a new battle)
    if (h.last >= 0.f && now == h.last) return;                        // same step, already looked at
    const float dt = h.last < 0.f ? 0.f : now - h.last; h.last = now;
    if (static const bool tw = (ENV_HOT("PSPRECOMP_LOCKHOLD_TEST_WMARK") != nullptr); tw) {   // test aid (tagteam_test mp_rb_lockhold_journal): a write by wr() must mark its line in the journal
        const uint32_t L0 = rd(owner + ACT_LOCKBLK), q = ok(L0, 0x200) ? rd(L0 + 304u) : 0u; const uint8_t* m = psp_wmap_get();
        if (m && ok(q, 0x40)) { const uint32_t ln = psp_off((q + 28u)) >> 6;
            if (!m[ln]) { static int n = 0, bad = 0; wr(q + 28u, rd(q + 28u)); n++; if (!m[ln]) bad++;
                if (bad == 1 && !m[ln]) std::fprintf(stderr, "[LOCKHOLD] test: journal: the selector write at %08X left its line unmarked\n", q + 28u);
                if (n % 100 == 0) std::fprintf(stderr, "[LOCKHOLD] test: journal: %d writes checked, %d left unmarked\n", n, bad); } }
    }
    const bool down = (rd(ctrl) & BTN_L) != 0;
    if (lg) { static int pl = -1; if ((down ? 1 : 0) != pl) { pl = down ? 1 : 0; std::fprintf(stderr, "[LOCKHOLD] t=%.2f ctrl L %s\n", now / 60.0f, down ? "DOWN" : "up"); } }
    // [EXTRAL] A human-driven extra keeps the override look target of its CPU set-up (+252), and retail calls the L
    // toggle only while +252 is 0. So on the press of the extra's L (synced controller word) the override is cleared
    // (tagteam.cpp dissidia_tagteam_extra_lpress) and release handling and lock_mode_hook work as for a seat fighter.
    const bool was_down = h.ldown;
    { static const bool xl_old = (ENV_HOT("PSPRECOMP_TAGTEAM_EXTRAL_OLD") != nullptr);
      if (!xl_old && down && !h.ldown && dissidia_tagteam_human_extra(owner)) dissidia_tagteam_extra_lpress(owner);
      h.ldown = down; }
    // Exactly two clean taps (no hold, no other button) with at most TAP2_AGE between them, then no third press for as
    // long: the closest enemy. A tapped-through cycle (three or more) never jumps; each tap cycles as always meanwhile.
    if (static const bool t2off = ENV_HOT("PSPRECOMP_LOCKHOLD_TAP2_OFF") != nullptr; lockon_old() && !t2off) {
        const bool late = now - h.tap_at > TAP2_AGE;
        if (!down && was_down) { h.taps = !h.fired && h.age < HOLD_AGE ? h.taps + 1 : 0; h.tap_at = now; }
        else if (h.taps && late && !was_down) { const bool two = h.taps == 2 && !down; h.taps = 0; if (two) dissidia_tagteam_lock_closest(owner); }
    }
    // the raw pad word of this fighter (PSP button bits + the lock command)
    const uint32_t slot = rd(ctrl + 0x40u), pad = ok(slot, 0x10) ? rd(slot) : 0u;
    if (!lockon_old()) {
        const uint32_t cmd = (pad & lockin::CMD_MASK) >> lockin::CMD_SHIFT;
        const bool fresh = cmd != h.cmd; h.cmd = cmd;
        if (fresh && cmd == lockin::LIST && !h.list) list_open(owner, h);
        else if (fresh && cmd && cmd != lockin::LIST) lock_command(ctx, owner, cmd, h);
    }
    h.calls++;
    // (a gap longer than 4 age units, e.g. a load, counts as one step at most)
    if (down) { if (h.age == 0.f && !h.fired) h.swallow = false; if (!h.fired) h.age += dt < 4.f ? dt : 4.f; } else { h.age = 0.f; h.fired = false; h.calls = 0; }
    { static const bool combo_old = (ENV_HOT("PSPRECOMP_LOCKHOLD_COMBO_OLD") != nullptr);
      if (!combo_old && down && h.list && (rd(ctrl) & BTN_OTHER)) { h.list = false; h.swallow = false; }   // L + a button: the game's combo, the list goes
      if (!combo_old && down && !h.fired && (rd(ctrl) & BTN_OTHER)) { h.fired = true; h.swallow = false; if (lg) std::fprintf(stderr, "[LOCKHOLD] t=%.2f L + another button (%08X): a combo, not a hold\n", now / 60.0f, rd(ctrl) & BTN_OTHER); } }
    if (!lockon_old()) {
        uint32_t f[6]; int ids[6];
        if (!h.fired && h.age >= HOLD_AGE && dissidia_tagteam_lock_enemies(owner, f, ids) > 0) {
            h.fired = true; h.swallow = true;   // (the release is no lock toggle)
            if (!h.list) list_open(owner, h);
        }
        if (h.list) list_step(ctx, owner, h, pad, down || h.cmd == lockin::LIST);
        h.dpad = pad;
        return;
    }
    if (h.fired || h.age < HOLD_AGE) return;
    const uint32_t L = rd(owner + ACT_LOCKBLK), h1 = ok(L, 0x200) ? rd(L + 304u) : 0u;
    if (!ok(h1, 0x40) || rd(L + 264u) != 1) return;   // wait for a lock (mode 1) to hold on
    h.fired = true;   // once per hold
    const bool core = call2(ctx, LOCK_NEAREST_CORE, h1, L) != 0;
    if (core) { h.swallow = true; wr(h1 + 28u, 2); dissidia_tagteam_lockhold_core(owner); }
    if (lg || (ENV_HOT("PSPRECOMP_TAGTEAM_LOG") != nullptr)) std::fprintf(stderr, "[LOCKHOLD] t=%.2f owner %08X L held %.0f (%d steps): %s\n", dissidia_battle_age() / 60.0f, owner, h.age, h.calls, core ? "lock on the EX core" : "no EX core out, nothing changes");
}

// camera.cpp, for the headset's view (read only): L was just tapped and the next press may still move the lock on.
bool dissidia_lock_choosing(uint32_t owner) {
    static const bool old = ENV_HOT("PSPRECOMP_VR_LOCKTAP_OLD") != nullptr;
    const auto it = g_hold.find(owner);
    return !old && it != g_hold.end() && (it->second.list || (it->second.taps > 0 && !it->second.fired)) && dissidia_battle_age() - it->second.last < 30.f;   // (0.5 s without a step: nobody counts the taps any more)
}

// Rollback (rollback.cpp P_host_save / P_host_load): the hold state (counter, once-per-hold, swallowed release) is
// per-frame state of the synced input and is restored to the re-simulated frame's start; otherwise re-simulated ticks
// count the hold again and the copies' locks part.
void dissidia_lockhold_host_save(std::vector<uint8_t>* out) {
    for (const auto& [owner, h] : g_hold) {
        const size_t at = out->size(); out->resize(at + 4 + sizeof(Hold));
        std::memcpy(out->data() + at, &owner, 4); std::memcpy(out->data() + at + 4, &h, sizeof(Hold));
    }
}
void dissidia_lockhold_host_load(const uint8_t* p, size_t n) {
    g_hold.clear();
    for (size_t at = 0; at + 4 + sizeof(Hold) <= n; at += 4 + sizeof(Hold)) { uint32_t owner; Hold h; std::memcpy(&owner, p + at, 4); std::memcpy(&h, p + at + 4, sizeof(Hold)); g_hold[owner] = h; }
}
