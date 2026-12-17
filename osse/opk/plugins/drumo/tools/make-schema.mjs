#!/usr/bin/env node
// Generates DrumO's params.json and surface.json from one source of truth.
//
//   node tools/make-schema.mjs
//
// Then regenerate the C++/TS descriptors and rebuild the shared UI:
//   bun tools/opk-codegen/codegen.ts
//   bun run --cwd ui/packages/opk-ui build

import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const manifest = JSON.parse(readFileSync(join(ROOT, 'samples', 'manifest.json'), 'utf8'));
const kitLabels = manifest.kits.map((kit) => kit.label);
const padCount = 16;

const PAD_PARAMS = [
  { key: 'level', name: 'Level', unit: 'dB', min: -24, max: 12, def: 0, smooth: 20, control: 'knob' },
  { key: 'tune', name: 'Tune', unit: 'st', min: -12, max: 12, def: 0, smooth: 0, control: 'knob' },
  { key: 'decay', name: 'Decay', unit: '%', min: 0, max: 1, def: 1, smooth: 0, control: 'knob' },
  { key: 'pan', name: 'Pan', unit: '', min: -1, max: 1, def: 0, smooth: 20, control: 'knob' },
  { key: 'mute', name: 'Mute', unit: '', min: 0, max: 1, def: 0, smooth: 0, control: 'toggle', kind: 'bool' },
];

// Sound-design layer slots (see DrumEngine's DesignParam).
const DESIGN_PARAMS = [
  { key: 'synth', name: 'Synth Mix', unit: '%', min: 0, max: 1, def: 0, smooth: 10 },
  { key: 'body', name: 'Body', unit: '%', min: 0, max: 1, def: 0.2, smooth: 10 },
  { key: 'noise', name: 'Noise', unit: '%', min: 0, max: 1, def: 0, smooth: 10 },
  { key: 'metal', name: 'Metal', unit: '%', min: 0, max: 1, def: 0, smooth: 10 },
  { key: 'pitch', name: 'Pitch', unit: 'st', min: -24, max: 24, def: 0, smooth: 0 },
  { key: 'penv', name: 'Pitch Env', unit: '%', min: 0, max: 1, def: 0, smooth: 10 },
  { key: 'filter', name: 'Filter', unit: '%', min: 0, max: 1, def: 1, smooth: 10 },
  { key: 'drive', name: 'Drive', unit: '%', min: 0, max: 1, def: 0, smooth: 10 },
];

const padId = (pad, key) => `pad.${String(pad + 1).padStart(2, '0')}.${key}`;
const fxPadId = (pad, key) => `fxpad.${String(pad + 1).padStart(2, '0')}.${key}`;

const params = [
  {
    id: 'kit',
    name: 'Kit',
    unit: '',
    kind: 'choice',
    min: 0,
    max: kitLabels.length - 1,
    default: 0,
    smoothMs: 0,
    ui: { control: 'choice', group: 'Kit' },
  },
  {
    id: 'master',
    name: 'Master',
    unit: 'dB',
    kind: 'continuous',
    min: -24,
    max: 12,
    default: 0,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Master' },
  },
  {
    id: 'bpm',
    name: 'Tempo',
    unit: 'BPM',
    kind: 'continuous',
    min: 40,
    max: 240,
    default: 120,
    smoothMs: 0,
    ui: { control: 'knob', group: 'Transport' },
  },
  {
    id: 'swing',
    name: 'Swing',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0,
    smoothMs: 0,
    ui: { control: 'knob', group: 'Transport' },
  },
  {
    id: 'length',
    name: 'Steps',
    unit: '',
    kind: 'int',
    min: 1,
    max: 16,
    default: 16,
    smoothMs: 0,
    ui: { control: 'knob', group: 'Transport' },
  },
  {
    id: 'humanize',
    name: 'Humanize',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0,
    smoothMs: 0,
    ui: { control: 'knob', group: 'Transport' },
  },
  {
    id: 'fx.drive',
    name: 'Drive',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0.12,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.crush',
    name: 'Bit Crush',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.downsample',
    name: 'Downsample',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.tone',
    name: 'Tone',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0.75,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.lowcut',
    name: 'Low Cut',
    unit: 'Hz',
    kind: 'continuous',
    min: 20,
    max: 500,
    default: 20,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.drive.mode',
    name: 'Drive Model',
    unit: '',
    kind: 'choice',
    min: 0,
    max: 7,
    default: 0,
    smoothMs: 0,
    ui: { control: 'choice', group: 'Drum FX' },
  },
  {
    id: 'fx.wobble',
    name: 'Wobble',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.wobble.rate',
    name: 'Wobble Rate',
    unit: 'Hz',
    kind: 'continuous',
    min: 0.1,
    max: 10,
    default: 0.8,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.noise',
    name: 'Vinyl',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.comp',
    name: 'Compressor',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0.25,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Drum FX' },
  },
  {
    id: 'fx.bypass',
    name: 'FX Bypass',
    unit: '',
    kind: 'bool',
    min: 0,
    max: 1,
    default: 0,
    smoothMs: 0,
    ui: { control: 'toggle', group: 'Drum FX' },
  },
  {
    id: 'pre.on',
    name: 'Preamp On',
    unit: '',
    kind: 'bool',
    min: 0,
    max: 1,
    default: 0,
    smoothMs: 0,
    ui: { control: 'toggle', group: 'Analog' },
  },
  {
    id: 'pre.model',
    name: 'Preamp Model',
    unit: '',
    kind: 'choice',
    min: 0,
    max: 9,
    default: 1,
    smoothMs: 0,
    ui: { control: 'choice', group: 'Analog' },
  },
  {
    id: 'pre.drive',
    name: 'Preamp Drive',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0.35,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Analog' },
  },
  {
    id: 'pre.out',
    name: 'Preamp Out',
    unit: 'dB',
    kind: 'continuous',
    min: -24,
    max: 12,
    default: 0,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Analog' },
  },
  {
    id: 'sum.on',
    name: 'Summing On',
    unit: '',
    kind: 'bool',
    min: 0,
    max: 1,
    default: 1,
    smoothMs: 0,
    ui: { control: 'toggle', group: 'Analog' },
  },
  {
    id: 'sum.drive',
    name: 'Summing Drive',
    unit: '%',
    kind: 'continuous',
    min: 0,
    max: 1,
    default: 0.1,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Analog' },
  },
  {
    id: 'sum.noise',
    name: 'Summing Noise',
    unit: 'dB',
    kind: 'continuous',
    min: -120,
    max: -60,
    default: -110,
    smoothMs: 20,
    ui: { control: 'knob', group: 'Analog' },
  },
];

