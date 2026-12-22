// Real stage geometry from a map GMO (map/<name>.gmo on the viewer's own disc): static meshes baked into world space,
// one geometry per (layer, material). Typed arrays plus a three.js assembly; decoded from the viewer's own ISO, nothing
// stored.
import * as THREE from 'three';
import { vertexLayout, decodeGIM, localTRS } from './gmo.js';

import { STAGE_MAP } from '../stages.js';
export { STAGE_MAP };

const yieldUI = () => new Promise((r) => setTimeout(r, 0));

/** world matrices of every bone (full TRS chain, scale kept) */
function boneWorlds(c) {
  const W = new Array(c.bones.length);
  c.bones.forEach((b, i) => { const l = localTRS(b); W[i] = b.parent >= 0 && W[b.parent] ? W[b.parent].clone().multiply(l) : l; });
  return W;
}
function rootOf(c, i) { while (c.bones[i].parent >= 0) i = c.bones[i].parent; return i; }
/** which group a drawn bone belongs to: SKY (far background), UV (scrolling surface), main, or null (collision / camera helper groups are not drawn) */
const GLOW_RE = /eff|light|glow|beam|flare|shine/i;   // light-effect meshes: dark textures the PSP added onto the scene
function layerOf(c, i) {
  const root = c.bones[rootOf(c, i)].name.toUpperCase();
  if (/^\d*SKY/.test(root)) return 'sky';
  if (/^(CA|CO|ID)_/.test(root)) return null;
  let j = i, uv = false; while (j >= 0) { if (/UV\d/i.test(c.bones[j].name)) uv = true; j = c.bones[j].parent; }
  return uv ? 'uv' : 'main';
}
/** material flags from the GMO material chunk: 0x8081 {5} = alpha ("A0"), 0x8081 {3} = two sided */
function matFlags(c, m) {
  let alpha = false;
  for (const p of m.props || []) if (p.type === 0x8081 && p.len >= 4 && c.dv.getUint32(p.off, true) === 5) alpha = true;
  return { alpha };
}

