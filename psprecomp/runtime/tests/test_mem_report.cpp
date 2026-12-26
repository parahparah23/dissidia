// psp_mem_report: the process's own numbers follow what it allocates, and the owners' registry.
#include "psp_mem_report.h"
#include "psp_platform.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

int main() {
    constexpr size_t kBig = 96u << 20;
    int64_t avail = 0;
    const int64_t ram = psp_mem::system_ram(&avail);
    CHECK(ram > (int64_t{256} << 20));
    CHECK(avail <= ram);

    const psp_mem::Use a = psp_mem::use();
    char* p = static_cast<char*>(psp_plat::alloc_zeroed(kBig));
    CHECK(p != nullptr);
    if (!p) return 1;
    std::memset(p, 1, kBig);
    const psp_mem::Use b = psp_mem::use();
    std::printf("resident %lld -> %lld, own %lld -> %lld, peak %lld -> %lld KB\n", (long long)a.resident >> 10, (long long)b.resident >> 10, (long long)a.own >> 10,
                (long long)b.own >> 10, (long long)a.peak >> 10, (long long)b.peak >> 10);
    if (a.resident >= 0) {
        CHECK(b.resident - a.resident > int64_t(kBig) * 9 / 10);
        CHECK(b.peak >= b.resident);
        CHECK(a.own < 0 || b.own - a.own > int64_t(kBig) * 9 / 10);
    }

    std::atomic<int64_t>& o = psp_mem::owner("test pages");
    CHECK(&o == &psp_mem::owner(std::string("test pages").c_str()));
    o = int64_t(kBig);
    psp_mem::log("test");
    psp_plat::free_pages(p, kBig);
    o = 0;
    if (a.resident >= 0) CHECK(psp_mem::use().resident < b.resident - int64_t(kBig) / 2);
    psp_mem::log("freed");

    static char names[64][16];   // more owners than there is room for: the rest share one counter
    for (int i = 0; i < 64; i++) { std::snprintf(names[i], sizeof names[i], "owner %d", i); psp_mem::owner(names[i]) += 1 << 20; }
    CHECK(psp_mem::owner("owner 0") == 1 << 20);
    CHECK(&psp_mem::owner("owner 62") == &psp_mem::owner("owner 63"));

    std::printf(g_fail ? "%d checks failed\n" : "mem_report: all checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
