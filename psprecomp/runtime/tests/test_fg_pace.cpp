// Frame generation pacing (psp_fg_pace.h): which frames are shown and when.
#include "psp_fg_logic.h"
#include "psp_fg_pace.h"
#include "vk/vkgl_present_queue.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do { if (!(c) && ++g_fail <= 20) std::printf("FAIL %s:%d: %s\n", __func__, __LINE__, #c); } while (0)

static constexpr double kP = 1000.0 / 120;

// FgPace with the rule every case must keep: due_ms never goes backwards, only a reset may start over.
struct Pace {
    FgPace p;
    double last = -std::numeric_limits<double>::infinity(), prev = 0;
    void reset() { p.reset(); last = -std::numeric_limits<double>::infinity(); }
};

static std::vector<FgShow> push(Pace& q, double t, double period, int fixed = 0, double lead = 0, double floor = 0) {
    FgShow out[64];
    const int n = q.p.push(t, period, fixed, out, 64, lead, floor);
    if (!(period > 0) || t <= q.prev || t - q.prev > 100) q.last = -std::numeric_limits<double>::infinity();
    q.prev = t;
    for (int k = 0; k < n; k++) {
        CHECK(out[k].due_ms >= q.last);
        q.last = out[k].due_ms;
    }
    return std::vector<FgShow>(out, out + n);
}

// Real frames at a steady rate, each timestamp off by up to +-jitter ms.
struct Source {
    double jitter, next = 0;
    unsigned seed = 1;
    double at(double fps) {
        seed = seed * 1103515245u + 12345u;
        const double t = next + jitter * (double((seed >> 16) % 2001) / 1000.0 - 1.0);
        next += 1000.0 / fps;
        return t;
    }
};

// Every group: the generated frames at k/n in order, then the real frame, once.
static void check_group(const std::vector<FgShow>& v) {
    CHECK(!v.empty());
    for (size_t k = 0; k < v.size(); k++) {
        CHECK(v[k].kind == (k + 1 < v.size() ? FgShow::Gen : FgShow::Cur));
        CHECK(std::fabs(v[k].t - float(k + 1) / float(v.size())) < 1e-5f);
    }
}

static void on_target_generates_nothing() {
    for (const double jitter : {0.0, 1.0}) {
        Pace p;
        Source src{jitter};
        for (int i = 0; i < 1000; i++) CHECK(push(p, src.at(120), kP).size() == 1);
        // the worst case: one frame early and the next late
        for (int i = 1000; i < 2000; i++) CHECK(push(p, i * kP + jitter * (i & 1 ? 1 : -1), kP).size() == 1);
    }
}

static void half_rate() {
    for (const double jitter : {0.0, 1.0}) {
        Pace p;
        Source src{jitter};
        for (int i = 0; i < 1800; i++) {
            const auto v = push(p, src.at(60), kP);
            check_group(v);
            if (i) CHECK(v.size() == 2);
        }
    }
}

// 30 s of fill: every real frame once, 120 shows a second, the missing ones generated, due times even.
static void fill_only_missing() {
    for (const double fps : {113.0, 100.0, 70.0, 60.0, 59.94})
        for (const double jitter : {0.0, 1.0}) {
            Pace p;
            Source src{jitter};
            const int window = int(std::lround(fps));   // real frames in about a second
            int shows = 0, gen = 0;
            double last = 0;
            for (int i = 0; i < 30 * window; i++) {
                const auto v = push(p, src.at(fps), kP);
                check_group(v);
                for (const FgShow& s : v) {
                    if (i >= window) CHECK(std::fabs(s.due_ms - last - kP) <= 0.1 * kP);
                    last = s.due_ms;
                }
                shows += int(v.size());
                gen += int(v.size()) - 1;
                if (i % window == window - 1) {
                    const double sec = window / fps;
                    if (i >= window) {
                        CHECK(std::fabs(shows / sec - 120) <= 1.0 + 1e-9);
                        CHECK(std::fabs(gen / sec - (120 - fps)) <= 1.0 + 1e-9);
                    }
                    shows = gen = 0;
                }
            }
        }
}

