#include "payload.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <system_error>
#include <vector>

#include "third_party/miniz.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace setup {

static FILE* open_file(const fs::path& p, const char* mode) {
#ifdef _WIN32
    std::wstring m(mode, mode + std::strlen(mode));
    return _wfopen(p.c_str(), m.c_str());
#else
    return std::fopen(p.c_str(), mode);
#endif
}

bool is_link(const fs::path& p) {
#ifdef _WIN32
    WIN32_FIND_DATAW d;
    const HANDLE h = FindFirstFileW(p.c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    return (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && (d.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT || d.dwReserved0 == IO_REPARSE_TAG_SYMLINK);
#else
    std::error_code ec;
    return fs::is_symlink(fs::symlink_status(p, ec));
#endif
}

bool remove_tree(const fs::path& p) {
    std::error_code ec;
#ifdef _WIN32
    const DWORD at = GetFileAttributesW(p.c_str());
    if (at == INVALID_FILE_ATTRIBUTES) return !fs::exists(fs::symlink_status(p, ec));
    if (at & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p.c_str(), at & ~FILE_ATTRIBUTE_READONLY);
    if (at & FILE_ATTRIBUTE_DIRECTORY) {
        if (!is_link(p)) {
            std::vector<fs::path> in;   // listed before anything goes
            for (fs::directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec)) in.push_back(it->path());
            for (const fs::path& e : in) remove_tree(e);
        }
        RemoveDirectoryW(p.c_str());
    } else DeleteFileW(p.c_str());
    return GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES;
#else
    fs::remove_all(p, ec);   // does not follow links
    return !fs::exists(fs::symlink_status(p, ec));
#endif
}

// fs::rename() for what was just written. Windows does not rename a folder while something reads a file in it, as virus scanners do with new
// files: tried again for three seconds.
static void rename_new(const fs::path& from, const fs::path& to, std::error_code& ec) {
    fs::rename(from, to, ec);
#ifdef _WIN32
    for (int i = 0; i < 30 && ec && GetFileAttributesW(to.c_str()) == INVALID_FILE_ATTRIBUTES; i++) { Sleep(100); fs::rename(from, to, ec); }
#endif
}

// f(keys from the outermost object down, text) for every text value of a JSON file.
static void each_json_text(const fs::path& file, const std::function<void(const std::vector<std::string>&, const std::string&)>& f) {
    std::ifstream in(file, std::ios::binary);
    std::string s, text;
    char buf[65536];
    while (in.read(buf, sizeof buf) || in.gcount()) s.append(buf, (size_t)in.gcount());
    std::vector<std::string> keys;   // one for each open object, "[]" for an array
    bool value = false;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        if (c == '"') {
            text.clear();
            for (i++; i < s.size() && s[i] != '"'; i++) {
                if (s[i] == '\\' && i + 1 < s.size()) i++;
                text += s[i];
            }
            if (keys.empty()) continue;
            if (value) f(keys, text);
            else keys.back() = text;
        } else if (c == '{' || c == '[') {
            keys.push_back(c == '[' ? "[]" : "");
            value = c == '[';
        } else if ((c == '}' || c == ']') && !keys.empty()) keys.pop_back();
        else if (c == ':') value = true;
        else if (c == ',') value = !keys.empty() && keys.back() == "[]";
    }
}

std::map<std::string, std::string> json_texts(const fs::path& file) {
    std::map<std::string, std::string> out;
    each_json_text(file, [&](const std::vector<std::string>& keys, const std::string& text) { if (keys.size() == 1) out[keys[0]] = text; });
    return out;
}

fs::path self_exe() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
    buf.resize(n);
    return fs::path(buf);
#else
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path() : p;
#endif
}

fs::path data_dir() {
#ifdef _WIN32
    if (const char* d = std::getenv("LOCALAPPDATA")) return fs::path(d) / "DissidiaRecomp";
    if (const char* d = std::getenv("APPDATA")) return fs::path(d) / "DissidiaRecomp";
    return fs::path("DissidiaRecomp");
#else
    if (const char* d = std::getenv("XDG_DATA_HOME")) if (*d) return fs::path(d) / "DissidiaRecomp";
    if (const char* h = std::getenv("HOME")) return fs::path(h) / ".local/share/psprecomp";
    return fs::path("/tmp/psprecomp");
#endif
}

