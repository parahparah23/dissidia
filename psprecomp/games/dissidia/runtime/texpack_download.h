// games/dissidia/runtime/texpack_download.h — Settings > Graphics > Download Dissidia Recomp HD (texpack_download.cpp).
#pragma once
#include "psp_settings.h"

#include <string>

// Fills the hook's download fields: the game's own pack (id recomp-hd), downloaded from GitHub and installed when it is missing.
void dissidia_texpack_download_register(PspTexPackHook& hook);

// Starts a background check (at most every 6 h, PSPRECOMP_NO_TEXUPDATE=1 turns it off) that brings an installed
// recomp-hd pack up to date with github.com/schindlershadow/dissidia-hd-textures: reads the repo's hashes.txt (<id>
// <fnv1a64 of the PNG>) and downloads only the textures whose hash differs from the installed file.
void dissidia_texpack_autoupdate_start(std::string (*mods_dir)());
