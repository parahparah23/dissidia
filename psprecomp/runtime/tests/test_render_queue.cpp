// Unit tests for the render queue's GE list FIFO (psp_render_queue.cpp): the
// stall / resume bookkeeping between the game thread (enqueue, UpdateStallAddr)
// and the main thread (render_queue_process).
//
// Standalone executable: links psp_render_queue.cpp with the GE interpreter,
// the presenter and the scheduler stubbed below -- no SDL2/GL.

#include "psp_render_queue.h"
#include "psp_ge.h"
#include "psp_ge_draw.h"
#include "psp_replay.h"
#include "psp_wait.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>

std::atomic<bool> g_should_exit{false};
void sched_yield_point() {}
static GeInterpTag cur_tag;
GeInterpTag ge_interp_current_tag() { return cur_tag; }
float ge_fov_scale() { return 1.f; }
void ge_fov_list_scale(float) {}
void ge_interp_list_tag(const GeInterpTag&) {}
thread_local uint32_t g_last_func_addr = 0;
void ge_present_frame(uint8_t*, uint32_t, uint32_t, uint32_t, bool) {}

// The frame replay and the recordings: what the queue asked of them, in order.
static std::string calls;
static bool replay = false, can_begin = true;    // the replay is on / a recording can begin
static bool keeps = true; static int slot = 0;   // what a recording's end answers
bool g_ge_no_callbacks = false;
uint32_t g_ge_state_gen = 0; uint32_t g_ge_xf_gen = 0;
GeState& ge_get_state_mut() { static GeState s; return s; }
bool ge_draw_take_ok() { return true; }
void ge_draw_take_poll() {}
bool ge_draw_take_begin() { calls += can_begin ? "begin " : "no-begin "; return can_begin; }
bool ge_draw_take_end(GeTakeFrame* f) { calls += "end "; *f = GeTakeFrame{}; f->slot = slot; return keeps; }
void ge_draw_take_drop(const GeTakeFrame&) { calls += "drop "; }
int ge_draw_take_check_every() { return 0; }
void ge_draw_take_check_grab(int, uint32_t) {}
void ge_draw_take_check_pictures(bool) {}
void ge_draw_take_check_play(const GeTakeFrame&, float) {}
void ge_draw_take_check_compare(float, bool) {}
void ge_draw_split_tag(int, int) {}
bool psp_replay_on() { return replay; }
bool psp_replay_showing() { return false; }
void psp_replay_run(bool) {}
void psp_replay_stop() { calls += "stop "; }
void psp_replay_add(const GeTakeFrame&, std::chrono::steady_clock::time_point, double, double) { calls += "add "; }
std::chrono::steady_clock::time_point psp_display_tick() { return {}; }
double psp_display_tick_ms() { return 0; }
void psp_main_wake() {}
void psp_main_wait(std::chrono::steady_clock::time_point) {}

// The GE interpreter: runs a list from `pc` to its stall address, or to its end
// at k_list_end. `during` runs while it does, as the game thread can: the main
// thread runs lists with the queue unlocked.
static constexpr uint32_t k_list_end = 0x300;
static std::function<void()> during;
static int runs = 0;

void ge_draw_pointer_release(uint8_t*) {}
GeListResult ge_process_display_list(uint8_t*, uint32_t pc, uint32_t stall) {
    runs++;
    if (during) {
        const auto f = std::move(during);
        during = nullptr;
        f();
    }
    GeListResult r;
    r.completed = stall == 0 || stall >= k_list_end;
    r.stopped_pc = r.completed ? k_list_end : stall;
    return r;
}

static int failures = 0;
static int tests_run = 0;

