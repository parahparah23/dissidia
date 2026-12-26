// Unit tests for psp_readahead.cpp: what is read, that it waits for the game's reads, the limit, missing and short files,
// and that work asked for while the thread ends is not lost.
#include "psp_readahead.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failures++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static std::string make_file(const std::string& name, size_t bytes) {
    std::FILE* f = std::fopen(name.c_str(), "wb");
    if (!f) { std::printf("cannot write %s\n", name.c_str()); return name; }
    const std::vector<char> v(bytes, 'x');
    std::fwrite(v.data(), 1, v.size(), f); std::fclose(f);
    return name;
}
static bool wait_idle(int ms = 20000) {
    for (int i = 0; i < ms; i++) { if (!psp_readahead_stats().busy) return true; std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    return false;
}

int main() {
    constexpr uint64_t MB = 1u << 20;
    if (const char* e = std::getenv("PSPRECOMP_READAHEAD"); e && e[0] == '0') {   // switched off: every call is refused
        const bool taken = psp_readahead(__FILE__, 0, 100);
        std::printf("read ahead switched off: %s\n", !taken && !psp_readahead_stats().busy ? "ok" : "FAIL");
        return taken ? 1 : 0;
    }
    const std::string a = make_file("readahead_a.tmp", 3 * MB + 5), b = make_file("readahead_b.tmp", 5 * MB);
    PspReadAheadStats s0 = psp_readahead_stats();
    CHECK(!s0.busy && s0.bytes == 0);

    CHECK(psp_readahead(a, 0, 3 * MB + 5));                    // a whole file
    CHECK(wait_idle());
    PspReadAheadStats s = psp_readahead_stats();
    CHECK(s.bytes == 3 * MB + 5 && s.files == 1 && s.missing == 0 && s.waiting == 0);

    CHECK(psp_readahead(a, 3 * MB, 1000));                     // past the end: what is there
    CHECK(psp_readahead(b, MB, 2 * MB));                       // a part of a file
    CHECK(psp_readahead("readahead_none.tmp", 0, 100));        // no such file: the next one is read all the same
    CHECK(psp_readahead(b, 0, 10));
    CHECK(wait_idle());
    s = psp_readahead_stats();
    CHECK(s.bytes == 3 * MB + 5 + 5 + 2 * MB + 10 && s.files == 4 && s.missing == 1 && s.waiting == 0);

    CHECK(!psp_readahead("", 0, 100));
    CHECK(!psp_readahead(a, 0, 0));
    CHECK(!psp_readahead(b, 0, kPspReadAheadMax + 1));
    CHECK(psp_readahead_stats().waiting == 0);

    {   // nothing is read while the game reads; what does not fit under the limit is refused
        const uint64_t before = psp_readahead_stats().bytes;
        int taken = 0;
        {
            PspGuestRead one;
            for (int i = 0; i < 8; i++) if (psp_readahead(b, 0, 5 * MB)) taken++;
            { PspGuestRead two; }                              // reads of two guest threads at the same time
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            CHECK(psp_readahead_stats().bytes == before);
            CHECK(psp_readahead_stats().waiting == static_cast<uint64_t>(taken) * 5 * MB);
        }
        CHECK(taken == 6);                                     // 30 of 32 MB
        auto last = std::chrono::steady_clock::now(); bool held_up = false;
        for (int i = 0; i < 6; i++) {                          // the next files of a loading screen
            std::this_thread::sleep_for(std::chrono::milliseconds(kPspReadAheadQuietMs / 3));
            const auto now = std::chrono::steady_clock::now();
            held_up |= now - last > std::chrono::milliseconds(kPspReadAheadQuietMs - 20); last = now;
            PspGuestRead next;
        }
        CHECK(held_up || psp_readahead_stats().bytes == before);   // (held_up: this machine was too busy for the check)
        CHECK(wait_idle());
        CHECK(std::chrono::steady_clock::now() - last >= std::chrono::milliseconds(kPspReadAheadQuietMs - 2));
        s = psp_readahead_stats();
        CHECK(s.bytes == before + 30 * MB && s.waiting == 0);
        CHECK(psp_readahead(b, 0, 5 * MB));                    // room again
        CHECK(wait_idle());
    }
    {   // calls from two threads, many of them just when the reading thread has run out of work
        const uint64_t before = psp_readahead_stats().bytes, files = psp_readahead_stats().files;
        constexpr int N = 4000;
        auto run = [&](int seed) { for (int i = 0; i < N; i++) { while (!psp_readahead(a, 0, 7)) std::this_thread::yield(); for (volatile int k = 0; k < ((i * 37 + seed) % 97) * 40; k = k + 1) {} } };
        std::thread t1(run, 1), t2(run, 50); t1.join(); t2.join();
        CHECK(wait_idle());
        s = psp_readahead_stats();
        CHECK(s.files == files + 2 * N && s.bytes == before + 2ull * N * 7 && s.waiting == 0);
    }
    std::remove(a.c_str()); CHECK(std::remove(b.c_str()) == 0);
    std::printf("read ahead: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
