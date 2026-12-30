#include "psp_spike.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include <thread>
#include <algorithm>
#include "psp_perfline.h"
#include "psp_render_queue.h"
#include "psp_replay.h"
#include "psp_wait.h"
#include "psp_prof.h"
#include "psp_runtime.h"
#include "psp_ge.h"
#include "psp_ge_draw.h"
#include "psp_scheduler.h"
#include "hle/psp_hle.h"
#include "recomp.h"

#include <atomic>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <atomic>
#include <filesystem>

// ---------------------------------------------------------------------------
// Shared mutex and condvar (used by both blocking single-slot and GE FIFO)
// ---------------------------------------------------------------------------
static std::mutex g_render_mutex;
static std::condition_variable g_render_cv;

// ---------------------------------------------------------------------------
// Single-slot blocking path (FramePresent)
// ---------------------------------------------------------------------------
static RenderRequest g_render_req;

// ---------------------------------------------------------------------------
// Multi-slot non-blocking GE list FIFO
// ---------------------------------------------------------------------------
static std::vector<GePendingList> g_ge_queue;
static std::condition_variable g_ge_done_cv;
// Start at 1: PPSSPP returns 1-based GE list IDs; game passes the
// returned uid back to UpdateStallAddr so uid=0 causes a mismatch.
static int g_ge_uid_counter = 1;
static std::atomic<uint32_t> g_lists_since_present{0};   // lists enqueued since the last FramePresent was posted
static std::atomic<uint64_t> g_present_dropped{0};
// Progress of the GE interpreter (render thread): g_ge_busy is set while it is inside a list, g_ge_activity counts the
// lists it has run (or stalled). DrawSync(0) uses them to tell a slow GE from a lost list.
static std::atomic<bool> g_ge_busy{false};
static std::atomic<uint64_t> g_ge_activity{0};
// Passes of the render thread through the queue. A list that waits while no whole pass went by is not lost: the thread is
// busy elsewhere (the start-up picture took 868 ms on a loaded PC, and the first DrawSync of the game gave up).
// PSPRECOMP_GE_SYNC_PASS_OLD=1: such a wait gives up as before.
static std::atomic<uint64_t> g_ge_passes{0};

// ---------------------------------------------------------------------------
// render_queue_post -- blocking single-slot path for FramePresent
// ---------------------------------------------------------------------------
static std::atomic<int> g_split_n{0}, g_split_view{0};
void psp_split_set(int n, int view) { g_split_view.store(view, std::memory_order_relaxed); g_split_n.store(n, std::memory_order_relaxed); }
void psp_split_get(int* n, int* view) { *n = g_split_n.load(std::memory_order_relaxed); *view = g_split_view.load(std::memory_order_relaxed); }

bool render_queue_async_present_enabled() {
    static const bool on = [] { const char* e = ENV_HOT("PSPRECOMP_ASYNC_PRESENT"); return e && e[0] && e[0] != '0'; }();
    return on;
}

void render_queue_post_async(RenderRequest& req) {
    psp_prof::seq("post-async-begin");
    psp_perfline::GtScope pf_wait(psp_perfline::GW_POST);
    std::unique_lock<std::mutex> lock(g_render_mutex);
    // The previous request (if the render thread has not got to it yet) owns the slot.
    g_render_cv.wait(lock, [] { return !g_render_req.pending || g_should_exit.load(); });
    g_render_req.type = req.type;
    g_render_req.rdram = req.rdram;
    g_render_req.list_idx = req.list_idx;
    g_render_req.list_addr = req.list_addr;
    g_render_req.stall_addr = req.stall_addr;
    g_render_req.fb_addr = req.fb_addr;
    g_render_req.fb_stride = req.fb_stride;
    g_render_req.fb_format = req.fb_format;
    g_render_req.no_list = req.type == RenderRequestType::FramePresent && g_lists_since_present.exchange(0) == 0;
    g_render_req.pending = true;
    g_render_req.done = false;
    g_render_cv.notify_all();
    psp_main_wake();
    psp_prof::seq("post-async-end");
}

static RenderRequest g_flip;       // under g_render_mutex
static bool g_flip_set = false;
void render_queue_flip(RenderRequest& req) {
    RenderRequest old;
    {
        std::lock_guard<std::mutex> lock(g_render_mutex);
        if (!g_flip_set) { g_flip = req; g_flip_set = true; return; }
        old = g_flip; g_flip = req;
    }
    render_queue_post(old);   // no list since the last one: a loop that draws nothing
}

