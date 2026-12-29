// games/dissidia/runtime/skin_share.h - skin_net.h on the ad-hoc side channel of the running game (docs/multiplayer.md "Skins").
#pragma once
#include "skin_net.h"

/// Network thread: a side channel message. True when it was one of ours.
bool dissidia_skin_side(const uint8_t mac[6], const uint8_t* data, size_t len);
/// The net_packs.cpp worker, about every 30 ms, with the players of this copy's group.
void dissidia_skin_worker(const std::vector<dissidia_skins::Mac>& group);

/// "eht200" of a fighter on the disc, "" = none; SHA-256. The worker's thread only.
std::string dissidia_skin_fighter_code(int fighter);
dissidia_skins::Sha dissidia_skin_sha256(const dissidia_skins::Bytes& b);

/// Every pump of a match's extras: true once this copy has been without another player for 10 s. (No clock from the start of the match: one that loads
/// longer than the others would drop what they agreed on.)
bool dissidia_match_left();

// ---- the skins of a match (docs/multiplayer.md "Skins"); game thread ----
struct DissidiaSkinPick { int fighter = 0, look = 0; };   // look: as in this player's own save; only added skins (from kFirstCostume) matter
/// A new setup exchange starts: whatever the last match used goes.
void dissidia_skin_match_reset(uint8_t* rdram);
/// Every frame of the setup exchange, `member` = own id in it (0 = the host). True: wait, the skins are not settled yet.
bool dissidia_skin_match_wait(uint8_t* rdram, int member, const DissidiaSkinPick picks[2]);
/// The look (and object id) of a player's fighter in this match when he picked an added skin: the agreed one, or 1 / -1 when it is not used.
int dissidia_skin_match_look(const uint8_t mac[6], int fighter);
int dissidia_skin_match_member_look(int member, int fighter, int* object_id);
/// Every pump: takes the skins out again after the match.
void dissidia_skin_match_pump(uint8_t* rdram);
