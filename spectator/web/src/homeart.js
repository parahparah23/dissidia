// Entry for the homepage (deploy/homepage, built to /watch/homeart.js with a fixed name): reads the menu pictures from a disc image picked there and keeps them in this browser
// (IndexedDB 'dissidia-art', the same store /watch uses). Loads no three.js and nothing of the viewer.
import { isoOpen, isoGet } from './iso/isofs.js';
import { buildMenuArt } from './menuart.js';
export async function cacheFromFile(file) { await isoOpen(file); return buildMenuArt(isoGet); }
