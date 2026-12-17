#!/usr/bin/env bun
/**
 * Regenerates Overlay Space's merged parameter schema and split surface from
 * the Overlay Reverb and Overlay Delay sources, then re-applies the Space-only
 * extensions (reverb character / IR shaping, delay character styles).
 *
 *   bun tools/merge-surfaces.ts   (from plugins/overlay-space)
 *
 * Run opk-codegen afterwards to refresh the generated header/TS/docs.
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';

const pluginDir = resolve(import.meta.dir, '..');
const pluginsRoot = resolve(pluginDir, '..');

const readJson = (p) => JSON.parse(readFileSync(p, 'utf8'));

const sections = [
  { prefix: 'rv_', label: 'Reverb', dir: resolve(pluginsRoot, 'overlay-reverb') },
  { prefix: 'dl_', label: 'Delay', dir: resolve(pluginsRoot, 'overlay-delay') },
];

// Space-only controls appended to each engine's pinned parameter surface.
const extensions = {
  rv_: [
    { id: 'character', name: 'Character', unit: '', kind: 'choice', min: 0, max: 5, default: 3, smoothMs: 0, ui: { control: 'choice', group: 'Reverb Character' } },
    { id: 'mod_shape', name: 'Mod Shape', unit: '', kind: 'choice', min: 0, max: 2, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Reverb Character' } },
    { id: 'ir_attack', name: 'IR Attack', unit: 'ms', kind: 'continuous', min: 0, max: 200, default: 0, smoothMs: 20, ui: { control: 'knob', group: 'Reverb IR Shape' } },
    { id: 'ir_decay', name: 'IR Decay', unit: '%', kind: 'continuous', min: 0, max: 100, default: 50, smoothMs: 20, ui: { control: 'knob', group: 'Reverb IR Shape' } },
    { id: 'ir_balance', name: 'IR Early / Late', unit: '', kind: 'continuous', min: -100, max: 100, default: 0, smoothMs: 20, ui: { control: 'knob', group: 'Reverb IR Shape' } },
  ],
  dl_: [
    { id: 'char_style', name: 'Character Style', unit: '', kind: 'choice', min: 0, max: 7, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Character' } },
    { id: 'tweak1', name: 'Tweak 1', unit: '%', kind: 'continuous', min: 0, max: 100, default: 50, smoothMs: 20, ui: { control: 'knob', group: 'Delay Character' } },
    { id: 'tweak2', name: 'Tweak 2', unit: '%', kind: 'continuous', min: 0, max: 100, default: 50, smoothMs: 20, ui: { control: 'knob', group: 'Delay Character' } },
    // Modulation matrix: two LFOs into four source -> target slots.
    { id: 'lfo1_rate', name: 'LFO 1 Rate', unit: 'Hz', kind: 'continuous', min: 0.01, max: 20, default: 0.5, smoothMs: 20, ui: { control: 'knob', group: 'Delay Modulation' } },
    { id: 'lfo1_shape', name: 'LFO 1 Shape', unit: '', kind: 'choice', min: 0, max: 5, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Modulation' } },
    { id: 'lfo2_rate', name: 'LFO 2 Rate', unit: 'Hz', kind: 'continuous', min: 0.01, max: 20, default: 1.2, smoothMs: 20, ui: { control: 'knob', group: 'Delay Modulation' } },
    { id: 'lfo2_shape', name: 'LFO 2 Shape', unit: '', kind: 'choice', min: 0, max: 5, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Modulation' } },
    { id: 'mod1_source', name: 'Mod 1 Source', unit: '', kind: 'choice', min: 0, max: 2, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Mod Matrix' } },
    { id: 'mod1_target', name: 'Mod 1 Target', unit: '', kind: 'choice', min: 0, max: 6, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Mod Matrix' } },
    { id: 'mod1_amount', name: 'Mod 1 Amount', unit: '%', kind: 'continuous', min: -100, max: 100, default: 0, smoothMs: 20, ui: { control: 'knob', group: 'Delay Mod Matrix' } },
    { id: 'mod2_source', name: 'Mod 2 Source', unit: '', kind: 'choice', min: 0, max: 2, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Mod Matrix' } },
    { id: 'mod2_target', name: 'Mod 2 Target', unit: '', kind: 'choice', min: 0, max: 6, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Mod Matrix' } },
    { id: 'mod2_amount', name: 'Mod 2 Amount', unit: '%', kind: 'continuous', min: -100, max: 100, default: 0, smoothMs: 20, ui: { control: 'knob', group: 'Delay Mod Matrix' } },
    { id: 'mod3_source', name: 'Mod 3 Source', unit: '', kind: 'choice', min: 0, max: 2, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Mod Matrix' } },
    { id: 'mod3_target', name: 'Mod 3 Target', unit: '', kind: 'choice', min: 0, max: 6, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Mod Matrix' } },
    { id: 'mod3_amount', name: 'Mod 3 Amount', unit: '%', kind: 'continuous', min: -100, max: 100, default: 0, smoothMs: 20, ui: { control: 'knob', group: 'Delay Mod Matrix' } },
    { id: 'mod4_source', name: 'Mod 4 Source', unit: '', kind: 'choice', min: 0, max: 2, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Mod Matrix' } },
    { id: 'mod4_target', name: 'Mod 4 Target', unit: '', kind: 'choice', min: 0, max: 6, default: 0, smoothMs: 0, ui: { control: 'choice', group: 'Delay Mod Matrix' } },
    { id: 'mod4_amount', name: 'Mod 4 Amount', unit: '%', kind: 'continuous', min: -100, max: 100, default: 0, smoothMs: 20, ui: { control: 'knob', group: 'Delay Mod Matrix' } },
  ],
};

// The Space surface renders these choice params with their labels.
const extraWidgetOptions = {
  rv_character: ['Vintage', '70s', '80s', 'Modern', 'Dirty', 'Lo-Fi'],
  rv_mod_shape: ['Sine', 'Random', 'Chorus'],
  dl_char_style: ['Clean', 'Studio Tape', 'Analog', 'BBD', 'Digital', 'Tube', 'Telephone', 'Dirty'],
  dl_lfo1_shape: ['Sine', 'Triangle', 'Saw Up', 'Saw Down', 'Square', 'Random'],
  dl_lfo2_shape: ['Sine', 'Triangle', 'Saw Up', 'Saw Down', 'Square', 'Random'],
};
for (let slot = 1; slot <= 4; ++slot) {
  extraWidgetOptions[`dl_mod${slot}_source`] = ['Off', 'LFO 1', 'LFO 2'];
  extraWidgetOptions[`dl_mod${slot}_target`] = [
    'None', 'Time', 'Feedback', 'Low Cut', 'High Cut', 'Diffusion', 'Mix',
  ];
}

const convertParam = (spec, prefix, label) => {
  const out = { ...spec };
  out.id = prefix + spec.id;
  out.name = `${label} ${spec.name}`;
  out.ui = { ...(spec.ui ?? {}), group: `${label} ${spec.ui?.group ?? 'Controls'}` };
  return out;
};

const params = [];
const meters = [];
for (const section of sections) {
  const schema = readJson(resolve(section.dir, 'params.json'));
  for (const p of schema.params) params.push(convertParam(p, section.prefix, section.label));
  for (const m of schema.meters ?? []) {
    meters.push({ ...m, id: section.prefix + m.id, name: `${section.label} ${m.name}` });
  }
  for (const p of extensions[section.prefix] ?? []) {
    params.push(convertParam(p, section.prefix, section.label));
  }
}

// Overlay Space defaults to the FDN algorithm: it benchmarks at roughly two
// thirds of Pro-R's CPU, while convolution costs about 1.6x.
const algorithmParam = params.find((p) => p.id === 'rv_algorithm');
if (algorithmParam) algorithmParam.default = 1;

const mergedSchema = {
  plugin: {
    id: 'overlay-space',
    name: 'Overlay Space',
    vendor: 'Overlay',
    version: '0.1.0',
    uniqueId: 1282365571,
  },
  params,
  meters,
};
writeFileSync(resolve(pluginDir, 'params.json'), JSON.stringify(mergedSchema, null, 2) + '\n');

const convertWidget = (widget, prefix) => {
  const out = { ...widget };
  if (out.param) out.param = prefix + out.param;
  if (out.paramY) out.paramY = prefix + out.paramY;
  if (out.meter) out.meter = prefix + out.meter;
  return out;
};

const groupsFor = (section) => {
  const surface = readJson(resolve(section.dir, 'surface.json'));
  const groups = [];
  for (const page of surface.pages) {
    for (const group of page.groups) {
      // Skip pure visualiser groups: Overlay Space has its own analysis page.
      const hasControl = group.widgets.some((w) => w.param || w.paramY || w.meter || w.action);
      if (!hasControl) continue;
      groups.push({
        title: `${section.label} ${page.id === 'main' ? '' : `${page.title} `}${group.title}`.trim(),
        span: 6,
        ...(group.tone ? { tone: group.tone } : {}),
        widgets: group.widgets.map((w) => convertWidget(w, section.prefix)),
      });
    }
  }
  return groups;
};

const widgetFor = (param) => {
  const options = extraWidgetOptions[param.id];
  if (param.ui?.control === 'choice') return { kind: 'select', param: param.id, options: options ?? [] };
  if (param.ui?.control === 'toggle') return { kind: 'toggle', param: param.id };
  return { kind: 'knob', param: param.id };
};

const rvGroups = groupsFor(sections[0]);
const dlGroups = groupsFor(sections[1]);

for (const [prefix, groups] of [['rv_', rvGroups], ['dl_', dlGroups]]) {
  const extra = extensions[prefix] ?? [];
  if (extra.length === 0) continue;
  const titles = [...new Set(extra.map((e) => e.ui.group))];
  for (const title of titles) {
    groups.push({
      title,
      span: 6,
      widgets: extra.filter((e) => e.ui.group === title).map((e) =>
        widgetFor({ ...e, id: prefix + e.id }),
      ),
    });
  }
}

// The source delay surface omits these five engine controls; expose them so
// every merged parameter has a control.
dlGroups.push({
  title: 'Delay Diffusion & Duck',
  span: 6,
  widgets: [
    { kind: 'knob', param: 'dl_diffusion' },
    { kind: 'knob', param: 'dl_diffusion_size' },
    { kind: 'knob', param: 'dl_duck' },
    { kind: 'knob', param: 'dl_duck_threshold' },
    { kind: 'knob', param: 'dl_duck_release' },
  ],
});

const interleaved = [];
for (let i = 0; i < Math.max(rvGroups.length, dlGroups.length); ++i) {
  if (i < rvGroups.length) interleaved.push(rvGroups[i]);
  if (i < dlGroups.length) interleaved.push(dlGroups[i]);
}

const surface = {
  version: 'opk.ui/2',
  theme: 'rack',
  columns: 12,
  pages: [
    { id: 'split', title: 'Reverb | Delay', groups: interleaved },
    {
      id: 'analysis',
      title: 'Analysis',
      groups: [
        { title: 'Waveform', span: 5, widgets: [{ kind: 'scope' }] },
        { title: 'Spectrum', span: 4, widgets: [{ kind: 'spectrum' }] },
        { title: 'Stereo', span: 3, widgets: [{ kind: 'stereo' }] },
      ],
    },
  ],
};
writeFileSync(resolve(pluginDir, 'surface.json'), JSON.stringify(surface, null, 2) + '\n');

console.log(`params: ${params.length}, meters: ${meters.length}, groups: ${interleaved.length}`);
