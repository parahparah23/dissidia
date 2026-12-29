// Controller vibration for Dissidia: at every gameplay frame end it looks at the fighters, decides what happened to the
// fighter this machine's player drives (rumble_detect.h) and plays a pattern (runtime/include/psp_rumble.h; strength =
// Settings > Controls > Vibration). The events, their strengths and lengths: docs/vibration.md. Nothing for replays,
// watched matches or CPU fights. Online with rollback an event waits until its frame is settled. View only: reads battle
// state, never writes it (online lock-step safe).
// PSPRECOMP_RUMBLE=0..3 overrides the setting, PSPRECOMP_RUMBLE_LOG=1 logs every rumble ([RUMBLE]),
// PSPRECOMP_RUMBLE_TRACE=1 what happens to every fighter ([RTRACE]); opt-outs PSPRECOMP_RUMBLE_..._OLD=1.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "hle/psp_hle_adhoc.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "psp_rumble.h"
#include "rumble_detect.h"
#include <SDL.h>

uint32_t dissidia_player_actor();                              // framerate.cpp
bool dissidia_fighter_human(uint32_t a);                       // framerate.cpp
int dissidia_fighter_char_id(uint32_t a);                      // framerate.cpp
int dissidia_live_fighters(uint32_t* out, int max);            // framerate.cpp
int dissidia_tagteam_all_fighters(uint32_t* out, int max);     // tagteam.cpp
uint32_t dissidia_split_person1();                             // tagteam.cpp
uint32_t dissidia_tagteam_local_fighter();                     // tagteam.cpp
bool dissidia_ttnet_running();                                 // tagteam_net.cpp
bool dissidia_comm_watching();                                 // comm_battle.cpp
bool dissidia_watch_active();                                  // watch.cpp
uint32_t dissidia_rb_battle_phase();                           // rollback.cpp
bool dissidia_rb_event_clock(uint32_t* frame, uint32_t* settled);   // rollback.cpp

