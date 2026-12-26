#pragma once
// The callbacks of sceKernelCreateCallback. As on the PSP, a callback runs on the thread that created it, while that thread
// is in a callback wait. Threads create, notify and run at the same time: the lock covers the table only and is never held
// while a callback runs, so a callback may notify, create and delete others, itself included.
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <vector>

struct PspCallback {
    int uid;
    char name[32];
    uint32_t func_addr;   // Address of recompiled callback function
    uint32_t user_arg;    // User argument passed to sceKernelCreateCallback
    bool pending;         // Set true when notified, cleared before dispatch
    int notify_count;     // Incremented each notification
    int notify_arg;       // Argument from notification (e.g., async IO result)
    int owner;            // PspThread::id of the thread that created it, -1 = none: any thread may run it
    std::chrono::steady_clock::time_point since;   // when it became pending
};

class PspCallbackTable {
public:
    using Clock = std::chrono::steady_clock;

    void add(const PspCallback& cb) {
        std::lock_guard<std::mutex> lk(m_);
        PspCallback& e = all_[cb.uid];
        if (e.pending) pending_.fetch_sub(1);
        e = cb;
        if (e.pending) pending_.fetch_add(1);
    }
    void erase(int uid) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = all_.find(uid);
        if (it == all_.end()) return;
        if (it->second.pending) pending_.fetch_sub(1);
        all_.erase(it);
    }
    // False if there is no such callback. `before`: the entry as it was. A second notification before the callback has run only
    // replaces the argument.
    bool notify(int uid, int arg, PspCallback* before = nullptr) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = all_.find(uid);
        if (it == all_.end()) return false;
        PspCallback& cb = it->second;
        if (before) *before = cb;
        if (!cb.pending) { cb.pending = true; cb.since = Clock::now(); pending_.fetch_add(1); }
        cb.notify_count++;
        cb.notify_arg = arg;
        return true;
    }
    int pending() const { return pending_.load(); }

    // The pending callbacks of `thread`, lowest uid first; the search starts again after each one, so what a callback sets off is
    // still served by this call. Ends after `max_n` or once `budget` is used up, but not before the first. Inside a callback it does nothing.
    // Returns how many ran. `call(const PspCallback&)` runs one.
    template <class Call> int run_own(int thread, int max_n, Clock::duration budget, Call&& call) {
        if (pending() == 0 || depth() > 0) return 0;
        const auto t0 = Clock::now();
        const auto mine = [&](const PspCallback& cb) { return (cb.owner == thread || cb.owner < 0) && !busy_elsewhere(cb.owner); };
        int n = 0;
        while (n < max_n && run_one(mine, call)) {
            n++;
            if (Clock::now() - t0 >= budget) break;
        }
        return n;
    }
    // One callback of whichever thread, if it has waited for `age` or longer: its owner does not come to it.
    template <class Call> bool run_stale(Clock::duration age, Call&& call) {
        if (pending() == 0 || depth() > 0) return false;
        const auto t = Clock::now() - age;
        return run_one([&](const PspCallback& cb) { return cb.since <= t && !busy_elsewhere(cb.owner); }, call);
    }
    // This callback, if it is pending, whoever created it and also from inside another callback.
    template <class Call> bool run_uid(int uid, Call&& call) {
        return pending() != 0 && run_one([&](const PspCallback& cb) { return cb.uid == uid && !busy_elsewhere(cb.owner); }, call);
    }
    // The first pending callback of any thread, also next to another one of that thread.
    template <class Call> bool run_any(Call&& call) {
        return pending() != 0 && run_one([](const PspCallback&) { return true; }, call);
    }

private:
    static int& depth() { static thread_local int d = 0; return d; }   // callbacks this thread is in
    // The callbacks of one thread never run next to each other: one that starts the next read sets off the next callback before
    // it has returned, and its thread must not run that one while the first still runs somewhere else (run_stale). Lock held.
    struct Run { int owner; const void* where; };   // a callback that has not returned yet; `where` stands for the thread it runs on
    bool busy_elsewhere(int owner) const {
        for (const Run& r : runs_) if (r.owner == owner && r.where != &depth()) return true;
        return false;
    }

    template <class Want> bool take(Want&& want, PspCallback& out) {
        std::lock_guard<std::mutex> lk(m_);
        for (auto& [uid, cb] : all_) {
            if (!cb.pending || !want(cb)) continue;
            runs_.push_back({cb.owner, &depth()});
            cb.pending = false;
            pending_.fetch_sub(1);
            out = cb;
            return true;
        }
        return false;
    }
    void returned(int owner) {
        std::lock_guard<std::mutex> lk(m_);
        for (size_t i = runs_.size(); i-- > 0;)
            if (runs_[i].owner == owner && runs_[i].where == &depth()) { runs_.erase(runs_.begin() + static_cast<std::ptrdiff_t>(i)); return; }
    }
    template <class Want, class Call> bool run_one(Want&& want, Call&& call) {
        PspCallback cb;   // a copy: the callback may delete itself
        if (!take(want, cb)) return false;
        struct In { PspCallbackTable& t; int owner; ~In() { --depth(); t.returned(owner); } } in{*this, cb.owner};   // (a callback may leave by the exception of sceKernelExitThread)
        ++depth();
        call(cb);
        return true;
    }

    std::mutex m_;
    std::map<int, PspCallback> all_;
    std::vector<Run> runs_;
    std::atomic<int> pending_{0};   // lets a check without work skip the lock
};
