// watch.h: Watch mode (watch.cpp)
#pragma once
#include <cstdint>
#include "psp_runtime.h"
#include "recomp.h"

bool dissidia_watch_file_on();                // PSPRECOMP_WATCH_FILE: the title's way out starts this match
bool dissidia_watch_active();                 // a watched match is being loaded or shown: the battle is nobody's own (spectate.cpp does not publish it)
bool dissidia_watch_frozen();                 // paused by the viewer: the game's time step is 0 (framerate.cpp)
void dissidia_watch_frame(uint8_t* rdram, recomp_context* ctx);    // every battle frame, game thread (spectate.cpp)
uint32_t dissidia_watch_pad(uint32_t raw);    // the pad filter (framerate.cpp): the viewer's controls
void dissidia_watch_note_sound(uint32_t kind, uint32_t cue);                           // the game asked for a sound (spectate.cpp's hook): 1 effect, 2 voice
uint32_t dissidia_watch_note_bgm(uint32_t a0, uint32_t id, uint32_t a2, uint32_t a3);  // ... starts a track -> the track to start

bool dissidia_watch_test_on();                // PSPRECOMP_TEST_FAST_WATCH
bool dissidia_watch_test_open();              // ... one more match is to be chosen: the menu opens the Watch screen by itself (true once per match)
bool dissidia_watch_test_fight();             // ... that one is a normal fight, not a match

// The start menu's "Watch" screen (menu_settings.cpp): open, then once per tick: 0 = stays open, 1 = a match is ready (the menu leaves), 2 = closed
void dissidia_watch_open(bool back = false);
bool dissidia_watch_reopen();                 // true once after a match was left: the list opens again (open(true))
bool dissidia_watch_screen_active();
int dissidia_watch_screen_frame(uint8_t* rdram, recomp_context* ctx);
bool dissidia_watch_launch(uint8_t* rdram, recomp_context* ctx);   // starts the chosen match's battle, in the start menu's place
