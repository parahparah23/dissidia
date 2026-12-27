#pragma once
// Finding the headset software (the OpenXR runtime) without the OpenXR loader library: a PC may not have one, Windows never does by itself.
// The system names the active runtime's manifest, a small JSON file, and that names the runtime's library. docs/VR.md "PC".
#include <algorithm>
#include <string>
#include <vector>

namespace psp_xr {
/// The string value of `key` in a JSON text, escapes undone; empty when it is not there. shortcut: the first such key at any depth, which is enough for a runtime manifest.
inline std::string manifest_value(const std::string& json, const std::string& key) {
    for (size_t at = 0; (at = json.find("\"" + key + "\"", at)) != std::string::npos; at++) {
        size_t i = json.find_first_not_of(" \t\r\n", at + key.size() + 2);
        if (i == std::string::npos || json[i] != ':') continue;
        i = json.find_first_not_of(" \t\r\n", i + 1);
        if (i == std::string::npos || json[i] != '"') continue;
        std::string v;
        for (i++; i < json.size() && json[i] != '"'; i++) { if (json[i] == '\\' && i + 1 < json.size()) i++; v += json[i]; }
        return i < json.size() ? v : std::string();
    }
    return {};
}
/// The library to open for a manifest at `path`: a full path as it is, one with a folder in it from the manifest's own folder, a bare name for the system to find.
inline std::string manifest_library(const std::string& json, const std::string& path) {
    const std::string lib = manifest_value(json, "library_path");
    const bool full = !lib.empty() && (lib[0] == '/' || lib[0] == '\\' || (lib.size() > 1 && lib[1] == ':'));
    if (full || lib.find_first_of("/\\") == std::string::npos) return lib;
    const size_t dir = path.find_last_of("/\\");
    return dir == std::string::npos ? lib : path.substr(0, dir + 1) + lib;
}
/// SteamVR starts by itself when a program opens it: it is only asked for a headset while it runs.
inline bool manifest_steamvr(const std::string& json) { return json.find("\"VALVE_runtime_is_steamvr\"") != std::string::npos; }
/// Linux: where the active runtime's manifest may be, best first. Any argument may be null (the variables XR_RUNTIME_JSON, XDG_CONFIG_HOME, HOME, XDG_CONFIG_DIRS).
inline std::vector<std::string> manifest_places(const char* own, const char* config, const char* home, const char* dirs) {
    if (own && own[0]) return {own};
    std::vector<std::string> base, out;
    if (config && config[0]) base.push_back(config); else if (home && home[0]) base.push_back(std::string(home) + "/.config");
    const std::string d = dirs && dirs[0] ? dirs : "/etc/xdg";
    for (size_t a = 0; a <= d.size();) { const size_t b = std::min(d.find(':', a), d.size()); if (b > a) base.push_back(d.substr(a, b - a)); a = b + 1; }
    base.push_back("/etc");
    for (const std::string& b : base) for (const char* f : {"/openxr/1/active_runtime.x86_64.json", "/openxr/1/active_runtime.json"}) out.push_back(b + f);
    return out;
}
}  // namespace psp_xr
