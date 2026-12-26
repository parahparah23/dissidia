// Frame generation's decisions (psp_fg_logic.h): sizes, the vsync limit, the loss window, what is sent with which value.
#include "psp_fg_logic.h"
#include "psp_fg_pace.h"
#include "psp_replay_gate.h"
#include "psp_vblank_late.h"
#include <cmath>
#include <deque>
#include <vector>
#include <cstdio>
#include <utility>

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_failed++; } } while (0)

// FgGate. A drawn-path stretch of `ms` with a drawn frame every 33 ms that costs the GPU `cost` ms; true: it went back.
static bool gate_drawn(FgGate& g, double& now, double& gpu, int ms, double cost, double want = 120) {
    double out = 0;
    for (int t = 0; t < ms; t += 33) { now += 33; gpu += cost; if (g.drawn(now, gpu, want, &out)) return true; }
    return false;
}
// a replay stretch of `ms` with the GPU busy `load` of the time
static void gate_replay(FgGate& g, double& now, double& gpu, int ms, double load) {
    for (int t = 0; t < ms; t += 8) { now += 8; gpu += 8 * load; g.replaying(now, gpu); }
}

// The back-off beside the replay gate (which compares replay with drawing while the generator is out).
static void test_beside_replay_gate() {
    {   // no retry in the middle of a comparison, however long over
        FgBackoff b;
        b.until = 1000;
        b.wait = true;
        bool retry = false;
        CHECK(b.off(5000, &retry) && !retry);
        b.wait = false;
        CHECK(!b.off(5001, &retry) && retry);
    }
    {   // generation has to beat plain drawing too where that was the faster of the two: 63 fps shown pays against replay's 44, not against 59
        for (const double plain : {0.0, 59.0}) {
            FgBackoff b;
            b.settle = 0;
            b.base = 44;
            b.plain = plain;
            bool back = false;
            for (int i = 0; i < 200 && !back; i++) back = b.add(i * 31.7, 31.7, 1, 120);   // 31.5 real + 31.5 generated
            CHECK(back == (plain > 0));
            CHECK(!back || b.saw_base == 44);   // what the lighter-scene test compares with stays as measured
        }
        FgBackoff b;
        b.plain = 59;
        b.new_fight();
        CHECK(b.plain == 0);
    }
    {   // a light moment's plain rate, then a heavy scene with no more comparisons: it costs one step back, the retry is judged without it
        FgBackoff b;
        b.settle = 0;
        b.base = 44;
        b.plain = 59;
        double t = 0;
        const auto judged = [&] { for (int i = 0; i < 200; i++) if (b.add(t += 31.7, 31.7, 1, 120)) return true; return false; };
        CHECK(judged() && b.saw_plain == 59 && b.plain == 0);
        CHECK(!b.off(t += 40000));
        b.restart_window();
        CHECK(!judged());
    }
    {   // a rate measured before a reset (mode off, another size) is not the next question's; nor one from split screen
        FgPlain p;
        FgBackoff b;
        p.offer(59, true);
        p.reset();
        p.give(b);
        CHECK(b.plain == 0);
        p.offer(59, false);
        p.give(b);
        CHECK(b.plain == 0);
        p.offer(59, true);
        p.give(b);
        CHECK(b.plain == 59);
        CHECK(!b.generating(30, true));   // nothing drawn yet: the baseline stays
        b.cur = {1000, 60};
        b.prev = {250, 15};
        CHECK(b.generating(30, true) && b.base == 60);
    }
    {   // the replay gate starts afresh after the generator ran: pictures shown meanwhile are in no comparison
        ReplayGate fresh;
        fresh.margin = 1.15;   // (as PSPRECOMP_REPLAY_GATE_OLD sets it)
        ReplayGate g = fresh;
        double t = 0, pictures = 0;
        const auto run = [&](double ms) { for (const double end = t + ms; t < end && !g.trial; t += 33) { pictures += 40 * 0.033; g.step(t, true, true, uint32_t(pictures), 120); } };
        run(1000);
        CHECK(!fg_gate_stands_still(g, fresh, false));
        CHECK(fg_gate_stands_still(g, fresh, true) && g.t0 < 0 && g.margin == 1.15);
        pictures += 100000;
        t += 5000;
        run(10000);
        CHECK(g.trial && g.with > 35 && g.with < 45);
    }
}

// psp_fg_goal is this with the mode, psp_fg_can_generate(), the game module's fight flag and the chosen rate
static void test_dynres_goal() {
    CHECK(fg_dynres_goal(0, false, true, 120, 120) == 120);  // Off
    CHECK(fg_dynres_goal(1, true, true, 120, 120) == 120);   // Fill
    CHECK(fg_dynres_goal(2, true, true, 120, 120) == 60);    // 2x in a fight: generating, replay showing, a burst or the pause menu
    CHECK(fg_dynres_goal(3, true, true, 120, 120) == 60);    // 3x: 40, rounded up to the game's next step
    CHECK(fg_dynres_goal(2, true, true, 240, 90) == 60);     // Unlocked display, 90 chosen
    CHECK(fg_dynres_goal(2, true, true, 120, 0) == 60);      // nothing chosen
    CHECK(fg_dynres_goal(2, true, false, 120, 120) == 120);  // results, world map, the next fight's intro: nothing is capped
    CHECK(fg_dynres_goal(2, false, true, 120, 120) == 120);  // stepped back, no generator, split screen
}

