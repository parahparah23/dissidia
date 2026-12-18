// games/dissidia/runtime/labyrinth_log.cpp - [LABY] diagnostic log for the Labyrinth (issue #82: a door card keeps showing
// "Unlock: Win battle" after a battle was won on the floor). Logging only, no behaviour change.
//
// PSPRECOMP_LABY_LOG: 1 (default) = the events below, rate-limited; 0 = off (nothing is hooked); 2 = verbose (full 132-byte card dumps, the
// whole scene struct is diffed, the battle-result record is dumped, more lines).
//
// What the menu overlay's Labyrinth code looks like (read from the recompiled overlay, 0x089EF000..0x08A07000; "obj" is the scene widget every
// function gets in a0, "S" = *(obj + 0x14C) is the Labyrinth state, a big struct):
//   S+10033 (u8)      number of cards in the hand            S+10036 (u16) medals           S+10020 (u32) state flags
//   S+10700 + i*132   hand card i:  +0 u8 type (6 = door)    +4 u32 flags: 0x4000 has a condition, 0x8000 unlocked, 0x40000 "event seen" (pending),
//                     0x400000 unlock fx                    +8 u16 door-definition key  +14 u8 condition kind (!=0 -> flag 0x4000)
//                     +15 u8 event kind the condition waits for, +16 u16 its id/parameter, +18 u8 count needed, +19 u8 progress count
//   S+13172 (s32)     selected card, 1-based (0 = none); a selected card's address is S+10568 + idx*132
//   *(S+108)          4 condition records of 6 bytes (u8 need, u8 kind, u16 key, u16 param) found by the door's key (FUN_089F0AE4)
// Functions wrapped (all menu overlay; the wrappers hand over to the retail function and only read memory):
//   0x089F1CFC door card init at deal time (copies the condition record into the card)        0x089F24D8 battle-result events -> 0x089F2448 per pair
//   0x089F2448 (obj, kind, id): marks the hand's un-unlocked door cards whose +15/+16 equal (kind, id) with flag 0x40000
//   0x089F2334 (obj, flag): consumes 0x40000 (progress +1) / force flag for condition-less doors, calls 0x089F1E50(obj, card, force) = unlock when progress >= need
//   0x089F8914 "can this card be used" (door: flag 0x8000 must be set)       0x089F6D10 / 0x089F69FC the step after a battle / a card was played
//   0x089F43D8 cursor changed -> description text of the selected card
// A write-watch (checkpoint hook of the dispatcher, only while the Labyrinth is up) diffs the hand cards' first 24 bytes and the state header at
// every function entry and logs each change with the last function entries ("who wrote it": the writer is among the first ring entries).
#include "psp_runtime.h"
#include "psp_memory.h"
#include "recomp.h"
#include "hle/psp_hle.h"
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <utility>

extern FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_menu_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_extra_lookup(uint32_t vaddr);
void psp_set_checkpoint_hook(void (*fn)(uint32_t addr));
int psp_func_ring_recent(uint32_t* out, int n);
void psp_func_trace_enable();

namespace {

// Clamped append: never writes past the buffer and never lets the offset run beyond it (a plain
// "o += snprintf(b + o, sizeof b - o, ...)" goes past the end once the text is truncated -> negative size -> abort).
static int apf(char* b, size_t cap, int o, const char* fmt, ...) __attribute__((format(printf, 4, 5)));
static int apf(char* b, size_t cap, int o, const char* fmt, ...) {
    if (o < 0) o = 0;
    if ((size_t)o >= cap) return (int)cap - 1;
    va_list ap; va_start(ap, fmt); int w = std::vsnprintf(b + o, cap - (size_t)o, fmt, ap); va_end(ap);
    if (w < 0) return o;
    return ((size_t)(o + w) >= cap) ? (int)cap - 1 : o + w;
}


constexpr uint32_t OVL_BASE = 0x089DD4C0u;
constexpr uint32_t LABY_LO = 0x089EF000u, LABY_HI = 0x08A07000u;   // the Labyrinth's code inside the menu overlay
constexpr uint32_t CARD0 = 10700u, CARD_STRIDE = 132u, CARD_N = 10033u, MEDALS = 10036u, SFLAGS = 10020u, SEL = 13172u;
constexpr uint32_t HDR_LO = 9984u, HDR_HI = 10200u;         // state header words that are diffed
constexpr uint32_t SCENE_BYTES = 13400u;                    // verbose: the whole state struct is diffed
constexpr int kMaxCards = 24;

int g_lvl = 1;
uint8_t* g_ram = nullptr;
bool g_active = false;
uint32_t g_obj = 0, g_scene = 0;
std::thread::id g_thread;
uint32_t g_ncards = 0;
uint8_t g_cardsnap[kMaxCards][24];
uint32_t g_hdrsnap[(HDR_HI - HDR_LO) / 4];
uint8_t g_scenesnap[SCENE_BYTES];
bool g_snap_ok = false;
uint32_t g_ovl_id = 0;
double g_last_laby_ms = 0;
int g_lines = 0, g_cursor_lines = 0, g_watch_lines = 0, g_scene_lines = 0;
std::chrono::steady_clock::time_point g_t0 = std::chrono::steady_clock::now();

double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_t0).count(); }
int line_cap() { return g_lvl >= 2 ? 40000 : 6000; }

