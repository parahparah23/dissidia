#include "psp_readahead.h"
#include "psp_platform.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/resource.h>
#include <sys/syscall.h>
#endif

namespace {

constexpr uint32_t kPiece = 256u << 10;   // a read of the game waits for one of these at most

struct Want { std::string path; uint64_t offset, size; Want* next; };
std::atomic<Want*> g_wants{nullptr};      // newest first. Without a lock: the game thread must never wait for the reading thread
std::atomic<uint64_t> g_waiting{0}, g_bytes{0}, g_files{0}, g_missing{0};
std::atomic<bool> g_running{false};       // a reading thread is at work
std::atomic<int> g_guest_reads{0};        // reads of the game that run now
std::atomic<int64_t> g_guest_last{-1000000};   // when the last one ended (ms)

int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

int open_shared(const std::string& path) {
#ifdef _WIN32
    // (open() does not share for deleting: a mod could not be removed while its file is read here)
    const HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), O_RDONLY | O_BINARY);
    if (fd < 0) CloseHandle(h);
    return fd;
#else
    return ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
#endif
}

void reading_thread() {
#if defined(__linux__) || defined(__ANDROID__)
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 19);
#elif defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);   // (not the background mode: its reads are so slow that a read of the game which needs the same bytes would hang)
#endif
    static const bool log = [] { const char* e = std::getenv("PSPRECOMP_IO_LOG"); return e && e[0] == '1'; }();
    const std::unique_ptr<uint8_t[]> buf(new uint8_t[kPiece]);
    for (;;) {
        Want* newest = g_wants.exchange(nullptr);
        if (!newest) {
            g_running.store(false);
            if (!g_wants.load() || g_running.exchange(true)) return;   // a call that came in between is taken here, or by the thread it started
            continue;
        }
        Want* w = nullptr;
        while (newest) { Want* const n = newest->next; newest->next = w; w = newest; newest = n; }
        const auto t0 = std::chrono::steady_clock::now(); const uint64_t bytes0 = g_bytes.load();
        int fd = -1; std::string open_path;
        while (w) {
            if (fd < 0 || w->path != open_path) { if (fd >= 0) ::close(fd); fd = open_shared(w->path); open_path = w->path; }
            if (fd < 0) g_missing.fetch_add(1);
            uint64_t done = 0;
            while (fd >= 0 && done < w->size) {
                while (g_guest_reads.load() > 0 || now_ms() - g_guest_last.load() < kPspReadAheadQuietMs) std::this_thread::sleep_for(std::chrono::milliseconds(5));
                const ssize_t n = psp_plat::pread_(fd, buf.get(), static_cast<size_t>(w->size - done < kPiece ? w->size - done : kPiece), static_cast<int64_t>(w->offset + done));
                if (n <= 0) break;
                done += static_cast<uint64_t>(n); g_bytes.fetch_add(static_cast<uint64_t>(n));
            }
            if (fd >= 0) g_files.fetch_add(1);
            g_waiting.fetch_sub(w->size);
            Want* const n = w->next; delete w; w = n;
        }
        if (fd >= 0) ::close(fd);
        if (log) std::fprintf(stderr, "[IO] read ahead: %.1f MB in %.1f ms\n", static_cast<double>(g_bytes.load() - bytes0) / 1048576.0, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
}

}  // namespace

PspGuestRead::PspGuestRead() { g_guest_reads.fetch_add(1); }
PspGuestRead::~PspGuestRead() { g_guest_last.store(now_ms()); g_guest_reads.fetch_sub(1); }

bool psp_readahead(const std::string& host_path, uint64_t offset, uint64_t size) {
    static const bool off = [] { const char* e = std::getenv("PSPRECOMP_READAHEAD"); return e && e[0] == '0'; }();
    if (off || host_path.empty() || size == 0) return false;
    if (g_waiting.fetch_add(size) + size > kPspReadAheadMax) { g_waiting.fetch_sub(size); return false; }
    Want* const w = new Want{host_path, offset, size, g_wants.load()};
    while (!g_wants.compare_exchange_weak(w->next, w)) {}
    if (!g_running.exchange(true)) {
        try { std::thread(reading_thread).detach(); }
        catch (...) { g_running.store(false); return false; }   // (no thread to be had: the next call tries again)
    }
    return true;
}

PspReadAheadStats psp_readahead_stats() {
    PspReadAheadStats s;
    s.busy = g_running.load(); s.waiting = g_waiting.load(); s.bytes = g_bytes.load(); s.files = g_files.load(); s.missing = g_missing.load();
    return s;
}
