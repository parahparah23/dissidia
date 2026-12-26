// SPDX-License-Identifier: GPL-2.0-or-later
// Finds Lossless.dll and looks whether its 32 LSFG 4.0 compute programs are the set LSFG4-VK accepts. The file is read as
// data and is untrusted: every offset is checked against the bytes that are there. Our own reader: this is linked into the
// game, LSFG4-VK (GPL-3.0-only) never is.
#include "lossless_find.h"

#include "../src/hle/psp_cloudsync.h"

#include <cstdint>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

using Bytes = psp_cloud::Bytes;
constexpr uint64_t kMaxFile = 64 * 1024 * 1024;   // also LSFG4-VK's limit
constexpr size_t kMaxLibraries = 16;              // Steam folders looked at, over all roots
constexpr const char* kShaders = "3514a3db9af6e18275760fe150423f190913782445cc13e6cbba9498de359805";
constexpr const char* kBroken = "Lossless.dll cannot be read";

void need(bool ok) { if (!ok) throw std::runtime_error(kBroken); }

struct Pe {
    const Bytes& d;
    uint32_t res_rva = 0;
    size_t res = 0, res_size = 0;   // the resource table in the file

    bool has(size_t at, size_t n) const { return at <= d.size() && n <= d.size() - at; }
    uint32_t u16(size_t at) const { need(has(at, 2)); return d[at] | uint32_t(d[at + 1]) << 8; }
    uint32_t u32(size_t at) const { need(has(at, 4)); return u16(at) | u16(at + 2) << 16; }

    explicit Pe(const Bytes& bytes) : d(bytes) {
        need(u16(0) == 0x5a4d);
        const size_t pe = u32(60);
        need(has(pe, 24) && u32(pe) == 0x4550 && u16(pe + 24) == 0x20b);
        const uint32_t sections = u16(pe + 6), optional = u16(pe + 20);
        need(sections <= 96 && optional >= 136);
        res_rva = u32(pe + 24 + 128);
        res_size = u32(pe + 24 + 132);
        for (uint32_t i = 0; i < sections; i++) {
            const size_t s = pe + 24 + optional + 40 * size_t(i);
            const uint32_t va = u32(s + 12), length = u32(s + 16), raw = u32(s + 20);
            if (!res_rva || res_rva < va || res_rva - va >= length) continue;
            need(has(raw, length) && res_size <= length - (res_rva - va));
            res = raw + (res_rva - va);
            return;
        }
        need(false);
    }

    // The entry `id` of the directory at `dir` (offsets are from the start of the table); -1: not there.
    int64_t find(size_t dir, uint32_t id) const {
        need(dir <= res_size && res_size - dir >= 16);
        const uint32_t count = u16(res + dir + 12) + u16(res + dir + 14);
        need(count <= 4096 && 8 * size_t(count) <= res_size - dir - 16);
        for (uint32_t i = 0; i < count; i++)
            if (u32(res + dir + 16 + 8 * size_t(i)) == id) return u32(res + dir + 20 + 8 * size_t(i));
        return -1;
    }

    // Offset and length of the data of resource {type, id}, first language unless `language` is given; false: not there.
    bool data(uint32_t type, uint32_t id, int language, size_t* at, size_t* n) const {
        int64_t v = find(0, type);
        if (v < 0 || !(v & 0x80000000)) return false;
        v = find(size_t(v & 0x7fffffff), id);
        if (v < 0 || !(v & 0x80000000)) return false;
        const size_t dir = size_t(v & 0x7fffffff);
        if (language < 0) {
            need(dir <= res_size && res_size - dir >= 24 && u16(res + dir + 12) + u16(res + dir + 14) > 0);
            v = u32(res + dir + 20);
        } else v = find(dir, uint32_t(language));
        if (v < 0 || (v & 0x80000000)) return false;
        need(size_t(v) <= res_size && res_size - size_t(v) >= 16);
        const uint32_t rva = u32(res + size_t(v)), length = u32(res + size_t(v) + 4);
        need(rva >= res_rva && rva - res_rva <= res_size && length <= res_size - (rva - res_rva));
        *at = res + (rva - res_rva);
        *n = length;
        return true;
    }
};

std::string file_version(const Pe& pe) {
    size_t at, n;
    if (!pe.data(16 /* RT_VERSION */, 1, -1, &at, &n)) return "";
    for (size_t i = 0; i + 16 <= n; i += 4) {
        if (pe.u32(at + i) != 0xfeef04bd) continue;
        const uint32_t hi = pe.u32(at + i + 8), lo = pe.u32(at + i + 12);
        return std::to_string(hi >> 16) + "." + std::to_string(hi & 0xffff) + "." + std::to_string(lo >> 16) + "." + std::to_string(lo & 0xffff);
    }
    return "";
}

