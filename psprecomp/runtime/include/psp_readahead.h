// Files the game will read soon, brought into the system's file cache in the background: the game's own read, which its
// main thread waits for, then does not wait for the disk. Nothing is kept here and no guest memory is touched.
#pragma once
#include <cstdint>
#include <string>

constexpr uint64_t kPspReadAheadMax = 32u << 20;   // bytes that may wait at one time
constexpr int kPspReadAheadQuietMs = 100;          // after a read of the game: a loading screen reads file after file and must not wait for this one

/// Reads `size` bytes from `offset` of a host file (less where the file ends; a file that cannot be opened is left out).
/// Returns at once. One thread of the lowest priority reads in the order of the calls, with handles of its own, but only
/// while the game itself has read nothing for kPspReadAheadQuietMs (PspGuestRead). False and nothing done when more than
/// kPspReadAheadMax would be waiting, or with PSPRECOMP_READAHEAD=0.
bool psp_readahead(const std::string& host_path, uint64_t offset, uint64_t size);

/// Held around a file read of the game.
struct PspGuestRead {
    PspGuestRead();
    ~PspGuestRead();
    PspGuestRead(const PspGuestRead&) = delete;
    PspGuestRead& operator=(const PspGuestRead&) = delete;
};

struct PspReadAheadStats { uint64_t bytes = 0, files = 0, missing = 0, waiting = 0; bool busy = false; };   // read so far; still to read
PspReadAheadStats psp_readahead_stats();
