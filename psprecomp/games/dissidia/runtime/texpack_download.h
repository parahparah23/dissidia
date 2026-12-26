// games/dissidia/runtime/texpack_download.h — Settings > Graphics > Download Dissidia Recomp HD (texpack_download.cpp).
#pragma once
#include "psp_settings.h"

#include <string>

// Fills the hook's download fields: the game's own pack (id recomp-hd), downloaded from GitHub and installed when it is missing.
void dissidia_texpack_download_register(PspTexPackHook& hook);

// Starts a background check (at most every 6 h, PSPRECOMP_NO_TEXUPDATE=1 turns it off) that updates an installed
// recomp-hd pack from github.com/schindlershadow/dissidia-hd-textures: it reads hashes.txt (<id> <fnv1a64 of the PNG>)
// and downloads only textures whose hash differs. The game uses them right away (psp_texpack_files_changed). Nothing is
// downloaded on a connection Android calls metered.
void dissidia_texpack_autoupdate_start(std::string (*mods_dir)());
