#include "psp_mem_report.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#else
#include <unistd.h>
#endif

namespace psp_mem {
namespace {
struct Owner { const char* name; std::atomic<int64_t> bytes{0}; };
constexpr int kOwners = 32;
Owner g_owner[kOwners];
std::atomic<int> g_owners{0};
std::mutex g_mu;

int mb(int64_t b) { return b < 0 ? -1 : static_cast<int>((b + (1 << 19)) >> 20); }

struct Region { std::string name; int64_t size = 0, resident = 0; };

#if defined(_WIN32)
int64_t resident_bytes(char* p, size_t n, size_t page) {
    static std::vector<PSAPI_WORKING_SET_EX_INFORMATION> q(4096);
    int64_t r = 0;
    for (size_t at = 0; at < n;) {
        const size_t k = std::min(q.size(), (n - at) / page);
        if (!k) break;
        for (size_t i = 0; i < k; i++) q[i].VirtualAddress = p + at + i * page;
        if (!QueryWorkingSetEx(GetCurrentProcess(), q.data(), static_cast<DWORD>(k * sizeof q[0]))) break;
        for (size_t i = 0; i < k; i++) if (q[i].VirtualAttributes.Valid) r += static_cast<int64_t>(page);
        at += k * page;
    }
    return r;
}
// One entry per allocation (its committed part) and the sums per kind.
void regions(std::vector<Region>* v, std::map<std::string, Region>* kinds) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    MEMORY_BASIC_INFORMATION m;
    void* base = nullptr;
    std::string kind;
    const auto done = [&] {
        if (v->empty() || !base) return;
        const Region& r = v->back();
        if (kind == "private") kind = r.size >= (16 << 20) ? "private, 16 MB and more" : r.size >= (1 << 20) ? "private, 1 to 16 MB" : "private, below 1 MB";
        Region& k = (*kinds)[kind];
        k.size += r.size; k.resident += r.resident;
    };
    for (char* p = nullptr; VirtualQuery(p, &m, sizeof m) == sizeof m; p = static_cast<char*>(m.BaseAddress) + m.RegionSize) {
        if (m.State != MEM_COMMIT) continue;
        if (m.AllocationBase != base) {
            done();
            base = m.AllocationBase;
            kind = m.Type == MEM_IMAGE ? "program and libraries" : m.Type == MEM_MAPPED ? "mapped" : "private";
            char at[64], file[512];
            std::snprintf(at, sizeof at, "%p %s", base, m.Type == MEM_IMAGE ? "image" : m.Type == MEM_MAPPED ? "mapped" : "private");
            Region r;
            r.name = at;
            const DWORD n = m.Type == MEM_PRIVATE ? 0 : GetMappedFileNameA(GetCurrentProcess(), base, file, sizeof file);
            if (n) { std::string f(file, n); r.name += " " + f.substr(f.find_last_of('\\') + 1); }   // the file's name only: a path can hold the user's
            v->push_back(r);
        }
        v->back().size += static_cast<int64_t>(m.RegionSize);
        v->back().resident += resident_bytes(static_cast<char*>(m.BaseAddress), m.RegionSize, si.dwPageSize);
    }
    done();
}
#elif defined(__linux__)
void regions(std::vector<Region>* v, std::map<std::string, Region>* kinds) {
    FILE* f = std::fopen("/proc/self/smaps", "r");
    if (!f) return;
    char l[1024];
    std::string kind;
    while (std::fgets(l, sizeof l, f)) {
        unsigned long lo = 0, hi = 0;
        long kb = 0;
        int at = 0;
        if (std::sscanf(l, "%lx-%lx %*s %*s %*s %*s %n", &lo, &hi, &at) >= 2 && at > 0) {
            std::string path(l + at);
            while (!path.empty() && (path.back() == '\n' || path.back() == ' ')) path.pop_back();
            kind = path.empty() || path[0] == '[' ? (path == "[heap]" ? "heap" : "private") : "files and libraries";
            char b[64];
            std::snprintf(b, sizeof b, "%lx ", lo);
            Region r;
            r.name = b + (path.empty() ? std::string("private") : path.substr(path.find_last_of('/') + 1));
            r.size = static_cast<int64_t>(hi - lo);
            (*kinds)[kind].size += r.size;
            v->push_back(r);
        } else if (std::sscanf(l, "Rss: %ld", &kb) == 1 && !v->empty()) {
            v->back().resident = static_cast<int64_t>(kb) * 1024;
            (*kinds)[kind].resident += static_cast<int64_t>(kb) * 1024;
        }
    }
    std::fclose(f);
}
#else
void regions(std::vector<Region>*, std::map<std::string, Region>*) {}
#endif

void log_map() {
    std::vector<Region> v;
    std::map<std::string, Region> kinds;
    regions(&v, &kinds);
    for (const auto& [name, r] : kinds) std::fprintf(stderr, "[MEM]   %s: %d MB, resident %d MB\n", name.c_str(), mb(r.size), mb(r.resident));
    std::sort(v.begin(), v.end(), [](const Region& a, const Region& b) { return a.size > b.size; });
    for (size_t i = 0; i < v.size() && i < 20; i++) std::fprintf(stderr, "[MEM]   #%zu %s: %d MB, resident %d MB\n", i + 1, v[i].name.c_str(), mb(v[i].size), mb(v[i].resident));
}

void print(const char* when) {
    const Use u = use();
    std::string s = "[MEM] ";
    char b[160];
    std::snprintf(b, sizeof b, "%s: resident %d MB, own %d MB, peak %d MB", when, mb(u.resident), mb(u.own), mb(u.peak));
    s += b;
    const char* sep = " | ";
    for (int i = 0, n = g_owners.load(std::memory_order_acquire); i < n; i++) {
        const int64_t v = g_owner[i].bytes.load(std::memory_order_relaxed);
        if (v == 0) continue;
        std::snprintf(b, sizeof b, "%s%s %.1f MB", sep, g_owner[i].name, static_cast<double>(v) / 1048576.0);
        s += b;
        sep = ", ";
    }
    std::fprintf(stderr, "%s\n", s.c_str());
    static const bool map = [] { const char* e = std::getenv("PSPRECOMP_MEM_MAP"); return e && e[0] && e[0] != '0'; }();
    if (map) { static std::mutex mu; std::lock_guard<std::mutex> lk(mu); log_map(); }
}
}  // namespace

