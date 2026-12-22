// Audio events of the spectator stream (protocol 0x18 SE / 0x19 VOICE / 0x1A BGM) <-> viewer event objects, hooked from
// protocol.js. Wire: { k: 'se'|'voice'|'bgm', a: emitter fid | 255, b: bgm 1 playing / 0 stopped, v: cue; for bgm v =
// bgm_entry id | (seconds played << 10) }
//   viewer: { k: 'snd', kind: 'se' | 'voice' | 'bgm', src: fid | -1, cue, on, at }   (at: seconds into the track at the event's time; the game repeats the bgm state every 5 s)
export function audioFromWire(k, e, base, a, b, v) {
  if (k === 'se' || k === 'voice') return v ? { ...base, k: 'snd', kind: k, src: a, cue: v } : null;
  if (k === 'bgm') return { ...base, k: 'snd', kind: 'bgm', src: -1, cue: v & 1023, at: v >>> 10, on: e.b === 1 };
  return null;
}
export function audioToWire(e, o) {
  if (e.k !== 'snd') return null;
  return o(e.kind, e.src, e.kind === 'bgm' ? (e.on ? 1 : 0) : -1, e.kind === 'bgm' ? (e.cue | ((e.at || 0) << 10)) : e.cue);
}
