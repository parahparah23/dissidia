#pragma once
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <unordered_map>
#include <unordered_set>

// Forward declarations
struct recomp_context;
using FuncPtr = void(*)(uint8_t*, recomp_context*);

// HLE function pointer type
using HleFunc = void(*)(uint8_t*, recomp_context*);

// ---- PSP Error Codes ----
// Standard PSP kernel error codes (from PSP SDK / PPSSPP)
constexpr int32_t SCE_OK = 0;

// Errno errors
constexpr int32_t SCE_ERROR_ERRNO_ENOENT        = (int32_t)0x80010002U;
constexpr int32_t SCE_ERROR_ERRNO_EIO            = (int32_t)0x80010005U;
constexpr int32_t SCE_ERROR_ERRNO_ENOMEM         = (int32_t)0x8001000CU;
constexpr int32_t SCE_ERROR_ERRNO_EACCES         = (int32_t)0x8001000DU;
constexpr int32_t SCE_ERROR_ERRNO_EEXIST         = (int32_t)0x80010011U;
constexpr int32_t SCE_ERROR_ERRNO_ENODEV         = (int32_t)0x80010013U;
constexpr int32_t SCE_ERROR_ERRNO_EINVAL         = (int32_t)0x80010016U;
constexpr int32_t SCE_ERROR_ERRNO_EMFILE         = (int32_t)0x80010018U;
constexpr int32_t SCE_ERROR_ERRNO_ENOSPC         = (int32_t)0x8001001CU;

// Kernel errors
constexpr int32_t SCE_KERNEL_ERROR_OK            = 0;
constexpr int32_t SCE_KERNEL_ERROR_ERROR         = (int32_t)0x80020001U;
constexpr int32_t SCE_KERNEL_ERROR_ACCESS_ERROR  = (int32_t)0x8000020DU;
constexpr int32_t SCE_KERNEL_ERROR_NO_MEMORY     = (int32_t)0x800200D8U;
constexpr int32_t SCE_KERNEL_ERROR_ILLEGAL_ATTR  = (int32_t)0x800200CBU;
constexpr int32_t SCE_KERNEL_ERROR_ILLEGAL_ADDR  = (int32_t)0x800200D3U;
constexpr int32_t SCE_KERNEL_ERROR_ILLEGAL_THREAD  = (int32_t)0x800201BDU;
constexpr int32_t SCE_KERNEL_ERROR_NOT_FOUND_THREAD = (int32_t)0x800201BEU;
constexpr int32_t SCE_KERNEL_ERROR_WAIT_TIMEOUT  = (int32_t)0x800201A8U;
constexpr int32_t SCE_KERNEL_ERROR_WAIT_DELETE   = (int32_t)0x800201B5U;
constexpr int32_t SCE_KERNEL_ERROR_ILLEGAL_COUNT = (int32_t)0x800201BDU;
constexpr int32_t SCE_KERNEL_ERROR_SEMA_ZERO     = (int32_t)0x800201AEU;
constexpr int32_t SCE_KERNEL_ERROR_SEMA_OVERFLOW = (int32_t)0x800201AFU;
constexpr int32_t SCE_KERNEL_ERROR_MUTEX_NOT_FOUND = (int32_t)0x800201C3U;
// LwMutex errors (PPSSPP Core/HLE/ErrorCodes.h). The base TryLock variant
// returns the plain-mutex TRYLOCK_FAILED code (PPSSPP parity).
constexpr int32_t SCE_MUTEX_ERROR_TRYLOCK_FAILED    = (int32_t)0x800201C4U;
constexpr int32_t SCE_LWMUTEX_ERROR_NO_SUCH_LWMUTEX = (int32_t)0x800201CAU;
constexpr int32_t SCE_LWMUTEX_ERROR_NOT_LOCKED      = (int32_t)0x800201CCU;
constexpr int32_t SCE_LWMUTEX_ERROR_LOCK_OVERFLOW   = (int32_t)0x800201CDU;
constexpr int32_t SCE_LWMUTEX_ERROR_UNLOCK_UNDERFLOW = (int32_t)0x800201CEU;
constexpr int32_t SCE_LWMUTEX_ERROR_ALREADY_LOCKED  = (int32_t)0x800201CFU;
constexpr int32_t SCE_KERNEL_ERROR_EVF_NOT_FOUND = (int32_t)0x800201BFU;
constexpr int32_t SCE_KERNEL_ERROR_NOT_FOUND_MODULE = (int32_t)0x80020196U;
// MsgPipe errors (PPSSPP Core/HLE/ErrorCodes.h; match pspkerror.h)
constexpr int32_t SCE_KERNEL_ERROR_UNKNOWN_MPPID = (int32_t)0x8002019EU;
constexpr int32_t SCE_KERNEL_ERROR_MPP_FULL      = (int32_t)0x800201B3U;
constexpr int32_t SCE_KERNEL_ERROR_MPP_EMPTY     = (int32_t)0x800201B4U;
constexpr int32_t SCE_KERNEL_ERROR_ILLEGAL_SIZE  = (int32_t)0x800201BCU;
// IO kernel errors (PPSSPP Core/HLE/sceIo.cpp). NOTE: distinct from the
// errno-style SCE_ERROR_ERRNO_EMFILE (0x80010018) above.
constexpr int32_t SCE_KERNEL_ERROR_MFILE         = (int32_t)0x80020320U;
constexpr int32_t SCE_KERNEL_ERROR_BADF          = (int32_t)0x80020323U;

