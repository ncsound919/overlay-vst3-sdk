#!/usr/bin/env bun
/**
 * Generates params.json from the source catalog (data/catalog.json and
 * data/tape_formulas.json), so the OPK parameter ranges, defaults and choice
 * counts are exactly the source plugin's APVTS layout.
 *
 *   bun plugins/custom-studio-tape/tools/gen-params.ts
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

const PLUGIN = resolve(import.meta.dir, '..');
const read = (name: string) => JSON.parse(readFileSync(join(PLUGIN, 'data', name), 'utf8'));
const catalog = read('catalog.json');
const formulas = read('tape_formulas.json');

// Same order as kSlotOrder in the source PluginProcessor.cpp.
const SLOTS = [
  'chassis', 'transport', 'preampIn', 'eraseHead', 'recordHead', 'tapeFormula',
  'capstan', 'playHead', 'preampOut', 'meterBridge', 'knobSet',
];

const DEFAULTS: Record<string, string> = {
  chassis: 'helvetia-s80', transport: 'helvetia-s80', capstan: 'pacific-m350',
  eraseHead: 'atlantic-c110', recordHead: 'pacific-m350', playHead: 'kuroda-kr90',
  preampIn: 'britannia-73', preampOut: 'klangwerk-v76', tapeFormula: 'mtc-456',
  meterBridge: 'pacific-350-vu', knobSet: 'helvetia-machined',
};

const idsFor = (slot: string): string[] =>
  slot === 'tapeFormula'
    ? formulas.formulas.map((f: { id: string }) => f.id)
    : catalog.components[slot].map((c: { id: string }) => c.id);

const param = (
  id: string,
  name: string,
  kind: 'continuous' | 'bool' | 'choice',
  min: number,
  max: number,
  def: number,
  unit = '',
  group = 'Machine',
  smoothMs = 20,
) => ({ id, name, unit, kind, min, max, default: def, smoothMs, ui: { control: kind === 'bool' ? 'toggle' : kind === 'choice' ? 'choice' : 'knob', group } });

const params = [
  param('bypass', 'Bypass', 'bool', 0, 1, 0, '', 'Output', 0),
  param('engine', 'Engine', 'choice', 0, 1, 0, '', 'Engine', 0),
  param('neural_tape', 'Neural Tape', 'choice', 0, 1, 0, '', 'Engine', 0),
  param('input_gain_db', 'Input Gain', 'continuous', -24, 24, 0, 'dB', 'Output'),
  param('output_gain_db', 'Output Gain', 'continuous', -24, 24, 0, 'dB', 'Output'),
  param('bias', 'Bias', 'continuous', -1, 1, -0.15, '', 'Globals'),
  param('drive', 'Drive', 'continuous', 0, 1, 0.65, '', 'Globals'),
  param('headroom', 'Headroom', 'continuous', 0, 1, 0.7, '', 'Globals'),
  param('wow_flutter', 'Wow & Flutter', 'continuous', 0, 1, 0.3, '', 'Globals'),
  param('noise', 'Noise', 'continuous', 0, 1, 0.4, '', 'Globals'),
  param('crosstalk', 'Crosstalk', 'continuous', 0, 1, 0.2, '', 'Globals'),
  param('print_through', 'Print Through', 'continuous', 0, 1, 0.15, '', 'Globals'),
  param('dry_wet', 'Dry/Wet', 'continuous', 0, 1, 1, '', 'Output'),
  param('tape_speed', 'Tape Speed', 'choice', 0, 3, 2, '', 'Machine', 0),
  param('eq_standard', 'EQ Standard', 'choice', 0, 3, 0, '', 'Machine', 0),
  param('oversampling', 'Oversampling', 'choice', 0, 3, 3, '', 'Machine', 0),
];

const SLOT_NAMES: Record<string, string> = {
  chassis: 'Chassis', transport: 'Transport', preampIn: 'Input Preamp',
  eraseHead: 'Erase Head', recordHead: 'Record Head', tapeFormula: 'Tape Formula',
  capstan: 'Capstan', playHead: 'Play Head', preampOut: 'Output Preamp',
  meterBridge: 'Meter Bridge', knobSet: 'Knob Set',
};

for (const slot of SLOTS) {
  const ids = idsFor(slot);
  const index = Math.max(0, ids.indexOf(DEFAULTS[slot]));
  params.push(param(`component.${slot.toLowerCase()}`, `${SLOT_NAMES[slot]} Model`, 'choice', 0, ids.length - 1, index, '', 'Machine', 0));
}

const schema = {
  plugin: {
    id: 'custom-studio-tape',
    name: 'Custom Studio Tape',
    vendor: 'Overlay',
    version: '0.1.0',
    uniqueId: 0,
  },
  params,
  meters: [
    { id: 'vu.l', name: 'VU L', unit: 'VU', min: -20, max: 3 },
    { id: 'vu.r', name: 'VU R', unit: 'VU', min: -20, max: 3 },
    { id: 'peak.l', name: 'Peak L', unit: 'dB', min: -60, max: 0 },
    { id: 'peak.r', name: 'Peak R', unit: 'dB', min: -60, max: 0 },
  ],
};

// uniqueId comes from opk-new's name hash; keep the scaffold's value if present.
try {
  const existing = JSON.parse(readFileSync(join(PLUGIN, 'params.json'), 'utf8'));
  schema.plugin.uniqueId = existing.plugin.uniqueId;
  schema.plugin.version = existing.plugin.version;
} catch {
  // first generation
}

writeFileSync(join(PLUGIN, 'params.json'), `${JSON.stringify(schema, null, 2)}\n`);
console.log(`wrote params.json (${params.length} parameters)`);
