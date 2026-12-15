// GIM texture decoder (PSP), shared by the 3D models (gmo.js) and the menu pictures (menuart.js); no three.js here, so the front page and the homepage can use it.
export function decodeGIM(g) {
  if (!g) return null;
  const dv = new DataView(g.buffer, g.byteOffset, g.byteLength);
  const blocks = (s, e, want, acc) => {
    let o = s;
    while (o + 16 <= e) {
      const t = dv.getUint16(o, true), size = dv.getUint32(o + 4, true), dat = dv.getUint32(o + 12, true);
      if (!size) break;
      if (t === want) acc.push(o);
      if (t === 2 || t === 3) blocks(o + dat, o + size, want, acc);
      o += size;
    }
    return acc;
  };
  const readImg = (o) => {
    const h = o + dv.getUint32(o + 12, true);
    const fmt = dv.getUint16(h + 4, true), order = dv.getUint16(h + 6, true), w = dv.getUint16(h + 8, true), hh = dv.getUint16(h + 10, true);
    const bpp = dv.getUint16(h + 12, true), palign = dv.getUint16(h + 14, true), halign = dv.getUint16(h + 16, true);
    const off0 = dv.getUint32(h + 0x30, true);
    const pitch = Math.ceil(Math.ceil(w * bpp / 8) / palign) * palign, rows = Math.ceil(hh / halign) * halign;
    let raw = g.subarray(h + off0, h + off0 + pitch * rows);
    if (order === 1) {
      const out = new Uint8Array(pitch * rows), bw = pitch / 16;
      for (let by = 0; by < rows / 8; by++) for (let bx = 0; bx < bw; bx++) for (let y = 0; y < 8; y++)
        out.set(raw.subarray(((by * bw + bx) * 8 + y) * 16, ((by * bw + bx) * 8 + y) * 16 + 16), (by * 8 + y) * pitch + bx * 16);
      raw = out;
    }
    return { fmt, w, h: hh, pitch, raw };
  };
  const direct = (raw, fmt, n) => {
    const out = new Uint8Array(n * 4), d2 = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
    for (let i = 0; i < n; i++) {
      if (fmt === 3) { out.set(raw.subarray(i * 4, i * 4 + 4), i * 4); continue; }
      const v = d2.getUint16(i * 2, true);
      let r, gg, b, a;
      if (fmt === 2) { r = (v & 15) * 17; gg = ((v >> 4) & 15) * 17; b = ((v >> 8) & 15) * 17; a = ((v >> 12) & 15) * 17; }
      else if (fmt === 1) { r = (v & 31) * 255 / 31; gg = ((v >> 5) & 31) * 255 / 31; b = ((v >> 10) & 31) * 255 / 31; a = (v >> 15) ? 255 : 0; }
      else { r = (v & 31) * 255 / 31; gg = ((v >> 5) & 63) * 255 / 63; b = ((v >> 11) & 31) * 255 / 31; a = 255; }
      out[i * 4] = r; out[i * 4 + 1] = gg; out[i * 4 + 2] = b; out[i * 4 + 3] = a;
    }
    return out;
  };
  const im = readImg(blocks(16, g.length, 4, [])[0]);
  const rgba = new Uint8Array(im.w * im.h * 4);
  if (im.fmt === 4 || im.fmt === 5) {
    const pb = readImg(blocks(16, g.length, 5, [])[0]);
    const pal = direct(pb.raw, pb.fmt, pb.w);
    for (let y = 0; y < im.h; y++) for (let x = 0; x < im.w; x++) {
      let ix = im.fmt === 5 ? im.raw[y * im.pitch + x] : ((im.raw[y * im.pitch + (x >> 1)] >> ((x & 1) * 4)) & 15);
      rgba.set(pal.subarray(ix * 4, ix * 4 + 4), (y * im.w + x) * 4);
    }
  } else {
    const bpp = im.fmt === 3 ? 4 : 2;
    for (let y = 0; y < im.h; y++) rgba.set(direct(im.raw.subarray(y * im.pitch, y * im.pitch + im.w * bpp), im.fmt, im.w), y * im.w * 4);
  }
  return { w: im.w, h: im.h, rgba };
}
