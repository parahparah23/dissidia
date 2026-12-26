// The game's file loader (one object) has one completion slot (+20 function, +24 argument) and one state word (+32, 0 = idle). Its callbacks run on
// the audio thread and set "idle" before they start the next step of the same request. On a PSP nothing runs in between; here a slow file read there
// lets the main thread run (50 ms rule of sched_yield_point). It then started the music on the "idle" loader and replaced the completion slot of the
// add-on file being loaded, whose completion later closed fd -1 for ever: the game hung on the way into a fight.
// So a start from outside a callback waits until no callback is running and the loader is idle.
// Online, a rollback can put back the "busy" word of a request that has finished since: nothing would ever clear it, and the music's next read held both
// players for 5 s. So whether a request is running is counted here, out of the rollback's reach (PSPRECOMP_LOADER_STALE_OLD=1: the word alone).
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <thread>
#include <utility>
#include "hle/psp_hle.h"
#include "psp_env_hot.h"
#include "psp_scheduler.h"
#include "recomp.h"

namespace {
constexpr uint32_t kStarts[] = {0x08864134u, 0x088643F4u, 0x0886465Cu, 0x088647F8u, 0x088648FCu, 0x08864A3Cu};   // load a file, file size, open, read, ioctl, seek
constexpr uint32_t kCallbacks[] = {0x088636C4u, 0x088637A8u, 0x08863890u, 0x08863968u};                          // open, read, ioctl, seek done
FuncPtr g_start[std::size(kStarts)], g_callback[std::size(kCallbacks)];
std::atomic<const PspThread*> g_in_callback{nullptr};
std::atomic<bool> g_running{false};   // a request was started and its callback has not come yet

template <int N> void callback_hook(uint8_t* rdram, recomp_context* ctx) {
    struct Mark {   // cleared too when the thread is ended inside the callback (an exception)
        const PspThread* before = g_in_callback.exchange(sched_current_thread());
        ~Mark() { g_in_callback = before; }
    } mark;
    g_running = false;   // (after the mark; the callback's own next step sets it again)
    std::atomic_thread_fence(std::memory_order_seq_cst);   // the mark is seen before "idle" is
    g_callback[N](rdram, ctx);
}

template <int N> void start_hook(uint8_t* rdram, recomp_context* ctx) {
    const PspThread* self = sched_current_thread();
    const uint32_t state = uint32_t(ctx->r[4]) + 32u;
    const auto t0 = std::chrono::steady_clock::now();
    bool waited = false;
    while (true) {
        const bool idle = MEM_W(rdram, state) == 0;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        const PspThread* cb = g_in_callback;
        if ((cb && cb == self) || (!cb && idle)) break;
        static const bool stale_old = ENV_HOT("PSPRECOMP_LOADER_STALE_OLD") != nullptr;
        if (!cb && !g_running && !stale_old) { std::fprintf(stderr, "[LOADER] %08X: marked busy (%d) with no request running, goes on\n", kStarts[N], MEM_W(rdram, state)); break; }
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(5)) { std::fprintf(stderr, "[LOADER] still busy after 5 s (state %d, request %d, callback %d), %08X goes on\n", MEM_W(rdram, state), int(g_running), int(cb != nullptr), kStarts[N]); break; }
        waited = true;
        sched_yield_point();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (waited) std::fprintf(stderr, "[LOADER] %08X waited %d ms for the request before it\n", kStarts[N],
                             int(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()));
    g_running = true;   // before the start: its callback may come on another thread at once
    g_start[N](rdram, ctx);
    if (MEM_W(rdram, state) == 0 && !g_in_callback) g_running = false;   // refused
}

void wrap(uint32_t addr, FuncPtr& orig, FuncPtr hook) {
    if ((orig = psp_dispatch_probe_lookup(addr))) psp_dispatch_register(addr, hook);
}
template <int... N> void wrap_starts(std::integer_sequence<int, N...>) { (wrap(kStarts[N], g_start[N], start_hook<N>), ...); }
template <int... N> void wrap_callbacks(std::integer_sequence<int, N...>) { (wrap(kCallbacks[N], g_callback[N], callback_hook<N>), ...); }
}  // namespace

void dissidia_loader_guard_install() {
    if (ENV_HOT("PSPRECOMP_LOADER_GUARD_OLD")) return;   // test: the hang again
    wrap_starts(std::make_integer_sequence<int, int(std::size(kStarts))>{});
    wrap_callbacks(std::make_integer_sequence<int, int(std::size(kCallbacks))>{});
}
