// games/dissidia/runtime/scene_share.h - scene_net.h on the ad-hoc side channel of the running game (docs/multiplayer.md "NT scenes").
#pragma once
#include "nt_scenes.h"
#include "skin_share.h"

#include <set>

/// Network thread: a side channel message. True when it was one of ours.
bool dissidia_scene_side(const uint8_t mac[6], const uint8_t* data, size_t len);
/// The net_packs.cpp worker, as dissidia_skin_worker.
void dissidia_scene_worker(const std::vector<dissidia_skins::Mac>& group);
/// As the skins' of the same name (game thread), for the same match.
void dissidia_scene_match_reset(uint8_t* rdram);
bool dissidia_scene_match_wait(uint8_t* rdram, int member, const DissidiaSkinPick picks[2]);
void dissidia_scene_match_pump(uint8_t* rdram);

// ---- hooks_io.cpp ----
/// What this copy has of its own: models with NT's scenes ("obj/p_eht200_1p.gmo"), the .share file per fighter code, and the codes with a model of another mod.
/// on: the player's setting; can: files can be served at all.
struct DissidiaSceneOwn { bool on = false, can = false; std::set<std::string> models, blocked; std::map<std::string, std::string> shares; };
DissidiaSceneOwn dissidia_nt_scenes_own();
/// A fighter whose NT scenes every player of the match has. `rig` empty: this copy has them itself (or could not store them), nothing to store.
struct DissidiaSceneUse { std::string code; int frames = 0; uint32_t costumes = 0; std::map<std::string, std::string> models; std::string rig; dissidia::NtShots shots; };
void dissidia_nt_match_serve(uint8_t* rdram, const std::vector<DissidiaSceneUse>& uses);
void dissidia_nt_match_unserve(uint8_t* rdram);
/// Motion time up to which a side's intro goes on in this match, the same on every machine; 0: its scene is not agreed.
float dissidia_nt_agreed_until(uint8_t* rdram, uint32_t side);
