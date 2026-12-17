#!/usr/bin/env python3
"""List forced entries (overlay_*.toml) that sit in the delay slot of a branch or jump, and say which ones lose code.

A forced entry that the recompiler turns into its own function ends the previous function one word early, so that
function's last branch / jump is emitted without its delay slot (see docs/recompiler-delay-slot-entries.md).
A forced entry the coalescer keeps as a mid-entry label is fine: the emitter copies the delay slot into the branch.

Usage: tools/delay_slot_entries.py --work ~/dissidia/work_rel1211     (needs a recompiled work dir)
Exit 1 when an entry loses a delay slot that is not a nop and no hook covers it (KNOWN below).
"""
import argparse, glob, os, re, struct, sys, tomllib

OVL = 0x089DD4C0
EBOOT = 0x08804000
BINS = {'battle': 'OVL_BATTLE_APP.bin', 'menu': 'OVL_MENU_APP.bin', 'extra': 'OVL_EXTRA_APP.bin'}
# entry -> how it is covered
KNOWN = {('battle', 0x08A50160): 'hooks_main.cpp dissidia_feral_field_burster (FUN_08A50154, Regnum Dei)'}


def has_ds(w):
    op = w >> 26
    if op == 0: return (w & 0x3F) in (8, 9)
    if op == 1: return ((w >> 16) & 0x1F) in (0, 1, 2, 3, 0x10, 0x11, 0x12, 0x13)
    if 2 <= op <= 7 or 0x14 <= op <= 0x17: return True
    if op in (0x11, 0x12): return ((w >> 21) & 0x1F) == 8
    return False


def data_like(w):  # same rule as the prologue scan in crates/psp-cli/src/recompile.rs
    return (w >> 26) in (2, 3) or ((w >> 26) == 0 and ((w >> 21) & 0x1F) == 0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--work', required=True)
    ap.add_argument('--eboot-image', help='flat EBOOT image (setup_from_iso.py eboot_image.bin); default <work>/eboot_image.bin')
    a = ap.parse_args()
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    targets = [('eboot', a.eboot_image or os.path.join(a.work, 'eboot_image.bin'), EBOOT, 'game.toml', 'output')]
    targets += [(o, os.path.join(a.work, b), OVL, f'overlay_{o}.toml', os.path.join('overlays', o)) for o, b in BINS.items()]
    bad = 0
    for ovl, binp, base, toml, gdir in targets:
        if not os.path.exists(binp):
            print(f'# {ovl}: {binp} missing, skipped (pass --eboot-image)')
            continue
        img = open(binp, 'rb').read()
        word = lambda x: struct.unpack_from('<I', img, x - base)[0] if 0 <= x - base <= len(img) - 4 else None
        t = tomllib.load(open(os.path.join(here, toml), 'rb'))['recompile']
        ents = [int(x, 16) for x in t.get('force_entries', [])] + [int(m['entry'], 16) for m in t.get('force_mid_entries', [])]
        gen = ''.join(open(f).read() for f in glob.glob(os.path.join(a.work, gdir, 'generated', '*.cpp')))
        own = {int(m, 16) for m in re.findall(r'RECOMP_FUNC void (?:ovl_[a-z]+_)?FUN_([0-9A-Fa-f]{8})\(', gen)}
        n = 0
        for e in sorted(set(ents)):
            p = word(e - 4)
            if p is None or not has_ds(p) or data_like(p):
                continue
            n += 1
            if e not in own:
                continue  # mid-entry label: the delay slot stays with its branch
            ds = word(e)
            if ds == 0:
                state = 'own function, delay slot is a nop: harmless'
            elif (ovl, e) in KNOWN:
                state = 'own function, delay slot LOST, covered by ' + KNOWN[(ovl, e)]
            else:
                state = 'own function, delay slot LOST (%08X)' % ds
                bad += 1
            print(f'{ovl:6} {e:08X} after {p:08X}: {state}')
        # Any emitted function (Ghidra's, gap or prologue scan) that starts in a delay slot cuts it off the same way.
        forced = set(ents)
        for e in sorted(own - forced):
            p = word(e - 4)
            if p is None or not has_ds(p) or data_like(p) or word(e) == 0:
                continue
            if (ovl, e) in KNOWN:
                print(f'{ovl:6} {e:08X} after {p:08X}: function (not forced), delay slot LOST, covered by {KNOWN[(ovl, e)]}')
            else:
                print(f'{ovl:6} {e:08X} after {p:08X}: function (not forced), delay slot LOST ({word(e):08X})')
                bad += 1
        print(f'# {ovl}: {n} forced entries in a delay slot, {sum(1 for e in set(ents) if e in own and word(e-4) is not None and has_ds(word(e-4)) and not data_like(word(e-4)))} of them own functions')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