void render_queue_post(RenderRequest& req) {
    psp_prof::seq("post-begin");
    psp_perfline::GtScope pf_wait(psp_perfline::GW_POST);
    std::unique_lock<std::mutex> lock(g_render_mutex);
    // A pipelined present may still own the slot.
    g_render_cv.wait(lock, [] { return !g_render_req.pending || g_should_exit.load(); });

    g_render_req.type = req.type;
    g_render_req.rdram = req.rdram;
    g_render_req.list_idx = req.list_idx;
    g_render_req.list_addr = req.list_addr;
    g_render_req.stall_addr = req.stall_addr;
    g_render_req.fb_addr = req.fb_addr;
    g_render_req.fb_stride = req.fb_stride;
    g_render_req.fb_format = req.fb_format;
    g_render_req.no_list = req.type == RenderRequestType::FramePresent && g_lists_since_present.exchange(0) == 0;
    g_render_req.pending = true;
    g_render_req.done = false;

    g_render_cv.notify_one();
    psp_main_wake();

    g_render_cv.wait(lock, [] {
        return g_render_req.done || g_should_exit.load();
    });
    psp_prof::seq("post-end");
}

// ---------------------------------------------------------------------------
// render_queue_enqueue_ge_list -- non-blocking GE list submission
// ---------------------------------------------------------------------------
static uint32_t g_enq_hist[16][4]; static uint32_t g_enq_n = 0;
std::atomic<bool> g_ge_resim{false};   // set by rollback.cpp while it re-simulates
// The list tag (seq) + 1 of the frame a rollback interrupted (0 = none). Its list was built before the rollback but runs
// after the undo and re-simulation changed the matrices and sublists it uses, so drawing it would jump fighters and
// camera back for a frame. It runs for its state only and draws nothing. PSPRECOMP_ROLLBACK_DRAW_STALE=1: draw it.
std::atomic<uint32_t> g_ge_stale_seq{0};
uint64_t g_ge_stale_dropped = 0;
uint32_t g_ge_cur_list_info[4] = {};   // diagnostic: uid, restore epoch at enqueue, epoch now, state-only|resim-running of the list the GE runs (psp_ge.cpp garbage log)
std::atomic<uint32_t> g_ge_restore_epoch{0};   // rollback.cpp counts its restores (undo / repair) here: a list enqueued before one and run after it ran on memory that was put back
int render_queue_enqueue_ge_list(
    uint8_t* rdram, uint32_t list_addr, uint32_t stall_addr
) {
    std::unique_lock<std::mutex> lock;
    { psp_spike::Scope pf_spk_(psp_spike::P_RQLOCK); lock = std::unique_lock<std::mutex>(g_render_mutex); }

    int uid = g_ge_uid_counter++;
    psp_prof::seq("enqueue", uid);

    GePendingList entry;
    entry.uid = uid;
    entry.list_addr = list_addr;
    entry.stall_addr = stall_addr;
    entry.current_pc = list_addr;
    entry.rdram = rdram;
    entry.processed = false;
    entry.stalled = false;
    entry.begun = false;
    entry.ip_tag = ge_interp_current_tag();
    entry.fov_k = ge_fov_scale();
    entry.enq_epoch = g_ge_restore_epoch.load();
    entry.enq_at = std::chrono::steady_clock::now();
    if (g_flip_set) { entry.flip = psp_replay_on(); entry.flip_fb = g_flip.fb_addr; entry.flip_stride = g_flip.fb_stride; entry.flip_format = g_flip.fb_format; g_flip_set = false; }
    entry.tick = psp_display_tick();
    entry.tick_ms = psp_display_tick_ms();
    psp_split_get(&entry.split_n, &entry.split_view);
    // A list submitted by a rollback's re-simulated frame. The re-simulation runs draw tasks (their state is game
    // state) but no frame end, so these lists would pile into the frame being built, drawing old copies on top. They
    // run for their state only (matrices, pointers, transfers, signals) and draw nothing.
    // PSPRECOMP_ROLLBACK_DRAW_RESIM=1: draw them.
    static const bool draw_resim = ENV_HOT("PSPRECOMP_ROLLBACK_DRAW_RESIM") && ENV_HOT("PSPRECOMP_ROLLBACK_DRAW_RESIM")[0] == '1';
    entry.resim = g_ge_resim.load() && !draw_resim;
    if (!g_ge_resim.load() && g_ge_stale_seq.load() != 0) {
        static const bool draw_stale = ENV_HOT("PSPRECOMP_ROLLBACK_DRAW_STALE") && ENV_HOT("PSPRECOMP_ROLLBACK_DRAW_STALE")[0] == '1';
        const uint32_t sseq = g_ge_stale_seq.exchange(0);
        if (sseq == entry.ip_tag.seq + 1u && !draw_stale && !draw_resim) {
            entry.resim = true;
            if (const uint64_t d = ++g_ge_stale_dropped; (d & (d - 1)) == 0) std::fprintf(stderr, "[ROLLBACK] %llu lists built before a rollback ran for their state only (list tag %u)\n", (unsigned long long)d, sseq - 1u);
        }
    }
    if (!g_ge_resim.load()) { const uint32_t m = ge_draw_take_hud_mark(); if (!entry.resim) entry.hud_mark = m; }
    static const bool iptrace2 = [] { const char* e = ENV_HOT("PSPRECOMP_INTERP_TRACE"); return e && std::atoi(e) >= 2; }();
    if (iptrace2) std::fprintf(stderr, "[IPQ] enqueue uid %d list %08X stall %08X tag seq %u rec %d resim %d%s\n", uid, list_addr, stall_addr, entry.ip_tag.seq, entry.ip_tag.record ? 1 : 0, g_ge_resim.load() ? 1 : 0, entry.resim && !g_ge_resim.load() ? " (stale: state only)" : "");

    { static uint32_t n = 0; g_enq_hist[n % 16][0] = uid; g_enq_hist[n % 16][1] = list_addr; g_enq_hist[n % 16][2] = stall_addr; g_enq_hist[n % 16][3] = g_ge_restore_epoch.load() * 2 + (g_ge_resim.load() ? 1 : 0); n++; g_enq_n = n; }
    g_ge_queue.push_back(entry);
    g_lists_since_present++;

    g_render_cv.notify_one();
    psp_main_wake();

    return uid;
}

