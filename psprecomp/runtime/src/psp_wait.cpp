#include "psp_wait.h"

#include <algorithm>
#include <atomic>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#else
#include <condition_variable>
#include <mutex>
#endif

using Clock = std::chrono::steady_clock;

static std::atomic<int64_t> g_next_input{0};
void psp_next_input_at(Clock::time_point t) { g_next_input.store(t.time_since_epoch().count(), std::memory_order_relaxed); }
Clock::time_point psp_next_input_time() { return Clock::time_point(Clock::duration(g_next_input.load(std::memory_order_relaxed))); }

#ifdef _WIN32

namespace {
struct Timer {   // null before Windows 10 1803
    HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    ~Timer() { if (h) CloseHandle(h); }
    bool set(Clock::duration d) {
        if (!h) return false;
        LARGE_INTEGER due;
        due.QuadPart = -std::max<long long>(1, std::chrono::duration_cast<std::chrono::nanoseconds>(d).count() / 100);
        return SetWaitableTimerEx(h, &due, 0, nullptr, nullptr, nullptr, 0) != 0;
    }
};
HANDLE wake_event() { static const HANDLE h = CreateEventW(nullptr, FALSE, FALSE, nullptr); return h; }
}  // namespace

void psp_sleep_until(Clock::time_point t) {
    static thread_local Timer timer;
    for (;;) {
        const auto d = t - Clock::now();
        if (d <= d.zero()) return;
        if (d < std::chrono::microseconds(20)) { YieldProcessor(); continue; }
        if (!timer.set(d)) { std::this_thread::sleep_for(d); return; }
        if (WaitForSingleObject(timer.h, INFINITE) != WAIT_OBJECT_0) { std::this_thread::sleep_for(t - Clock::now()); return; }
    }
}

void psp_main_wait(Clock::time_point until) {
    static thread_local Timer timer;
    const auto d = until - Clock::now();
    if (d <= d.zero()) return;
    HANDLE hs[2] = {wake_event(), timer.h};
    const bool timed = timer.set(d);
    const DWORD ms = timed ? INFINITE : static_cast<DWORD>(std::chrono::ceil<std::chrono::milliseconds>(d).count());
    MsgWaitForMultipleObjectsEx(timed ? 2 : 1, hs, ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}

void psp_main_wake() { SetEvent(wake_event()); }

#else

void psp_sleep_until(Clock::time_point t) { std::this_thread::sleep_until(t); }

static std::mutex g_wake_mutex;
static std::condition_variable g_wake_cv;
static bool g_wake = false;

void psp_main_wait(Clock::time_point until) {
    std::unique_lock<std::mutex> lk(g_wake_mutex);
    g_wake_cv.wait_until(lk, until, [] { return g_wake; });
    g_wake = false;
}

void psp_main_wake() {
    { std::lock_guard<std::mutex> lk(g_wake_mutex); g_wake = true; }
    g_wake_cv.notify_one();
}

#endif
