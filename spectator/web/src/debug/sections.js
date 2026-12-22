// Debug hub sections (#/debug/<id>). One module per section, each lazy-loaded: export default { mount(el, ctx) -> dispose }.
// To add a tool: write src/debug/sec_<id>.js and add one line here. The hub itself is lazy too (main.js imports src/debug/index.js on the route only).
export const SECTIONS = [
  { id: 'standins', title: 'Stand-ins', blurb: 'every character x costume, every animation, scrubbing, trails, the real model side by side', load: () => import('./sec_standins.js') },
  { id: 'audio', title: 'Audio board', blurb: 'every bundled sample / synth sound / music track, and the disc sound banks', load: () => import('./sec_audio.js') },
  { id: 'disc', title: 'Disc + cache', blurb: 'ISO state, the extracted OPFS archive, the extract manifest', load: () => import('./sec_disc.js') },
  { id: 'protocol', title: 'Protocol inspector', blurb: 'load a replay: header, entities, event timeline, script runs', load: () => import('./sec_protocol.js') },
  { id: 'fx', title: 'FX triggers', blurb: 'a local synthetic match with buttons for move fx, EX Burst, Break, chase, hits', load: () => import('./sec_fx.js') },
  { id: 'bursts', title: 'EX Bursts + moves', blurb: 'every character\'s EX Burst in the real viewer, one by one or all in a row; any move or projectile of the disc', load: () => import('./sec_bursts.js') },
  { id: 'demos', title: 'Demos + test data', blurb: 'demo modes, perf overlay, local test flags and settings', load: () => import('./sec_demos.js') },
];