fs::path release_home(const std::string& workdir) { return fs::path(workdir) / "setup"; }

static bool lies_in(const fs::path& dir, const fs::path& p) {
    std::error_code ec;
    const fs::path base = fs::weakly_canonical(dir, ec);
    if (ec) return false;
    const fs::path x = fs::weakly_canonical(p, ec);
    if (ec) return false;
    auto b = base.begin(), xi = x.begin();
    for (; b != base.end(); ++b, ++xi)
        if (xi == x.end() || *b != *xi) return false;
    return xi != x.end();
}

bool under_data_dir(const fs::path& p) { return lies_in(data_dir(), p); }

// moved_to.txt of the small folder that remove_old_releases() leaves, "" in any other.
static std::string moved_to(const fs::path& dir) {
    std::ifstream f(dir / "moved_to.txt", std::ios::binary);
    std::string s;
    std::getline(f, s);
    return s;
}

std::string move_release(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (fs::exists(to / ".payload-ok", ec) || fs::exists(to / "release.json", ec)) {
        // Already there (an earlier move whose clean-up did not finish): keep the newer one by its release.json time.
        const auto tn = fs::last_write_time(to / "release.json", ec);
        std::error_code ec2;
        const auto tf = fs::last_write_time(from / "release.json", ec2);
        if (!ec && !ec2 && tf <= tn) return "";
        remove_tree(to);
    } else if (!moved_to(to).empty()) remove_tree(to);   // the small folder that remove_old_releases() left there
    fs::create_directories(to.parent_path(), ec);
    if (ec) return "cannot create " + to.parent_path().string() + ": " + ec.message();
    fs::rename(from, to, ec);   // same drive: instant (Linux even while the program inside runs)
    if (!ec) return "";
    fs::path part = to;
    part += ".partial";
    remove_tree(part);
    fs::copy(from, part, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    if (ec) { remove_tree(part); return "cannot copy the setup files to " + to.string() + ": " + ec.message(); }
    rename_new(part, to, ec);
    if (ec) { remove_tree(part); return "cannot copy the setup files to " + to.string() + ": " + ec.message(); }
    remove_tree(from);   // may fail on Windows (this program runs from there): finish_release_move() retries
    return "";
}

void finish_release_move(const fs::path& old, const fs::path& now) {
    std::error_code ec;
    if (is_link(old)) return;   // moved before
    for (int i = 0; i < 50 && fs::exists(old, ec); i++) {   // the old program may still be exiting (Windows keeps its file locked)
        if (remove_tree(old)) break;
#ifdef _WIN32
        Sleep(100);
#else
        usleep(100 * 1000);
#endif
    }
    if (fs::exists(old, ec)) return;
#ifdef _WIN32
    const std::string cmd = "cmd /c mklink /J \"" + old.string() + "\" \"" + now.string() + "\" >nul 2>nul";
    std::system(cmd.c_str());
#else
    fs::create_directory_symlink(now, old, ec);
#endif
}

#ifdef _WIN32
static const char* const kProgram = "DissidiaRecomp.exe";
#else
static const char* const kProgram = "DissidiaRecomp";
#endif

// "0.1.40" -> 0, 1, 40; empty for anything that is not numbers and dots (a development build).
static std::vector<int> version_numbers(const std::string& s) {
    std::vector<int> v;
    int n = 0, digits = 0;
    for (size_t i = 0; i <= s.size(); i++) {
        if (i < s.size() && s[i] >= '0' && s[i] <= '9' && digits < 8) { n = n * 10 + (s[i] - '0'); digits++; }
        else if (digits && (i == s.size() || s[i] == '.')) { v.push_back(n); n = digits = 0; }
        else return {};
    }
    return v;
}
static std::vector<int> release_version(const fs::path& root) { return version_numbers(json_texts(root / "release.json")["version"]); }

static bool ends_with(const std::string& s, const char* end) {
    const size_t n = std::strlen(end);
    return s.size() > n && s.compare(s.size() - n, n, end) == 0;
}

// remove_old_releases() works with two more names next to an old folder: what goes, and what will stay in its place.
static const char* const kGoes = ".del";
static const char* const kStays = ".moved";

// `f` for every folder v<number>... below the two places release folders live in, links left out.
static void each_release(const std::string& workdir, const std::function<void(const fs::path&, const std::string&)>& f) {
    std::vector<fs::path> all;
    for (const fs::path& home : {release_home(workdir), data_dir()}) {
        std::error_code ec;
        for (fs::directory_iterator it(home, ec), end; !ec && it != end; it.increment(ec)) all.push_back(it->path());
    }
    for (const fs::path& p : all) {
        std::error_code ec;
        const std::string n = p.filename().u8string();   // not string(): on Windows that throws for a letter the code page lacks
        if (n.size() > 1 && n[0] == 'v' && n[1] >= '0' && n[1] <= '9' && !is_link(p) && fs::is_directory(p, ec)) f(p, n);
    }
}

std::vector<fs::path> old_releases(const fs::path& root, const std::string& workdir) {
    std::error_code ec;
    const fs::path keep = fs::weakly_canonical(root, ec);
    const std::vector<int> mine = release_version(keep);
    if (workdir.empty() || mine.empty() || !(lies_in(release_home(workdir), keep) || under_data_dir(keep))) return {};
    std::vector<fs::path> old;
    bool newer = false;
    each_release(workdir, [&](const fs::path& p, const std::string& n) {
        std::error_code e;
        if (fs::weakly_canonical(p, e) == keep || e) return;
        if (ends_with(n, kGoes) || ends_with(n, kStays)) { old.push_back(p); return; }   // an earlier remove_old_releases() was stopped
        if (ends_with(n, ".partial")) {   // an unpack that was stopped; a young one may still be running
            const auto t = fs::last_write_time(p, e);
            if (!e && fs::file_time_type::clock::now() - t > std::chrono::hours(1)) old.push_back(p);
            return;
        }
        const std::vector<int> v = release_version(p);
        if (v.empty()) return;
        if (mine < v) newer = true;
        old.push_back(p);
    });
    return newer ? std::vector<fs::path>() : old;
}

// A file in a release folder that did not come with the release, "" when there is none: somebody put it there (a disc image, an install folder).
// What the installer and its tools make in there themselves does not count, nor do links.
static std::string foreign_file(const fs::path& dir) {
    static const std::set<std::string> made = {".update", "game/tools/.venv", "android/ndk", "android/.download"};
    std::set<std::string> ours = {"release.json", "release.json.tmp", ".payload-ok"};
    each_json_text(dir / "release.json", [&](const std::vector<std::string>& keys, const std::string&) { if (keys.size() == 3 && keys[0] == "files") ours.insert(keys[1]); });
    std::error_code ec, e2;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::string rel = it->path().lexically_relative(dir).generic_u8string();
        if (is_link(it->path())) { it.disable_recursion_pending(); continue; }
        if (it->is_directory(e2)) {
            if (made.count(rel) || it->path().filename() == "__pycache__") it.disable_recursion_pending();
            continue;
        }
        if (rel.compare(0, 8, ".update-") == 0 && ends_with(rel, ".part") && rel.find('/') == std::string::npos) continue;   // an unfinished download of the updater
        if (ends_with(rel, ".old")) rel.resize(rel.size() - 4);   // a program that ran while it was updated
        if (!ours.count(rel)) return rel;
    }
    return ec ? "(not readable: " + ec.message() + ")" : std::string();
}

