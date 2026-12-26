// Cloud sync of save folders: see psp_cloudsync.h.
#include "psp_cloudsync.h"

#include "psp_savebackup.h"
#include "psp_savemgr.h"

#include <thread>
#include <atomic>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <ctime>

namespace fs = std::filesystem;

namespace psp_cloud {
namespace {

fs::path P(const std::string& s) { return fs::u8path(s); }
std::string S(const fs::path& p) { return p.u8string(); }

bool read_file(const fs::path& p, Bytes* out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff n = f.tellg();
    if (n < 0) return false;
    f.seekg(0);
    out->resize(size_t(n));
    if (n) f.read(reinterpret_cast<char*>(out->data()), n);
    return bool(f);
}

// Written next to the target and renamed over it, so a reader never sees half a file.
bool write_file_atomic(const fs::path& p, const void* data, size_t n) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        if (n) f.write(static_cast<const char*>(data), std::streamsize(n));
        if (!f) return false;
    }
    fs::rename(tmp, p, ec);
    if (ec) { fs::remove(tmp, ec); return false; }
    return true;
}
bool write_file_atomic(const fs::path& p, const Bytes& b) { return write_file_atomic(p, b.data(), b.size()); }

// A plain file name: what a save folder and the remote store may hold. No separators, no "..", not empty.
bool plain_name(const std::string& n) {
    if (n.empty() || n.size() > 64 || n == "." || n == "..") return false;
    for (unsigned char c : n)
        if (c == '/' || c == '\\' || c == ':' || c < 0x20) return false;
    return true;
}
bool plain_suffix(const std::string& n) {
    if (n.empty() || n.size() > 32) return false;
    for (unsigned char c : n)
        if (!(std::isalnum(c) || c == '_' || c == '-')) return false;
    return true;
}

// ---------------- SHA-256 ----------------
struct Sha256 {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf[64];
    size_t nbuf = 0;
    uint64_t total = 0;

    static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const uint8_t* p) {
        static const uint32_t K[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
        for (int i = 16; i < 64; i++) {
            const uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            const uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            const uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const void* data, size_t n) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        total += n;
        while (n) {
            const size_t k = std::min(n, sizeof(buf) - nbuf);
            std::memcpy(buf + nbuf, p, k);
            nbuf += k; p += k; n -= k;
            if (nbuf == 64) { block(buf); nbuf = 0; }
        }
    }
    std::string hex() {
        const uint64_t bits = total * 8;
        const uint8_t one = 0x80, zero = 0;
        update(&one, 1);
        while (nbuf != 56) update(&zero, 1);
        uint8_t len[8];
        for (int i = 0; i < 8; i++) len[i] = uint8_t(bits >> (56 - 8 * i));
        update(len, 8);
        char out[65];
        for (int i = 0; i < 8; i++) std::snprintf(out + 8 * i, 9, "%08x", h[i]);
        return std::string(out, 64);
    }
};

void put_u16(Bytes& b, uint16_t v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); }
void put_u32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i))); }
void put_u64(Bytes& b, uint64_t v) { for (int i = 0; i < 8; i++) b.push_back(uint8_t(v >> (8 * i))); }

const char kMagic[8] = {'P', 'S', 'C', 'S', '1', 0, 0, 0};