static void test_gate() {
    double now = 1000, gpu = 1;
    {   // the processor is too slow for replay: the GPU was idle, so the generator stays however cheap its frames are
        FgGate g;
        gate_replay(g, now, gpu, 1500, 0.4);
        g.take_over(now, gpu, true);
        CHECK(g.open && g.stay);
        CHECK(!gate_drawn(g, now, gpu, 29000, 3));
        CHECK(gate_drawn(g, now, gpu, 2000, 3));       // one more try after 30 s: it may have been a few hitches
        g.close(now, true);
        gate_replay(g, now, gpu, 1500, 0.4);
        g.take_over(now, gpu, true);                   // slow again at once: the processor, for good
        CHECK(g.stay && !gate_drawn(g, now, gpu, 600000, 3));
        g.question();   // a new fight or mode pick asks again
        CHECK(!g.stay && gate_drawn(g, now, gpu, 10000, 3));
    }
    {   // a new fight with the same values and the generator running starts with it; the load's frames decide nothing
        const FgJudged was{120, 0, 1280, 720, 11};
        FgGate g;
        CHECK(!g.next_fight(now, was));                // replay was showing: it shows the new fight's start too
        gate_replay(g, now, gpu, 1500, 0.97);
        g.take_over(now, gpu, true);
        g.judged = was;
        CHECK(!g.next_fight(now, FgJudged{120, 0, 1920, 1080, 11}) && !g.next_fight(now, FgJudged{90, 0, 1280, 720, 11}));
        CHECK(!gate_drawn(g, now, gpu, 2500, 3));
        CHECK(g.next_fight(now, was) && g.open);
        CHECK(g.settling(now + 4900) && !g.settling(now + 5100));
        CHECK(!gate_drawn(g, now, gpu, 7500, 3));      // cheap load frames: not for 5 s, then the 3 s as ever
        CHECK(gate_drawn(g, now, gpu, 2000, 3));
    }
    {   // and one that stays for the processor's sake has its one more try again, 30 s after the settle time
        FgGate g;
        gate_replay(g, now, gpu, 1500, 0.4);
        g.take_over(now, gpu, true);
        CHECK(gate_drawn(g, now, gpu, 31000, 3));      // the first fight's try
        g.close(now, true);
        gate_replay(g, now, gpu, 1500, 0.4);
        g.take_over(now, gpu, true);
        CHECK(g.next_fight(now, g.judged) && g.stay);
        CHECK(!gate_drawn(g, now, gpu, 34000, 3));
        CHECK(gate_drawn(g, now, gpu, 2000, 3));
    }
    {   // a GPU-limited take-over and a new fight that costs 80 to 100 %: the cost never says yes, so the one try
        FgGate g;
        gate_replay(g, now, gpu, 1500, 0.97);
        g.take_over(now, gpu, true);
        CHECK(!gate_drawn(g, now, gpu, 600000, 7.5));   // the first fight: by the cost alone
        CHECK(g.next_fight(now, g.judged) && !g.stay);
        CHECK(!gate_drawn(g, now, gpu, 34000, 7.5));
        CHECK(gate_drawn(g, now, gpu, 2000, 7.5));
    }
    {   // no GPU times: the generator is not carried into the next fight, or one heavy fight would keep it for the session
        FgGate g;
        g.take_over(now, gpu, true);
        CHECK(g.stay && !g.next_fight(now, g.judged));
    }
    {   // a baseline from the fight before does not step back by itself: the rate is measured first (light fight 100, this one 90 against 50)
        FgBackoff b;
        b.base = 100;
        b.carried = true;
        b.settle = 0;
        double t = 0;
        while (!b.again && t < 10000) CHECK(!b.add(t += 1000.0 / 45, 1000.0 / 45, 1, 120));
        CHECK(b.again && b.until == 0);
        for (int i = 0; i < 300 && b.again; i++) b.off_frame(20, 120, false);
        CHECK(!b.again && !b.carried && b.base == 50);
        b.settle = 0;
        for (int i = 0; i < 400; i++) CHECK(!b.add(t += 1000.0 / 45, 1000.0 / 45, 1, 120));
        CHECK(b.until == 0);
    }
    {   // only one such try a fight, also when the next stretch comes much later
        FgGate g;
        gate_replay(g, now, gpu, 1500, 0.4);
        g.take_over(now, gpu, true);
        CHECK(gate_drawn(g, now, gpu, 31000, 3));
        g.close(now, true);
        gate_replay(g, now, gpu, 20000, 0.4);
        g.take_over(now, gpu, true);
        CHECK(g.stay && !gate_drawn(g, now, gpu, 600000, 3));
    }
    {   // a reset in a new fight's first seconds (the size is judged for the first time) keeps the fight's settle time
        FgBackoff b;
        b.new_fight();
        b.reset();
        CHECK(b.settle == FgBackoff::kFight);
        b.settle = 0;
        b.reset();
        CHECK(b.settle == FgBackoff::kSettle);
    }
    {   // the GPU was the limit: back once replay would fit with room, not before the hold, and not while it would not fit
        FgGate g;
        gate_replay(g, now, gpu, 1500, 0.97);
        g.take_over(now, gpu, true);
        CHECK(g.open && !g.stay);
        CHECK(!gate_drawn(g, now, gpu, 20000, 8));     // 8 ms a frame at 120: 96 %
        CHECK(!gate_drawn(g, now, gpu, 2000, 3));      // fits, but not yet for 3 s
        CHECK(gate_drawn(g, now, gpu, 3000, 3));
        g.close(now, true);
        gate_replay(g, now, gpu, 1500, 0.97);
        g.take_over(now, gpu, true);                   // replay failed again at once: the card was not all of it, no third try
        CHECK(g.stay && !gate_drawn(g, now, gpu, 600000, 3));
    }
    {   // a close for another reason than the GPU (the back-off, a measuring pause) is no failed return
        FgGate g;
        gate_replay(g, now, gpu, 1500, 0.97);
        g.take_over(now, gpu, true);
        g.close(now, false);
        gate_replay(g, now, gpu, 1500, 0.97);
        g.take_over(now, gpu, true);
        CHECK(!g.stay);
    }
    {   // a Deck with RT Low: replay 43 to 59 pictures, drawing 77 to 88, the processor (10.5 ms a list) and the GPU (11 ms) both
        // near the limit. The generator takes over and stays, at 90 and at 120; a low target gives one return at most.
        for (double want : {90.0, 120.0}) {
            FgGate g;
            gate_replay(g, now, gpu, 1500, 0.9);
            g.take_over(now, gpu, true);
            CHECK(!gate_drawn(g, now, gpu, 600000, 11, want));
        }
        FgGate g;
        gate_replay(g, now, gpu, 1500, 0.9);
        g.take_over(now, gpu, true);
        CHECK(gate_drawn(g, now, gpu, 10000, 11, 60));
        g.close(now, true);
        gate_replay(g, now, gpu, 1500, 0.9);
        g.take_over(now, gpu, true);
        CHECK(!gate_drawn(g, now, gpu, 600000, 11, 60));
    }
    {   // the back-off does not step back to that slow replay while drawing and generating show more (base: replay's rate)
        for (const bool fill : {false, true}) {
            FgBackoff b;
            b.base = 50;
            b.settle = 0;
            double t = 0;
            bool back = false;
            for (int i = 0; i < 3000; i++) {   // 40 s: 77 real frames a second, shown 90 (Fill) or doubled to 120
                t += 1000.0 / 77;
                if (!fill || i % 6 == 0) back |= b.add(t, 1000.0 / 77, 1, fill ? 90 : 120);
                else back |= b.add(t, 1000.0 / 77, 0, 90);
            }
            CHECK(!back && b.until == 0);
        }
    }
    {   // replay off for a heavy scene (not measured as too slow): back when it is lighter
        FgGate g;
        g.take_over(now, gpu, false);
        CHECK(!g.stay);
        CHECK(!gate_drawn(g, now, gpu, 10000, 9) && gate_drawn(g, now, gpu, 8000, 3));
    }
    {   // no GPU times: at the take-over it stays; times that stop later never send it back
        FgGate g;
        for (int i = 0; i < 300; i++) g.replaying(now += 8, gpu);
        g.take_over(now, gpu, true);
        CHECK(g.stay);
        FgGate h;
        h.take_over(now, gpu, false);
        CHECK(!gate_drawn(h, now, gpu, 30000, 0));
    }
    {   // a window from before a long gap is not used
        FgGate g;
        gate_replay(g, now, gpu, 100, 0.97);
        now += 30000;
        g.replaying(now, gpu);
        CHECK(g.load < 0);
    }
    {   // another target while a way back is building up: it starts anew
        FgGate g;
        g.take_over(now, gpu, false);
        CHECK(!gate_drawn(g, now, gpu, 2000, 3, 120));
        CHECK(!gate_drawn(g, now, gpu, 2000, 3, 90));
        CHECK(gate_drawn(g, now, gpu, 3000, 3, 90));
    }
    {   // a mode picked while a way back is building up: it starts anew
        FgGate g;
        g.take_over(now, gpu, false);
        CHECK(!gate_drawn(g, now, gpu, 2000, 3));
        g.question();
        CHECK(!gate_drawn(g, now, gpu, 2000, 3));
    }
}

