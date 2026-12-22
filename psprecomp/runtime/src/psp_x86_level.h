// x86-64-v3 hand-over (Linux and Windows baseline binaries): check the CPU without running any AVX instruction and
// start the sibling psprecomp_runtime.v3[.exe] if possible; any problem (or PSPRECOMP_NO_V3=1) continues as the
// baseline. The v3 build is bit-identical in
// results (-ffp-contract=off), only faster.
#pragma once
#if defined(__x86_64__) && !defined(__ANDROID__) && (defined(__linux__) || defined(_WIN32))
#include <SDL.h>
#include <cpuid.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#include <limits.h>
#endif

static bool psp_cpu_has_v3() {
    unsigned a, b, c, d;
    if (!__get_cpuid(1, &a, &b, &c, &d)) return false;
    const bool osxsave = c & (1u << 27), avx = c & (1u << 28), fma = c & (1u << 12), f16c = c & (1u << 29), movbe = c & (1u << 22);
    if (!(osxsave && avx && fma && f16c && movbe)) return false;
    unsigned xlo, xhi;
    __asm__ volatile("xgetbv" : "=a"(xlo), "=d"(xhi) : "c"(0));
    if ((xlo & 6) != 6) return false;                       // OS saves XMM + YMM state
    if (__get_cpuid_max(0, nullptr) < 7) return false;
    __cpuid_count(7, 0, a, b, c, d);
    const bool avx2 = b & (1u << 5), bmi1 = b & (1u << 3), bmi2 = b & (1u << 8);
    // __get_cpuid, not the __cpuid macro: on Windows <windows.h> pulls in <intrin.h>, whose __cpuid(int[4], int)
    // replaces cpuid.h's 5-argument macro (v0.1.34 Windows update: "no matching function for call to '__cpuid'").
    if (!__get_cpuid(0x80000001, &a, &b, &c, &d)) return false;
    return avx2 && bmi1 && bmi2 && (c & (1u << 5));         // LZCNT (ABM)
}

#ifdef PSPRECOMP_X86_V3
// A v3 build (the only build of a PC install made on a v3 CPU, psp_build.py) copied to an older PC: say so instead of dying on an illegal
// instruction. The check itself uses cpuid only; the launchers (run.sh, the setup program) also compare build/x86_level.txt with the CPU
// before the game starts, which catches it earlier when the compiler already put AVX code into start-up code.
static void psp_v3_cpu_too_old() {
    const char* msg = "This copy of the game was built for newer processors (x86-64-v3: AVX2) and cannot run on this PC's CPU.\n"
                      "It looks like the game folder was copied from another PC. Use the installer's Rebuild / Update (or run psp_build.py) on this PC "
                      "to build the game for this CPU.";
    std::fprintf(stderr, "[RT] FATAL: %s\n", msg);
    std::fflush(stderr);
    if (!std::getenv("PSPRECOMP_NO_SAVE")) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Dissidia: rebuild needed", msg, nullptr);
    std::_Exit(3);
}
#endif