// ---------------- folder provider ----------------
class FolderProvider : public Provider {
public:
    explicit FolderProvider(std::string dir) : dir_(std::move(dir)) {}
    std::string label() const override { return "Folder " + dir_; }
    std::string list(std::vector<RemoteItem>* out) override {
        out->clear();
        std::error_code ec;
        if (!fs::exists(P(dir_), ec)) return "";     // nothing uploaded yet
        for (fs::directory_iterator it(P(dir_), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            const std::string n = S(it->path().filename());
            if (n.size() > 4 && n.compare(n.size() - 4, 4, ".tmp") == 0) continue;   // an upload in progress
            out->push_back({n, uint64_t(it->file_size(e2))});
        }
        if (ec) return "cannot list " + dir_ + ": " + ec.message();
        std::sort(out->begin(), out->end(), [](const RemoteItem& a, const RemoteItem& b) { return a.name < b.name; });
        return "";
    }
    std::string get(const std::string& name, Bytes* out) override {
        if (!plain_name(name)) return "bad name";
        if (!read_file(P(dir_) / P(name), out)) return "cannot read " + name;
        return "";
    }
    std::string put(const std::string& name, const Bytes& data) override {
        if (!plain_name(name)) return "bad name";
        if (!write_file_atomic(P(dir_) / P(name), data)) return "cannot write " + name + " in " + dir_;
        return "";
    }
    std::string remove(const std::string& name) override {
        if (!plain_name(name)) return "bad name";
        std::error_code ec;
        fs::remove(P(dir_) / P(name), ec);
        return ec ? "cannot delete " + name + ": " + ec.message() : "";
    }
private:
    std::string dir_;
};

// ---------------- state file ----------------
struct State {
    std::string device;
    std::map<std::string, std::string> base;   // suffix -> hash as of the last sync
};

State load_state(const std::string& path) {
    State s;
    std::ifstream f(P(path));
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream is(line);
        std::string k, a, b;
        is >> k >> a >> b;
        if (k == "device" && !a.empty()) s.device = a;
        else if (k == "base" && plain_suffix(a) && b.size() == 64) s.base[a] = b;
    }
    return s;
}
bool save_state(const std::string& path, const State& s) {
    std::string t = "device " + s.device + "\n";
    for (auto& kv : s.base) t += "base " + kv.first + " " + kv.second + "\n";
    return write_file_atomic(P(path), t.data(), t.size());
}

std::string new_device_id() {
    std::random_device rd;
    char b[17];
    std::snprintf(b, sizeof b, "%08x%08x", unsigned(rd()), unsigned(rd()));
    return b;
}

// ---------------- one sync run ----------------
struct FileGate {   // Options::gate, held for as long as this lives
    std::unique_lock<std::mutex> lk;
    explicit FileGate(const Options& o) { if (o.gate) lk = std::unique_lock<std::mutex>(*o.gate); }
};

struct Run {
    Provider& p;
    const Options& o;
    State st;
    std::map<std::string, psp_savemgr::SaveInfo> local;   // by suffix
    std::map<std::string, std::string> local_hash;
    std::map<std::string, Meta> remote;
    std::set<std::string> remote_blobs;
    const char* pull_reason = psp_savebackup::kCloudDownload;   // the backup a replaced local save goes into
    enum class Meanwhile { Nothing, InUse, Changed } meanwhile = Meanwhile::Nothing;   // why a finished download was not put in place
    std::string target;                                         // the folder the last download was for

    Run(Provider& p_, const Options& o_) : p(p_), o(o_) { st = load_state(o.state_path); }

    bool included(const std::string& sfx) const { return !o.include || o.include(sfx); }
    bool in_use(const std::string& sfx) const { return o.in_use && o.in_use(sfx); }

    void scan_local() {
        local.clear(); local_hash.clear();
        std::vector<psp_savemgr::SaveInfo> found;
        { FileGate gate(o); found = psp_savemgr::scan(o.saves_root); }
        for (const psp_savemgr::SaveInfo& s : found) {
            if (!plain_suffix(s.suffix) || !included(s.suffix)) continue;
            auto it = local.find(s.suffix);
            if (it != local.end() && it->second.disc == o.disc_id) continue;   // keep this install's own ID's save
            if (it != local.end() && s.disc != o.disc_id) continue;
            local[s.suffix] = s;
        }
        for (auto& kv : local) {
            std::string h;
            { FileGate gate(o); h = hash_save(kv.second.path); }
            if (h.empty()) continue;
            local_hash[kv.first] = h;
        }
        for (auto it = local.begin(); it != local.end();)
            it = local_hash.count(it->first) ? std::next(it) : local.erase(it);
    }

