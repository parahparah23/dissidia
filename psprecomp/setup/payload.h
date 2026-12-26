// Self-extracting single-file release: psprecomp_setup(.exe) with a zip of the whole release folder appended
// (release/make_single.py writes it). Layout of the file:
//   [ the wizard program ][ zip payload ][ trailer: version[32] (NUL padded), payload size u64 LE, magic "PSPRPAY1" ]
// On first start the payload is unpacked into a per-user folder and the wizard runs from there (see main()).
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace setup {

struct Payload {
    std::string version;
    uint64_t offset = 0;   // of the zip inside the file
    uint64_t size = 0;
};

constexpr size_t kTrailerSize = 48;

// A symbolic link or a Windows directory junction. (std::filesystem takes a junction for a plain folder: is_symlink() says no, and
// remove_all() deletes what is in the folder it leads to.)
bool is_link(const std::filesystem::path& p);
// Deletes a file or a folder with everything in it; of a link only the link. True when nothing is there any more.
bool remove_tree(const std::filesystem::path& p);
// The text values of a JSON file's outermost object ("version", "rebuild_fingerprint", ... of release.json), plain ASCII ones as they are.
// Empty when the file cannot be read.
std::map<std::string, std::string> json_texts(const std::filesystem::path& file);

std::filesystem::path self_exe();
// Per-user folder the payload is unpacked into: %LOCALAPPDATA%\DissidiaRecomp (Windows), $XDG_DATA_HOME/DissidiaRecomp or ~/.local/share/psprecomp.
std::filesystem::path data_dir();
bool find_payload(const std::filesystem::path& exe, Payload& out);
// Unpacks into `dest` (through dest.partial, renamed when complete; a finished unpack is recognised by dest/.payload-ok and
// skipped). progress(fraction) may return false to cancel. Returns "" or an error message.
std::string extract_payload(const std::filesystem::path& exe, const Payload& p, const std::filesystem::path& dest,
                            const std::function<bool(double)>& progress);

// The release folder's home once the game is installed: <workdir>/setup (the per-user data_dir() is only used before the
// first install, when no install folder is known yet).
std::filesystem::path release_home(const std::string& workdir);
// True when `p` lies inside data_dir() (an old-style release folder in the home folder).
bool under_data_dir(const std::filesystem::path& p);
// Moves the release folder `from` to `to` (rename, else copy + remove; the copy goes through to.partial). When the old folder
// cannot be removed yet (Windows: the running program is in it) it is left for finish_release_move(). Returns "" or an error.
std::string move_release(const std::filesystem::path& from, const std::filesystem::path& to);
// After a move (in the program started from the new folder): removes what is left of `old` and puts a link there to `now`
// (symlink on Linux, directory junction on Windows), so shortcuts and Steam entries made for the old path keep working.
void finish_release_move(const std::filesystem::path& old, const std::filesystem::path& now);

// The release folders of earlier versions: every newer single-file Setup unpacks into a new one, in release_home() or data_dir(). `root` is
// the running release. Empty when it lies in neither of the two (an unpacked archive), and when a newer release is there (an older Setup
// was started again); a folder whose version cannot be told is left out.
std::vector<std::filesystem::path> old_releases(const std::filesystem::path& root, const std::string& workdir);
// Deletes them; only for a game that was built from `root`. In place of each a small folder stays, with this program and moved_to.txt (the
// folder that took over): Steam entries and shortcuts hold the old path. A folder in use stays until the next time, one with a file that did
// not come with its release (somebody put it there) for good. log: one line for each.
void remove_old_releases(const std::filesystem::path& root, const std::string& workdir, const std::function<void(const std::string&)>& log);
// The release folder that took over from `root` (its moved_to.txt); empty when root is a release folder itself, or nothing took over.
std::filesystem::path moved_release(const std::filesystem::path& root);

}  // namespace setup
