// SPDX-License-Identifier: GPL-2.0-or-later
// psprecomp-fg-lsfg <Lossless.dll> / psprecomp-fg-mako <model folder>: a frame generation host of our own that speaks the
// messages of psp_fg_protocol.h, so the game's client (psp_fg_host.cpp) treats it like mako-fg-host. The game signals the
// timeline to v after writing a source (A, B, A, ...), we signal v+n after writing its n outputs; the next input is v+n+1.
// Every GPU wait here is on a value the game signals. PSPRECOMP_FG_TIMING=1 prints each batch's GPU time, 128 at a time.
#include "channel.h"
#include "engine.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef PSPRECOMP_HAVE_ADRENOTOOLS
#include <adrenotools/driver.h>
#include <dlfcn.h>
#endif

namespace {

// ---- Vulkan -----------------------------------------------------------------------------------------------------------------
constexpr int kBatches = 3;
constexpr uint64_t kBatchTimeoutNs = 2000000000ull;
intptr_t g_ctrl = -1;   // the game's control channel
constexpr VkImageSubresourceRange kColor{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed (VkResult " + std::to_string(r) + ")");
}

struct Gpu {
    VkInstance instance = VK_NULL_HANDLE;
    std::vector<VkPhysicalDevice> physical;
    int index = -1;
    FgEngineGpu gpu{};
    float timestamp_ns = 0;

    /// The system's Vulkan, or (Android) the custom driver the game runs on: PSPRECOMP_FG_VK_DRIVER, set by the game
    /// (psp_gpu_driver.cpp) as <hook folder>|<driver folder>|<library>|<temporary folder>.
    static void load_vulkan() {
#ifdef PSPRECOMP_HAVE_ADRENOTOOLS
        if (const char* d = std::getenv("PSPRECOMP_FG_VK_DRIVER")) {
            std::vector<std::string> f{""};
            for (const char* c = d; *c; c++) if (*c == '|') f.emplace_back(); else f.back() += *c;
            if (f.size() != 4) throw std::runtime_error("bad PSPRECOMP_FG_VK_DRIVER");
            void* h = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, f[3].c_str(), f[0].c_str(), f[1].c_str(), f[2].c_str(), nullptr, nullptr);
            void* gpa = h ? dlsym(h, "vkGetInstanceProcAddr") : nullptr;
            if (!gpa) throw std::runtime_error("cannot open the game's GPU driver");
            volkInitializeCustom(reinterpret_cast<PFN_vkGetInstanceProcAddr>(gpa));
            return;
        }
#endif
        check(volkInitialize(), "loading Vulkan");
    }

    void open_instance() {
        load_vulkan();
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "psprecomp frame generation"; app.apiVersion = VK_API_VERSION_1_2;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo = &app;
        check(vkCreateInstance(&ci, nullptr, &instance), "vkCreateInstance");
        volkLoadInstance(instance);
        uint32_t n = 0;
        check(vkEnumeratePhysicalDevices(instance, &n, nullptr), "listing the GPUs");
        physical.resize(n);
        check(vkEnumeratePhysicalDevices(instance, &n, physical.data()), "listing the GPUs");
    }

    uint32_t devices(FgDevice (&out)[kFgMaxDevices]) const {
        uint32_t count = 0;
        for (size_t i = 0; i < physical.size() && count < kFgMaxDevices; i++) {
            VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
            VkPhysicalDeviceProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
            vkGetPhysicalDeviceProperties2(physical[i], &p);
            // shortcut: Vulkan 1.2 only (LSFG4-VK also runs on 1.1 with three extensions); add them if a 1.1 device matters.
            if (p.properties.apiVersion < VK_API_VERSION_1_2) continue;
            FgDevice& d = out[count++];
            d = {};
            d.index = (int32_t)i; d.vendor = p.properties.vendorID; d.id = p.properties.deviceID;
            std::snprintf(d.name, sizeof d.name, "%s", p.properties.deviceName);
            std::memcpy(d.driver_uuid, id.driverUUID, 16);
            std::memcpy(d.device_uuid, id.deviceUUID, 16);
        }
        return count;
    }

