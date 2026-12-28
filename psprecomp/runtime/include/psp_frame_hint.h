// Keeping the processor's clock up in a fight: what Android's performance hint is told about a frame (psp_android_frame_hint), and the render thread staying awake elsewhere.
#pragma once
#include <atomic>
#include <cstdint>
// interval: since the frame before; busy: the presenting thread's CPU time in it; target: the frame time in use (ns). 0 = nothing.
inline int64_t psp_frame_hint_ns(int64_t interval, int64_t busy, int64_t target) {
    if (interval < 3 * target / 2) return interval;
    // Twice the target or slower is a menu, a load, or a fight that missed the display's tick. The fight must be told: at half the rate the thread
    // sleeps half the time, so the clock stays down and the rate with it.
    return interval < 4 * target && busy > target * 6 / 10 ? interval : 0;
}
// A fight stuck at half the rate: the thread sleeps half the time, so the clock stays low, so the work misses the display's tick again (a phone kept
// 30 frames per second for good that way, whatever the hint said). Some frames of work without a pause bring the clock up.
struct PspFrameKick {
    int slow = 0, rounds = 0, good = 0, rest = 0;
    int64_t next(int64_t interval, int64_t busy, int64_t target) {   // like psp_frame_hint_ns; how long to stay busy now (ns)
        if (rest > 0) { rest--; return 0; }
        if (interval < 3 * target / 2 || interval > 5 * target / 2 || busy <= target * 6 / 10) { slow = 0; if (++good > 60) rounds = 0; return 0; }
        good = 0;
        if (++slow < 4) return 0;
        if (slow == 12) { slow = 0; if (++rounds == 4) { rounds = 0; rest = 300; } return 0; }   // let go: no frame is in time while it is kicked. No use four times: later again
        const int64_t idle = 2 * target - busy - 1500000; return idle > 0 ? idle : 0;
    }
};
// Frames later than the player's cap although the presenting thread works for a good part of each: it then stays awake while it waits for work
// (render_queue_wait_for_work). The clock follows how busy a thread is, so one that sleeps a quarter of each frame keeps a low clock, and
// every saving in its work lowers the clock instead of the frame time. On time, or waiting for the GPU: it sleeps.
// fast_core: it also belongs on the fastest core, which Android leaves idle for a thread that is only three quarters busy (RP6: a fight's lists
// take 6.8 ms there, 8.8 on the others). Kept until its work would fit on a slower one: letting go as soon as frames are on time would go back
// and forth.
struct PspFrameBehind {
    double interval_avg = 0, busy_avg = 0;
    bool on = false, fast_core = false;
    bool next(int64_t interval, int64_t busy, int64_t target) {   // busy: without the time it stayed awake for nothing
        if (interval >= 4 * target) { *this = PspFrameBehind{}; return false; }   // a menu or a load
        interval_avg += (double(interval) - interval_avg) / 16; busy_avg += (double(busy) - busy_avg) / 16;
        on = interval_avg > 1.04 * double(target) && busy_avg > 0.4 * interval_avg;
        if (on) fast_core = true; else if (busy_avg < 0.4 * double(target)) fast_core = false;
        return on;
    }
};
// The game's own thread on the fastest core (Android), the render thread on the next fastest meanwhile: online rollback simulates several frames again in
// one, all on this thread, and a phone spread that over slow cores at a low clock (Pixel 10 Pro Fold: 9 ms for each of those frames, 5.5 there), so the fight
// ran in slow motion. From one frame whose work took most of its time (a repeat too: the peaks count, not the average) until ten seconds without another.
struct PspGameBehind {
    int hold = 0;
    bool next(int64_t busy, int64_t frame, bool allowed) {   // busy: this thread's CPU time in the game frame; frame: the time a game frame has (ns)
        if (!allowed || busy > 8 * frame) { hold = 0; return false; }   // a load
        if (busy > frame * 7 / 10) hold = 300; else if (hold > 0) hold--;
        return hold > 0;
    }
};
// Steam Deck and the like (chips that share power and memory with the graphics): the render thread sleeps for moments between two pieces of work, the
// processor takes that for little to do and stays at a low clock for the whole fight. In a fight that misses its frame rate for two seconds the thread waits awake, until the fight is over.
// Not while the frame replay (psp_replay.h) shows the pictures: the thread then has a third of the work or less, and waiting awake took 3 W of the Deck's 8 for nothing.
struct PspStayAwake {
    int64_t from = 0; int n = 0, slow = 0; bool on = false;
    bool frame(int64_t now, bool fight, int64_t target, bool replay = false) {   // once per picture (ns)
        if (!fight || replay || target <= 0) { from = 0; slow = 0; return on = false; }
        if (!from) { from = now; n = 0; return on; }
        n++;
        if (now - from < 1000000000) return on;
        slow = n * target < (now - from) * 95 / 100 ? slow + 1 : 0;
        from = now; n = 0;
        return on = on || slow >= 2;
    }
};
inline std::atomic<bool> g_psp_battery_saver{false};
