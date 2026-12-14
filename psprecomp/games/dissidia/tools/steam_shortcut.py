#!/usr/bin/env python3
"""steam_shortcut.py - put the native build in the Steam library as "Dissidia 012 Duodecim Recompiled", with its artwork.

    steam_shortcut.py <launcher> [--name NAME] [--art DIR] [--match-dir DIR ...] [--launch-options OPTS]
                      [--steam-dir DIR] [--yes] [--dry-run]

Runs on the host (SteamOS' own python3, standard library only), in Desktop Mode. For every Steam account on this
machine (<steam>/userdata/<id>/config):

  * shortcuts.vdf: adds a non-Steam shortcut to <launcher> named NAME, or updates the one that is already ours. Ours
    = its target is <launcher>, or lies under a --match-dir, or its name is one this project used before
    ("play.sh", "run.sh", "run.py", "Dissidia 012 (native)", NAME). The first match keeps its app id, play time,
    collections and Launch Options (unless --launch-options is given); further matches are duplicates and removed.
    The file is backed up once, to shortcuts.vdf.before-tredecim.
  * grid/: the artwork from --art (default: ../steam next to this script) under the shortcut's app id:
        capsule.png -> <id>p.png (portrait)   wide.png -> <id>.png      hero.png -> <id>_hero.png
        logo.png    -> <id>_logo.png + <id>.json (logo pinned bottom left)    icon.png -> <id>_icon.png (+ shortcut icon)

Steam keeps its shortcut list in memory and writes it back when it exits, so it must not be running while the file
is changed (the same for localconfig.vdf, where Steam Input is switched off for the shortcut once, unless
--keep-steam-input): if it is, this asks to close it (steam -shutdown), waits, writes, and starts it again. Never from Game
Mode (Steam *is* the session there), so run it in Desktop Mode.
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_ART = os.path.normpath(os.path.join(HERE, "..", "steam"))
NAME = "Dissidia 012 Duodecim Recompiled"
OLD_NAMES = {"play.sh", "run.sh", "run.py", "dissidia 012 (native)", "dissidia 012", "dissidia",
             "dissidia trēdecim"}                                 # the old name: renamed in place, play time kept
ART = (("capsule.png", "{id}p.png"), ("wide.png", "{id}.png"), ("hero.png", "{id}_hero.png"),
       ("logo.png", "{id}_logo.png"), ("icon.png", "{id}_icon.png"))
LOGO_POS = {"nVersion": 1, "logoPosition": {"pinnedPosition": "BottomLeft", "nWidthPct": 42, "nHeightPct": 60}}

# ------------------------------------------------------------------ binary KeyValues (shortcuts.vdf)
# A node is a list of [type, key, value]; type 0 = nested node, 1 = string, 2 = int32, others kept as raw bytes.
SIZES = {3: 4, 4: 4, 6: 4, 7: 8, 10: 8}


def _cstr(b, i):
    j = b.index(b"\0", i)
    return b[i:j].decode("utf-8", "surrogateescape"), j + 1


def kv_parse(b, i=0):
    node = []
    while True:
        t = b[i]
        i += 1
        if t == 8:
            return node, i
        key, i = _cstr(b, i)
        if t == 0:
            val, i = kv_parse(b, i)
        elif t == 1:
            val, i = _cstr(b, i)
        elif t == 2:
            val = struct.unpack_from("<i", b, i)[0]
            i += 4
        elif t in SIZES:
            val = b[i:i + SIZES[t]]
            i += SIZES[t]
        else:
            raise ValueError("shortcuts.vdf: unknown field type %d at byte %d" % (t, i - 1))
        node.append([t, key, val])


def kv_dump(node):
    out = bytearray()
    for t, key, val in node:
        out.append(t)
        out += key.encode("utf-8", "surrogateescape") + b"\0"
        if t == 0:
            out += kv_dump(val)
        elif t == 1:
            out += val.encode("utf-8", "surrogateescape") + b"\0"
        elif t == 2:
            out += struct.pack("<i", val)
        else:
            out += val
    out.append(8)
    return bytes(out)


def kv_get(node, key, default=None):
    for t, k, v in node:
        if k.lower() == key.lower():
            return v
    return default


def kv_set(node, key, t, val):
    for e in node:
        if e[1].lower() == key.lower():
            e[0], e[2] = t, val
            return
    node.append([t, key, val])


def load_shortcuts(path):
    if not os.path.exists(path) or os.path.getsize(path) == 0:
        return [[0, "shortcuts", []]]
    root, _ = kv_parse(open(path, "rb").read())
    if not root or root[0][1].lower() != "shortcuts" or root[0][0] != 0:
        raise ValueError("%s: no 'shortcuts' list at the top" % path)
    return root

# ------------------------------------------------------------------ our entry


def app_id(exe, name):
    """Steam's id for a non-Steam shortcut: crc32(Exe + AppName) with the top bit set (the grid files use it
    unsigned; shortcuts.vdf stores it as a signed int32)."""
    return (zlib.crc32((exe + name).encode("utf-8")) & 0xFFFFFFFF) | 0x80000000


def signed(v):
    return v - (1 << 32) if v >= 1 << 31 else v


def unq(s):
    return s.strip().strip('"')


def is_ours(entry, launcher, match_dirs, name):
    exe = os.path.realpath(os.path.expanduser(unq(kv_get(entry, "Exe", "") or "")))
    if exe == launcher:
        return True
    if any(exe == d or exe.startswith(d + os.sep) for d in match_dirs):
        return True
    an = (kv_get(entry, "AppName", "") or kv_get(entry, "appname", "") or "").strip().lower()
    return an in OLD_NAMES or an == name.lower()


def new_entry():
    return [[2, "appid", 0], [1, "AppName", ""], [1, "Exe", ""], [1, "StartDir", ""], [1, "icon", ""],
            [1, "ShortcutPath", ""], [1, "LaunchOptions", ""], [2, "IsHidden", 0], [2, "AllowDesktopConfig", 1],
            [2, "AllowOverlay", 1], [2, "OpenVR", 0], [2, "Devkit", 0], [1, "DevkitGameID", ""],
            [2, "DevkitOverrideAppID", 0], [2, "LastPlayTime", 0], [1, "FlatpakAppID", ""], [0, "tags", []]]


def update_user(cfg, a, launcher, match_dirs, log):
    """Add/update the shortcut in <cfg>/shortcuts.vdf and copy the artwork into <cfg>/grid. Returns the app id."""
    path = os.path.join(cfg, "shortcuts.vdf")
    root = load_shortcuts(path)
    lst = root[0][2]
    exe = '"%s"' % launcher
    ours = [e for e in lst if e[0] == 0 and is_ours(e[2], launcher, match_dirs, a.name)]
    if ours:
        keep = ours[0]
        ent = keep[2]
        aid = kv_get(ent, "appid")
        if aid is None or aid == 0:
            aid = signed(app_id(exe, a.name))
        log("  updating shortcut '%s' -> '%s' (app id %d)" % (kv_get(ent, "AppName", "?"), a.name, aid & 0xFFFFFFFF))
        for dup in ours[1:]:
            log("  removing duplicate shortcut '%s' (%s)" % (kv_get(dup[2], "AppName", "?"), kv_get(dup[2], "Exe", "?")))
            lst.remove(dup)
    else:
        ent = new_entry()
        aid = signed(app_id(exe, a.name))
        keep = [0, "", ent]
        lst.append(keep)
        log("  adding shortcut '%s' (app id %d)" % (a.name, aid & 0xFFFFFFFF))
    for i, e in enumerate(lst):                                   # entries are keyed "0", "1", ... in order
        e[1] = str(i)
    uid = aid & 0xFFFFFFFF
    grid = os.path.join(cfg, "grid")
    icon = os.path.join(grid, "%d_icon.png" % uid)
    kv_set(ent, "appid", 2, aid)
    kv_set(ent, "AppName", 1, a.name)
    kv_set(ent, "Exe", 1, exe)
    kv_set(ent, "StartDir", 1, '"%s"' % os.path.dirname(launcher))
    kv_set(ent, "icon", 1, icon)
    if a.launch_options is not None:
        kv_set(ent, "LaunchOptions", 1, a.launch_options)
    elif kv_get(ent, "LaunchOptions") is None:
        kv_set(ent, "LaunchOptions", 1, "")
    data = kv_dump(root)
    kv_parse(data)                                                # round-trip check before touching the file
    if a.dry_run:
        log("  (dry run) would write %s and %d pictures to %s" % (path, len(ART), grid))
        return uid
    os.makedirs(grid, exist_ok=True)
    for src, dst in ART:
        s = os.path.join(a.art, src)
        if not os.path.exists(s):   # a release has no drawn artwork: the game's own icon and background instead
            alt = {"icon.png": a.icon, "wide.png": a.pic1, "hero.png": a.pic1}.get(src)
            if alt and os.path.exists(alt):
                s = alt
        if os.path.exists(s):
            shutil.copyfile(s, os.path.join(grid, dst.format(id=uid)))
        else:
            log("  note: no %s artwork, skipped" % src)
    with open(os.path.join(grid, "%d.json" % uid), "w") as f:
        json.dump(LOGO_POS, f)
    bak = path + ".before-tredecim"
    if os.path.exists(path) and not os.path.exists(bak):
        shutil.copyfile(path, bak)
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)
    log("  wrote %s, artwork in %s" % (path, grid))
    if not a.keep_steam_input:
        steam_input_off(cfg, aid, a, log)
    return uid

# ------------------------------------------------------------------ Steam Input off (localconfig.vdf)
# Steam picks the controller layout from the focused window and sees focus only on X11 windows, so for our native Wayland
# window it applies the desktop layout and its virtual pad sends the game nothing. With Steam Input off for the shortcut
# Steam leaves the pad alone and the game reads it directly. The per-game switch is
# UserLocalConfigStore/apps/"<signed app id>"/UseSteamControllerConfig "0" in <cfg>/localconfig.vdf (text KeyValues).
# Set only when the shortcut has no value yet, so a choice made later in Steam's game properties wins.

def _vdf_tokens(t):
    """(kind, start, end, text) for every quoted string, { and } in text KeyValues; // comments skipped."""
    i, n = 0, len(t)
    while i < n:
        c = t[i]
        if c == '"':
            j = i + 1
            while j < n and t[j] != '"':
                j += 2 if t[j] == "\\" else 1
            yield ("s", i, j + 1, t[i + 1:j])
            i = j + 1
        elif c in "{}":
            yield (c, i, i + 1, c)
            i += 1
        elif c == "/" and t.startswith("//", i):
            e = t.find("\n", i)
            i = n if e < 0 else e
        else:
            i += 1