    void open_device(int i) {
        if (gpu.device) { if (i != index) throw std::runtime_error("the device cannot change"); return; }
        if (i < 0 || (size_t)i >= physical.size()) throw std::runtime_error("no such device");
        const VkPhysicalDevice p = physical[i];
        VkPhysicalDeviceVulkan12Features have12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &have12};
        vkGetPhysicalDeviceFeatures2(p, &have);
        // What either engine needs, as far as the device has it (the engine says what is missing).
        VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        f12.timelineSemaphore = have12.timelineSemaphore;
        f12.vulkanMemoryModel = have12.vulkanMemoryModel;
        f12.shaderFloat16 = have12.shaderFloat16;
        VkPhysicalDeviceFeatures2 f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12};
        f.features.robustBufferAccess = have.features.robustBufferAccess;
        f.features.shaderStorageImageExtendedFormats = have.features.shaderStorageImageExtendedFormats;
        f.features.shaderStorageImageWriteWithoutFormat = have.features.shaderStorageImageWriteWithoutFormat;

        uint32_t n = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(p, &n, nullptr);
        std::vector<VkQueueFamilyProperties> families(n);
        vkGetPhysicalDeviceQueueFamilyProperties(p, &n, families.data());
        uint32_t family = 0;
        while (family < n && !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) family++;
        if (family == n) throw std::runtime_error("no compute queue");
        const float priority = 1;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex = family; q.queueCount = 1; q.pQueuePriorities = &priority;
        VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f};
        ci.queueCreateInfoCount = 1; ci.pQueueCreateInfos = &q;
        ci.enabledExtensionCount = std::size(kDeviceExtensions); ci.ppEnabledExtensionNames = kDeviceExtensions;
        VkDevice dev = VK_NULL_HANDLE;
#ifdef __ANDROID__
        // Before the game's next frame, or each batch waits for all of it: 20 to 30 ms on the RP6 for 3 ms of work.
        const char* prio = std::getenv("PSPRECOMP_FG_PRIORITY");   // 0: as the game
        VkDeviceQueueGlobalPriorityCreateInfoEXT high{VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_EXT};
        high.globalPriority = VK_QUEUE_GLOBAL_PRIORITY_HIGH_EXT;
        std::vector<const char*> with(std::begin(kDeviceExtensions), std::end(kDeviceExtensions));
        with.push_back(VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME);
        q.pNext = &high; ci.enabledExtensionCount = uint32_t(with.size()); ci.ppEnabledExtensionNames = with.data();
        const VkResult hr = prio && prio[0] == '0' ? VK_ERROR_EXTENSION_NOT_PRESENT : vkCreateDevice(p, &ci, nullptr, &dev);
        std::printf("[FG] generator queue priority: %s (%d)\n", hr == VK_SUCCESS ? "high" : "normal", int(hr)); std::fflush(stdout);
        if (hr != VK_SUCCESS) dev = VK_NULL_HANDLE;
        q.pNext = nullptr; ci.enabledExtensionCount = std::size(kDeviceExtensions); ci.ppEnabledExtensionNames = kDeviceExtensions;
        if (!dev)
#endif
        check(vkCreateDevice(p, &ci, nullptr, &dev), "vkCreateDevice");
        volkLoadDevice(dev);
        gpu = {p, dev, VK_NULL_HANDLE, family, f12.shaderFloat16 == VK_TRUE};
        vkGetDeviceQueue(dev, family, 0, &gpu.queue);
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(p, &props);
        timestamp_ns = families[family].timestampValidBits ? props.limits.timestampPeriod : 0;
        index = i;
    }
};

/// One Open: the imported images and timeline, the engine, and the batches in flight.
struct Context {
    struct Image { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; };
    struct Batch { VkCommandBuffer cmd = VK_NULL_HANDLE; VkFence fence = VK_NULL_HANDLE; bool pending = false; int n = 0;
                   VkSemaphore in = VK_NULL_HANDLE, out = VK_NULL_HANDLE; };   // binary, sync-fd mode only
    const Gpu& g;
    std::vector<Image> images;   // source A, source B, outputs
    VkSemaphore timeline = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkQueryPool queries = VK_NULL_HANDLE;
    std::vector<std::pair<int, double>> times;   // {outputs, GPU ms}: printed 128 at a time and at the end, not by every Schedule
    Batch batches[kBatches];
    std::unique_ptr<FgEngineImpl> engine;
    uint64_t next = 1, count = 0;   // the value the game signals for the next input; batches so far
    bool sync = false;              // kFgSyncFd: sync fds instead of the shared timeline

