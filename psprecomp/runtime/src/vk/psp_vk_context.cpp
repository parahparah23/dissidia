#include "psp_vk_context.h"
#ifdef PSPRECOMP_OPENXR
#include "psp_xr.h"
#endif
#include "psp_env_hot.h"
#include <SDL.h>
#include "../../include/psp_perfline.h"
#include <SDL_vulkan.h>
#include <SDL_syswm.h>
#ifdef __ANDROID__
#include "../psp_gpu_driver.h"
#include "../../include/psp_android.h"
#endif
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_IMPLEMENTATION
#include "../../third_party/vk_mem_alloc.h"

namespace pspvk {

static VKAPI_ATTR VkBool32 VKAPI_CALL dbg_cb(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* d, void*) {
    std::fprintf(stderr, "[VK%s] %s\n", (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) ? " ERROR" : "", d->pMessage);
    return VK_FALSE;
}

static bool has_ext(const std::vector<VkExtensionProperties>& v, const char* n) {
    for (auto& e : v) if (!std::strcmp(e.extensionName, n)) return true;
    return false;
}

// The allocator's way to the driver. It takes memory in blocks and gives an empty block back as soon as anything else of that memory type is freed: a vertex
// ring that is renewed every few frames and just does not fit into the other blocks would cost a new block each time, in the middle of a fight. So a block that
// is given back waits here for some seconds and is handed out again. Blocks stay mapped until the driver gets them back.
struct MemBlock { VkDevice dev; VkDeviceMemory mem; VkDeviceSize size; uint32_t type; void* map; double since; };
static constexpr double kBlockKeepSec = 5.0;
static std::mutex g_mem_mu;
static std::vector<MemBlock> g_mem_used, g_mem_kept;
static Context::DriverMemory g_mem_stat;
// The driver's calls for a block can hold up a frame as well, most of all where graphics memory is the machine's RAM and has to be cleared first. So a thread makes
// them, one at a time: while the blocks of a memory type are nearly full and still filling it takes the next one (Context::memory_ahead), which waits in g_mem_kept
// until the allocator asks for it or the type has not grown for kAheadKeepSec, and it gives back the blocks nobody wanted (Context::memory_tick).
static constexpr double kAheadKeepSec = 20.0;
static struct { bool busy; uint32_t type; VkDeviceSize size; double not_before; } g_job;   // size: of the block it takes, 0 = it gives one back. not_before: no block is taken ahead until then
static std::condition_variable g_job_cv;
static double mem_now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static MemBlock* mem_block(VkDevice dev, VkDeviceMemory mem) { for (MemBlock& b : g_mem_used) if (b.mem == mem && b.dev == dev) return &b; return nullptr; }
static void mem_count(double t0, unsigned calls) {   // a frame was held up from t0 to now
    const double ms = (mem_now() - t0) * 1e3;
    g_mem_stat.calls += calls; g_mem_stat.ms += ms; g_mem_stat.longest_ms = std::max(g_mem_stat.longest_ms, ms);
}
static void mem_release(VkDevice dev) {   // all that waits goes to the driver
    for (size_t i = g_mem_kept.size(); i-- > 0;) {
        if (g_mem_kept[i].dev != dev) continue;
        vkFreeMemory(dev, g_mem_kept[i].mem, nullptr);
        g_mem_kept.erase(g_mem_kept.begin() + (std::ptrdiff_t)i);
    }
}
static VKAPI_ATTR VkResult VKAPI_CALL mem_allocate(VkDevice dev, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks* cb, VkDeviceMemory* out) {
    std::unique_lock<std::mutex> lk(g_mem_mu);
    const bool block = ai->pNext == nullptr;   // (memory for a single image or buffer names it there)
    if (block && g_job.busy && g_job.type == ai->memoryTypeIndex && g_job.size == ai->allocationSize) {   // the thread is at it: sooner there than with a call from here
        const double t0 = mem_now();
        g_job_cv.wait(lk, [] { return !g_job.busy; });
        mem_count(t0, 0);
    }
    if (block)
        for (size_t i = g_mem_kept.size(); i-- > 0;) {
            const MemBlock b = g_mem_kept[i];
            if (b.dev != dev || b.type != ai->memoryTypeIndex || b.size != ai->allocationSize) continue;
            g_mem_kept.erase(g_mem_kept.begin() + (std::ptrdiff_t)i);
            g_mem_used.push_back(b);
            *out = b.mem;
            return VK_SUCCESS;
        }
    const double t0 = mem_now();
    VkResult r = vkAllocateMemory(dev, ai, cb, out);
    if (r != VK_SUCCESS) {   // no memory left: once more without what waits here
        const bool more = g_job.busy || !g_mem_kept.empty();
        g_job_cv.wait(lk, [] { return !g_job.busy; });
        g_job.not_before = t0 + 60;
        if (more) { mem_release(dev); r = vkAllocateMemory(dev, ai, cb, out); }
    }
    mem_count(t0, 1);
    if (r == VK_SUCCESS && block) g_mem_used.push_back({dev, *out, ai->allocationSize, ai->memoryTypeIndex, nullptr, 0});
    return r;
}
static VKAPI_ATTR void VKAPI_CALL mem_free(VkDevice dev, VkDeviceMemory mem, const VkAllocationCallbacks* cb) {
    std::lock_guard<std::mutex> lk(g_mem_mu);
    if (MemBlock* b = mem_block(dev, mem)) {
        b->since = mem_now();
        g_mem_kept.push_back(*b);
        g_mem_used.erase(g_mem_used.begin() + (b - g_mem_used.data()));
        return;
    }
    vkFreeMemory(dev, mem, cb);
}
static VKAPI_ATTR VkResult VKAPI_CALL mem_map(VkDevice dev, VkDeviceMemory mem, VkDeviceSize off, VkDeviceSize size, VkMemoryMapFlags flags, void** out) {
    std::lock_guard<std::mutex> lk(g_mem_mu);
    MemBlock* b = mem_block(dev, mem);
    if (!b) return vkMapMemory(dev, mem, off, size, flags, out);
    if (!b->map) if (const VkResult r = vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, flags, &b->map); r != VK_SUCCESS) { b->map = nullptr; return r; }
    *out = (char*)b->map + off;
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL mem_unmap(VkDevice dev, VkDeviceMemory mem) {
    std::lock_guard<std::mutex> lk(g_mem_mu);
    if (!mem_block(dev, mem)) vkUnmapMemory(dev, mem);
}
uint64_t Context::kept_bytes() const {
    std::lock_guard<std::mutex> lk(g_mem_mu);
    uint64_t n = 0;
    for (const MemBlock& b : g_mem_kept) if (b.dev == dev_) n += b.size;
    return n;
}
Context::DriverMemory Context::take_driver_memory() {
    const uint64_t kept = kept_bytes();
    std::lock_guard<std::mutex> lk(g_mem_mu);
    DriverMemory d = g_mem_stat;
    g_mem_stat = {};
    d.kept_bytes = kept;
    return d;
}
static void mem_job(MemBlock b) {   // the thread: gives b back, or takes a block like b when b has no memory
    const bool take = b.mem == VK_NULL_HANDLE;
    bool ok = true;
    if (take) {
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = b.size; ai.memoryTypeIndex = b.type;
        ok = vkAllocateMemory(b.dev, &ai, nullptr, &b.mem) == VK_SUCCESS;
    } else vkFreeMemory(b.dev, b.mem, nullptr);
    std::lock_guard<std::mutex> lk(g_mem_mu);
    if (take && ok) {
        b.since = mem_now() + kAheadKeepSec - kBlockKeepSec;
        try { g_mem_kept.push_back(b); g_mem_stat.ahead++; }
        catch (const std::exception&) { vkFreeMemory(b.dev, b.mem, nullptr); ok = false; }
    }
    if (!ok) g_job.not_before = mem_now() + 60;
    g_job.busy = false;
    g_job_cv.notify_all();
}
static bool mem_start(const MemBlock& b) {   // (g_mem_mu is held, the thread is not busy)
    g_job.busy = true; g_job.type = b.type; g_job.size = b.mem == VK_NULL_HANDLE ? b.size : 0;
    try { std::thread(mem_job, b).detach(); }
    catch (const std::exception&) { g_job.busy = false; g_job.not_before = mem_now() + 60; }
    return g_job.busy;
}
void Context::memory_ahead() {
    const VkPhysicalDeviceMemoryProperties* mp;
    vmaGetMemoryProperties(vma_, &mp);
    VmaTotalStatistics s;
    vmaCalculateStatistics(vma_, &s);
    VmaBudget heaps[VK_MAX_MEMORY_HEAPS] = {};
    vmaGetHeapBudgets(vma_, heaps);
    const double now = mem_now();
    std::lock_guard<std::mutex> lk(g_mem_mu);
    for (uint32_t t = 0; t < mp->memoryTypeCount; t++) {
        const uint32_t h = mp->memoryTypes[t].heapIndex;
        if (mp->memoryHeaps[h].size <= VMA_SMALL_HEAP_MAX_SIZE) continue;   // (other block sizes)
        const VkDeviceSize used = s.memoryType[t].statistics.allocationBytes, room = s.memoryType[t].unusedRangeSizeMax;
        const bool grows = room >= block_ / 2 || used > most_[t];   // (what only comes and goes takes no block)
        if (grows) most_[t] = used;
        if (!grows || room >= block_ / 4) continue;
        VkDeviceSize largest = 0;
        for (const MemBlock& b : g_mem_used) if (b.dev == dev_ && b.type == t) largest = std::max(largest, b.size);
        if (largest < block_ / 2) continue;   // (a type begins with blocks of an eighth, a quarter and half the size)
        MemBlock* next = nullptr;
        for (MemBlock& b : g_mem_kept) if (b.dev == dev_ && b.type == t && b.size == block_) next = &b;
        if (next) next->since = now + kAheadKeepSec - kBlockKeepSec;
        else if (!g_job.busy && now >= g_job.not_before && heaps[h].usage + 2 * block_ <= heaps[h].budget) mem_start({dev_, VK_NULL_HANDLE, block_, t, nullptr, 0});
    }
}
void Context::memory_tick() {
    if (ahead_ && ++ticks_ % 32 == 0) memory_ahead();
    std::lock_guard<std::mutex> lk(g_mem_mu);
    if (g_mem_kept.empty() || g_job.busy) return;
    const double now = mem_now();
    for (size_t i = 0; i < g_mem_kept.size(); i++) {   // blocks nobody wanted go back, one a frame
        const MemBlock b = g_mem_kept[i];
        if (b.dev != dev_ || b.since > now - kBlockKeepSec) continue;
        if (!ahead_ || !mem_start(b)) { vkFreeMemory(dev_, b.mem, nullptr); mem_count(now, 1); }
        g_mem_kept.erase(g_mem_kept.begin() + (std::ptrdiff_t)i);
        return;
    }
}

bool Context::init(const ContextOptions& opt, std::string* err) {
    auto fail = [&](const char* m, VkResult r = VK_SUCCESS) { if (err) { *err = m; if (r) *err += " (VkResult " + std::to_string(r) + ")"; } return false; };
    window_ = opt.window;
    {
        std::string lerr;
        if (!load_global(&lerr)) return fail(lerr.c_str());
    }
#ifdef __ANDROID__
    // A custom driver (psp_gpu_driver.h) that kills the process during start-up leaves its crash marker behind and is skipped next time;
    // however init ends (device up, or a clean error that falls back to OpenGL), the driver did not crash.
    struct StartedGuard { ~StartedGuard() { psp_gpu::note_started(); } } started_guard;
#endif

    const bool want_rq = opt.want_ray_query;   // Android too: some phone drivers (Adreno 740 and newer) have ray query; a custom driver can add it
    std::vector<const char*> iext;
    if (window_) {
        unsigned n = 0;
        if (!SDL_Vulkan_GetInstanceExtensions(window_, &n, nullptr)) { const std::string e = std::string("SDL_Vulkan_GetInstanceExtensions failed: ") + SDL_GetError(); return fail(e.c_str()); }
        iext.resize(n);
        SDL_Vulkan_GetInstanceExtensions(window_, &n, iext.data());
    }
    {   // HDR swapchain colour spaces (scRGB / HDR10) are only listed when this instance extension is on
        uint32_t ne = 0; vkEnumerateInstanceExtensionProperties(nullptr, &ne, nullptr);
        std::vector<VkExtensionProperties> ep(ne); vkEnumerateInstanceExtensionProperties(nullptr, &ne, ep.data());
        if (window_ && has_ext(ep, "VK_EXT_swapchain_colorspace")) { iext.push_back("VK_EXT_swapchain_colorspace"); colorspace_ext_ = true; }
    }
    std::vector<const char*> layers;
    uint32_t nl = 0; vkEnumerateInstanceLayerProperties(&nl, nullptr);
    std::vector<VkLayerProperties> lp(nl); vkEnumerateInstanceLayerProperties(&nl, lp.data());
    bool dbg = false;
    if (opt.validation) {
        for (auto& l : lp) if (!std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation")) layers.push_back("VK_LAYER_KHRONOS_validation");
        uint32_t ne = 0; vkEnumerateInstanceExtensionProperties(nullptr, &ne, nullptr);
        std::vector<VkExtensionProperties> ep(ne); vkEnumerateInstanceExtensionProperties(nullptr, &ne, ep.data());
        if (has_ext(ep, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) { iext.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME); dbg = true; }
        if (layers.empty()) std::fprintf(stderr, "[VK] validation requested but VK_LAYER_KHRONOS_validation is not installed\n");
    }

    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.pApplicationName = "Dissidia Trededecim"; ai.apiVersion = want_rq ? VK_API_VERSION_1_2 : VK_API_VERSION_1_1;   // 1.2: buffer device address for the ray-query path
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    ici.enabledLayerCount = (uint32_t)layers.size(); ici.ppEnabledLayerNames = layers.data();
    ici.enabledExtensionCount = (uint32_t)iext.size(); ici.ppEnabledExtensionNames = iext.data();
#ifdef PSPRECOMP_OPENXR
    VkResult r = opt.xr ? psp_xr::create_instance(&ici, &instance_) : vkCreateInstance(&ici, nullptr, &instance_);
#else
    VkResult r = vkCreateInstance(&ici, nullptr, &instance_);
#endif
    if (r != VK_SUCCESS) return fail("vkCreateInstance failed", r);
    load_instance(instance_);
    if (dbg) {
        auto fn = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT mi{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        mi.pfnUserCallback = dbg_cb;
        if (fn) fn(instance_, &mi, nullptr, &messenger_);
    }
    if (window_ && !create_surface(err)) return false;

    // Pick a device: has a graphics queue (+ present support when windowed), then name/index, then discrete > integrated > other.
    uint32_t nd = 0; vkEnumeratePhysicalDevices(instance_, &nd, nullptr);
    std::vector<VkPhysicalDevice> devs(nd); vkEnumeratePhysicalDevices(instance_, &nd, devs.data());
#ifdef PSPRECOMP_OPENXR
    if (opt.xr) devs.assign(1, psp_xr::physical_device(instance_));
    if (!devs.empty() && !devs[0]) devs.clear();
    nd = uint32_t(devs.size());
#endif
    int best = -1, best_score = -1; uint32_t best_q = 0;
    for (uint32_t i = 0; i < nd; i++) {
        VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(devs[i], &p);
        if (p.apiVersion < VK_API_VERSION_1_1) continue;
        uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, nullptr);
        std::vector<VkQueueFamilyProperties> qp(nq); vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, qp.data());
        int q = -1;
        for (uint32_t k = 0; k < nq; k++) {
            if (!(qp[k].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            VkBool32 ok = VK_TRUE;
            if (surface_ && !opt.xr) vkGetPhysicalDeviceSurfaceSupportKHR(devs[i], k, surface_, &ok);
            if (ok) { q = (int)k; break; }
        }
        if (q < 0) continue;
        int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        if (!opt.device_name.empty()) score = std::string(p.deviceName).find(opt.device_name) != std::string::npos ? 100 : -1;
        else if (opt.device_index >= 0) score = (int)i == opt.device_index ? 100 : -1;
        if (score > best_score) { best_score = score; best = (int)i; best_q = (uint32_t)q; }
    }
    if (best < 0) return fail("no suitable Vulkan 1.1 device");
    phys_ = devs[best]; qfam_ = best_q;
    if (opt.xr && surface_) {   // the headset says which device; another one may drive the monitor
        VkBool32 ok = VK_FALSE; vkGetPhysicalDeviceSurfaceSupportKHR(phys_, qfam_, surface_, &ok);
        if (!ok) { std::fprintf(stderr, "[XR] no picture on the monitor: another graphics device drives it\n"); vkDestroySurfaceKHR(instance_, surface_, nullptr); surface_ = VK_NULL_HANDLE; }
    }
    vkGetPhysicalDeviceProperties(phys_, &props_);
    name_ = props_.deviceName;

    uint32_t nde = 0; vkEnumerateDeviceExtensionProperties(phys_, nullptr, &nde, nullptr);
    std::vector<VkExtensionProperties> dep(nde); vkEnumerateDeviceExtensionProperties(phys_, nullptr, &nde, dep.data());
    std::vector<const char*> dext;
    std::fprintf(stderr, "[VK] device extensions: ray_query=%d acceleration_structure=%d\n", has_ext(dep, "VK_KHR_ray_query") ? 1 : 0, has_ext(dep, "VK_KHR_acceleration_structure") ? 1 : 0);
    if (surface_) dext.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    // Ray queries (docs/VULKAN_PORT.md, ray-queried shadows): needs Vulkan 1.2 (buffer device address, SPIR-V 1.4) and the
    // four features below; any missing piece leaves ray_query_ false and the raster path in charge.
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR asf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR rqf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    if (want_rq && props_.apiVersion >= VK_API_VERSION_1_2 && has_ext(dep, "VK_KHR_ray_query")
        && has_ext(dep, "VK_KHR_acceleration_structure") && has_ext(dep, "VK_KHR_deferred_host_operations") && vkGetPhysicalDeviceFeatures2) {
        VkPhysicalDeviceVulkan12Features q12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceAccelerationStructureFeaturesKHR qas{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        VkPhysicalDeviceRayQueryFeaturesKHR qrq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
        q12.pNext = &qas; qas.pNext = &qrq;
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; f2.pNext = &q12;
        vkGetPhysicalDeviceFeatures2(phys_, &f2);
        if (q12.bufferDeviceAddress && qas.accelerationStructure && qrq.rayQuery) {
            f12.bufferDeviceAddress = VK_TRUE; asf.accelerationStructure = VK_TRUE; rqf.rayQuery = VK_TRUE;
            dext.push_back("VK_KHR_acceleration_structure"); dext.push_back("VK_KHR_ray_query"); dext.push_back("VK_KHR_deferred_host_operations");
            ray_query_ = true;
        }
    }
    VkPhysicalDeviceMultiDrawFeaturesEXT mdf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_FEATURES_EXT};
    if (has_ext(dep, VK_EXT_MULTI_DRAW_EXTENSION_NAME) && vkGetPhysicalDeviceFeatures2) {
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; f2.pNext = &mdf;
        vkGetPhysicalDeviceFeatures2(phys_, &f2);
        if (mdf.multiDraw) { dext.push_back(VK_EXT_MULTI_DRAW_EXTENSION_NAME); multi_draw_ = true; }
    }
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR srf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
    if (opt.xr && has_ext(dep, VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME) && has_ext(dep, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME) && vkGetPhysicalDeviceFeatures2 && vkGetPhysicalDeviceProperties2) {
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; f2.pNext = &srf;
        vkGetPhysicalDeviceFeatures2(phys_, &f2);
        VkPhysicalDeviceFragmentShadingRatePropertiesKHR srp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2}; p2.pNext = &srp;
        vkGetPhysicalDeviceProperties2(phys_, &p2);
        if (srf.pipelineFragmentShadingRate && srf.attachmentFragmentShadingRate && srp.fragmentShadingRateNonTrivialCombinerOps) {
            const VkExtent2D lo = srp.minFragmentShadingRateAttachmentTexelSize, hi = srp.maxFragmentShadingRateAttachmentTexelSize;
            rate_texel_ = {std::clamp(8u, lo.width, hi.width), std::clamp(8u, lo.height, hi.height)};   // 8x8 on Adreno and AMD, 16x16 on NVIDIA
        }
        srf.primitiveFragmentShadingRate = VK_FALSE;
        if (rate_texel_.width) { dext.push_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME); dext.push_back(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME); }
    }
    // Frame generation: images and a timeline semaphore shared with the host program (vkgl_share.cpp).
    VkPhysicalDeviceTimelineSemaphoreFeatures tsf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
#ifdef PSPRECOMP_HAVE_FG   // elsewhere the device is created as without the feature
#ifdef _WIN32
    static const char* const fg_exts[] = {"VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32", "VK_KHR_timeline_semaphore"};
#else
    static const char* const fg_exts[] = {"VK_KHR_external_memory_fd", "VK_KHR_external_semaphore_fd", "VK_KHR_timeline_semaphore"};
#endif
    if (std::all_of(std::begin(fg_exts), std::end(fg_exts), [&](const char* n) { return has_ext(dep, n); }) && vkGetPhysicalDeviceFeatures2) {
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; f2.pNext = &tsf;
        vkGetPhysicalDeviceFeatures2(phys_, &f2);
        if (tsf.timelineSemaphore) { dext.insert(dext.end(), std::begin(fg_exts), std::end(fg_exts)); fg_ = true; }
    }
#endif
    // PowerVR (Pixel 10, driver 26.1): the screen's own picture (vkgl_core.cpp create_fb0) is now and then copied to the window with compression
    // data that does not fit it: black and coloured 8x8 blocks where the HUD was drawn last. PSPRECOMP_VK_SCREEN_COMP=1: compressed as before,
    // =0: never compressed, on any GPU that lets us choose.
    VkPhysicalDeviceImageCompressionControlFeaturesEXT icf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_COMPRESSION_CONTROL_FEATURES_EXT};
    const char* upc = std::getenv("PSPRECOMP_VK_SCREEN_COMP");
    if ((upc && *upc ? *upc == '0' : props_.vendorID == 0x1010) && has_ext(dep, VK_EXT_IMAGE_COMPRESSION_CONTROL_EXTENSION_NAME) && vkGetPhysicalDeviceFeatures2) {
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; f2.pNext = &icf;
        vkGetPhysicalDeviceFeatures2(phys_, &f2);
        if (icf.imageCompressionControl) { dext.push_back(VK_EXT_IMAGE_COMPRESSION_CONTROL_EXTENSION_NAME); plain_screen_ = true; }
    }
    const bool meta = surface_ && has_ext(dep, VK_EXT_HDR_METADATA_EXTENSION_NAME);
    if (meta) dext.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = qfam_; qi.queueCount = 1; qi.pQueuePriorities = &prio;
    VkPhysicalDeviceFeatures feat{};
    VkPhysicalDeviceFeatures avail; vkGetPhysicalDeviceFeatures(phys_, &avail);
    feat.samplerAnisotropy = avail.samplerAnisotropy;
    feat.dualSrcBlend = avail.dualSrcBlend;      // GE blend modes that GL expresses with dual-source
    feat.independentBlend = avail.independentBlend;
    feat.shaderClipDistance = avail.shaderClipDistance;   // (some shaders write gl_ClipDistance without a headset too: undefined with the feature off)
    clip_distance_ = opt.xr && feat.shaderClipDistance == VK_TRUE;   // headset: both eyes in one draw (psp_ge_shader.cpp)
    feat.textureCompressionASTC_LDR = avail.textureCompressionASTC_LDR;   // texture packs as ASTC blocks (issue #145; phones have it, desktop GPUs mostly not)
    astc_ldr_ = avail.textureCompressionASTC_LDR == VK_TRUE;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = (uint32_t)dext.size(); di.ppEnabledExtensionNames = dext.data();
    di.pEnabledFeatures = &feat;
    // Feature chain: [compression control] -> [multi draw] -> [shading rate] -> [Vulkan 1.2 BDA] -> [acceleration structure] -> [ray query], or -> [timeline semaphore] without
    // ray query (the 1.2 struct carries that bit, and the two structs must not both be chained)
    const void** tail = &di.pNext;
    if (plain_screen_) { icf.pNext = nullptr; *tail = &icf; tail = (const void**)&icf.pNext; }
    if (multi_draw_) { mdf.pNext = nullptr; *tail = &mdf; tail = (const void**)&mdf.pNext; }
    if (rate_texel_.width) { srf.pNext = nullptr; *tail = &srf; tail = (const void**)&srf.pNext; }
    if (ray_query_) {
        *tail = &f12; f12.pNext = &asf; asf.pNext = &rqf; rqf.pNext = nullptr;
        f12.timelineSemaphore = fg_;
    } else if (fg_) { tsf.pNext = nullptr; *tail = &tsf; }
#ifdef PSPRECOMP_OPENXR
    r = opt.xr ? psp_xr::create_device(phys_, &di, &dev_) : vkCreateDevice(phys_, &di, nullptr, &dev_);
#else
    r = vkCreateDevice(phys_, &di, nullptr, &dev_);
#endif
    if (r != VK_SUCCESS) return fail("vkCreateDevice failed", r);
    load_device(dev_);
    if (meta) set_metadata_ = (PFN_vkSetHdrMetadataEXT)vkGetDeviceProcAddr(dev_, "vkSetHdrMetadataEXT");
    vkGetDeviceQueue(dev_, qfam_, 0, &queue_);

    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pi.queueFamilyIndex = qfam_;
    r = vkCreateCommandPool(dev_, &pi, nullptr, &pool_);
    if (r != VK_SUCCESS) return fail("vkCreateCommandPool failed", r);

