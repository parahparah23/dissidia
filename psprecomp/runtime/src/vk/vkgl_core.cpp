// GL-on-Vulkan layer core: frames in flight, command recording, barriers, render passes, pipelines, descriptors, draws.
#include "psp_spike.h"
#include "vkgl.h"
#include "vkgl_internal.h"
#include "../../include/psp_mem_report.h"
#include "../../include/psp_perfline.h"
#include "../../include/psp_startup.h"
#include "psp_vk_rt.h"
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
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <deque>
#include <functional>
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
    struct Vtx { VkBuffer dst; VkDescriptorSet set; struct { uint32_t dst, src, n, stride, fmask, umask; float t; } pc; };
    std::vector<Vtx> vtx;                // vertices that are blended before each play (take_vertices) ...
    Buffer vsrc;                         // ... their words at both ends of the blend
    size_t vsrc_used = 0;                // (words)
    VkDescriptorPool vpool = VK_NULL_HANDLE;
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
    int cache_vp[4] = {-1, -1, -1, -1};
    double cache_dr[2] = {-1, -1};
    float cache_bc[4] = {-1, -1, -1, -1};
    int cache_st[3] = {-1, -1, -1};
    VkBuffer cache_vb[kMaxAttribs] = {};
    uint32_t cache_ubo_off = ~0u;
    VkDescriptorSet cache_set0 = VK_NULL_HANDLE, cache_set1 = VK_NULL_HANDLE;
};

struct Globals : PassState {
    Context ctx;
    SDL_Window* window = nullptr;
    bool vsync = false;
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
    std::unordered_map<PipeKey, VkPipeline, PipeKeyHash> pre_pipes;
    std::unordered_set<std::string> rec_seen;
    std::vector<std::string> rec_new;
    std::vector<std::string> rec_loaded; // the records of earlier runs, one of each (pipe_cache_init)
    bool cache_loaded = false;           // the driver accepted a saved pipeline cache: the warm-up runs beside the game
    std::atomic<bool> cache_dirty{false}; // the warm-up built pipelines: save the cache even if play asks for nothing new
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
    uint64_t conflict_copies = 0, conflict_bytes = 0;   // buffer stores copied because a write overlapped unfinished reads
    double gpu_ms_sum = 0; uint64_t gpu_ms_n = 0;
    double ov_gpu_sum = 0; uint64_t ov_gpu_n = 0;                       // the overlay's own GPU-time window (core_take_perf)
    std::unordered_map<std::string, std::pair<double, uint64_t>> ov_pp;  // pass label -> (ms, count) for the overlay
    std::atomic<bool> want_prof{false};                                    // overlay on: record the per-pass profile
    bool passprof = false, passprof_env = false;
    std::unordered_map<std::string, std::pair<double, uint64_t>> pp_acc;   // label -> (ms, count) since the last stats line
    double t_submit = 0, t_draw = 0, t_wait = 0, t_upload = 0;   // CPU seconds spent in each since the last stats line
    uint64_t n_submit = 0;
    float ts_period = 1.0f;
    bool no_present = false;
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
};
static constexpr int kTsPairs = 64;
static constexpr int kMaxChunks = 96;    // uniform memory pieces of all recordings together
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
    static_assert(sizeof(PipeKey) % 8 == 0, "PipeKey is hashed in 8-byte words");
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
// CPU timers for the [VKGL] line. Off unless asked for (PSPRECOMP_VK_CPU_TIMES=1, the pass profiler or the performance overlay):
// one per draw was two clock reads x ~3,400 draws a frame, 20% of the RP6 render thread (simpleperf: __kernel_clock_gettime).
static const bool g_cpu_times_env = std::getenv("PSPRECOMP_VK_CPU_TIMES") != nullptr;
struct Tmr {
    double* acc; std::chrono::steady_clock::time_point t0;
    explicit Tmr(double* a) : acc(g_cpu_times_env || g().passprof ? a : nullptr) { if (acc) t0 = std::chrono::steady_clock::now(); }
    ~Tmr() { if (acc) *acc += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); }
};

