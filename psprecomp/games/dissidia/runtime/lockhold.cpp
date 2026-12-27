// games/dissidia/runtime/lockhold.cpp - HOLD Lock On (L, ~0.4 s) puts the lock on the EX Core when one is out; with
// none nothing changes; a tap keeps cycling. Exactly TWO quick taps lock on to the closest enemy when more than one stands
// (PSPRECOMP_LOCKHOLD_TAP2_OFF=1: off). Works in every battle mode (1v1 / tag team / FFA, offline and online).
//
// Lock-step safe (online): the decision reads only the fighter's own controller object (actor +0x5A0, filled from the
// synced pad, see tagteam_net.cpp) and counts the hold in gameplay steps (battle age changes), never the local pad or
// wall clock. It writes only the fighter's lock selector. PSPRECOMP_TAGTEAM_LOCKHOLD_OFF=1 turns it off,
// PSPRECOMP_LOCKHOLD_LOG=1 logs.
#include "psp_memory.h"
#include "psp_env_hot.h"
#include "psp_game_module.h"
#include "psp_runtime.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

extern FuncPtr ovl_battle_lookup(uint32_t vaddr);
float dissidia_battle_age();                    // framerate.cpp
uint32_t dissidia_tagteam_battle_gen();          // tagteam.cpp
void dissidia_tagteam_lockhold_core(uint32_t owner);   // tagteam.cpp: keeps the tag team's lock cycle state in step (selector now on the EX core)

bool dissidia_tagteam_lock_closest(uint32_t owner);   // tagteam.cpp: the lock goes to the closest standing enemy; false = fewer than two of them (or not locked), nothing changed
bool dissidia_tagteam_human_extra(uint32_t actor);   // tagteam.cpp: a started extra driven by a human (online)
bool dissidia_tagteam_extra_lpress(uint32_t actor);   // tagteam.cpp: the press of a human-driven extra's L (clears its stale lock override)
namespace {
constexpr uint32_t ACT_BRAIN = 0x5C4u, ACT_LOCKBLK = 0x5ACu, ACT_CTRL = 0x5A0u, LOCK_NEAREST_CORE = 0x08B40A50u;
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
    ctx->r[4] = static_cast<int32_t>(a0); ctx->r[5] = static_cast<int32_t>(a1);
    f(g_r, ctx);
    const uint32_t v = static_cast<uint32_t>(ctx->r[2]);
    *ctx = saved;
    return v;
}

struct Hold { int calls = 0; float last = -1.f, age = 0.f; bool fired = false, swallow = false; uint32_t gen = ~0u; bool ldown = false; float tap_at = 0.f; int taps = 0; };   // ldown: EXTRAL below; taps: quick clean taps in a row, tap_at: age of the last release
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
    if (static const bool t2off = ENV_HOT("PSPRECOMP_LOCKHOLD_TAP2_OFF") != nullptr; !t2off) {
        const bool late = now - h.tap_at > TAP2_AGE;
        if (!down && was_down) { h.taps = !h.fired && h.age < HOLD_AGE ? h.taps + 1 : 0; h.tap_at = now; }
        else if (h.taps && late && !was_down) { const bool two = h.taps == 2 && !down; h.taps = 0; if (two) dissidia_tagteam_lock_closest(owner); }
    }
    h.calls++;
    // (a gap longer than 4 age units, e.g. a load, counts as one step at most)
    if (down) { if (h.age == 0.f && !h.fired) h.swallow = false; if (!h.fired) h.age += dt < 4.f ? dt : 4.f; } else { h.age = 0.f; h.fired = false; h.calls = 0; }
    { static const bool combo_old = (ENV_HOT("PSPRECOMP_LOCKHOLD_COMBO_OLD") != nullptr);
      if (!combo_old && down && !h.fired && (rd(ctrl) & BTN_OTHER)) { h.fired = true; h.swallow = false; if (lg) std::fprintf(stderr, "[LOCKHOLD] t=%.2f L + another button (%08X): a combo, not a hold\n", now / 60.0f, rd(ctrl) & BTN_OTHER); } }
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
    return !old && it != g_hold.end() && it->second.taps > 0 && !it->second.fired && dissidia_battle_age() - it->second.last < 30.f;   // (0.5 s without a step: nobody counts the taps any more)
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