    std::string scan_remote() {
        remote.clear(); remote_blobs.clear();
        std::vector<RemoteItem> items;
        if (std::string e = p.list(&items); !e.empty()) return e;
        for (const RemoteItem& it : items) {
            auto ends = [&](const char* ext) {
                const size_t n = std::strlen(ext);
                return it.name.size() > n && it.name.compare(it.name.size() - n, n, ext) == 0;
            };
            if (ends(".save")) remote_blobs.insert(it.name.substr(0, it.name.size() - 5));
        }
        std::vector<std::pair<std::string, std::string>> wanted;   // (suffix, object name) of every metadata file to read
        for (const RemoteItem& it : items) {
            if (it.name.size() <= 5 || it.name.compare(it.name.size() - 5, 5, ".meta") != 0) continue;
            const std::string sfx = it.name.substr(0, it.name.size() - 5);
            if (!plain_suffix(sfx) || !included(sfx)) continue;   // (a deletion marker has no .save: checked below)
            wanted.push_back({sfx, it.name});
        }
        // Each download is its own connection (a TLS handshake each): with a provider that allows it, read them side by side.
        std::vector<Bytes> bodies(wanted.size());
        std::vector<char> got(wanted.size(), 0);
        auto fetch = [&](size_t i) { got[i] = p.get(wanted[i].second, &bodies[i]).empty() ? 1 : 0; };
        if (p.concurrent_get() && wanted.size() > 1) {
            std::atomic<size_t> next{0};
            auto worker = [&] { for (size_t i; (i = next.fetch_add(1)) < wanted.size();) fetch(i); };
            std::vector<std::thread> th;
            const size_t n = std::min<size_t>(6, wanted.size());
            for (size_t i = 1; i < n; ++i) th.emplace_back(worker);
            worker();
            for (auto& t : th) t.join();
        } else {
            for (size_t i = 0; i < wanted.size(); ++i) fetch(i);
        }
        for (size_t i = 0; i < wanted.size(); ++i) {
            if (!got[i]) continue;
            const Meta m = meta_from_text(std::string(bodies[i].begin(), bodies[i].end()));
            if (m.valid() && (m.deleted || remote_blobs.count(wanted[i].first))) remote[wanted[i].first] = m;
        }
        return "";
    }

    std::string push(const std::string& sfx, bool keep_old_remote) {
        psp_savemgr::SaveInfo& s = local.at(sfx);
        Bytes blob;
        std::string summary;
        {
            // The game may have saved again since the scan: hash, description and content are read together here, so the
            // .meta always describes the bytes that go up.
            FileGate gate(o);
            if (std::string e = pack_save(s.path, &blob); !e.empty()) return e;
            const std::string h = hash_save(s.path);
            if (h.empty()) return "cannot read the save";
            local_hash[sfx] = h;
            psp_savemgr::SaveInfo now;
            if (psp_savemgr::read_save(s.path, &now, false)) s = now;
            summary = psp_savemgr::save_summary(s.path);
        }
        if (keep_old_remote && remote_blobs.count(sfx)) {
            Bytes old;
            if (p.get(sfx + ".save", &old).empty()) p.put(sfx + ".bak", old);   // best effort: a one-slot undo
        }
        if (std::string e = p.put(sfx + ".save", blob); !e.empty()) return e;
        Meta m;
        m.hash = local_hash.at(sfx);
        m.blob = sha256_hex(blob);
        m.device = st.device;
        m.disc = s.disc;
        m.mtime = s.mtime;
        m.device_name = o.device_name;
        m.savetitle = psp_savemgr::one_line(s.savetitle);
        m.detail = psp_savemgr::one_line(s.detail);
        m.summary = summary;
        const std::string t = meta_to_text(m);
        if (std::string e = p.put(sfx + ".meta", Bytes(t.begin(), t.end())); !e.empty()) return e;
        remote[sfx] = m;
        remote_blobs.insert(sfx);
        st.base[sfx] = m.hash;
        return "";
    }