// Run `f` once the GPU cannot use the object any more. used_by: the newest take that uses it (0 none, ~0 unknown: any of them may).
static void defer(std::function<void()> f, uint64_t used_by = ~0ull) {
    Globals& gl = *G;
    if (used_by && !gl.take_q.empty() && take_live(used_by)) {
        for (Take* k : gl.take_q)
            if (k->id >= used_by || k == gl.take_q.back()) {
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
static VkCommandBuffer main_cb() {
    Frame& f = fr();
    if (!f.main_open) {
        f.main = new_cb(f);
        f.main_open = true;
        if (f.pp && g().passprof && f.pp_labels.empty()) { vkCmdResetQueryPool(f.main, f.pp, 0, kPpMax); pp_mark(f.main, "other"); }
        if (f.ts && !f.ts_open && f.ts_pairs < kTsPairs) {
            vkCmdResetQueryPool(f.main, f.ts, (uint32_t)f.ts_pairs * 2, 2);
            vkCmdWriteTimestamp(f.main, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, f.ts, (uint32_t)f.ts_pairs * 2);
            f.ts_open = true;
        }
    }
    return f.main;
}
static VkCommandBuffer upload_cb() { Frame& f = fr(); if (!f.upload_open) { f.upload = new_cb(f); f.upload_open = true; } return f.upload; }

static void destroy_buffer_now(Buffer& b) {
    if (b.buf) vmaDestroyBuffer(g().vma, b.buf, b.alloc);
    b = Buffer{};
}
static void destroy_img_now(Img& im) {
    if (im.att_view && im.att_view != im.view) vkDestroyImageView(g().dev, im.att_view, nullptr);
    if (im.view) vkDestroyImageView(g().dev, im.view, nullptr);
    if (im.image) vmaDestroyImage(g().vma, im.image, im.alloc);
    delete im.cell;
    im = Img{};
}
static void defer_destroy(Img im) { if (im.valid()) defer([im]() mutable { destroy_img_now(im); }, im.cell->take); }
static void defer_destroy(Buffer b) { if (b.buf) defer([b]() mutable { destroy_buffer_now(b); }, b.take); }

static bool alloc_buffer(Buffer& b, size_t size, VkBufferUsageFlags usage, bool cpu_read = false) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size ? size : 16; bi.usage = usage; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo ai{};
    ai.usage = cpu_read ? VMA_MEMORY_USAGE_GPU_TO_CPU : VMA_MEMORY_USAGE_CPU_TO_GPU;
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
    f.ubo_idx = f.ubo_off = 0;
    for (auto& c : f.ubos) c.njobs = 0;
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
        }
    }
    if (f.pp && f.pp_labels.size() > 1) {
        uint64_t t[kPpMax];
        const uint32_t n = (uint32_t)f.pp_labels.size();
        if (vkGetQueryPoolResults(g().dev, f.pp, 0, n, sizeof(uint64_t) * n, t, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            for (uint32_t i = 0; i + 1 < n; i++) if (t[i + 1] >= t[i]) {
                const double ms = (double)(t[i + 1] - t[i]) * g().ts_period * 1e-6;
                auto& a = g().pp_acc[f.pp_labels[i]]; a.first += ms; a.second++;
                auto& o = g().ov_pp[f.pp_labels[i]]; o.first += ms; o.second++;
            }
    }
    f.pp_labels.clear();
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
}

// Submit everything recorded so far. wait: block until the GPU is done with it.
static void submit_now(VkSemaphore wait_sem, VkPipelineStageFlags wait_stage, VkSemaphore signal, VkFence fence_in, bool wait);
static const char* g_end_reason = "?";
static void end_pass();
static void take_break(const char* why);

static void submit_now(VkSemaphore wait_sem, VkPipelineStageFlags wait_stage, VkSemaphore signal, VkFence fence_in, bool wait) {
    if (g().take) take_break("submit");
    g_end_reason = "submit"; end_pass();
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
    if (n || wait_sem || signal || fence) vkcheck(vkQueueSubmit(g().ctx.queue(), 1, &si, fence), "vkQueueSubmit");
    cbs.clear();
    g().serial++;
    g().bound_pipe = VK_NULL_HANDLE;
    g().draws_since_submit = 0;
    if (temp) { vkWaitForFences(g().dev, 1, &temp, VK_TRUE, UINT64_MAX); vkDestroyFence(g().dev, temp, nullptr); }
}

void flush() { submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, VK_NULL_HANDLE, false); }
void finish() { submit_now(VK_NULL_HANDLE, 0, VK_NULL_HANDLE, VK_NULL_HANDLE, true); g().completed_serial = g().serial - 1; }

// ------------------------------------------------------------------------------------------------------------------
// Formats
// ------------------------------------------------------------------------------------------------------------------

bool fmt_for_internal(GLenum ifmt, FmtInfo* o) {
    switch (ifmt) {
    case GL_RGBA8: case GL_RGBA: case GL_RGB8: case GL_RGB: *o = {VK_FORMAT_R8G8B8A8_UNORM, 4, false}; return true;
    case GL_R8: case GL_RED: *o = {VK_FORMAT_R8_UNORM, 1, false}; return true;
    case GL_RG8: case GL_RG: *o = {VK_FORMAT_R8G8_UNORM, 2, false}; return true;
    case GL_RGBA16F: *o = {VK_FORMAT_R16G16B16A16_SFLOAT, 8, false}; return true;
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
        if (now == nl) return;
        emit_barrier(cb, im, now, nl);
        now = nl;
        return;
    }
    if (im.cell->layout == nl) return;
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

static bool create_img(Img& im, VkFormat fmt, int w, int h, int levels, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = fmt; ii.extent = {(uint32_t)w, (uint32_t)h, 1};
    ii.mipLevels = (uint32_t)levels; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL; ii.usage = usage; ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    Img n;
    if (vmaCreateImage(g().vma, &ii, &ai, &n.image, &n.alloc, nullptr) != VK_SUCCESS) { std::fprintf(stderr, "[VKGL] image %dx%d fmt %d failed\n", w, h, (int)fmt); return false; }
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
        VkShaderModule vs = p->vs, fs = p->fs;
        defer([vs, fs]() { if (vs) vkDestroyShaderModule(G->dev, vs, nullptr); if (fs) vkDestroyShaderModule(G->dev, fs, nullptr); });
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
    if (!alloc_buffer(nb, size, kBufUsage)) { std::fprintf(stderr, "[VKGL] buffer %zu bytes failed\n", size); return; }
    if (data) std::memcpy(nb.map, data, size);
    *b = nb;
    defer_destroy(old);
}
// Make [off, off+len) of the store safe to write: if recorded-but-unfinished draws read an overlapping range, move the buffer
// to a fresh copy (the old store lives on until the GPU is done with it).
static void make_writable(Buffer& b, size_t off, size_t len) {
    const bool busy = b.read_serial > g().completed_serial || take_live(b.take);
    if (b.read_hi > b.read_lo && busy && off < b.read_hi && off + len > b.read_lo) {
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
                ? create_img(t->img, fi.vk, w, h, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)
                : create_img(t->img, fi.vk, w, h, levels, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT);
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
    if (fi.depth) create_img(r->img, fi.vk, w, h, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    else create_img(r->img, fi.vk, w, h, 1, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT);
}

// ------------------------------------------------------------------------------------------------------------------
// Render passes and framebuffers
// ------------------------------------------------------------------------------------------------------------------

static VkRenderPass get_rp(VkFormat color, VkFormat color1, VkFormat depth, unsigned clear = 0) {
    // clear: 1 colour, 2 depth, 4 stencil are cleared by the pass's load op (compatible with the plain LOAD variant: pipelines use that one)
    uint64_t key = 1469598103934665603ull;
    for (uint64_t v : {(uint64_t)color, (uint64_t)color1, (uint64_t)depth, (uint64_t)clear}) { key ^= v + 0x9E3779B97F4A7C15ull; key *= 1099511628211ull; }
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
    vkcheck(vkCreateRenderPass(g().dev, &ri, nullptr, &rp), "vkCreateRenderPass");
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
        if (f->color_tex) { if (Tex* x = get_tex(f->color_tex)) t.color = &x->img; }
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
    vkCmdEndRenderPass(fr().main);
    g().pass_active = false;
    if (g().passprof) pp_mark(fr().main, "other");
}

struct ClearReq { unsigned flags; float color[4]; float depth; uint32_t stencil; };

// A pass on this target that can take draws needing (want_depth) / not needing depth: a pass that has the depth attachment serves both.
static bool pass_matches(GLuint fbo_id, const Target& t, bool want_depth) {
    Globals& gl = g();
    if (!gl.pass_active || gl.pass_fbo != fbo_id) return false;
    if (want_depth && t.depth && !gl.pass_has_depth) return false;
    const uint64_t cg = t.color->gen, c1g = t.color1 ? t.color1->gen : 0;
    if (gl.pass_has_depth) return t.fbo->built_color == cg && t.fbo->built_color1 == c1g && t.fbo->built_depth == (t.depth ? t.depth->gen : 0);
    return t.fbo->bnd_color == cg && t.fbo->bnd_color1 == c1g;
}

static bool begin_pass(GLuint fbo_id, const Target& t, const ClearReq* clr = nullptr, bool want_depth = true) {
    Globals& gl = g();
    if (pass_matches(fbo_id, t, want_depth)) return true;
    if (gl.pass_active) g_end_reason = gl.pass_fbo != fbo_id ? "fbo-switch" : "needs-depth/attach";
    end_pass();
    const bool use_depth = want_depth && t.depth;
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
    VkImageView views[3]; uint32_t nv = 0;
    views[nv++] = t.color->att_view;
    if (t.color1) views[nv++] = t.color1->att_view;
    const VkFormat f0 = t.color->fmt, f1 = t.color1 ? t.color1->fmt : VK_FORMAT_UNDEFINED;
    if (use_depth) {
        views[nv++] = t.depth->att_view;
        if (!f.fb || f.built_color != cg || f.built_color1 != c1g || f.built_depth != dg) {
            if (f.fb) { VkFramebuffer old = f.fb; defer([old]() { vkDestroyFramebuffer(G->dev, old, nullptr); }); }
            f.rp = get_rp(f0, f1, t.depth->fmt);
            VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi.renderPass = f.rp; fi.attachmentCount = nv; fi.pAttachments = views; fi.width = t.w; fi.height = t.h; fi.layers = 1;
            vkcheck(vkCreateFramebuffer(gl.dev, &fi, nullptr, &f.fb), "vkCreateFramebuffer");
            f.built_color = cg; f.built_color1 = c1g; f.built_depth = dg; f.w = t.w; f.h = t.h;
        }
        fb = f.fb; rp = f.rp;
    } else {
        if (!f.fb_nd || f.bnd_color != cg || f.bnd_color1 != c1g) {
            if (f.fb_nd) { VkFramebuffer old = f.fb_nd; defer([old]() { vkDestroyFramebuffer(G->dev, old, nullptr); }); }
            f.rp_nd = get_rp(f0, f1, VK_FORMAT_UNDEFINED);
            VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi.renderPass = f.rp_nd; fi.attachmentCount = nv; fi.pAttachments = views; fi.width = t.w; fi.height = t.h; fi.layers = 1;
            vkcheck(vkCreateFramebuffer(gl.dev, &fi, nullptr, &f.fb_nd), "vkCreateFramebuffer");
            f.bnd_color = cg; f.bnd_color1 = c1g; f.w = t.w; f.h = t.h;
        }
        fb = f.fb_nd; rp = f.rp_nd;
    }
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = rp; bi.framebuffer = fb; bi.renderArea = {{0, 0}, {(uint32_t)t.w, (uint32_t)t.h}};
    VkClearValue cvs[3]{};
    unsigned clear_flags = 0;
    if (clr && clr->flags) {   // the first thing on this target is a glClear: make it the load op (no read of the old contents)
        clear_flags = clr->flags & (use_depth ? 7u : 1u);
        bi.renderPass = get_rp(f0, f1, use_depth ? t.depth->fmt : VK_FORMAT_UNDEFINED, clear_flags);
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

static VkPipeline create_pipeline(const PipeKey& k, VkShaderModule vsm, VkShaderModule fsm) {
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
    pi.pColorBlendState = &cb; pi.pDynamicState = &dy; pi.layout = g().pipe_layout;
    pi.renderPass = (VkRenderPass)(uintptr_t)k.rp; pi.subpass = 0;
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

static void pipe_cache_init() {
    Globals& gl = *G;
    const auto& uuid = gl.ctx.props().pipelineCacheUUID;
    char hex[40]; for (int i = 0; i < VK_UUID_SIZE; i++) std::snprintf(hex + i * 2, 3, "%02x", uuid[i]);
    gl.pipe_tag = hex;
    const char* e = std::getenv("PSPRECOMP_PIPE_CACHE");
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
    VkPipeline pipe = create_pipeline(k, p.vs, p.fs);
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

static void pipe_warm_stop() {
    Globals& gl = *G;
    gl.warm_stop.store(true);
    if (gl.warm_thread.joinable()) gl.warm_thread.join();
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
    if (!compile_cached(Stage::Vertex, conv.vertex, &vspv, &err)) { p.log = "vertex: " + err; return false; }
    if (!compile_cached(Stage::Fragment, conv.fragment, &fspv, &err)) { p.log = "fragment: " + err; return false; }
    if (conv.ubo_size > kUboRange) { p.log = "uniform block too large"; return false; }
    if (conv.samplers.size() > (size_t)kMaxSamplerBindings) { p.log = "too many samplers"; return false; }
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    VkShaderModule nv, nf;
    mi.codeSize = vspv.size() * 4; mi.pCode = vspv.data(); if (vkCreateShaderModule(g().dev, &mi, nullptr, &nv) != VK_SUCCESS) { p.log = "vkCreateShaderModule"; return false; }
    mi.codeSize = fspv.size() * 4; mi.pCode = fspv.data(); if (vkCreateShaderModule(g().dev, &mi, nullptr, &nf) != VK_SUCCESS) { vkDestroyShaderModule(g().dev, nv, nullptr); p.log = "vkCreateShaderModule"; return false; }
    VkShaderModule ov = p.vs, of = p.fs;
    if (ov || of) defer([ov, of]() { if (ov) vkDestroyShaderModule(G->dev, ov, nullptr); if (of) vkDestroyShaderModule(G->dev, of, nullptr); });
    p.vs = nv; p.fs = nf;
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
        p.prev_on = false; p.late = 0;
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
        create_img(sn, src.fmt, src.w, src.h, 1, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT);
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

void draw_arrays(GLenum mode, GLint first, GLsizei count) { draw_multi(mode, &first, &count, 1); }

// ---- uniform memory ----
// One blend job: `n` vec4 of the uniform memory from vec4 `dst` on become a + (b - a) * t. (std430 layout of the blend program)
// kind: 0 as it is, 1 an object's placement (psp_turn_axes), 2..4 a projection the late turn applies to (1 + take_late's kind; pad: its number).
struct BlendJob { uint32_t dst, n, kind, pad; float a[16], b[16]; };
static_assert(sizeof(BlendJob) == 144, "matches the blend program's Job");
static constexpr size_t kUboChunk = 4u << 20, kTakeUboChunk = 2u << 20, kTakeJobs = 1u << 20;
static constexpr uint32_t kJobCap = (uint32_t)(kTakeJobs / sizeof(BlendJob)), kJobsPerBlock = 4 + 8;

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
        if (!alloc_buffer(c.jobs, kTakeJobs, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) || vkAllocateDescriptorSets(gl.dev, &ai, &c.cset) != VK_SUCCESS) { destroy_buffer_now(c.jobs); destroy_buffer_now(c.b); return nullptr; }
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
        if (member == 0) { static const bool turn = [] { const char* e = std::getenv("PSPRECOMP_INTERP_TURN"); return !(e && e[0] == '0'); }(); j.kind = turn ? 1 : 0; }   // an object's placement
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
    if (!p.prev_on) return;
    for (int m = 0; m < 3; m++) if (p.boff[m] >= 0 && !(m == 2 && p.late)) job(m, 0, 4);
    if (p.boff[3] >= 0) job(3, 0, 1);
    if (p.boff[4] >= 0) for (int k = 0; k < p.prev_bones; k++) job(4, k * 16, 4);
}

void draw_multi(GLenum mode, const GLint* firsts, const GLsizei* counts, GLsizei ndraws) {
    Tmr tdraw(&G->t_draw);
    GLState& s = st();
    if (s.discard || ndraws <= 0) return;
    Program* p = get_prog(s.program);
    static const bool trace = std::getenv("PSPRECOMP_VK_TRACE") != nullptr;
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
    if (p->conv.uses_rt && g().take) take_break("ray tracing");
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
    VkCommandBuffer cb = fr().main;

    // 3. pipeline
    PipeKey k;
    std::memset(&k, 0, sizeof k);
    k.prog = p->uid;
    k.rp = (uint64_t)(uintptr_t)g().pass_rp;
    k.ncolor = (uint8_t)g().pass_ncolor;
    k.topology = topo;
    const bool has_depth = g().pass_has_depth;
    k.flags = (s.depth_test ? 1 : 0) | (s.depth_mask ? 2 : 0) | (s.stencil ? 4 : 0) | (s.blend ? 8 : 0) | (s.cull ? 16 : 0) | (has_depth ? 32 : 0);
    k.cmask = s.color_mask;
    k.depth_func = (uint8_t)cop(s.depth_func);
    k.stencil_func = (uint8_t)cop(s.stencil_func); k.sfail = (uint8_t)sop(s.sfail); k.zfail = (uint8_t)sop(s.zfail); k.zpass = (uint8_t)sop(s.zpass);
    k.cull = s.cull_mode == GL_BACK ? 0 : s.cull_mode == GL_FRONT ? 1 : 2;
    k.bsrc_rgb = (uint8_t)bfactor(s.bl.src_rgb); k.bdst_rgb = (uint8_t)bfactor(s.bl.dst_rgb);
    k.bsrc_a = (uint8_t)bfactor(s.bl.src_a); k.bdst_a = (uint8_t)bfactor(s.bl.dst_a);
    k.beq_rgb = (uint8_t)bop(s.bl.eq_rgb); k.beq_a = (uint8_t)bop(s.bl.eq_a);
    Vao* vao = get_vao(s.vao);
    VkBuffer vbufs[kMaxAttribs]; VkDeviceSize voffs[kMaxAttribs] = {};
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
    if (g().bound_pipe != pipe) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); g().bound_pipe = pipe; }

    // 4. dynamic state
    const int vp[4] = {s.vp[0], s.vp[1], s.vp[2], s.vp[3]};
    if (std::memcmp(vp, g().cache_vp, sizeof vp) != 0 || g().cache_dr[0] != s.depth_range[0] || g().cache_dr[1] != s.depth_range[1]) {
        VkViewport v{(float)vp[0], (float)vp[1], (float)vp[2], (float)vp[3], (float)std::clamp(s.depth_range[0], 0.0, 1.0), (float)std::clamp(s.depth_range[1], 0.0, 1.0)};
        vkCmdSetViewport(cb, 0, 1, &v);
        VkRect2D sc{{0, 0}, {(uint32_t)t.w, (uint32_t)t.h}};
        vkCmdSetScissor(cb, 0, 1, &sc);
        std::memcpy(g().cache_vp, vp, sizeof vp); g().cache_dr[0] = s.depth_range[0]; g().cache_dr[1] = s.depth_range[1];
    }
    if (std::memcmp(g().cache_bc, s.blend_color, sizeof s.blend_color) != 0) { vkCmdSetBlendConstants(cb, s.blend_color); std::memcpy(g().cache_bc, s.blend_color, sizeof s.blend_color); }
    if (g().cache_st[0] != (int)s.stencil_cmask || g().cache_st[1] != (int)s.stencil_wmask || g().cache_st[2] != s.stencil_ref) {
        vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, s.stencil_cmask & 0xFF);
        vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, s.stencil_wmask & 0xFF);
        vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, (uint32_t)s.stencil_ref & 0xFF);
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
            if (p->prev_on || p->late) take_jobs(*uc, *p, (uint32_t)f.ubo_off);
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
    if (g().cache_ubo_off != p->last_offset || g().cache_set0 != p->last_set0) {
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g().pipe_layout, 0, 1, &p->last_set0, 1, &p->last_offset);
        g().cache_ubo_off = p->last_offset; g().cache_set0 = p->last_set0;
    }
    if (g().cache_set1 != set1) {
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g().pipe_layout, 1, 1, &set1, 0, nullptr);
        g().cache_set1 = set1;
    }

    if (p->conv.uses_rt) {
        // ray-query programs need this frame's acceleration structure; without one the draw is skipped (the scene was not built)
        if (!g().rt_on || !g().rt_ready[g().cur]) return;
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g().pipe_layout, 2, 1, &g().rt_set[g().cur], 0, nullptr);
    }

    // 6. vertex buffers + draw
    {
        GLint lo = firsts[0], hi = firsts[0] + counts[0];
        for (GLsizei i = 1; i < ndraws; i++) { lo = std::min(lo, firsts[i]); hi = std::max(hi, firsts[i] + counts[i]); }
        for (int loc = 0; loc < kMaxAttribs; loc++) {
            const Attrib* a = vao ? &vao->a[loc] : nullptr;
            if (!a || !a->enabled || !(p->conv.vertex_inputs & (1u << loc))) continue;
            Buffer* bf = get_buf(a->buffer);
            if (!bf) continue;
            const size_t stride = a->stride ? (size_t)a->stride : attr_bytes(a->size, a->type);
            const size_t r0 = a->offset + (size_t)lo * stride, r1 = a->offset + (size_t)(hi - 1) * stride + attr_bytes(a->size, a->type);   // end of the last vertex's attribute, not past it
            if ((bf->read_serial <= g().completed_serial && !take_live(bf->take)) || bf->read_hi <= bf->read_lo) { bf->read_lo = r0; bf->read_hi = r1; }
            else { bf->read_lo = std::min(bf->read_lo, r0); bf->read_hi = std::max(bf->read_hi, r1); }
            if (g().take) bf->take = g().take->id; else bf->read_serial = g().serial;
        }
    }
    bool vb_changed = false;
    for (int i = 0; i < nb; i++) if (g().cache_vb[i] != vbufs[i]) vb_changed = true;
    if (vb_changed && nb) {
        vkCmdBindVertexBuffers(cb, 0, nb, vbufs, voffs);
        for (int i = 0; i < nb; i++) g().cache_vb[i] = vbufs[i];
    }
    psp_spike::count_draws((unsigned)ndraws);
    if (ndraws == 1) {
        if (counts[0] > 0) vkCmdDraw(cb, (uint32_t)counts[0], 1, (uint32_t)firsts[0], 0);
    } else if (g().multi_draw) {
        VkMultiDrawInfoEXT mi[256];
        for (GLsizei base = 0; base < ndraws; base += 256) {
            const uint32_t n = (uint32_t)std::min<GLsizei>(256, ndraws - base);
            for (uint32_t i = 0; i < n; i++) mi[i] = {(uint32_t)firsts[base + i], (uint32_t)counts[base + i]};
            g().cmd_draw_multi(cb, n, mi, 1, 0, sizeof(VkMultiDrawInfoEXT));
        }
    } else {
        for (GLsizei i = 0; i < ndraws; i++) if (counts[i] > 0) vkCmdDraw(cb, (uint32_t)counts[i], 1, (uint32_t)firsts[i], 0);
    }
    g().draws += (uint64_t)ndraws;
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
    vkCmdClearAttachments(fr().main, n, ca, 1, &cr);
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
    if (simg == dimg && sx0 == dx0 && sy0 == dy0 && sx1 == dx1 && sy1 == dy1) return;   // a copy onto itself
    if (simg == dimg) { std::fprintf(stderr, "[VKGL] blit within one image is not supported (read fbo %u, draw fbo %u, mask 0x%x, src %d,%d-%d,%d dst %d,%d-%d,%d)\n", s.read_fbo, s.draw_fbo, mask, sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1); return; }
    auto whole = [&](const Img* di) { return std::min(dx0, dx1) <= 0 && std::min(dy0, dy1) <= 0 && std::max(dx0, dx1) >= di->w && std::max(dy0, dy1) >= di->h; };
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
}

// IEEE half -> float (the fp16 scene targets of HDR Scene are read back as 8-bit screenshots: clamped to 0..1).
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
    if (f16 && type == GL_FLOAT) {   // raw values (HDR Scene statistics): fp16 -> float, not clamped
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
    if (kind >= 2u) {
        bool turns = ((pc.projs >> jobs.j[i].pad) & 1u) != 0u;
        if (pc.kind != (turns ? kind : 0u)) return;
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
void take_vertices(GLuint id, size_t off, size_t stride, size_t n, const void* prev, const void* cur, unsigned fmask, unsigned umask) {
    if (!G || !G->take || !n || (off & 3) || (stride & 3) || !vtx_ready()) return;
    Take& k = *g().take;
    Buffer* b = get_buf(id);
    if (!b || !b->buf) return;
    int word[32], nw = 0;
    for (int i = 0; i < 32; i++) if (((fmask | umask) >> i) & 1u) word[nw++] = i;
    const size_t words = n * (size_t)nw * 2;
    if ((k.vsrc_used + words) * 4 > k.vsrc.size) {   // (no play has read it yet: the take is still being recorded)
        Buffer nb;
        if (!alloc_buffer(nb, std::max<size_t>(std::max<size_t>(k.vsrc.size * 2, 256u << 10), (k.vsrc_used + words) * 4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) return;
        if (k.vsrc_used) std::memcpy(nb.map, k.vsrc.map, k.vsrc_used * 4);
        destroy_buffer_now(k.vsrc);
        k.vsrc = nb;
    }
    uint32_t* d = (uint32_t*)k.vsrc.map + k.vsrc_used;
    const char* p = (const char*)prev; const char* c = (const char*)cur;
    for (size_t i = 0; i < n; i++, p += stride, c += stride) {
        for (int j = 0; j < nw; j++) std::memcpy(d++, p + word[j] * 4, 4);
        for (int j = 0; j < nw; j++) std::memcpy(d++, c + word[j] * 4, 4);
    }
    Take::Vtx v{};
    v.dst = b->buf;
    v.pc = {(uint32_t)(off / 4), (uint32_t)k.vsrc_used, (uint32_t)n, (uint32_t)(stride / 4), fmask, umask, 1.f};
    k.vtx.push_back(v);
    k.vsrc_used += words;
    k.info.verts += (unsigned)n;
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
        for (size_t j = 0; j < i && !v.set; j++) if (k.vtx[j].dst == v.dst) v.set = k.vtx[j].set;
        if (v.set) continue;
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = k.vpool; ai.descriptorSetCount = 1; ai.pSetLayouts = &gl.blend_dsl;
        if (vkAllocateDescriptorSets(gl.dev, &ai, &v.set) != VK_SUCCESS) { k.vtx.resize(i); return; }   // (more than 16 stores in one take: the rest stays as recorded)
        VkDescriptorBufferInfo bi[2] = {{v.dst, 0, VK_WHOLE_SIZE}, {k.vsrc.buf, 0, VK_WHOLE_SIZE}};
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

static void take_play_one(Take& k, float t, const TakeTurn* turn = nullptr) {
    Globals& gl = g();
    g_end_reason = "take"; end_pass();
    VkCommandBuffer cb = main_cb();
    if (gl.passprof) pp_mark(cb, "take");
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
    const bool blend = ((k.info.jobs != 0 || k.info.late != 0 || !k.vtx.empty()) && t != k.blend_t) || turning;
    if (copies || blend) sync();
    if (copies)
        for (TakeImg& e : k.imgs) {
            if (!e.keep.valid()) continue;
            VkImageCopy rg{};
            rg.srcSubresource = rg.dstSubresource = {e.aspect, 0, 0, 1};
            rg.extent = {(uint32_t)e.w, (uint32_t)e.h, 1};
            vkCmdCopyImage(cb, k.played ? e.keep.image : e.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, k.played ? e.image : e.keep.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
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
    k.stage_off = k.stage_over = 0;
}

// Free the takes that are done with, oldest first.
static void take_retire() {
    Globals& gl = g();
    if (gl.take) return;   // (only between two recordings)
    if (!gl.take_q.empty()) gl.take_idle = 0;
    else if (gl.take_idle < kIdleFrames && ++gl.take_idle == kIdleFrames) for (Take* k : gl.take_free) take_free_memory(*k);   // nothing records any more: a menu after a fight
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
    if (gl.take_free.empty()) {
        if ((int)gl.take_all.size() >= kTakes) return 0;
        std::unique_ptr<Take> n(new Take());
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; ci.queueFamilyIndex = gl.ctx.queue_family();
        if (vkCreateCommandPool(gl.dev, &ci, nullptr, &n->pool) != VK_SUCCESS) return 0;
        gl.take_free.push_back(n.get());
        gl.take_all.push_back(std::move(n));
    }
    g_end_reason = "take"; end_pass();
    Take* k = gl.take_free.back(); gl.take_free.pop_back();
    recording_reset(*k);
    k->id = gl.take_next++;
    k->closed = k->played = k->dead = k->grouped = false;
    k->blend_t = 1.f; k->turned = false; k->last_serial = 0;
    k->vtx.clear(); k->vsrc_used = 0;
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
    g_end_reason = "take-end"; end_pass();
    if (k->upload_open) { vkEndCommandBuffer(k->upload); k->u = k->upload; k->upload_open = false; }
    if (k->main_open) { vkEndCommandBuffer(k->main); k->t = k->main; k->main_open = false; }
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

bool take_play(unsigned long long id, float t, const TakeTurn* turn) {
    if (!G || G->take) return false;
    Globals& gl = g();
    Take* k = nullptr;
    for (Take* q : gl.take_q) if (q->id == id && q->closed) k = q;
    if (!k || (k->dead && k->played)) return false;
    take_catch_up(id - 1);
    take_play_one(*k, std::clamp(t, 0.f, 1.f), turn);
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

void take_late(int kind, int proj) {
    if (!G || !G->take) return;
    Program* p = get_prog(st().program);
    if (!p || !p->linked || (p->late == kind && p->late_proj == proj)) return;
    p->late = kind; p->late_proj = proj;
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
        destroy_buffer_now(k->vsrc);
        if (k->vpool) vkDestroyDescriptorPool(gl.dev, k->vpool, nullptr);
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
    if (!create_img(g().fb0_color, fb0_fmt, w, h, 1, kTexUsage, VK_IMAGE_ASPECT_COLOR_BIT)) return false;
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

bool core_init(SDL_Window* w, bool vsync, std::string* err) {
    G = new Globals();
    Globals& gl = *G;
    gl.window = w; gl.vsync = vsync;
    ContextOptions o;
    o.window = w;
    o.validation = std::getenv("PSPRECOMP_VK_VALIDATION") != nullptr;
    // Always ask for ray query when the GPU has it (the settings row decides whether it is used); needs a 1.2 instance.
    // PSPRECOMP_VK_RT=0 (the settings menu saves it while Ray-Traced Shadows is off) only turns the shadows off: ray-traced reflections
    // (PSPRECOMP_VK_RT_REFL=1) still need the device's ray query, which used to be left out of the device then (the row said unavailable).
    const char* rt_env = std::getenv("PSPRECOMP_VK_RT"); const char* rr_env = std::getenv("PSPRECOMP_VK_RT_REFL");
    o.want_ray_query = !(rt_env && !std::strcmp(rt_env, "0") && !(rr_env && rr_env[0] && std::strcmp(rr_env, "0"))) && !std::getenv("PSPRECOMP_VK_NO_RT");
    gl.validation = o.validation;
    if (const char* d = std::getenv("PSPRECOMP_VK_DEVICE")) { if (*d >= '0' && *d <= '9') o.device_index = std::atoi(d); else o.device_name = d; }
    if (!gl.ctx.init(o, err)) { delete G; G = nullptr; return false; }
    psp_startup_mark("Vulkan device up");
    gl.dev = gl.ctx.device();
    gl.vma = (VmaAllocator)gl.ctx.allocator();
    int dw = 0, dh = 0;
    SDL_Vulkan_GetDrawableSize(w, &dw, &dh);
    { const char* he = std::getenv("PSPRECOMP_HDR"); gl.ctx.set_hdr_wanted(he && he[0] && he[0] != '0'); }
    if (!gl.ctx.create_swapchain(dw, dh, vsync, err)) { core_shutdown(); return false; }
    psp_startup_mark("Vulkan swapchain up");
    gl.ts_period = gl.ctx.props().limits.timestampPeriod;
    gl.passprof_env = std::getenv("PSPRECOMP_VK_PASSPROF") != nullptr;
    gl.passprof = gl.passprof_env;
    { const char* sy = std::getenv("PSPRECOMP_VK_SYNC"); g_narrow_sync = sy && !std::strcmp(sy, "narrow"); }
    if (gl.ctx.has_multi_draw() && !std::getenv("PSPRECOMP_VK_NO_MULTIDRAW")) {
        gl.cmd_draw_multi = (PFN_vkCmdDrawMultiEXT)vkGetDeviceProcAddr(gl.dev, "vkCmdDrawMultiEXT");
        gl.multi_draw = gl.cmd_draw_multi != nullptr;
    }
    std::fprintf(stderr, "[VKGL] multi-draw: %s\n", gl.multi_draw ? "VK_EXT_multi_draw" : "loop of vkCmdDraw");
    gl.no_present = std::getenv("PSPRECOMP_VK_NO_PRESENT") != nullptr;
    if (const char* e = std::getenv("PSPRECOMP_VK_SUBMIT_EVERY")) kSubmitEvery = std::atoi(e) > 0 ? std::atoi(e) : 1 << 30;
    gl.ubo_align = (uint32_t)std::max<VkDeviceSize>(256, gl.ctx.props().limits.minUniformBufferOffsetAlignment);

    // depth/stencil format
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(gl.ctx.physical(), VK_FORMAT_D24_UNORM_S8_UINT, &fp);
    if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) && (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) gl.depth_fmt = VK_FORMAT_D24_UNORM_S8_UINT;   // depth "blits" are same-size copies (no blit feature needed)

    std::fprintf(stderr, "[VKGL] depth/stencil format %s, sync mode %s, driver %u, vendor 0x%x\n", gl.depth_fmt == VK_FORMAT_D24_UNORM_S8_UINT ? "D24S8" : "D32S8", g_narrow_sync ? "narrow" : "full", gl.ctx.props().driverVersion, gl.ctx.props().vendorID);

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
        VkDescriptorPoolSize ps2[2] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kFrames}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kFrames}};
        VkDescriptorPoolCreateInfo dp2{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp2.maxSets = kFrames; dp2.poolSizeCount = 2; dp2.pPoolSizes = ps2;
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
    pipe_cache_init();
    psp_startup_mark("pipeline cache loaded");

    // frames
    for (int i = 0; i < kFrames; i++) {
        Frame& f = gl.frames[i];
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; ci.queueFamilyIndex = gl.ctx.queue_family();
        vkcheck(vkCreateCommandPool(gl.dev, &ci, nullptr, &f.pool), "command pool");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; vkCreateFence(gl.dev, &fi, nullptr, &f.fence);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vkCreateSemaphore(gl.dev, &si, nullptr, &f.acquire_sem);
        f.stream = ++gl.stream_next;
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

bool rt_set_scene(const float* xyz, uint32_t tri_count, const uint32_t* tri_cols, const float* fx_xyz, uint32_t fx_tri_count, const uint32_t* fx_cols,
                 const float* st_xyz, uint32_t st_count, const uint32_t* st_cols, uint64_t st_version) {
    Globals& gl = g();
    const int i = gl.cur;
    gl.rt_ready[i] = false;
    if (!gl.rt_on || (!tri_count && !st_count)) return false;
    static const bool dbg = std::getenv("PSPRECOMP_RT_DEBUG") != nullptr;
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
    if (!gl.rt[i].record_build(cb, xyz, tri_count, tri_cols, fx_xyz, fx_tri_count, fx_cols, st_xyz, st_count, st_cols, st_version, &err)) { std::fprintf(stderr, "[VKGL] RT scene build failed: %s\n", err.c_str()); return false; }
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
    gl.rt_ready[i] = true;
    return true;
}
bool rt_available() { return G && G->rt_on; }
const char* rt_unavailable_reason() {
    static std::string why;
    if (!G) return "";
    if (G->rt_on) return "";
    char name[256]; std::snprintf(name, sizeof name, "%s", G->ctx.device_name().c_str());
    if (std::getenv("PSPRECOMP_VK_NO_RT") || (std::getenv("PSPRECOMP_VK_RT") && !std::strcmp(std::getenv("PSPRECOMP_VK_RT"), "0")))
        why = "Turned off by PSPRECOMP_VK_NO_RT / PSPRECOMP_VK_RT=0 for this run.";
#ifdef __ANDROID__
    else if (!pspvk::using_custom_driver())
        why = std::string("This phone's driver (") + name + ") has no ray query (VK_KHR_ray_query). On an Adreno 740 or newer, a Turnip driver under GPU Driver may add it (restart after choosing one).";
#endif
    else
        why = std::string("This GPU (") + name + ") has no hardware ray query support (VK_KHR_ray_query). It needs a GeForce RTX or Radeon RX 6000 series or newer, or an Adreno 740 or newer with a Turnip driver on Android.";
    return why.c_str();
}

void core_shutdown() {
    if (!G) return;
    Globals& gl = *G;
    pipe_warm_stop();   // before anything it builds with goes away
    if (gl.dev) vkDeviceWaitIdle(gl.dev);
    for (auto& r : gl.rt) r.destroy();
    if (gl.set2_pool) vkDestroyDescriptorPool(gl.dev, gl.set2_pool, nullptr);
    if (gl.set2_layout) vkDestroyDescriptorSetLayout(gl.dev, gl.set2_layout, nullptr);
    takes_destroy();
    for (auto& f : gl.frames) {
        for (auto& d : f.deferred) d();
        f.deferred.clear();
        for (auto p : f.pools) vkDestroyDescriptorPool(gl.dev, p, nullptr);
        for (auto& u : f.ubos) destroy_buffer_now(u.b);
        destroy_buffer_now(f.stage);
        if (f.ts) vkDestroyQueryPool(gl.dev, f.ts, nullptr);
        if (f.pp) vkDestroyQueryPool(gl.dev, f.pp, nullptr);
        if (f.pool) vkDestroyCommandPool(gl.dev, f.pool, nullptr);
        if (f.fence) vkDestroyFence(gl.dev, f.fence, nullptr);
        if (f.acquire_sem) vkDestroySemaphore(gl.dev, f.acquire_sem, nullptr);
    }
    // objects the game left behind
    gl.tex.each([](Tex& t) { destroy_img_now(t.img); });
    for (auto& r : gl.rbo) if (r) destroy_img_now(r->img);
    for (auto& b : gl.buf) if (b) destroy_buffer_now(*b);
    for (auto& f : gl.fbo) if (f) { if (f->fb) vkDestroyFramebuffer(gl.dev, f->fb, nullptr); if (f->fb_nd) vkDestroyFramebuffer(gl.dev, f->fb_nd, nullptr); }
    for (auto& p : gl.prg) if (p) { if (p->vs) vkDestroyShaderModule(gl.dev, p->vs, nullptr); if (p->fs) vkDestroyShaderModule(gl.dev, p->fs, nullptr); }
    for (auto& kv : gl.pipelines) vkDestroyPipeline(gl.dev, kv.second, nullptr);
    for (auto& kv : gl.render_passes) vkDestroyRenderPass(gl.dev, kv.second, nullptr);
    for (auto& kv : gl.samplers) vkDestroySampler(gl.dev, kv.second, nullptr);
    destroy_img_now(gl.fb0_color); destroy_img_now(gl.fb0_depth); destroy_img_now(gl.dummy); destroy_img_now(gl.snap);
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
    delete G;
    G = nullptr;
}

void core_drawable(int* w, int* h) { if (G) { *w = G->fb0_w; *h = G->fb0_h; } }

void core_drawable_query(SDL_Window* window, int* w, int* h) {
    int dw = 0, dh = 0;
    SDL_Vulkan_GetDrawableSize(window, &dw, &dh);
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
        std::fprintf(stderr, "[VKGL] %llu frames: %llu draws/frame, %llu feedback copies/frame, %zu pipelines, GPU %.2f ms/frame | CPU ms/frame: draw %.2f (incl. submit), submit %.2f in %.1f calls, upload %.2f, fence wait %.2f | buffer conflicts %.2f/frame (%.2f MB/frame) | passes %.1f/frame, clears folded %.1f/frame\n", (unsigned long long)swaps,
                     (unsigned long long)((gl.draws - last_draws) / 600), (unsigned long long)((gl.feedback_draws - last_fb) / 600), gl.pipelines.size(),
                     gl.gpu_ms_n ? gl.gpu_ms_sum / (double)gl.gpu_ms_n : 0.0, gl.t_draw * 1e3 / 600, gl.t_submit * 1e3 / 600, (double)gl.n_submit / 600, gl.t_upload * 1e3 / 600, gl.t_wait * 1e3 / 600, (double)gl.conflict_copies / 600, (double)gl.conflict_bytes / 600 / 1048576.0, (double)gl.passes / 600, (double)gl.clears_folded / 600);
        gl.conflict_copies = gl.conflict_bytes = 0; gl.passes = gl.clears_folded = 0;
        {   // GPU memory this layer holds (VMA), and what objects it is made of: a steady climb here is a leak
            VmaTotalStatistics vs; vmaCalculateStatistics(gl.vma, &vs);
            size_t ntex = 0, nbuf = 0, nrbo = 0, nfbo = 0; uint64_t texpx = 0;
            gl.tex.each([&](Tex& t) { ntex++; texpx += (uint64_t)t.img.w * (uint64_t)t.img.h; });
            for (auto& b : gl.buf) if (b) nbuf++;
            for (auto& r : gl.rbo) if (r) nrbo++;
            for (auto& f : gl.fbo) if (f) nfbo++;
            size_t ndef = 0; for (auto& f : gl.frames) ndef += f.deferred.size();
            const Context::DriverMemory dm = gl.ctx.take_driver_memory();
            std::fprintf(stderr, "[VKMEM] VMA %.0f MB in %u allocations (%u blocks, %.0f MB reserved) | textures %zu (%.1f Mpx), buffers %zu, renderbuffers %zu, fbos %zu, deferred frees %zu, texture names used %u, command buffers %zu | driver memory calls %u (%.2f ms, longest %.2f), %u blocks taken ahead, %.0f MB kept for reuse\n",
                         (double)vs.total.statistics.allocationBytes / 1048576.0, vs.total.statistics.allocationCount, vs.total.statistics.blockCount,
                         (double)vs.total.statistics.blockBytes / 1048576.0, ntex, (double)texpx / 1e6, nbuf, nrbo, nfbo, ndef, gl.tex.next - 1, gl.frames[0].cbs.size() + gl.frames[1].cbs.size(), dm.calls, dm.ms, dm.longest_ms, dm.ahead, (double)dm.kept_bytes / 1048576.0);
        }
        if (gl.passprof) {
            std::vector<std::pair<std::string, std::pair<double, uint64_t>>> v(gl.pp_acc.begin(), gl.pp_acc.end());
            std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
            for (size_t i = 0; i < v.size() && i < 8; i++)
                std::fprintf(stderr, "[VKPASS]   %-34s %6.2f ms/frame  (%.1f x/frame)\n", v[i].first.c_str(), v[i].second.first / 600.0, (double)v[i].second.second / 600.0);
            gl.pp_acc.clear();
        }
        gl.gpu_ms_sum = 0; gl.gpu_ms_n = 0; gl.t_draw = gl.t_submit = gl.t_wait = gl.t_upload = 0; gl.n_submit = 0;
        last_draws = gl.draws; last_fb = gl.feedback_draws;
    }
}

static bool g_hdr_dirty = false;
static bool g_vsync_dirty = false;   // vertical sync switched in the settings: new present mode (psp_present_sync.cpp)
void core_set_vsync(bool v) { if (G && G->vsync != v) { G->vsync = v; g_vsync_dirty = true; } }
void core_set_hdr(bool on) { if (!G) return; G->ctx.set_hdr_wanted(on); g_hdr_dirty = true; }
bool core_hdr_supported() { return G && G->ctx.hdr_supported(); }
void core_set_profile(bool on) { if (G) G->want_prof.store(on); }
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
    out->vendor = p.vendorID;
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

static int g_acquired = -1;   // the image core_swap_ready took for the next swap (acquire_sem of the current frame goes with it)
// Minimised or hidden: the window has no size, so there is no swapchain for it, and nobody sees the picture.
static bool window_hidden(const Globals& gl) { return (SDL_GetWindowFlags(gl.window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0; }
bool core_swap_ready() {
    Globals& gl = *G;
    const VkSwapchainKHR sc = gl.ctx.swapchain().handle;
    if (gl.no_present || g_acquired >= 0 || !sc || g_hdr_dirty || g_vsync_dirty || window_hidden(gl)) return true;
    uint32_t idx = 0;
    const VkResult r = vkAcquireNextImageKHR(gl.dev, sc, 0, fr().acquire_sem, VK_NULL_HANDLE, &idx);
    if (r == VK_NOT_READY || r == VK_TIMEOUT) return false;
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) g_acquired = (int)idx;
    return true;   // (an error comes up again in the swap, which deals with it)
}

void core_swap() {
    Globals& gl = *G;
    if (gl.take) take_break("swap");
    { static unsigned n = 0; if (++n % 900 == 0) pipe_cache_flush(); }   // new pipelines recorded since: keep the list and the driver's cache on disk (a crash must not lose a whole run's worth)
    Context& c = gl.ctx;
    c.memory_tick();
    end_pass();
    if (gl.snap.valid() && ++gl.snap_idle >= kIdleFrames) { defer_destroy(gl.snap); gl.snap = Img{}; }
    // Window resized: new swapchain and default framebuffer (the content of the old one is dropped, like a GL resize).
    int dw = 0, dh = 0;
    SDL_Vulkan_GetDrawableSize(gl.window, &dw, &dh);
    Frame& f = fr();
    const bool unseen = gl.no_present || (g_acquired < 0 && window_hidden(gl));
    if ((g_hdr_dirty || g_vsync_dirty) && !unseen && dw > 0 && dh > 0) {   // HDR or vertical sync switched in the settings: new swapchain (format / present mode), new default framebuffer
        g_hdr_dirty = false; g_vsync_dirty = false;
        g_acquired = -1;
        vkDeviceWaitIdle(gl.dev);
        std::string herr;
        if (c.create_swapchain(dw, dh, gl.vsync, &herr)) create_fb0(dw, dh);
        else std::fprintf(stderr, "[VKGL] swapchain switch (HDR / vertical sync) failed: %s\n", herr.c_str());
        vkDestroySemaphore(gl.dev, f.acquire_sem, nullptr);
        VkSemaphoreCreateInfo hsi{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; vkCreateSemaphore(gl.dev, &hsi, nullptr, &f.acquire_sem);
    }
    if (unseen) {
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
    uint32_t idx = 0;
    static double acq_ms = 0, pres_ms = 0, wait_ms = 0; static int swaps = 0; static double swap_t0 = 0;   // pacing diagnostics (PSPRECOMP_VK_SWAP_LOG=1)
    static const bool swap_log = std::getenv("PSPRECOMP_VK_SWAP_LOG") != nullptr;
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
        vkDeviceWaitIdle(gl.dev);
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
    VkCommandBuffer cb = main_cb();
    Img& src = gl.fb0_color;
    barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    mark_used(src);
    VkImage simg = c.swapchain().images[idx];
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.image = simg; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    const VkExtent2D e = c.swapchain().extent;
    VkImageBlit bl{};
    bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.srcOffsets[0] = {0, src.h, 0}; bl.srcOffsets[1] = {src.w, 0, 1};      // GL orientation -> window: flip y
    bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.dstOffsets[1] = {(int32_t)e.width, (int32_t)e.height, 1};
    vkCmdBlitImage(cb, src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, simg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    while (gl.render_sems.size() < c.swapchain().images.size()) {
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VkSemaphore sm; vkCreateSemaphore(gl.dev, &sci, nullptr, &sm); gl.render_sems.push_back(sm);
    }
    VkSemaphore render_sem = gl.render_sems[idx];
    submit_now(f.acquire_sem, VK_PIPELINE_STAGE_TRANSFER_BIT, render_sem, f.fence, false);
    f.end_serial = gl.serial - 1;
    f.fence_pending = true;
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &render_sem;
    VkSwapchainKHR sc = c.swapchain().handle; pi.swapchainCount = 1; pi.pSwapchains = &sc; pi.pImageIndices = &idx;
    const double t_pr0 = swap_log ? nowms() : 0;
    VkResult pr;
    { psp_perfline::RtScope pf_qp(psp_perfline::RT_QPRESENT);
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
    if (pr == VK_ERROR_SURFACE_LOST_KHR) { vkDeviceWaitIdle(gl.dev); c.destroy_swapchain(); }   // rebuilt on the next swap
    else if (pr != VK_SUCCESS && pr != VK_SUBOPTIMAL_KHR && pr != VK_ERROR_OUT_OF_DATE_KHR) std::fprintf(stderr, "[VKGL] present failed (%d)\n", (int)pr);
    log_stats();
    gl.cur = (gl.cur + 1) % kFrames;
    frame_begin(gl.cur);
}

}  // namespace vkgl
