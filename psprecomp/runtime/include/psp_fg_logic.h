// psp_fg_logic.h: frame generation's decisions as plain arithmetic (psp_fg.cpp uses them; tests/test_fg_logic.cpp).
#pragma once
#include "psp_fg_pace.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

// The size the host works at: the render target's, at most 2560x1440 pixels in total and never above the picture's size in
// the window. 0 x 0: the window has no size (minimised), which asks for none.
inline void fg_scene_size(int w, int h, int pic_w, int pic_h, int* out_w, int* out_h) {
    if (pic_w <= 0 || pic_h <= 0) { *out_w = *out_h = 0; return; }
    double k = std::min(1.0, std::sqrt(2560.0 * 1440.0 / (double(w) * h)));
    k = std::min({k, double(pic_w) / w, double(pic_h) / h});
    *out_w = std::max(1, int(w * k + 1e-6));
    *out_h = std::max(1, int(h * k + 1e-6));
}

// How a fixed multiple n is paced under `limit` shows a second (the player's frame rate, with vsync on also the
// display's refresh; 0 = none): n or the whole number below it = that many shows per real frame, 1 = no room for a
// generated one, 0 = fill up to the limit.
inline int fg_fixed_n(int n, double real_ms, double limit) {
    if (limit <= 0 || real_ms <= 0) return n;
    const double fit = limit * real_ms / 1000.0;
    if (fit >= n - 0.1) return n;
    const int whole = int(fit + 0.1);
    if (std::fabs(fit - whole) <= 0.1) return std::max(1, whole);
    return fit < 1 ? 1 : 0;
}

// Frames above the screen's refresh rate are never seen: with vertical sync on, and without it where the swapchain still
// drops or delays them (MAILBOX: gamescope offers no IMMEDIATE; FIFO). Only IMMEDIATE tears them onto the screen.
inline bool fg_screen_limited(bool vsync, const char* mode) {
    return vsync || !std::strcmp(mode, "MAILBOX") || !std::strcmp(mode, "FIFO");
}

// The game's frame rate for a fixed multiple n: rate / n rounded up to a multiple of 30, at least 30, never above rate.
inline int fg_real_cap(int n, int rate) {
    if (n < 2) return rate;
    return std::min(rate, std::max(30, (rate + 30 * n - 1) / (30 * n) * 30));
}

// The real frame time to ask fg_fixed_n with: under fg_real_cap the game is no faster than the cap, so a time from before
// the cap (a measuring pause) must not say "no room".
inline double fg_capped_ms(int n, double real_ms, double shows) {
    return real_ms > 0 && shows > 0 ? std::max(real_ms, 1000.0 / fg_real_cap(n, int(shows))) : real_ms;
}

// fg_fixed_n without flapping: a changed answer counts only once it has held for 30 real frames. Another mode or limit
// counts at once.
struct FgFixed {
    int n = 0, mode = 0, want = 0, held = 0;   // mode 0: no answer yet
    double limit = 0;
    int update(int mode_n, double real_ms, double shows) {
        if (real_ms <= 0) return mode_n == mode ? n : mode_n;
        const int w = fg_fixed_n(mode_n, real_ms, shows);
        if (mode_n != mode || shows != limit) { n = w; mode = mode_n; limit = shows; held = 0; }
        else if (w == n) held = 0;
        else {
            if (w != want) held = 0;
            want = w;
            if (++held >= 30) { n = w; held = 0; }
        }
        return n;
    }
};

// SDL_DisplayMode::refresh_rate as SDL2 on Windows gives it: a whole number, 59 for 59.94 Hz and so on. Those known readings
// are taken as the rate above, so nothing is held or filled to a frame short of the screen.
inline int fg_screen_hz(int read) { return read == 59 || read == 119 || read == 143 || read == 164 || read == 239 ? read + 1 : read; }

// The most Off could show: the target (the player's frame rate, with vsync at most the refresh rate). Unlocked without
// vsync the game may draw more than that under 2x/3x/4x, so for them there is none (1e9).
inline double fg_limit(double target, bool nx, bool unlocked, double hz) { return nx && unlocked && hz <= 0 ? 1e9 : target; }

