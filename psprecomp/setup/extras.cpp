#include "extras.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "install.h"
#ifndef __ANDROID__
#include "psp_tex_pack.h"   // psp_astc_selftest (the smaller texture pack's check)
#endif
#include "proc.h"

namespace setup {
namespace fs = std::filesystem;

namespace {
std::string join(const std::string& a, const std::string& b) { return (fs::path(a) / b).string(); }

std::string esc(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}

// ---- the list. Order = order on the pages and of the install steps.
std::vector<Extra> make_extras() {
    std::vector<Extra> v;

    {   // HD textures: our pack (our upscales, schindlershadow/dissidia-hd-textures), downloaded into mods/texpacks/recomp-hd. Several packs can be installed side by
        // side (mods/texpacks/<id>, runtime/include/psp_texpacks.h); the game applies one, picked in Settings > Graphics > Texture Pack.
        Extra e;
        e.key = "hd_textures";
        e.need_bytes = 3LL << 30;
        e.feature = "hd_textures";
        e.title = "HD textures (Dissidia Recomp HD)";
        e.help = "Downloads our HD texture pack (about 1.1 GB): AI upscales of the game's textures. "
                 "Credits: AI upscales by schindlershadow made with Real-ESRGAN (Xintao Wang et al., github.com/xinntao/Real-ESRGAN, BSD-3-Clause). "
                 "The game uses one pack, picked in Settings > Graphics > Texture Pack.";
        e.android_help = " On a phone it is about 0.7 GB (the textures come in the phone GPU format ASTC). WiFi is best; needs about 2 GB free while unpacking.";
        e.icon = "texture";
        e.def = "1";
        e.reapply = Extra::Redo;
        // Our pack: mods/texpacks/recomp-hd in the game's folder (Android: the game's own copy; the work folder keeps none), or the one pack
        // an older release kept in mods/textures (fetch_textures.py moves it into texpacks the next time it runs): no new download for it.
        e.present = [](const ExtraCtx& c) {
            std::error_code ec;
            for (const fs::path& base : {fs::path(c.game_files()), fs::path(c.workdir)})
                if (fs::is_directory(base / "mods/texpacks/recomp-hd", ec) || fs::is_regular_file(base / "mods/textures/textures.ini", ec)) return true;
            return false;
        };
        e.remove = [](const ExtraCtx& c) {   // only our pack: packs the player added stay
            std::vector<std::string> out;
            for (const fs::path& base : {fs::path(c.game_files()), fs::path(c.workdir)}) {
                out.push_back((base / "mods/texpacks/recomp-hd").string());
                std::ifstream src(base / "mods/textures/.source.json");   // an older release's single pack, if it is ours
                std::string j((std::istreambuf_iterator<char>(src)), std::istreambuf_iterator<char>());
                if (j.find("\"pack\": \"ai\"") != std::string::npos) out.push_back((base / "mods/textures").string());
            }
            return out;
        };
        e.steps = [](const ExtraCtx& c, const Options& o, std::vector<Step>& p) {
            if (!c.android) {   // fetch_textures.py downloads and unpacks in one go
                const Extra* astc = find_extra("hd_astc");
                if (astc && o.on("hd_astc") && extra_problem(*astc).empty()) {   // our upscales as ASTC: the PNGs are not downloaded
                    p.push_back(c.tool("Downloading the HD textures", "Downloads the Dissidia Recomp HD textures in the smaller ASTC format (about 0.7 GB).",
                                       "fetch_textures.py", {c.workdir, "--pack", "ai", "--format", "astc"}, 0.06));
                    return;
                }
                p.push_back(c.tool("Downloading the HD textures", "Downloads the Dissidia Recomp HD textures (about 1.1 GB).",
                                   "fetch_textures.py", {c.workdir, "--pack", "ai"}, 0.06));
                return;
            }
            const std::string mods = join(c.workdir, "mods");
            std::error_code ec;
            fs::create_directories(mods, ec);
            const std::vector<std::pair<std::string, std::string>> files = {   // phones: our upscales as ASTC (the astc branch, about half the PNGs' size; issue #145)
                {"https://codeload.github.com/schindlershadow/dissidia-hd-textures/zip/astc", join(mods, ".hdtextures.zip")}};
            p.push_back(c.download("Downloading the HD textures", "Downloads the Dissidia Recomp HD textures (about 0.7 GB). WiFi is best.", files, 0.25));
            p.push_back(c.tool("Unpacking the HD textures", "Unpacks the textures into the mods folder.", "fetch_textures.py",
                               {c.workdir, "--pack", "ai", "--format", "astc", "--consume-zips", "--ids-zip", join(mods, ".hdtextures.zip")}, 0.06));
        };
        v.push_back(e);
    }
    {   // PCs: our upscales as ASTC instead of PNG (phones always get ASTC). Offered only when this PC passes the decoder's check.
        Extra e;
        e.key = "hd_astc";
        e.parent = "hd_textures";
        e.feature = "hd_textures";
        e.android = false;
        e.title = "Smaller HD textures (ASTC)";
        e.help = "Downloads our AI upscales in the compressed ASTC format instead of PNG: about 920 MB instead of 1.1 GB on disk, and they load "
                 "faster. Almost no visible difference (each texture is checked against its PNG). Offered because this PC passed the check.";
        e.def = "0";
#ifndef __ANDROID__   // a PC-only switch: the phone setup app does not link the decoder
        e.problem = [] {
            std::string why;
            double ms = 0;
            if (!psp_astc_selftest(&why, &ms)) return why.empty() ? std::string("the ASTC check failed") : why;
            std::fprintf(stderr, "[setup] ASTC decode %.1f ms per megapixel\n", ms);
            return std::string();
        };
#endif
        v.push_back(e);
    }
    {   // the player's own texture pack archive, added next to the installed packs (an action: it can be done again for another pack)
        Extra e;
        e.key = "texture_add";
        e.need_bytes = 1LL << 30;
        e.feature = "hd_textures";
        e.title = "Add your own texture pack";
        e.help = "Installs a PPSSPP-style Dissidia 012 texture pack from one compressed file (a textures.ini with "
                 "its PNG files). You pick the file next. It is added next to the installed packs and used "
                 "from the next start. Turn this on again to add another.";
        e.icon = "texture";
        e.def = "0";
        e.action = true;
        e.disc = {"texture_file", "Your texture pack", "Texture pack", "A texture pack file",
                  "A Dissidia 012 texture pack in PPSSPP format (textures.ini and PNG files). US release (ULUS10566) packs fit best. "
                  "It is only read once.",
                  "Valid: a pack with a textures.ini",
                  "The archive must hold a textures.ini. On a PC .7z and .rar work too when 7-Zip "
                  "can unpack them; on Android pick a .zip.",
                  ".zip (PC: also .7z / .rar)", "textures.ini"};
        e.disc.patterns = {".zip", ".7z", ".rar"};
        e.disc.filter_name = "Texture packs";
        e.disc.check = texture_pack_problem;
        e.steps = [](const ExtraCtx& c, const Options& o, std::vector<Step>& p) {
            std::vector<std::string> args = {c.workdir, "--pack", "file", "--zip", o.get("texture_file")};
            if (!o.get("texture_file_name").empty()) args.insert(args.end(), {"--name", o.get("texture_file_name")});   // Android: the picked file's name
            p.push_back(c.tool("Installing your texture pack", "Unpacks the texture pack you picked next to the installed packs.", "fetch_textures.py", args, 0.06));
        };
        v.push_back(e);
    }
    {   // Japanese voices from an undub / Japanese disc
        Extra e;
        e.key = "jp_audio";
        e.need_bytes = 1LL << 30;
        e.feature = "jp_audio";
        e.title = "Japanese voices (undub)";
        e.help = "Adds the Japanese voices and movies from a second disc image (an undub ISO) that you pick next. "
                 "Credit: the movies keep the English picture with the Japanese sound, VCKing101's method (github.com/VCKing101/Dissidia012-pc, MIT).";
        e.icon = "voice";
        e.disc = {"undub_iso", "The undub file", "Japanese voices", "A second disc image",
                  "A .iso or .cso of a Japanese or undub Dissidia 012. It is only read once; your own disc stays the base.",
                  "Valid: the undub / Japanese disc",
                  "A Dissidia 012 image with the Japanese voices (Japanese release or undub). English-voice discs and other games are refused.",
                  ".iso or .cso", "Japanese / undub"};
        e.disc.check = undub_disc_problem;   // a Dissidia 012 without the English voices
        e.steps = [](const ExtraCtx& c, const Options& o, std::vector<Step>& p) {
            p.push_back(c.tool("Extracting the Japanese voices", "Adds the Japanese voices and movies from the undub disc.", "jp_audio.py",
                               {"--iso", o.get("undub_iso"), "--work", c.workdir}, 0.05));
        };
        v.push_back(e);
    }
    {   // Bartz's eight moves of Dissidia (2008), rebuilt from the player's two discs
        Extra e;
        e.key = "d1_moves";
        e.need_bytes = 1LL << 30;
        e.feature = "d1_moves";
        e.title = "Bartz: Dissidia 1 moves";
        e.help = "Gives Bartz the eight moves he had in the first Dissidia, next to his 012 kit. "
                 "Needs your Dissidia 1 (2008) disc image, picked next. Settings > Mods in the game turns them off and on. Online, players without them "
                 "receive what they need from you.";
        e.icon = "sword";
        e.disc = {"d1_iso", "Dissidia 1 disc", "Bartz's Dissidia 1 moves", "A Dissidia 1 disc image",
                  "A .iso of your own Dissidia Final Fantasy (2008). It is only read once. The app ships only small patches, not game data.",
                  "Valid: the US release",
                  "Dissidia Final Fantasy (USA, ULUS-10437) as an uncompressed .iso, with a US Dissidia 012. Other releases are refused.",
                  ".iso", "US"};
        e.disc.check = d1_disc_problem;   // Dissidia Final Fantasy (USA, ULUS-10437) only
        e.steps = [](const ExtraCtx& c, const Options& o, std::vector<Step>& p) {
            p.push_back(c.tool("Adding Bartz's Dissidia 1 moves",
                               "Adds Bartz's eight moves from your Dissidia 1 disc.",
                               "d1_moves.py", {"install", "--d1", o.get("d1_iso"), "--work", c.workdir}, 0.01));
        };
        e.update_steps = [](const ExtraCtx& c, const Options&, std::vector<Step>& p) {
            // the disc image is not kept in the options after a run: the install recorded where it read it from (mod.json source_disc)
            Step st = c.tool("Updating Bartz's Dissidia 1 moves", "Brings the moves up to this release (nothing happens when they are current).",
                             "d1_moves.py", {"install", "--work", c.workdir, "--if-outdated", "--near", c.near_disc}, 0.01);
            st.optional = true;
            p.push_back(st);
        };
        v.push_back(e);
    }
    {   // the Dissidia NT character models and animations, built on this machine from the player's own NT install (tools/nt_mod.py; nothing of NT ships)
        Extra e;
        e.key = "nt_models";
        e.need_bytes = 5LL << 30;
        e.feature = "nt_models";
        e.title = "Dissidia NT models and animations";
        e.help = "Builds the models of 27 fighters, or of those you choose, from Dissidia Final Fantasy NT, with their intro and victory animations. Needs Dissidia NT installed through Steam on "
                 "this PC: the free edition (DISSIDIA FINAL FANTASY NT Free Edition) is enough and is found by itself. Needs 3 GB of free memory. You can "
                 "cancel and go on later. For your own use only.";
        e.icon = "crystal";
        e.android = false;   // built on a PC (memory, time); a phone gets it from the PC later
        e.reapply = Extra::Redo;
        // mods/.nt_models: written once the player chose this extra; "all" = every fighter is there and current. "part" (cancelled, a fighter
        // failed, an update made some outdated): the next Change extras with it on builds the rest. Without it (single fighters built with
        // nt_mod.py --recipe) nothing here touches those.
        const auto marker = [](const ExtraCtx& c) { std::string s; std::ifstream(fs::path(c.workdir) / "mods/.nt_models") >> s; return s; };
        e.present = [marker](const ExtraCtx& c) { return marker(c) == "all"; };
        e.off_steps = [marker](const ExtraCtx& c, std::vector<Step>& p) {
            if (!marker(c).empty()) p.push_back(c.tool("Removing the Dissidia NT models", "Deletes the NT models. Your own mods stay.", "nt_mod.py", {"remove", "--work", c.workdir}, 0.02));
        };
        e.steps = [](const ExtraCtx& c, const Options& o, std::vector<Step>& p) {
            std::vector<std::string> args = {"install", "--work", c.workdir, "--only", o.get("nt_fighters")};
            const bool animations = o.on("nt_animations_only");
            if (animations) args.push_back("--animations");
            if (!o.on("nt_gpu")) args.push_back("--no-gpu");
            Step st = animations ? c.tool("Building the Dissidia NT animations", "Builds the intro and victory animations from your Dissidia NT install. Finished fighters are kept if you cancel.",
                                          "nt_mod.py", args, 0.12)
                                 : c.tool("Building the Dissidia NT models", "Builds the fighters from your Dissidia NT install. This takes long; finished fighters are kept if you cancel.",
                                          "nt_mod.py", args, 2.0);
            st.optional = true;   // no NT install, a fighter that fails: the game and the other fighters are fine, and the end page says what is missing
            p.push_back(st);
        };
        e.update_steps = [](const ExtraCtx& c, const Options& o, std::vector<Step>& p) {
            std::vector<std::string> args = {"install", "--work", c.workdir, "--if-outdated"};
            if (!o.get("nt_gpu").empty() && !o.on("nt_gpu")) args.push_back("--no-gpu");
            Step st = c.tool("Updating the Dissidia NT models", "Rebuilds the installed fighters this release improves. The old ones keep working if you cancel.",
                             "nt_mod.py", args, 0.12);
            st.optional = true;
            p.push_back(st);
        };
        e.update_at_start = false;
        v.push_back(e);
        Extra a;
        a.key = "nt_animations_only";
        a.parent = "nt_models";
        a.feature = "nt_models";
        a.title = "Animations only";
        a.help = "Keeps the original models. Only Dissidia NT's intro, victory and defeat animations and cameras are added, which are built in minutes.";
        a.icon = "crystal";
        a.android = false;
        a.def = "0";
        v.push_back(a);
        Extra f;
        f.key = "nt_fighters";
        f.parent = "nt_models";
        f.feature = "nt_models";
        f.title = "Fighters";
        f.help = "Choose which fighters are taken from Dissidia NT. The others stay as they are in the original.";
        f.icon = "crystal";
        f.android = false;
        f.picks = true;
        f.def = "all";
        v.push_back(f);
        Extra g;
        g.key = "nt_gpu";
        g.parent = "nt_models";
        g.feature = "nt_models";
        g.title = "Use the graphics card if it helps";
        g.help = "The graphics card helps when that saves a minute or more. The installer measures it (a 6 MB download); otherwise the processor builds the models alone. "
                 "Turn it off if your graphics driver makes trouble.";
        g.icon = "crystal";
        g.android = false;
        g.def = "1";
        v.push_back(g);
    }
    return v;
}

bool offered(const Extra& e, const Layout& l, bool android) {
    return (android ? e.android : e.desktop) && (e.feature.empty() || feature_available(l, e.feature)) && extra_problem(e).empty();
}

bool is_on(const Extra& e, const Options& o) {
    std::string v = o.get(e.key);
    return e.choices.empty() ? v == "1" : !v.empty() && v != "0";
}

// Does `e` need its disc / file for these options? On (and, for a sub-choice, its parent on) and, with ExtraDisc::when, set to that value.
bool disc_wanted(const Extra& e, const Options& o) {
    if (e.disc.key.empty() || !is_on(e, o)) return false;
    if (!e.parent.empty()) {
        const Extra* parent = find_extra(e.parent);
        if (parent && !is_on(*parent, o)) return false;
    }
    return e.disc.when.empty() || o.get(e.key) == e.disc.when;
}

// a sub-choice (texture pack) changed
bool children_changed(const Extra& e, const Options& now, const Options& prev) {
    for (const Extra& c : extras())
        if (c.parent == e.key && now.get(c.key) != prev.get(c.key)) return true;
    return false;
}
}  // namespace

const std::vector<Extra>& extras() {
    static const std::vector<Extra> list = make_extras();
    return list;
}

namespace {
std::map<std::string, std::string>& problem_cache() { static std::map<std::string, std::string> m; return m; }
std::mutex& problem_mu() { static std::mutex m; return m; }
std::function<std::string(const Extra&)>& source_checker() { static std::function<std::string(const Extra&)> f; return f; }
}  // namespace

const std::string& extra_problem(const Extra& e) {
    static const std::string none;
    std::lock_guard<std::mutex> lk(problem_mu());   // the desktop wizard warms this up on a thread (the source check is a download)
    auto& cache = problem_cache();
    auto it = cache.find(e.key);
    if (it != cache.end()) return it->second;
    if (!e.problem && (e.check_url.empty() || !source_checker())) return none;
    std::string why = e.problem ? e.problem() : std::string();
    if (why.empty() && !e.check_url.empty() && source_checker()) why = source_checker()(e);
    it = cache.emplace(e.key, why).first;
    std::fprintf(stderr, "[setup] %s check: %s\n", e.key.c_str(), it->second.empty() ? "ok" : it->second.c_str());
    return it->second;
}

void set_extra_problem(const std::string& key, const std::string& why) {
    std::lock_guard<std::mutex> lk(problem_mu());
    problem_cache()[key] = why;
    std::fprintf(stderr, "[setup] %s check: %s\n", key.c_str(), why.empty() ? "ok" : why.c_str());
}

void set_source_checker(std::function<std::string(const Extra&)> f) { source_checker() = std::move(f); }

const Extra* find_extra(const std::string& key) {
    for (const Extra& e : extras())
        if (e.key == key) return &e;
    return nullptr;
}

std::string Options::get(const std::string& key) const {
    const Extra* e = find_extra(key);
    auto it = extras.find(key);
    if (it != extras.end()) {
        if (!e || e->choices.empty()) return it->second;
        for (const ExtraChoice& c : e->choices)   // a choice a newer release no longer has (a pack an older release offered): the default
            if (c.value == it->second) return it->second;
    }
    return e ? e->def : "";
}

void Options::clear_discs() {   // after a run: picked files are no longer valid, and actions (add a texture pack) are done
    for (const Extra& e : setup::extras()) {
        if (!e.disc.key.empty()) extras.erase(e.disc.key);
        if (e.action) extras.erase(e.key);
    }
    extras.erase("texture_file_name");
}

void Options::clear_actions() {
    for (const Extra& e : setup::extras())
        if (e.action) {
            extras.erase(e.key);
            if (!e.disc.key.empty()) extras.erase(e.disc.key);
        }
    extras.erase("texture_file_name");
}

Step ExtraCtx::tool(const std::string& label, const std::string& explain, const std::string& script, const std::vector<std::string>& args, double weight) const {
    Step s;
    s.label = label;
    s.explain = explain;
    s.argv = {l.python, join(l.game_dir, "tools/" + script)};
    s.argv.insert(s.argv.end(), args.begin(), args.end());
#ifdef __ANDROID__
    if (android) s.env = android_env(l, workdir);
    else
#endif
        s.env = {{"PYTHONUNBUFFERED", "1"}};
    s.weight = weight;
    return s;
}

Step ExtraCtx::download(const std::string& label, const std::string& explain, const std::vector<std::pair<std::string, std::string>>& files, double weight) const {
    if (android) {
        Step s;
        s.label = label;
        s.explain = explain;
        s.downloads = files;
        s.weight = weight;
        return s;
    }
    std::vector<std::string> args;
    for (auto& f : files) { args.push_back(f.first); args.push_back(f.second); }
    return tool(label, explain, "download.py", args, weight);
}

std::string ExtraCtx::game_files() const {
#ifdef __ANDROID__
    if (android) return android_game_dir();
#endif
    return workdir;
}

void plan_extra_steps(std::vector<Step>& p, const ExtraCtx& ctx, const Options& now, const Options* prev) {
    for (const Extra& e : extras()) {
        if (!e.parent.empty() || !e.steps || !offered(e, ctx.l, ctx.android)) continue;   // sub-choices belong to their parent's steps
        const bool on = is_on(e, now), was = prev && is_on(e, *prev);
        bool missing = false;   // a sub-choice built from a file (the own texture pack) that was not picked: nothing to install it from,
        for (const Extra& c : extras())   // so the installed variant stays as it is
            if (c.parent == e.key && disc_wanted(c, now) && now.get(c.disc.key).empty()) missing = true;
        if (on && missing) continue;
        if (e.reapply == Extra::Redo && prev) {
            const bool changed = !was || children_changed(e, now, *prev);
            const bool there = e.present ? e.present(ctx) : false;
            if (e.remove && (was || there) && (!on || changed)) {   // off, or another variant: the old files must not stay
                std::vector<std::string> paths = e.remove(ctx);   // deleted by a step (build thread, progress page), never while planning
                paths.erase(std::remove_if(paths.begin(), paths.end(), [](const std::string& q) { std::error_code ec; return !fs::exists(q, ec); }), paths.end());
                if (!paths.empty())
                    p.push_back(ctx.tool("Removing " + e.title, "Deletes the files of " + e.title + " that are installed (turned off, or about to be installed again).",
                                         "remove_paths.py", paths, 0.02));
            }
            if (e.off_steps && !on) e.off_steps(ctx, p);
            if (!on || (!changed && there)) continue;
        } else if (!on) {
            continue;
        } else if (prev && was && e.disc.key.empty()) {
            continue;   // Once, no disc: already added
        }
        if (!e.disc.key.empty() && now.get(e.disc.key).empty()) continue;   // already added earlier (no new disc), or not picked
        e.steps(ctx, now, p);
    }
}

void plan_update_extra_steps(std::vector<Step>& p, const ExtraCtx& ctx, const Options& now) {
    for (const Extra& e : extras())
        if (e.update_steps && e.parent.empty() && offered(e, ctx.l, ctx.android)) e.update_steps(ctx, now, p);   // on or not: an older install is migrated whatever the options say
}

std::string migrate_included_mods(const Layout& l, const std::string& workdir, const std::string& near_disc) {
    ExtraCtx ctx{l, workdir, false, near_disc};
    std::vector<Step> steps;
    for (const Extra& e : extras())
        if (e.update_steps && e.update_at_start && e.parent.empty() && offered(e, l, false)) e.update_steps(ctx, Options(), steps);
    std::string notes;
    for (const Step& st : steps) {
        Proc pr;
        if (!pr.start(st.argv, st.env, "")) continue;
        std::string line;
        while (pr.busy()) {
            while (pr.read_line(line)) if (line.compare(0, 5, "NOTE:") == 0 || line.compare(0, 10, "NEED_DISC ") == 0 || line.find("have an update") != std::string::npos) notes += line + "\n";
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        while (pr.read_line(line)) if (line.compare(0, 5, "NOTE:") == 0 || line.compare(0, 10, "NEED_DISC ") == 0 || line.find("have an update") != std::string::npos) notes += line + "\n";
    }
    return notes;
}

std::vector<std::string> extras_needing_update_disc(const Layout& l, const std::string& workdir, bool android) {
    ExtraCtx ctx{l, workdir, android, ""};
    std::vector<Step> steps;
    plan_update_extra_steps(steps, ctx, Options());
    std::vector<std::string> keys;
    for (Step st : steps) {
        st.argv.push_back("--check");   // the tool only reports (NEED_DISC <key> ... / UPDATE_READY / up to date), nothing is changed
        Proc pr;
        if (!pr.start(st.argv, st.env, "")) continue;
        std::string line;
        auto take = [&] {
            while (pr.read_line(line))
                if (line.compare(0, 10, "NEED_DISC ") == 0) {
                    const std::string k = line.substr(10, line.find(' ', 10) - 10);
                    if (find_extra(k) && std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
                }
        };
        for (int i = 0; pr.busy() && i < 1500; i++) { take(); std::this_thread::sleep_for(std::chrono::milliseconds(20)); }   // at most ~30 s
        if (pr.busy()) pr.kill();
        take();
    }
    return keys;
}

std::vector<std::string> extras_needing_disc(const Layout& l, bool android, const Options& now, const Options* prev) {
    std::vector<std::string> keys;
    for (const Extra& e : extras()) {
        if (!offered(e, l, android) || !disc_wanted(e, now)) continue;
        if (prev && disc_wanted(e, *prev) && !e.action) continue;   // already added from that file: not needed again (its files stay)
        if (now.get(e.disc.key).empty()) keys.push_back(e.key);
    }
    return keys;
}

std::string extra_disc_problem(const std::string& key, const std::string& path) {
    const Extra* e = find_extra(key);
    return e && e->disc.check ? e->disc.check(path) : "";
}

std::string find_extra_disc(const std::string& key, const std::string& near_file) {
    const Extra* e = find_extra(key);
    if (!e || !e->disc.check || e->disc.patterns.empty() || e->disc.patterns.front() != ".iso" || near_file.empty() || near_file.compare(0, 3, "fd:") == 0) return "";
    std::error_code ec;
    const fs::path dir = fs::path(near_file).parent_path();
    if (dir.empty() || !fs::is_directory(dir, ec)) return "";
    std::vector<std::string> files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2) || it->file_size(e2) < 32768u) continue;   // not an empty / tiny file (a disc image is hundreds of MB)
        std::string ext = it->path().extension().string();
        for (char& c : ext) c = (char)std::tolower((unsigned char)c);
        for (const std::string& p : e->disc.patterns) if (ext == p) { files.push_back(it->path().string()); break; }
    }
    std::sort(files.begin(), files.end());
    if (files.size() > 40) files.resize(40);
    for (const std::string& f : files)
        if (e->disc.check(f).empty()) return f;   // the id / voices match: this is the disc the extra needs
    return "";
}