// More is missing than may be generated (28 Dec, RP6: 55 real, one generated for each, 120 wanted): evenly spaced, and never due before the real frame it follows.
// PSPRECOMP_FG_FILL_SHORT_OLD=1 fails: the schedule fell behind until every picture was past due.
static void fill_short_of_the_target() {
    for (const auto& [real, max] : {std::pair{18.2, 2}, {18.2, 3}, {40.0, 4}}) {
        FgPace p; FgShow out[4]; double t = 1000, last = 0, worst = 1e9; int gens = 0, frames = 0;
        for (int i = 0; i < 1200; i++, t += real) {
            const int n = p.push(t, 1000.0 / 120, 0, out, max);
            if (i < 60) { last = out[n - 1].due_ms; continue; }
            frames++; gens += n - 1;
            for (int k = 0; k < n; k++) { CHECK(out[k].due_ms > last); last = out[k].due_ms; worst = std::min(worst, out[k].due_ms - t); }
        }
        CHECK(worst > 4);
        CHECK(gens == frames * (max - 1) || (real < 20 && max == 3));
    }
}
static void faster_than_target() {
    for (const double jitter : {0.0, 1.0}) {
        Pace p;
        Source src{jitter};
        for (int i = 0; i < 3750; i++) CHECK(push(p, src.at(125), kP).size() == 1);
        for (int i = 0; i < 1200; i++) CHECK(push(p, src.at(120), kP).size() == 1);
    }
}

static void fixed_multiples() {
    for (int n = 2; n <= 4; n++)
        for (const double off : {0.99, 1.01})
            for (const double jitter : {0.0, 1.0}) {
                Pace p;
                Source src{jitter};
                const double fps = 120.0 / n * off;
                double last = 0;
                for (int i = 0; i < 1000; i++) {
                    const auto v = push(p, src.at(fps), kP, n);
                    check_group(v);
                    if (i) CHECK(int(v.size()) == n);
                    for (const FgShow& s : v) {
                        if (i > 10 && !jitter) CHECK(std::fabs(s.due_ms - last - 1000.0 / fps / n) < 0.01);
                        last = s.due_ms;
                    }
                }
            }
}

static void steps_4x() {
    for (const double jitter : {0.0, 1.0}) {
        Pace p;
        Source src{jitter};
        for (int i = 0; i < 900; i++) {
            const auto v = push(p, src.at(30), kP);
            check_group(v);
            if (i) CHECK(v.size() == 4);
        }
    }
}

// A game faster than the target: the output clock must not run away from the real frames.
static void due_follows_a_fast_game() {
    for (const double fps : {130.0, 144.0, 240.0, 1000.0})
        for (const double jitter : {0.0, 1.0}) {
            if (jitter && fps > 240) continue;   // timestamps would go backwards
            Pace p;
            Source src{jitter};
            for (int i = 0; i < int(10 * fps); i++) {
                const double t = src.at(fps);
                const auto v = push(p, t, kP);
                check_group(v);
                for (const FgShow& s : v) CHECK(std::fabs(s.due_ms - t) < 50);
            }
        }
}

// Very uneven real frames: groups must not overlap.
static void rough_jitter() {
    for (const int fixed : {4, 0}) {
        Pace p;
        Source src{12.0};
        for (int i = 0; i < 1800; i++) {
            const double t = src.at(30);
            const auto v = push(p, t, kP, fixed);
            check_group(v);
            if (i && fixed) CHECK(v.size() == 4);
            for (const FgShow& s : v) CHECK(std::fabs(s.due_ms - t) < 100);
        }
    }
}

static void mode_switch() {
    Pace p;
    Source src{1.0};
    for (int i = 0; i < 1200; i++) check_group(push(p, src.at(60), kP, (i / 100) & 1 ? 3 : 0));
}

// A period that differs only by rounding is the same period.
static void period_wobble() {
    Pace p;
    int shows = 0;
    for (int i = 0; i < 2100; i++) {
        const int n = int(push(p, i * 1000.0 / 70, kP + (i & 1 ? 1e-9 : -1e-9)).size());
        if (i >= 70) shows += n;
    }
    CHECK(std::abs(shows - 29 * 120) <= 1);
}

static void period_change() {
    Pace p;
    for (int i = 0; i < 600; i++) push(p, i * 1000.0 / 60, kP);
    for (int i = 600; i < 700; i++) CHECK(push(p, i * 1000.0 / 60, kP / 2).size() == 4);
}

static bool only_cur_now(const std::vector<FgShow>& v, double now) {
    return v.size() == 1 && v[0].kind == FgShow::Cur && v[0].due_ms == now;
}

static void bad_period() {
    for (const double bad : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN()})
        for (const int fixed : {0, 2}) {
            Pace p;
            for (int i = 0; i < 20; i++) push(p, i * 1000.0 / 60, kP, fixed);
            for (int i = 20; i < 23; i++) CHECK(only_cur_now(push(p, i * 1000.0 / 60, bad, fixed), i * 1000.0 / 60));
        }
}

static void gap_resets() {
    Pace p;
    for (int i = 0; i < 20; i++) push(p, i * 1000.0 / 60, kP);
    const double t = 19 * 1000.0 / 60 + 150;
    CHECK(only_cur_now(push(p, t, kP), t));
    p.reset();
    CHECK(only_cur_now(push(p, 10000, kP), 10000));
}

