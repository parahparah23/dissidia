// Entry for the homepage (deploy/homepage, built to /watch/homeart.js with a fixed name). A disc picked there is kept exactly as /watch keeps
// one (iso/state.js): Chromium remembers the file handle, other browsers get the viewer's data extracted into this browser's storage, so the
// viewer has its models without asking again. Then the menu pictures are read into IndexedDB 'dissidia-art' (the store both pages use).
// Loads no three.js and nothing of the viewer's pages.
import { isoGet } from './iso/isofs.js';
import { useIsoFile, extractNow, forgetDisc, isoState } from './iso/state.js';
import { saveHandle } from './iso/persist.js';
import { extractSupported } from './iso/extract.js';
import { buildMenuArt, clearMenuArt } from './menuart.js';

/** file (+ its FileSystemFileHandle on Chromium, else null); onStep(text) reports the long parts */
export async function keepDisc(file, handle, onStep) {
  await useIsoFile(file);
  if (handle) { await saveHandle(handle); isoState.via = 'handle'; }
  if (onStep) onStep('Reading the pictures from your disc...');
  await buildMenuArt(isoGet);
  if (!handle && extractSupported()) {   // what the viewer needs (~70 MB), as /watch saves it for browsers without file handles
    const off = isoState.on(() => { if (onStep && isoState.progress >= 0) onStep('Saving the disc data for the viewer: ' + Math.floor(isoState.progress * 100) + '%'); });
    try { await extractNow(); } finally { off(); }
  }
}
/** kept for older homepages: pictures only */
export async function cacheFromFile(file) { return keepDisc(file, null); }
/** "Forget disc" on the homepage: the same as the viewer's (the saved handle or data, and the pictures) */
export async function forgetAll() { await forgetDisc(); await clearMenuArt(); }