    VmaAllocatorCreateInfo vi{};
    vi.physicalDevice = phys_; vi.device = dev_; vi.instance = instance_; vi.vulkanApiVersion = VK_API_VERSION_1_1;
    VmaVulkanFunctions vf{};
    vf.vkGetInstanceProcAddr = vkGetInstanceProcAddr; vf.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    vf.vkAllocateMemory = mem_allocate; vf.vkFreeMemory = mem_free; vf.vkMapMemory = mem_map; vf.vkUnmapMemory = mem_unmap;
    vi.pVulkanFunctions = &vf;
    // What is reserved and empty is up to about a block of each memory type, and the one taken ahead. Images and buffers above half a block get memory of their own.
    const char* bm = std::getenv("PSPRECOMP_VK_BLOCK_MB");
    block_ = (VkDeviceSize)(bm && std::atoi(bm) >= 4 ? std::min(std::atoi(bm), 1024) : 64) << 20;
    vi.preferredLargeHeapBlockSize = block_;
    VmaAllocator a = nullptr;
    if (props_.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) vi.preferredLargeHeapBlockSize = VkDeviceSize(128) << 20;   // vkgl_core.cpp spare_memory keeps one spare
    r = vmaCreateAllocator(&vi, &a);
    if (r != VK_SUCCESS) return fail("vmaCreateAllocator failed", r);
    vma_ = a;
    const char* ah = std::getenv("PSPRECOMP_VK_BLOCK_AHEAD");
    ahead_ = !(ah && ah[0] == '0') && block_ <= VkDeviceSize(64) << 20;
    std::fill(std::begin(most_), std::end(most_), VkDeviceSize(0));
    std::fprintf(stderr, "[VK] device: %s (Vulkan %u.%u.%u)%s%s\n", name_.c_str(), VK_VERSION_MAJOR(props_.apiVersion),
                 VK_VERSION_MINOR(props_.apiVersion), VK_VERSION_PATCH(props_.apiVersion),
                 using_custom_driver() ? " [custom driver]" : "", ray_query_ ? " [ray query]" : "");
    return true;
}

