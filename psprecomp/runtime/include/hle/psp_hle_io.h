#pragma once
#include "hle/psp_file_seek.h"
#include <cstdint>
#include <string>
#include <vector>

// PSP I/O open flags
constexpr int PSP_O_RDONLY   = 0x0001;
constexpr int PSP_O_WRONLY   = 0x0002;
constexpr int PSP_O_RDWR     = 0x0003;
constexpr int PSP_O_APPEND   = 0x0100;
constexpr int PSP_O_CREAT    = 0x0200;
constexpr int PSP_O_TRUNC    = 0x0400;

// PSP I/O seek modes
constexpr int PSP_SEEK_SET = 0;
constexpr int PSP_SEEK_CUR = 1;
constexpr int PSP_SEEK_END = 2;

// PSP fd allocation
constexpr int PSP_FD_BASE = 3;
// Real firmware has PSP_COUNT_FDS = 64 fd slots, 3 of them reserved for
// stdin/stdout/stderr (PPSSPP sceIo.cpp:127-132, 364-374), leaving 61 usable.
// Exhaustion returns SCE_KERNEL_ERROR_MFILE (0x80020320).
constexpr int PSP_FD_MAX  = 61;

struct PspFileDesc {
    int host_fd;
    std::string psp_path;
    bool is_dir;
    void* dir_handle;      // DIR* for directory operations
    int64_t asyncResult = 0;   // Result stored by async ops, read by WaitAsync
    bool asyncPending = false;  // Whether an async op is in flight
    bool asyncNotified = false; // Completion already delivered to the fd callback
    bool closePending = false;  // Whether sceIoCloseAsync was called
    int callbackId = 0;        // Callback UID from sceIoSetAsyncCallback
    int callbackArg = 0;       // Callback argument from sceIoSetAsyncCallback
    // BND slice view: when this fd is a packed-archive asset rerouted into DATA_CMN.BND, the logical file is
    // [slice_base, slice_base+slice_len). lseek/read are relative to slice_base and SEEK_END returns slice_len.
    // is_slice gates this, so plain files are unaffected.
    bool is_slice = false;
    int64_t slice_base = 0;    // host-file offset of the asset's first byte
    int64_t slice_len = 0;     // asset size in bytes
    // Overlay-read tag (PspIoPolicy::classify_open). Non-zero routes reads on
    // this fd through PspIoPolicy::overlay_read before touching the host fd.
    int overlay_tag = 0;
    // Opened with PSP_O_NPDRM (0x40000000): downloadable content. Its completion callback is not run inside sceIoSetAsyncCallback
    // (see hle_sceIoSetAsyncCallback) but at the game's next callback check, as on the PSP.
    bool npdrm_open = false;
    PspSeekOwners seeks{};   // whose seek the next read belongs to (not for slices)
};

// Initialize I/O subsystem
void psp_io_init(const char* disc0_host_path);

// Host directory the PSP's ms0: maps to (PSPRECOMP_MS0, or <disc0>/../ms0).
// Valid after psp_io_init().
std::string psp_io_ms0_host_path();
/// Reads these files once in the background, slowly, so that a later read finds them in memory (PSPRECOMP_READAHEAD_OFF=1: not).
void psp_io_readahead(std::vector<std::string> files);

// Map PSP path to host path
std::string psp_path_to_host(const char* psp_path);
/// Bytes the game has read from files since the start. Any thread.
uint64_t psp_io_bytes_total();

// ---- Game-module IO policy (issue #47 Phase 5 seam) ----
// Title-specific IO behaviour (archive reroute, IO-slot staging, extraction-artifact rejection, diagnostics) installs
// through this struct from the game module's register_hooks. Every pointer is optional (nullptr = generic default: none
// of it).
struct PspIoPolicy {
    /// Resolve a path whose host file is missing to a slice of a container archive: fill the container's HOST path plus
    /// the slice's byte size and absolute file offset. Return false when the path has no archive backing (the open then
    /// fails with ENOENT).
    bool (*resolve_archive_backing)(const char* psp_path,
                                    std::string* host_container,
                                    uint32_t* size, uint32_t* off);
    /// Stage the game's async IO slot for an archive-backed read (game
    /// struct offsets live game-side). Called from the archive reroute and
    /// from sceIoSetAsyncCallback for fds in the fd table.
    void (*prepare_async_slot)(uint8_t* rdram, const char* psp_path,
                               int callback_arg);
    /// True when an existing host file is an ISO-extraction artifact that
    /// does not exist on the retail disc (open must fail with ENOENT).
    bool (*is_extraction_artifact)(const char* host_path);
    /// Diagnostic: sceIoSetAsyncCallback observer. psp_path is nullptr
    /// when the fd is not in the fd table.
    void (*on_set_async_callback)(uint8_t* rdram, int fd, int callback_arg,
                                  const char* psp_path);
    /// Diagnostic: NULL-path sceIoOpen observer (bad-descriptor races).
    void (*on_null_path_open)(uint8_t* rdram);
    /// Overlay-read seam (loose-file mods). Called once per successful
    /// sceIoOpen / sceIoOpenAsync with the PSP path; return non-zero to tag
    /// the fd (the tag is passed back to overlay_read), 0 to leave it alone.
    /// Untagged fds never reach overlay_read, so a title that does not
    /// install these pays nothing.
    int (*classify_open)(const char* psp_path);
    /// Called by sceIoRead / sceIoReadAsync on a tagged fd BEFORE the host
    /// read: `offset` is the fd's current byte position, `size` the request.
    /// host_fd is the real descriptor (use pread() on it for the parts of
    /// the range the hook does not replace; never move its position). Fill
    /// dest[0..*nread) and return true to supply the bytes instead of the
    /// host file (the HLE then advances the fd position by *nread); return
    /// false to fall through to the normal host read. May be called from
    /// any guest thread; the cooperative scheduler serializes calls.
    bool (*overlay_read)(int tag, int host_fd, int64_t offset, uint32_t size,
                         uint8_t* dest, uint32_t* nread);
    /// Redirect a file of the disc to another host file (an alternative-language movie, say). Called with the host path
    /// psp_path_to_host made for a disc0: / umd0: path; return the path to use instead, or "" to keep it. Applies to
    /// every use (open, stat, listing), so sizes stay consistent.
    std::string (*remap_disc_path)(const std::string& host_path);
    /// The same for the memory stick: called with the host path psp_path_to_host made for an ms0: path; return the path
    /// to use instead, or "" to keep it (Dissidia: downloadable content kept in a mod folder, files found by a
    /// case-insensitive name).
    std::string (*remap_ms_path)(const std::string& host_path);
};
void psp_io_set_policy(const PspIoPolicy& policy);

// Registration
void psp_hle_register_io();