// What the back-off's judgement holds for: another target, refresh rate (or vsync), window size or chosen Internal
// Resolution is another question. The player's chosen scale, not the one drawn: a dynamic one steps under the very load
// that is judged and measured.
struct FgJudged {
    double limit = 0, hz = 0, pw = 0, ph = 0, chosen_scale = 0;
    bool operator!=(const FgJudged& o) const { return limit != o.limit || hz != o.hz || pw != o.pw || ph != o.ph || chosen_scale != o.chosen_scale; }
};

// Generation must be better than Off, or it steps back. `limit` is the most Off could show (fg_limit):
// while generation shows 95 % of it, Off cannot be better, and nothing is measured. `base` is the rate the game reaches with
// real frames only, from frames presented as with Off: for Fill, the last quarter to half second before it switches on (the
// frames that were missing); else 1 s of them after 1 s to settle (5 s into a fight), in a measuring pause or while stepped
// back (Fill leaves out the quarter seconds of them that ran at 99 % of the limit or more: nothing was missing there). A
// pause ends after 5 s with what it has. The pause comes when generation shows under 95 % of the limit: once if there is no base, and after every 2 min of it.
// 3 s of generating frames are judged: shown under min(1.15 x base, 0.95 x limit) and it is off for 30 s, doubled on every
// further failure up to 5 min. A long frame (100 ms or more) leaves only its own interval out, of the base and of the
// judged frames alike. A pause, a menu, the end of a fight or a gap over 1 s starts the 3 s anew; a cut or a cut-in does not.
// Also worse, whatever is shown: fewer real frames than 0.9 x min(base, 30). Under the PSP's 30 a game may run slower. For
// this one, long frames count too once they are more than one in five: then they are the frame rate, not hitches (saturated,
// generating: every other frame).
// shortcut: no scene split while measuring or stepped back, so a camera cut there counts in the rate.
struct FgBackoff {
    static constexpr double kFight = 5000, kSettle = 1000, kBucket = 250, kMeasure = 1000, kAgain = 120000;
    static constexpr double kLong = 100, kPauseMax = 5000;
    static constexpr double kGameFps = 30;   // the PSP's rate
    struct Rate { double ms = 0; int n = 0; };
    double base = 0;                 // 0: not known
    bool again = false;              // a measuring pause is due: frames must be presented as with Off
    bool carried = false;            // base is from the fight before: measured again before it may step back
    double settle = kSettle;         // ms of frames to go before a rate counts
    Rate cur, prev, meas;            // settled Off frames: the running quarter second, the one before, the measurement
    double last[2] = {0, 0};         // the two measurements before this one, since generating last
    double ms = 0, held = 0, unchecked = 0, pause = 30000, until = 0;   // until 0: not stepped back
    double saw_shown = 0, saw_real = 0, saw_base = 0, saw_plain = 0;    // fps of the window that stepped back
    double plain = 0;                // plain drawing's rate from the replay gate's last comparison: generation has to beat that too, for one step back
    bool wait = false;               // the replay gate is comparing: no retry now (it would be cut off)
    double asked = 0;                // ms of frames the measuring pause has had
    int frames = 0, shown = 0;
    double caught = 0;               // ms not judged for catching up, since the last judgement
    double long_ms = 0;              // the judged window's long frames, for the real-frame floor
    int long_n = 0;
    double stuck = 0;                // ms in a row of frames that cannot be generated from while the cap holds

