// The rest of the game as test_hooks_io.cpp sees it: no xdelta mod, no DLC, no settings menu, no HD model options.
#pragma once
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

bool dissidia_in_battle_overlay() { return false; }
void psp_startup_mark(const char*) {}
void psp_io_readahead(std::vector<std::string>) {}
bool psp_adhoc_retail_configured() { return false; }
void psp_adhoc_set_retail_veto(const char* (*)()) {}
void psp_net_notice_set_y_fn(int (*)()) {}
void psp_settings_set_voice_hook(const PspVoiceHook&) {}
void psp_settings_set_texpack_hook(const PspTexPackHook&) {}
void psp_settings_add_mod_option(const PspModOption&) {}
bool psp_mod_option_on(const PspModOption&) { return false; }
void psp_model_lod_add(const std::string&) {}
void psp_model_lod_preload() {}
void psp_model_lod_set_enabled(bool) {}
void psp_model_lod_set_rays(bool) {}
void psp_draw_variant_add(const std::string&) {}
void psp_texpack_set_extra_dirs_provider(std::vector<std::string> (*)()) {}
void psp_texpack_start() {}
std::vector<PspTexPack> psp_texpacks_list(const std::string&) { return {}; }
std::string psp_texpacks_active_dir(const std::string&) { return ""; }
void dissidia_texpack_download_register(PspTexPackHook&) {}
void dissidia_texpack_autoupdate_start(std::string (*)()) {}
void dissidia_modzip_register_installers() {}
void dissidia_xdelta_register_installer() {}
void dissidia_dlc_register_installers() {}
void dissidia_transfer_register() {}
std::string dissidia_dlc_remap_ms(const std::string&) { return ""; }
void dissidia_player_models_register() {}
bool dissidia_player_models_on() { return false; }
std::set<std::string> dissidia_side_models(uint8_t*, uint32_t, bool) { return {}; }
bool dissidia_model_served_retail(uint8_t*, const std::string&) { return false; }
void dissidia_player_models_set_retail(const std::vector<dissidia::Override>&) {}
uint32_t dissidia_net_packs_biggest_obj() { return 0; }
bool dissidia_index_set_entry(uint8_t*, uint32_t, uint32_t, uint32_t) { return false; }
bool dissidia_xmod_folder_usable(const std::string&, bool) { return true; }
std::string dissidia_xmod_overlay_file(int) { return ""; }
std::string dissidia_xmod_package_tail() { return ""; }
std::string dissidia_xmod_usrdir_file(const std::string&) { return ""; }
void dissidia_xmod_tail_read(uint64_t, uint32_t, uint32_t) {}
uint8_t* dissidia_xmod_rdram() { return nullptr; }
