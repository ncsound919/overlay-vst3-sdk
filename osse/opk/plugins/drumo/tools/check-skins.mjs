#!/usr/bin/env node
// Checks that every embedded kit has a hardware identity in the DrumO UI.
//
//   node tools/check-skins.mjs

import { readFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const manifest = JSON.parse(readFileSync(join(ROOT, 'samples', 'manifest.json'), 'utf8'));
const configs = readFileSync(join(ROOT, 'ui', 'src', 'kitConfigs.ts'), 'utf8');

const labels = manifest.kits.map((kit) => kit.label);
const keys = [...configs.matchAll(/^  '([^']+)': \{$/gm)].map((match) => match[1]);

console.log(`kit labels: ${labels.length}, identities: ${keys.length}`);
console.log('missing identities:', labels.filter((label) => !keys.includes(label)));
console.log('stray identities:', keys.filter((key) => !labels.includes(key)));