std::string extras_json(const Layout& l, bool android) {
    std::string o = "[";
    bool first = true;
    for (const Extra& e : extras()) {
        if (!(android ? e.android : e.desktop)) continue;
        if (!first) o += ",";
        first = false;
        o += "{\"key\":" + esc(e.key) + ",\"title\":" + esc(e.title) + ",\"help\":" + esc(e.help + (android ? e.android_help : "")) + ",\"icon\":" + esc(e.icon) +
             ",\"def\":" + esc(e.def) + ",\"parent\":" + esc(e.parent) + ",\"action\":" + (e.action ? "true" : "false") + ",\"available\":" + (offered(e, l, android) ? "true" : "false") +
             ",\"check_url\":" + esc(e.check_url) + ",\"check_sha256\":" + esc(e.check_sha256) + ",\"choices\":[";
        for (size_t i = 0; i < e.choices.size(); i++)
            o += (i ? "," : "") + std::string("{\"value\":") + esc(e.choices[i].value) + ",\"label\":" + esc(e.choices[i].label) + ",\"help\":" + esc(e.choices[i].help) + "}";
        o += "]";
        if (!e.disc.key.empty())
            o += ",\"disc\":{\"key\":" + esc(e.disc.key) + ",\"title\":" + esc(e.disc.page_title) + ",\"eyebrow\":" + esc(e.disc.eyebrow) + ",\"what\":" + esc(e.disc.what) +
                 ",\"what_help\":" + esc(e.disc.what_help) + ",\"valid\":" + esc(e.disc.valid) + ",\"valid_help\":" + esc(e.disc.valid_help) + ",\"exts\":" + esc(e.disc.exts) + ",\"valid_short\":" + esc(e.disc.valid_short) + ",\"when\":" + esc(e.disc.when) + ",\"filter_name\":" + esc(e.disc.filter_name) + ",\"patterns\":[" + [&] {
                     std::string a;
                     for (size_t i = 0; i < e.disc.patterns.size(); i++) a += (i ? "," : "") + esc(e.disc.patterns[i]);
                     return a; }() + "]}";
        o += "}";
    }
    return o + "]";
}

}  // namespace setup
