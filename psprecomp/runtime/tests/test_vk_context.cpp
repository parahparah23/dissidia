// Vulkan foundation test: the table of texture names, headless device + allocator, clear an image, read it back; with --window also opens an SDL
// Vulkan window and presents a few cleared frames; --wait also waits for the end of the time a block of memory is kept. Skips (exit 0, "SKIP") when no
// Vulkan device exists.
#include "../src/vk/psp_vk_context.h"
#include "../src/vk/vkgl.h"
#include "../src/vk/vkgl_internal.h"
#include <SDL.h>
#include <SDL_vulkan.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <thread>
#include <vector>
#include "../third_party/vk_mem_alloc.h"

using namespace pspvk;

static bool clear_readback(Context& c, uint8_t want[4]) {
    VmaAllocator va = (VmaAllocator)c.allocator();
    const uint32_t W = 64, H = 32;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R8G8B8A8_UNORM; ii.extent = {W, H, 1}; ii.mipLevels = 1; ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT; ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    VkImage img; VmaAllocation ia;
    if (vmaCreateImage(va, &ii, &ai, &img, &ia, nullptr) != VK_SUCCESS) return false;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = W * H * 4; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo bai{}; bai.usage = VMA_MEMORY_USAGE_GPU_TO_CPU; bai.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buf; VmaAllocation ba; VmaAllocationInfo binfo;
    if (vmaCreateBuffer(va, &bi, &bai, &buf, &ba, &binfo) != VK_SUCCESS) return false;

    VkCommandBuffer cb = c.begin_once();
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.image = img; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkClearColorValue cv = {{want[0] / 255.f, want[1] / 255.f, want[2] / 255.f, want[3] / 255.f}};
    vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &b.subresourceRange);
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy rg{}; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {W, H, 1};
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &rg);
    bool ok = c.end_once(cb);
    if (ok) {
        vmaInvalidateAllocation(va, ba, 0, VK_WHOLE_SIZE);
        const uint8_t* p = (const uint8_t*)binfo.pMappedData;
        for (uint32_t i = 0; i < W * H && ok; i++)
            for (int k = 0; k < 4; k++) if (std::abs((int)p[i * 4 + k] - (int)want[k]) > 1) { std::printf("pixel %u ch %d: got %d want %d\n", i, k, p[i * 4 + k], want[k]); ok = false; break; }
    }
    vmaDestroyBuffer(va, buf, ba); vmaDestroyImage(va, img, ia);
    return ok;
}

// The table of texture names against a plain map: a name is used once, and of names that are gone nothing stays.
static bool texture_names() {
    vkgl::TexTable t; std::map<GLuint, vkgl::Tex*> m; std::mt19937 rng(7);
    if (t.get(0) || t.get(1) || t.get(5000)) return false;
    size_t most = 0;
    for (int s = 1; s <= 400000; s++) {
        const size_t keep = s / 50000 % 2 ? 3000 : 100;
        if (m.empty() || rng() % 8 < (m.size() < keep ? 6u : 2u)) {
            const GLuint id = t.add();
            if (id + 1 != t.next || m.count(id) || !t.get(id)) return false;
            m[id] = t.get(id);
        } else {   // the oldest, or any
            auto it = rng() % 3 ? m.lower_bound(1 + rng() % t.next) : m.begin();
            if (it == m.end()) --it;
            const GLuint id = it->first;
            t.remove(id); m.erase(it);
            if (t.get(id)) return false;
        }
        if (s % 1000) continue;
        for (const auto& kv : m) if (t.get(kv.first) != kv.second) return false;
        if (t.get(0) || t.get(t.next) || t.get(t.next + 1024)) return false;
        size_t n = 0, pieces = 0, needed = 0;
        t.each([&](vkgl::Tex&) { n++; });
        for (const auto& p : t.pieces) pieces += p != nullptr;
        std::vector<char> used(t.next / 1024 + 1);
        used[t.next / 1024] = 1;
        for (const auto& kv : m) used[kv.first / 1024] = 1;
        for (const char u : used) needed += (size_t)u;
        if (n != m.size() || pieces > needed) return false;
        most = std::max(most, pieces);
    }
    std::printf("%u texture names, at most %zu pieces of the table at a time\n", t.next - 1, most);
    return true;
}

static int block_mb() { const char* e = std::getenv("PSPRECOMP_VK_BLOCK_MB"); return e && std::atoi(e) >= 4 ? std::min(std::atoi(e), 1024) : 64; }
static bool block_thread() { const char* e = std::getenv("PSPRECOMP_VK_BLOCK_AHEAD"); return block_mb() <= 64 && !(e && e[0] == '0'); }   // a thread takes blocks ahead and gives them back

