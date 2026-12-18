"""Triangle lists -> one triangle strip (GE PRIM 4) per draw.

The runtime decodes every index of a draw as its own vertex, so a triangle list costs 3 vertex decodes per triangle and a
strip about 1: for a model of tens of thousands of triangles that is most of its per-frame cost on a phone. Greedy strips
along shared edges, joined into one strip with degenerate triangles. Winding is kept: strip triangle k is
(s[k], s[k+1], s[k+2]) for even k and (s[k+1], s[k], s[k+2]) for odd k, as on the GE, and a triangle only extends a strip
when that order turns the same way as the list's triangle (the game culls back faces).
"""
from collections import defaultdict
import heapq


def _same_turn(a, b):
    """same triangle, same winding (cyclic order)"""
    return a in (b, (b[1], b[2], b[0]), (b[2], b[0], b[1]))


def stripify(tris):
    """tris: [(a, b, c)] -> list of strips (each a list of vertex indices). Each strip starts at the unused triangle
    with the fewest unused neighbours (SGI-style: no stranded scraps) on its longest rotation; a candidate across an
    edge must keep the strip's winding (a double-sided copy shares the edge, turned the other way: NT cards gave
    3.5-triangle strips, 2.2 indices per triangle on the body, 10 Dec)."""
    tris = [tuple(t) for t in tris]
    n = len(tris)
    edge_tris = defaultdict(list)
    used = [len(set(t)) < 3 for t in tris]
    for t, (a, b, c) in enumerate(tris):
        if used[t]:
            continue
        for e in ((a, b), (b, c), (c, a)):
            edge_tris[frozenset(e)].append(t)

    def nbrs(t):
        a, b, c = tris[t]
        return [u for e in ((a, b), (b, c), (c, a)) for u in edge_tris[frozenset(e)] if u != t]

    deg = [sum(1 for u in nbrs(t) if not used[u]) for t in range(n)]

    def walk(first, taken):
        """strip from rotation `first`; taken: set of tris claimed in this trial"""
        strip = list(first)
        tl = []
        while True:
            e = frozenset((strip[-2], strip[-1]))
            k = len(strip) - 2
            cands = []
            for u in edge_tris[e]:
                if used[u] or u in taken:
                    continue
                x = next(v for v in tris[u] if v not in e)
                cand = (strip[-2], strip[-1], x) if k % 2 == 0 else (strip[-1], strip[-2], x)
                if _same_turn(cand, tris[u]):      # a double-sided copy shares the edge, turned the other way
                    cands.append((deg[u], u, x))
            if not cands:
                break
            _, nxt, x = min(cands)
            strip.append(x)
            taken.add(nxt)
            tl.append(nxt)
        return strip, tl

    heap = [(deg[t], t) for t in range(n) if not used[t]]
    heapq.heapify(heap)
    strips = []

    def claim(t):
        used[t] = True
        for u in nbrs(t):
            if not used[u]:
                deg[u] -= 1
                heapq.heappush(heap, (deg[u], u))

    while heap:
        d, start = heapq.heappop(heap)
        if used[start] or d != deg[start]:
            continue
        a, b, c = tris[start]
        best = None
        for r in ((a, b, c), (b, c, a), (c, a, b)):
            s, tl = walk(r, {start})
            if best is None or len(s) > len(best[0]):
                best = (s, tl)
        claim(start)
        for t in best[1]:
            claim(t)
        strips.append(best[0])
    return strips


def join(strips):
    """one strip: each next strip starts at an even position (same winding), joined by degenerate triangles"""
    out = []
    for s in strips:
        if out:
            out.append(out[-1])
            out.append(s[0])
            if len(out) % 2 == 1:
                out.append(s[0])
        out.extend(s)
    return out


def strip_triangles(s):
    """the triangles a strip draws (degenerates left out), each as the list order would give it"""
    out = []
    for k in range(len(s) - 2):
        t = (s[k], s[k + 1], s[k + 2]) if k % 2 == 0 else (s[k + 1], s[k], s[k + 2])
        if len(set(t)) == 3:
            out.append(t)
    return out


def list_to_strip(idx):
    """triangle-list indices -> strip indices, or None when the strip would not be shorter"""
    tris = [tuple(idx[i:i + 3]) for i in range(0, len(idx) - 2, 3)]
    s = join(stripify(tris))
    return s if len(s) < len(idx) else None
