// Pictures of the game's own menus (refs #179). Fighter portraits, face tiles, face strips and series logos come from the VIEWER'S OWN DISC (src/menuart.js: decoded in the browser,
// kept in this browser only). Stage pictures, the result lettering and friend-card player icons come from the project's upscales (schindlershadow/dissidia-hd-textures, loaded from
// GitHub at a pinned commit), shown only to a viewer who has the disc too. A picture that cannot be loaded removes itself (or leaves the caller's fallback).
// localStorage 'dissidia-art' = 'off' turns them all off (the tests do).
import { STAGE_TEX, ICON_TEX, ICON_NONE } from './art_data.js';
import { menuURL, FIGHTERS } from './menuart.js';

const OURS = 'https://raw.githubusercontent.com/schindlershadow/dissidia-hd-textures/4bcab7ce568ef34f9657b8c143597f2c8d549a25/textures/';
const setting = () => { try { return localStorage.getItem('dissidia-art') !== 'off'; } catch (e) { return true; } };
/** the viewer's own disc is known in this browser: loaded / saved here ('dissidia-disc', iso/state.js) or checked on the homepage ('dissidia-home-disc'; 'off' = forgotten there) */
export const discKnown = () => { try { const h = localStorage.getItem('dissidia-home-disc'); return !!localStorage.getItem('dissidia-disc') || (!!h && h !== 'off'); } catch (e) { return false; } };
/** the game's pictures (from the disc, and our stage upscales) only for a viewer who has the game; without a disc the page shows original art only */
export const artOn = () => setting() && discKnown();
/** no disc: the ORIGINAL stand-in figure (rendered by tools/home_figures) in place of a fighter's portrait */
const standinURL = (char) => (setting() && !discKnown() && char >= 1 && char <= 33 && char !== 23 ? import.meta.env.BASE_URL + 'fighters/' + char + '.webp' : null);

export const faceURL = (char) => (artOn() ? menuURL('face/' + char) : null);
export const portraitURL = (char) => (artOn() ? menuURL('portrait/' + char) : null);
export const stageURL = (stage) => (artOn() && STAGE_TEX[stage] ? OURS + STAGE_TEX[stage] + '.png' : null);
export function playerIconURL(n) {
  if (!artOn() || !(n >= 1 && n <= ICON_TEX.length) || ICON_NONE.has(n)) return null;
  const t = ICON_TEX[n - 1];
  return t !== '-' ? OURS + t + '.png' : null;
}

export function artImg(url, cls, alt = '') {
  if (!url) return null;
  const img = document.createElement('img'); img.className = cls; img.alt = alt; img.loading = 'lazy'; img.decoding = 'async'; img.referrerPolicy = 'no-referrer';
  img.onerror = () => img.remove(); img.src = url; return img;
}
export const stageArt = (stage, cls = 'stage-art') => artImg(stageURL(stage), cls);
export const playerIcon = (n, cls = 'picon') => artImg(playerIconURL(n), cls);

/** two different fighters, picked at random (Feral Chaos is left out: its picture is a filled square, not a figure) */
export function randomFighters(n = 2) {
  const all = FIGHTERS.filter((c) => c !== 32), out = [];
  while (out.length < n && all.length) out.push(all.splice(Math.floor(Math.random() * all.length), 1)[0]);
  return out;
}

/** part [x, y, w, h] of a W x H picture, sized by its CSS height or width. `alt` is kept as text for screen readers; with `keepText` it replaces a picture that cannot be loaded. */
function crop(url, [W, H], [x, y, w, h], cls, alt = '', keepText = false) {
  if (!url) return null;
  const el = document.createElement('span'); el.className = 'crop ' + cls; el.style.aspectRatio = `${w} / ${h}`;
  if (alt) { const t = document.createElement('span'); t.className = 'vh'; t.textContent = alt; el.append(t); }
  const img = artImg(url, 'crop-img'); Object.assign(img.style, { width: W / w * 100 + '%', height: H / h * 100 + '%', left: -x / w * 100 + '%', top: -y / h * 100 + '%' });
  img.onerror = () => el.replaceWith(...(keepText ? [alt] : [])); el.append(img); return el;
}

