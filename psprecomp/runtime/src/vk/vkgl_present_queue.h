// The queue between the render thread and the presenter thread (vkgl_present.cpp): kSlots images, shown in the order
// they were queued, each at its due time. No Vulkan here, so it is tested without a GPU (tests/test_present_queue.cpp).
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

namespace vkgl {

/// The clock of all due times: std::chrono::steady_clock, in ms.
inline double present_now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

/// Due time of a frame nobody gave one (PSPRECOMP_PRESENT_TIMED): one period after the last, so render time jitter does
/// not move it; back onto the frame rate's grid (next boundary = grid_next) when that is past or over two periods ahead.
/// period 0 (no grid): due now.
inline double present_grid_due(double now, double last_due, double grid_next, double period) {
    if (period <= 0) return now;
    const double due = last_due + period;
    return due < now || due > now + 2 * period ? grid_next : due;
}

/// Holds a caller that runs free to one call per period: when this call may go on (not after now: at once). *next: kept
/// between calls. A late call is made up by at most a period, so jitter does not lower the rate.
inline double present_hold(double* next, double now, double period) {
    const double at = *next > now - period ? *next : now - period;
    *next = at + period;
    return at;
}

struct PresentItem {
    int slot = -1;
    double due_ms = 0, late_ms = 0;   // a generated one is skipped when more than late_ms (one period) past due, or when the next one is due
    uint64_t image = 0;               // VkImage in TRANSFER_SRC_OPTIMAL, GL orientation
    int w = 0, h = 0;
    int hdr_peak = 0, hdr_paper = 0;
    bool real = true;   // the game's own frame, not a generated one
};

class PresentQueue {
public:
    // 4x at 240 with jitter, or a rate that halves, has 12 frames waiting (psp_fg_pace.cpp; test_fg_pace), one on its way
    // out. An image is made only when its slot is first used (the lowest free one is taken) and goes when the slot has not been
    // taken for a while, so a shallow queue costs no more.
    static constexpr int kSlots = 14;
    double (*now_ms)() = present_now_ms;   // tests give their own: what next() holds frames against

