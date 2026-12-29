// GL-on-Vulkan layer core: frames in flight, command recording, barriers, render passes, pipelines, descriptors, draws.
#include "psp_par_copy.h"
#include "psp_spike.h"
#include "psp_env_hot.h"
#include "vkgl.h"
#include "vkgl_internal.h"
#include "../../include/psp_mem_report.h"
#include "vkgl_memfit.h"
#include "vkgl_record.h"
#include "psp_vr.h"
#ifdef PSPRECOMP_OPENXR
#include "psp_xr.h"
#endif
#include "../../include/psp_perfline.h"
#include "../../include/psp_post.h"
#include "../../include/psp_startup.h"
#include "psp_vk_rt.h"
#include "psp_present_sync.h"
#include "psp_fg_logic.h"   // fg_screen_hz
#include "../../include/psp_rt.h"
#include <SDL.h>
#include <SDL_vulkan.h>
#include <algorithm>
#include <array>
#include <thread>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif
#include <atomic>
#include <unordered_set>
#include <unordered_map>
#include <sstream>
#include <string>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <utility>

namespace vkgl {

using namespace pspvk;

// ------------------------------------------------------------------------------------------------------------------
// Globals
// ------------------------------------------------------------------------------------------------------------------

// A piece of a recording's uniform memory. A take's piece also holds the jobs that rewrite its matrices before each play.
struct UboChunk {
    Buffer b, jobs;
    VkDescriptorSet set0 = VK_NULL_HANDLE, cset = VK_NULL_HANDLE;
    uint32_t njobs = 0;
    bool eyes = false;   // some of the jobs take from the table of the eyes
};

struct Frame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer main = VK_NULL_HANDLE, upload = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> cbs;    // every command buffer allocated from `pool`; handed out again after each pool reset (never allocate per submission: they are not freed by a reset)
    size_t cb_next = 0;
    bool main_open = false, upload_open = false;
    VkFence fence = VK_NULL_HANDLE;
    bool fence_pending = false;
    VkSemaphore acquire_sem = VK_NULL_HANDLE;
    Buffer idx;                          // indices of joined strips (join_segments)
    size_t idx_off = 0;
    std::vector<UboChunk> ubos;          // uniform memory, in pieces: a frame that needs more gets another one
    size_t ubo_idx = 0, ubo_off = 0;
    Buffer stage;                        // staging ring; what does not fit gets a buffer of its own, and the ring grows at the next begin
    size_t stage_off = 0, stage_over = 0;
    int stage_quiet = 0;                 // begins in a row that used little of the ring
    uint64_t stream = 0;                 // unique per recording (Program::upload_epoch)
    std::vector<VkCommandBuffer> seq;    // closed command buffers of the current submission, in order (playing a take splits `main`)
    VkQueryPool pp = VK_NULL_HANDLE;     // PSPRECOMP_VK_PASSPROF: boundary stamps between render passes / other work
    std::vector<std::string> pp_labels;  // label of the segment that starts at each stamp
    VkQueryPool ts = VK_NULL_HANDLE;     // one timestamp pair per submission (kTsPairs)
    int ts_pairs = 0;                    // pairs written this frame
    bool ts_open = false;                // the current main command buffer has its begin stamp
    std::vector<VkDescriptorPool> pools;
    size_t pool_idx = 0;
    std::unordered_map<uint64_t, VkDescriptorSet> tex_sets;
    std::vector<std::function<void()>> deferred;
    int ab = -1;                         // PSPRECOMP_VK_AB: the state it was drawn in, -1 = not counted
    uint64_t end_serial = 0;             // last submission serial of the frame (valid once its fence is pending)
};

// What a take does with one image (see "Takes"). u: its uploads (run once, before the first play); t: its drawing (run by every play).
struct TakeImg {
    ImgCell* cell = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkImageAspectFlags aspect = 0;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    int levels = 1, w = 0, h = 0;
    bool in_u = false, in_t = false;
    VkImageLayout u_first = VK_IMAGE_LAYOUT_UNDEFINED, u_now = VK_IMAGE_LAYOUT_UNDEFINED, t_first = VK_IMAGE_LAYOUT_UNDEFINED, t_now = VK_IMAGE_LAYOUT_UNDEFINED;
    bool loaded = false, written = false;   // its old contents are used / it is drawn into
    bool before = false, after = false;     // by a take of its group that is played before / after it, too (take_group)
    Img keep;                               // used and then overwritten: the contents before the first play, put back before every later one
};
struct Take : Frame {
    uint64_t id = 0;
    bool closed = false, played = false, dead = false, grouped = false;
    VkCommandBuffer u = VK_NULL_HANDLE, t = VK_NULL_HANDLE;
    float blend_t = 1.f;                 // the blend its uniform memory holds now ...
    bool turned = false; TakeTurn turn;  // ... and the late turn
    uint64_t last_serial = 0;            // newest submission that plays it, or that may use something on its `deferred` list
    std::vector<TakeImg> imgs;
    struct Vtx { VkBuffer dst, srcb; VkDescriptorSet set; struct { uint32_t dst, src, n, stride, fmask, umask; float t; } pc; };
    std::vector<Vtx> vtx;                // vertices that are blended before each play (take_vertices) ...
    Buffer vsrc;                         // ... their words at both ends of the blend
    size_t vsrc_used = 0;                // (words)
    std::vector<Buffer> vsrc_full;       // the ones before it, which were too small
    VkDescriptorPool vpool = VK_NULL_HANDLE;
    RtAccel rt; VkDescriptorSet rt_set = VK_NULL_HANDLE; uint32_t rt_gen = 0;   // the ray-traced scene of this take, blended with the vertices and built before a play
    struct Mover { VkPipeline pipe; VkBuffer vb[3], ib; uint32_t block, first, n; int32_t base; VkIndexType type; int slot; const Program* prog; uint32_t of; float cam[3]; };
    float depth_at[2] = {0, 1};          // ... what the scene's nearest and farthest point have in its depth buffer (the game's is the other way round)
    std::vector<Mover> movers;           // space warp: what moved since the previous game frame (note_mover) ...
    Buffer moves; VkDescriptorSet moves_set = VK_NULL_HANDLE; size_t moves_used = 0;   // ... and its matrices then and now
    bool rt_used = false, rt_moves = false; float rt_t = -1.f;                  // ... it has one / something in it moves / the blend it is built for
    TakeInfo info;
};

// The render pass and the bound state of the recording in progress.
struct PassState {
    bool pass_active = false;
    GLuint pass_fbo = 0;
    int pass_ncolor = 1;
    bool pass_has_depth = false;
    VkRenderPass pass_rp = VK_NULL_HANDLE;
    int pass_w = 0, pass_h = 0;
    VkPipeline bound_pipe = VK_NULL_HANDLE;
    int cache_vp[4] = {-1, -1, -1, -1}, cache_sc[4] = {-1, -1, -1, -1};
    double cache_dr[2] = {-1, -1};
    float cache_bc[4] = {-1, -1, -1, -1};
    int cache_st[3] = {-1, -1, -1};
    VkBuffer cache_vb[kMaxAttribs] = {};
    bool idx_bound = false;
    uint32_t cache_ubo_off = ~0u;
    VkDescriptorSet cache_set0 = VK_NULL_HANDLE, cache_set1 = VK_NULL_HANDLE;
};

struct Globals : PassState {
    Context ctx;
    SDL_Window* window = nullptr;
    int vsync = 0;
    VkDevice dev = VK_NULL_HANDLE;
    VmaAllocator vma = nullptr;
    Frame frames[kFrames];
    std::vector<VkSemaphore> render_sems;   // one per swapchain image (a semaphore may still be in use by the presentation engine)
    int cur = 0;
    uint64_t serial = 1;                 // current submission serial
    uint64_t stream_next = 0;            // numbers the recordings (Frame::stream)
    uint64_t completed_serial = 0;       // every submission up to this serial has finished on the GPU
    uint64_t next_gen = 1;
    // object tables
    TexTable tex;
    std::vector<std::unique_ptr<Buffer>> buf;
    std::vector<std::unique_ptr<Fbo>> fbo;
    std::vector<std::unique_ptr<Rbo>> rbo;
    std::vector<std::unique_ptr<Vao>> vao;
    std::vector<std::unique_ptr<Sampler>> smp;
    std::vector<std::unique_ptr<Shader>> shd;
    std::vector<std::unique_ptr<Program>> prg;
    GLState st;
    // default framebuffer (FBO 0) = an offscreen image in GL orientation, flipped into the swapchain on swap
    Img fb0_color, fb0_depth;
    Fbo fb0;
    int fb0_w = 0, fb0_h = 0;
    // pipeline objects
    VkDescriptorSetLayout set0_layout = VK_NULL_HANDLE, set1_layout = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout = VK_NULL_HANDLE;
    VkDescriptorPool set0_pool = VK_NULL_HANDLE;
    VkPipelineCache pipe_cache = VK_NULL_HANDLE;
    std::unordered_map<PipeKey, VkPipeline, PipeKeyHash> pipelines;
    std::unordered_map<uint64_t, VkRenderPass> render_passes;
    // Pipeline warm-up (see "Pipeline cache" below): which formats a render pass has, the pipelines built ahead of play, and the list of pipelines the game has asked for
    std::unordered_map<VkRenderPass, std::array<VkFormat, 3>> rp_fmt;
    std::unordered_set<VkRenderPass> rate_passes;   // those with a shading rate image
    std::unordered_map<PipeKey, VkPipeline, PipeKeyHash> pre_pipes;
    std::unordered_set<std::string> rec_seen;
    std::vector<std::string> rec_new;
    std::vector<std::string> rec_loaded; // the records of earlier runs, one of each (pipe_cache_init)
    bool cache_loaded = false;           // the driver accepted a saved pipeline cache: the warm-up runs beside the game
    std::atomic<bool> cache_dirty{false}; // the warm-up built pipelines: save the cache even if play asks for nothing new
    std::thread rt_warm_thread;          // RtAccel::warm_driver, then reserve() on rt[]: joined before the first scene
    std::thread spare_thread;            // spare_memory
    uint32_t rt_sizes[4] = {};           // the largest scene of earlier runs (rt_sizes_load)
    std::thread warm_thread;             // background warm-up; pre_pipes is shared with it under pre_mutex
    std::mutex pre_mutex;
    std::atomic<bool> warm_stop{false};
    std::string pipe_tag;                // hex of the device's pipelineCacheUUID: names the pipeline cache and record files
    bool pipe_rec_on = true;
    std::unordered_map<uint64_t, VkSampler> samplers;
    VkFormat depth_fmt = VK_FORMAT_D32_SFLOAT_S8_UINT;
    Img dummy;                           // 1x1 white
    Img snap;                            // scratch copy of a render target a draw samples from (feedback)
    int snap_idle = 0;                   // frames since its last use
    uint64_t feedback_draws = 0;
    uint64_t clears_folded = 0, passes = 0;   // glClear turned into a load op / render passes begun
    uint64_t joined_strips = 0, joined_draws = 0;   // join_segments
    uint64_t conflict_copies = 0, conflict_bytes = 0;   // buffer stores copied because a write overlapped unfinished reads
    double gpu_ms_sum = 0; uint64_t gpu_ms_n = 0;
    double dr_gpu_sum = 0; uint64_t dr_gpu_n = 0;                       // dynamic resolution's (core_take_gpu_ms)
    double gpu_total = 0;                                              // never reset (core_gpu_total_ms)
    double ov_gpu_sum = 0; uint64_t ov_gpu_n = 0;                       // the overlay's own GPU-time window (core_take_perf)
    std::unordered_map<std::string, std::pair<double, uint64_t>> ov_pp;  // pass label -> (ms, count) for the overlay
    std::atomic<bool> want_prof{false};                                    // overlay on: record the per-pass profile
    bool passprof = false, passprof_env = false;
    std::unordered_map<std::string, std::pair<double, uint64_t>> pp_acc;   // label -> (ms, count) since the last stats line
    double t_submit = 0, t_draw = 0, t_wait = 0, t_upload = 0;   // CPU seconds spent in each since the last stats line
    uint64_t n_submit = 0;
    float ts_period = 1.0f;
    bool no_present = false;
    VkRenderPass xr_pass = VK_NULL_HANDLE; VkPipeline xr_pipe = VK_NULL_HANDLE;   // headset: draws a picture the right way up into the OpenXR image
    std::unordered_map<VkImage, std::pair<VkImageView, VkFramebuffer>> xr_targets[5];   // by psp_xr::Layer: its OpenXR images
    unsigned xr_hud_parts = 0;
    // Space warp (xr_motion): how the world was seen in the picture about to be shown and in the one shown before
    struct Seen { bool ok = false; uint64_t take = 0; float t = 0; double world[2][16]; float view[16]; std::vector<uint8_t> scene; };
    struct Warp {
        Seen now, was; GLuint depth_rb = 0;
        VkRenderPass pass = VK_NULL_HANDLE; VkPipelineLayout lay = VK_NULL_HANDLE; VkPipeline stage = VK_NULL_HANDLE; VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
        std::unordered_map<PipeKey, VkPipeline, PipeKeyHash> pipes; std::map<std::pair<VkImage, VkImage>, VkFramebuffer> fbs; std::unordered_map<VkImage, VkImageView> views;
        int state = 0; Img test[2];
    } warp;
    bool xr_panel = false;            // something was drawn on the panel (framebuffer 0) since the last present
    GLuint xr_scene = 0, xr_hud = 0;  // set_xr_scene, set_xr_hud
    bool xr_hud_keep = false;            // keep_xr_hud
    GLuint xr_mirror = 0, xr_hud_last = 0; unsigned xr_parts_last = 0;   // set_xr_mirror; the HUD of the last swap
    std::chrono::steady_clock::time_point xr_mirror_t{};
    int xr_mirror_slow = 0;           // mirror_present: pictures in a row that took too long
    float fov_at[2] = {};                // foveation: full sharpness up to the first, one colour per 2x2 pixels up to the second (tangent of the angle from the lens' middle), then per 4x4; 0 = off
    Img rate_map;                        // its shading rate image, for targets of rate_w x rate_h
    int rate_w = 0, rate_h = 0;
    bool fov_env = false, full_rate = false;   // PSPRECOMP_XR_FOVEATION is set; set_full_rate
    PFN_vkCreateRenderPass2KHR create_rp2 = nullptr;
    int ab_every = 0, ab = 1, ab_n = 0; std::string ab_what;  // PSPRECOMP_VK_AB
    double ab_gpu[2] = {}, ab_work[2] = {}; uint64_t ab_ng[2] = {}, ab_nw[2] = {};
    // timed presentation (present_timed / PSPRECOMP_PRESENT_TIMED=1): swap() queues a copy of fb0 for the presenter thread
    bool timed = false, timed_env = false, queued = false;
    bool present_keep = false;     // the swapchain stays as timed presentation needs it (core_present_keep)
    bool present_failed = false;   // timed presentation was turned off by a failure (core_present_failed)
    std::unique_ptr<Presenter> presenter;
    Img present_img[PresentQueue::kSlots];
    double next_due = 0, last_due = 0, next_wait_until = 0;
    bool next_real = true;
    bool multi_draw = false;             // VK_EXT_multi_draw enabled
    PFN_vkCmdDrawMultiEXT cmd_draw_multi = nullptr;
    Buffer dummy_vb;                     // (0,0,0,1) for disabled attributes
    uint32_t ubo_align = 256;
    // takes
    Take* take = nullptr;                // being recorded now (fr() is it)
    std::vector<std::unique_ptr<Take>> take_all;
    std::vector<Take*> take_free;
    std::deque<Take*> take_q;            // begun and not retired yet, oldest first
    uint64_t take_next = 1, take_lo = 1, take_done = 0;   // next id, oldest one not retired, newest one played
    uint64_t take_shown = 0;                              // take_view()
    unsigned take_unseen = 0;                             // played by take_catch_up
    int take_idle = 0;                   // frames since the last one was retired
    bool take_keep = false;              // a frame generation mode is picked: replay comes back, so nothing is given back
    int blend_state = 0;                 // the blend program: 0 not made yet, 1 ready, -1 not available
    VkDescriptorSetLayout blend_dsl = VK_NULL_HANDLE;
    VkPipelineLayout blend_pl = VK_NULL_HANDLE;
    VkPipeline blend_pipe = VK_NULL_HANDLE;
    int vtx_state = 0;                   // the same for vertices
    VkPipelineLayout vtx_pl = VK_NULL_HANDLE;
    VkPipeline vtx_pipe = VK_NULL_HANDLE;
    VkDescriptorPool blend_pool = VK_NULL_HANDLE;
    std::vector<VkImageMemoryBarrier> take_ib;
    uint64_t take_plays = 0, take_count = 0, take_breaks = 0, take_keeps = 0;
    uint64_t draws = 0;
    int draws_since_submit = 0;
    PipeKey last_key; VkPipeline last_pipe = VK_NULL_HANDLE; bool last_key_valid = false;
    bool warned_feedback = false, warned_mask = false;
    bool validation = false;
    // ray-queried shadows (PSPRECOMP_VK_RT=1): one acceleration structure + descriptor set 2 per frame in flight
    bool rt_on = false;
    RtAccel rt[kFrames];
    VkDescriptorSetLayout set2_layout = VK_NULL_HANDLE;
    VkDescriptorPool set2_pool = VK_NULL_HANDLE;
    VkDescriptorSet rt_set[kFrames] = {};
    VkAccelerationStructureKHR rt_set_tlas[kFrames] = {};
    VkBuffer rt_set_cols[kFrames] = {}, rt_set_fx_cols[kFrames] = {};
    uint32_t rt_set_gen[kFrames] = {};   // RtAccel::generation() the descriptors were written for (a freed handle can come back with the same value)
    bool rt_ready[kFrames] = {};
    int rt_at = 0;                      // the structure (rt[], rt_set[]) built last: the one a frame reads
    int rt_age = 0;                     // scenes since then that read it again (rt_set_scene)
    uint64_t rt_sig = 0;                // the scene it was built from
    bool rt_built_now = false;          // built in the frame being recorded
    bool rt_reused_now = false;         // that frame reads the structure of an earlier one
};
static constexpr int kTsPairs = 64;
static constexpr int kMaxChunks = 128;   // uniform memory pieces of all recordings together (and one per take for space warp)
static constexpr int kIdleFrames = 600;  // the memory of the takes and of the feedback copy goes back when nothing used it for so long
static bool g_narrow_sync = false;   // PSPRECOMP_VK_SYNC=narrow: barriers/dependencies limited to the stages the renderer really uses
#ifdef __ANDROID__
static int kSubmitEvery = 1 << 30;   // tiled GPUs: one render pass per target and frame; submit at the sync points only
#else
static int kSubmitEvery = 400;
#endif   // PSPRECOMP_VK_SUBMIT_EVERY (draws); 0 = only at swap/sync points
Globals* G = nullptr;
static Globals& g() { return *G; }
GLState& st() { return G->st; }

static void vkcheck(VkResult r, const char* what) {
    if (r != VK_SUCCESS) std::fprintf(stderr, "[VKGL] %s failed (VkResult %d)\n", what, (int)r);
}

bool PipeKey::operator==(const PipeKey& o) const { return std::memcmp(this, &o, sizeof(PipeKey)) == 0; }
size_t PipeKeyHash::operator()(const PipeKey& k) const {
    static_assert(sizeof(PipeKey) % 8 == 0 && std::has_unique_object_representations_v<PipeKey>, "PipeKey is hashed in 8-byte words, with no unnamed bytes in it");
    const uint64_t* p = (const uint64_t*)&k;
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (size_t i = 0; i < sizeof(PipeKey) / 8; i++) { h ^= p[i] + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); h *= 0xFF51AFD7ED558CCDull; }
    return (size_t)(h ^ (h >> 32));
}

// ------------------------------------------------------------------------------------------------------------------
// Frames, command buffers, deferred destruction
// ------------------------------------------------------------------------------------------------------------------

static Frame& nf() { return G->frames[G->cur]; }                                          // the normal stream's frame
static Frame& fr() { return G->take ? static_cast<Frame&>(*G->take) : nf(); }              // the recording in progress
static bool take_live(uint64_t id) { return id != 0 && id >= G->take_lo; }                  // may still be played, or its last play is not finished
// The draws of a pass are recorded by a helper thread (vkgl_record.h): the driver's part of a draw was a seventh of the render thread's time on the
// Quest 3. Anything else that needs a command buffer (main_cb, upload_cb, main_now) first has the draws before it finished.
// PSPRECOMP_VK_HELPER=0/1: off / on (default: on Android, where cores are slow and drivers do this work in the caller's thread).
static Recorder* rec() {
    static Recorder* const r = [] {
        const char* e = ENV_HOT("PSPRECOMP_VK_HELPER");
#ifdef __ANDROID__
        const bool on = !e || e[0] != '0';
#else
        const bool on = e && e[0] && e[0] != '0';
#endif
        if (!on) return static_cast<Recorder*>(nullptr);
        return new Recorder(true);   // (never freed: idle once the last frame is submitted)
    }();
    return r;
}
static void rec_drain() { if (Recorder* r = rec()) r->drain(); }
template <class F> static void cmd(F f, const void* extra = nullptr, size_t n = 0) { if (Recorder* r = rec()) r->put(f, extra, n); else f(extra); }
static VkCommandBuffer main_now() { rec_drain(); return fr().main; }
static constexpr int kPpMax = 256;
// Per-pass GPU profile: a stamp outside render passes whenever the kind of work changes; the time up to the next stamp is
// charged to `label`. Only with PSPRECOMP_VK_PASSPROF=1.
static void pp_mark(VkCommandBuffer cb, const std::string& label) {
    Frame& f = fr();
    if (!f.pp || !g().passprof || (int)f.pp_labels.size() >= kPpMax) return;
    if (!f.pp_labels.empty() && f.pp_labels.back() == label && label == "other") return;
    vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, f.pp, (uint32_t)f.pp_labels.size());
    f.pp_labels.push_back(label);
}
// The times of a recording the GPU has finished, into the sums of the log line (a take's own passes: "take: ", inside its "take").
static void pp_read(Frame& f, const char* pre) {
    if (f.pp && f.pp_labels.size() > 1) {
        uint64_t t[kPpMax];
        const uint32_t n = (uint32_t)f.pp_labels.size();
        if (vkGetQueryPoolResults(g().dev, f.pp, 0, n, sizeof(uint64_t) * n, t, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            for (uint32_t i = 0; i + 1 < n; i++) if (t[i + 1] >= t[i]) {
                const double ms = (double)(t[i + 1] - t[i]) * g().ts_period * 1e-6;
                const std::string l = pre + f.pp_labels[i];
                auto& a = g().pp_acc[l]; a.first += ms; a.second++;
                if (!*pre) { auto& o = g().ov_pp[l]; o.first += ms; o.second++; }   // (the overlay counts a take as a whole)
            }
    }
    f.pp_labels.clear();
}
// CPU timers for the [VKGL] line. Off unless asked for (PSPRECOMP_VK_CPU_TIMES=1, the pass profiler or the performance overlay):
// one per draw was two clock reads x ~3,400 draws a frame, 20% of the RP6 render thread (simpleperf: __kernel_clock_gettime).
static const bool g_cpu_times_env = ENV_HOT("PSPRECOMP_VK_CPU_TIMES") != nullptr;
struct Tmr {
    double* acc; std::chrono::steady_clock::time_point t0;
    explicit Tmr(double* a) : acc(g_cpu_times_env || g().passprof ? a : nullptr) { if (acc) t0 = std::chrono::steady_clock::now(); }
    ~Tmr() { if (acc) *acc += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }
};

// Run `f` once the GPU cannot use the object any more. used_by: the newest take that uses it (0 none, ~0 unknown: any of them may).
static void defer(std::function<void()> f, uint64_t used_by = ~0ull) {
    Globals& gl = *G;
    if (used_by && !gl.take_q.empty() && take_live(used_by)) {
        // A take that was played and dropped is never played again: this frame's list is late enough for what it used. Held by it, each frame's frees (ray tracing can have some in every frame)
        // moved its last_serial on, so after the last recording it was never retired and all of them piled up. PSPRECOMP_TAKE_HOLD_OLD=1: as before.
        static const bool old = ENV_HOT("PSPRECOMP_TAKE_HOLD_OLD") != nullptr;
        for (auto it = gl.take_q.rbegin(); it != gl.take_q.rend(); ++it) {   // the newest one that may still use it
            Take* k = *it;
            if (k->id > used_by || (!old && k->dead && k->closed && k->played)) continue;
            k->deferred.push_back(std::move(f));
            k->last_serial = std::max(k->last_serial, gl.serial);   // the normal stream may have used it too
            return;
        }
    }
    nf().deferred.push_back(std::move(f));
}

static VkCommandBuffer new_cb(Frame& f) {
    VkCommandBuffer cb;
    if (f.cb_next < f.cbs.size()) cb = f.cbs[f.cb_next++];
    else {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
        vkAllocateCommandBuffers(g().dev, &ai, &cb);
        f.cbs.push_back(cb); f.cb_next = f.cbs.size();
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = G->take == &f ? VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT : VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;   // a take is submitted again while its last play may still run
    vkBeginCommandBuffer(cb, &bi);
    return cb;
}
static bool g_untimed = false;   // the next main command buffer gets no GPU time stamps
static VkCommandBuffer main_cb() {
    rec_drain();
    Frame& f = fr();
    if (!f.main_open) {
        f.main = new_cb(f);
        f.main_open = true;
        if (f.pp && g().passprof && f.pp_labels.empty()) { vkCmdResetQueryPool(f.main, f.pp, 0, kPpMax); pp_mark(f.main, "other"); }
        if (f.ts && !f.ts_open && f.ts_pairs < kTsPairs && !g_untimed) {
            vkCmdResetQueryPool(f.main, f.ts, (uint32_t)f.ts_pairs * 2, 2);
            vkCmdWriteTimestamp(f.main, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, f.ts, (uint32_t)f.ts_pairs * 2);
            f.ts_open = true;
        }
    }
    return f.main;
}
static VkCommandBuffer upload_cb() { rec_drain(); /* (one command pool) */ Frame& f = fr(); if (!f.upload_open) { f.upload = new_cb(f); f.upload_open = true; } return f.upload; }

static void destroy_buffer_now(Buffer& b) {
    if (b.buf) vmaDestroyBuffer(g().vma, b.buf, b.alloc);
    b = Buffer{};
}
// Dynamic resolution (core_keep_images): getting memory for a large render target can take the driver over 10 ms, a visible hitch
// at every scale switch. So while it is on, the memory of deleted render targets is kept and new ones of any size are placed in
// it. Only targets the GPU is done with get here. Oldest first; over the limit they go.
static bool g_keep_images = false;
static std::vector<VmaAllocation> g_kept;
static constexpr VkDeviceSize kKeepBytes = VkDeviceSize(1024) << 20;
static VkDeviceSize alloc_size(VmaAllocation a) { VmaAllocationInfo i{}; vmaGetAllocationInfo(g().vma, a, &i); return i.size; }
static void free_img(Img& im);
static void destroy_img_now(Img& im) {
    if (g_keep_images && im.shared_mem && im.alloc) {
        g_kept.push_back(im.alloc);
        im.alloc = nullptr;   // free_img leaves the memory alone
        VkDeviceSize sum = 0;
        for (VmaAllocation k : g_kept) sum += alloc_size(k);
        while (sum > kKeepBytes) { sum -= alloc_size(g_kept.front()); vmaFreeMemory(g().vma, g_kept.front()); g_kept.erase(g_kept.begin()); }
    }
    free_img(im);
}
void core_keep_images(bool on) {
    g_keep_images = on;
    if (!on) { for (VmaAllocation k : g_kept) vmaFreeMemory(g().vma, k); g_kept.clear(); }
}
// A render target in the smallest kept memory that fits (a tiny one does not take a huge block), else in new memory with a quarter to spare (one 0.1x step up needs up to
// 21 % more). False: nothing made, the caller takes the normal way.
static bool create_shared_img(const VkImageCreateInfo& ii, Img& n) {
    if (vkCreateImage(g().dev, &ii, nullptr, &n.image) != VK_SUCCESS) { n.image = VK_NULL_HANDLE; return false; }
    VkMemoryRequirements rq{};
    vkGetImageMemoryRequirements(g().dev, n.image, &rq);
    std::vector<VkglKept> kept;
    for (VmaAllocation k : g_kept) {
        VmaAllocationInfo a{};
        vmaGetAllocationInfo(g().vma, k, &a);
        kept.push_back({a.size, a.offset, a.memoryType});
    }
    const int best = vkgl_best_fit(kept, rq.size, rq.alignment, rq.memoryTypeBits);
    if (best >= 0) { n.alloc = g_kept[size_t(best)]; g_kept.erase(g_kept.begin() + best); }
    else {
        rq.size += rq.size / 4;
        VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        if (vmaAllocateMemory(g().vma, &rq, &ai, &n.alloc, nullptr) != VK_SUCCESS) n.alloc = nullptr;
    }
    if (n.alloc && vmaBindImageMemory(g().vma, n.alloc, n.image) == VK_SUCCESS) { n.shared_mem = true; return true; }
    vmaDestroyImage(g().vma, n.image, n.alloc);
    n = Img{};
    return false;
}
static void free_img(Img& im) {
    if (im.att_view && im.att_view != im.view) vkDestroyImageView(g().dev, im.att_view, nullptr);
    if (im.view) vkDestroyImageView(g().dev, im.view, nullptr);
    if (im.image) vmaDestroyImage(g().vma, im.image, im.alloc);
    if (im.own) vkFreeMemory(g().dev, im.own, nullptr);
    delete im.cell;
    im = Img{};
}
static void defer_destroy(Img im) { if (im.valid()) defer([im]() mutable { destroy_img_now(im); }, im.cell->take); }
static void defer_destroy(Buffer b) { if (b.buf) defer([b]() mutable { destroy_buffer_now(b); }, b.take); }
// Large stores the GPU is done with, for the next glBufferData of that size (the vertex ring's wrap): new memory for one can take the driver milliseconds.
static std::vector<Buffer> g_spare_bufs;
constexpr size_t kSpareBytes = size_t(1) << 20, kSpareBufs = 4;
static void defer_spare(Buffer b) {
    if (b.size < kSpareBytes) { defer_destroy(b); return; }
    defer([b]() mutable {
        if (g_spare_bufs.size() >= kSpareBufs) { destroy_buffer_now(g_spare_bufs.front()); g_spare_bufs.erase(g_spare_bufs.begin()); }
        Buffer n; n.buf = b.buf; n.alloc = b.alloc; n.map = b.map; n.size = b.size;
        g_spare_bufs.push_back(n);
    });
}
static bool take_spare(Buffer& b, size_t size) {
    for (size_t i = 0; i < g_spare_bufs.size(); i++) if (g_spare_bufs[i].size == size) { b = g_spare_bufs[i]; g_spare_bufs.erase(g_spare_bufs.begin() + long(i)); return true; }
    return false;
}

// The memory types for what the CPU writes each frame. On a graphics card without resizable BAR the CPU reaches only a window of 256 MB of its memory, shared by all programs:
// once that is full, writes there crawl (a list took 60-300 ms instead of 3). Plain memory then. 0 = any type. PSPRECOMP_VK_SMALLBAR_OLD=1: the window, as before.
static uint32_t write_types() {
    static VkPhysicalDevice seen = VK_NULL_HANDLE; static uint32_t bits = 0;
    const VkPhysicalDevice dev = g().ctx.physical();
    if (dev != seen) {
        seen = dev;
        VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(dev, &p);
        VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(dev, &m);
        uint32_t plain = 0; VkDeviceSize window = 0;
        for (uint32_t i = 0; i < m.memoryTypeCount; i++) {
            const VkMemoryPropertyFlags f = m.memoryTypes[i].propertyFlags;
            if (!(f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) continue;
            if (f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) window = std::max(window, m.memoryHeaps[m.memoryTypes[i].heapIndex].size);
            else plain |= 1u << i;
        }
        const bool small = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU && window && window <= (VkDeviceSize(256) << 20) && plain && !ENV_HOT("PSPRECOMP_VK_SMALLBAR_OLD");
        if (window) std::fprintf(stderr, "[VK] the CPU reaches %llu MB of the card's memory: vertices and uploads in %s\n", (unsigned long long)(window >> 20), small ? "plain memory" : "that");
        bits = small ? plain : 0u;
    }
    return bits;
}

static bool alloc_buffer(Buffer& b, size_t size, VkBufferUsageFlags usage, bool cpu_read = false) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size ? size : 16; bi.usage = usage; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo ai{};
    ai.usage = cpu_read ? VMA_MEMORY_USAGE_GPU_TO_CPU : VMA_MEMORY_USAGE_CPU_TO_GPU;
    if (!cpu_read) { ai.memoryTypeBits = write_types(); ai.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT; }   // (writes are never flushed; phones also have a type that needs it)
    ai.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(g().vma, &bi, &ai, &b.buf, &b.alloc, &info) != VK_SUCCESS) { b = Buffer{}; return false; }
    b.map = info.pMappedData; b.size = bi.size;
    return true;
}

static void take_retire();

// Memory of a recording that starts over: its sets, uniform pieces and staging ring are free again. A ring that was too small grows
// (to at most 64 MB: a stage load), one that is far too big for what it does now shrinks after a while.
static constexpr size_t kStageMin = 2u << 20, kStageMax = 64u << 20;
static void recording_reset(Frame& f) {
    for (auto p : f.pools) vkResetDescriptorPool(g().dev, p, 0);
    f.pool_idx = 0;
    f.tex_sets.clear();
    f.ubo_idx = f.ubo_off = f.idx_off = 0;
    for (auto& c : f.ubos) c.njobs = 0, c.eyes = false;
    f.seq.clear();
    if (f.stage_over) {
        size_t want = std::max(f.stage.size, kStageMin);
        while (want < f.stage_off + f.stage_over && want < kStageMax) want *= 2;
        if (want > f.stage.size) destroy_buffer_now(f.stage), alloc_buffer(f.stage, want, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        f.stage_quiet = 0;
    } else if (f.stage.size > kStageMin && f.stage_off < f.stage.size / 8) {
        if (++f.stage_quiet >= 600) { const size_t want = std::max(kStageMin, f.stage.size / 4); destroy_buffer_now(f.stage); alloc_buffer(f.stage, want, VK_BUFFER_USAGE_TRANSFER_SRC_BIT); f.stage_quiet = 0; }
    } else f.stage_quiet = 0;
    f.stage_off = f.stage_over = 0;
    f.stream = ++g().stream_next;
}

static void frame_begin(int i) {
    g().rt_built_now = g().rt_reused_now = false;
    Frame& f = g().frames[i];
    if (f.fence_pending) {
        Tmr tw(&g().t_wait);
        psp_perfline::RtScope pf_fence(psp_perfline::RT_FENCE);
        vkWaitForFences(g().dev, 1, &f.fence, VK_TRUE, UINT64_MAX);
        vkResetFences(g().dev, 1, &f.fence);
        if (f.end_serial > g().completed_serial) g().completed_serial = f.end_serial;
        f.fence_pending = false;
    }
    if (f.ts && f.ts_pairs > 0) {
        uint64_t t[kTsPairs * 2];
        if (vkGetQueryPoolResults(g().dev, f.ts, 0, (uint32_t)f.ts_pairs * 2, sizeof t, t, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            double ns = 0;
            for (int i = 0; i < f.ts_pairs; i++) if (t[i * 2 + 1] >= t[i * 2]) ns += (double)(t[i * 2 + 1] - t[i * 2]);
            g().gpu_ms_sum += ns * g().ts_period * 1e-6;
            g().gpu_ms_n++;
            g().ov_gpu_sum += ns * g().ts_period * 1e-6;
            g().ov_gpu_n++;
            g().dr_gpu_sum += ns * g().ts_period * 1e-6;
            g().dr_gpu_n++;
            if (f.ab >= 0) { g().ab_gpu[f.ab] += ns * g().ts_period * 1e-6; g().ab_ng[f.ab]++; }
            g().gpu_total += ns * g().ts_period * 1e-6;
        }
    }
    pp_read(f, "");
    g().passprof = g().passprof_env || g().want_prof.load(std::memory_order_relaxed);
    if (!g().passprof) g().ov_pp.clear();
    f.ts_pairs = 0; f.ts_open = false;
    vkResetCommandPool(g().dev, f.pool, 0);
    f.cb_next = 0;
    f.main_open = f.upload_open = false;
    for (auto& d : f.deferred) d();
    f.deferred.clear();
    recording_reset(f);
    take_retire();
    static const bool each = std::getenv("PSPRECOMP_TEST_FREE_EACH_FRAME") != nullptr;   // test aid: something is freed in every frame, as with ray tracing on a slow graphics chip
    if (each) defer([] {});
}

// Submit everything recorded so far. wait: block until the GPU is done with it.
static void submit_now(VkSemaphore wait_sem, VkPipelineStageFlags wait_stage, VkSemaphore signal, VkFence fence_in, bool wait);
static const char* g_end_reason = "?";
static void end_pass();
static void take_break(const char* why);

static void submit_now(VkSemaphore wait_sem, VkPipelineStageFlags wait_stage, VkSemaphore signal, VkFence fence_in, bool wait) {
    if (g().take) take_break("submit");
    g_end_reason = "submit"; end_pass(); rec_drain();
    if (fr().main_open && g().passprof) pp_mark(fr().main, "other");
    Tmr tm(&g().t_submit); g().n_submit++;
    psp_perfline::RtScope pf_submit(psp_perfline::RT_SUBMIT);
    Frame& f = fr();
    std::vector<VkCommandBuffer>& cbs = f.seq;   // [uploads] [closed ones] [main]
    if (f.upload_open) { vkEndCommandBuffer(f.upload); cbs.insert(cbs.begin(), f.upload); f.upload_open = false; }
    if (f.main_open) {
        if (f.ts_open) { vkCmdWriteTimestamp(f.main, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, f.ts, (uint32_t)f.ts_pairs * 2 + 1); f.ts_pairs++; f.ts_open = false; }
        vkEndCommandBuffer(f.main); cbs.push_back(f.main); f.main_open = false;
    }
    const uint32_t n = (uint32_t)cbs.size();
    VkFence fence = fence_in;
    VkFence temp = VK_NULL_HANDLE;
    if (wait && !fence) { VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; vkCreateFence(g().dev, &fi, nullptr, &temp); fence = temp; }
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = n; si.pCommandBuffers = cbs.data();
    if (wait_sem) { si.waitSemaphoreCount = 1; si.pWaitSemaphores = &wait_sem; si.pWaitDstStageMask = &wait_stage; }
    if (signal) { si.signalSemaphoreCount = 1; si.pSignalSemaphores = &signal; }
    if (n || wait_sem || signal || fence) {
        std::lock_guard<std::mutex> lk(g().ctx.queue_mutex());
        vkcheck(vkQueueSubmit(g().ctx.queue(), 1, &si, fence), "vkQueueSubmit");
    }
    cbs.clear();
    g().serial++;
    g().bound_pipe = VK_NULL_HANDLE;
    g().draws_since_submit = 0;
    if (temp) { vkWaitForFences(g().dev, 1, &temp, VK_TRUE, UINT64_MAX); vkDestroyFence(g().dev, temp, nullptr); }
}

void flush() { submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, VK_NULL_HANDLE, false); }

bool wait_last_frame(uint32_t ms) {
    if (!G) return true;
    const Frame& f = G->frames[(G->cur + kFrames - 1) % kFrames];   // reset by frame_begin when its turn comes again
    if (!f.fence_pending) return true;
    Tmr tw(&G->t_wait);   // counted with the other waits for the GPU in the perf line and overlay
    psp_perfline::RtScope pf_fence(psp_perfline::RT_FENCE);
    return vkWaitForFences(G->dev, 1, &f.fence, VK_TRUE, ms * 1000000ull) == VK_SUCCESS;
}
void finish() { mirror_run(); submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, VK_NULL_HANDLE, true); g().completed_serial = g().serial - 1; }

// ------------------------------------------------------------------------------------------------------------------
// Formats
// ------------------------------------------------------------------------------------------------------------------

bool fmt_for_internal(GLenum ifmt, FmtInfo* o) {
    switch (ifmt) {
    case GL_RGBA8: case GL_RGBA: case GL_RGB8: case GL_RGB: *o = {VK_FORMAT_R8G8B8A8_UNORM, 4, false}; return true;
    case GL_R8: case GL_RED: *o = {VK_FORMAT_R8_UNORM, 1, false}; return true;
    case GL_RG8: case GL_RG: *o = {VK_FORMAT_R8G8_UNORM, 2, false}; return true;
    case GL_RGBA16F: *o = {VK_FORMAT_R16G16B16A16_SFLOAT, 8, false}; return true;
    case GL_R11F_G11F_B10F: *o = {VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4, false}; return true;
    case GL_RGBA32F: *o = {VK_FORMAT_R32G32B32A32_SFLOAT, 16, false}; return true;
    case GL_R16F: *o = {VK_FORMAT_R16_SFLOAT, 2, false}; return true;
    case GL_RG16F: *o = {VK_FORMAT_R16G16_SFLOAT, 4, false}; return true;
    case GL_R32F: *o = {VK_FORMAT_R32_SFLOAT, 4, false}; return true;
    case GL_DEPTH24_STENCIL8: case GL_DEPTH_STENCIL: *o = {g().depth_fmt, 4, true}; return true;
    default: return false;
    }
}

static int src_bpp(GLenum fmt, GLenum type) {
    int comps = fmt == GL_RGBA || fmt == GL_BGRA ? 4 : fmt == GL_RGB ? 3 : fmt == GL_RG ? 2 : 1;
    switch (type) {
    case GL_UNSIGNED_BYTE: return comps;
    case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: return comps * 2;
    case GL_FLOAT: return comps * 4;
    case GL_UNSIGNED_INT_8_8_8_8_REV: return 4;
    default: return comps;
    }
}

// ------------------------------------------------------------------------------------------------------------------
// Barriers and images
// ------------------------------------------------------------------------------------------------------------------

static void emit_barrier(VkCommandBuffer cb, const Img& im, VkImageLayout ol, VkImageLayout nl) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = ol == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = ol; b.newLayout = nl;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im.image;
    b.subresourceRange = {im.aspect, 0, (uint32_t)im.levels, 0, 1};
    VkPipelineStageFlags ss = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, ds = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (g_narrow_sync) {
        ss = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        ds = ss;
        b.srcAccessMask = ol == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : (VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }
    vkCmdPipelineBarrier(cb, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// The entry of an image in the take being recorded (made at its first use there).
static TakeImg& take_img(Img& im) {
    Take& k = *g().take;
    ImgCell& cl = *im.cell;
    if (cl.take != k.id) {
        cl.take = k.id; cl.take_ent = (uint32_t)k.imgs.size();
        TakeImg e;
        e.cell = im.cell; e.image = im.image; e.aspect = im.aspect; e.fmt = im.fmt; e.levels = im.levels; e.w = im.w; e.h = im.h;
        k.imgs.push_back(e);
    }
    return k.imgs[cl.take_ent];
}
static void take_catch_up(uint64_t id);
// Bring an image into layout `nl` for the next command of `cb`. A take does not know what the image will look like when it is played: its
// first use only notes the layout it needs (take_play_one brings the image there), later changes are recorded.
static void barrier(VkCommandBuffer cb, Img& im, VkImageLayout nl) {
    if (g().take) {
        TakeImg& e = take_img(im);
        const bool up = g().take->upload_open && cb == g().take->upload;
        bool& in = up ? e.in_u : e.in_t;
        VkImageLayout& first = up ? e.u_first : e.t_first;
        VkImageLayout& now = up ? e.u_now : e.t_now;
        if (!in) { in = true; first = now = nl; return; }
        if (now == nl && nl != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) return;   // two writes in a row still need the barrier
        emit_barrier(cb, im, now, nl);
        now = nl;
        return;
    }
    if (im.cell->layout == nl && nl != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) return;   // two writes in a row still need the barrier
    emit_barrier(cb, im, im.cell->layout, nl);
    im.cell->layout = nl;
}
// The image is used by the commands recorded so far (an upload can no longer run before them).
static bool used_here(const Img& im) {
    if (g().take) return im.cell->take == g().take->id && g().take->imgs[im.cell->take_ent].in_t;
    return im.cell->used_serial == g().serial;
}
static void mark_used(Img& im) { if (!g().take) im.cell->used_serial = g().serial; }
// In a take: what a command does with the contents of an image. What the take reads before it has written it, and writes later, has to be
// put back before the take is played again.
enum { kReads = 1, kWritesAll = 2, kWritesPart = 4 };
static void take_io(Img& im, int io) {
    if (!g().take) return;
    TakeImg& e = take_img(im);
    if ((io & (kReads | kWritesPart)) && !e.written) e.loaded = true;
    if (io & (kWritesAll | kWritesPart)) e.written = true;
}
// The normal stream is about to use an image that a take recorded before, and never played, still has to upload or draw.
static void normal_use(const Img& im) {
    if (im.cell->take <= g().take_done || g().take) return;
    if (g().take_shown && im.cell->view == g().take_shown) return;   // (it shows what that take drew, take_view)
    take_catch_up(im.cell->take);
}

pspvk::Context& core_context() { return g().ctx; }
uint64_t core_new_gen() { return g().next_gen++; }
void core_image_barrier(Img& im, VkImageLayout nl, uint32_t src_family, uint32_t dst_family) {
    g_end_reason = "share"; end_pass();
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = im.cell->layout; b.newLayout = nl;
    b.srcQueueFamilyIndex = src_family; b.dstQueueFamilyIndex = dst_family;
    b.image = im.image; b.subresourceRange = {im.aspect, 0, (uint32_t)im.levels, 0, 1};
    vkCmdPipelineBarrier(main_cb(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    im.cell->layout = nl; mark_used(im);
}

static bool create_img(Img& im, VkFormat fmt, int w, int h, int levels, VkImageUsageFlags usage, VkImageAspectFlags aspect, bool target = false, bool plain = false) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = fmt; ii.extent = {(uint32_t)w, (uint32_t)h, 1};
    ii.mipLevels = (uint32_t)levels; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL; ii.usage = usage; ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageCompressionControlEXT icc{VK_STRUCTURE_TYPE_IMAGE_COMPRESSION_CONTROL_EXT}; icc.flags = VK_IMAGE_COMPRESSION_DISABLED_EXT;
    if (plain) ii.pNext = &icc;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    Img n;
    // AMD's Windows driver prefers a memory block of its own for every image that can be a render target (all of ours can),
    // and VMA follows it: 4047 blocks in a match, at the driver's limit of 4096, and new textures failed (white). Small
    // images share blocks; the big ones (screen-size targets) keep what the driver prefers.
    static const bool own_old = std::getenv("PSPRECOMP_VK_OWNBLOCK_OLD") != nullptr;
    static const bool test_own = std::getenv("PSPRECOMP_VK_TEST_OWNBLOCK") != nullptr;   // test aid: as if this driver preferred it too
    if (!(target && g_keep_images && create_shared_img(ii, n))) {
        VkResult r = vkCreateImage(g().dev, &ii, nullptr, &n.image);
        if (r == VK_SUCCESS) {
            VkMemoryRequirements mr; vkGetImageMemoryRequirements(g().dev, n.image, &mr);
            if (!own_old && mr.size < (16u << 20)) r = vmaAllocateMemory(g().vma, &mr, &ai, &n.alloc, nullptr);
            else { if (test_own) ai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT; r = vmaAllocateMemoryForImage(g().vma, n.image, &ai, &n.alloc, nullptr); }
            if (r == VK_SUCCESS) r = vmaBindImageMemory(g().vma, n.alloc, n.image);
            if (r != VK_SUCCESS) vmaDestroyImage(g().vma, n.image, n.alloc);
        }
        if (r != VK_SUCCESS) { std::fprintf(stderr, "[VKGL] image %dx%d fmt %d failed (%d)\n", w, h, (int)fmt, (int)r); return false; }
    }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = n.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = fmt;
    const bool ds = (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0;
    vi.subresourceRange = {ds ? VK_IMAGE_ASPECT_DEPTH_BIT : aspect, 0, (uint32_t)levels, 0, 1};   // sampling view: depth only for D/S images
    if (vkCreateImageView(g().dev, &vi, nullptr, &n.view) != VK_SUCCESS) { vmaDestroyImage(g().vma, n.image, n.alloc); return false; }
    n.att_view = n.view;
    if (levels > 1 || ds) {
        vi.subresourceRange = {aspect, 0, 1, 0, 1};
        if (vkCreateImageView(g().dev, &vi, nullptr, &n.att_view) != VK_SUCCESS) n.att_view = n.view;
    }
    n.fmt = fmt; n.w = w; n.h = h; n.levels = levels; n.aspect = aspect; n.gen = g().next_gen++;
    n.cell = new ImgCell();
    im = n;
    return true;
}

static int mip_count(int w, int h) { int n = 1; while ((w | h) > 1) { w = std::max(1, w >> 1); h = std::max(1, h >> 1); n++; } return n; }
// The levels an image is made with: what GL_TEXTURE_MAX_LEVEL allows at that moment. A texture that never gets mip levels sets 0: a quarter less memory.
static int level_count(const Tex& t, int w, int h) { return 1 + std::max(0, std::min(mip_count(w, h) - 1, t.sp.max_level)); }

// ------------------------------------------------------------------------------------------------------------------
// Object tables
// ------------------------------------------------------------------------------------------------------------------

template <class T> static GLuint gen_obj(std::vector<std::unique_ptr<T>>& v) {
    if (v.empty()) v.emplace_back(nullptr);
    v.emplace_back(new T());
    return (GLuint)v.size() - 1;
}
template <class T> static T* get_obj(std::vector<std::unique_ptr<T>>& v, GLuint id) { return id > 0 && id < v.size() ? v[id].get() : nullptr; }

GLuint obj_gen_tex() { return g().tex.add(); }
static std::unordered_map<void*, size_t> g_site_made;   // textures made per caller since the last [VKMEM] line (the churn)
void obj_tex_site(GLuint id, void* site) { if (Tex* t = get_tex(id)) t->site = site; g_site_made[site]++; }
GLuint obj_gen_buf() { return gen_obj(g().buf); }
GLuint obj_gen_fbo() { return gen_obj(g().fbo); }
GLuint obj_gen_rbo() { return gen_obj(g().rbo); }
GLuint obj_gen_vao() { return gen_obj(g().vao); }
GLuint obj_gen_sampler() { return gen_obj(g().smp); }
GLuint obj_gen_shader(GLenum type) { GLuint id = gen_obj(g().shd); g().shd[id]->type = type; return id; }
GLuint obj_gen_program() { return gen_obj(g().prg); }
Tex* get_tex(GLuint i) { return g().tex.get(i); }
Buffer* get_buf(GLuint i) { return get_obj(g().buf, i); }
Fbo* get_fbo(GLuint i) { return get_obj(g().fbo, i); }
Rbo* get_rbo(GLuint i) { return get_obj(g().rbo, i); }
Vao* get_vao(GLuint i) { return get_obj(g().vao, i); }
Sampler* get_sampler(GLuint i) { return get_obj(g().smp, i); }
Shader* get_shader(GLuint i) { return get_obj(g().shd, i); }
Program* get_prog(GLuint i) { return get_obj(g().prg, i); }

void del_tex(GLuint id) { if (Tex* t = get_tex(id)) { defer_destroy(t->img); g().tex.remove(id); } }
void del_buf(GLuint id) { if (Buffer* b = get_buf(id)) { defer_destroy(*b); g().buf[id].reset(); } }
void del_rbo(GLuint id) { if (Rbo* r = get_rbo(id)) { defer_destroy(r->img); g().rbo[id].reset(); } }
void del_fbo(GLuint id) {
    if (Fbo* f = get_fbo(id)) {
        if (f->fb) { VkFramebuffer fb = f->fb; defer([fb]() { vkDestroyFramebuffer(G->dev, fb, nullptr); }); }
        if (f->fb_nd) { VkFramebuffer fb = f->fb_nd; defer([fb]() { vkDestroyFramebuffer(G->dev, fb, nullptr); }); }
        g().fbo[id].reset();
    }
}
void del_vao(GLuint id) { if (get_vao(id)) g().vao[id].reset(); }
void del_sampler(GLuint id) { if (get_sampler(id)) g().smp[id].reset(); }
void del_shader(GLuint id) { if (get_shader(id)) g().shd[id].reset(); }
void del_prog(GLuint id) {
    if (Program* p = get_prog(id)) {
        VkShaderModule vs = p->vs, fs = p->fs, sh = p->fs_shared;
        defer([vs, fs, sh]() { if (sh) vkDestroyShaderModule(G->dev, sh, nullptr); if (vs) vkDestroyShaderModule(G->dev, vs, nullptr); if (fs) vkDestroyShaderModule(G->dev, fs, nullptr); });
        g().prg[id].reset();
    }
}

// ------------------------------------------------------------------------------------------------------------------
// Buffers
// ------------------------------------------------------------------------------------------------------------------

static const VkBufferUsageFlags kBufUsage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT
                                            | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;   // (take_vertices)

// glBufferData: always a fresh store (that is also GL's orphaning); the old one lives until the GPU is done with it.
void buf_data(GLuint id, size_t size, const void* data) {
    Buffer* b = get_buf(id);
    if (!b) return;
    Buffer old = *b;
    Buffer nb;
    if (!take_spare(nb, size) && !alloc_buffer(nb, size, kBufUsage)) { std::fprintf(stderr, "[VKGL] buffer %zu bytes failed\n", size); return; }
    if (data) psp_par_copy(nb.map, data, size);
    *b = nb;
    defer_spare(old);
}
// Make [off, off+len) of the store safe to write: if recorded-but-unfinished draws read an overlapping range, move the buffer
// to a fresh copy (the old store lives on until the GPU is done with it).
static uint64_t g_mirror_epoch = 1;   // counts the runs of noted draws (mirror_run)
static bool buf_busy(const Buffer& b) { return b.read_serial > g().completed_serial || take_live(b.take); }
static void note_read(Buffer& b, size_t lo, size_t hi) {   // the draw being recorded reads [lo, hi)
    if (!buf_busy(b) || b.read_hi <= b.read_lo) { b.read_lo = lo; b.read_hi = hi; }
    else { b.read_lo = std::min(b.read_lo, lo); b.read_hi = std::max(b.read_hi, hi); }
    if (g().take) b.take = g().take->id; else b.read_serial = g().serial;
}
static void make_writable(Buffer& b, size_t off, size_t len) {
    const bool noted = b.mirror_epoch == g_mirror_epoch && off < b.note_hi && off + len > b.note_lo;
    const bool busy = buf_busy(b);
    if (noted || (b.read_hi > b.read_lo && busy && off < b.read_hi && off + len > b.read_lo)) {
        Buffer nb;
        if (!alloc_buffer(nb, b.size, kBufUsage)) return;
        g().conflict_copies++; g().conflict_bytes += b.size;
        std::memcpy(nb.map, b.map, b.size);
        defer_destroy(b);
        b = nb;
    } else if (!busy) {
        b.read_lo = b.read_hi = 0;
    }
}
void buf_subdata(GLuint id, size_t off, size_t size, const void* data) {
    Buffer* b = get_buf(id);
    if (!b || !b->map || off + size > b->size) return;
    make_writable(*b, off, size);
    std::memcpy((char*)b->map + off, data, size);
}
void* buf_map(GLuint id, size_t off, size_t len) {
    Buffer* b = get_buf(id);
    if (!b || !b->map) return nullptr;
    make_writable(*b, off, len ? len : b->size - off);
    return (char*)b->map + off;
}

// ------------------------------------------------------------------------------------------------------------------
// Textures
// ------------------------------------------------------------------------------------------------------------------

static const VkImageUsageFlags kTexUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

// A staging allocation: either from the frame ring or a one-off buffer freed when the frame retires.
static void* stage_alloc(size_t n, VkBuffer* buf, size_t* off) {
    Frame& f = fr();
    if (!f.stage.buf) alloc_buffer(f.stage, kStageMin, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    size_t a = (f.stage_off + 15) & ~size_t(15);
    if (f.stage.buf && a + n <= f.stage.size) { *buf = f.stage.buf; *off = a; f.stage_off = a + n; return (char*)f.stage.map + a; }
    Buffer one;
    if (!alloc_buffer(one, n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return nullptr;
    f.stage_over += n + 16;
    if (g().take) one.take = g().take->id;
    *buf = one.buf; *off = 0;
    void* p = one.map;
    defer_destroy(one);
    return p;
}

static void convert_rows(uint8_t* dst, int dst_bpp, const uint8_t* src, GLenum fmt, GLenum type, int w, int h, int row_len, int align) {
    const int sbpp = src_bpp(fmt, type);
    const size_t stride = (((size_t)(row_len ? row_len : w) * sbpp + align - 1) / align) * align;
    for (int y = 0; y < h; y++) {
        const uint8_t* s = src + y * stride;
        uint8_t* d = dst + (size_t)y * w * dst_bpp;
        if (fmt == GL_BGRA && type == GL_UNSIGNED_BYTE && dst_bpp == 4) {
            for (int x = 0; x < w; x++) { d[x*4+0] = s[x*4+2]; d[x*4+1] = s[x*4+1]; d[x*4+2] = s[x*4+0]; d[x*4+3] = s[x*4+3]; }
        } else if (fmt == GL_RGB && type == GL_UNSIGNED_BYTE && dst_bpp == 4) {
            for (int x = 0; x < w; x++) { d[x*4+0] = s[x*3+0]; d[x*4+1] = s[x*3+1]; d[x*4+2] = s[x*3+2]; d[x*4+3] = 255; }
        } else if (sbpp == dst_bpp) {
            std::memcpy(d, s, (size_t)w * dst_bpp);
        } else {
            std::memset(d, 0, (size_t)w * dst_bpp);
        }
    }
}

// Record a region upload into `cb` (the image must be in TRANSFER_DST).
static void copy_region(VkCommandBuffer cb, Img& im, int level, int x, int y, int w, int h, VkBuffer sb, size_t so) {
    VkBufferImageCopy rg{};
    rg.bufferOffset = so; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)level, 0, 1};
    rg.imageOffset = {x, y, 0}; rg.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
    vkCmdCopyBufferToImage(cb, sb, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
}

static void upload_region(Tex& t, int level, int x, int y, int w, int h, GLenum fmt, GLenum type, const void* data) {
    Img& im = t.img;
    if (level >= im.levels) return;   // above GL_TEXTURE_MAX_LEVEL: nothing would read it
    Tmr tup(&G->t_upload);
    FmtInfo fi{}; fmt_for_internal(t.ifmt, &fi);
    const size_t bytes = (size_t)w * h * fi.bpp;
    VkBuffer sb; size_t so;
    uint8_t* p = (uint8_t*)stage_alloc(bytes, &sb, &so);
    if (!p) return;
    convert_rows(p, fi.bpp, (const uint8_t*)data, fmt, type, w, h, st().unpack_row, st().unpack_align);
    // Not used by the commands recorded so far -> the upload can run before them (no render pass break).
    normal_use(im);
    const bool early = !used_here(im);
    if (!early) { g_end_reason = "tex-upload"; end_pass(); take_io(im, kWritesPart); }
    VkCommandBuffer cb = early ? upload_cb() : main_cb();
    barrier(cb, im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    copy_region(cb, im, level, x, y, w, h, sb, so);
    barrier(cb, im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!early) mark_used(im);
    if (level + 1 > im.valid_levels) im.valid_levels = level + 1;
}

void tex_image(GLuint id, int level, GLenum ifmt, int w, int h, GLenum fmt, GLenum type, const void* data) {
    Tex* t = get_tex(id);
    if (!t) return;
    FmtInfo fi{};
    if (!fmt_for_internal(ifmt, &fi)) { std::fprintf(stderr, "[VKGL] unsupported texture format 0x%x\n", ifmt); return; }
    if (level == 0) {
        const int levels = fi.depth ? 1 : level_count(*t, w, h);
        if (!t->img.valid() || t->img.w != w || t->img.h != h || t->img.fmt != fi.vk || t->img.levels != levels) {
            defer_destroy(t->img);
            t->img = Img{};
            const bool ok = fi.depth
                ? create_img(t->img, fi.vk, w, h, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, !data)
                : create_img(t->img, fi.vk, w, h, levels, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT, !data);
            if (!ok) return;
        }
        t->ifmt = ifmt;
        if (!data) { t->img.valid_levels = std::max(t->img.valid_levels, 1); return; }   // storage only (render targets, scratch)
        t->img.valid_levels = 0;
    } else if (!t->img.valid()) return;
    if (data) upload_region(*t, level, 0, 0, std::max(1, w), std::max(1, h), fmt, type, data);
}

// ---- ASTC blocks (texture packs, issue #145) ----
// The image gets its levels like tex_image (level_count); valid_levels counts the levels uploaded (in order), so the sampler never
// reads a missing one. No colour-attachment usage: compressed formats cannot be render targets (nor are these ever drawn into).
VkFormat astc_vk_format(GLenum ifmt) {
    // GL_COMPRESSED_RGBA_ASTC_4x4_KHR 0x93B0 .. 12x12 0x93BD and VK_FORMAT_ASTC_4x4_UNORM_BLOCK .. 12x12 list the block sizes in the
    // same order; Vulkan interleaves an SRGB format after each UNORM one.
    if (ifmt < 0x93B0u || ifmt > 0x93BDu) return VK_FORMAT_UNDEFINED;
    return (VkFormat)((int)VK_FORMAT_ASTC_4x4_UNORM_BLOCK + 2 * (int)(ifmt - 0x93B0u));
}

bool astc_supported(GLenum ifmt) {
    const VkFormat f = astc_vk_format(ifmt);
    if (f == VK_FORMAT_UNDEFINED || !g().ctx.has_astc_ldr()) return false;
    static int cache[14] = {};   // 0 not asked, 1 yes, 2 no
    int& c = cache[ifmt - 0x93B0u];
    if (!c) {
        VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(g().ctx.physical(), f, &fp);
        const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        c = (fp.optimalTilingFeatures & need) == need ? 1 : 2;
    }
    return c == 1;
}

void tex_compressed_image(GLuint id, int level, GLenum ifmt, int w, int h, size_t size, const void* data) {
    Tex* t = get_tex(id);
    if (!t || !data || w <= 0 || h <= 0) return;
    const VkFormat vf = astc_vk_format(ifmt);
    if (vf == VK_FORMAT_UNDEFINED || !astc_supported(ifmt)) { std::fprintf(stderr, "[VKGL] unsupported compressed texture format 0x%x\n", ifmt); return; }
    if (level == 0) {
        const int levels = level_count(*t, w, h);
        if (!t->img.valid() || t->img.w != w || t->img.h != h || t->img.fmt != vf || t->img.levels != levels) {
            defer_destroy(t->img);
            t->img = Img{};
            if (!create_img(t->img, vf, w, h, levels, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) return;
        }
        t->ifmt = ifmt;
        t->img.valid_levels = 0;
    } else if (!t->img.valid() || t->img.fmt != vf || level >= t->img.levels || level != t->img.valid_levels) return;   // levels in order only
    Tmr tup(&G->t_upload);
    Img& im = t->img;
    VkBuffer sb; size_t so;
    uint8_t* p = (uint8_t*)stage_alloc(size, &sb, &so);   // (16-byte aligned: one ASTC block)
    if (!p) return;
    std::memcpy(p, data, size);
    normal_use(im);
    const bool early = !used_here(im);
    if (!early) { g_end_reason = "tex-upload"; end_pass(); take_io(im, kWritesPart); }
    VkCommandBuffer cb = early ? upload_cb() : main_cb();
    barrier(cb, im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    copy_region(cb, im, level, 0, 0, w, h, sb, so);   // (an extent that is not a whole number of blocks is fine at the image edge)
    barrier(cb, im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!early) mark_used(im);
    im.valid_levels = level + 1;
}

void tex_subimage(GLuint id, int level, int x, int y, int w, int h, GLenum fmt, GLenum type, const void* data) {
    Tex* t = get_tex(id);
    if (!t || !t->img.valid() || !data) return;
    upload_region(*t, level, x, y, w, h, fmt, type, data);
}

void tex_genmips(GLuint id) {
    Tex* t = get_tex(id);
    if (!t || !t->img.valid() || t->img.levels < 2) return;
    Img& im = t->img;
    g_end_reason = "genmips"; end_pass();
    normal_use(im);
    VkCommandBuffer cb = main_cb();
    mark_used(im);
    take_io(im, kReads | kWritesPart);
    // level 0 -> TRANSFER_SRC, the rest -> TRANSFER_DST; blit down the chain; finish all levels in SHADER_READ.
    barrier(cb, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);   // whole image (levels > 0 are undefined; fine, they are overwritten)
    int w = im.w, h = im.h;
    for (int l = 1; l < im.levels; l++) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = 0; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = im.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)l, 1, 0, 1};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        const int nw = std::max(1, w >> 1), nh = std::max(1, h >> 1);
        VkImageBlit bl{};
        bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)(l - 1), 0, 1}; bl.srcOffsets[1] = {w, h, 1};
        bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)l, 0, 1}; bl.dstOffsets[1] = {nw, nh, 1};
        vkCmdBlitImage(cb, im.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        w = nw; h = nh;
    }
    barrier(cb, im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    im.valid_levels = im.levels;
}

void rbo_storage(GLuint id, GLenum ifmt, int w, int h) {
    Rbo* r = get_rbo(id);
    if (!r) return;
    FmtInfo fi{};
    if (!fmt_for_internal(ifmt, &fi)) { std::fprintf(stderr, "[VKGL] unsupported renderbuffer format 0x%x\n", ifmt); return; }
    defer_destroy(r->img);
    r->img = Img{};
    r->ifmt = ifmt;
    if (fi.depth) create_img(r->img, fi.vk, w, h, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, true);
    else create_img(r->img, fi.vk, w, h, 1, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT, true);
}

// ------------------------------------------------------------------------------------------------------------------
// Render passes and framebuffers
// ------------------------------------------------------------------------------------------------------------------

static VkRenderPass get_rp(VkFormat color, VkFormat color1, VkFormat depth, unsigned clear = 0, bool rate = false) {
    // clear: 1 colour, 2 depth, 4 stencil are cleared by the pass's load op (compatible with the plain LOAD variant: pipelines use that one)
    uint64_t key = 1469598103934665603ull;
    for (uint64_t v : {(uint64_t)color, (uint64_t)color1, (uint64_t)depth, (uint64_t)clear | (rate ? 256u : 0u)}) { key ^= v + 0x9E3779B97F4A7C15ull; key *= 1099511628211ull; }
    auto it = g().render_passes.find(key);
    if (it != g().render_passes.end()) return it->second;
    VkAttachmentDescription at[3]{};
    VkAttachmentReference cr[2]{}, dr{};
    uint32_t n = 0, ncol = 0;
    auto color_att = [&](VkFormat f) {
        at[n].format = f; at[n].samples = VK_SAMPLE_COUNT_1_BIT;
        at[n].loadOp = (clear & 1) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; at[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; at[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        at[n].initialLayout = at[n].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        cr[ncol++] = {n, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        n++;
    };
    if (color) color_att(color);
    if (color1) color_att(color1);
    if (depth) {
        at[n].format = depth; at[n].samples = VK_SAMPLE_COUNT_1_BIT;
        at[n].loadOp = (clear & 2) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; at[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[n].stencilLoadOp = (clear & 4) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; at[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[n].initialLayout = at[n].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        dr = {n, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        n++;
    }
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sp.colorAttachmentCount = ncol; sp.pColorAttachments = ncol ? cr : nullptr;
    sp.pDepthStencilAttachment = depth ? &dr : nullptr;
    VkSubpassDependency dep[2]{};
    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags acc = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL; dep[0].dstSubpass = 0;
    dep[0].srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT; dep[0].dstStageMask = stages;
    dep[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; dep[0].dstAccessMask = acc;
    if (g_narrow_sync) { dep[0].srcStageMask = stages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT; dep[0].srcAccessMask = acc | VK_ACCESS_TRANSFER_WRITE_BIT; }
    dep[1].srcSubpass = 0; dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[1].srcStageMask = stages; dep[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    dep[1].srcAccessMask = acc; dep[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    if (g_narrow_sync) { dep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | stages; dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | acc; }
    VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ri.attachmentCount = n; ri.pAttachments = at; ri.subpassCount = 1; ri.pSubpasses = &sp;
    ri.dependencyCount = 2; ri.pDependencies = dep;
    VkRenderPass rp = VK_NULL_HANDLE;
    if (rate) {   // the same pass in the newer form, which can take a shading rate image as its last attachment
        VkAttachmentDescription2 a2[4]{}; VkAttachmentReference2 r2[4]{}; VkSubpassDependency2 d2[2]{};
        for (uint32_t i = 0; i < n; i++) a2[i] = {VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, nullptr, 0, at[i].format, at[i].samples, at[i].loadOp, at[i].storeOp, at[i].stencilLoadOp, at[i].stencilStoreOp, at[i].initialLayout, at[i].finalLayout};
        constexpr VkImageLayout lay = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
        a2[n] = {VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, nullptr, 0, VK_FORMAT_R8_UINT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, lay, lay};
        for (uint32_t i = 0; i < ncol; i++) r2[i] = {VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, cr[i].attachment, cr[i].layout, VK_IMAGE_ASPECT_COLOR_BIT};
        r2[2] = {VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, dr.attachment, dr.layout, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT};
        r2[3] = {VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, n, lay, VK_IMAGE_ASPECT_COLOR_BIT};
        VkFragmentShadingRateAttachmentInfoKHR sr{VK_STRUCTURE_TYPE_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR, nullptr, &r2[3], g().ctx.rate_texel()};
        VkSubpassDescription2 s2{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2, &sr};
        s2.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; s2.colorAttachmentCount = ncol; s2.pColorAttachments = r2; s2.pDepthStencilAttachment = depth ? &r2[2] : nullptr;
        for (int i = 0; i < 2; i++) d2[i] = {VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, nullptr, dep[i].srcSubpass, dep[i].dstSubpass, dep[i].srcStageMask, dep[i].dstStageMask, dep[i].srcAccessMask, dep[i].dstAccessMask, 0, 0};
        VkRenderPassCreateInfo2 i2{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
        i2.attachmentCount = n + 1; i2.pAttachments = a2; i2.subpassCount = 1; i2.pSubpasses = &s2; i2.dependencyCount = 2; i2.pDependencies = d2;
        vkcheck(g().create_rp2(g().dev, &i2, nullptr, &rp), "vkCreateRenderPass2KHR");
        g().rate_passes.insert(rp);
    } else vkcheck(vkCreateRenderPass(g().dev, &ri, nullptr, &rp), "vkCreateRenderPass");
    g().render_passes[key] = rp;
    g().rp_fmt[rp] = {color, color1, depth};
    return rp;
}

struct Target {
    Img* color = nullptr;
    Img* color1 = nullptr;      // second colour attachment, only when two draw buffers are enabled
    Img* depth = nullptr;
    Fbo* fbo = nullptr;
    int w = 0, h = 0;
    bool eyes = false;          // a headset's picture for both eyes (foveation)
};

// want_depth: something is about to test, clear or copy depth. The window's depth image is only made then (the passes that show a picture need none).
static Target resolve(GLuint fbo_id, bool want_depth = false) {
    Target t;
    if (fbo_id == 0) {
        Img& d = g().fb0_depth;
        if (want_depth && !d.valid())
            create_img(d, g().depth_fmt, g().fb0_w, g().fb0_h, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
        t.color = &g().fb0_color; t.depth = d.valid() ? &d : nullptr; t.fbo = &g().fb0;
    } else {
        Fbo* f = get_fbo(fbo_id);
        if (!f) return t;
        t.fbo = f;
        if (f->color_tex) { if (Tex* x = get_tex(f->color_tex)) { t.color = &x->img; t.eyes = x->eyes; } }
        else if (f->color_rb) { if (Rbo* r = get_rbo(f->color_rb)) t.color = &r->img; }
        if (f->ndraw >= 2 && f->color_tex1) { if (Tex* x = get_tex(f->color_tex1)) t.color1 = &x->img; }
        if (f->depth_tex) { if (Tex* x = get_tex(f->depth_tex)) t.depth = &x->img; }
        else if (f->depth_rb) { if (Rbo* r = get_rbo(f->depth_rb)) t.depth = &r->img; }
    }
    if (t.color && !t.color->valid()) t.color = nullptr;
    if (t.color1 && !t.color1->valid()) t.color1 = nullptr;
    if (t.depth && !t.depth->valid()) t.depth = nullptr;
    if (t.color) { t.w = t.color->w; t.h = t.color->h; }
    else if (t.depth) { t.w = t.depth->w; t.h = t.depth->h; }   // depth-only framebuffer (blit target)
    return t;
}

bool fbo_complete(GLuint id) { Target t = resolve(id); return t.color != nullptr || t.depth != nullptr; }
void set_draw_buffers(GLsizei n) { if (Fbo* f = get_fbo(st().draw_fbo)) f->ndraw = n >= 2 ? 2 : 1; }

static void end_pass() {
    if (!g().pass_active) return;
    vkCmdEndRenderPass(main_now());
    g().pass_active = false;
    if (g().passprof) pp_mark(fr().main, "other");
}

struct ClearReq { unsigned flags; float color[4]; float depth; uint32_t stencil; };
static std::unordered_map<uint64_t, ClearReq> g_late_clears;   // clear_late: by Img::gen of the depth buffer, for the next pass that uses it

// A pass on this target that can take draws needing (want_depth) / not needing depth: a pass that has the depth attachment serves both.
static bool pass_matches(GLuint fbo_id, const Target& t, bool want_depth) {
    Globals& gl = g();
    if (!gl.pass_active || gl.pass_fbo != fbo_id) return false;
    if (want_depth && t.depth && !gl.pass_has_depth) return false;
    const uint64_t cg = t.color->gen, c1g = t.color1 ? t.color1->gen : 0;
    if (gl.pass_has_depth) return t.fbo->built_color == cg && t.fbo->built_color1 == c1g && t.fbo->built_depth == (t.depth ? t.depth->gen : 0);
    return t.fbo->bnd_color == cg && t.fbo->bnd_color1 == c1g;
}

// Headset foveation: the shading rate image for a picture with both eyes side by side (row 0 = the bottom), or null. Written once per picture size.
static const Img* rate_image(const Target& t) {
    Globals& gl = g();
    const psp_vr::Eyes& e = psp_vr::eyes_shown();
    if (gl.fov_at[0] <= 0 || !t.eyes || !e.valid || e.window || e.layers || !ab_on("rate")) return nullptr;
    if (gl.rate_map.valid() && gl.rate_w == t.w && gl.rate_h == t.h) return &gl.rate_map;
    if (gl.rate_map.valid()) { defer_destroy(gl.rate_map); gl.rate_map = Img{}; }
    const int tw = (int)gl.ctx.rate_texel().width, th = (int)gl.ctx.rate_texel().height, w = (t.w + tw - 1) / tw, h = (t.h + th - 1) / th;
    std::vector<uint8_t> px((size_t)w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const float u = (x + 0.5f) * 2 * tw / t.w, v = (y + 0.5f) * th / t.h;
        const int i = u < 1 ? 0 : 1;
        const float* f = e.eye[i].fov;
        const float tx = std::tan(f[0]) + (u - i) * (std::tan(f[1]) - std::tan(f[0])), ty = std::tan(f[3]) + v * (std::tan(f[2]) - std::tan(f[3]));
        const float r = std::sqrt(tx * tx + ty * ty);
        px[(size_t)y * w + x] = r < gl.fov_at[0] ? 0 : r < gl.fov_at[1] ? 5 : 10;   // log2 width << 2 | log2 height
    }
    Img im;
    if (!create_img(im, VK_FORMAT_R8_UINT, w, h, 1, VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) { gl.fov_at[0] = 0; return nullptr; }
    VkBuffer sb; size_t so;
    void* p = stage_alloc(px.size(), &sb, &so);
    if (!p) { destroy_img_now(im); gl.fov_at[0] = 0; return nullptr; }
    std::memcpy(p, px.data(), px.size());
    VkCommandBuffer cb = main_cb();
    barrier(cb, im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy rg{};
    rg.bufferOffset = so; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
    vkCmdCopyBufferToImage(cb, sb, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
    barrier(cb, im, VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR);
    gl.rate_map = im; gl.rate_w = t.w; gl.rate_h = t.h;
    std::fprintf(stderr, "[VKGL] foveation: rate image %dx%d for %dx%d, full to %.2f, 2x2 to %.2f\n", w, h, t.w, t.h, gl.fov_at[0], gl.fov_at[1]);
    return &gl.rate_map;
}

static bool begin_pass(GLuint fbo_id, const Target& t, const ClearReq* clr = nullptr, bool want_depth = true) {
    Globals& gl = g();
    if (pass_matches(fbo_id, t, want_depth)) return true;
    if (gl.pass_active) g_end_reason = gl.pass_fbo != fbo_id ? "fbo-switch" : "needs-depth/attach";
    end_pass();
    const bool use_depth = want_depth && t.depth;
    ClearReq with;
    if (use_depth && !g_late_clears.empty()) if (const auto it = g_late_clears.find(t.depth->gen); it != g_late_clears.end()) {
        with = clr ? *clr : ClearReq{};
        if (it->second.flags & ~with.flags & 2) with.depth = it->second.depth;
        if (it->second.flags & ~with.flags & 4) with.stencil = it->second.stencil;
        with.flags |= it->second.flags; clr = &with;
        g_late_clears.erase(it);
    }
    const Img* rate = rate_image(t);
    const uint64_t rg = rate ? rate->gen : 0;
    normal_use(*t.color);
    if (t.color1) normal_use(*t.color1);
    if (use_depth) normal_use(*t.depth);
    if (gl.take) {
        const unsigned cf = clr ? clr->flags : 0u;
        take_io(*t.color, (cf & 1) ? kWritesAll : kWritesPart);
        if (t.color1) take_io(*t.color1, (cf & 1) ? kWritesAll : kWritesPart);
        if (use_depth) take_io(*t.depth, (cf & 6) == 6 ? kWritesAll : kWritesPart);
        gl.take->info.passes++;
    }
    VkCommandBuffer cb = main_cb();
    barrier(cb, *t.color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (t.color1) barrier(cb, *t.color1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (use_depth) barrier(cb, *t.depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    mark_used(*t.color);
    if (t.color1) mark_used(*t.color1);
    if (use_depth) mark_used(*t.depth);
    Fbo& f = *t.fbo;
    const uint64_t cg = t.color->gen, c1g = t.color1 ? t.color1->gen : 0, dg = t.depth ? t.depth->gen : 0;
    VkFramebuffer fb;
    VkRenderPass rp;
    VkImageView views[4]; uint32_t nv = 0;
    views[nv++] = t.color->att_view;
    if (t.color1) views[nv++] = t.color1->att_view;
    const VkFormat f0 = t.color->fmt, f1 = t.color1 ? t.color1->fmt : VK_FORMAT_UNDEFINED;
    if (use_depth) {
        views[nv++] = t.depth->att_view;
        if (!f.fb || f.built_color != cg || f.built_color1 != c1g || f.built_depth != dg || f.built_rate != rg) {
            if (f.fb) { VkFramebuffer old = f.fb; defer([old]() { vkDestroyFramebuffer(G->dev, old, nullptr); }); }
            f.rp = get_rp(f0, f1, t.depth->fmt, 0, rate);
            if (rate) views[nv++] = rate->view;
            VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi.renderPass = f.rp; fi.attachmentCount = nv; fi.pAttachments = views; fi.width = t.w; fi.height = t.h; fi.layers = 1;
            vkcheck(vkCreateFramebuffer(gl.dev, &fi, nullptr, &f.fb), "vkCreateFramebuffer");
            f.built_color = cg; f.built_color1 = c1g; f.built_depth = dg; f.built_rate = rg; f.w = t.w; f.h = t.h;
        }
        fb = f.fb; rp = f.rp;
    } else {
        if (!f.fb_nd || f.bnd_color != cg || f.bnd_color1 != c1g || f.bnd_rate != rg) {
            if (f.fb_nd) { VkFramebuffer old = f.fb_nd; defer([old]() { vkDestroyFramebuffer(G->dev, old, nullptr); }); }
            f.rp_nd = get_rp(f0, f1, VK_FORMAT_UNDEFINED, 0, rate);
            if (rate) views[nv++] = rate->view;
            VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi.renderPass = f.rp_nd; fi.attachmentCount = nv; fi.pAttachments = views; fi.width = t.w; fi.height = t.h; fi.layers = 1;
            vkcheck(vkCreateFramebuffer(gl.dev, &fi, nullptr, &f.fb_nd), "vkCreateFramebuffer");
            f.bnd_color = cg; f.bnd_color1 = c1g; f.bnd_rate = rg; f.w = t.w; f.h = t.h;
        }
        fb = f.fb_nd; rp = f.rp_nd;
    }
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = rp; bi.framebuffer = fb; bi.renderArea = {{0, 0}, {(uint32_t)t.w, (uint32_t)t.h}};
    VkClearValue cvs[3]{};
    unsigned clear_flags = 0;
    if (clr && clr->flags) {   // the first thing on this target is a glClear: make it the load op (no read of the old contents)
        clear_flags = clr->flags & (use_depth ? 7u : 1u);
        bi.renderPass = get_rp(f0, f1, use_depth ? t.depth->fmt : VK_FORMAT_UNDEFINED, clear_flags, rate);
        uint32_t na = 1;
        for (int i = 0; i < 4; i++) cvs[0].color.float32[i] = clr->color[i];
        if (t.color1) { cvs[1] = cvs[0]; na = 2; }
        if (use_depth) { cvs[na].depthStencil = {clr->depth, clr->stencil}; na++; }
        bi.clearValueCount = na; bi.pClearValues = cvs;
    }
    if (gl.passprof) { char lb[96]; std::snprintf(lb, sizeof lb, "pass fbo%u %dx%d%s%s%s <-%s", fbo_id, t.w, t.h, t.color1 ? " mrt" : "", use_depth ? " d" : "", clear_flags ? " clr" : "", g_end_reason); pp_mark(cb, lb); g_end_reason = "?"; }
    vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    gl.passes++;
    gl.pass_active = true; gl.pass_fbo = fbo_id; gl.pass_rp = rp; gl.pass_w = t.w; gl.pass_h = t.h; gl.pass_ncolor = t.color1 ? 2 : 1; gl.pass_has_depth = use_depth;
    gl.bound_pipe = VK_NULL_HANDLE;
    for (int& v : gl.cache_vp) v = -1;
    gl.cache_dr[0] = gl.cache_dr[1] = -1; gl.cache_bc[0] = -1;
    gl.cache_st[0] = gl.cache_st[1] = gl.cache_st[2] = -1;
    for (auto& b : gl.cache_vb) b = VK_NULL_HANDLE;
    gl.idx_bound = false;
    gl.cache_ubo_off = ~0u; gl.cache_set0 = gl.cache_set1 = VK_NULL_HANDLE;
    return true;
}

// ------------------------------------------------------------------------------------------------------------------
// Samplers, pipelines, descriptors
// ------------------------------------------------------------------------------------------------------------------

static VkSamplerAddressMode wrap_mode(GLenum w) {
    switch (w) {
    case GL_CLAMP_TO_EDGE: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case GL_MIRRORED_REPEAT: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case GL_CLAMP_TO_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

static VkSampler vk_sampler(const SamplerParams& sp, int valid_levels) {
    const bool mips = sp.min == GL_NEAREST_MIPMAP_NEAREST || sp.min == GL_LINEAR_MIPMAP_NEAREST || sp.min == GL_NEAREST_MIPMAP_LINEAR || sp.min == GL_LINEAR_MIPMAP_LINEAR;
    const float max_lod = mips ? (float)std::max(0, std::min(sp.max_level, valid_levels - 1)) : 0.f;
    const float min_lod = mips ? (float)std::min(sp.base_level, (int)max_lod) : 0.f;
    uint64_t key = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { key ^= v; key *= 1099511628211ull; };
    uint32_t bias; std::memcpy(&bias, &sp.lod_bias, 4);
    mix(sp.min); mix(sp.mag); mix(sp.wrap_s); mix(sp.wrap_t); mix(bias); mix((uint64_t)(max_lod * 8)); mix((uint64_t)(min_lod * 8));
    auto it = g().samplers.find(key);
    if (it != g().samplers.end()) return it->second;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = sp.mag == GL_NEAREST ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    si.minFilter = (sp.min == GL_NEAREST || sp.min == GL_NEAREST_MIPMAP_NEAREST || sp.min == GL_NEAREST_MIPMAP_LINEAR) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    si.mipmapMode = (sp.min == GL_NEAREST_MIPMAP_LINEAR || sp.min == GL_LINEAR_MIPMAP_LINEAR) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = wrap_mode(sp.wrap_s); si.addressModeV = wrap_mode(sp.wrap_t); si.addressModeW = si.addressModeU;
    si.mipLodBias = sp.lod_bias; si.minLod = min_lod; si.maxLod = max_lod;
    si.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    VkSampler s; vkcheck(vkCreateSampler(g().dev, &si, nullptr, &s), "vkCreateSampler");
    g().samplers[key] = s;
    return s;
}

static VkBlendFactor bfactor(GLenum f) {
    switch (f) {
    case GL_ZERO: return VK_BLEND_FACTOR_ZERO;
    case GL_ONE: return VK_BLEND_FACTOR_ONE;
    case GL_SRC_COLOR: return VK_BLEND_FACTOR_SRC_COLOR;
    case GL_ONE_MINUS_SRC_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case GL_DST_COLOR: return VK_BLEND_FACTOR_DST_COLOR;
    case GL_ONE_MINUS_DST_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case GL_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case GL_DST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case GL_CONSTANT_COLOR: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case GL_ONE_MINUS_CONSTANT_COLOR: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case GL_CONSTANT_ALPHA: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case GL_ONE_MINUS_CONSTANT_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    case GL_SRC_ALPHA_SATURATE: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default: return VK_BLEND_FACTOR_ONE;
    }
}
static VkBlendOp bop(GLenum e) {
    switch (e) {
    case GL_FUNC_SUBTRACT: return VK_BLEND_OP_SUBTRACT;
    case GL_FUNC_REVERSE_SUBTRACT: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case GL_MIN: return VK_BLEND_OP_MIN;
    case GL_MAX: return VK_BLEND_OP_MAX;
    default: return VK_BLEND_OP_ADD;
    }
}
static VkCompareOp cop(GLenum f) {
    switch (f) {
    case GL_NEVER: return VK_COMPARE_OP_NEVER;
    case GL_LESS: return VK_COMPARE_OP_LESS;
    case GL_EQUAL: return VK_COMPARE_OP_EQUAL;
    case GL_LEQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case GL_GREATER: return VK_COMPARE_OP_GREATER;
    case GL_NOTEQUAL: return VK_COMPARE_OP_NOT_EQUAL;
    case GL_GEQUAL: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default: return VK_COMPARE_OP_ALWAYS;
    }
}
static VkStencilOp sop(GLenum o) {
    switch (o) {
    case GL_ZERO: return VK_STENCIL_OP_ZERO;
    case GL_REPLACE: return VK_STENCIL_OP_REPLACE;
    case GL_INCR: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case GL_DECR: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case GL_INVERT: return VK_STENCIL_OP_INVERT;
    case GL_INCR_WRAP: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
    case GL_DECR_WRAP: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
    default: return VK_STENCIL_OP_KEEP;
    }
}

static VkFormat attr_format(int size, GLenum type, bool norm) {
    static const VkFormat f32[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT};
    static const VkFormat u8n[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
    static const VkFormat u8s[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R8_USCALED, VK_FORMAT_R8G8_USCALED, VK_FORMAT_R8G8B8_USCALED, VK_FORMAT_R8G8B8A8_USCALED};
    static const VkFormat s8n[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R8_SNORM, VK_FORMAT_R8G8_SNORM, VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8G8B8A8_SNORM};
    static const VkFormat s8s[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R8_SSCALED, VK_FORMAT_R8G8_SSCALED, VK_FORMAT_R8G8B8_SSCALED, VK_FORMAT_R8G8B8A8_SSCALED};
    static const VkFormat u16n[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM};
    static const VkFormat u16s[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R16_USCALED, VK_FORMAT_R16G16_USCALED, VK_FORMAT_R16G16B16_USCALED, VK_FORMAT_R16G16B16A16_USCALED};
    static const VkFormat s16n[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R16_SNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16A16_SNORM};
    static const VkFormat s16s[5] = {VK_FORMAT_UNDEFINED, VK_FORMAT_R16_SSCALED, VK_FORMAT_R16G16_SSCALED, VK_FORMAT_R16G16B16_SSCALED, VK_FORMAT_R16G16B16A16_SSCALED};
    if (size < 1 || size > 4) size = 4;
    switch (type) {
    case GL_FLOAT: return f32[size];
    case GL_UNSIGNED_BYTE: return norm ? u8n[size] : u8s[size];
    case GL_BYTE: return norm ? s8n[size] : s8s[size];
    case GL_UNSIGNED_SHORT: return norm ? u16n[size] : u16s[size];
    case GL_SHORT: return norm ? s16n[size] : s16s[size];
    default: return f32[size];
    }
}
static uint32_t attr_bytes(int size, GLenum type) {
    switch (type) { case GL_UNSIGNED_BYTE: case GL_BYTE: return size; case GL_UNSIGNED_SHORT: case GL_SHORT: return size * 2; default: return size * 4; }
}

// State that the pipeline ignores (create_pipeline) is zeroed, so that draws which differ only in it share one pipeline.
static void canonical_key(PipeKey& k) {
    if (!(k.flags & 32)) k.flags &= ~(1 | 2 | 4);      // no depth attachment
    if (!(k.flags & 1)) { k.flags &= ~2; k.depth_func = 0; }   // depth writes need the test
    if (!(k.flags & 4)) k.stencil_func = k.sfail = k.zfail = k.zpass = 0;
    if (!(k.flags & 16)) k.cull = 0;
    if (!(k.flags & 8)) k.bsrc_rgb = k.bdst_rgb = k.bsrc_a = k.bdst_a = k.beq_rgb = k.beq_a = 0;
}

static VkPipeline create_pipeline(const PipeKey& k, VkShaderModule vsm, VkShaderModule fsm, VkPipelineLayout lay = VK_NULL_HANDLE) {
    VkPipelineShaderStageCreateInfo ss[2]{};
    ss[0].sType = ss[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ss[0].stage = VK_SHADER_STAGE_VERTEX_BIT; ss[0].module = vsm; ss[0].pName = "main";
    ss[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; ss[1].module = fsm; ss[1].pName = "main";

    VkVertexInputBindingDescription vb[kMaxAttribs]{};
    VkVertexInputAttributeDescription va[kMaxAttribs]{};
    for (int i = 0; i < k.nbind; i++) { vb[i].binding = i; vb[i].stride = k.strides[i]; vb[i].inputRate = VK_VERTEX_INPUT_RATE_VERTEX; }
    for (int i = 0; i < k.nattr; i++) { va[i].location = k.attr[i][0]; va[i].binding = k.attr[i][1]; va[i].format = (VkFormat)k.attr[i][2]; va[i].offset = k.attr[i][3]; }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = k.nbind; vi.pVertexBindingDescriptions = vb;
    vi.vertexAttributeDescriptionCount = k.nattr; vi.pVertexAttributeDescriptions = va;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = (VkPrimitiveTopology)k.topology;
    ia.primitiveRestartEnable = k.topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP || k.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || k.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;   // join_segments
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.lineWidth = 1.0f;
    rs.cullMode = (k.flags & 16) ? (k.cull == 0 ? VK_CULL_MODE_BACK_BIT : k.cull == 1 ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_FRONT_AND_BACK) : VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;     // GL's CCW, seen through the Vulkan (y down) window convention
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    const bool has_depth = k.flags & 32;
    ds.depthTestEnable = has_depth && (k.flags & 1); ds.depthWriteEnable = has_depth && (k.flags & 2);
    ds.depthCompareOp = (VkCompareOp)k.depth_func;
    ds.stencilTestEnable = has_depth && (k.flags & 4);
    ds.front.compareOp = ds.back.compareOp = (VkCompareOp)k.stencil_func;
    ds.front.failOp = ds.back.failOp = (VkStencilOp)k.sfail;
    ds.front.depthFailOp = ds.back.depthFailOp = (VkStencilOp)k.zfail;
    ds.front.passOp = ds.back.passOp = (VkStencilOp)k.zpass;
    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = (k.flags & 8) != 0;
    cba.srcColorBlendFactor = (VkBlendFactor)k.bsrc_rgb; cba.dstColorBlendFactor = (VkBlendFactor)k.bdst_rgb;
    cba.srcAlphaBlendFactor = (VkBlendFactor)k.bsrc_a; cba.dstAlphaBlendFactor = (VkBlendFactor)k.bdst_a;
    cba.colorBlendOp = (VkBlendOp)k.beq_rgb; cba.alphaBlendOp = (VkBlendOp)k.beq_a;
    cba.colorWriteMask = k.cmask;
    VkPipelineColorBlendAttachmentState cbas[2] = {cba, cba};
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = k.ncolor; cb.pAttachments = cbas;
    static const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
        VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = sizeof dyn / sizeof dyn[0]; dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2; pi.pStages = ss; pi.pVertexInputState = &vi; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
    pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = has_depth ? &ds : nullptr;
    pi.pColorBlendState = &cb; pi.pDynamicState = &dy; pi.layout = lay ? lay : g().pipe_layout;
    pi.renderPass = (VkRenderPass)(uintptr_t)k.rp; pi.subpass = 0;
    VkPipelineFragmentShadingRateStateCreateInfoKHR sr{VK_STRUCTURE_TYPE_PIPELINE_FRAGMENT_SHADING_RATE_STATE_CREATE_INFO_KHR, nullptr, {1, 1},
        {VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR, k.flags & 64 ? VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR : VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR}};   // KEEP: 1x1, REPLACE: the rate image decides
    if (g().rate_passes.count(pi.renderPass)) pi.pNext = &sr;
    VkPipeline pipe = VK_NULL_HANDLE;
    vkcheck(vkCreateGraphicsPipelines(g().dev, g().pipe_cache, 1, &pi, nullptr, &pipe), "vkCreateGraphicsPipelines");
    return pipe;
}

// ------------------------------------------------------------------------------------------------------------------
// Pipeline cache + warm-up. A pipeline is the driver's own shader compile and happens the first time a draw needs a
// state / program / render pass combination: mid-fight that is a hitch. Two things take it out of play:
//  - the VkPipelineCache is kept in <vk cache>/pipecache_<device uuid>.bin (the driver checks the header itself), so a pipeline made in an
//    earlier run costs a lookup, not a compile;
// - every pipeline the game asks for is also written to <vk cache>/pipelines_<device uuid>.rec (program = the two
//   SPIR-V cache keys, render pass = its formats, the rest of the key). At start-up warm_pipelines() builds them all
//   behind the progress screen, so the first draw that wants one finds it in pre_pipes.
// ------------------------------------------------------------------------------------------------------------------
namespace {
struct PipeRec { uint64_t vs_h, fs_h; uint32_t fmt[3]; uint32_t pad; PipeKey k; };
constexpr char kRecMagic[4] = {'P', 'R', 'E', 'C'};
constexpr uint32_t kRecVersion = 1;

uint64_t prog_id(uint64_t vs_h, uint64_t fs_h) { return vs_h * 0x9E3779B97F4A7C15ull ^ (fs_h + 0x7F4A7C15ull + (vs_h << 6) + (vs_h >> 2)); }
std::string pipe_file(const char* stem, const char* ext) {
    const std::string dir = pspvk::cache_directory();
    return dir.empty() || g().pipe_tag.empty() ? std::string() : dir + "/" + stem + "_" + g().pipe_tag + ext;
}
void mkdir_p(const std::string& d) {
#ifdef _WIN32
    _mkdir(d.c_str());
#else
    mkdir(d.c_str(), 0755);
#endif
}
void write_rec_header(FILE* fp) {
    uint32_t h[3] = {kRecVersion, uint32_t(sizeof(PipeRec)), 0};
    std::fwrite(kRecMagic, 1, 4, fp); std::fwrite(h, 4, 3, fp);
}
}  // namespace

// Reads the record file into rec_loaded / rec_seen, one of each pipeline. A file with repeats or unused state (older builds) is rewritten.
static void pipe_records_load() {
    Globals& gl = *G;
    const std::string rf = pipe_file("pipelines", ".rec");
    if (rf.empty()) return;
    size_t read = 0;
    bool changed = false;
    if (FILE* fp = std::fopen(rf.c_str(), "rb")) {
        char m[4]; uint32_t h[3];
        if (std::fread(m, 1, 4, fp) == 4 && std::fread(h, 4, 3, fp) == 3 && !std::memcmp(m, kRecMagic, 4) && h[0] == kRecVersion && h[1] == sizeof(PipeRec)) {
            PipeRec r;
            while (std::fread(&r, sizeof r, 1, fp) == 1) {
                read++;
                const PipeKey was = r.k;
                canonical_key(r.k);
                if (!(was == r.k)) changed = true;
                std::string b(reinterpret_cast<const char*>(&r), sizeof r);
                if (gl.rec_seen.insert(b).second) gl.rec_loaded.push_back(std::move(b));
            }
        } else changed = true;   // another layout: start the file again
        std::fclose(fp);
    }
    if (!changed && read == gl.rec_loaded.size()) return;
    const std::string tmp = rf + ".tmp";
    if (FILE* fp = std::fopen(tmp.c_str(), "wb")) {
        write_rec_header(fp);
        bool ok = true;
        for (auto& b : gl.rec_loaded) ok = ok && std::fwrite(b.data(), 1, b.size(), fp) == b.size();
        ok = std::fclose(fp) == 0 && ok;
        if (ok) { std::remove(rf.c_str()); std::rename(tmp.c_str(), rf.c_str()); } else std::remove(tmp.c_str());
    }
    std::fprintf(stderr, "[VKGL] pipeline list tidied: %zu records -> %zu\n", read, gl.rec_loaded.size());
}

static void pipe_cache_init(bool rt_forced_off) {
    Globals& gl = *G;
    const auto& uuid = gl.ctx.props().pipelineCacheUUID;
    char hex[40]; for (int i = 0; i < VK_UUID_SIZE; i++) std::snprintf(hex + i * 2, 3, "%02x", uuid[i]);
    gl.pipe_tag = hex;
    if (rt_forced_off) gl.pipe_tag += "_nort";   // its own files: the other list has ray query programs, which crash a device made without the extension
    const char* e = ENV_HOT("PSPRECOMP_PIPE_CACHE");
    gl.pipe_rec_on = !(e && e[0] == '0');
    std::vector<char> blob;
    if (gl.pipe_rec_on) {
        const std::string f = pipe_file("pipecache", ".bin");
        if (!f.empty()) if (FILE* fp = std::fopen(f.c_str(), "rb")) {
            std::fseek(fp, 0, SEEK_END); const long n = std::ftell(fp); std::fseek(fp, 0, SEEK_SET);
            if (n > 32 && n < (256l << 20)) { blob.resize(size_t(n)); if (std::fread(blob.data(), 1, size_t(n), fp) != size_t(n)) blob.clear(); }
            std::fclose(fp);
        }
    }
    VkPipelineCacheCreateInfo pc{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    pc.initialDataSize = blob.size(); pc.pInitialData = blob.empty() ? nullptr : blob.data();
    VkResult r = vkCreatePipelineCache(gl.dev, &pc, nullptr, &gl.pipe_cache);
    if (r != VK_SUCCESS && !blob.empty()) { pc.initialDataSize = 0; pc.pInitialData = nullptr; r = vkCreatePipelineCache(gl.dev, &pc, nullptr, &gl.pipe_cache); }   // a cache the driver refuses: start empty
    vkcheck(r, "pipeline cache");
    gl.cache_loaded = pc.initialDataSize != 0;
    if (gl.pipe_rec_on) pipe_records_load();
    std::fprintf(stderr, "[VKGL] pipeline cache: %zu bytes loaded (%s)\n", blob.size(), gl.pipe_tag.c_str());
}

// Writes the new records and the pipeline cache (whenever something new was recorded). Called now and then, and at shutdown.
static void pipe_cache_flush() {
    Globals& gl = *G;
    if (!gl.pipe_rec_on) return;
    const bool warmed = gl.cache_dirty.exchange(false);
    if (gl.rec_new.empty() && !warmed) return;
    const std::string rf = pipe_file("pipelines", ".rec");
    if (!rf.empty() && !gl.rec_new.empty()) {
        mkdir_p(pspvk::cache_directory());
        FILE* fp = std::fopen(rf.c_str(), "ab");
        if (fp) {
            if (std::ftell(fp) == 0) write_rec_header(fp);
            for (auto& r : gl.rec_new) std::fwrite(r.data(), 1, r.size(), fp);
            std::fclose(fp);
        }
    }
    gl.rec_new.clear();
    const std::string cf = pipe_file("pipecache", ".bin");
    size_t n = 0;
    if (!cf.empty() && vkGetPipelineCacheData(gl.dev, gl.pipe_cache, &n, nullptr) == VK_SUCCESS && n > 32) {
        std::vector<char> d(n);
        if (vkGetPipelineCacheData(gl.dev, gl.pipe_cache, &n, d.data()) == VK_SUCCESS) {
            const std::string tmp = cf + ".tmp";
            if (FILE* fp = std::fopen(tmp.c_str(), "wb")) {
                const bool ok = std::fwrite(d.data(), 1, n, fp) == n;
                std::fclose(fp);
                if (ok) { std::remove(cf.c_str()); std::rename(tmp.c_str(), cf.c_str()); } else std::remove(tmp.c_str());
            }
        }
    }
}

static VkPipeline make_pipeline(const PipeKey& k, Program& p) {
    Globals& gl = *G;
    {   // built ahead of play?
        PipeKey w = k; w.prog = prog_id(p.vs_h, p.fs_h);
        std::lock_guard<std::mutex> lk(gl.pre_mutex);
        auto it = gl.pre_pipes.find(w);
        if (it != gl.pre_pipes.end()) { VkPipeline r = it->second; gl.pre_pipes.erase(it); return r; }
    }
    psp_spike::Scope pf_spk_(psp_spike::P_PIPE);
    const auto t0 = std::chrono::steady_clock::now();
    // One depth for a block of pixels would fight with the sharp draws over it (dark stripes): there the depth is left to the chip, pixel by pixel.
    VkPipeline pipe = create_pipeline(k, p.vs, p.fs_shared && !(k.flags & 64) && gl.rate_passes.count((VkRenderPass)(uintptr_t)k.rp) ? p.fs_shared : p.fs);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    {
        if (ms > 4.0) {   // a driver compile in the middle of play: a hitch the player sees
            std::fprintf(stderr, "[VKGL] pipeline compiled during play: %.1f ms (program %016llx/%016llx)\n", ms, (unsigned long long)p.vs_h, (unsigned long long)p.fs_h);
            pspvk::note_compile_miss();
        }
        auto f = gl.rp_fmt.find((VkRenderPass)(uintptr_t)k.rp);
        if (gl.pipe_rec_on && f != gl.rp_fmt.end() && p.vs_h && p.fs_h) {
            PipeRec r; std::memset(&r, 0, sizeof r);
            r.vs_h = p.vs_h; r.fs_h = p.fs_h;
            for (int i = 0; i < 3; i++) r.fmt[i] = (uint32_t)f->second[size_t(i)];
            r.k = k; r.k.prog = 0; r.k.rp = 0;
            std::string b(reinterpret_cast<const char*>(&r), sizeof r);
            if (gl.rec_seen.insert(b).second) gl.rec_new.push_back(std::move(b));
        }
    }
    return pipe;
}

// Build every recorded pipeline ahead of play. With a saved driver cache this only starts a background thread and
// returns. Without one it builds them here, calling `progress(done, total)` on this thread between batches. Returns how
// many were built or are being built.
size_t core_warm_pipelines(void (*progress)(int, int)) {
    if (!G || !G->pipe_rec_on || G->rec_loaded.empty() || G->warm_thread.joinable()) return 0;
    Globals& gl = *G;
    std::unordered_map<uint64_t, VkShaderModule> mods[2];   // by SPIR-V cache key
    auto module = [&](int st, uint64_t h) -> VkShaderModule {
        auto it = mods[st].find(h);
        if (it != mods[st].end()) return it->second;
        VkShaderModule m = VK_NULL_HANDLE;
        std::vector<uint32_t> spv;
        if (pspvk::load_cached_spirv(st ? Stage::Fragment : Stage::Vertex, h, &spv)) {
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            mi.codeSize = spv.size() * 4; mi.pCode = spv.data();
            if (vkCreateShaderModule(gl.dev, &mi, nullptr, &m) != VK_SUCCESS) m = VK_NULL_HANDLE;
        }
        mods[st][h] = m;
        return m;
    };
    struct Job { PipeKey k; VkShaderModule vs, fs; };
    std::vector<Job> jobs;
    for (auto& b : gl.rec_loaded) {
        PipeRec r;
        std::memcpy(&r, b.data(), sizeof r);
        VkShaderModule vs = module(0, r.vs_h), fs = module(1, r.fs_h);
        if (!vs || !fs) continue;
        Job j{r.k, vs, fs};
        j.k.rp = (uint64_t)(uintptr_t)get_rp((VkFormat)r.fmt[0], (VkFormat)r.fmt[1], (VkFormat)r.fmt[2]);
        j.k.prog = prog_id(r.vs_h, r.fs_h);
        jobs.push_back(j);
    }
    std::vector<VkShaderModule> owned;
    for (auto& m : mods) for (auto& kv : m) if (kv.second) owned.push_back(kv.second);
    const size_t total = jobs.size();
    const bool background = gl.cache_loaded;
    auto build = [total, background](std::vector<Job> jobs, std::vector<VkShaderModule> owned, void (*progress)(int, int)) {
        Globals& gl = *G;
        const auto t0 = std::chrono::steady_clock::now();
        const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        const size_t nthreads = std::min<size_t>(background ? 2 : 4, hw);   // beside the game: leave it cores
        size_t done = 0;
        while (done < jobs.size() && !gl.warm_stop.load()) {
            const size_t end = std::min(jobs.size(), done + 24);
            std::atomic<size_t> next{done};
            std::vector<std::thread> pool;
            for (size_t t = 0; t < nthreads; t++)
                pool.emplace_back([&] {
                    for (;;) {
                        const size_t i = next.fetch_add(1);
                        if (i >= end || gl.warm_stop.load()) break;
                        const VkPipeline out = create_pipeline(jobs[i].k, jobs[i].vs, jobs[i].fs);
                        if (!out) continue;
                        std::lock_guard<std::mutex> lk(gl.pre_mutex);
                        if (!gl.pre_pipes.emplace(jobs[i].k, out).second) vkDestroyPipeline(gl.dev, out, nullptr);
                    }
                });
            for (auto& th : pool) th.join();
            done = end;
            if (progress) progress(int(done), int(total));
        }
        for (auto m : owned) vkDestroyShaderModule(gl.dev, m, nullptr);   // a pipeline keeps no reference to its modules
        if (done) gl.cache_dirty.store(true);
        std::fprintf(stderr, "[VKGL] pipeline warm-up%s: %zu of %zu recorded pipelines built in %.0f ms\n", background ? " (background)" : "", done,
                     gl.rec_loaded.size(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    };
    if (background) gl.warm_thread = std::thread(build, std::move(jobs), std::move(owned), nullptr);
    else build(std::move(jobs), std::move(owned), progress);
    return total;
}

static bool integrated() { return g().ctx.props().deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU; }

// The largest ray tracing scene of earlier runs: its buffers are made at start-up. Growing them in a fight waits for the graphics chip and asks the
// kernel for memory (five times in the first second of a 3v3 with NT models). Integrated graphics only: elsewhere it costs card memory and nobody saw a stall.
static void rt_sizes_load() {
    Globals& gl = *G;
    const std::string f = integrated() ? pipe_file("rt_sizes", ".txt") : std::string();
    if (f.empty()) return;
    if (FILE* fp = std::fopen(f.c_str(), "r")) {
        uint32_t v[4];
        if (std::fscanf(fp, "%u %u %u %u", v, v + 1, v + 2, v + 3) == 4 && v[0] <= 4000000 && v[1] <= 3 * 4000000 && v[2] <= 400000 && v[3] <= 1000000)
            for (int k = 0; k < 4; k++) gl.rt_sizes[k] = v[k];
        std::fclose(fp);
    }
}
static void rt_sizes_save() {
    Globals& gl = *G;
    if (!gl.rt_on || gl.rt_warm_thread.joinable()) return;   // (no scene yet)
    static const uint32_t kMin[4] = {30000, 90000, 8192, 16384};   // what record_build starts with
    bool more = false;
    for (int k = 0; k < 4; k++) {
        uint32_t n = 0;
        for (const RtAccel& a : gl.rt) n = std::max(n, a.need()[k]);
        n = std::max(n + n / 16, kMin[k]);
        if (n > gl.rt_sizes[k]) { gl.rt_sizes[k] = n; more = true; }
    }
    const std::string f = more && integrated() ? pipe_file("rt_sizes", ".txt") : std::string();
    if (f.empty()) return;
    if (FILE* fp = std::fopen(f.c_str(), "w")) { std::fprintf(fp, "%u %u %u %u\n", gl.rt_sizes[0], gl.rt_sizes[1], gl.rt_sizes[2], gl.rt_sizes[3]); std::fclose(fp); }
}

// Keeps free room in the memory blocks: a new block is cleared by the kernel (45 ms for 256 MB on the RP6) while the frame that needs it waits.
// VMA keeps one empty block, so a chunk taken and given back leaves its block there.
static void spare_memory() {
    Globals& gl = *G;
    constexpr VkDeviceSize kSpare = VkDeviceSize(96) << 20;
    uint32_t types[2] = {~0u, ~0u};
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R8G8B8A8_UNORM; ii.extent = {1024, 1024, 1}; ii.mipLevels = 1; ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.usage = kTexUsage;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    vmaFindMemoryTypeIndexForImageInfo(gl.vma, &ii, &ai, &types[0]);
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = 1 << 20; bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    VmaAllocationCreateInfo ab{}; ab.usage = VMA_MEMORY_USAGE_CPU_TO_GPU; ab.memoryTypeBits = write_types();
    vmaFindMemoryTypeIndexForBufferInfo(gl.vma, &bi, &ab, &types[1]);
    if (types[1] == types[0]) types[1] = ~0u;
    while (!gl.warm_stop.load()) {
        VmaTotalStatistics st;
        vmaCalculateStatistics(gl.vma, &st);
        for (uint32_t t : types) {
            if (t == ~0u || st.memoryType[t].unusedRangeSizeMax >= kSpare) continue;
            const VkMemoryRequirements mr{kSpare, 65536, 1u << t};
            VmaAllocationCreateInfo ac{}; ac.memoryTypeBits = 1u << t;
            VmaAllocation a;
            if (vmaAllocateMemory(gl.vma, &mr, &ac, &a, nullptr) != VK_SUCCESS) return;   // short of memory: no spare
            vmaFreeMemory(gl.vma, a);
        }
        for (int i = 0; i < 5 && !gl.warm_stop.load(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

static void pipe_warm_stop() {
    Globals& gl = *G;
    gl.warm_stop.store(true);
    if (gl.warm_thread.joinable()) gl.warm_thread.join();
    if (gl.rt_warm_thread.joinable()) gl.rt_warm_thread.join();
    if (gl.spare_thread.joinable()) gl.spare_thread.join();
    rt_sizes_save();
}

static VkDescriptorSet alloc_set1(VkDescriptorSetLayout layout) {
    Frame& f = fr();
    for (;;) {
        if (f.pool_idx < f.pools.size()) {
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = f.pools[f.pool_idx]; ai.descriptorSetCount = 1; ai.pSetLayouts = &layout;
            VkDescriptorSet s;
            if (vkAllocateDescriptorSets(g().dev, &ai, &s) == VK_SUCCESS) return s;
            f.pool_idx++;
            continue;
        }
        const uint32_t sets = f.pools.empty() ? 512 : 2048;   // (a battle frame uses 200-300)
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sets * kMaxSamplerBindings};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = sets; pi.poolSizeCount = 1; pi.pPoolSizes = &ps;
        VkDescriptorPool np; vkcheck(vkCreateDescriptorPool(g().dev, &pi, nullptr, &np), "vkCreateDescriptorPool");
        f.pools.push_back(np);
    }
}

// ------------------------------------------------------------------------------------------------------------------
// Programs
// ------------------------------------------------------------------------------------------------------------------

bool link_program(Program& p) {
    psp_spike::Scope pf_spk_link_(psp_spike::P_PIPE);
    p.linked = false;
    std::string vs, fs;
    for (GLuint sid : p.shaders) {
        Shader* s = get_shader(sid);
        if (!s) continue;
        (s->type == GL_VERTEX_SHADER ? vs : fs) = strip_glsl_version(s->src);
    }
    if (vs.empty() || fs.empty()) { p.log = "missing shader stage"; return false; }
    std::string err;
    ConvertedProgram conv;
    if (!convert_glsl_to_vulkan("", vs, fs, &conv, &err)) { p.log = err; return false; }
    std::vector<uint32_t> vspv, fspv;
    const auto errors = [&] { std::string e; std::istringstream in(err); for (std::string l; std::getline(in, l);) if (l.rfind("WARNING", 0) != 0) e += l + "\n"; return e; };   // callers log the first 500 characters
    if (!compile_cached(Stage::Vertex, conv.vertex, &vspv, &err)) { p.log = "vertex: " + errors(); return false; }
    if (!compile_cached(Stage::Fragment, conv.fragment, &fspv, &err)) { p.log = "fragment: " + errors(); return false; }
    if (conv.ubo_size > kUboRange) { p.log = "uniform block too large"; return false; }
    if (conv.samplers.size() > (size_t)kMaxSamplerBindings) { p.log = "too many samplers"; return false; }
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    VkShaderModule nv, nf;
    mi.codeSize = vspv.size() * 4; mi.pCode = vspv.data(); if (vkCreateShaderModule(g().dev, &mi, nullptr, &nv) != VK_SUCCESS) { p.log = "vkCreateShaderModule"; return false; }
    mi.codeSize = fspv.size() * 4; mi.pCode = fspv.data(); if (vkCreateShaderModule(g().dev, &mi, nullptr, &nf) != VK_SUCCESS) { vkDestroyShaderModule(g().dev, nv, nullptr); p.log = "vkCreateShaderModule"; return false; }
    VkShaderModule nsh = VK_NULL_HANDLE;
    static const std::string own_depth = "gl_FragDepth = gl_FragCoord.z;";
    if (const size_t at = conv.fragment.find(own_depth); at != std::string::npos && g().create_rp2) {
        std::string src = conv.fragment; src.erase(at, own_depth.size());
        std::vector<uint32_t> spv;
        if (compile_cached(Stage::Fragment, src, &spv, &err)) { mi.codeSize = spv.size() * 4; mi.pCode = spv.data(); if (vkCreateShaderModule(g().dev, &mi, nullptr, &nsh) != VK_SUCCESS) nsh = VK_NULL_HANDLE; }
    }
    VkShaderModule ov = p.vs, of = p.fs, os = p.fs_shared;
    if (ov || of) defer([ov, of, os]() { if (os) vkDestroyShaderModule(G->dev, os, nullptr); if (ov) vkDestroyShaderModule(G->dev, ov, nullptr); if (of) vkDestroyShaderModule(G->dev, of, nullptr); });
    p.vs = nv; p.fs = nf; p.fs_shared = nsh;
    p.uid = g().next_gen++;
    p.vs_h = pspvk::cache_hash(Stage::Vertex, conv.vertex); p.fs_h = pspvk::cache_hash(Stage::Fragment, conv.fragment);
    p.conv = std::move(conv);
    p.shadow.assign(p.conv.ubo_size ? p.conv.ubo_size : 16, 0);
    p.dirty = true;
    p.psize_idx = -1;
    for (size_t i = 0; i < p.conv.uniforms.size(); i++) if (p.conv.uniforms[i].name == "u_psize") p.psize_idx = (int)i;
    {
        static const char* const names[5] = {"u_world", "u_view", "u_proj", "u_uvxf", "u_bones"};
        for (int i = 0; i < 5; i++) { const UniformMember* u = p.conv.find(names[i]); p.boff[i] = u ? (int)u->offset : -1; }
        static const char* const eyes[4] = {"u_eye", "u_eye1", "u_eyepos0", "u_eyepos1"};
        for (int i = 0; i < 4; i++) { const UniformMember* u = p.conv.find(eyes[i]); p.eoff[i] = u ? (int)u->offset : -1; }
        p.prev_on = false; p.late = 0; p.eye_slot = -1; p.prev_u.clear();
    }
    p.linked = true;
    return true;
}

// ------------------------------------------------------------------------------------------------------------------
// Draw
// ------------------------------------------------------------------------------------------------------------------

static bool is_attachment_of(const Img* im, const Target& t) { return im == t.color || im == t.color1 || im == t.depth; }

// A draw samples the colour image it renders into (the GE's in-place glow/blur passes). The hardware reads the pre-draw
// contents; Vulkan forbids a feedback loop, so copy the target to a scratch image and sample that.
static Img* snapshot_of(Img& src) {
    Img& sn = g().snap;
    g().snap_idle = 0;
    if (!sn.valid() || sn.w != src.w || sn.h != src.h || sn.fmt != src.fmt) {
        defer_destroy(sn);
        sn = Img{};
        create_img(sn, src.fmt, src.w, src.h, 1, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT, true);
    }
    g_end_reason = "feedback"; end_pass();
    normal_use(src);
    take_io(src, kReads); take_io(sn, kWritesAll);
    VkCommandBuffer cb = main_cb();
    barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    barrier(cb, sn, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy rg{};
    rg.srcSubresource = rg.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    rg.extent = {(uint32_t)src.w, (uint32_t)src.h, 1};
    vkCmdCopyImage(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sn.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
    barrier(cb, sn, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    sn.valid_levels = 1;
    mark_used(sn); mark_used(src);
    g().feedback_draws++;
    return &sn;
}

static uint32_t g_instances = 1;
void set_instances(int n) { g_instances = uint32_t(n); }
bool can_instance() { return G && G->ctx.has_clip_distance(); }
// ---- noted draws (mirror_to, vkgl.h) ----
struct MirrorDraw {
    VkPipeline pipe; float vp[4]; float dr[2]; float bc[4]; uint32_t st_cmask, st_ref, st_wmask;
    uint32_t ubo_off; VkDescriptorSet set0, set1;
    GLuint tex[kMaxSamplerBindings]; uint64_t tex_gen[kMaxSamplerBindings]; int ntex;   // to bring back to the sampled layout; 0 = not a GL texture
    GLuint vb_gl[kMaxAttribs]; VkBuffer vb[kMaxAttribs]; int nb;
    uint32_t first_seg, nseg;
    VkBuffer eb = VK_NULL_HANDLE; GLuint eb_gl = 0; uint32_t first_ix = 0, nix = 0;   // an indexed draw: instead of the segments
};
struct Mirror {   // one of two: the HDR highlight layer and the HUD layer note draws at the same time
    bool on = false, clear = false, depth = true, solid = false;
    GLuint fbo = 0, white = 0;   // white: the same draws once more, onto a target cleared to 1 (vkgl.h mirror_hud)
    GLenum src = 0, dst = 0, asrc = 0, adst = 0; int times = 1;
    uint64_t runs = 1;   // counts this mirror's replays
    std::vector<MirrorDraw> draws;
    std::vector<VkMultiDrawInfoEXT> segs;
};
static Mirror g_mirrors[2];
static void run_one(Mirror& m);
// The noted vertex ranges are released only when neither mirror has draws left to read them.
static void mirror_done(Mirror& m) { m.runs++; if (g_mirrors[0].draws.empty() && g_mirrors[1].draws.empty()) g_mirror_epoch++; }
void mirror_begin(int slot, GLuint fbo, GLenum src, GLenum dst, GLenum asrc, GLenum adst, bool clear, int times, bool depth, bool solid, GLuint white) {
    Mirror& m = g_mirrors[slot];
    if (m.fbo != fbo) { run_one(m); m.fbo = fbo; }
    if (clear) { m.draws.clear(); m.segs.clear(); m.clear = true; }
    m.white = white;
    m.src = src; m.dst = dst; m.asrc = asrc; m.adst = adst; m.times = times; m.depth = depth; m.solid = solid; m.on = true;
}
void mirror_end() { for (Mirror& m : g_mirrors) m.on = false; }
uint64_t mirror_run_count() { return g_mirrors[0].runs; }
void mirror_forget(GLuint fbo) {
    for (Mirror& m : g_mirrors) {
        if (m.fbo != fbo) continue;
        m.draws.clear(); m.segs.clear(); m.clear = false;
        mirror_done(m);
    }
}
void mirror_run() { for (Mirror& m : g_mirrors) run_one(m); }
static void run_one(Mirror& m) {
    m.on = false;
    if (m.draws.empty() && !m.clear) return;
    const Target t = resolve(m.fbo);
    if (t.color) {
        bool ended = false;
        for (MirrorDraw& d : m.draws) for (int b = 0; b < d.ntex; b++) {   // a texture drawn into or uploaded since
            Tex* x = d.tex[b] ? get_tex(d.tex[b]) : nullptr;
            if (!x || x->img.gen != d.tex_gen[b]) continue;
            normal_use(x->img);
            take_io(x->img, kReads);
            if (g().take ? take_img(x->img).t_now != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : x->img.cell->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
                if (!ended) { g_end_reason = "mirror"; end_pass(); ended = true; }
                barrier(main_cb(), x->img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
            mark_used(x->img);
        }
        for (int k = 0; k < 2; k++) {
            const GLuint fbo = k ? m.white : m.fbo;
            if (!fbo) continue;
            ClearReq c{}; c.flags = 1;
            if (k) for (float& v : c.color) v = 1.f;
            begin_pass(fbo, k ? resolve(fbo) : t, m.clear ? &c : nullptr, true);
            VkCommandBuffer cb = main_now();
            const VkRect2D sc{{0, 0}, {(uint32_t)t.w, (uint32_t)t.h}};
            vkCmdSetScissor(cb, 0, 1, &sc);
            const MirrorDraw* p = nullptr;   // the previous draw: only what changed is set again
            for (const MirrorDraw& d : m.draws) {
                if (!p || p->pipe != d.pipe) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipe);
                if (!p || std::memcmp(p->vp, d.vp, sizeof d.vp) != 0 || std::memcmp(p->dr, d.dr, sizeof d.dr) != 0) {
                    const VkViewport v{d.vp[0], d.vp[1], d.vp[2], d.vp[3], d.dr[0], d.dr[1]};
                    vkCmdSetViewport(cb, 0, 1, &v);
                }
                if (!p || std::memcmp(p->bc, d.bc, sizeof d.bc) != 0) vkCmdSetBlendConstants(cb, d.bc);
                if (!p || p->st_wmask != d.st_wmask) vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, d.st_wmask);
                if (!p || p->st_cmask != d.st_cmask) vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, d.st_cmask);
                if (!p || p->st_ref != d.st_ref) vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, d.st_ref);
                if (!p || p->ubo_off != d.ubo_off || p->set0 != d.set0) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g().pipe_layout, 0, 1, &d.set0, 1, &d.ubo_off);
                if (!p || p->set1 != d.set1) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g().pipe_layout, 1, 1, &d.set1, 0, nullptr);
                if (d.nb && (!p || p->nb < d.nb || std::memcmp(p->vb, d.vb, sizeof(VkBuffer) * d.nb) != 0)) {
                    const VkDeviceSize zero[kMaxAttribs] = {};
                    vkCmdBindVertexBuffers(cb, 0, d.nb, d.vb, zero);
                }
                for (int i = 0; i < d.nb; i++) if (Buffer* bf = get_buf(d.vb_gl[i])) if (bf->buf == d.vb[i] && bf->mirror_epoch == g_mirror_epoch) note_read(*bf, bf->note_lo, bf->note_hi);
                if (d.nix) {
                    if (Buffer* bf = get_buf(d.eb_gl)) if (bf->buf == d.eb) note_read(*bf, d.first_ix * 4, (size_t)(d.first_ix + d.nix) * 4);
                    vkCmdBindIndexBuffer(cb, d.eb, 0, VK_INDEX_TYPE_UINT32);
                    vkCmdDrawIndexed(cb, d.nix, 1, d.first_ix, 0, 0);
                } else if (g().multi_draw && d.nseg > 1) {
                    for (uint32_t i = 0; i < d.nseg; i += 256) g().cmd_draw_multi(cb, std::min(256u, d.nseg - i), &m.segs[d.first_seg + i], 1, 0, sizeof(VkMultiDrawInfoEXT));
                } else for (uint32_t i = 0; i < d.nseg; i++) vkCmdDraw(cb, m.segs[d.first_seg + i].vertexCount, 1, m.segs[d.first_seg + i].firstVertex, 0);
                p = &d;
            }
            g().draws += m.segs.size();
            // begin_pass's state cache does not know what was set here
            g_end_reason = "mirror"; end_pass();
        }
    }
    m.draws.clear(); m.segs.clear(); m.clear = false;
    mirror_done(m);
}

void draw_arrays(GLenum mode, GLint first, GLsizei count) { draw_multi(mode, &first, &count, 1); }

// The many short strips of one GE draw as one indexed draw (0xFFFF starts the next strip): a tile-based chip goes through every draw of the
// list again for each tile, whatever its size. False = not possible, draw them one by one. PSPRECOMP_VK_JOIN=0: never;
// =alt (test): on and off in turn, 40 pictures each, so one run can compare both (sp_vk_join).
static bool join_segments(VkCommandBuffer cb, bool strips, const GLint* firsts, const GLsizei* counts, GLsizei n, GLint lo, GLint hi) {
    static const char mode = [] { const char* e = ENV_HOT("PSPRECOMP_VK_JOIN"); return e ? e[0] : '1'; }();
    if (mode == '0' || hi - lo > 0xFFFF || !ab_on("join")) return false;
    if (mode == 'a') {
        static int was = -1;
        const int on = int(g().serial / 40 & 1);
        if (on != was) { was = on; std::fprintf(stderr, "[VKGL] join test: %s\n", on ? "joined" : "one by one"); }
        if (!on) return false;
    }
    Frame& f = fr();
    size_t need = 0;
    for (GLsizei i = 0; i < n; i++) need += size_t(std::max(0, counts[i])) + 1;
    if (!f.idx.map || f.idx_off + need > f.idx.size / 2) return false;
    uint16_t* const base = static_cast<uint16_t*>(f.idx.map) + f.idx_off; uint16_t* o = base;
    for (GLsizei i = 0; i < n; i++) {
        if (counts[i] <= 0) continue;
        if (strips && o != base) *o++ = 0xFFFF;
        const uint32_t a = uint32_t(firsts[i] - lo);
        for (GLsizei j = 0; j < counts[i]; j++) *o++ = uint16_t(a + uint32_t(j));
    }
    const uint32_t cnt = uint32_t(o - base), at = uint32_t(f.idx_off), inst = g_instances;
    if (!cnt) return true;
    f.idx_off += cnt;
    if (!g().idx_bound) { cmd([cb, b = f.idx.buf](const void*) { vkCmdBindIndexBuffer(cb, b, 0, VK_INDEX_TYPE_UINT16); }); g().idx_bound = true; }
    cmd([cb, cnt, inst, at, lo](const void*) { vkCmdDrawIndexed(cb, cnt, inst, at, lo, 0); });
    g().joined_draws++; g().joined_strips += uint64_t(n);
    return true;
}

// ---- uniform memory ----
// One blend job: `n` vec4 of the uniform memory from vec4 `dst` on become a + (b - a) * t. (std430 layout of the blend program)
// The last kEyeTable of them are no jobs but the table of the eyes: entry e (counted from the end) is a slot's two matrices, entry 0 the places of the eyes.
// kind: 0 as it is, 1 an object's placement (psp_turn_axes), 2..4 a projection the late turn applies to (1 + take_late's kind; pad: its number),
// 5 / 6 directions / points in the view space of projection `pad` (take_prev_uniform's turn; xyz only), 7 / 8 its view matrix / the inverse of it.
// 9: copied from that table (pad: the entry, a[0]: the vec4 in it). 10..12: take_eye_uniform's op 1..3 (pad: the entry | the eye << 16).
struct BlendJob { uint32_t dst, n, kind, pad; float a[16], b[16]; };
static_assert(sizeof(BlendJob) == 144, "matches the blend program's Job");
static constexpr size_t kUboChunk = 4u << 20, kTakeUboChunk = 2u << 20, kTakeJobs = 1u << 20;
static constexpr uint32_t kJobAll = (uint32_t)(kTakeJobs / sizeof(BlendJob)), kEyeTable = kTakeEyes + 1, kJobCap = kJobAll - kEyeTable, kPrevUniformJobs = 40, kJobsPerBlock = 4 + 4 + 8 + kPrevUniformJobs;

// A piece of `f` with room for a block of `sz` bytes at f.ubo_off (and, in a take, for its jobs).
static UboChunk* ubo_room(Frame& f, size_t sz) {
    Globals& gl = g();
    const bool tk = gl.take == &f;
    while (f.ubo_idx < f.ubos.size()) {
        UboChunk& c = f.ubos[f.ubo_idx];
        if (f.ubo_off + std::max<size_t>(sz, kUboRange) <= c.b.size && (!tk || c.njobs + kJobsPerBlock <= kJobCap)) return &c;   // (the descriptor covers kUboRange bytes from the offset)
        f.ubo_idx++; f.ubo_off = 0;
    }
    UboChunk c;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = gl.set0_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &gl.set0_layout;
    if (!alloc_buffer(c.b, tk ? kTakeUboChunk : kUboChunk, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | (tk ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT : 0)) || vkAllocateDescriptorSets(gl.dev, &ai, &c.set0) != VK_SUCCESS) {
        static bool said = false; if (!said) { said = true; std::fprintf(stderr, "[VKGL] no more uniform memory (%zu pieces): draws are left out\n", f.ubos.size()); }
        destroy_buffer_now(c.b);
        return nullptr;
    }
    VkDescriptorBufferInfo bi{c.b.buf, 0, kUboRange};
    VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    wr.dstSet = c.set0; wr.dstBinding = 0; wr.descriptorCount = 1; wr.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; wr.pBufferInfo = &bi;
    vkUpdateDescriptorSets(gl.dev, 1, &wr, 0, nullptr);
    if (tk) {
        ai.descriptorPool = gl.blend_pool; ai.pSetLayouts = &gl.blend_dsl;
        if (!alloc_buffer(c.jobs, kTakeJobs, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT) || vkAllocateDescriptorSets(gl.dev, &ai, &c.cset) != VK_SUCCESS) { destroy_buffer_now(c.jobs); destroy_buffer_now(c.b); return nullptr; }
        VkDescriptorBufferInfo b2[2] = {{c.b.buf, 0, VK_WHOLE_SIZE}, {c.jobs.buf, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet w2[2];
        for (int i = 0; i < 2; i++) { w2[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w2[i].dstSet = c.cset; w2[i].dstBinding = (uint32_t)i; w2[i].descriptorCount = 1; w2[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w2[i].pBufferInfo = &b2[i]; }
        vkUpdateDescriptorSets(gl.dev, 2, w2, 0, nullptr);
    }
    f.ubos.push_back(c);
    f.ubo_idx = f.ubos.size() - 1; f.ubo_off = 0;
    return &f.ubos.back();
}

// The jobs of a uniform block just written at `off`: one per matrix whose previous value (take_prev) differs from the recorded one, and one
// for a projection the late turn may change.
static constexpr int kPrevOff[5] = {0, 16, 32, 48, 52};   // world, view, proj, uvxf, bones in Program::prev (floats)
static constexpr int kPrevFloats = 52 + 8 * 16;
static void take_jobs(UboChunk& c, const Program& p, uint32_t off) {
    BlendJob* out = (BlendJob*)c.jobs.map;
    auto job = [&](int member, int at, int nv) {
        const float* a = &p.prev[(size_t)(kPrevOff[member] + at)];
        const uint8_t* b = &p.shadow[(size_t)p.boff[member] + (size_t)at * 4];
        if (std::memcmp(a, b, (size_t)nv * 16) == 0) return;
        BlendJob j;   // (whole, then copied: the job memory may be write-combined)
        j.dst = (off + (uint32_t)p.boff[member]) / 16 + (uint32_t)at / 4; j.n = (uint32_t)nv; j.kind = 0; j.pad = 0;
        std::memcpy(j.a, a, (size_t)nv * 16); std::memcpy(j.b, b, (size_t)nv * 16);
        if (member == 0) { static const bool turn = [] { const char* e = ENV_HOT("PSPRECOMP_INTERP_TURN"); return !(e && e[0] == '0'); }(); j.kind = turn ? 1 : 0; }   // an object's placement
        if (nv < 4) { std::memset(j.a + nv * 4, 0, (size_t)(4 - nv) * 16); std::memset(j.b + nv * 4, 0, (size_t)(4 - nv) * 16); }
        std::memcpy(&out[c.njobs++], &j, sizeof j);
        g().take->info.jobs++;
    };
    if (p.late && p.boff[2] >= 0) {
        const uint8_t* b = &p.shadow[(size_t)p.boff[2]];
        BlendJob j;
        j.dst = (off + (uint32_t)p.boff[2]) / 16; j.n = 4; j.kind = 1u + (uint32_t)p.late; j.pad = (uint32_t)p.late_proj;
        std::memcpy(j.a, p.prev_on ? (const void*)&p.prev[(size_t)kPrevOff[2]] : (const void*)b, 64); std::memcpy(j.b, b, 64);
        std::memcpy(&out[c.njobs++], &j, sizeof j);
        g().take->info.late++;
    }
    if (p.eye_slot >= 0) {
        auto eye = [&](int member, uint32_t n, int entry, int from) {
            if (p.eoff[member] < 0) return;
            BlendJob j{}; j.dst = (off + (uint32_t)p.eoff[member]) / 16; j.n = n; j.kind = 9; j.pad = (uint32_t)entry; j.a[0] = (float)from;
            std::memcpy(&out[c.njobs++], &j, sizeof j); c.eyes = true;
        };
        eye(0, 4, 1 + p.eye_slot, p.eye_which == 2 ? 4 : 0); eye(1, 4, 1 + p.eye_slot, 4); eye(2, 1, 0, 0); eye(3, 1, 0, 4);
    }
    uint32_t left = kPrevUniformJobs;
    for (const auto& u : p.prev_u) {   // whole vec4s: what else is in them stays as recorded
        const uint32_t lo = u.off & ~15u, hi = (u.off + (uint32_t)u.v.size() * 4 + 15u) & ~15u;
        for (uint32_t at = lo; at < hi && left; at += 64) {
            const uint32_t n = std::min(hi - at, 64u), from = std::max(at, u.off), to = std::min(at + n, u.off + (uint32_t)u.v.size() * 4);
            BlendJob j{};
            j.dst = (off + at) / 16; j.n = n / 16;
            std::memcpy(j.b, &p.shadow[at], n); std::memcpy(j.a, j.b, n);
            std::memcpy((char*)j.a + (from - at), (const char*)u.v.data() + (from - u.off), to - from);
            if (u.eye_op) {
                j.kind = 9u + (uint32_t)u.eye_op; j.pad = u.eye_at; c.eyes = true;
                if (u.eye_op > 1) std::memcpy((char*)j.b + (from - at), (const char*)u.now.data() + (from - u.off), to - from);
            } else if (u.turn) { j.kind = 4u + (uint32_t)u.turn; j.pad = (uint32_t)u.proj; g().take->info.late++; }
            else if (std::memcmp(j.a, j.b, n) == 0) continue;
            std::memcpy(&out[c.njobs++], &j, sizeof j);
            g().take->info.jobs++; left--;
        }
    }
    if (!p.prev_on) return;
    for (int m = 0; m < 3; m++) if (p.boff[m] >= 0 && !(m == 2 && p.late)) job(m, 0, 4);
    if (p.boff[3] >= 0) job(3, 0, 1);
    if (p.boff[4] >= 0) for (int k = 0; k < p.prev_bones; k++) job(4, k * 16, 4);
}

struct IndexSrc { GLenum type; size_t offset, lo, hi; };
static void draw_any(GLenum mode, const GLint* firsts, const GLsizei* counts, GLsizei ndraws, const IndexSrc* index);
void draw_multi(GLenum mode, const GLint* firsts, const GLsizei* counts, GLsizei ndraws) { draw_any(mode, firsts, counts, ndraws, nullptr); }
void draw_elements(GLenum mode, GLsizei count, GLenum type, size_t offset, size_t lo, size_t hi) {
    const GLint first = 0; const IndexSrc ix{type, offset, lo, hi};
    if (count > 0 && (type == GL_UNSIGNED_INT || type == GL_UNSIGNED_SHORT)) draw_any(mode, &first, &count, 1, &ix);
}
#ifdef PSPRECOMP_OPENXR
static void note_mover(const Program& p, const PipeKey& k, const VkBuffer* vbufs, VkBuffer ib, VkIndexType type, uint32_t first, uint32_t n, int32_t base);
#endif
// index: one draw of counts[0] vertex numbers from the vertex array's element buffer.
static void draw_any(GLenum mode, const GLint* firsts, const GLsizei* counts, GLsizei ndraws, const IndexSrc* index) {
    Tmr tdraw(&G->t_draw);
    GLState& s = st();
    if (s.discard || ndraws <= 0) return;
    Program* p = get_prog(s.program);
    static const bool trace = ENV_HOT("PSPRECOMP_VK_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, "[VKTRACE] draw prog=%u linked=%d fbo=%u n=%d first=%d count=%d vp=%d,%d,%d,%d blend=%d depth=%d\n", s.program, p ? p->linked : -1, s.draw_fbo, ndraws, firsts[0], counts[0], s.vp[0], s.vp[1], s.vp[2], s.vp[3], s.blend, s.depth_test);
    if (trace && p && p->linked && p->conv.samplers.empty()) {
        Vao* tv = get_vao(s.vao);
        for (int loc = 0; tv && loc < 2; loc++) {
            const Attrib& a = tv->a[loc];
            Buffer* bf = get_buf(a.buffer);
            std::fprintf(stderr, "[VKTRACE]  attr %d en=%d size=%d type=0x%x stride=%d off=%zu buf=%u store=%p map=%p inputs=0x%x\n", loc, a.enabled, a.size, a.type, a.stride, a.offset, a.buffer, bf ? (void*)bf->buf : nullptr, bf ? bf->map : nullptr, p->conv.vertex_inputs);
            if (bf && bf->map && loc == 0) { const float* f = (const float*)((char*)bf->map + a.offset); std::fprintf(stderr, "[VKTRACE]  first floats %g %g | %g %g\n", f[0], f[1], f[6], f[7]); }
        }
        float res[2] = {0, 0};
        if (const pspvk::UniformMember* u = p->conv.find("u_res")) std::memcpy(res, &p->shadow[u->offset], 8);
        std::fprintf(stderr, "[VKTRACE]  u_res %g %g\n", res[0], res[1]);
    }
    if (!p || !p->linked) return;
    Target t = resolve(s.draw_fbo, s.depth_test || s.stencil);
    if (!t.color) return;

    uint32_t topo;
    switch (mode) {
    case GL_POINTS: topo = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    case GL_LINES: topo = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
    case GL_LINE_STRIP: topo = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
    case GL_TRIANGLE_STRIP: topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
    case GL_TRIANGLE_FAN: topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN; break;
    case GL_TRIANGLES: topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    default: return;
    }

    // 1. sampled images: resolve and make sure each is in SHADER_READ_ONLY (outside a render pass).
    const size_t nsamp = p->conv.samplers.size();
    Img* simg[kMaxSamplerBindings] = {};
    VkSampler ssmp[kMaxSamplerBindings] = {};
    bool need_barrier = false;
    for (size_t b = 0; b < nsamp; b++) {
        const int unit = p->unit[b];
        Tex* tx = get_tex(s.unit_tex[unit]);
        Img* im = tx && tx->img.valid() && tx->img.valid_levels > 0 ? &tx->img : nullptr;
        if (im && is_attachment_of(im, t)) {
            if (im == t.depth || im == t.color1) im = nullptr;   // sampling the depth buffer / second target while drawing: not used by the runtime
            else {
                // reuse the snapshot if an earlier binding of this draw already took one
                Img* prev = nullptr;
                for (size_t q = 0; q < b; q++) if (simg[q] == &g().snap) prev = simg[q];
                im = prev ? prev : snapshot_of(*im);
            }
        }
        SamplerParams def;
        const SamplerParams* sp = &def;
        if (Sampler* so = get_sampler(s.unit_sampler[unit])) sp = &so->sp; else if (tx) sp = &tx->sp;
        if (!im) { im = &g().dummy; }
        simg[b] = im;
        ssmp[b] = vk_sampler(*sp, im->valid_levels);
        if (g().take) {
            TakeImg& e = take_img(*im);
            if (!e.in_t) { e.in_t = true; e.t_first = e.t_now = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; }
            else if (e.t_now != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) need_barrier = true;
            if (!e.written) e.loaded = true;
        } else {
            normal_use(*im);
            if (im->cell->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) need_barrier = true;
        }
    }
    if (need_barrier) {
        g_end_reason = "sample-barrier"; end_pass();
        VkCommandBuffer cb = main_cb();
        for (size_t b = 0; b < nsamp; b++) barrier(cb, *simg[b], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    for (size_t b = 0; b < nsamp; b++) mark_used(*simg[b]);

    // 2. render pass
    // Depth is only needed by draws that test it or the stencil (GL: depth writes need the test). Other passes get no depth attachment.
    begin_pass(s.draw_fbo, t, nullptr, s.depth_test || s.stencil);
    const VkCommandBuffer cb = fr().main;   // from here on only through cmd()

    // 3. pipeline
    PipeKey k;
    std::memset(&k, 0, sizeof k);
    k.prog = p->uid;
    k.rp = (uint64_t)(uintptr_t)g().pass_rp;
    k.ncolor = (uint8_t)g().pass_ncolor;
    k.topology = topo;
    const bool has_depth = g().pass_has_depth;
    k.flags = (s.depth_test ? 1 : 0) | (s.depth_mask ? 2 : 0) | (s.stencil ? 4 : 0) | (s.blend ? 8 : 0) | (s.cull ? 16 : 0) | (has_depth ? 32 : 0) | (g().full_rate && g().rate_passes.count(g().pass_rp) ? 64 : 0);
    k.cmask = s.color_mask;
    k.depth_func = (uint8_t)cop(s.depth_func);
    k.stencil_func = (uint8_t)cop(s.stencil_func); k.sfail = (uint8_t)sop(s.sfail); k.zfail = (uint8_t)sop(s.zfail); k.zpass = (uint8_t)sop(s.zpass);
    k.cull = s.cull_mode == GL_BACK ? 0 : s.cull_mode == GL_FRONT ? 1 : 2;
    k.bsrc_rgb = (uint8_t)bfactor(s.bl.src_rgb); k.bdst_rgb = (uint8_t)bfactor(s.bl.dst_rgb);
    k.bsrc_a = (uint8_t)bfactor(s.bl.src_a); k.bdst_a = (uint8_t)bfactor(s.bl.dst_a);
#ifdef PSPRECOMP_OPENXR
    if (s.draw_fbo == 0) g().xr_panel = true;
    if (s.draw_fbo == 0 && s.blend && s.bl.src_rgb == GL_SRC_ALPHA && psp_xr::active()) {   // the panel lies over the scene: its alpha must say how much of the scene it covers
        k.bsrc_a = (uint8_t)bfactor(GL_ONE); k.bdst_a = (uint8_t)bfactor(s.bl.dst_rgb == GL_ONE ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA);
    }
#endif
    k.beq_rgb = (uint8_t)bop(s.bl.eq_rgb); k.beq_a = (uint8_t)bop(s.bl.eq_a);
    Vao* vao = get_vao(s.vao);
    VkBuffer vbufs[kMaxAttribs];
    GLuint vbuf_gl[kMaxAttribs] = {};
    int nb = 0;
    uint32_t nattr = 0;
    for (int loc = 0; loc < kMaxAttribs; loc++) {
        if (!(p->conv.vertex_inputs & (1u << loc))) continue;   // not consumed by the shader
        const Attrib* a = vao ? &vao->a[loc] : nullptr;
        Buffer* bf = a && a->enabled ? get_buf(a->buffer) : nullptr;
        int binding = -1;
        uint32_t fmt, stride, off;
        if (bf && bf->buf) {
            fmt = attr_format(a->size, a->type, a->normalized);
            stride = a->stride ? (uint32_t)a->stride : attr_bytes(a->size, a->type);
            off = (uint32_t)a->offset;
            for (int i = 0; i < nb; i++) if (vbuf_gl[i] == a->buffer && k.strides[i] == stride) { binding = i; break; }
            if (binding < 0) { binding = nb++; vbuf_gl[binding] = a->buffer; vbufs[binding] = bf->buf; k.strides[binding] = stride; }
        } else {
            fmt = VK_FORMAT_R32G32B32A32_SFLOAT; off = 0;
            for (int i = 0; i < nb; i++) if (vbuf_gl[i] == ~0u && k.strides[i] == 0) { binding = i; break; }
            if (binding < 0) { binding = nb++; vbuf_gl[binding] = ~0u; vbufs[binding] = g().dummy_vb.buf; k.strides[binding] = 0; }
        }
        k.attr[nattr][0] = loc; k.attr[nattr][1] = binding; k.attr[nattr][2] = fmt; k.attr[nattr][3] = off; nattr++;
    }
    k.nattr = (uint8_t)nattr; k.nbind = (uint8_t)nb;
    canonical_key(k);
    VkPipeline pipe;
    if (g().last_key_valid && std::memcmp(&k, &g().last_key, sizeof k) == 0) pipe = g().last_pipe;   // same state as the previous draw
    else {
        auto it = g().pipelines.find(k);
        if (it == g().pipelines.end()) { pipe = make_pipeline(k, *p); g().pipelines.emplace(k, pipe); } else pipe = it->second;
        g().last_key = k; g().last_pipe = pipe; g().last_key_valid = pipe != VK_NULL_HANDLE;
    }
    if (!pipe) return;
    if (g().bound_pipe != pipe) { cmd([cb, pipe](const void*) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); }); g().bound_pipe = pipe; }

    // 4. dynamic state
    const int vp[4] = {s.vp[0], s.vp[1], s.vp[2], s.vp[3]};
    int cut[4] = {0, 0, t.w, t.h};   // glScissor (GL orientation, as the picture is stored)
    if (s.scissor) for (int i = 0; i < 2; i++) { const int most = cut[2 + i], a = std::clamp(s.sc_rect[i], 0, most); cut[2 + i] = std::clamp(s.sc_rect[i] + s.sc_rect[2 + i], a, most) - a; cut[i] = a; }
    if (std::memcmp(cut, g().cache_sc, sizeof cut) != 0 || std::memcmp(vp, g().cache_vp, sizeof vp) != 0 || g().cache_dr[0] != s.depth_range[0] || g().cache_dr[1] != s.depth_range[1]) {
        VkViewport v{(float)vp[0], (float)vp[1], (float)vp[2], (float)vp[3], (float)std::clamp(s.depth_range[0], 0.0, 1.0), (float)std::clamp(s.depth_range[1], 0.0, 1.0)};
        const VkRect2D sc{{cut[0], cut[1]}, {(uint32_t)cut[2], (uint32_t)cut[3]}};
        cmd([cb, v, sc](const void*) { vkCmdSetViewport(cb, 0, 1, &v); vkCmdSetScissor(cb, 0, 1, &sc); });
        std::memcpy(g().cache_sc, cut, sizeof cut); std::memcpy(g().cache_vp, vp, sizeof vp); g().cache_dr[0] = s.depth_range[0]; g().cache_dr[1] = s.depth_range[1];
    }
    if (std::memcmp(g().cache_bc, s.blend_color, sizeof s.blend_color) != 0) { cmd([cb](const void* bc) { vkCmdSetBlendConstants(cb, static_cast<const float*>(bc)); }, s.blend_color, sizeof s.blend_color); std::memcpy(g().cache_bc, s.blend_color, sizeof s.blend_color); }
    if (g().cache_st[0] != (int)s.stencil_cmask || g().cache_st[1] != (int)s.stencil_wmask || g().cache_st[2] != s.stencil_ref) {
        const uint32_t cm = s.stencil_cmask & 0xFF, wm = s.stencil_wmask & 0xFF, ref = (uint32_t)s.stencil_ref & 0xFF;
        cmd([cb, cm, wm, ref](const void*) {
            vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, cm);
            vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, wm);
            vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, ref);
        });
        g().cache_st[0] = (int)s.stencil_cmask; g().cache_st[1] = (int)s.stencil_wmask; g().cache_st[2] = s.stencil_ref;
    }

    // 5. uniforms (dynamic UBO) and samplers (descriptor set 1)
    if (p->psize_idx >= 0 && s.point_size_set) {
        const UniformMember& u = p->conv.uniforms[p->psize_idx];
        float cur; std::memcpy(&cur, &p->shadow[u.offset], 4);
        if (cur != s.point_size) { std::memcpy(&p->shadow[u.offset], &s.point_size, 4); p->dirty = true; }
    }
    Frame& f = fr();
    if (p->dirty || p->upload_epoch != f.stream) {
        const size_t sz = (p->shadow.size() + g().ubo_align - 1) & ~size_t(g().ubo_align - 1);
        UboChunk* uc = ubo_room(f, sz);
        if (!uc) return;
        std::memcpy((char*)uc->b.map + f.ubo_off, p->shadow.data(), p->shadow.size());
        if (g().take) {
            g().take->info.blocks++;
            if (p->prev_on || p->late || p->eye_slot >= 0 || !p->prev_u.empty()) take_jobs(*uc, *p, (uint32_t)f.ubo_off);
        }
        p->upload_epoch = f.stream;
        p->last_offset = (uint32_t)f.ubo_off;
        p->last_set0 = uc->set0;
        f.ubo_off += sz;
        p->dirty = false;
    }
    VkDescriptorSet set1 = VK_NULL_HANDLE;
    if (nsamp) {
        uint64_t key = 1469598103934665603ull ^ nsamp;
        for (size_t b = 0; b < nsamp; b++) { key = (key ^ (uint64_t)(uintptr_t)simg[b]->view) * 1099511628211ull; key = (key ^ (uint64_t)(uintptr_t)ssmp[b]) * 1099511628211ull; }
        auto si = f.tex_sets.find(key);
        if (si != f.tex_sets.end()) set1 = si->second;
        else {
            set1 = alloc_set1(g().set1_layout);
            VkDescriptorImageInfo ii[kMaxSamplerBindings]; VkWriteDescriptorSet w[kMaxSamplerBindings];
            // Bindings the program does not use still get a valid descriptor (the layout has all of them).
            for (int b = 0; b < kMaxSamplerBindings; b++) {
                const size_t bb = (size_t)b < nsamp ? (size_t)b : 0;
                ii[b] = {ssmp[bb], simg[bb]->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                w[b] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w[b].dstSet = set1; w[b].dstBinding = b; w[b].descriptorCount = 1;
                w[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[b].pImageInfo = &ii[b];
            }
            vkUpdateDescriptorSets(g().dev, kMaxSamplerBindings, w, 0, nullptr);
            f.tex_sets[key] = set1;
        }
    } else {
        // Programs without samplers still use the shared pipeline layout; bind the dummy set once per frame.
        uint64_t key = 0x5a5a;
        auto si = f.tex_sets.find(key);
        if (si != f.tex_sets.end()) set1 = si->second;
        else {
            set1 = alloc_set1(g().set1_layout);
            VkDescriptorImageInfo ii{vk_sampler(SamplerParams(), 1), g().dummy.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet w[kMaxSamplerBindings];
            for (int b = 0; b < kMaxSamplerBindings; b++) {
                w[b] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w[b].dstSet = set1; w[b].dstBinding = b; w[b].descriptorCount = 1;
                w[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[b].pImageInfo = &ii;
            }
            vkUpdateDescriptorSets(g().dev, kMaxSamplerBindings, w, 0, nullptr);
            f.tex_sets[key] = set1;
        }
    }
    const VkPipelineLayout lay = g().pipe_layout;
    if (g().cache_ubo_off != p->last_offset || g().cache_set0 != p->last_set0) {
        cmd([cb, lay, set0 = p->last_set0, off = p->last_offset](const void*) { vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, lay, 0, 1, &set0, 1, &off); });
        g().cache_ubo_off = p->last_offset; g().cache_set0 = p->last_set0;
    }
    if (g().cache_set1 != set1) {
        cmd([cb, lay, set1](const void*) { vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, lay, 1, 1, &set1, 0, nullptr); });
        g().cache_set1 = set1;
    }

    if (p->conv.uses_rt) {
        // ray-query programs need this frame's acceleration structure; without one the draw is skipped (the scene was not built)
        const Take* tk = g().take;
        if (!g().rt_on || !(tk ? tk->rt_used : g().rt_ready[g().cur])) return;
        cmd([cb, lay, set2 = tk ? tk->rt_set : g().rt_set[g().rt_at]](const void*) { vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, lay, 2, 1, &set2, 0, nullptr); });
    }

    // 6. vertex buffers + draw
    GLint lo = firsts[0], hi = firsts[0] + counts[0];
    {
        for (GLsizei i = 1; i < ndraws; i++) { lo = std::min(lo, firsts[i]); hi = std::max(hi, firsts[i] + counts[i]); }
        for (int loc = 0; loc < kMaxAttribs; loc++) {
            const Attrib* a = vao ? &vao->a[loc] : nullptr;
            if (!a || !a->enabled || !(p->conv.vertex_inputs & (1u << loc))) continue;
            Buffer* bf = get_buf(a->buffer);
            if (!bf) continue;
            const size_t stride = a->stride ? (size_t)a->stride : attr_bytes(a->size, a->type);
            const bool all = index && !index->hi;
            const size_t v0 = index ? index->lo : (size_t)lo, v1 = index ? index->hi : (size_t)hi;
            const size_t r0 = all ? 0 : a->offset + v0 * stride, r1 = all ? bf->size : a->offset + (v1 - 1) * stride + attr_bytes(a->size, a->type);   // end of the last vertex's attribute, not past it
            note_read(*bf, r0, r1);
            if (g_mirrors[0].on || g_mirrors[1].on) {
                const bool more = bf->mirror_epoch == g_mirror_epoch;
                bf->note_lo = more ? std::min(bf->note_lo, r0) : r0; bf->note_hi = more ? std::max(bf->note_hi, r1) : r1;
                bf->mirror_epoch = g_mirror_epoch;
            }
        }
    }
    bool vb_changed = false;
    for (int i = 0; i < nb; i++) if (g().cache_vb[i] != vbufs[i]) vb_changed = true;
    if (vb_changed && nb) {
        cmd([cb, nb](const void* vb) { const VkDeviceSize zero[kMaxAttribs] = {}; vkCmdBindVertexBuffers(cb, 0, nb, static_cast<const VkBuffer*>(vb), zero); }, vbufs, sizeof(VkBuffer) * nb);
        for (int i = 0; i < nb; i++) g().cache_vb[i] = vbufs[i];
    }
    psp_spike::count_draws((unsigned)ndraws);
    const uint32_t inst = g_instances;
#ifdef PSPRECOMP_OPENXR
    const bool mover = g().take && inst == 2 && p->prev_on && p->eye_slot >= 0 && !p->eye_which && s.depth_test && s.depth_mask && has_depth && s.color_mask;
    const size_t idx_was = f.idx_off;
    if (mover) g().take->depth_at[0] = (float)s.depth_range[0], g().take->depth_at[1] = (float)s.depth_range[1];
#endif
    const auto one = [&](GLint c, GLint at) { cmd([cb, inst, c, at](const void*) { vkCmdDraw(cb, (uint32_t)c, inst, (uint32_t)at, 0); }); };
    if (index) {
        const size_t isz = index->type == GL_UNSIGNED_INT ? 4 : 2;
        Buffer* ib = vao ? get_buf(vao->element) : nullptr;
        if (!ib || !ib->buf || index->offset + (size_t)counts[0] * isz > ib->size) return;
        note_read(*ib, index->offset, index->offset + (size_t)counts[0] * isz);
        cmd([cb, inst, b = ib->buf, at = (VkDeviceSize)index->offset, n = (uint32_t)counts[0], type = isz == 4 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16](const void*) { vkCmdBindIndexBuffer(cb, b, at, type); vkCmdDrawIndexed(cb, n, inst, 0, 0, 0); });
        g().idx_bound = false;   // join_segments binds its own buffer again
#ifdef PSPRECOMP_OPENXR
        if (mover) note_mover(*p, k, vbufs, ib->buf, isz == 4 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16, (uint32_t)(index->offset / isz), (uint32_t)counts[0], 0);
#endif
    } else if (ndraws == 1) {
        if (counts[0] > 0) one(counts[0], firsts[0]);
    } else if (join_segments(cb, topo == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP || topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, firsts, counts, ndraws, lo, hi)) {
    } else if (g().multi_draw) {
        VkMultiDrawInfoEXT mi[256];
        for (GLsizei base = 0; base < ndraws; base += 256) {
            const uint32_t n = (uint32_t)std::min<GLsizei>(256, ndraws - base);
            for (uint32_t i = 0; i < n; i++) mi[i] = {(uint32_t)firsts[base + i], (uint32_t)counts[base + i]};
            cmd([cb, inst, n, draw = g().cmd_draw_multi](const void* m) { draw(cb, n, static_cast<const VkMultiDrawInfoEXT*>(m), inst, 0, sizeof(VkMultiDrawInfoEXT)); }, mi, n * sizeof mi[0]);
        }
    } else {
        for (GLsizei i = 0; i < ndraws; i++) if (counts[i] > 0) one(counts[i], firsts[i]);
    }
#ifdef PSPRECOMP_OPENXR
    if (mover && !index) {
        if (f.idx_off != idx_was) note_mover(*p, k, vbufs, f.idx.buf, VK_INDEX_TYPE_UINT16, (uint32_t)idx_was, (uint32_t)(f.idx_off - idx_was), lo);
        else for (GLsizei i = 0; i < ndraws; i++) if (counts[i] > 0) note_mover(*p, k, vbufs, VK_NULL_HANDLE, VK_INDEX_TYPE_UINT16, (uint32_t)firsts[i], (uint32_t)counts[i], 0);
    }
#endif
    g().draws += (uint64_t)ndraws;
    for (Mirror& m : g_mirrors) if (m.on && !p->conv.uses_rt && (&m == &g_mirrors[1] ? !g().take && !(index && index->type != GL_UNSIGNED_INT) : !index)) {   // note the draw for the highlight layer (indexed draws add no light: the caller sees to it) or the HUD layer
        const Target mt = resolve(m.fbo);
        if (mt.color && mt.depth) {
            PipeKey mk = k;
            mk.rp = (uint64_t)(uintptr_t)get_rp(mt.color->fmt, VK_FORMAT_UNDEFINED, mt.depth->fmt);
            mk.ncolor = 1; mk.cmask = 15;
            // the HUD layer has a depth/stencil buffer of its own (the target's at the split): its draws replay with their
            // tests and writes as issued. The highlight layer shares the target's and writes nothing.
            const bool own = &m == &g_mirrors[1];
            mk.flags = (uint8_t)((own ? k.flags : k.flags & ~(m.depth ? 2 : 3)) | 8 | 32);
            if (!own) {
                // the draw's own depth may be in the buffer by now: a strict test would reject it against itself
                if (mk.depth_func == VK_COMPARE_OP_LESS) mk.depth_func = VK_COMPARE_OP_LESS_OR_EQUAL;
                if (mk.depth_func == VK_COMPARE_OP_GREATER) mk.depth_func = VK_COMPARE_OP_GREATER_OR_EQUAL;
                mk.sfail = mk.zfail = mk.zpass = VK_STENCIL_OP_KEEP;
            }
            mk.bsrc_rgb = (uint8_t)bfactor(m.src); mk.bsrc_a = (uint8_t)bfactor(m.asrc); mk.bdst_rgb = (uint8_t)bfactor(m.dst); mk.bdst_a = (uint8_t)bfactor(m.adst);
            mk.beq_rgb = mk.beq_a = VK_BLEND_OP_ADD;
            canonical_key(mk);
            auto it = g().pipelines.find(mk);
            if (it == g().pipelines.end()) it = g().pipelines.emplace(mk, make_pipeline(mk, *p)).first;
            if (it->second) {
                MirrorDraw d{};
                d.pipe = it->second;
                for (int i = 0; i < 4; i++) { d.vp[i] = (float)vp[i]; d.bc[i] = s.blend_color[i]; }
                d.dr[0] = (float)std::clamp(s.depth_range[0], 0.0, 1.0); d.dr[1] = (float)std::clamp(s.depth_range[1], 0.0, 1.0);
                d.st_cmask = s.stencil_cmask & 0xFF; d.st_ref = (uint32_t)s.stencil_ref & 0xFF; d.st_wmask = &m == &g_mirrors[1] ? s.stencil_wmask & 0xFF : 0;
                d.ubo_off = p->last_offset; d.set0 = p->last_set0; d.set1 = set1;
                if (const pspvk::UniformMember* u = m.solid ? p->conv.find("u_alpha_override") : nullptr) {   // its own uniforms: alpha 1
                    const size_t sz = (p->shadow.size() + g().ubo_align - 1) & ~size_t(g().ubo_align - 1);
                    UboChunk* uc = ubo_room(f, sz);
                    if (!uc) continue;
                    std::memcpy((char*)uc->b.map + f.ubo_off, p->shadow.data(), p->shadow.size());
                    const float one = 2.0f;   // 1 + the replacement alpha
                    std::memcpy((char*)uc->b.map + f.ubo_off + u->offset, &one, 4);
                    d.ubo_off = (uint32_t)f.ubo_off; d.set0 = uc->set0;
                    f.ubo_off += sz;
                }
                d.ntex = (int)nsamp;
                for (size_t b = 0; b < nsamp; b++) {
                    Tex* tx = get_tex(s.unit_tex[p->unit[b]]);
                    if (tx && simg[b] == &tx->img) { d.tex[b] = s.unit_tex[p->unit[b]]; d.tex_gen[b] = tx->img.gen; }
                }
                d.nb = nb;
                for (int i = 0; i < nb; i++) { d.vb[i] = vbufs[i]; d.vb_gl[i] = vbuf_gl[i] == ~0u ? 0 : vbuf_gl[i]; }
                d.first_seg = (uint32_t)m.segs.size();
                if (index) if (Buffer* eb = vao ? get_buf(vao->element) : nullptr) { d.eb = eb->buf; d.eb_gl = vao->element; d.first_ix = uint32_t(index->offset / 4); d.nix = (uint32_t)counts[0]; }
                for (int n = 0; !index && n < m.times; n++)
                    for (GLsizei i = 0; i < ndraws; i++) if (counts[i] > 0) m.segs.push_back(VkMultiDrawInfoEXT{(uint32_t)firsts[i], (uint32_t)counts[i]});
                d.nseg = (uint32_t)m.segs.size() - d.first_seg;
                m.draws.push_back(d);
            }
        }
    }
    if (g().take) { g().take->info.draws += (unsigned)ndraws; return; }   // (a take is one piece: it is submitted when it is played)
    // Let the GPU start on what is recorded while the CPU keeps recording (GL drivers stream like this; a frame submitted
    // only at the end would run the CPU and the GPU one after the other).
    if (++g().draws_since_submit >= kSubmitEvery) { g().draws_since_submit = 0; flush(); }
}

void clear(GLbitfield mask) {
    GLState& s = st();
    const bool clr_depth = (mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) != 0;
    Target t = resolve(s.draw_fbo, clr_depth);
    if (!t.color) return;
    if (s.color_mask != 15 && (mask & GL_COLOR_BUFFER_BIT) && !g().warned_mask) { g().warned_mask = true; std::fprintf(stderr, "[VKGL] glClear with a partial colour mask is cleared in full\n"); }
    if (mask & GL_DEPTH_BUFFER_BIT) for (Mirror& m : g_mirrors) if (!m.draws.empty() && t.depth && resolve(m.fbo).depth == t.depth) run_one(m);   // they are tested against this depth
    // A scissored clear (the flash bars along the screen edge) covers only the rectangle: no load-op folding, a clear inside a pass.
    VkClearRect cr{{{0, 0}, {(uint32_t)t.w, (uint32_t)t.h}}, 0, 1};
    bool partial = false;
    if (s.scissor && s.sc_rect[2] > 0 && s.sc_rect[3] > 0) {
        const int x0 = std::clamp(s.sc_rect[0], 0, t.w), y0 = std::clamp(s.sc_rect[1], 0, t.h);
        const int x1 = std::clamp(s.sc_rect[0] + s.sc_rect[2], 0, t.w), y1 = std::clamp(s.sc_rect[1] + s.sc_rect[3], 0, t.h);
        if (x1 <= x0 || y1 <= y0) return;
        if (x0 > 0 || y0 > 0 || x1 < t.w || y1 < t.h) { cr.rect = {{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}}; partial = true; }
    }
    if (partial && !pass_matches(s.draw_fbo, t, clr_depth)) begin_pass(s.draw_fbo, t, nullptr, clr_depth);
    if (!partial && !pass_matches(s.draw_fbo, t, clr_depth)) {
        // Starting a pass on this target: fold the clear into the load op. Aspects not cleared keep LOAD.
        ClearReq c{};
        c.flags = ((mask & GL_COLOR_BUFFER_BIT) ? 1u : 0u) | ((mask & GL_DEPTH_BUFFER_BIT) ? 2u : 0u) | ((mask & GL_STENCIL_BUFFER_BIT) ? 4u : 0u);
        for (int i = 0; i < 4; i++) c.color[i] = s.clear_color[i];
        c.depth = (float)s.clear_depth; c.stencil = (uint32_t)s.clear_stencil & 0xFF;
        begin_pass(s.draw_fbo, t, &c, clr_depth);
        g().clears_folded++;
        return;
    }
    VkClearAttachment ca[3]; uint32_t n = 0;
    if (mask & GL_COLOR_BUFFER_BIT) {
        ca[n] = {}; ca[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca[n].colorAttachment = 0;
        for (int i = 0; i < 4; i++) ca[n].clearValue.color.float32[i] = s.clear_color[i];
        n++;
        if (t.color1) { ca[n] = ca[n - 1]; ca[n].colorAttachment = 1; n++; }
    }
    if (t.depth && g().pass_has_depth && (mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT))) {
        ca[n] = {};
        if (mask & GL_DEPTH_BUFFER_BIT) ca[n].aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
        if (mask & GL_STENCIL_BUFFER_BIT) ca[n].aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
        ca[n].clearValue.depthStencil = {(float)s.clear_depth, (uint32_t)s.clear_stencil & 0xFF};
        n++;
    }
    if (!n) return;
    vkCmdClearAttachments(main_now(), n, ca, 1, &cr);
}

void clear_late(GLbitfield mask) {
    const GLState& s = st();
    const Target t = resolve(s.draw_fbo, true);
    if (!t.color || !t.depth || s.scissor || (mask & GL_COLOR_BUFFER_BIT)) { clear(mask); return; }
    if (mask & GL_DEPTH_BUFFER_BIT) for (Mirror& m : g_mirrors) if (!m.draws.empty() && resolve(m.fbo).depth == t.depth) run_one(m);   // they are tested against this depth
    if (g().pass_active && g().pass_fbo == s.draw_fbo) { g_end_reason = "clear-late"; end_pass(); }
    if (g_late_clears.size() > 32) g_late_clears.clear();   // (buffers that are gone)
    ClearReq& c = g_late_clears[t.depth->gen];
    if (mask & GL_DEPTH_BUFFER_BIT) c.flags |= 2, c.depth = (float)s.clear_depth;
    if (mask & GL_STENCIL_BUFFER_BIT) c.flags |= 4, c.stencil = (uint32_t)s.clear_stencil & 0xFF;
}

void blit(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1, GLbitfield mask, GLenum filter) {
    GLState& s = st();
    const bool depth = (mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) != 0;
    Target src = resolve(s.read_fbo, depth), dst = resolve(s.draw_fbo, depth);
    if ((mask & GL_COLOR_BUFFER_BIT) && (!src.color || !dst.color)) return;
    if (!(mask & GL_COLOR_BUFFER_BIT) && (!src.depth || !dst.depth)) return;
    g_end_reason = "blit"; end_pass();
    for (Img* im : {src.color, src.depth, dst.color, dst.depth}) if (im) normal_use(*im);
    VkCommandBuffer cb = main_cb();
    Img* simg = (mask & GL_COLOR_BUFFER_BIT) ? src.color : src.depth;
    Img* dimg = (mask & GL_COLOR_BUFFER_BIT) ? dst.color : dst.depth;
    if (!simg || !dimg) return;
#ifdef PSPRECOMP_OPENXR
    if (s.draw_fbo == 0) g().xr_panel = true;   // our settings and the save dialogs, once they stand still, are a copy and not a draw
#endif
    if (simg == dimg && sx0 == dx0 && sy0 == dy0 && sx1 == dx1 && sy1 == dy1) return;   // a copy onto itself
    if (simg == dimg) { std::fprintf(stderr, "[VKGL] blit within one image is not supported (read fbo %u, draw fbo %u, mask 0x%x, src %d,%d-%d,%d dst %d,%d-%d,%d)\n", s.read_fbo, s.draw_fbo, mask, sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1); return; }
    auto whole = [&](const Img* di) { return std::min(dx0, dx1) <= 0 && std::min(dy0, dy1) <= 0 && std::max(dx0, dx1) >= di->w && std::max(dy0, dy1) >= di->h; };
    if (g().passprof) { char lb[64]; std::snprintf(lb, sizeof lb, "blit %s %dx%d -> %dx%d", mask & GL_COLOR_BUFFER_BIT ? "colour" : "depth", sx1 - sx0, sy1 - sy0, dx1 - dx0, dy1 - dy0); pp_mark(cb, lb); }
    auto do_blit = [&](Img* si, Img* di, VkImageAspectFlags asp, VkFilter flt) {
        take_io(*si, kReads); take_io(*di, whole(di) && asp == di->aspect ? kWritesAll : kWritesPart);
        barrier(cb, *si, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        barrier(cb, *di, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        mark_used(*si); mark_used(*di);
        VkImageBlit b{};
        b.srcSubresource = {asp, 0, 0, 1}; b.dstSubresource = {asp, 0, 0, 1};
        b.srcOffsets[0] = {sx0, sy0, 0}; b.srcOffsets[1] = {sx1, sy1, 1};
        b.dstOffsets[0] = {dx0, dy0, 0}; b.dstOffsets[1] = {dx1, dy1, 1};
        vkCmdBlitImage(cb, si->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, di->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, flt);
    };
    if (mask & GL_COLOR_BUFFER_BIT) do_blit(src.color, dst.color, VK_IMAGE_ASPECT_COLOR_BIT, filter == GL_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    if (depth && src.depth && dst.depth && src.depth != dst.depth) {
        const VkImageAspectFlags asp = VK_IMAGE_ASPECT_DEPTH_BIT | ((mask & GL_STENCIL_BUFFER_BIT) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        if (sx1 - sx0 == dx1 - dx0 && sy1 - sy0 == dy1 - dy0 && sx1 > sx0 && sy1 > sy0) {   // same size: a copy (the depth format may not support blits)
            take_io(*src.depth, kReads); take_io(*dst.depth, whole(dst.depth) && asp == dst.depth->aspect ? kWritesAll : kWritesPart);
            barrier(cb, *src.depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            barrier(cb, *dst.depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            mark_used(*src.depth); mark_used(*dst.depth);
            VkImageCopy rg{};
            rg.srcSubresource = {asp, 0, 0, 1}; rg.dstSubresource = {asp, 0, 0, 1};
            rg.srcOffset = {sx0, sy0, 0}; rg.dstOffset = {dx0, dy0, 0}; rg.extent = {(uint32_t)(sx1 - sx0), (uint32_t)(sy1 - sy0), 1};
            vkCmdCopyImage(cb, src.depth->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.depth->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
        } else do_blit(src.depth, dst.depth, asp, VK_FILTER_NEAREST);
    }
    if (g().passprof) pp_mark(cb, "other");
}

// IEEE half -> float (the fp16 HDR framebuffer is read back as 8-bit screenshots: clamped to 0..1).
static float half_to_float(uint16_t h) {
    const uint32_t e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? std::ldexp((float)m, -24) : e == 31 ? (m ? 0.f : 65504.f) : std::ldexp((float)(m | 1024), (int)e - 25);
    return (h & 0x8000) ? -v : v;
}

bool read_pixels(int x, int y, int w, int h, GLenum fmt, GLenum type, void* out) {
    Target src = resolve(st().read_fbo);
    if (!src.color || w <= 0 || h <= 0) return false;
    if (g().take) take_break("read-back");
    normal_use(*src.color);
    g_end_reason = "readpix"; end_pass();
    VkCommandBuffer cb = main_cb();
    barrier(cb, *src.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    mark_used(*src.color);
    Buffer rb;
    const bool f16 = src.color->fmt == VK_FORMAT_R16G16B16A16_SFLOAT;
    const size_t bytes = (size_t)w * h * (f16 ? 8 : 4);
    if (!alloc_buffer(rb, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)) return false;
    VkBufferImageCopy rg{};
    rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageOffset = {x, y, 0}; rg.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
    vkCmdCopyImageToBuffer(cb, src.color->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.buf, 1, &rg);
    finish();
    vmaInvalidateAllocation(g().vma, rb.alloc, 0, VK_WHOLE_SIZE);
    const uint8_t* p = (const uint8_t*)rb.map;
    uint8_t* o = (uint8_t*)out;
    const size_t npx = (size_t)w * h;
    if (src.color->fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && type == GL_FLOAT) {   // 11/11/10-bit floats: halves without the sign and low mantissa bits
        const uint32_t* hp = (const uint32_t*)rb.map;
        float* of = (float*)out;
        for (size_t i = 0; i < npx; i++) {
            of[i * 4] = half_to_float((uint16_t)((hp[i] & 0x7FF) << 4)); of[i * 4 + 1] = half_to_float((uint16_t)(((hp[i] >> 11) & 0x7FF) << 4));
            of[i * 4 + 2] = half_to_float((uint16_t)((hp[i] >> 22) << 5)); of[i * 4 + 3] = 1.f;
        }
        destroy_buffer_now(rb);
        return true;
    }
    if (f16 && type == GL_FLOAT) {   // raw values (highlight layer statistics): fp16 -> float, not clamped
        const uint16_t* hp = (const uint16_t*)rb.map;
        float* of = (float*)out;
        for (size_t i = 0; i < npx * 4; i++) of[i] = half_to_float(hp[i]);
        destroy_buffer_now(rb);
        return true;
    }
    if (f16) {
        const uint16_t* hp = (const uint16_t*)rb.map;
        const bool bgra = fmt == GL_BGRA;
        for (size_t i = 0; i < npx; i++)
            for (int c = 0; c < 4; c++) {
                float v = half_to_float(hp[i * 4 + c]);
                v = v < 0.f ? 0.f : v > 1.f ? 1.f : v;
                o[i * 4 + (bgra && c < 3 ? 2 - c : c)] = (uint8_t)(v * 255.f + 0.5f);
            }
    } else if (fmt == GL_BGRA) for (size_t i = 0; i < npx; i++) { o[i*4+0] = p[i*4+2]; o[i*4+1] = p[i*4+1]; o[i*4+2] = p[i*4+0]; o[i*4+3] = p[i*4+3]; }
    else std::memcpy(o, p, bytes);
    destroy_buffer_now(rb);
    (void)type;
    return true;
}

// ------------------------------------------------------------------------------------------------------------------
// Takes: a recorded frame the GPU draws again with blended matrices (vkgl.h)
// ------------------------------------------------------------------------------------------------------------------
// A take is a recording of its own (fr() is the take while it lasts): its command buffers, descriptor sets, uniform and staging memory
// live until it is retired. Two command buffers: the uploads, run once before the first play, and the drawing, run by every play. Playing
// puts them between two command buffers of the normal stream, so everything on the queue stays in one order. Three things differ from a
// normal frame:
//  - Image layouts. What an image looks like when the take is played is not known while it is recorded: the take notes the layout its first
//    use needs and the one it leaves (TakeImg), and each play brings the images there first.
//  - Contents. A play must not see what the play before drew: an image the take reads and later overwrites is copied before the first play
//    and put back before the others (TakeImg::keep). Targets that start with a full clear need nothing. Takes that are played together
//    (take_group) count as one: what one of them reads and a later one overwrites is kept too, what an earlier one draws is not.
//  - Matrices. Each uniform block whose matrices moved since the previous game frame has jobs {place, previous, recorded}: a compute
//    program writes the blend into the take's uniform memory before the drawing runs.
//  - Late turn. The view can be turned once more when a picture is shown (TakeTurn): the projections that draw the scene are multiplied by it.
// Objects a take uses (images, buffers, framebuffers) are freed when the newest take that uses them is retired: played or dropped, and its
// last play finished on the GPU. Takes retire in order.

static constexpr int kTakes = 24;   // (made as they are needed: about 4 with one view, 5 times the views with split screen)

static const char* const kBlendShader = R"(#version 450
layout(local_size_x = 64) in;
struct Job { uint dst; uint n; uint kind; uint pad; vec4 a[4]; vec4 b[4]; };
layout(set = 0, binding = 0, std430) writeonly buffer Dst { vec4 d[]; } dst;
layout(set = 0, binding = 1, std430) readonly buffer Jobs { Job j[]; } jobs;
layout(push_constant) uniform PC { float t; uint n; uint kind; uint projs; mat4 turn; } pc;   // kind 0: the blend; 2..4: the late turn of that kind of job
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.n) return;
    uint to = jobs.j[i].dst, n = jobs.j[i].n, kind = jobs.j[i].kind;
    if (kind >= 10u) {
        if (pc.kind != 9u) return;
        uint s = pc.projs - (jobs.j[i].pad & 0xffffu);
        mat4 m;
        for (uint k = 0u; k < 4u; ++k) m[k] = (jobs.j[i].pad >> 16) == 0u ? jobs.j[s].a[k] : jobs.j[s].b[k];
        for (uint k = 0u; k < n; ++k) {
            if (kind == 10u) { dst.d[to + k] = m[k]; continue; }
            vec3 a = jobs.j[i].a[k].xyz, b = jobs.j[i].b[k].xyz;
            dst.d[to + k].xyz = (m * vec4(a + (b - a) * pc.t, kind == 12u ? 1.0 : 0.0)).xyz;
        }
        return;
    }
    if (kind == 9u) {   // the eyes of the picture shown: pc.projs is the table's first entry, it counts down
        if (pc.kind != 9u) return;
        uint s = pc.projs - jobs.j[i].pad, c = uint(jobs.j[i].a[0].x);
        for (uint k = 0u; k < n; ++k) { uint q = c + k; dst.d[to + k] = q < 4u ? jobs.j[s].a[q] : jobs.j[s].b[q - 4u]; }
        return;
    }
    if (pc.kind == 9u) return;
    if (kind >= 2u) {
        bool turns = jobs.j[i].pad < 32u && ((pc.projs >> jobs.j[i].pad) & 1u) != 0u;   // (else no projection's)
        if (pc.kind != (turns ? (kind >= 5u ? 2u : kind) : 0u)) return;
        if (kind >= 7u) {
            mat4 a, b;
            for (uint k = 0u; k < 4u; ++k) { a[k] = jobs.j[i].a[k]; b[k] = jobs.j[i].b[k]; }
            if (kind == 8u) { a = inverse(a); b = inverse(b); }
            mat4 v = a + (b - a) * pc.t;
            if (turns) v = pc.turn * v;
            if (kind == 8u) v = inverse(v);
            for (uint k = 0u; k < 4u; ++k) dst.d[to + k] = v[k];
            return;
        }
        if (kind >= 5u) {
            for (uint k = 0u; k < n; ++k) {
                vec3 a = jobs.j[i].a[k].xyz, b = jobs.j[i].b[k].xyz, o = a + (b - a) * pc.t;
                dst.d[to + k].xyz = turns ? (pc.turn * vec4(o, kind == 6u ? 1.0 : 0.0)).xyz : o;
            }
            return;
        }
        if (turns) {
            mat4 m;
            for (uint k = 0u; k < 4u; ++k) { vec4 a = jobs.j[i].a[k], b = jobs.j[i].b[k]; m[k] = a + (b - a) * pc.t; }
            for (uint k = 0u; k < 4u; ++k) dst.d[to + k] = m * pc.turn[k];
            return;
        }
    } else if (pc.kind != 0u) return;
    if (kind == 1u) {   // psp_turn_axes (psp_turn.h)
        for (uint k = 0u; k < 3u; ++k) {
            vec3 a = jobs.j[i].a[k].xyz, b = jobs.j[i].b[k].xyz, o = a + (b - a) * pc.t;
            float aa = dot(a, a), bb = dot(b, b), ab = dot(a, b);
            if (aa > 0.0 && bb > 0.0 && !(ab > 0.0 && ab * ab >= 0.9801 * aa * bb)) {
                float la = sqrt(aa), lb = sqrt(bb), l = la + (lb - la) * pc.t, oo = dot(o, o);
                o = oo > 0.01 * l * l ? o * (l / sqrt(oo)) : pc.t < 0.5 ? a * (l / la) : b * (l / lb);
            }
            dst.d[to + k] = vec4(o, 0.0);
        }
        vec3 p = jobs.j[i].a[3].xyz, q = jobs.j[i].b[3].xyz;
        dst.d[to + 3u] = vec4(p + (q - p) * pc.t, 1.0);
        return;
    }
    for (uint k = 0u; k < n; ++k) { vec4 a = jobs.j[i].a[k], b = jobs.j[i].b[k]; dst.d[to + k] = a + (b - a) * pc.t; }
}
)";

static const char* const kVtxShader = R"(#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) writeonly buffer Dst { uint d[]; } dst;
layout(set = 0, binding = 1, std430) readonly buffer Src { uint s[]; } src;
layout(push_constant) uniform PC { uint to, from, n, stride, fmask, umask; float t; } pc;
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.n) return;
    uint m = pc.fmask | pc.umask, w = uint(bitCount(m)), a = pc.from + i * 2u * w, to = pc.to + i * pc.stride;
    while (m != 0u) {
        uint bit = uint(findLSB(m)), p = src.s[a], c = src.s[a + w];
        m &= m - 1u; a++;
        if (p == c) dst.d[to + bit] = c;
        else if (((pc.umask >> bit) & 1u) != 0u) dst.d[to + bit] = packUnorm4x8(mix(unpackUnorm4x8(p), unpackUnorm4x8(c), pc.t));
        else dst.d[to + bit] = floatBitsToUint(mix(uintBitsToFloat(p), uintBitsToFloat(c), pc.t));
    }
}
)";

static bool blend_ready() {
    Globals& gl = g();
    if (gl.blend_state) return gl.blend_state > 0;
    gl.blend_state = -1;
    std::vector<uint32_t> spv; std::string err;
    if (!compile_cached(Stage::Compute, kBlendShader, &spv, &err)) { std::fprintf(stderr, "[TAKE] blend program: %s (frames in between are drawn by the CPU path)\n", err.c_str()); return false; }
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; si.codeSize = spv.size() * 4; si.pCode = spv.data();
    VkShaderModule sm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(gl.dev, &si, nullptr, &sm) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding b[2] = {};
    for (uint32_t i = 0; i < 2; i++) { b[i].binding = i; b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; }
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = 2; li.pBindings = b;
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pli.setLayoutCount = 1; pli.pSetLayouts = &gl.blend_dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pr;
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kMaxChunks};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp.maxSets = kMaxChunks; dp.poolSizeCount = 1; dp.pPoolSizes = &ps;
    dp.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;   // (take_free_memory)
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main", nullptr};
    bool ok = vkCreateDescriptorSetLayout(gl.dev, &li, nullptr, &gl.blend_dsl) == VK_SUCCESS && vkCreatePipelineLayout(gl.dev, &pli, nullptr, &gl.blend_pl) == VK_SUCCESS
              && vkCreateDescriptorPool(gl.dev, &dp, nullptr, &gl.blend_pool) == VK_SUCCESS;
    ci.layout = gl.blend_pl;
    ok = ok && vkCreateComputePipelines(gl.dev, gl.pipe_cache, 1, &ci, nullptr, &gl.blend_pipe) == VK_SUCCESS;
    vkDestroyShaderModule(gl.dev, sm, nullptr);
    if (!ok) { std::fprintf(stderr, "[TAKE] the blend pipeline could not be made\n"); return false; }
    gl.blend_state = 1;
    return true;
}

static bool vtx_ready() {
    Globals& gl = g();
    if (gl.vtx_state || !blend_ready()) return gl.vtx_state > 0;
    gl.vtx_state = -1;
    std::vector<uint32_t> spv; std::string err;
    if (!compile_cached(Stage::Compute, kVtxShader, &spv, &err)) { std::fprintf(stderr, "[TAKE] vertex program: %s (effects placed by the CPU move at 30 Hz)\n", err.c_str()); return false; }
    VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; si.codeSize = spv.size() * 4; si.pCode = spv.data();
    VkShaderModule sm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(gl.dev, &si, nullptr, &sm) != VK_SUCCESS) return false;
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Take::Vtx::pc)};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pli.setLayoutCount = 1; pli.pSetLayouts = &gl.blend_dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pr;
    bool ok = vkCreatePipelineLayout(gl.dev, &pli, nullptr, &gl.vtx_pl) == VK_SUCCESS;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main", nullptr};
    ci.layout = gl.vtx_pl;
    ok = ok && vkCreateComputePipelines(gl.dev, gl.pipe_cache, 1, &ci, nullptr, &gl.vtx_pipe) == VK_SUCCESS;
    vkDestroyShaderModule(gl.dev, sm, nullptr);
    if (!ok) { std::fprintf(stderr, "[TAKE] the vertex pipeline could not be made\n"); return false; }
    gl.vtx_state = 1;
    return true;
}
// A vertex job of the take being recorded; where its words go (per vertex those of the frame before, then the ones as recorded), or null.
static uint32_t* take_vertex_job(VkBuffer dst, size_t off, size_t stride, size_t n, unsigned fmask, unsigned umask) {
    if (!n || (off & 3) || (stride & 3) || !vtx_ready()) return nullptr;
    Take& k = *g().take;
    int nw = 0;
    for (int i = 0; i < 32; i++) nw += ((fmask | umask) >> i) & 1u;
    const size_t words = n * (size_t)nw * 2;
    if ((k.vsrc_used + words) * 4 > k.vsrc.size) {   // (no play has read it yet: the take is still being recorded)
        // The next jobs read from a new, bigger one. Never copied over: the CPU reads the card's memory at some 40 MB/s (a stutter of 250 ms for each of
        // the first takes of a fight with NT models). PSPRECOMP_TAKE_VSRC_COPY_OLD=1: copied, as before.
        static const bool copy_old = ENV_HOT("PSPRECOMP_TAKE_VSRC_COPY_OLD") != nullptr;
        Buffer nb;
        if (!alloc_buffer(nb, std::max<size_t>(std::max<size_t>(k.vsrc.size * 2, 256u << 10), (k.vsrc_used + words) * 4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) return nullptr;
        if (copy_old && k.vsrc.buf) {
            std::memcpy(nb.map, k.vsrc.map, k.vsrc_used * 4);
            for (Take::Vtx& v : k.vtx) if (v.srcb == k.vsrc.buf) v.srcb = nb.buf;
            destroy_buffer_now(k.vsrc);
        } else {
            if (k.vsrc.buf) k.vsrc_full.push_back(k.vsrc);
            k.vsrc_used = 0;
        }
        k.vsrc = nb;
    }
    uint32_t* d = (uint32_t*)k.vsrc.map + k.vsrc_used;
    Take::Vtx v{};
    v.dst = dst; v.srcb = k.vsrc.buf;
    v.pc = {(uint32_t)(off / 4), (uint32_t)k.vsrc_used, (uint32_t)n, (uint32_t)(stride / 4), fmask, umask, 1.f};
    k.vtx.push_back(v);
    k.vsrc_used += words;
    k.info.verts += (unsigned)n;
    return d;
}
static void take_vertices_in(VkBuffer dst, size_t off, size_t stride, size_t n, const void* prev, const void* cur, unsigned fmask, unsigned umask) {
    uint32_t* d = take_vertex_job(dst, off, stride, n, fmask, umask);
    if (!d) return;
    int word[32], nw = 0;
    for (int i = 0; i < 32; i++) if (((fmask | umask) >> i) & 1u) word[nw++] = i;
    const char* p = (const char*)prev; const char* c = (const char*)cur;
    if (nw * 4 == (int)stride && nw == 3) for (size_t i = 0; i < n; i++, p += 12, c += 12, d += 6) { std::memcpy(d, p, 12); std::memcpy(d + 3, c, 12); }   // positions only: the ray-traced triangles
    else for (size_t i = 0; i < n; i++, p += stride, c += stride) {
        for (int j = 0; j < nw; j++) std::memcpy(d++, p + word[j] * 4, 4);
        for (int j = 0; j < nw; j++) std::memcpy(d++, c + word[j] * 4, 4);
    }
}
// Vertices of S floats, of which the first W are blended.
template <int S, int W> static void part_words(uint32_t* d, const float* p, const float* c, size_t n) {
    for (; n--; p += S, c += S, d += 2 * W) { std::memcpy(d, p, W * 4); std::memcpy(d + W, c, W * 4); }
}
// Parts laid one after the other from the start of `dst` on: world positions (3 floats) or clip positions and a material byte (5, the byte stays).
static bool take_parts_in(VkBuffer dst, size_t stride, const PspTriPart* parts, size_t n, unsigned fmask) {
    size_t nv = 0; bool moves = false;
    for (size_t i = 0; i < n; i++) { nv += parts[i].nv; moves = moves || parts[i].was; }
    const bool pos = stride == 12 && fmask == 0x7u;
    if (!moves || !(pos || (stride == 20 && fmask == 0xFu))) return false;
    uint32_t* d = take_vertex_job(dst, 0, stride, nv, fmask, 0);
    if (!d) return false;
    struct Run { uint32_t* d; const float *p, *c; size_t n; bool pos; };
    static thread_local std::vector<Run> runs;
    runs.clear();
    constexpr size_t kRun = 8192;
    const size_t S = stride / 4, W = pos ? 6 : 8;
    for (size_t i = 0; i < n; i++) {
        const PspTriPart& q = parts[i]; const float* was = q.was ? q.was : q.v;
        for (size_t o = 0; o < q.nv; o += kRun) runs.push_back({d + o * W, was + o * S, q.v + o * S, std::min(kRun, q.nv - o), pos});
        d += q.nv * W;
    }
    const auto one = [](void* c, size_t i) { const Run& r = static_cast<const Run*>(c)[i]; if (r.pos) part_words<3, 3>(r.d, r.p, r.c, r.n); else part_words<5, 4>(r.d, r.p, r.c, r.n); };
    if (nv < kRun) for (size_t i = 0; i < runs.size(); i++) one(runs.data(), i); else psp_par_for(runs.size(), one, runs.data());
    return true;
}
bool take_parts(GLuint id, size_t stride, const PspTriPart* parts, size_t n, unsigned fmask) {
    Buffer* b = G && G->take ? get_buf(id) : nullptr;
    return b && b->buf && take_parts_in(b->buf, stride, parts, n, fmask);
}
void take_vertices(GLuint id, size_t off, size_t stride, size_t n, const void* prev, const void* cur, unsigned fmask, unsigned umask) {
    if (!G || !G->take) return;
    Buffer* b = get_buf(id);
    if (b && b->buf) take_vertices_in(b->buf, off, stride, n, prev, cur, fmask, umask);
}
// The triangles (9 floats) of the ray-traced scene that moved: one job per run of them, short gaps included. True = there are some.
static bool take_triangles(VkBuffer dst, size_t n, const float* prev, const float* cur, size_t off = 0) {
    if (!prev || !vtx_ready()) return false;
    constexpr size_t kGap = 256;
    bool any = false;
    for (size_t i = 0; i < n;) {
        if (!std::memcmp(prev + i * 9, cur + i * 9, 36)) { i++; continue; }
        size_t end = i + 1;
        for (size_t j = end; j < n && j < end + kGap; j++) if (std::memcmp(prev + j * 9, cur + j * 9, 36)) end = j + 1;
        take_vertices_in(dst, off + i * 36, 12, (end - i) * 3, prev + i * 9, cur + i * 9, 0x7u, 0);
        any = true; i = end;
    }
    return any;
}
// The descriptor sets of a finished take's vertex jobs: its stores and its source are final now.
static void take_vertices_end(Take& k) {
    Globals& gl = g();
    if (k.vtx.empty()) return;
    if (!k.vpool) {
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 32};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp.maxSets = 16; dp.poolSizeCount = 1; dp.pPoolSizes = &ps;
        if (vkCreateDescriptorPool(gl.dev, &dp, nullptr, &k.vpool) != VK_SUCCESS) { k.vtx.clear(); return; }
    } else vkResetDescriptorPool(gl.dev, k.vpool, 0);
    for (size_t i = 0; i < k.vtx.size(); i++) {
        Take::Vtx& v = k.vtx[i];
        for (size_t j = 0; j < i && !v.set; j++) if (k.vtx[j].dst == v.dst && k.vtx[j].srcb == v.srcb) v.set = k.vtx[j].set;
        if (v.set) continue;
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = k.vpool; ai.descriptorSetCount = 1; ai.pSetLayouts = &gl.blend_dsl;
        if (vkAllocateDescriptorSets(gl.dev, &ai, &v.set) != VK_SUCCESS) { k.vtx.resize(i); return; }   // (more than 16 stores in one take: the rest stays as recorded)
        VkDescriptorBufferInfo bi[2] = {{v.dst, 0, VK_WHOLE_SIZE}, {v.srcb, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet w[2] = {};
        for (uint32_t q = 0; q < 2; q++) { w[q].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[q].dstSet = v.set; w[q].dstBinding = q; w[q].descriptorCount = 1; w[q].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[q].pBufferInfo = &bi[q]; }
        vkUpdateDescriptorSets(gl.dev, 2, w, 0, nullptr);
    }
}

// Close the open command buffer of the normal stream, run `cb` after it, and carry on in a new one.
static void splice(VkCommandBuffer cb) {
    Frame& f = nf();
    main_cb();
    vkEndCommandBuffer(f.main); f.seq.push_back(f.main);
    f.seq.push_back(cb);
    f.main = new_cb(f);   // (the GPU time stamp pair of the first one stays open)
    static_cast<PassState&>(g()) = PassState{};
}

static void take_play_one(Take& k, float t, const TakeTurn* turn = nullptr, const TakeEyes* eyes = nullptr) {
    Globals& gl = g();
    g_end_reason = "take"; end_pass();
    VkCommandBuffer cb = main_cb();
    if (gl.passprof) pp_mark(cb, "take blend");
    std::vector<VkImageMemoryBarrier>& ib = gl.take_ib;
    ib.clear();
    auto to = [&](ImgCell* cell, VkImage image, VkImageAspectFlags aspect, int levels, VkImageLayout nl) {
        if (cell->layout == nl) return;
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = cell->layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.oldLayout = cell->layout; b.newLayout = nl;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image; b.subresourceRange = {aspect, 0, (uint32_t)levels, 0, 1};
        ib.push_back(b);
        cell->layout = nl;
    };
    auto sync = [&] {   // everything before this point, then everything after it
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, (uint32_t)ib.size(), ib.data());
        ib.clear();
    };
    if (!k.played && k.u) {
        for (TakeImg& e : k.imgs) if (e.in_u) to(e.cell, e.image, e.aspect, e.levels, e.u_first);
        sync();
        splice(k.u);
        cb = nf().main;
        for (TakeImg& e : k.imgs) if (e.in_u) { e.cell->layout = e.u_now; e.cell->used_serial = gl.serial; }
    }
    // contents the drawing uses and then overwrites
    bool copies = false;
    for (TakeImg& e : k.imgs) {
        if (!e.in_t || !e.loaded || e.before || !(e.written || e.after)) continue;
        if (!k.played) {
            const bool ds = (e.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0;
            if (e.cell->layout == VK_IMAGE_LAYOUT_UNDEFINED) continue;   // never drawn into so far: there is nothing to keep
            if (!create_img(e.keep, e.fmt, e.w, e.h, 1, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (ds ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_SAMPLED_BIT), e.aspect)) continue;
            gl.take_keeps++;
        }
        if (!e.keep.valid()) continue;
        copies = true;
        to(e.cell, e.image, e.aspect, e.levels, k.played ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        to(e.keep.cell, e.keep.image, e.aspect, 1, k.played ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    }
    if (!k.info.late || (turn && !turn->projs)) turn = nullptr;
    const bool turning = turn ? !k.turned || std::memcmp(turn, &k.turn, sizeof *turn) != 0 : k.turned;
    const bool blend = ((k.info.jobs != 0 || k.info.late != 0 || !k.vtx.empty()) && t != k.blend_t) || turning || eyes;
    if (copies || blend) sync();
    if (copies)
        for (TakeImg& e : k.imgs) {
            if (!e.keep.valid()) continue;
            VkImageCopy rg{};
            rg.srcSubresource = rg.dstSubresource = {e.aspect, 0, 0, 1};
            rg.extent = {(uint32_t)e.w, (uint32_t)e.h, 1};
            vkCmdCopyImage(cb, k.played ? e.keep.image : e.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, k.played ? e.image : e.keep.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
        }
    if (eyes) {
        static BlendJob tab[kEyeTable];
        const int n = std::min(eyes->n, kTakeEyes);
        auto entry = [&](int e) -> BlendJob& { return tab[kEyeTable - 1 - (uint32_t)e]; };
        std::memcpy(entry(0).a, eyes->pos, 16); std::memcpy(entry(0).b, eyes->pos + 4, 16);
        for (int i = 0; i < n; i++) { std::memcpy(entry(1 + i).a, eyes->table + i * 32, 64); std::memcpy(entry(1 + i).b, eyes->table + i * 32 + 16, 64); }
        const size_t from = kEyeTable - 1 - (size_t)n;
        constexpr size_t most = 65536 / sizeof(BlendJob);   // of one vkCmdUpdateBuffer
        for (UboChunk& c : k.ubos)
            if (c.njobs && c.eyes)
                for (size_t i = from; i < kEyeTable; i += most) vkCmdUpdateBuffer(cb, c.jobs.buf, (kJobCap + i) * sizeof(BlendJob), std::min(most, kEyeTable - i) * sizeof(BlendJob), tab + i);
        sync();
    }
    if (blend) {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gl.blend_pipe);
        for (UboChunk& c : k.ubos) {
            if (!c.njobs) continue;
            struct { float t; uint32_t n, kind, projs; float turn[16]; } pc{t, c.njobs, 0, turn ? turn->projs : 0u, {}};
            static_assert(sizeof pc == 80, "matches the blend program's PC");
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gl.blend_pl, 0, 1, &c.cset, 0, nullptr);
            for (uint32_t kind = 0; kind <= (turn ? 4u : 0u); kind += kind ? 1 : 2) {   // 0, then one round per kind of turn
                pc.kind = kind;
                if (kind) std::memcpy(pc.turn, kind == 2 ? turn->view : kind == 3 ? turn->clip : turn->mark, sizeof pc.turn);
                vkCmdPushConstants(cb, gl.blend_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
                vkCmdDispatch(cb, (c.njobs + 63) / 64, 1, 1);
            }
            if (eyes && c.eyes) {
                pc.kind = 9; pc.projs = kJobAll - 1;
                vkCmdPushConstants(cb, gl.blend_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
                vkCmdDispatch(cb, (c.njobs + 63) / 64, 1, 1);
            }
        }
        if (!k.vtx.empty()) {
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gl.vtx_pipe);
            VkDescriptorSet bound = VK_NULL_HANDLE;
            for (Take::Vtx& v : k.vtx) {
                if (v.set != bound) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gl.vtx_pl, 0, 1, &v.set, 0, nullptr);
                bound = v.set;
                v.pc.t = t;
                vkCmdPushConstants(cb, gl.vtx_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof v.pc, &v.pc);
                vkCmdDispatch(cb, (v.pc.n + 63) / 64, 1, 1);
            }
        }
        k.blend_t = t;
        k.turned = turn != nullptr;
        if (turn) k.turn = *turn;
    }
    if (k.rt_used && (k.rt_t < 0.f || (k.rt_moves && t != k.rt_t))) {   // (the late turn moves the camera only, not the world)
        sync();
        if (gl.passprof) pp_mark(cb, "rt acceleration structure build");
        k.rt.record(cb);
        k.rt_t = t;
    }
    if (gl.passprof) pp_mark(cb, "take");
    for (TakeImg& e : k.imgs) if (e.in_t) to(e.cell, e.image, e.aspect, e.levels, e.t_first);
    sync();
    if (k.t) splice(k.t);
    for (TakeImg& e : k.imgs) if (e.in_t) { e.cell->layout = e.t_now; e.cell->used_serial = gl.serial; if (e.written) e.cell->view = k.id; }
    if (gl.passprof) pp_mark(nf().main, "other");
    k.played = true;
    k.last_serial = std::max(k.last_serial, gl.serial);
    gl.take_done = std::max(gl.take_done, k.id);
    gl.take_plays++;
}

// Play what was recorded up to `id` and never played.
static void take_catch_up(uint64_t id) {
    for (Take* k : g().take_q) if (k->id <= id && k->closed && !k->played) { take_play_one(*k, 1.f); g().take_unseen++; }
}

// Gives back what a retired take keeps for the next one (about 5 MB, more after a stage load).
static void take_free_memory(Take& k) {
    Globals& gl = g();
    for (UboChunk& u : k.ubos) {
        vkFreeDescriptorSets(gl.dev, gl.set0_pool, 1, &u.set0);
        vkFreeDescriptorSets(gl.dev, gl.blend_pool, 1, &u.cset);
        destroy_buffer_now(u.b); destroy_buffer_now(u.jobs);
    }
    k.ubos.clear();
    destroy_buffer_now(k.stage); destroy_buffer_now(k.vsrc);
    if (k.moves_set) vkFreeDescriptorSets(gl.dev, gl.set0_pool, 1, &k.moves_set);
    k.moves_set = VK_NULL_HANDLE; destroy_buffer_now(k.moves);
    for (Buffer& b : k.vsrc_full) destroy_buffer_now(b);
    k.vsrc_full.clear();
    if (k.rt.ready()) k.rt.destroy();
    k.stage_off = k.stage_over = 0;
}

// Free the takes that are done with, oldest first.
static void take_retire() {
    Globals& gl = g();
    if (gl.take) return;   // (only between two recordings)
    if (!gl.take_q.empty()) gl.take_idle = 0;
    else if (!gl.take_keep && gl.take_idle < kIdleFrames && ++gl.take_idle == kIdleFrames) for (Take* k : gl.take_free) take_free_memory(*k);   // nothing records any more: a menu after a fight
    while (!gl.take_q.empty()) {
        Take* k = gl.take_q.front();
        if (!k->dead || !k->closed) break;
        if (!k->played) take_play_one(*k, 1.f);
        if (k->last_serial > gl.completed_serial) break;
        vkResetCommandPool(gl.dev, k->pool, 0);
        k->cb_next = 0; k->main_open = k->upload_open = false; k->u = k->t = VK_NULL_HANDLE;
        for (TakeImg& e : k->imgs) if (e.keep.valid()) destroy_img_now(e.keep);
        k->imgs.clear();
        for (auto& d : k->deferred) d();
        k->deferred.clear();
        gl.take_q.pop_front();
        gl.take_free.push_back(k);
    }
    gl.take_lo = gl.take_q.empty() ? gl.take_next : gl.take_q.front()->id;
}

bool take_supported() { return G && blend_ready(); }
bool take_recording() { return G && G->take != nullptr; }

unsigned long long take_begin() {
    if (!G || G->take || !blend_ready()) return 0;
    Globals& gl = g();
    mirror_run();   // notes point into the memory of the recording they were made in (also in take_end)
    if (gl.take_free.empty()) {
        if ((int)gl.take_all.size() >= kTakes) return 0;
        std::unique_ptr<Take> n(new Take());
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; ci.queueFamilyIndex = gl.ctx.queue_family();
        if (vkCreateCommandPool(gl.dev, &ci, nullptr, &n->pool) != VK_SUCCESS) return 0;
        if (gl.frames[0].idx.map) alloc_buffer(n->idx, 4u << 20, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);   // (without it: strips one by one)
        gl.take_free.push_back(n.get());
        gl.take_all.push_back(std::move(n));
    }
    g_end_reason = "take"; end_pass();
    Take* k = gl.take_free.back(); gl.take_free.pop_back();
    if (gl.passprof && !k->pp && gl.frames[0].pp) {
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = kPpMax;
        vkCreateQueryPool(gl.dev, &qi, nullptr, &k->pp);
    }
    pp_read(*k, "take: ");   // (of its last play)
    recording_reset(*k);
    k->id = gl.take_next++;
    k->closed = k->played = k->dead = k->grouped = false;
    k->blend_t = 1.f; k->turned = false; k->last_serial = 0;
    k->vtx.clear(); k->vsrc_used = 0;
    k->movers.clear(); k->moves_used = 0;
    if (!k->vsrc_full.empty()) {   // one that holds all of it from now on
        size_t all = k->vsrc.size;
        for (Buffer& b : k->vsrc_full) { all += b.size; destroy_buffer_now(b); }
        k->vsrc_full.clear();
        Buffer nb;
        if (alloc_buffer(nb, all, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) { destroy_buffer_now(k->vsrc); k->vsrc = nb; }
    }
    k->rt_used = k->rt_moves = false; k->rt_t = -1.f;
    k->info = TakeInfo{};
    gl.take_q.push_back(k);
    gl.take_lo = gl.take_q.front()->id;
    gl.take = k;
    static_cast<PassState&>(gl) = PassState{};
    gl.take_count++;
    return k->id;
}

bool take_end(TakeInfo* info) {
    if (!G || !G->take) return false;
    Globals& gl = g();
    Take* k = gl.take;
    mirror_run();
    g_end_reason = "take-end"; end_pass();
    if (k->upload_open) { vkEndCommandBuffer(k->upload); k->u = k->upload; k->upload_open = false; }
    if (k->main_open) { pp_mark(k->main, "end"); vkEndCommandBuffer(k->main); k->t = k->main; k->main_open = false; }
    take_vertices_end(*k);
    k->closed = true;
    k->info.images = (unsigned)k->imgs.size();
    for (const TakeImg& e : k->imgs) if (e.in_t && e.loaded && e.written) k->info.kept++;
    if (info) *info = k->info;
    gl.take = nullptr;
    static_cast<PassState&>(gl) = PassState{};
    return true;
}

static void take_break(const char* why) {
    Globals& gl = g();
    Take* k = gl.take;
    if (gl.take_breaks++ < 5) std::fprintf(stderr, "[TAKE] take %llu ended early: %s\n", (unsigned long long)k->id, why);
    take_end(nullptr);
    take_catch_up(k->id);
    k->dead = true;
}

bool take_play(unsigned long long id, float t, const TakeTurn* turn, const TakeEyes* eyes) {
    if (!G || G->take) return false;
    Globals& gl = g();
    Take* k = nullptr;
    for (Take* q : gl.take_q) if (q->id == id && q->closed) k = q;
    if (!k || (k->dead && k->played)) return false;
    take_catch_up(id - 1);
    take_play_one(*k, std::clamp(t, 0.f, 1.f), turn, eyes);
    if (Globals::Seen& w = gl.warp.now; eyes && eyes->world) {
        w.ok = true; w.take = id; w.t = std::clamp(t, 0.f, 1.f);
        std::memcpy(w.world, eyes->world, sizeof w.world); std::memcpy(w.view, eyes->view, sizeof w.view); w.scene.assign(eyes->scene, eyes->scene + eyes->n);
    } else w.ok = false;
    return true;
}

void take_view(unsigned long long id) { if (G) G->take_shown = id; }
unsigned take_unseen() { return G ? std::exchange(G->take_unseen, 0u) : 0u; }
void take_drop(unsigned long long id) { if (G) for (Take* k : G->take_q) if (k->id <= id) k->dead = true; }
void take_drop_one(unsigned long long id) { if (G) for (Take* k : G->take_q) if (k->id == id) k->dead = true; }
void take_group(const unsigned long long* ids, int n) {
    if (!G) return;
    Take* k[8]; int m = 0;
    for (int i = 0; i < n && m < 8; i++) for (Take* q : G->take_q) if (q->id == ids[i] && q->closed) { k[m++] = q; break; }
    if (m < 2 || k[0]->grouped) return;
    static std::vector<std::pair<VkImage, int>> drawn;   // (render thread)
    drawn.clear();
    for (int i = 0; i < m; i++) { k[i]->grouped = true; for (const TakeImg& e : k[i]->imgs) if (e.in_t && e.written) drawn.push_back({e.image, i}); }
    for (int i = 0; i < m; i++) {
        if (k[i]->played) continue;   // (drawn already, for what came after it: what it read then is not known any more)
        for (TakeImg& e : k[i]->imgs) if (e.in_t && e.loaded)
            for (const auto& d : drawn) if (d.first == e.image) { if (d.second < i) e.before = true; else if (d.second > i) e.after = true; }
    }
}
void take_drop_all() {
    if (!G) return;
    if (G->take) take_break("dropped");
    take_catch_up(~0ull);
    for (Take* k : G->take_q) k->dead = true;
}

void take_prev(const TakePrev* v) {
    if (!G || !G->take) return;
    Program* p = get_prog(st().program);
    if (!p || !p->linked) return;
    if (!v) { if (p->prev_on) { p->prev_on = false; p->dirty = true; } return; }
    if (p->prev.empty()) p->prev.assign((size_t)kPrevFloats, 0.f);
    const int nb = std::clamp(v->nbones, 0, 8);
    bool ch = !p->prev_on || p->prev_bones != nb;
    auto put = [&](int m, const float* s, size_t n) {
        float* d = &p->prev[(size_t)kPrevOff[m]];
        if (std::memcmp(d, s, n * sizeof(float)) != 0) { std::memcpy(d, s, n * sizeof(float)); ch = true; }
    };
    put(0, v->world, 16); put(1, v->view, 16); put(2, v->proj, 16); put(3, v->uvxf, 4);
    if (nb) put(4, v->bones, (size_t)nb * 16);
    p->prev_on = true; p->prev_bones = nb;
    if (ch) p->dirty = true;   // the block already written goes with the other previous values
}

void take_prev_uniform(int loc, const float* v, int n, int turn, int proj) {
    if (proj < 0 && turn < 3) turn = 0;
    if (!G || !G->take) return;
    Program* p = get_prog(st().program);
    if (!p || !p->linked || loc < 0 || (size_t)loc >= p->conv.uniforms.size()) return;
    auto it = std::find_if(p->prev_u.begin(), p->prev_u.end(), [&](const auto& u) { return u.loc == loc; });
    if (!v) { if (it != p->prev_u.end()) { p->prev_u.erase(it); p->dirty = true; } return; }
    const UniformMember& m = p->conv.uniforms[(size_t)loc];
    if (it == p->prev_u.end()) {
        if (!turn) for (const UniformMember& o : p->conv.uniforms)   // a whole number is no float: the blend could flush it to 0
            if (&o != &m && o.type.find("vec") == std::string::npos && o.type != "float" && o.type.compare(0, 3, "mat") != 0 && o.offset < ((m.offset + m.size + 15u) & ~15u) && o.offset + o.size > (m.offset & ~15u)) {
                static bool said = false; if (!said) { said = true; std::fprintf(stderr, "[TAKE] %s shares its place with %s: not blended\n", m.name.c_str(), o.name.c_str()); }
                return;
            }
        it = p->prev_u.insert(p->prev_u.end(), {loc, m.offset, {}});
    }
    const std::vector<float> now(v, v + std::min((size_t)n, (size_t)m.size / 4));
    if (it->v != now || it->turn != turn || it->proj != proj) { it->v = now; it->turn = turn; it->proj = proj; p->dirty = true; }
}

void take_eye_uniform(int loc, int op, int slot, int eye, const float* was, const float* now, int n) {
    if (!G || !G->take || slot < 0) return;
    Program* p = get_prog(st().program);
    if (!p || !p->linked || loc < 0 || (size_t)loc >= p->conv.uniforms.size()) return;
    const UniformMember& m = p->conv.uniforms[(size_t)loc];
    n = std::min(n, (int)(m.size / 4));
    Program::PrevUniform u{loc, m.offset, op == 1 ? std::vector<float>((size_t)n) : std::vector<float>(was, was + n)};
    u.eye_op = op; u.eye_at = (uint32_t)(1 + slot) | (uint32_t)eye << 16;
    if (op > 1) u.now.assign(now, now + n);
    const auto it = std::find_if(p->prev_u.begin(), p->prev_u.end(), [&](const auto& o) { return o.loc == loc; });
    if (it == p->prev_u.end()) p->prev_u.push_back(u); else *it = u;
    p->dirty = true;
}

void take_late(int kind, int proj) {
    if (!G || !G->take) return;
    Program* p = get_prog(st().program);
    if (!p || !p->linked || (p->late == kind && p->late_proj == proj)) return;
    p->late = kind; p->late_proj = proj;
    p->dirty = true;
}

void take_eyes(int slot, int which) {
    if (!G || !G->take) return;
    Program* p = get_prog(st().program);
    if (!p || !p->linked || (p->eye_slot == slot && p->eye_which == which)) return;
    p->eye_slot = slot; p->eye_which = which;
    p->dirty = true;
}

// Test aid (vkgl.h)
static std::vector<std::pair<uint64_t, Img>> g_pics;   // Img::gen of the original, its copy
template <class F> static void each_picture(F&& fn) {
    std::unordered_set<Img*> seen;
    auto one = [&](Img* im) { if (im && im->valid() && im->cell->layout != VK_IMAGE_LAYOUT_UNDEFINED && seen.insert(im).second) fn(*im); };
    for (auto& f : g().fbo) {
        if (!f) continue;
        if (Tex* t = get_tex(f->color_tex)) one(&t->img);
        if (Tex* t = get_tex(f->color_tex1)) one(&t->img);
        if (Tex* t = get_tex(f->depth_tex)) one(&t->img);
        if (Rbo* r = get_rbo(f->color_rb)) one(&r->img);
        if (Rbo* r = get_rbo(f->depth_rb)) one(&r->img);
    }
}
static void picture_copy(VkCommandBuffer cb, Img& from, Img& to) {
    barrier(cb, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    barrier(cb, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy rg{};
    rg.srcSubresource = rg.dstSubresource = {from.aspect, 0, 0, 1};
    rg.extent = {(uint32_t)from.w, (uint32_t)from.h, 1};
    vkCmdCopyImage(cb, from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
    mark_used(from); mark_used(to);
}
void pictures_save() {
    if (!G || G->take) return;
    g_end_reason = "check"; end_pass();
    for (auto& p : g_pics) defer_destroy(p.second);
    g_pics.clear();
    VkCommandBuffer cb = main_cb();
    each_picture([&](Img& im) {
        const bool ds = (im.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0;
        Img c;
        if (!create_img(c, im.fmt, im.w, im.h, 1, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (ds ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_SAMPLED_BIT), im.aspect)) return;
        picture_copy(cb, im, c);
        g_pics.push_back({im.gen, c});
    });
}
void pictures_restore() {
    if (!G || G->take) return;
    g_end_reason = "check"; end_pass();
    VkCommandBuffer cb = main_cb();
    each_picture([&](Img& im) { for (auto& p : g_pics) if (p.first == im.gen) { picture_copy(cb, p.second, im); break; } });
}

static void takes_destroy() {   // (the device is idle)
    Globals& gl = g();
    gl.take = nullptr;
    for (auto& k : gl.take_all) {
        for (TakeImg& e : k->imgs) if (e.keep.valid()) destroy_img_now(e.keep);
        for (auto& d : k->deferred) d();
        k->deferred.clear();
        for (auto p : k->pools) vkDestroyDescriptorPool(gl.dev, p, nullptr);
        for (auto& u : k->ubos) { destroy_buffer_now(u.b); destroy_buffer_now(u.jobs); }
        destroy_buffer_now(k->stage);
        destroy_buffer_now(k->vsrc); destroy_buffer_now(k->moves);
        for (Buffer& b : k->vsrc_full) destroy_buffer_now(b);
        k->rt.destroy();
        destroy_buffer_now(k->idx);
        if (k->vpool) vkDestroyDescriptorPool(gl.dev, k->vpool, nullptr);
        if (k->pp) vkDestroyQueryPool(gl.dev, k->pp, nullptr);
        if (k->pool) vkDestroyCommandPool(gl.dev, k->pool, nullptr);
    }
    gl.take_q.clear(); gl.take_free.clear(); gl.take_all.clear();
    if (gl.vtx_pipe) vkDestroyPipeline(gl.dev, gl.vtx_pipe, nullptr);
    if (gl.vtx_pl) vkDestroyPipelineLayout(gl.dev, gl.vtx_pl, nullptr);
    if (gl.blend_pipe) vkDestroyPipeline(gl.dev, gl.blend_pipe, nullptr);
    if (gl.blend_pl) vkDestroyPipelineLayout(gl.dev, gl.blend_pl, nullptr);
    if (gl.blend_pool) vkDestroyDescriptorPool(gl.dev, gl.blend_pool, nullptr);
    if (gl.blend_dsl) vkDestroyDescriptorSetLayout(gl.dev, gl.blend_dsl, nullptr);
}

// ------------------------------------------------------------------------------------------------------------------
// Init / present
// ------------------------------------------------------------------------------------------------------------------


static bool create_fb0(int w, int h) {
    if (g().fb0_color.valid()) {
        defer_destroy(g().fb0_color); defer_destroy(g().fb0_depth);
        g().fb0_color = Img{}; g().fb0_depth = Img{};
        if (g().fb0.fb) { VkFramebuffer old = g().fb0.fb; defer([old]() { vkDestroyFramebuffer(G->dev, old, nullptr); }); g().fb0.fb = VK_NULL_HANDLE; }
        if (g().fb0.fb_nd) { VkFramebuffer old = g().fb0.fb_nd; defer([old]() { vkDestroyFramebuffer(G->dev, old, nullptr); }); g().fb0.fb_nd = VK_NULL_HANDLE; }
    }
    // An HDR swapchain needs a float default framebuffer: the final pass (psp_post.cpp) writes scRGB nits / 80, or the PQ-encoded signal, into it.
    const VkFormat fb0_fmt = g().ctx.swapchain().hdr ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    if (!create_img(g().fb0_color, fb0_fmt, w, h, 1, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT, false, g().ctx.plain_screen())) return false;
    g().fb0_color.valid_levels = 1;
    g().fb0_w = w; g().fb0_h = h;
    // start black
    VkCommandBuffer cb = upload_cb();
    barrier(cb, g().fb0_color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue cv{}; VkImageSubresourceRange rg{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, g().fb0_color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &rg);
    barrier(cb, g().fb0_color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    return true;
}

static bool g_xr_no_rays = false;   // the headset's software refused a device with ray queries
bool core_init(SDL_Window* w, int vsync, std::string* err) {
    G = new Globals();
    Globals& gl = *G;
    gl.window = w; gl.vsync = vsync;
    ContextOptions o;
    o.window = w;
    o.validation = ENV_HOT("PSPRECOMP_VK_VALIDATION") != nullptr;
    // Always ask for ray query when the GPU has it (needs a 1.2 instance); the settings rows / PSPRECOMP_VK_RT, _REFL decide whether it is used.
    o.want_ray_query = !ENV_HOT("PSPRECOMP_VK_NO_RT");
    gl.validation = o.validation;
    if (const char* d = ENV_HOT("PSPRECOMP_VK_DEVICE")) { if (*d >= '0' && *d <= '9') o.device_index = std::atoi(d); else o.device_name = d; }
#ifdef PSPRECOMP_OPENXR
    if (psp_vr::headset_wanted()) {
        std::string xerr;
        if (psp_xr::start(&xerr)) {
            o.xr = true; if (g_xr_no_rays) o.want_ray_query = false;
#ifdef __ANDROID__
            o.window = nullptr;   // (nobody sees it)
#endif
        }
        else psp_vr::no_headset(xerr.c_str());
    }
#endif
    const auto again = [&](const std::string& why) { psp_vr::no_headset(why.c_str()); err->clear(); return core_init(w, vsync, err); };   // the headset does not work with this device: once more without it
    if (!gl.ctx.init(o, err)) {
#ifdef PSPRECOMP_OPENXR
        psp_xr::stop();
#endif
        delete G; G = nullptr;
        if (o.xr && o.want_ray_query) {   // the headset's software makes the device: some may not take the ray query extensions
            std::fprintf(stderr, "[XR] %s; once more without ray tracing\n", err->c_str());
            g_xr_no_rays = true; err->clear(); return core_init(w, vsync, err);
        }
        return o.xr && again(*err);
    }
    psp_startup_mark("Vulkan device up");
    gl.dev = gl.ctx.device();
    gl.vma = (VmaAllocator)gl.ctx.allocator();
    int dw = 0, dh = 0;
    SDL_Vulkan_GetDrawableSize(w, &dw, &dh);
    if (const char* he = ENV_HOT("PSPRECOMP_HDR"); he && he[0]) gl.ctx.set_hdr_wanted(he[0] != '0');
    else gl.ctx.set_hdr_auto();
#ifdef PSPRECOMP_OPENXR
    if (o.xr) gl.ctx.set_hdr_wanted(false);
    if (o.xr && !psp_xr::create_session(gl.ctx.instance(), gl.ctx.physical(), gl.dev, gl.ctx.queue_family(), err)) { core_shutdown(); return again(*err); }
    if (o.xr) {
        std::string e; if (gl.ctx.surface() && !gl.ctx.create_swapchain(dw, dh, 0, &e)) std::fprintf(stderr, "[XR] no picture on the monitor: %s\n", e.c_str());
        psp_xr::panel_size(&dw, &dh);
    } else
#endif
    if (!gl.ctx.create_swapchain(dw, dh, vsync, err)) { core_shutdown(); return false; }
    psp_startup_mark("Vulkan swapchain up");
    gl.ts_period = gl.ctx.props().limits.timestampPeriod;
    gl.passprof_env = ENV_HOT("PSPRECOMP_VK_PASSPROF") != nullptr;
    gl.passprof = gl.passprof_env;
    { const char* sy = ENV_HOT("PSPRECOMP_VK_SYNC"); g_narrow_sync = sy && !std::strcmp(sy, "narrow"); }
    if (gl.ctx.has_multi_draw() && !ENV_HOT("PSPRECOMP_VK_NO_MULTIDRAW")) {
        gl.cmd_draw_multi = (PFN_vkCmdDrawMultiEXT)vkGetDeviceProcAddr(gl.dev, "vkCmdDrawMultiEXT");
        gl.multi_draw = gl.cmd_draw_multi != nullptr;
    }
    if (gl.ctx.rate_texel().width) gl.create_rp2 = (PFN_vkCreateRenderPass2KHR)vkGetDeviceProcAddr(gl.dev, "vkCreateRenderPass2KHR");
    if (const char* e = ENV_HOT("PSPRECOMP_XR_FOVEATION"); e && gl.create_rp2) { gl.fov_env = true; if (std::sscanf(e, "%f,%f", &gl.fov_at[0], &gl.fov_at[1]) != 2) gl.fov_at[0] = 0; }
    std::fprintf(stderr, "[VKGL] multi-draw: %s\n", gl.multi_draw ? "VK_EXT_multi_draw" : "loop of vkCmdDraw");
    if (const char* e = ENV_HOT("PSPRECOMP_VK_AB")) { gl.ab_every = std::max(0, std::atoi(e)); if (const char* c = std::strchr(e, ',')) gl.ab_what = c + 1; }
    gl.no_present = ENV_HOT("PSPRECOMP_VK_NO_PRESENT") != nullptr;
    { const char* e = ENV_HOT("PSPRECOMP_PRESENT_TIMED"); gl.timed_env = e && *e && std::strcmp(e, "0") != 0; }
    if (const char* e = ENV_HOT("PSPRECOMP_VK_SUBMIT_EVERY")) kSubmitEvery = std::atoi(e) > 0 ? std::atoi(e) : 1 << 30;
    gl.ubo_align = (uint32_t)std::max<VkDeviceSize>(256, gl.ctx.props().limits.minUniformBufferOffsetAlignment);

    // depth/stencil format
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(gl.ctx.physical(), VK_FORMAT_D24_UNORM_S8_UINT, &fp);
    if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) && (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) gl.depth_fmt = VK_FORMAT_D24_UNORM_S8_UINT;   // depth "blits" are same-size copies (no blit feature needed)

    std::fprintf(stderr, "[VKGL] depth/stencil format %s, sync mode %s, driver %u, vendor 0x%x\n", gl.depth_fmt == VK_FORMAT_D24_UNORM_S8_UINT ? "D24S8" : "D32S8", g_narrow_sync ? "narrow" : "full", gl.ctx.props().driverVersion, gl.ctx.props().vendorID);
    if (gl.ctx.plain_screen()) std::fprintf(stderr, "[VKGL] the screen's picture is kept without the GPU's own compression\n");

    // layouts
    VkDescriptorSetLayoutBinding b0{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo l0{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; l0.bindingCount = 1; l0.pBindings = &b0;
    vkcheck(vkCreateDescriptorSetLayout(gl.dev, &l0, nullptr, &gl.set0_layout), "set0 layout");
    VkDescriptorSetLayoutBinding b1[kMaxSamplerBindings];
    for (int i = 0; i < kMaxSamplerBindings; i++) b1[i] = {(uint32_t)i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo l1{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; l1.bindingCount = kMaxSamplerBindings; l1.pBindings = b1;
    vkcheck(vkCreateDescriptorSetLayout(gl.dev, &l1, nullptr, &gl.set1_layout), "set1 layout");
    VkDescriptorSetLayout sl[3] = {gl.set0_layout, gl.set1_layout, VK_NULL_HANDLE};
    gl.rt_on = gl.ctx.has_ray_query();
    if (gl.rt_on) {
        VkDescriptorSetLayoutBinding b2[3] = {{0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                              {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},    // per-triangle colours (reflections)
                                              {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};   // the same for the effects layer
        VkDescriptorSetLayoutCreateInfo l2{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; l2.bindingCount = 3; l2.pBindings = b2;
        vkcheck(vkCreateDescriptorSetLayout(gl.dev, &l2, nullptr, &gl.set2_layout), "set2 layout");
        sl[2] = gl.set2_layout;
        VkDescriptorPoolSize ps2[2] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kFrames + kTakes}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * (kFrames + kTakes)}};
        VkDescriptorPoolCreateInfo dp2{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp2.maxSets = kFrames + kTakes; dp2.poolSizeCount = 2; dp2.pPoolSizes = ps2;
        vkcheck(vkCreateDescriptorPool(gl.dev, &dp2, nullptr, &gl.set2_pool), "set2 pool");
        for (int i = 0; i < kFrames; i++) {
            VkDescriptorSetAllocateInfo a2{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; a2.descriptorPool = gl.set2_pool; a2.descriptorSetCount = 1; a2.pSetLayouts = &gl.set2_layout;
            vkAllocateDescriptorSets(gl.dev, &a2, &gl.rt_set[i]);
            if (!gl.rt[i].init(gl.ctx)) gl.rt_on = false;
        }
        std::fprintf(stderr, "[VKGL] ray query: %s\n", gl.rt_on ? "available (settings: Ray-Traced Shadows)" : "init failed");
    } else if (o.want_ray_query) std::fprintf(stderr, "[VKGL] ray query requested but not available on this device\n");
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pl.setLayoutCount = gl.set2_layout ? 3 : 2; pl.pSetLayouts = sl;
    vkcheck(vkCreatePipelineLayout(gl.dev, &pl, nullptr, &gl.pipe_layout), "pipeline layout");
    VkDescriptorPoolSize ps0{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kMaxChunks};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp.maxSets = kMaxChunks; dp.poolSizeCount = 1; dp.pPoolSizes = &ps0;
    dp.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;   // (take_free_memory)
    vkcheck(vkCreateDescriptorPool(gl.dev, &dp, nullptr, &gl.set0_pool), "set0 pool");
    psp_startup_mark("Vulkan layouts made");
    pipe_cache_init(!o.want_ray_query);
    psp_startup_mark("pipeline cache loaded");
    if (gl.rt_on) {
        rt_sizes_load();
        gl.rt_warm_thread = std::thread([] {
            RtAccel::warm_driver(G->ctx);
            for (RtAccel& a : G->rt) a.reserve(G->rt_sizes);
        });
    }
    if (integrated() && !ENV_HOT("PSPRECOMP_VK_NOSPARE")) gl.spare_thread = std::thread(spare_memory);

    // frames
    for (int i = 0; i < kFrames; i++) {
        Frame& f = gl.frames[i];
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; ci.queueFamilyIndex = gl.ctx.queue_family();
        vkcheck(vkCreateCommandPool(gl.dev, &ci, nullptr, &f.pool), "command pool");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; vkCreateFence(gl.dev, &fi, nullptr, &f.fence);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(gl.dev, &si, nullptr, &f.acquire_sem);
        f.stream = ++gl.stream_next;
        alloc_buffer(f.idx, 4u << 20, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        if (gl.ctx.props().limits.timestampComputeAndGraphics) {   // always: the performance overlay switches the pass profile on at run time
            VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = kPpMax;
            vkCreateQueryPool(gl.dev, &qi, nullptr, &f.pp);
        }
        if (gl.ctx.props().limits.timestampComputeAndGraphics) {
            VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = kTsPairs * 2;
            vkCreateQueryPool(gl.dev, &qi, nullptr, &f.ts);
        }
    }
    gl.cur = 0;

    // dummy resources
    create_img(gl.dummy, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT);
    {
        VkBuffer sb; size_t so;
        uint8_t* p = (uint8_t*)stage_alloc(4, &sb, &so);
        std::memset(p, 255, 4);
        VkCommandBuffer cb = upload_cb();
        barrier(cb, gl.dummy, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        copy_region(cb, gl.dummy, 0, 0, 0, 1, 1, sb, so);
        barrier(cb, gl.dummy, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        gl.dummy.valid_levels = 1;
    }
    alloc_buffer(gl.dummy_vb, 16, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    { const float v[4] = {0, 0, 0, 1}; std::memcpy(gl.dummy_vb.map, v, 16); }

    if (!create_fb0(std::max(dw, 1), std::max(dh, 1))) { if (err) *err = "default framebuffer image"; core_shutdown(); return false; }
    return true;
}

static void rt_write_set(VkDescriptorSet set, const RtAccel& rt) {
    VkWriteDescriptorSetAccelerationStructureKHR wa{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    const VkAccelerationStructureKHR t = rt.tlas();
    wa.accelerationStructureCount = 1; wa.pAccelerationStructures = &t;
    const VkDescriptorBufferInfo bi[2] = {{rt.cols_buffer(), 0, rt.cols_size()}, {rt.fx_cols_buffer(), 0, rt.fx_cols_size()}};
    VkWriteDescriptorSet w[3] = {};
    for (uint32_t i = 0; i < 3; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = set; w[i].dstBinding = i; w[i].descriptorCount = 1;
        w[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        if (i) w[i].pBufferInfo = &bi[i - 1]; else w[i].pNext = &wa;
    }
    vkUpdateDescriptorSets(g().dev, 3, w, 0, nullptr);
}
bool rt_set_scene(const float* xyz, uint32_t tri_count, const uint32_t* tri_cols, const float* fx_xyz, uint32_t fx_tri_count, const uint32_t* fx_cols,
                 const float* st_xyz, uint32_t st_count, const uint32_t* st_cols, uint64_t st_version, const float* xyz_was, const float* fx_was, const PspTriPart* parts, size_t nparts) {
    Globals& gl = g();
    if (gl.rt_on && gl.rt_warm_thread.joinable()) gl.rt_warm_thread.join();
    if (gl.take && gl.rt_on && (tri_count || st_count || nparts)) {
        Take& k = *gl.take;
        std::string err;
        if (k.rt_used) take_break("a second ray-traced scene in one list");   // (one is built per play; the rest is drawn the usual way)
        else if (!(k.rt.ready() || k.rt.init(gl.ctx)) || !k.rt.upload(xyz, tri_count, tri_cols, fx_xyz, fx_tri_count, fx_cols, st_xyz, st_count, st_cols, st_version, parts, nparts, &err)) {
            std::fprintf(stderr, "[VKGL] RT scene of a take failed: %s\n", err.c_str()); return false;
        } else {
            if (!k.rt_set) {
                VkDescriptorSetAllocateInfo a2{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; a2.descriptorPool = gl.set2_pool; a2.descriptorSetCount = 1; a2.pSetLayouts = &gl.set2_layout;
                if (vkAllocateDescriptorSets(gl.dev, &a2, &k.rt_set) != VK_SUCCESS) { k.rt_set = VK_NULL_HANDLE; return false; }
                k.rt_gen = 0;
            }
            if (k.rt_gen != k.rt.generation()) { rt_write_set(k.rt_set, k.rt); k.rt_gen = k.rt.generation(); }
            end_pass();
            size_t pv = 0; for (size_t i = 0; i < nparts; i++) pv += parts[i].nv;   // the parts' vertices, then xyz's (RtAccel::upload)
            const bool p = take_parts_in(k.rt.verts_buffer(), 12, parts, nparts, 0x7u), a = take_triangles(k.rt.verts_buffer(), tri_count, xyz_was, xyz, pv * 12), b = take_triangles(k.rt.fx_verts_buffer(), fx_tri_count, fx_was, fx_xyz);
            k.rt_moves = p || a || b;
            k.rt_used = true;
            return true;
        }
    }
    gl.rt_ready[gl.cur] = false;
    if (!gl.rt_on || (!tri_count && !st_count && !nparts)) return false;
    // The same triangles as the last scene, moved: every second frame reads that structure again, so the fighters in ray-traced shadows and
    // reflections are one drawn frame behind. A phone's driver takes a full build for every refit: 4 ms of an 11 ms frame for two NT fighters.
    // PSPRECOMP_RT_DYN_EVERY=N: a build every N frames (1 = every frame; default 2 on Android, 1 elsewhere).
#ifdef __ANDROID__
    constexpr int kEvery = 2;
#else
    constexpr int kEvery = 1;
#endif
    static const int every = ENV_HOT("PSPRECOMP_RT_DYN_EVERY") ? std::max(1, std::atoi(ENV_HOT("PSPRECOMP_RT_DYN_EVERY"))) : kEvery;
    uint64_t sig = 1469598103934665603ull;
    auto mix = [&](uint64_t v) { sig = (sig ^ v) * 0x9E3779B97F4A7C15ull; sig ^= sig >> 32; };
    mix(tri_count); mix(fx_tri_count);   // (not the stage: the game's two targets each have their own copy of it, the same within a few frames)
    for (size_t k = 0; k < nparts; k++) { mix(parts[k].sig); mix((uint64_t(parts[k].nv) << 32) | parts[k].nt); }
    if (sig == gl.rt_sig && every > 1 && (gl.rt_built_now || gl.rt_reused_now)) return gl.rt_ready[gl.cur] = true;   // the same scene again in this frame
    if (sig == gl.rt_sig && gl.rt_age + 1 < every) { gl.rt_age++; gl.rt_reused_now = true; return gl.rt_ready[gl.cur] = true; }
    if (gl.rt_reused_now) return false;   // another scene in a frame that already read the old structure: a build now would reach that one again while this frame is in flight
    // The next structure in turn: every frame that read it is finished by then, as builds are at most one a frame (a second scene in one frame
    // takes the same one again).
    if (gl.rt_built_now) {   // split screen: a later view with a bigger scene. Growing would free what the first view's draws in this command buffer read: it reads the first view's scene.
        uint32_t nt = tri_count, nv = tri_count * 3; for (size_t k = 0; k < nparts; k++) { nt += parts[k].nt; nv += parts[k].nv; }
        if (!gl.rt[gl.rt_at].fits(nt, nv, fx_tri_count, st_count)) return gl.rt_ready[gl.cur] = gl.rt_sig != 0;
    }
    const int i = gl.rt_built_now ? gl.rt_at : (gl.rt_at + 1) % kFrames;
    gl.rt_at = i; gl.rt_age = 0; gl.rt_sig = 0; gl.rt_built_now = true;
    static const bool dbg = ENV_HOT("PSPRECOMP_RT_DEBUG") != nullptr;
    if (dbg) std::fprintf(stderr, "[RT] set_scene %u tris\n", tri_count);
    end_pass();
    VkCommandBuffer cb = main_cb();
    // earlier draws of this frame may still read the structure being rebuilt (a second scene in one frame)
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR; mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, nullptr, 0, nullptr);
    std::string err;
    if (dbg) std::fprintf(stderr, "[RT] record_build\n");
    if (gl.passprof) pp_mark(cb, "rt acceleration structure build");   // PSPRECOMP_VK_PASSPROF: its own line, not "other"
    if (!gl.rt[i].record_build(cb, xyz, tri_count, tri_cols, fx_xyz, fx_tri_count, fx_cols, st_xyz, st_count, st_cols, st_version, parts, nparts, &err)) { std::fprintf(stderr, "[VKGL] RT scene build failed: %s\n", err.c_str()); return false; }
    if (gl.passprof) pp_mark(cb, "other");
    const bool realloc = gl.rt_set_gen[i] != gl.rt[i].generation();
    gl.rt_set_gen[i] = gl.rt[i].generation();
    if (realloc || gl.rt_set_tlas[i] != gl.rt[i].tlas()) {   // only after a (re)allocation: the structure is rebuilt in place otherwise
        VkWriteDescriptorSetAccelerationStructureKHR wa{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        VkAccelerationStructureKHR t = gl.rt[i].tlas();
        wa.accelerationStructureCount = 1; wa.pAccelerationStructures = &t;
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.pNext = &wa; w.dstSet = gl.rt_set[i]; w.dstBinding = 0; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        vkUpdateDescriptorSets(gl.dev, 1, &w, 0, nullptr);
        gl.rt_set_tlas[i] = t;
    }
    if (realloc || gl.rt_set_cols[i] != gl.rt[i].cols_buffer()) {
        VkDescriptorBufferInfo bi{gl.rt[i].cols_buffer(), 0, gl.rt[i].cols_size()};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.dstSet = gl.rt_set[i]; w.dstBinding = 1; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(gl.dev, 1, &w, 0, nullptr);
        gl.rt_set_cols[i] = gl.rt[i].cols_buffer();
    }
    if (realloc || gl.rt_set_fx_cols[i] != gl.rt[i].fx_cols_buffer()) {
        VkDescriptorBufferInfo bi{gl.rt[i].fx_cols_buffer(), 0, gl.rt[i].fx_cols_size()};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.dstSet = gl.rt_set[i]; w.dstBinding = 2; w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(gl.dev, 1, &w, 0, nullptr);
        gl.rt_set_fx_cols[i] = gl.rt[i].fx_cols_buffer();
    }
    if (dbg) std::fprintf(stderr, "[RT] scene ready\n");
    gl.rt_sig = sig;
    gl.rt_ready[gl.cur] = true;
    return true;
}
bool rt_available() { return G && G->rt_on; }
bool core_integrated() { return G && G->ctx.props().deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU; }
int rt_default_level() {
    if (psp_vr::headset()) return 0;   // one ray pass per eye at the headset's rate: only when chosen
    static const int level = [] {
        DeviceInfo d; core_device_info(&d);
        const VkPhysicalDeviceType t = G->ctx.props().deviceType;
        const int l = psp_rt_level_for(t == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? PspGpuKind::discrete : t == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? PspGpuKind::integrated : PspGpuKind::other, d.name.c_str(), d.vram_total_gb);
        std::fprintf(stderr, "[VKGL] ray tracing level for this GPU: %d (used where the settings have none)\n", l);
        return l;
    }();
    return level;
}
const char* rt_unavailable_reason() {
    static std::string why;
    if (!G) return "";
    if (G->rt_on) return "";
    char name[256]; std::snprintf(name, sizeof name, "%s", G->ctx.device_name().c_str());
    if (ENV_HOT("PSPRECOMP_VK_NO_RT")) why = "Turned off by PSPRECOMP_VK_NO_RT for this run.";
#ifdef __ANDROID__
    else if (!pspvk::using_custom_driver())
        why = std::string("This phone's driver (") + name + ") has no ray query (VK_KHR_ray_query). On an Adreno 740 or newer, a Turnip driver under GPU Driver may add it (restart after choosing one).";
#endif
    else
        why = std::string("This GPU (") + name + ") has no hardware ray query support (VK_KHR_ray_query). It needs a GeForce RTX or Radeon RX 6000 series or newer, or an Adreno 740 or newer with a Turnip driver on Android.";
    return why.c_str();
}

#ifdef PSPRECOMP_OPENXR
static void warp_destroy() {   // the device must be idle
    Globals::Warp& w = g().warp;
    for (auto& f : w.fbs) vkDestroyFramebuffer(g().dev, f.second, nullptr);
    for (auto& v : w.views) vkDestroyImageView(g().dev, v.second, nullptr);
    for (auto& p : w.pipes) vkDestroyPipeline(g().dev, p.second, nullptr);
    if (w.stage) vkDestroyPipeline(g().dev, w.stage, nullptr);
    for (VkShaderModule m : {w.vs, w.fs}) if (m) vkDestroyShaderModule(g().dev, m, nullptr);
    if (w.pass) vkDestroyRenderPass(g().dev, w.pass, nullptr);
    if (w.lay) vkDestroyPipelineLayout(g().dev, w.lay, nullptr);
    for (Img& i : w.test) if (i.valid()) destroy_img_now(i);
    w = Globals::Warp{};
}
static void drop_xr_targets(int l) {   // the device must be idle
    for (auto& t : g().xr_targets[l]) { vkDestroyFramebuffer(g().dev, t.second.second, nullptr); vkDestroyImageView(g().dev, t.second.first, nullptr); }
    g().xr_targets[l].clear();
}
#endif

void core_shutdown() {
    if (!G) return;
    Globals& gl = *G;
    hdr_display_stop();
    pipe_warm_stop();   // before anything it builds with goes away
    rec_drain();        // the helper may still record into this frame's command buffers
    gl.presenter.reset();
    gl.ctx.wait_idle();
#ifdef PSPRECOMP_OPENXR
    for (int l = 0; l < psp_xr::LAYERS; l++) drop_xr_targets(l);
    if (gl.xr_pipe) vkDestroyPipeline(gl.dev, gl.xr_pipe, nullptr);
    warp_destroy();
    if (gl.xr_pass) vkDestroyRenderPass(gl.dev, gl.xr_pass, nullptr);
    psp_xr::end_session();   // (before the device it draws with)
#endif
    core_keep_images(false);
    for (auto& im : gl.present_img) destroy_img_now(im);
    for (auto& r : gl.rt) r.destroy();
    if (gl.set2_pool) vkDestroyDescriptorPool(gl.dev, gl.set2_pool, nullptr);
    if (gl.set2_layout) vkDestroyDescriptorSetLayout(gl.dev, gl.set2_layout, nullptr);
    takes_destroy();
    for (auto& f : gl.frames) {
        for (auto& d : f.deferred) d();
        f.deferred.clear();
        for (auto p : f.pools) vkDestroyDescriptorPool(gl.dev, p, nullptr);
        for (auto& u : f.ubos) destroy_buffer_now(u.b);
        destroy_buffer_now(f.idx); destroy_buffer_now(f.stage);
        if (f.ts) vkDestroyQueryPool(gl.dev, f.ts, nullptr);
        if (f.pp) vkDestroyQueryPool(gl.dev, f.pp, nullptr);
        if (f.pool) vkDestroyCommandPool(gl.dev, f.pool, nullptr);
        if (f.fence) vkDestroyFence(gl.dev, f.fence, nullptr);
        if (f.acquire_sem) vkDestroySemaphore(gl.dev, f.acquire_sem, nullptr);
    }
    for (Buffer& b : g_spare_bufs) destroy_buffer_now(b);
    g_spare_bufs.clear();
    // objects the game left behind
    gl.tex.each([](Tex& t) { destroy_img_now(t.img); });
    for (auto& r : gl.rbo) if (r) destroy_img_now(r->img);
    for (auto& b : gl.buf) if (b) destroy_buffer_now(*b);
    for (auto& f : gl.fbo) if (f) { if (f->fb) vkDestroyFramebuffer(gl.dev, f->fb, nullptr); if (f->fb_nd) vkDestroyFramebuffer(gl.dev, f->fb_nd, nullptr); }
    for (auto& p : gl.prg) if (p) { if (p->vs) vkDestroyShaderModule(gl.dev, p->vs, nullptr); if (p->fs) vkDestroyShaderModule(gl.dev, p->fs, nullptr); if (p->fs_shared) vkDestroyShaderModule(gl.dev, p->fs_shared, nullptr); }
    for (auto& kv : gl.pipelines) vkDestroyPipeline(gl.dev, kv.second, nullptr);
    for (auto& kv : gl.render_passes) vkDestroyRenderPass(gl.dev, kv.second, nullptr);
    for (auto& kv : gl.samplers) vkDestroySampler(gl.dev, kv.second, nullptr);
    destroy_img_now(gl.fb0_color); destroy_img_now(gl.fb0_depth); destroy_img_now(gl.dummy); destroy_img_now(gl.snap); destroy_img_now(gl.rate_map);
    if (gl.fb0.fb) vkDestroyFramebuffer(gl.dev, gl.fb0.fb, nullptr);
    if (gl.fb0.fb_nd) vkDestroyFramebuffer(gl.dev, gl.fb0.fb_nd, nullptr);
    destroy_buffer_now(gl.dummy_vb);
    pipe_cache_flush();
    for (auto& kv : gl.pre_pipes) vkDestroyPipeline(gl.dev, kv.second, nullptr);
    if (gl.pipe_cache) vkDestroyPipelineCache(gl.dev, gl.pipe_cache, nullptr);
    if (gl.pipe_layout) vkDestroyPipelineLayout(gl.dev, gl.pipe_layout, nullptr);
    if (gl.set0_pool) vkDestroyDescriptorPool(gl.dev, gl.set0_pool, nullptr);
    if (gl.set0_layout) vkDestroyDescriptorSetLayout(gl.dev, gl.set0_layout, nullptr);
    if (gl.set1_layout) vkDestroyDescriptorSetLayout(gl.dev, gl.set1_layout, nullptr);
    for (auto sm : gl.render_sems) vkDestroySemaphore(gl.dev, sm, nullptr);
    gl.ctx.destroy();
#ifdef PSPRECOMP_OPENXR
    psp_xr::stop();
#endif
    delete G;
    G = nullptr;
}

void core_drawable(int* w, int* h) { if (G) { *w = G->fb0_w; *h = G->fb0_h; } }

void core_drawable_query(SDL_Window* window, int* w, int* h) {
    int dw = 0, dh = 0;
    SDL_Vulkan_GetDrawableSize(window, &dw, &dh);
#ifdef PSPRECOMP_OPENXR
    if (psp_xr::active()) psp_xr::panel_size(&dw, &dh);
#endif
    if (G && dw > 0 && dh > 0 && (dw != G->fb0_w || dh != G->fb0_h)) {
        end_pass();
        create_fb0(dw, dh);
    }
    *w = dw; *h = dh;
}

static void log_stats() {
    Globals& gl = *G;
    static uint64_t swaps = 0, last_draws = 0, last_fb = 0;
    if (++swaps % 64 == 0) {   // for the [MEM] lines
        static std::atomic<int64_t>&used = psp_mem::owner("vulkan"), &reserved = psp_mem::owner("vulkan reserved");
        VmaBudget b[VK_MAX_MEMORY_HEAPS] = {};
        vmaGetHeapBudgets(gl.vma, b);
        int64_t u = 0, r = 0;
        for (const VmaBudget& h : b) { u += int64_t(h.statistics.allocationBytes); r += int64_t(h.statistics.blockBytes); }
        used = u; reserved = r + int64_t(gl.ctx.kept_bytes());
    }
    if (swaps % 600 == 0) {
        std::fprintf(stderr, "[VKGL] %llu frames: %llu draws/frame, %llu feedback copies/frame, %zu pipelines, GPU %.2f ms/frame | CPU ms/frame: draw %.2f (incl. submit), submit %.2f in %.1f calls, upload %.2f, fence wait %.2f | buffer conflicts %.2f/frame (%.2f MB/frame) | passes %.1f/frame, clears folded %.1f/frame | strips joined %.0f/frame into %.0f draws\n", (unsigned long long)swaps,
                     (unsigned long long)((gl.draws - last_draws) / 600), (unsigned long long)((gl.feedback_draws - last_fb) / 600), gl.pipelines.size(),
                     gl.gpu_ms_n ? gl.gpu_ms_sum / (double)gl.gpu_ms_n : 0.0, gl.t_draw * 1e3 / 600, gl.t_submit * 1e3 / 600, (double)gl.n_submit / 600, gl.t_upload * 1e3 / 600, gl.t_wait * 1e3 / 600, (double)gl.conflict_copies / 600, (double)gl.conflict_bytes / 600 / 1048576.0, (double)gl.passes / 600, (double)gl.clears_folded / 600, (double)gl.joined_strips / 600, (double)gl.joined_draws / 600);
        gl.joined_strips = gl.joined_draws = 0; gl.conflict_copies = gl.conflict_bytes = 0; gl.passes = gl.clears_folded = 0;
        {   // GPU memory this layer holds (VMA), and what objects it is made of: a steady climb here is a leak
            VmaTotalStatistics vs; vmaCalculateStatistics(gl.vma, &vs);
            size_t ntex = 0, nbuf = 0, nrbo = 0, nfbo = 0; uint64_t texpx = 0;
            gl.tex.each([&](Tex& t) { ntex++; texpx += (uint64_t)t.img.w * (uint64_t)t.img.h; });
            for (auto& b : gl.buf) if (b) nbuf++;
            for (auto& r : gl.rbo) if (r) nrbo++;
            for (auto& f : gl.fbo) if (f) nfbo++;
            size_t ndef = 0, nheld = 0; for (auto& f : gl.frames) ndef += f.deferred.size();
            for (Take* k : gl.take_q) nheld += k->deferred.size();
            const Context::DriverMemory dm = gl.ctx.take_driver_memory();
            std::fprintf(stderr, "[VKMEM] VMA %.0f MB in %u allocations (%u blocks, %.0f MB reserved) | textures %zu (%.1f Mpx), buffers %zu, renderbuffers %zu, fbos %zu, deferred frees %zu + %zu held by recordings, texture names used %u, command buffers %zu | driver memory calls %u (%.2f ms, longest %.2f), %u blocks taken ahead, %.0f MB kept for reuse\n",
                         (double)vs.total.statistics.allocationBytes / 1048576.0, vs.total.statistics.allocationCount, vs.total.statistics.blockCount,
                         (double)vs.total.statistics.blockBytes / 1048576.0, ntex, (double)texpx / 1e6, nbuf, nrbo, nfbo, ndef, nheld, gl.tex.next - 1, gl.frames[0].cbs.size() + gl.frames[1].cbs.size(), dm.calls, dm.ms, dm.longest_ms, dm.ahead, (double)dm.kept_bytes / 1048576.0);
            static const bool sites = ENV_HOT("PSPRECOMP_VK_TEXSITES_OFF") == nullptr;
            if (sites) {   // which callers hold the live textures (a debug aid for a texture count that climbs)
                std::unordered_map<void*, size_t> by; gl.tex.each([&](Tex& t) { by[t.site]++; });
                std::vector<std::pair<size_t, void*>> top; for (auto& kv : by) top.push_back({kv.second, kv.first});
                std::sort(top.rbegin(), top.rend());
                std::string line; for (size_t i = 0; i < top.size() && i < 6; i++) { char b[64]; std::snprintf(b, sizeof b, " %p=%zu", top[i].second, top[i].first); line += b; }
                std::fprintf(stderr, "[VKMEM] live textures by creator (base %p):%s\n", (void*)&obj_tex_site, line.c_str());
                std::vector<std::pair<size_t, void*>> mk; for (auto& kv : g_site_made) mk.push_back({kv.second, kv.first}); g_site_made.clear();
                std::sort(mk.rbegin(), mk.rend()); std::string ml; for (size_t i = 0; i < mk.size() && i < 6; i++) { char b[64]; std::snprintf(b, sizeof b, " %p=%zu", mk[i].second, mk[i].first); ml += b; }
                std::fprintf(stderr, "[VKMEM] textures made since the last line by creator:%s\n", ml.c_str());
            }
        }
        if (gl.passprof) {
            std::vector<std::pair<std::string, std::pair<double, uint64_t>>> v(gl.pp_acc.begin(), gl.pp_acc.end());
            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
            for (size_t i = 0; i < v.size() && i < 24; i++)
                std::fprintf(stderr, "[VKPASS]   %-34s %6.2f ms/frame  (%.1f x/frame, %.2f ms each)\n", v[i].first.c_str(), v[i].second.first / 600.0, (double)v[i].second.second / 600.0, v[i].second.first / (double)v[i].second.second);
            gl.pp_acc.clear();
        }
        if (gl.presenter) {
            uint64_t shown, late, replaced, full; gl.presenter->queue.counts(&shown, &late, &replaced, &full);
            std::fprintf(stderr, "[VKGL] presenter: %llu shown, %llu skipped as late, %llu replaced by a newer one, %llu dropped on a full queue (totals)\n", (unsigned long long)shown, (unsigned long long)late, (unsigned long long)replaced, (unsigned long long)full);
        }
        gl.gpu_ms_sum = 0; gl.gpu_ms_n = 0; gl.t_draw = gl.t_submit = gl.t_wait = gl.t_upload = 0; gl.n_submit = 0;
        last_draws = gl.draws; last_fb = gl.feedback_draws;
    }
}

static bool g_hdr_dirty = false;
static bool g_vsync_dirty = false;   // vertical sync switched in the settings: new present mode (psp_present_sync.cpp)
void core_set_vsync(int v) { if (G && G->vsync != v) { G->vsync = v; g_vsync_dirty = true; } }
void core_set_hdr(bool on) { if (!G) return; G->ctx.set_hdr_wanted(on); g_hdr_dirty = true; }
std::string core_hdr_display_id() { return G ? G->ctx.hdr_display_id() : std::string(); }
int core_hdr_white() { return G ? G->ctx.hdr_white() : 0; }
int core_hdr_peak() { return G ? G->ctx.hdr_peak() : 0; }
bool core_hdr_wanted() { return G && G->ctx.hdr_wanted(); }
bool core_hdr_supported() { return G && G->ctx.hdr_supported(); }
void core_set_profile(bool on) { if (G) G->want_prof.store(on); }
double core_gpu_total_ms() { return G ? G->gpu_total : 0.0; }
void core_take_keep(bool on) { if (G) G->take_keep = on; }
double core_take_gpu_ms() {
    if (!G || !G->ts_period || !G->dr_gpu_n) return -1;
    const double ms = G->dr_gpu_sum / double(G->dr_gpu_n);
    G->dr_gpu_sum = 0; G->dr_gpu_n = 0;
    return ms;
}
bool core_take_perf(PerfSample* out) {
    if (!G || !out || !G->ts_period) return false;
    Globals& gl = *G;
    out->gpu_ms = gl.ov_gpu_n ? gl.ov_gpu_sum / (double)gl.ov_gpu_n : -1.0;
    out->passes.clear();
    if (gl.ov_gpu_n) {
        std::vector<std::pair<std::string, std::pair<double, uint64_t>>> v(gl.ov_pp.begin(), gl.ov_pp.end());
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
        for (size_t i = 0; i < v.size() && i < 4; i++) out->passes.push_back({v[i].first, v[i].second.first / (double)gl.ov_gpu_n});
    }
    gl.ov_gpu_sum = 0; gl.ov_gpu_n = 0; gl.ov_pp.clear();
    return true;
}

bool core_device_info(DeviceInfo* out) {
    if (!G || !out) return false;
    const VkPhysicalDeviceProperties& p = G->ctx.props();
    char b[96];
    out->name = G->ctx.device_name();
    std::snprintf(b, sizeof b, "Vulkan %u.%u.%u", VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion), VK_VERSION_PATCH(p.apiVersion));
    out->api = b;
    const uint32_t v = p.driverVersion;
    if (p.vendorID == 0x10DE) std::snprintf(b, sizeof b, "%u.%u.%u.%u", (v >> 22) & 0x3ff, (v >> 14) & 0xff, (v >> 6) & 0xff, v & 0x3f);   // NVIDIA packs it differently
    else std::snprintf(b, sizeof b, "%u.%u.%u", VK_VERSION_MAJOR(v), VK_VERSION_MINOR(v), VK_VERSION_PATCH(v));
    out->driver = b;
    out->vendor = p.vendorID; out->discrete = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    out->ray_query = G->rt_on && (out->discrete || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(G->ctx.physical(), &mp);
    uint64_t best = 0;
    for (uint32_t i = 0; i < mp.memoryHeapCount; ++i)
        if ((mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && mp.memoryHeaps[i].size > best) best = mp.memoryHeaps[i].size;
    out->vram_total_gb = best ? double(best) / 1073741824.0 : -1;
    return true;
}
int core_hdr_encoding() { return G ? G->ctx.swapchain().hdr : 0; }
const char* core_hdr_reason() { return G ? G->ctx.hdr_reason().c_str() : "The Vulkan renderer is not running."; }

void core_present_due(double due_ms, double wait_until, bool real) { if (G) { G->next_due = due_ms; G->next_wait_until = wait_until; G->next_real = real; } }
void core_present_counts(uint64_t* shown, uint64_t* late, uint64_t* replaced, uint64_t* real_lost) {
    if (!G || !G->presenter) return;
    uint64_t full = 0;
    G->presenter->queue.counts(shown, late, replaced, &full, real_lost);
    *replaced += full;
}
static int screen_hz();
// A refresh apart from what is presented next (60 Hz where the screen's is not known).
void core_present_drop() { if (G && G->presenter) G->presenter->queue.drop(1000.0 / (screen_hz() > 0 ? screen_hz() : 60)); }
void core_present_drop_generated() { if (G && G->presenter) G->presenter->queue.drop_generated(); }
bool core_present_queued() { return G && G->queued; }
bool core_present_drained() { return !G || !G->presenter || G->presenter->queue.drained(); }
bool core_present_failed() { return G && G->present_failed; }
bool core_minimized() {
#ifdef __ANDROID__
    return false;   // SDL sets the flag in the background too, where the surface is lost and rebuilt
#else
    return G && G->window && (SDL_GetWindowFlags(G->window) & SDL_WINDOW_MINIMIZED);
#endif
}
void core_present_wait_drained(int timeout_ms) { if (G && G->presenter) G->presenter->queue.wait_drained(timeout_ms); }
// The refresh rate of the window's screen, looked up once a second; 0: not known.
static int screen_hz() {
    static double at = -1e9;
    static int hz = 0;
    if (const double now = present_now_ms(); now - at > 1000) {
        at = now;
        SDL_DisplayMode dm{};
        hz = SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(G->window), &dm) == 0 ? fg_screen_hz(dm.refresh_rate) : 0;
    }
    return hz;
}
// present_keep holds the swapchain in MAILBOX with vertical sync on, where a present does not block: not without a refresh
// rate to hold the frame rate at instead.
static bool keep_timed_swapchain() { return G->present_keep && (!G->vsync || screen_hz() > 0); }
// What FIFO's blocking did for a frame shown directly: vertical sync on, the game is not drawn faster than the screen.
static void hold_to_screen() {
    Globals& gl = *G;
    if (!gl.present_keep || !gl.vsync || gl.timed || gl.timed_env || gl.ctx.swapchain().mode != VK_PRESENT_MODE_MAILBOX_KHR || screen_hz() <= 0) return;
    static double next = 0;
    const double now = present_now_ms(), at = present_hold(&next, now, 1000.0 / screen_hz());
    if (at > now) std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(at - now));
}
static void present_stop() {
    Globals& gl = *G;
    gl.presenter.reset();
    for (auto& im : gl.present_img) { defer_destroy(im); im = Img{}; }
}
void core_present_keep(bool on) { if (G) G->present_keep = on; }
void core_present_timed(bool on) {
    if (!G) return;
    G->timed = on;
    if (on) G->present_failed = false;
    if (!on && !G->timed_env && G->presenter) present_stop();
}

void blit_to_swapchain(VkCommandBuffer cb, VkImage src, int sw, int sh, VkImage dst, VkExtent2D e) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.image = dst; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkImageBlit bl{};
    bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.srcOffsets[0] = {0, sh, 0}; bl.srcOffsets[1] = {sw, 0, 1};      // GL orientation -> window: flip y
    bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.dstOffsets[1] = {(int32_t)e.width, (int32_t)e.height, 1};
    vkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// Timed presentation cannot go on: every later frame is shown directly, and the caller can ask (core_present_failed).
static void present_fail() {
    G->timed = G->timed_env = false; G->present_failed = true;
    present_stop();
}

// The timed half of core_swap: copy fb0 into a queue image and hand it to the presenter thread. false: present this
// frame directly (timed presentation off, or the swapchain needs a rebuild, which the direct path does).
static bool swap_timed(int dw, int dh) {
    Globals& gl = *G;
    if (!gl.timed && !gl.timed_env) return false;
    Context& c = gl.ctx;
    if (gl.presenter && gl.presenter->queue.dead()) { present_fail(); return false; }
    if (!gl.presenter) {
        auto p = std::make_unique<Presenter>();
        if (!p->start(c)) { std::fprintf(stderr, "[VKGL] presenter thread failed to start: timed presentation off\n"); present_fail(); return false; }
        gl.presenter = std::move(p);
    }
    Presenter& p = *gl.presenter;
    const VkExtent2D e = c.swapchain().extent;
    const bool resized = !c.swapchain().handle || (dw > 0 && dh > 0 && ((uint32_t)dw != e.width || (uint32_t)dh != e.height));
    const bool stale = gl.next_real ? p.stale.exchange(false) : p.stale.load();
    if (stale || resized) {
        if (!gl.next_real) return false;   // core_swap leaves it out; the queued real frame stays for now
        // the swapchain is about to be replaced: the thread must be off it. An out of date one shows nothing any more.
        if (stale) p.queue.discard(); else p.queue.drop();
        p.stale = false;   // draining into a resized window marks it again; the direct path rebuilds it now
        return false;
    }
    double grid_next = 0, period = 0;
    psp_display_grid(&grid_next, &period);
    PresentItem it;
    it.due_ms = gl.next_due > 0 ? gl.next_due : present_grid_due(present_now_ms(), gl.last_due, grid_next, period);
    it.late_ms = period > 0 ? period : 1e9;   // no display grid: nothing is late
    gl.next_due = 0; gl.last_due = it.due_ms;
    const int slot_wait = gl.next_wait_until > 0 ? std::clamp(int(gl.next_wait_until - present_now_ms()), 10, 100) : 100;   // at least 10: a full queue must not cost the real frame
    gl.next_wait_until = 0;
    it.real = gl.next_real;
    gl.next_real = true;
    it.slot = p.queue.acquire_slot(slot_wait, it.real);
    // Images of a queue that was deeper (4x at 240, a halved rate) go again: at 4K each is 32 MiB, 63 with HDR.
    for (int i = 0; i < PresentQueue::kSlots; i++)
        if (gl.present_img[i].valid() && p.queue.idle(i, 5000)) { defer_destroy(gl.present_img[i]); gl.present_img[i] = Img{}; }
    Img& src = gl.fb0_color;
    if (it.slot >= 0) {
        Img& dst = gl.present_img[it.slot];
        if (!dst.valid() || dst.w != src.w || dst.h != src.h || dst.fmt != src.fmt) {
            defer_destroy(dst); dst = Img{};
            // test aid PSPRECOMP_TEST_QUEUE_IMAGE_FAIL=N: the first N of these creations fail
            static int fail_left = std::getenv("PSPRECOMP_TEST_QUEUE_IMAGE_FAIL") ? std::atoi(std::getenv("PSPRECOMP_TEST_QUEUE_IMAGE_FAIL")) : 0;
            if ((fail_left > 0 && fail_left--) || !create_img(dst, src.fmt, src.w, src.h, 1, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT)) {   // no memory: show this and every later frame directly
                std::fprintf(stderr, "[VKGL] no present queue image (%dx%d): timed presentation off\n", src.w, src.h);
                present_fail();
                return false;
            }
        }
        VkCommandBuffer cb = main_cb();
        barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);   // also waits for the presenter's last read of it
        mark_used(src);
        VkImageCopy cp{};
        cp.srcSubresource = cp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        cp.extent = {(uint32_t)src.w, (uint32_t)src.h, 1};
        vkCmdCopyImage(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        it.image = (uint64_t)dst.image; it.w = dst.w; it.h = dst.h;
        it.hdr_peak = std::max(psp_hdr_peak(), psp_hdr_paper()); it.hdr_paper = psp_hdr_paper();
    }
    // Before push: the presenter's blit must come after the copy. A generated frame takes no frame in flight: it is shown
    // between two of the game's, and its commands finish under the next real present's fence.
    Frame& f = fr();
    submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, it.real ? f.fence : VK_NULL_HANDLE, false);
    if (it.real) {
        f.end_serial = gl.serial - 1;
        f.fence_pending = true;
    }
    if (it.slot >= 0) p.queue.push(it);
    gl.queued = true;
    return true;
}

// A picture (bottom row first) into the window's image, ready to be shown.
static void present_blit(VkCommandBuffer cb, Img& src, VkImage simg, VkExtent2D e) {
    barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    mark_used(src);
    blit_to_swapchain(cb, src.image, src.w, src.h, simg, e);
}
static VkSemaphore render_sem(uint32_t idx) {
    Globals& gl = *G; Context& c = gl.ctx;
    while (gl.render_sems.size() < c.swapchain().images.size()) {
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VkSemaphore sm; vkCreateSemaphore(gl.dev, &sci, nullptr, &sm); gl.render_sems.push_back(sm);
    }
    return gl.render_sems[idx];
}
#ifdef PSPRECOMP_OPENXR
static char mirror_env() { static const char c = [] { const char* e = std::getenv("PSPRECOMP_XR_MIRROR"); return e ? e[0] : '\0'; }(); return c; }
constexpr int kMirrorSlow = 10;   // this many pictures in a row that held the headset up: no more of them
bool xr_mirror_wanted(int* w, int* h) {
    if (!G || !psp_xr::active() || !G->ctx.swapchain().handle) return false;
    if (mirror_env() == '0' || G->xr_mirror_slow >= kMirrorSlow || std::chrono::steady_clock::now() - G->xr_mirror_t < std::chrono::milliseconds(15)) return false;   // a monitor's rate is enough
    SDL_Vulkan_GetDrawableSize(G->window, w, h);
    return *w > 0 && *h > 0 && !(SDL_GetWindowFlags(G->window) & SDL_WINDOW_MINIMIZED);
}
XrShown xr_shown() {
    const Globals& gl = *G;
    const bool keep = !gl.xr_hud && gl.xr_hud_keep;
    XrShown s{gl.xr_scene, keep ? gl.xr_hud_last : gl.xr_hud, keep ? gl.xr_parts_last : gl.xr_hud_parts, 0, 0, false};
    if (!s.scene && !psp_vr::eyes_shown().layers) s.hud = 0;   // (as in core_swap)
    const Tex* t = s.hud ? get_tex(s.hud) : nullptr;
    if (t && t->img.valid()) { s.hud_w = t->img.w; s.hud_h = t->img.h; } else s.hud = 0;
    s.panel = !(s.scene || s.hud) || gl.xr_panel;
    return s;
}
void set_xr_mirror(unsigned tex) { if (G) G->xr_mirror = tex; }
// The window's picture. After the headset has its own: nothing here may hold that up, so a window without a free image is left out.
static void mirror_present(Frame& f) {
    Globals& gl = *G; Context& c = gl.ctx;
    Tex* t = gl.xr_mirror ? get_tex(gl.xr_mirror) : nullptr;
    gl.xr_mirror = 0;
    int dw = 0, dh = 0; SDL_Vulkan_GetDrawableSize(gl.window, &dw, &dh);
    const auto plain = [&] { submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, f.fence, false); };
    if (!t || !t->img.valid() || !c.swapchain().handle || dw <= 0 || dh <= 0) { plain(); return; }
    gl.xr_mirror_t = std::chrono::steady_clock::now();
    const auto renew = [&] {   // the semaphore may be left signalled by a failed acquire
        vkDeviceWaitIdle(gl.dev);
        std::string err; if (!c.create_swapchain(dw, dh, 0, &err)) { std::fprintf(stderr, "[XR] no picture on the monitor any more: %s\n", err.c_str()); c.destroy_swapchain(); }
        vkDestroySemaphore(gl.dev, f.acquire_sem, nullptr);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; vkCreateSemaphore(gl.dev, &si, nullptr, &f.acquire_sem);
    };
    if (uint32_t(dw) != c.swapchain().extent.width || uint32_t(dh) != c.swapchain().extent.height) { static int at_w = 0, at_h = 0; if (at_w != dw || at_h != dh) { at_w = dw; at_h = dh; flush(); renew(); } }
    if (!c.swapchain().handle) { plain(); return; }
    uint32_t idx = 0;
    const VkResult r = vkAcquireNextImageKHR(gl.dev, c.swapchain().handle, 0, f.acquire_sem, VK_NULL_HANDLE, &idx);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        if (r != VK_NOT_READY && r != VK_TIMEOUT) { flush(); renew(); }
        plain(); return;
    }
    VkCommandBuffer cb = main_cb();
    present_blit(cb, t->img, c.swapchain().images[idx], c.swapchain().extent);
    VkSemaphore done = render_sem(idx);
    submit_now(f.acquire_sem, VK_PIPELINE_STAGE_TRANSFER_BIT, done, f.fence, false);
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    VkSwapchainKHR sc = c.swapchain().handle; pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &done; pi.swapchainCount = 1; pi.pSwapchains = &sc; pi.pImageIndices = &idx;
    const auto t0 = std::chrono::steady_clock::now();
    const VkResult pr = vkQueuePresentKHR(c.queue(), &pi);   // returns at once, unless the driver has to copy the picture itself (a virtual or remote screen: 13 ms and more)
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    gl.xr_mirror_slow = ms > 3.0 && mirror_env() != '1' ? gl.xr_mirror_slow + 1 : 0;
    if (gl.xr_mirror_slow == kMirrorSlow) std::fprintf(stderr, "[XR] the window's picture holds the headset up (%.1f ms): no more of it (PSPRECOMP_XR_MIRROR=1 keeps it)\n", ms);
    if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_ERROR_SURFACE_LOST_KHR) renew();
}
void xr_async(bool on) { if (psp_xr::active()) psp_xr::set_async(on); }
bool xr_frame_ready(double wait_ms) { return !psp_xr::active() || psp_xr::frame_ready(wait_ms); }
double xr_frame_due_ms() { return psp_xr::active() ? psp_xr::frame_due_ms() : 0; }
std::chrono::steady_clock::time_point xr_shown_at() { return psp_xr::active() ? psp_xr::shown_at() : std::chrono::steady_clock::now(); }
void keep_xr_hud() { if (G) G->xr_hud_keep = true; }
bool can_foveate() { return G && G->create_rp2; }
void set_foveation(int level) {
    static constexpr float at[3][2] = {{0, 0}, {0.84f, 1.19f}, {0.7f, 1.04f}};   // 40 and 50 degrees, 35 and 46
    if (!can_foveate() || G->fov_env || G->fov_at[0] == at[level][0]) return;
    G->fov_at[0] = at[level][0]; G->fov_at[1] = at[level][1]; G->rate_w = 0;   // (a new image)
}
void set_full_rate(bool on) { if (G) G->full_rate = on; }
void set_xr_scene(unsigned tex, unsigned depth_rb) { if (G) { G->xr_scene = tex; G->warp.depth_rb = depth_rb; if (Tex* t = get_tex(tex)) t->eyes = true; } }
void set_xr_hud(unsigned tex, unsigned parts) { if (G) { G->xr_hud = tex; G->xr_hud_parts = parts; } }
// The blit turns the picture the right way up; the copy keeps the sRGB values as they are.
static_assert(std::extent_v<decltype(Globals::xr_targets)> == psp_xr::LAYERS);
// Drawn, not copied: on the Quest each rectangle of a vkCmdCopyImage into the headset's image takes 3-4 ms of processor time, whatever its size.
static void xr_copy(Img& src, psp_xr::Layer l) {
    Globals& gl = *G;
    VkRect2D part[32]; uint32_t n = 0;
    if (l == psp_xr::HUD) {   // only the parts with something in them
        const int k = src.w / 480;
        for (int i = 0; i < std::min(32, psp_vr::hud_parts()); i++) if (gl.xr_hud_parts >> i & 1) {
            const psp_vr::HudPart& p = psp_vr::hud_part(i); int x, y; psp_vr::hud_cell(i, &x, &y);
            part[n++] = {{x * k, y * k}, {uint32_t(p.w * k), uint32_t(p.h * k)}};
        }
        psp_xr::set_hud_parts(gl.xr_hud_parts);
        if (!n) return;
    } else part[n++] = {{0, 0}, {uint32_t(src.w), uint32_t(src.h)}};
    if (!gl.xr_pipe) {
        VkAttachmentDescription at{}; at.format = VK_FORMAT_R8G8B8A8_SRGB; at.samples = VK_SAMPLE_COUNT_1_BIT;
        at.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; at.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        at.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; at.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference cr{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sp{}; sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sp.colorAttachmentCount = 1; sp.pColorAttachments = &cr;
        VkSubpassDependency dep{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
        VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        ri.attachmentCount = 1; ri.pAttachments = &at; ri.subpassCount = 1; ri.pSubpasses = &sp; ri.dependencyCount = 1; ri.pDependencies = &dep;
        vkcheck(vkCreateRenderPass(gl.dev, &ri, nullptr, &gl.xr_pass), "headset render pass");
        // The game's pictures have the bottom row first. They hold sRGB values already and the headset's image encodes what is written, hence the decoding.
        static const char* vs = "#version 450\nvoid main() { gl_Position = vec4(gl_VertexIndex == 1 ? 3.0 : -1.0, gl_VertexIndex == 2 ? 3.0 : -1.0, 0.0, 1.0); }\n";
        static const char* fs = "#version 450\nlayout(set = 1, binding = 0) uniform sampler2D t;\nlayout(location = 0) out vec4 o;\n"
            "void main() {\n    vec4 c = texelFetch(t, ivec2(int(gl_FragCoord.x), textureSize(t, 0).y - 1 - int(gl_FragCoord.y)), 0);\n"
            "    o = vec4(mix(c.rgb / 12.92, pow((c.rgb + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c.rgb)), c.a);\n}\n";
        VkShaderModule m[2]{}; std::string err;
        for (int i = 0; i < 2; i++) {
            std::vector<uint32_t> code;
            if (!compile_cached(i ? Stage::Fragment : Stage::Vertex, i ? fs : vs, &code, &err)) { std::fprintf(stderr, "[XR] shader: %s\n", err.c_str()); std::abort(); }
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = code.size() * 4; mi.pCode = code.data();
            vkcheck(vkCreateShaderModule(gl.dev, &mi, nullptr, &m[i]), "headset shader");
        }
        PipeKey k; k.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; k.rp = uint64_t(uintptr_t(gl.xr_pass));
        gl.xr_pipe = create_pipeline(k, m[0], m[1]);
        for (VkShaderModule x : m) vkDestroyShaderModule(gl.dev, x, nullptr);
    }
    auto& targets = gl.xr_targets[l];
    if (psp_xr::size_changes(l, src.w, src.h)) {
        vkDeviceWaitIdle(gl.dev);
        drop_xr_targets(l);
    }
    int iw = 0, ih = 0;
    VkImage out = psp_xr::acquire(l, src.w, src.h, &iw, &ih);
    if (!out) return;
    auto& t = targets[out];
    if (!t.second) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = out; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = VK_FORMAT_R8G8B8A8_SRGB; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkcheck(vkCreateImageView(gl.dev, &vi, nullptr, &t.first), "headset image view");
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = gl.xr_pass; fi.attachmentCount = 1; fi.pAttachments = &t.first; fi.width = uint32_t(iw); fi.height = uint32_t(ih); fi.layers = 1;
        vkcheck(vkCreateFramebuffer(gl.dev, &fi, nullptr, &t.second), "headset framebuffer");
    }
    VkCommandBuffer cb = main_cb();
    const VkImageLayout was = src.cell->layout;
    barrier(cb, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    mark_used(src);
    SamplerParams sp; sp.min = sp.mag = GL_NEAREST;
    VkDescriptorImageInfo ii{vk_sampler(sp, 1), src.att_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorSet set = alloc_set1(gl.set1_layout);
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &ii;
    vkUpdateDescriptorSets(gl.dev, 1, &w, 0, nullptr);
    VkClearValue none{};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = gl.xr_pass; bi.framebuffer = t.second; bi.renderArea.extent = {uint32_t(src.w), uint32_t(src.h)}; bi.clearValueCount = 1; bi.pClearValues = &none;
    if (gl.passprof) pp_mark(cb, l == psp_xr::HUD ? "copy HUD" : l == psp_xr::SCENE ? "copy scene" : "copy panel");
    vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, gl.xr_pipe);
    gl.bound_pipe = VK_NULL_HANDLE;
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, gl.pipe_layout, 1, 1, &set, 0, nullptr);
    VkViewport vp{0, 0, float(src.w), float(src.h), 0, 1};
    vkCmdSetViewport(cb, 0, 1, &vp);
    for (uint32_t i = 0; i < n; i++) { vkCmdSetScissor(cb, 0, 1, &part[i]); vkCmdDraw(cb, 3, 1, 0, 0); }
    vkCmdEndRenderPass(cb);
    if (gl.passprof) pp_mark(cb, "other");
    if (was != VK_IMAGE_LAYOUT_UNDEFINED) barrier(cb, src, was);
}
// ---- Space warp (XR_FB_space_warp, docs/VR.md) ----
// The game draws every second picture and the headset makes the ones between. For that it wants to know, for a small picture of both eyes, how far each point
// has moved since the picture before (in clip space) and how deep it is. Two steps: the whole picture as if nothing but the two cameras had moved, from the
// scene's own depth; then what did move (Take::movers) once more, with its matrices then and now. See-through things leave no depth: they go with what is behind them.
struct MoverBlock { float world[2][16], bones[2][8][16]; int skin[4]; };
struct WarpBlock { float cur[2][16], prev[2][16], back[2][16], k[4], range[4]; };   // world -> clip now / then, clip now -> clip then; k: the two times, a small step towards each eye; range: Take::depth_at
static constexpr size_t kMoves = 1u << 20;
bool can_space_warp() { return psp_xr::can_warp(); }
static const char* warp_test() { static const char* const d = std::getenv("PSPRECOMP_XR_WARP_TEST"); return d; }   // <folder>,<first picture>,<pictures>: works without the extension, writes each picture and its motion there
static bool warp_wanted() { const psp_vr::Eyes& e = psp_vr::eyes_shown(); return (warp_test() || (psp_xr::can_warp() && psp_vr::space_warp())) && e.valid && !e.window && !e.layers; }
static bool warp_ready() {
    Globals& gl = g(); Globals::Warp& w = gl.warp;
    if (w.state) return w.state > 0;
    w.state = -1;
    static const char* const block = "#version 450\nlayout(std140, set = 2, binding = 0) uniform P { mat4 cur[2]; mat4 prev[2]; mat4 back[2]; vec4 k; vec4 range; } p;\n";
    // The motion's y counts upwards, in Vulkan too (Quest 3, filmed: the other way round the ground shakes up and down)
    static const char* const src[4] = {
        "layout(std140, set = 0, binding = 0) uniform D { mat4 w[2]; mat4 b[16]; ivec4 skin; } d;\n"
        "layout(location = 0) in vec4 a;\nlayout(location = 4) in vec4 w0;\nlayout(location = 5) in vec4 w1;\nlayout(location = 0) out vec4 now;\nlayout(location = 1) out vec4 was;\n"
        "vec4 at(float t) {\n    vec3 s = a.xyz;\n    if (d.skin.x > 0) {\n        s = vec3(0.0);\n        for (int i = 0; i < d.skin.x; i++) { float w = i < 4 ? w0[i] : w1[i - 4]; if (w != 0.0) s += w * ((d.b[i] + (d.b[i + 8] - d.b[i]) * t) * vec4(a.xyz, 1.0)).xyz; }\n    }\n"
        "    return vec4(((d.w[0] + (d.w[1] - d.w[0]) * t) * vec4(s, 1.0)).xyz, 1.0);\n}\n"
        "void main() {\n    int e = gl_InstanceIndex; float side = e == 0 ? -1.0 : 1.0;\n    now = p.cur[e] * at(p.k.x); was = p.prev[e] * at(p.k.y);\n    float z = now.z + p.k[2 + e];\n"
        "    gl_ClipDistance[0] = now.w + side * now.x;\n    gl_Position = vec4(0.5 * (now.x + side * now.w), -now.y, 0.5 * (z + now.w), now.w);\n}\n",
        "layout(location = 0) in vec4 now;\nlayout(location = 1) in vec4 was;\nlayout(location = 0) out vec4 o;\n"
        "void main() { vec3 m = was.w > 0.01 ? now.xyz / now.w - was.xyz / was.w : vec3(0.0); o = vec4(m.xy * p.range.zw, 0.5 * m.z, 0.0); }\n",
        "layout(location = 0) out vec2 at;\nvoid main() { at = vec2(gl_VertexIndex == 1 ? 2.0 : 0.0, gl_VertexIndex == 2 ? 2.0 : 0.0); gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0); }\n",
        "layout(set = 1, binding = 0) uniform sampler2D depth;\nlayout(location = 0) in vec2 at;\nlayout(location = 0) out vec4 o;\n"   // (the scene has its bottom row first, the headset's pictures the top one)
        "void main() {\n    ivec2 n = textureSize(depth, 0); float z = texelFetch(depth, clamp(ivec2(vec2(at.x, 1.0 - at.y) * vec2(n)), ivec2(0), n - 1), 0).r;\n    z = clamp((z - p.range.x) / (p.range.y - p.range.x), 0.0, 1.0);\n"
        "    int e = at.x < 0.5 ? 0 : 1; vec3 now = vec3(fract(at.x * 2.0) * 2.0 - 1.0, 1.0 - 2.0 * at.y, 2.0 * z - 1.0); vec4 q = p.back[e] * vec4(now, 1.0);\n"
        "    vec3 m = q.w > 0.0 ? now - q.xyz / q.w : vec3(0.0); o = vec4(m.xy * p.range.zw, 0.5 * m.z, 0.0); gl_FragDepth = z;\n}\n"};
    VkShaderModule m[4]{}; std::string err;
    for (int i = 0; i < 4; i++) {
        std::vector<uint32_t> code;
        if (!compile_cached(i & 1 ? Stage::Fragment : Stage::Vertex, std::string(block) + src[i], &code, &err)) { std::fprintf(stderr, "[XR] space warp is off, shader: %s\n", err.c_str()); return false; }
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; mi.codeSize = code.size() * 4; mi.pCode = code.data();
        vkcheck(vkCreateShaderModule(gl.dev, &mi, nullptr, &m[i]), "space warp shader");
    }
    w.vs = m[0]; w.fs = m[1];
    const VkDescriptorSetLayout sl[3] = {gl.set0_layout, gl.set1_layout, gl.set0_layout};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pl.setLayoutCount = 3; pl.pSetLayouts = sl;
    vkcheck(vkCreatePipelineLayout(gl.dev, &pl, nullptr, &w.lay), "space warp layout");
    VkAttachmentDescription at[2]{};
    for (int i = 0; i < 2; i++) {
        at[i].format = i ? psp_xr::warp_depth_format(gl.depth_fmt) : VK_FORMAT_R16G16B16A16_SFLOAT; at[i].samples = VK_SAMPLE_COUNT_1_BIT; at[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; at[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; at[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE; at[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        at[i].finalLayout = i ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    const VkAttachmentReference cr{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, dr{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp{}; sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sp.colorAttachmentCount = 1; sp.pColorAttachments = &cr; sp.pDepthStencilAttachment = &dr;
    constexpr VkPipelineStageFlags st = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkSubpassDependency dep{VK_SUBPASS_EXTERNAL, 0, st, st, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0};
    VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; ri.attachmentCount = 2; ri.pAttachments = at; ri.subpassCount = 1; ri.pSubpasses = &sp; ri.dependencyCount = 1; ri.pDependencies = &dep;
    vkcheck(vkCreateRenderPass(gl.dev, &ri, nullptr, &w.pass), "space warp pass");
    PipeKey k; k.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; k.rp = uint64_t(uintptr_t(w.pass)); k.flags = 1 | 2 | 32; k.depth_func = VK_COMPARE_OP_ALWAYS;
    w.stage = create_pipeline(k, m[2], m[3], w.lay);
    for (int i = 2; i < 4; i++) vkDestroyShaderModule(gl.dev, m[i], nullptr);
    w.state = 1;
    return true;
}
static void note_mover(const Program& p, const PipeKey& k, const VkBuffer* vbufs, VkBuffer ib, VkIndexType type, uint32_t first, uint32_t n, int32_t base) {
    Globals& gl = g(); Take& tk = *gl.take;
    if (p.boff[0] < 0 || k.topology < VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST || !warp_wanted()) return;
    const auto whole = [&](const char* name) { const UniformMember* u = p.conv.find(name); int v = 0; if (u) std::memcpy(&v, &p.shadow[u->offset], 4); return v; };
    if (!whole("u_xform")) return;
    const int skin = p.boff[4] < 0 ? 0 : std::clamp(whole("u_skin"), 0, 8);
    const float* const was = p.prev.data(); const uint8_t* const w = &p.shadow[(size_t)p.boff[0]]; const uint8_t* const b = skin ? &p.shadow[(size_t)p.boff[4]] : nullptr;
    const bool bones = skin && p.prev_bones >= skin;
    if (!std::memcmp(was, w, 64) && !(bones && std::memcmp(was + kPrevOff[4], b, (size_t)skin * 64))) return;
    if (!warp_ready()) return;
    if (!tk.moves.buf) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = gl.set0_pool; ai.descriptorSetCount = 1; ai.pSetLayouts = &gl.set0_layout;
        if (!alloc_buffer(tk.moves, kMoves, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) return;
        if (vkAllocateDescriptorSets(gl.dev, &ai, &tk.moves_set) != VK_SUCCESS) { destroy_buffer_now(tk.moves); tk.moves_set = VK_NULL_HANDLE; return; }
        const VkDescriptorBufferInfo bi{tk.moves.buf, 0, sizeof(MoverBlock)};
        VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; wr.dstSet = tk.moves_set; wr.descriptorCount = 1; wr.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; wr.pBufferInfo = &bi;
        vkUpdateDescriptorSets(gl.dev, 1, &wr, 0, nullptr);
    }
    Take::Mover d{};
    if (!tk.movers.empty() && tk.movers.back().prog == &p && tk.movers.back().of == p.last_offset) d.block = tk.movers.back().block;   // the same uniforms as the draw before
    else {
        const size_t sz = (sizeof(MoverBlock) + gl.ubo_align - 1) & ~size_t(gl.ubo_align - 1);
        if (tk.moves_used + sz > kMoves) return;   // (800 moving pieces: the rest goes with what is behind it)
        MoverBlock m{};
        std::memcpy(m.world[0], was, 64); std::memcpy(m.world[1], w, 64);
        if (skin) { std::memcpy(m.bones[1], b, (size_t)skin * 64); std::memcpy(m.bones[0], bones ? (const void*)(was + kPrevOff[4]) : (const void*)b, (size_t)skin * 64); }
        m.skin[0] = skin;
        std::memcpy((char*)tk.moves.map + tk.moves_used, &m, sizeof m);
        d.block = (uint32_t)tk.moves_used; tk.moves_used += sz;
    }
    PipeKey mk; mk.rp = uint64_t(uintptr_t(gl.warp.pass)); mk.topology = k.topology; mk.flags = 1 | 2 | 32; mk.depth_func = VK_COMPARE_OP_LESS_OR_EQUAL;
    mk.nattr = mk.nbind = 3;
    for (uint32_t i = 0; i < 3; i++) {   // place, weights
        const uint32_t loc = i ? 3 + i : 0;
        d.vb[i] = gl.dummy_vb.buf; mk.attr[i][0] = loc; mk.attr[i][1] = i; mk.attr[i][2] = VK_FORMAT_R32G32B32A32_SFLOAT; mk.attr[i][3] = 0;
        for (int a = 0; a < k.nattr; a++) if (k.attr[a][0] == loc) { d.vb[i] = vbufs[k.attr[a][1]]; mk.strides[i] = k.strides[k.attr[a][1]]; mk.attr[i][2] = k.attr[a][2]; mk.attr[i][3] = k.attr[a][3]; }
    }
    auto it = gl.warp.pipes.find(mk);
    if (it == gl.warp.pipes.end()) it = gl.warp.pipes.emplace(mk, create_pipeline(mk, gl.warp.vs, gl.warp.fs, gl.warp.lay)).first;
    d.pipe = it->second; d.ib = ib; d.type = type; d.first = first; d.n = n; d.base = base; d.slot = p.eye_slot; d.prog = &p; d.of = p.last_offset;
    if (p.boff[1] < 0) return;
    std::memcpy(d.cam, &p.shadow[(size_t)p.boff[1] + 48], 12);   // where its camera is: xr_motion leaves out what another camera sees
    tk.movers.push_back(d);
}
static void warp_dump(Img& scene, const char* spec, int w, int h);
// The motion since the picture shown before, for the scene just copied; nothing is given to the headset after a cut, a step of the view or a picture drawn some other way.
static void xr_motion(Img& scene) {
    Globals& gl = *G; Globals::Warp& W = gl.warp;
    if (!warp_wanted() || !W.now.ok) { W.was.ok = false; return; }
    Rbo* rb = get_rbo(W.depth_rb);
    Take* tk = nullptr; for (Take* q : gl.take_q) if (q->id == W.now.take) tk = q;
    const auto done = [&] { std::swap(W.was, W.now); };
    if (!rb || !rb->img.valid() || rb->img.w != scene.w || rb->img.h != scene.h || !tk || !warp_ready()) { W.was.ok = false; return; }
    WarpBlock b{}; bool good = W.was.ok && W.now.take - W.was.take <= 3 && W.now.take >= W.was.take && psp_vr::fade() >= 1.f;
    double clip_near = 0, clip_far = 0;
    for (int e = 0; e < 2 && good; e++) {
        const double* const F = W.now.world[e]; const double* const P = W.was.world[e]; double inv[16], was[16], back[16];
        if (!psp_vr::invert(F, inv) || !psp_vr::invert(P, was)) { good = false; break; }
        psp_vr::mul(P, inv, back);
        for (int i = 0; i < 16; i++) { b.cur[e][i] = float(F[i]); b.prev[e][i] = float(P[i]); b.back[e][i] = float(back[i]); }
        // Clip z is a * w + z0; the eye itself is where x, y and w are 0
        const double z0 = 1 / inv[11], f[3] = {F[3], F[7], F[11]}, ff = f[0] * f[0] + f[1] * f[1] + f[2] * f[2], a = (F[2] * f[0] + F[6] * f[1] + F[10] * f[2]) / ff;
        b.k[2 + e] = float(z0 * 0.015);
        clip_near = -z0 / (a + 1); clip_far = a > 1 ? -z0 / (a - 1) : 1e6;
        double gone = 0, turn = 0, pp = 0;
        for (int i = 0; i < 3; i++) { const double d = inv[8 + i] / inv[11] - was[8 + i] / was[11]; gone += d * d; turn += f[i] * P[4 * i + 3]; pp += P[4 * i + 3] * P[4 * i + 3]; }
        if (gone > 1.5 * 1.5 || turn < 0.94 * std::sqrt(ff * pp)) good = false;   // 1.5 m or 20 degrees within one picture: a cut
    }
    if (!good) { done(); return; }
    b.range[0] = tk->depth_at[0]; b.range[1] = tk->depth_at[1];
    // PSPRECOMP_XR_WARP_SCALE=<x>,<y>: test aid, the motion given is multiplied by these (1,-1: upside down; 0,0: none)
    static const std::array<float, 2> scale = [] { std::array<float, 2> v{1, 1}; if (const char* e = std::getenv("PSPRECOMP_XR_WARP_SCALE")) std::sscanf(e, "%f,%f", &v[0], &v[1]); return v; }();
    b.range[2] = scale[0]; b.range[3] = scale[1];
    b.k[0] = W.now.t; b.k[1] = W.was.t - float(W.now.take - W.was.take);   // the picture before in this recording's time: before its start when it came from an older one
    int w = 0, h = 0; VkImage im[2] = {};
    if (warp_test()) {
        w = 800; h = 400;
        for (int i = 0; i < 2; i++) if (!W.test[i].valid()) create_img(W.test[i], i ? gl.depth_fmt : VK_FORMAT_R16G16B16A16_SFLOAT, w, h, 1, i ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, i ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
        im[0] = W.test[0].image; im[1] = W.test[1].image;
    } else {
        psp_xr::warp_size(&w, &h); int iw, ih;
        im[0] = psp_xr::acquire(psp_xr::MOTION, w, h, &iw, &ih); im[1] = psp_xr::acquire(psp_xr::DEPTH, w, h, &iw, &ih);
        psp_xr::set_warp_range(float(clip_near), float(clip_far));
    }
    if (!im[0] || !im[1]) { done(); return; }
    VkFramebuffer& fb = W.fbs[{im[0], im[1]}];
    if (!fb) {
        VkImageView v[2];
        for (int i = 0; i < 2; i++) {
            VkImageView& x = W.views[im[i]];
            const VkFormat fmt = i ? psp_xr::warp_depth_format(gl.depth_fmt) : VK_FORMAT_R16G16B16A16_SFLOAT;
            if (!x) {
                VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = im[i]; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = fmt;
                const bool st = fmt == VK_FORMAT_D24_UNORM_S8_UINT || fmt == VK_FORMAT_D32_SFLOAT_S8_UINT;
                vi.subresourceRange = {VkImageAspectFlags(i ? VK_IMAGE_ASPECT_DEPTH_BIT | (st ? VK_IMAGE_ASPECT_STENCIL_BIT : 0) : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
                vkcheck(vkCreateImageView(gl.dev, &vi, nullptr, &x), "space warp view");
            }
            v[i] = x;
        }
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO}; fi.renderPass = W.pass; fi.attachmentCount = 2; fi.pAttachments = v; fi.width = uint32_t(w); fi.height = uint32_t(h); fi.layers = 1;
        vkcheck(vkCreateFramebuffer(gl.dev, &fi, nullptr, &fb), "space warp framebuffer");
    }
    Frame& f = fr();
    const size_t sz = (sizeof b + gl.ubo_align - 1) & ~size_t(gl.ubo_align - 1);
    UboChunk* uc = ubo_room(f, sz);
    if (!uc) { done(); return; }
    std::memcpy((char*)uc->b.map + f.ubo_off, &b, sizeof b);
    const uint32_t at = (uint32_t)f.ubo_off; f.ubo_off += sz;
    VkCommandBuffer cb = main_cb();
    const VkImageLayout was = rb->img.cell->layout;
    barrier(cb, rb->img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); mark_used(rb->img);
    SamplerParams sp; sp.min = sp.mag = GL_NEAREST;
    const VkDescriptorImageInfo ii{vk_sampler(sp, 1), rb->img.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorSet set = alloc_set1(gl.set1_layout);
    VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; wr.dstSet = set; wr.descriptorCount = 1; wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wr.pImageInfo = &ii;
    vkUpdateDescriptorSets(gl.dev, 1, &wr, 0, nullptr);
    if (gl.passprof) pp_mark(cb, "space warp");
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; bi.renderPass = W.pass; bi.framebuffer = fb; bi.renderArea.extent = {uint32_t(w), uint32_t(h)};
    vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp{0, 0, float(w), float(h), 0, 1}; const VkRect2D sc{{0, 0}, bi.renderArea.extent};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, W.stage);
    vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, W.lay, 1, 1, &set, 0, nullptr);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, W.lay, 2, 1, &uc->set0, 1, &at);
    vkCmdDraw(cb, 3, 1, 0, 0);
    VkPipeline pipe = W.stage; uint32_t block = ~0u; int drawn = 0;
    for (const Take::Mover& d : tk->movers) {
        if (size_t(d.slot) >= W.now.scene.size() || !W.now.scene[size_t(d.slot)]) continue;
        if (std::memcmp(d.cam, W.now.view + 12, 12)) continue;
        if (d.pipe != pipe) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.pipe); pipe = d.pipe; }
        if (d.block != block) { vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, W.lay, 0, 1, &tk->moves_set, 1, &d.block); block = d.block; }
        const VkDeviceSize zero[3] = {}; vkCmdBindVertexBuffers(cb, 0, 3, d.vb, zero);
        if (d.ib) { vkCmdBindIndexBuffer(cb, d.ib, 0, d.type); vkCmdDrawIndexed(cb, d.n, 2, d.first, d.base, 0); } else vkCmdDraw(cb, d.n, 2, d.first, 0);
        drawn++;
    }
    vkCmdEndRenderPass(cb);
    static_cast<PassState&>(gl) = PassState{};
    tk->last_serial = std::max(tk->last_serial, gl.serial);
    if (gl.passprof) pp_mark(cb, "other");
    if (was != VK_IMAGE_LAYOUT_UNDEFINED) barrier(cb, rb->img, was);
    static int said = 0; if (said < 3 || (warp_test() && said % 100 == 0)) std::fprintf(stderr, "[XR] space warp: %d of %zu moving pieces, times %.2f and %.2f, range %.2f to %.0f in %.3f to %.3f\n", drawn, tk->movers.size(), b.k[0], b.k[1], clip_near, clip_far, b.range[0], b.range[1]);
    said++;
    if (warp_test()) warp_dump(scene, warp_test(), w, h);
    done();
}
// Test aid: the scene (RGBA, bottom row first) and its motion (4 half floats, top row first) of some pictures in a row, for tools/warp_check.py
static void warp_dump(Img& scene, const char* spec, int w, int h) {
    static int n = 0; int from = 0, many = 0; char dir[512] = {};
    if (std::sscanf(spec, "%511[^,],%d,%d", dir, &from, &many) != 3) return;
    const int i = n++ - from; if (i < 0 || i >= many) return;
    static std::vector<Buffer> kept; kept.resize(size_t(many) * 2);   // written after the last one: writing in between would slow the pictures down and stretch their motion
    Globals& gl = *G; Buffer* const b = &kept[size_t(i) * 2]; Img* const im[2] = {&scene, &gl.warp.test[0]};
    gl.warp.test[0].cell->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    for (int k = 0; k < 2; k++) {
        const VkImageLayout l = im[k]->cell->layout; VkCommandBuffer cb = main_cb();
        if (!alloc_buffer(b[k], size_t(im[k]->w) * im[k]->h * (k ? 8 : 4), VK_BUFFER_USAGE_TRANSFER_DST_BIT, true)) return;
        barrier(cb, *im[k], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy rg{}; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {uint32_t(im[k]->w), uint32_t(im[k]->h), 1};
        vkCmdCopyImageToBuffer(cb, im[k]->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b[k].buf, 1, &rg);
        barrier(cb, *im[k], l);
    }
    std::fprintf(stderr, "[XR] space warp picture %d: times %.2f and %.2f\n", i, gl.warp.now.t, gl.warp.was.t - float(gl.warp.now.take - gl.warp.was.take));
    if (i + 1 < many) return;
    flush(); vkDeviceWaitIdle(gl.dev);
    for (int j = 0; j < many * 2; j++) {
        Buffer& q = kept[size_t(j)]; const int k = j % 2; if (!q.map) continue;
        vmaInvalidateAllocation(gl.vma, q.alloc, 0, VK_WHOLE_SIZE);
        char name[640]; std::snprintf(name, sizeof name, "%s/%c%04d_%dx%d.raw", dir, k ? 'm' : 'c', j / 2, im[k]->w, im[k]->h);
        if (FILE* fp = std::fopen(name, "wb")) { std::fwrite(q.map, 1, q.size, fp); std::fclose(fp); }
        destroy_buffer_now(q);
    }
    (void)w; (void)h;
}
#else
void xr_async(bool) {}
bool xr_frame_ready(double) { return true; }
double xr_frame_due_ms() { return 0; }
std::chrono::steady_clock::time_point xr_shown_at() { return std::chrono::steady_clock::now(); }
void keep_xr_hud() {}
bool xr_mirror_wanted(int*, int*) { return false; }
XrShown xr_shown() { return {}; }
void set_xr_mirror(unsigned) {}
bool can_foveate() { return false; }
void set_foveation(int) {}
void set_full_rate(bool) {}
void set_xr_scene(unsigned, unsigned) {}
bool can_space_warp() { return false; }
void set_xr_hud(unsigned, unsigned) {}
#endif

bool ab_on(const char* what) { return !G || G->ab || G->ab_what != what; }
// PSPRECOMP_VK_AB: one more picture (of a fight or not) and the time the one before took. Short turns (6 pictures = two of the game's steps at 90 Hz) tell small
// differences apart: both ways see the same moment of the fight. The mean difference over turns 1 0 0 1 comes with its own standard error.
static void ab_note(bool fight, double ms) {
    Globals& gl = *G; Frame& f = fr();
    if (!gl.ab_every) return;
    static int before = -1; static double sum[2] = {}, d1 = 0, d2 = 0; static int num[2] = {}, groups = 0;
    const int block = gl.ab_n / gl.ab_every, warm = std::max(1, 360 / (4 * gl.ab_every)) * 4;   // the fight's start is not counted: it has its own slow pictures
    if (before >= 0) { gl.ab_work[before] += ms; gl.ab_nw[before]++; sum[before] += ms; num[before]++; }
    if (block % 4 == 0 && gl.ab_n % gl.ab_every == 0) {
        if (num[0] && num[1]) { const double d = sum[1] / num[1] - sum[0] / num[0]; d1 += d; d2 += d * d; groups++; }
        sum[0] = sum[1] = 0; num[0] = num[1] = 0;
    }
    f.ab = before = fight && block >= warm && gl.ab_n % gl.ab_every >= (gl.ab_every < 30 ? 0 : 8) ? gl.ab : -1;   // in long turns the first ones, which may still have the other way's work in them, are left out
    if (!fight || ++gl.ab_n % gl.ab_every) return;
    gl.ab = (block + 2) / 2 % 2;   // 1 0 0 1 1 0 0 1 ..: what changes steadily over the fight falls on both alike
    const auto avg = [](double a, uint64_t n) { return a / double(std::max<uint64_t>(1, n)); };
    if (groups > 1 && block % 4 == 3 && (block / 4) % std::max(1, 90 / gl.ab_every) == 0) {
        const double m = d1 / groups;
        std::fprintf(stderr, "[AB] 0: gpu %.2f ms, work %.2f ms | 1: gpu %.2f ms, work %.2f ms | work 1 - 0: %+.3f ms +- %.3f | %d pictures\n", avg(gl.ab_gpu[0], gl.ab_ng[0]), avg(gl.ab_work[0], gl.ab_nw[0]),
                     avg(gl.ab_gpu[1], gl.ab_ng[1]), avg(gl.ab_work[1], gl.ab_nw[1]), m, std::sqrt(std::max(0.0, d2 / groups - m * m) / (groups - 1)), gl.ab_n);
    }
}

static int g_acquired = -1;   // the image core_swap_ready took for the next swap (acquire_sem of the current frame goes with it)
// Minimised or hidden: the window has no size, so there is no swapchain for it, and nobody sees the picture.
static bool window_hidden(const Globals& gl) { return (SDL_GetWindowFlags(gl.window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0; }
bool core_swap_ready() {
    Globals& gl = *G;
#ifdef PSPRECOMP_OPENXR
    if (psp_xr::active()) return true;   // (the headset sets the pace, the window only mirrors)
#endif
    const VkSwapchainKHR sc = gl.ctx.swapchain().handle;
    if (gl.no_present || gl.timed || gl.timed_env || gl.presenter || g_acquired >= 0 || !sc || g_hdr_dirty || g_vsync_dirty || window_hidden(gl)) return true;   // (timed: the presenter thread owns the swapchain)
    uint32_t idx = 0;
    const VkResult r = vkAcquireNextImageKHR(gl.dev, sc, 0, fr().acquire_sem, VK_NULL_HANDLE, &idx);
    if (r == VK_NOT_READY || r == VK_TIMEOUT) return false;
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) g_acquired = (int)idx;
    return true;   // (an error comes up again in the swap, which deals with it)
}

void core_swap() {
    Globals& gl = *G;
    gl.queued = false;
    if (gl.take) take_break("swap");
    { static unsigned n = 0; if (++n % 900 == 0) { pipe_cache_flush(); rt_sizes_save(); } }   // new pipelines recorded since: keep the list and the driver's cache on disk (a crash must not lose a whole run's worth)
    Context& c = gl.ctx;
    mirror_run();   // notes point into this frame's rings
    c.memory_tick();
    end_pass();
    if (gl.snap.valid() && ++gl.snap_idle >= kIdleFrames) { defer_destroy(gl.snap); gl.snap = Img{}; }
    // Window resized: new swapchain and default framebuffer (the content of the old one is dropped, like a GL resize).
    int dw = 0, dh = 0;
    SDL_Vulkan_GetDrawableSize(gl.window, &dw, &dh);
    // Minimised: nothing can be shown. Windows still reports the full drawable size then, over a surface of none, and every
    // present rebuilt the swapchain.
    const bool hidden = core_minimized();
    static bool was_hidden = false;
    if (hidden != was_hidden) std::fprintf(stderr, "[VKGL] window %s\n", hidden ? "minimised: nothing is presented" : "restored");
    was_hidden = hidden;
    if (hidden) { core_present_drop(); dw = dh = 0; }
    Frame& f = fr();
#ifdef PSPRECOMP_OPENXR
    if (psp_xr::active()) {
        psp_xr::frame_ready(-1);
        Tex* st = gl.xr_scene ? get_tex(gl.xr_scene) : nullptr;
        if (st && st->img.valid()) { xr_copy(st->img, psp_xr::SCENE); xr_motion(st->img); }
        else gl.warp.was.ok = false;
        gl.warp.now.ok = false;
        Tex* ht = (st || psp_vr::eyes_shown().layers) && gl.xr_hud ? get_tex(gl.xr_hud) : nullptr;   // (a menu in layers has no scene)
        if (ht && ht->img.valid()) xr_copy(ht->img, psp_xr::HUD);
        else if (st && gl.xr_hud_keep) { psp_xr::keep_hud(); ht = st; }   // (ht: the panel stays away)
        gl.xr_hud_keep = false;
        ab_note(st != nullptr, psp_xr::last_work_ms());
        if (!(st || ht) || gl.xr_panel) xr_copy(gl.fb0_color, psp_xr::PANEL);   // over a fight only with something on it: an empty one costs the headset's chip as much
        gl.xr_panel = false;
        if (gl.xr_hud) { gl.xr_hud_last = gl.xr_hud; gl.xr_parts_last = gl.xr_hud_parts; }
        gl.xr_scene = gl.xr_hud = 0;
        const bool mirror = gl.xr_mirror != 0;
        if (mirror) flush(); else submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, f.fence, false);
        if (mirror) { psp_xr::end_frame(); mirror_present(f); }
        f.end_serial = gl.serial - 1;
        f.fence_pending = true;
        if (!mirror) psp_xr::end_frame();
        psp_perfline::count_present();
        log_stats();
        gl.cur = (gl.cur + 1) % kFrames;
        frame_begin(gl.cur);
        psp_xr::next_frame();
        return;
    }
#endif
    if (gl.ab_every) {   // no headset: the time from picture to picture, so only runs without a frame limit tell anything; a fight = many draws
        static std::chrono::steady_clock::time_point last; static uint64_t draws = 0;
        const auto now = std::chrono::steady_clock::now(); const uint64_t n = gl.draws - draws;
        ab_note(n > 1500 && n < 100000, std::chrono::duration<double, std::milli>(now - last).count()); last = now; draws = gl.draws;
    }
    const bool unseen = gl.no_present || (g_acquired < 0 && window_hidden(gl));
    if (hdr_display_changed()) g_hdr_dirty = true;
    if ((g_hdr_dirty || g_vsync_dirty) && !unseen && dw > 0 && dh > 0) {   // HDR or vertical sync switched in the settings: new swapchain (format / present mode), new default framebuffer
        g_hdr_dirty = false; g_vsync_dirty = false;
        g_acquired = -1;
        core_present_drop();
        c.wait_idle();
        std::string herr;
        if (c.create_swapchain(dw, dh, gl.vsync, &herr)) create_fb0(dw, dh);
        else std::fprintf(stderr, "[VKGL] swapchain switch (HDR / vertical sync) failed: %s\n", herr.c_str());
        vkDestroySemaphore(gl.dev, f.acquire_sem, nullptr);
        VkSemaphoreCreateInfo hsi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; vkCreateSemaphore(gl.dev, &hsi, nullptr, &f.acquire_sem);
    }
    // Timed presentation (or present_keep) switched on or off and the present mode differs (MAILBOX / FIFO): only the swapchain, the picture stays.
    if (!gl.no_present && g_acquired < 0 && c.retime_needed(gl.timed || gl.timed_env || keep_timed_swapchain(), gl.vsync) && dw > 0 && dh > 0 && (uint32_t)dw == c.swapchain().extent.width && (uint32_t)dh == c.swapchain().extent.height) {
        core_present_drop();
        c.wait_idle();
        std::string terr;
        if (!c.create_swapchain(dw, dh, gl.vsync, &terr)) std::fprintf(stderr, "[VKGL] swapchain switch (timed presentation) failed: %s\n", terr.c_str());
    }
    if (unseen || (hidden && g_acquired < 0)) {
        gl.next_due = 0; gl.next_wait_until = 0;
        if (const bool real = gl.next_real; (gl.next_real = true, !real)) return;   // a generated frame: nothing of the game's to run
        if (hidden) {   // no present holds the loop back: at most 250 frames a second (Unlocked), above every frame cap
            static double at = 0;
            if (const double left = 4 - (present_now_ms() - at); left > 0) SDL_Delay(static_cast<Uint32>(left + 0.5));
            at = present_now_ms();
        }
        // A window nobody sees, or measurement mode: run the frame and show nothing.
        VkCommandBuffer cbn = main_cb();
        (void)cbn;
        submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, f.fence, false);
        f.end_serial = gl.serial - 1;
        f.fence_pending = true;
        log_stats();
        gl.cur = (gl.cur + 1) % kFrames;
        frame_begin(gl.cur);
        return;
    }
    const bool real = gl.next_real;
    if (g_acquired < 0 && swap_timed(dw, dh)) {   // (an image core_swap_ready took is presented directly first)
        if (!real) return;
        log_stats();
        gl.cur = (gl.cur + 1) % kFrames;
        frame_begin(gl.cur);
        return;
    }
    gl.next_due = 0; gl.next_wait_until = 0; gl.next_real = true;
    hold_to_screen();
    // A generated frame the queue cannot take (window resized, swapchain stale) is left out: shown directly it would be
    // unpaced and rebuild the swapchain in the middle of the game's frame. The real present does that.
    if (!real) { gl.queued = true; return; }   // (queued: nothing to do after a direct present either)
    c.set_hdr_metadata(std::max(psp_hdr_peak(), psp_hdr_paper()), psp_hdr_paper());   // the paper white can be set above the peak
    uint32_t idx = 0;
    static double acq_ms = 0, pres_ms = 0, wait_ms = 0; static int swaps = 0; static double swap_t0 = 0;   // pacing diagnostics (PSPRECOMP_VK_SWAP_LOG=1)
    static const bool swap_log = ENV_HOT("PSPRECOMP_VK_SWAP_LOG") != nullptr;
    auto nowms = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    const double t_acq0 = swap_log ? nowms() : 0;
    swap_t0 = t_acq0;
    VkResult r;
    if (g_acquired >= 0) { idx = (uint32_t)g_acquired; g_acquired = -1; r = VK_SUCCESS; }
    else { psp_perfline::RtScope pf_acq(psp_perfline::RT_ACQUIRE);
    r = c.swapchain().handle ? vkAcquireNextImageKHR(gl.dev, c.swapchain().handle, UINT64_MAX, f.acquire_sem, VK_NULL_HANDLE, &idx) : VK_ERROR_SURFACE_LOST_KHR; }
    if (swap_log) acq_ms += nowms() - t_acq0;
    if (r == VK_ERROR_SURFACE_LOST_KHR || c.surface() == VK_NULL_HANDLE) {
        // Android destroyed the window (sleep / app switch) and gave SDL a new one: rebuild surface + swapchain, drop this frame's present.
        std::string err;
        if (!c.recreate_surface(&err) || dw <= 0 || dh <= 0 || !c.create_swapchain(dw, dh, gl.vsync, &err)) {
            std::fprintf(stderr, "[VKGL] surface lost, waiting for a window: %s\n", err.c_str());
            c.destroy_swapchain();
            submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, f.fence, false);   // nothing to present: run the frame like measurement mode
            f.end_serial = gl.serial - 1;
            f.fence_pending = true;
            gl.cur = (gl.cur + 1) % kFrames;
            frame_begin(gl.cur);
            SDL_Delay(50);   // paused in the background: do not spin
            return;
        }
        std::fprintf(stderr, "[VKGL] surface recreated (%dx%d)\n", dw, dh);
        if (dw != gl.fb0_w || dh != gl.fb0_h) create_fb0(dw, dh);
        vkDestroySemaphore(gl.dev, f.acquire_sem, nullptr);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; vkCreateSemaphore(gl.dev, &si, nullptr, &f.acquire_sem);
        r = vkAcquireNextImageKHR(gl.dev, c.swapchain().handle, UINT64_MAX, f.acquire_sem, VK_NULL_HANDLE, &idx);
    }
    if (r == VK_ERROR_OUT_OF_DATE_KHR || (dw > 0 && dh > 0 && ((uint32_t)dw != c.swapchain().extent.width || (uint32_t)dh != c.swapchain().extent.height))) {
        // acquire semaphore may be signalled if r == SUBOPTIMAL; recreate everything and skip this present
        c.wait_idle();
        std::string err;
        if (dw > 0 && dh > 0) {
            c.create_swapchain(dw, dh, gl.vsync, &err);
            if (dw != gl.fb0_w || dh != gl.fb0_h) create_fb0(dw, dh);
        }
        // semaphores can be left signalled by a failed acquire: recreate them
        vkDestroySemaphore(gl.dev, f.acquire_sem, nullptr);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; vkCreateSemaphore(gl.dev, &si, nullptr, &f.acquire_sem);
        r = vkAcquireNextImageKHR(gl.dev, c.swapchain().handle, UINT64_MAX, f.acquire_sem, VK_NULL_HANDLE, &idx);
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        std::fprintf(stderr, "[VKGL] acquire failed (%d)\n", (int)r);
        submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, f.fence, false);   // nothing to present to: the frame runs, and its memory is used again
        f.end_serial = gl.serial - 1;
        f.fence_pending = true;
        log_stats();
        gl.cur = (gl.cur + 1) % kFrames;
        frame_begin(gl.cur);
        return;
    }
    // The frame's own work goes first, without waiting for the window's image. Only the copy into it waits, and it is not timed: with
    // vertical sync that wait is most of a refresh and would read as GPU load (dynamic resolution, the performance overlay).
    flush();
    g_untimed = true;
    VkCommandBuffer cb = main_cb();
    g_untimed = false;
    present_blit(cb, gl.fb0_color, c.swapchain().images[idx], c.swapchain().extent);
    VkSemaphore render_sem = vkgl::render_sem(idx);
    submit_now(f.acquire_sem, VK_PIPELINE_STAGE_TRANSFER_BIT, render_sem, f.fence, false);
    f.end_serial = gl.serial - 1;
    f.fence_pending = true;
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &render_sem;
    VkSwapchainKHR sc = c.swapchain().handle; pi.swapchainCount = 1; pi.pSwapchains = &sc; pi.pImageIndices = &idx;
    const double t_pr0 = swap_log ? nowms() : 0;
    VkResult pr;
    { psp_perfline::RtScope pf_qp(psp_perfline::RT_QPRESENT);
    std::lock_guard<std::mutex> lk(c.queue_mutex());
    pr = vkQueuePresentKHR(c.queue(), &pi); }
    psp_perfline::count_present();
    if (swap_log) {
        pres_ms += nowms() - t_pr0;
        static double prev_t = 0; static double ivl[64], dur[64]; static int ivn = 0;
        const double tn = nowms();
        if (swaps >= 500 && ivn < 64) { ivl[ivn] = tn - prev_t; dur[ivn++] = tn - swap_t0; }
        prev_t = tn;
        if (swaps == 599) {
            std::fprintf(stderr, "[VKGL] swap intervals ms (swap call ms):");
            for (int k = 0; k < ivn; k++) std::fprintf(stderr, " %.1f(%.1f)", ivl[k], dur[k]);
            std::fprintf(stderr, "\n"); ivn = 0;
        }
        if (++swaps == 600) {
            std::fprintf(stderr, "[VKGL] swap: acquire %.2f ms, present call %.2f ms per frame (600 frames)\n", acq_ms / swaps, pres_ms / swaps);
            acq_ms = pres_ms = wait_ms = 0; swaps = 0;
        }
    }
    if (pr == VK_ERROR_SURFACE_LOST_KHR) { c.wait_idle(); c.destroy_swapchain(); }   // rebuilt on the next swap
    else if (pr != VK_SUCCESS && pr != VK_SUBOPTIMAL_KHR && pr != VK_ERROR_OUT_OF_DATE_KHR) std::fprintf(stderr, "[VKGL] present failed (%d)\n", (int)pr);
    log_stats();
    gl.cur = (gl.cur + 1) % kFrames;
    frame_begin(gl.cur);
}

}  // namespace vkgl
