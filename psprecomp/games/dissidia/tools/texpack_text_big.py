#!/usr/bin/env python3
"""texpack_text_big.py - redraw plain baked-in English text (lines 11+ px tall) in the upscaled textures with a real font.

    texpack_text_big.py <extract dir> <pack dir> <scan.json> --out DIR [--report DIR] [--only ID,ID|@file] [--min-corr 0.72]

texpack_text.py handles tiny text (<= 10 px). Larger plain lettering (menu labels, headings, tutorial captions) is left to the
upscaler, which keeps it soft and smears its outline. This pass takes the OCR proposals of `texpack_text.py --scan --min-h 11`
(scan.json) and for each line:
  - fixes the wording against the game's own English strings (tools/strings CSV + the text dump): the OCR drops and adds spaces;
    a line whose words are not all English game words is left alone (other languages, mis-reads, names the corpus lacks);
  - measures the style on the original pixels: fill colour, a 1-2 px outline (its colour) and a drop shadow;
  - picks the font whose letter shapes match the original best (Crimson Text / Cinzel / Noto Sans / DejaVu / Liberation, regular
    and bold); a line no font matches well enough (--min-corr) is left alone;
  - repaints the background under the old lettering (transparent sprites: clear alpha; panels: inpaint) and draws shadow,
    outline and fill at the pack's resolution.
Writes the patched textures to --out (the pack is not touched) and, with --report, a before / after picture per texture plus
report.json (every line: text, font, corr, style, or why it was skipped). Needs numpy, Pillow, opencv-python-headless.
"""
import argparse
import csv
import glob
import json
import os
import re
import sys

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(HERE, "..", "..", "..", "runtime", "assets", "fonts")
FONTS = [p for p in [
    os.path.join(ASSETS, "CrimsonText-SemiBold.ttf"), os.path.join(ASSETS, "CrimsonText-Regular.ttf"),
    os.path.join(HERE, "..", "steam", "fonts", "Cinzel-Bold.ttf"), os.path.join(ASSETS, "Cinzel.ttf"),
    os.path.join(ASSETS, "NotoSans-Bold.ttf"), os.path.join(ASSETS, "NotoSans-Regular.ttf"),
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSerif-Bold.ttf", "/usr/share/fonts/truetype/liberation/LiberationSerif-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
    "/usr/share/fonts/truetype/msttcorefonts/Times_New_Roman.ttf", "/usr/share/fonts/truetype/msttcorefonts/Times_New_Roman_Bold.ttf",
    # the game's gothic (Rodin-like): Noto Sans CJK's Latin letters, Lato
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc",
    "/usr/share/fonts/truetype/lato/Lato-Medium.ttf", "/usr/share/fonts/truetype/lato/Lato-Semibold.ttf", "/usr/share/fonts/truetype/lato/Lato-Bold.ttf",
    # condensed captions
    "/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSansNarrow-Bold.ttf", "/usr/share/fonts/truetype/liberation/LiberationSansNarrow-Regular.ttf",
] if os.path.exists(p)]
# Only sans faces are drawn by default: the game's plain text (tutorials, captions, labels) is a gothic; its serif
# lettering is nearly always stylized (italic, embossed, gradient, greyed out) and a flat serif redraw looks worse than
# the upscale.
SERIF = ("Crimson", "Cinzel", "Serif", "Times")
SANS_FONTS = [p for p in FONTS if not any(t in os.path.basename(p) for t in SERIF)]
_FC = {}
ALL_FONTS = False   # --serif: also serif faces


def font(path, size=160):
    k = (path, size)
    if k not in _FC:
        _FC[k] = ImageFont.truetype(path, size)
    return _FC[k]


# ---------------- wording ----------------
WORD = re.compile(r"[A-Za-z][A-Za-z'\-]*|\d+")


FULL = []   # the corpus strings as they are (punctuation, case): exact wording for a line found inside one


