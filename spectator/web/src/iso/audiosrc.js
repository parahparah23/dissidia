// Audio reads disc files through setAudioSource(): from the open ISO or, when only the extracted archive is loaded
// (iso/extract.js), from the archive. PACKAGE.BIN files go through isofs.isoGet; loose files such as the DATA/BGM AT3
// files are stored under 'loose/<path>'.
import { ISO, isoGet } from './isofs.js';
import { setAudioSource, readLooseIso } from '../audio/isoaudio.js';
import { storeAdd } from './extract.js';
import { isoState } from './state.js';

const key = (p) => 'loose/' + p;
setAudioSource({
  pkg: (path) => isoGet(path),
  available: () => !!(ISO.index && (ISO.file || ISO.store)),
  async loose(path) {
    if (ISO.store && ISO.store.has(key(path))) return ISO.store.get(key(path));
    if (!ISO.file) { if (!isoState.musicMissing) { isoState.musicMissing = true; isoState.emit(); } throw new Error(path + ' is not in the saved disc data'); }
    const b = await readLooseIso(path); if (ISO.onRead) storeAdd(key(path), b.slice());   // onRead is set while the archive is in use
    return b;
  },
});
