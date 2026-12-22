// modzip_import.h - Settings > Mods > Install Mod (folder / .zip): the install itself, without the settings menu (host-testable,
// tests/run_modzip_test.sh). See modzip_import.cpp.
#pragma once

#include <string>

namespace dissidia_modzip {

struct Result {
    bool ok = false;
    std::string text;   // "Installed <name> ..." or "Not installed: <why>"
    std::string name;   // the mod folder written (ok only)
};

// Installs the mod at `src` (a folder, or a .zip / .tar / .tar.gz) into <mods>/<name>/. Shapes: a mod folder (mod.json
// + install/), a loose-file tree (obj/, by_crc/, menu/ ...), a PACKAGE.BIN entries zip (<8 hex>.edat / .bin; only CRCs
// of `index_file` when readable). Nothing is written when refused. `progress` may be null.
Result install(const std::string& src, const std::string& mods, const std::string& index_file, void (*progress)(const std::string&) = nullptr);

}  // namespace dissidia_modzip