for (let pad = 0; pad < padCount; pad += 1) {
  for (const spec of PAD_PARAMS) {
    params.push({
      id: padId(pad, spec.key),
      name: `Pad ${pad + 1} ${spec.name}`,
      unit: spec.unit,
      kind: spec.kind ?? 'continuous',
      min: spec.min,
      max: spec.max,
      default: spec.def,
      smoothMs: spec.smooth,
      ui: { control: spec.control, group: `Pad ${pad + 1}` },
    });
  }
  // The synthesised design layer that runs alongside the ROM sample.
  for (const spec of DESIGN_PARAMS) {
    params.push({
      id: padId(pad, spec.key),
      name: `Pad ${pad + 1} ${spec.name}`,
      unit: spec.unit,
      kind: 'continuous',
      min: spec.min,
      max: spec.max,
      default: spec.def,
      smoothMs: spec.smooth,
      ui: { control: 'knob', group: `Pad ${pad + 1} Design` },
    });
  }
}

// FX performance bank (fixed samples, not part of the kit).
const fxCount = manifest.fx?.length ?? 0;
for (let pad = 0; pad < fxCount; pad += 1) {
  for (const spec of PAD_PARAMS) {
    params.push({
      id: fxPadId(pad, spec.key),
      name: `FX ${pad + 1} ${spec.name}`,
      unit: spec.unit,
      kind: spec.kind ?? 'continuous',
      min: spec.min,
      max: spec.max,
      default: spec.def,
      smoothMs: spec.smooth,
      ui: { control: spec.control, group: `FX ${pad + 1}` },
    });
  }
}

const meters = [
  { id: 'out.l', name: 'Output L', unit: 'dB', min: -60, max: 6 },
  { id: 'out.r', name: 'Output R', unit: 'dB', min: -60, max: 6 },
  { id: 'voices', name: 'Active Voices', unit: '', min: 0, max: 32 },
  { id: 'seq.step', name: 'Sequence Step', unit: '', min: -1, max: 15 },
  { id: 'seq.clock', name: 'Sequence Running', unit: '', min: 0, max: 1 },
  { id: 'fx.gr', name: 'FX Gain Reduction', unit: 'dB', min: 0, max: 24 },
];

const schema = {
  plugin: {
    id: 'drumo',
    name: 'DrumO',
    vendor: 'Overlay',
    version: '0.2.0',
    uniqueId: 1400467624,
  },
  params,
  meters,
};

