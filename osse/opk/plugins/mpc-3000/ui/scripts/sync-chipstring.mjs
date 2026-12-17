// Copies the prebuilt ChipString UI into the MPC web bundle.
//
// ChipString keeps its own design system (fonts, retro-rack CSS, RPG layer), so
// it ships as an isolated document loaded in a same-origin iframe rather than
// being rewritten with the MPC's Overlay tokens. Its asset filenames are
// content-hashed, so they can share the /assets directory without colliding.
//
// Run automatically after `vite build`; the native CMake glob embeds everything
// under ui/dist, including these files.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const uiRoot = path.resolve(here, '..');
const source = path.join(uiRoot, 'chipstring-app');
const dist = path.join(uiRoot, 'dist');

if (!fs.existsSync(path.join(source, 'chipstring.html'))) {
  console.error('[chipstring] chipstring-app/chipstring.html is missing');
  process.exit(1);
}

fs.mkdirSync(path.join(dist, 'assets'), { recursive: true });
fs.copyFileSync(path.join(source, 'chipstring.html'), path.join(dist, 'chipstring.html'));

const assets = path.join(source, 'assets');
for (const entry of fs.readdirSync(assets, { withFileTypes: true })) {
  if (!entry.isFile()) continue;
  fs.copyFileSync(path.join(assets, entry.name), path.join(dist, 'assets', entry.name));
}

console.log('[chipstring] embedded UI synced to dist/chipstring.html');
