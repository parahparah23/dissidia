#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>

/// PSP address space constants (matching emitter's recomp.h mask 0x07FFFFFFU).
/// The runtime allocates 128MB via mmap(MAP_ANON) for sparse page allocation.

/// Address mask applied by emitter's MEM_* accessors
static constexpr uint32_t PSP_ADDR_MASK       = 0x07FFFFFFu;

/// Total mmap allocation size (512MB): the 128 MB masked range, then the extra high region (guest 0x10000000+, below).
/// Must match the emitter's PSP_MAP_SIZE (crates/psp-emitter/src/cpp_generator.rs) and stay a power of two (psp_off folds with it).
static constexpr size_t   PSP_MEM_SIZE        = 0x20000000u;

/// PSP main RAM: 64MB at physical 0x08000000 (masked to 0x00000000)
/// PSP Slim (2000/3000) 64MB RAM
static constexpr uint32_t PSP_RAM_BASE        = 0x08000000u;
static constexpr uint32_t PSP_RAM_SIZE        = 0x04000000u;  // 64MB

/// PSP VRAM (EDRAM): 2MB at physical 0x04000000
static constexpr uint32_t PSP_VRAM_BASE       = 0x04000000u;
static constexpr uint32_t PSP_VRAM_SIZE       = 0x00200000u;  // 2MB

/// PSP Scratchpad: 16KB at physical 0x00010000
static constexpr uint32_t PSP_SCRATCHPAD_BASE = 0x00010000u;
static constexpr uint32_t PSP_SCRATCHPAD_SIZE = 0x00004000u;  // 16KB

/// High RAM (host-only extension): guest 0x0C800000-0x0FFFFFFF = offsets 0x04800000-0x07FFFFFF of the mapping,
/// above VRAM (offset 0x04000000) and its mirrors (to 0x04800000). Not PSP hardware: only blocks a game asks
/// for with psp_kmem_bump_alloc_hi() live here.
static constexpr uint32_t PSP_HI_RAM_BASE     = 0x0C800000u;
static constexpr uint32_t PSP_HI_RAM_END      = 0x10000000u;  // exclusive: 56MB

/// Extra high region (host-only): guest 0x10000000-0x27FFFFFF (address bits 28-29) = offsets 0x08000000-0x1FFFFFFF of the
/// mapping. Every access to it goes through psp_off(); the plain `addr & 0x07FFFFFF` stays right for every address below 0x10000000.
static constexpr uint32_t PSP_XHI_BASE        = 0x10000000u;
static constexpr uint32_t PSP_XHI_END         = 0x28000000u;  // exclusive: 384MB
/// The mapping offset of guest address a. Below 0x10000000: PSP_ADDR_MASK (the PSP's mirrors: 0x48000000 uncached, 0x88000000
/// kernel, 0x44000000 VRAM have bits 28-29 clear and fold as before). With bit 28 or 29 set: the extra region, bits 30-31 (uncached,
/// kernel) ignored. Always below PSP_MEM_SIZE, so a garbage pointer still lands inside the mapping. Same as the emitter's PSP_OFF.
inline uint32_t psp_off(uint32_t a) {
    return (a & 0x30000000u) ? ((a & 0x3FFFFFFFu) - 0x08000000u) & static_cast<uint32_t>(PSP_MEM_SIZE - 1) : a & PSP_ADDR_MASK;
}
/// GE addressing of the extra region. The real GE's addresses are 28 bits (BASE / TBW / CBW give bits 24-27), but the game's GE
/// command builders (the sceGu library) take an address's top bits with `ext rt, rs, 24, 4`, which the emitter widens to 6 bits
/// (PSP_EXT_ADDR_HI): the extra bits land in data bits 20-21, unused by the hardware, and the GE here keeps them, so a display list
/// names guest 0x1xxxxxxx / 0x2xxxxxxx directly. psp_ge_addr() takes such an address as it is. A GE address with bits 28-29 clear
/// that is not PSP memory (below VRAM, or above its mirrors below RAM) still maps to the extra region as before (the old 28-bit
/// windows: 0x00000000-0x03FFFFFF to guest 0x10000000+, 0x04800000-0x07FFFFFF to 0x14800000+), for addresses built another way.
/// Window A (guest 0x10000000-0x1FFFFFFF, 256 MB, right after high RAM, so one block can span both: the model pool), the CPU part
/// (0x20000000-0x207FFFFF, 8 MB) and window B (0x20800000-0x27FFFFFF, 120 MB) are the allocator's three extra regions.
static constexpr uint32_t PSP_XHI_GE_BASE     = 0x10000000u;
static constexpr uint32_t PSP_XHI_GE_END      = 0x20000000u;  // window A, exclusive
static constexpr uint32_t PSP_XHI_GE2_BASE    = 0x20800000u;
static constexpr uint32_t PSP_XHI_GE2_END     = PSP_XHI_END;   // window B, exclusive
inline uint32_t psp_ge_addr(uint32_t a) {
    if (a & 0x30000000u) return a & 0x3FFFFFFFu;
    a &= 0x0FFFFFFFu;
    return (a < 0x04000000u || (a >= 0x04800000u && a < 0x08000000u)) ? a | 0x10000000u : a;
}