namespace {
using namespace rumble;
uint8_t* g_ram = nullptr;
uint32_t rd(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
float rdf(uint32_t a) { float v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
uint8_t rd8(uint32_t a) { return g_ram[psp_off(a)]; }
bool ok(uint32_t a, uint32_t n) { return psp_guest_user_ok(a, n); }
bool flag(const char* name) { const char* e = std::getenv(name); return e && *e && *e != '0'; }
bool log_on() { static const bool on = flag("PSPRECOMP_RUMBLE_LOG"); return on; }
bool trace_on() { static const bool on = flag("PSPRECOMP_RUMBLE_TRACE"); return on; }
const Old& old() {
    static const Old o = [] { Old x; x.match = flag("PSPRECOMP_RUMBLE_MATCH_OLD"); x.gauge = flag("PSPRECOMP_RUMBLE_GAUGE_OLD");
        x.assist = flag("PSPRECOMP_RUMBLE_ASSIST_OLD"); x.burst = flag("PSPRECOMP_RUMBLE_BURST_OLD"); x.paid = flag("PSPRECOMP_RUMBLE_PAID_OLD"); return x; }();
    return o;
}
// Both Bravery patterns use both motors at 0.3..0.75; a short, weak pulse on one motor is too little for a pad's motor to
// spin up. PSPRECOMP_RUMBLE_BRV_OLD=1: that weak pulse.
bool brv_old() { static const bool o = flag("PSPRECOMP_RUMBLE_BRV_OLD"); return o; }

// The game's own Bravery transfers since the last look: a foe whose Bravery comes back at the same time (after a break) shows no loss.
struct Paid { uint32_t to; int amount; } g_paid[32]; int g_npaid = 0;

int script_of(uint32_t a) { return static_cast<int16_t>(rd(a + 0x180u) & 0xFFFFu); }

// The fighter whose events this machine feels, 0 = nobody.
uint32_t me() {
    static const bool who_old = flag("PSPRECOMP_RUMBLE_WHO_OLD");   // =1: whoever the camera takes for the player, also in replays
    if (who_old) return dissidia_player_actor();
    const uint32_t bs = rd(0x089D6A10u);
    if ((ok(bs, 0x800) && rd(bs + 0x4Cu) == 9u) || dissidia_watch_active()) return 0;   // mode 9 = a Battle Replay
    if (const uint32_t p1 = dissidia_split_person1()) return p1;
    if (psp_adhoc_in_session()) {   // a watcher, or a fallen player of a tag battle, has no fighter (the camera's fallback is another player's)
        if (!dissidia_tagteam_local_fighter() && (dissidia_comm_watching() || dissidia_ttnet_running())) return 0;
        return dissidia_player_actor();
    }
    const uint32_t a = dissidia_player_actor();
    return a && dissidia_fighter_human(a) ? a : 0u;   // (the camera keeps its last answer in a CPU fight)
}

Sample look(uint32_t prev_me) {
    Sample s;
    s.me = me();
    s.phase = static_cast<int>(dissidia_rb_battle_phase());
    for (int i = 0; i < g_npaid; i++) if (g_paid[i].to == s.me) s.paid += g_paid[i].amount;
    s.moved = g_npaid > 0;
    g_npaid = 0;
    uint32_t ids[40]; int n = 0;
    if (s.me) ids[n++] = s.me;
    if (prev_me && prev_me != s.me) ids[n++] = prev_me;   // (a fallen extra leaves the lists)
    n += dissidia_live_fighters(ids + n, 4);
    n += dissidia_tagteam_all_fighters(ids + n, 32);
    for (int i = 0; i < n; i++) {
        const uint32_t a = ids[i];
        if (s.find(a) || !ok(a, 0x12D0)) continue;
        const uint32_t st = rd(a + 0x52Cu);
        if (!ok(st, 0x40)) continue;
        const int32_t pend = static_cast<int32_t>(rd(st + 0x8u));
        const int sc = script_of(a);
        Fighter f;
        f.id = a; f.chr = dissidia_fighter_char_id(a);
        f.hp = static_cast<int32_t>(rd(st + 0xCu)) - (pend > 0 ? pend : 0);
        f.hpmax = std::max(1, static_cast<int>(rd(a + 0x10B0u)));
        f.brv = static_cast<int>(rd(st + 0x14u) & 0xFFFFu); f.base = static_cast<int>(rd(st + 0x14u) >> 16);
        f.react = sc >= 500 && sc <= 798;   // FUN_08838074: a hit reaction
        f.exmode = (rd8(a + 0x5B2u) & 4u) != 0;
        f.out = rd8(a + 0x5B6u) & 0x0Cu;
        f.gauge = rdf(st + 0x1Cu);
        s.f.push_back(f);
    }
    const uint32_t c = rd(0x08A405E0u);   // the EX Burst controller: phase +0x278, attacker +0x26C, victim +0x270
    if (ok(c, 0x300) && rd(c + 0x278u) != 0) { s.burst = true; s.burst_by = rd(c + 0x26Cu); s.burst_on = rd(c + 0x270u); }
    return s;
}

using S = PspRumbleStep;
// every event has a strength slider in Settings > Controls > Vibration Strength (psp_rumble_event, generic runtime
// API); the pattern is scaled by it, 0 % = never. The keys are what settings.ini saves.
struct EvName { const char* key; const char* label; const char* help; };
const EvName k_ev[EV_N] = {
    {"ko", "Knocked out", "Knocked out\nA fading roll when your fighter is knocked out."},
    {"hp_taken", "HP attack taken", "HP attack taken\nA heavy double thump when an HP attack hits you, harder for a bigger share of your HP."},
    {"broken", "Bravery broken", "Bravery broken\nThree falling knocks when your Bravery is broken."},
    {"brv_taken", "Bravery attack taken", "Bravery attack taken\nA short buzz each time a Bravery attack hits you, harder for more Bravery lost."},
    {"hp_landed", "HP attack landed", "HP attack landed\nA punch and an echo when your HP attack connects."},
    {"brv_landed", "Bravery attack landed", "Bravery attack landed\nA short tap each time your Bravery attack hits (a multi-hit combo rattles)."},
    {"break_bonus", "Break bonus", "Break bonus\nA knock when you break a foe and take the bonus Bravery."},
    {"ex_mode", "EX Mode", "EX Mode\nA rising swell when you enter EX Mode."},
    {"burst_own", "Your EX Burst", "Your EX Burst\nA heartbeat when your EX Burst starts."},
    {"burst_other", "EX Burst on you", "EX Burst on you\nTwo dull knocks when a foe's EX Burst catches you."},
    {"assist", "Assist call", "Assist call\nA double tap when you call your assist."},
};
const char* const k_why[EV_N] = {"KO", "HP hit taken", "broken", "Bravery hit taken", "HP attack landed", "Bravery hit landed",
    "big Bravery gain (break bonus)", "EX Mode", "own EX Burst", "EX Burst (other)", "assist call"};
int g_ev_id[EV_N];
const bool g_ev_reg = [] { for (int i = 0; i < EV_N; i++) g_ev_id[i] = psp_rumble_event(k_ev[i].key, k_ev[i].label, k_ev[i].help); return true; }();

template <size_t N> void send(Ev ev, const S (&p)[N], float prio, uint32_t frame, int amount) {
    const int pct = psp_rumble_event_pct(g_ev_id[ev]);
    if (log_on()) std::fprintf(stderr, "[RUMBLE] t=%u ms event %s (priority %.2f, %zu steps, strength %d%%) f=%u amount %d\n", static_cast<unsigned>(SDL_GetTicks()), k_why[ev], static_cast<double>(prio), N, pct, frame, amount);
    psp_rumble_event_pattern(g_ev_id[ev], p, static_cast<int>(N), prio);
}

void play(const Queue::Item& it, int hpmax) {
    const Ev ev = it.hit.ev; const uint32_t f = it.frame; const int n = it.hit.amount;
    static uint32_t last[2] = {}; static int acc[2] = {};
    switch (ev) {
    case EV_KO: { static const S p[] = {{1.f, 1.f, 220}, {0.65f, 0.5f, 180}, {0.3f, 0.2f, 220}}; send(ev, p, 1.f, f, n); break; }
    case EV_HP_TAKEN: {
        const float sh = std::min(1.f, static_cast<float>(n) / (static_cast<float>(hpmax) * 0.3f));
        const S p[] = {{0.6f + 0.4f * sh, 0.45f + 0.4f * sh, 100}, {0.f, 0.f, 50}, {0.35f + 0.5f * sh, 0.2f + 0.3f * sh, 90 + static_cast<int>(90 * sh)}};
        send(ev, p, 0.6f + 0.35f * sh, f, n); break; }
    case EV_BROKEN: { static const S p[] = {{0.8f, 0.5f, 120}, {0.f, 0.f, 50}, {0.55f, 0.3f, 100}, {0.f, 0.f, 45}, {0.3f, 0.15f, 90}}; send(ev, p, 0.8f, f, n); break; }
    case EV_BRV_TAKEN: case EV_BRV_LANDED: {   // one per 4 frames (the fight runs at 30: 130 ms) at most: a multi-hit combo is a rattle, not a drone
        const int k = ev == EV_BRV_TAKEN ? 0 : 1; const uint32_t now = f;   // game frames: the same hits at any speed
        if (now - last[k] >= 18) acc[k] = 0;
        acc[k] += n;
        if (now - last[k] < 4) break;
        const float s = std::min(1.f, static_cast<float>(acc[k]) / (k ? 400.f : 600.f));
        last[k] = now; acc[k] = 0;
        if (k == 0) {
            if (brv_old()) { const S p[] = {{0.1f * s, 0.25f + 0.25f * s, 60 + static_cast<int>(60 * s)}}; send(ev, p, 0.2f + 0.15f * s, f, n); }
            else { const S p[] = {{0.35f + 0.25f * s, 0.45f + 0.3f * s, 70 + static_cast<int>(40 * s)}}; send(ev, p, 0.2f + 0.15f * s, f, n); }
        } else {
            if (brv_old()) { const S p[] = {{0.f, 0.12f + 0.2f * s, 40 + static_cast<int>(30 * s)}}; send(ev, p, 0.15f, f, n); }
            else { const S p[] = {{0.3f + 0.2f * s, 0.4f + 0.25f * s, 55 + static_cast<int>(25 * s)}}; send(ev, p, 0.15f, f, n); }
        }
        break; }
    case EV_HP_LANDED: { static const S p[] = {{0.55f, 0.75f, 90}, {0.f, 0.f, 40}, {0.3f, 0.4f, 100}}; send(ev, p, 0.55f, f, n); break; }
    case EV_BREAK_BONUS: { static const S p[] = {{0.45f, 0.6f, 120}, {0.f, 0.f, 40}, {0.25f, 0.35f, 90}}; send(ev, p, 0.5f, f, n); break; }
    case EV_EXMODE: { static const S p[] = {{0.15f, 0.1f, 90}, {0.3f, 0.25f, 90}, {0.5f, 0.45f, 110}, {0.8f, 0.7f, 150}}; send(ev, p, 0.7f, f, n); break; }
    case EV_BURST_OWN: { static const S p[] = {{0.6f, 0.35f, 100}, {0.f, 0.f, 80}, {0.75f, 0.45f, 130}, {0.f, 0.f, 200}, {0.6f, 0.35f, 100}, {0.f, 0.f, 80}, {0.75f, 0.45f, 130}}; send(ev, p, 0.85f, f, n); break; }
    case EV_BURST_OTHER: { static const S p[] = {{0.5f, 0.2f, 120}, {0.f, 0.f, 100}, {0.5f, 0.2f, 160}}; send(ev, p, 0.5f, f, n); break; }
    case EV_ASSIST: { static const S p[] = {{0.f, 0.4f, 55}, {0.f, 0.f, 55}, {0.f, 0.4f, 55}}; send(ev, p, 0.3f, f, n); break; }
    default: break;
    }
}

Sample g_last; bool g_have = false;      // the newest look
struct Kept { uint32_t frame = 0xFFFFFFFFu; Sample s; } g_ring[32];   // the looks of the last gameplay frames, for a frame simulated again
Queue g_queue;
uint32_t g_frame = 0, g_clock = 0;
void forget() { g_have = false; for (Kept& k : g_ring) k.frame = 0xFFFFFFFFu; }   // the looks (not the events still waiting)
bool confirm_old() { static const bool o = flag("PSPRECOMP_RUMBLE_CONFIRM_OLD"); return o; }   // =1: play at once, repeat what a rollback re-runs

// PSPRECOMP_RUMBLE_TRACE=1: the changes of every fighter and one line per frame, to hold the [RUMBLE] events against.
void trace(const Sample& a, const Sample& b, uint32_t frame) {
    if (a.me != b.me) std::fprintf(stderr, "[RTRACE] f=%u me %08X\n", frame, b.me);
    for (const Fighter& f : b.f) {
        const Fighter* o = a.find(f.id);
        if (o && o->hp == f.hp && o->brv == f.brv && o->react == f.react && o->out == f.out && o->exmode == f.exmode && static_cast<int>(o->gauge / 300.f) == static_cast<int>(f.gauge / 300.f)) continue;
        if (!o) o = &f;
        std::fprintf(stderr, "[RTRACE] f=%u %08X%s hp %d->%d brv %d->%d base %d react %d->%d out %d->%d as %.0f->%.0f ex %d burst %d scr %d\n", frame, f.id, f.id == b.me ? " ME" : "",
                     o->hp, f.hp, o->brv, f.brv, f.base, o->react, f.react, o->out, f.out, static_cast<double>(o->gauge), static_cast<double>(f.gauge), f.exmode, b.burst, script_of(f.id));
    }
    std::fprintf(stderr, "[RTRACE] f=%u end\n", frame);
}

void step(uint32_t frame, const Sample& from, Sample&& now, bool redone) {
    if (trace_on() && !redone) trace(from, now, frame);
    g_queue.frame(frame, detect(from, now, old()), redone && !confirm_old());
    Kept& k = g_ring[frame % 32u]; k.frame = frame; k.s = now;
    g_last = std::move(now);
}
}  // namespace

// tagteam.cpp, FUN_08AE6D2C: a hit of `actor` moves this much Bravery to him.
void dissidia_rumble_paid(uint32_t actor, int amount) { if (amount > 0 && g_npaid < 32 && !old().paid) g_paid[g_npaid++] = {actor, amount}; }

// rollback.cpp, after a re-simulated gameplay pass: what its frame said before is replaced.
void dissidia_rumble_resim(uint32_t frame) {
    if (!g_ram || !g_have || (psp_rumble_level() <= 0 && !log_on())) { g_npaid = 0; return; }
    const Kept& k = g_ring[(frame - 1u) % 32u];
    if (k.frame != frame - 1u) { g_npaid = 0; return; }
    const Sample from = k.s;   // (a copy: step writes the ring)
    step(frame, from, look(from.me), true);
}

// framerate.cpp, every frame end; running = a battle is running (its age counts), paused = the pause menu is up.
void dissidia_rumble_frame(uint8_t* rdram, bool running, bool paused) {
    g_ram = rdram;
    static bool was_paused = false;
    if (paused && !was_paused) psp_rumble_stop();
    was_paused = paused;
    static int idle = 0;
    uint32_t frame = 0, settled = 0xFFFFFFFFu;
    const bool rb = dissidia_rb_event_clock(&frame, &settled);
    if (confirm_old()) settled = 0xFFFFFFFFu;
    if (!running || (psp_rumble_level() <= 0 && !log_on() && !trace_on())) {
        forget(); g_npaid = 0;
        // a short stop of the fighters (a cut-in) keeps what waits for its frame to settle; a finished battle drops it
        if (++idle > 120) g_queue.clear();
        for (const Queue::Item& it : g_queue.take(settled)) play(it, 10000);
        return;
    }
    idle = 0;
    g_clock = rb ? frame : ++g_frame;
    Sample now = look(g_have ? g_last.me : 0u);
    const Sample from = g_have ? g_last : now;
    g_have = true;
    step(g_clock, from, std::move(now), false);
    const Fighter* f = g_last.find(g_last.me);
    for (const Queue::Item& it : g_queue.take(settled)) play(it, f ? f->hpmax : 10000);
}
