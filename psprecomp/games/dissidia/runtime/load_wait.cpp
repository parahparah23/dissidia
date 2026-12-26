// games/dissidia/runtime/load_wait.cpp — the loop behind a loading picture.
//
// While a loading picture is up, a load that the caller waits for (0x08862854, 0x08862C40) runs in the background and 0x0885CC70 draws
// frames until the file's callback has set the flag at 0x089D4E30: at least one frame per file, and the battle loader reads about 45 files.
// PSPRECOMP_LOAD_TURBO=1 (off by default): a frame in which file callbacks ran does not wait for its vblank. The game still sees one
// frame and one vblank per file, only sooner. Not in an ad-hoc group: linked players load in step.
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "recomp.h"

#include <cstdio>
#include <cstdlib>

namespace {

FuncPtr g_orig = nullptr;

void load_wait_hook(uint8_t* rdram, recomp_context* ctx) {
    if (psp_adhoc_connected()) { g_orig(rdram, ctx); return; }
    struct Hurry { Hurry() { psp_display_load_hurry(true); } ~Hurry() { psp_display_load_hurry(false); } } hurry;
    g_orig(rdram, ctx);
}

}  // namespace

void dissidia_load_wait_install() {
    const char* e = std::getenv("PSPRECOMP_LOAD_TURBO");
    if (!e || e[0] != '1') return;
    constexpr uint32_t WAIT_LOOP = 0x0885CC70u;
    g_orig = psp_dispatch_probe_lookup(WAIT_LOOP);
    if (!g_orig) return;
    psp_dispatch_register(WAIT_LOOP, load_wait_hook);
    std::fprintf(stderr, "[LOAD] turbo: loading frames in which a file arrived do not wait\n");
}