    void new_fight() { *this = FgBackoff{}; settle = kFight; }
    // another mode, target, window or scale: all afresh, but not the rest of a new fight's settle time (its load hitches)
    void reset() { const double s = settle; *this = FgBackoff{}; settle = std::max(kSettle, s); }
    void restart_window() { ms = long_ms = stuck = 0; frames = shown = long_n = 0; }
    // True: don't judge this frame, the schedule is still moving out to the host's time (FgPace::behind). At most 3 s of
    // generating, then not again until a judgement is through, so a hopeless or wildly varying host is still judged.
    bool catching_up(bool behind, double dt_ms) {
        if (!behind || caught >= 3000) return false;
        if (caught == 0) restart_window();   // only once: a held frame now and then must not put judging off for minutes
        caught += std::clamp(dt_ms, 0.0, 100.0);
        return true;
    }
    // the cut frame is not judged; restarting the 3 s here would let frequent cuts hide a harmful mode
    void cut() { settle = std::max(settle, kSettle); }
    // Every frame of a running fight. ok: it can be used, or no cap holds. True: the cap has stood for 3 s with nothing
    // to generate from (the HUD layer fails, an unknown blend, no HUD mark), so it steps back.
    bool cannot(bool ok, double now_ms, double dt_ms, double* pause_ms = nullptr) {
        stuck = ok ? 0 : stuck + std::clamp(dt_ms, 0.0, kLong);
        if (stuck < 3000) return false;
        if (pause_ms) *pause_ms = pause;
        until = now_ms + pause;
        pause = std::min(2 * pause, 300000.0);
        held = unchecked = saw_shown = saw_real = saw_base = 0;
        restart_window();
        return true;
    }
    static bool slower(double real, double base) { return real < 0.9 * std::min(base, kGameFps); }
    // Fill idle: in a light moment a pause is dropped. Not while the game is still slow, or its speed is not known.
    void fill_idle(double real_ms, double limit) { if (real_ms > 0 && real_ms * 0.99 * limit <= 1000) again = false; }
    // True while stepped back. *retry: it ends with this call.
    bool off(double now_ms, bool* retry = nullptr) {
        const bool over = until > 0 && now_ms >= until && !wait;
        if (over) until = 0;
        if (retry) *retry = over;
        return until > 0;
    }
    // A real frame presented as with Off, dt_ms after the one before. True: a baseline that was waited for is there now.
    // Stepped back against a much lighter scene, so that what generation showed would do in this one, ends the step back.
    bool off_frame(double dt_ms, double limit, bool fill) {
        if (dt_ms >= kLong) return false;
        const double dt = std::max(dt_ms, 0.0);
        // a pause ends after 5 s of such frames (a menu's or a burst's time does not come here)
        const bool late = again && (asked += dt) >= kPauseMax;
        if (settle > 0) settle -= dt;
        else { cur.ms += dt; cur.n++; }
        if (cur.ms >= kBucket) {
            // Fill: a quarter second that was missing nothing is from a light moment, where nothing is to be judged. Not
            // frame by frame: with vsync the frames of a slow game are 16.7 or 33.3 ms, and only the slow ones would count.
            if (!fill || cur.n * 1000.0 < 0.99 * limit * cur.ms) { meas.ms += cur.ms; meas.n += cur.n; }
            prev = cur;
            cur = Rate{};
        }
        // late: with its slow quarter seconds, or (none: all at the limit) the last one as it was
        if (meas.ms < kMeasure && !late) return false;
        const Rate r = meas.n ? meas : prev;
        if (!r.n) { again = false; return false; }
        // the best of up to three in a row: a short dip (a cut, a hitch, shaders compiling) neither becomes the base nor ends a
        // step back (a first reading, at the measuring pause, has no others and can still become the base)
        const double now_rate = r.n * 1000.0 / r.ms, rate = std::max({now_rate, last[0], last[1]});
        const bool three = last[1] > 0;   // a first reading alone does not end a step back either
        last[1] = last[0];
        last[0] = now_rate;
        const bool waited = again || base <= 0;
        meas = Rate{};
        const bool early = three && until > 0 && !wait && rate < 0.9 * saw_base && saw_shown >= std::min(1.15 * rate, 0.95 * limit)
            && !slower(saw_real, rate);
        if (early) {
            until = 0;
            pause = std::max(30000.0, pause / 2);
        }
        if (early) last[0] = last[1] = 0;
        if (waited || early) cur = prev = Rate{};   // asked for: Fill keeps this one, not the last quarter second
        base = rate;
        again = carried = false;
        return waited;
    }
    // Every real frame that is generated from: the Off frames before are used up. fill: they are the baseline.
    // True: the baseline is now what was just drawn (Fill).
    bool generating(double dt_ms, bool fill) {
        const bool drawn = fill && prev.n;
        if (drawn) { base = (prev.n + cur.n) * 1000.0 / (prev.ms + cur.ms); carried = false; }
        settle = std::max(settle - std::clamp(dt_ms, 0.0, 250.0), kSettle);
        cur = prev = meas = Rate{};
        last[0] = last[1] = 0;
        return drawn;
    }
    // A generating frame that counts, dt_ms after the one before, and the generated frames of it that reached the screen
    // (less than 0: real frames were lost). True: it steps back now.
    bool add(double now_ms, double dt_ms, int shown_n, double limit, double* pause_ms = nullptr) {
        if (dt_ms >= kLong) {
            if (dt_ms <= 1000) { long_ms += dt_ms; long_n++; }
            return false;
        }
        ms += std::max(dt_ms, 0.0);
        frames++;
        shown += shown_n;
        if (ms < 3000) return false;
        caught = 0;
        const double out = (frames + shown) * 1000.0 / ms;
        const bool often = long_n * 5 > frames + long_n;
        const double real = (frames + (often ? long_n : 0)) * 1000.0 / (ms + (often ? long_ms : 0));
        const bool behind = out < 0.95 * limit || slower(real, kGameFps);
        const double ref = std::max(base, plain);   // the better of the two ways that were on screen
        const bool worse = out < std::min(1.15 * ref, 0.95 * limit) || (ref > 0 && slower(real, ref));
        if (behind) unchecked += ms;
        if (worse && !carried) {
            saw_shown = out;
            saw_real = real;
            saw_base = base;
            saw_plain = plain;   // a scene that got heavier may stop the comparisons: an old rate must not keep the generator off
            plain = 0;
            if (pause_ms) *pause_ms = pause;
            until = now_ms + pause;
            pause = std::min(2 * pause, 300000.0);
            held = unchecked = 0;
        } else {
            if ((held += ms) >= 15000) { pause = 30000; held = 0; }
            // no base yet: once the fight's first 5 s are over (the settle time is down to its floor)
            if (worse || unchecked >= kAgain || (base <= 0 && behind && settle <= kSettle)) { again = true; asked = 0; unchecked = 0; }
        }
        restart_window();
        return worse && !carried;
    }
};