// moved_to.txt of `dir`: the kept folder, relative when it is a neighbour (the install folder may be moved).
static bool write_moved(const fs::path& dir, const fs::path& keep) {
    std::error_code ec;
    const std::string to = (fs::weakly_canonical(dir.parent_path(), ec) == keep.parent_path() ? fs::path("..") / keep.filename() : keep).u8string();
    if (moved_to(dir) == to) return true;
    std::ofstream f(dir / "moved_to.part", std::ios::binary | std::ios::trunc);
    f << to << "\n";
    f.close();
    if (f) rename_new(dir / "moved_to.part", dir / "moved_to.txt", ec);
    return f && !ec;
}

void remove_old_releases(const fs::path& root, const std::string& workdir, const std::function<void(const std::string&)>& log) {
    std::error_code ec;
    const fs::path keep = fs::weakly_canonical(root, ec);
    if (ec) return;
    for (const fs::path& p : old_releases(keep, workdir)) {
        const std::string n = p.filename().u8string(), shown = p.u8string();
        fs::path gone = p;
        if (ends_with(n, kStays)) {
            const fs::path at = p.parent_path() / fs::u8path(n.substr(0, n.size() - std::strlen(kStays)));
            if (!fs::exists(at, ec) && fs::exists(p / "moved_to.txt", ec)) fs::rename(p, at, ec);
            else remove_tree(p);
            continue;
        }
        if (!ends_with(n, kGoes) && !ends_with(n, ".partial")) {
            if (const std::string f = foreign_file(p); !f.empty()) { log("kept " + shown + ": it has a file that is not part of the release: " + f); continue; }
            fs::path stay = p;
            stay += kStays;
            gone += kGoes;
            remove_tree(stay);
            remove_tree(gone);
            fs::create_directory(stay, ec);
            fs::copy_file(keep / kProgram, stay / kProgram, ec);
            if (ec || !write_moved(stay, keep)) { remove_tree(stay); log("kept " + shown + ": " + (ec ? ec.message() : "it cannot be replaced")); continue; }
#ifndef _WIN32   // the picture that the installer's menu entry names (install.cpp create_installer_shortcut)
            std::error_code e3;
            fs::create_directories(stay / "game/icon", e3);
            fs::copy_file(keep / "game/icon/icon.png", stay / "game/icon/icon.png", e3);
#endif
            fs::rename(p, gone, ec);   // Windows refuses while something in the folder is open or running
            if (ec) { remove_tree(stay); log("kept " + shown + ": it is in use"); continue; }
            rename_new(stay, p, ec);
            if (ec) {
                std::error_code e2;
                rename_new(gone, p, e2);
                if (!e2) remove_tree(stay);   // else the next time finishes it: the old one goes, the small folder gets its name
                log("kept " + shown + ": " + ec.message());
                continue;
            }
        }
        log((remove_tree(gone) ? "removed " : "not all of it could be removed: ") + shown);
    }
    each_release(workdir, [&](const fs::path& p, const std::string&) {   // those from before lead to the release that has just gone
        std::error_code e;
        if (!moved_to(p).empty() && !fs::exists(p / "release.json", e)) write_moved(p, keep);
    });
}

