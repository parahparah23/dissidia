// psp_crashreport.cpp - see psp_crashreport.h
#include "psp_crashreport.h"

#include <SDL.h>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>
#include <chrono>
#include <vector>

#if !defined(_WIN32)
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#include <unwind.h>
#if defined(__linux__)
#include <sys/prctl.h>
#include <ucontext.h>
#endif
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <process.h>
#endif
#if defined(__ANDROID__)
#include "psp_android.h"
#endif

std::string psp_release_version();   // psp_ge_draw.cpp

namespace psp_crash {
namespace {

const char* kMarker = "running.marker";
Previous g_prev;
std::atomic<bool> g_tracking{false};
std::atomic<bool> g_bg{false};
std::time_t g_start = 0;
char g_crash_name[64] = {};   // crash-<start>.txt of this run (named at start: the signal handler formats as little as possible)
char g_version[64] = {};

long self_pid() {
#if defined(_WIN32)
    return long(_getpid());
#else
    return long(getpid());
#endif
}

std::string read_all(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::map<std::string, std::string> parse(const std::string& s) {
    std::map<std::string, std::string> m;
    std::istringstream is(s);
    std::string line;
    while (std::getline(is, line)) {
        const size_t eq = line.find('=');
        if (eq != std::string::npos) m[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return m;
}

// Another copy of this program still runs with that pid (two copies in one folder, or a second start while the first still shuts down).
bool other_copy_running(long pid) {
#if defined(__linux__)
    if (pid <= 0 || pid == self_pid()) return false;
    if (kill(pid_t(pid), 0) != 0 && errno != EPERM) return false;
    auto comm = [](const std::string& p) { std::string s = read_all(p); while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back(); return s; };
    const std::string theirs = comm("/proc/" + std::to_string(pid) + "/comm");
    return !theirs.empty() && theirs == comm("/proc/self/comm");   // a reused pid belongs to some other program
#else
    (void)pid;
    return false;
#endif
}

void write_marker() {
    if (!g_tracking.load()) return;
    const std::string tmp = std::string(kMarker) + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return;
        f << "pid=" << self_pid() << "\nstart=" << long(g_start) << "\nstate=" << (g_bg.load() ? "bg" : "fg")
          << "\nversion=" << g_version << "\ncrash_file=" << g_crash_name << "\n";
    }
    std::remove(kMarker);
    std::rename(tmp.c_str(), kMarker);
}

// The crash file says where it happened: thread, foreground / background, faulting pc and the call stack, each as
// <module>+0x<offset> (<symbol>+0x<offset>). Module names only, no paths (a path can hold the player's account name).
bool g_bt = true;
bool g_chain_guard = true;
std::atomic<bool> g_quitting{false};

const char* base_name(const char* p) {
    const char* b = p;
    for (; *p; ++p) if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

#if !defined(_WIN32)
void put(int fd, const char* b, int n) { if (n > 0) (void)!write(fd, b, size_t(n)); }

void put_addr(int fd, const char* label, uintptr_t a) {
    char b[640];
    Dl_info d{};
    int n;
    if (a && dladdr(reinterpret_cast<void*>(a), &d) && d.dli_fname) {
        n = std::snprintf(b, sizeof b, "%s %s+0x%llx", label, base_name(d.dli_fname), static_cast<unsigned long long>(a - uintptr_t(d.dli_fbase)));
        if (d.dli_sname && n > 0 && n < int(sizeof b))
            n += std::snprintf(b + n, sizeof b - size_t(n), " (%.400s+0x%llx)", d.dli_sname, static_cast<unsigned long long>(a - uintptr_t(d.dli_saddr)));
    } else
        n = std::snprintf(b, sizeof b, "%s 0x%llx", label, static_cast<unsigned long long>(a));
    if (n >= int(sizeof b)) n = int(sizeof b) - 1;
    put(fd, b, n);
    put(fd, "\n", 1);
}

struct Walk { int fd; int n; };
_Unwind_Reason_Code walk_frame(_Unwind_Context* c, void* arg) {
    Walk& w = *static_cast<Walk*>(arg);
    const uintptr_t ip = _Unwind_GetIP(c);
    if (!ip) return _URC_END_OF_STACK;
    char label[12];
    std::snprintf(label, sizeof label, "#%02d", w.n);
    put_addr(w.fd, label, ip);
    return ++w.n < 48 ? _URC_NO_REASON : _URC_END_OF_STACK;
}

// The faulting pc (and the caller's return address) from the signal's context first: right even when the unwinder cannot walk through the signal frame.
void put_where(int fd, void* uc) {
    char b[96];
    char thread[32] = {};
#if defined(__linux__)
    prctl(PR_GET_NAME, thread, 0, 0, 0);
#endif
    put(fd, b, std::snprintf(b, sizeof b, "thread=%s\nbackground=%d\nquitting=%d\n", thread, g_bg.load() ? 1 : 0, g_quitting.load() ? 1 : 0));
#if defined(__linux__) && defined(__aarch64__)
    if (uc) { const mcontext_t& m = static_cast<ucontext_t*>(uc)->uc_mcontext; put_addr(fd, "pc", uintptr_t(m.pc)); put_addr(fd, "lr", uintptr_t(m.regs[30])); }
#elif defined(__linux__) && defined(__x86_64__)
    if (uc) put_addr(fd, "pc", uintptr_t(static_cast<ucontext_t*>(uc)->uc_mcontext.gregs[REG_RIP]));
#else
    (void)uc;
#endif
    put(fd, "backtrace:\n", 11);
    Walk w{fd, 0};
    _Unwind_Backtrace(walk_frame, &w);
}

const char* sig_name(int s) {
    switch (s) {
    case SIGSEGV: return "SIGSEGV"; case SIGABRT: return "SIGABRT"; case SIGBUS: return "SIGBUS";
    case SIGFPE: return "SIGFPE"; case SIGILL: return "SIGILL"; default: return "signal";
    }
}
// Fatal signal: leave a small crash file (signal, fault address, where it happened), then let the default action finish the process.
// SA_RESETHAND restores the default first, so returning re-runs the fault (or the abort) and the system's own crash handling still happens.
struct sigaction g_old[NSIG];
bool g_have_old[NSIG];
std::atomic<bool> g_in_handler{false};
pthread_t g_handler_thread;
void crash_handler(int sig, siginfo_t* si, void* uc) {
    if (g_chain_guard && g_in_handler.exchange(true)) {   // reached again (a handler chain that leads back here, or a second thread): never write over the first report
        if (!pthread_equal(g_handler_thread, pthread_self())) sleep(5);   // another thread is writing it: give it time
        signal(sig, SIG_DFL);
        raise(sig);
        _exit(128 + sig);
    }
    g_handler_thread = pthread_self();
    char buf[512];
    const int fd = open(g_crash_name, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        const int n = std::snprintf(buf, sizeof buf, "signal=%d %s\nfault_address=%p\ntime=%ld\nstart=%ld\nversion=%s\n", sig, sig_name(sig),
                                    si ? si->si_addr : nullptr, long(std::time(nullptr)), long(g_start), g_version);
        if (n > 0) (void)!write(fd, buf, size_t(n));
        if (g_bt) put_where(fd, uc);
        close(fd);
    }
    // The process must end here, whatever the platform does with a returning handler (Android may not re-fault). First
    // let the previously installed handler (debuggerd, libsigchain) see the signal so the system keeps its tombstone;
    // then default action, re-raise, and as the last resort _exit.
    if (sig > 0 && sig < NSIG && g_have_old[sig]) {
        const struct sigaction& o = g_old[sig];
        if ((o.sa_flags & SA_SIGINFO) && o.sa_sigaction) o.sa_sigaction(sig, si, uc);
        else if (!(o.sa_flags & SA_SIGINFO) && o.sa_handler && o.sa_handler != SIG_DFL && o.sa_handler != SIG_IGN) o.sa_handler(sig);
    }
    signal(sig, SIG_DFL);
    raise(sig);
    _exit(128 + sig);
}
void install_crash_handler() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_NODEFER | SA_ONSTACK;   // (bionic gives every thread a signal stack: a stack overflow is reported too)
    sigemptyset(&sa.sa_mask);
    for (int s : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) {
        // Android can start the game again in the same process (the app reopened before the old process ended): our
        // handler is still installed then, and saving it as the "previous" one made it call itself over and over.
        struct sigaction cur;
        if (g_chain_guard && sigaction(s, nullptr, &cur) == 0 && (cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == crash_handler) continue;
        g_have_old[s] = sigaction(s, &sa, &g_old[s]) == 0;
    }
}
#else
// Windows: the same crash file from the unhandled-exception filter (and SIGABRT, which does not pass through it). The system's own crash handling runs afterwards.
int module_addr(char* b, int cap, const char* label, const void* a) {
    HMODULE m = nullptr;
    char path[MAX_PATH] = {};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(a), &m) && m && GetModuleFileNameA(m, path, MAX_PATH - 1))
        return std::snprintf(b, size_t(cap), "%s %s+0x%llx\n", label, base_name(path), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(a) - reinterpret_cast<uintptr_t>(m)));
    return std::snprintf(b, size_t(cap), "%s 0x%llx\n", label, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(a)));
}

void write_crash(unsigned code, const char* name, const void* fault, const void* pc) {
    static std::atomic<bool> done{false};
    if (done.exchange(true)) return;
    FILE* f = std::fopen(g_crash_name, "wb");
    if (!f) return;
    std::fprintf(f, "signal=%u %s\nfault_address=0x%llx\ntime=%lld\nstart=%lld\nversion=%s\n", code, name, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(fault)),
                 static_cast<long long>(std::time(nullptr)), static_cast<long long>(g_start), g_version);
    if (g_bt) {
        char b[MAX_PATH + 64];
        std::fprintf(f, "thread=%lu\nbackground=%d\nquitting=%d\n", static_cast<unsigned long>(GetCurrentThreadId()), g_bg.load() ? 1 : 0, g_quitting.load() ? 1 : 0);
        if (pc) { module_addr(b, int(sizeof b), "pc", pc); std::fputs(b, f); }
        std::fputs("backtrace:\n", f);
        void* bt[48];
        const unsigned k = CaptureStackBackTrace(0, 48, bt, nullptr);
        for (unsigned i = 0; i < k; ++i) {
            char label[12];
            std::snprintf(label, sizeof label, "#%02u", i);
            module_addr(b, int(sizeof b), label, bt[i]);
            std::fputs(b, f);
        }
    }
    std::fclose(f);
}

