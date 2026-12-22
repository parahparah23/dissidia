// The voice of a banter line: `voice/<lang>/battle/<abbr>_battle_NN.at3` read from the viewer's own disc (iso/isofs.js)
// and decoded in the browser with carta3 (vendor/carta3). Nothing is stored or uploaded. Without a disc: null
// (subtitles and names only).
import { ISO, isoGet } from '../iso/isofs.js';
import { storeHasBanter } from '../iso/extract.js';
import { isoState } from '../iso/state.js';

const cache = new Map();   // line stem -> Promise<{ rate, channels: Float32Array[], seconds } | null>
let decoder = null, testSource = null;        // tests replace the decoder (setLineDecoder): ATRAC3 cannot be synthesised without an encoder
export const setLineDecoder = (f) => { decoder = f; cache.clear(); };
export const setLineSource = (f) => { testSource = f; cache.clear(); };   // tests: (stem) => bytes, instead of the disc
if (typeof window !== 'undefined') window.__banterVoice = { setLineDecoder, setLineSource };
export const clearLineCache = () => cache.clear();
export const discHasLines = () => !!testSource || !!(ISO.index && (ISO.file || ISO.store));
const LANGS = ['en', 'jp'];

/** The disc's lines are MONO ATRAC3 (fmt: 1 channel, block 192 = one channel unit per frame; a 66 kbps stereo file
 * has the same block size but 2 channels and the joint flag), which carta3 (stereo only) rejects ("profile or data
 * alignment is invalid"). A mono unit is one of the two units of a 132 kbps independent-channel frame, so each frame is
 * written twice into a 132 kbps stereo WAVE (L = R). Returns the bytes to decode (the input if already stereo). */
export function monoToStereoWave(u8, createWaveHeader, resolveProfile) {
  const dv = new DataView(u8.buffer, u8.byteOffset, u8.byteLength); let o = 12, ch = 0, ba = 0, fact = 0, data = null;
  while (o + 8 <= u8.length) {
    const id = String.fromCharCode(u8[o], u8[o + 1], u8[o + 2], u8[o + 3]), sz = dv.getUint32(o + 4, true);
    if (id === 'fmt ') { ch = dv.getUint16(o + 10, true); ba = dv.getUint16(o + 20, true); } else if (id === 'fact') fact = dv.getUint32(o + 8, true); else if (id === 'data') data = u8.subarray(o + 8, o + 8 + sz);
    o += 8 + sz + (sz & 1);
  }
  if (ch !== 1 || ba !== 192 || !data) return u8;
  const n = Math.floor(data.length / 192), out = new Uint8Array(80 + n * 384);
  out.set(createWaveHeader(resolveProfile({ bitrateKbps: 132 }), n * 384, 1024, fact));
  for (let i = 0; i < n; i++) { const f = data.subarray(i * 192, (i + 1) * 192); out.set(f, 80 + i * 384); out.set(f, 80 + i * 384 + 192); }
  return out;
}
async function decode(bytes) {
  if (decoder) return decoder(bytes);
  const { decodeWavePcm, resolveProfile } = await import('../audio/vendor/carta3/codec/index.js'), { createWaveHeader } = await import('../audio/vendor/carta3/codec/boundary/container.js');
  const src = new Uint8Array(bytes), wav = monoToStereoWave(src, createWaveHeader, resolveProfile), channels = decodeWavePcm(wav);
  return { rate: 44100, channels: channels.length > 1 && wav !== src ? [channels[0]] : channels };
}
/** decoded line or null (no disc, the file is not on it, undecodable) */
export function loadLine(stem) {
  if (!/^[a-z0-9]{1,6}_battle_\d{1,4}$/.test(stem) || !discHasLines()) return Promise.resolve(null);
  let p = cache.get(stem); if (p) return p;
  p = (async () => {
    // only the saved archive is loaded (Firefox / no file handle) and it predates the banter voices: say so in the header (pick the ISO again tops it up)
    if (!testSource && !ISO.file && ISO.store && !storeHasBanter() && !isoState.banterMissing) { isoState.banterMissing = true; isoState.emit(); }
    for (const lang of LANGS) {
      let bytes = null; try { bytes = testSource ? await testSource(stem) : await isoGet(`voice/${lang}/battle/${stem}.at3`); } catch (e) { bytes = null; }
      if (!bytes || bytes.length < 64) continue;
      try { const d = await decode(bytes); if (d && d.channels && d.channels[0] && d.channels[0].length) return { rate: d.rate || 44100, channels: d.channels, seconds: d.channels[0].length / (d.rate || 44100) }; } catch (e) { /* try the next language */ }
    }
    return null;
  })();
  cache.set(stem, p);
  if (cache.size > 40) cache.delete(cache.keys().next().value);
  return p;
}
