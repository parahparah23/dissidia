#pragma once
#include <chrono>

// Waits that keep their time. The C++ library of the Windows release toolchain counts in whole milliseconds: sleep_for
// and sleep_until round up (a frame started 1.2 ms late on average), and the last part of a condition_variable::wait_for
// becomes a loop of 0 ms waits (the main loop's 1 ms wait kept a whole core busy).

void psp_sleep_until(std::chrono::steady_clock::time_point t);
template <class Rep, class Period>
inline void psp_sleep_for(std::chrono::duration<Rep, Period> d) {
    psp_sleep_until(std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(d));
}

// The main thread's idle wait. It ends at `until`, on psp_main_wake() (from any thread; a wake with nobody waiting is
// kept for the next wait) or, on Windows, when the window has an event to read.
void psp_main_wait(std::chrono::steady_clock::time_point until);
void psp_main_wake();

// When the game reads the controllers next (its frame starts then). Devices are only read when the main thread pumps
// SDL, so it does that just before.
void psp_next_input_at(std::chrono::steady_clock::time_point t);
std::chrono::steady_clock::time_point psp_next_input_time();
