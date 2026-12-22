#pragma once
// Guest writes from native game-module code, through the write journal (recomp.h psp_wmark; rollback netcode,
// docs/multiplayer.md "Rollback: the write journal"). Native hooks that write guest memory directly (memcpy into g_ram
// + x, g_ram[i] = v) must use these so the line maps see every change, like a recompiled store. base = the rdram
// mapping. rollback.cpp's restores do not use them (not game writes).
#include "recomp.h"
#include <cstring>
#include <cstddef>

inline void gw_mark(const uint8_t* base, const void* p, size_t n) {
    const ptrdiff_t off = static_cast<const uint8_t*>(p) - base;
    if (n && off >= 0 && off < 0x08000000) psp_wmark_range(static_cast<uint32_t>(off), static_cast<uint32_t>(n));
}
inline void* gw_memcpy(const uint8_t* base, void* dst, const void* src, size_t n) { std::memcpy(dst, src, n); gw_mark(base, dst, n); return dst; }
inline void* gw_memmove(const uint8_t* base, void* dst, const void* src, size_t n) { std::memmove(dst, src, n); gw_mark(base, dst, n); return dst; }
inline void* gw_memset(const uint8_t* base, void* dst, int c, size_t n) { std::memset(dst, c, n); gw_mark(base, dst, n); return dst; }
// g_ram[i] = v  ->  gw_b(g_ram, i) = v   (i is the masked offset)
inline uint8_t& gw_b(uint8_t* base, uint32_t i) { if (i < 0x08000000u) psp_wmark(i); return base[i]; }
