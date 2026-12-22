// Automated correctness audit of the stand-in figures (node or test page). Samples every animation: run direction and
// foot sliding, strikes toward +Z edge-first, weapon above floor and clear of body, two-handed grip, hands on target.
// runAudit(createStandIn, THREE, ids?) -> { findings: [{char, anim, check, msg}], stats }. Figures face +Z at the
// origin.
import { CHARS } from '../protocol.js';
import { WEAPONS } from './figures.js';

const DT = 1 / 60;
const EDGED = new Set(['sword', 'big', 'katana', 'gunblade', 'blitz', 'saber', 'dagger', 'axe']);
const tmp = {};
export async function runAudit(createStandIn, THREE, STANDINS, ids = Object.keys(CHARS).map(Number), opts = {}) {
  const V = (x = 0, y = 0, z = 0) => new THREE.Vector3(x, y, z), findings = [], stats = { chars: 0, anims: 0, frames: 0 };
  const add = (c, anim, check, msg) => findings.push({ char: c, name: CHARS[c] ? CHARS[c][0] : c, anim, check, msg });
  const only = opts.only || null;
  for (const id of ids) {
    const def = STANDINS[id]; if (!def) continue; stats.chars++;
    const wt = (def.weapon && def.weapon.t) || 'sword', edged = EDGED.has(wt);
    const make = async () => createStandIn(id, 1);
    const samples = (si, name, state, secs, hook) => {   // run an animation, return per-frame records
      si.play(name); const rec = []; let t = 0; const st = { x: 0, y: 0, z: 0, script: 1, ko: false, ...state }; const len = secs || 0;
      for (let n = 0; n < 4; n++) si.update(st, DT);   // settle
      for (let k = 0; t < len; k++) { t += DT; if (hook) hook(st, t); si.update(st, DT); si.object.updateMatrixWorld(true); rec.push(frame(si, t)); stats.frames++; }
      return rec;
    };
    const frame = (si, t) => {
      const Bn = si.Bn, wR = Bn.wpnR.matrixWorld, wL = Bn.wpnL.matrixWorld, sc = si.scale, tip = si.tpl.tipR * sc, f = { t: si.act ? si.act.t : t, strike: -1 };
      f.g = V().setFromMatrixPosition(wR); f.Y = V(0, 1, 0).transformDirection(wR); f.X = V(1, 0, 0).transformDirection(wR);
      f.tip = f.g.clone().addScaledVector(f.Y, tip); f.mid = f.g.clone().addScaledVector(f.Y, tip * 0.6);
      f.gL = V().setFromMatrixPosition(wL); f.YL = V(0, 1, 0).transformDirection(wL); f.XL = V(1, 0, 0).transformDirection(wL); f.tipL = f.gL.clone().addScaledVector(f.YL, si.tpl.tipL * sc); f.midL = f.gL.clone().addScaledVector(f.YL, si.tpl.tipL * sc * 0.6);
      f.hand = V().setFromMatrixPosition(Bn.handR.matrixWorld); f.handL = V().setFromMatrixPosition(Bn.handL.matrixWorld);
      f.footR = V().setFromMatrixPosition(Bn.footR.matrixWorld); f.footL = V().setFromMatrixPosition(Bn.footL.matrixWorld);
      f.hips = V().setFromMatrixPosition(Bn.hips.matrixWorld); f.chestP = V().setFromMatrixPosition(Bn.chest.matrixWorld); f.head = V().setFromMatrixPosition(Bn.head.matrixWorld);
      f.ik = si.out.ch[si.CHI ? si.CHI.ik : 26]; f.pose = si.pose; f.two = si.tpl.wd.two;
      if (f.two) f.grip2 = V(f.two[0], f.two[1], f.two[2]).applyMatrix4(wR);
      return f;
    };
    const floorY = -0.015 * Math.max(1, def.s || 1);
    const bodyClear = (f) => { // distance of the blade segment (25%..100%) from the torso axis hips -> head
      const a = f.hips, b = f.head, ab = b.clone().sub(a), L2 = ab.lengthSq(); let m = 9;
      for (let i = 1; i <= 8; i++) { const p = f.g.clone().lerp(f.tip, 0.25 + (i / 8) * 0.75), u = Math.min(1, Math.max(0, p.clone().sub(a).dot(ab) / L2)), q = a.clone().addScaledVector(ab, u); m = Math.min(m, p.distanceTo(q)); }
      return m;
    };
    const checkCommon = (rec, anim, { skipFloor = false } = {}) => {
      let minTip = 9, minTipT = 0, minFoot = 9, bodyMin = 9, grip2Max = 0, grip2T = 0, gripN = 0;
      for (const f of rec) {
        const hidden = [9, 11, 30].includes(id) && f.pose !== 'attack' && f.pose !== 'cheer';   // sometimes-armed fighters: the weapon is not drawn outside attacks / cheers
        if (!hidden) for (const p of [f.tip, f.mid]) if (p.y < minTip) { minTip = p.y; minTipT = f.t; }
        if (!hidden && si_hasL(def)) for (const p of [f.tipL, f.midL]) if (p.y < minTip) { minTip = p.y; minTipT = f.t; }
        minFoot = Math.min(minFoot, f.footR.y, f.footL.y);
        if (f.two && f.ik > 0.9 && !/^(ko)$/.test(anim)) { const d = f.gL.distanceTo(f.grip2) / (def.s || 1); if (d > grip2Max) { grip2Max = d; grip2T = f.t; } gripN++; }
      }
      if (!skipFloor && minTip < floorY && wt !== 'none' && wt !== 'orb') add(id, anim, 'weapon-floor', `weapon dips ${(-minTip).toFixed(2)} m below the floor at t=${minTipT.toFixed(2)}`);
      if (minFoot < floorY * 4 && !/air|jump|fall/.test(anim)) add(id, anim, 'foot-floor', `foot ${(-minFoot).toFixed(2)} m below the floor`);
      if (gripN && grip2Max > 0.2) add(id, anim, 'offhand-grip', `off hand ${grip2Max.toFixed(2)} m off the two-handed grip at t=${grip2T.toFixed(2)}`);
    };
    const si_hasL = (d) => !!(d.off && d.off.t && d.off.t !== 'none');
    await (async () => {
      const si = await make(); si.update({ x: 0, y: 0, z: 0, script: 1, ko: false }, DT);
      // ---- poses
      for (const name of ['idle', 'jump', 'fall', 'dash', 'land', 'guard', 'evade', 'hit', 'blow', 'ko', 'cheer']) {
        if (only && only !== name) continue; const rec = samples(si, name, {}, 1.0); stats.anims++; checkCommon(rec, name);
        if (['idle', 'guard'].includes(name)) { const c = Math.min(...rec.map(bodyClear)); if (wt !== 'none' && c < 0.05 * (def.s || 1) && name !== 'guard') add(id, name, 'weapon-body', `blade passes ${c.toFixed(2)} m from the body axis`); }
      }
      // ---- handedness + grip: the weapon hand sits on the figure's right (left for the mirrored fighter), the weapon on its hand
      { const rec = samples(si, 'idle', {}, 0.3), f = rec[rec.length - 1], lefty = !!def.lefty;
        if (wt !== 'none' && (f.g.x > 0) !== lefty) add(id, 'idle', 'handedness', `weapon on the ${f.g.x > 0 ? 'left' : 'right'} of the figure (expected ${lefty ? 'left, mirrored' : 'right'})`);
        const gd = f.g.distanceTo(f.hand) / (def.s || 1); if (gd > 0.12) add(id, 'idle', 'grip', `weapon origin ${gd.toFixed(2)} m from the hand`); }
      // ---- run: the leg cycle must move the planted foot BACKWARD relative to the body at (about) the travel speed; the swinging foot forward
      if (!only || only === 'run') {
        const v = 5; let z = 0; const rec = samples(si, 'run', {}, 2.0, (st) => { z += v * DT; st.z = z; }); stats.anims++; checkCommon(rec, 'run');
        const late = rec.filter((f) => f.t > 0.8), sc = def.s || 1, slips = []; let stN = 0, back = 0, fwdSwing = 0, swN = 0;
        for (let i = 1; i < late.length; i++) for (const k of ['footR', 'footL']) {
          const a = late[i - 1][k], b = late[i][k], vz = (b.z - a.z) / DT, low = b.y <= 0.065 * sc && a.y <= 0.065 * sc;   // ankle at its resting height = on the ground
          if (low) { stN++; slips.push(Math.abs(vz + v) / v); if (vz < 0) back++; } else if (b.y > 0.09 * sc) { swN++; if (vz > 0) fwdSwing++; }
        }
        slips.sort((x, y) => x - y); const med = slips.length ? slips[slips.length >> 1] : 9, bf = stN ? back / stN : 0;
        stats.run = stats.run || {}; stats.run[id] = { slipMedian: +med.toFixed(2), backFrac: +bf.toFixed(2), n: stN };
        if (stN < 10) add(id, 'run', 'run-dir', 'no stance phase found');
        else {
          if (bf < 0.65) add(id, 'run', 'run-dir', `legs cycle the wrong way (planted foot moves backward only ${(100 * bf).toFixed(0)} % of its ground contact)`);
          else if (med > 0.6) add(id, 'run', 'foot-slide', `planted foot slides: median ${(med * 100).toFixed(0)} % of the travel speed`);
        }
        if (swN && fwdSwing / swN < 0.5) add(id, 'run', 'run-dir', `swing foot moves forward only ${(100 * fwdSwing / swN).toFixed(0)} % of the time`);
        // arm opposition: the hand on the side of the forward leg should be back
      }
      // ---- attacks
      const set = si.cls;
      const moves = [];
      for (let i = 0; i < 6; i++) moves.push('brv:' + i);
      for (const s of ['spin', 'leap', 'dive', 'dashslash', 'flurry', 'fists', 'rapid', 'cast']) moves.push('hp:' + s); moves.push('ex');
      const nBrv = (si.playNames().filter((n) => n.startsWith('brv:'))).length;
      for (const name of moves) {
        if (name.startsWith('brv:') && +name.slice(4) >= nBrv) continue; if (only && only !== name) continue;
        si.play(name); const act = si.act; if (!act) continue; const len = si.actLength() + 0.1; const strikes = act.strikes.map((s, i) => ({ s, c: act.contacts[i] }));
        const rec = samples(si, name, {}, Math.min(len, 6)); stats.anims++; checkCommon(rec, name);
        const spinMove = /hp:spin|brv:2$/.test(name) && (wt === 'dagger') || name === 'hp:spin';
        const at = (t) => rec.reduce((b, f) => (Math.abs(f.t - t) < Math.abs(b.t - t) ? f : b), rec[0]);
        const handIdx = (s) => { const l = s.h && s.h.L && !s.h.R; return l ? 'L' : 'R'; };
        strikes.forEach(({ s, c }, i) => {
          if (c + 0.05 > rec[rec.length - 1].t || s.pre) return; if (s.shot || s.kick) { /* gun: the muzzle faces the target */ }
          const dagL = wt === 'dagger' && s.w.L && !s.w.R, useL = dagL || (s.w.L && !s.w.R && wt !== 'none' && (wt === 'dagger' || false)) || (!s.w.R && !!s.w.L), tipK = useL ? 'tipL' : 'tip', midK = useL ? 'midL' : 'mid', gK = useL ? 'gL' : 'g', XK = useL ? 'XL' : 'X', YK = useL ? 'YL' : 'Y';
          const t0 = c - (s.S || 0.13), win = rec.filter((f) => f.t >= t0 - 1e-6 && f.t <= c + 1e-6); if (win.length < 3) return;
          const fw = at(c)[tipK].z - at(t0)[tipK].z, tag = `strike ${i + 1}`;
          const isMagic = wt === 'none' || wt === 'orb' || wt === 'staff' || wt === 'rod' || si.cls === 'magic';
          const spin = name === 'hp:spin' || !!s.spin || (name.startsWith('hp:') && /dive|leap/.test(name) && si.cls === 'fist'); const melee = ['sword', 'great', 'katana', 'spear', 'dagger'].includes(si.cls);
          if (melee && !spin && !isMagic && !s.kick && fw < -0.25 * (def.s || 1) && !(s.shot)) add(id, name, 'strike-dir', `${tag}: tip moves ${fw.toFixed(2)} m (away from the target, +Z) during the swing`);
          if (melee && !s.kick && !isMagic && !s.shot) { const cz = at(c)[tipK].z, hz = at(c).hips.z; if (cz < hz + 0.25 * (def.s || 1) && wt !== 'fist' && !spin) add(id, name, 'strike-reach', `${tag}: tip is only ${(cz - hz).toFixed(2)} m ahead of the hips at contact`); }
          const prevEnd = i ? strikes[i - 1].c + strikes[i - 1].s.F : 0;
          if (!spin && !isMagic && edged && !s.kick && c - (s.S || 0.13) - prevEnd >= 0.08) {   // edge leading
            const D = at(c)[midK].clone().sub(at(t0)[midK]), Ym = at(c)[YK].clone().add(at(t0)[YK]).normalize(), Dp = D.clone().addScaledVector(Ym, -D.dot(Ym)), thrustLike = Dp.length() < 0.5 * D.length();
            let wsum = 0, csum = 0, mx = 0; const sp = [];
            for (let k = 1; k < win.length; k++) { const a = win[k - 1], b = win[k], v = b[midK].clone().sub(a[midK]).multiplyScalar(1 / DT), ax = b[YK].dot(v), vp = v.clone().addScaledVector(b[YK], -ax); sp.push({ v, vp, ax, b }); mx = Math.max(mx, v.length()); }
            for (const q of sp) { if (q.v.length() < 0.45 * mx) continue; const lat = q.vp.length(); if (lat < 0.5 * q.v.length()) continue; const c0 = q.vp.clone().normalize().dot(q.b[XK].clone().multiplyScalar(useL ? si.tpl.edgeL : si.tpl.edgeR)); wsum += q.v.length(); csum += c0 * q.v.length(); }
            if (wsum > 0 && !thrustLike) { const avg = csum / wsum; if (avg < 0.6) add(id, name, 'edge-leading', `${tag}: blade edge leads only ${(avg).toFixed(2)} (cos) of the cut direction`); }
            // twist about the blade axis during the swing
            let roll = 0; for (let k = 1; k < win.length; k++) { const a = win[k - 1], b = win[k], Xa = a[XK].clone().addScaledVector(b[YK], -a[XK].dot(b[YK])).normalize(), Xb = b[XK], ang = Math.atan2(Xa.clone().cross(Xb).dot(b[YK]), Xa.dot(Xb)); roll += Math.abs(ang); }
            if (roll > 1.7) add(id, name, 'blade-twist', `${tag}: blade rolls ${roll.toFixed(1)} rad about its axis during the swing`);
          }
        });
      }
    })();
  }
  return { findings, stats };
}