// Dynamic Resolution's goal. 2x / 3x / 4x: the real frames' share for as long as a fight lasts (a burst, cut-in or pause
// included: the cap stays through them), the full target outside one (nothing is capped there) and with no generator to run.
// n: the picked FgMode (Off 0, Fill 1, 2x 2 ..); chosen: the player's frame rate, <= 0 = none.
inline int fg_dynres_goal(int n, bool can_generate, bool in_fight, int target, int chosen) {
    return n >= 2 && can_generate && in_fight ? fg_real_cap(n, chosen > 0 ? std::min(target, chosen) : target) : target;
}

// Replay's own gate (psp_replay_gate.h, tk_gate) stands still while the generator can take over, and starts afresh after it, as
// it was configured. True: it stands still.
template <class Gate> bool fg_gate_stands_still(Gate& gate, const Gate& fresh, bool can_generate) {
    if (can_generate) gate = fresh;
    return can_generate;
}

// Plain drawing's rate on its way from the replay gate (another thread) to the back-off. A new question drops it.
struct FgPlain {
    std::atomic<double> next{0};
    void offer(double fps, bool one_view) { if (fps > 0 && one_view) next = fps; }
    void reset() { next = 0; }
    void give(FgBackoff& b) { if (const double p = next.exchange(0); p > 0) b.plain = p; }
};