bool Context::create_surface(std::string* err) {
    auto fail = [&](const char* what, VkResult r = VK_SUCCESS) { if (err) *err = std::string(what) + (r ? " (" + std::to_string(r) + ")" : ""); return false; };
    VkResult r = VK_SUCCESS;
#ifdef __ANDROID__
    {   // Backgrounded app: Android has destroyed the native window and SDL holds none.
        // SDL_Vulkan_CreateSurface would hand that null window to the driver, which crashes on it: wait for the next
        // one.
        SDL_SysWMinfo wm0;
        SDL_VERSION(&wm0.version);
        if (!SDL_GetWindowWMInfo(window_, &wm0) || !wm0.info.android.window) return fail("no Android window (app in the background)");
    }
    if (using_custom_driver()) {   // SDL's helper uses the system loader's entry points, which do not know this instance
        SDL_SysWMinfo wm;
        SDL_VERSION(&wm.version);
        if (!SDL_GetWindowWMInfo(window_, &wm) || !wm.info.android.window || !vkCreateAndroidSurfaceKHR) return fail("no Android window for the custom driver's surface");
        VkAndroidSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        sci.window = wm.info.android.window;
        r = vkCreateAndroidSurfaceKHR(instance_, &sci, nullptr, &surface_);
        if (r != VK_SUCCESS) return fail("vkCreateAndroidSurfaceKHR failed", r);
        return true;
    }
#endif
    if (!SDL_Vulkan_CreateSurface(window_, instance_, &surface_)) return fail("SDL_Vulkan_CreateSurface failed");
    return true;
}

