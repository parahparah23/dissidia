// Dissidia Move Studio: flip the viewport between the rig's own model and a model-only mod's (an NT model build:
// <mods>/<folder>/install/obj/<the same .gmo>, no moveset). Same bones and motions, so the move and the frame stay.
// N cycles; the viewport's Model menu picks one.
'use strict';
S.modelMods = [];                                   // [{name, label}] model-only mod folders (scanMods)

async function isModelOnlyMod(dir) {                // installed files only (an NT model build): not a character to open
  return !(await FS.exists(dir + '/moveset')) && !(await FS.exists(dir + '/models')) && (await FS.exists(dir + '/install/obj'));
}

async function ntvSetup() {                         // after a rig shows: which model mods have a file for it
  const sel = $('ntvPick'), tag = $('ntvTag');
  S.ntv = null; tag.hidden = true; if (typeof gripSetup === 'function') gripSetup();
  if (!S.rig || !S.gmo || !S.modelMods.length) return;
  const rig = S.rig, file = rig.gmo.split('/').pop(), opts = [];
  for (const m of S.modelMods) {
    const p = m.name + '/install/obj/' + file;
    if (await FS.exists(p)) opts.push({ label: m.label, path: p });
  }
  if (S.rig !== rig || !opts.length) return;        // (another rig was picked meanwhile)
  S.ntv = { rig, opts, own: S.gmo, shown: -1, cache: new Map() };
  sel.innerHTML = '<option value="-1">Game model</option>' + opts.map((o, i) => `<option value="${i}">${esc(o.label)}</option>`).join('');
  sel.value = '-1'; tag.hidden = false; gripSetup();
}

async function ntvShow(i) {
  const v = S.ntv; if (!v || v.rig !== S.rig) return;
  if (v.shown < 0) v.own = S.gmo;                   // (a skin picked meanwhile is the game model now)
  let g = v.own;
  if (i >= 0) {
    g = v.cache.get(i);
    if (!g) {
      try { g = parseGMO(await FS.read(v.opts[i].path)); } catch (e) { toast('Could not read ' + v.opts[i].label + ': ' + e.message, 'bad'); $('ntvPick').value = String(v.shown); return; }
      v.cache.set(i, g);
    }
  }
  S.gmo = g; v.shown = i; $('ntvPick').value = String(i);
  buildCharacter(S.gmo, view); view.bonesHelper.visible = $('showBones').checked;
  if (typeof FXP !== 'undefined') { FXP.gmo = null; FXP.map.clear(); }
  pose();
  gripSetup();                                      // grip.js: the grip editor, for an NT build's hands
}
const ntvNext = () => S.ntv && ntvShow(S.ntv.shown + 1 < S.ntv.opts.length ? S.ntv.shown + 1 : -1);

$('ntvPick').onchange = (e) => ntvShow(Number(e.target.value));
document.addEventListener('keydown', (e) => {
  if ((e.key === 'n' || e.key === 'N') && !e.ctrlKey && !e.metaKey && !e.altKey && !isTyping() && S.ntv) { e.preventDefault(); ntvNext(); }
});