    // Downloads the cloud copy and puts it in place. "" with `meanwhile` set: it was not, because the game loaded or
    // changed this save while the download ran.
    std::string pull(const std::string& sfx) {
        meanwhile = Meanwhile::Nothing;
        const Meta& m = remote.at(sfx);
        Bytes blob;
        if (std::string e = p.get(sfx + ".save", &blob); !e.empty()) return e;
        std::string disc = psp_savemgr::valid_disc_id(m.disc) ? m.disc : o.disc_id;
        const fs::path staging_root = P(o.state_path).parent_path() / "cloud_staging";
        std::error_code ec;
        fs::remove_all(staging_root, ec);
        const fs::path dir = staging_root / P(disc + sfx);
        struct Cleanup { fs::path d; ~Cleanup() { std::error_code e; fs::remove_all(d, e); } } cleanup{staging_root};
        if (!m.blob.empty() && sha256_hex(blob) != m.blob) return "downloaded save does not match its checksum (damaged or half-uploaded)";
        if (std::string e = unpack_save(blob, S(dir)); !e.empty()) return "downloaded save is damaged: " + e;
        if (hash_save(S(dir)) != m.hash) return "downloaded save does not match its checksum (damaged or half-uploaded)";
        psp_savemgr::SaveInfo info;
        if (!psp_savemgr::read_save(S(dir), &info, false)) return "downloaded save has no valid PARAM.SFO";
        std::string local_disc = psp_savemgr::valid_disc_id(o.disc_id) ? o.disc_id : disc;
        FileGate gate(o);
        const auto mine = local.find(sfx);
        const std::string existing = mine != local.end() ? mine->second.name : o.existing ? o.existing(sfx) : "";
        std::string d, x;
        if (!existing.empty() && psp_savemgr::split_name(existing, &d, &x)) local_disc = d;
        target = S(P(o.saves_root) / P(local_disc + sfx));
        if (in_use(sfx)) { meanwhile = Meanwhile::InUse; return ""; }
        // `decide` compared these bytes (none: the slot was empty); others by now = this device changed it too
        if (hash_save(target) != (mine != local.end() ? local_hash.at(sfx) : "")) { meanwhile = Meanwhile::Changed; return ""; }
        std::string name;
        if (std::string e = psp_savemgr::copy_save(info, o.saves_root, local_disc, true, &name, o.backup_root, pull_reason); !e.empty())
            return e;
        st.base[sfx] = m.hash;
        return "";
    }

    Item decide(const std::string& sfx) {
        Item it;
        it.suffix = sfx;
        auto l = local_hash.find(sfx);
        auto r = remote.find(sfx);
        if (l != local_hash.end()) it.local_mtime = local.at(sfx).mtime;
        if (r != remote.end()) it.remote = r->second;
        auto b = st.base.find(sfx);
        const std::string base = b == st.base.end() ? "" : b->second;

        if (r != remote.end() && r->second.deleted) {   // deleted on another device
            const std::string who = r->second.device_name.empty() ? "another device" : r->second.device_name;
            if (l == local_hash.end()) { st.base.erase(sfx); it.action = Action::Same; it.note = "deleted"; return it; }
            if (!base.empty() && l->second == base) {      // unchanged here since: delete it here too (into the backups)
                FileGate gate(o);
                if (!o.allow_pull || in_use(sfx)) { it.action = Action::Skipped; it.note = "deleted on " + who + "; removed here at the next sync"; return it; }
                if (hash_save(local.at(sfx).path) == base) {
                    const std::string e = psp_savebackup::set_aside(local.at(sfx).path, o.backup_root, psp_savebackup::kDeleted);
                    if (!e.empty()) { it.action = Action::Error; it.note = e; return it; }
                    st.base.erase(sfx);
                    it.action = Action::Removed;
                    it.note = "deleted on " + who + " (this device's copy is in the backups)";
                    return it;
                }
            }
            const std::string err = push(sfx, false);   // changed here after the delete (or no history): it stays, and goes up again
            it.action = err.empty() ? Action::Pushed : Action::Error;
            it.note = err.empty() ? "uploaded again (changed here after it was deleted on " + who + ")" : err;
            return it;
        }

        if (l != local_hash.end() && r != remote.end() && l->second == r->second.hash) {
            st.base[sfx] = l->second;
            it.action = Action::Same;
            return it;
        }
        std::string err;
        if (r == remote.end()) {                       // only here
            err = push(sfx, false);
            it.action = err.empty() ? Action::Pushed : Action::Error;
            it.note = err.empty() ? "uploaded (new)" : err;
        } else if (l == local_hash.end()) {            // only there
            if (!o.allow_pull) { it.action = Action::Skipped; it.note = "in the cloud; downloaded at the next sync"; return it; }
            it = take_remote(it, "downloaded (new)");
        } else if (!base.empty() && base == r->second.hash) {
            err = push(sfx, false);
            it.action = err.empty() ? Action::Pushed : Action::Error;
            it.note = err.empty() ? "uploaded" : err;
        } else if (!base.empty() && base == l->second) {
            if (!o.allow_pull) { it.action = Action::Skipped; it.note = "newer in the cloud; downloaded at the next sync"; return it; }
            if (in_use(sfx)) { it.action = Action::Skipped; it.note = kInUse; return it; }
            it = take_remote(it, "downloaded");
        } else {
            it.action = Action::Conflict;
            it.note = "changed on both sides";
            if (o.on_conflict) {
                const Choice c = o.on_conflict(it);
                it = apply(sfx, c, it);
            }
        }
        return it;
    }