def exact_text(key):
    """the game's own spelling of a line whose letters + digits (lower case, no spaces) are `key`: punctuation, case and spacing
    from the first corpus string that contains it, or None"""
    if len(key) < 4:
        return None
    for s, norm, idx in FULL:
        j = norm.find(key)
        if j < 0:
            continue
        a, b = idx[j], idx[j + len(key) - 1] + 1
        if (a > 0 and s[a - 1].isalnum()) or (b < len(s) and s[b].isalnum()):
            return "\0cut"   # the line starts or ends inside a word of the string: the OCR box cut it short
        while a > 0 and s[a - 1] in "\"'“‘(":   # opening quotes / bracket before the first letter
            a -= 1
        while b < len(s) and s[b] in "\"'”’,.!?:;)":   # closing punctuation after the last one
            b += 1
        return s[a:b].strip()
    return None


def load_corpus(paths):
    vocab, phrases = set(), {}
    for p in paths:
        try:
            if p.endswith(".csv"):
                rows = [r.get("current_string", "") for r in csv.DictReader(open(p, encoding="utf-8-sig"))]
            else:
                rows = [l.split("\t", 1)[-1] for l in open(p, encoding="utf-8", errors="ignore")]
        except OSError:
            continue
        for s in rows:
            s = s.replace("\\n", " ")
            norm, idx = [], []
            for k, ch in enumerate(s):
                if ch.isalnum() and ch.isascii():
                    norm.append(ch.lower()); idx.append(k)
            if norm:
                FULL.append((s, "".join(norm), idx))
            words = WORD.findall(s)
            for w in words:
                vocab.add(w.lower())
                vocab.add(re.sub(r"[^a-z0-9]", "", w.lower()))   # won't -> wont: lines are matched on letters only
            for i in range(len(words)):
                for j in range(i + 1, min(len(words), i + 7) + 1):
                    ph = " ".join(words[i:j])
                    phrases.setdefault(ph.replace(" ", "").lower(), ph)
    return vocab, phrases


ORDINAL = re.compile(r"^\d+(st|nd|rd|th)$")


