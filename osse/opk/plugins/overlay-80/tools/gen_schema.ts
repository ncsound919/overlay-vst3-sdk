#!/usr/bin/env bun
/**
 * Regenerates params.json and surface.json for the Overlay 80 port from the
 * parameter table mirrored out of the source plugin's Params.cpp
 * (overlay80::params::createLayout) and the React UI page structure
 * (src/App.tsx tabs: synths / fx / combinator / automation).
 *
 *   bun plugins/overlay-80/tools/gen_schema.ts
 *
 * The emitted files are committed; this script only exists so a parameter
 * change can be re-expressed in one place instead of editing 389 JSON blocks.
 */
import { writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';

type Kind = 'continuous' | 'bool' | 'choice' | 'int';
type Control = 'knob' | 'slider' | 'toggle' | 'choice';

interface Param {
  id: string;
  name: string;
  unit?: string;
  kind?: Kind;
  min: number;
  max: number;
  def: number;
  options?: string[];
  group: string;
  control?: Control;
  smoothMs?: number;
  skew?: number;
}

const params: Param[] = [];
const seen = new Set<string>();

function add(p: Param) {
  const id = p.id.toLowerCase();
  if (seen.has(id)) throw new Error(`duplicate id ${id}`);
  seen.add(id);
  const kind = p.kind ?? 'continuous';
  const control: Control =
    p.control ?? (kind === 'bool' ? 'toggle' : kind === 'choice' ? 'choice' : 'knob');
  params.push({
    ...p,
    id,
    kind,
    control,
    unit: p.unit ?? '',
    smoothMs: p.smoothMs ?? (kind === 'continuous' || kind === 'int' ? 20 : 0),
  });
}

const percent = (id: string, name: string, def: number, group: string, extra: Partial<Param> = {}) =>
  add({ id, name, min: 0, max: 100, def, group, ...extra });

const ranged = (id: string, name: string, min: number, max: number, def: number, group: string, extra: Partial<Param> = {}) =>
  add({ id, name, min, max, def, group, ...extra });

const select = (id: string, name: string, options: string[], def: number, group: string) =>
  add({ id, name, kind: 'choice', min: 0, max: options.length - 1, def, options, group });

const toggle = (id: string, name: string, def: boolean, group: string) =>
  add({ id, name, kind: 'bool', min: 0, max: 1, def: def ? 1 : 0, group });

// ------------------------------------------------------------------- master
percent('master.volume', 'Master Volume', 78, 'Master');
percent('master.transpose', 'Master Transpose', 50, 'Master');
percent('master.pitch', 'Master Pitch', 50, 'Master');
select('master.voicemode', 'Voice Mode', ['POLY', 'MONO', 'UNISON'], 0, 'Master');
percent('morph.x', 'Morph X', 50, 'Morph');
percent('morph.y', 'Morph Y', 50, 'Morph');

// ------------------------------------------------------------------- macros
for (let i = 1; i <= 4; ++i) percent(`macro.macro${i}`, `MACRO${i} Value`, 0, 'Macros');

// --------------------------------------------------------------- mod sources
for (const lfo of ['lfo1', 'lfo2']) {
  const label = lfo.toUpperCase();
  select(`mod.${lfo}.shape`, `${label} Shape`, ['Sine', 'Tri', 'Saw', 'Square', 'S&H'], 0, 'Modulation');
  percent(`mod.${lfo}.rate`, `${label} Rate`, 40, 'Modulation');
  toggle(`mod.${lfo}.sync`, `${label} Sync`, false, 'Modulation');
  percent(`mod.${lfo}.phase`, `${label} Phase`, 0, 'Modulation');
}

// -------------------------------------------------------------- synth layers
const waveforms = ['Saw', 'Pulse', 'Triangle', 'Sine', 'Wavetable', 'String', 'Grain'];
const filterTypes = ['LP24', 'LP12', 'BP12', 'HP12'];
const arpModes = ['UP', 'DOWN', 'UP/DN', 'RANDOM', 'CHORD', 'CUSTOM'];
const arpRateDivs = ['1/4', '1/8', '1/8T', '1/16', '1/32'];

for (const layer of ['A', 'B', 'C', 'D']) {
  const L = layer.toLowerCase();
  const group = `Layer ${layer}`;
  const key = (field: string) => `synth.${L}.${field}`;

  toggle(key('enabled'), `${group} Enabled`, true, group);
  toggle(key('solo'), `${group} Solo`, false, group);
  toggle(key('mute'), `${group} Mute`, false, group);
  select(key('waveform'), `${group} Waveform`, waveforms, 0, group);
  ranged(key('octave'), `${group} Octave`, -2, 2, 0, group);
  percent(key('detune'), `${group} Detune`, 20, group);
  percent(key('suborindex'), `${group} Sub/Index`, 30, group);
  percent(key('shapeorfold'), `${group} Shape/Fold`, 50, group);
  select(key('filtertype'), `${group} Filter Type`, filterTypes, 0, group);
  percent(key('cutoff'), `${group} Cutoff`, 70, group);
  percent(key('resonance'), `${group} Resonance`, 20, group);
  percent(key('envamount'), `${group} Env Amount`, 50, group);
  percent(key('drive'), `${group} Drive`, 20, group);
  percent(key('attack'), `${group} Attack`, 5, group);
  percent(key('decay'), `${group} Decay`, 40, group);
  percent(key('sustain'), `${group} Sustain`, 70, group);
  percent(key('release'), `${group} Release`, 40, group);
  percent(key('level'), `${group} Level`, 75, group);
  percent(key('pan'), `${group} Pan`, 50, group);
  percent(key('fxsend'), `${group} FX Send`, 50, group);
  ranged(key('keylow'), `${group} Key Low`, 24, 108, 24, group);
  ranged(key('keyhigh'), `${group} Key High`, 24, 108, 108, group);
  percent(key('glide'), `${group} Glide`, 0, group);

  const arpGroup = `Layer ${layer} Arp`;
  toggle(key('arp.enabled'), `${group} Arp Enabled`, false, arpGroup);
  select(key('arp.mode'), `${group} Arp Mode`, arpModes, 0, arpGroup);
  select(key('arp.ratediv'), `${group} Arp Rate`, arpRateDivs, 3, arpGroup);
  ranged(key('arp.octaves'), `${group} Arp Octaves`, 1, 4, 1, arpGroup);
  percent(key('arp.gate'), `${group} Arp Gate`, 60, arpGroup);
  percent(key('arp.swing'), `${group} Arp Swing`, 0, arpGroup);
  ranged(key('arp.stepcount'), `${group} Arp Steps`, 4, 16, 16, arpGroup);
}

// Layer B wavetable ROM selector.
select('synth.b.wtbank', 'Layer B Wavetable Bank', ['ANLG', 'FORM', 'GLAS', 'DIGI'], 2, 'Layer B');

// CS-80 voice circuit trims (layer A).
percent('synth.a.pwmrate', 'CS-80 PWM Speed', 20, 'Layer A');
percent('synth.a.pwmdepth', 'CS-80 PWM Depth', 30, 'Layer A');
percent('synth.a.ringmod', 'CS-80 Ring Mod', 0, 'Layer A');
percent('synth.a.ringmodfreq', 'CS-80 Ring Mod Freq', 40, 'Layer A');
percent('synth.a.ringmoddecay', 'CS-80 Ring Mod Decay', 50, 'Layer A');
percent('synth.a.keytrack', 'CS-80 Key Track', 35, 'Layer A');
percent('synth.a.pitchenv', 'CS-80 Pitch Env', 0, 'Layer A');

// ATHENA (layer B) voice trims.
percent('synth.b.keytrack', 'ATHENA Key Track', 50, 'Layer B');
percent('synth.b.veltocutoff', 'ATHENA Velocity>Cutoff', 30, 'Layer B');

// NYX granular engine controls (layer D).
percent('synth.d.grainsize', 'NYX Grain Size', 50, 'Layer D');
percent('synth.d.spray', 'NYX Grain Spray', 20, 'Layer D');
percent('synth.d.reverse', 'NYX Grain Reverse', 0, 'Layer D');
select('synth.d.grainwindow', 'NYX Grain Window', ['Hann', 'Tukey', 'Triangle', 'Expo', 'Rect'], 0, 'Layer D');
percent('synth.d.pitchjitter', 'NYX Pitch Jitter', 8, 'Layer D');
percent('synth.d.width', 'NYX Grain Width', 70, 'Layer D');
percent('synth.d.scan', 'NYX Position Scan', 20, 'Layer D');
percent('synth.d.probability', 'NYX Grain Probability', 100, 'Layer D');
toggle('synth.d.freeze', 'NYX Freeze', false, 'Layer D');

// ------------------------------------------------------------------ FX rack
interface FxUnit {
  id: string;
  name: string;
  fields: Param[];
}
const fxUnits: FxUnit[] = [];

function fxUnit(id: string, name: string, fields: (group: string) => Param[]) {
  const group = name;
  toggle(`fx.${id}.enabled`, `${name} Enabled`, false, group);
  for (const bus of ['A', 'B', 'C', 'D'])
    toggle(`fx.${id}.routeto.${bus.toLowerCase()}`, `${name} Route ${bus}`, true, group);
  fxUnits.push({ id, name, fields: fields(group) });
}

const fxPercent = (group: string, id: string, name: string, def: number) =>
  percent(`fx.${id}`, name, def, group);

fxUnit('chorus', 'Harmonia Chorus', (g) => [
  select('fx.chorus.mode', 'Chorus Mode', ['I', 'II', 'I+II', 'JUNO'], 0, g),
  fxPercent(g, 'chorus.rate', 'Chorus Rate', 40),
  fxPercent(g, 'chorus.depth', 'Chorus Depth', 50),
  fxPercent(g, 'chorus.spread', 'Chorus Spread', 60),
  fxPercent(g, 'chorus.mix', 'Chorus Mix', 50),
  fxPercent(g, 'chorus.feedback', 'Chorus Feedback', 10),
  fxPercent(g, 'chorus.width', 'Chorus Width', 50),
]);

fxUnit('phaser', 'Iris Phaser', (g) => [
  select('fx.phaser.stages', 'Phaser Stages', ['4', '8', '12'], 1, g),
  fxPercent(g, 'phaser.rate', 'Phaser Rate', 30),
  fxPercent(g, 'phaser.depth', 'Phaser Depth', 60),
  fxPercent(g, 'phaser.feedback', 'Phaser Feedback', 40),
  fxPercent(g, 'phaser.center', 'Phaser Center', 50),
  fxPercent(g, 'phaser.mix', 'Phaser Mix', 50),
]);

fxUnit('flanger', 'Aura Flanger', (g) => [
  select('fx.flanger.polarity', 'Flanger Polarity', ['POS', 'TZF', 'NEG'], 1, g),
  fxPercent(g, 'flanger.rate', 'Flanger Rate', 25),
  fxPercent(g, 'flanger.depth', 'Flanger Depth', 50),
  fxPercent(g, 'flanger.manual', 'Flanger Manual', 50),
  fxPercent(g, 'flanger.resonance', 'Flanger Resonance', 40),
  fxPercent(g, 'flanger.mix', 'Flanger Mix', 50),
]);

fxUnit('tape', 'Hestia Tape', (g) => [
  fxPercent(g, 'tape.drive', 'Tape Drive', 30),
  fxPercent(g, 'tape.bias', 'Tape Bias', 50),
  fxPercent(g, 'tape.tone', 'Tape Tone', 50),
  fxPercent(g, 'tape.flutter', 'Tape Flutter', 20),
  fxPercent(g, 'tape.output', 'Tape Output', 60),
  fxPercent(g, 'tape.h2', 'Tape 2nd Harmonic', 0),
  fxPercent(g, 'tape.h3', 'Tape 3rd Harmonic', 0),
  fxPercent(g, 'tape.wow', 'Tape Wow', 20),
  fxPercent(g, 'tape.wowrate', 'Tape Wow Rate', 30),
  fxPercent(g, 'tape.flutterrate', 'Tape Flutter Rate', 40),
  fxPercent(g, 'tape.wear', 'Tape Wear', 10),
  fxPercent(g, 'tape.noise', 'Tape Noise', 8),
  fxPercent(g, 'tape.width', 'Tape Width', 50),
  fxPercent(g, 'tape.speed', 'Tape Speed', 50),
  fxPercent(g, 'tape.stop', 'Tape Stop', 0),
  select('fx.tape.emphasis', 'Tape Emphasis', ['OFF', 'NAB', 'IEC'], 0, g),
]);

fxUnit('drift', 'Clio Drift', (g) => [
  fxPercent(g, 'drift.rate', 'Drift Rate', 20),
  fxPercent(g, 'drift.wobble', 'Drift Wobble', 30),
  fxPercent(g, 'drift.stereo', 'Drift Stereo', 50),
  fxPercent(g, 'drift.age', 'Drift Age', 10),
  fxPercent(g, 'drift.mix', 'Drift Mix', 30),
]);

fxUnit('delay', 'Echo Delay', (g) => [
  toggle('fx.delay.sync', 'Delay Sync', true, g),
  fxPercent(g, 'delay.time', 'Delay Time', 40),
  fxPercent(g, 'delay.feedback', 'Delay Feedback', 35),
  fxPercent(g, 'delay.hicut', 'Delay Hi Cut', 60),
  fxPercent(g, 'delay.width', 'Delay Width', 80),
  fxPercent(g, 'delay.mix', 'Delay Mix', 25),
  fxPercent(g, 'delay.duck', 'Delay Ducking', 0),
  toggle('fx.delay.pingpong', 'Delay Ping Pong', false, g),
  fxPercent(g, 'delay.fblow', 'Delay Feedback Low Cut', 0),
  fxPercent(g, 'delay.fbhigh', 'Delay Feedback High Cut', 100),
  fxPercent(g, 'delay.modrate', 'Delay Mod Rate', 20),
  fxPercent(g, 'delay.moddepth', 'Delay Mod Depth', 20),
  fxPercent(g, 'delay.output', 'Delay Output', 50),
]);

fxUnit('reverse', 'Nyx Reverse', (g) => [
  select('fx.reverse.windowsize', 'Reverse Window', ['1/4', '1/2', '1 BAR'], 0, g),
  fxPercent(g, 'reverse.window', 'Reverse Position', 50),
  fxPercent(g, 'reverse.smooth', 'Reverse Smooth', 40),
  fxPercent(g, 'reverse.pitch', 'Reverse Pitch', 50),
  fxPercent(g, 'reverse.feedback', 'Reverse Feedback', 30),
  fxPercent(g, 'reverse.mix', 'Reverse Mix', 30),
]);

fxUnit('glitch', 'Eris Glitch', (g) => [
  select('fx.glitch.mode', 'Glitch Mode', ['RPT', 'SLICE', 'BIT'], 0, g),
  fxPercent(g, 'glitch.prob', 'Glitch Probability', 25),
  fxPercent(g, 'glitch.division', 'Glitch Division', 40),
  fxPercent(g, 'glitch.crush', 'Glitch Crush', 30),
  fxPercent(g, 'glitch.stutter', 'Glitch Stutter', 40),
  fxPercent(g, 'glitch.mix', 'Glitch Mix', 25),
]);

fxUnit('reverb', 'Selene Reverb', (g) => [
  select('fx.reverb.mode', 'Reverb Mode', ['PLATE', 'HALL', 'SHIMMER'], 1, g),
  select('fx.reverb.platemodel', 'Plate Model', ['Punchy', 'Classic EMT', 'Modern'], 1, g),
  fxPercent(g, 'reverb.predelay', 'Reverb Pre Delay', 15),
  fxPercent(g, 'reverb.decay', 'Reverb Decay', 50),
  fxPercent(g, 'reverb.size', 'Reverb Size', 60),
  fxPercent(g, 'reverb.damping', 'Reverb Damping', 50),
  fxPercent(g, 'reverb.mix', 'Reverb Mix', 30),
  fxPercent(g, 'reverb.drive', 'Reverb Drive', 0),
  fxPercent(g, 'reverb.lowcut', 'Reverb Low Cut', 0),
  fxPercent(g, 'reverb.highcut', 'Reverb High Cut', 100),
  fxPercent(g, 'reverb.tilt', 'Reverb Tilt', 50),
  fxPercent(g, 'reverb.width', 'Reverb Width', 50),
  fxPercent(g, 'reverb.modrate', 'Reverb Mod Rate', 30),
  fxPercent(g, 'reverb.moddepth', 'Reverb Mod Depth', 50),
  fxPercent(g, 'reverb.output', 'Reverb Output', 50),
  toggle('fx.reverb.modpost', 'Reverb Mod Post', true, g),
  toggle('fx.reverb.eqon', 'Reverb EQ On', true, g),
  fxPercent(g, 'reverb.eqlowfreq', 'Reverb EQ Low Freq', 35),
  fxPercent(g, 'reverb.eqhighfreq', 'Reverb EQ High Freq', 72),
  fxPercent(g, 'reverb.eqlowgain', 'Reverb EQ Low Gain', 50),
  fxPercent(g, 'reverb.eqhighgain', 'Reverb EQ High Gain', 50),
]);

fxUnit('filter', 'Demeter Filter', (g) => [
  select('fx.filter.type', 'FX Filter Type', ['LP24', 'LP12', 'BP12', 'HP24', 'NOTCH', 'FORMANT', 'MOOG', 'M12'], 0, g),
  fxPercent(g, 'filter.cutoff', 'FX Filter Cutoff', 70),
  fxPercent(g, 'filter.resonance', 'FX Filter Resonance', 20),
  fxPercent(g, 'filter.drive', 'FX Filter Drive', 20),
  fxPercent(g, 'filter.envfollow', 'FX Filter Env Follow', 0),
  fxPercent(g, 'filter.mix', 'FX Filter Mix', 100),
  fxPercent(g, 'filter.h2', 'FX Filter 2nd Harmonic', 0),
  fxPercent(g, 'filter.h3', 'FX Filter 3rd Harmonic', 0),
  select('fx.filter.lfoshape', 'Filter LFO Shape', ['SINE', 'TRI', 'SAW', 'SQUARE', 'S&H'], 0, g),
  fxPercent(g, 'filter.lforate', 'Filter LFO Rate', 30),
  fxPercent(g, 'filter.lfocutoff', 'Filter LFO Cutoff Amount', 50),
  fxPercent(g, 'filter.lforeso', 'Filter LFO Resonance Amount', 50),
  ranged('fx.filter.seqsteps', 'Filter Seq Steps', 1, 16, 16, g),
  fxPercent(g, 'filter.seqrate', 'Filter Seq Rate', 50),
  fxPercent(g, 'filter.seqsmooth', 'Filter Seq Smooth', 20),
  fxPercent(g, 'filter.seqcutoff', 'Filter Seq Cutoff Amount', 0),
  ...Array.from({ length: 16 }, (_, i) =>
    fxPercent(g, `filter.seqstep${i + 1}`, `Filter Seq Step ${i + 1}`, 50)),
]);

fxUnit('eq', 'Rhea EQ', (g) => [
  select('fx.eq.character', 'EQ Character', ['CONSOLE', 'TUBE', 'SURGICAL'], 0, g),
  fxPercent(g, 'eq.lowgain', 'EQ Low Gain', 50),
  fxPercent(g, 'eq.lowmidgain', 'EQ Low Mid Gain', 50),
  fxPercent(g, 'eq.highmidfreq', 'EQ High Mid Freq', 50),
  fxPercent(g, 'eq.highmidgain', 'EQ High Mid Gain', 50),
  fxPercent(g, 'eq.highgain', 'EQ High Gain', 50),
  fxPercent(g, 'eq.output', 'EQ Output', 50),
  fxPercent(g, 'eq.h2', 'EQ 2nd Harmonic', 0),
  fxPercent(g, 'eq.h3', 'EQ 3rd Harmonic', 0),
  fxPercent(g, 'eq.lowfreq', 'EQ Low Freq', 30),
  fxPercent(g, 'eq.lowmidfreq', 'EQ Low Mid Freq', 30),
  fxPercent(g, 'eq.highfreq', 'EQ High Freq', 50),
  fxPercent(g, 'eq.lowq', 'EQ Low Q', 30),
  fxPercent(g, 'eq.lowmidq', 'EQ Low Mid Q', 30),
  fxPercent(g, 'eq.highmidq', 'EQ High Mid Q', 30),
  fxPercent(g, 'eq.highq', 'EQ High Q', 30),
  toggle('fx.eq.hpfon', 'EQ HPF On', false, g),
  fxPercent(g, 'eq.hpffreq', 'EQ HPF Freq', 20),
  toggle('fx.eq.lpfon', 'EQ LPF On', false, g),
  fxPercent(g, 'eq.lpffreq', 'EQ LPF Freq', 80),
  toggle('fx.eq.msmode', 'EQ Mid/Side', false, g),
  select('fx.eq.lowshape', 'EQ Low Shape', ['PEAK', 'SHELF'], 1, g),
  select('fx.eq.lowmidshape', 'EQ Low Mid Shape', ['PEAK', 'SHELF'], 0, g),
  select('fx.eq.highmidshape', 'EQ High Mid Shape', ['PEAK', 'SHELF'], 0, g),
  select('fx.eq.highshape', 'EQ High Shape', ['PEAK', 'SHELF'], 1, g),
  fxPercent(g, 'eq.band5freq', 'EQ Band 5 Freq', 40),
  fxPercent(g, 'eq.band5gain', 'EQ Band 5 Gain', 50),
  fxPercent(g, 'eq.band5q', 'EQ Band 5 Q', 30),
  fxPercent(g, 'eq.band6freq', 'EQ Band 6 Freq', 60),
  fxPercent(g, 'eq.band6gain', 'EQ Band 6 Gain', 50),
  fxPercent(g, 'eq.band6q', 'EQ Band 6 Q', 30),
]);

fxUnit('compressor', 'Ares Compressor', (g) => [
  fxPercent(g, 'compressor.threshold', 'Comp Threshold', 70),
  fxPercent(g, 'compressor.ratio', 'Comp Ratio', 30),
  fxPercent(g, 'compressor.attack', 'Comp Attack', 20),
  fxPercent(g, 'compressor.release', 'Comp Release', 40),
  fxPercent(g, 'compressor.makeup', 'Comp Makeup', 50),
  fxPercent(g, 'compressor.schpf', 'Comp Sidechain HPF', 0),
  fxPercent(g, 'compressor.mix', 'Comp Mix', 100),
  fxPercent(g, 'compressor.knee', 'Comp Knee', 25),
]);

// ------------------------------------------------------------- C++ id enum
// Dense enum in schema order: the value is the ParamIndex the registry
// assigns, so the audio path can index its atomic array by name.
const enumName = (id: string) =>
  'k' +
  id
    .split(/[^a-zA-Z0-9]+/)
    .filter(Boolean)
    .map((part) => part[0].toUpperCase() + part.slice(1))
    .join('');

const enumLines = [
  '#pragma once',
  '',
  '// Generated by plugins/overlay-80/tools/gen_schema.ts from params.json. Do not edit.',
  '',
  'namespace opk::plugins::ov80 {',
  '',
  'enum Param : int {',
  ...params.map((p, i) => `    ${enumName(p.id)} = ${i},`),
  '    kNumParams,',
  '};',
  '',
  '} // namespace opk::plugins::ov80',
  '',
];

// ------------------------------------------------------------------ output
const pluginDir = resolve(import.meta.dir, '..');
writeFileSync(join(pluginDir, 'src', 'Overlay80ParamIds.generated.h'), enumLines.join('\n'));
const schema = {
  plugin: {
    id: 'overlay-80',
    name: 'Overlay 80',
    vendor: 'Overlay',
    version: '0.1.0',
    uniqueId: 248892810,
  },
  params: params.map((p) => {
    const entry: Record<string, unknown> = {
      id: p.id,
      name: p.name,
      unit: p.unit,
      kind: p.kind,
      min: p.min,
      max: p.max,
      default: p.def,
      smoothMs: p.smoothMs,
      ui: { control: p.control, group: p.group },
    };
    if (p.skew !== undefined) entry.skew = p.skew;
    if (p.options) entry.options = p.options;
    return entry;
  }),
  meters: [
    { id: 'out.l', name: 'Output L', unit: 'dB', min: -60, max: 6 },
    { id: 'out.r', name: 'Output R', unit: 'dB', min: -60, max: 6 },
  ],
};

writeFileSync(join(pluginDir, 'params.json'), JSON.stringify(schema, null, 2) + '\n');

// ------------------------------------------------------------------ surface
// Mirrors the WebUI tab structure: SYNTHS (four layer strips + arps), FX (one
// group per unit), COMBINATOR (mixer, master, morph, macros), AUTOMATION
// (LFO sources). Every parameter is bound exactly once.
type Widget = Record<string, unknown>;
interface Group {
  title: string;
  span?: number;
  tone?: 'panel' | 'inset';
  widgets: Widget[];
}
interface Page {
  id: string;
  title: string;
  groups: Group[];
}

const byId = new Map(params.map((p) => [p.id, p]));
const widgetFor = (id: string): Widget => {
  const p = byId.get(id);
  if (!p) throw new Error(`unknown param ${id}`);
  switch (p.control) {
    case 'toggle':
      return { kind: 'toggle', param: p.id };
    case 'choice':
      return { kind: 'segmented', param: p.id, options: p.options };
    default:
      return { kind: 'knob', param: p.id };
  }
};

const pages: Page[] = [];

// SYNTHS: one group per layer with the shared controls, then arp and the
// engine-specific trims.
const layerOrder = ['a', 'b', 'c', 'd'];
for (const L of layerOrder) {
  const up = L.toUpperCase();
  const base = params.filter((p) => p.id.startsWith(`synth.${L}.`) && !p.id.includes('.arp.'));
  const arp = params.filter((p) => p.id.startsWith(`synth.${L}.arp.`));
  const groups: Group[] = [
    {
      title: `Layer ${up}`,
      span: 6,
      widgets: base.map((p) => widgetFor(p.id)),
    },
  ];
  if (arp.length)
    groups.push({ title: `Layer ${up} Arp`, span: 6, tone: 'inset', widgets: arp.map((p) => widgetFor(p.id)) });
  pages.push({ id: `synth-${L}`, title: `Synth ${up}`, groups });
}

// FX: one page per unit keeps the rack navigable; enable/route first.
for (const unit of fxUnits) {
  const all = params.filter((p) => p.id.startsWith(`fx.${unit.id}.`));
  pages.push({
    id: `fx-${unit.id}`,
    title: unit.name,
    groups: [
      {
        title: unit.name,
        span: 12,
        widgets: all.map((p) => widgetFor(p.id)),
      },
    ],
  });
}

// COMBINATOR: master, morph, macros, per-layer mixer.
pages.push({
  id: 'combinator',
  title: 'Combinator',
  groups: [
    {
      title: 'Master',
      span: 6,
      widgets: [
        ...params.filter((p) => p.group === 'Master').map((p) => widgetFor(p.id)),
        { kind: 'xy', param: 'morph.x', paramY: 'morph.y' },
      ],
    },
    {
      title: 'Output',
      span: 6,
      tone: 'inset',
      widgets: [
        { kind: 'meter', meter: 'out.l' },
        { kind: 'meter', meter: 'out.r' },
        ...['macro.macro1', 'macro.macro2', 'macro.macro3', 'macro.macro4'].map((id) => widgetFor(id)),
      ],
    },
    ...layerOrder.map((L, i) => ({
      title: `Layer ${L.toUpperCase()} Mix`,
      span: 3,
      tone: 'inset' as const,
      widgets: ['enabled', 'mute', 'solo', 'level', 'pan', 'fxsend', 'keylow', 'keyhigh', 'glide'].map((f) =>
        widgetFor(`synth.${L}.${f}`),
      ),
    })),
  ],
});

// AUTOMATION: LFO sources + macros.
pages.push({
  id: 'automation',
  title: 'Automation',
  groups: [
    {
      title: 'LFO 1',
      span: 6,
      widgets: params.filter((p) => p.id.startsWith('mod.lfo1.')).map((p) => widgetFor(p.id)),
    },
    {
      title: 'LFO 2',
      span: 6,
      widgets: params.filter((p) => p.id.startsWith('mod.lfo2.')).map((p) => widgetFor(p.id)),
    },
  ],
});

const surface = { version: 'opk.ui/2', theme: 'pitch', columns: 12, pages };
writeFileSync(join(pluginDir, 'surface.json'), JSON.stringify(surface, null, 2) + '\n');

console.log(`overlay-80: ${params.length} parameters, ${pages.length} surface pages`);
