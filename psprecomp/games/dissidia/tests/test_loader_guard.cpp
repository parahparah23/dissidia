// loader_guard.cpp against a fake loader: the callback goes idle -> slow read -> next step, a second thread starts the music meanwhile.
#include <cstdlib>
#include <map>
#include <thread>
#include <vector>
#include "hle/psp_hle.h"
#include "psp_scheduler.h"
#include "recomp.h"

void dissidia_loader_guard_install();

namespace {
constexpr uint32_t OBJ = 0x08900000u, OPEN_DONE = 0x088636C4u, READ_DONE = 0x088637A8u, SEEK_DONE = 0x08863968u, READ = 0x088647F8u, SEEK = 0x08864A3Cu;
std::map<uint32_t, FuncPtr> g_table;
thread_local PspThread* t_self = nullptr;
std::atomic<bool> g_window{false}, g_file_done{false};
std::atomic<int> g_bad{0};

void go(uint32_t fn, uint8_t* rdram, recomp_context* ctx) { ctx->r[4] = ctx->r[6] = int32_t(OBJ); g_table.at(fn)(rdram, ctx); }
void ms(int n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); }
void read_orig(uint8_t* rdram, recomp_context*) { MEM_W_WRITE(rdram, OBJ + 32, 3); }
void seek_orig(uint8_t* rdram, recomp_context*) { if (!g_file_done) g_bad++; MEM_W_WRITE(rdram, OBJ + 32, 2); }
void open_done_orig(uint8_t* rdram, recomp_context* ctx) {
    MEM_W_WRITE(rdram, OBJ + 32, 0);
    g_window = true;
    ms(80);
    go(READ, rdram, ctx);   // the next step from inside the callback must not wait
}
void read_done_orig(uint8_t* rdram, recomp_context*) { MEM_W_WRITE(rdram, OBJ + 32, 0); ms(20); g_file_done = true; }
void seek_done_orig(uint8_t* rdram, recomp_context*) { MEM_W_WRITE(rdram, OBJ + 32, 0); }
}  // namespace

FuncPtr psp_dispatch_probe_lookup(uint32_t a) { auto it = g_table.find(a); return it == g_table.end() ? nullptr : it->second; }
void psp_dispatch_register(uint32_t a, FuncPtr f) { g_table[a] = f; }
PspThread* sched_current_thread() { return t_self; }
void sched_yield_point() {}

int main() {
    std::vector<uint8_t> ram(512u << 20);
    uint8_t* rdram = ram.data();
    g_table = {{OPEN_DONE, open_done_orig}, {READ_DONE, read_done_orig}, {READ, read_orig}, {SEEK, seek_orig}, {SEEK_DONE, seek_done_orig}};
    dissidia_loader_guard_install();
    static PspThread audio, game;
    MEM_W_WRITE(rdram, OBJ + 32, 1);
    std::thread a([&] {
        t_self = &audio; recomp_context c{};
        const auto t0 = std::chrono::steady_clock::now();
        go(OPEN_DONE, rdram, &c);
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(2)) g_bad++;
        ms(20);                 // between two callbacks: none running, state 3
        go(READ_DONE, rdram, &c);
    });
    t_self = &game; recomp_context c{};
    while (!g_window) ms(1);
    go(SEEK, rdram, &c);
    a.join();
    if (MEM_W(rdram, OBJ + 32) != 2) g_bad++;
    // online: the seek finishes, then a rollback puts the "busy" word of before back. No request is running: the next start must not wait for one.
    std::thread b([&] { t_self = &audio; recomp_context c2{}; go(SEEK_DONE, rdram, &c2); });
    b.join();
    MEM_W_WRITE(rdram, OBJ + 32, 2);
    const auto t1 = std::chrono::steady_clock::now();
    go(READ, rdram, &c);
    if (std::chrono::steady_clock::now() - t1 > std::chrono::milliseconds(500)) { g_bad++; std::printf("waited for a request that had finished\n"); }
    std::printf("loader guard: %s\n", g_bad ? "FAILED" : "ok");
    return g_bad ? 1 : 0;
}
