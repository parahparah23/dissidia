// Blockout data (no three.js): loading and floor lookup. See view3d/blockout.js for the 3D slabs.
const base = (import.meta.env && import.meta.env.BASE_URL) || './';
const cache = new Map();
export function loadBlockout(stageId) {
  if (!cache.has(stageId)) cache.set(stageId, fetch(`${base}stages/${stageId}.json`).then((r) => (r.ok ? r.json() : null)).then((j) => (j && Array.isArray(j.levels) ? prepare(j) : null)).catch(() => null));
  return cache.get(stageId);
}
function prepare(j) {
  const walk = j.levels.filter((l) => l.walk).sort((a, b) => a.y - b.y);
  j.walk = walk; j.baseY = j.base ?? (walk.length ? walk[0].y : 0);
  for (const l of walk) if (l.ramps && typeof l.ramps === 'string') l.tris = decodeRamps(l.ramps);   // sloped floors: triangles (x y z x3), metres
  indexLevels(walk); return j;
}
function decodeRamps(b64) {
  const bin = typeof atob === 'function' ? atob(b64) : Buffer.from(b64, 'base64').toString('latin1'), u8 = new Uint8Array(bin.length); for (let i = 0; i < bin.length; i++) u8[i] = bin.charCodeAt(i);
  const i16 = new Int16Array(u8.buffer, 0, u8.length >> 1), f = new Float32Array(i16.length); for (let i = 0; i < f.length; i++) f[i] = i16[i] / 10; return f;
}
export { prepare as prepareBlockout };
/** Spatial index (built once in prepare): every level's boxes / ghost boxes / ramp triangles bucketed into GRID m cells (each item in every cell it touches grown by 1 m, the probe's horizontal slack),
 *  so a floor query looks at a handful of items instead of every box of the stage (stage 16 has 4000 boxes + 1200 ramp triangles). */
const GRID = 8, cellKey = (cx, cz) => (cx + 2048) * 4096 + (cz + 2048);
function bucket(map, cx0, cz0, cx1, cz1, item) { for (let cx = cx0; cx <= cx1; cx++) for (let cz = cz0; cz <= cz1; cz++) { const k = cellKey(cx, cz); let a = map.get(k); if (!a) map.set(k, a = []); a.push(item); } }
function indexLevels(walk) {
  for (const l of walk) {
    const bx = new Map(), gh = new Map(), tr = new Map(), cf = (v) => Math.floor(v / GRID);
    for (const q of l.boxes) bucket(bx, cf(q[0] - 1), cf(q[1] - 1), cf(q[2] + 1), cf(q[3] + 1), q);
    if (l.ghost) for (const q of l.ghost) bucket(gh, cf(q[0] - 1), cf(q[1] - 1), cf(q[2] + 1), cf(q[3] + 1), q);
    if (l.tris) { const T = l.tris; for (let k = 0; k < T.length; k += 9) bucket(tr, cf(Math.min(T[k], T[k + 3], T[k + 6]) - 1), cf(Math.min(T[k + 2], T[k + 5], T[k + 8]) - 1), cf(Math.max(T[k], T[k + 3], T[k + 6]) + 1), cf(Math.max(T[k + 2], T[k + 5], T[k + 8]) + 1), k); }
    l.ix = { bx, gh, tr };
  }
}
const inCell = (map, x, z) => { const a = map.get(cellKey(Math.floor(x / GRID), Math.floor(z / GRID))); if (a) for (let i = 0; i < a.length; i++) { const bx = a[i]; if (x >= bx[0] - 1 && x <= bx[2] + 1 && z >= bx[1] - 1 && z <= bx[3] + 1) return true; } return false; };
const probeOut = { level: null, h: 0, ghost: false };
/** Walkable floor under (x, z) for a fighter at game height y: the HIGHEST surface at or below the feet (1.2 m of
 * slack: the probe rounds the levels, standing fighters sit up to ~1 m off them) whose boxes (`boxes`: map floors,
 * `ghost`: collision-only floors) hold the point (1 m of slack).
 * Sloped levels (`tris`) give the triangle's height. Result in probeOut: level = the level's y, h = the surface height;
 * false if none. */