// A real frame queued later than the pacer had it (behind the one still waiting at a cut): what follows comes after it.
static void hold_after_late_real() {
    for (int fixed : {0, 2}) {
        FgPace p;
        FgShow s[4];
        p.push(1000, 1000.0 / 60, fixed, s, 4);
        p.hold(1030);
        const int n = p.push(1005, 1000.0 / 60, fixed, s, 4);
        for (int i = 0; i < n; i++) CHECK(s[i].due_ms > 1030);
    }
}

static void need_hysteresis() {
    FgNeed n;
    double now = 0;
    const auto run = [&](double fps, double ms) {
        bool on = false;
        for (const double end = now + ms; now < end; now += 10) on = n.update(fps, 120, now);
        return on;
    };
    CHECK(!run(120, 1000));
    CHECK(!run(60, 300));     // one 0.3 s dip
    CHECK(!run(120, 1000));
    CHECK(!run(113, 500));    // 113 of 120: not yet at 0.5 s
    CHECK(run(113, 20));      // on at 0.5 s
    CHECK(run(119, 2900));    // back at 119: not off before 3 s
    CHECK(!run(119, 200));    // off after 3 s
    CHECK(run(60, 600));
    CHECK(!run(115, 6100));   // back over 95 % (96 %): a frame's delay is not paid for the 4 % still missing
    CHECK(run(60, 600));
    CHECK(run(113, 6100));    // under 95 %: stays on
    n.reset();
    CHECK(!run(120, 10));

    // jitter around the full rate must not hold it on: the 3 s mean decides
    CHECK(run(60, 600));
    int changes = 0;
    bool on = true;
    for (int i = 0; i < 1000; i++, now += 10) {
        const bool o = n.update(i % 2 ? 108 : 133, 120, now);
        changes += o != on;
        on = o;
    }
    CHECK(!on && changes == 1);
    // a steady 70 of 120 goes on once and stays on
    changes = 0;
    for (int i = 0; i < 1000; i++, now += 10) {
        const bool o = n.update(70, 120, now);
        changes += o != on;
        on = o;
    }
    CHECK(on && changes == 1);
}

// The host needs `host` ms for the first generated frame: after a few seconds (almost) no such slot is due sooner than that
// after its real frame, the shows stay evenly spaced, and the delay is no more than that asks for.
static void lead_covers_the_host() {
    for (const double fps : {40.0, 51.0, 53.0, 70.0, 90.0})
        for (const double host : {5.0, 8.0})
            for (const double jitter : {0.0, 0.5}) {
                Pace p;
                Source src{jitter};
                double last = 0, worst_step = 0, delay = 0;
                int shows = 0, frames = 0, gens = 0, soon = 0;
                for (int i = 0; i < int(30 * fps); i++) {
                    const double t = src.at(fps);
                    const auto v = push(p, t, kP, 0, host + 1);
                    check_group(v);
                    const bool warm = i > int(5 * fps);
                    if (warm && v.size() > 1) { gens++; soon += v[0].due_ms - t < host; }
                    for (const FgShow& s : v) {
                        if (warm) worst_step = std::max(worst_step, std::fabs(s.due_ms - last - kP));
                        last = s.due_ms;
                    }
                    if (warm) { shows += int(v.size()); frames++; delay += v.back().due_ms - t; }
                }
                const double sec = frames / fps;
                const bool ok = soon <= (jitter ? gens / 100 : 0) && worst_step <= 0.1 * kP && std::fabs(shows / sec - 120) <= 1 && delay / frames <= 1000.0 / fps + host + 2;
                if (!ok) std::printf("  fill %g host %g jitter %g: %d of %d too soon, step off by %.2f, shown %.1f, delay %.1f\n",
                                     fps, host, jitter, soon, gens, worst_step, shows / sec, delay / frames);
                CHECK(ok);
            }
}

// A fixed multiple whose lead is already enough is not delayed; one whose lead is too short is, by what is missing.
static void lead_adds_no_delay_where_enough() {
    for (const int n : {2, 3, 4}) {
        const double fps = 120.0 / n, step = 1000.0 / 120;
        for (const double lead : {0.0, 6.0, 11.0}) {
            Pace p;
            double delay = 0, got = 0;
            for (int i = 0; i < int(20 * fps); i++) {
                const double t = i * 1000.0 / fps;
                const auto v = push(p, t, kP, n, lead);
                if (i) { delay = v.back().due_ms - t; got = v[0].due_ms - t; }
            }
            CHECK(got >= lead);
            CHECK(std::fabs(delay - (1000.0 / fps + std::max(0.0, lead - step))) <= 0.6);
        }
    }
    Pace p;   // nothing missing: no delay, whatever the host takes
    for (int i = 0; i < 2000; i++) {
        const auto v = push(p, i * kP, kP, 0, 9);
        CHECK(v.size() == 1 && v[0].due_ms - i * kP <= kP + 0.6);
    }
    // the host getting fast again takes the shift back
    Pace q;
    double delay = 0;
    for (int i = 0; i < 40 * 60; i++) delay = push(q, i * 1000.0 / 60, kP, 0, i < 600 ? 12 : 0).back().due_ms - i * 1000.0 / 60;
    CHECK(std::fabs(delay - 1000.0 / 60) <= 0.6);
}