bool Context::recreate_surface(std::string* err) {
    // Android destroys the native window when the app is paused and hands SDL a new one on resume: the old VkSurfaceKHR
    // is lost for good (VK_ERROR_SURFACE_LOST_KHR). Drop the swapchain and surface and build them again.
    if (!window_) { if (err) *err = "no window"; return false; }
    wait_idle();
    destroy_swapchain();
    if (surface_) { vkDestroySurfaceKHR(instance_, surface_, nullptr); surface_ = VK_NULL_HANDLE; }
    return create_surface(err);
}

// Vertical sync: FIFO, but MAILBOX while timed presentation is on (the presenter thread paces, and a present that blocks
// under the queue mutex would stall the render thread). Without it: IMMEDIATE, else MAILBOX.
VkPresentModeKHR Context::present_mode(int vsync, uint32_t* offered) const {
    uint32_t np = 0; vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &np, nullptr);
    std::vector<VkPresentModeKHR> pm(np); vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &np, pm.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) {
        for (auto m : pm) { if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) { mode = m; break; } if (m == VK_PRESENT_MODE_MAILBOX_KHR) mode = m; }
    } else if (timed_) {
        for (auto m : pm) if (m == VK_PRESENT_MODE_MAILBOX_KHR) mode = m;
        static bool said = false;
        if (mode != VK_PRESENT_MODE_MAILBOX_KHR && !said) { said = true; std::fprintf(stderr, "[VK] timed presentation: no MAILBOX present mode, using FIFO (a slow present stalls rendering)\n"); }
    }
    if (vsync == 2) for (auto m : pm) if (m == VK_PRESENT_MODE_FIFO_RELAXED_KHR) mode = m;   // VRR: a late frame is shown at once
    if (const char* pe = ENV_HOT("PSPRECOMP_VK_PRESENT")) {   // fifo | mailbox | immediate: pick the present mode by hand (pacing tests)
        const VkPresentModeKHR want = !std::strcmp(pe, "mailbox") ? VK_PRESENT_MODE_MAILBOX_KHR : !std::strcmp(pe, "immediate") ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR;
        for (auto m : pm) if (m == want) mode = m;
    }
    if (offered) *offered = np;
    return mode;
}

