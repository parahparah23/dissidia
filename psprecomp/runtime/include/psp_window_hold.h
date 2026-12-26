#pragma once
#include <chrono>
struct SDL_Window;

// Windows runs a message loop of its own while the title bar, the border or the window's menu is held: SDL_PollEvent
// comes back only when it is let go. `round` (one round of the main loop, without reading events, ending at the given time)
// is called from inside that loop, so the game goes on. Nothing to do on other systems.
void psp_window_hold_install(SDL_Window* w, void (*round)(std::chrono::steady_clock::time_point end));
