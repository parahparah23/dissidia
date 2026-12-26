// GL-on-Vulkan layer (docs/VULKAN_PORT.md): with PSPRECOMP_RENDERER=vulkan, glad's GL pointers are replaced by
// vkgl_api.cpp. Images are stored in GL orientation (row 0 = bottom), so coordinates behave as in GL; only the window
// present flips, culling front-face is inverted, and clip depth is remapped to [0,w] in the vertex shader.
#pragma once
#include <string>
#include <vector>

struct SDL_Window;

namespace vkgl {

/// PSPRECOMP_RENDERER=vulkan (or "vk") and Vulkan is usable here; asking for it on a machine without Vulkan falls back to OpenGL.
bool requested();
bool wanted();      // Vulkan is chosen, or nothing is (it is the default); says nothing about this machine
void preload();     // desktops: load and start the graphics driver on a thread of its own while the rest of the program starts
/// Whether a Vulkan 1.1 device can be used on this machine (probed once, needs SDL video initialised). *why says why not.
bool available(std::string* why);
/// Creates the Vulkan context for `window` (which must have been created with SDL_WINDOW_VULKAN) and installs the GL
/// entry points into glad's pointers. Returns false (with *err) if Vulkan cannot be used; nothing is installed then.
bool init(SDL_Window* window, bool vsync, std::string* err);
void shutdown();
/// SDL_GL_SwapWindow equivalent: submit the frame, flip-blit the default framebuffer to the swapchain, present.
void swap();
/// False while the display still holds every image of the swap chain: swap() would wait for one. (A true answer has taken the image.)
bool swap_ready();
void set_swap_interval(bool vsync);
/// SDL_GL_GetDrawableSize equivalent. Also resizes the default framebuffer to the new size (so a resize is never seen
/// half-applied by the renderer).
void drawable_size(SDL_Window* window, int* w, int* h);
bool active();
/// What the Vulkan device is, for the debug overlay (the GL strings of this layer are placeholders).
struct DeviceInfo {
    std::string name;            // VkPhysicalDeviceProperties::deviceName
    std::string api;             // "Vulkan 1.2.xxx"
    std::string driver;          // decoded driverVersion
    unsigned vendor = 0;
    double vram_total_gb = -1;   // largest device-local heap
};
bool device_info(DeviceInfo* out);
/// The device samples ASTC LDR blocks of this GL_COMPRESSED_RGBA_ASTC_*_KHR format (glCompressedTexImage2D works; issue #145).
bool astc_ldr(unsigned gl_format);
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
void take_prev(const TakePrev* p);                  // for the next draws of the bound program; null: nothing to blend
/// Vertices that move by themselves: the `n` vertices of `stride` bytes at byte `off` of a vertex buffer were `prev` on the frame before and
/// are `cur` as recorded (both laid out like the buffer). fmask: the 32-bit words of a vertex that are floats, umask: words of four 8-bit parts.
void take_vertices(unsigned buffer, size_t off, size_t stride, size_t n, const void* prev, const void* cur, unsigned fmask, unsigned umask);
bool take_end(TakeInfo* info = nullptr);            // false: the take was ended early (already drawn, not playable)
/// Late turn: what a take is turned by when it is shown, on top of the blend. take_late() says what the next draws of the bound program are:
/// 1 = drawn with projection number `proj` (0..30, the caller's numbering), 2 = placed in that projection's clip space already, 3 = a mark in clip
/// space that follows a point of the scene, 0 = nothing that turns. take_play() multiplies the projection of each such draw from the right by the
/// matrix of its kind (4x4 column-major) if its projection's bit is set in `projs` (marks: bit 31).
struct TakeTurn { unsigned projs = 0; float view[16], clip[16], mark[16]; };
void take_late(int kind, int proj);
bool take_play(unsigned long long id, float t, const TakeTurn* turn = nullptr);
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
/// "Preparing graphics": warmup_shaders compiles the shaders of assets/shaders.pack (PSPRECOMP_SHADER_PACK=<file>)
/// missing from the SPIR-V cache, with a progress screen. selftest draws known scenes to test the Vulkan driver; false
/// (with *why) = it draws wrong, shut the layer down and fall back. Call both after init().
bool selftest(std::string* why);
void warmup_shaders();
/// Builds the pipelines earlier runs recorded (<cache>/pipelines_<device>.rec), so no draw waits for the driver's
/// compile mid-fight: in the background when the driver's cache was loaded, else behind the same progress screen. Call
/// after warmup_shaders().
void warmup_pipelines();

}  // namespace vkgl