LPTOP_LEVEL_EXCEPTION_FILTER g_old_filter = nullptr;
LONG WINAPI crash_filter(EXCEPTION_POINTERS* x) {
    const EXCEPTION_RECORD* r = x ? x->ExceptionRecord : nullptr;
    const unsigned code = r ? unsigned(r->ExceptionCode) : 0u;
    const char* name = code == unsigned(EXCEPTION_ACCESS_VIOLATION) ? "ACCESS_VIOLATION" : code == unsigned(EXCEPTION_STACK_OVERFLOW) ? "STACK_OVERFLOW"
                     : code == unsigned(EXCEPTION_ILLEGAL_INSTRUCTION) ? "ILLEGAL_INSTRUCTION" : "exception";
    const void* fault = r && r->NumberParameters >= 2 ? reinterpret_cast<const void*>(r->ExceptionInformation[1]) : nullptr;   // access violation: the address touched
    write_crash(code, name, fault, r ? r->ExceptionAddress : nullptr);
    return g_old_filter ? g_old_filter(x) : EXCEPTION_CONTINUE_SEARCH;
}
void abort_handler(int sig) { write_crash(unsigned(sig), "SIGABRT", nullptr, nullptr); std::signal(SIGABRT, SIG_DFL); std::raise(SIGABRT); }
void install_crash_handler() {
    ULONG reserve = 32 * 1024;
    SetThreadStackGuarantee(&reserve);   // (this thread: room for the filter after a stack overflow)
    const LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(crash_filter);
    if (prev != crash_filter) g_old_filter = prev;
    std::signal(SIGABRT, abort_handler);
}
#endif