bool Context::retime_needed(bool timed, int vsync) {
    timed_ = timed;
    if (!sc_.handle || sc_.timed == timed) return false;
    const bool differs = present_mode(vsync) != sc_.mode;
    if (!differs) sc_.timed = timed;   // else create_swapchain records it: the caller may have to wait (minimised, resizing)
    return differs;
}

bool Context::create_swapchain(int w, int h, int vsync, std::string* err) {
    if (!surface_) { if (err) *err = "no surface"; return false; }
    VkSurfaceCapabilitiesKHR caps; vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps);
    uint32_t nf = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &nf, nullptr);
    std::vector<VkSurfaceFormatKHR> fm(nf); vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &nf, fm.data());
    VkSurfaceFormatKHR sf = fm.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR} : fm[0];
    for (auto& f : fm) if (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) { sf = f; break; }  // UNORM: the GE is not sRGB
    // HDR: scRGB (fp16, linear, 1.0 = 80 nits) is preferred, HDR10 (10-bit PQ) is the other choice.
    int hdr = 0;
    {
        const VkSurfaceFormatKHR* scrgb = nullptr; const VkSurfaceFormatKHR* hdr10 = nullptr;
        for (auto& f : fm) {
            if (f.format == VK_FORMAT_R16G16B16A16_SFLOAT && f.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) scrgb = &f;
            if (f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && f.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) hdr10 = &f;
        }
        hdr_supported_ = scrgb || hdr10;
        std::string android_reason;
#ifdef __ANDROID__
        // Android offers an scRGB surface on any wide-colour screen, but on a panel whose HDR peak is about its SDR maximum (the Retroid
        // Pocket 6 reports 420 nits) the system never raises the brightness for it: an HDR window only gets a dimmer, duller picture.
        // Such a panel still has headroom whenever the user runs it below full brightness. Encoding 3 uses that: the window asks for
        // full brightness and the final pass (psp_post.cpp) draws ordinary white at the brightness the user has set.
        bool panel = false;
        if (hdr_supported_) {
            const int peak = psp_android_display_hdr_peak_nits();
            if (peak < 600) {
                panel = peak > 0 && psp_android_system_brightness() >= 0.f;
                hdr_supported_ = panel;
                android_reason = peak < 0 ? "This display does not report HDR support." : "This app version cannot set the screen's brightness, which HDR needs on this display.";
            }
        }
#endif
        const HdrDisplay disp = hdr_display_now();
        hdr_asked_ = hdr_supported_;
        if (hdr_supported_) {
            static int said = -1;
#ifdef __ANDROID__
            hdr_peak_ = psp_android_display_hdr_peak_nits();
#endif
            if (said != int(disp.on)) std::fprintf(stderr, "[VK] display: %s, peak %d nits, white %d nits (0 = unknown)%s\n", disp.on ? "HDR" : "no HDR mode on", hdr_peak(), hdr_white(), hdr_auto_ ? "; HDR Output not set by the user, so it follows the display" : "");
            said = disp.on;
            if (hdr_auto_) hdr_wanted_ = disp.on;
        } else if (hdr_auto_) hdr_wanted_ = false;
        if (hdr_supported_) hdr_reason_.clear();
        else if (!android_reason.empty()) hdr_reason_ = android_reason;
        else if (!colorspace_ext_) hdr_reason_ = "The Vulkan driver has no VK_EXT_swapchain_colorspace.";
#if defined(__linux__) && !defined(__ANDROID__)
        else if (window_ && std::getenv("WAYLAND_DISPLAY") && !std::getenv("GAMESCOPE_WAYLAND_DISPLAY") && SDL_GetCurrentVideoDriver() &&
                 !std::strcmp(SDL_GetCurrentVideoDriver(), "x11"))
            hdr_reason_ = "The game window runs through XWayland (X11), which has no HDR. Start the game without SDL_VIDEODRIVER=x11 so it opens as a native Wayland window.";
#endif
        else hdr_reason_ = "The display or the window system offers no HDR format. Turn HDR on in the system display settings, and use Wayland, Windows or gamescope (X11 has no HDR).";
#ifdef __ANDROID__
        if (hdr_wanted_ && panel) {
            hdr = 3;   // 10 bits if there is such a format: the ordinary picture uses only part of the range
            for (auto& f : fm) if (f.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) sf = f;
        } else
#endif
        if (hdr_wanted_ && hdr_supported_) {
            // PSPRECOMP_HDR_FORMAT=hdr10|scrgb picks by hand; scRGB first otherwise.
            const char* hf = ENV_HOT("PSPRECOMP_HDR_FORMAT");
            const bool prefer10 = hf && !std::strcmp(hf, "hdr10");
            if (prefer10 && hdr10) { sf = *hdr10; hdr = 2; }
            else if (scrgb) { sf = *scrgb; hdr = 1; }
            else { sf = *hdr10; hdr = 2; }
        }
    }
    if (const char* te = ENV_HOT("PSPRECOMP_VK_TEST_HDR")) {   // 1 scRGB, 2 HDR10, 3 panel headroom: run the HDR path on an SDR swapchain (tests: the 'V' capture dumps the float picture)
        hdr_supported_ = true;
        if (hdr_wanted_ && hdr == 0) hdr = std::clamp(std::atoi(te), 0, 3);
    }
    VkExtent2D ext = caps.currentExtent;
    // Android reports the panel's native (portrait) orientation as currentTransform ROTATE_90/270: ask for the identity
    // transform instead and let the compositor rotate, so the window keeps the landscape size SDL reports.
    VkSurfaceTransformFlagBitsKHR pre = caps.currentTransform;
    if ((pre & (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR)) && (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)) {
        pre = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        ext = {(uint32_t)w, (uint32_t)h};
    }
    if (ext.width == 0xFFFFFFFFu) { ext.width = std::clamp<uint32_t>(w, caps.minImageExtent.width, caps.maxImageExtent.width);
                                    ext.height = std::clamp<uint32_t>(h, caps.minImageExtent.height, caps.maxImageExtent.height); }
    uint32_t np = 0;
    const VkPresentModeKHR mode = present_mode(vsync, &np);
    psp_perfline::present_mode = mode == VK_PRESENT_MODE_FIFO_KHR ? "FIFO" : mode == VK_PRESENT_MODE_FIFO_RELAXED_KHR ? "FIFO_RELAXED" : mode == VK_PRESENT_MODE_MAILBOX_KHR ? "MAILBOX" : mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "IMMEDIATE" : "other";
    std::fprintf(stderr, "[VK] present mode %s (of %u)\n", psp_perfline::present_mode, np);
    uint32_t cnt = std::max(caps.minImageCount + 1, 3u);
    if (caps.maxImageCount && cnt > caps.maxImageCount) cnt = caps.maxImageCount;
    VkSwapchainCreateInfoKHR si{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    si.surface = surface_; si.minImageCount = cnt; si.imageFormat = sf.format; si.imageColorSpace = sf.colorSpace;
    si.imageExtent = ext; si.imageArrayLayers = 1;
    si.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;   // present = blit/copy from the scaled target
    si.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE; si.preTransform = pre;
    si.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    si.presentMode = mode; si.clipped = VK_TRUE; si.oldSwapchain = sc_.handle;
    VkSwapchainKHR nsc = VK_NULL_HANDLE;
    VkResult r = vkCreateSwapchainKHR(dev_, &si, nullptr, &nsc);
    if (r != VK_SUCCESS) { if (err) *err = "vkCreateSwapchainKHR failed (" + std::to_string(r) + ")"; return false; }
    if (sc_.handle) vkDestroySwapchainKHR(dev_, sc_.handle, nullptr);
    meta_for_ = VK_NULL_HANDLE;   // a new swapchain may get the old one's handle
    sc_.timed = timed_; sc_.mode = mode;
    sc_.handle = nsc; sc_.format = sf.format; sc_.extent = ext; sc_.hdr = hdr;
    std::fprintf(stderr, "[VK] swapchain format %d colour space %d (%s)\n", (int)sf.format, (int)sf.colorSpace, hdr == 1 ? "HDR scRGB" : hdr == 2 ? "HDR10 PQ" : hdr == 3 ? "HDR in the panel's headroom" : "SDR");
#ifdef __ANDROID__
    static bool raised = false;
    if ((hdr == 3) != raised) { raised = hdr == 3; psp_android_window_brightness(raised ? 1.f : -1.f); }
#endif
    uint32_t ni = 0; vkGetSwapchainImagesKHR(dev_, nsc, &ni, nullptr);
    sc_.images.resize(ni); vkGetSwapchainImagesKHR(dev_, nsc, &ni, sc_.images.data());
    return true;
}