def _vdf_find(t, path):
    """Spans of the block at path (a list of keys from the root): returns (open_brace_end, close_brace_start) of the
    deepest block found and how many keys of path matched."""
    toks = list(_vdf_tokens(t))
    lo, hi, depth_found = 0, len(t), 0
    k = 0
    while depth_found < len(path):
        found = None
        depth = 0
        while k < len(toks):
            kind, a, b, txt = toks[k]
            if kind == "{":
                depth += 1
            elif kind == "}":
                if depth == 0:
                    break
                depth -= 1
            elif depth == 0 and txt.lower() == path[depth_found].lower() and k + 1 < len(toks) and toks[k + 1][0] == "{":
                found = k + 1
                break
            elif depth == 0 and k + 1 < len(toks) and toks[k + 1][0] == "s":
                k += 1                                               # skip a key's value
            k += 1
        if found is None:
            return lo, hi, depth_found
        d, m = 0, found
        while m < len(toks):
            if toks[m][0] == "{":
                d += 1
            elif toks[m][0] == "}":
                d -= 1
                if d == 0:
                    break
            m += 1
        lo, hi = toks[found][2], toks[m][1]
        k = found + 1
        depth_found += 1
    return lo, hi, depth_found


def steam_input_off(cfg, aid, a, log):
    path = os.path.join(cfg, "localconfig.vdf")
    if not os.path.exists(path):
        log("  note: no localconfig.vdf yet: Steam Input not switched off (do it in the game's Steam properties)")
        return
    with open(path, encoding="utf-8", errors="surrogateescape") as f:
        t = f.read()
    key = str(aid)
    lo, hi, got = _vdf_find(t, ["UserLocalConfigStore", "apps", key])
    if got == 0:
        log("  note: localconfig.vdf has no UserLocalConfigStore block: Steam Input left as it is")
        return
    if got == 3:
        if any(x[0] == "s" and x[3].lower() == "usesteamcontrollerconfig" for x in _vdf_tokens(t[lo:hi])):
            log("  Steam Input setting for the shortcut already set: kept")
            return
        new = t[:hi] + '\t\t\t"UseSteamControllerConfig"\t\t"0"\n\t\t' + t[hi:]
    elif got == 2:
        new = t[:hi] + '\t"%s"\n\t\t{\n\t\t\t"UseSteamControllerConfig"\t\t"0"\n\t\t}\n\t' % key + t[hi:]
    else:
        new = t[:hi] + '\t"apps"\n\t{\n\t\t"%s"\n\t\t{\n\t\t\t"UseSteamControllerConfig"\t\t"0"\n\t\t}\n\t}\n' % key + t[hi:]
    chk_lo, chk_hi, chk = _vdf_find(new, ["UserLocalConfigStore", "apps", key])
    if chk != 3 or new.count("{") - new.count("}") != t.count("{") - t.count("}"):
        log("  warning: could not edit localconfig.vdf safely: Steam Input left as it is")
        return
    if a.dry_run:
        log("  (dry run) would switch Steam Input off for the shortcut in %s" % path)
        return
    bak = path + ".before-tredecim"
    if not os.path.exists(bak):
        shutil.copyfile(path, bak)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", errors="surrogateescape") as f:
        f.write(new)
    os.replace(tmp, path)
    log("  Steam Input off for the shortcut (the game reads the pad itself; change it in the game's Steam properties)")