// ---------------------------------------------------------------------------
// render_queue_update_stall -- advance stall address for a pending list
// ---------------------------------------------------------------------------
int render_queue_update_stall(int uid, uint32_t new_stall) {
    std::unique_lock<std::mutex> lock(g_render_mutex);

    psp_prof::seq("updatestall", uid);
    for (auto& entry : g_ge_queue) {
        if (entry.uid == uid) {
            entry.stall_addr = new_stall;
            entry.stalled = false;  // Unstall so it gets re-processed
            g_render_cv.notify_one();
            psp_main_wake();
            return 0;
        }
    }

    // UID not found (already completed or invalid) -- log to surface mismatches
    static int miss_count = 0;
    if (miss_count < 10) {
        std::fprintf(stderr,
            "[GE] UpdateStallAddr: uid=%d not found in queue "
            "(queue size=%zu)\n",
            uid, g_ge_queue.size());
        miss_count++;
    }
    return -1;
}

// Memory the GE read display-list commands from (start of a processed chunk .. where it stopped), for the rollback netcode: the lists are written by the draw
// tasks, which a re-simulation skips, so a repair patching them with the other copy's bytes (or an undo putting old ones back under a queued list) only corrupts them.
static std::mutex g_ge_ranges_mutex;
static std::vector<std::pair<uint32_t, uint32_t>> g_ge_ranges;
static void ge_note_list_range(uint32_t from, uint32_t to) {
    from = psp_off(from); to = psp_off(to);
    if (to <= from || to - from > (8u << 20)) return;
    std::lock_guard<std::mutex> lk(g_ge_ranges_mutex);
    if (g_ge_ranges.size() < 8192) g_ge_ranges.push_back({from, to - from});
}
void psp_ge_take_list_ranges(std::vector<std::pair<uint32_t, uint32_t>>* out) {
    std::lock_guard<std::mutex> lk(g_ge_ranges_mutex);
    out->swap(g_ge_ranges); g_ge_ranges.clear();
}
// Memory the GE decoded textures from (each texture-cache miss: its source bytes), for the rollback netcode: textures can differ between the players (texture
// packs, mods), so a resync must never copy them from one copy to the other (rollback.cpp: asset lines).
static std::vector<std::pair<uint32_t, uint32_t>> g_tex_ranges;
void psp_ge_note_tex_range(uint32_t addr, uint32_t len) {
    addr = psp_off(addr);
    if (!len || len > (8u << 20)) return;
    std::lock_guard<std::mutex> lk(g_ge_ranges_mutex);
    if (g_tex_ranges.size() < 8192) g_tex_ranges.push_back({addr, len});
}
void psp_ge_take_tex_ranges(std::vector<std::pair<uint32_t, uint32_t>>* out) {
    std::lock_guard<std::mutex> lk(g_ge_ranges_mutex);
    out->swap(g_tex_ranges); g_tex_ranges.clear();
}

