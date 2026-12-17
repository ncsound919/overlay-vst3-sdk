#!/usr/bin/env node
// Copies the curated DrumO kit samples from the source drum library into the
// plugin's samples/ folder and writes samples/manifest.json.
//
// Run once after editing samples/kits.json:
//   node tools/prepare-samples.mjs
//
// The manifest is what tools/embed-samples.mjs reads at build time, so a build
// never depends on the external drum library.

import { copyFileSync, existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const SAMPLES = join(ROOT, 'samples');
const kits = JSON.parse(readFileSync(join(SAMPLES, 'kits.json'), 'utf8'));
const sourceRoot = kits.sourceRoot;

if (!existsSync(sourceRoot)) {
  console.error(`Source drum library not found: ${sourceRoot}`);
  process.exit(1);
}

const manifestKits = [];
let copied = 0;
let bytes = 0;

for (const kit of kits.kits) {
  if (!kit.pads || kit.pads.length < 1 || kit.pads.length > 16) {
    console.error(`Kit ${kit.id}: expected 1..16 pads, got ${kit.pads?.length ?? 0}`);
    process.exit(1);
  }
  const kitDir = join(SAMPLES, kit.id);
  mkdirSync(kitDir, { recursive: true });

  const pads = kit.pads.map((pad, index) => {
    const source = join(sourceRoot, pad.file);
    if (!existsSync(source)) {
      console.error(`Kit ${kit.id} pad ${index}: missing ${source}`);
      process.exit(1);
    }
    const local = `${String(index + 1).padStart(2, '0')}_${basename(pad.file)}`;
    copyFileSync(source, join(kitDir, local));
    copied += 1;
    bytes += statSync(source).size;
    return { ...pad, local: `${kit.id}/${local}` };
  });

  manifestKits.push({ id: kit.id, name: kit.name, label: kit.label, pads });
}

// FX bank: performance pads loaded from a separate pack.
const fxPads = [];
const fxSpecPath = join(SAMPLES, 'fx.json');
if (existsSync(fxSpecPath)) {
  const fx = JSON.parse(readFileSync(fxSpecPath, 'utf8'));
  const fxDir = join(SAMPLES, 'fx');
  mkdirSync(fxDir, { recursive: true });
  (fx.pads ?? []).forEach((pad, index) => {
    const source = join(fx.sourceRoot, pad.file);
    if (!existsSync(source)) {
      console.error(`FX pad ${index}: missing ${source}`);
      process.exit(1);
    }
    const local = `${String(index + 1).padStart(2, '0')}_${basename(pad.file)}`;
    copyFileSync(source, join(fxDir, local));
    copied += 1;
    bytes += statSync(source).size;
    fxPads.push({ ...pad, local: `fx/${local}` });
  });
}

const manifest = {
  generatedBy: 'tools/prepare-samples.mjs',
  sourceRoot,
  kits: manifestKits,
  fx: fxPads,
};
writeFileSync(join(SAMPLES, 'manifest.json'), `${JSON.stringify(manifest, null, 2)}\n`);
console.log(`Copied ${copied} samples (${(bytes / 1024 / 1024).toFixed(1)} MB) for ${manifestKits.length} kits + ${fxPads.length} FX pads`);
