// GL-on-Vulkan layer (docs/VULKAN_PORT.md): with PSPRECOMP_RENDERER=vulkan, glad's GL pointers are replaced by
// vkgl_api.cpp. Images are stored in GL orientation (row 0 = bottom), so coordinates behave as in GL; only the window
// present flips, culling front-face is inverted, and clip depth is remapped to [0,w] in the vertex shader.
#pragma once
#include "psp_par_copy.h"
#include <chrono>
#include "../../include/psp_fg_host.h"   // FgHandle, FgGpu
#include <cstdint>
#include <string>
#include <vector>

struct SDL_Window;

namespace vkgl {

/// PSPRECOMP_RENDERER=vulkan (or "vk") and Vulkan is usable here; asking for it on a machine without Vulkan falls back to OpenGL.
bool requested();
bool wanted();      // Vulkan is chosen, or nothing is (it is the default); says nothing about this machine
void preload();     // desktops: load and start the graphics driver on a thread of its own while the rest of the program starts
void preload_wait();   // before the first call into the Vulkan loader on another thread (SDL_CreateWindow makes one)
/// Whether a Vulkan 1.1 device can be used on this machine (probed once, needs SDL video initialised). *why says why not.
bool available(std::string* why);
/// Creates the Vulkan context for `window` (which must have been created with SDL_WINDOW_VULKAN) and installs the GL
/// entry points into glad's pointers. Returns false (with *err) if Vulkan cannot be used; nothing is installed then.
bool init(SDL_Window* window, int vsync, std::string* err);
void shutdown();
/// SDL_GL_SwapWindow equivalent: submit the frame, flip-blit the default framebuffer to the swapchain, present.
void swap();
/// Timed presentation (off by default: swap() presents at once). On, swap() queues the frame and a presenter thread shows
/// it at its due time. Call these on the render thread.
void present_timed(bool on);
/// Due time of the next swap(), in std::chrono::steady_clock ms (without one: the next step of the frame rate's grid).
/// wait_until (same clock): no waiting for a free queue slot after it (0: at most 100 ms).
void present_due(double due_ms, double wait_until = 0, bool real = true);
/// Forget the queued frames and wait until the presenter thread is idle.
void present_drop();
void present_drop_generated();
/// Since the presenter started (it ends with present_timed(false)): frames on screen, skipped as late, replaced by a
/// newer one or not queued for want of a free slot.
void present_counts(uint64_t* shown, uint64_t* late, uint64_t* replaced, uint64_t* real_lost = nullptr);
/// The last swap() was queued: the presenter thread times its present.
bool present_queued();
/// Nothing is queued for the screen and nothing is on its way there.
bool present_drained();
/// Waits until the queued frames are on screen, at most timeout_ms.
void present_wait_drained(int timeout_ms);
/// A failure (no presenter thread, no queue image, device lost) turned timed presentation off since it was last turned on.
bool present_failed();
/// The window is minimised: nothing is presented (and no swapchain is rebuilt) until it is back.
bool minimized();
/// The swapchain stays as timed presentation needs it (MAILBOX with vertical sync), so switching timed presentation on and
/// off does not rebuild it. Frames shown directly meanwhile do not tear either, and with vertical sync on they are held to
/// the screen's refresh rate.
void present_keep(bool on);
/// False while the display still holds every image of the swap chain: swap() would wait for one. (A true answer has taken the image.)
bool swap_ready();
void set_swap_interval(int vsync);   // 0 off, 1 on, 2 VRR (psp_present_sync.h)
/// SDL_GL_GetDrawableSize equivalent. Also resizes the default framebuffer to the new size (so a resize is never seen
/// half-applied by the renderer).
void drawable_size(SDL_Window* window, int* w, int* h);
bool can_instance();              // two eyes in one draw: the device has clip distances
void set_xr_hud(unsigned tex, unsigned parts);    // headset: the game's 2D over a fight, for the next swap; parts: a bit for each part (psp_vr::HudPart) with something in it
/// Headset: the wait for its next picture runs on a thread of its own, so that the render thread can record meanwhile. xr_frame_ready: that wait is over
/// and the head's place known (wait_ms: for so long at most; < 0: until it is). xr_shown_at: when the picture about to be drawn will be seen.
void xr_async(bool on);
bool xr_frame_ready(double wait_ms);
double xr_frame_due_ms();        // how long until then, going by the last ones
std::chrono::steady_clock::time_point xr_shown_at();
void keep_xr_hud();               // headset: the HUD of the last swap once more, nothing new in it
bool ab_on(const char* what);     // PSPRECOMP_VK_AB=<pictures>,<what>: false / true by turns, every so many pictures of a fight, for comparing two ways in one run ([AB] lines); always true for anything else
/// glClear of the bound framebuffer's depth / stencil, once something draws with them again: until then they stay as they are, and a tile-based chip is spared
/// a pass for it. For a buffer that nothing copies or samples in between.
void clear_late(unsigned mask);
bool can_space_warp();            // headset: its software can make every second picture itself (psp_vr::space_warp)
void set_xr_scene(unsigned tex, unsigned depth_rb = 0);  // headset: the picture for both eyes behind the window's (0 = none: the window's picture is opaque), for the next swap
bool xr_mirror_wanted(int* w, int* h);   // headset on a PC: the window can take a picture of what it shows now; its size
struct XrShown { unsigned scene, hud, parts; int hud_w, hud_h; bool panel; };
XrShown xr_shown();               // what the next swap gives the headset (the panel is framebuffer 0)
void set_xr_mirror(unsigned tex);   // the window's picture for the next swap
bool can_foveate();               // headset: the device takes a shading rate image
void set_foveation(int level);    // headset: 0 off, 1 low, 2 high: one colour for several pixels away from the lens' middle, from the next render pass on
void set_full_rate(bool on);      // the following draws are left out of it (fine lines, cut-out textures)
void set_instances(int n);        // copies of every following draw (gl_InstanceID); set it back to 1
bool active();
/// What the Vulkan device is, for the debug overlay (the GL strings of this layer are placeholders).
struct DeviceInfo {
    std::string name;            // VkPhysicalDeviceProperties::deviceName
    std::string api;             // "Vulkan 1.2.xxx"
    std::string driver;          // decoded driverVersion
    unsigned vendor = 0;
    bool discrete = false;       // a graphics card, not a GPU sharing the memory with the CPU
    double vram_total_gb = -1;   // largest device-local heap
    bool ray_query = false;      // the graphics chip has it and it is on (never a CPU)
};
bool device_info(DeviceInfo* out);
/// The device samples ASTC LDR blocks of this GL_COMPRESSED_RGBA_ASTC_*_KHR format (glCompressedTexImage2D works; issue #145).
bool astc_ldr(unsigned gl_format);
/// Deferred second copy of draws, for the HDR highlight layer (psp_ge_draw.cpp). Between mirror_to and mirror_off every draw is also
/// noted for framebuffer `fbo`, blended there with (src, dst), without depth writes. The notes are drawn in one render pass by
/// mirror_flush(), or by itself before the depth buffer they are tested against is cleared and in
/// glFinish: a pass per draw would cost a tiled GPU a full tile load and store each time. `clear`: the layer is cleared to 0 first. mirror_drop: forget what was noted for `fbo`.
/// `times`: each draw is drawn that often (a stage piece that shines stronger than its own colour).
/// `depth`: keep the draw's depth test (against the depth buffer as it is when the notes are drawn).
void mirror_to(unsigned fbo, unsigned src, unsigned dst, bool clear, int times = 1, bool depth = true);
/// The same for a second layer (the HUD over the scene, psp_ge_draw.cpp), with alpha factors of its own; its draws keep their
/// depth / stencil tests and writes, so `fbo` has a depth-stencil of its own.
void mirror_hud(unsigned fbo, unsigned white_fbo, unsigned src, unsigned dst, unsigned asrc, unsigned adst, bool clear, bool solid = false);   // solid: the noted draw writes alpha 1; white_fbo: replayed there too, cleared to 1
void mirror_off();   // both
void mirror_flush();
void mirror_drop(unsigned fbo);
unsigned long long mirror_runs();   // changes with every replay
/// GPU time, for the performance overlay. take_perf() returns the averages since its last call: gpu_ms = GPU time per frame (timestamp
/// queries around every submission), passes = the most expensive render passes / other GPU work, per frame, largest first.
/// set_profile(true) turns the per-pass recording on (a few timestamps per pass), off again when the overlay is closed.
struct PerfSample {
    double gpu_ms = -1;
    struct Pass { std::string label; double ms; };
    std::vector<Pass> passes;
};
void set_profile(bool on);
bool take_perf(PerfSample* out);
/// Takes. Everything drawn between take_begin() and take_end() is recorded once and kept; take_play() has the GPU draw it again, into
/// the same targets, with the matrices given by take_prev() blended towards the recorded ones (t = 0: the previous frame's, 1: as
/// recorded). The frames between two game frames then cost the CPU next to nothing. Render thread only.
/// Every take is played at least once and in order (one dropped before its turn is played on the way out): later frames build on its
/// uploads and pictures. Reading pixels back or flushing inside a take ends it early: it is drawn once and cannot be played again.
struct TakePrev {
    const float* world;     // 4x4 column-major, like the uniforms
    const float* view;
    const float* proj;
    const float* uvxf;      // 4 floats
    const float* bones;     // nbones 4x4 matrices
    int nbones;
};
struct TakeInfo { unsigned draws = 0, passes = 0, blocks = 0, jobs = 0, verts = 0, images = 0, kept = 0, late = 0; };
bool take_supported();
unsigned long long take_begin();                    // 0: not now (no Vulkan, no free take): draw as usual
/// The same for any other float uniform of the bound program (a clock, a place): what the `n` floats at `loc` were. null: nothing to blend.
/// turn: how the late turn below reaches it if it is drawn for projection `proj`: 0 not, 1 a direction in view space, 2 a point in view space
/// (their xyz; a fourth number stays as recorded), 3 the view matrix
/// (4x4) itself, 4 its inverse. With a turn the value goes along even if nothing moved.
void take_prev_uniform(int loc, const float* v, int n, int turn = 0, int proj = -1);
void take_prev(const TakePrev* p);                  // for the next draws of the bound program; null: nothing to blend
/// Vertices that move by themselves: the `n` vertices of `stride` bytes at byte `off` of a vertex buffer were `prev` on the frame before and
/// are `cur` as recorded (both laid out like the buffer). fmask: the 32-bit words of a vertex that are floats, umask: words of four 8-bit parts.
void take_vertices(unsigned buffer, size_t off, size_t stride, size_t n, const void* prev, const void* cur, unsigned fmask, unsigned umask);
/// The same for the vertices of `n` parts, one after the other from the start of the buffer on (floats only). False: none of them moves.
bool take_parts(unsigned buffer, size_t stride, const PspTriPart* parts, size_t n, unsigned fmask);
bool take_end(TakeInfo* info = nullptr);            // false: the take was ended early (already drawn, not playable)
/// Late turn: what a take is turned by when it is shown, on top of the blend. take_late() says what the next draws of the bound program are:
/// 1 = drawn with projection number `proj` (0..30, the caller's numbering), 2 = placed in that projection's clip space already, 3 = a mark in clip
/// space that follows a point of the scene, 0 = nothing that turns. take_play() multiplies the projection of each such draw from the right by the
/// matrix of its kind (4x4 column-major) if its projection's bit is set in `projs` (marks: bit 31).
struct TakeTurn { unsigned projs = 0; float view[16], clip[16], mark[16]; };
void take_late(int kind, int proj);
/// A headset: the matrices of the two eyes (u_eye, u_eye1) belong to the picture shown, not to the recording. take_eyes() says from which entry of the
/// table given to take_play() the next draws of the bound program take theirs. which: 0 = both, 1 / 2 = the left / right eye's in u_eye; slot < 0: as recorded.
/// The table: `n` entries of 32 floats, the two matrices of a slot each. pos: where the two eyes are in the world (u_eyepos0, u_eyepos1), 4 floats each.
constexpr int kTakeEyes = 800;
/// world, view, scene: for space warp, which has to know how things moved over the picture. From the world to each eye's clip space (column-major), the
/// game's camera as uniforms have it (at the recorded end), and for each slot whether it is seen just so. Without `world` the picture says nothing about it.
struct TakeEyes { const float* table = nullptr; int n = 0; float pos[8] = {}; const double* world = nullptr; const float* view = nullptr; const unsigned char* scene = nullptr; };
void take_eyes(int slot, int which);
/// The same for a uniform of the bound program that is made from one eye's camera (screen effects). M is the matrix of `eye` (0 / 1) in entry `slot`.
/// op: 1 M itself, 2 directions and 3 points in the world, `n` floats (3 or whole vec4s; a fourth number stays as recorded): M times the blend of was and now.
void take_eye_uniform(int loc, int op, int slot, int eye, const float* was = nullptr, const float* now = nullptr, int n = 16);
bool take_play(unsigned long long id, float t, const TakeTurn* turn = nullptr, const TakeEyes* eyes = nullptr);
void take_drop(unsigned long long id);              // not wanted any more (this one and every older one)
void take_drop_one(unsigned long long id);          // only this one
/// Takes that are always played together, in this order (split screen: the views of one frame). Each then finds what it reads the way it was when the
/// group was played first, although the others draw into it as well. Before the first play of the group.
void take_group(const unsigned long long* ids, int n);
void take_drop_all();
/// The picture of take `id`, just played, is about to be shown or read (0: done with it). Takes recorded since draw into the same buffers, and
/// what uses a buffer in the normal way first plays all of them; until take_view(0) what `id` drew is used as it is instead.
void take_view(unsigned long long id);
unsigned take_unseen();                             // takes played for their effects only, since the last call (diagnostics)
bool take_recording();
/// Test aid: copies of everything that can be drawn into, and putting them back.
void pictures_save();
void pictures_restore();
/// Dynamic resolution. keep_images(true): the memory of deleted render targets is kept for new ones of any size (at most 1 GB), so
/// a render scale switch needs no new memory. take_gpu_ms(): GPU time per frame, averaged since its last call;
/// -1 = none measured. Call both on the GL thread.
void keep_images(bool on);
double take_gpu_ms();
double gpu_total_ms();   // GPU time of this program's submissions so far; 0 without timestamps
void take_keep(bool on);   // on: the takes keep their memory while nothing records
/// "Preparing graphics": warmup_shaders compiles the shaders of assets/shaders.pack (PSPRECOMP_SHADER_PACK=<file>)
/// missing from the SPIR-V cache, with a progress screen. selftest draws known scenes to test the Vulkan driver; false
/// (with *why) = it draws wrong, shut the layer down and fall back. Call both after init().
bool selftest(std::string* why);
void warmup_shaders();
/// Builds the pipelines earlier runs recorded (<cache>/pipelines_<device>.rec), so no draw waits for the driver's
/// compile mid-fight: in the background when the driver's cache was loaded, else behind the same progress screen. Call
/// after warmup_shaders().
void warmup_pipelines();

// Frame generation: images and a timeline semaphore shared with the host program (vkgl_share.cpp; psp_fg_host.h moves the
// handles). Without PSPRECOMP_HAVE_FG all of these fail. Render thread only, except timeline_reached. The GPU never waits
// for the host (it may die at any time): the CPU asks first.
bool fg_supported(std::string* why);
bool fg_gpu(FgGpu* out);
/// An RGBA8 texture whose memory the host can import. `handle` is the caller's until FgHost::open takes it: set it to -1 then.
struct SharedImage { unsigned tex = 0; FgHandle handle = -1; };
bool create_shared_image(int w, int h, SharedImage* out);
void destroy_shared_image(SharedImage* s);
/// The one timeline semaphore. The handle belongs to the caller like an image's.
bool create_timeline(FgHandle* h);
/// Sync-fd mode (psp_fg_protocol.h kFgSyncFd): the driver cannot share a timeline semaphore, so it stays ours. Linux and
/// Android; always false on Windows.
bool sync_fd();
/// The sync fd of the last release_to_host (-1: already signalled; the caller's to close) and the value it released.
void take_release(int* fd, uint64_t* value);
/// The host's batch is submitted: `fd` signals when it is done, and the timeline is then taken to `value` (0: no outputs).
/// Takes the fd.
void host_batch(int fd, uint64_t value);
/// Closes an exported handle that no host took over (-1: nothing).
void close_handle(FgHandle h);
void destroy_timeline();   // not while another thread is in timeline_reached
/// CPU wait until the timeline is at `v`; false after `ms` milliseconds or on an error. Any thread.
bool timeline_reached(uint64_t v, uint32_t ms);
/// CPU wait until the GPU has finished the last real frame handed over (swap); false after `ms` milliseconds or on an
/// error. True when there is none. It never waits for anything the host signals.
bool wait_last_frame(uint32_t ms);
/// The next write replaces the whole image: what it holds (the host's by now) is not taken over.
void discard_contents(unsigned tex);
/// The whole GL state (not the objects' contents), for work done in the middle of the game's drawing.
void state_save();
void state_restore();
/// Back to GENERAL + EXTERNAL ownership without a signal, after sampling an acquired image the host will write again.
void return_to_host(unsigned tex);
/// GENERAL + EXTERNAL ownership, then submits. Always signals `signal` (there is no release without a signal); does
/// nothing for an unknown texture or without a timeline.
/// False, with nothing signalled: the counter is already at signal (the host over-signalled): treat it as lost.
bool release_to_host(unsigned tex, uint64_t signal);
/// Takes the image back after the host's signal `wait`. False, with nothing queued, unless `wait` is already reached.
bool acquire_from_host(unsigned tex, uint64_t wait);

}  // namespace vkgl