// ---------------------------------------------------------------------------
// render_queue_draw_sync -- synchronize with GE processing
// ---------------------------------------------------------------------------
static bool ge_caught_up();
static bool ge_not_reached(uint64_t* seen) {   // (under g_render_mutex) two counts: the first may end a pass that began before the list came
    static const bool old = ENV_HOT("PSPRECOMP_GE_SYNC_PASS_OLD") != nullptr;
    const uint64_t now = g_ge_passes.load(), was = *seen;
    *seen = now;
    return !old && !ge_caught_up() && now - was < 2;
}
int render_queue_draw_sync(int mode) {
    psp_prof::seq("drawsync-begin", mode);
    struct SeqEnd { ~SeqEnd() { psp_prof::seq("drawsync-end"); } } seq_end_;
    psp_perfline::GtScope pf_wait(psp_perfline::GW_DRAWSYNC);
    // Yield first (no mutex held) so the render thread can process lists
    // before this thread blocks waiting for them to complete.
    sched_yield_point();

    std::unique_lock<std::mutex> lock(g_render_mutex);

    if (mode == 0) {
        // Blocking: wait until all GE lists are drained. Safety valve: 500 ms without any GE progress (stalled or lost
        // list) gives up. A GE still working is waited for, up to 30 s: giving up early lets the game reuse model /
        // effect memory a running list still reads (GE faults). PSPRECOMP_GE_SYNC_OLD=1: a fixed 500 ms.
        static const bool old_sync = ENV_HOT("PSPRECOMP_GE_SYNC_OLD") != nullptr;
        const auto t0 = std::chrono::steady_clock::now();
        uint64_t seen = g_ge_activity.load(), seen_pass = g_ge_passes.load();
        bool drained = false;
        for (;;) {
            drained = g_ge_done_cv.wait_for(lock, std::chrono::milliseconds(500),
                [] { return g_ge_queue.empty() || g_should_exit.load(); });
            if (drained || old_sync) break;
            const uint64_t now_act = g_ge_activity.load();
            const bool progress = ge_not_reached(&seen_pass) || g_ge_busy.load() || now_act != seen;
            seen = now_act;
            if (!progress || std::chrono::steady_clock::now() - t0 > std::chrono::seconds(30)) break;
            static int n = 0; if (n++ < 20) std::fprintf(stderr, "[GE] DrawSync: the GE is still working (%lld ms), waiting\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()));
        }
        if (!drained) {
            std::fprintf(stderr,
                "[GE] DrawSync timeout: %zu lists still pending\n",
                g_ge_queue.size());
            { static int nd = 0; if (nd++ < 2) {
                for (auto& q : g_ge_queue) { std::fprintf(stderr, "[GE]   pending uid %d list %08X pc %08X stall %08X stalled %d begun %d\n", q.uid, q.list_addr, q.current_pc, q.stall_addr, (int)q.stalled, (int)q.begun);
                    { std::fprintf(stderr, "[GE]   list head:"); for (int k = 0; k < 6; k++) { uint32_t w; std::memcpy(&w, q.rdram + psp_off((q.list_addr + 4 * k)), 4); std::fprintf(stderr, " %08X", w); }
                      std::fprintf(stderr, " | before pc:"); for (int k = -12; k < 4; k++) { uint32_t w; std::memcpy(&w, q.rdram + psp_off((q.current_pc + 4 * k)), 4); std::fprintf(stderr, " %08X", w); } std::fprintf(stderr, "\n"); } }
                std::fprintf(stderr, "[GE]   newest enqueues (uid list stall):"); for (uint32_t k = 0; k < 16 && k < g_enq_n; k++) { const uint32_t i = (g_enq_n - 1 - k) % 16; std::fprintf(stderr, " %u:%08X/%08X/e%u%s", g_enq_hist[i][0], g_enq_hist[i][1], g_enq_hist[i][2], g_enq_hist[i][3] >> 1, (g_enq_hist[i][3] & 1) ? "R" : ""); } std::fprintf(stderr, " (now e%u)", g_ge_restore_epoch.load()); std::fprintf(stderr, "\n"); } }
        }
        return 0;
    }

    // mode == 1: poll -- return 0 if done, 1 if still processing
    return g_ge_queue.empty() ? 0 : 1;
}

// ---------------------------------------------------------------------------
// render_queue_all_ge_done / render_queue_has_pending_ge
// ---------------------------------------------------------------------------
bool render_queue_all_ge_done() {
    std::unique_lock<std::mutex> lock(g_render_mutex);
    return g_ge_queue.empty();
}

static bool ge_caught_up() { return std::all_of(g_ge_queue.begin(), g_ge_queue.end(), [](const GePendingList& e) { return e.stalled; }); }   // (under g_render_mutex)
static std::atomic<double> g_list_ms{0}, g_ge_idle_ms{0};
double render_queue_list_ms() { return g_list_ms.load(std::memory_order_relaxed); }
double render_queue_idle_ms() { return g_ge_idle_ms.load(std::memory_order_relaxed); }

int render_queue_wait_caught_up(int timeout_ms) {
    psp_perfline::GtScope pf_wait(psp_perfline::GW_DRAWSYNC);
    const auto t0 = std::chrono::steady_clock::now();
    uint64_t seen_act = g_ge_activity.load(), seen_pass = g_ge_passes.load();
    auto next_look = t0 + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_render_mutex);
            if (ge_caught_up() || g_should_exit.load())
                return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
            psp_main_wake();
        }
        // A GE that is still working (inside a list, or lists finished since the last check) is waited for beyond
        // timeout_ms (up to 30 s in all): a 3 s limit let a rebuild free model memory under a running list on a slow
        // machine.
        static const bool old_sync = ENV_HOT("PSPRECOMP_GE_SYNC_OLD") != nullptr;
        const auto now = std::chrono::steady_clock::now();
        if (now >= next_look) {
            const uint64_t act = g_ge_activity.load();
            bool not_reached;
            { std::unique_lock<std::mutex> lock(g_render_mutex); not_reached = ge_not_reached(&seen_pass); }
            if (old_sync || now - t0 >= std::chrono::seconds(30) || !(not_reached || g_ge_busy.load() || act != seen_act)) return -1;
            seen_act = act;
            next_look = now + std::chrono::milliseconds(500);
        }
        static const bool poll_old = ENV_HOT("PSPRECOMP_ROLLBACK_LISTLEAD_OLD") != nullptr;   // =1: looked every millisecond
        if (poll_old) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
        std::unique_lock<std::mutex> lock(g_render_mutex);
        g_ge_done_cv.wait_for(lock, std::chrono::milliseconds(1), [] { return ge_caught_up() || g_should_exit.load(); });
    }
}

