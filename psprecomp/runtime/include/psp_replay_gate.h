#pragma once
#include <algorithm>
#include <cstdint>

/// Is frame replay worth it here? Recording a list costs more than drawing it, with big character models several times as much, so a slow processor may
/// show more pictures without. While the replay misses its goal, both ways are measured in turn. The replay has to be clearly better (one look is off by
/// 10 % and more, and the replay steps the game at 30 and shows it 40-80 ms later). The hold before the next comparison doubles each time.
struct ReplayGate {
    enum class Say { None, On, Off };
    static constexpr double kSettle = 700, kLook = 1500, kHold0 = 30000, kHoldMax = 480000;   // ms
    double margin = 0.87, enough = 0.9;   // the replay is kept while drawing shows less than margin x its rate; from enough x the goal on they are not compared
    bool use = true, trial = false;
    double t0 = -1, next = 0, last = -1, hold = kHold0, with = 0, without = 0;
    uint32_t n0 = 0; bool counting = false;
    Say said = Say::None;

    void restart(double now) { t0 = now; counting = false; }
    /// now: ms. fight: gameplay is on the screen. replaying: its pictures come from the replay. pictures: how many were shown so far. True: replay may run.
    bool step(double now, bool fight, bool replaying, uint32_t pictures, double goal) {
        said = Say::None;
        const bool gap = last >= 0 && now - last > 500; last = now;
        if (!use && now >= next) { use = true; restart(now); }
        if (!fight || gap || t0 < 0 || (use && !trial && !replaying)) { if (trial) trial = false; restart(now); return use; }   // nothing to compare: start over
        if (trial && replaying) { restart(now); return false; }   // (the last recordings are still being shown)
        if (!counting) { if (now - t0 >= kSettle) { counting = true; t0 = now; n0 = pictures; } return use && !trial; }
        if (now - t0 < kLook) return use && !trial;
        const double rate = 1000.0 * double(pictures - n0) / (now - t0);
        restart(now);
        if (!trial) {
            if (!use || now < next || rate >= goal * enough) return use;
            with = rate; trial = true;
            return false;
        }
        trial = false; without = rate;
        use = without < with * margin;
        next = now + hold; said = use ? Say::On : Say::Off;
        const double h = hold; hold = std::min(hold * 2, kHoldMax); held = h;
        return use;
    }
    double held = 0;   // the hold just decided on
};
