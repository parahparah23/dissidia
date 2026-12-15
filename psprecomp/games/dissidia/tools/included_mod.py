"""The update contract every included mod follows (a mod the installer builds from shipped patches and the player's own files, e.g.
Bartz's Dissidia 1 moves, d1_moves.py). See docs/installer.md "Included mods".

- The mod's tool has a version (bumped with every change to the mod's files) and writes `installed_version` and, when the source is a real
  path, `source_disc` into <mods>/<folder>/mod.json.
- `<tool> install --work W --if-outdated [--near FILE] [--check]` is its Extra::update_steps (setup/extras.cpp). It is run after every app
  update and before every launch (desktop), and with --check on the Android app's start page. update_gate() below does that part:
  not installed / up to date: nothing; else the source disc (recorded, or found next to / under --near); none: the line
  `NEED_DISC <extra key> have=N latest=M`, which makes the setup ask the player for it (desktop: the Mod update page; Android: an
  "Update <extra>" card). --check only prints NEED_DISC / UPDATE_READY and changes nothing.
"""
import json
import os


def mod_json(mods, folder):
    """<mods>/<folder>/mod.json as a dict, {} when missing or unreadable."""
    try:
        return json.load(open(os.path.join(mods, folder, 'mod.json'), encoding='utf-8'))
    except (OSError, ValueError):
        return {}


def installed_version(mods, folder, legacy=None):
    """The installed version: 0 for an install made before versions, None when the mod is not installed. legacy(mods) -> bool: an older
    layout without mod.json counts as installed (version 0)."""
    if os.path.exists(os.path.join(mods, folder, 'mod.json')):
        try:
            return int(mod_json(mods, folder).get('installed_version', 0))
        except (ValueError, TypeError):
            return 0
    return 0 if legacy and legacy(mods) else None


def mod_json_fields(version, source):
    """The fields the install writes into mod.json: its version, and the source disc when it is a real path (not an Android fd:N)."""
    return {'installed_version': version, **({'source_disc': os.path.abspath(source)} if source and not source.startswith('fd:') else {})}


def need_disc(key, have, latest, why):
    """The update cannot run without the disc: the line the setup reads to ask the player for it, then the reason (exit 1)."""
    print('NEED_DISC %s have=%d latest=%d' % (key, have, latest), flush=True)
    raise SystemExit(why)


def usable(src):
    return bool(src) and (src.startswith('fd:') or os.path.exists(src))


def update_gate(a, key, name, mods, folder, latest, src_attr, find_disc=None, legacy=None, pending=None):
    """install --if-outdated: returns True when the install should go ahead (a.<src_attr> then holds the source disc), False when there is
    nothing to do (or --check only reported). Exits with NEED_DISC when the disc is needed and not found.
    find_disc(near) -> path or '': looks for the disc next to / under the image the player picked before.
    pending(mods) -> bool: something else to refresh at the same version (e.g. an outfit added later)."""
    have = installed_version(mods, folder, legacy)
    if have is None:
        print('%s: not installed, nothing to update' % name)
        return False
    if have >= latest and not (pending and pending(mods)):
        print('%s: up to date (version %d)' % (name, have))
        return False
    src = getattr(a, src_attr, '') or mod_json(mods, folder).get('source_disc', '')
    if not usable(src) and find_disc:
        src = find_disc(getattr(a, 'near', '') or '') or src
    if getattr(a, 'check', False):
        print('%s %s have=%d latest=%d' % ('UPDATE_READY' if usable(src) else 'NEED_DISC', key, have, latest), flush=True)
        return False
    if not src:
        need_disc(key, have, latest, '%s (version %d) has an update (version %d): its disc image is needed again (pick it when the setup asks, '
                                     'or in Change extras)' % (name, have, latest))
    if not usable(src):
        need_disc(key, have, latest, '%s (version %d) has an update (version %d), but its disc image %s is not there any more: pick it again '
                                     'when the setup asks, or in Change extras' % (name, have, latest, src))
    setattr(a, src_attr, src)
    print('updating %s from version %d to %d' % (name, have, latest), flush=True)
    return True