// Frame replay or the generator: when they change places (psp_fg.cpp). Replay leads; the generator takes over when replay
// misses the target. Back to replay only if the GPU was the limit then (replay kept it over kRoom busy) and a drawn frame's GPU
// time says replay would now reach the target with room, for kHold ms. A processor too slow for replay shows as an idle GPU:
// then the generator stays until a new fight or mode pick, but for one more try with replay after kRetry (a short stretch of
// hitches looks the same); and so it does, without that try, when replay failed again soon after a return (the processor limits). Times in ms; gpu_ms: the GPU time used so far (0: none).
struct FgGate {
    static constexpr double kRoom = 0.8, kHold = 3000, kSoon = 10000, kRetry = 30000, kWindow = 500, kLook = 1000;
    bool open = false;               // the generator
    bool stay = false;               // no way back for this question
    double back_at = 0;              // when it last went back for the GPU's sake (0: not in this question)
    double at = 0, gpu = 0, load = -1, good = 0, target = 0;
    int frames = 0;
    double retry_at = 0;             // staying: when replay is tried once more (0: not)
    bool retried = false;
    FgJudged judged;                 // what the generator last ran a fight with
    double settled = 0;              // a new fight that started with the generator: no judging before this
    void question() { stay = retried = false; pause(); good = 0; load = -1; back_at = retry_at = settled = 0; }
    // A new fight. True: the generator was running and the question is the same, so the fight starts with it. The way back
    // stays as it was; kFight keeps the load's hitches out of it (and out of the back-off: settling()).
    bool next_fight(double now, const FgJudged& is) {
        if (!open || judged != is || (stay && load < 0)) return false;   // no GPU times: replay gets every fight's start
        settled = now + FgBackoff::kFight;
        good = at = back_at = 0;
        retried = false;
        retry_at = settled + kRetry;   // also without stay: a fight that costs 80 to 100 % has no other way back
        return true;
    }
    bool settling(double now) const { return now < settled; }   // a new fight or mode pick
    void pause() { at = 0; }
    // replay is showing: the GPU's busy share over the last window
    void replaying(double now, double gpu_ms) {
        if (at > 0 && now - at >= kWindow) {
            if (now - at < 2 * kWindow) load = gpu_ms > gpu ? (gpu_ms - gpu) / (now - at) : -1;
            at = 0;
        }
        if (at <= 0) { at = now; gpu = gpu_ms; }
    }
    // the generator takes over; slow: because replay showed too little (false: replay is off for this scene)
    void take_over(double now, double gpu_ms, bool slow) {
        if (load < 0 && at > 0 && now - at >= kWindow / 2 && gpu_ms > gpu) load = (gpu_ms - gpu) / (now - at);
        open = true;
        const bool again = back_at > 0 && now - back_at < kSoon;
        stay = slow && (!(load > kRoom) || again);
        retry_at = stay && !again && !retried && load >= 0 ? now + kRetry : 0;
        at = good = 0;
    }
    void close(double now, bool for_gpu) {
        open = false;
        if (for_gpu) back_at = now;
        at = good = 0;
        load = -1;
    }
    // the generator is running, a drawn real frame. True: back to replay (*cost: the GPU time a frame, 0: the one more try).
    bool drawn(double now, double gpu_ms, double want, double* cost) {
        if (want != target) { target = want; good = 0; at = 0; }
        if (settling(now)) { at = 0; return false; }
        if (retry_at > 0 && now >= retry_at) {
            retried = true;
            retry_at = *cost = 0;
            return true;
        }
        if (stay) return false;
        if (at <= 0 || now - at >= 2 * kLook) { at = now; gpu = gpu_ms; frames = 0; return false; }
        frames++;
        if (now - at < kLook) return false;
        *cost = (gpu_ms - gpu) / frames;
        good = *cost > 0 && *cost * want <= kRoom * 1000 ? good + (now - at) : 0;
        at = 0;
        return good >= kHold;
    }
};

// The smoothed real frame time, from the time since the frame before. A long frame leaves only its own interval out;
// true: a gap over 1 s, a real break, after which what was measured (FgNeed, the judged 3 s) starts anew.
inline bool fg_frame_time(double dt_ms, double* real_ms) {
    if (dt_ms > 0 && dt_ms < FgBackoff::kLong) *real_ms = *real_ms > 0 ? *real_ms + (dt_ms - *real_ms) * 0.1 : dt_ms;
    else if (!(dt_ms > 0 && dt_ms <= 1000)) {
        *real_ms = 0;
        return true;
    }
    return false;
}

