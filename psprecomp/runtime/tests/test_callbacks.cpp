// Unit tests of the callback table (hle/psp_callbacks.h): order, owner, a callback that deletes callbacks, notifications while a
// callback runs, a chain of reads, the time limit, an owner that never waits, callbacks of one thread that must not run next to
// each other, and all of it at once from several threads.
//
// Standalone executable: the header under test needs nothing but the C++ library.

#include "hle/psp_callbacks.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

static int failures = 0;
static int tests_run = 0;

#define ASSERT_EQ(actual, expected, msg) \
    do { \
        tests_run++; \
        const auto a_ = (actual); const decltype(a_) e_ = (expected); \
        if (!(a_ == e_)) { \
            std::fprintf(stderr, "FAIL: %s (line %d): got %lld, expected %lld\n", msg, __LINE__, \
                static_cast<long long>(a_), static_cast<long long>(e_)); \
            failures++; \
        } \
    } while (0)

#define ASSERT_TRUE(cond, msg) \
    do { \
        tests_run++; \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
            failures++; \
        } \
    } while (0)

static PspCallback make(int uid, int owner) {
    PspCallback cb{};
    cb.uid = uid;
    cb.owner = owner;
    cb.func_addr = 0x08860000u + static_cast<uint32_t>(uid);
    return cb;
}

static constexpr auto kLong = 10s;

// Lowest uid first, whatever the order of creation and notification; each notification's argument arrives; one run each.
static void test_order() {
    PspCallbackTable t;
    for (int uid : {265, 260, 263, 261}) t.add(make(uid, 1));
    for (int uid : {263, 265, 260}) ASSERT_TRUE(t.notify(uid, uid * 10), "order: notify finds the callback");
    ASSERT_EQ(t.pending(), 3, "order: three wait");
    std::vector<int> ran, args;
    const auto call = [&](const PspCallback& cb) { ran.push_back(cb.uid); args.push_back(cb.notify_arg); };
    ASSERT_EQ(t.run_own(1, 64, kLong, call), 3, "order: three ran");
    ASSERT_TRUE((ran == std::vector<int>{260, 263, 265}), "order: lowest uid first");
    ASSERT_TRUE((args == std::vector<int>{2600, 2630, 2650}), "order: arguments");
    ASSERT_EQ(t.run_own(1, 64, kLong, call), 0, "order: nothing left");
    ASSERT_EQ(t.pending(), 0, "order: none waits");
    ASSERT_TRUE(!t.notify(999, 1), "order: unknown uid");
}

// Two notifications before the callback runs: one run, with the count of both and the last argument.
static void test_twice() {
    PspCallbackTable t;
    t.add(make(300, 1));
    PspCallback was{};
    t.notify(300, 5, &was);
    ASSERT_TRUE(!was.pending, "twice: was not pending");
    t.notify(300, 6, &was);
    ASSERT_TRUE(was.pending && was.notify_arg == 5, "twice: was pending with the first argument");
    int runs = 0, count = 0, arg = 0;
    t.run_own(1, 64, kLong, [&](const PspCallback& cb) { runs++; count = cb.notify_count; arg = cb.notify_arg; });
    ASSERT_EQ(runs, 1, "twice: one run");
    ASSERT_EQ(count, 2, "twice: count");
    ASSERT_EQ(arg, 6, "twice: last argument");
}

// Only the creating thread runs a callback; one created outside of a guest thread may run anywhere.
static void test_owner() {
    PspCallbackTable t;
    t.add(make(10, 1)); t.add(make(11, 2)); t.add(make(12, -1));
    for (int uid : {10, 11, 12}) t.notify(uid, 0);
    std::vector<int> ran;
    const auto call = [&](const PspCallback& cb) { ran.push_back(cb.uid); };
    t.run_own(2, 64, kLong, call);
    ASSERT_TRUE((ran == std::vector<int>{11, 12}), "owner: own and ownerless ones");
    ran.clear();
    t.run_own(1, 64, kLong, call);
    ASSERT_TRUE((ran == std::vector<int>{10}), "owner: the other thread's one waited for it");
}

// A callback deletes itself and another one that is pending: the call goes on with what is left.
static void test_delete_inside() {
    PspCallbackTable t;
    for (int uid : {20, 21, 22}) { t.add(make(uid, 1)); t.notify(uid, 0); }
    std::vector<int> ran;
    const int n = t.run_own(1, 64, kLong, [&](const PspCallback& cb) {
        if (cb.uid == 20) { t.erase(20); t.erase(21); }
        ran.push_back(cb.uid);   // `cb` must still be good after its entry is gone
    });
    ASSERT_EQ(n, 2, "delete: two ran");
    ASSERT_TRUE((ran == std::vector<int>{20, 22}), "delete: the deleted one did not run");
    ASSERT_EQ(t.pending(), 0, "delete: the count of pending ones is right");
    ASSERT_TRUE(!t.notify(20, 0), "delete: gone");
}