bool test_run() {
    const char* e = std::getenv("PSPRECOMP_CRASHPOPUP");
    if (e && e[0]) return e[0] == '0';
    const char* ns = std::getenv("PSPRECOMP_NO_SAVE");
    return ns && ns[0] && ns[0] != '0';   // the fast start / test harness: killed runs are normal there
}

}  // namespace

void begin() {
    g_start = std::time(nullptr);
    std::snprintf(g_crash_name, sizeof g_crash_name, "crash-%ld.txt", long(g_start));
    std::snprintf(g_version, sizeof g_version, "%s", psp_release_version().c_str());
    bool track = true;
    const std::string old = read_all(kMarker);
    if (!old.empty()) {
        const auto m = parse(old);
        auto get = [&](const char* k) { auto it = m.find(k); return it == m.end() ? std::string() : it->second; };
        const long pid = std::atol(get("pid").c_str());
        if (pid == self_pid()) {
            // the same process started itself again (exec restart): normal
        } else if (other_copy_running(pid)) {
            track = false;   // another copy owns the marker; this one stays out of it
            std::fprintf(stderr, "[CRASHREPORT] another copy (pid %ld) runs in this folder: not tracking this run\n", pid);
        } else {
            Previous p;
            p.start = std::time_t(std::atol(get("start").c_str()));
            const bool bg = get("state") == "bg";
            p.abnormal = true;
            p.reason = "no clean exit (killed, frozen or power loss)";
            p.detail = "previous_run_version=" + get("version") + "\nprevious_run_state=" + (bg ? "background" : "foreground");
            const std::string cf = get("crash_file");   // a crash file the handler wrote during that run
            if (!cf.empty()) {
                const std::string c = read_all(cf);
                if (!c.empty() || (!cf.empty() && std::ifstream(cf).good())) {   // an empty file still means the handler started (it was cut short)
                    const auto cm = parse(c);
                    auto sg = cm.find("signal");
                    p.crash_file = cf;
                    std::string sn = sg == cm.end() ? std::string("fatal signal") : sg->second;
                    if (const size_t sp = sn.find(' '); sp != std::string::npos) sn = sn.substr(sp + 1);   // "11 SIGSEGV" -> "SIGSEGV"
                    p.reason = "crash (" + sn + ")";
                    p.detail += "\ncrash_file=" + cf;
                }
            }
#if defined(__ANDROID__)
            {   // Android ends background apps by itself; only its own crash verdicts (or a kill while playing) count there
                const std::string ex = psp_android_last_exit();
                if (!ex.empty() && !p.crash_file.empty()) {
                    p.detail += "\nandroid_exit_reason(ignored, our crash file wins)=" + ex;   // a force-stop after the crash must not hide it
                } else if (!ex.empty()) {
                    std::vector<std::string> f;
                    std::istringstream is(ex);
                    std::string t;
                    while (std::getline(is, t, '|')) f.push_back(t);
                    f.resize(4);
                    const int r = std::atoi(f[0].c_str());
                    p.detail += "\nandroid_exit_reason=" + f[1] + (f[2].empty() ? std::string() : " (" + f[2] + ")");
                    const bool crash = r == 4 || r == 5 || r == 6 || r == 7;
                    const bool benign = r == 1 || r == 8 || r == 10 || r == 11 || r == 15 || r == 16;
                    if (crash) p.reason = "Android: " + f[1];
                    else if (benign) p.abnormal = false;
                    else if (bg && p.crash_file.empty()) p.abnormal = false;   // ended in the background (low memory, freezer, ...): not something the player saw
                    else if (!bg) p.reason = "ended while playing (Android: " + f[1] + ")";
                } else if (bg && p.crash_file.empty()) {
                    p.abnormal = false;
                }
            }
#endif
            std::string d = p.detail;
            for (char& c : d) if (c == '\n') c = ' ';
            std::fprintf(stderr, "[CRASHREPORT] previous run: %s: %s (%s)\n", p.abnormal ? "ended abnormally" : "not a crash", p.reason.c_str(), d.c_str());
            g_prev = p;
        }
    }
    if (track) {
        g_tracking = true;
        write_marker();
        std::atexit(mark_clean_exit);
        g_bt = std::getenv("PSPRECOMP_CRASHBT_OLD") == nullptr;
        g_chain_guard = std::getenv("PSPRECOMP_CRASHCHAIN_OLD") == nullptr;
        install_crash_handler();
        if (std::getenv("PSPRECOMP_TEST_CRASH_TWICE")) install_crash_handler();   // test switch: the second start in one process
        // test switch: PSPRECOMP_TEST_CRASH=<seconds> makes this run segfault after that many seconds (=abort: SIGABRT)
        if (const char* tc = std::getenv("PSPRECOMP_TEST_CRASH"); tc && std::atoi(tc) > 0) {
            const int sec = std::atoi(tc);
            const bool ab = std::strstr(tc, "abort") != nullptr;
            std::thread([sec, ab] {
                std::this_thread::sleep_for(std::chrono::seconds(sec));
                std::fprintf(stderr, "[CRASHREPORT] PSPRECOMP_TEST_CRASH: crashing now\n");
                if (ab) std::abort();
                *static_cast<volatile int*>(nullptr) = 1;
            }).detach();
        }
    }
}

const Previous& previous() { return g_prev; }

void mark_clean_exit() {
    g_quitting = true;
    if (!g_tracking.exchange(false)) return;
    std::remove(kMarker);
}

void set_background(bool bg) {
    if (g_bg.exchange(bg) == bg) return;
    write_marker();
}

void install_event_watch() {
    static bool done = false;
    if (done) return;
    done = true;
    SDL_AddEventWatch([](void*, SDL_Event* ev) -> int {
        switch (ev->type) {
        case SDL_APP_WILLENTERBACKGROUND: case SDL_APP_DIDENTERBACKGROUND: set_background(true); break;
        case SDL_APP_WILLENTERFOREGROUND: case SDL_APP_DIDENTERFOREGROUND: set_background(false); break;
        default: break;
        }
        return 1;
    }, nullptr);
}

bool popup_wanted() { return g_prev.abnormal && !test_run(); }

}  // namespace psp_crash
