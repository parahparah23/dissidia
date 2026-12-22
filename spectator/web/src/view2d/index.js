// 2D top-down viewer: Canvas 2D, always available (no WebGL needed). Same interface as the 3D viewer.
import { fighterColor, charName, charInitial } from '../protocol.js';
import { playerBits } from '../art.js';
import { iconFor, wireIsoIcons } from '../charicon.js';
import { stagePalette } from '../stagepal.js';
import { h } from '../ui/dom.js';
import { EK, entStyle, entSize } from '../fx/entstyle.js';
import { gameDt } from '../gdt.js';
import { FacingTracker } from '../facing.js';
import { MoveFxPlayer, charElement } from '../fx/movefx.js';
import { drawMovePrims } from './movefx2d.js';
import { fxLevel as curFxLevel, settings, onSettings } from '../settings.js';
import { knobs } from '../quality.js';
import { loadBlockout } from '../blockout_data.js';
import { isoState } from '../iso/state.js';
import { stageModelAvailable } from '../iso/stageavail.js';

/** the name tag over a fighter: the player (with their icon), or the character for a CPU */
const tagKids = (f) => (f.human && f.player ? playerBits(f) : [charName(f.charId)]);

export const ARENA_M = 26;
export class Viewer2D {
  constructor(stage, match, { camera = 'follow', fxLevel = 'full' } = {}) {
    this.facing = new FacingTracker();
    wireIsoIcons(); this.kind = '2d'; this.stage = stage; this.match = match; this.pal = stagePalette(match.stage);
    this.canvas = h('canvas', { class: 'view', 'aria-label': 'Top-down view of the battle', role: 'img', tabindex: '0' });
    stage.prepend(this.canvas); this.ctx = this.canvas.getContext('2d');
    this.tags = h('div', { class: 'tags', 'aria-hidden': 'true' }); stage.append(this.tags);
    this.tagEls = match.fighters.map((f) => { const e = h('div', { class: 'wtag', style: { '--tc': fighterColor(match, f) } }, ...tagKids(f)); this.tags.append(e); return e; });
    this.R = ARENA_M; this.cam = { x: 0, z: 0, r: ARENA_M * 1.1, free: { x: 0, z: 0, r: ARENA_M * 1.1 } }; this.mode = camera; this.focus = 0; this.sparks = [];
    this.pos = match.fighters.map(() => ({ x: 0, y: 0 })); this.t = 0; this.trail = match.fighters.map(() => []); this.mfx = new MoveFxPlayer(match); this._ls = null; this._cine = null; this.session = null;
    this.bo = null; this.map = null; this._mapTok = 0; stage.dataset.map2d = 'arena';
    loadBlockout(match.stage).then((b) => { if (this.disposed) return; this.bo = b; if (b) { this.R = Math.max(14, b.radius * 1.1); stage.dataset.map2d = this.map ? 'real' : 'blockout'; } this.loadMap(); });
    this._isoKey = isoState.ready ? isoState.name : ''; this.unIso = isoState.on(() => { const k = isoState.ready ? isoState.name : ''; if (k !== this._isoKey) { this._isoKey = k; this.map = null; this.loadMap(); } });
    this._detail = settings().stageDetail; this.unSet = onSettings((st) => { if (st.stageDetail !== this._detail) { this._detail = st.stageDetail; this.loadMap(); } });   // a change swaps the map at once
    this._ro = new ResizeObserver(() => this.resize()); this._ro.observe(stage); this.resize();
    this.bindInput();
  }
  /** with the viewer's own ISO: the real stage rendered once from above as the map background (src/iso/stagemap.js, in memory only); else the blockout drawing */
  async loadMap() {
    // Stage detail "Simple": the drawn blockout, never the disc's map
    const tok = ++this._mapTok; if (settings().stageDetail === 'simple' || !isoState.ready || !stageModelAvailable(this.match.stage)) { this.map = null; if (this.bo) this.stage.dataset.map2d = 'blockout'; return; }
    this.stage.dataset.map2d = 'loading';
    try { const m = await (await import('../iso/stagemap.js')).stageMap(this.match.stage, { bo: this.bo }); if (tok !== this._mapTok || this.disposed) return; this.map = m; this.stage.dataset.map2d = 'real'; }
    catch (err) { console.warn('2D stage map unavailable:', err); if (tok === this._mapTok) { this.map = null; this.stage.dataset.map2d = this.bo ? 'blockout' : 'arena'; } }
  }
  applyQuality() { this.resize(); }
  setCamera(mode, slot = 0) { this.mode = mode; this.focus = slot; if (mode === 'free') Object.assign(this.cam.free, { x: this.cam.x, z: this.cam.z, r: this.cam.r }); }
  resize() { const r = this.stage.getBoundingClientRect(), d = Math.min(devicePixelRatio || 1, knobs().dpr); this.w = r.width; this.h = r.height; this.canvas.width = Math.round(r.width * d); this.canvas.height = Math.round(r.height * d); this.ctx.setTransform(d, 0, 0, d, 0, 0); }
  /** Pointer gestures on the map: one pointer pans, two pointers pinch-zoom (and pan with their midpoint), the wheel
   * zooms about the cursor. Any gesture switches the camera to "free" (onFree tells the page). */
  bindInput() {
    const ptrs = new Map(); let last = null;
    const free = () => { if (this.mode !== 'free') { this.mode = 'free'; Object.assign(this.cam.free, { x: this.cam.x, z: this.cam.z, r: this.cam.r }); if (this.onFree) this.onFree(); } };
    const mid = () => { const a = [...ptrs.values()]; const x = a.reduce((q, v) => q + v.x, 0) / a.length, y = a.reduce((q, v) => q + v.y, 0) / a.length; const d = a.length > 1 ? Math.hypot(a[0].x - a[1].x, a[0].y - a[1].y) : 0; return { x, y, d }; };
    const world = (px, py) => { const k = this.scale(); const r = this.canvas.getBoundingClientRect(); return { x: this.cam.x + (px - r.left - this.w / 2) / k, z: this.cam.z + (py - r.top - this.h / 2) / k }; };
    const zoomAbout = (px, py, f) => { const before = world(px, py); this.cam.free.r = Math.min(80, Math.max(4, this.cam.free.r * f)); this.cam.r = this.cam.free.r; const after = world(px, py); this.cam.free.x += before.x - after.x; this.cam.free.z += before.z - after.z; this.cam.x = this.cam.free.x; this.cam.z = this.cam.free.z; };
    this.canvas.style.touchAction = 'none';
    this.canvas.addEventListener('pointerdown', (e) => { ptrs.set(e.pointerId, { x: e.clientX, y: e.clientY }); try { this.canvas.setPointerCapture(e.pointerId); } catch { /* synthetic pointer */ } last = mid(); free(); });
    this.canvas.addEventListener('pointermove', (e) => {
      if (!ptrs.has(e.pointerId)) return; ptrs.set(e.pointerId, { x: e.clientX, y: e.clientY }); const m = mid(); if (!last) { last = m; return; }
      const k = this.scale();
      if (ptrs.size > 1 && last.d > 0 && m.d > 0) zoomAbout(m.x, m.y, last.d / m.d);
      this.cam.free.x -= (m.x - last.x) / k; this.cam.free.z -= (m.y - last.y) / k; this.cam.x = this.cam.free.x; this.cam.z = this.cam.free.z; last = m;
    });
    const up = (e) => { ptrs.delete(e.pointerId); last = ptrs.size ? mid() : null; };
    this.canvas.addEventListener('pointerup', up); this.canvas.addEventListener('pointercancel', up);
    this.canvas.addEventListener('wheel', (e) => { e.preventDefault(); free(); zoomAbout(e.clientX, e.clientY, e.deltaY > 0 ? 1.12 : 0.9); }, { passive: false });
    this.canvas.addEventListener('keydown', (e) => { if (this.mode !== 'free') return; const s = this.cam.free.r * 0.08; if (e.key === 'ArrowLeft') this.cam.free.x -= s; else if (e.key === 'ArrowRight') this.cam.free.x += s; else if (e.key === 'ArrowUp') this.cam.free.z -= s; else if (e.key === 'ArrowDown') this.cam.free.z += s; else if (e.key === '+' || e.key === '=') this.cam.free.r = Math.max(4, this.cam.free.r * .9); else if (e.key === '-') this.cam.free.r = Math.min(80, this.cam.free.r * 1.12); });
  }
  followIdx(s) {   // the followed fighter, or the one that replaced it after a tag-out / KO
    const F = s.fighters, ok = (i) => F[i] && !F[i].out && !F[i].ko; if (ok(this.focus)) return this.focus;
    const team = this.match.fighters[this.focus] ? this.match.fighters[this.focus].team : -1, m = F.map((_, i) => i).filter((i) => ok(i) && this.match.fighters[i].team === team);
    if (m.length) return m[0]; const a = F.map((_, i) => i).filter(ok); return a.length ? a[0] : this.focus;
  }
  scale() { return Math.min(this.w, this.h) / 2 / this.cam.r * 0.96; }
  toScreen(x, z) { const k = this.scale(); return { x: this.w / 2 + (x - this.cam.x) * k, y: this.h / 2 + (z - this.cam.z) * k }; }
  tagAnchor(slot) { const p = this.pos[slot]; return p ? { x: p.x, y: p.y - 44 } : null; }
  /** 2D top-down: the 'camera' is the view centre; distance in world units from the centre of the stage box (audio: distance volume) */
  distanceTo(slot) { const p = this.pos[slot]; if (!p) return null; const sc = this.scale ? this.scale() : 1; return Math.hypot(p.x - this.w / 2, p.y - this.h / 2) / Math.max(1e-3, sc); }
  project(slot) { const p = this.pos[slot]; return p ? { x: p.x, y: p.y - 14 } : null; }
  hitSpark(slot, hp) { const p = this.pos[slot]; if (p) this.sparks.push({ x: p.x, y: p.y, t: 0, hp }); }
  shatter() {}
  koShot(sh) { const L = this._ls; this._ko = sh ? { ...sh, victims: sh.slots.map((i) => { const f = L && L.fighters[i]; return f && !f.out ? { x: f.x, y: f.y, z: f.z } : null; }).filter(Boolean), t0: performance.now() } : null; if (!sh) this._koK = 0; }   // multi-kill camera hint (fx/multiko_fx.js): the map frames both victims and the attacker
  event(e) {
    if (e.k === 'hpMove') this.mfx.hpMove(e, this._ls);
    else if (e.k === 'hit' && this._cine && e.src === this._cine.a && e.dst === this._cine.b && this.match.fighters[e.src]) this.mfx.impact(e.dst, e.src, charElement(this.match.fighters[e.src].charId), e.kind === 'hp', e.t);
  }
  recentHp(i, t) { const log = this.session && this.session.eventLog; if (!log) return null; for (let k = log.length - 1; k >= 0 && k > log.length - 400; k--) { const e = log[k]; if (e.k === 'hpMove' && e.src === i && t - e.t >= 0 && t - e.t < 5) return e.name; } return null; }
  render(s, dt, session) {
    if (!s) return; this.t += dt; if (session) this.session = session; this._ls = s; this._cine = s.cine || null;
    const c = this.ctx, W = this.w, H = this.h, pal = this.pal, active = s.fighters.map((f, i) => (f.out ? -1 : i)).filter((i) => i >= 0);
    // camera
    let maxR = 0; active.forEach((i) => { maxR = Math.max(maxR, Math.hypot(s.fighters[i].x, s.fighters[i].z)); }); if (maxR > this.R * 0.92) this.R = maxR * 1.1;
    let tx = this.bo ? this.bo.centre[0] : 0, tz = this.bo ? this.bo.centre[1] : 0, tr = this.R * 1.08;
    if (this.mode === 'follow' && active.length) {
      let minx = 1e9, maxx = -1e9, minz = 1e9, maxz = -1e9; active.forEach((i) => { const f = s.fighters[i]; minx = Math.min(minx, f.x); maxx = Math.max(maxx, f.x); minz = Math.min(minz, f.z); maxz = Math.max(maxz, f.z); });
      tx = (minx + maxx) / 2; tz = (minz + maxz) / 2; tr = Math.max(6.5, Math.hypot(maxx - minx, maxz - minz) * 0.75 + 3.8);
    } else if (this.mode === 'fighter' && s.fighters[this.followIdx(s)]) { const f = s.fighters[this.followIdx(s)]; tx = f.x; tz = f.z; tr = 8; }
    else if (this.mode === 'free') { tx = this.cam.free.x; tz = this.cam.free.z; tr = this.cam.free.r; }
    if (s.cine && this.mode !== 'free') { const A = s.fighters[s.cine.a], B = s.fighters[s.cine.b]; if (A && B) { const w = s.cine.k; tx += ((A.x + B.x) / 2 - tx) * w; tz += ((A.z + B.z) / 2 - tz) * w; tr += (Math.max(5, Math.hypot(A.x - B.x, A.z - B.z) * .9 + 3.5) - tr) * w; } }   // EX Burst: close on the pair
    { const ko = this._ko, now = performance.now(), on = ko && this.mode !== 'free' && !ko.calm && now - ko.t0 < ko.ms;
      this._koK = (this._koK || 0) + ((on ? 1 : 0) - (this._koK || 0)) * Math.min(1, dt * 5); if (this._koK < .002) { this._koK = 0; if (ko && now - ko.t0 >= ko.ms) this._ko = null; }
      if (ko && this._koK > .01) {   // multi-kill: the map closes on the victims' markers and the attacker
        const pts = ko.victims.slice(), A = s.fighters[ko.att]; if (A && !A.out && !A.ko) pts.push({ x: A.x, z: A.z });
        if (pts.length) { let minx = 1e9, maxx = -1e9, minz = 1e9, maxz = -1e9; pts.forEach((q) => { minx = Math.min(minx, q.x); maxx = Math.max(maxx, q.x); minz = Math.min(minz, q.z); maxz = Math.max(maxz, q.z); });
          const w = this._koK; tx += ((minx + maxx) / 2 - tx) * w; tz += ((minz + maxz) / 2 - tz) * w; const tr2 = Math.max(6.5, Math.hypot(maxx - minx, maxz - minz) * .75 + 4.2); tr += (tr2 - tr) * w; tz -= tr2 * .3 * w; }   // (a little off-centre: the markers sit below the banner)
      } }
    
    const k = Math.min(1, dt * 4); this.cam.x += (tx - this.cam.x) * k; this.cam.z += (tz - this.cam.z) * k; this.cam.r += (tr - this.cam.r) * k;
    // backdrop
    const g = c.createRadialGradient(W / 2, H / 2, 0, W / 2, H / 2, Math.max(W, H) * 0.7); g.addColorStop(0, pal.bg1); g.addColorStop(1, pal.bg0); c.fillStyle = g; c.fillRect(0, 0, W, H);
    if (this.map) this.drawMap(c, W, H);
    else if (this.bo) this.drawBlockout(c, pal);
    else {
    // arena (no stage data: the generic round arena)
    const o = this.toScreen(0, 0), R = this.R * this.scale();
    c.save(); c.beginPath(); c.arc(o.x, o.y, R, 0, 7); c.fillStyle = pal.floor; c.fill(); c.clip();
    c.strokeStyle = pal.lineDim; c.lineWidth = 1;
    for (let r = 1; r <= 5; r++) { c.beginPath(); c.arc(o.x, o.y, R * r / 5, 0, 7); c.stroke(); }
    c.beginPath(); for (let a = 0; a < 12; a++) { const an = a * Math.PI / 6 + this.t * 0.01; c.moveTo(o.x, o.y); c.lineTo(o.x + Math.cos(an) * R, o.y + Math.sin(an) * R); } c.stroke();
    c.restore();
    c.save(); c.shadowColor = pal.glow; c.shadowBlur = 18; c.strokeStyle = pal.line; c.lineWidth = 2.5; c.beginPath(); c.arc(o.x, o.y, R, 0, 7); c.stroke(); c.restore();
    // central crystal
    c.save(); c.translate(o.x, o.y); c.rotate(this.t * 0.05); c.strokeStyle = pal.accent; c.globalAlpha = .5; c.lineWidth = 1.5; const cr = R * 0.12; c.beginPath(); for (let i = 0; i < 4; i++) { const a = i * Math.PI / 2; c.lineTo(Math.cos(a) * cr, Math.sin(a) * cr); c.lineTo(Math.cos(a + Math.PI / 4) * cr * .35, Math.sin(a + Math.PI / 4) * cr * .35); } c.closePath(); c.stroke(); c.restore();
    }
    // fighters
    const gd = gameDt(this, s, dt), snapEnv = gd < 0, gdt = Math.max(0, gd);   // ground settling runs on game time: paused = frozen, seek = snap
    const order = [...s.fighters.keys()].sort((a, b) => s.fighters[a].z - s.fighters[b].z), sc = this.scale();
    for (const i of order) {
      const f = s.fighters[i], m = this.match.fighters[i], tag = this.tagEls[i];
      if (f.out) { tag.classList.add('out'); continue; } tag.classList.remove('out');
      // the game's y is absolute (floors sit at y = 12 or -20): height above the fighter's own lowest recent point (drops at once, rises slowly)
      const env = this.env || (this.env = []); let e = env[i]; if (snapEnv || e === undefined || f.y < e || f.y - e > 25) e = f.y; else e = Math.min(f.y, e + 1.5 * gdt); env[i] = e;
      const p = this.toScreen(f.x, f.z), rad = Math.max(10, 0.7 * sc), air = Math.min(rad * 4, Math.max(0, f.y - e) * sc * 0.35), lift = 0, col = fighterColor(this.match, m);   // ONE anchor: the icon, its lines, tag and effects all sit at the ground x/z; height shows only in the shadow (smaller, fainter) and an air ring
      this.pos[i].x = p.x; this.pos[i].y = p.y - lift;
      const tr2 = this.trail[i]; tr2.push([p.x, p.y]); if (tr2.length > 14) tr2.shift();
      c.strokeStyle = col; c.lineWidth = rad * .5; c.lineCap = 'round'; c.globalAlpha = .18; c.beginPath(); tr2.forEach(([x, y], j) => (j ? c.lineTo(x, y) : c.moveTo(x, y))); c.stroke(); c.globalAlpha = 1;
      // lock-on line
      const tg = s.fighters[f.target]; if (tg && !tg.out && !tg.ko && f.target !== i && this.match.fighters[f.target].team !== m.team && !f.ko) { const q = this.toScreen(tg.x, tg.z); c.strokeStyle = col; c.globalAlpha = .22; c.setLineDash([4, 6]); c.beginPath(); c.moveTo(p.x, p.y); c.lineTo(q.x, q.y); c.stroke(); c.setLineDash([]); c.globalAlpha = 1; }
      c.fillStyle = `rgba(0,0,0,${(.45 * (1 - air / (rad * 5))).toFixed(2)})`; c.beginPath(); c.ellipse(p.x, p.y + rad * .25, Math.max(1, rad * (1 - air / (rad * 6))), Math.max(1, rad * .45 * (1 - air / (rad * 6))), 0, 0, 7); c.fill();
      if (air > 2) { c.save(); c.strokeStyle = col; c.globalAlpha = Math.min(.7, .2 + air / (rad * 5)); c.setLineDash([3, 4]); c.lineWidth = 1.5; c.beginPath(); c.arc(p.x, p.y, rad * (1.7 + air / (rad * 3)), 0, 7); c.stroke(); c.restore(); }
      if (f.exMode) { const gl = c.createRadialGradient(p.x, p.y - lift, rad * .4, p.x, p.y - lift, rad * (2.2 + Math.sin(this.t * 6) * .25)); gl.addColorStop(0, 'rgba(255,214,106,.65)'); gl.addColorStop(1, 'rgba(255,214,106,0)'); c.fillStyle = gl; c.beginPath(); c.arc(p.x, p.y - lift, rad * 2.5, 0, 7); c.fill(); }
      if (this.popT && this.popT[i] > 0) { this.popT[i] = Math.max(0, this.popT[i] - gdt / .9); const k = 1 - this.popT[i]; c.save(); c.strokeStyle = '#6be2a4'; c.globalAlpha = .9 * this.popT[i]; c.lineWidth = Math.max(2, rad * .25 * (1 - k)); c.beginPath(); c.arc(p.x, p.y - lift, rad * (1.2 + 2.6 * k), 0, 7); c.stroke(); c.restore(); }   // tag-in ring
      c.save(); c.translate(p.x, p.y - lift); c.globalAlpha = f.ko ? .4 : 1;
      c.fillStyle = '#0a1040'; c.strokeStyle = col; c.lineWidth = Math.max(2, rad * .16); c.beginPath(); c.arc(0, 0, rad, 0, 7); c.fill(); c.stroke();
      // facing wedge (yaw 0 = +z = down on screen)
      c.rotate(-this.facing.yaw(i, f, s.fighters, this.match, gdt, snapEnv) + Math.PI); c.fillStyle = col; c.beginPath(); c.moveTo(0, -rad * 1.55); c.lineTo(rad * .55, -rad * .85); c.lineTo(-rad * .55, -rad * .85); c.closePath(); c.fill(); c.rotate(f.yaw - Math.PI);
      // HP ring + BRV ring
      const hpk = Math.max(0, f.hp / m.hpMax), bk = Math.min(1, Math.max(0, f.brv / m.brvMax));
      c.lineWidth = Math.max(2, rad * .14); c.lineCap = 'butt';
      c.strokeStyle = 'rgba(255,255,255,.15)'; c.beginPath(); c.arc(0, 0, rad * 1.22, 0, 7); c.stroke();
      c.strokeStyle = '#f3c14b'; c.beginPath(); c.arc(0, 0, rad * 1.22, -Math.PI / 2, -Math.PI / 2 + hpk * Math.PI * 2); c.stroke();
      c.strokeStyle = '#6fb4ff'; c.lineWidth = Math.max(1.5, rad * .08); c.beginPath(); c.arc(0, 0, rad * 1.4, -Math.PI / 2, -Math.PI / 2 + bk * Math.PI * 2); c.stroke();
      const ic = iconFor(m.charId, m.costume);   // the disc's face icon (follows a tag-in), else the initials
      if (ic) { const r = rad * .92, k = Math.min(2 * r / ic.width, 2 * r / ic.height); c.save(); c.beginPath(); c.arc(0, 0, rad * .98, 0, 7); c.clip(); c.drawImage(ic, -ic.width * k / 2, -ic.height * k / 2, ic.width * k, ic.height * k); c.restore(); }
      else { c.fillStyle = '#fff'; c.font = `900 ${Math.round(rad * .8)}px Cinzel, serif`; c.textAlign = 'center'; c.textBaseline = 'middle'; c.fillText(charInitial(m.charId), 0, 1); }
      c.restore();
      tag.style.transform = `translate(${p.x}px, ${p.y - lift - rad * 1.8}px) translate(-50%, -100%)`;
    }
    if (this.mode === 'fighter') { const fi0 = this.followIdx(s), me = s.fighters[fi0], tg = me && !me.out ? s.fighters[me.target] : null;   // lock-on ring on the followed fighter's target
      if (tg && !tg.out && !tg.ko && me.target !== fi0) { const q = this.toScreen(tg.x, tg.z), r = Math.max(14, 1.25 * this.scale()); c.save(); c.translate(q.x, q.y); c.rotate(this.t * .8); c.strokeStyle = '#ff6a5a'; c.shadowColor = '#ff3a2a'; c.shadowBlur = 8; c.lineWidth = 2.5; c.beginPath(); c.arc(0, 0, r, 0, 7); c.stroke(); c.lineWidth = 1.2; c.beginPath(); c.arc(0, 0, r * 1.22, 0, 7); c.stroke(); c.lineWidth = 3; for (let k = 0; k < 4; k++) { c.rotate(Math.PI / 2); c.beginPath(); c.moveTo(r * .7, -r * .2); c.lineTo(r * .7, r * .2); c.moveTo(r * 1.3, -r * .18); c.lineTo(r * 1.3, r * .18); c.stroke(); } c.restore(); } }
    // objects: projectiles as glowing dots with a short trail, summons as rings, assists as translucent discs, cores as diamonds
    { const base = this.env && this.env.length ? Math.min(...this.env.filter((v) => v != null)) : 0, trails = this.etrail || (this.etrail = new Map()), live = new Set();
      for (const e of (s.ents || []).filter((x) => !(x.kind === 6 && x.type === 65535) && x.kind !== 7 && !(x.kind === 4 && x.x === 0 && x.y === 0 && x.z === 0) && Math.abs(x.x) < 400 && Math.abs(x.z) < 400).slice(0, 32)) {
        const st = entStyle(e, e.owner >= 0 && this.match.fighters[e.owner] ? this.match.fighters[e.owner].charId : 0); if (!st || (e.type === 65535 && e.kind <= EK.BEAM && !trails.has(e.id))) continue;
        live.add(e.id); const q = this.toScreen(e.x, e.z), lift = Math.min(40, Math.max(0, e.y - base) * this.scale() * .35), r = Math.max(4, Math.min(1.2, entSize(e, st)) * this.scale() * .9);
        let tr = trails.get(e.id); if (!tr) trails.set(e.id, tr = []); tr.push([q.x, q.y - lift]); if (tr.length > 12) tr.shift();
        c.save(); c.globalCompositeOperation = 'lighter';
        if (e.kind === EK.BULLET || e.kind === EK.BEAM) {
          c.strokeStyle = st.col; c.lineCap = 'round'; for (let k = 1; k < tr.length; k++) { c.globalAlpha = k / tr.length * .6; c.lineWidth = r * 1.3 * k / tr.length; c.beginPath(); c.moveTo(tr[k - 1][0], tr[k - 1][1]); c.lineTo(tr[k][0], tr[k][1]); c.stroke(); }
          const gr = c.createRadialGradient(q.x, q.y - lift, 0, q.x, q.y - lift, r * 2.2); gr.addColorStop(0, st.core); gr.addColorStop(.35, st.col); gr.addColorStop(1, 'rgba(0,0,0,0)'); c.globalAlpha = .95; c.fillStyle = gr; c.beginPath(); c.arc(q.x, q.y - lift, r * 2.2, 0, 7); c.fill();
        } else if (e.kind === EK.SUMMON) { c.globalAlpha = .8; c.strokeStyle = st.col; c.lineWidth = 3; c.beginPath(); c.arc(q.x, q.y, this.scale() * 1.3, 0, 7); c.stroke(); c.globalAlpha = .3; c.fillStyle = st.col; c.fill(); }
        else if (e.kind === EK.ASSIST) { c.globalAlpha = .4; c.fillStyle = st.col; c.beginPath(); c.arc(q.x, q.y, Math.max(8, .6 * this.scale()), 0, 7); c.fill(); c.globalAlpha = .9; c.strokeStyle = st.col; c.setLineDash([4, 4]); c.lineWidth = 1.5; c.stroke(); }
        else { c.globalAlpha = .9; c.fillStyle = st.col; c.translate(q.x, q.y); c.rotate(this.t * 2); c.fillRect(-4, -4, 8, 8); }
        c.restore();
      }
      for (const id of [...trails.keys()]) if (!live.has(id)) trails.delete(id); }
    drawMovePrims(c, this.mfx.frame(s, (i) => (s.fighters[i] && !s.fighters[i].out ? { x: s.fighters[i].x, y: 0, z: s.fighters[i].z } : null), curFxLevel(), (i, t) => this.recentHp(i, t)), (x, z) => this.toScreen(x, z), this.scale());
    for (let i = this.sparks.length - 1; i >= 0; i--) { const sp = this.sparks[i]; sp.t += dt; if (sp.t > .4) { this.sparks.splice(i, 1); continue; } const a = 1 - sp.t / .4; c.strokeStyle = sp.hp ? `rgba(255,200,120,${a})` : `rgba(160,210,255,${a})`; c.lineWidth = 3; c.beginPath(); c.arc(sp.x, sp.y, 12 + sp.t * 120, 0, 7); c.stroke(); }
  }
  drawMap(c, W, H) {   // the real stage seen from above, dimmed a little so the fighters stay the brightest thing
    const m = this.map, a = this.toScreen(m.bounds[0], m.bounds[1]), z = this.toScreen(m.bounds[2], m.bounds[3]);
    c.save(); c.imageSmoothingQuality = 'high'; c.globalAlpha = .92; c.drawImage(m.canvas, a.x, a.y, z.x - a.x, z.y - a.y); c.globalAlpha = 1;
    c.fillStyle = 'rgba(4,8,30,.16)'; c.fillRect(0, 0, W, H); c.strokeStyle = 'rgba(255,230,160,.35)'; c.lineWidth = 1.5; c.strokeRect(a.x, a.y, z.x - a.x, z.y - a.y); c.restore();
  }
  /** The blockout background (levels, ghost plates, rails) is drawn into an off-screen canvas 40 % larger than the view on every side and then only blitted: panning inside that margin and
   *  small zoom changes (scaled blit) cost one drawImage per frame instead of re-stroking thousands of boxes; a larger change redraws it centred on the current camera. */
  drawBlockout(c, pal) {
    const k = this.scale(), W = this.w, H = this.h, mx = W * .4, my = H * .4, CW = W + 2 * mx, CH = H + 2 * my, d = Math.min(devicePixelRatio || 1, knobs().dpr), C = this._bc;
    const ok = C && C.bo === this.bo && C.hue === pal.hue && C.W === W && C.H === H && C.d === d && Math.abs(k / C.k - 1) < .06;
    let s = ok ? k / C.k : 1, dx = ok ? W / 2 + (C.cx - this.cam.x) * k - CW / 2 * s : 0, dy = ok ? H / 2 + (C.cz - this.cam.z) * k - CH / 2 * s : 0;
    if (!ok || dx > 0 || dy > 0 || dx + CW * s < W || dy + CH * s < H) {   // (re)draw centred on the camera
      let cv = C && C.cv; if (!cv || cv.width !== Math.round(CW * d) || cv.height !== Math.round(CH * d)) { cv = document.createElement('canvas'); cv.width = Math.round(CW * d); cv.height = Math.round(CH * d); }
      const g = cv.getContext('2d'); g.setTransform(d, 0, 0, d, 0, 0); g.clearRect(0, 0, CW, CH); g.translate(mx, my); this.paintBlockout(g, pal, -mx, -my, W + mx, H + my);
      this._bc = { cv, bo: this.bo, hue: pal.hue, W, H, d, k, cx: this.cam.x, cz: this.cam.z }; s = 1; dx = W / 2 - CW / 2; dy = H / 2 - CH / 2;
    }
    c.drawImage(this._bc.cv, dx, dy, CW * s, CH * s);
  }
  paintBlockout(c, pal, vx0, vy0, vx1, vy1) {   // levels low to high: each a set of rounded boxes, darker and cooler when low, lighter when high (only what is inside the view rectangle)
    const b = this.bo, ys = b.walk.map((l) => l.y), lo = Math.min(...ys), hi = Math.max(...ys), sc = this.scale(), many = b.walk.reduce((n, l) => n + l.boxes.length + (l.ghost ? l.ghost.length : 0), 0) > 400;
    const vis = (p, q) => !(q.x < vx0 || p.x > vx1 || q.y < vy0 || p.y > vy1);
    c.save(); c.lineJoin = 'round';
    for (const l of b.walk) {
      const k = hi > lo ? (l.y - lo) / (hi - lo) : 1, hue = pal.hue, fill = `hsla(${hue}, ${30 + k * 10}%, ${14 + k * 20}%, ${.55 + k * .4})`, edge = `hsla(${hue}, 75%, ${46 + k * 22}%, ${.35 + k * .5})`;
      if (many) {   // hundreds of boxes (the finer floors of the newer blockouts): one batched path per level, off-screen boxes skipped, no rounding
        const lg = l.ghost || []; c.beginPath(); for (const bx of l.boxes) { const p = this.toScreen(bx[0], bx[1]), q = this.toScreen(bx[2], bx[3]); if (!vis(p, q)) continue; c.rect(p.x, p.y, q.x - p.x, q.y - p.y); }
        c.fillStyle = fill; c.fill(); c.strokeStyle = edge; c.lineWidth = Math.max(1, sc * .08); c.stroke();
        if (lg.length) { c.beginPath(); for (const bx of lg) { const p = this.toScreen(bx[0], bx[1]), q = this.toScreen(bx[2], bx[3]); if (!vis(p, q)) continue; c.rect(p.x, p.y, q.x - p.x, q.y - p.y); } c.fillStyle = `hsla(${hue}, 25%, 20%, .22)`; c.fill(); }
        continue;
      }
      for (const bx of l.ghost || []) { const p = this.toScreen(bx[0], bx[1]), q = this.toScreen(bx[2], bx[3]); c.fillStyle = `hsla(${hue}, 25%, 20%, .22)`; c.fillRect(p.x, p.y, q.x - p.x, q.y - p.y); }   // collision-only floor: dim
      for (const bx of l.boxes) { const p = this.toScreen(bx[0], bx[1]), q = this.toScreen(bx[2], bx[3]), rr = Math.min(6, (q.x - p.x) / 4, (q.y - p.y) / 4); c.beginPath(); c.roundRect(p.x, p.y, q.x - p.x, q.y - p.y, Math.max(0, rr)); c.fillStyle = fill; c.fill(); c.strokeStyle = edge; c.lineWidth = Math.max(1, sc * .08); c.stroke(); }
    }
    if (b.rails && b.rails.length) { c.strokeStyle = 'hsla(46, 95%, 60%, .85)'; c.lineWidth = Math.max(2, sc * .22); c.lineCap = 'round'; for (const r of b.rails) { c.beginPath(); r.pts.forEach((q, i) => { const p = this.toScreen(q[0], q[2]); if (i) c.lineTo(p.x, p.y); else c.moveTo(p.x, p.y); }); c.stroke(); } }   // grind rails (top view)
    c.restore();
  }
  /** fighters added to the match since the viewer was built */
  grow() {
    for (let i = this.tagEls.length; i < this.match.fighters.length; i++) {
      const f = this.match.fighters[i], e = h('div', { class: 'wtag', style: { '--tc': fighterColor(this.match, f) } }, ...tagKids(f));
      this.tags.append(e); this.tagEls.push(e); this.pos.push({ x: 0, y: 0 }); this.trail.push([]);
    }
  }
  /** Session.onChar: the character in slot `i` changed (name tag text, a short ring unless the viewer jumped); the disc / label read match.fighters[i].charId every frame */
  charChanged(i, ch, jump) { const f = this.match.fighters[i], e = this.tagEls[i]; if (!f || !e) return; e.replaceChildren(...tagKids(f)); if (!jump) (this.popT || (this.popT = []))[i] = 1; }
  dispose() { this.disposed = true; this.unIso && this.unIso(); this.unSet && this.unSet(); this._ro.disconnect(); this.canvas.remove(); this.tags.remove(); }
}
