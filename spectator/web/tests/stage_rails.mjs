// Grind rails in the Simple stage. Found three ways (docs/spectator.md "Floors, rails, walls"): by NAME (map meshes
// grind* on stages 4 and 7, handrail* on stage 6), by EVIDENCE (a mesh whose centre line has >= 12 grinding samples of
// real replays within 0.5 m: stage 3 line*, 6, 8 polySurface1123, 16 polySurface7065-68, 17 Z_addline) and, where the
// map data does not explain the ride (stage 10), the observed grind paths.
//   node tests/stage_rails.mjs [replay.json ...]    (no ISO needed; default: tests/fixtures/rails_s*.json = windows of real replays around grinding on stages 3, 6, 7, 8, 10, 16)
// Checks: the rails exist exactly for those stages (stage 7: the 11 grind* tubes), are ONE mesh (1 draw call), are no slab level (the camera collision ignores them);
// and in the replays the grinding samples (script 210 = grind, 212 = grind turn / exit, moving > 3 m/s; feet on the line) lie within RIDE_TOL of a drawn rail.
import fs from 'node:fs';
import { prepareBlockout, nearestRail, segmentSlabs } from '../src/blockout_data.js';
import { buildRails } from '../src/view3d/blockout.js';
import { parseReplay } from '../src/protocol.js';
let fails = 0; const ok = (c, m) => { console.log((c ? 'PASS ' : 'FAIL ') + m); if (!c) fails++; };
const RAIL_STAGES = [3, 4, 6, 7, 8, 10, 16, 17], dir = new URL('../public/stages/', import.meta.url);
const args = process.argv.slice(2); const files = args.slice();
for (const id of [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 15, 16, 17, 18, 19, 20, 21]) {
  const b = prepareBlockout(JSON.parse(fs.readFileSync(new URL(`${id}.json`, dir), 'utf8'))), n = (b.rails || []).length;
  if (RAIL_STAGES.includes(id)) {
    ok(id !== 7 || n === 11, `stage ${id}: ${n} rails${id === 7 ? ' (the 11 grind* tubes)' : ''}`);
    ok(n > 0 && b.rails.every((r) => r.pts.length >= 3 && r.pts.reduce((s, p, i, a) => s + (i ? Math.hypot(p[0] - a[i - 1][0], p[1] - a[i - 1][1], p[2] - a[i - 1][2]) : 0), 0) > 3), `stage ${id}: every rail has a centre line of >= 3 points and > 3 m`);
    const m = buildRails(b, { hue: 200 }); ok(m.isMesh && m.geometry.attributes.position.count === b.rails.reduce((s, r) => s + r.pts.length * 8, 0), `stage ${id}: all rails are ONE mesh (${m.geometry.attributes.position.count} vertices)`);
    const near = nearestRail(b, b.rails[0].pts[1][0], b.rails[0].pts[1][1], b.rails[0].pts[1][2]); ok(near && near.d < 0.01, `stage ${id}: nearestRail finds a centre line point`);
    ok(segmentSlabs(b, 0, 40, 0, 0, -40, 0).levels.size >= 0 && b.walk.every((l) => !l.rail), `stage ${id}: rails are no slab level (camera collision ignores them)`);
  } else ok(n === 0, `stage ${id}: no rails`);
}
// riding samples
const RIDE_TOL = 0.8;
if (!files.length) for (const f of fs.readdirSync(new URL('./fixtures/', import.meta.url))) if (/^rails_s\d+\.json$/.test(f)) files.push(new URL('./fixtures/' + f, import.meta.url).pathname);
for (const f of files) {
  const pm = parseReplay(JSON.parse(fs.readFileSync(f, 'utf8'))), id = pm.match.stage; if (!RAIL_STAGES.includes(id)) { console.log(f, 'stage', id, 'has no rails: skipped'); continue; }
  const b = prepareBlockout(JSON.parse(fs.readFileSync(new URL(`${id}.json`, dir), 'utf8'))); let on = 0, tot = 0;
  for (let i = 1; i < pm.frames.length; i++) for (let k = 0; k < pm.frames[i].fighters.length; k++) {
    const s = pm.frames[i].fighters[k], q = pm.frames[i - 1].fighters[k], dt = pm.frames[i].t - pm.frames[i - 1].t; if (s.out || !isFinite(s.x) || !(dt > 0) || !(dt < 0.2)) continue;
    if (![210, 212].includes(s.script) || Math.hypot(s.x - q.x, s.y - q.y, s.z - q.z) / dt <= 3) continue; tot++;
    const r = nearestRail(b, s.x, s.y, s.z); if (r && r.d < RIDE_TOL) on++;
  }
  ok(tot > 20 && on / tot >= 0.85, `${f.split('/').pop()} (stage ${id}): ${on}/${tot} grinding samples lie on a drawn rail (${(100 * on / Math.max(1, tot)).toFixed(0)} %)`);
}
process.exit(fails ? 1 : 0);