def fix_words(ocr, vocab, phrases):
    """Spellings to try for an OCR line (best guess first): the OCR's own letters, case and punctuation with the spacing of the
    game's strings (or a split over its vocabulary), plus the same with the game's capitalisation. [] when it is not English game
    text. The caller keeps the one whose rendering matches the picture best."""
    lead = re.match(r"^[^A-Za-z0-9\"'\u201c\u2018(]*", ocr).group(0)
    trail = re.search(r"[^A-Za-z0-9\"'\u201d\u2019!?.,)]*$", ocr).group(0)
    core = ocr[len(lead):len(ocr) - len(trail) if trail else None]
    chars = [c for c in core if not c.isspace()]
    alnum = [k for k, ch in enumerate(chars) if ch.isalnum() and ch.isascii()]
    if sum(1 for k in alnum if chars[k].isalpha()) < 2:
        return []
    if len(alnum) < len([c for c in chars if c.isalnum()]):
        return []   # non-Latin letters: another language
    k2 = "".join(chars[k].lower() for k in alnum)
    n = len(k2)
    bounds = None
    corpus_case = None
    ex = exact_text(k2)
    if ex == "\0cut":
        return []
    if ex:   # spacing and capitalisation of the game's own string
        letters_ex = [(i, ch) for i, ch in enumerate(ex) if ch.isalnum() and ch.isascii()]
        if len(letters_ex) == n:
            bounds = [0] + [j for j in range(1, n) if any(c.isspace() for c in ex[letters_ex[j - 1][0] + 1:letters_ex[j][0]])]
            corpus_case = "".join(ch for _, ch in letters_ex)
    if bounds is None:   # word split by dynamic programming over the vocabulary (fewest words)
        best = [None] * (n + 1)
        best[0] = []
        for i in range(n):
            if best[i] is None:
                continue
            for j in range(i + 1, min(n, i + 20) + 1):
                w = k2[i:j]
                if w in vocab or w.isdigit() or ORDINAL.match(w):
                    if best[j] is None or len(best[j]) > len(best[i]) + 1:
                        best[j] = best[i] + [(i, j)]
        if best[n] is None:
            return []
        if len(best[n]) > 1 and any(j - i == 1 and k2[i] not in "ai" for i, j in best[n]):
            return []   # a split that needs stray one-letter words is a guess
        bounds = [i for i, _ in best[n]]
    starts = {alnum[i] for i in bounds[1:]}
    # ASCII double quotes alternate open / close; an opening one sticks to the word after it
    opening, q = set(), 0
    for k, ch in enumerate(chars):
        if ch == '"':
            if q % 2 == 0:
                opening.add(k)
            q += 1
        elif ch in "\u201c\u2018(":
            opening.add(k)

    def build(case_from):
        out = []
        li = 0
        for k, ch in enumerate(chars):
            if k in starts:
                m = len(out)
                kk = k - 1
                while kk >= 0 and kk in opening:   # the opening punctuation right before this word moves after the space
                    m -= 1; kk -= 1
                out.insert(m, " ")
            if ch.isalnum() and ch.isascii():
                ch = case_from[li] if case_from else ch
                li += 1
            out.append(ch)
        return lead.strip() + "".join(out) + trail.strip()

    words = build(None).split()
    if any(re.sub(r"[^a-z]", "", w.lower()) in ("st", "nd", "rd", "th") for w in words):
        return []   # "I st": an ordinal the OCR split (1st read as I st) - not drawn from a guess
    cands = [build(None)]
    dashed = [re.sub(r"(\w)- (\w)", "\\1\u2014\\2", c) for c in cands]   # "out- fill": an em dash the OCR read as "-"
    cands += [d for d in dashed if d not in cands]
    ocr_spaced = (lead.strip() + core + trail.strip()).strip()
    if ocr_spaced not in cands and re.sub(r"\s", "", ocr_spaced) == re.sub(r"\s", "", cands[0]):
        cands.append(ocr_spaced)
    if corpus_case and corpus_case != "".join(chars[k] for k in alnum):
        cands.append(build(corpus_case))
    return cands


# ---------------- style ----------------
def refine_box(o, box):
    """(box, mask): the glyphs of this line only. Lines in an atlas touch (a descender sits in the next line's top rows), so the
    line is its connected ink components whose centre lies inside the OCR box; box = their bounds, mask = their alpha (source px).
    Opaque panels: the OCR box and no mask."""
    x0, y0, x1, y1 = box
    H, W = o.shape[:2]
    al = o[..., 3].astype(np.float32) / 255.
    if (al[max(0, y0 - 2):y1 + 3, max(0, x0 - 2):x1 + 3] < 0.3).mean() <= 0.2:
        return box, None
    X0, Y0, X1, Y1 = max(0, x0 - 4), max(0, y0 - 4), min(W - 1, x1 + 4), min(H - 1, y1 + 4)
    reg = al[Y0:Y1 + 1, X0:X1 + 1]
    n, lab, stats, cent = cv2.connectedComponentsWithStats((reg > 0.12).astype(np.uint8), connectivity=8)
    keep = np.zeros(n, bool)
    for c in range(1, n):
        cx, cy = cent[c][0] + X0, cent[c][1] + Y0
        if x0 - 1 <= cx <= x1 + 1 and y0 - 0.5 <= cy <= y1 + 0.5:
            keep[c] = True
    if not keep.any():
        return box, None
    m = keep[lab]
    ys, xs = np.where(m & (reg > 0.3))
    if len(xs) < 4:
        return box, None
    nb = [int(X0 + xs.min()), int(Y0 + ys.min()), int(X0 + xs.max()), int(Y0 + ys.max())]
    full = np.zeros((H, W), np.float32)
    full[Y0:Y1 + 1, X0:X1 + 1] = np.where(m, reg, 0)
    return nb, full


