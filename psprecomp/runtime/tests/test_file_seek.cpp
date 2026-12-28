// Unit test of hle/psp_file_seek.h: two threads that read one open file, each with its own seek, get their own bytes whatever the order of the calls.
// With PSPRECOMP_IO_SHAREDPOS_OLD=1 it must fail.
#include "hle/psp_file_seek.h"

#include <functional>
#include <string>

static int failures = 0;
static void check(int64_t got, int64_t want, const char* what) {
    if (got == want) return;
    std::fprintf(stderr, "FAIL: %s: got %lld, expected %lld\n", what, static_cast<long long>(got), static_cast<long long>(want));
    ++failures;
}
static void on_other_thread(const std::function<void()>& f) { std::thread(f).join(); }

static int g_fd;
// The file holds the number i at byte 4*i; reads one number the way psp_hle_io.cpp reads.
static int64_t rd(PspSeekOwners& o, bool async) {
    uint32_t v = 0;
    const int64_t at = o.take(g_fd, async);
    if (at < 0) return ::read(g_fd, &v, 4) == 4 ? v : -1;
    if (psp_plat::pread_(g_fd, &v, 4, at) != 4) return -1;
    ::lseek(g_fd, static_cast<off_t>(at + 4), SEEK_SET);
    return v;
}

int main() {
    std::FILE* f = std::tmpfile();
    if (!f) { std::perror("tmpfile"); return 1; }
    constexpr uint32_t N = 4096;
    for (uint32_t i = 0; i < N; ++i) std::fwrite(&i, 4, 1, f);
    std::fflush(f);
    g_fd = fileno(f);

    {   // the freeze of 27 Dec: a whole read of another thread between a thread's seek and its read
        PspSeekOwners o;
        o.seek(g_fd, 400, SEEK_SET, false);
        on_other_thread([&] { o.seek(g_fd, 2000, SEEK_SET, false); check(rd(o, false), 500, "the other thread's read"); });
        check(rd(o, false), 100, "read after another thread's seek and read");
        check(rd(o, false), 101, "the next read goes on behind it");
    }
    {   // an asynchronous seek whose read comes from a callback on another thread, with a direct read in between
        PspSeekOwners o;
        o.seek(g_fd, 800, SEEK_SET, true);
        o.seek(g_fd, 1200, SEEK_SET, false);
        on_other_thread([&] { check(rd(o, true), 200, "the asynchronous read in a callback"); });
        check(rd(o, false), 300, "the direct read next to it");
    }
    {   // one thread mixes both kinds: the last seek counts
        PspSeekOwners o;
        o.seek(g_fd, 0, SEEK_END, false); o.seek(g_fd, 40, SEEK_SET, true);
        check(rd(o, false), 10, "direct read after a size probe and an asynchronous seek");
        o.seek(g_fd, 80, SEEK_SET, true); o.seek(g_fd, 160, SEEK_SET, false);
        check(rd(o, true), 40, "asynchronous read after a direct seek");
    }
    {   // a file passed on without a seek, and SEEK_CUR
        PspSeekOwners o;
        o.seek(g_fd, 400, SEEK_SET, false);
        check(rd(o, false), 100, "first number");
        on_other_thread([&] { check(rd(o, false), 101, "another thread goes on without a seek"); });
        check(rd(o, false), 102, "and back");
        check(o.seek(g_fd, 4, SEEK_CUR, false), 416, "SEEK_CUR");
        on_other_thread([&] { o.seek(g_fd, 0, SEEK_SET, false); });
        check(o.seek(g_fd, 4, SEEK_CUR, false), 420, "SEEK_CUR after another thread's seek");
        check(rd(o, false), 105, "read there");
    }
    {   // a write uses the seek up
        PspSeekOwners o;
        o.seek(g_fd, 400, SEEK_SET, false); o.forget(); ::lseek(g_fd, 404, SEEK_SET);
        check(rd(o, false), 101, "read after a write");
    }
    {   // truly at once: every read of three direct threads and one asynchronous one
        PspSeekOwners o;
        std::atomic<int> wrong{0};
        auto run = [&](uint32_t k, bool async) {
            for (uint32_t i = 0; i < 20000; ++i) { const uint32_t want = (i * 37u + k * 1009u) % N; o.seek(g_fd, want * 4, SEEK_SET, async); if (rd(o, async) != want) ++wrong; }
        };
        std::thread a(run, 1, false), b(run, 2, false), c(run, 3, false), d(run, 4, true);
        a.join(); b.join(); c.join(); d.join();
        check(wrong, 0, "wrong reads of four threads at once");
    }
    std::fclose(f);
    std::fprintf(stderr, failures ? "test_file_seek: %d failed\n" : "test_file_seek: all passed\n", failures);
    return failures ? 1 : 0;
}