static void host_time_is_the_95th_percentile() {
    FgHostTime h;
    CHECK(h.lead() == 0);
    unsigned seed = 1;
    const auto next = [&] { seed = seed * 1103515245u + 12345u; return 3 + 4 * double((seed >> 16) % 1000) / 1000.0; };   // 3..7 ms
    // as psp_fg sees it: the wait ends at the frame's due time, `budget` after the arrival
    for (int i = 0; i < 20000; i++) {
        const double took = next(), budget = i % 3 ? 9 : 2;
        h.add(std::min(took, budget), took <= budget ? FgHostTime::Took : FgHostTime::Over);
    }
    CHECK(h.lead() > 6.8 + 1 - 0.6 && h.lead() < 7 + 1 + 0.6);
    for (int i = 0; i < 20000; i++) h.add(0.4, FgHostTime::Within);   // always there at once
    CHECK(h.lead() < 2);
    for (int i = 0; i < 200; i++) h.add(30, FgHostTime::Over);
    CHECK(h.lead() == 13);   // bounded
}

// A frame that is ready but looked at past its due time was too late all the same.
static void late_look_grows_the_lead() {
    FgHostTime h;
    for (int i = 0; i < 100; i++) h.first(true, false, true, 9, 9, 6);
    CHECK(h.lead() >= 9.5);
    FgHostTime w;   // there in time: says nothing about how long the host takes
    for (int i = 0; i < 100; i++) w.first(true, true, false, 9, 9, 20);
    CHECK(w.lead() == 0);
}

// With the host time measured (FgHostTime, fed as psp_fg does it) the schedule comes forward: the first generated frame is
// due host + 1 ms after its real frame, the real one an interval less one step later, no slot comes before the host is
// done, and the spacing is no worse than without bringing it forward.
struct Run { double delay, low, sd, late; };
static Run paced(double fps, int fixed, double host, double jitter, bool forward) {
    Pace p;
    FgHostTime h;
    Source src{jitter};
    double last = 0, delay = 0, low = 1e9, sum = 0, sq = 0;
    int frames = 0, gens = 0, late = 0, steps = 0;
    for (int i = 0; i < int(120 * fps); i++) {
        const double t = src.at(fps);
        const auto v = push(p, t, kP, fixed, h.lead(), forward ? h.floor() : 0);
        const bool warm = i > int(60 * fps);
        for (const FgShow& s : v) {
            if (warm) { const double d = s.due_ms - last; sum += d; sq += d * d; steps++; }
            last = s.due_ms;
        }
        if (v.size() > 1) {
            const double due = v[0].due_ms - t;
            h.first(false, host <= due, false, 0, host, due);
            if (warm) { gens++; late += due < host; low = std::min(low, due); }
        }
        if (warm) { frames++; delay += v.back().due_ms - t; }
    }
    return {delay / frames, low, std::sqrt(std::max(0.0, sq / steps - (sum / steps) * (sum / steps))), double(late) / gens};
}

static void delay_is_near_the_least() {
    const struct { double fps; int fixed; } rates[] = {{60, 2}, {30, 2}, {40, 3}, {30, 4}, {60, 0}, {40, 0}, {51, 0}, {53, 0}, {70, 0}, {90, 0}};
    for (const auto& r : rates)
        for (const double host : {1.0, 3.0, 5.0, 8.0})
            for (const double jitter : {0.0, 4.0}) {
                const Run now = paced(r.fps, r.fixed, host, jitter, true), old = paced(r.fps, r.fixed, host, jitter, false);
                // fixed, and fill at a whole fraction: N slots per real frame, the last one (N - 1) / N of an interval after the first
                const int n = r.fixed ? r.fixed : std::fmod(120.0, r.fps) == 0 ? int(120 / r.fps) : 1;   // 1: no whole number
                const double want = host + 1, least = want + (n - 1) * 1000.0 / r.fps / n;
                bool ok = now.late <= old.late + 0.003 && now.sd <= old.sd + 0.3 && now.delay <= old.delay + 0.1;
                if (!jitter) ok = ok && now.late == 0 && std::fabs(now.low - want) <= 1 && (n == 1 || std::fabs(now.delay - least) <= 1);
                if (!ok) std::printf("  %g fps x%d host %g jitter %g: delay %.1f (old %.1f, least %.1f), lowest lead %.1f, sd %.2f (%.2f), late %.3f (%.3f)\n",
                                     r.fps, r.fixed, host, jitter, now.delay, old.delay, least, now.low, now.sd, old.sd, now.late, old.late);
                CHECK(ok);
                if (std::getenv("PACE_TABLE")) std::printf("table %g x%d host %g jitter %g: delay %.1f -> %.1f, sd %.2f -> %.2f\n",
                                                           r.fps, r.fixed, host, jitter, old.delay, now.delay, old.sd, now.sd);
            }
}

