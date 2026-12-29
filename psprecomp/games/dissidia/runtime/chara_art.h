// games/dissidia/runtime/chara_art.h — the characters' half-body pictures (menu/jp/character_select/chara2) for the battle HUD's
// summon cards and KO band, read on a thread of their own: from the texture pack when it has the picture, else the disc's.
#pragma once
#include <memory>
#include <string>
#include <vector>
#include "gim_decode.h"

namespace dissidia {

struct CharaArt {
    std::vector<GimImage> mip;             // [0] the whole picture, each next one half as wide
    GimImage halo;                         // its outline, 64 wide and blurred (alpha only)
    float hx = 0.5f, hy = 0.3f, hs = 0.18f;   // the head's middle and height, in widths of the picture
    bool looks_right = false;
};
/// The picture of a character by file code ("gst120"), or nothing while it is read or when there is none. The first call starts the reading.
std::shared_ptr<const CharaArt> chara_art(const std::string& code);
/// Drops every picture (a battle's end).
void chara_art_clear();

}  // namespace dissidia