# ------------------------------------------------------------------ Steam process


WINDOWS = os.name == "nt"
STEAM_EXE = None   # the Steam program (set by steam_dirs on Windows)


def steam_running():
    if WINDOWS:
        out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq steam.exe", "/NH"], capture_output=True, text=True).stdout
        return "steam.exe" in out.lower()
    return subprocess.call(["pgrep", "-x", "steam"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) == 0


def game_mode():
    return (os.environ.get("XDG_CURRENT_DESKTOP", "").lower() == "gamescope" or os.environ.get("SteamGamepadUI") == "1"
            or os.environ.get("SteamDeck") == "1" and bool(os.environ.get("GAMESCOPE_WAYLAND_DISPLAY")))


def steam_cmd():
    return [STEAM_EXE] if WINDOWS and STEAM_EXE else ["steam"]


def stop_steam(yes):
    if game_mode():
        sys.exit("error: this looks like Game Mode; switch to Desktop Mode and run it there (Steam has to close for a moment)")
    if not yes:
        if not sys.stdin.isatty():
            sys.exit("error: Steam is running; it has to close while its shortcut list is changed. Re-run with --yes, or quit Steam first")
        r = input("Steam is running and has to close for a moment while its shortcut list is changed. Close it now? [Y/n] ")
        if r.strip().lower() not in ("", "y", "yes"):
            sys.exit("left unchanged")
    print("closing Steam (steam -shutdown) ...")
    subprocess.call(steam_cmd() + ["-shutdown"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(120):
        if not steam_running():
            time.sleep(2)                                       # let it finish writing its own files
            return
        time.sleep(0.5)
    sys.exit("error: Steam did not close within a minute; quit it by hand and run this again")


def start_steam():
    print("starting Steam again")
    if WINDOWS:
        subprocess.Popen(steam_cmd(), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         creationflags=0x00000008 | 0x00000200)   # DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP
    else:
        subprocess.Popen(["steam"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         start_new_session=True)

# ------------------------------------------------------------------ artwork drawn from the disc's own PIC1


def draw_art(pic1, art, log):
    """The disc's PIC1.PNG (the game's own XMB background) drawn into the five Steam pictures (capsule, wide capsule, hero, logo,
    icon) with steam_art.py, into a temporary folder. Used when --art does not hold them all (a release ships none: the pictures are drawn
    from the player's own disc on their machine). Returns the folder, or None (the shortcut then gets the plain icon / PIC1 pictures)."""
    if not pic1 or not os.path.isfile(pic1) or all(os.path.exists(os.path.join(art, s)) for s, _ in ART):
        return None
    out = tempfile.mkdtemp(prefix="dissidia_steam_art_")
    gen = os.path.join(HERE, "steam_art.py")
    log("drawing the Steam artwork from %s" % pic1)
    try:
        r = subprocess.run([sys.executable, gen, "--pic1", pic1, "--out", out], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=900)
        if r.returncode == 0 and all(os.path.exists(os.path.join(out, s)) for s, _ in ART):
            return out
        log("note: could not draw the artwork (%s), using the plain pictures" % (r.stdout.strip().splitlines() or ["rc %d" % r.returncode])[-1])
    except (OSError, subprocess.SubprocessError) as e:
        log("note: could not draw the artwork (%s), using the plain pictures" % e)
    shutil.rmtree(out, ignore_errors=True)
    return None

# ------------------------------------------------------------------ main


def steam_dirs(given):
    global STEAM_EXE
    if given:
        cands = [given]
    elif WINDOWS:
        cands = []
        try:
            import winreg
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam") as k:
                cands.append(winreg.QueryValueEx(k, "SteamPath")[0])
        except OSError:
            pass
        for env in ("ProgramFiles(x86)", "ProgramFiles"):
            if os.environ.get(env):
                cands.append(os.path.join(os.environ[env], "Steam"))
    else:
        cands = [os.path.expanduser("~/.local/share/Steam"), os.path.expanduser("~/.steam/steam"),
                 os.path.expanduser("~/.var/app/com.valvesoftware.Steam/data/Steam")]
    seen, out = set(), []
    for c in cands:
        r = os.path.realpath(c)
        if r not in seen and os.path.isdir(os.path.join(r, "userdata")):
            seen.add(r)
            out.append(r)
            if WINDOWS and STEAM_EXE is None and os.path.isfile(os.path.join(r, "steam.exe")):
                STEAM_EXE = os.path.join(r, "steam.exe")
    return out


def user_configs(steam):
    ud = os.path.join(steam, "userdata")
    return [os.path.join(ud, u, "config") for u in sorted(os.listdir(ud))
            if u.isdigit() and u != "0" and os.path.isdir(os.path.join(ud, u))]


def remove_user(cfg, a, launcher, match_dirs, log):
    """Uninstall (--remove): drop our shortcut(s) from <cfg>/shortcuts.vdf and their pictures from <cfg>/grid. Returns the count."""
    path = os.path.join(cfg, "shortcuts.vdf")
    if not os.path.isfile(path):
        return 0
    root = load_shortcuts(path)
    lst = root[0][2]
    ours = [e for e in lst if e[0] == 0 and is_ours(e[2], launcher, match_dirs, a.name)]
    for e in ours:
        aid = (kv_get(e[2], "appid") or 0) & 0xFFFFFFFF
        log("  removing shortcut '%s' (%s)" % (kv_get(e[2], "AppName", "?"), kv_get(e[2], "Exe", "?")))
        lst.remove(e)
        if aid and not a.dry_run:
            for _src, dst in ART:
                try:
                    os.remove(os.path.join(cfg, "grid", dst.format(id=aid)))
                except OSError:
                    pass
            try:
                os.remove(os.path.join(cfg, "grid", "%d.json" % aid))
            except OSError:
                pass
    if not ours:
        return 0
    for i, e in enumerate(lst):
        e[1] = str(i)
    data = kv_dump(root)
    kv_parse(data)
    if not a.dry_run:
        tmp = path + ".tmp"
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, path)
    return len(ours)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("launcher")
    ap.add_argument("--name", default=NAME)
    ap.add_argument("--art", default=DEFAULT_ART)
    ap.add_argument("--match-dir", action="append", default=[])
    ap.add_argument("--launch-options", default=None)
    ap.add_argument("--steam-dir", default=None)
    ap.add_argument("--icon", default=None, help="icon.png to use when --art has none")
    ap.add_argument("--pic1", default=None, help="the disc's PIC1.PNG: when --art lacks the pictures they are drawn from it (steam_art.py: capsule, wide capsule, hero, logo, icon); if that fails it is used plain for the wide capsule and the hero banner")
    ap.add_argument("--keep-steam-input", action="store_true", help="leave Steam Input on for the shortcut (by default it is switched off once: Steam cannot see a Wayland game window focused, so its virtual pad would send nothing)")
    ap.add_argument("--yes", action="store_true", help="close Steam without asking if it is running")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--remove", action="store_true", help="uninstall: remove our shortcut(s) and their pictures instead of adding one")
    a = ap.parse_args()
    launcher = os.path.realpath(os.path.expanduser(a.launcher))
    if a.remove:
        steams = steam_dirs(a.steam_dir)
        cfgs = [c for s in steams for c in user_configs(s)]
        match_dirs = [os.path.realpath(os.path.expanduser(d)) for d in a.match_dir]
        if not cfgs:
            print("no Steam accounts: nothing to remove")
            return
        was_running = steam_running() and not a.dry_run
        if was_running:
            stop_steam(a.yes)
        n = 0
        try:
            for c in cfgs:
                n += remove_user(c, a, launcher, match_dirs, print)
        finally:
            if was_running:
                start_steam()
        print("done: %d shortcut(s) removed" % n)
        return
    if not os.path.isfile(launcher):
        sys.exit("error: launcher not found: %s" % launcher)
    match_dirs = [os.path.realpath(os.path.expanduser(d)) for d in a.match_dir]
    steams = steam_dirs(a.steam_dir)
    if not steams:
        sys.exit("error: no Steam installation with a userdata folder found (log in to Steam once first)")
    cfgs = [c for s in steams for c in user_configs(s)]
    if not cfgs:
        sys.exit("error: no Steam account folders in %s (log in to Steam once first)" % ", ".join(steams))
    drawn = None if a.dry_run else draw_art(a.pic1, a.art, print)   # before Steam is closed: it stays up while the pictures are drawn
    if drawn:
        a.art = drawn
    was_running = steam_running() and not a.dry_run
    if was_running:
        stop_steam(a.yes)
    try:
        for c in cfgs:
            print("Steam account %s:" % os.path.basename(os.path.dirname(c)))
            update_user(c, a, launcher, match_dirs, print)
    finally:
        if was_running:
            start_steam()
        if drawn:
            shutil.rmtree(drawn, ignore_errors=True)
    print("done: '%s' is in the library (non-Steam games)." % a.name)


if __name__ == "__main__":
    main()