// ---- PSP Memory Constants ----
// PSP_ADDR_MASK (0x07FFFFFFU) is defined in psp_memory.h
constexpr uint32_t PSP_USER_MEM_BASE  = 0x08800000U;
constexpr uint32_t PSP_USER_MEM_END   = 0x0C000000U;  // PSP Slim (64MB): user space up to 0x0C000000
// (The BND asset-arena constants that lived here moved with the BND layer
// to the game module — issue #47 Phase 5.)
constexpr uint32_t PSP_KERNEL_MEM_BASE = 0x08000000U;

// ---- Kernel Memory Allocator ----

/// Allocate memory in the PSP kernel memory region (0x08000000-0x083FFFFF).
/// Simple bump allocator for NativeModule structs and similar kernel objects.
/// Returns PSP virtual address (not masked). Returns 0 on OOM.
uint32_t psp_alloc_kernel_memory(uint32_t size);

// ---- Boot Module Constants ----

/// Boot module UID (assigned during init, returned by sceKernelGetModuleId)
constexpr int BOOT_MODULE_UID = 1;
/// Boot module NativeModule address in kernel memory
constexpr uint32_t BOOT_MODULE_ADDR = 0x08000100U;
/// NativeModule struct size (from PPSSPP sceKernelModule.h)
constexpr uint32_t NATIVE_MODULE_SIZE = 0xC4U;  // 196 bytes
/// Get the boot module's GP value
uint32_t psp_get_boot_module_gp();

// ---- HLE Trace Control ----

/// When true, every HLE function call logs thread name and function name
/// to stderr. Controlled by PSPRECOMP_HLE_TRACE=1 environment variable.
/// Initialized during psp_hle_init().
extern bool g_hle_trace_enabled;

// ---- HLE Dispatch API ----

/// Register an HLE function for a specific NID name.
/// Called during init by each per-module registration function.
void psp_hle_register(const char* nid_name, HleFunc fn);

/// Initialize HLE subsystem: register all module stubs, then override the
/// dispatch table entries for every import stub in the generated table
/// (<output>/syscall_table.cpp, issue #40). Stubs without a registered
/// handler get a loud per-NID unimplemented no-op — never a silent gap.
void psp_hle_init();

/// Stub address of `nid` in the generated import table, or 0 when this game does not import it. Runtime code keys on
/// NIDs — universal PSP API constants — never on per-game stub addresses.
uint32_t psp_hle_stub_addr_for_nid(uint32_t nid);

/// Central HLE syscall dispatcher (for actual syscall instructions in binary).
/// Called from generated code for MipsOp::Syscall instructions.
void psp_hle_syscall(uint8_t* rdram, recomp_context* ctx, uint32_t code);

/// Override a dispatch table entry (provided by generated dispatch.cpp).
extern void psp_dispatch_register(uint32_t vaddr, FuncPtr fn);

/// Resolve a guest address against the dispatch table WITHOUT the
/// LOOKUP_MISS machinery: returns nullptr when absent (no log, no STRICT
/// abort, no miss counters). Boot-time only — not thread-safe (#47 P1).
extern FuncPtr psp_dispatch_probe_lookup(uint32_t vaddr);
/// A game module may pass what psp_dispatch_probe_lookup returns through `filter` (nullptr: none), e.g. to hand the hooks
/// it installs a wrapper as their "original" (games/dissidia/runtime/xdelta_mods.cpp: code an ISO patch changed).
extern void psp_dispatch_set_probe_filter(FuncPtr (*filter)(uint32_t vaddr, FuncPtr fn));