// While a callback runs, another thread notifies it again: the second notification is not lost and does not wait for a lock.
static void test_notify_during_call() {
    PspCallbackTable t;
    t.add(make(30, 1));
    t.notify(30, 1);
    std::vector<int> args;
    const int n = t.run_own(1, 64, kLong, [&](const PspCallback& cb) {
        args.push_back(cb.notify_arg);
        if (cb.notify_arg != 1) return;
        std::thread other([&] { t.notify(30, 2); });   // blocks for ever if the table's lock were held here
        other.join();
    });
    ASSERT_EQ(n, 2, "during: ran again");
    ASSERT_TRUE((args == std::vector<int>{1, 2}), "during: both arguments");
}

// A file read in steps: the callback of one step starts the next, whose read is finished at once. All steps in one call, at most 64.
static void test_chain() {
    PspCallbackTable t;
    enum { SEEK = 41, READ = 40 };
    t.add(make(SEEK, 1)); t.add(make(READ, 1));
    const int chunks = 28;
    int done = 0, busy = 1;   // busy: the game's status word, cleared by the last callback
    const auto call = [&](const PspCallback& cb) {
        if (cb.uid == SEEK) t.notify(READ, 0);
        else if (++done < chunks) t.notify(SEEK, 0);
        else busy = 0;
    };
    t.notify(SEEK, 0);
    ASSERT_EQ(t.run_own(1, 64, kLong, call), 2 * chunks, "chain: all steps in one call");
    ASSERT_EQ(busy, 0, "chain: the file is there");

    int left = 100;
    t.add(make(50, 1));
    const auto endless = [&](const PspCallback&) { if (--left > 0) t.notify(50, 0); };
    t.notify(50, 0);
    ASSERT_EQ(t.run_own(1, 64, kLong, endless), 64, "chain: at most 64 per call");
    ASSERT_EQ(t.run_own(1, 64, kLong, endless), 36, "chain: the rest in the next call");
}

static void test_budget() {
    PspCallbackTable t;
    for (int uid = 60; uid < 70; uid++) { t.add(make(uid, 1)); t.notify(uid, 0); }
    const auto call = [](const PspCallback&) { std::this_thread::sleep_for(20ms); };
    ASSERT_EQ(t.run_own(1, 64, 0ms, call), 1, "budget: one runs even without time");
    const int n = t.run_own(1, 64, 30ms, call);
    ASSERT_TRUE(n == 1 || n == 2, "budget: ends once the time is used up");
    ASSERT_EQ(t.pending(), 9 - n, "budget: the rest still waits");
}

// The owner never comes to a callback wait: another thread takes over, not before the time has passed and only once.
static void test_stale() {
    PspCallbackTable t;
    t.add(make(70, 1));
    t.notify(70, 7);
    int runs = 0, arg = 0;
    const auto call = [&](const PspCallback& cb) { runs++; arg = cb.notify_arg; };
    ASSERT_EQ(t.run_own(2, 64, kLong, call), 0, "stale: not another thread's");
    ASSERT_TRUE(!t.run_stale(10s, call), "stale: too early");
    std::this_thread::sleep_for(60ms);
    t.notify(70, 8);   // still waiting: the time does not start again
    ASSERT_TRUE(t.run_stale(50ms, call), "stale: taken over");
    ASSERT_TRUE(runs == 1 && arg == 8, "stale: once, with the last argument");
    ASSERT_EQ(t.run_own(1, 64, kLong, call), 0, "stale: the owner does not run it again");
    t.notify(70, 9);
    ASSERT_TRUE(!t.run_stale(10s, call), "stale: a new notification starts a new time");
    ASSERT_EQ(t.run_own(1, 64, kLong, call), 1, "stale: the owner serves the next one");
}