// What one real frame may wait for the host, in all. Only time spent waiting on it is charged, never our own work.
struct FgHostBudget {
    double used = 0;
    void charge(double ms) { used += ms; }
    int left() const { return int(std::max(0.0, 100.0 - used)); }
};

// What to send the host for a real frame that wants generated ones. Nothing while a reply is late or the host still owes a
// value: it may still read the source the next batch would overwrite. A history-only batch signals nothing, so a second one
// never follows without a generating batch between: after a late history reply that one goes alone and is not shown (the
// host's history is old by then).
//   fed: the host's last source is the previous real frame; history: the last batch sent was history only.
enum class FgSend { Nothing, Both /* history, then frames */, Frames, Unshown };
inline FgSend fg_send(bool pending, bool owed_reached, bool fed, bool history, bool have_prev) {
    if (pending || !owed_reached) return FgSend::Nothing;
    if (fed) return FgSend::Frames;
    if (history) return FgSend::Unshown;
    return have_prev ? FgSend::Both : FgSend::Nothing;
}
// The host's first batch after a break runs cold: true = its time is learnt anew. Not after a frame skipped because the host
// was busy (`behind`): with every other batch skipped, its time would never be learnt. Nor after a few frames that wanted
// nothing (Fill with little missing): a break is over 1 s since the last batch. Call once per frame, with what was sent.
inline bool fg_cold_batch(FgSend plan, int gens, bool& behind, double since_sent_ms) {
    const bool cold = plan == FgSend::Both && !behind && since_sent_ms > 1000;
    behind = gens > 0 && plan == FgSend::Nothing;
    return cold;
}

// An output not reached in time is late, not lost (that frame stays real and fg_send sends nothing until the value comes):
// the host is lost only when the value has not come 2 s after its batch was sent.
inline bool fg_owed_lost(bool reached, double since_sent_ms) { return !reached && since_sent_ms > 2000; }

// Host losses: the third within 60 s turns frame generation off for the session.
struct FgLosses {
    double at[2] = {-1e18, -1e18};
    bool add(double now_ms) {
        const bool off = now_ms - at[1] < 60000;
        at[1] = at[0];
        at[0] = now_ms;
        return off;
    }
};

// The host's count of the timeline (psp_fg_protocol.h): the game signals v after writing a source (A, B, A, ...), the host
// signals the values after it, one per output; the next source is the value after those.
struct FgTimeline {
    uint64_t v = 0, owed = 0;   // owed: the last value the host still has to signal (or has): nothing higher before it is reached
    unsigned batches = 0;
    struct Batch { int src; uint64_t release, first_out; };
    Batch next(int n) {
        const Batch b{int(batches++ & 1u), v + 1, v + 2};
        v += 1 + uint64_t(n);
        if (n) owed = v;
        return b;
    }
};

