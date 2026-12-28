// Vulkan backend foundation: instance, device, queue, allocator, optional SDL swapchain.
// Design: docs/VULKAN_PORT.md. The Vulkan loader is opened at run time (psp_vk_loader.h), never linked.
#pragma once
// VMA targets Vulkan 1.1 here: the 1.3 entry points it would otherwise call (vkGetDeviceBufferMemoryRequirements...) are not
// exported by libvulkan.so at Android API 29.
#ifndef VMA_VULKAN_VERSION
#define VMA_VULKAN_VERSION 1001000
#endif
#include "psp_vk_loader.h"   // <vulkan/vulkan.h> with function pointers resolved at run time
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct SDL_Window;
struct VmaAllocator_T;

namespace pspvk {

struct ContextOptions {
    bool validation = false;          // PSPRECOMP_VK_VALIDATION=1: VK_LAYER_KHRONOS_validation if installed
    int  device_index = -1;           // PSPRECOMP_VK_DEVICE=<index|name substring>; -1 = best (discrete first)
    std::string device_name;          // substring match, wins over device_index when non-empty
    SDL_Window* window = nullptr;     // null = headless (no surface, no swapchain)
    bool xr = false;                  // the headset's OpenXR runtime makes the instance and device (psp_xr.h)
    bool want_ray_query = false;      // enable VK_KHR_ray_query + acceleration structure when the device has them
};

struct Swapchain {
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    bool timed = false;               // made for timed presentation (retime_needed)
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    int hdr = 0;                      // 0 SDR, 1 scRGB (R16G16B16A16_SFLOAT, extended sRGB linear), 2 HDR10 (A2B10G10R10, ST2084 PQ)
};

class Context {
public:
    ~Context() { destroy(); }
    bool init(const ContextOptions& opt, std::string* err);
    void destroy();

    VkInstance instance() const { return instance_; }
    VkPhysicalDevice physical() const { return phys_; }
    VkDevice device() const { return dev_; }
    VkQueue queue() const { return queue_; }
    /// Held for every vkQueueSubmit / vkQueuePresentKHR / vkDeviceWaitIdle: the presenter thread (vkgl_present.cpp) shares the queue.
    std::mutex& queue_mutex() { return queue_mutex_; }
    void wait_idle() { std::lock_guard<std::mutex> lk(queue_mutex_); if (dev_) vkDeviceWaitIdle(dev_); }
    uint32_t queue_family() const { return qfam_; }
    VkCommandPool command_pool() const { return pool_; }
    VmaAllocator_T* allocator() const { return vma_; }
    // The allocator's calls to the driver since the last time this was asked, the blocks a thread took ahead, and what waits to be handed out (psp_vk_context.cpp).
    struct DriverMemory { unsigned calls = 0, ahead = 0; double ms = 0, longest_ms = 0; uint64_t kept_bytes = 0; };
    DriverMemory take_driver_memory();
    uint64_t kept_bytes() const;
    void memory_tick();                        // once a frame
    VkSurfaceKHR surface() const { return surface_; }
    const VkPhysicalDeviceProperties& props() const { return props_; }
    bool has_ray_query() const { return ray_query_; }
    VkExtent2D rate_texel() const { return rate_texel_; }
    bool has_multi_draw() const { return multi_draw_; }
    bool plain_screen() const { return plain_screen_; }   // the screen's own picture is made without the GPU's lossless compression (PowerVR)
    bool has_clip_distance() const { return clip_distance_; }
    bool has_fg() const { return fg_; }   // external memory + timeline semaphores, for frame generation (vkgl_share.cpp)
    bool has_astc_ldr() const { return astc_ldr_; }   // textureCompressionASTC_LDR, enabled on the device
    const std::string& device_name() const { return name_; }