/** Decode the GMO into render groups. Returns { groups:[{layer, mat, pos, uv, col, idx, alpha}], bounds, tris } */
export async function buildStageData(c, { onProgress, parts = null, tagOwner = false } = {}) {   // tagOwner (generator tools): groups are also split by the root bone's name (g.owner)
  const W = boneWorlds(c), dv = c.dv, out = new Map(), min = [1e9, 1e9, 1e9], max = [-1e9, -1e9, -1e9]; let tris = 0;
  const owners = new Map(); c.bones.forEach((b, i) => { if (b.drawPart >= 0) owners.set(b.drawPart, i); });
  const v = new THREE.Vector3(), M = new THREE.Matrix4(), tmp = new THREE.Vector3();
  let done = 0, last = performance.now();
  for (let pi = 0; pi < c.parts.length; pi++) {
    const part = c.parts[pi], oi = owners.get(pi); if (oi == null) continue;
    const layer = layerOf(c, oi); if (!layer) continue;
    const owner = c.bones[oi], World = W[oi], glow = GLOW_RE.test(owner.name) || GLOW_RE.test(c.bones[rootOf(c, oi)].name);
    const base = {};
    for (const mesh of part.meshes) {
      const subset = owner.blend.length && !mesh.subset.length ? owner.blend.map((_, i) => i) : mesh.subset;
      for (const dc of mesh.draws) {
        const arr = part.arrays[dc.array], L = vertexLayout(arr.word), mt = c.materials[mesh.material], tex = mt && mt.tex.length ? mt.tex[0] : -1, alphaFlag = mt ? matFlags(c, mt).alpha : false, key = layer + '|' + tex + '|' + alphaFlag + (glow ? '|glow' : '') + (tagOwner ? '|' + c.bones[rootOf(c, oi)].name + '|' + owner.name : '');
        let g = out.get(key); if (!g) out.set(key, g = { layer, tex, alphaFlag, glow, pos: [], uv: [], col: [], idx: [], ...(tagOwner ? { al: [], owner: c.bones[rootOf(c, oi)].name, bone: owner.name } : {}) });
        const bk = dc.array + '|' + key;
        if (!(bk in base)) {
          base[bk] = g.pos.length / 3;
          for (let k = 0; k < arr.count; k++) {
            const o = arr.data + k * L.stride;
            const rd = (name, n, kind, signed) => { const r = []; const s = [0, 1, 2, 4][kind]; for (let i = 0; i < n; i++) { const q = o + L.off[name] + i * s; r.push(kind === 3 ? dv.getFloat32(q, true) : kind === 2 ? (signed ? dv.getInt16(q, true) / 32768 : dv.getUint16(q, true) / 32768) : (signed ? dv.getInt8(q) / 128 : dv.getUint8(q) / 128)); } return r; };
            let p = L.pos ? rd('p', 3, L.pos, true) : [0, 0, 0];
            p = p.map((x, i) => x * c.posScl[i] + c.posOff[i]);
            const uv = L.tc ? rd('t', 2, L.tc, false).map((x, i) => x * c.uvScl[i] + c.uvOff[i]) : [0, 0];
            let col = [1, 1, 1], al = 1;
            if (L.col === 6) { const cv = dv.getUint16(o + L.off.c, true); col = [(cv & 15) / 15, ((cv >> 4) & 15) / 15, ((cv >> 8) & 15) / 15]; al = (cv >> 12) / 15; }
            else if (L.col === 7) col = [dv.getUint8(o + L.off.c) / 255, dv.getUint8(o + L.off.c + 1) / 255, dv.getUint8(o + L.off.c + 2) / 255], al = dv.getUint8(o + L.off.c + 3) / 255;
            else if (L.col === 4 || L.col === 5) { const cv = dv.getUint16(o + L.off.c, true); col = [(cv & 31) / 31, ((cv >> 5) & (L.col === 4 ? 63 : 31)) / (L.col === 4 ? 63 : 31), ((cv >> (L.col === 4 ? 11 : 10)) & 31) / 31]; }
            v.set(p[0], p[1], p[2]);
            if (owner.offsets.length && L.nw && subset.length) {   // skinned stage part: blend of the bone matrices
              const w = rd('w', L.nw, L.wt, false); let tot = 0; tmp.set(0, 0, 0);
              w.forEach((wt, j) => { if (wt > 0 && j < subset.length && owner.offsets[subset[j]]) { M.copy(W[owner.blend[subset[j]]]).multiply(new THREE.Matrix4().set(...owner.offsets[subset[j]]).transpose()); tmp.add(v.clone().applyMatrix4(M).multiplyScalar(wt)); tot += wt; } });
              if (tot > 0) v.copy(tmp.multiplyScalar(1 / tot)); else v.applyMatrix4(World);
            } else v.applyMatrix4(World);
            g.pos.push(v.x, v.y, v.z); g.uv.push(uv[0], uv[1]); g.col.push(col[0], col[1], col[2]); if (g.al) g.al.push(al);
          }
        }
        const b0 = base[bk], I = g.idx;
        for (let k = 0; k < dc.np; k++) {
          const seq = dc.idx.slice(k * dc.vpp, (k + 1) * dc.vpp);
          if (dc.prim === 3) for (let i = 0; i + 2 < seq.length; i += 3) I.push(b0 + seq[i], b0 + seq[i + 1], b0 + seq[i + 2]);
          else if (dc.prim === 4) for (let i = 0; i + 2 < seq.length; i++) { const a = seq[i], b = seq[i + 1], cc = seq[i + 2]; if (a === b || b === cc || a === cc) continue; if (i % 2) I.push(b0 + b, b0 + a, b0 + cc); else I.push(b0 + a, b0 + b, b0 + cc); }
          else if (dc.prim === 5) for (let i = 1; i + 1 < seq.length; i++) I.push(b0 + seq[0], b0 + seq[i], b0 + seq[i + 1]);
        }
      }
    }
    done++; if (onProgress && performance.now() - last > 60) { last = performance.now(); onProgress(done / c.parts.length * 0.8); await yieldUI(); }
  }
  const groups = [];
  for (const g of out.values()) {
    if (!g.idx.length) continue;
    for (let i = 0; i < g.pos.length; i += 3) for (let k = 0; k < 3; k++) { min[k] = Math.min(min[k], g.pos[i + k]); max[k] = Math.max(max[k], g.pos[i + k]); }
    tris += g.idx.length / 3;
    groups.push({ ...(tagOwner ? { owner: g.owner, bone: g.bone, al: g.al } : {}), layer: g.layer, tex: g.tex, alphaFlag: g.alphaFlag, glow: g.glow, pos: new Float32Array(g.pos), uv: new Float32Array(g.uv), col: new Float32Array(g.col), idx: g.pos.length / 3 > 65535 ? new Uint32Array(g.idx) : new Uint16Array(g.idx) });
  }
  const anchors = []; c.bones.forEach((b, i) => { const r = c.bones[rootOf(c, i)].name; if (/^INS_/.test(r)) anchors.push({ root: r, bone: b.name, m: Array.from(W[i].elements) }); });   // where the stage's separate objects (crystals ...) stand
  return { groups, bounds: { min, max }, tris, anchors };
}

/** textures of the GMO (decoded lazily, RGBA); the alpha class says whether a texture needs blending (partial alpha) or only a cut-out */
export function decodeTextures(c) {
  return c.textures.map((t) => {
    let im = null; try { im = decodeGIM(t.gim); } catch (e) { im = null; }
    if (!im) return null;
    let zero = 0, mid = 0; const a = im.rgba; for (let k = 3; k < a.length; k += 4) { if (a[k] === 0) zero++; else if (a[k] !== 255) mid++; }
    const tx = new THREE.DataTexture(im.rgba, im.w, im.h, THREE.RGBAFormat);
    tx.wrapS = tx.wrapT = THREE.RepeatWrapping; tx.magFilter = THREE.LinearFilter; tx.minFilter = THREE.LinearMipmapLinearFilter; tx.generateMipmaps = true; tx.colorSpace = THREE.SRGBColorSpace; tx.flipY = false; tx.needsUpdate = true;
    return { tx, cut: zero > 0, blend: mid > im.w * im.h * 0.02 };
  });
}