def style_of(o, box, colour, shadow, comp=None):
    """fill mask (soft, source px), outline colour / width or None, background kind"""
    x0, y0, x1, y1 = box
    pad = 3
    X0, Y0, X1, Y1 = max(0, x0 - pad), max(0, y0 - pad), min(o.shape[1] - 1, x1 + pad), min(o.shape[0] - 1, y1 + pad)
    reg = o[Y0:Y1 + 1, X0:X1 + 1].astype(np.float32)
    al = reg[..., 3] / 255.
    col = np.array(colour, np.float32)
    dist = np.sqrt(((reg[..., :3] - col) ** 2).sum(-1))
    transparent0 = (al < 0.3).mean() > 0.2
    if comp is not None:
        al = comp[Y0:Y1 + 1, X0:X1 + 1]
    fill = al.copy() if transparent0 else np.clip(1.0 - (dist - 40.) / 60., 0, 1) * (al > 0.4)   # a sprite's coverage is its alpha
    inner = np.zeros_like(fill)
    inner[y0 - Y0:y1 - Y0 + 1, x0 - X0:x1 - X0 + 1] = 1
    fill *= inner
    if (fill > 0.5).sum() < 6:
        return None
    core = cv2.erode((fill > 0.7).astype(np.uint8), np.ones((2, 2), np.uint8)).astype(bool)
    if core.sum() >= 12:   # a gradient / textured fill is stylized lettering: left to the upscale (a flat redraw looks worse)
        lum = reg[..., :3].mean(-1)[core]
        if lum.std() > 22:
            return "gradient"
    transparent = (al < 0.3).mean() > 0.2
    border = np.concatenate([reg[0], reg[-1], reg[:, 0], reg[:, -1]])
    bgc = np.median(border[:, :3], 0)
    f8 = (fill > 0.5).astype(np.uint8)
    ring = cv2.dilate(f8, np.ones((3, 3), np.uint8)) & (1 - f8)
    ringpx = reg[ring.astype(bool) & (al > 0.5)]
    outline = None
    ow = 0
    if len(ringpx) > 0.4 * ring.sum() and len(ringpx) >= 6:
        rc = np.median(ringpx[:, :3], 0)
        if np.abs(rc - col).sum() > 150 and (transparent or np.abs(rc - bgc).sum() > 90):
            # outline width: how far the ring colour reaches
            ring2 = cv2.dilate(f8, np.ones((5, 5), np.uint8)) & (1 - cv2.dilate(f8, np.ones((3, 3), np.uint8)))
            r2 = reg[ring2.astype(bool) & (al > 0.5)]
            far = len(r2) > 0 and np.mean(np.abs(r2[:, :3] - rc).sum(-1) < 80) > 0.6
            outline, ow = rc, (2.0 if far else 1.0)
    return dict(fill=fill[y0 - Y0:y1 - Y0 + 1, x0 - X0:x1 - X0 + 1], outline=outline, ow=ow, transparent=transparent,
                shadow=None if shadow is None else np.array(shadow, np.float32), bg=bgc)


def corr(a, b):
    a = a.astype(np.float32).ravel() - a.mean()
    b = b.astype(np.float32).ravel() - b.mean()
    d = np.sqrt((a * a).sum() * (b * b).sum())
    return float((a * b).sum() / d) if d > 1e-6 else 0.0


def text_mask(fp, txt, w, h):
    """the text's glyphs (no side bearings) stretched to w x h"""
    f = font(fp)
    bb = f.getbbox(txt)
    m = Image.new("L", (bb[2] - bb[0] + 4, bb[3] - bb[1] + 4), 0)
    ImageDraw.Draw(m).text((2 - bb[0], 2 - bb[1]), txt, font=f, fill=255)
    a = np.asarray(m)
    ys, xs = np.where(a > 60)
    m = m.crop((xs.min(), ys.min(), xs.max() + 1, ys.max() + 1))
    return np.asarray(m.resize((max(1, w), max(1, h)), Image.LANCZOS)).astype(np.float32) / 255.