// the game a fighter comes from (the select screen's logo plates; 012 = Dissidia itself; the disc has no Final Fantasy I plate)
const SERIES = '- 1 1 2 2 3 3 4 4 5 5 6 6 7 7 8 8 9 9 x x 11 12 - 4 5 7 8 x 11 12 13 012 7'.split(' ');
// Chaos' fighters (their series plate is the black one): the villains of 1-22, Gilgamesh and Feral Chaos
const CHAOS = new Set([2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 32]);
const seriesName = (s) => (s === '012' ? 'Dissidia 012' : 'Final Fantasy ' + ({ 1: 'I', 2: 'II', 3: 'III', 4: 'IV', 5: 'V', 6: 'VI', 7: 'VII', 8: 'VIII', 9: 'IX', x: 'X', 11: 'XI', 12: 'XII', 13: 'XIII' })[s]);
export function seriesLogo(char) {
  const s = SERIES[char]; if (!artOn() || !s || s === '-') return null;
  const dark = CHAOS.has(char), url = menuURL('logo/' + s + (dark ? '/d' : '/w')) || menuURL('logo/' + s + (dark ? '/w' : '/d'));
  const el = crop(url, [128, 64], [0, 0, 128, 64], url === menuURL('logo/' + s + '/d') ? 'series series-d' : 'series'); if (el) el.title = seriesName(s); return el;
}
/** the fighter's name in the select screen's lettering: not taken from the disc (yet), so the name stays text */
export const nameArt = () => null;
/** the wide strip of the fighter's eyes (Feral Chaos has none) */
export const stripArt = (char) => (char === 32 || !artOn() ? null : crop(menuURL('strip/' + char), [128, 32], [0, 0, 128, 32], 'strip'));

// the result screen's lettering: WIN and 1st .. 5th, cut from the game's own sheets
const WIN = ['eb46040608a5d38b', [1024, 1024], [30, 4, 352, 138]];
const RANKS = [[19, 98, 92, 62], [151, 98, 113, 62], [304, 98, 104, 62], [20, 199, 105, 60], [168, 199, 102, 60]];
const sheet = ([id, size, box], cls, text) => (artOn() ? crop(OURS + id + '.png', size, box, cls, text, true) : text);
export const winLettering = (text = 'VICTORY') => sheet(WIN, 'lt-win', text);
export const rankLettering = (n, text) => (RANKS[n - 1] ? sheet(['685825902acec733', [512, 512], RANKS[n - 1]], 'lt-rank', text) : text);

/** a human player's name as nodes, with their friend-card icon in front */
export const playerBits = (f) => [playerIcon(f.picon), f.player].filter(Boolean);
/** " (icon name)" after a fighter's name, kept on one line */
export function playerTag(f) { const el = document.createElement('span'); el.className = 'who'; el.append('(', ...playerBits(f), ')'); return el; }

/** the fighters' select-screen portraits behind a page; set() may be called again (nothing changes when the fighters are the same) */
export function backdrop(root, { random: useRandom = true } = {}) {
  const el = document.createElement('div'); el.className = 'bg-art'; el.setAttribute('aria-hidden', 'true'); root.prepend(el); let key = '';
  const random = useRandom ? randomFighters() : [];   // for a page (or a player) with no fighter of its own; the same two for as long as the page is open
  return {
    set(chars) {
      const pic = (c) => portraitURL(c) || standinURL(c);
      let list = [...new Set(chars)].filter((c) => pic(c)).slice(0, 2); if (!list.length) list = random.filter((c) => pic(c));   // (at most one per side)
      const k = list.join() + (artOn() ? 'a' : 's'); if (k === key) return; key = k;
      el.dataset.count = list.length; el.replaceChildren(...list.map((c, i) => { const img = artImg(pic(c), 'bg-p bg-p' + i + (portraitURL(c) ? '' : ' bg-standin')); img.fetchPriority = 'low'; img.dataset.char = c; return img; }));
    },
  };
}
