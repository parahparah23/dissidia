#include "psp_fg_pace.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>

namespace {
constexpr double kGapMs = 100;   // a longer interval is a pause, a load or a hitch
constexpr double kPull = 0.05;   // periods: how far one show may move the output clock
constexpr double kBack = 0.9;    // periods: the same when the clock is far ahead; under 1, so it still advances
constexpr double kSame = 1e-6;   // relative: periods this close are one period (rounding)
constexpr double kUp = 0.1;      // ms a real frame: the shift growing
constexpr double kUpBehind = 1;  // the same while clearly behind the host's time
constexpr double kBehind = 4;    // ms short of the lead: past the host's spread (LSFG 1.5..4.5) and most phase dips (~10 a minute pass it at 30 -> 90 with jitter; harmless)
constexpr double kDown = 0.02;   // ms a real frame: the shift shrinking
constexpr double kStep = 0.5;    // ms a host time: the estimate growing (and a 19th of it shrinking)
constexpr int kOutliers = 3;     // of 256 host times: longer ones than the 4th longest do not move the schedule
constexpr double kWindowMs = 2000;   // the lead runs through its range as the two clocks slide: the lowest of 2-4 s counts
// ms: a slower host drops frames (and the schedule is not shifted further for it); plus the game's backlog. The shift may be
// 4 ms more. PSPRECOMP_FG_MAX_HOST_MS=12..40 (test aid): read on first use, the game loads env.txt after static init.
// Only a cap, the schedule follows the measured time below it. Android: a RP6 takes 16..29 ms (PSP_FG_TEST_ANDROID: unit test).
#if defined(__ANDROID__) || defined(PSP_FG_TEST_ANDROID)
constexpr double kMaxHost = 28;
#else
constexpr double kMaxHost = 12;
#endif
double max_host() {
    static const double v = [] { const char* e = std::getenv("PSPRECOMP_FG_MAX_HOST_MS"); const double set = e ? std::atof(e) : 0; return std::clamp(set > 0 ? set : kMaxHost, 12.0, 40.0); }();   // empty or not a number: the default
    return v;
}
double max_shift() { return max_host() + 4; }
}

void FgHostTime::add(double ms, Seen seen) {   // up kStep for a longer time, down a 19th of it for a shorter one: the 95th percentile
    if (ms > est_ ? seen != Within : seen == Over && ms == est_) est_ = std::min(est_ + kStep, max_host() + extra_);
    else if (ms <= est_ && seen != Over) est_ = std::max(0.0, est_ - kStep / 19);
}

void FgHostTime::ready(double ms) {
    last_[count_++ % 256] = ms;
    static const bool log = std::getenv("PSPRECOMP_FG_TIMING") != nullptr;   // the helper prints its GPU times with it too
    if (!log || count_ % 128) return;
    const int n = int(std::min(count_, 256u));
    double v[256];
    std::copy(last_, last_ + n, v);
    std::sort(v, v + n);
    std::fprintf(stderr, "[FG] host seen ready (or given up) after ms: p50 %.1f p95 %.1f max %.1f (%d frames)\n", v[n / 2], v[n * 95 / 100], v[n - 1], n);
}

double FgHostTime::lead() const { return est_ > 0 ? std::min(est_, max_host() + extra_) + 1 : 0; }

double FgHostTime::floor() const {
    const int n = int(std::min(count_, 256u));
    if (!n) return 0;
    double v[256];
    std::copy(last_, last_ + n, v);
    const int skip = std::min(kOutliers, n / 8);
    std::nth_element(v, v + skip, v + n, std::greater<double>());
    return v[skip] > 0 ? std::min(v[skip], max_host() + extra_) + 1 : 0;
}

void FgPace::steer(double t_ms, double lead, double want, double floor) {
    if (t_ms - window_ >= kWindowMs) {
        low_[1] = t_ms - window_ < 2 * kWindowMs ? low_[0] : 1e9;
        low_[0] = 1e9;
        window_ = t_ms;
    }
    if (lead >= 0) low_[0] = std::min(low_[0], lead);
    const double low = std::min(low_[0], low_[1]);
    // below zero the margin is the longest recent host time, not the 95th percentile: a frame must not come late for it
    const double keep = shift_ > 0 || floor <= 0 ? want : std::max(want, floor);
    if (lead >= 0) behind_ = want - lead > kBehind;
    if (lead >= 0 && lead < want) shift_ = std::min(shift_ + (behind_ ? kUpBehind : kUp), max_shift() + extra_);
    else if (low >= 1e9) shift_ += std::clamp(-shift_, -kDown, kDown);   // no generated frame for long: back to none
    else if (low > keep + 0.5) {
        const double down = shift_ - std::min(kDown, low - keep - 0.5);
        shift_ = shift_ > 0 ? std::max(0.0, down) : floor > 0 ? std::max(-(max_shift() + extra_), down) : shift_;
    }
}

void FgPace::reset() { n_ = -1; behind_ = false; }