def natural_aspect(fp, txt):
    bb = font(fp).getbbox(txt)
    return (bb[2] - bb[0]) / max(1, bb[3] - bb[1])


def font_scores(txt, fill, weigh=True, fonts=None):
    """{font: correlation of its rendering with the original lettering} (fonts whose natural width is far off are left out)"""
    h, w = fill.shape
    t = cv2.GaussianBlur(cv2.resize(fill, (w * 4, h * 4), interpolation=cv2.INTER_LINEAR), (0, 0), 2.5)
    out = {}
    for fp in (fonts if fonts is not None else (FONTS if ALL_FONTS else SANS_FONTS)):
        st = (w / h) / natural_aspect(fp, txt)
        if not (0.8 <= st <= 1.25):
            continue
        raw = text_mask(fp, txt, w * 4, h * 4)
        m = cv2.GaussianBlur(raw, (0, 0), 2.5)
        # stroke weight: the blurred correlation forgives a bolder face, so the ink coverage at source size must agree too
        cov_m = float(cv2.resize(raw, (w, h), interpolation=cv2.INTER_AREA).mean())
        cov_t = float(fill.mean())
        wpen = 0.6 * abs(np.log(max(cov_m, 1e-3) / max(cov_t, 1e-3))) if weigh else 0.0   # opaque panels: the colour-distance mask is thinner than the ink
        out[fp] = corr(m, t) - wpen
    return out


def pick_font(txt, fill):
    sc = font_scores(txt, fill)
    if not sc:
        return None, -1.0
    fp = max(sc, key=sc.get)
    return fp, sc[fp]


