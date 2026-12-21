// net_pause.h - pause on disconnect (online battles), see net_pause.cpp.
#pragma once
#include <cstdint>

// A lock-step frame cannot be delivered because input from another player is missing. `silent_us` = how long that has
// lasted without the missing input (or, for a pad link, how long nothing at all came from the peer). Safe to call from
// any lock-step path (tag / team / FFA lock-step, the 1v1 pad link, the rollback frame): it only keeps its own state,
// nothing of the link.
bool dissidia_net_pause_on_loss(uint32_t frame, int64_t silent_us, const char* who = nullptr);
// A frame was delivered (the link is alive): ends an open pause ("connection restored", the match goes on at that frame); also detects a new battle.
void dissidia_net_pause_frame(uint32_t frame);
bool dissidia_net_pause_active();        // a pause (countdown) is showing
int64_t dissidia_net_pause_timeout_us(); // the time-out (0 = wait for ever)
