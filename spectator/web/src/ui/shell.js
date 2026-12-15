import { h, $, icon, logoSvg } from './dom.js';
import { settings, set } from '../settings.js';
import { readReplayFile } from '../protocol.js';
import { audioSettingsRows } from '../audio/settingsui.js';
import { audioUrl } from '../audio/samples.js';
import { artOn } from '../art.js';
import { bellButton, askNotify, notifyState, onSoundChange } from '../alerts.js';
import { isoState, pickIso, isoSupported, keepCopy, canKeepCopy, useSavedDisc, forgetDisc } from '../iso/state.js';

const links = [['#/', 'Live', /^#\/(live\/.*)?$/], ['#/history', 'History', /^#\/(history|match)/], ['#/players', 'Players', /^#\/player/], ['#/me', 'My matches', /^#\/me/]];
export function buildShell(root, { onReplayFile }) {
  const nav = h('nav', { class: 'nav', 'aria-label': 'Main' }, links.map(([href, label]) => h('a', { href }, label)));
  const fileIn = h('input', { type: 'file', accept: '.json,.gz,.json.gz,application/json', hidden: true, id: 'replay-file', 'aria-label': 'Open a replay file' });
  fileIn.addEventListener('change', async () => {
    const f = fileIn.files[0]; if (!f) return;
    try { onReplayFile(await readReplayFile(f), f.name); } catch (e) { alert(e.message); }
    fileIn.value = '';
  });
  const isoBtn = h('button', { class: 'btn small', type: 'button', id: 'iso-btn', 'data-t0': 'Show real models from your own Dissidia 012 ISO. The file stays in your browser.', title: 'Show real models from your own Dissidia 012 ISO. The file stays in your browser.' }, h('span', { html: icon.file }), h('span', { class: 'lbl' }, 'Game ISO'));
  const refreshIso = () => { isoBtn.classList.toggle('on', !!isoState.ready); isoBtn.querySelector('.lbl').textContent = isoState.progress >= 0 ? `Saving ${Math.round(isoState.progress * 100)}%` : isoState.ready ? ((isoState.musicMissing || isoState.banterMissing) ? (isoState.musicMissing ? (isoState.banterMissing ? 'Music and voices missing' : 'Music missing') : 'Battle voices missing') + ': pick the ISO again' : isoState.lastVisit ? 'Disc loaded from last visit' : 'ISO loaded') : isoState.busy ? 'Reading...' : 'Game ISO'; isoBtn.title = isoState.extractStatus || (isoState.extractBytes ? `Saved in this browser: ${(isoState.extractBytes / 1048576).toFixed(0)} MB` : isoBtn.dataset.t0 || ''); };
  const choose = async () => { try { await pickIso(); } catch (e) { if (e.name !== 'AbortError') alert(e.message); } };
  const offerKeep = (file) => {
    const status = h('p', { id: 'iso-keep-status', 'aria-live': 'polite' });
    const yes = h('button', { class: 'btn primary', type: 'button', id: 'iso-keep' }, 'Keep a copy'), no = h('button', { class: 'btn', type: 'button', id: 'iso-keep-no' }, 'No thanks');
    const close = () => back.remove();
    yes.addEventListener('click', async () => {
      yes.disabled = no.disabled = true; status.textContent = 'Copying...';
      const un = isoState.on(() => { if (isoState.progress >= 0) status.textContent = `Copying... ${Math.round(isoState.progress * 100)}%`; });
      try { await keepCopy(file); status.textContent = 'Saved. Next time the disc loads by itself.'; setTimeout(close, 1500); } catch (e) { status.textContent = e.message; yes.hidden = true; no.disabled = false; no.textContent = 'Close'; }
      un();
    });
    no.addEventListener('click', close);
    const back = h('div', { class: 'modal-back', id: 'iso-keep-dlg' }, h('div', { class: 'plate modal', role: 'dialog', 'aria-modal': 'true' }, h('div', { class: 'plate-in' },
      h('h2', null, 'Remember this disc?'),
      h('p', null, `Your browser cannot remember a file by itself. You can keep a copy of the whole disc image (${(file.size / 1048576).toFixed(0)} MB) in this site's private browser storage, so you do not have to pick it again.`),
      h('ul', null, h('li', null, 'The copy stays in your browser. Nothing is uploaded.'), h('li', null, 'It uses that much storage on this device. Settings > Forget saved disc removes it.')),
      status, h('div', { class: 'modal-btns' }, yes, no))));
    document.body.append(back); yes.focus();
  };
  const HELP_KEY = 'dissidia-spectator-isohelp';
  const helpSeen = () => { try { return localStorage.getItem(HELP_KEY) === '1'; } catch (e) { return false; } };
  const isoHelp = () => {
    const prev = document.activeElement;
    const close = () => { back.remove(); removeEventListener('keydown', esc); try { localStorage.setItem(HELP_KEY, '1'); } catch (e) { /* private mode */ } if (prev && prev.focus) prev.focus(); };
    const esc = (e) => { if (e.key === 'Escape') close(); };
    const go = h('button', { class: 'btn primary', type: 'button', id: 'iso-choose' }, 'Choose file');
    const no = h('button', { class: 'btn', type: 'button', id: 'iso-notnow' }, 'Not now');
    go.addEventListener('click', () => { close(); choose(); }); no.addEventListener('click', close);
    const back = h('div', { class: 'modal-back', id: 'iso-help' }, h('div', { class: 'plate modal', role: 'dialog', 'aria-modal': 'true', 'aria-labelledby': 'iso-help-t' },
      h('div', { class: 'plate-in' },
        h('h2', { id: 'iso-help-t' }, 'Real characters (optional)'),
        h('p', null, 'Load your own Dissidia 012 disc image to see the real characters and models instead of stand-in figures, and to hear the game\'s own sound effects, voices and music (without a disc the viewer plays original sounds).'),
        h('ul', null,
          h('li', null, 'It stays in your browser. Nothing is uploaded. The disc is remembered in this browser so you do not need to pick it again (Settings can forget it).'),
          h('li', null, 'Pick an uncompressed .iso file (a .cso compressed image is not supported).'),
          h('li', null, 'On phones, pick the file from your phone storage.'),
          h('li', null, 'You can skip this: matches play fine with stand-ins.')),
        h('div', { class: 'modal-btns' }, go, no))));
    back.addEventListener('click', (e) => { if (e.target === back) close(); });
    addEventListener('keydown', esc); document.body.append(back); go.focus();
  };
  isoBtn.addEventListener('click', () => {
    const touch = matchMedia('(pointer: coarse)').matches;
    if (!isoState.ready && !isoState.busy && (touch || !helpSeen())) isoHelp(); else choose();
  });
  const savedBtn = h('button', { class: 'btn small primary', type: 'button', id: 'iso-saved', hidden: true }, h('span', { html: icon.file }), h('span', { class: 'lbl' }, 'Use saved disc'));
  savedBtn.addEventListener('click', async () => { try { await useSavedDisc(); } catch (e) { alert(e.message); } });
  const forget = h('button', { class: 'btn small', type: 'button', id: 'iso-forget', hidden: true }, 'Forget saved disc');
  forget.addEventListener('click', () => forgetDisc());
  const refreshSaved = () => { savedBtn.hidden = !(isoState.saved && !isoState.ready); if (!savedBtn.hidden) savedBtn.title = 'Use your saved disc (' + isoState.saved.name + ')'; forget.hidden = !(isoState.via || isoState.saved || isoState.extractBytes); forget.textContent = isoState.extractBytes ? `Forget saved disc (${(isoState.extractBytes / 1048576).toFixed(0)} MB)` : 'Forget saved disc'; };
  isoState.on(refreshIso); isoState.on(refreshSaved); refreshIso(); refreshSaved();
  const sel = (key, opts) => { const s = h('select', { 'aria-label': key }, opts.map(([v, l]) => h('option', { value: v }, l))); s.value = settings()[key]; s.addEventListener('change', () => set({ [key]: s.value })); return s; };
  const gear = h('div', { class: 'plate settings', hidden: true, role: 'dialog', 'aria-label': 'Settings', style: { position: 'absolute', right: '16px', top: '58px', width: '300px', zIndex: 40 } },
    h('div', { class: 'plate-in', style: { display: 'grid', gap: '10px' } },
      h('label', { class: 'field' }, h('span', null, 'Viewer'), sel('renderer', [['auto', 'Automatic (3D if available)'], ['3d', '3D'], ['2d', '2D top-down']])),
      h('label', { class: 'field' }, h('span', null, 'Effects'), sel('fx', [['full', 'Full'], ['calm', 'Calm (no shake / slow-mo / particles)'], ['off', 'Off']])),
      h('label', { class: 'field', title: 'Full: the real stage from your own disc. Reduced: the same stage with fewer things (no sky model, no see-through parts, no moving surfaces, far scenery trimmed). Simple: the generated stage, nothing from the disc is drawn (fastest). Changes apply at once, in 3D and 2D.' }, h('span', null, 'Stage detail'), sel('stageDetail', [['full', 'Full (your disc)'], ['lite', 'Reduced (faster)'], ['simple', 'Simple (generated, fastest)']])),
      h('label', { class: 'field', title: 'Auto lowers the resolution and effects when the picture stutters and raises them again when it is smooth. High is the full look. Low is the lightest.' }, h('span', null, 'Performance'), sel('quality', [['auto', 'Auto'], ['high', 'High'], ['low', 'Low']])),
      ...audioSettingsRows(),
      h('label', { class: 'field' }, h('span', null, 'Live delay'), sel('delay', [['0.25', '0.25 s (lowest)'], ['0.4', '0.4 s'], ['0.8', '0.8 s (smoothest)']])),
      notifyState() === 'default' ? h('button', { class: 'btn small', type: 'button', id: 'notify-me', onclick: async (e) => { await askNotify(); e.target.remove(); } }, 'Notify me when a match starts') : null,
      forget,
      isoSupported() ? null : h('small', { style: { color: 'var(--dim)' } }, 'Your browser reads the ISO through a file input.')));
  gear.querySelector('select[aria-label=delay]').addEventListener('change', (e) => set({ delay: +e.target.value }));
  const gearBtn = h('button', { class: 'btn small', type: 'button', 'aria-expanded': 'false', 'aria-label': 'Settings' }, h('span', { html: icon.gear }), h('span', { class: 'lbl' }, 'Settings'));
  gearBtn.addEventListener('click', () => { gear.hidden = !gear.hidden; gearBtn.setAttribute('aria-expanded', String(!gear.hidden)); });
  addEventListener('keydown', (e) => { if (e.key === 'Escape') { gear.hidden = true; gearBtn.setAttribute('aria-expanded', 'false'); } });
  // a press anywhere outside the panel (and its button) closes it; so does leaving the page
  const closeGear = () => { if (!gear.hidden) { gear.hidden = true; gearBtn.setAttribute('aria-expanded', 'false'); } };
  document.addEventListener('pointerdown', (e) => { if (!gear.hidden && !gear.contains(e.target) && !gearBtn.contains(e.target)) closeGear(); }, true);
  addEventListener('hashchange', closeGear);
  const header = h('header', { class: 'top' }, h('div', { class: 'top-in' },
    h('a', { class: 'logo', href: '/', 'aria-label': 'Dissidia 012 home' }, h('span', { html: logoSvg }), h('span', null, h('b', null, 'DISSIDIA'), h('small', null, 'SPECTATOR'))),
    nav, h('span', { class: 'top-sp' }),
    h('div', { class: 'tools' }, bellButton(), savedBtn, isoBtn,
      h('button', { class: 'btn small', type: 'button', onclick: () => fileIn.click(), title: 'Open a saved replay file (works offline)' }, h('span', { html: icon.save }), h('span', { class: 'lbl' }, 'Open replay')),
      gearBtn), fileIn), gear);
  const main = h('main', { id: 'main', tabindex: '-1' });
  // the D012FFRT credit is shown while its pictures are (only with the viewer's own disc: src/art.js)
  const artCredit = h('span', { class: 'art-credit' }, 'Portraits: ', h('a', { href: 'https://github.com/Niosa/D012FFRT', target: '_blank', rel: 'noopener' }, 'D012FFRT'), ' by Niosai and contributors (', h('a', { href: 'https://creativecommons.org/licenses/by-sa/4.0/', target: '_blank', rel: 'noopener' }, 'CC BY-SA 4.0'), ') \u00b7 ');
  const refreshCredit = () => { artCredit.hidden = !artOn(); }; refreshCredit(); isoState.on(refreshCredit);
  const foot = h('footer', { class: 'foot' }, 'Fan-made viewer \u00b7 ', artCredit, h('a', { href: audioUrl('CREDITS.txt'), target: '_blank', rel: 'noopener' }, 'Credits'), ' \u00b7 ', h('a', { href: '#/debug', class: 'foot-dbg', title: 'Developer tools' }, 'debug'));
  // s7: no disc loaded = reduced experience: a slim banner under the header (never over a match). Shown only after the saved disc had its chance to load; hidden the moment a disc is ready.
  const BAN_NEVER = 'dissidia-isobanner-never', BAN_SESSION = 'dissidia-isobanner-hide';
  const banHidden = () => { try { return localStorage.getItem(BAN_NEVER) === '1' || sessionStorage.getItem(BAN_SESSION) === '1'; } catch (e) { return false; } };
  const never = h('input', { type: 'checkbox', id: 'iso-banner-never', 'aria-label': "Don't show again" });
  const banLoad = h('button', { class: 'btn small primary', type: 'button', id: 'iso-banner-load' }, h('span', { class: 'lbl' }, h('span', { class: 'ib-long' }, 'Load your game disc'), h('span', { class: 'ib-short' }, 'Load disc')));
  const banNo = h('button', { class: 'btn small', type: 'button', id: 'iso-banner-no' }, h('span', { class: 'lbl' }, 'Not now'));
  const banner = h('div', { class: 'iso-banner', id: 'iso-banner', role: 'region', 'aria-label': 'Reduced experience without a game disc', hidden: true },
    h('div', { class: 'iso-banner-in' },
      h('span', { class: 'ib-ico', html: icon.file }),
      h('p', null, h('b', null, 'Reduced experience. '), h('span', { class: 'ib-long' }, 'Without your game disc you get stand-in figures and simple stages instead of the real characters, stages, sounds and music.'), h('span', { class: 'ib-short' }, 'Reduced experience')),
      h('label', { class: 'ib-never' }, never, h('span', null, "Don't show again")), banLoad, banNo));
  const refreshBanner = () => { banner.hidden = !(isoState.restored && !isoState.ready && !isoState.busy && !banHidden()); };
  banLoad.addEventListener('click', () => isoHelp());
  banNo.addEventListener('click', () => { try { if (never.checked) localStorage.setItem(BAN_NEVER, '1'); else sessionStorage.setItem(BAN_SESSION, '1'); } catch (e) { /* private mode */ } refreshBanner(); });
  isoState.on(refreshBanner); refreshBanner();
  // saving the disc data takes a while and phones show only icons in the header: say what is going on, when it is safe to leave, and what failed
  const saveText = h('span'), savePick = h('button', { class: 'btn small primary', type: 'button', id: 'iso-save-pick', onclick: () => choose() }, 'Pick ISO');
  const saveShut = h('button', { class: 'btn small', type: 'button', id: 'iso-save-close' }, 'Close');
  const saveBar = h('div', { class: 'iso-save', id: 'iso-save', role: 'status', hidden: true }, saveText, savePick, saveShut);
  let saving = false, doneUntil = 0, shut = '';
  const refreshSave = () => {
    const busy = isoState.progress >= 0;
    if (saving && !busy && !isoState.error) { doneUntil = Date.now() + 6000; setTimeout(refreshSave, 6100); }
    saving = busy;
    const text = busy ? `Saving disc data ${Math.round(isoState.progress * 100)}%. Keep this page open until it finishes.`
      : isoState.error ? `Disc data problem: ${isoState.error}`
      : isoState.partial ? 'The disc data was only partly saved. Pick your ISO again to finish.'
      : Date.now() < doneUntil ? 'Disc data saved. It loads by itself next time.' : '';
    if (saveText.textContent !== text) saveText.textContent = text;
    saveBar.hidden = !text || text === shut; savePick.hidden = busy || !isoState.partial; saveShut.hidden = busy;
  };
  saveShut.addEventListener('click', () => { shut = saveText.textContent; refreshSave(); });
  addEventListener('beforeunload', (e) => { if (isoState.progress >= 0) { e.preventDefault(); e.returnValue = ''; } });
  isoState.on(refreshSave); refreshSave();
  root.append(h('a', { class: 'skip', href: '#main' }, 'Skip to content'), header, banner, main, foot, saveBar);
  const mark = () => { const hash = location.hash || '#/'; nav.querySelectorAll('a').forEach((a, i) => { if (links[i][2].test(hash)) a.setAttribute('aria-current', 'page'); else a.removeAttribute('aria-current'); }); };
  return { main, mark };
}
