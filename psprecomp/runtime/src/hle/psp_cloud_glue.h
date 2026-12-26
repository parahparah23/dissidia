// The few calls the runtime makes into cloud sync (psp_cloud_service): boot it with the game's folders, keep a sync and
// the game's save dialogs apart, push after a save, hand Settings > Saves its folders and hooks, shut down.
// PSPRECOMP_CLOUD=0 switches all of it off (nothing is read, started or contacted).
#pragma once

#include "psp_saves_page.h"

#include <string>

// (psp_cloud_glue_boot / psp_cloud_glue_shutdown are declared in the public include/hle/psp_cloud_boot.h, which main.cpp uses.)
#include "hle/psp_cloud_boot.h"
// Around each step of a save dialog that touches the save files. begin() never waits: false = ask again at the next poll,
// because a sync is touching the files at this moment or, for a dialog that has done nothing yet (`fresh`), because the
// start-up sync or one asked for by hand is still running (for 20 s at most). true = end() must follow.
bool psp_cloud_glue_dialog_begin(bool fresh);
void psp_cloud_glue_dialog_end();
void psp_cloud_glue_slot_used(const std::string& save_dir);   // the game loaded or wrote this save folder ("ULUS10566GameData00")
void psp_cloud_glue_after_save();
// Settings > Saves: the game's folders (known after boot; saves_root is empty before) and, when cloud sync runs, its hooks.
psp_saves::Env psp_cloud_glue_saves_env();
