#pragma once
// Counts changes of the process environment made while the game runs (psp_env_win.cpp remembers getenv's answers and
// drops them when this moves). Call psp_env_changed() after every _putenv_s.
#include <atomic>
inline std::atomic<unsigned> g_psp_env_gen{1};
inline void psp_env_changed() { g_psp_env_gen.fetch_add(1, std::memory_order_release); }