// Blocks of memory that the allocator gives back are handed out again: buffers that come and go cost driver calls once, and each has its own bytes.
static bool blocks_reused(Context& c, bool wait) {
    VmaAllocator va = (VmaAllocator)c.allocator();
    struct Buf { VkBuffer b; VmaAllocation a; uint32_t* p; };
    const size_t bytes = 1u << 20, words = bytes / 4;   // (at most half of the smallest block PSPRECOMP_VK_BLOCK_MB allows)
    c.take_driver_memory();
    unsigned first = 0, later = 0;
    for (uint32_t round = 0; round < 6; round++) {
        std::vector<Buf> v;
        for (uint32_t i = 0; i < 160; i++) {
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = bytes; bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
            VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_CPU_TO_GPU; ai.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
            Buf b{}; VmaAllocationInfo info;
            if (vmaCreateBuffer(va, &bi, &ai, &b.b, &b.a, &info) != VK_SUCCESS || !info.pMappedData) { std::printf("buffer %u of round %u failed\n", i, round); return false; }
            b.p = (uint32_t*)info.pMappedData;
            for (size_t k = 0; k < words; k += 64) b.p[k] = round * 1000003u + i * 65537u + (uint32_t)k;
            v.push_back(b);
        }
        for (uint32_t i = 0; i < v.size(); i++)
            for (size_t k = 0; k < words; k += 64) if (v[i].p[k] != round * 1000003u + i * 65537u + (uint32_t)k) { std::printf("buffer %u of round %u lost its bytes\n", i, round); return false; }
        for (Buf& b : v) vmaDestroyBuffer(va, b.b, b.a);
        (round ? later : first) += c.take_driver_memory().calls;
    }
    const uint64_t kept = c.kept_bytes();
    std::printf("160 buffers of 1 MB, six times: %u driver calls the first time, %u after it, %.0f MB kept\n", first, later, (double)kept / 1048576.0);
    if (!first || later || !kept) return false;
    c.memory_tick();
    if (c.kept_bytes() != kept) { std::printf("a block went back too early\n"); return false; }
    if (wait) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5100));
        int ticks = 0;
        c.take_driver_memory();
        for (; c.kept_bytes() && ticks < 1000; ticks++) { c.memory_tick(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        const unsigned calls = c.take_driver_memory().calls;
        std::printf("after five seconds the driver has them back in %d frames, %u of them held up by it\n", ticks, calls);
        if (c.kept_bytes() || (block_thread() ? calls != 0 : calls == 0)) return false;
    }
    return true;
}

// While the blocks fill up, a thread takes the next one: only the first, smaller ones are waited for. PSPRECOMP_VK_BLOCK_AHEAD=0 and blocks above 64 MB: none.
static bool taken_ahead(Context& c) {
    const int block = block_mb(), mb = block * (block <= 64 ? 5 : 2);
    bool on = block_thread(), small_heap = false;
    VmaAllocator va = (VmaAllocator)c.allocator();
    struct Buf { VkBuffer b; VmaAllocation a; uint32_t* p; };
    std::vector<Buf> v;
    c.take_driver_memory();
    unsigned first = 0, later = 0, ahead = 0;
    for (int i = 0; i < mb; i++) {   // 1 MB at a time, as a fight's textures do
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = 1u << 20; bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_GPU_ONLY; ai.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
        Buf b{}; VmaAllocationInfo info;
        if (vmaCreateBuffer(va, &bi, &ai, &b.b, &b.a, &info) != VK_SUCCESS) { std::printf("buffer %d failed\n", i); return false; }
        const VkPhysicalDeviceMemoryProperties* mp; vmaGetMemoryProperties(va, &mp);
        if (mp->memoryHeaps[mp->memoryTypes[info.memoryType].heapIndex].size <= 1ull << 30) { on = false; small_heap = true; }   // (its blocks have other sizes, none is taken ahead)
        b.p = (uint32_t*)info.pMappedData;   // (null on a graphics card)
        if (b.p) b.p[0] = b.p[(1u << 18) - 1] = 77777u * (uint32_t)i;
        v.push_back(b);
        for (int f = 0; f < 32; f++) c.memory_tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const Context::DriverMemory d = c.take_driver_memory();
        (i < block ? first : later) += d.calls; ahead += d.ahead;
    }
    const auto t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < 32 * 200; f++) c.memory_tick();
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 200;
    std::printf("%d MB in buffers of 1 MB: %u driver calls in the first %d MB, %u after it, %u blocks taken ahead; 32 frames cost %.1f us with %zu buffers\n", mb, first, block, later, ahead, us, v.size());
    bool ok = on ? !later && ahead >= 3 : !ahead && (later || small_heap);
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i].p && (v[i].p[0] != 77777u * (uint32_t)i || v[i].p[(1u << 18) - 1] != v[i].p[0])) { std::printf("buffer %zu lost its bytes\n", i); ok = false; }
        vmaDestroyBuffer(va, v[i].b, v[i].a);
    }
    return ok;
}