    explicit Context(const Gpu& gpu) : g(gpu) {}

    ~Context() {
        const VkDevice dev = g.gpu.device;
        // A batch whose input was never signalled never ends, and nothing of it can be destroyed: leave (at once when the client
        // is closing altogether, else after a second).
        for (int i = 0; i < kBatches; i++) {
            Batch& b = batches[(count + i) % kBatches];
            for (int ms = 0; !wait(b, 10000000); ms += 10)
                if (ms >= 1000 || channel_hung_up(g_ctrl)) leave(0);
        }
        print_times();
        engine.reset();
        for (Batch& b : batches) {
            if (b.fence) vkDestroyFence(dev, b.fence, nullptr);
            if (b.in) vkDestroySemaphore(dev, b.in, nullptr);
            if (b.out) vkDestroySemaphore(dev, b.out, nullptr);
        }
        if (queries) vkDestroyQueryPool(dev, queries, nullptr);
        if (pool) vkDestroyCommandPool(dev, pool, nullptr);
        if (timeline) vkDestroySemaphore(dev, timeline, nullptr);
        for (Image& i : images) {
            if (i.view) vkDestroyImageView(dev, i.view, nullptr);
            if (i.image) vkDestroyImage(dev, i.image, nullptr);
            if (i.memory) vkFreeMemory(dev, i.memory, nullptr);
        }
    }