    bool create_surface(std::string* err);
    bool recreate_surface(std::string* err);   // after VK_ERROR_SURFACE_LOST_KHR (Android window recreated)
    bool create_swapchain(int w, int h, int vsync, std::string* err);   // vsync: 0 off, 1 on, 2 VRR
    void destroy_swapchain();
    // Timed presentation on / off, for this and every later create_swapchain. true: the current swapchain has the wrong present mode.
    bool retime_needed(bool timed, int vsync);
    const Swapchain& swapchain() const { return sc_; }
    // HDR output: the swapchain takes an HDR format when the user wants it and the surface offers one (needs
    // VK_EXT_swapchain_colorspace, enabled at instance creation when present). Takes effect at the next create_swapchain.
    void set_hdr_wanted(bool on) { hdr_wanted_ = on; hdr_auto_ = false; }
    void set_hdr_auto() { hdr_auto_ = true; }   // on when the display is in HDR mode; create_swapchain decides
    bool hdr_wanted() const { return hdr_wanted_; }
    bool hdr_supported() const { return hdr_supported_; }   // as of the last create_swapchain
    int hdr_peak() const;    // the display's peak in nits, 0 = unknown
    std::string hdr_display_id() const;   // HdrDisplay::id
    int hdr_white() const;   // HdrDisplay::white
    void set_hdr_metadata(int peak, int paper);   // tells the display how bright the picture gets (scRGB / HDR10 only); cheap when nothing changed
    const std::string& hdr_reason() const { return hdr_reason_; }

    // One-shot command buffer helpers (init-time and tests; the frame path uses its own ring).
    VkCommandBuffer begin_once();
    bool end_once(VkCommandBuffer cb);   // submit + wait

private:
    void memory_ahead();
    VkDeviceSize block_ = 0;                   // the allocator's block size
    VkDeviceSize most_[VK_MAX_MEMORY_TYPES] = {};   // per memory type: used at most since its blocks had plenty of room
    bool ahead_ = false;                       // a thread takes the next block and gives back the ones not needed
    unsigned ticks_ = 0;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    bool astc_ldr_ = false;
    VkDevice dev_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    std::mutex queue_mutex_;
    uint32_t qfam_ = 0;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VmaAllocator_T* vma_ = nullptr;
    VkPhysicalDeviceProperties props_{};
    std::string name_;
    bool ray_query_ = false;
    bool fg_ = false;
    bool multi_draw_ = false;           // VK_EXT_multi_draw enabled (one command for a batch of strip segments)
    bool clip_distance_ = false;
    bool plain_screen_ = false;        // VK_EXT_image_compression_control enabled, for a driver that needs it
    VkExtent2D rate_texel_{};           // headset: VK_KHR_fragment_shading_rate enabled (foveation), pixels per texel of its rate image; 0 = no
    Swapchain sc_;
    bool hdr_wanted_ = false, hdr_auto_ = false, hdr_supported_ = false, colorspace_ext_ = false;
    int hdr_peak_ = 0;                  // Android only: the others follow hdr_display_now
    PFN_vkSetHdrMetadataEXT set_metadata_ = nullptr;
    VkSwapchainKHR meta_for_ = VK_NULL_HANDLE; int meta_peak_ = 0, meta_paper_ = 0;   // what set_hdr_metadata sent last
    bool timed_ = false;                // retime_needed
    VkPresentModeKHR present_mode(int vsync, uint32_t* offered = nullptr) const;
    bool hdr_asked_ = false;            // the surface offers HDR itself (not PSPRECOMP_VK_TEST_HDR)
    std::string hdr_reason_ = "The Vulkan swapchain has not been created yet.";
    SDL_Window* window_ = nullptr;
};

/// Quick probe used for backend selection: true if a Vulkan 1.1 device with a graphics queue exists.
bool vulkan_available(std::string* why);

// psp_hdr_display.cpp
struct HdrDisplay {
    bool on = false;   // a display of the desktop is in HDR mode now
    int peak = 0;      // its peak brightness in nits, 0 = unknown. With several HDR displays the lowest: too high a value clips the highlights
    std::string id;    // gamescope only: maker, product and name of the screen (SDL sees gamescope's own virtual one there)
    int white = 0;     // nits to send for ordinary white so that it looks like the system's own, 0 = unknown
    void add(int p) { peak = !on || !peak ? p : p && p < peak ? p : peak; on = true; }
};
HdrDisplay hdr_display();           // asks the system
HdrDisplay hdr_display_now();       // the last answer; the first call asks, and starts a thread that asks again every 2 s (not on Android)
bool hdr_display_changed();         // HDR mode went on or off since the last call: the swapchain's formats are out of date
void hdr_display_stop();
int edid_hdr_peak(const uint8_t* edid, size_t n);
std::string edid_id(const uint8_t* edid, size_t n);   // "VLV 3003 ANX7530 U"; empty = not an EDID

}  // namespace pspvk
