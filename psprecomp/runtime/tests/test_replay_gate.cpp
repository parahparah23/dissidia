// psp_replay_gate.h: frame replay is left out where it does not show more pictures than drawing every one.
#include "psp_replay_gate.h"
#include <cstdio>
static int bad = 0;
static void check(bool ok, const char* what) { if (!ok) bad++; std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); }
struct Run { ReplayGate g; double t = 0, pics = 0; int offs = 0; double off_ms = 0; bool on = true;
    void play(double ms, double with, double without, double goal, bool fight = true) { for (const double end = t + ms; t < end; t += 2) { pics += (on ? with : without) * 0.002; const bool o = g.step(t, fight, on, uint32_t(pics), goal); if (on && !o) offs++; if (!o) off_ms += 2; on = o; } } };
int main() {
    { Run r; r.play(60000, 36, 100, 120); check(!r.on || r.off_ms > 40000, "36 with, 100 without: off for most of the minute"); check(r.offs <= 3, "and hardly any switching (the first off is looked at again after 5 s)"); }
    { Run r; r.play(120000, 90, 60, 90); check(r.offs == 0, "the goal is reached: never tried"); }
    { Run r; r.play(120000, 55, 40, 90); check(r.on && r.off_ms < 8000, "below the goal, but worse without: stays on"); check(r.offs <= 3, "tried seldom"); }
    { Run r; r.play(20000, 80, 91, 120); check(!r.on, "80 with, 91 without (RP6, ray tracing): off"); }
    { Run r; r.play(20000, 45, 45, 120); check(!r.on, "the same: off, it steps the game at 30 and shows it later"); }
    { Run r; r.play(20000, 58, 56, 120); check(!r.on, "58 with, 56 without (RP6): within the noise of one look, off"); }
    { Run r; r.play(20000, 95, 108, 120); check(!r.on, "79 % of the goal: compared too"); }
    { Run r; r.play(120000, 110, 60, 120); check(r.offs == 0, "nearly the goal: never tried"); }
    { Run r; r.play(20000, 36, 100, 120, false); check(r.offs == 0, "menus are not measured"); }
    { Run r; r.play(20000, 36, 100, 120); check(!r.on, "off"); r.play(400000, 118, 60, 120); check(r.on, "lighter later: on again"); }
    { Run r; r.play(2200, 45, 112, 144); r.play(60000, 144, 48, 144); check(r.on && r.offs == 0, "slow only while the fight begins: never tried"); }
    { Run r; r.play(5000, 45, 112, 144); check(!r.on, "slow for longer: tried without"); r.play(10000, 144, 48, 144); check(r.on, "and on again within 10 s, not after 30"); }
    { Run r; r.play(8000, 36, 100, 120); r.play(22000, 30, 70, 120); check(!r.on && r.offs <= 2, "heavier for both: looked at once more, off again"); r.play(20000, 25, 40, 120); check(r.offs <= 3, "and not over and over"); }
    { Run r; r.play(20000, 36, 100, 120); r.play(6000, 144, 100, 120); r.play(8000, 144, 40, 120); check(r.on, "in a long hold the drawing falls far under what it won with: on again"); }
    { Run r; r.play(20000, 36, 100, 120); r.play(8000, 144, 40, 120); r.play(120000, 120, 60, 120); check(r.on, "an early second look brought it back"); r.play(12000, 36, 100, 120); check(!r.on, "slow again: off"); r.play(10000, 120, 40, 120); check(r.on, "and that hold can be cut short too"); }
    { Run r; for (int i = 0; i < 6; ++i) { r.play(3000, 36, 100, 120); r.t += 600; } check(!r.on, "a hitch every 3 s: off all the same"); }
    return bad != 0;
}