    static constexpr const char* kInUse = "newer in the cloud, but the game is using this device's save; downloaded at the next start";

    // pull() and what became of it; `note` = the text for a download that is in place.
    Item take_remote(Item it, const std::string& note) {
        const std::string err = pull(it.suffix);
        if (!err.empty()) { it.action = Action::Error; it.note = err; }
        else if (meanwhile == Meanwhile::InUse) { it.action = Action::Skipped; it.note = kInUse; }
        else if (meanwhile == Meanwhile::Changed) {
            psp_savemgr::SaveInfo now;
            if (psp_savemgr::read_save(target, &now, false)) {
                it.action = Action::Conflict;
                it.note = "changed on both sides";
                it.local_mtime = now.mtime;
            } else { it.action = Action::Skipped; it.note = "removed here while it was downloaded"; }
        } else { it.action = Action::Pulled; it.note = note; }
        return it;
    }

    Item apply(const std::string& sfx, Choice c, Item it) {
        std::string err;
        if (c == Choice::KeepLocal) {
            err = push(sfx, true);
            it.action = err.empty() ? Action::Pushed : Action::Error;
            it.note = err.empty() ? "kept this device's save (the cloud copy is kept as " + sfx + ".bak)" : err;
        } else if (c == Choice::KeepRemote) {
            pull_reason = psp_savebackup::kCloudConflict;
            it = take_remote(it, "took the cloud save (yours is in the backup folder)");
            pull_reason = psp_savebackup::kCloudDownload;
        } else {
            it.action = Action::Skipped;
            it.note = "left alone";
        }
        return it;
    }

    void persist() { save_state(o.state_path, st); }
};

}  // namespace

std::unique_ptr<Provider> make_folder_provider(const std::string& dir) { return std::make_unique<FolderProvider>(dir); }

std::string sha256_hex(const Bytes& data) {
    Sha256 s;
    s.update(data.data(), data.size());
    return s.hex();
}

std::string hash_save(const std::string& dir) {
    Sha256 s;
    bool any = false;
    for (const std::string& f : psp_savemgr::save_files(dir)) {
        if (f == "PARAM.SFO") continue;
        Bytes b;
        if (!read_file(P(dir) / P(f), &b)) return "";
        const uint64_t n = b.size();
        s.update(f.data(), f.size());
        s.update("\0", 1);
        s.update(&n, sizeof n);
        s.update(b.data(), b.size());
        any = true;
    }
    return any ? s.hex() : "";
}

