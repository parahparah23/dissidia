"""NT's voices and sound effects of the intro, victory and defeat, read from the player's own NT install.

Which sound an event plays when: section 9 of rtm/<event>/Event_<event>.bin. The file is u32 30, then (u32 offset, u32 size) per section; a section is a
list: u32 count, then (u32 offset from the list, u32 size) per entry. An entry is a list of two: the sound (char[32] bank, u32 number, f32 volume, ...)
and its keys, 16 bytes each (f32 first frame, f32 length, f32 volume, flags), 30 frames a second.
Banks: sound/se/<bank>.sed, "KWB2" at 0x5C: u16 count at +6, u32 record offset per sound from +0x18; a record has at +0x34 u16 rate, u8 codec (0x10 =
Microsoft ADPCM), u8 channels, u16 block, at +0x40 u32 samples, start, size. The data begins 12 bytes after the "_DBW" head, whose place is at 0x34.
<bank>_e.sed is the English version of a bank with speech, <bank>.sed the Japanese one.
"""
import re
import struct

import numpy as np

SOUNDS = 9
RATE = 44100
STEP_BANK = 'step_stone'       # the events only say "step": NT takes the bank of the floor. shortcut: always stone, per stage if anyone hears it
ANY, ENGLISH, JAPANESE = 0, 1, 2
# the number of a text table in the subtitle events -> string/mes_<name>_voice_eng.bin (NT counts them by name)
TEXTS = {29: 'ace', 30: 'butz', 31: 'cain', 32: 'cecil', 33: 'cefca', 34: 'cloud', 35: 'emperor', 36: 'frioniel', 37: 'garland', 38: 'kuja', 39: 'lightning',
         41: 'onion', 42: 'ramza', 43: 'sephiroth', 44: 'shantotto', 45: 'squall', 46: 'tidus', 47: 'tina', 48: 'vaan', 49: 'wol', 50: 'yshtola', 51: 'zidane',
         55: 'darkness', 56: 'exdeath', 57: 'golbeza', 58: 'jecht', 59: 'kamlanaut', 60: 'noctis', 61: 'snow', 62: 'ultimecia', 63: 'vayne', 79: 'locke',
         85: 'rinoa', 87: 'yuna', 88: 'ardyn', 89: 'tifa', 90: 'gabranth', 91: 'zenos'}


def _u(b, at, n=1, kind='I'):
    return struct.unpack_from('<%d%s' % (n, kind), b, at)


def _list(b, at):
    n, = _u(b, at)
    w = _u(b, at + 4, 2 * n)
    return [(at + w[2 * i], w[2 * i + 1]) for i in range(n)]