std::atomic<int64_t>& owner(const char* name) {
    std::lock_guard<std::mutex> lk(g_mu);
    const int n = g_owners.load(std::memory_order_relaxed);
    for (int i = 0; i < n; i++) if (!std::strcmp(g_owner[i].name, name)) return g_owner[i].bytes;
    if (n == kOwners) { static std::atomic<int64_t> rest{0}; return rest; }
    g_owner[n].name = name;
    g_owners.store(n + 1, std::memory_order_release);
    return g_owner[n].bytes;
}

Use use() {
    Use u;
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX c{};
    c.cb = sizeof c;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof c)) {
        u.resident = static_cast<int64_t>(c.WorkingSetSize);
        u.own = static_cast<int64_t>(c.PrivateUsage);
        u.peak = static_cast<int64_t>(c.PeakWorkingSetSize);
    }
#elif defined(__APPLE__)
    mach_task_basic_info i{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&i), &n) == KERN_SUCCESS) {
        u.resident = static_cast<int64_t>(i.resident_size);
        u.peak = static_cast<int64_t>(i.resident_size_max);
    }
#else
    if (FILE* f = std::fopen("/proc/self/status", "r")) {
        char l[256];
        long kb = 0, anon = -1, swap = 0;
        while (std::fgets(l, sizeof l, f)) {
            if (std::sscanf(l, "VmHWM: %ld", &kb) == 1) u.peak = static_cast<int64_t>(kb) * 1024;
            else if (std::sscanf(l, "VmRSS: %ld", &kb) == 1) u.resident = static_cast<int64_t>(kb) * 1024;
            else if (std::sscanf(l, "RssAnon: %ld", &kb) == 1) anon = kb;
            else if (std::sscanf(l, "VmSwap: %ld", &kb) == 1) { swap = kb; break; }
        }
        std::fclose(f);
        if (anon >= 0) u.own = static_cast<int64_t>(anon + swap) * 1024;
    }
#endif
    return u;
}

int64_t system_ram(int64_t* available) {
    if (available) *available = 0;
#if defined(_WIN32)
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    if (!GlobalMemoryStatusEx(&m)) return 0;
    if (available) *available = static_cast<int64_t>(m.ullAvailPhys);
    return static_cast<int64_t>(m.ullTotalPhys);
#elif defined(__APPLE__)
    int64_t v = 0;
    size_t n = sizeof v;
    return sysctlbyname("hw.memsize", &v, &n, nullptr, 0) == 0 ? v : 0;
#else
    int64_t total = 0;
    if (FILE* f = std::fopen("/proc/meminfo", "r")) {
        char l[256];
        long kb = 0;
        while (std::fgets(l, sizeof l, f)) {
            if (std::sscanf(l, "MemTotal: %ld", &kb) == 1) total = static_cast<int64_t>(kb) * 1024;
            else if (std::sscanf(l, "MemAvailable: %ld", &kb) == 1) { if (available) *available = static_cast<int64_t>(kb) * 1024; break; }
        }
        std::fclose(f);
    }
    return total;
#endif
}

void log(const char* when) {
    static std::once_flag once;
    std::call_once(once, [] {
        int64_t avail = 0;
        const int64_t ram = system_ram(&avail);
        std::fprintf(stderr, "[MEM] this machine: %d MB of RAM, %d MB available\n", mb(ram), mb(avail));
        const char* e = std::getenv("PSPRECOMP_MEM_LOG");
        const double every = e ? std::atof(e) : 0.0;
        if (every >= 0.1) std::thread([every] { for (;;) { std::this_thread::sleep_for(std::chrono::duration<double>(every)); print("timer"); } }).detach();
    });
    print(when);
}

}  // namespace psp_mem