// A stale run on another thread starts the next read, so the next callback is pending before the first has returned: neither that
// one nor the first itself runs anywhere else until then. Callbacks of other threads are not held up.
static void test_one_at_a_time() {
    enum { READ = 75, SEEK = 76, OTHER = 77 };
    for (int next : {static_cast<int>(READ), static_cast<int>(SEEK)}) {
        PspCallbackTable t;
        t.add(make(READ, 1)); t.add(make(SEEK, 1)); t.add(make(OTHER, 2));
        t.notify(READ, 1);
        std::atomic<int> step{0}, inside{0}, most{0};
        std::vector<int> args;
        const auto call = [&](const PspCallback& cb) {
            most.store(std::max(most.load(), inside.fetch_add(1) + 1));
            args.push_back(cb.notify_arg);
            if (cb.notify_arg == 1) {
                t.notify(next, 2);
                step.store(1);
                while (step.load() == 1) std::this_thread::yield();
            }
            inside.fetch_sub(1);
        };
        std::thread sound([&] { t.run_stale(0ms, call); });
        while (step.load() == 0) std::this_thread::yield();
        ASSERT_EQ(t.run_own(1, 64, kLong, call), 0, "one at a time: not while another thread is in one");
        ASSERT_TRUE(!t.run_stale(0ms, call), "one at a time: not as a stale one either");
        ASSERT_TRUE(!t.run_uid(next, call), "one at a time: not by its uid either");
        ASSERT_EQ(t.pending(), 1, "one at a time: it still waits");
        t.notify(OTHER, 0);
        int others = 0;
        ASSERT_EQ(t.run_own(2, 64, kLong, [&](const PspCallback&) { others++; }), 1, "one at a time: another thread's callback runs meanwhile");
        step.store(2);
        sound.join();
        ASSERT_EQ(t.run_own(1, 64, kLong, call), 1, "one at a time: after its return the owner runs the next");
        ASSERT_TRUE((args == std::vector<int>{1, 2}), "one at a time: both arguments, in order");
        ASSERT_TRUE(most.load() == 1 && others == 1, "one at a time: never two");

        // on the thread that is in it (sceIoSetAsyncCallback inside a callback) it does run, and the thread is free again afterwards
        int runs = 0;
        t.notify(READ, 3);
        t.run_own(1, 64, kLong, [&](const PspCallback&) { runs++; if (runs == 1) { t.notify(next, 4); t.run_uid(next, [&](const PspCallback&) { runs++; }); } });
        ASSERT_EQ(runs, 2, "one at a time: nested on the same thread");
        t.notify(next, 5);
        std::thread other([&] { ASSERT_TRUE(t.run_uid(next, [](const PspCallback&) {}), "one at a time: free for the others again"); });
        other.join();
    }
}

// The work moves between the owner and another thread at any time (psp_kernel_callbacks_elsewhere) while each callback sets off
// the next one: they run in order, each once, never two at a time.
static void test_handover() {
    constexpr int kSteps = 20000;
    PspCallbackTable t;
    t.add(make(120, 1)); t.add(make(121, 1));
    std::atomic<bool> elsewhere{false}, done{false};
    std::atomic<int> inside{0}, wrong{0};
    int at = 0, on[2] = {};   // only used inside the callbacks
    const auto call = [&](int who) {
        return [&, who](const PspCallback& cb) {
            if (inside.fetch_add(1) != 0 || cb.notify_arg != at) wrong.fetch_add(1);
            at++; on[who]++;
            if (at == kSteps) done.store(true); else t.notify(120 + at % 2, at);
            if (at % 16 == 0) std::this_thread::yield();   // the next one is pending already and this one has not returned
            inside.fetch_sub(1);
        };
    };
    t.notify(120, 0);
    std::thread owner([&] {
        for (int frame = 0; !done.load(); frame++) {
            elsewhere.store(frame % 4 < 2);
            if (elsewhere.load()) t.run_stale(500ms, call(0)); else t.run_own(1, 3, kLong, call(0));
            std::this_thread::yield();
        }
    });
    std::thread sound([&] {
        while (!done.load()) { t.run_own(2, 64, kLong, call(1)); t.run_stale(elsewhere.load() ? 0ms : 500ms, call(1)); std::this_thread::yield(); }
    });
    owner.join(); sound.join();
    ASSERT_EQ(wrong.load(), 0, "handover: in order, never two at a time");
    ASSERT_EQ(at, kSteps, "handover: every one ran once");
    ASSERT_EQ(t.pending(), 0, "handover: none left");
    std::printf("handover: %d on the owner, %d on the other thread\n", on[0], on[1]);
}

// The old way takes the first pending callback also next to a running one of the same thread, and leaves the count right.
static void test_any_beside() {
    PspCallbackTable t;
    t.add(make(110, 1)); t.add(make(111, 1));
    t.notify(110, 0);
    int beside = 0;
    t.run_any([&](const PspCallback&) {
        t.notify(111, 0);
        std::thread other([&] { if (t.run_any([&](const PspCallback&) { beside++; })) beside++; });
        other.join();
    });
    ASSERT_EQ(beside, 2, "any: beside a running one");
    t.notify(110, 0);
    std::thread other([&] { ASSERT_TRUE(t.run_stale(0ms, [](const PspCallback&) {}), "any: nothing stays behind"); });
    other.join();
}