int FgPace::push(double t_ms, double period_ms, int fixed_n, FgShow* out, int max, double lead_ms, double floor_ms, double extra_ms) {
    extra_ = extra_ms;
    shift_ = std::clamp(shift_, -(max_shift() + extra_), max_shift() + extra_);   // a backlog that is gone takes its delay with it
    if (max <= 0) return 0;
    const double prev = prev_, dt = t_ms - prev;
    prev_ = t_ms;
    if (n_ < 0 || !(period_ms > 0) || dt <= 0 || dt > kGapMs) {
        n_ = 0;
        smooth_ = shown_ = 0;
        anchor_ = t_ms;
        period_ = period_ms;
        clocked_ = false;
        clock_ = t_ms;
        out[0] = {FgShow::Cur, 1.0f, t_ms};
        return 1;
    }
    smooth_ += (dt - smooth_) * std::max(0.1, 1.0 / ++n_);   // the mean at first, then a moving average

    // Fill with more missing than `max` can show: evenly spaced like a fixed multiple. On the clock's steps the schedule would fall behind the real frames
    // a little more each time until every generated frame was past due (RP6, 28 Dec: 55 real, 1 wanted for each, none shown).
    if (fixed_n <= 0 && max > 1) {
        static const bool old = std::getenv("PSPRECOMP_FG_FILL_SHORT_OLD") != nullptr;
        short_ = !old && smooth_ > period_ms * max * (short_ ? 0.93 : 0.99);
        if (short_) fixed_n = max;
    }
    int n;
    if (fixed_n > 0) {
        n = std::min(fixed_n, max);
        anchor_ = t_ms;   // a switch to fill starts here
        shown_ = 0;
        clocked_ = false;
    } else {
        if (!(std::fabs(period_ms - period_) <= kSame * period_)) {
            period_ = period_ms;
            anchor_ = prev;
            shown_ = 0;
        }
        const double due = std::round((t_ms - anchor_) / period_);   // shows the clock asks for since the anchor
        const double add = std::max(1.0, due - shown_);
        shown_ += add;
        if (shown_ - due > 1) {   // faster than the target: owe nothing later
            anchor_ = t_ms;
            shown_ = 0;
        }
        n = int(std::min(add, double(max)));
    }

    const double want_lead = std::min(lead_ms, max_host() + extra_ + 1), want_floor = std::min(floor_ms, max_host() + extra_ + 1);
    const double early = std::max(want_lead, want_floor);   // the soonest the first generated slot of a brought-forward schedule
    if (floor_ms <= 0) shift_ = std::max(shift_, 0.0);
    else if (shift_ < 0 && fixed_n > 0) shift_ = std::max(shift_, std::min(0.0, early - smooth_ / n));   // at once, not late

    // Due times never go backwards: clock_ is the last one handed out, in either mode.
    // Fixed: from then (or now, if later) to one interval from now, never squeezed under half an interval.
    // (brought forward, "now" is -shift_ earlier: the slots stay evenly spaced and the first one is still after t_ms)
    const double from = std::max(t_ms + std::min(shift_, 0.0), clock_), to = std::max(t_ms + smooth_ + shift_, from + smooth_ / 2);
    for (int k = 1; k <= n; k++) {
        if (fixed_n > 0) {
            clock_ = from + (to - from) * k / n;
        } else {   // even steps, pulled toward the real frame being due one real interval after it came
            const double want = t_ms + smooth_ + shift_ - (n - k) * period_ms, step = clock_ + period_ms, off = want - step;
            const double far = 2 * period_ms + smooth_ + max_shift() + extra_;
            if (!clocked_ || off > far) clock_ = std::max(want, clock_ + (1 - kBack) * period_ms);   // jump forward only
            else clock_ = step + std::clamp(off, -(off < -far ? kBack : kPull) * period_ms, kPull * period_ms);
            clocked_ = true;
            if (shift_ < 0) {   // no slot sooner than its host time, and nothing due in the past
                const double soonest = t_ms + (k == 1 && n > 1 ? early : 0);
                if (clock_ < soonest) {
                    shift_ = std::min(0.0, shift_ + (soonest - clock_));
                    clock_ = soonest;
                }
            }
        }
        out[k - 1] = {k < n ? FgShow::Gen : FgShow::Cur, float(k) / float(n), clock_};
    }
    // no generated frame in this one: its lead counts for nothing, and with none for long the shift goes
    steer(t_ms, n > 1 ? out[0].due_ms - t_ms : -1, want_lead, want_floor);
    return n;
}

void FgNeed::reset() {
    on_ = false;
    since_ = -1;
}

bool FgNeed::update(double real_fps, double target_fps, double now_ms) {
    if (on_) {   // off when the mean over 3 s (which jitter does not move) is back at 95 %: less missing is not worth the delay
        if (since_ < 0) { since_ = now_ms; sum_ = 0; count_ = 0; }
        sum_ += real_fps;
        count_++;
        if (now_ms - since_ >= 3000) {
            on_ = sum_ < target_fps * 0.95 * count_;
            since_ = -1;
        }
    } else if (real_fps >= target_fps * 0.95) since_ = -1;
    else if (since_ < 0) since_ = now_ms;
    else if (now_ms - since_ >= 500) {
        on_ = true;
        since_ = -1;
    }
    return on_;
}