std::string pack_save(const std::string& dir, Bytes* out) {
    out->assign(kMagic, kMagic + 8);
    std::vector<std::string> files = psp_savemgr::save_files(dir);
    if (files.empty()) return "the save folder has no PARAM.SFO";
    {   // the spectator identity sidecar travels with the save container (NOT part of hash_save, so creating it never causes a sync; "export save" never includes it)
        std::error_code sec;
        if (fs::is_regular_file(P(dir) / "DSPLAYER.UID", sec)) files.push_back("DSPLAYER.UID");
    }
    put_u32(*out, uint32_t(files.size()));
    for (const std::string& f : files) {
        Bytes b;
        if (!read_file(P(dir) / P(f), &b)) return "cannot read " + f;
        put_u16(*out, uint16_t(f.size()));
        out->insert(out->end(), f.begin(), f.end());
        put_u64(*out, b.size());
        out->insert(out->end(), b.begin(), b.end());
    }
    return "";
}

std::string unpack_save(const Bytes& blob, const std::string& dir) {
    size_t pos = 0;
    auto need = [&](size_t n) { return blob.size() - pos >= n; };
    if (!need(12) || std::memcmp(blob.data(), kMagic, 8) != 0) return "not a save container";
    pos = 8;
    uint32_t count = 0;
    for (int i = 0; i < 4; i++) count |= uint32_t(blob[pos + i]) << (8 * i);
    pos += 4;
    if (count == 0 || count > 64) return "bad file count";
    std::error_code ec;
    fs::create_directories(P(dir), ec);
    if (ec) return "cannot create " + dir;
    for (uint32_t i = 0; i < count; i++) {
        if (!need(2)) return "truncated";
        const size_t nl = blob[pos] | size_t(blob[pos + 1]) << 8;
        pos += 2;
        if (!need(nl + 8)) return "truncated";
        const std::string name(reinterpret_cast<const char*>(&blob[pos]), nl);
        pos += nl;
        uint64_t len = 0;
        for (int k = 0; k < 8; k++) len |= uint64_t(blob[pos + k]) << (8 * k);
        pos += 8;
        if (!plain_name(name)) return "unsafe file name in the container";
        if (len > blob.size() - pos) return "truncated";
        if (!write_file_atomic(P(dir) / P(name), blob.data() + pos, size_t(len))) return "cannot write " + name;
        pos += size_t(len);
    }
    return "";
}

namespace {
std::string meta_value(std::string v, size_t max) {   // one line, bounded (a UTF-8 sequence is never cut)
    for (char& c : v) if (c == '\n' || c == '\r') c = ' ';
    if (v.size() > max) {
        size_t n = max;
        while (n > 0 && (uint8_t(v[n]) & 0xC0) == 0x80) --n;
        v.resize(n);
    }
    return v;
}
}  // namespace

std::string meta_to_text(const Meta& m) {
    std::string t = "hash=" + m.hash + "\nblob=" + m.blob + "\nmtime=" + std::to_string(static_cast<long long>(m.mtime)) + "\ndevice=" + m.device +
                    "\ndisc=" + m.disc + "\n";
    if (!m.device_name.empty()) t += "name=" + meta_value(m.device_name, 48) + "\n";
    if (!m.savetitle.empty()) t += "title=" + meta_value(m.savetitle, 128) + "\n";
    if (!m.detail.empty()) t += "detail=" + meta_value(m.detail, 256) + "\n";
    if (!m.summary.empty()) t += "summary=" + meta_value(m.summary, 200) + "\n";
    if (m.deleted) t += "deleted=1\n";
    return t;
}