int Context::hdr_peak() const {
#ifdef __ANDROID__
    return hdr_peak_;
#else
    return hdr_asked_ ? hdr_display_now().peak : 0;
#endif
}
std::string Context::hdr_display_id() const { return hdr_display_now().id; }
int Context::hdr_white() const { return hdr_asked_ ? hdr_display_now().white : 0; }

void Context::set_hdr_metadata(int peak, int paper) {
    if (!set_metadata_ || !sc_.handle || (sc_.hdr != 1 && sc_.hdr != 2)) return;
    if (sc_.format != VK_FORMAT_R16G16B16A16_SFLOAT && sc_.format != VK_FORMAT_A2B10G10R10_UNORM_PACK32) return;   // PSPRECOMP_VK_TEST_HDR: an SDR swapchain
    if (meta_for_ == sc_.handle && meta_peak_ == peak && meta_paper_ == paper) return;
    VkHdrMetadataEXT m{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
    m.displayPrimaryRed = {0.708f, 0.292f}; m.displayPrimaryGreen = {0.170f, 0.797f}; m.displayPrimaryBlue = {0.131f, 0.046f};   // BT.2020
    m.whitePoint = {0.3127f, 0.3290f};
    m.maxLuminance = m.maxContentLightLevel = float(peak);
    m.maxFrameAverageLightLevel = float(paper);
    set_metadata_(dev_, 1, &sc_.handle, &m);
    if (meta_peak_ != peak || meta_paper_ != paper) std::fprintf(stderr, "[VK] HDR metadata: peak %d, average %d nits\n", peak, paper);
    meta_for_ = sc_.handle; meta_peak_ = peak; meta_paper_ = paper;
}

void Context::destroy_swapchain() {
    meta_for_ = VK_NULL_HANDLE;
    if (sc_.handle) vkDestroySwapchainKHR(dev_, sc_.handle, nullptr);
    sc_ = Swapchain{};
}

VkCommandBuffer Context::begin_once() {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool_; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
    VkCommandBuffer cb; vkAllocateCommandBuffers(dev_, &ai, &cb);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &bi);
    return cb;
}

