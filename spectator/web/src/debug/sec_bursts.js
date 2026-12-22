// Debug: every character's EX Burst, one after the other or picked, in the normal viewer; also any move or projectile of the loaded disc. The bursts are recordings of the
// game (public/bursts), so they go through exactly what a real match does; "Every script", moves and projectiles are small replays made in this browser (burstreplay.js).
import { h } from '../ui/dom.js';
import { Session } from '../session.js';
import { MatchView } from '../ui/matchview.js';
import { CHARS, charName } from '../protocol.js';
import { isoState, onDisc } from '../iso/state.js';
import { loadFxBank, visualOf } from '../iso/fxbank.js';
import { createIsoRig, rigAvailable } from '../iso/rigs.js';
import { burstReplay, burstScripts, recordedBurst, moveReplay, shotReplay, VERSIONS } from './burstreplay.js';

const IDS = Object.keys(CHARS).map(Number);
export default {
  async mount(el, { params }) {
    const S = { char: IDS.includes(+params.get('char')) ? +params.get('char') : IDS[0], foe: +params.get('foe') || 31, kind: ['burst', 'move', 'shot'].includes(params.get('kind')) ? params.get('kind') : 'burst', id: +params.get('id') || 0, version: params.get('version') || '' };
    let view = null, session = null, marks = [], ids = [], ready = false, seq = 0, gone = false; const box = h('div', { id: 'eb-stage' });
    const opts = () => IDS.map((c) => h('option', { value: c }, `${c} ${charName(c)}`));
    const charSel = h('select', { id: 'eb-char', onchange: () => set({ char: +charSel.value, id: 0 }) }, opts()), foeSel = h('select', { id: 'eb-foe', onchange: () => set({ foe: +foeSel.value }) }, opts());
    const kindSel = h('select', { id: 'eb-kind', onchange: () => set({ kind: kindSel.value, id: 0 }) }, [['burst', 'EX Burst'], ['move', 'Move (script)'], ['shot', 'Projectile']].map(([v, l]) => h('option', { value: v }, l)));
    const verSel = h('select', { id: 'eb-version', onchange: () => set({ version: verSel.value }) }), verRow = h('label', null, 'Version ', verSel);
    const idSel = h('select', { id: 'eb-id', onchange: () => set({ id: +idSel.value }) }), idRow = h('label', null, 'Which ', idSel), all = h('input', { type: 'checkbox', id: 'eb-all' }), jumps = h('div', { class: 'dbg-row', id: 'eb-jumps' }), note = h('p', { class: 'dbg-note', id: 'eb-note' });
    const b = (l, f, id) => h('button', { class: 'btn small', type: 'button', id, onclick: f }, l), step = (d) => set({ char: IDS[(IDS.indexOf(S.char) + d + IDS.length) % IDS.length], id: 0 });
    const seek = (t) => { session.ended = false; session.seek(t); };
    async function build() {
      const foe = S.foe === S.char ? (S.char === 31 ? 13 : 31) : S.foe, bank = isoState.ready && rigAvailable(S.char, 1) ? await loadFxBank(S.char) : null, rig = bank ? await createIsoRig(S.char, 1) : null;
      const lenOf = (mi) => { const m = rig.c.motions[mi]; return m ? (m.end - m.start) * 2 : 0; }; ids = [];
      if (S.kind === 'burst') return (S.version !== 'all' && await recordedBurst(S.char, foe, S.version)) || burstReplay(S.char, foe, burstScripts(bank, lenOf, S.char));
      if (S.kind === 'move') { ids = bank ? [...bank.map].filter(([s, mi]) => s < 8000 || s > 8799 ? bank.timelines.has(mi) && lenOf(mi) > 0 : false).map(([s]) => s).sort((x, y) => x - y) : [10000, 10010, 10040]; if (!ids.includes(S.id)) S.id = ids.find((x) => x >= 10000) || ids[0]; return moveReplay(S.char, foe, S.id, bank ? lenOf(bank.map.get(S.id)) : 60); }
      ids = bank ? [...bank.magi.keys()].filter((k) => visualOf(bank, k) === 'visible').sort((x, y) => x - y) : [0]; if (!ids.includes(S.id)) S.id = ids[0]; return shotReplay(S.char, foe, S.id);
    }
    async function set(o = {}) {
      Object.assign(S, o); const vers = VERSIONS(S.char); if (!vers.some((v) => v[0] === S.version)) S.version = vers[0][0]; const n = ++seq; ready = false; const rep = await build(); if (gone || n !== seq) return;
      if (view) view.dispose(); box.replaceChildren(); marks = rep.marks; session = new Session(rep.match); session.load(rep.frames); view = new MatchView(box, { match: rep.match, session, mode: 'replay' });
      charSel.value = S.char; foeSel.value = S.foe; kindSel.value = S.kind; idRow.hidden = S.kind === 'burst'; verRow.hidden = !idRow.hidden; verSel.replaceChildren(...vers.map(([v, l]) => h('option', { value: v, selected: v === S.version ? true : null }, l))); idSel.replaceChildren(...ids.map((x) => h('option', { value: x, selected: x === S.id ? true : null }, String(x))));
      jumps.replaceChildren(...marks.map((m) => b(m.script ? String(m.script) : 'battlefield', () => seek(m.t + 1e-3))));
      note.textContent = isoState.ready ? (rigAvailable(S.char, 1) ? 'From your disc, as the game played it with a strong CPU. In a match the button presses pick which scripts come; "Every script" plays them all in id order.' : 'This character is not on the disc: the plain look.') : 'No disc loaded: this is what viewers without a disc see. Load your disc on the home page for the real bursts.';
      history.replaceState(null, '', '#/debug/bursts?' + new URLSearchParams({ char: S.char, foe: S.foe, kind: S.kind, ...(S.kind === 'burst' ? { version: S.version } : { id: S.id }) })); ready = true;
    }
    const tick = setInterval(() => { if (ready && all.checked && session.clock >= session.duration - .1) step(1); }, 150), un = onDisc(() => set());
    el.append(h('div', { class: 'dbg-fx' }, h('div', { class: 'dbg-side' }, h('label', null, 'Character ', charSel), h('div', { class: 'dbg-row' }, b('Previous', () => step(-1), 'eb-prev'), b('Next', () => step(1), 'eb-next')),
      h('label', null, all, ' Play all, one after the other'), h('label', null, 'Show ', kindSel), verRow, idRow, h('label', null, 'Against ', foeSel), h('b', null, 'Jump to script'), jumps, note), box));
    window.__dbgBursts = { fx: () => view.viewer.discfx, set, seek: (t) => { session.paused = true; seek(t); }, seekEnd: () => { session.paused = false; seek(session.duration - .5); },
      state: () => { const v = view && view.viewer, d = v && v.discfx; return { ...S, ready, name: charName(S.char), marks, ids: ids.length, disc: !!(ready && d && v.fighters[0].kind === 'iso' && d.bank(S.char)), own: !!(v && v._own), cam: !!(v && v._shot), fx: d && d.view.fxv ? d.view.fxv.drawn : 0, code: d ? d.list.filter((x) => x.of === 'code' || x.of === 'after').map((x) => x.recs[0].id) : [] }; } };
    await set();
    return () => { gone = true; clearInterval(tick); un(); if (view) view.dispose(); delete window.__dbgBursts; };
  },
};