function probe(b, x, y, z) {
  if (b.walk.length && !b.walk[0].ix) indexLevels(b.walk);   // (hand-made blockouts of tests skip prepare)
  let bh = -1e9, bl = null, gh = false; const cid = cellKey(Math.floor(x / GRID), Math.floor(z / GRID));
  for (let i = b.walk.length - 1; i >= 0; i--) {
    const l = b.walk[i];
    if (l.tris) {   // ramp level: its own heights vary around l.y (a ramp spans several metres)
      const T = l.tris, list = l.ix.tr.get(cid); if (!list) continue;
      for (let n = 0; n < list.length; n++) {
        const k = list[n], ax = T[k], az = T[k + 2], bx = T[k + 3], bz = T[k + 5], cx = T[k + 6], cz = T[k + 8];
        if (x < Math.min(ax, bx, cx) - 1 || x > Math.max(ax, bx, cx) + 1 || z < Math.min(az, bz, cz) - 1 || z > Math.max(az, bz, cz) + 1) continue;
        const d = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz); if (Math.abs(d) < 1e-9) continue;
        let l1 = ((bz - cz) * (x - cx) + (cx - bx) * (z - cz)) / d, l2 = ((cz - az) * (x - cx) + (ax - cx) * (z - cz)) / d, l3 = 1 - l1 - l2;
        if (l1 < 0 || l2 < 0 || l3 < 0) { l1 = Math.max(0, l1); l2 = Math.max(0, l2); l3 = Math.max(0, l3); const s = l1 + l2 + l3; if (s < 1e-9) continue; l1 /= s; l2 /= s; l3 /= s;   // outside: clamp to the triangle, accepted within 1 m horizontally
          if (Math.hypot(x - (l1 * ax + l2 * bx + l3 * cx), z - (l1 * az + l2 * bz + l3 * cz)) > 1) continue; }
        const h = l1 * T[k + 1] + l2 * T[k + 4] + l3 * T[k + 7]; if (h <= y + 1.2 && h > bh) { bh = h; bl = l.y; gh = false; }
      }
      continue;
    }
    if (l.y > y + 1.2 || l.y <= bh) continue;
    if (inCell(l.ix.bx, x, z)) { bh = l.y; bl = l.y; gh = false; } else if (l.ghost && inCell(l.ix.gh, x, z)) { bh = l.y; bl = l.y; gh = true; }
  }
  probeOut.level = bl; probeOut.h = bh; probeOut.ghost = gh; return bl != null;
}
/** Level (its y, the key of the drawn slab group) of the floor under (x, z) for a fighter at game height y; null = unknown. */
export function floorAt(b, x, y, z) { return probe(b, x, y, z) ? probeOut.level : null; }
/** { level, h, ghost } of the floor under the point (a shared object: read it at once), or null. */
export function floorProbe(b, x, y, z) { return probe(b, x, y, z) ? probeOut : null; }
/** Height of that floor surface (game y; differs from the level's y on a ramp); null = unknown. */
export function floorHeight(b, x, y, z) { return probe(b, x, y, z) ? probeOut.h : null; }

/** Slab thickness drawn under each level top (view3d/blockout.js) and used for the camera's collision test. */
export const SLAB_T = 1.4;
/** Segment (a -> b, scene coordinates = game y - baseY) against the level slabs (boxes of the walkable levels, SLAB_T
 * thick under the level top, 0.15 m shrunk). Slabs holding the start point are skipped. Returns { t: first hit 0..1 (1
 * = none), levels: Set of the level heights (game y) hit }. */
const NO_LEVELS = new Set();
export function segmentSlabs(b, ax, ay, az, bx, by, bz) {
  if (b.walk.length && !b.walk[0].ix) indexLevels(b.walk);
  const dx = bx - ax, dy = by - ay, dz = bz - az, e = 0.15, ymin = Math.min(ay, by), ymax = Math.max(ay, by);
  const cx0 = Math.floor((Math.min(ax, bx) - 1) / GRID), cx1 = Math.floor((Math.max(ax, bx) + 1) / GRID), cz0 = Math.floor((Math.min(az, bz) - 1) / GRID), cz1 = Math.floor((Math.max(az, bz) + 1) / GRID);
  let tHit = 1, levels = null;
  for (const l of b.walk) {
    const y1 = l.y - b.baseY - e, y0 = l.y - b.baseY - SLAB_T + e; if (ay >= y0 && ay <= y1 + e) continue;
    if (ymax < y0 || ymin > y1) continue;   // the segment never reaches this slab's height band
    const m = l.ix.bx;
    for (let cx = cx0; cx <= cx1; cx++) for (let cz = cz0; cz <= cz1; cz++) {
      const list = m.get(cellKey(cx, cz)); if (!list) continue;
      for (let n = 0; n < list.length; n++) {
        const bo = list[n]; let t0 = 0, t1 = 1, u, v, w;
        const lx = bo[0] + e, hx = bo[2] - e, lz = bo[1] + e, hz = bo[3] - e;
        if (Math.abs(dx) < 1e-9) { if (ax < lx || ax > hx) continue; } else { u = (lx - ax) / dx; v = (hx - ax) / dx; if (u > v) { w = u; u = v; v = w; } if (u > t0) t0 = u; if (v < t1) t1 = v; if (t0 > t1) continue; }
        if (Math.abs(dy) < 1e-9) { if (ay < y0 || ay > y1) continue; } else { u = (y0 - ay) / dy; v = (y1 - ay) / dy; if (u > v) { w = u; u = v; v = w; } if (u > t0) t0 = u; if (v < t1) t1 = v; if (t0 > t1) continue; }
        if (Math.abs(dz) < 1e-9) { if (az < lz || az > hz) continue; } else { u = (lz - az) / dz; v = (hz - az) / dz; if (u > v) { w = u; u = v; v = w; } if (u > t0) t0 = u; if (v < t1) t1 = v; if (t0 > t1) continue; }
        (levels || (levels = new Set())).add(l.y); if (t0 < tHit) tHit = t0;
      }
    }
  }
  return { t: tHit, levels: levels || NO_LEVELS };
}