// diagnostic: one line per queued GE list (uid, list, pc, stall, stalled, state-only), for the rollback's per-pass
// check.
void render_queue_dump(const char* why) {
    std::unique_lock<std::mutex> lock(g_render_mutex);
    std::fprintf(stderr, "[GEQ] %s: %zu lists", why, g_ge_queue.size());
    for (const auto& e : g_ge_queue) std::fprintf(stderr, " | uid %d list %08X pc %08X stall %08X%s%s%s", e.uid, e.list_addr, e.current_pc, e.stall_addr, e.stalled ? " STALLED" : "", e.begun ? " begun" : "", e.resim ? " state-only" : "");
    std::fprintf(stderr, "\n");
}
bool render_queue_has_pending_ge() {
    std::unique_lock<std::mutex> lock(g_render_mutex);
    return !g_ge_queue.empty();
}

// PSPRECOMP_TAKE_CHECK=<n>: every n-th gameplay list is processed twice, blended while it is drawn (as usual) and recorded and played back at the
// same blend, in turns which goes first, and the two pictures are compared. False: not this list.
static bool take_check(GePendingList& e, GeListResult* res) {
    const int every = ge_draw_take_check_every();
    if (!every || !e.ip_tag.record || e.resim || e.begun || !ge_draw_take_ok()) { if (every) ge_draw_take_poll(); return false; }
    static uint32_t n = 0;
    if (n++ % uint32_t(every)) return false;
    static const float kT[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 0.37f, 0.9f};
    static uint32_t k = 0; k++;
    static const float fixed_t = [] { const char* p = std::getenv("PSPRECOMP_TAKE_CHECK_T"); return p && p[0] ? float(std::atof(p)) : -1.0f; }();   // always the same blend
    const float t = fixed_t >= 0 ? fixed_t : kT[k % 7]; const bool take_first = (k / 7) & 1;
    static const bool self = std::getenv("PSPRECOMP_TAKE_CHECK_SELF") != nullptr;   // the usual way both times: what the check itself makes different
    extern bool g_ge_no_callbacks; extern uint32_t g_ge_state_gen, g_ge_xf_gen;
    const GeState before = ge_get_state_mut();
    bool ok = true;
    for (int pass = 0; pass < 2 && ok; pass++) {
        const bool as_take = take_first == (pass == 0), take = as_take && !self;
        if (pass) { ge_get_state_mut() = before; g_ge_state_gen += 2; g_ge_xf_gen++; }
        ge_draw_take_check_pictures(pass != 0);
        GeInterpTag tag = e.ip_tag; tag.phase = take ? 1.0f : t; tag.seq += as_take ? 0x40000000u : 0u;
        ge_interp_list_tag(tag);
        if (take && !ge_draw_take_begin()) { ok = false; if (pass) break; }
        g_ge_no_callbacks = pass != 0;
        *res = ge_process_display_list(e.rdram, e.current_pc, e.stall_addr);
        g_ge_no_callbacks = false;
        if (take && ok) {
            GeTakeFrame f;
            ok = ge_draw_take_end(&f);
            static const int plays = [] { const char* p = std::getenv("PSPRECOMP_TAKE_CHECK_PLAYS"); return p ? std::max(1, std::atoi(p)) : 1; }();   // more than once: a play must not see what the one before drew
            if (ok) { for (int i = 1; i < plays; i++) ge_draw_take_check_play(f, float(i) / float(plays)); ge_draw_take_check_play(f, t); ge_draw_take_check_grab(1, tag.seq); ge_draw_take_drop(f); }
        } else if (!take) ge_draw_take_check_grab(as_take ? 1 : 0, tag.seq);
        if (!res->completed) ok = false;
    }
    if (ok) ge_draw_take_check_compare(t, take_first);
    return true;
}

