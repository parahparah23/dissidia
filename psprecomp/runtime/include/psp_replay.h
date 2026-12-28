#pragma once
#include <chrono>
#include <cstdint>

struct GeTakeFrame;   // psp_ge_draw.h

// Frame replay: when which recording is on the screen. The game runs at its own 30 frames per second; each frame's
// display list is recorded once (psp_ge_draw.h) and the graphics card draws it again, blended between the game frame
// before and this one, for every picture until the next. A picture in between costs no game pass and no display list.
//
// A game frame that began at T is shown from T + delay on and reaches its own state 1/30 s later. The delay follows what
// the machine needs to have a recording ready in time. With vertical sync there is one picture per refresh, blended for
// the moment that refresh comes; without it one whenever the frame rate setting allows.
// Split screen: a game frame has one list per view (psp_split_set), all handed over with the same tick; it is shown once
// they are all recorded, every picture with all views at the same blend.
// PSPRECOMP_REPLAY=0: off. PSPRECOMP_REPLAY_LOG=1: a [REPLAY] line every 5 s.

// Any thread: the game leaves the pictures between its frames to the replay.
bool psp_replay_on();
// Game thread, before the frame end: from this frame on or off. fps: the frame rate setting, 0 = unlocked.
void psp_replay_set(bool on, int fps);

// Render thread.
// A list was recorded: when its frame was due to begin, how long that frame lasts, how long the recording took.
void psp_replay_add(const GeTakeFrame& f, std::chrono::steady_clock::time_point tick, double tick_ms, double list_ms);
bool psp_replay_showing();
double psp_replay_goal();                // pictures per second wanted: the frame rate setting, at most one per refresh
void psp_replay_run(bool before_list);   // shows what is due (before a list: also what falls due while it is processed)
std::chrono::steady_clock::time_point psp_replay_next();   // when to call it again
void psp_replay_stop();                  // the pictures come from the game's page flips again

// Game thread (psp_hle_display.cpp): the wait for the next frame, moved behind the display list. A game that hands a
// frame's list over after that wait lets it lie ready for most of a frame. Between defer(true) and defer(false),
// around the game's frame-end function, vblank waits only move the count on; the game module then hands the list over
// itself and makes the wait up (deferred_wait: nothing to do if there was none).
void psp_display_defer(bool on);
void psp_display_deferred_wait();
// The smaller step of the same kind: between lead(ms) and lead(0) a vblank wait returns that much before the vblank, so the page flip and the list
// come at an even pace and the list is drawn when the frame begins; deferred_wait then waits for the vblank itself.
void psp_display_lead(double ms);
double psp_display_wait_end_ms();    // when the game thread's last vblank wait returned (steady clock)
std::chrono::steady_clock::time_point psp_display_tick();   // when the frame now running was due to begin
double psp_display_tick_ms();        // how long it lasts: 1/30 s, and what psp_display_slip added
void psp_display_slip(double ms);    // the next frame begins this much later (a linked player's copy that runs ahead of the others slows down)

void psp_ctrl_note_pressed(uint32_t bits);   // render thread: buttons that went down (psp_hle_ctrl.cpp)