def cues(event):
    """-> [(bank, number in it, volume, [(first frame, volume)])]"""
    at, size = _u(event, 4 + 8 * SOUNDS, 2)
    out = []
    for entry, _ in _list(event, at) if size else []:
        (a, _), (keys, more) = _list(event, entry)[:2]
        bank = bytes(event[a:a + 32]).split(b'\0')[0].decode('ascii', 'replace')
        if (number := _u(event, a + 32)[0]) == 0xFFFFFFFF:            # an entry left empty
            continue
        out.append((bank, number, _u(event, a + 36, 1, 'f')[0], [_u(event, keys + 16 * i, 3, 'f')[::2] for i in range(more // 16)]))
    return out


STEP = np.array([230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230])
COEF = np.array([(256, 0), (512, -256), (0, 0), (192, 64), (240, 0), (460, -208), (392, -232)])


def adpcm(data, block):
    """Microsoft ADPCM, one channel -> int16 samples (every block at once)"""
    b = np.frombuffer(bytes(data[:len(data) // block * block]), np.uint8).reshape(-1, block)
    co = COEF[np.minimum(b[:, 0], 6)]
    delta, s1, s2 = (np.ascontiguousarray(b[:, k:k + 2]).view('<i2')[:, 0].astype(np.int64) for k in (1, 3, 5))
    nib = np.stack([b[:, 7:] >> 4, b[:, 7:] & 15], -1).reshape(len(b), -1).astype(np.int64)
    out = [s2, s1]
    for n in nib.T:
        s = np.clip(((s1 * co[:, 0] + s2 * co[:, 1]) >> 8) + np.where(n > 7, n - 16, n) * delta, -32768, 32767)
        delta = np.maximum((STEP[n] * delta) >> 8, 16)
        s2, s1 = s1, s
        out.append(s)
    return np.stack(out, 1).reshape(-1).astype('<i2')


def sound(bank, number):
    """sound `number` of a bank -> int16 samples at RATE; None: it has none"""
    k = bank.find(b'KWB2', 0, 0x200)
    if k < 0 or number >= _u(bank, k + 6, 1, 'H')[0] or not (o := _u(bank, k + 0x18 + 4 * number)[0]):
        return None
    rate, codec, channels, block = struct.unpack_from('<HBBH', bank, k + o + 0x34)
    n, start, size = _u(bank, k + o + 0x40, 3)
    if codec != 0x10 or channels != 1 or block < 8 or rate < 4000:
        return None
    start += _u(bank, 0x34)[0] + 12
    s = adpcm(bank[start:start + size], block)[:n]
    if abs(rate - RATE) > RATE // 100:
        at = np.arange(int(len(s) * RATE / rate)) * rate / RATE
        s = np.interp(at, np.arange(len(s)), s).astype('<i2')
    return s


def words(nt, event):
    """the subtitle of an event's first line (ecb/ecb_subtitle_<event>.ecb: 32 bytes, then u16 text, u16 table, ... per version), '' if it has none"""
    path = 'ecb/ecb_subtitle_%s.ecb' % event
    if path not in nt.by_path:
        return ''
    number, of = _u(nt.read(path), 32, 2, 'H')
    path = 'string/mes_%s_voice_eng.bin' % TEXTS.get(of)
    if path not in nt.by_path:
        return ''
    b = nt.read(path)                                            # u32 tables, their offsets; a table: u32 count, then the offset of each text from the table
    at = _u(b, 4)[0]
    if number >= _u(b, at)[0]:
        return ''
    at += _u(b, at + 4 + 4 * number)[0]
    end = at
    while b[end:end + 2] not in (b'\0\0', b''):
        end += 2
    return re.sub(r'\^\d+~\w+~', '', bytes(b[at:end]).decode('utf-16-le').replace('\r', ''))   # (^00~ITALICS~ .. ^00~ITALICS_END~)


def table(nt, heard, log=print):
    """`heard` (scenes.convert): {script: [(NT event, its frames)]} -> p_<code>.sounds (runtime/nt_sounds.h): "NTSN", u32 version, u32 cues, u32 clips, u32 lines,
    per clip u32 samples, per cue u32 script, clip, language, voice (1: speech), f32 tick (1/60 s), f32 volume, per line u32 script, u32 length and its
    UTF-16 words, then the clips, int16 at 44100 Hz.
    An event with several versions of its line plays the first one: scenes.shots takes the motions made for it"""
    clips, order, rows, banks, lines = {}, [], [], {}, b''
    bank = lambda name: banks.setdefault(name, nt.read(p) if (p := 'sound/se/%s.sed' % name) in nt.by_path else None)

    def add(script, name, number, language, voice, frame, volume):
        key = name, number
        if key not in clips:
            s = sound(bank(name), number) if bank(name) else None
            clips[key] = s
            if s is not None:
                order.append(key)
        if clips[key] is not None:
            rows.append((script, order.index(key), language, voice, 2.0 * frame, volume))
        return clips[key] is not None

    if 1100 in heard and 1110 in heard:                      # the short intro's motion has no line of its own: that of the long one's end
        heard = {**heard, 1110: heard[1110] + [(heard[1100][-1][0], None)]}
    count = 0
    for script, events in heard.items():
        begin = 0
        for event, frames in events:
            speech = None
            if line_only := frames is None:
                begin, frames = 0, 1e9
            for name, number, volume, keys in cues(nt.read('rtm/%s/Event_%s.bin' % (event, event))):
                if line_only and not name.endswith('voice'):
                    continue
                name, voice = STEP_BANK if name == 'step' else name, int(name.endswith('voice'))
                if voice and speech not in (None, number):
                    continue
                for first, louder in keys:
                    if not 0 <= first < frames or not 0 < volume * louder <= 4:
                        continue
                    if voice:
                        speech = number
                        for suffix, language in (('_e', ENGLISH), ('', JAPANESE)):
                            add(script, name + suffix, number, language, 1, begin + first, volume * louder)
                    elif not add(script, name, number, ANY, 0, begin + first, volume * louder):
                        log('sounds: %s has no sound %d in %s' % (event, number, name))
            begin += frames
        if text := words(nt, events[-1][0]):
            lines += struct.pack('<II', script, len(text.encode('utf-16-le')) // 2) + text.encode('utf-16-le')
            count += 1
    if not rows:
        return b''
    log('sounds: %d cues, %d clips, %.1f MB' % (len(rows), len(order), sum(2 * len(clips[k]) for k in order) / 1e6))
    return (b'NTSN' + struct.pack('<4I', 1, len(rows), len(order), count) + struct.pack('<%dI' % len(order), *(len(clips[k]) for k in order))
            + b''.join(struct.pack('<4I2f', *r) for r in sorted(rows, key=lambda r: (r[0], r[4]))) + lines + b''.join(clips[k].tobytes() for k in order))