// Settings > Frame Gen Mode. A context is opened with protocol 3's flow (the size of the motion analysis, of the picture's) and
// period (MAKO's own mode: it searches for motion in one real-frame pair of this many; the V1.24 helper has a narrower search
// from 3). Balanced is the default and what every version before the setting sent. The values are measured: docs/frame-rate.md.
enum class FgQuality { Quality, Balanced, Performance };
inline constexpr const char* kFgQualityKeys[] = {"quality", "balanced", "performance"};   // as saved, in FgQuality order
inline FgQuality fg_quality_from(const char* key) {   // an unknown or missing one is Balanced
    for (int i = 0; key && i < 3; i++) if (!std::strcmp(key, kFgQualityKeys[i])) return FgQuality(i);
    return FgQuality::Balanced;
}
struct FgTune {
    float flow = 0.8f;
    uint32_t period = 2;
    bool operator==(const FgTune& o) const { return flow == o.flow && period == o.period; }
    bool operator!=(const FgTune& o) const { return !(*this == o); }
};
inline FgTune fg_tune(bool lsfg, FgQuality q, int height) {
    // LSFG has no modes of its own. Below ~270 analysis lines its picture falls apart (and under about 128 it refuses to open),
    // so Performance gives a small picture a larger share
    if (lsfg) return {q == FgQuality::Quality ? 0.8f : q == FgQuality::Balanced ? 0.5f : std::clamp(270.0f / float(std::max(1, height)), 0.25f, 0.5f), 2};
    if (q == FgQuality::Quality) return {0.8f, 1};
    if (q == FgQuality::Performance) return {0.6f, 3};
    return {};
}
// A mode's values that did not work at one picture size: Balanced's are used there. Judged and recorded by the values that were
// tried, not by the mode asked for now (it can change while a context opens). clear(): another mode or engine.
struct FgFallback {
    FgTune bad;
    int w = 0, h = 0;
    FgTune pick(bool lsfg, FgQuality q, int at_w, int at_h) const {
        const FgTune t = fg_tune(lsfg, q, at_h);
        return at_w == w && at_h == h && t == bad ? fg_tune(lsfg, FgQuality::Balanced, at_h) : t;
    }
    // A context with `tried` was refused, or its host died before a generated frame. True: go on with Balanced (false: it was that)
    bool failed(bool lsfg, FgTune tried, int at_w, int at_h) {
        if (tried == fg_tune(lsfg, FgQuality::Balanced, at_h)) return false;
        bad = tried; w = at_w; h = at_h;
        return true;
    }
    void clear() { w = h = 0; }
};

// Why a host did not come up, and what the player reads: one sentence for what happened, one for what to do (two lines of the
// toast). The part before ':' is the settings' Result row. No path and no code; `file` is a file name.
enum class FgFail { Damaged, Missing, TooOld, NoStart, WrongVersion, Refused, Stopped, Removed, Queue, BadDll };   // Removed: a downloaded program is gone. Queue: the present queue failed. BadDll: LSFG cannot read the player's Lossless.dll
// The Linux MAKO FG host needs glibc 2.35 ("2.31" -> true). nullptr: not glibc, or the program has no such need.
inline bool fg_glibc_old(const char* v) {
    int major = 0, minor = 0;
    return v && std::sscanf(v, "%d.%d", &major, &minor) == 2 && (major < 2 || (major == 2 && minor < 35));
}
// err: FgHost::start's. downloaded: the program is one of the downloaded files (Linux MAKO FG), not one we ship.
inline FgFail fg_start_fail(bool files_ok, bool program_there, bool downloaded, const std::string& err, const char* glibc) {
    auto has = [&](const char* what) { return err.find(what) != std::string::npos; };
    if (!program_there && downloaded) return FgFail::Removed;   // (before files_ok, which a missing download fails too)
    if (!files_ok) return FgFail::Damaged;
    if (!program_there) return FgFail::Missing;
    if (has("protocol")) return FgFail::WrongVersion;
    // (first: the program's path is in this one, and a folder may be named after anything)
    if (has("cannot start")) return fg_glibc_old(glibc) ? FgFail::TooOld : FgFail::NoStart;
    // only what names the card is its fault; a socket error or a reply we do not know is not
    if (has("GPU") || has("Vulkan") || has("VkResult")) return FgFail::Refused;
    return has("does not answer") && fg_glibc_old(glibc) ? FgFail::TooOld : FgFail::NoStart;
}
// A start failed (`fail`: why; `fails`: how many in a row, counted here). True: give up, with `fail` as what to say.
inline bool fg_start_gives_up(FgFail& fail, int& fails, bool worked) {
    if (fail == FgFail::Damaged || fail == FgFail::Removed) return true;   // no use trying again
    if (++fails < 3) return false;
    if (worked) fail = FgFail::Stopped;   // it had run: not "could not start"
    return true;
}
inline std::string fg_fail_text(const std::string& engine, FgFail f, const std::string& file) {
    const std::string head = engine + " could not start: ", again = ", then pick it again in Settings.";
    switch (f) {
    case FgFail::Damaged: return head + "its files are damaged, so it is off.\nPick a Frame Generation mode again in Settings to download them.";
    case FgFail::Missing: return head + file + " is missing, so it is off.\nInstall the game again" + again;
    case FgFail::TooOld: return head + "this system is too old (it needs glibc 2.35), so it is off.\nUpdate the system" + again;
    case FgFail::NoStart: return head + file + " did not run, so it is off.\nRestart the game and check that no security program blocks it.";
    case FgFail::WrongVersion: return head + file + " is from another version, so it is off.\nInstall the game again" + again;
    case FgFail::Refused: return head + "it cannot use this graphics card, so it is off.\nUpdate the graphics driver" + again;
    case FgFail::Removed: return head + file + " is missing, so it is off.\nPick a mode in Settings to download it. Security software may remove it.";
    case FgFail::Queue: return engine + " stopped: the game could not queue its frames, so it is off.\nPick it again in Settings to try again.";
    case FgFail::BadDll: return head + "it cannot read Lossless.dll, so it is off.\nCheck Lossless Scaling in Steam" + again;
    case FgFail::Stopped: break;
    }
    return engine + " stopped: it failed three times, so it is off.\nPick it again in Settings to try again.";
}
inline std::string fg_refused_text(int w, int h) {
    return "Size " + std::to_string(w) + "x" + std::to_string(h) + " not supported: frame generation cannot run at it.\n"
           "Use a smaller window or a lower Render Scale.";
}