// Inside a callback only a single one by its uid may run (sceIoSetAsyncCallback); the general ones wait for their turn.
static void test_nested() {
    PspCallbackTable t;
    for (int uid : {80, 81, 82}) t.add(make(uid, 1));
    t.notify(80, 0); t.notify(81, 0); t.notify(82, 0);
    std::vector<int> ran;
    t.run_own(1, 64, kLong, [&](const PspCallback& cb) {
        ran.push_back(cb.uid);
        if (cb.uid != 80) return;
        const auto inner = [&](const PspCallback& c) { ran.push_back(-c.uid); };
        ASSERT_EQ(t.run_own(1, 64, kLong, inner), 0, "nested: no general run inside a callback");
        ASSERT_TRUE(!t.run_stale(0ms, inner), "nested: no stale run inside a callback");
        ASSERT_TRUE(t.run_uid(82, inner), "nested: one by its uid");
        ASSERT_TRUE(!t.run_uid(82, inner), "nested: only once");
    });
    ASSERT_TRUE((ran == std::vector<int>{80, -82, 81}), "nested: order");
}

// The callback's thread ends inside it (the runtime unwinds with an exception): the next run works.
static void test_exit_inside() {
    PspCallbackTable t;
    t.add(make(90, 1)); t.add(make(91, 1));
    t.notify(90, 0); t.notify(91, 0);
    bool caught = false;
    try { t.run_own(1, 64, kLong, [](const PspCallback&) { throw std::runtime_error("exit"); }); } catch (const std::runtime_error&) { caught = true; }
    ASSERT_TRUE(caught, "exit: passed on");
    int runs = 0;
    ASSERT_EQ(t.run_own(1, 64, kLong, [&](const PspCallback&) { runs++; }), 1, "exit: the thread is not taken for one inside a callback");
}

static void test_any() {
    PspCallbackTable t;
    t.add(make(101, 1)); t.add(make(100, 2));
    t.notify(101, 0); t.notify(100, 0);
    std::vector<int> ran;
    const auto call = [&](const PspCallback& cb) { ran.push_back(cb.uid); };
    ASSERT_TRUE(t.run_any(call), "any: one");
    ASSERT_EQ(static_cast<int>(ran.size()), 1, "any: only one per check");
    ASSERT_TRUE(t.run_any(call), "any: the next");
    ASSERT_TRUE(!t.run_any(call), "any: none left");
    ASSERT_TRUE((ran == std::vector<int>{100, 101}), "any: both threads' ones");
}

// Two owners that run their callbacks, two threads that notify, one that creates and deletes: every callback runs on its own
// thread, and the last argument of each arrives.
static void test_threads() {
    PspCallbackTable t;
    constexpr int kPer = 6, kRounds = 20000;
    for (int i = 0; i < kPer; i++) { t.add(make(200 + i, 1)); t.add(make(300 + i, 2)); }
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    int last[2][kPer] = {};
    long long runs[2] = {};
    const auto owner = [&](int thread) {
        const auto call = [&](const PspCallback& cb) {
            if (cb.owner != thread) { wrong.fetch_add(1); return; }
            if (cb.uid < 400) last[thread - 1][cb.uid % 100] = cb.notify_arg;
            runs[thread - 1]++;
        };
        while (!stop.load()) t.run_own(thread, 64, 1ms, call);
        while (t.run_own(thread, 64, kLong, call)) {}
    };
    std::thread o1(owner, 1), o2(owner, 2);
    const auto notifier = [&](int first) { for (int r = 1; r <= kRounds; r++) for (int i = 0; i < kPer; i++) t.notify(first + i, r); };
    std::thread n1(notifier, 200), n2(notifier, 300);
    std::thread maker([&] {
        for (int r = 0; r < kRounds; r++) { const int uid = 400 + r % 7; t.add(make(uid, 1 + r % 2)); t.notify(uid, r); t.erase(uid); }
    });
    n1.join(); n2.join(); maker.join();
    stop.store(true);
    o1.join(); o2.join();
    ASSERT_EQ(wrong.load(), 0, "threads: every callback on its own thread");
    ASSERT_EQ(t.pending(), 0, "threads: none left");
    for (int o = 0; o < 2; o++) for (int i = 0; i < kPer; i++) ASSERT_EQ(last[o][i], kRounds, "threads: the last argument arrived");
    std::printf("threads: %lld and %lld runs for %d notifications each\n", runs[0], runs[1], kPer * kRounds);
}

int main() {
    test_order();
    test_twice();
    test_owner();
    test_delete_inside();
    test_notify_during_call();
    test_chain();
    test_budget();
    test_stale();
    test_one_at_a_time();
    test_handover();
    test_nested();
    test_exit_inside();
    test_any();
    test_any_beside();
    test_threads();
    std::printf("callbacks: %d checks, %d failures\n", tests_run, failures);
    return failures ? 1 : 0;
}
