// what Android's performance hint is told about a frame (psp_frame_hint.h)
#include "psp_frame_hint.h"
#include <cstdio>
static int bad = 0;
static void check(const char* what, bool ok) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
int main() {
    const int64_t T = 16666667, ms = 1000000;
    check("a frame in time is told as it is", psp_frame_hint_ns(T, 12 * ms, T) == T);
    check("a late frame too", psp_frame_hint_ns(25 * ms, 12 * ms, T) == 25 * ms);
    check("a fight stuck at half the rate, the thread busy: told, so that the clock rises", psp_frame_hint_ns(2 * T, 18 * ms, T) == 2 * T);
    check("half the rate with little to do (a 30 fps menu): not told", psp_frame_hint_ns(2 * T, 5 * ms, T) == 0);
    check("a load: not told", psp_frame_hint_ns(400 * ms, 300 * ms, T) == 0);
    PspFrameKick k; int64_t got = 0; const auto run = [&](int n, int64_t interval, int64_t busy) { int kicks = 0; while (n--) kicks += (got = k.next(interval, busy, T)) > 0; return kicks; };
    check("a fight in time gets no kick", run(600, T, 13 * ms) == 0);
    check("one late frame neither", run(1, 2 * T, 18 * ms) == 0 && run(1, T, 13 * ms) == 0);
    check("stuck at half the rate: kicked after a few frames", run(10, 2 * T, 18 * ms) > 0);
    check("the kick fills the idle time, no more", got > 10 * ms && got + 18 * ms < 2 * T);
    k = {}; run(3, 2 * T, 18 * ms); const int first = run(8, 2 * T, 18 * ms), pause = run(4, 2 * T, 18 * ms);
    check("then it lets go for some frames: the kick itself keeps a frame from being in time", first >= 6 && pause <= 2);
    check("over once the frames are in time", run(100, T, 12 * ms) == 0);
    check("no use (too much work for any clock): given up, tried again much later", run(300, 2 * T, 18 * ms) < 40 && run(600, 2 * T, 18 * ms) > 0);
    k = {}; check("a menu or a load gets none", run(100, 2 * T, 5 * ms) == 0 && run(100, 12 * T, 100 * ms) == 0);
    PspFrameBehind b; const auto stay = [&](int n, int64_t interval, int64_t busy) { int on = 0; while (n--) on += b.next(interval, busy, T); return on; };
    check("frames in time: it sleeps while it waits", stay(300, T, 14 * ms) == 0);
    check("late and busy: it stays awake", stay(60, 22 * ms, 15 * ms) > 40 && b.on);
    check("in time again: it sleeps again", stay(120, T, 12 * ms) < 60 && !b.on);
    check("but stays on the fastest core until its work is small", b.fast_core && (stay(120, T, 5 * ms), !b.fast_core));
    b = {}; check("late, but not because of this thread: it sleeps", stay(300, 25 * ms, 6 * ms) == 0);
    b = {}; check("a menu or a load: it sleeps", stay(100, 12 * T, 150 * ms) == 0);
    PspGameBehind g; const auto game = [&](int n, int64_t busy, bool ok = true) { bool h = false; while (n--) h = g.next(busy, 2 * T, ok); return h; };
    check("a game frame with little work: the game's thread stays on any core", !game(600, 9 * ms));
    check("one frame with a rollback's repeats: the fastest core", game(1, 45 * ms));
    check("kept between two rollbacks", game(250, 9 * ms) && game(1, 45 * ms) && game(250, 9 * ms));
    check("let go ten seconds after the last", !game(100, 9 * ms));
    check("a load is no reason, and ends it", !game(1, 900 * ms) && game(1, 45 * ms) && !game(1, 900 * ms));
    check("never in Battery Saver", !game(5, 45 * ms, false));
    // the render thread stays awake in a fight that does not reach its frame rate (PspStayAwake)
    PspStayAwake a; int64_t t = 0; const auto go = [&](int n, int64_t interval, bool fight) { bool on = false; while (n--) on = a.frame(t += interval, fight, T); return on; };
    check("a fight in time: asleep between frames as before", !go(600, T, true));
    check("a hitch is no reason", !go(1, 900 * ms, true) && !go(300, T, true));
    check("too slow for two seconds: awake", !go(30, 27 * ms, true) && go(60, 27 * ms, true));
    check("awake for the rest of the fight: asleep, the clock would fall again", go(1200, T, true));
    check("the graphics card draws the pictures between (frame replay): asleep, however slow", !a.frame(t += T, true, T, true) && [&] { bool on = false; for (int i = 0; i < 300; i++) on |= a.frame(t += 27 * ms, true, T, true); return !on; }());
    check("replay over, still too slow: awake again", go(200, 27 * ms, true));
    check("the fight is over: asleep", !go(1, T, false));
    check("a slow menu: asleep", !go(300, 2 * T, false));
    check("no frame rate set: asleep", !a.frame(t += ms, true, 0) && [&] { bool on = false; for (int i = 0; i < 300; i++) on |= a.frame(t += 27 * ms, true, 0); return !on; }());
    std::printf("%d failed\n", bad);
    return bad != 0;
}