fs::path moved_release(const fs::path& root) {
    std::error_code ec;
    fs::path at = fs::weakly_canonical(root, ec);
    for (int i = 0; i < 8 && !ec; i++) {
        if (fs::exists(at / "release.json", ec)) return i ? at : fs::path();
        const std::string to = moved_to(at);
        if (to.empty()) break;
        at = fs::weakly_canonical(at / fs::u8path(to), ec);
    }
    return {};
}

bool find_payload(const fs::path& exe, Payload& out) {
    FILE* f = open_file(exe, "rb");
    if (!f) return false;
    bool ok = false;
    unsigned char t[kTrailerSize];
    if (std::fseek(f, -(long)kTrailerSize, SEEK_END) == 0 && std::fread(t, 1, kTrailerSize, f) == kTrailerSize &&
        std::memcmp(t + 40, "PSPRPAY1", 8) == 0) {
        uint64_t size = 0;
        for (int i = 7; i >= 0; i--) size = (size << 8) | t[32 + i];
        long end = std::ftell(f);
        if (size > 0 && (uint64_t)end >= size + kTrailerSize) {
            out.size = size;
            out.offset = (uint64_t)end - kTrailerSize - size;
            out.version.assign((const char*)t, strnlen((const char*)t, 32));
            ok = true;
        }
    }
    std::fclose(f);
    return ok;
}