/// Game-module LOOKUP_MISS handler (#47 P5 seam): invoked from the non-STRICT miss stub with (rdram, ctx, missed addr,
/// per-address miss count) BEFORE the stub's deterministic `v0 = 0`. It may log address-keyed diagnostics or apply
/// title-specific workarounds (e.g. Patapon's 0x438 corrupt-vtable sema signal). nullptr = none.
using PspLookupMissHandler =
    void (*)(uint8_t* rdram, recomp_context* ctx, uint32_t addr, int count);
void psp_dispatch_set_miss_handler(PspLookupMissHandler fn);

/// Overlay resolver seam: games that load code overlays at runtime (several function sets sharing one address window)
/// register a resolver that RECOMP_LOOKUP consults before declaring a miss. It returns nullptr when the address is not
/// an overlay function.
using PspOverlayResolver = void (*(*)(uint32_t vaddr))(uint8_t*, recomp_context*);
void psp_dispatch_set_overlay_resolver(PspOverlayResolver fn);

/// Bind a generated import-stub table (syscall_table.cpp shape) into the dispatch table: HLE handlers by name, loud
/// unimplemented stubs otherwise. The game's own table is bound at init; game modules call this for extra recompiled
/// PRX modules they load.
#include "hle/psp_hle_imports.h"
void psp_hle_bind_stub_table(const RecompNidStub* stubs, int count);

// ---- Game-module seams over the user-memory bump heap (#47 Phase 5) ----
// Game modules (games/<id>/runtime/, e.g. Patapon's allocator overrides)
// reach the generic bump heap ONLY through these; the heap statics stay
// private to psp_hle_kernel_memory.cpp and core carries no game knowledge.

/// Observer invoked after every successful sceKernelAllocPartitionMemory
/// with the block's name, address, and (256-byte-aligned) size. One slot;
/// installed by the game module's register_hooks (nullptr = no observer).
using PspPartitionAllocObserver =
    void (*)(const char* name, uint32_t addr, uint32_t size);
void psp_kmem_set_partition_alloc_observer(PspPartitionAllocObserver fn);

/// Bump-allocate exactly `size` bytes (caller pre-rounds; the heap position
/// itself is NOT realigned — byte-identical to the historical layout).
/// Returns the PSP address, or 0 on OOM / size==0.
uint32_t psp_kmem_bump_alloc(uint32_t size);

/// Same, with a name for the [MEM] layout log.
uint32_t psp_kmem_bump_alloc_named(uint32_t size, const char* name);

/// Same, but region 2 first (when configured and the request fits there),
/// else region 1: for blocks a game wants kept out of region 1 so that one
/// big contiguous block can still come from it later.
uint32_t psp_kmem_bump_alloc_named_r2(uint32_t size, const char* name);

/// Bump-allocate from the high region (region 3, guest PSP_HI_RAM_BASE..PSP_HI_RAM_END, above the 64 MB RAM;
/// see psp_memory.h). Page-aligned, never returned by the partition allocator: a game opts in per block.
/// Code that range-checks pointers into such a block must use psp_guest_ok(). Returns 0 when it does not fit.
uint32_t psp_kmem_bump_alloc_hi(uint32_t size, const char* name);

/// Bump-allocate from the extra high region (psp_memory.h). ge = true: a GE window (window A, region 4, guest 0x10000000-0x1FFFFFFF,
/// then window B, region 6, 0x20800000-0x27FFFFFF), for blocks the GE reads (textures, vertices, display lists); false: the CPU
/// part (region 5, 0x20000000-0x207FFFFF).
/// Every CPU access to these blocks must go through psp_off(). Page-aligned; 0 when it does not fit.
uint32_t psp_kmem_bump_alloc_xhi(uint32_t size, const char* name, bool ge, bool keep_a = false);   // keep_a: window B only (A stays whole for psp_kmem_bump_alloc_hi_span)

/// One block over the rest of high RAM and GE window A (contiguous up to guest 0x1FFFFFFF): up to 312 MB, only while window A is untouched.
/// Room for it: psp_kmem_free_region(3) + psp_kmem_free_region(4).
uint32_t psp_kmem_bump_alloc_hi_span(uint32_t size, const char* name);

/// Bytes still unallocated in one region (1, 2, 3 = high region, 4 / 6 = the extra region's GE windows A / B, 5 = its CPU-only part; 0 for an unconfigured region).
uint32_t psp_kmem_free_region(int region);