#ifdef _WIN32
// Windows has no exec(): start the v3 exe with the same command line and working directory, wait, return its exit code. A job object
// (kill-on-close) makes the child die with this process, so closing / killing the baseline never leaves a game running. Returns only
// when the hand-over did not happen (then main() continues as baseline).
static const char* psp_try_run_v3_win() {
    const char* nov3 = std::getenv("PSPRECOMP_NO_V3");
    if (nov3 && nov3[0] == '1') return "PSPRECOMP_NO_V3=1";
    if (std::getenv("PSPRECOMP_V3_EXECED")) return "already handed over once";
    if (!psp_cpu_has_v3()) return "CPU lacks x86-64-v3";
    wchar_t self[32768];
    DWORD n = GetModuleFileNameW(nullptr, self, 32768);
    if (n == 0 || n >= 32768) return "cannot resolve own path";
    std::wstring v3(self, n);
    if (v3.size() > 4 && (v3.compare(v3.size() - 4, 4, L".exe") == 0 || v3.compare(v3.size() - 4, 4, L".EXE") == 0)) v3.resize(v3.size() - 4);
    v3 += L".v3.exe";
    DWORD attr = GetFileAttributesW(v3.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return "no psprecomp_runtime.v3.exe";
    const wchar_t* cl = GetCommandLineW();
    std::wstring cmd(cl ? cl : L"");
    SetEnvironmentVariableW(L"PSPRECOMP_V3_EXECED", L"1");
    STARTUPINFOW si;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    // Hand our std handles to the child (#189 report): the launcher (psprecomp/setup/proc.cpp spawn_detached) points stdout/stderr at
    // last_run.log and has no console; without STARTF_USESTDHANDLES the v3 child got no stderr, so the log held only our one line above.
    {
        HANDLE hin = GetStdHandle(STD_INPUT_HANDLE), hout = GetStdHandle(STD_OUTPUT_HANDLE), herr = GetStdHandle(STD_ERROR_HANDLE);
        auto ok = [](HANDLE h) { return h && h != INVALID_HANDLE_VALUE && SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT); };
        if (ok(hout) || ok(herr)) {
            si.dwFlags = STARTF_USESTDHANDLES;
            si.hStdInput = ok(hin) ? hin : INVALID_HANDLE_VALUE;
            si.hStdOutput = ok(hout) ? hout : INVALID_HANDLE_VALUE;
            si.hStdError = ok(herr) ? herr : INVALID_HANDLE_VALUE;
        }
    }
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof pi);
    if (!CreateProcessW(v3.c_str(), &cmd[0], nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        SetEnvironmentVariableW(L"PSPRECOMP_V3_EXECED", nullptr);
        return "CreateProcess of .v3.exe failed";
    }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
        ZeroMemory(&li, sizeof li);
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li) || !AssignProcessToJobObject(job, pi.hProcess)) {
            CloseHandle(job);   // best effort only (an older Windows without nested jobs): the child just is not tied to us
            job = nullptr;
        }
    }
    std::fprintf(stderr, "[RT] x86 level: baseline, CPU supports v3 -> started psprecomp_runtime.v3.exe\n");
    std::fflush(stderr);
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (job) CloseHandle(job);
    ExitProcess(code);
    return nullptr;
}
static void psp_try_exec_v3(char**) {
#ifdef PSPRECOMP_X86_V3
    if (!psp_cpu_has_v3()) psp_v3_cpu_too_old();
    std::fprintf(stderr, "[RT] x86 level: v3 binary\n");
#else
    const char* why = psp_try_run_v3_win();
    std::fprintf(stderr, "[RT] x86 level: baseline (%s)\n", why ? why : "?");
#endif
}
#else
static void psp_try_exec_v3(char** argv) {
#ifdef PSPRECOMP_X86_V3
    (void)argv;
    if (!psp_cpu_has_v3()) psp_v3_cpu_too_old();
    std::fprintf(stderr, "[RT] x86 level: v3 binary\n");
#else
    const char* why = nullptr;
    const char* nov3 = std::getenv("PSPRECOMP_NO_V3");
    if (nov3 && nov3[0] == '1') why = "PSPRECOMP_NO_V3=1";
    else if (std::getenv("PSPRECOMP_V3_EXECED")) why = "already exec'd once";
    else if (!psp_cpu_has_v3()) why = "CPU lacks x86-64-v3";
    else {
        char self[PATH_MAX];
        ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 4);
        if (n > 0) {
            self[n] = 0;
            std::string v3 = std::string(self) + ".v3";
            if (access(v3.c_str(), X_OK) == 0) {
                setenv("PSPRECOMP_V3_EXECED", "1", 1);
                std::fprintf(stderr, "[RT] x86 level: baseline, CPU supports v3 -> exec %s\n", v3.c_str());
                std::fflush(stderr);
                execv(v3.c_str(), argv);
                unsetenv("PSPRECOMP_V3_EXECED");
                why = "exec of .v3 failed";
            } else why = "no executable psprecomp_runtime.v3";
        } else why = "cannot resolve own path";
    }
    std::fprintf(stderr, "[RT] x86 level: baseline (%s)\n", why ? why : "?");
#endif
}
#endif
#define PSP_HAVE_V3_HANDOVER 1
#endif