Meta meta_from_text(const std::string& text) {
    Meta m;
    std::istringstream is(text);
    std::string line;
    while (std::getline(is, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "hash" && v.size() == 64 && v.find_first_not_of("0123456789abcdef") == std::string::npos) m.hash = v;
        else if (k == "blob" && v.size() == 64 && v.find_first_not_of("0123456789abcdef") == std::string::npos) m.blob = v;
        else if (k == "mtime") m.mtime = time_t(std::strtoll(v.c_str(), nullptr, 10));
        else if (k == "device" && v.size() <= 32) m.device = v;
        else if (k == "disc" && v.size() <= 16) m.disc = v;
        else if (k == "name") m.device_name = meta_value(v, 48);
        else if (k == "title") m.savetitle = meta_value(v, 128);
        else if (k == "detail") m.detail = meta_value(v, 256);
        else if (k == "summary") m.summary = meta_value(v, 200);
        else if (k == "deleted") m.deleted = v == "1";
    }
    return m;
}

std::string device_id(const std::string& state_path) {
    State s = load_state(state_path);
    if (s.device.empty()) {
        s.device = new_device_id();
        save_state(state_path, s);
    }
    return s.device;
}

std::vector<Item> sync_all(Provider& p, const Options& o, std::string* error) {
    if (error) error->clear();
    std::vector<Item> out;
    Run r(p, o);
    if (r.st.device.empty()) r.st.device = new_device_id();
    r.scan_local();
    if (std::string e = r.scan_remote(); !e.empty()) {
        if (error) *error = e;
        return out;
    }
    std::set<std::string> all;
    for (auto& kv : r.local_hash) all.insert(kv.first);
    for (auto& kv : r.remote) all.insert(kv.first);
    for (const std::string& sfx : all) out.push_back(r.decide(sfx));
    r.persist();
    return out;
}

Item delete_remote(Provider& p, const Options& o, const std::string& suffix) {
    Item it;
    it.suffix = suffix;
    Run r(p, o);
    if (r.st.device.empty()) r.st.device = new_device_id();
    if (std::string e = r.scan_remote(); !e.empty()) { it.action = Action::Error; it.note = e; return it; }
    auto rm = r.remote.find(suffix);
    auto b = r.st.base.find(suffix);
    if (rm == r.remote.end() || rm->second.deleted) {   // nothing in the cloud (or already deleted there)
        if (b != r.st.base.end()) r.st.base.erase(b);
        r.persist();
        it.action = Action::Same;
        it.note = "deleted";
        return it;
    }
    if (b == r.st.base.end() || b->second != rm->second.hash) {
        it.action = Action::Skipped;
        it.remote = rm->second;
        it.note = "changed in the cloud since this device's last sync: not deleted there, it comes back at the next sync";
        return it;
    }
    Bytes old;
    if (p.get(suffix + ".save", &old).empty()) p.put(suffix + ".bak", old);   // a one-slot undo, as for a conflict
    Meta m = rm->second;
    m.deleted = true;
    m.blob.clear();
    m.device = r.st.device;
    m.device_name = o.device_name;
    m.mtime = std::time(nullptr);
    const std::string t = meta_to_text(m);
    if (std::string e = p.put(suffix + ".meta", Bytes(t.begin(), t.end())); !e.empty()) { it.action = Action::Error; it.note = e; return it; }
    p.remove(suffix + ".save");
    r.st.base.erase(suffix);
    r.persist();
    it.action = Action::Removed;
    it.note = "deleted in the cloud too (kept there once as " + suffix + ".bak)";
    return it;
}

Item resolve_conflict(Provider& p, const Options& o, const std::string& suffix, Choice c) {
    Item it;
    it.suffix = suffix;
    Run r(p, o);
    if (r.st.device.empty()) r.st.device = new_device_id();
    r.scan_local();
    if (std::string e = r.scan_remote(); !e.empty()) { it.action = Action::Error; it.note = e; return it; }
    if (!r.local_hash.count(suffix) || !r.remote.count(suffix)) {
        it.action = Action::Error;
        it.note = "the save is no longer on both sides";
        return it;
    }
    it.local_mtime = r.local.at(suffix).mtime;
    it.remote = r.remote.at(suffix);
    it = r.apply(suffix, c, it);
    r.persist();
    return it;
}

}  // namespace psp_cloud
