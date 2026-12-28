// psp_fg_pace.h: which frames frame generation shows, and when. Pure arithmetic (no platform, no GL); times in ms.
// While FgNeed is off the caller does not use FgPace at all: real frames go out at once, without added delay.
#pragma once
#include <algorithm>

struct FgShow { enum Kind { Gen, Cur } kind; float t; double due_ms; };   // t: between the previous real frame (0) and this one (1)

class FgPace {
public:
    void reset();
    // A frame of the last push() was queued later than it said (due_ms): nothing after it may be due before it.
    void hold(double due_ms) { if (due_ms > clock_) clock_ = due_ms; }
    // A new real frame; writes the frames to show into out, ending with Cur, and returns how many.
    // fixed_n = 0: fill up to one per period_ms; 2..4: fixed multiple.
    // lead_ms: how long after the real frame the first generated one can be due at the earliest (the host's time). Where
    // the schedule gives less, it is shifted later, slowly and steadily; the shift outlives reset().
    // floor_ms > 0: where the schedule gives more than that, it is brought forward (below one real interval of delay),
    // slowly too, until the first generated frame is due floor_ms (at least lead_ms) after its real one; a frame that
    // would be due sooner moves the schedule back at once.
    // extra_ms: how much longer the lead may be than the host's limit, the game's own backlog (FgHostTime::extra).
    // Clearly behind that (behind()), the shift grows 1 ms a real frame instead of 0.1.
    int push(double t_ms, double period_ms, int fixed_n, FgShow* out, int max, double lead_ms = 0, double floor_ms = 0, double extra_ms = 0);
    // The last generated frame's lead was clearly short of the host's time: the schedule is catching up.
    bool behind() const { return behind_; }

private:
    int n_ = -1;           // intervals since the last reset; -1: no frame yet
    double prev_ = 0;      // the last real frame
    double smooth_ = 0;    // smoothed real interval
    double period_ = 0;    // fill: the period the anchor counts in
    double anchor_ = 0;    // fill: frames shown since this time follow the clock
    double shown_ = 0;
    double clock_ = 0;     // fill: due time of the last show
    bool clocked_ = false;
    double shift_ = 0;     // added to the schedule, for the first generated slot's lead; < 0: brought forward
    double extra_ = 0;     // the last push's extra_ms
    bool short_ = false;   // Fill: more frames are missing than may be generated
    double low_[2] = {1e9, 1e9};   // the smallest lead of this and the last window
    double window_ = 0;    // when this window began
    bool behind_ = false;
    void steer(double t_ms, double lead, double want, double floor);
};

// How long the host takes from a real frame's arrival to its first generated frame: a running 95th percentile.
// The times are when the render thread saw the frame done (no timeline or helper says when the host finished).
class FgHostTime {
public:
    // What one real frame showed: it was finished ms after the arrival (Took), by then at the latest (Within: it was
    // already there when looked at), or not yet (Over).
    enum Seen { Took, Within, Over };
    void add(double ms, Seen seen);
    // The first generated frame of a real frame, times in ms after its arrival: looked at at look_ms (there: finished by
    // then; past: already past its due time), the wait, if any, over at done_ms (done: finished), due at due_ms.
    void first(bool there, bool done, bool past, double look_ms, double done_ms, double due_ms) {
        if (cold_) { cold_ = false; return; }   // the first batch after a start or restart() runs a cold host
        ready(there || past ? look_ms : done ? done_ms : due_ms + 1);
        if (past) add(look_ms, Over);   // ready or not, it was too late: the lead has to grow
        else if (there) add(look_ms, Within);
        else if (done) add(done_ms, Took);
        else add(due_ms, Over);
    }
    void restart() { cold_ = true; }   // the next first() is a cold batch and counts for nothing
    // ms from a real frame's arrival until the GPU had done the game's own work for it. It is not on screen before that
    // with generation off either, so the lead may be that much longer. Smoothed, and at most 40.
    void backlog(double ms) { extra_ = std::clamp(extra_ + 0.05 * (ms - extra_), 0.0, 40.0); }
    void backlog_reset() { extra_ = 0; }   // another shot, another mode
    double extra() const { return extra_; }
    double lead() const;   // with 1 ms of margin, for FgPace::push
    // The longest it took in the last 256 real frames, leaving out up to 3 outliers (a single slow frame costs itself,
    // not seconds of delay), with the same margin: what the schedule may be brought forward to. 0: nothing measured yet.
    double floor() const;

private:
    void ready(double ms);   // when the first generated frame could be queued, ms after its real frame
    double est_ = 0, extra_ = 0;
    double last_[256] = {};
    unsigned count_ = 0;
    bool cold_ = true;
};

class FgNeed {   // fill mode: is generation needed?
public:
    void reset();
    bool update(double real_fps, double target_fps, double now_ms);

private:
    bool on_ = false;
    double since_ = -1;   // off: since when the rate is low; on: the start of the 3 s window; -1: neither
    double sum_ = 0;      // on: the rates of the window
    int count_ = 0;
};