// The host getting slower moves the schedule back after a few late frames (misses that repeat: one alone moves nothing;
// a missed frame only says the host took longer than its due time, so it takes 6 to get there), and nothing jumps backwards.
static void slower_host_is_covered_at_once() {
    for (const int fixed : {2, 0}) {
        Pace p;
        FgHostTime h;
        int late = 0;
        for (int i = 0; i < 6000; i++) {
            const double t = i * 1000.0 / 60, host = i < 3000 ? 2 : 6;
            const auto v = push(p, t, kP, fixed, h.lead(), h.floor());
            const double due = v[0].due_ms - t;
            if (v.size() > 1) { h.first(false, host <= due, false, 0, host, due); if (i > 1500) late += due < host; }
        }
        if (late > 6) std::printf("  x%d: %d frames late after the host slowed\n", fixed, late);
        CHECK(late <= 6);
    }
}

// 4x at 240: the schedule is not cut to fit the present queue (a slow host's first frame would be late on every real
// frame), and the queue has room for what the schedule holds. The late counts allowed are bd419b66's on the same runs
// (a minute at 60 real), before real frames were brought forward.
static void four_x_240_keeps_the_hosts_room() {
    const struct { int fixed; double host, jitter; int late; } runs[] = {{4, 2, 0, 0},  {4, 2, 4, 0},    {4, 11, 0, 77},  {4, 11, 4, 113},
                                                                         {0, 2, 0, 0},  {0, 2, 4, 2072}, {0, 11, 0, 76},  {0, 11, 4, 2749}};
    for (const auto& r : runs)
        for (const bool jump : {false, true}) {   // jump: the rate goes 60 -> 30 -> 60
            Pace p;
            FgHostTime h;
            Source src{r.jitter};
            std::vector<double> due;
            size_t most = 0;
            int late = 0;
            for (int i = 0; i < 3600; i++) {
                const double t = src.at(jump && i / 600 % 2 ? 30 : 60);
                const auto v = push(p, t, 1000.0 / 240, r.fixed, h.lead(), h.floor());
                for (const FgShow& s : v) due.push_back(s.due_ms);
                due.erase(std::remove_if(due.begin(), due.end(), [&](double d) { return d <= t + 0.1; }), due.end());   // due now: on its way out
                most = std::max(most, due.size());
                if (v.size() > 1) {
                    const double d = v[0].due_ms - t;
                    late += d < r.host;
                    h.first(false, r.host <= d, false, 0, r.host, d);
                }
            }
            const bool ok = most <= size_t(vkgl::PresentQueue::kSlots - 1) && (jump || late <= r.late + 2);
            if (!ok) std::printf("  4x/240 fixed %d host %g jitter %g jump %d: %d late (%d), %zu queued\n", r.fixed, r.host, r.jitter, jump, late, r.late, most);
            CHECK(ok);
        }
}

// 2x with one 12 ms host time every `every` real frames over a 2 ms host: mean delay, and frames late, in the second minute.
static std::pair<double, int> spiked(double fps, int every) {
    Pace p;
    FgHostTime h;
    double delay = 0;
    int late = 0, frames = 0;
    for (int i = 0; i < int(120 * fps); i++) {
        const double t = i * 1000.0 / fps, host = every && i % every == every - 1 ? 12 : 2;
        const auto v = push(p, t, kP, 2, h.lead(), h.floor());
        const double d = v[0].due_ms - t;
        if (v.size() > 1) h.first(false, host <= d, false, 0, host, d);
        if (i >= int(60 * fps)) { delay += v.back().due_ms - t; frames++; late += v.size() > 1 && d < host; }
    }
    return {delay / frames, late};
}

// A single slow frame may cost its own generated frame, not seconds of delay; slow frames that keep coming are covered.
static void spikes() {
    for (const double fps : {30.0, 60.0}) {
        const auto none = spiked(fps, 0), rare = spiked(fps, int(6 * fps)), often = spiked(fps, int(fps / 3));
        std::printf("spikes %g real: delay %.1f, one in 6 s %.1f (%d late), three a second %.1f (%d late)\n", fps, none.first, rare.first, rare.second,
                    often.first, often.second);
        CHECK(rare.first <= none.first + 0.3 && rare.second <= 10);
        // covered as far as the delay without bringing forward reaches: at 60 real that is less than the 12 ms
        CHECK(often.first >= none.first + 4 && (fps > 30 || often.second == 0));
    }
}

