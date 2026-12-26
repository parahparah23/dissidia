#pragma once
#include <cstdint>
#include <chrono>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <unordered_map>
#include <memory>
#include "hle/psp_callbacks.h"

// ---- Thread UID Tracking ----
struct PspThreadInfo {
    int uid;           // PSP-visible UID (0x100+)
    int thid;          // Scheduler slot index
    uint32_t entry_addr;
    uint32_t stack_base;
    uint32_t stack_size;
    int priority;      // initial priority (creation value)
    uint32_t attr;     // creation attr | 0xFF (PSP firmware OR, PPSSPP :1745)
    char name[32];
};

// ---- Semaphore ----

/// FIFO wait-queue entry for sceKernelWaitSema. Stack-allocated by the waiting thread; the signaller transfers the
/// count directly to the waiter (granted=true) so polling threads cannot steal it.
struct SemaWaiter {
    int need;            // signal count this waiter requires
    bool granted;        // set true by SignalSema after count transfer
};

struct PspSemaphore {
    int uid;
    char name[32];
    int current_count;
    int max_count;
    int init_count;
    int wait_count = 0;
    bool deleted = false;
    std::deque<SemaWaiter*> waiters;  // FIFO; guarded by mtx
    std::chrono::steady_clock::time_point last_stuck_warn{};
    std::mutex mtx;
    std::condition_variable cv;
};

// ---- Mutex ----
struct PspMutex {
    int uid;
    char name[32];
    int lock_count;    // for recursive mutexes
    int owner_thid;    // -1 if unlocked
    std::mutex mtx;
    std::condition_variable cv;
};

// ---- Event Flag ----
struct PspEventFlag {
    int uid;
    char name[32];
    uint32_t attr = 0;          // creation attr (guest-visible via Refer)
    uint32_t init_pattern = 0;  // creation pattern (guest-visible via Refer)
    uint32_t pattern;           // current bit pattern
    int num_wait_threads = 0;   // live WaitEventFlag waiters; guarded by mtx
    std::mutex mtx;
    std::condition_variable cv;
};

/// Microseconds on the game's clock (what sceKernelGetSystemTimeWide returns).
uint64_t psp_system_time_us();

/// Mark a callback as pending so sceKernelCheckCallback will dispatch it.
void psp_kernel_notify_callback(int cbId, int notifyArg);

/// A callback wait of the calling thread begins (*CB HLE variants): runs the pending callbacks this thread created, and one of
/// another thread that is not served for 500 ms. v0 = 1 if any ran.
void psp_kernel_check_callbacks(uint8_t* rdram, recomp_context* ctx);

/// The calling thread's own pending callbacks, for about `budget_us` (at least one); returns how many ran. The vblank wait of a
/// game's frame loop is the PSP's usual place for them. Does nothing while the callbacks run the old way (psp_hle_kernel_thread.cpp),
/// and only a late one while they are left to other threads (psp_kernel_callbacks_elsewhere, psp_hle.h).
int psp_kernel_run_callbacks(uint8_t* rdram, recomp_context* ctx, int64_t budget_us);

/// Runs this callback now if it is pending, on the calling thread.
void psp_kernel_run_callback(uint8_t* rdram, recomp_context* ctx, int cbId);

/// Game-module observer invoked right before a pending callback is
/// dispatched (#47 P5 seam): (rdram, callback func addr, notify_arg).
/// Installed by the game module's register_hooks; nullptr = no observer.
using PspCallbackDispatchObserver =
    void (*)(uint8_t* rdram, uint32_t func_addr, int notify_arg);
void psp_kernel_set_callback_dispatch_observer(PspCallbackDispatchObserver fn);

// Event flag wait modes
constexpr uint32_t PSP_EVENT_WAITOR   = 0x00;
constexpr uint32_t PSP_EVENT_WAITAND  = 0x01;
constexpr uint32_t PSP_EVENT_WAITCLEAR = 0x20;
constexpr uint32_t PSP_EVENT_WAITCLEARALL = 0x10;

// ---- UID Generator ----
int psp_next_uid();

/// PSP-visible UID of the calling thread (what sceKernelGetThreadId
/// returns): the registered thread UID, or 0x100 for the boot thread.
/// LwMutex workareas store this value as the guest-readable owner id.
int psp_current_thread_uid();

/// Compiled SDK version recorded by the sceKernelSetCompiledSdkVersion*
/// family (0 if the game never set one — PPSSPP sceKernelMemory.cpp
/// sdkVersion_). Gates sceKernelReferThreadStatus's 104/108 size protocol.
uint32_t psp_kernel_compiled_sdk_version();

// ---- Stack Allocator ----
// Allocates guest stack from top of PSP user memory downward.
uint32_t psp_alloc_stack(uint8_t* rdram, uint32_t size);

// ---- Workaround API ----
// Signal a semaphore by UID without going through HLE argument parsing.
void psp_hle_signal_sema_by_uid(int uid, int count);

// ---- Registration Functions ----
void psp_hle_register_kernel_thread();
void psp_hle_register_kernel_memory();
void psp_hle_register_kernel_sema();
void psp_hle_register_kernel_mutex();
void psp_hle_register_kernel_lwmutex();
void psp_hle_register_kernel_eventflag();