/** Nearest grind rail centre line to a point (game coordinates): { d, rail } or null (stages without rails). */
export function nearestRail(b, x, y, z) {
  if (!b.rails || !b.rails.length) return null; let best = null;
  for (const r of b.rails) for (let i = 0; i + 1 < r.pts.length; i++) {
    const A = r.pts[i], B = r.pts[i + 1], ex = B[0] - A[0], ey = B[1] - A[1], ez = B[2] - A[2], l2 = ex * ex + ey * ey + ez * ez;
    const t = l2 > 0 ? Math.max(0, Math.min(1, ((x - A[0]) * ex + (y - A[1]) * ey + (z - A[2]) * ez) / l2)) : 0, d = Math.hypot(x - A[0] - ex * t, y - A[1] - ey * t, z - A[2] - ez * t);
    if (!best || d < best.d) best = { d, rail: r.name };
  }
  return best;
}

/** Greedy merge of a level's 1 m box cells (all box coordinates are whole metres): { rects: [x0,z0,x1,z1]..., edges: [x0,z0,x1,z1,nx,nz]... } = the fewest big rectangles covering the union of `boxes`
 *  (top faces: 1 quad per rectangle instead of one per box) and the OUTLINE of that union as runs along the cell grid (side faces / rim lines only where no neighbour cell exists, outward normal nx,nz). */
export function mergeBoxes(boxes) {
  if (!boxes.length) return { rects: [], edges: [] };
  let x0 = 1e9, z0 = 1e9, x1 = -1e9, z1 = -1e9; for (const b of boxes) { x0 = Math.min(x0, b[0]); z0 = Math.min(z0, b[1]); x1 = Math.max(x1, b[2]); z1 = Math.max(z1, b[3]); }
  x0 = Math.floor(x0); z0 = Math.floor(z0); x1 = Math.ceil(x1); z1 = Math.ceil(z1); const W = x1 - x0, H = z1 - z0;
  if (W * H > 4e6) return { rects: boxes.map((b) => b.slice()), edges: [] };   // (absurdly large: keep the boxes as they are)
  const g = new Uint8Array(W * H);
  for (const b of boxes) for (let z = Math.floor(b[1]) - z0; z < Math.ceil(b[3]) - z0; z++) for (let x = Math.floor(b[0]) - x0; x < Math.ceil(b[2]) - x0; x++) g[z * W + x] = 1;
  const f = (x, z) => x >= 0 && z >= 0 && x < W && z < H && g[z * W + x] === 1, rects = [], edges = [], seen = new Uint8Array(W * H);
  for (let z = 0; z < H; z++) for (let x = 0; x < W; x++) {
    if (!g[z * W + x] || seen[z * W + x]) continue;
    let w = 1; while (x + w < W && g[z * W + x + w] && !seen[z * W + x + w]) w++;
    let h = 1; grow: while (z + h < H) { for (let i = 0; i < w; i++) if (!g[(z + h) * W + x + i] || seen[(z + h) * W + x + i]) break grow; h++; }
    for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) seen[(z + j) * W + x + i] = 1;
    rects.push([x0 + x, z0 + z, x0 + x + w, z0 + z + h]);
  }
  for (let z = 0; z < H; z++) {   // horizontal runs (edges along x) at the north (-z) and south (+z) sides
    for (const [dz, nz] of [[-1, -1], [1, 1]]) { let s = -1; for (let x = 0; x <= W; x++) { const on = x < W && f(x, z) && !f(x, z + dz); if (on && s < 0) s = x; else if (!on && s >= 0) { const zz = z0 + z + (nz > 0 ? 1 : 0); edges.push([x0 + s, zz, x0 + x, zz, 0, nz]); s = -1; } } }
  }
  for (let x = 0; x < W; x++) {   // vertical runs (edges along z) at the west (-x) and east (+x) sides
    for (const [dx, nx] of [[-1, -1], [1, 1]]) { let s = -1; for (let z = 0; z <= H; z++) { const on = z < H && f(x, z) && !f(x + dx, z); if (on && s < 0) s = z; else if (!on && s >= 0) { const xx = x0 + x + (nx > 0 ? 1 : 0); edges.push([xx, z0 + s, xx, z0 + z, nx, 0]); s = -1; } } }
  }
  return { rects, edges };
}