// The first batch after a start or a break runs a cold host: it does not count.
static void cold_batch_counts_for_nothing() {
    FgHostTime h;
    h.first(false, true, false, 0, 6, 20);
    CHECK(h.floor() == 0 && h.lead() == 0);
    for (int i = 0; i < 100; i++) h.first(false, true, false, 0, 2, 20);
    CHECK(h.floor() == 3);
    h.restart();
    h.first(false, true, false, 0, 11, 20);
    CHECK(h.floor() == 3);
}

// Fill with a fast host, also after the game's rate changes and at rates a little off a half or whole of the target (the
// slots slide against the real frames there): the delay stays within 1 ms of fixed limits, or under them.
// The limits are bd419b66's delays (the pacer before real frames were brought forward), run once on these same inputs.
static void fill_delay_is_at_most_bd419b66s_plus_1ms() {
    const struct { double fps, delay[3]; } runs[] = {   // jitter 0, 2, 4
        {59.94, {16.75, 17.48, 19.17}}, {60, {16.67, 16.67, 17.10}}, {60.5, {18.38, 18.51, 19.40}}, {61, {17.74, 18.63, 19.26}},
        {62, {16.73, 17.99, 19.31}},    {70, {13.44, 14.69, 17.85}}, {86, {10.51, 11.86, 14.05}}};
    for (const auto& r : runs)
        for (int j = 0; j < 3; j++) {
            Pace p;
            FgHostTime h;
            Source src{2.0 * j};
            double sum = 0;
            int n = 0;
            for (int i = 0; i < int(30 * 94 + 90 * r.fps); i++) {   // 30 s at 94, then 90 s at the rate
                const bool before = i < 30 * 94;
                const double t = src.at(before ? 94 : r.fps);
                const auto v = push(p, t, kP, 0, h.lead(), h.floor());
                if (v.size() > 1) { const double due = v[0].due_ms - t; h.first(false, 2 <= due, false, 0, 2, due); }
                if (!before && i > 30 * 94 + int(30 * r.fps)) { sum += v.back().due_ms - t; n++; }
            }
            const double delay = sum / n, limit = r.delay[j] + 1;
            if (delay > limit) std::printf("  %g fps jitter %d: delay %.2f, limit %.2f\n", r.fps, 2 * j, delay, limit);
            CHECK(delay <= limit);
        }
}

// Through every change of state, on one pacer as psp_fg keeps it: due times never go backwards (Pace), no run of late
// frames, and 30 s later the delay is what a fresh start at the same settings reaches.
static void changes_settle() {
    struct Phase { const char* name; double fps; int fixed; double period, host; int before; };   // before: 1 pause, 2 lost host
    const Phase phases[] = {{"2x 60", 60, 2, kP, 3, 0},       {"2x 30", 30, 2, kP, 3, 0},       {"back to 60", 60, 2, kP, 3, 0},
                            {"fill on", 50, 0, kP, 3, 0},     {"fill off", 60, 2, kP, 3, 0},    {"target 240, 4x", 60, 4, 1000.0 / 240, 3, 0},
                            {"target 120", 60, 2, kP, 3, 0},  {"pause", 60, 2, kP, 3, 1},       {"lost host", 60, 2, kP, 3, 2}};
    auto run = [](Pace& p, FgHostTime& h, double& t, const Phase& ph, int* late) {
        double delay = 0;
        const int n = int(30 * ph.fps), tail = int(2 * ph.fps);
        for (int i = 0; i < n; i++, t += 1000.0 / ph.fps) {
            const auto v = push(p, t, ph.period, ph.fixed, h.lead(), h.floor());
            const double d = v[0].due_ms - t;
            if (v.size() > 1) { *late += d < ph.host; h.first(false, ph.host <= d, false, 0, ph.host, d); }
            if (i >= n - tail) delay += v.back().due_ms - t;
        }
        return delay / tail;
    };
    Pace p;
    FgHostTime h;
    double t = 0;
    for (const Phase& ph : phases) {
        if (ph.before == 1) t += 5000;
        if (ph.before == 2) { t += 2000; h = FgHostTime{}; p.reset(); }
        int late = 0, fresh_late = 0;
        const double got = run(p, h, t, ph, &late);
        Pace q;
        FgHostTime g;
        double u = 0;
        const double fresh = run(q, g, u, ph, &fresh_late);
        const bool ok = late <= 3 && got <= fresh + 1;
        if (!ok) std::printf("  %s: delay %.1f (fresh %.1f), %d late\n", ph.name, got, fresh, late);
        CHECK(ok);
    }
}