/// True when guest [a, a+n) lies entirely in main RAM (0x08000000-0x0BFFFFFF) or in high RAM.
/// Use this instead of hard-coded `a < 0x0C000000` checks wherever a pointer can come from a high-RAM block.
inline bool psp_guest_ok(uint32_t a, uint32_t n = 1) {
    if (a >= PSP_RAM_BASE && a < PSP_RAM_BASE + PSP_RAM_SIZE) return n <= PSP_RAM_BASE + PSP_RAM_SIZE - a;
    if (a >= PSP_HI_RAM_BASE && a < PSP_XHI_END) return n <= PSP_XHI_END - a;   // (high RAM and the extra region: contiguous in the mapping)
    return false;
}
/// Same, for game-data pointers that must lie above the kernel area (0x08800000).
inline bool psp_guest_user_ok(uint32_t a, uint32_t n = 1) { return a >= 0x08800000u && psp_guest_ok(a, n); }

/// Allocate 128MB sparse memory region via mmap(MAP_ANON).
/// Returns nullptr on failure.
uint8_t* psp_memory_init();

/// Release the mmap allocation.
void psp_memory_cleanup(uint8_t* rdram);

/// Write journal (see recomp.h psp_wmark and psp_memory.cpp): the shared line map every thread starts on, the calling
/// thread's map pointer (set returns the old one; nullptr = the shared map), and a collector that appends and clears the marked
/// lines of an offset range (line = offset >> 6).
/// A map is PSP_WMAP_LINES line bytes followed by PSP_WMAP_PAGES page bytes (a line of that 4 KB page is marked; recomp.h psp_wmark).
static constexpr size_t PSP_WMAP_LINES = PSP_MEM_SIZE >> 6, PSP_WMAP_PAGES = PSP_MEM_SIZE >> 12, PSP_WMAP_BYTES = PSP_WMAP_LINES + PSP_WMAP_PAGES;
inline void psp_wmap_mark_line(uint8_t* m, uint32_t line) { m[line] = 1; m[PSP_WMAP_LINES + (line >> 6)] = 1; }
extern uint8_t psp_wmap_other[PSP_WMAP_BYTES];
uint8_t* psp_wmap_set(uint8_t* map);
uint8_t* psp_rmap_set(uint8_t* map);   // diagnostic read map (psp_memory.cpp); only a read-marking recomp.h fills it
uint8_t* psp_wmap_get();
size_t psp_wmap_take(uint8_t* map, uint32_t off_lo, uint32_t off_hi, std::vector<uint32_t>* lines, bool atomic);
/// File data (lines filled by file reads, any thread) and the marker the IO HLE calls (thread map + this map).
extern uint8_t psp_wmap_io[PSP_WMAP_BYTES];
void psp_wmark_io(uint32_t off, uint32_t n);