bool Context::end_once(VkCommandBuffer cb) {
    vkEndCommandBuffer(cb);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    VkFence f; VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; vkCreateFence(dev_, &fi, nullptr, &f);
    bool ok;
    { std::lock_guard<std::mutex> lk(queue_mutex_); ok = vkQueueSubmit(queue_, 1, &si, f) == VK_SUCCESS; }
    ok = ok && vkWaitForFences(dev_, 1, &f, VK_TRUE, 10ull * 1000 * 1000 * 1000) == VK_SUCCESS;
    vkDestroyFence(dev_, f, nullptr);
    vkFreeCommandBuffers(dev_, pool_, 1, &cb);
    return ok;
}

void Context::destroy() {
    wait_idle();
    destroy_swapchain();
    if (vma_) {
        vmaDestroyAllocator((VmaAllocator)vma_); vma_ = nullptr;
        ahead_ = false;
        std::unique_lock<std::mutex> lk(g_mem_mu);
        g_job_cv.wait(lk, [] { return !g_job.busy; });
        g_job = {};
        mem_release(dev_);
    }
    if (pool_) { vkDestroyCommandPool(dev_, pool_, nullptr); pool_ = VK_NULL_HANDLE; }
    if (dev_) { vkDestroyDevice(dev_, nullptr); dev_ = VK_NULL_HANDLE; }
    if (surface_) { vkDestroySurfaceKHR(instance_, surface_, nullptr); surface_ = VK_NULL_HANDLE; }
    if (messenger_) {
        auto fn = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT");
        if (fn) fn(instance_, messenger_, nullptr);
        messenger_ = VK_NULL_HANDLE;
    }
    if (instance_) { vkDestroyInstance(instance_, nullptr); instance_ = VK_NULL_HANDLE; }
}

bool vulkan_available(std::string* why) {
    Context c; ContextOptions o;
    return c.init(o, why);
}

}  // namespace pspvk