// A full GPU: the game's own picture of a real frame is done only long after its hand-over, with generation off too. The
// lead may be that much longer than the host's 13 ms.
static void backlog_lifts_the_lead() {
    FgHostTime h;
    const auto late = [&](double ms) { for (int i = 0; i < 200; i++) h.first(false, false, true, ms, 0, 0); };
    late(30);   // the first one is the cold batch
    CHECK(h.extra() == 0 && h.lead() == 13 && h.floor() == 13);
    h.backlog(17.5);
    CHECK(h.extra() > 0 && h.extra() < 2);   // smoothed: one slow frame moves it little
    for (int i = 0; i < 300; i++) h.backlog(17.5);
    CHECK(std::fabs(h.extra() - 17.5) < 0.1);
    late(45);
    CHECK(std::fabs(h.lead() - 30.5) < 0.1 && std::fabs(h.floor() - 30.5) < 0.1);
    for (int i = 0; i < 500; i++) h.backlog(1000);
    CHECK(h.extra() == 40);
    for (int i = 0; i < 500; i++) h.backlog(-1000);
    CHECK(h.extra() == 0);
    for (int i = 0; i < 300; i++) h.backlog(20);
    late(45);
    h.backlog_reset();   // a camera cut, another mode
    CHECK(h.extra() == 0 && h.lead() == 13 && h.floor() == 13);
}

// The schedule follows: with a backlog the generated frame is due that much later, without one it is back at once, and due
// times never go back.
static void backlog_shifts_the_schedule() {
    for (const int n : {0, 2}) {
        FgPace p;
        const double fps = 45, step = 1000.0 / fps, period = 1000.0 / 90;
        double t = 0, last = -1e9, got = 0;
        const auto run = [&](int frames, double extra) {
            for (int i = 0; i < frames; i++, t += step) {
                FgShow out[8];
                const int c = p.push(t, period, n, out, 8, 13 + extra, 13 + extra, extra);
                for (int k = 0; k < c; k++) { CHECK(out[k].due_ms >= last - 1e-9); last = out[k].due_ms; }
                got = out[0].due_ms - t;
            }
        };
        run(900, 0);
        CHECK(got < 14.5);
        run(900, 20);
        CHECK(got > 32 && got < 36);
        const double with = got;
        run(45, 0);   // the backlog's part goes within a second; the host's own 16 ms of shift goes slowly, as before
        CHECK(got < with - 3 && got < 30);
    }
}

// psp_fg's loop: 18 ms real frames filled to 90, host(t) ms for each generated frame (< 0: nothing missing), the game's
// own backlog backlog(t). Times are from `from`.
struct Sim { double in_time = -1, out = -1; int late = 0, pictures = 0, judged = 0; bool forwards = true; };
template <class Host, class Backlog> static Sim sim(Host host, Backlog backlog, double from, double until) {
    FgHostTime h;
    FgPace p;
    FgBackoff b;
    b.base = 60;
    FgShow out[8];
    Sim r;
    const double real = 18, period = 1000.0 / 90;
    double last_due = 0;
    std::vector<std::pair<FgPending, double>> pend;   // a batch and when its host has finished it
    int shown = 0;
    double now = 0;
    // as psp_fg_poll looks: every ms, through fg_collect itself, so first() is told exactly what the game tells it
    const auto collect = [&] {
        for (auto& [q, done_at] : pend) {
            const int dropped = fg_collect(q, h, now, [&, at = done_at](uint64_t) { return now >= at; }, [&](int) {
                shown++;
                if (now >= from && r.in_time < 0) r.in_time = now - from;
                if (now > from + 1000) r.pictures++;
                return true;
            });
            if (now > from + 1000) { r.late += dropped; r.pictures += dropped; }
        }
    };
    for (double t = 0; t < until && r.out < 0; t += real) {
        const double took = host(t);
        if (took < 0) { p.reset(); pend.clear(); now = t; continue; }
        h.backlog(backlog(t));
        for (; now < t; now++) collect();
        now = t;
        const int n = p.push(t, period, 0, out, 4, h.lead(), h.floor(), h.extra());
        for (int i = 0; i < n; i++) { r.forwards &= out[i].due_ms >= last_due; last_due = out[i].due_ms; }
        if (n >= 2) {
            FgPending q;
            q.gens = n - 1;
            q.arrived = t;
            for (int k = 0; k < n - 1; k++) { q.due[k] = out[k].due_ms; q.slack[k] = (out[k + 1].due_ms - out[k].due_ms) / 2; }
            pend.push_back({q, t + took});
        }
        while (!pend.empty() && pend.front().first.empty()) pend.erase(pend.begin());
        double pause = 0;
        if (!b.catching_up(p.behind(), real)) {
            const double had = b.ms;
            if (b.add(t, real, shown, 90, &pause)) r.out = t - from;
            r.judged += had + real >= 3000 && b.ms == 0;
        }
        shown = 0;
    }
    return r;
}