/// True when allocating `sizes[0..n)` in order (each rounded up to 256 B, the
/// same first-fit as psp_kmem_bump_alloc: region 1, then region 2) would all
/// succeed from the heap's current position. Does not allocate.
bool psp_kmem_plan_fits(const uint32_t* sizes, int n);

/// Bytes still unallocated in the host heap (all regions).
uint32_t psp_kmem_free_total();

/// Highest host-heap address (exclusive): region 2's end, else region 1's.
/// Guest thread stacks must stay above it.
uint32_t psp_kmem_host_top();

/// Print the host-heap regions, every block allocated so far and the free
/// space as "[MEM]" lines on stderr.
void psp_kmem_log_layout(const char* tag);

/// Claim everything left in the bump heap: returns [start, end) and
/// advances the heap position to end, so later partition allocations
/// cannot overlap the claimed range.
void psp_kmem_reserve_remaining(uint32_t* start, uint32_t* end);

// ---- Per-Module Registration Functions ----
// Each HLE module file provides a registration function.
// Called by psp_hle_register_all_modules() during init.
void psp_hle_register_all_modules();

// Kernel modules (04-02, 04-03)
void psp_hle_register_kernel_thread();
void psp_hle_register_kernel_memory();
void psp_hle_register_kernel_sema();
void psp_hle_register_kernel_mutex();
void psp_hle_register_kernel_lwmutex();
void psp_hle_register_kernel_eventflag();

// I/O module (04-04)
void psp_hle_register_io();

// Display, GE, power, ctrl, utility (04-05)
void psp_hle_register_display();
void psp_hle_register_ge();
void psp_hle_register_power();
void psp_hle_register_ctrl();
void psp_hle_register_utility();
// sceLibFont (FreeType-backed)
void psp_hle_register_font();

// SAS voice state machine
void psp_hle_register_sas();

// ATRAC3/ATRAC3+ (sceAtrac3plus) via libavcodec when PSPRECOMP_HAVE_AVCODEC
void psp_hle_register_atrac();
/// A game module's policy for streamed ATRAC tracks that have loop info but whose loop count the game never set (they would play once): called from the
/// decoder with (end sample, loop start sample); true = loop it forever. Must not block. nullptr: none.
void psp_atrac_set_loop_policy(bool (*fn)(int endSample, int loopStart));
/// End sample (length at 44.1 kHz) of the track the last sceAtracSetDataAndGetID created, and how many were created (data-derived: the same on every machine).
int psp_atrac_last_end_sample();
uint32_t psp_atrac_set_count();

// sceMpeg movie playback (PSMF/MPEG-PS, H.264 + ATRAC3+) via libavcodec
void psp_hle_register_mpeg();


/// Rate of the simulated vblank clock (default 60). A game that waits for one vblank per frame then runs at this
/// rate. The vblank count carries on without a jump. 30..480.
void psp_display_set_vblank_hz(int hz);
/// The game module says a fight runs whose logic is paced by the clock: late frames then skip the vblank wait.
void psp_display_set_clock_fight(bool on);
// Online time sync: this copy's vertical syncs come `ms` later from the next wait on, so a game loop paced by them runs that much behind.
void psp_display_slip_ms(double ms);
void psp_display_set_catchup(int periods);   // split screen: a late frame is caught up over the next ones, at most this many vblanks (0 = off)

/// Unlocked frame rate: while on, the vblank wait does not sleep to the next boundary (the game thread runs frames as fast as it
/// can; the swap / vertical sync of the presenter is then the only pacing), but never faster than PSPRECOMP_UNLOCK_MAX fps
/// (default 1000). The game module turns it on only where its own logic does not depend on the vblank clock.
void psp_display_set_unlocked(bool on);
bool psp_display_unlocked();

/// Loading turbo, for a loop of the game that draws frames until a file is in (the game module brackets the loop with it, on the
/// loop's thread): when file callbacks ran in a vblank wait, that frame does not sleep. The game's clock moves on to the vblank
/// instead, so the game sees the frames it would have seen. At most one picture per vblank period is shown meanwhile.
void psp_display_load_hurry(bool on);

/// While on, the vblank wait leaves the file callbacks to the next other thread that comes to a callback wait, one per check
/// (the sound thread: one per block). For a game module during a fight: the file read that a callback starts then holds up no
/// frame. Any thread.
void psp_kernel_callbacks_elsewhere(bool on);
