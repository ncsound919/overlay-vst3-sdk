#!/usr/bin/env bun
/**
 * Generates surface.json for Custom Studio Tape.
 *
 * The source React UI is a machine console: a component browser for the 11
 * swappable slots, transport/speed selectors, global character knobs, engine
 * switch and VU/peak meters. OPK's declarative surface has no dynamic browser,
 * so every slot becomes a select whose options are the catalogue's models, and
 * the remaining console controls map one-to-one to widgets.
 *
 *   bun plugins/custom-studio-tape/tools/gen-surface.ts
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';

const PLUGIN = resolve(import.meta.dir, '..');
const read = (name: string) => JSON.parse(readFileSync(join(PLUGIN, 'data', name), 'utf8'));
const catalog = read('catalog.json');
const formulas = read('tape_formulas.json');

const SLOTS: { slot: string; title: string; span: number }[] = [
  { slot: 'chassis', title: 'Chassis', span: 4 },
  { slot: 'transport', title: 'Transport', span: 4 },
  { slot: 'preampIn', title: 'Input Preamp', span: 4 },
  { slot: 'eraseHead', title: 'Erase Head', span: 4 },
  { slot: 'recordHead', title: 'Record Head', span: 4 },
  { slot: 'tapeFormula', title: 'Tape Formula', span: 4 },
  { slot: 'capstan', title: 'Capstan', span: 4 },
  { slot: 'playHead', title: 'Play Head', span: 4 },
  { slot: 'preampOut', title: 'Output Preamp', span: 4 },
  { slot: 'meterBridge', title: 'Meter Bridge', span: 4 },
  { slot: 'knobSet', title: 'Knob Set', span: 4 },
];

const labelsFor = (slot: string): string[] =>
  slot === 'tapeFormula'
    ? formulas.formulas.map((f: { manufacturer: string; model: string }) => `${f.manufacturer} ${f.model}`)
    : catalog.components[slot].map((c: { brand: string; model: string }) => `${c.brand} ${c.model}`);

const surface = {
  version: 'opk.ui/2',
  theme: 'tape',
  columns: 12,
  pages: [
    {
      id: 'machine',
      title: 'Machine',
      groups: [
        {
          title: 'Deck',
          span: 12,
          widgets: SLOTS.map(({ slot }) => ({
            kind: 'select',
            param: `component.${slot.toLowerCase()}`,
            options: labelsFor(slot),
          })),
        },
        {
          title: 'Transport',
          span: 6,
          widgets: [
            {
              kind: 'select',
              param: 'tape_speed',
              options: ['3.75 ips', '7.5 ips', '15 ips', '30 ips'],
            },
            { kind: 'select', param: 'eq_standard', options: ['NAB', 'IEC', 'CCIR', 'AES'] },
            { kind: 'select', param: 'oversampling', options: ['2x', '4x', '8x', '16x'] },
          ],
        },
        {
          title: 'Engine',
          span: 6,
          widgets: [
            { kind: 'select', param: 'engine', options: ['Modular', 'Neural Capture'] },
            { kind: 'select', param: 'neural_tape', options: ['Maxell 7.5', 'Scotch 3.75'] },
            { kind: 'toggle', param: 'bypass' },
            { kind: 'preset' },
          ],
        },
      ],
    },
    {
      id: 'character',
      title: 'Character',
      groups: [
        {
          title: 'Machine Character',
          span: 8,
          widgets: [
            { kind: 'knob', param: 'drive', size: 'lg' },
            { kind: 'knob', param: 'headroom' },
            { kind: 'knob', param: 'bias' },
            { kind: 'knob', param: 'wow_flutter' },
            { kind: 'knob', param: 'noise' },
            { kind: 'knob', param: 'crosstalk' },
            { kind: 'knob', param: 'print_through' },
          ],
        },
        {
          title: 'Output',
          span: 4,
          tone: 'inset',
          widgets: [
            { kind: 'knob', param: 'input_gain_db' },
            { kind: 'knob', param: 'output_gain_db' },
            { kind: 'knob', param: 'dry_wet' },
          ],
        },
      ],
    },
    {
      id: 'meters',
      title: 'Meters',
      groups: [
        {
          title: 'Bridge',
          span: 6,
          tone: 'inset',
          widgets: [
            { kind: 'meter', meter: 'vu.l' },
            { kind: 'meter', meter: 'vu.r' },
            { kind: 'meter', meter: 'peak.l' },
            { kind: 'meter', meter: 'peak.r' },
          ],
        },
        { title: 'Scope', span: 6, widgets: [{ kind: 'scope' }] },
        { title: 'Reproduce Response', span: 12, widgets: [{ kind: 'response' }] },
      ],
    },
  ],
};

writeFileSync(join(PLUGIN, 'surface.json'), `${JSON.stringify(surface, null, 2)}\n`);
console.log('wrote surface.json');
