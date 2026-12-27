#pragma once
#include <algorithm>
#include <cstdint>

/// Is frame replay worth it here? Recording a list costs more than drawing it, with big character models several times as much, so a slow processor may
/// show more pictures without. While the replay misses its goal, both ways are measured in turn. The replay has to be clearly better (one look is off by
/// 10 % and more, and the replay steps the game at 30 and shows it 40-80 ms later). The hold before the next comparison is 30 s, short for a first off, then doubles.
/// The first seconds of a fight say little (pictures and pipelines are still being made for the replay, the camera shows an empty stage to the drawing): two looks
/// in a row have to miss the goal, and a drawing that then falls under `stale` of the rate it won with is compared again before its hold is over, once per hold.
struct ReplayGate {
    enum class Say { None, On, Off };
    static constexpr double kSettle = 700, kLook = 1500, kHold0 = 30000, kHoldFirst = 5000, kHoldMax = 480000;   // ms
    double margin = 0.87, enough = 0.9, stale = 0.8;   // the replay is kept while drawing shows less than margin x its rate; from enough x the goal on they are not compared
    bool use = true, trial = false;
    double t0 = -1, next = 0, last = -1, hold = kHoldFirst, with = 0, without = 0;
    uint32_t n0 = 0; bool counting = false, early = true;   // early: this hold may still be cut short
    int low = 0; double low_rate = 0; int slow = 0;   // looks in a row: the replay under its goal, the drawing under the rate it won with
    int looks = 2;
    Say said = Say::None;

    void restart(double now) { t0 = now; counting = false; }
    /// now: ms. fight: gameplay is on the screen. replaying: its pictures come from the replay. pictures: how many were shown so far. True: replay may run.
    bool step(double now, bool fight, bool replaying, uint32_t pictures, double goal) {
        said = Say::None;
        const bool gap = last >= 0 && now - last > 500; last = now;
        if (!use && now >= next) { use = true; early = true; low = slow = 0; restart(now); }
        if (!fight || gap || t0 < 0 || (use && !trial && !replaying)) { trial = false; if (!fight) low = slow = 0; restart(now); return use; }   // nothing to compare: this look starts over (a hitch does not forget the last one)
        if (trial && replaying) { restart(now); return false; }   // (the last recordings are still being shown)
        if (!counting) { if (now - t0 >= kSettle) { counting = true; t0 = now; n0 = pictures; } return use && !trial; }
        if (now - t0 < kLook) return use && !trial;
        const double rate = 1000.0 * double(pictures - n0) / (now - t0);
        restart(now);
        if (!trial) {
            if (!use) {
                slow = early && rate < without * stale ? slow + 1 : 0;
                if (slow >= looks) { use = true; early = false; next = now; low = slow = 0; }
                return use;
            }
            if (rate >= goal * enough) early = true;   // the replay is worth it again: the next off may be cut short too
            if (now < next || rate >= goal * enough) { low = 0; return use; }
            low_rate = low ? std::max(low_rate, rate) : rate;
            if (++low < looks) return use;
            with = low_rate; trial = true; low = 0;
            return false;
        }
        trial = false; without = rate;
        use = without < with * margin;
        if (use) hold = std::max(hold, kHold0);   // (only an off is looked at again soon)
        next = now + hold; said = use ? Say::On : Say::Off;
        const double h = hold; hold = std::clamp(hold * 2, kHold0, kHoldMax); held = h;
        return use;
    }
    double held = 0;   // the hold just decided on
};
