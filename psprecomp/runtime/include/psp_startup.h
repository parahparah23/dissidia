// Start-up timeline: "[STARTUP] <ms since the process started> ms (+<since the last mark>) <what>" lines in the log, so
// a slow start can be read from last_run.log. The first mark also says how long the process lived before main().
// PSPRECOMP_STARTUP_LOG=0 turns the lines off.
#pragma once
void psp_startup_mark(const char* what);

// The first frames of the game are black and the start-up splash covers them: while this is on they do not wait for
// their vblank (hle/psp_hle_display.cpp). On from module_start until the game draws its first picture.
void psp_display_boot_hurry(bool on);