void lab(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void lab(const char* fmt, ...) {
    if (g_lines >= line_cap()) { if (g_lines == line_cap()) { g_lines++; std::fprintf(stderr, "[LABY] line cap reached, further lines dropped\n"); } return; }
    g_lines++;
    char buf[1024];
    va_list ap; va_start(ap, fmt); std::vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    std::fprintf(stderr, "[LABY] %9.1f %s\n", now_ms(), buf);
}

bool ok(uint32_t a) { return g_ram && (a & 0x0F000000u) >= 0x08000000u && (a & 0x0F000000u) <= 0x09000000u; }
uint32_t rw(uint32_t a) { uint32_t v = 0; if (ok(a)) std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
uint32_t rh(uint32_t a) { uint16_t v = 0; if (ok(a)) std::memcpy(&v, g_ram + psp_off(a), 2); return v; }
uint32_t rb(uint32_t a) { return ok(a) ? g_ram[psp_off(a)] : 0u; }
uint32_t overlay_id() { return rw(OVL_BASE); }
uint32_t scene_of(uint32_t obj) { return rw(obj + 332u); }
uint32_t card_addr(uint32_t S, uint32_t i) { return S + CARD0 + i * CARD_STRIDE; }
uint32_t ncards(uint32_t S) { uint32_t n = rb(S + CARD_N); return n > kMaxCards ? kMaxCards : n; }

void card_str(char* out, size_t n, uint32_t c) {
    std::snprintf(out, n, "type=%u flags=%08X key=%04X kind=%u ev=%u id=%04X need=%u prog=%u price=%d",
                  rb(c), rw(c + 4), rh(c + 8), rb(c + 14), rb(c + 15), rh(c + 16), rb(c + 18), rb(c + 19), (int)(int16_t)rh(c + 20));
}

void dump_card(const char* tag, uint32_t S, uint32_t i) {
    const uint32_t c = card_addr(S, i);
    char s[256]; card_str(s, sizeof s, c);
    lab("%s card[%u] @%08X %s", tag, i, c, s);
    if (g_lvl >= 2) {
        char h[600] = ""; int o = 0;
        for (uint32_t k = 0; k < CARD_STRIDE; k += 4) o = apf(h, sizeof h, o, "%08X ", rw(c + k));
        lab("%s card[%u] raw %s", tag, i, h);
    }
}

void dump_hand(const char* tag, uint32_t S) {
    const uint32_t n = ncards(S);
    lab("%s hand: cards=%u sel=%d medals=%u sflags=%08X scene=%08X", tag, n, (int)rw(S + SEL), rh(S + MEDALS), rw(S + SFLAGS), S);
    for (uint32_t i = 0; i < n; i++) dump_card(tag, S, i);
}

void dump_header(const char* tag, uint32_t S) {
    char h[1500] = ""; int o = 0;
    for (uint32_t a = HDR_LO; a < HDR_HI; a += 4) { if (a % 32 == 0) o = apf(h, sizeof h, o, "\n   +%u:", a); o = apf(h, sizeof h, o, " %08X", rw(S + a)); }
    lab("%s state header words +%u..+%u:%s", tag, HDR_LO, HDR_HI, h);
}

void dump_conds(const char* tag, uint32_t S) {
    const uint32_t tbl = rw(S + 108u), defs = rw(S + 100u);
    char h[400] = ""; int o = 0;
    for (int i = 0; i < 4; i++) { const uint32_t e = tbl + 6u * i; o = apf(h, sizeof h, o, " [%d need=%u kind=%u key=%04X param=%04X]", i, rb(e + 24), rb(e + 25), rh(e + 26), rh(e + 28)); }
    lab("%s floor condition records (*(S+108)=%08X, doors *(S+100)=%08X):%s", tag, tbl, defs, h);
}

void snapshot(uint32_t S) {
    g_ncards = ncards(S);
    for (uint32_t i = 0; i < g_ncards; i++) for (int k = 0; k < 24; k++) g_cardsnap[i][k] = (uint8_t)rb(card_addr(S, i) + k);
    for (uint32_t a = HDR_LO; a < HDR_HI; a += 4) g_hdrsnap[(a - HDR_LO) / 4] = rw(S + a);
    if (g_lvl >= 2 && ok(S) && ok(S + SCENE_BYTES)) std::memcpy(g_scenesnap, g_ram + psp_off(S), SCENE_BYTES);
    g_snap_ok = true;
}

void ring_str(char* out, size_t n) {
    uint32_t r[8]; psp_func_ring_recent(r, 8);
    std::snprintf(out, n, "ring %08X %08X %08X %08X %08X %08X %08X %08X", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
}

// the write-watch: runs at every function entry while the Labyrinth state is known (dispatcher checkpoint hook)
// the battle-result record (FUN_088F29C4 returns the constant 0x09B698D8): nothing in the recompiled code stores to its u16 arrays (+504/+524/+544),
// so find out who does. Watches a few words always (not only while the Labyrinth is up) and logs each change with the function ring.
constexpr uint32_t REC = 0x09B698D8u;
constexpr uint32_t kRecOff[] = { 0, 4, 8, 504, 508, 524, 528, 544 };
uint32_t g_recsnap[8]; bool g_recinit = false; int g_reclines = 0;
void rec_watch(uint32_t entering) {
    if (!g_ram) return;
    if (!g_recinit) { for (int i = 0; i < 8; i++) g_recsnap[i] = rw(REC + kRecOff[i]); g_recinit = true; return; }
    for (int i = 0; i < 8; i++) {
        const uint32_t nw = rw(REC + kRecOff[i]);
        if (nw == g_recsnap[i]) continue;
        if (g_reclines < 400) {
            g_reclines++; char rs[160]; ring_str(rs, sizeof rs);
            lab("RESULT-RECORD write +%u: %08X -> %08X entering=%08X overlay=%u %s", kRecOff[i], g_recsnap[i], nw, entering, overlay_id(), rs);
        }
        g_recsnap[i] = nw;
    }
}

// wide watch: the 1 KB around the record (0x09B69800..0x09B69C00), compared every 256th function entry (a writer that uses another offset / a bulk copy)
constexpr uint32_t WLO = 0x09B69800u, WN = 256;
uint32_t g_widesnap[WN]; bool g_wideinit = false; int g_widelines = 0; uint32_t g_widecnt = 0;
void wide_watch(uint32_t entering, bool force) {
    if (!g_ram || (!force && (++g_widecnt & 255u))) return;
    if (!g_wideinit) { for (uint32_t i = 0; i < WN; i++) g_widesnap[i] = rw(WLO + 4 * i); g_wideinit = true; return; }
    for (uint32_t i = 0; i < WN; i++) {
        const uint32_t nw = rw(WLO + 4 * i);
        if (nw == g_widesnap[i]) continue;
        if (g_widelines < 200) { g_widelines++; char rs[160]; ring_str(rs, sizeof rs); lab("WIDE-WRITE %08X: %08X -> %08X (record+%d) entering=%08X overlay=%u %s", WLO + 4 * i, g_widesnap[i], nw, (int)(WLO + 4 * i) - (int)REC, entering, overlay_id(), rs); }
        g_widesnap[i] = nw;
    }
}

void watch(uint32_t entering) {
    rec_watch(entering);
    wide_watch(entering, false);
    if (!g_active || !g_snap_ok || std::this_thread::get_id() != g_thread) return;
    const uint32_t id = overlay_id();
    if (id != g_ovl_id) { lab("overlay id %u -> %u (%s)", g_ovl_id, id, id == 1 ? "battle" : id == 2 ? "menu" : id == 3 ? "extra" : "?"); g_ovl_id = id; }
    if (entering >= LABY_LO && entering < LABY_HI && id == 2) g_last_laby_ms = now_ms();
    else if (id == 2 && now_ms() - g_last_laby_ms > 3000.0 && g_last_laby_ms > 0) {
        lab("exit: no Labyrinth function entered for 3 s (scene=%08X)", g_scene);
        g_active = false; g_snap_ok = false; return;
    }
    if (id == 1) return;    // battle overlay resident: the state struct is idle (its heap block stays)
    const uint32_t S = g_scene;
    if (scene_of(g_obj) != S) { lab("scene pointer of obj %08X changed %08X -> %08X (state released: battle overlay swap or leaving the Labyrinth)", g_obj, S, scene_of(g_obj)); g_active = false; g_snap_ok = false; return; }
    char rs[160];
    const uint32_t n = ncards(S);
    if (n != g_ncards) {
        ring_str(rs, sizeof rs);
        lab("WATCH hand size %u -> %u entering=%08X %s", g_ncards, n, entering, rs);
        dump_hand("   now", S);
        snapshot(S);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t c = card_addr(S, i);
        if (std::memcmp(g_ram + psp_off(c), g_cardsnap[i], 24) == 0) continue;
        for (uint32_t k = 0; k < 24; k += 4) {
            uint32_t o; std::memcpy(&o, &g_cardsnap[i][k], 4); const uint32_t nw = rw(c + k);
            if (o == nw) continue;
            if (g_watch_lines < 3000) {
                g_watch_lines++; ring_str(rs, sizeof rs);
                lab("WATCH card[%u] type=%u +%u: %08X -> %08X entering=%08X %s", i, rb(c), k, o, nw, entering, rs);
            }
        }
        for (int k = 0; k < 24; k++) g_cardsnap[i][k] = (uint8_t)rb(c + k);
    }
    for (uint32_t a = HDR_LO; a < HDR_HI; a += 4) {
        uint32_t& o = g_hdrsnap[(a - HDR_LO) / 4]; const uint32_t nw = rw(S + a);
        if (o == nw) continue;
        if (g_watch_lines < 3000) {
            g_watch_lines++; ring_str(rs, sizeof rs);
            lab("WATCH state +%u: %08X -> %08X entering=%08X %s", a, o, nw, entering, rs);
        }
        o = nw;
    }
    if (g_lvl >= 2 && ok(S + SCENE_BYTES) && g_scene_lines < 400 && std::memcmp(g_ram + psp_off(S), g_scenesnap, SCENE_BYTES) != 0) {
        for (uint32_t a = 0; a < SCENE_BYTES && g_scene_lines < 400; a += 4) {
            if (a >= CARD0 && a < CARD0 + kMaxCards * CARD_STRIDE) continue;   // cards are watched above
            if (a >= HDR_LO && a < HDR_HI) continue;
            uint32_t o; std::memcpy(&o, &g_scenesnap[a], 4); const uint32_t nw = rw(S + a);
            if (o == nw) continue;
            g_scene_lines++; ring_str(rs, sizeof rs);
            lab("SCENE +%u: %08X -> %08X entering=%08X %s", a, o, nw, entering, rs);
        }
        std::memcpy(g_scenesnap, g_ram + psp_off(S), SCENE_BYTES);
    }
}

// first sight of a Labyrinth scene (or a new one): log the entry and start the watch
void note_obj(uint32_t obj, const char* from) {
    const uint32_t S = scene_of(obj);
    if (!ok(S) || S == 0) return;
    if (g_active && g_obj == obj && g_scene == S) { g_last_laby_ms = now_ms(); return; }
    g_active = true; g_obj = obj; g_scene = S; g_thread = std::this_thread::get_id(); g_ovl_id = overlay_id(); g_last_laby_ms = now_ms();
    g_watch_lines = 0; g_scene_lines = 0;
    lab("ENTER Labyrinth (first seen in %s): obj=%08X scene=%08X overlay=%u", from, obj, S, g_ovl_id);
    dump_hand("   enter", S);
    dump_conds("   enter", S);
    if (g_lvl >= 2) dump_header("   enter", S);
    psp_func_trace_enable();
    snapshot(S);
}

// ---- wrappers ------------------------------------------------------------------------------------------------------------------------------

constexpr uint32_t kAddr[] = { 0x089F1CFCu, 0x089F24D8u, 0x089F2448u, 0x089F2334u, 0x089F1E50u, 0x089F8914u, 0x089F6D10u, 0x089F69FCu, 0x089F43D8u };
constexpr int kN = sizeof kAddr / sizeof kAddr[0];
FuncPtr g_orig[kN];

// the retail function that is meant: our hook is registered by address, so a battle / extra overlay's function at the same address must still run its own
void call_orig(int i, uint8_t* rdram, recomp_context* ctx) {
    FuncPtr f = g_orig[i];
    const uint32_t id = overlay_id();
    if (id != 2) {
        f = id == 1 ? dissidia_ovl_battle_lookup(kAddr[i]) : id == 3 ? dissidia_ovl_extra_lookup(kAddr[i]) : nullptr;
        if (!f) { ctx->r[2] = 0; return; }
    }
    f(rdram, ctx);
}

template <int I> void wrap(uint8_t* rdram, recomp_context* ctx) {
    if (overlay_id() != 2) { call_orig(I, rdram, ctx); return; }
    const uint32_t a0 = (uint32_t)ctx->r[4], a1 = (uint32_t)ctx->r[5], a2 = (uint32_t)ctx->r[6];
    note_obj(a0, I == 0 ? "door init" : "card/event fn");
    const uint32_t S = scene_of(a0);
    char s[300];
    switch (I) {
    case 0: {   // 0x089F1CFC(obj, card): door card init at deal time
        call_orig(I, rdram, ctx);
        char cs[256]; card_str(cs, sizeof cs, a1);
        const uint32_t idx = (a1 >= S + CARD0) ? (a1 - S - CARD0) / CARD_STRIDE : 0xFFFF;
        lab("DEAL door init: card[%u] @%08X %s", idx, a1, cs);
        dump_conds("   deal", S);
        if (g_lvl >= 2) dump_card("   deal", S, idx < kMaxCards ? idx : 0);
        break;
    }
    case 1: {   // 0x089F24D8(obj): battle-result events
        {   // the record FUN_088F29C4 returns: u16 event kinds at +504, u16 ids at +524, u16 count at +544 (a getter: run on a register copy)
            FuncPtr g = psp_dispatch_probe_lookup(0x088F29C4u);
            uint32_t rec = 0;
            if (g) { recomp_context tmp = *ctx; g(rdram, &tmp); rec = (uint32_t)tmp.r[2]; }
            const uint32_t cnt = rh(rec + 544);
            char ev[400] = ""; int o = 0;
            for (uint32_t k = 0; k < cnt && k < 20; k++) o = apf(ev, sizeof ev, o, " (%u,%04X)", rh(rec + 504 + 2 * k), rh(rec + 524 + 2 * k));
            lab("BATTLE-RESULT events: begin (obj=%08X) record=%08X event count=%u:%s", a0, rec, cnt, ev);
            if (g_lvl >= 2 || cnt == 0) {
                char h[2400] = ""; int q = 0;
                for (uint32_t k = 0; k < 560; k += 4) { if (k % 64 == 0) q = apf(h, sizeof h, q, "\n   +%u:", k); q = apf(h, sizeof h, q, " %08X", rw(rec + k)); }
                lab("   record words:%s", h);
            }
        }
        dump_hand("   before", S);
        call_orig(I, rdram, ctx);
        lab("BATTLE-RESULT events: end, v0=%u", (uint32_t)ctx->r[2]);
        dump_hand("   after", S);
        break;
    }
    case 2: {   // 0x089F2448(obj, kind, id): an event pair against the hand's door cards
        call_orig(I, rdram, ctx);
        lab("EVENT pair kind=%u id=%04X -> matched=%u", a1 & 0xFFFF, a2 & 0xFFFF, (uint32_t)ctx->r[2] & 0xFF);
        break;
    }
    case 3: {   // 0x089F2334(obj, flag)
        lab("CONSUME pending (flag=%u) begin", a1 & 0xFF);
        if (g_lvl >= 1) dump_hand("   before", S);
        call_orig(I, rdram, ctx);
        dump_hand("   after", S);
        break;
    }
    case 4: {   // 0x089F1E50(obj, card, force): unlock when progress >= need
        char b[256]; card_str(b, sizeof b, a1);
        call_orig(I, rdram, ctx);
        char c[256]; card_str(c, sizeof c, a1);
        lab("UNLOCK-CHECK force=%u card@%08X %s => v0=%u; now %s", a2 & 0xFF, a1, b, (uint32_t)ctx->r[2] & 0xFF, c);
        break;
    }
    case 5: {   // 0x089F8914(obj): can the selected card be used
        const int sel = (int)rw(S + SEL);
        call_orig(I, rdram, ctx);
        if (sel > 0 && sel <= (int)kMaxCards) {
            const uint32_t c = S + 10568u + (uint32_t)sel * CARD_STRIDE;
            card_str(s, sizeof s, c);
            lab("USE-CHECK sel=%d medals=%u %s => %s (v0=%u)", sel, rh(S + MEDALS), s, ctx->r[2] ? "ACCEPTED" : "REFUSED", (uint32_t)ctx->r[2]);
        } else lab("USE-CHECK sel=%d => v0=%u", sel, (uint32_t)ctx->r[2]);
        break;
    }
    case 6: case 7: {   // 0x089F6D10 / 0x089F69FC: the step after a battle / a played card
        lab("%s begin sflags=%08X points-or-flags(+10020)", I == 6 ? "POST-BATTLE step" : "POST-CARD step", rw(S + SFLAGS));
        call_orig(I, rdram, ctx);
        lab("%s end sflags=%08X v0=%u", I == 6 ? "POST-BATTLE step" : "POST-CARD step", rw(S + SFLAGS), (uint32_t)ctx->r[2]);
        dump_hand("   after", S);
        break;
    }
    case 8: {   // 0x089F43D8(obj): cursor changed
        call_orig(I, rdram, ctx);
        if (g_cursor_lines < 400) {
            g_cursor_lines++;
            const int sel = (int)rw(S + SEL);
            if (sel > 0 && sel <= (int)kMaxCards) { card_str(s, sizeof s, S + 10568u + (uint32_t)sel * CARD_STRIDE); lab("CURSOR sel=%d %s", sel, s); }
            else lab("CURSOR sel=%d", sel);
        }
        break;
    }
    default: call_orig(I, rdram, ctx);
    }
    (void)a2;
}

template <int... Is> void install_all(std::integer_sequence<int, Is...>) {
    static const FuncPtr w[] = { wrap<Is>... };
    for (int i = 0; i < kN; i++) {
        g_orig[i] = dissidia_ovl_menu_lookup(kAddr[i]);
        if (g_orig[i]) psp_dispatch_register(kAddr[i], w[i]);
        else std::fprintf(stderr, "[LABY] no menu-overlay function at 0x%08X, not hooked\n", kAddr[i]);
    }
}

}  // namespace

// called from the finish-start hook of every battle (tagteam.cpp): the battle state words and which branch the hooks take
void dissidia_laby_finish_note(const char* branch, uint32_t bs) {
    if (g_lvl <= 0 || !g_ram) return;
    wide_watch(0, true);
    char b[700]; int o = 0;
    for (uint32_t k = 40; k <= 168 && ok(bs); k += 4) o += std::snprintf(b + o, sizeof b - o, " %02X:%X", k, rw(bs + k));
    int nz = 0; for (uint32_t i = 0; i < 70; i++) if (rw(REC + 4 * i)) nz++;
    lab("FINISH %s overlay=%u bs=%08X record nonzero words=%d/70 bs words:%s", branch, overlay_id(), bs, nz, b);
}

void dissidia_labyrinth_log_install(uint8_t* rdram) {
    const char* e = std::getenv("PSPRECOMP_LABY_LOG");
    g_lvl = e ? std::atoi(e) : 1;
    if (g_lvl <= 0) return;
    g_ram = rdram;
    install_all(std::make_integer_sequence<int, kN>{});
    psp_set_checkpoint_hook(watch);
    std::fprintf(stderr, "[LABY] Labyrinth log on (level %d; PSPRECOMP_LABY_LOG=0 off, 2 verbose): %d functions wrapped\n", g_lvl, kN);
}
