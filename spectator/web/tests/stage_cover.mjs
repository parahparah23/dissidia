// Floor coverage of the Simple stage: for every standing fighter sample (not airborne / down / KO / out / grinding) of the given replay exports, is there a blockout slab under him?
//   node tests/stage_cover.mjs <replay.json>... [--dir public/stages] [--min 98]      (no ISO needed; replays: GET /api/matches/N/replay)
// covered = a flat box (`boxes` = map floor, `ghost` = collision-only floor plate) or sloped triangle holds the point
// (1 m horizontal slack) with its surface within 1.5 m of the feet; `tight` = within 0.6 m. Exit 1 if any stage's
// covered share is under --min (default 98 %). Stages without a stored replay are listed.
import fs from 'node:fs';
import { parseReplay } from '../src/protocol.js';
import { prepareBlockout, floorProbe } from '../src/blockout_data.js';
import { STAGE_MAP } from '../src/stages.js';
const args = process.argv.slice(2); let dir = new URL('../public/stages/', import.meta.url).pathname, min = 98; const files = [];
for (let i = 0; i < args.length; i++) { if (args[i] === '--dir') dir = args[++i]; else if (args[i] === '--min') min = +args[++i]; else files.push(args[i]); }
if (!files.length) for (const f of ['rails_s7.json', 'ultimecia_m7_cam.json']) files.push(new URL('./fixtures/' + f, import.meta.url).pathname);   // default: the two small fixtures (stage 7, stage 8)
const per = new Map(); let bad = 0;
for (const f of files) {
  const pm = parseReplay(JSON.parse(fs.readFileSync(f, 'utf8'))), id = pm.match.stage, bf = `${dir}/${id}.json`;
  if (!fs.existsSync(bf)) { console.log(f, 'stage', id, 'no blockout'); bad++; continue; }
  const b = prepareBlockout(JSON.parse(fs.readFileSync(bf, 'utf8'))), e = per.get(id) || { n: 0, ok: 0, tight: 0, none: 0, ghost: 0, miss: new Map(), files: [] }; per.set(id, e); e.files.push(f.split('/').pop());
  for (const fr of pm.frames) for (const s of fr.fighters) {
    if (s.air || s.down || s.ko || s.out || s.script >= 100 || s.hp <= 0) continue; e.n++;
    const P = floorProbe(b, s.x, s.y, s.z), h = P ? P.h : null; if (h == null) { e.none++; } else if (Math.abs(s.y - h) < 1.5) { e.ok++; if (Math.abs(s.y - h) < 0.6) e.tight++; if (P.ghost) e.ghost++; }
    if (h == null || Math.abs(s.y - h) >= 1.5) { const k = `${Math.round(s.x / 4) * 4},${Math.round(s.y)},${Math.round(s.z / 4) * 4}`; e.miss.set(k, (e.miss.get(k) || 0) + 1); }
  }
}
for (const [id, e] of [...per].sort((a, c) => a[0] - c[0])) {
  const pct = 100 * e.ok / e.n; if (pct < min) bad++;
  const top = [...e.miss].sort((a, c) => c[1] - a[1]).slice(0, 3).map(([k, n]) => `${k} x${n}`).join('; ');
  console.log(`${pct >= min ? 'PASS' : 'FAIL'} stage ${id} (${STAGE_MAP[id]}): ${e.n} standing samples, covered ${pct.toFixed(1)} %, tight ${(100 * e.tight / e.n).toFixed(1)} %, no slab ${(100 * e.none / e.n).toFixed(1)} %, on a collision-only (ghost) plate ${(100 * e.ghost / e.n).toFixed(1)} %  [${e.files.join(',')}]${pct < min && top ? '  worst cells (x,y,z): ' + top : ''}`);
}
const have = new Set(per.keys()); const no = Object.keys(STAGE_MAP).map(Number).filter((i) => !have.has(i));
if (no.length) console.log('no replay for stages (not judged):', no.join(', '));
process.exit(bad ? 1 : 0);
