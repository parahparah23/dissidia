#pragma once
#include <chrono>
#include <cstdint>
#include "psp_ge_draw.h"   // GeInterpTag

/// Render request types for the GL-on-main-thread queue.
/// Phase 5 fills in actual GL dispatch for each type.
enum class RenderRequestType : int {
    None = 0,
    DisplayList = 1,   // Phase 5: process single display list
    AllLists = 2,      // Phase 5: process all pending display lists
    FramePresent = 3,  // Phase 5: present framebuffer to window
};

/// Single render request slot (used for FramePresent blocking path).
/// Game thread fills a local RenderRequest, render_queue_post copies it
/// into the global slot and blocks until the main thread completes it.
struct RenderRequest {
    RenderRequestType type = RenderRequestType::None;
    bool pending = false;
    bool done = false;
    uint8_t* rdram = nullptr;
    // Display list fields
    int list_idx = -1;
    uint32_t list_addr = 0;
    uint32_t stall_addr = 0;
    // Frame present fields (Phase 5 extends)
    uint32_t fb_addr = 0;
    uint32_t fb_stride = 0;
    uint32_t fb_format = 0;
    bool no_list = false;   // FramePresent: no display list was enqueued since the previous present (a pass that skipped its drawing)
};
// Split screen in one game: the game module says, before a frame's display lists are queued, which of n views they draw (n = 0: no split).
// Each list keeps it (a frame is shown one or two frames after it is built), and so does the buffer it draws into: the present puts that
// buffer into its view's cell of the window and shows the window after the last view.
void psp_split_set(int n, int view);
void psp_split_get(int* n, int* view);

/// Pending GE display list in the non-blocking FIFO queue.
/// sceGeListEnQueue pushes these; render_queue_process drains them on the
/// main thread where GL calls are safe.
struct GePendingList {
    int uid = 0;
    uint32_t list_addr = 0;
    uint32_t stall_addr = 0;
    uint32_t current_pc = 0;   // Where we left off (for stall-resume)
    uint8_t* rdram = nullptr;
    bool processed = false;
    bool stalled = false;      // True if hit stall, waiting for update
    bool begun = false;        // True if ge_draw_begin_list was called
    GeInterpTag ip_tag;        // frame interpolation tag captured at enqueue (ge_interp_set_frame, psp_ge_draw.h)
    float fov_k = 0.f;         // ge_fov_scale at enqueue
    bool resim = false;        // enqueued while a rollback re-simulated frames (g_ge_resim): run for its state, draw nothing
    uint32_t hud_mark = 0;     // where the HUD begins in this list (ge_draw_set_hud_mark), 0 = none
    std::chrono::steady_clock::time_point enq_at;   // when it was enqueued (render_queue_list_ms)
    uint32_t enq_epoch = 0;    // g_ge_restore_epoch at enqueue (diagnostic: a list run after a later restore)
    bool flip = false;         // frame replay: the page flip before this list (render_queue_flip)
    uint32_t flip_fb = 0, flip_stride = 0, flip_format = 0;
    std::chrono::steady_clock::time_point tick{};   // frame replay: when the game frame that built it began ...
    double tick_ms = 0;                             // ... and how long that frame lasts
    int split_n = 0, split_view = 0;   // psp_split_get at enqueue: the split-screen view it draws
};

/// Game thread side: post FramePresent request and block until main thread
/// completes it. Uses unbounded condvar wait intentionally -- the game
/// thread MUST block until GL work completes. The safety valve is
/// g_should_exit (checked in the wait predicate), not a timeout.
void render_queue_post(RenderRequest& req);

/// Frame pipelining (prototype, PSPRECOMP_ASYNC_PRESENT=1): like render_queue_post, but returns once the request is
/// queued, so the next frame's logic runs during the present. Order is kept: the slot is taken before any later GE
/// list, and a second request waits until it is free.
void render_queue_post_async(RenderRequest& req);
bool render_queue_async_present_enabled();
/// Frame replay (psp_replay.h): a page flip that nobody waits for; it goes with the next display list.
void render_queue_flip(RenderRequest& req);

/// Non-blocking GE list enqueue. Returns a list UID immediately.
/// The game thread can continue CPU work after this call.
/// The main thread will process the list via render_queue_process().
int render_queue_enqueue_ge_list(
    uint8_t* rdram, uint32_t list_addr, uint32_t stall_addr);

/// Synchronize with GE list processing.
/// mode=0: block until ALL pending GE lists are processed (returns 0).
/// mode=1: poll -- returns 0 if all done, 1 if still processing.
int render_queue_draw_sync(int mode);

/// Update the stall address of an already-enqueued list.
/// Called from sceGeListUpdateStallAddr to advance the stall.
int render_queue_update_stall(int uid, uint32_t new_stall);

/// Returns true if no pending GE lists in the queue.
bool render_queue_all_ge_done();

/// Waits (at most timeout_ms) until the GE has caught up with the game: every queued list is finished or stalled at its
/// stall address. Unlike DrawSync it does not need the open list to end. Returns the milliseconds waited, or -1 on
/// timeout.
int render_queue_wait_caught_up(int timeout_ms);
double render_queue_list_ms();   // the last drawn list: from its enqueue until it was done
double render_queue_idle_ms();   // when the GE last had nothing left to run (steady clock)

/// Returns true if there are pending GE lists waiting to be processed.
bool render_queue_has_pending_ge();

/// Main thread side: process pending FramePresent request (blocking path)
/// AND drain ALL pending GE lists from the FIFO (non-blocking path).
/// Returns immediately if nothing is pending.
void render_queue_process();

/// Main-thread idle wait: returns as soon as a list/present is posted or the window has an event, or at `until`.
void render_queue_wait_for_work(std::chrono::steady_clock::time_point until);
extern std::chrono::steady_clock::time_point g_render_awake_until;   // until then wait by looking again and again instead of sleeping (psp_frame_hint.h; render thread only)
extern int64_t g_render_awake_ns;     // time spent on that