int main() {
    test_gate();
    test_dynres_goal();
    test_beside_replay_gate();
    {   // the back-off's question: the player's scale change is another one; a dynamic scale step and a camera cut are not inputs
        const FgJudged was{90, 90, 1280, 720, 3};
        CHECK(!(was != FgJudged{90, 90, 1280, 720, 3}));
        CHECK(was != (FgJudged{90, 90, 1280, 720, 2}));
        CHECK(was != (FgJudged{60, 90, 1280, 720, 3}));
    }
    int w, h;
    fg_scene_size(1920, 1088, 0, 0, &w, &h); CHECK(w == 0 && h == 0);                // minimised: no size, the context stays
    fg_scene_size(1920, 1088, 1920, 1088, &w, &h); CHECK(w == 1920 && h == 1088);
    fg_scene_size(1920, 1088, 960, 544, &w, &h); CHECK(w == 960 && h == 544);        // never above the picture in the window
    fg_scene_size(480, 272, 1920, 1088, &w, &h); CHECK(w == 480 && h == 272);        // never above the render target
    fg_scene_size(3840, 2176, 3840, 2176, &w, &h); CHECK(w * h <= 2560 * 1440 && w > 2500 && h > 1420);

    CHECK(fg_screen_limited(true, "FIFO") && fg_screen_limited(true, "MAILBOX"));
    CHECK(fg_screen_limited(false, "MAILBOX"));        // gamescope with vsync off: the frames above the refresh rate are dropped
    CHECK(!fg_screen_limited(false, "IMMEDIATE") && !fg_screen_limited(false, "?"));
    CHECK(fg_fixed_n(4, 1000.0 / 60, 0) == 4);         // vsync off
    CHECK(fg_fixed_n(4, 1000.0 / 60, 120) == 2);
    CHECK(fg_fixed_n(2, 1000.0 / 60, 60) == 1);
    CHECK(fg_fixed_n(2, 1000.0 / 59.9, 120) == 2);
    CHECK(fg_fixed_n(3, 1000.0 / 30, 144) == 3);
    CHECK(fg_fixed_n(2, 1000.0 / 60, 90) == 0);        // 90 at 2x: 60 real, filled up to 90 shown
    CHECK(fg_fixed_n(4, 1000.0 / 30, 60) == 2);        // 60 at 4x: 30 real, 60 shown
    CHECK(fg_fixed_n(2, 1000.0 / 60, 30) == 1);        // the game is faster than the limit

    CHECK(fg_real_cap(2, 90) == 60);                   // target / n rounded up to a multiple of 30
    CHECK(fg_real_cap(4, 60) == 30);
    CHECK(fg_real_cap(2, 60) == 30);
    CHECK(fg_real_cap(3, 120) == 60);
    CHECK(fg_real_cap(2, 120) == 60);
    CHECK(fg_real_cap(4, 240) == 60);
    CHECK(fg_real_cap(2, 175) == 90);
    CHECK(fg_real_cap(4, 30) == 30);                   // at least 30
    CHECK(fg_real_cap(0, 144) == 144 && fg_real_cap(1, 144) == 144);   // off / fill: the game draws as fast as it can

    {   // the limit changes its answer only after the new value has held for 30 real frames
        const double edge = 1.9 * 1000.0 / 60;         // 2x under 60: filled up below, 2 per real frame from here on
        FgFixed f;
        int changes = 0, last = f.update(2, edge * 0.95, 60);
        CHECK(last == 0);
        unsigned seed = 1;
        for (int i = 0; i < 3000; i++) {
            seed = seed * 1103515245u + 12345u;
            const double r = edge * (0.95 + 0.1 * ((seed >> 16) % 1001) / 1000.0);
            const int n = f.update(2, r, 60);
            changes += n != last;
            last = n;
        }
        CHECK(changes <= 1);
        f = FgFixed{};
        CHECK(f.update(2, edge * 0.8, 60) == 0);
        for (int i = 0; i < 29; i++) CHECK(f.update(2, edge * 1.2, 60) == 0);
        CHECK(f.update(2, edge * 0.8, 60) == 0);       // one frame back: the count starts again
        for (int i = 0; i < 29; i++) CHECK(f.update(2, edge * 1.2, 60) == 0);
        CHECK(f.update(2, edge * 1.2, 60) == 2);
        for (int i = 0; i < 29; i++) CHECK(f.update(2, edge * 0.8, 60) == 2);
        CHECK(f.update(2, edge * 0.8, 60) == 0);
        CHECK(f.update(4, edge * 0.8, 0) == 4);        // another mode or refresh rate counts at once
        CHECK(f.update(4, 0, 144) == 4);               // no frame time: keep
        FgFixed g;
        CHECK(g.update(2, 0, 60) == 2 && g.update(2, 1000.0 / 60, 60) == 1);   // the first measured frame counts at once
    }

    CHECK(fg_limit(60, true, true, 0) == 1e9);    // the limit: Unlocked without vsync has none for 2x/3x/4x
    CHECK(fg_limit(60, true, true, 60) == 60 && fg_limit(60, false, true, 0) == 60 && fg_limit(60, true, false, 0) == 60);
    { FgHostBudget b; CHECK(b.left() == 100); }        // slow own work is never charged
    { FgHostBudget b; b.charge(40); CHECK(b.left() == 60); }
    { FgHostBudget b; b.charge(100.4); CHECK(b.left() == 0); }

    CHECK(fg_send(false, true, true, false, true) == FgSend::Frames);
    CHECK(fg_send(true, true, true, false, true) == FgSend::Nothing);    // a reply is late
    CHECK(fg_send(false, false, true, false, true) == FgSend::Nothing);  // the host still owes a value
    CHECK(fg_send(false, true, false, false, true) == FgSend::Both);
    CHECK(fg_send(false, true, false, false, false) == FgSend::Nothing);
    CHECK(fg_send(false, true, false, true, true) == FgSend::Unshown);   // a history-only batch is out already
    CHECK(fg_send(false, true, false, true, false) == FgSend::Unshown);
    {   // every reply is late in turn: never two history-only batches without a generating one between them
        bool fed = false, history = false;
        int unsignalled = 0, unshown = 0;
        for (int i = 0; i < 100; i++) {
            const FgSend s = fg_send(false, true, fed, history, true);
            const bool late = i % 2 == 0;
            if (s == FgSend::Both) {
                CHECK(++unsignalled == 1);
                history = true;
                if (late) { fed = false; continue; }   // the history reply is late: nothing more this frame
            }
            unsignalled = 0;
            history = false;
            unshown += s == FgSend::Unshown;
            fed = !late;
        }
        CHECK(unshown > 0);
    }
    { FgLosses l; CHECK(!l.add(0)); CHECK(!l.add(10000)); CHECK(l.add(59000)); }

    // Frame Gen Mode: an unknown or missing saved value is Balanced, which opens what every version before the setting did
    CHECK(fg_quality_from("quality") == FgQuality::Quality && fg_quality_from("performance") == FgQuality::Performance);
    CHECK(fg_quality_from("balanced") == FgQuality::Balanced && fg_quality_from("ultra") == FgQuality::Balanced);
    CHECK(fg_quality_from(nullptr) == FgQuality::Balanced && fg_quality_from("") == FgQuality::Balanced);
    CHECK((fg_tune(false, FgQuality::Quality, 1080) == FgTune{0.8f, 1}));
    CHECK((fg_tune(false, FgQuality::Balanced, 1080) == FgTune{0.8f, 2}));
    CHECK((fg_tune(false, FgQuality::Performance, 1080) == FgTune{0.6f, 3}));
    CHECK((fg_tune(true, FgQuality::Quality, 1080) == FgTune{0.8f, 2}));
    CHECK((fg_tune(true, FgQuality::Balanced, 1080) == FgTune{0.5f, 2}));
    CHECK((fg_tune(true, FgQuality::Performance, 1080) == FgTune{0.25f, 2}));
    CHECK((fg_tune(true, FgQuality::Performance, 1440) == FgTune{0.25f, 2}));
    CHECK((fg_tune(true, FgQuality::Performance, 720) == FgTune{0.375f, 2}));
    CHECK((fg_tune(true, FgQuality::Performance, 272) == FgTune{0.5f, 2}));   // LSFG refuses a low flow at this size
    {   // the fallback goes by the values tried: a mode picked while another opened is not the one that failed
        const FgTune balanced, perf = fg_tune(false, FgQuality::Performance, 720), quality = fg_tune(false, FgQuality::Quality, 720);
        FgFallback f;
        CHECK(f.failed(false, perf, 1280, 720));
        CHECK(f.pick(false, FgQuality::Performance, 1280, 720) == balanced);
        CHECK(f.pick(false, FgQuality::Quality, 1280, 720) == quality);      // never tried: not pinned
        CHECK(f.pick(false, FgQuality::Performance, 1920, 1080) == perf);    // another size
        CHECK(!f.failed(false, balanced, 1280, 720));                        // Balanced failing is a real failure
        f.clear();
        CHECK(f.pick(false, FgQuality::Performance, 1280, 720) == perf);
    }
    { FgLosses l; CHECK(!l.add(0)); CHECK(!l.add(10000)); CHECK(!l.add(61000)); CHECK(!l.add(75000)); CHECK(l.add(76000)); }

    // the first answer after a measuring pause: the uncapped 58 fps must not read as "no room" for 2x at 60
    CHECK(fg_fixed_n(2, 1000.0 / 58, 60) == 1 && fg_fixed_n(2, fg_capped_ms(2, 1000.0 / 58, 60), 60) == 2);
    CHECK(fg_fixed_n(2, fg_capped_ms(2, 1000.0 / 30, 30), 30) == 1);
    CHECK(fg_capped_ms(2, 50, 60) == 50 && fg_capped_ms(4, 10, 0) == 10);

    {   // FgBackoff, driven as psp_fg.cpp's present() drives it
        struct Rig {
            FgBackoff b;
            FgNeed need;
            bool nx = false, fill_need = false;   // fill_need: FgNeed decides as in the game; else Fill is on throughout
            double now = 1000, due = 0, real_ms = 0;
            double gen_ms = 0, pause_ms = 0;      // time spent generating, and in measuring pauses
            double worse_ms = 0;                  // generating while Off would show more
            int every = 0, frame = 0;             // every n-th frame takes long_ms: nothing is generated for it
            double long_ms = 150;
            double fast = -1, vsync = 0;          // >= 0: with real frames only, this share is 16.7 ms and the rest 33.3 ms
            // `seconds` in which the game reaches `off_fps` with real frames only; generating, it renders `real` frames a
            // second of which `shown` reach the screen. Returns how often it stepped back.
            int run(double seconds, double off_fps, double real, double shown, double target) {
                int steps = 0;
                bool gen = false;
                for (const double end = now + seconds * 1000; now < end;) {
                    const bool stepped = b.off(now);
                    const bool wants = !stepped && (nx || !fill_need || need.update(real_ms > 0 ? 1000 / real_ms : off_fps, target, now));
                    if (!wants && !stepped) b.fill_idle(real_ms > 0 ? real_ms : 1000.0 / off_fps, target);
                    const bool pausing = wants && b.again;
                    gen = wants && !pausing;
                    const bool slow = every > 0 && ++frame % every == 0;
                    double dt = 1000.0 / (gen ? real : off_fps);
                    if (!gen && fast >= 0) { vsync += fast; dt = 1000.0 / (vsync >= 1 ? 60 : 30); vsync -= std::floor(vsync); }
                    if (slow) dt = long_ms;
                    now += dt;
                    if (fg_frame_time(dt, &real_ms)) need.reset();
                    if (!gen) { b.off_frame(dt, target, !nx); if (pausing) pause_ms += dt; continue; }
                    b.generating(dt, !nx);
                    gen_ms += dt;
                    if (shown < off_fps) worse_ms += dt;
                    int n = 0;
                    if (!slow) { due += shown / real - 1; n = int(std::floor(due + 1e-9)); due -= n; }
                    steps += b.add(now, dt, n, target);
                }
                return steps;
            }
            void idle(double seconds, double fps, double target = 60) {   // real frames as with Off, nothing wanted
                for (const double end = now + seconds * 1000; now < end; now += 1000.0 / fps) b.off_frame(1000.0 / fps, target, !nx);
            }
        };
        {   // the baseline: 1 s to settle (5 s into a fight), then 1 s of real frames; a cut waits 1 s again
            Rig g;
            g.idle(1.5, 50);
            CHECK(g.b.base == 0);
            g.idle(1, 50);
            CHECK(std::fabs(g.b.base - 50) < 0.5);
            g.b.new_fight();
            CHECK(g.b.base == 0 && g.b.until == 0 && g.b.pause == 30000 && !g.b.again);
            g.idle(5.5, 50);
            CHECK(g.b.base == 0);
            g.idle(1, 50);
            CHECK(std::fabs(g.b.base - 50) < 0.5);
            g.b.cut();
            g.idle(0.9, 20);
            CHECK(std::fabs(g.b.base - 50) < 0.5);
        }
        // Steam Deck, heavy fight on auto clocks (task-11-deck-report.md): every row is worse than Off
        for (const auto& r : {std::pair{22.0, 53.0}, {20.0, 40.0}}) { Rig g; g.idle(8, 58); CHECK(g.run(6, 58, r.first, r.second, 60) == 1); }        // Fill 60
        { Rig g; g.nx = true; CHECK(g.run(12, 58, 20, 40, 60) == 1); }                                                                               // 2x 60
        for (const auto& r : {std::pair{27.0, 64.0}, {27.0, 62.0}}) { Rig g; g.idle(8, 65.4, 90); CHECK(g.run(6, 65.4, r.first, r.second, 90) == 1); }   // Fill 90
        for (const auto& r : {std::pair{23.0, 47.0}, {23.0, 46.0}}) { Rig g; g.nx = true; CHECK(g.run(12, 67.9, r.first, r.second, 90) == 1); }         // 2x 90
        // clock forced high: Fill 41 / 81 against 60 helps and stays; 2x 30 / 60 against 57 at 60 too; 2x against 60 at 90 does not
        { Rig g; g.idle(8, 60, 90); CHECK(g.run(300, 60, 41, 81, 90) == 0); }
        { Rig g; g.nx = true; CHECK(g.run(120, 57, 30, 60, 60) == 0); }
        { Rig g; g.nx = true; CHECK(g.run(12, 60, 30, 60, 90) == 1); }
        { Rig g; g.nx = true; CHECK(g.run(12, 89, 36, 73, 90) == 1); }     // light load, 2x shows less than Off
        { Rig g; g.nx = true; CHECK(g.run(60, 40, 30, 60, 60) == 0); }     // 2x picked where the game reaches 40 of 60: 60 shown is 1.5 x
        { Rig g; g.nx = true; CHECK(g.run(60, 120, 60, 120, 120) == 0); }  // healthy at the target
        { Rig g; g.idle(8, 45); CHECK(g.run(6, 45, 50, 60, 60) == 0); }    // better than Off
        {   // 30 s, then 60, 120, 240, 300, 300
            Rig g;
            g.idle(8, 40);
            for (double want : {30.0, 60.0, 120.0, 240.0, 300.0, 300.0}) {
                while (g.run(0.02, 20, 20, 20, 60) == 0) {}
                CHECK(std::fabs(g.b.until - g.now - want * 1000) < 1);
                bool retry = false;
                CHECK(g.b.off(g.b.until - 1, &retry) && !retry);
                CHECK(!g.b.off(g.now = g.b.until, &retry) && retry);
                CHECK(!g.b.off(g.now, &retry) && !retry);
            }
            // 15 s of generation that holds start the pause over at 30 s
            CHECK(g.run(10, 40, 30, 60, 60) == 0 && g.b.pause == 300000);
            CHECK(g.run(10, 40, 30, 60, 60) == 0 && g.b.pause == 30000);
        }
        for (const bool nx : {false, true}) {   // 10 minutes, the last 5 s of each harmful: generating for about half
            Rig g;
            g.nx = nx;
            g.idle(8, 58);
            for (int i = 0; i < 10; i++) { g.run(55, 58, 30, 60, 60); g.run(5, 58, 20, 40, 60); }
            CHECK(g.gen_ms > 270000 && g.gen_ms < 360000);
            Rig a;   // always harmful: the pauses still double
            a.nx = nx;
            a.idle(8, 58);
            CHECK(a.run(600, 58, 20, 40, 60) == 5 && a.worse_ms < 25000);
        }
        for (const bool nx : {false, true}) {   // a heavier scene: it steps back, and on again once Off is seen to be as heavy
            Rig g;
            g.nx = nx;
            g.idle(8, 58);
            CHECK(g.run(19, 58, 30, 60, 60) == 0);
            CHECK(g.run(8, 25, 23, 40, 60) == 1);
            CHECK(g.b.until == 0 && g.b.pause == 30000 && std::fabs(g.b.base - 25) < 0.5);   // the rate just measured
            CHECK(g.run(30, 25, 23, 40, 60) == 0);
        }
        {   // the same drop with Off as fast as before: generation's own doing, so it stays stepped back
            Rig g;
            g.nx = true;
            g.idle(8, 58);
            CHECK(g.run(12, 58, 20, 40, 60) == 1 && g.b.until > g.now);
        }
        {   // a fight's first 5 s give no baseline
            Rig g;
            g.b.new_fight();
            g.idle(4, 30);
            CHECK(g.b.base == 0);
        }
        for (const double heavy : {22.0, 30.0})   // a baseline from a heavy moment, then light, and generating stays slow
            for (const bool nx : {false, true}) {
                Rig g;
                g.nx = nx;
                g.idle(8, heavy);
                CHECK(g.run(130, 56, 21, 41, 60) >= 1);   // asked again after 2 min under 95 %, whatever the real rate
                g.run(770, 56, 21, 41, 60);
                CHECK(g.worse_ms < 140000);
            }
        for (const double dip : {3.0, 4.0}) {   // dips with Off at 30 inside, light between: a Fill showing 56 helps
            Rig g;
            g.fill_need = true;
            int steps = 0;
            for (int i = 0; i < 40; i++) {
                steps += g.run(15 - dip, 60, 60, 60, 60);
                steps += g.run(dip, 30, 28, 56, 60);
            }
            CHECK(steps == 0);
        }
        for (const double light : {1.0, 2.0, 3.0}) {   // Deck, clock forced high (60 -> 41 / 81 at 90) with light stretches
            Rig g;
            g.fill_need = true;
            int steps = g.run(20, 90, 90, 90, 90);
            for (int i = 0; i < 40; i++) {
                steps += g.run(15 - light, 60, 41, 81, 90);
                steps += g.run(light, 90, 90, 90, 90);
            }
            CHECK(steps == 0);
        }
        // load swinging between a scene where generation hurts (21 / 41 against 58) and one where it helps (28 / 56 against 30)
        for (const bool nx : {false, true})
            for (const double phase : {10.0, 20.0, 40.0, 60.0}) {
                Rig g;
                g.nx = nx;
                for (double t = 0; t < 600; t += 2 * phase) {
                    g.run(phase, nx ? 58 : 56, 21, 41, 60);
                    g.run(phase, 30, 28, 56, 60);
                }
                // shortcut: one baseline for two scenes, so generation can stay on through the one it hurts; never more than that one's half
                CHECK(g.worse_ms < 300000);
            }
        for (const bool nx : {false, true}) {   // desktop, 93 real and 120 shown: never asked, never stepped back
            Rig g;
            g.nx = nx;
            CHECK(g.run(600, 93, 93, 120, 120) == 0 && g.pause_ms == 0);
        }
        {   // Unlocked without vsync: no shown rate is proof, so it is measured and judged against Off alone
            Rig g;
            g.nx = true;
            CHECK(g.run(20, 240, 60, 120, 1e9) == 1 && g.pause_ms > 0);
        }
        for (const bool helps : {true, false}) {   // 4 s dips every 15 s: judged, and no measuring pause
            Rig g;
            g.fill_need = true;
            int steps = 0;
            for (int i = 0; i < 8; i++) {
                steps += g.run(11, 60, 60, 60, 60);
                steps += g.run(4, 30, helps ? 28 : 16, helps ? 55 : 32, 60);
            }
            CHECK(g.pause_ms == 0);
            if (helps) CHECK(steps == 0 && g.gen_ms > 8 * 3400);
            else CHECK(steps >= 1);
        }
        {   // heavy from the start of a fight (no Off frame to go by): filled at once, asked once when that could fail it
            Rig g;
            g.b.new_fight();
            CHECK(g.run(12, 58, 22, 53, 60) == 1 && g.pause_ms > 0 && g.pause_ms < 5000);
            Rig h;   // helps, but under 95 % of the target: one question, then it stays
            h.b.new_fight();
            CHECK(h.run(60, 60, 41, 81, 90) == 0 && h.pause_ms > 0 && h.pause_ms < 5000);
            Rig k;   // at the target: never asked
            k.b.new_fight();
            CHECK(k.run(100, 40, 30, 59, 60) == 0 && k.pause_ms == 0);
        }
        {   // saturated (55 ms frames), a 130 ms frame every 20th: 19 shown against 18.2 steps back within the first 15 s
            Rig g;
            g.fill_need = true;
            g.every = 20;
            g.long_ms = 130;
            g.b.new_fight();
            CHECK(g.run(15, 18.2, 16.6, 19, 120) == 1);
        }
        {   // long frames leave out only themselves: Fill goes on generating, and 2x that helps is never stepped back
            Rig g;
            g.fill_need = true;
            g.every = 20;
            CHECK(g.run(600, 30, 28, 55, 60) == 0 && g.gen_ms > 500000);
            Rig h;
            h.nx = true;
            h.every = 30;
            h.long_ms = 200;
            CHECK(h.run(600, 40, 30, 52, 60) == 0);   // counted as a frame that showed nothing, it would be 43 against 46
        }
        {   // what restarts the counts: not a long frame, only a gap over 1 s
            double ms = 20;
            CHECK(!fg_frame_time(150, &ms) && !fg_frame_time(1000, &ms) && ms == 20);
            CHECK(fg_frame_time(1001, &ms) && ms == 0);
        }
        // fewer than 0.9 x min(base, 30) real frames: the game would run slower, whatever is shown
        for (const bool nx : {false, true}) {
            for (const auto& r : {std::pair{40.0, 26.0}, {17.0, 11.4}, {25.0, 22.0}}) {   // {Off, real}: below the floor
                Rig g;
                g.nx = nx;
                g.b.new_fight();
                CHECK(g.run(20, r.first, r.second, 2 * r.second + 0.5, 60) >= 1);
            }
            for (const auto& r : {std::pair{40.0, 27.5}, {20.0, 18.5}, {62.0, 46.0}, {60.0, 41.0}}) {   // above it
                Rig g;
                g.nx = nx;
                g.b.new_fight();
                CHECK(g.run(300, r.first, r.second, 2 * r.second, 90) == 0);
            }
        }
        {   // saturated as measured on the 7900: every other generating frame 115 ms, the rest 55; 11.8 real and 23 shown
            FgBackoff b;                                     // against 17. Without the long ones it would read 18 real
            b.base = 17;
            bool stepped = false;
            for (int i = 0; i < 200 && !stepped; i++) stepped = b.add(1000, i % 2 ? 115 : 55, i % 2 ? 0 : 2, 120);
            CHECK(stepped && b.saw_real < 13);
        }
        {   // the floor at the target too: 58 shown of 60, but 25 real against 40
            Rig g;
            g.nx = true;
            g.idle(8, 40);
            CHECK(g.run(12, 40, 25, 58, 60) == 1);
        }
        {   // a measuring pause's 5 s are frames' time: an interruption does not use them up
            FgBackoff b;
            b.settle = 0;
            b.again = true;
            for (int i = 0; i < 6; i++) b.off_frame(1000.0 / 60, 60, true);
            CHECK(!b.off(1e7) && b.again && b.base == 0);
            for (int i = 0; i < 400; i++) b.off_frame(1000.0 / 60, 60, true);
            CHECK(!b.again && std::fabs(b.base - 60) < 0.5);
        }
        for (const bool helps : {true, false}) {   // a loading hitch (1.5 s), then normal frames: judged by those alone
            Rig g;
            g.nx = true;
            g.run(20, 60, 60, 60, 60);
            CHECK(!g.b.add(g.now += 1500, 1500, 0, 60));
            const int steps = helps ? g.run(30, 40, 34, 57, 60) : g.run(30, 56, 21, 41, 60);
            CHECK(helps ? steps == 0 : steps == 1);
        }
        {   // a menu starts the 3 s anew; a cut neither counts nor resets
            FgBackoff b;
            b.base = 50;
            auto frames = [&](double seconds) {
                bool stepped = false;
                for (int i = 0; i < seconds * 20; i++) stepped |= b.add(1000, 50, 0, 60);
                return stepped;
            };
            CHECK(!frames(2.5));
            b.restart_window();
            CHECK(!frames(2.5));
            CHECK(frames(0.6));
            FgBackoff c;
            c.base = 50;
            bool stepped = false;
            for (int i = 0; i < 80; i++) { if (i % 50 == 0) c.cut(); stepped |= c.add(1000, 50, 0, 60); }
            CHECK(stepped);
        }
        for (const double fast : {0.7, 0.9, 0.95}) {   // vsync: Off's frames are 16.7 or 33.3 ms; 41 shown is worse than any mix
            Rig g;
            g.fast = fast;
            const double off = 1000 / (fast * 1000 / 60 + (1 - fast) * 1000 / 30);
            g.b.new_fight();
            CHECK(g.run(30, off, 21, 41, 60) == 1 && g.pause_ms <= 5100);
            CHECK(g.b.saw_base > 0.9 * off);
        }
        {   // a pause with nothing missing in any quarter second ends after 5 s, with the rate it saw
            Rig g;
            g.b.new_fight();
            CHECK(g.run(30, 60, 21, 41, 60) == 1 && g.pause_ms >= 4900 && g.pause_ms <= 5100);
            CHECK(std::fabs(g.b.saw_base - 60) < 0.5);
        }
        {   // a 2 s dip is filled from its first half second on
            Rig g;
            g.fill_need = true;
            g.run(20, 60, 60, 60, 60);
            CHECK(g.gen_ms == 0);
            g.run(2, 40, 30, 60, 60);
            CHECK(g.gen_ms >= 1450 && g.pause_ms == 0);
        }
        {   // behind the target, Off is asked again after every 2 min of generation; idle time neither counts nor resets
            Rig g;
            g.idle(8, 40);
            CHECK(g.run(100, 40, 30, 55, 60) == 0 && g.pause_ms == 0);
            g.idle(600, 40);
            CHECK(g.run(19, 40, 30, 55, 60) == 0 && g.pause_ms == 0);
            CHECK(g.run(10, 40, 30, 55, 60) == 0 && g.pause_ms >= 1900 && g.pause_ms < 2200);
            Rig n;   // Nx: at once, and one question at the start when behind; none when it holds the target
            n.nx = true;
            CHECK(n.run(100, 40, 30, 55, 60) == 0 && n.pause_ms >= 1900 && n.pause_ms < 2200 && n.gen_ms > 95000);
            Rig h;
            h.nx = true;
            CHECK(h.run(600, 57, 30, 60, 60) == 0 && h.pause_ms == 0);
        }
    }

    FgTimeline t;
    FgTimeline::Batch b = t.next(0);                   // history only: nothing is owed
    CHECK(b.src == 0 && b.release == 1 && t.owed == 0);
    b = t.next(1);
    CHECK(b.src == 1 && b.release == 2 && b.first_out == 3 && t.owed == 3);
    b = t.next(3);
    CHECK(b.src == 0 && b.release == 4 && b.first_out == 5 && t.owed == 7);
    b = t.next(0);
    CHECK(b.src == 1 && b.release == 8 && t.owed == 7);   // at most this one value above what the host signals
    b = t.next(1);
    CHECK(b.src == 0 && b.release == 9 && b.first_out == 10 && t.owed == 10);

    CHECK(!fg_past_due(100, 90));
    CHECK(!fg_past_due(100, 101));
    CHECK(fg_past_due(100, 105));
    // a signalled value that comes 300 ms late: no loss, nothing sent until it is there, then generation goes on
    for (double arrives : {300.0, 1e18}) {
        double lost_at = -1, resumed_at = -1;
        for (double t = 1000.0 / 60; t < 3000 && lost_at < 0; t += 1000.0 / 60) {
            const bool reached = t >= arrives;
            if (fg_owed_lost(reached, t)) lost_at = t;
            const FgSend send = fg_send(false, reached, false, false, true);
            CHECK(reached == (send != FgSend::Nothing));
            if (send != FgSend::Nothing && resumed_at < 0) resumed_at = t;
        }
        if (arrives == 300.0) CHECK(lost_at < 0 && resumed_at >= 300 && resumed_at < 320);
        else CHECK(resumed_at < 0 && lost_at > 2000 && lost_at < 2020);
    }

    {   // pending generated frames: taken as the host finishes them, given up once past due, gone with the host or the size
        std::vector<int> shown;
        uint64_t done = 0;   // the timeline
        FgHostTime ht;
        FgPending p;
        ht.first(false, false, false, 0, 0, 0);   // the cold batch
        auto batch = [&] { p = FgPending{}; p.b = {0, 1, 2}; p.gens = 3; p.arrived = 0; p.due[0] = 10; p.due[1] = 15; p.due[2] = 20; shown.clear(); };
        auto take = [&](double now) { return fg_collect(p, ht, now, [&](uint64_t v) { return v <= done; }, [&](int k) { shown.push_back(k); return true; }); };
        batch(); done = 1;
        CHECK(take(1) == 0 && shown.empty() && p.next == 0 && p.unready);
        done = 3;   // two finished, long before they are due
        CHECK(take(4) == 0 && shown == (std::vector<int>{0, 1}) && p.next == 2 && !p.empty());
        CHECK(ht.lead() > 0);
        CHECK(take(30) == 1 && shown.size() == 2 && p.empty());   // the third never came: late
        batch(); done = 0;
        CHECK(take(13) == 1 && p.next == 1);   // the first past due, the others still have time
        batch(); done = 4;
        CHECK(take(100) == 3 && shown.empty() && p.empty());   // all late
        batch(); done = 0; p.slack[0] = 4;
        CHECK(take(13) == 0 && p.next == 0);   // past due, but not yet half way to the next one
        done = 2;
        CHECK(take(15) == 0 && p.next == 1);
        batch(); done = 2; p.slack[0] = 4;   // first looked at after its due time: not known to be late, the lead stays
        double lead = ht.lead();
        CHECK(take(13) == 0 && p.next == 1 && ht.lead() == lead);
        batch(); done = 0;   // given up unfinished: the host takes at least until now, which the schedule is told at once
        CHECK(take(30) == 3 && ht.floor() > 13 - 1e-9);
        batch(); done = 1; p.slack[0] = 4;   // seen unfinished, then finished after its due time: late, the lead grows
        take(9);
        lead = ht.lead();
        done = 2;
        CHECK(take(13) == 0 && p.next == 1 && ht.lead() > lead);
        batch(); done = 2;
        CHECK(take(1) == 0 && p.next == 1);
        p = FgPending{};   // host lost, resize, cut, quit: with two still pending
        done = 4;
        CHECK(take(1) == 0 && shown.size() == 1 && p.empty());
        batch(); done = 4;   // one that cannot be taken over is dropped, the rest follow
        CHECK(fg_collect(p, ht, 1, [&](uint64_t) { return true; }, [&](int k) { return k != 1; }) == 1 && p.empty());
    }
    {   // Off frames of a full RTX 3070 while stepped back (59 shown, 40 real against 54): 5 s at 54 fps, then 1.3 s at 45 before
        // a cut. That dip must neither end the step back nor become the base.
        static const int gaps[] = {
        25, 1, 1, 27, 24, 42, 6, 18, 18, 18, 19, 18, 19, 19, 18, 19, 19, 19, 18, 19, 18, 18, 18, 19, 19, 19, 18, 19, 19, 18, 18,
        18, 18, 18, 18, 18, 19, 19, 19, 18, 18, 19, 19, 19, 18, 18, 18, 19, 19, 18, 19, 19, 19, 19, 19, 19, 19, 19, 19, 18, 19,
        18, 18, 18, 19, 19, 18, 19, 19, 18, 18, 18, 18, 18, 18, 18, 19, 19, 18, 19, 19, 19, 19, 18, 18, 18, 19, 18, 19, 19, 19,
        19, 19, 19, 19, 19, 18, 18, 18, 18, 18, 18, 18, 19, 19, 19, 19, 18, 19, 19, 18, 18, 18, 18, 18, 18, 18, 18, 19, 19, 19,
        19, 19, 19, 19, 19, 18, 18, 18, 18, 18, 19, 19, 19, 19, 19, 18, 18, 18, 18, 18, 18, 18, 19, 19, 19, 19, 19, 19, 19, 19,
        19, 19, 18, 18, 18, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 18, 18, 18, 18, 18, 19, 19, 18, 18, 19, 19, 19, 19, 19, 18,
        19, 19, 18, 19, 18, 18, 18, 19, 19, 19, 19, 19, 18, 19, 19, 18, 18, 18, 18, 18, 18, 19, 19, 19, 19, 19, 19, 18, 18, 18,
        19, 18, 19, 19, 18, 19, 18, 19, 19, 19, 18, 18, 18, 18, 19, 18, 18, 18, 19, 19, 19, 19, 19, 19, 19, 19, 18, 18, 18, 18,
        18, 18, 19, 18, 19, 18, 19, 19, 18, 18, 18, 19, 18, 19, 18, 18, 18, 20, 20, 20, 20, 20, 21, 21, 21, 21, 22, 22, 22, 22,
        21, 22, 22, 22, 21, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 23, 23, 23, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22, 22,
        22, 22, 22, 22, 22, 22, 22, 23, 22, 22, 22, 22, 22, 22, 22, 23, 22, 22, 22, 22, 22, 22, 21, 22
        };
        FgBackoff b;
        b.until = 1e9;
        b.base = b.saw_base = 54;
        b.saw_shown = 59;
        b.saw_real = 40;
        for (int g : gaps) b.off_frame(g, 120, false);
        CHECK(b.until > 0 && b.base > 50);
        // nor when the dip comes first, right after the step back
        FgBackoff c;
        c.until = 1e9;
        c.base = c.saw_base = 54;
        c.saw_shown = 59;
        c.saw_real = 40;
        c.settle = 0;
        for (int i = 0; i < 90; i++) c.off_frame(22.3, 120, false);
        CHECK(c.until > 0);
        // a scene that stays that heavy does end it, within a few seconds
        int n = 0;
        while (b.until > 0 && n < 45 * 6) { b.off_frame(22.3, 120, false); n++; }
        CHECK(b.until == 0 && n <= 45 * 4 && b.base < 46);
    }
    {   // The vertical sync wait (psp_vblank_late.h), not frame generation's own
        auto tol = [](const char* env, bool clock_fight, int hz, bool gen, int late_frames, double late = 0.8) {
            PspVblankLate r;
            for (int i = 0; i < 100; i++) r.fraction(env, clock_fight, hz, gen, i >= 100 - late_frames ? late : -1);
            return r.fraction(env, clock_fight, hz, gen, -1);
        };
        for (int hz : {30, 60}) CHECK(tol(nullptr, true, hz, false, 100) == 0 && tol(nullptr, false, hz, false, 100) == 0 && tol("1", true, hz, false, 100) == 0);
        for (int hz : {60, 90, 120}) CHECK(tol(nullptr, true, hz, true, 0) == 1.0);   // generating: as before
        CHECK(tol(nullptr, true, 120, false, 3) == 0.5 && tol(nullptr, true, 120, false, 4) == 1.0);   // Off: only when the target is not reached
        CHECK(tol(nullptr, true, 120, false, 100, 0.4) == 0.5);   // late, but the half period rule lets these through itself
        CHECK(tol(nullptr, false, 90, false, 100) == 0.5 && tol("", false, 120, false, 0) == 0.5);      // menu, pause, a fight not clock-paced
        CHECK(tol("0.3", true, 90, false, 0) == 0.3 && tol("0", true, 90, true, 100) == 0);
        PspVblankLate r;   // a rollback's re-simulated frames neither count nor wipe the history
        for (int i = 0; i < 4; i++) r.fraction(nullptr, true, 120, false, 0.8);
        for (int i = 0; i < 100; i++) CHECK(r.fraction(nullptr, true, 120, false, -1, true) == 0.5);
        CHECK(r.fraction(nullptr, true, 120, false, -1) == 1.0);
    }
    {   // A FIFO screen at the target rate. The game presents, then waits for its own grid's vblank; the screen takes one
        // picture a period and holds 3. A frame takes `load` periods, +-0.03 of jitter, and 1.8 periods every 600th.
        struct Run { double fps, queued; };   // frames per grid period, pictures waiting after a present on average
        auto run = [](bool clock_fight, const char* env, double load) {
            PspVblankLate rule;
            double t = 0, woke = 0, scan = 0.37, queued = 0;
            std::deque<int> q;
            uint32_t rng = 1;
            const int n = 6000;
            for (int i = 0; i < n; i++) {
                rng = rng * 1664525u + 1013904223u;
                t += i % 600 == 300 ? 1.8 : load + ((rng >> 16) / 65535.0 - 0.5) * 0.06;
                for (; scan <= t; scan += 1) if (!q.empty()) q.pop_front();
                if (q.size() == 3) { t = scan; scan += 1; q.pop_front(); }
                q.push_back(i);
                queued += q.size() - 1;
                const double prev = std::floor(t), late = prev > woke ? t - prev : -1;
                const double f = rule.fraction(env, clock_fight, 120, false, late);
                if (!(f > 0 && late >= 0 && late <= f)) t = prev + 1;
                woke = t;
            }
            return Run{n / t, queued / n};
        };
        for (const double load : {0.6, 0.95, 0.98, 1.02, 1.1, 1.3, 1.6}) {
            const Run before = run(false, nullptr, load), now = run(true, nullptr, load), any = run(true, "1", load);
            std::printf("fifo sim load %.2f: fps before %.3f rule %.3f any-late %.3f, queued %.3f %.3f %.3f\n", load, before.fps, now.fps, any.fps, before.queued, now.queued, any.queued);
            if (load < 1) CHECK(now.fps == before.fps && now.queued == before.queued);   // it holds its target: the pacing from before the rule
            if (load > 1.05) CHECK(now.fps > 0.99 * any.fps);   // it does not: the whole gain
            if (load == 0.6) CHECK(any.queued > now.queued);
        }
    }
    // why a host did not come up
    CHECK(fg_glibc_old("2.31") && fg_glibc_old("2.34") && !fg_glibc_old("2.35") && !fg_glibc_old("2.39") && !fg_glibc_old("3.0") && !fg_glibc_old(nullptr));
    const std::string silent = "the frame generation host does not answer";
    CHECK(fg_start_fail(false, true, false, silent, "2.31") == FgFail::Damaged);
    CHECK(fg_start_fail(true, false, false, "cannot start /x/y: No such file or directory", nullptr) == FgFail::Missing);
    // a downloaded host that is gone: the files fail their check too
    CHECK(fg_start_fail(false, false, true, "cannot start /x/y: No such file or directory", "2.39") == FgFail::Removed);
    CHECK(fg_start_fail(true, true, false, silent, "2.31") == FgFail::TooOld);
    CHECK(fg_start_fail(true, true, false, silent, "2.39") == FgFail::NoStart);
    CHECK(fg_start_fail(true, true, false, "cannot start /x/y: Permission denied", nullptr) == FgFail::NoStart);
    CHECK(fg_start_fail(true, true, false, "the host speaks protocol 2 with 8 byte requests, not protocol 3", nullptr) == FgFail::WrongVersion);
    CHECK(fg_start_fail(true, true, false, "the host does not see the game's GPU", "2.31") == FgFail::Refused);
    CHECK(fg_start_fail(true, true, false, "vkCreateInstance failed (VkResult -9)", nullptr) == FgFail::Refused);
    CHECK(fg_start_fail(true, true, false, "Too many open files", "2.39") == FgFail::NoStart);
    CHECK(fg_start_fail(true, true, false, "unknown request", "2.39") == FgFail::NoStart);
    CHECK(fg_start_fail(true, true, false, "cannot start /x/GPU/Vulkan/host: Permission denied", "2.39") == FgFail::NoStart);
    {   // three failed starts in a row give up; a damaged or removed file at once; a host that had run "stopped"
        int fails = 0;
        FgFail f = FgFail::NoStart;
        CHECK(!fg_start_gives_up(f, fails, false) && !fg_start_gives_up(f, fails, false));
        CHECK(fg_start_gives_up(f, fails, false) && f == FgFail::NoStart);
        fails = 0;
        CHECK(!fg_start_gives_up(f, fails, true) && !fg_start_gives_up(f, fails, true));
        CHECK(fg_start_gives_up(f, fails, true) && f == FgFail::Stopped);
        for (FgFail now : {FgFail::Damaged, FgFail::Removed}) {
            const FgFail was = now;
            fails = 0;
            CHECK(fg_start_gives_up(now, fails, true) && now == was && fails == 0);
        }
    }
    {   // the cold batch: history and frames together, unless the frame before was skipped because the host was busy
        bool behind = false;
        CHECK(fg_cold_batch(FgSend::Both, 1, behind, 2000));
        CHECK(!fg_cold_batch(FgSend::Frames, 1, behind, 2000));
        CHECK(!fg_cold_batch(FgSend::Nothing, 1, behind, 2000) && behind);
        CHECK(!fg_cold_batch(FgSend::Both, 1, behind, 2000) && !behind);
        CHECK(!fg_cold_batch(FgSend::Nothing, 0, behind, 2000) && !behind);   // nothing wanted: not the host being busy
        CHECK(fg_cold_batch(FgSend::Both, 1, behind, 2000));
        // Fill with few frames missing: a batch every few frames, the frames between want nothing. The host is warm then
        // and its time must be learnt, or every picture is due at once and dropped.
        FgHostTime h;
        double sent = -1e9, now = 0;
        behind = false;
        for (int i = 0; i < 300; i++, now += 10.7) {
            const int gens = i % 4 == 3;
            const bool cold = fg_cold_batch(gens ? FgSend::Both : FgSend::Nothing, gens, behind, now - sent);
            if (!gens) continue;
            if (cold) h.restart();
            h.first(false, true, false, 7, 7, 7);
            sent = now;
        }
        CHECK(h.lead() > 5);
        behind = false;
        CHECK(!fg_cold_batch(FgSend::Both, 1, behind, 1000));
        CHECK(fg_cold_batch(FgSend::Both, 1, behind, 1001));
    }
    // every message: two short lines, the first ends the Result row's part at ':', no path
    for (const FgFail f : {FgFail::Damaged, FgFail::Missing, FgFail::TooOld, FgFail::NoStart, FgFail::WrongVersion, FgFail::Refused, FgFail::Stopped, FgFail::Removed, FgFail::Queue, FgFail::BadDll, FgFail(99)}) {
        const std::string t = f == FgFail(99) ? fg_refused_text(5120, 1440) : fg_fail_text("MAKO FG", f, "psprecomp-fg-mako.exe");
        const size_t nl = t.find('\n');
        CHECK(nl != std::string::npos && t.find('\n', nl + 1) == std::string::npos);
        CHECK(nl <= 100 && t.size() - nl - 1 <= 100);
        CHECK(t.find(':') < nl && t.find('/') == std::string::npos);
    }
    CHECK(fg_fail_text("MAKO FG", FgFail::Missing, "a.exe") == "MAKO FG could not start: a.exe is missing, so it is off.\nInstall the game again, then pick it again in Settings.");

    // SDL2 on Windows reads 59.94 / 119.88 / 143.86 / 164.8 / 239.76 Hz as one less; a true rate stays
    for (const auto& [read, hz] : {std::pair{59, 60}, {60, 60}, {75, 75}, {119, 120}, {120, 120}, {143, 144}, {144, 144}, {164, 165}, {165, 165}, {239, 240}, {240, 240}, {0, 0}})
        CHECK(fg_screen_hz(read) == hz);

    {   // the game's own work is looked for until it is seen, however long after the pictures were given up
        FgWork w;
        uint64_t done = 4;
        double got = -1;
        int times = 0;
        const auto look = [&](double now) { w.look(now, [&](uint64_t v) { return v <= done; }, [&](double ms) { got = ms; times++; }); };
        look(1);
        CHECK(times == 0);   // nothing sent
        w = {5, 100};
        look(110); look(160);
        CHECK(times == 0);
        done = 5;
        look(175); look(200);
        CHECK(times == 1 && got == 75);
    }

    {   // frames that cannot be generated from (HUD layer fails, unknown blend): the cap is lifted after 3 s of them
        FgBackoff b;
        double now = 1000, pause = 0;
        const auto feed = [&](double seconds, bool ok) {
            int steps = 0;
            for (const double end = now + seconds * 1000; now < end - 1; now += 1000.0 / 30) steps += b.cannot(ok, now, 1000.0 / 30, &pause);
            return steps;
        };
        CHECK(feed(2.5, false) == 0 && feed(0.1, true) == 0 && feed(2.5, false) == 0);   // short stretches do not add up
        b.restart_window();                                                              // nor across a pause or a menu
        CHECK(feed(2.5, false) == 0);
        CHECK(b.cannot(false, now, 800, &pause) == false);                               // one long frame counts as 100 ms
        CHECK(feed(1, false) == 1 && pause == 30000 && b.off(now));
        CHECK(!b.off(now + 30000) && feed(3.1, false) == 1 && pause == 60000);           // still unusable: longer each time
        b.new_fight();
        CHECK(!b.off(now) && b.pause == 30000 && b.stuck == 0);
    }

    std::printf(g_failed ? "fg_logic: %d check(s) failed\n" : "fg_logic: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
