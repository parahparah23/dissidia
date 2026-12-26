// How much sound one source keeps queued with PSPRECOMP_AUDIO_ADAPT=1: as little as this machine needs, so that a hit is
// heard sooner. It starts at the fixed depth. While the source plays and the queue never came near its end it goes down in
// small steps; one underrun takes it up at once, and the depth where that happened is not tried again.
#pragma once
#include <algorithm>

class AudioDepth {
public:
    static constexpr int kStart = 64, kLeast = 28, kStep = 4, kUp = 16;   // ms
    static constexpr double kSpare = 12.0;     // ms that were left in the queue after every device callback: else no step down
    static constexpr double kNew = 10000.0;    // ms of playing before a step to a depth that was not held before
    static constexpr double kKnown = 1000.0;   // the same back to one that was (after a load)

    int ms() const { return ms_; }

    /// After a device callback that took `took` ms of the source and left `left` ms. `playing`: its producer is alive (a
    /// pause proves nothing). True when an underrun raised the depth.
    bool callback(double took, double left, bool playing, bool underrun) {
        if (underrun) {
            restart();
            if (ms_ >= kStart) return false;   // (a stall the fixed depth does not bridge either)
            least_ = std::min(kStart, ms_ + 2 * kStep); held_ = std::max(held_, least_); ms_ = std::min(kStart, ms_ + kUp);
            return true;
        }
        if (!playing) { restart(); return false; }
        played_ += took; low_ = std::min(low_, left);
        if (played_ < (ms_ - kStep >= held_ ? kKnown : kNew)) return false;
        if (played_ >= kNew) held_ = std::min(held_, ms_);
        if (low_ >= kSpare && ms_ - kStep >= least_) ms_ -= kStep;
        restart();
        return false;
    }
    /// A load, or a linked session: the fixed depth again.
    void hold() { ms_ = kStart; restart(); }

private:
    void restart() { played_ = 0.0; low_ = 1e9; }
    int ms_ = kStart, least_ = kLeast, held_ = kStart;   // now; the lowest one allowed; the lowest one that lasted a whole window
    double played_ = 0.0, low_ = 1e9;                    // this window: played so far, the least that was left
};
