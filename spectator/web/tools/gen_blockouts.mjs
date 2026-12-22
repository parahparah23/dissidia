// DEVELOPMENT-TIME generator of public/stages/<id>.json from the stage's own geometry (map/<name>.gmo, read from YOUR
// disc; only numbers are written, nothing of the model). floors: upward facing triangles. FLAT ones (normal.y >= FLAT)
// are sampled on a 0.5 m grid, clustered into floor levels by height (every height peak with >= 2 m2 of floor, no cap
// of 16:
//             ledges, steps and small platforms are levels too) and the cells of each level merged into 1 m boxes. SLOPED ones (SLOPE <= normal.y < FLAT: ramps, stairs' surfaces, tilted decks, rubble)
//             are kept as triangles (`ramps`, base64 Int16 x10 cm) on levels of their own (`ramp: true`, grouped by 2.5 m of height), their footprint is also written as boxes (2D map / camera).
//   rails   : meshes whose bone is named grind* (the game's grind rails, Planet's Core): the tube's centre line (BFS rings of the welded mesh), radius.
//             Also meshes with >= 12 grinding samples (script 210 / 212, RIDES=<dir of replay exports>) within 0.5 m of their centre line: stage 6 handrail*, 8 DES_08 polySurface1123, 16 DES_12 polySurface7065-68 (measured).
//   walls   : near vertical faces >= 2.5 m tall inside the playfield, merged into segments (x0 z0 x1 z1 ylo yhi), drawn as faint outlines.
//   probe   : the game's own movement sweep: every collision floor height on a 2 m grid. Adds the floors the
//             map has no upward faces for (Crystal World: an invisible ground at y -16.6 under the whole arena, fighters stand on it); a deep pit / death floor (pit < base - 8) is not added.
//   ISO=<disc> node tools/gen_blockouts.mjs [ids...]   (default: every id of src/stages.js STAGE_MAP)     DUMP=<dir> also writes <id>.grid.json for tests/blockout_sheet.mjs
import fs from 'node:fs'; import path from 'node:path'; import { fileURLToPath } from 'node:url';
import { isoOpen, isoGet, isoHas } from '../src/iso/isofs.js';
import { parseGMO } from '../src/iso/gmo.js';
import { buildStageData } from '../src/iso/stagemodel.js';
import { STAGE_MAP } from '../src/stages.js';
const here = path.dirname(fileURLToPath(import.meta.url)), out = process.env.OUT || path.join(here, '..', 'public', 'stages');   // OUT=<dir> writes elsewhere (tests)
if (!process.env.ISO) { console.error('Set ISO=<your disc>'); process.exit(2); }
await isoOpen(await fs.openAsBlob(process.env.ISO));
const ids = process.argv.slice(2).length ? process.argv.slice(2).map(Number) : Object.keys(STAGE_MAP).map(Number);
const CS = 1, SS = 0.5, FLAT = 0.985, SLOPE = 0.5, MIN_AREA_M2 = 2, LVL_TOL = 0.55, WALL_H = 2.5;
const ROI = JSON.parse(fs.readFileSync(path.join(here, 'roi.json')));   // roi.json: the playfield of each stage as the in-game sweep probe saw it (bounds, base height); everything is searched inside it, grown by 30 % + 10 m
const PROBE = process.env.PROBE || path.join(process.env.HOME || '', 'dissidia/spec2/probe');
const q1 = (v) => Math.round(v * 10) / 10;
const ownerSkip = /sky|ceil|tenjo|tenjyo/i;   // sky, ceilings (DES_* are NOT skipped: stage 4's floor is almost entirely DES_04)
const RAIL_NAME = /grind|handrail/i, RIDE_SCRIPTS = [210, 212], RIDE_R = 0.5, MIN_HITS = 12;   // rail meshes: by name (stage 7 grind*, stage 6 handrail*) or by evidence (>= MIN_HITS grinding samples within RIDE_R of the centre line)
/** Grinding samples (script 210 / 212, feet on the rail) of every replay export in RIDES, per stage id: [[x, y, z], ...] */
const standing = new Map(), runs = new Map();   // stage id -> Set of 'x,y,z' (x2, rounded): where fighters of the given replays stood
async function rideSamples() {
  const res = new Map(); const dir = process.env.RIDES; if (!dir || !fs.existsSync(dir)) return res;
  const { parseReplay } = await import('../src/protocol.js');
  for (const f of fs.readdirSync(dir)) { if (!f.endsWith('.json')) continue; let pm; try { pm = parseReplay(JSON.parse(fs.readFileSync(path.join(dir, f), 'utf8'))); } catch (e) { continue; }
    const a = res.get(pm.match.stage) || [], st = standing.get(pm.match.stage) || new Set(); res.set(pm.match.stage, a); standing.set(pm.match.stage, st);
    const cur = []; let prev = null; const runsOf = runs.get(pm.match.stage) || []; runs.set(pm.match.stage, runsOf); const endRun = (fi) => { if (cur[fi] && cur[fi].length >= 10) runsOf.push(cur[fi]); cur[fi] = null; };
    for (const fr of pm.frames) { const pf = prev; prev = fr; for (let fi = 0; fi < fr.fighters.length; fi++) { const s = fr.fighters[fi], q = pf && pf.fighters[fi], dt = pf ? fr.t - pf.t : 0; if (s.out || !isFinite(s.x)) { endRun(fi); continue; }
      if (RIDE_SCRIPTS.includes(s.script) && q && dt > 0 && Math.hypot(s.x - q.x, s.y - q.y, s.z - q.z) / dt > 3) { a.push([s.x, s.y, s.z]); (cur[fi] || (cur[fi] = [])).push([s.x, s.y, s.z]); } else endRun(fi);
      if (RIDE_SCRIPTS.includes(s.script)) { }   // a grinding fighter moves (scripts 210 / 212 standing still elsewhere are something else)
      else if (!s.air && !s.down && !s.ko && s.script < 100 && s.hp > 0) st.add(Math.round(s.x * 2) + ',' + Math.round(s.y * 2) + ',' + Math.round(s.z * 2)); } } }   // standing spots (0.5 m)
  return res;
}
const segDist = (p, A, B) => { const ex = B[0] - A[0], ey = B[1] - A[1], ez = B[2] - A[2], l2 = ex * ex + ey * ey + ez * ez, t = l2 > 0 ? Math.max(0, Math.min(1, ((p[0] - A[0]) * ex + (p[1] - A[1]) * ey + (p[2] - A[2]) * ez) / l2)) : 0; return Math.hypot(p[0] - A[0] - ex * t, p[1] - A[1] - ey * t, p[2] - A[2] - ez * t); };
/** Centre lines of tube-like meshes: weld the vertices, per connected piece BFS from one end, ring centroids. Candidates are every group (name match or ride evidence decides). */
function tubes(g, top) {   // top: a handrail fence (tall thin panel): the grindable line is its TOP edge (measured on stage 6: grinders' feet at the fence top); tubes: the axis
  const P = g.pos, key = new Map(), V = [], map = new Int32Array(P.length / 3);
  for (let i = 0; i < map.length; i++) { const k = Math.round(P[i * 3] * 50) + ',' + Math.round(P[i * 3 + 1] * 50) + ',' + Math.round(P[i * 3 + 2] * 50); let v = key.get(k); if (v == null) { v = V.length; key.set(k, v); V.push([P[i * 3], P[i * 3 + 1], P[i * 3 + 2]]); } map[i] = v; }
  const adj = V.map(() => new Set());
  for (let i = 0; i < g.idx.length; i += 3) { const t = [map[g.idx[i]], map[g.idx[i + 1]], map[g.idx[i + 2]]]; for (let a = 0; a < 3; a++) { const u = t[a], w = t[(a + 1) % 3]; if (u !== w) { adj[u].add(w); adj[w].add(u); } } }
  const bfs = (s, d) => { d[s] = 0; const q = [s]; for (let h = 0; h < q.length; h++) for (const w of adj[q[h]]) if (d[w] < 0) { d[w] = d[q[h]] + 1; q.push(w); } return q; };
  const seen = new Int32Array(V.length).fill(-1), out = [];
  for (let s = 0; s < V.length; s++) {
    if (seen[s] >= 0) continue; const comp = bfs(s, seen); if (comp.length < 6) continue;
    let far = comp[0]; const d1 = new Int32Array(V.length).fill(-1); bfs(comp[0], d1); for (const v of comp) if (d1[v] > d1[far]) far = v;
    const d = new Int32Array(V.length).fill(-1); bfs(far, d); const mx = Math.max(...comp.map((v) => d[v])), ring = Array.from({ length: mx + 1 }, () => []); for (const v of comp) ring[d[v]].push(V[v]);
        const rr = ring.filter((r) => r.length), pts = rr.map((r) => { const hi = Math.max(...r.map((p) => p[1])), lo = Math.min(...r.map((p) => p[1])), use = top && hi - lo > 0.5 ? r.filter((p) => p[1] > hi - 0.3) : r; return [0, 1, 2].map((k) => use.reduce((a, p) => a + p[k], 0) / use.length); });
    let rad = 0, n = 0; rr.forEach((r, i) => { for (const p of r) { rad += Math.hypot(p[0] - pts[i][0], p[2] - pts[i][2]); n++; } });   // radius = horizontal spread of the ring
    let len = 0; for (let i = 1; i < pts.length; i++) len += Math.hypot(pts[i][0] - pts[i - 1][0], pts[i][1] - pts[i - 1][1], pts[i][2] - pts[i - 1][2]);
    if (pts.length >= 3 && len >= 3) out.push({ pts, r: rad / Math.max(1, n), len });
  }
  return out;
}
function rails(data, id, samples) {
  const res = [], rides = samples.get(id) || [];
  for (const g of data.groups) {
    if (g.layer === 'sky') continue; const byName = RAIL_NAME.test(g.owner + '/' + g.bone);
    if (!byName && !rides.length) continue;
    for (const t of tubes(g, /handrail/i.test(g.owner))) {
      let hits = 0; if (rides.length) for (const p of rides) { for (let i = 0; i + 1 < t.pts.length; i++) if (segDist(p, t.pts[i], t.pts[i + 1]) < RIDE_R) { hits++; break; } }
      if (!byName && (hits < MIN_HITS || t.r > (process.env.RMAX ? +process.env.RMAX : 1.2))) continue;
      const near = (A, B) => A.reduce((m, p) => { let d = 1e9; for (let i = 0; i + 1 < B.length; i++) d = Math.min(d, segDist(p, B[i], B[i + 1])); return m + d; }, 0) / A.length;
      if (res.some((o) => near(t.pts, o.pts) < 0.6 && near(o.pts, t.pts) < 0.6)) continue;   // the same tube in a second material group
      res.push({ name: (g.owner + '/' + g.bone).replace(/^(INS|DES)_/, ''), by: byName ? 'name' : 'rides', hits, r: q1(Math.max(0.1, t.r)), pts: t.pts.map((p) => p.map(q1)) });
    }
  }
  // grinding the map data does not explain (< 60 % of the samples within RIDE_R of a found line, e.g. stage 10's fragmented meshes): the observed grind runs themselves, thinned to ~1.5 m
  const left = (runs.get(id) || []).filter((r) => { let on = 0; for (const p of r) if (res.some((o) => o.pts.some((q, i) => i + 1 < o.pts.length && segDist(p, q, o.pts[i + 1]) < RIDE_R))) on++; return on / r.length < 0.6; });
  if (rides.length >= 30 && left.length) for (const r of left) { const pts = [r[0]]; for (const p of r) if (Math.hypot(p[0] - pts[pts.length - 1][0], p[1] - pts[pts.length - 1][1], p[2] - pts[pts.length - 1][2]) >= 1.5) pts.push(p); if (pts.length >= 3) res.push({ name: 'ride', by: 'observed', hits: r.length, r: 0.2, pts: pts.map((p) => p.map(q1)) }); }
  return res;
}
function b64(i16) { return Buffer.from(i16.buffer, i16.byteOffset, i16.byteLength).toString('base64'); }
const RIDE_SAMPLES = await rideSamples();
for (const id of ids) {
  const name = STAGE_MAP[id]; if (!name || !isoHas(`map/${name}.gmo`)) { console.log('stage', id, 'no map'); continue; }
  const data = await buildStageData(parseGMO(await isoGet(`map/${name}.gmo`)), { tagOwner: true });
  const roi = ROI[id], rb = roi ? roi.bounds : null, mx = rb ? (rb[2] - rb[0]) * .3 + 10 : 0, mz = rb ? (rb[3] - rb[1]) * .3 + 10 : 0;
  const yLo = roi ? (roi.ymin != null ? roi.ymin : roi.base - 40) : -1e9, yHi = roi ? roi.base + 70 : 1e9;
  const inRoi = (x, z) => !rb || (x >= rb[0] - mx && x <= rb[2] + mx && z >= rb[1] - mz && z <= rb[3] + mz);
  const flat = [], slope = [], wallSeg = new Map(); let minY = 1e9;
  for (const g of data.groups) {
    const P = g.pos; for (let i = 1; i < P.length; i += 3) minY = Math.min(minY, P[i]);
    if (g.layer === 'sky' || ownerSkip.test(g.owner || '') || /grind/i.test(g.owner || '')) continue;
    for (let i = 0; i < g.idx.length; i += 3) {
      const a = g.idx[i] * 3, b = g.idx[i + 1] * 3, c = g.idx[i + 2] * 3;
      const ux = P[b] - P[a], uy = P[b + 1] - P[a + 1], uz = P[b + 2] - P[a + 2], vx = P[c] - P[a], vy = P[c + 1] - P[a + 1], vz = P[c + 2] - P[a + 2];
      const nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, len = Math.hypot(nx, ny, nz); if (len < 1e-9) continue;
      const cx = (P[a] + P[b] + P[c]) / 3, cy = (P[a + 1] + P[b + 1] + P[c + 1]) / 3, cz = (P[a + 2] + P[b + 2] + P[c + 2]) / 3;
      if (!inRoi(cx, cz) || cy < yLo || cy > yHi) continue;
      const un = ny / len;
      if (Math.abs(un) < 0.2) {   // wall: horizontal extent segment + height
        const ys = [P[a + 1], P[b + 1], P[c + 1]], h = Math.max(...ys) - Math.min(...ys); if (h < WALL_H) continue;
        const xs = [[P[a], P[a + 2]], [P[b], P[b + 2]], [P[c], P[c + 2]]]; let bi = 0, bj = 1, bd = -1;
        for (let p = 0; p < 3; p++) for (let q = p + 1; q < 3; q++) { const dd = Math.hypot(xs[p][0] - xs[q][0], xs[p][1] - xs[q][1]); if (dd > bd) { bd = dd; bi = p; bj = q; } }
        if (bd < 0.4) continue;
        const ang = Math.round(((Math.atan2(xs[bj][1] - xs[bi][1], xs[bj][0] - xs[bi][0]) + Math.PI * 2) % Math.PI) / (Math.PI / 12)) % 12, k = Math.round(cx / 1.5) + ',' + Math.round(cz / 1.5) + ',' + ang, e = wallSeg.get(k);
        const seg = { x0: xs[bi][0], z0: xs[bi][1], x1: xs[bj][0], z1: xs[bj][1], y0: Math.min(...ys), y1: Math.max(...ys), a: bd * h };
        if (!e) wallSeg.set(k, seg); else { e.a += seg.a; e.y0 = Math.min(e.y0, seg.y0); e.y1 = Math.max(e.y1, seg.y1); const pts = [[e.x0, e.z0], [e.x1, e.z1], [seg.x0, seg.z0], [seg.x1, seg.z1]]; let b0 = 0, b1 = 1, dm = -1; for (let p = 0; p < 4; p++) for (let q = p + 1; q < 4; q++) { const dd = Math.hypot(pts[p][0] - pts[q][0], pts[p][1] - pts[q][1]); if (dd > dm) { dm = dd; b0 = p; b1 = q; } } e.x0 = pts[b0][0]; e.z0 = pts[b0][1]; e.x1 = pts[b1][0]; e.z1 = pts[b1][1]; }
        continue;
      }
      if (un < SLOPE) continue;
      const area = Math.abs(ny) / 2; if (area < 0.02) continue;
      if (un >= FLAT) flat.push([P[a], P[a + 2], P[b], P[b + 2], P[c], P[c + 2], P[a + 1], P[b + 1], P[c + 1], area]);
      else if (area >= 0.1) slope.push([P[a], P[a + 1], P[a + 2], P[b], P[b + 1], P[b + 2], P[c], P[c + 1], P[c + 2], area, cy]);
    }
  }
  // bounds of everything kept
  let x0 = 1e9, z0 = 1e9, x1 = -1e9, z1 = -1e9;
  for (const t of flat) for (let k = 0; k < 6; k += 2) { x0 = Math.min(x0, t[k]); x1 = Math.max(x1, t[k]); z0 = Math.min(z0, t[k + 1]); z1 = Math.max(z1, t[k + 1]); }
  for (const t of slope) for (let k = 0; k < 9; k += 3) { x0 = Math.min(x0, t[k]); x1 = Math.max(x1, t[k]); z0 = Math.min(z0, t[k + 2]); z1 = Math.max(z1, t[k + 2]); }
  if (rb && isFinite(x0)) { x0 = Math.min(x0, rb[0] - mx); z0 = Math.min(z0, rb[1] - mz); x1 = Math.max(x1, rb[2] + mx); z1 = Math.max(z1, rb[3] + mz); }   // the grid covers the whole search area (probe / observed floors may lie outside the map's floors)
  if (!isFinite(x0)) { console.log('stage', id, 'no walkable geometry'); continue; }
  const gx0 = Math.floor(x0) - 2, gz0 = Math.floor(z0) - 2, W = Math.ceil(x1 - gx0) + 4, H = Math.ceil(z1 - gz0) + 4;
  // rasterise flat triangles: samples (cell, y) every SS metres
  const sc = [], sy = [], sk = [], addTri = (ax, az, bx, bz, cx, cz, ay, by, cy, cb) => {
    const mnx = Math.min(ax, bx, cx), mxx = Math.max(ax, bx, cx), mnz = Math.min(az, bz, cz), mxz = Math.max(az, bz, cz);
    const d = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz); if (Math.abs(d) < 1e-9) return;
    let any = false;
    for (let pz = Math.ceil(Math.max(mnz, gz0) / SS) * SS; pz <= Math.min(mxz, gz0 + H); pz += SS) for (let px = Math.ceil(Math.max(mnx, gx0) / SS) * SS; px <= Math.min(mxx, gx0 + W); px += SS) {
      const l1 = ((bz - cz) * (px - cx) + (cx - bx) * (pz - cz)) / d, l2 = ((cz - az) * (px - cx) + (ax - cx) * (pz - cz)) / d, l3 = 1 - l1 - l2; if (l1 < 0 || l2 < 0 || l3 < 0) continue;
      const i = Math.floor(px - gx0), j = Math.floor(pz - gz0); if (i < 0 || j < 0 || i >= W || j >= H) continue; const yy = l1 * ay + l2 * by + l3 * cy; if (yy < yLo || yy > yHi) continue; sc.push(j * W + i); sy.push(yy); sk.push(0); any = true;
    }
    if (!any) { const i = Math.floor((ax + bx + cx) / 3 - gx0), j = Math.floor((az + bz + cz) / 3 - gz0); if (i >= 0 && j >= 0 && i < W && j < H) { sc.push(j * W + i); sy.push((ay + by + cy) / 3); sk.push(0); } }   // a sliver: its centroid cell
  };
  const rampH = new Map();   // cell -> heights of the sloped surfaces over it (a probe floor on a ramp is the ramp, not another level)
  for (const t of slope) { const [ax, ay, az, bx, by, bz, cx, cy, cz] = t, d = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz); if (Math.abs(d) < 1e-9) continue;
    for (let pz = Math.ceil(Math.max(Math.min(az, bz, cz), gz0) / SS) * SS; pz <= Math.min(Math.max(az, bz, cz), gz0 + H); pz += SS) for (let px = Math.ceil(Math.max(Math.min(ax, bx, cx), gx0) / SS) * SS; px <= Math.min(Math.max(ax, bx, cx), gx0 + W); px += SS) {
      const l1 = ((bz - cz) * (px - cx) + (cx - bx) * (pz - cz)) / d, l2 = ((cz - az) * (px - cx) + (ax - cx) * (pz - cz)) / d, l3 = 1 - l1 - l2; if (l1 < 0 || l2 < 0 || l3 < 0) continue;
      const k = Math.floor(pz - gz0) * W + Math.floor(px - gx0); (rampH.get(k) || rampH.set(k, []).get(k)).push(l1 * ay + l2 * by + l3 * cy); } }
  let probeN = 0;   // the game's own collision floors: 2 m x 2 m of floor around every probe point (4 one-metre cells), unless it is the pit / death floor
  const pf = path.join(PROBE, `stage${id}.txt`);
  if (fs.existsSync(pf)) {
    const pit = roi ? roi.pit : null, deep = pit != null && roi.base != null && pit < roi.base - 8;
    for (const ln of fs.readFileSync(pf, 'utf8').split('\n')) {
      if (!ln || ln[0] === '#') continue; const f = ln.trim().split(/\s+/).map(Number); if (f.length < 3) continue; const px = f[0], pz = f[1];
      if (rb && (px < rb[0] - mx || px > rb[2] + mx || pz < rb[1] - mz || pz > rb[3] + mz)) continue;
      for (let k = 2; k < f.length; k++) { const y = f[k]; if (y < yLo || y > yHi || (deep && y < pit + 0.5)) continue;
        for (const dx of [-1, 0]) for (const dz of [-1, 0]) { const i = Math.floor(px + dx + 0.5 - gx0), j = Math.floor(pz + dz + 0.5 - gz0); if (i >= 0 && j >= 0 && i < W && j < H) { const hs = rampH.get(j * W + i); if (hs && hs.some((h) => Math.abs(h - y) < 0.9)) continue; for (let r = 0; r < 4; r++) { sc.push(j * W + i); sy.push(y); sk.push(1); } } } probeN++; }
    }
  }
  for (const t of flat) addTri(t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8]);

  // observed floors (OBSERVED=0 turns it off): standing spots of the replays in RIDES. Where no map surface or probe
  // floor is near, they become floors of something the static map lacks (moving platforms: stage 5 parts*, stage 19),
  // drawn as dim plates like the probe's.
  let obsN = 0; if (process.env.OBSERVED !== '0') for (const k of standing.get(id) || []) { const [qx, qy, qz] = k.split(',').map((v) => +v / 2), i = Math.floor(qx - gx0), j = Math.floor(qz - gz0); if (i >= 0 && j >= 0 && i < W && j < H && qy >= yLo && qy <= yHi) { for (let r = 0; r < 4; r++) { sc.push(j * W + i); sy.push(qy); sk.push(1); } obsN++; } }
  // levels: height peaks (0.1 m bins, window +-LVL_TOL), each takes every sample within the window; stop below MIN_AREA_M2 of samples
  const N = sy.length, alive = new Uint8Array(N).fill(1), minS = MIN_AREA_M2 / (SS * SS), levelsRaw = [];
  let yMin = 1e9, yMax = -1e9; for (const v of sy) { if (v < yMin) yMin = v; if (v > yMax) yMax = v; }
  const nb = Math.ceil((yMax - yMin) * 10) + 3, bins = new Float64Array(nb);
  for (let i = 0; i < N; i++) bins[Math.round((sy[i] - yMin) * 10) + 1]++;
  const WIN = Math.round(LVL_TOL * 10);
  while (levelsRaw.length < 120) {
    let bk = -1, bv = 0; for (let k = 0; k < nb; k++) { let s = 0; for (let d = -WIN; d <= WIN; d++) if (k + d >= 0 && k + d < nb) s += bins[k + d]; if (s > bv) { bv = s; bk = k; } }
    if (bv < minS) break;
    // the level takes every sample of the bin window around the peak (+-LVL_TOL); its height = their mean
    const yc = yMin + (bk - 1) / 10, cells = new Set(), mcells = new Set(); let tot = 0, cnt = 0;
    for (let i = 0; i < N; i++) if (alive[i] && Math.abs(sy[i] - yc) <= WIN / 10 + 0.05) { alive[i] = 0; bins[Math.round((sy[i] - yMin) * 10) + 1]--; cells.add(sc[i]); if (!sk[i]) mcells.add(sc[i]); tot += sy[i]; cnt++; }
    if (!cnt) break;
    levelsRaw.push({ y0: tot / cnt, cells, mcells });
  }
  const boxesOf = (cells) => {
    const g = new Uint8Array(W * H); for (const c of cells) g[c] = 1;
    const boxes = []; let open = new Map();
    for (let j = 0; j <= H; j++) {
      const runs = []; if (j < H) for (let i = 0; i < W;) { if (!g[j * W + i]) { i++; continue; } let k = i; while (k < W && g[j * W + k]) k++; runs.push([i, k]); i = k; }
      const next = new Map(); for (const [a, b] of runs) { const key = a + ',' + b, o = open.get(key); next.set(key, o ? { ...o } : { a, b, j0: j }); }
      for (const [key, o] of open) if (!next.has(key)) boxes.push([gx0 + o.a * CS, gz0 + o.j0 * CS, gx0 + o.b * CS, gz0 + j * CS]);
      open = next;
    }
    return boxes;
  };
  let dropped = 0, mtot = 0; for (let i = 0; i < N; i++) if (!sk[i]) { mtot++; if (alive[i]) dropped++; }   // map floor samples left out (patches under MIN_AREA_M2 per height)
  const outLevels = [];
  for (const l of levelsRaw) {
    // ghost = floor cells only the game's collision probe knows (no map surface within a cell of them): invisible ground, drawn dim
    const near = (c) => { const i = c % W, j = (c / W) | 0; for (let dj = -1; dj <= 1; dj++) for (let di = -1; di <= 1; di++) if (l.mcells.has((j + dj) * W + i + di)) return true; return false; };
    const gcells = new Set(); for (const c of l.cells) if (!l.mcells.has(c) && !near(c)) gcells.add(c);
    const mesh = new Set(); for (const c of l.cells) if (!gcells.has(c)) mesh.add(c);
    const lv = { y: Math.round(l.y0 * 10) / 10, walk: true, boxes: boxesOf(mesh), area: l.cells.size }; if (gcells.size) lv.ghost = boxesOf(gcells); outLevels.push(lv);
  }
  // ramps: sloped triangles grouped by 2.5 m of height (area weighted), one `ramp` level per group
  slope.sort((a, b) => a[10] - b[10]);
  const rampLevels = []; { let cur = null; for (const t of slope) { if (!cur || t[10] - cur.lo > 2.5) { cur = { lo: t[10], tris: [], a: 0, sy: 0 }; rampLevels.push(cur); } cur.tris.push(t); cur.a += t[9]; cur.sy += t[9] * t[10]; } }
  for (const r of rampLevels) {
    if (r.a < MIN_AREA_M2) continue;
    const cells = new Set(); for (const t of r.tris) addCells(t, cells);
    const i16 = new Int16Array(r.tris.length * 9); r.tris.forEach((t, k) => { for (let m = 0; m < 9; m++) i16[k * 9 + m] = Math.round(t[m] * 10); });
    outLevels.push({ y: Math.round(r.sy / r.a * 10) / 10, walk: true, ramp: true, boxes: boxesOf(cells), ramps: b64(i16), area: r.a });
  }
  function addCells(t, cells) { const [ax, ay, az, bx, by, bz, cx, cy, cz] = t; const mnx = Math.min(ax, bx, cx), mxx = Math.max(ax, bx, cx), mnz = Math.min(az, bz, cz), mxz = Math.max(az, bz, cz), d = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz); if (Math.abs(d) < 1e-9) return; let any = false;
    for (let pz = Math.ceil(Math.max(mnz, gz0) / SS) * SS; pz <= Math.min(mxz, gz0 + H); pz += SS) for (let px = Math.ceil(Math.max(mnx, gx0) / SS) * SS; px <= Math.min(mxx, gx0 + W); px += SS) { const l1 = ((bz - cz) * (px - cx) + (cx - bx) * (pz - cz)) / d, l2 = ((cz - az) * (px - cx) + (ax - cx) * (pz - cz)) / d; if (l1 < 0 || l2 < 0 || 1 - l1 - l2 < 0) continue; const i = Math.floor(px - gx0), j = Math.floor(pz - gz0); if (i >= 0 && j >= 0 && i < W && j < H) { cells.add(j * W + i); any = true; } }
    if (!any) { const i = Math.floor((ax + bx + cx) / 3 - gx0), j = Math.floor((az + bz + cz) / 3 - gz0); if (i >= 0 && j >= 0 && i < W && j < H) cells.add(j * W + i); } }
  outLevels.sort((a, b) => a.y - b.y);
  let bx0 = 1e9, bz0 = 1e9, bx1 = -1e9, bz1 = -1e9; for (const l of outLevels) for (const b of l.boxes.concat(l.ghost || [])) { bx0 = Math.min(bx0, b[0]); bz0 = Math.min(bz0, b[1]); bx1 = Math.max(bx1, b[2]); bz1 = Math.max(bz1, b[3]); }
  // base (scene y 0 = the generated disc): the biggest flat level within 3 m of a fighter start height (the probe's start positions), else within 14 m of the probe's floor height, else the biggest
  const flatLv = outLevels.filter((l) => !l.ramp), sy0 = roi && roi.start ? roi.start.map((p) => p[1]) : [];
  const pick = (f) => { const c = flatLv.filter(f); return c.length ? c.reduce((a, b) => (b.area > a.area ? b : a), c[0]) : null; };
  const main = pick((l) => sy0.some((v) => Math.abs(l.y - v) <= 3)) || (roi && roi.base != null && pick((l) => Math.abs(l.y - roi.base) <= 14)) || pick(() => true);
  const walls = [...wallSeg.values()].filter((w) => w.a > 4).sort((a, b) => b.a - a.a).slice(0, 700).map((w) => [q1(w.x0), q1(w.z0), q1(w.x1), q1(w.z1), q1(w.y0), q1(w.y1)]);
  const rl = rails(data, id, RIDE_SAMPLES);
  const oldS = roi || null;
  for (const l of outLevels) delete l.area;
  const json = { id, step: CS, centre: [Math.round((bx0 + bx1) / 2), Math.round((bz0 + bz1) / 2)], radius: Math.round(Math.max(bx1 - bx0, bz1 - bz0) / 2), bounds: [bx0, bz0, bx1, bz1], base: main.y, floor: main.y, pit: Math.round(minY),
    levels: outLevels, walls, rails: rl, start: oldS && oldS.start ? oldS.start : [[Math.round((bx0 + bx1) / 2) - 6.5, main.y, Math.round((bz0 + bz1) / 2)], [Math.round((bx0 + bx1) / 2) + 6.5, main.y, Math.round((bz0 + bz1) / 2)]], src: `upward faces / walls / grind rails of map/${name}.gmo (tools/gen_blockouts.mjs, development time; numbers only)` };
  fs.writeFileSync(path.join(out, id + '.json'), JSON.stringify(json));
  console.log(`stage ${id} (${name}): ${flat.length} flat + ${slope.length} sloped tris + ${probeN} probe floors + ${obsN} observed spots, ${outLevels.filter((l) => !l.ramp).length} levels + ${outLevels.filter((l) => l.ramp).length} ramp levels, ${outLevels.reduce((s, l) => s + l.boxes.length, 0)} boxes + ${outLevels.reduce((s, l) => s + (l.ghost ? l.ghost.length : 0), 0)} ghost, ${walls.length} walls, ${rl.length} rails, ${(JSON.stringify(json).length / 1024).toFixed(0)} KB, map floor area left out ${(100 * dropped / Math.max(1, mtot)).toFixed(2)} %, base ${json.base}`);
}
