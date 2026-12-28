#pragma once
// Whose seek a read belongs to.
//
// A game keeps one descriptor of its data archive open and reads it from several threads: "seek, read" on one thread, "seek asynchronously, read in the
// completion callback" on another. On the PSP the pair is safe because only one thread runs at a time. Here two guest threads can run at once (the scheduler lets
// a thread go on after 50 ms of waiting), and then one thread's seek can land between the other's seek and its read: the read would return another file's bytes.
// (Found by reading the code; not seen in a log so far.)
// So a seek also remembers its position for the thread that made it (sync), or for the descriptor's one asynchronous operation (async), and the next read of
// that kind starts there. The host position still moves as before; it serves a read that has no seek of its own (a file read piece by piece, or passed on).
//
// PSPRECOMP_IO_SHAREDPOS_OLD=1: every read starts at the host position (old).

#include "psp_platform.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

class PspSeekOwners {
public:
    /// lseek() for the calling thread; `async`: the seek of an asynchronous operation. Returns what lseek returns.
    int64_t seek(int host_fd, int64_t offset, int whence, bool async) {
        int64_t own;
        if (whence == SEEK_CUR && !old() && find(false, false, &own)) { offset += own; whence = SEEK_SET; }
        const int64_t pos = static_cast<int64_t>(::lseek(host_fd, static_cast<off_t>(offset), whence));
        if (pos < 0) return pos;
        std::lock_guard<std::mutex> lk(mutex());
        const auto me = std::this_thread::get_id();
        drop(me);
        if (async) { async_ = {me, pos, ++seq_}; has_async_ = true; }
        else sync_.push_back({me, pos, ++seq_});
        return pos;
    }

    /// Where the calling thread's read starts, or -1: at the host position. Uses the seek up.
    int64_t take(int host_fd, bool async) {
        int64_t own;
        if (!find(async, true, &own)) return -1;
        const int64_t host = static_cast<int64_t>(::lseek(host_fd, 0, SEEK_CUR));
        if (host != own) {
            static std::atomic<int> n{0};
            if (n.fetch_add(1) < 50) std::fprintf(stderr, "[IO] fd %d: another thread moved the file between a seek and its read: at %lld, should be %lld%s\n", host_fd,
                static_cast<long long>(host), static_cast<long long>(own), old() ? " (WRONG DATA is read)" : " (read at the right place)");
        }
        return old() ? -1 : own;
    }

    /// The calling thread wrote at the host position: its earlier seek is used up.
    void forget() { int64_t own; find(false, true, &own); }

private:
    struct Own { std::thread::id who; int64_t pos; uint64_t seq; };
    std::vector<Own> sync_;      // at most one per thread, gone after its read
    Own async_{};                // a descriptor has one asynchronous operation at a time; its read may come from another thread than its seek
    bool has_async_ = false;
    uint64_t seq_ = 0;

    static std::mutex& mutex() { static std::mutex m; return m; }   // (not a member: descriptors are copied)
    static bool old() { static const bool o = std::getenv("PSPRECOMP_IO_SHAREDPOS_OLD") != nullptr; return o; }

    void drop(std::thread::id me) {
        for (size_t i = 0; i < sync_.size(); ++i) if (sync_[i].who == me) { sync_.erase(sync_.begin() + static_cast<std::ptrdiff_t>(i)); return; }
    }
    // The newest seek that counts for the caller: its own one, or the asynchronous one if this is an asynchronous read or the caller made it.
    bool find(bool async, bool use_up, int64_t* pos) {
        std::lock_guard<std::mutex> lk(mutex());
        const auto me = std::this_thread::get_id();
        const Own* best = nullptr;
        for (const Own& o : sync_) if (o.who == me) best = &o;
        const bool a = has_async_ && (async || async_.who == me) && (!best || async_.seq > best->seq);
        if (a) best = &async_;
        if (!best) return false;
        *pos = best->pos;
        if (use_up) { if (a) has_async_ = false; else drop(me); }
        return true;
    }
};
