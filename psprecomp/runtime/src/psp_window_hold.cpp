#include "psp_window_hold.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <SDL.h>
#include <SDL_syswm.h>

namespace {
constexpr UINT_PTR kTimer = 0x5053;
WNDPROC g_sdl_proc = nullptr;
void (*g_round)(std::chrono::steady_clock::time_point) = nullptr;
bool g_inside = false;

LRESULT CALLBACK hold_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ENTERSIZEMOVE:
    case WM_ENTERMENULOOP:
        SetTimer(h, kTimer, USER_TIMER_MINIMUM, nullptr);
        break;
    case WM_EXITSIZEMOVE:
    case WM_EXITMENULOOP:
        KillTimer(h, kTimer);
        break;
    case WM_NCLBUTTONDOWN:
        // After a press on the title bar Windows waits up to half a second for the mouse to move before it starts its loop.
        if (wp == HTCAPTION) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(h, &p);
            PostMessageW(h, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
        }
        break;
    case WM_TIMER:
        if (wp != kTimer) break;
        if (g_inside) return 0;
        g_inside = true;
        {   // The timer comes every 10-16 ms. Stay for that time unless the mouse has something for the loop.
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(12);
            do g_round(end);
            while (std::chrono::steady_clock::now() < end && !HIWORD(GetQueueStatus(QS_INPUT | QS_POSTMESSAGE | QS_SENDMESSAGE)));
        }
        g_inside = false;
        return 0;
    default:
        break;
    }
    return CallWindowProcW(g_sdl_proc, h, msg, wp, lp);
}
}  // namespace

void psp_window_hold_install(SDL_Window* w, void (*round)(std::chrono::steady_clock::time_point)) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!w || !round || !SDL_GetWindowWMInfo(w, &info) || info.subsystem != SDL_SYSWM_WINDOWS) return;
    g_round = round;
    g_sdl_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(info.info.win.window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hold_proc)));
}

#else

void psp_window_hold_install(SDL_Window*, void (*)(std::chrono::steady_clock::time_point)) {}

#endif
