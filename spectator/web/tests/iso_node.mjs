// The disc for node tests: opens ISO=<disc image> as the browser would (Blob.slice reads). Prints "skip" and exits 0 when it is not set.
import fs from 'node:fs'; import { isoOpen } from '../src/iso/isofs.js';
export async function needIso() {
  const f = process.env.ISO; if (!f || !fs.existsSync(f)) { console.log('skip (set ISO=<disc image>)'); process.exit(0); }
  await isoOpen(await fs.openAsBlob(f));
}