// ---------------------------------------------------------------------------
// render_queue_process -- main thread: drain both paths
// ---------------------------------------------------------------------------
void render_queue_process() {
    struct PassEnd { ~PassEnd() { g_ge_passes.fetch_add(1); } } pass_end_;   // (after the lock below is released)
    std::unique_lock<std::mutex> lock;
    { psp_spike::Scope pf_spk_(psp_spike::P_RQLOCK); lock = std::unique_lock<std::mutex>(g_render_mutex); }

    // --- Path 1: Single-slot blocking request (FramePresent) ---
    if (g_render_req.pending) {
        if (g_should_exit.load()) {
            g_render_req.pending = false;
            g_render_req.done = true;
            g_render_cv.notify_one();
        } else {
            switch (g_render_req.type) {
            case RenderRequestType::FramePresent:
                {
                    // A pass that drew nothing (the game skips drawing while the GE is busy, e.g. right after a
                    // rollback) still swaps frame buffers, so the one shown is still being drawn into (a flash without
                    // fighters or HUD). It is not shown; the previous frame stays until the next present.
                    // PSPRECOMP_PRESENT_PARTIAL=1: always present.
                    static const bool partial_ok = ENV_HOT("PSPRECOMP_PRESENT_PARTIAL") != nullptr;
                    bool busy = false;
                    if (g_render_req.no_list && !partial_ok && g_ge_restore_epoch.load() > 0)   // (rollback sessions only: a restore has run)
                        for (const auto& e : g_ge_queue) if (!e.stalled) { busy = true; break; }
                    if (busy) { g_present_dropped++; break; }
                    psp_perfline::RtScope pf_present(psp_perfline::RT_PRESENT);
                    psp_spike::Scope pf_spk_(psp_spike::P_PRESENT);
                    psp_replay_stop();
                    ge_present_frame(
                        g_render_req.rdram,
                        g_render_req.fb_addr,
                        g_render_req.fb_stride,
                        g_render_req.fb_format);
                }
                break;
            case RenderRequestType::DisplayList:
            case RenderRequestType::AllLists:
                {
                    psp_perfline::RtScope pf_list(psp_perfline::RT_LIST);
                    psp_spike::Scope pf_spk_(psp_spike::P_GE); psp_spike::count_list();
                    ge_process_display_list(
                        g_render_req.rdram,
                        g_render_req.list_addr,
                        g_render_req.stall_addr);
                }
                break;
            case RenderRequestType::None:
            default:
                break;
            }

            g_render_req.pending = false;
            g_render_req.done = true;
            g_render_cv.notify_one();
        }
    }

    // --- Path 2: Non-blocking GE list FIFO ---
    if (!g_ge_queue.empty() && !g_should_exit.load()) {
        // Process lists in-place. Completed lists get removed;
        // stalled lists stay in the queue for later resume.
        // Release lock during GL calls to avoid blocking game threads.
        // Make a copy of entries to process so we can unlock.
        std::vector<GePendingList> to_process;
        std::vector<int> completed_indices;

        for (size_t i = 0; i < g_ge_queue.size(); i++) {
            auto& entry = g_ge_queue[i];
            if (!entry.stalled) {
                to_process.push_back(entry);
            }
        }

        lock.unlock();

        // Test aid PSPRECOMP_GE_SLOW="<ms>:<every>[:busy]": sleep (busy: work) <ms> after every <every>-th list (a slow GE, to reproduce what a 10-player battle does to DrawSync)
        static int slow_ms = 0, slow_every = 1; static bool slow_busy = false; static bool slow_init = false;
        if (!slow_init) { slow_init = true; if (const char* e = ENV_HOT("PSPRECOMP_GE_SLOW")) { std::sscanf(e, "%d:%d", &slow_ms, &slow_every); if (slow_every < 1) slow_every = 1; slow_busy = std::strstr(e, ":busy") != nullptr; } }
        static int slow_n = 0;
        g_ge_busy.store(true);
        for (auto& entry : to_process) {
            if (entry.flip) {
                psp_perfline::RtScope pf_present(psp_perfline::RT_PRESENT);
                ge_present_frame(entry.rdram, entry.flip_fb, entry.flip_stride, entry.flip_format, !psp_replay_showing());
            }
            psp_replay_run(true);
            psp_prof::seq("list-begin", entry.uid);
            ge_interp_list_tag(entry.ip_tag);
            ge_fov_list_scale(entry.fov_k);
            ge_draw_split_tag(entry.split_n, entry.split_view);
            GeListResult result;
            const auto t_list = std::chrono::steady_clock::now();
            const bool take = entry.ip_tag.take && psp_replay_on() && !entry.resim && !entry.begun && ge_draw_take_begin();
            if (!take && !entry.resim) psp_replay_stop();   // drawn the usual way, for the next page flip
            {
                psp_perfline::RtScope pf_list(psp_perfline::RT_LIST);
                psp_spike::Scope pf_spk_(psp_spike::P_GE); psp_spike::count_list();
                g_ge_skip_draws = entry.resim;
                g_ge_hud_mark = entry.hud_mark;
                g_ge_cur_list_info[0] = static_cast<uint32_t>(entry.uid); g_ge_cur_list_info[1] = entry.enq_epoch; g_ge_cur_list_info[2] = g_ge_restore_epoch.load(); g_ge_cur_list_info[3] = (entry.resim ? 1u : 0u) | (g_ge_resim.load() ? 2u : 0u);
                if (!take_check(entry, &result))
                result = ge_process_display_list(
                    entry.rdram,
                    entry.current_pc,
                    entry.stall_addr);
                if (g_ge_hud_mark) ge_draw_pointer_release(entry.rdram);   // (a list that ended before its mark)
                g_ge_skip_draws = false;
                g_ge_hud_mark = 0; g_ge_hud_hidden = false;
            }
            if (take) {
                GeTakeFrame frame;
                const bool kept = ge_draw_take_end(&frame);
                if (kept && result.completed) psp_replay_add(frame, entry.tick, entry.tick_ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_list).count());
                else if (kept || frame.slot >= 0) { ge_draw_take_drop(frame); psp_replay_stop(); }   // (a list that shows nothing leaves the pictures alone)
            }

            ge_note_list_range(entry.current_pc, result.stopped_pc);
            psp_prof::seq(result.completed ? "list-end" : "list-stall", entry.uid);
            entry.current_pc = result.stopped_pc;
            if (result.completed || entry.stall_addr == 0) {   // (a list without a stall address that did not end is dead: resuming it never helps, and it would block every DrawSync)
                if (!result.completed) std::fprintf(stderr, "[GE] list %08X stopped at %08X without END and without a stall address: dropped\n", entry.list_addr, result.stopped_pc);
                entry.processed = true;
            } else {
                entry.stalled = true;
            }
            g_ge_activity.fetch_add(1);
            if (slow_ms > 0 && ++slow_n % slow_every == 0) {   // (PSPRECOMP_GE_SLOW_FILE=<path>: only while that file exists, so the loading is not slowed)
                static const char* gate = ENV_HOT("PSPRECOMP_GE_SLOW_FILE");
                if (gate && !std::filesystem::exists(gate)) continue;
                if (!slow_busy) std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
                else for (const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(slow_ms); std::chrono::steady_clock::now() < until;) {}
            }
        }
        g_ge_busy.store(false);

        lock.lock();

        // Update queue entries with results from processing. A list that
        // stalled at a stall address UpdateStallAddr moved meanwhile (it
        // unstalled the entry while the lock was released) is not stalled:
        // keeping the flag lost that unstall, and with no further update the
        // list never ran again (every DrawSync timed out: 2 frames/s from boot).
        for (auto& processed : to_process) {
            for (auto& queued : g_ge_queue) {
                if (queued.uid == processed.uid) {
                    queued.current_pc = processed.current_pc;
                    queued.processed = processed.processed;
                    queued.stalled = processed.stalled && queued.stall_addr == processed.stall_addr;
                    queued.begun = true;
                    break;
                }
            }
        }

        // Remove completed lists
        g_ge_queue.erase(
            std::remove_if(g_ge_queue.begin(), g_ge_queue.end(),
                [](const GePendingList& e) { return e.processed; }),
            g_ge_queue.end());

        // Notify any thread blocked in render_queue_draw_sync. NOTE: the GE finish callback is NOT fired here: it fires
        // per list at the FINISH command (GE_CMD_FINISH in psp_ge.cpp), as on a real PSP; firing it again here would
        // double-fire it.
        const auto done_at = std::chrono::steady_clock::now();
        for (const auto& e : to_process) if (e.processed && !e.resim) g_list_ms.store(std::chrono::duration<double, std::milli>(done_at - e.enq_at).count(), std::memory_order_relaxed);
        if (ge_caught_up()) {
            g_ge_idle_ms.store(std::chrono::duration<double, std::milli>(done_at.time_since_epoch()).count(), std::memory_order_relaxed);
            g_ge_done_cv.notify_all();
        }
    } else if (g_should_exit.load() && !g_ge_queue.empty()) {
        g_ge_queue.clear();
        g_ge_done_cv.notify_all();
    }
}