# ---------------- drawing ----------------
def draw(hd, k, box, txt, fp, sty, orig_region_mask):
    x0, y0, x1, y1 = box
    H, W = hd.shape[:2]
    w, h = (x1 - x0 + 1) * k, (y1 - y0 + 1) * k
    fillm = text_mask(fp, txt, w, h)
    ow = int(round(sty["ow"] * k)) if sty["outline"] is not None else 0
    pad = ow + 2 * k + 2
    cx0, cy0 = max(0, x0 * k - pad), max(0, y0 * k - pad)
    cx1, cy1 = min(W, (x1 + 1) * k + pad), min(H, (y1 + 1) * k + pad)
    cw, ch = cx1 - cx0, cy1 - cy0
    F = np.zeros((ch, cw), np.float32)
    ox, oy = x0 * k - cx0, y0 * k - cy0
    F[oy:oy + h, ox:ox + w] = fillm[:ch - oy, :cw - ox]
    O = np.zeros_like(F)
    if ow > 0:
        ker = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * ow + 1, 2 * ow + 1))
        O = cv2.dilate(F, ker)
    S = np.zeros_like(F)
    if sty["shadow"] is not None:
        base = O if ow > 0 else F
        M = np.float32([[1, 0, k], [0, 1, k]])
        S = cv2.GaussianBlur(cv2.warpAffine(base, M, (cw, ch)), (0, 0), max(0.6, k * 0.5)) * 0.7
    region = hd[cy0:cy1, cx0:cx1].astype(np.float32)
    # remove the old lettering: its footprint (from the original, scaled) grown a little
    erase = cv2.resize(orig_region_mask, (cw, ch), interpolation=cv2.INTER_LINEAR)
    erase = np.maximum(erase, np.maximum(F, np.maximum(O, S)))
    erase = cv2.dilate((erase > 0.08).astype(np.uint8), np.ones((2 * k + 1, 2 * k + 1), np.uint8))
    if sty["transparent"]:
        region[..., 3] = np.where(erase > 0, 0, region[..., 3])
    else:
        rgb = np.clip(region[..., :3], 0, 255).astype(np.uint8)
        region[..., :3] = cv2.inpaint(np.ascontiguousarray(rgb[..., ::-1]), erase, 3 * k, cv2.INPAINT_TELEA)[..., ::-1]
    def over(rgb, a):
        a = a[..., None]
        ra = region[..., 3:4] / 255.
        out_a = a + ra * (1 - a)
        region[..., :3] = (rgb * a + region[..., :3] * ra * (1 - a)) / np.maximum(out_a, 1e-6)
        region[..., 3:4] = out_a * 255
    if sty["shadow"] is not None:
        over(sty["shadow"], S)
    if ow > 0:
        over(sty["outline"], O)
    over(np.array(sty["colour"], np.float32), F)
    hd[cy0:cy1, cx0:cx1] = np.clip(region + 0.5, 0, 255).astype(np.uint8)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ext"); ap.add_argument("pack"); ap.add_argument("scan")
    ap.add_argument("--out", required=True)
    ap.add_argument("--report")
    ap.add_argument("--only")
    ap.add_argument("--min-corr", type=float, default=0.78)
    ap.add_argument("--serif", action="store_true", help="also try serif faces (off: the game's serif lettering is stylized)")
    ap.add_argument("--corpus", action="append", default=[], help="extra corpus files (CSV with current_string, or tab text dumps)")
    a = ap.parse_args()
    global ALL_FONTS
    ALL_FONTS = a.serif
    corpus = a.corpus or ([os.path.expanduser("~/dissidia/strings/dissidia_strings.original.csv")] + sorted(glob.glob(os.path.expanduser("~/dissidia/text_dump/*.txt"))))
    vocab, phrases = load_corpus(corpus)
    print("corpus: %d words, %d phrases, fonts: %s" % (len(vocab), len(phrases), ", ".join(os.path.basename(f) for f in FONTS)), file=sys.stderr)
    props = json.load(open(a.scan))
    ids = list(props)
    if a.only:
        ids = open(a.only[1:]).read().split() if a.only.startswith("@") else a.only.split(",")
    os.makedirs(a.out, exist_ok=True)
    if a.report:
        os.makedirs(a.report, exist_ok=True)
    rep = {}
    nd = 0
    for i in ids:
        src, dst = os.path.join(a.ext, "src", i + ".png"), os.path.join(a.pack, i + ".png")
        if i not in props or not (os.path.exists(src) and os.path.exists(dst)):
            continue
        orig = np.array(Image.open(src).convert("RGBA"))
        hdimg = Image.open(dst).convert("RGBA")
        k = hdimg.width // orig.shape[1]
        if k < 2 or hdimg.width != orig.shape[1] * k or hdimg.height != orig.shape[0] * k:
            continue
        hd = np.array(hdimg)
        lines, todo = [], []
        for ln in props[i]:
            e = dict(ocr=ln["ocr"], box=ln["box"])
            lines.append(e)
            cands = fix_words(ln.get("ocr") or ln["text"], vocab, phrases)
            if not cands:
                e["skip"] = "not English game text"; continue
            e["text"] = cands[0]
            nb, comp = refine_box(orig, ln["box"])
            e["box"] = nb
            sty = style_of(orig, nb, ln["colour"], ln["shadow"], comp)
            if sty is None:
                e["skip"] = "no clear ink"; continue
            if sty == "gradient":
                e["skip"] = "stylized (gradient fill)"; continue
            sty["colour"] = ln["colour"]
            best = (None, None, -1.0, {})
            for c in cands:   # the spelling (capitalisation) whose rendering matches best
                sc = font_scores(c, sty["fill"], weigh=sty["transparent"])
                if sc and max(sc.values()) > best[2]:
                    f2 = max(sc, key=sc.get)
                    best = (c, f2, sc[f2], sc)
            txt, fp, r, sc = best
            if fp and not ALL_FONTS:   # serif lettering (embossed / greyed headings, labels) is left to the upscale
                ser = font_scores(txt, sty["fill"], weigh=sty["transparent"], fonts=[f for f in FONTS if f not in SANS_FONTS])
                if ser and max(ser.values()) > r:
                    e["skip"] = "serif lettering (corr %.2f > sans %.2f)" % (max(ser.values()), r); continue
            e.update(text=txt or e["text"], font=os.path.basename(fp) if fp else None, corr=round(r, 3),
                     outline=None if sty["outline"] is None else [int(v) for v in sty["outline"]], ow=float(sty["ow"]), shadow=ln["shadow"],
                     transparent=bool(sty["transparent"]))
            if not fp or r < a.min_corr:
                e["skip"] = "no font matches (corr %.2f)" % r; continue
            todo.append((e, txt, sty, comp, sc))
        # one font per texture where it fits: the font with the best total over its lines, used wherever it is within 0.03 of the best
        if todo:
            tot = {}
            for _, _, _, _, sc in todo:
                for f, v in sc.items():
                    tot[f] = tot.get(f, 0.0) + v
            main_f = max(tot, key=tot.get)
            for e, txt, sty, comp, sc in todo:
                if main_f in sc and sc[main_f] >= a.min_corr and sc[main_f] >= max(sc.values()) - 0.03:
                    e["font"], e["corr"] = os.path.basename(main_f), round(sc[main_f], 3)
        # never half a row: when a piece of a row (same baseline, close by) is left alone, the whole row is
        def same_row(p, q):
            (ax0, ay0, ax1, ay1), (bx0, by0, bx1, by1) = p, q
            ov = min(ay1, by1) - max(ay0, by0)
            h = max(1, min(ay1 - ay0, by1 - by0))
            gap = max(bx0 - ax1, ax0 - bx1)
            return ov > 0.5 * h and gap < 3 * h
        skipped = [l for l in lines if l.get("skip")]
        for e, txt, sty, comp, sc in todo:
            if any(same_row(e["box"], l["box"]) for l in skipped):
                e["skip"] = "part of a row that is left alone"
                continue
            fp = next(f for f in FONTS if os.path.basename(f) == e["font"])
            x0, y0, x1, y1 = e["box"]
            if comp is not None:   # erase exactly this line's glyphs (not the neighbours' descenders)
                ext = cv2.dilate((comp > 0.05).astype(np.uint8), np.ones((3, 3), np.uint8)).astype(np.float32)
            else:
                ext = np.zeros((orig.shape[0], orig.shape[1]), np.float32)
                ext[max(0, y0 - 1):y1 + 2, max(0, x0 - 1):x1 + 2] = 1.0
            Hh, Ww = hd.shape[:2]
            ow = int(round(sty["ow"] * k)) if sty["outline"] is not None else 0
            padk = ow + 2 * k + 2
            cx0, cy0 = max(0, x0 * k - padk), max(0, y0 * k - padk)
            cx1, cy1 = min(Ww, (x1 + 1) * k + padk), min(Hh, (y1 + 1) * k + padk)
            big = cv2.resize(ext, (Ww, Hh), interpolation=cv2.INTER_NEAREST)[cy0:cy1, cx0:cx1]
            draw(hd, k, (x0, y0, x1, y1), txt, fp, sty, big)
            e["drawn"] = True
            nd += 1
        rep[i] = lines
        if any(l.get("drawn") for l in lines):
            out = Image.fromarray(hd, "RGBA")
            out.save(os.path.join(a.out, i + ".png"), optimize=True)
            if a.report:
                bg = lambda im: Image.alpha_composite(Image.new("RGBA", im.size, (110, 100, 150, 255)), im).convert("RGB")
                pair = Image.new("RGB", (hdimg.width * 2 + 8, hdimg.height), (0, 0, 0))
                pair.paste(bg(hdimg), (0, 0)); pair.paste(bg(out), (hdimg.width + 8, 0))
                pair.save(os.path.join(a.report, i + ".png"))
    json.dump(rep, open(os.path.join(a.report or a.out, "report.json"), "w"), indent=1)
    print("lines drawn: %d in %d textures" % (nd, sum(1 for v in rep.values() if any(l.get("drawn") for l in v))))


if __name__ == "__main__":
    main()