int main(int argc, char** argv) {
    bool window = false, wait = false;
    for (int i = 1; i < argc; i++) { if (!std::strcmp(argv[i], "--window")) window = true; if (!std::strcmp(argv[i], "--wait")) wait = true; }
    if (!texture_names()) { std::printf("FAIL: the table of texture names\n"); return 1; }
    std::printf("PASS: the table of texture names\n");
    ContextOptions o; o.validation = std::getenv("PSPRECOMP_VK_VALIDATION") != nullptr;
    if (const char* d = std::getenv("PSPRECOMP_VK_DEVICE")) { if (*d >= '0' && *d <= '9') o.device_index = std::atoi(d); else o.device_name = d; }
    SDL_Window* win = nullptr;
    if (window) {
        if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::printf("SKIP: SDL_Init: %s\n", SDL_GetError()); return 0; }
        win = SDL_CreateWindow("vk test", 0, 0, 480, 272, SDL_WINDOW_VULKAN | SDL_WINDOW_SHOWN);
        if (!win) { std::printf("SKIP: no Vulkan window: %s\n", SDL_GetError()); return 0; }
        o.window = win;
    }
    Context c; std::string err;
    if (!c.init(o, &err)) { std::printf("SKIP: %s\n", err.c_str()); return 0; }
    uint8_t colors[3][4] = {{255, 0, 0, 255}, {16, 128, 240, 77}, {0, 0, 0, 0}};
    for (auto& col : colors) if (!clear_readback(c, col)) { std::printf("FAIL: clear/readback mismatch on %s\n", c.device_name().c_str()); return 1; }
    std::printf("PASS: headless clear+readback on %s\n", c.device_name().c_str());
    if (!blocks_reused(c, wait)) { std::printf("FAIL: blocks of memory are not reused as they should be\n"); return 1; }
    std::printf("PASS: blocks of memory are kept and reused\n");
    {   // on a device of its own, where no block waits yet
        ContextOptions o2 = o; o2.window = nullptr;
        Context c2;
        if (!c2.init(o2, &err)) { std::printf("FAIL: a second device: %s\n", err.c_str()); return 1; }
        if (!taken_ahead(c2)) { std::printf("FAIL: blocks of memory are not taken ahead as they should be\n"); return 1; }
    }
    std::printf("PASS: the next block of memory is taken ahead\n");
    if (window) {
        if (!c.create_swapchain(480, 272, true, &err)) { std::printf("FAIL: swapchain: %s\n", err.c_str()); return 1; }
        VkDevice dev = c.device();
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore acq, rel; vkCreateSemaphore(dev, &sci, nullptr, &acq); vkCreateSemaphore(dev, &sci, nullptr, &rel);
        for (int f = 0; f < 5; f++) {
            uint32_t idx;
            if (vkAcquireNextImageKHR(dev, c.swapchain().handle, UINT64_MAX, acq, VK_NULL_HANDLE, &idx) != VK_SUCCESS) { std::printf("FAIL: acquire\n"); return 1; }
            VkCommandBuffer cb = c.begin_once();
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.image = c.swapchain().images[idx]; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            VkClearColorValue cv = {{0.f, f / 5.f, 0.5f, 1.f}};
            vkCmdClearColorImage(cb, b.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &b.subresourceRange);
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            vkEndCommandBuffer(cb);
            VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.waitSemaphoreCount = 1; si.pWaitSemaphores = &acq; si.pWaitDstStageMask = &ws;
            si.commandBufferCount = 1; si.pCommandBuffers = &cb; si.signalSemaphoreCount = 1; si.pSignalSemaphores = &rel;
            vkQueueSubmit(c.queue(), 1, &si, VK_NULL_HANDLE);
            VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &rel;
            VkSwapchainKHR sc = c.swapchain().handle; pi.swapchainCount = 1; pi.pSwapchains = &sc; pi.pImageIndices = &idx;
            VkResult pr = vkQueuePresentKHR(c.queue(), &pi);
            if (pr != VK_SUCCESS && pr != VK_SUBOPTIMAL_KHR) { std::printf("FAIL: present %d\n", pr); return 1; }
            vkQueueWaitIdle(c.queue());
            vkFreeCommandBuffers(dev, c.command_pool(), 1, &cb);
        }
        vkDestroySemaphore(dev, acq, nullptr); vkDestroySemaphore(dev, rel, nullptr);
        std::printf("PASS: swapchain present x5 (%ux%u)\n", c.swapchain().extent.width, c.swapchain().extent.height);
    }
    c.destroy();
    if (win) SDL_DestroyWindow(win);
    return 0;
}
