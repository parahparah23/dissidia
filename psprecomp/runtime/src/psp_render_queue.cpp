#include "psp_spike.h"
#include "psp_memory.h"
#include <thread>
#include <algorithm>
#include "psp_perfline.h"
#include "psp_render_queue.h"
#include "psp_prof.h"
#include "psp_runtime.h"
#include "psp_ge.h"
#include "psp_ge_draw.h"
#include "psp_scheduler.h"
#include "hle/psp_hle.h"
#include "recomp.h"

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
// Wakes the main (GL) thread as soon as work is posted (replaces a 1 ms poll).
static std::condition_variable g_work_cv;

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
// Progress of the GE interpreter (render thread): g_ge_busy is set while it is inside a list, g_ge_activity counts the lists it has run (or
// stalled). DrawSync(0) uses them to tell a slow GE (a 10-fighter battle, a loaded machine) from a lost list.
static std::atomic<bool> g_ge_busy{false};
static std::atomic<uint64_t> g_ge_activity{0};

// ---------------------------------------------------------------------------
// render_queue_post -- blocking single-slot path for FramePresent
// ---------------------------------------------------------------------------
bool render_queue_async_present_enabled() {
    static const bool on = [] { const char* e = std::getenv("PSPRECOMP_ASYNC_PRESENT"); return e && e[0] && e[0] != '0'; }();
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
    g_work_cv.notify_one();
    psp_prof::seq("post-async-end");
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
    g_work_cv.notify_one();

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
// The list tag (seq) of the frame a rollback interrupted (rollback.cpp sets it after the re-simulation, 0 = none). That frame's list was built before the
// rollback and is enqueued after it (the game enqueues a frame's list in the next pass, the rollback runs at that pass's start); the undo and the re-simulated
// passes changed what it draws (the matrices and sublists it uses went back to the rollback point and the re-simulation did not build them again), so it
// showed the fighters and the camera at the frame the rollback went back to: one drawn frame jumped 2-4 frames back after every rollback (10 Dec, 90 fps
// trace: fighter 0.46 m back, camera 0.25 m). It now runs for its state only like a re-simulated list; it draws nothing, so the present check
// (psp_ge_draw.cpp, g_rb_window) shows the frame before once more instead. PSPRECOMP_ROLLBACK_DRAW_STALE=1: drawn as before.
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
    entry.enq_epoch = g_ge_restore_epoch.load();
    // A list a rollback's re-simulated frame submits (10 Dec). The re-simulation runs the frames' draw tasks too (their state is game state) but not
    // the frame end, so each re-simulated frame's list went into the frame being built: the frame after a rollback drew the scene 2-8 times
    // (11650 3D draws instead of ~2300, the HUD as often), the older copies on top, so fighters and camera jumped back for a frame, and the
    // present check then held the next 4 frames (they had 'lost' 80 % of the draws). Such a list now runs for its state only (matrices,
    // vertex / index pointers, transfers, signals) and draws nothing. PSPRECOMP_ROLLBACK_DRAW_RESIM=1: drawn as before.
    static const bool draw_resim = std::getenv("PSPRECOMP_ROLLBACK_DRAW_RESIM") && std::getenv("PSPRECOMP_ROLLBACK_DRAW_RESIM")[0] == '1';
    entry.resim = g_ge_resim.load() && !draw_resim;
    if (!g_ge_resim.load() && g_ge_stale_seq.load() != 0) {
        static const bool draw_stale = std::getenv("PSPRECOMP_ROLLBACK_DRAW_STALE") && std::getenv("PSPRECOMP_ROLLBACK_DRAW_STALE")[0] == '1';
        const uint32_t sseq = g_ge_stale_seq.exchange(0);
        if (sseq == entry.ip_tag.seq && !draw_stale && !draw_resim) {
            entry.resim = true;
            if (const uint64_t d = ++g_ge_stale_dropped; (d & (d - 1)) == 0) std::fprintf(stderr, "[ROLLBACK] %llu lists built before a rollback ran for their state only (list tag %u)\n", (unsigned long long)d, sseq);
        }
    }
    static const bool iptrace2 = [] { const char* e = std::getenv("PSPRECOMP_INTERP_TRACE"); return e && std::atoi(e) >= 2; }();
    if (iptrace2) std::fprintf(stderr, "[IPQ] enqueue uid %d list %08X stall %08X tag seq %u rec %d resim %d%s\n", uid, list_addr, stall_addr, entry.ip_tag.seq, entry.ip_tag.record ? 1 : 0, g_ge_resim.load() ? 1 : 0, entry.resim && !g_ge_resim.load() ? " (stale: state only)" : "");

    { static uint32_t n = 0; g_enq_hist[n % 16][0] = uid; g_enq_hist[n % 16][1] = list_addr; g_enq_hist[n % 16][2] = stall_addr; g_enq_hist[n % 16][3] = g_ge_restore_epoch.load() * 2 + (g_ge_resim.load() ? 1 : 0); n++; g_enq_n = n; }
    g_ge_queue.push_back(entry);
    g_lists_since_present++;

    g_render_cv.notify_one();
    g_work_cv.notify_one();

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
            g_work_cv.notify_one();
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
int render_queue_draw_sync(int mode) {
    psp_prof::seq("drawsync-begin", mode);
    struct SeqEnd { ~SeqEnd() { psp_prof::seq("drawsync-end"); } } seq_end_;
    psp_perfline::GtScope pf_wait(psp_perfline::GW_DRAWSYNC);
    // Yield first (no mutex held) so the render thread can process lists
    // before this thread blocks waiting for them to complete.
    sched_yield_point();

    std::unique_lock<std::mutex> lock(g_render_mutex);

    if (mode == 0) {
        // Blocking: wait until all GE lists are drained. Safety valve: 500 ms without any progress of the GE (a stalled list with no further
        // UpdateStallAddr, a lost list) gives up. A GE that is still working (inside a list, or finished lists since the last slice: a battle with
        // many fighters on a slow machine takes more than 500 ms per frame) is waited for, up to 30 s: giving up early let the game free and
        // reuse model / effect memory that a running list still read ("Unknown cmd", "Hit command limit" without END, a GE fault in 10-player
        // 3 v 3 battles). PSPRECOMP_GE_SYNC_OLD=1: the old fixed 500 ms.
        static const bool old_sync = std::getenv("PSPRECOMP_GE_SYNC_OLD") != nullptr;
        const auto t0 = std::chrono::steady_clock::now();
        uint64_t seen = g_ge_activity.load();
        bool drained = false;
        for (;;) {
            drained = g_ge_done_cv.wait_for(lock, std::chrono::milliseconds(500),
                [] { return g_ge_queue.empty() || g_should_exit.load(); });
            if (drained || old_sync) break;
            const uint64_t now_act = g_ge_activity.load();
            const bool progress = g_ge_busy.load() || now_act != seen;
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

int render_queue_wait_caught_up(int timeout_ms) {
    psp_perfline::GtScope pf_wait(psp_perfline::GW_DRAWSYNC);
    const auto t0 = std::chrono::steady_clock::now();
    uint64_t seen_act = g_ge_activity.load();
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_render_mutex);
            bool caught_up = true;
            for (const auto& e : g_ge_queue) if (!e.stalled) { caught_up = false; break; }
            if (caught_up || g_should_exit.load())
                return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
            g_work_cv.notify_one();
        }
        // A GE that is still working (inside a list, or lists finished since the last check) is waited for beyond timeout_ms (up to 30 s
        // in all): a 3 s limit let a rebuild free model memory under a running list on a slow machine. PSPRECOMP_GE_SYNC_OLD=1: the plain limit.
        static const bool old_sync = std::getenv("PSPRECOMP_GE_SYNC_OLD") != nullptr;
        const auto el = std::chrono::steady_clock::now() - t0;
        if (el >= std::chrono::milliseconds(timeout_ms)) {
            const uint64_t act = g_ge_activity.load();
            if (old_sync || el >= std::chrono::seconds(30) || !(g_ge_busy.load() || act != seen_act)) return -1;
            seen_act = act;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

// diagnostic (12 Dec, rollback GE garbage): one line per queued GE list (uid, list, pc, stall, stalled, state-only), for the rollback's per-pass check.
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

// ---------------------------------------------------------------------------
// render_queue_process -- main thread: drain both paths
// ---------------------------------------------------------------------------
void render_queue_process() {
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
                    // A pass that drew nothing (the game skips its drawing while the GE is busy, which it is right after a long pass such as a rollback) still swaps the frame
                    // buffers: the frame buffer shown is then the one a queued list is still drawing into (stage and effects, no fighters or HUD: one frame of flash). Not shown;
                    // the previous frame stays and the next present shows the finished one. PSPRECOMP_PRESENT_PARTIAL=1: always present.
                    static const bool partial_ok = std::getenv("PSPRECOMP_PRESENT_PARTIAL") != nullptr;
                    bool busy = false;
                    if (g_render_req.no_list && !partial_ok && g_ge_restore_epoch.load() > 0)   // (rollback sessions only: a restore has run)
                        for (const auto& e : g_ge_queue) if (!e.stalled) { busy = true; break; }
                    if (busy) { g_present_dropped++; break; }
                    psp_perfline::RtScope pf_present(psp_perfline::RT_PRESENT);
                    psp_spike::Scope pf_spk_(psp_spike::P_PRESENT);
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

        // Test aid PSPRECOMP_GE_SLOW="<ms>:<every>": sleep <ms> after every <every>-th list (a slow GE, to reproduce what a 10-player battle does to DrawSync)
        static int slow_ms = 0, slow_every = 1; static bool slow_init = false;
        if (!slow_init) { slow_init = true; if (const char* e = std::getenv("PSPRECOMP_GE_SLOW")) { std::sscanf(e, "%d:%d", &slow_ms, &slow_every); if (slow_every < 1) slow_every = 1; } }
        static int slow_n = 0;
        g_ge_busy.store(true);
        for (auto& entry : to_process) {
            psp_prof::seq("list-begin", entry.uid);
            ge_interp_list_tag(entry.ip_tag);
            GeListResult result;
            {
                psp_perfline::RtScope pf_list(psp_perfline::RT_LIST);
                psp_spike::Scope pf_spk_(psp_spike::P_GE); psp_spike::count_list();
                g_ge_skip_draws = entry.resim;
                g_ge_cur_list_info[0] = static_cast<uint32_t>(entry.uid); g_ge_cur_list_info[1] = entry.enq_epoch; g_ge_cur_list_info[2] = g_ge_restore_epoch.load(); g_ge_cur_list_info[3] = (entry.resim ? 1u : 0u) | (g_ge_resim.load() ? 2u : 0u);
                result = ge_process_display_list(
                    entry.rdram,
                    entry.current_pc,
                    entry.stall_addr);
                g_ge_skip_draws = false;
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
                static const char* gate = std::getenv("PSPRECOMP_GE_SLOW_FILE");
                if (!gate || std::filesystem::exists(gate)) std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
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

        // Notify any thread blocked in render_queue_draw_sync.
        // NOTE: the GE finish callback is NOT fired here. On real PSP the
        // finish callback fires per-list at the FINISH command, which is
        // exactly what psp_ge.cpp's GE_CMD_FINISH path does. Firing it
        // again at queue-drain time was a mistimed double-fire (issue #10).
        if (g_ge_queue.empty()) {
            g_ge_done_cv.notify_all();
        }
    } else if (g_should_exit.load() && !g_ge_queue.empty()) {
        g_ge_queue.clear();
        g_ge_done_cv.notify_all();
    }
}

// ---------------------------------------------------------------------------
// render_queue_wait_for_work -- main thread idle wait (<= timeout_ms)
// ---------------------------------------------------------------------------
void render_queue_wait_for_work(int timeout_ms) {
    std::unique_lock<std::mutex> lock(g_render_mutex);
    g_work_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [] {
        if (g_render_req.pending || g_should_exit.load()) return true;
        for (const auto& e : g_ge_queue)
            if (!e.stalled) return true;
        return false;
    });
}