#define CHECK(cond, msg) \
    do { \
        tests_run++; \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s\n", msg); \
            failures++; \
        } \
    } while (0)

// A list that reaches its stall waits there until UpdateStallAddr moves it.
static void test_stall_then_resume() {
    const int uid = render_queue_enqueue_ge_list(nullptr, 0x100, 0x200);
    render_queue_process();
    CHECK(render_queue_has_pending_ge(), "stalled at 0x200: still pending");
    const int before = runs;
    render_queue_process();
    CHECK(runs == before, "a stalled list is not run again before its stall moves");
    render_queue_update_stall(uid, 0x300);
    render_queue_process();
    CHECK(render_queue_all_ge_done(), "stall moved to the end: the list is done");
}

// The game moves the stall while the main thread runs the list: the run stops at
// the old stall, and the list must still go on to the new one. (Writing the run's
// "stalled" back over the unstall left it waiting for an update that never came:
// every DrawSync timed out, 2 frames/s from boot.)
static void test_stall_moved_while_running() {
    const int uid = render_queue_enqueue_ge_list(nullptr, 0x100, 0x200);
    during = [uid] { render_queue_update_stall(uid, 0x300); };
    render_queue_process();
    render_queue_process();
    CHECK(render_queue_all_ge_done(), "stall moved mid-run: the list runs on to the new stall");
}

// A list without a stall address runs to its end in one go.
static void test_no_stall() {
    render_queue_enqueue_ge_list(nullptr, 0x100, 0);
    render_queue_process();
    CHECK(render_queue_all_ge_done(), "no stall: done after one run");
    CHECK(render_queue_draw_sync(1) == 0, "DrawSync poll: nothing pending");
}

// A gameplay frame's list is recorded and handed to the replay; anything else ends the replay and is drawn as usual.
static std::string run_list(uint32_t stall) {
    calls.clear();
    render_queue_enqueue_ge_list(nullptr, 0x100, stall);
    render_queue_process();
    return calls;
}
static void test_recording() {
    cur_tag.take = true;
    CHECK(run_list(0) == "stop ", "the replay is off: drawn as usual");
    replay = true;
    CHECK(run_list(0) == "begin end add ", "recorded once and handed over");
    can_begin = false;
    CHECK(run_list(0) == "no-begin stop ", "no recording possible: drawn as usual");
    can_begin = true; keeps = false; slot = 0;
    CHECK(run_list(0) == "begin end drop stop ", "the recording could not be kept: the replay ends");
    slot = -1;
    CHECK(run_list(0) == "begin end ", "a list that shows nothing leaves the replay alone");
    keeps = true; slot = 0;
    cur_tag.take = false;
    CHECK(run_list(0) == "stop ", "a list without the tag: drawn as usual");
    CHECK(render_queue_all_ge_done(), "all of them done");
}
// A list that stalls half way is not a whole frame: its recording is dropped, and the rest is drawn as usual.
static void test_recording_of_a_stalled_list() {
    cur_tag.take = true;
    calls.clear();
    const int uid = render_queue_enqueue_ge_list(nullptr, 0x100, 0x200);
    render_queue_process();
    CHECK(calls == "begin end drop stop ", "stalled: the half recording is dropped");
    calls.clear();
    render_queue_update_stall(uid, 0x300);
    render_queue_process();
    CHECK(calls == "stop ", "its second half is not recorded");
    CHECK(render_queue_all_ge_done(), "and the list is done");
    cur_tag.take = replay = false;
}

// The wait before a rollback: over when the lists are done or stalled; and the time a drawn list took, which a re-simulated frame's list (state only) must not change.
extern std::atomic<bool> g_ge_resim;
static void test_wait_caught_up() {
    CHECK(render_queue_wait_caught_up(1000) == 0, "nothing queued: no wait");
    render_queue_enqueue_ge_list(nullptr, 0x100, 0);
    during = [] { std::this_thread::sleep_for(std::chrono::milliseconds(20)); };
    int waited = -1;
    std::thread game([&] { waited = render_queue_wait_caught_up(1000); });
    render_queue_process();
    game.join();
    CHECK(waited >= 0 && render_queue_all_ge_done(), "the wait ends with the list done");
    const double ms = render_queue_list_ms();
    CHECK(ms >= 20, "the list's time holds its run");
    g_ge_resim = true;
    render_queue_enqueue_ge_list(nullptr, 0x100, 0);
    g_ge_resim = false;
    render_queue_process();
    CHECK(render_queue_list_ms() == ms, "a state-only list is not measured");
    const int uid = render_queue_enqueue_ge_list(nullptr, 0x100, 0x200);
    render_queue_process();
    CHECK(render_queue_wait_caught_up(1000) >= 0, "a stalled list is not waited for");
    render_queue_update_stall(uid, 0x300);
    render_queue_process();
}

// The render thread is busy elsewhere (the start-up picture on a loaded PC: 868 ms) while the first list waits: DrawSync must wait for it, not give
// up after 500 ms (PSPRECOMP_GE_SYNC_PASS_OLD=1). A list the thread passes by again and again without an end is still given up.
static void test_drawsync_waits_for_a_busy_thread() {
    static uint8_t mem[0x1000];   // (the report of a given-up wait reads the list)
    using namespace std::chrono;
    render_queue_enqueue_ge_list(mem, 0x100, 0);
    bool done = false;
    std::thread game([&] { render_queue_draw_sync(0); done = render_queue_all_ge_done(); });
    std::this_thread::sleep_for(milliseconds(1200));
    render_queue_process();
    game.join();
    CHECK(done, "DrawSync waited for a render thread that was busy for 1.2 s");
    render_queue_enqueue_ge_list(mem, 0x100, 0);
    int waited = 0;
    std::thread game2([&] { waited = render_queue_wait_caught_up(100); });
    std::this_thread::sleep_for(milliseconds(800));
    render_queue_process();
    game2.join();
    CHECK(waited >= 700, "so did the wait before a rollback");
    const int uid = render_queue_enqueue_ge_list(mem, 0x100, 0x200);   // its stall never moves
    std::atomic<bool> over{false};
    const auto t0 = steady_clock::now();
    std::thread game3([&] { render_queue_draw_sync(0); over = true; });
    while (!over && steady_clock::now() - t0 < seconds(5)) { render_queue_process(); std::this_thread::sleep_for(milliseconds(5)); }
    CHECK(over && steady_clock::now() - t0 < seconds(3), "a list that never ends is given up");
    render_queue_update_stall(uid, 0x300);
    render_queue_process();
    game3.join();
}

int main() {
    test_stall_then_resume();
    test_stall_moved_while_running();
    test_no_stall();
    test_recording();
    test_recording_of_a_stalled_list();
    test_wait_caught_up();
    test_drawsync_waits_for_a_busy_thread();

    if (failures == 0) {
        std::printf("test_render_queue: %d/%d PASS\n", tests_run, tests_run);
        return 0;
    }
    std::fprintf(stderr, "test_render_queue: %d/%d FAIL\n",
        tests_run - failures, tests_run);
    return 1;
}
