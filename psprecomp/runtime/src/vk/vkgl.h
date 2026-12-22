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
/// Whether a Vulkan 1.1 device can be used on this machine (probed once, needs SDL video initialised). *why says why not.
bool available(std::string* why);
/// Creates the Vulkan context for `window` (which must have been created with SDL_WINDOW_VULKAN) and installs the GL
/// entry points into glad's pointers. Returns false (with *err) if Vulkan cannot be used; nothing is installed then.
bool init(SDL_Window* window, bool vsync, std::string* err);
void shutdown();
/// SDL_GL_SwapWindow equivalent: submit the frame, flip-blit the default framebuffer to the swapchain, present.
void swap();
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
