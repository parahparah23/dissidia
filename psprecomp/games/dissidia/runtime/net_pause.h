// net_pause.h - pause on disconnect (online battles), see net_pause.cpp.
#pragma once
#include <cstdint>

// A lock-step frame cannot be delivered because another player's input is missing; call on EVERY held frame instead of
// an own time-out. `silent_us` = how long (pad link: since anything came from the peer). true = keep holding (countdown
// after ~2 s); false = timed out, end the battle as for a lost peer. `who` = missing player's name (nullptr / "" =
// "another player"). Safe from any lock-step path.
bool dissidia_net_pause_on_loss(uint32_t frame, int64_t silent_us, const char* who = nullptr);
// A frame was delivered (the link is alive): ends an open pause ("connection restored", the match goes on at that frame); also detects a new battle.
void dissidia_net_pause_frame(uint32_t frame);
bool dissidia_net_pause_active();        // a pause (countdown) is showing
int64_t dissidia_net_pause_timeout_us(); // the time-out (0 = wait for ever)