// ---------------------------------------------------------------------------
// render_queue_wait_for_work -- main thread idle wait (posting work ends it: psp_main_wake)
// ---------------------------------------------------------------------------
std::chrono::steady_clock::time_point g_render_awake_until{};
int64_t g_render_awake_ns = 0;
static bool render_work_waiting() {
    std::lock_guard<std::mutex> lock(g_render_mutex);
    if (g_render_req.pending || g_should_exit.load()) return true;
    for (const auto& e : g_ge_queue)
        if (!e.stalled) return true;
    return false;
}
void render_queue_wait_for_work(std::chrono::steady_clock::time_point until) {
    if (render_work_waiting()) return;
    const auto t0 = std::chrono::steady_clock::now();
    if (t0 < g_render_awake_until) {   // look again and again, 2 ms at most: the caller also has the window's events to read
        const auto end = std::min(until, t0 + std::chrono::milliseconds(2));
        auto now = t0;
        for (bool found = false; !found && now < end; now = std::chrono::steady_clock::now()) {
            for (const auto t = now; std::chrono::steady_clock::now() - t < std::chrono::microseconds(5);) {}   // leave the lock to the game threads
            found = render_work_waiting();
        }
        g_render_awake_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(now - t0).count();
        return;
    }
    psp_main_wait(until);
}