    // ---- render thread
    /// A free slot, waiting at most timeout_ms for one; -1: none (or the presenter is gone).
    int acquire_slot(int timeout_ms, bool real = false) {
        std::unique_lock<std::mutex> lk(m_);
        int got = -1;
        cv_.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] {
            for (int i = 0; i < kSlots && got < 0; i++) if (!used_[i]) got = i;
            return got >= 0 || dead_ || quit_;
        });
        if (dead_ || quit_) got = -1;
        if (got >= 0) { used_[got] = true; taken_ms_[got] = present_now_ms(); }
        else { full_++; real_lost_ += real; }
        return got;
    }
    /// The slot is free and was not taken for idle_ms: its image can go (the queue has been shallower than it).
    bool idle(int slot, double idle_ms) {
        std::lock_guard<std::mutex> lk(m_);
        return !used_[slot] && present_now_ms() - taken_ms_[slot] > idle_ms;
    }
    void push(const PresentItem& it) {
        std::lock_guard<std::mutex> lk(m_);
        if (dead_ || quit_) return;
        auto at = q_.end();   // generated frames are queued as the host finishes them, maybe after a later real frame
        while (at != q_.begin() && std::prev(at)->due_ms > it.due_ms) --at;
        q_.insert(at, it);
        cv_.notify_all();
    }
    /// Forgets the queued generated frames. The game's own stay: every one of them is shown.
    void drop_generated() {
        std::lock_guard<std::mutex> lk(m_);
        forget_generated();
    }
    /// The same, then waits until the game's own are shown and the presenter is idle. A presenter that shows nothing for
    /// 500 ms loses them. gap_ms: also until the last of them has had that long on screen (the caller's next picture,
    /// shown directly, would replace it before it is seen).
    void drop(double gap_ms = 0) {
        std::unique_lock<std::mutex> lk(m_);
        forget_generated();
        cv_.wait_for(lk, std::chrono::milliseconds(500), [&] { return (q_.empty() && !busy_) || dead_ || quit_; });
        forget();
        cv_.wait(lk, [&] { return !busy_; });
        const double until = real_shown_ms_ + gap_ms;
        lk.unlock();
        if (const double left = until - present_now_ms(); left > 0) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(left));
    }
    /// Forgets everything queued, the game's own too (they are counted), and waits until the presenter is idle.
    void discard() {
        std::unique_lock<std::mutex> lk(m_);
        forget();
        cv_.wait(lk, [&] { return !busy_; });
    }
    /// Nothing queued and none on its way to the screen.
    bool drained() { std::lock_guard<std::mutex> lk(m_); return q_.empty() && !busy_; }
    /// Waits until the presenter has shown what is queued, at most timeout_ms. false: it has not (and nothing is lost yet).
    bool wait_drained(int timeout_ms) {
        std::unique_lock<std::mutex> lk(m_);
        return cv_.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return (q_.empty() && !busy_) || dead_ || quit_; });
    }
    void stop() {
        std::lock_guard<std::mutex> lk(m_);
        quit_ = true;
        forget();
    }

    // ---- presenter thread
    /// Blocks until the next frame is due; the thread is busy with it until done(). false: stop.
    bool next(PresentItem* out) {
        std::unique_lock<std::mutex> lk(m_);
        for (;;) {
            cv_.wait(lk, [&] { return quit_ || dead_ || !q_.empty(); });
            if (quit_ || dead_) return false;
            const PresentItem it = q_.front();
            const double now = now_ms();
            const bool late = now - it.due_ms > it.late_ms;
            // A generated frame too late, or with a newer one due, is skipped. A real one is always shown: with more pictures
            // than the display takes, the generated ones give way. One that leads up to a frame already shown (queued
            // after it) is late too: showing it would step back.
            const bool behind = it.due_ms < shown_due_;
            if (!it.real && (late || behind || (q_.size() > 1 && q_[1].due_ms <= now))) {
                q_.pop_front(); used_[it.slot] = false; (late || behind ? late_ : replaced_)++;
                cv_.notify_all();
                continue;
            }
            if (now < it.due_ms) {   // drop() / stop() wake it early
                cv_.wait_until(lk, std::chrono::steady_clock::time_point(std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double, std::milli>(it.due_ms))));
                continue;
            }
            q_.pop_front();
            busy_ = true; busy_gen_ = gen_; busy_real_ = it.real;
            shown_due_ = it.due_ms;
            *out = it;
            return true;
        }
    }
    /// drop() or stop() was called since next(): the frame in hand is not wanted any more.
    bool dropped() {
        std::lock_guard<std::mutex> lk(m_);
        return gen_ != busy_gen_;
    }
    void done(int slot, bool shown) {
        std::lock_guard<std::mutex> lk(m_);
        used_[slot] = false; busy_ = false;
        shown_ += shown;
        real_shown_ += busy_real_ && shown;
        if (busy_real_ && shown) real_shown_ms_ = present_now_ms();
        real_lost_ += busy_real_ && !shown;
        cv_.notify_all();
    }
    /// The presenter cannot go on (device lost): nothing waits for it any more.
    void fail() {
        std::lock_guard<std::mutex> lk(m_);
        dead_ = true; busy_ = false;
        forget();
    }
    bool dead() { std::lock_guard<std::mutex> lk(m_); return dead_; }
    /// real_lost: the game's own frames that never reached the screen (no slot, dropped).
    void counts(uint64_t* shown, uint64_t* late, uint64_t* replaced, uint64_t* full, uint64_t* real_lost = nullptr, uint64_t* real_shown = nullptr) {
        std::lock_guard<std::mutex> lk(m_);
        *shown = shown_; *late = late_; *replaced = replaced_; *full = full_;
        if (real_lost) *real_lost = real_lost_;
        if (real_shown) *real_shown = real_shown_;
    }

private:
    void forget_generated() {   // m_ held
        for (auto it = q_.begin(); it != q_.end();)
            if (it->real) ++it;
            else { used_[it->slot] = false; it = q_.erase(it); }
        if (busy_ && !busy_real_) gen_++;   // the one in hand is given up too
        cv_.notify_all();
    }
    void forget() {   // m_ held
        for (const auto& it : q_) { used_[it.slot] = false; real_lost_ += it.real; }
        q_.clear();
        gen_++;
        cv_.notify_all();
    }
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<PresentItem> q_;
    bool used_[kSlots] = {};
    double taken_ms_[kSlots] = {};
    bool busy_real_ = false;
    double shown_due_ = 0;   // of the frame last taken to be shown
    double real_shown_ms_ = -1e18;   // when one of the game's own was last presented
    uint64_t real_lost_ = 0, real_shown_ = 0;
    bool busy_ = false, quit_ = false, dead_ = false;
    uint64_t gen_ = 0, busy_gen_ = 0, shown_ = 0, late_ = 0, replaced_ = 0, full_ = 0;
};

}  // namespace vkgl