    bool wait(Batch& b, uint64_t ns) {
        if (!b.pending) return true;
        if (vkWaitForFences(g.gpu.device, 1, &b.fence, VK_TRUE, ns) != VK_SUCCESS) return false;
        b.pending = false;
        if (queries) {
            const uint32_t first = uint32_t(&b - batches) * 2;
            uint64_t t[2];
            if (vkGetQueryPoolResults(g.gpu.device, queries, first, 2, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
                times.emplace_back(b.n, double(t[1] - t[0]) * g.timestamp_ns * 1e-6);
            // not only at the end: a game keeps its context open, and the host then ends without closing it
            if (times.size() >= 128) print_times();
        }
        return true;
    }

    /// Imports an image the game created (vkgl_share.cpp: the create info has to be the same). Takes `fd`.
    void add_image(uint32_t w, uint32_t h, intptr_t& fd) {
        const VkDevice dev = g.gpu.device;
        images.emplace_back();
        Image& im = images.back();
        VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        ext.handleTypes = kMemoryHandle;
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext};
        ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R8G8B8A8_UNORM; ii.extent = {w, h, 1};
        ii.mipLevels = 1; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        check(vkCreateImage(dev, &ii, nullptr, &im.image), "shared image");
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, im.image, &mr);
        VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g.gpu.physical, &mp);
        uint32_t type = 0;
        while (type < mp.memoryTypeCount && !((mr.memoryTypeBits & (1u << type)) && (mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))) type++;
        if (type == mp.memoryTypeCount || !import_memory(dev, im.image, mr.size, type, fd, &im.memory)) throw std::runtime_error("cannot import a shared image");
        fd = -1;
        check(vkBindImageMemory(dev, im.image, im.memory, 0), "binding a shared image");
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = im.image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ii.format; vi.subresourceRange = kColor;
        check(vkCreateImageView(dev, &vi, nullptr, &im.view), "image view");
    }

    /// fds: context channel (the caller's), source A, source B, timeline, outputs. What is imported is set to -1.
    void open(const FgRequest& q, std::vector<intptr_t>& fds, const char* arg) {
        const VkDevice dev = g.gpu.device;
        if (!q.count || q.count > uint32_t(kFgMaxTimes) || fds.size() != 4 + q.count || (q.encoding != kFgTimeline && q.encoding != kFgSyncFd) || !q.width || !q.height ||
            q.width > 16384 || q.height > 16384)
            throw std::runtime_error("bad open request");
        for (size_t i = 1; i < fds.size(); i++)
            if (i != 3) add_image(q.width, q.height, fds[i]);
        sync = q.encoding == kFgSyncFd;
        if (sync) {   // fds[3] stands for nothing: closed with the rest
            VkSemaphoreCreateInfo in{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkExportSemaphoreCreateInfo exp{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
            exp.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
            VkSemaphoreCreateInfo out{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &exp};
            for (Batch& b : batches) {
                check(vkCreateSemaphore(dev, &in, nullptr, &b.in), "semaphore");
                check(vkCreateSemaphore(dev, &out, nullptr, &b.out), "semaphore");
            }
        } else {
            VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
            type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
            VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
            check(vkCreateSemaphore(dev, &sci, nullptr, &timeline), "timeline semaphore");
            if (!import_semaphore(dev, timeline, fds[3])) throw std::runtime_error("cannot import the timeline semaphore");
            fds[3] = -1;
        }
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pi.queueFamilyIndex = g.gpu.family;
        check(vkCreateCommandPool(dev, &pi, nullptr, &pool), "command pool");
        for (Batch& b : batches) {
            VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            ai.commandPool = pool; ai.commandBufferCount = 1;
            check(vkAllocateCommandBuffers(dev, &ai, &b.cmd), "command buffer");
            VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            check(vkCreateFence(dev, &fi, nullptr, &b.fence), "fence");
        }
        if (std::getenv("PSPRECOMP_FG_TIMING") && g.timestamp_ns > 0) {
            VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = 2 * kBatches;
            check(vkCreateQueryPool(dev, &qi, nullptr, &queries), "query pool");
        }
        std::vector<FgFrame> frames;
        for (const Image& i : images) frames.push_back({i.image, i.view});
        engine = fg_engine_create(arg, g.gpu, q.width, q.height, q.flow, q.half != 0, q.period, frames.data(), std::span(frames).subspan(2));
    }

    void print_times() {
        for (const auto& [n, ms] : times) std::printf("[FG] batch n=%d gpu %.3f ms\n", n, ms);
        std::fflush(stdout);
        times.clear();
    }

    static VkImageMemoryBarrier barrier(VkImage image, VkImageLayout from, uint32_t src, uint32_t dst) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        b.oldLayout = from; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = src; b.dstQueueFamilyIndex = dst;
        b.image = image; b.subresourceRange = kColor;
        return b;
    }
    static void barriers(VkCommandBuffer cmd, const std::vector<VkImageMemoryBarrier>& b) {
        if (!b.empty())
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                                 uint32_t(b.size()), b.data());
    }

    /// fds: what came with the request. Returns the fd for the reply (sync-fd mode), else -1.
    intptr_t schedule(const FgRequest& q, std::vector<intptr_t>& fds) {
        const int n = q.count <= images.size() - 2 ? int(q.count) : -1;
        float last = -1;
        for (int i = 0; i < n; i++) {
            if (!(q.times[i] >= 0 && q.times[i] <= 1 && q.times[i] > last)) throw std::runtime_error("the times must rise from 0 to 1");
            last = q.times[i];
        }
        if (n < 0) throw std::runtime_error("more frames than output images");
        const int slot = int(count % kBatches);
        Batch& b = batches[slot];
        // In slices: an input the game never signals must not keep us from seeing that the game has left.
        for (uint64_t ns = 0; !wait(b, 10000000); ns += 10000000) {
            if (channel_hung_up(g_ctrl)) leave(0);
            if (ns >= kBatchTimeoutNs) throw std::runtime_error("an earlier batch did not finish");
        }
        const int input = int(count % 2);
        const bool first = count == 0;
        const uint32_t ours = g.gpu.family, game = VK_QUEUE_FAMILY_EXTERNAL;

        check(vkResetCommandBuffer(b.cmd, 0), "vkResetCommandBuffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(b.cmd, &begin), "vkBeginCommandBuffer");
        // The game gave the new source away; the outputs are written from scratch.
        std::vector<VkImageMemoryBarrier> take{barrier(images[input].image, VK_IMAGE_LAYOUT_GENERAL, game, ours)};
        for (int i = 0; i < n; i++)
            take.push_back(barrier(images[2 + i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED));
        barriers(b.cmd, take);
        if (queries) {
            vkCmdResetQueryPool(b.cmd, queries, 2 * slot, 2);
            vkCmdWriteTimestamp(b.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 2 * slot);
        }
        engine->record(b.cmd, input, first, q.times, n);
        if (queries) vkCmdWriteTimestamp(b.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 2 * slot + 1);
        // Back to the game: the outputs, and the source before this one, which it writes next.
        std::vector<VkImageMemoryBarrier> give;
        for (int i = 0; i < n; i++) give.push_back(barrier(images[2 + i].image, VK_IMAGE_LAYOUT_GENERAL, ours, game));
        if (!first) give.push_back(barrier(images[1 - input].image, VK_IMAGE_LAYOUT_GENERAL, ours, game));
        barriers(b.cmd, give);
        check(vkEndCommandBuffer(b.cmd), "vkEndCommandBuffer");

        const uint64_t wait_value = next, signal_value = next + n;
        VkTimelineSemaphoreSubmitInfo tl{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        si.waitSemaphoreCount = 1; si.pWaitDstStageMask = &stage;
        si.commandBufferCount = 1; si.pCommandBuffers = &b.cmd;
        if (sync) {
            const intptr_t in = fds.empty() ? -1 : fds[0];
            if (!import_sync_fd(g.gpu.device, b.in, in)) throw std::runtime_error("cannot import the game's sync fd");
            if (!fds.empty()) fds[0] = -1;
            si.pWaitSemaphores = &b.in;
            si.signalSemaphoreCount = 1; si.pSignalSemaphores = &b.out;
        } else {
            si.pNext = &tl;
            tl.waitSemaphoreValueCount = 1; tl.pWaitSemaphoreValues = &wait_value;
            si.pWaitSemaphores = &timeline;
            if (n) {   // one signal of the last value: all n outputs are ready together
                tl.signalSemaphoreValueCount = 1; tl.pSignalSemaphoreValues = &signal_value;
                si.signalSemaphoreCount = 1; si.pSignalSemaphores = &timeline;
            }
        }
        check(vkResetFences(g.gpu.device, 1, &b.fence), "vkResetFences");
        check(vkQueueSubmit(g.gpu.queue, 1, &si, b.fence), "vkQueueSubmit");
        b.pending = true; b.n = n;
        intptr_t done = -1;
        if (sync && !export_sync_fd(g.gpu.device, b.out, &done)) throw std::runtime_error("cannot export a sync fd");
        next += n + 1;
        count++;
        return done;
    }
};

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);   // we leave with leave(): what the layers print must be out already
    std::string arg;
    if (!channel_open(argc, argv, &arg, &g_ctrl)) { std::fprintf(stderr, "usage: %s <%s> (started by the game)\n", argv[0], "Lossless.dll or model folder"); return 2; }
    Gpu gpu;
    std::unique_ptr<Context> context;
    intptr_t ctx = -1;
    static FgReply reply;
    std::vector<intptr_t> fds;
    // Leaving is always leave(): a submitted batch may wait for a value that will never come.
    for (;;) {
        const intptr_t fd = channel_wait(g_ctrl, ctx);
        FgRequest q{};
        bool whole = false;
        if (!channel_receive(fd, q, fds, whole)) {
            if (fd == g_ctrl) leave(0);
            context.reset();
            close_handle(ctx);
            ctx = -1;
            continue;
        }
        reply = {};
        size_t text = 0;
        intptr_t to = fd, done = -1;
        try {
            if (!whole) throw std::runtime_error("bad request");
            if (q.op == kFgHello) {
                reply.first = kFgHelperProtocol; reply.second = sizeof(FgRequest);
            } else if (q.op == kFgDevices) {
                if (!gpu.instance) gpu.open_instance();
                reply.first = gpu.devices(reinterpret_cast<FgDevice(&)[kFgMaxDevices]>(reply.text));
                text = reply.first * sizeof(FgDevice);
            } else if (q.op == kFgOpen && fd == g_ctrl && !fds.empty()) {
                context.reset();
                close_handle(ctx);
                ctx = to = fds[0];
                fds[0] = -1;
                if (!gpu.instance) gpu.open_instance();
                gpu.open_device(q.device);
                context = std::make_unique<Context>(gpu);
                context->open(q, fds, arg.c_str());
            } else if (q.op == kFgSchedule && fd == ctx && context) {
                done = context->schedule(q, fds);
            } else throw std::runtime_error("unknown request");
        } catch (const std::exception& e) {
            if (q.op == kFgOpen) context.reset();
            reply.failed = 1;
            std::snprintf(reply.text, sizeof reply.text, "%s", e.what());
            text = std::strlen(reply.text) + 1;
            std::fprintf(stderr, "[FG] %s\n", e.what());
        }
        channel_send(to, reply, text, done);
        close_handle(done);
        for (intptr_t f : fds) close_handle(f);
        fds.clear();
    }
}