static void a_slow_host_is_in_time_within_a_second() {
    const Sim r = sim([](double) { return 25.0; }, [](double) { return 16.0; }, 0, 8000);
    CHECK(r.in_time >= 0 && r.in_time <= 1300 && r.out < 0);   // aim was 1 s, it takes 1.18: the estimate grows 0.5 ms a picture
    CHECK(r.pictures > 100 && r.late * 20 < r.pictures);
}

static void a_light_fight_that_turns_heavy_is_caught_up() {
    const Sim r = sim([](double t) { return t < 30000 ? 5.0 : 25.0; }, [](double t) { return t < 30000 ? 0.0 : 16.0; }, 30000, 40000);
    CHECK(r.in_time >= 0 && r.in_time <= 1500 && r.out < 0 && r.forwards);
    CHECK(r.late * 20 < r.pictures);
    // the same after a Fill that idled 10 s
    const Sim i = sim([](double t) { return t < 180 ? 4.0 : t < 10200 ? -1.0 : 25.0; }, [](double) { return 16.0; }, 10200, 18000);
    CHECK(i.in_time >= 0 && i.in_time <= 1200 && i.out < 0);   // aim was 1 s, it takes 1.04
}

static void a_hopeless_or_jumping_host_is_judged() {
    const Sim r = sim([](double) { return 100.0; }, [](double) { return 0.0; }, 0, 20000);
    CHECK(r.out > 3000 && r.out < 6500);
    const Sim j = sim([](double t) { return std::fmod(t, 2000) < 1000 ? 5.0 : 80.0; }, [](double) { return 16.0; }, 0, 60000);
    CHECK((j.judged > 0 || j.out >= 0) && j.forwards);
    const Sim k = sim([](double t) { return std::fmod(t, 2000) < 1000 ? 5.0 : 25.0; }, [](double) { return 16.0; }, 0, 60000);
    CHECK((k.judged > 10 || k.out >= 0) && k.forwards);
    // one held frame every 3 s does not put the judgement off
    FgBackoff b;
    b.base = 60;
    double out_at = -1, pause = 0;
    for (double t = 0; t < 60000 && out_at < 0; t += 18)
        if (!b.catching_up(std::fmod(t, 2500) < 18, 18) && b.add(t, 18, 0, 90, &pause)) out_at = t;
    CHECK(out_at > 0 && out_at < 3500);
}

// A host that needs 30 ms at 30 real fps, 2x: dropped for good under the 12 ms limit (the RP6 in a heavy fight); in time
// with PSPRECOMP_FG_MAX_HOST_MS=28 (ctest fg_pace_max_host).
static int slow_host_30_of_60(bool wide) {
    FgPace p;
    FgHostTime h;
    int in_time = 0;
    for (int i = 0; i < 900; i++) {
        const double t = 100 + i * (1000.0 / 30);
        FgShow out[4];
        if (p.push(t, 1000.0 / 60, 2, out, 4, h.lead(), 0) != 2) continue;
        const double due = out[0].due_ms - t, deadline = due + (out[1].due_ms - out[0].due_ms) / 2;
        h.add(30 <= deadline ? 30 : due, 30 <= deadline ? FgHostTime::Took : FgHostTime::Over);
        if (i >= 600) in_time += 30 <= deadline;
    }
    const bool ok = wide ? in_time == 300 : in_time == 0;
    std::printf("slow host, %s limit: %d of 300 in time: %s\n", wide ? "wide" : "default", in_time, ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}

int main(int argc, char**) {
    if (argc > 1) return slow_host_30_of_60(true);
    g_fail += slow_host_30_of_60(false);
    a_slow_host_is_in_time_within_a_second();
    a_light_fight_that_turns_heavy_is_caught_up();
    a_hopeless_or_jumping_host_is_judged();
    backlog_lifts_the_lead();
    backlog_shifts_the_schedule();
    delay_is_near_the_least();
    slower_host_is_covered_at_once();
    late_look_grows_the_lead();
    four_x_240_keeps_the_hosts_room();
    spikes();
    cold_batch_counts_for_nothing();
    changes_settle();
    fill_delay_is_at_most_bd419b66s_plus_1ms();
    lead_covers_the_host();
    lead_adds_no_delay_where_enough();
    host_time_is_the_95th_percentile();
    on_target_generates_nothing();
    half_rate();
    fill_only_missing();
    fill_short_of_the_target();
    faster_than_target();
    fixed_multiples();
    steps_4x();
    due_follows_a_fast_game();
    rough_jitter();
    mode_switch();
    period_wobble();
    period_change();
    bad_period();
    gap_resets();
    need_hysteresis();
    hold_after_late_real();
    if (!g_fail) std::printf("fg_pace: all checks passed\n");
    else std::printf("%d check(s) failed\n", g_fail);
    return g_fail != 0;
}
