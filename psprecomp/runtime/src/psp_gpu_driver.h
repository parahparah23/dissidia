// Custom Vulkan drivers for Android, as in Eden / Dolphin / PPSSPP. A driver is an "adrenotools package": a zip with
// meta.json + one Vulkan library, loaded through libadrenotools (which works on any GPU, not only Adreno) instead of the
// phone's own driver: Mesa Turnip and newer Qualcomm builds (Adreno), FreePVR (PowerVR: Pixel 10 / 11), PanVK (Mali-G925).
//
// This file holds everything around that: the folder of installed drivers, the live list of drivers that can be downloaded (GitHub
// releases of a public package feed), the download + install, and the hook psp_vk_loader.cpp calls to open Vulkan through a driver.
// The list / zip / meta parts are plain C++ and run (and are tested) on any host; only open_vulkan() is Android-only.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace psp_gpu {

struct Installed {
    std::string id;        // folder name under root_dir()
    std::string name;      // meta.json "name"
    std::string version;   // meta.json "driverVersion"
    std::string library;   // meta.json "libraryName": the .so inside the folder
    int min_api = 0;       // meta.json "minApi"
};

struct Remote {
    std::string id;        // package id: the asset's file name without ".zip" (also the folder it installs to)
    std::string name;      // shown in the menu: the release title + the asset
    std::string url;       // browser_download_url
    std::string published; // ISO time of the release
    std::string repo;      // the "owner/repo" it comes from
    uint64_t size = 0;
};

struct Status {
    enum State { Idle, Busy, Error, Done } state = Idle;
    std::string text;      // one line for the menu
    std::string installed_id;   // Done after an install: the driver that is there now
    unsigned revision = 0; // changes whenever anything above does (the menu redraws on it)
};

// Folder holding the installed drivers. Android: <app internal storage>/gpu_drivers (dlopen of a driver from the sd
// card is refused); PSPRECOMP_GPU_DRIVER_DIR overrides (psp_android_init sets it). Not created until something is
// installed.
std::string root_dir();

// Whether this device can use a custom driver at all: Android with libadrenotools built in.
bool supported(std::string* why = nullptr);

std::vector<Installed> installed();
bool remove(const std::string& id, std::string* err = nullptr);

// The driver chosen in the menu (PSPRECOMP_GPU_DRIVER, applied from the saved settings at start-up); "" = the phone's own driver.
std::string selected();
// A driver that crashed (or hung) while Vulkan was being opened is not tried again until the user picks one: the crash marker
// is written before the driver is opened and cleared once the device exists. These manage it.
bool crashed(const std::string& id);
void clear_crash(const std::string& id);
void mark_failed(const std::string& id);   // keep the marker: this driver is not tried again until the user picks it again (it crashed, or its test picture was wrong)
void note_started();              // Vulkan came up (or fell back cleanly): clear the "opening" marker

// ---- the live list ----
// refresh() downloads the feed on a worker thread; catalog() is what it found (newest first). The feed is the GitHub
// releases API of the repositories in PSPRECOMP_GPU_DRIVER_FEEDS (comma separated "owner/repo"; default: feeds_for this
// phone's GPU). has_feed(): there is one; without it drivers only come from a file.
bool has_feed();
void refresh();
std::vector<Remote> catalog();
bool catalog_loaded();
void install(const Remote& r);    // download + unpack on a worker thread; progress in status()
void install_file(const std::string& path, bool delete_after);   // the same for a package on this device; delete_after: the file is our own copy
Status status();

// ---- Compare Drivers (Settings > Drivers) ----
// Every driver runs the benchmark's fight in a start of its own, at the player's quality and the one above. The state is one saved line
// (driver_compare) between the starts, so a driver that takes the game down only loses its own turn.
struct Compared {
    std::string id;          // "" = the phone's own driver
    int runs = 0;
    bool failed = false;     // did not start, or the game ended during its run
    double fps[2] = {}, low = 0;   // sums over the runs (average fps at the two levels, 0 = too heavy); the slowest second at the first level
    double avg(int k) const { return runs ? fps[k] / runs : 0; }
};
struct Compare { std::vector<Compared> list; int level = 0, at = -1; bool started = false; };   // at: the one whose turn it is, -1 = all done
std::string compare_save(const Compare& c);
bool compare_load(const std::string& s, Compare* c);
int compare_next(const Compare& c);   // everyone once, then those within 10 % of the best again in reverse order (a phone slows down as it gets warm); -1 = done
int compare_best(const Compare& c);   // -1 = none ran; a driver has to be over 3 % faster than one before it in the list (the phone's own is the first)
std::vector<Remote> compare_picks(const std::vector<Remote>& catalog);   // what to download for it: the newest of each repository, Qualcomm's own left out

// ---- pure helpers (exposed for tests) ----
struct Gpu { bool adreno = false; std::string vulkan, soc, mali; };   // /dev/kgsl-3d0, ro.hardware.vulkan, ro.soc.model, the Mali driver's gpuinfo
Gpu this_gpu();
std::string feeds_for(const Gpu& g);        // the repositories with drivers for it, "" when none is known
std::string short_name(std::string id);     // a package id as the menu shows it
std::string file_id(const Installed& in);   // the folder for a package added from a file
bool parse_releases(const std::string& json, std::vector<Remote>* out, std::string* err = nullptr);   // GitHub /releases JSON
// Tidy a parsed list for the menu: drops the memory-mode variants (Gmem / Sysmem) and packages for a newer GPU
// generation than `gpu_gen` (7 = Adreno 7xx; 0 = unknown: keep all), puts Turnip builds first, then other community
// builds, Qualcomm's own last; newest first within each group, at most twelve of a group from one repository.
void curate(std::vector<Remote>* list, int gpu_gen);
int gpu_generation();             // 6 / 7 / 8 from /sys/class/kgsl/kgsl-3d0/gpu_model ("Adreno740"), 0 when unknown
bool direct_drawing(const std::string& gpu_model);   // Turnip on this chip: draw straight to memory, not in tiles
bool parse_meta(const std::string& json, Installed* out);
// Unpack an adrenotools package into `dir` (created): meta.json and the library it names, nothing else (no path from the zip is trusted).
bool unpack_package(const std::vector<uint8_t>& zip, const std::string& dir, Installed* out, std::string* err);
// A package that comes with the app: unpacked under its meta.json's name unless the same one is there already. bundled(): there is one.
bool install_bundled(const std::vector<uint8_t>& zip, std::string* err);
bool bundled();
std::string sanitize_id(const std::string& s);

#if defined(__ANDROID__)
// Opens Vulkan through the selected driver; returns its vkGetInstanceProcAddr (as void*), or nullptr (the caller falls back to the phone's
// driver; *err says why when something went wrong, empty when no driver is selected).
void* open_vulkan(std::string* err);
bool custom_driver_active();
#endif

}  // namespace psp_gpu
