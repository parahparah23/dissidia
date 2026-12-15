import { defineConfig } from 'vite';
// Dev: /api and /ws are proxied to the mock server (npm run mock) or a real spectator server (SPECTATOR_SERVER=http://host:port).
const target = process.env.SPECTATOR_SERVER || 'http://127.0.0.1:8787';
// Production base is /watch/ (https://dissidia.schindlershadow.com/watch); SPECTATOR_BASE=/ for a root deployment.
const base = process.env.SPECTATOR_BASE || '/watch/';
const root = base.replace(/\/$/, '');
const strip = (p) => p.slice(root.length);
export default defineConfig({
  base,
  server: { proxy: { [root + '/api']: { target, rewrite: strip }, [root + '/ws']: { target: target.replace(/^http/, 'ws'), ws: true, rewrite: strip } } },
  // homeart: a second entry for the site's homepage (deploy/homepage), at a FIXED path (/watch/homeart.js) the static page can import
  build: { target: 'es2020', chunkSizeWarningLimit: 700, rollupOptions: { input: { index: 'index.html', homeart: 'src/homeart.js' }, preserveEntrySignatures: 'strict',
    output: { manualChunks: { three: ['three'] }, entryFileNames: (c) => (c.name === 'homeart' ? 'homeart.js' : 'assets/[name]-[hash].js') } } },
});
