#pragma once
// OpenXR headset output for the Vulkan backend (issue #132, docs/VR.md). Built only with -DPSPRECOMP_OPENXR_INCLUDE=<folder>,
// used only with PSPRECOMP_XR=1. Everything runs on the render thread, from vkgl_core.cpp.
#include "psp_vk_loader.h"
#include <chrono>
#include <string>

namespace psp_xr {
bool start(std::string* err);     // loader, instance, headset; false = no headset, the game runs in its window
bool active();
void panel_size(int* w, int* h);  // the flat panel: menus, videos, the HUD and our own overlays; it stands in the room
// The runtime makes the Vulkan objects itself (XR_KHR_vulkan_enable2).
VkResult create_instance(const VkInstanceCreateInfo* info, VkInstance* out);
VkPhysicalDevice physical_device(VkInstance inst);
VkResult create_device(VkPhysicalDevice phys, const VkDeviceCreateInfo* info, VkDevice* out);
bool create_session(VkInstance inst, VkPhysicalDevice phys, VkDevice dev, uint32_t queue_family, std::string* err);
enum Layer { SCENE, HUD, PANEL, MOTION, DEPTH, LAYERS };   // the 3D picture (both eyes side by side), the game's 2D over it, the panel (menus, our own messages)
/// The w x h image to fill for the frame being ended; VK_NULL_HANDLE when there is nothing to show.
/// It comes and goes in COLOR_ATTACHMENT_OPTIMAL. A new size makes new images: the device must be idle then (size_changes). The scene
/// keeps the largest size it had (dynamic resolution, psp_dynres.h) and fills the first w x h of it; iw x ih = the whole image.
VkImage acquire(Layer l, int w, int h, int* iw, int* ih);
bool size_changes(Layer l, int w, int h);
/// Space warp (XR_FB_space_warp): the headset makes every second picture itself, from the last one and how things move in it. MOTION and DEPTH above are the two
/// pictures it needs for that, both eyes side by side; a picture without them is shown as it is. Range: the distances depth 0 and 1 stand for, in the game's metres.
bool can_warp();
void warp_size(int* w, int* h);
VkFormat warp_depth_format(VkFormat otherwise);
void set_warp_range(float z_near, float z_far);
void keep_hud();                       // the HUD shown last once more
float last_work_ms();
void set_hud_parts(unsigned parts);   // the parts of the HUD layer to show, a bit each; the rest of its picture holds nothing useful
void end_frame();                 // after the queue submit: hands the picture to the headset
void end_session();               // pictures, spaces and session; before the Vulkan device goes. The game draws for a flat screen again.
void stop();                      // the rest, after the Vulkan instance; both do nothing when there is nothing left
void next_frame();                // events, controllers, wait for the headset's rhythm, the new head pose
void set_async(bool on);          // that wait on a thread of its own (vkgl.h xr_async)
bool frame_ready(double wait_ms); // it is over (then the picture is begun and the head's place read); wait_ms < 0: wait for it
double frame_due_ms();
std::chrono::steady_clock::time_point shown_at();
}  // namespace psp_xr