const pages = [
  {
    id: 'main',
    title: 'DrumO',
    groups: [
      {
        title: 'Kit',
        span: 6,
        widgets: [
          { kind: 'select', param: 'kit', options: kitLabels },
          { kind: 'knob', param: 'master', size: 'lg' },
        ],
      },
      {
        title: 'Transport',
        span: 6,
        widgets: [
          { kind: 'knob', param: 'bpm' },
          { kind: 'knob', param: 'swing' },
          { kind: 'knob', param: 'length' },
          { kind: 'knob', param: 'humanize' },
          { kind: 'button', action: 'transport.toggle', label: 'Run / Stop' },
          { kind: 'button', action: 'pattern.clear', label: 'Clear Pattern' },
        ],
      },
      {
        title: 'Output',
        span: 6,
        tone: 'inset',
        widgets: [
          { kind: 'meter', meter: 'out.l' },
          { kind: 'meter', meter: 'out.r' },
          { kind: 'meter', meter: 'voices' },
          { kind: 'meter', meter: 'seq.step' },
          { kind: 'meter', meter: 'seq.clock' },
          { kind: 'scope' },
        ],
      },
    ],
  },
  {
    id: 'fx',
    title: 'Drum FX',
    groups: [
      {
        title: 'Drum Bus FX',
        span: 9,
        widgets: [
          { kind: 'knob', param: 'fx.drive', size: 'lg' },
          {
            kind: 'select',
            param: 'fx.drive.mode',
            options: ['Tape', 'Tube', 'Fold', 'Clip', 'Fuzz', 'Diode', 'Preamp', 'Cassette'],
          },
          { kind: 'knob', param: 'fx.crush' },
          { kind: 'knob', param: 'fx.downsample' },
          { kind: 'knob', param: 'fx.tone' },
          { kind: 'knob', param: 'fx.lowcut' },
          { kind: 'knob', param: 'fx.wobble' },
          { kind: 'knob', param: 'fx.wobble.rate' },
          { kind: 'knob', param: 'fx.noise' },
          { kind: 'knob', param: 'fx.comp' },
          { kind: 'toggle', param: 'fx.bypass' },
        ],
      },
      {
        title: 'Compressor',
        span: 3,
        tone: 'inset',
        widgets: [
          { kind: 'meter', meter: 'fx.gr' },
          { kind: 'meter', meter: 'out.l' },
          { kind: 'meter', meter: 'out.r' },
        ],
      },
    ],
  },
  {
    id: 'analog',
    title: 'Analog',
    groups: [
      {
        title: 'Mic Preamp',
        span: 6,
        widgets: [
          { kind: 'toggle', param: 'pre.on' },
          {
            kind: 'select',
            param: 'pre.model',
            options: [
              'Clean',
              'Warm',
              'Iron',
              'Tube',
              'Tube 2',
              'Tape',
              'Transformer',
              'Console',
              '610',
              '1073',
            ],
          },
          { kind: 'knob', param: 'pre.drive' },
          { kind: 'knob', param: 'pre.out' },
        ],
      },
      {
        title: 'Analog Summing',
        span: 6,
        widgets: [
          { kind: 'toggle', param: 'sum.on' },
          { kind: 'knob', param: 'sum.drive' },
          { kind: 'knob', param: 'sum.noise' },
          { kind: 'meter', meter: 'out.l' },
          { kind: 'meter', meter: 'out.r' },
        ],
      },
    ],
  },
];

for (let page = 0; page < 4; page += 1) {
  const groups = [];
  for (let slot = 0; slot < 4; slot += 1) {
    const pad = page * 4 + slot;
    groups.push({
      title: `Pad ${pad + 1}`,
      span: 3,
      widgets: [
        { kind: 'knob', param: padId(pad, 'level') },
        { kind: 'knob', param: padId(pad, 'tune') },
        { kind: 'knob', param: padId(pad, 'decay') },
        { kind: 'knob', param: padId(pad, 'pan') },
        { kind: 'toggle', param: padId(pad, 'mute') },
        { kind: 'knob', param: padId(pad, 'synth') },
        { kind: 'knob', param: padId(pad, 'body') },
        { kind: 'knob', param: padId(pad, 'noise') },
        { kind: 'knob', param: padId(pad, 'metal') },
        { kind: 'knob', param: padId(pad, 'pitch') },
        { kind: 'knob', param: padId(pad, 'penv') },
        { kind: 'knob', param: padId(pad, 'filter') },
        { kind: 'knob', param: padId(pad, 'drive') },
      ],
    });
  }
  pages.push({ id: `pads-${page + 1}`, title: `Pads ${page * 4 + 1}-${page * 4 + 4}`, groups });
}

if (fxCount > 0) {
  const groups = [];
  for (let pad = 0; pad < fxCount; pad += 1) {
    groups.push({
      title: `FX ${pad + 1}`,
      span: 3,
      widgets: [
        { kind: 'knob', param: fxPadId(pad, 'level') },
        { kind: 'knob', param: fxPadId(pad, 'tune') },
        { kind: 'knob', param: fxPadId(pad, 'decay') },
        { kind: 'knob', param: fxPadId(pad, 'pan') },
        { kind: 'toggle', param: fxPadId(pad, 'mute') },
      ],
    });
  }
  pages.push({ id: 'fx-bank', title: 'FX Bank', groups });
}

const surface = {
  version: 'opk.ui/2',
  theme: 'rack',
  columns: 12,
  pages,
};

writeFileSync(join(ROOT, 'params.json'), `${JSON.stringify(schema, null, 2)}\n`);
writeFileSync(join(ROOT, 'surface.json'), `${JSON.stringify(surface, null, 2)}\n`);
console.log(`DrumO: wrote params.json (${params.length} params, ${meters.length} meters) and surface.json`);