// A generated frame that is already past due when its turn comes (after a hitch) is not shown.
inline bool fg_past_due(double due_ms, double now_ms) { return now_ms - due_ms > 2.0; }

// The game's own GPU work for the last batch sent: the value it signals and when the real frame was handed over. Kept apart
// from FgPending: a batch given up before that work is done is exactly the load the lead has to learn (FgHostTime::backlog).
struct FgWork {
    uint64_t release = 0;   // 0: nothing to look for
    double arrived = 0;
    template <class Reached, class Seen> void look(double now_ms, Reached reached, Seen seen) {
        if (!release || !reached(release)) return;
        release = 0;
        seen(now_ms - arrived);
    }
};

// The generated frames of the last batch that are not queued yet. Nothing waits for them: fg_collect takes what the host has
// finished, at whatever points the render thread has. One batch is enough: the host shares one timeline, so the game cannot
// send the next one (fg_send) before every value of this one is there, and then this one is taken first.
struct FgPending {
    static constexpr int kMax = 3;
    FgTimeline::Batch b{};
    double due[kMax] = {}, arrived = 0;   // arrived: when the real frame came
    // How late each may still be shown: half way to the next picture. The host shares the GPU with the game's next frame
    // and is often a few ms late there; a picture shown a little late is better than none.
    double slack[kMax] = {};
    int gens = 0, next = 0;               // outputs [next, gens) are still to take
    bool unready = false;                 // the next one was looked at before the host had finished it
    bool empty() const { return next >= gens; }
};

// Takes every output that is finished or past due, in order, and stops at the first the host still works on that has time.
// reached(value): a look at the timeline that does not wait. show(k): queue output k (false: it could not be).
// Returns how many were given up.
template <class Reached, class Show> int fg_collect(FgPending& p, FgHostTime& host, double now_ms, Reached reached, Show show) {
    int dropped = 0;
    while (!p.empty()) {
        const int k = p.next;
        const bool there = reached(p.b.first_out + k), past = fg_past_due(p.due[k] + p.slack[k], now_ms);
        if (!there && !past) { p.unready = true; break; }
        if (k == 0) {   // the schedule keeps the first one's due time this far behind the real frame (FgPace::push)
            // Late only if a look before found it unfinished: a first look after its due time tells nothing about when
            // the host finished it, so that counts as "by its due time at the latest".
            const bool late = there && p.unready && fg_past_due(p.due[k], now_ms);
            const double look = std::min(now_ms, there && !p.unready ? p.due[k] : now_ms) - p.arrived;
            // Given up unfinished: the host takes at least as long as it is now, later than the due time.
            host.first(there && !p.unready, there && p.unready, late, look, now_ms - p.arrived, (there ? p.due[k] : now_ms) - p.arrived);
        }
        if (past || !show(k)) dropped++;
        p.next++;
        p.unready = false;
    }
    return dropped;
}
