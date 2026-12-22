#pragma once
#include <cstdint>

// Generated NID import binding table.
//
// DEFINED in <output>/syscall_table.cpp, emitted by `psprecomp recompile` from analysis.json imports[] and linked via
// psp::recomp. psp_hle_init() binds HLE handlers BY NAME at the recorded stub addresses; rows without a handler get a
// loud unimplemented stub.
//
// Unresolved NIDs carry the walker's canonical fallback name "NID_0x%08X"
// (psp-parser nid::fallback_name) — a handler for such an import registers
// under exactly that name.
extern "C" {
typedef struct RecompNidStub {
    uint32_t stub_addr;
    uint32_t nid;
    const char* func_name;
    const char* module_name;
} RecompNidStub;
extern const RecompNidStub recomp_nid_stubs[];
extern const int recomp_nid_stub_count;
}