static bool safe_rel(const std::string& n) {
    if (n.empty() || n[0] == '/' || n[0] == '\\' || n.find(':') != std::string::npos) return false;
    size_t i = 0;
    while (i <= n.size()) {
        size_t j = n.find_first_of("/\\", i);
        if (j == std::string::npos) j = n.size();
        if (n.compare(i, j - i, "..") == 0) return false;
        i = j + 1;
    }
    return true;
}

std::string extract_payload(const fs::path& exe, const Payload& p, const fs::path& dest,
                            const std::function<bool(double)>& progress) {
    std::error_code ec;
    if (fs::exists(dest / ".payload-ok", ec)) return "";
    fs::path part = dest;
    part += ".partial";
    remove_tree(part);
    fs::create_directories(part, ec);
    if (ec) return "cannot create " + part.string() + ": " + ec.message();

    FILE* f = open_file(exe, "rb");
    if (!f) return "cannot open " + exe.string();
    if (std::fseek(f, (long)p.offset, SEEK_SET) != 0) { std::fclose(f); return "cannot seek in " + exe.string(); }
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof zip);
    if (!mz_zip_reader_init_cfile(&zip, f, p.size, 0)) {
        std::string e = std::string("the bundled archive is damaged: ") + mz_zip_get_error_string(mz_zip_get_last_error(&zip));
        std::fclose(f);
        return e;
    }
    std::string err;
    mz_uint n = mz_zip_reader_get_num_files(&zip);
    uint64_t total = 0, done = 0;
    for (mz_uint i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (mz_zip_reader_file_stat(&zip, i, &st)) total += st.m_uncomp_size;
    }
    if (!total) total = 1;
    for (mz_uint i = 0; i < n && err.empty(); i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st)) { err = "damaged archive entry"; break; }
        std::string name = st.m_filename;
        if (!safe_rel(name)) { err = "unsafe path in the archive: " + name; break; }
        fs::path target = part / fs::u8path(name);
        if (st.m_is_directory) { fs::create_directories(target, ec); continue; }
        fs::create_directories(target.parent_path(), ec);
        unsigned mode = ((st.m_version_made_by >> 8) == 3) ? (st.m_external_attr >> 16) : 0;
        if ((mode & 0170000) == 0120000) {   // symlink: the content is the link target
            size_t sz = 0;
            void* buf = mz_zip_reader_extract_to_heap(&zip, i, &sz, 0);
            if (!buf) { err = "cannot read " + name; break; }
            std::string link((const char*)buf, sz);
            mz_free(buf);
#ifdef _WIN32
            // no symlinks on Windows (the Windows release has none): ignore
#else
            fs::create_symlink(link, target, ec);
#endif
        } else {
            FILE* out = open_file(target, "wb");
            if (!out) { err = "cannot write " + target.string(); break; }
            bool ok = mz_zip_reader_extract_to_cfile(&zip, i, out, 0) != 0;
            ok = (std::fclose(out) == 0) && ok;
            if (!ok) { err = "cannot unpack " + name + " (disk full?)"; break; }
#ifndef _WIN32
            if (mode & 0111) fs::permissions(target, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                                             fs::perm_options::add, ec);
#endif
        }
        done += st.m_uncomp_size;
        if (progress && !progress((double)done / (double)total)) err = "cancelled";
    }
    mz_zip_reader_end(&zip);
    std::fclose(f);
    if (!err.empty()) { remove_tree(part); return err; }
    if (FILE* m = open_file(part / ".payload-ok", "wb")) { std::fputs(p.version.c_str(), m); std::fclose(m); }
    remove_tree(dest);
    rename_new(part, dest, ec);
    if (ec) return "cannot move " + part.string() + " to " + dest.string() + ": " + ec.message();
    return "";
}

}  // namespace setup
