import { palette } from '../../lib/palette';
export type FxKind = 'mpc' | 'insert';

export interface FxModuleSpec {
  type: string;
  name: string;
  model: string;
  kind: FxKind;
  accent: string;
  params: string[];
  note: string;
}

/**
 * Rack module catalogue. `mpc` modules are the machine's own output-stage
 * processors; `insert` modules are modern additions. Parameter IDs map to the
 * shared protocol catalogue so the native build can bind them later.
 */
export const FX_MODULES: FxModuleSpec[] = [
  {
    type: 'comp',
    name: 'Compressor',
    model: 'MPC-COMP 3000',
    kind: 'mpc',
    accent: palette['console-metal'],
    params: ['fx.comp.threshold', 'fx.comp.ratio', 'fx.comp.attack', 'fx.comp.release'],
    note: 'Summed voice-bus compressor.',
  },
  {
    type: 'sat',
    name: 'Saturation',
    model: 'SAT-01',
    kind: 'insert',
    accent: palette['border'],
    params: ['fx.sat.drive', 'fx.sat.tone', 'fx.sat.mix'],
    note: 'Post-voice character stage.',
  },
  {
    type: 'delay',
    name: 'Stereo Delay',
    model: 'MPC-DLY 2',
    kind: 'mpc',
    accent: palette['lcd'],
    params: ['fx.delay.time', 'fx.delay.feedback', 'fx.delay.mix', 'fx.delay.width'],
    note: 'After the 3000 echo generator.',
  },
  {
    type: 'limiter',
    name: 'Limiter',
    model: 'MPC-LIM',
    kind: 'mpc',
    accent: palette['border'],
    params: ['fx.limiter.ceiling', 'fx.limiter.release'],
    note: 'Final safety stage.',
  },
  {
    type: 'chorus',
    name: 'Chorus',
    model: 'CHR-80',
    kind: 'insert',
    accent: palette['cyan'],
    params: ['fx.chorus.rate', 'fx.chorus.depth', 'fx.chorus.mix'],
    note: 'Wide modulated doubles.',
  },
  {
    type: 'phaser',
    name: 'Phaser',
    model: 'PHS-90',
    kind: 'insert',
    accent: palette['lcd'],
    params: ['fx.phaser.rate', 'fx.phaser.depth', 'fx.phaser.feedback'],
    note: 'Swept phase network.',
  },
  {
    type: 'reverb',
    name: 'Plate Reverb',
    model: 'RVB-24',
    kind: 'insert',
    accent: palette['cyan'],
    params: ['fx.reverb.size', 'fx.reverb.decay', 'fx.reverb.mix'],
    note: 'Dense plate tail.',
  },
  {
    type: 'filter',
    name: 'Low-Pass Filter',
    model: 'FLT-12',
    kind: 'insert',
    accent: palette['console-metal'],
    params: ['fx.filter.cutoff', 'fx.filter.reso'],
    note: 'Resonant 12 dB low-pass.',
  },
  {
    type: 'crush',
    name: 'Bit Crusher',
    model: 'CRS-8',
    kind: 'insert',
    accent: palette['ok'],
    params: ['fx.crush.bits', 'fx.crush.rate', 'fx.crush.mix'],
    note: 'Lo-fi word-length and rate reduction.',
  },
];

export const FX_MODULE_BY_TYPE: Record<string, FxModuleSpec> = Object.fromEntries(
  FX_MODULES.map((module) => [module.type, module]),
);

export const DEFAULT_RACK: string[] = ['comp', 'sat', 'delay', 'limiter'];