Lossless check(const fs::path& path) {
    Lossless l;
    l.dll = path.u8string();
    try {
        std::error_code ec;
        const uint64_t size = fs::is_regular_file(path, ec) ? fs::file_size(path, ec) : 0;
        need(!ec && size > 0 && size <= kMaxFile);
        Bytes bytes(static_cast<size_t>(size), 0);
        std::ifstream in(path, std::ios::binary);
        need(bool(in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))));
        const Pe pe(bytes);
        l.version = file_version(pe);
        // RT_RCDATA 401..432, US English; the hash is over each program's length (32 bit little endian) and bytes.
        Bytes programs;
        for (uint32_t id = 401; id <= 432; id++) {
            size_t at, n;
            if (!pe.data(10, id, 1033, &at, &n)) {
                l.why = id == 401 ? "Lossless Scaling 3.3 or newer is needed" : "This version of Lossless Scaling is not supported yet";
                return l;
            }
            need(n <= 1024 * 1024);
            for (int k = 0; k < 4; k++) programs.push_back(uint8_t(n >> (8 * k)));
            programs.insert(programs.end(), bytes.begin() + at, bytes.begin() + at + n);
        }
        l.ok = psp_cloud::sha256_hex(programs) == (psp_lossless_test_shaders.empty() ? kShaders : psp_lossless_test_shaders.c_str());
        if (!l.ok) l.why = "This version of Lossless Scaling is not supported yet";
    } catch (const std::exception&) {
        l.why = kBroken;
    }
    return l;
}

// The quoted values of `key` in a Steam text file ("key" "value").
std::vector<std::string> vdf_values(const fs::path& file, const std::string& key) {
    std::vector<std::string> out;
    std::error_code ec;
    if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) > 1024 * 1024) return out;
    std::ifstream in(file, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        size_t at = line.find('"' + key + '"');
        if (at == std::string::npos || (at = line.find('"', at + key.size() + 2)) == std::string::npos) continue;
        std::string v;
        for (size_t i = at + 1; i < line.size() && line[i] != '"'; i++) {
            if (line[i] == '\\' && i + 1 < line.size()) i++;
            v += line[i];
        }
        out.push_back(v);
    }
    return out;
}

#ifdef _WIN32
std::string env(const char* name) {   // UTF-8
    const std::wstring w(name, name + std::char_traits<char>::length(name));
    const wchar_t* e = _wgetenv(w.c_str());
    return e ? fs::path(e).u8string() : "";
}

// Where Steam says it is installed.
std::vector<fs::path> steam_roots() {
    wchar_t value[1024];
    DWORD size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS || !value[0])
        return {};
    return {fs::path(value)};
}
#else
std::string env(const char* name) {
    const char* e = std::getenv(name);
    return e ? e : "";
}

std::vector<fs::path> steam_roots() {
    const std::string home = env("HOME");
    if (home.empty()) return {};
    std::vector<fs::path> roots;
    for (const char* root : {".steam/steam", ".local/share/Steam", ".var/app/com.valvesoftware.Steam/.local/share/Steam"})
        roots.push_back(fs::u8path(home) / root);
    return roots;
}
#endif

}  // namespace

std::string psp_take_lossless(const std::string& picked, const std::string& dest) {
    const Lossless l = check(fs::u8path(picked));
    if (!l.ok) return l.why;
    std::error_code ec;
    fs::rename(fs::u8path(picked), fs::u8path(dest), ec);
    return ec ? ec.message() : "";
}

Lossless psp_find_lossless(const std::string& steam_path) {
    Lossless first;
    first.why = "Lossless Scaling was not found";
    try {
        std::error_code ec;
        if (const std::string e = env("PSPRECOMP_LSFG_DLL"); !e.empty())
            return fs::exists(fs::u8path(e), ec) ? check(fs::u8path(e)) : first;
        std::vector<fs::path> seen;   // ~/.steam/steam is a link to another root, and every root lists the same libraries
        for (const fs::path& steam : steam_path.empty() ? steam_roots() : std::vector<fs::path>{fs::u8path(steam_path)}) {
            std::vector<std::string> libraries = vdf_values(steam / "steamapps/libraryfolders.vdf", "path");
            libraries.insert(libraries.begin(), steam.u8string());
            for (const std::string& library : libraries) {
                if (seen.size() >= kMaxLibraries) return first;
                fs::path real = fs::weakly_canonical(fs::u8path(library), ec);
                if (ec) real = fs::u8path(library);
                if (std::find(seen.begin(), seen.end(), real) != seen.end()) continue;
                seen.push_back(real);
                const fs::path apps = fs::u8path(library) / "steamapps";
                const std::vector<std::string> dirs = vdf_values(apps / "appmanifest_993090.acf", "installdir");
                if (dirs.empty()) continue;
                const fs::path dll = apps / "common" / fs::u8path(dirs[0]) / "Lossless.dll";
                if (!fs::exists(dll, ec)) continue;
                Lossless l = check(dll);
                if (l.ok) return l;
                if (first.dll.empty()) first = l;
            }
        }
    } catch (const std::exception&) {   // a path that cannot be converted or read
    }
    return first;
}
