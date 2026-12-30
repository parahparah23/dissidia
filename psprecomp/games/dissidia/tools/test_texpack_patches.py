#!/usr/bin/env python3
"""title_edges (texpack_patches.py): no grey first column, no dark corner pixels, the rest of the sheet untouched. Needs numpy and Pillow."""
import numpy as np
from PIL import Image

import texpack_patches as t

K = 4
good = np.zeros((512 * K, 512 * K, 4), np.uint8)
good[..., :3] = 255
bad = good.copy()
for x0, y0, x1, y1 in ((1, 213, 160, 446), (161, 213, 334, 418)):
    box = np.s_[y0 * K:y1 * K, x0 * K:x1 * K]
    good[box] = 255
    good[y0 * K + 50, x0 * K + 50] = bad[y0 * K + 50, x0 * K + 50] = (9, 8, 7, 255)   # art inside stays
    art = bad[y0 * K + 50, x0 * K + 50].copy()
    bad[box] = 255
    bad[y0 * K + 50, x0 * K + 50] = art
    bad[y0 * K:y1 * K, x0 * K] = (230, 232, 236, 255)      # the model's grey line
    bad[y1 * K - 1, x1 * K - 1] = bad[y0 * K, x0 * K] = 0  # rounded corners
    bad[y1 * K, x0 * K] = (97, 97, 97, 21)                 # a speck outside
got = np.array(t.title_edges(Image.fromarray(bad, "RGBA"), K))
for x0, y0, x1, y1 in ((1, 213, 160, 446), (161, 213, 334, 418)):
    box = np.s_[y0 * K:y1 * K, x0 * K:x1 * K]
    assert (got[box] == good[box]).all(), "picture %d,%d is not clean" % (x0, y0)
    assert (got[y1 * K, x0 * K, :3] == 255).all(), "dark speck outside the corner"
print("ok")
