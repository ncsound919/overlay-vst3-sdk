// Per-kit hardware identity, taken from the matching SuperSynth drum panels
// (accent, pad slab variant, display tint, silkscreen and spec readouts).

import type { DrumDisplayTint, DrumPadVariant } from './supersynth/DrumKit';

export interface KitIdentity {
  accent: string;
  padVariant: DrumPadVariant;
  displayTint: DrumDisplayTint;
  sub: string;
  specs: { label: string; value: string }[];
}

export const KIT_IDENTITIES: Record<string, KitIdentity> = {
  'Roland TR-808': {
    accent: '#ef4444',
    padVariant: 'tr808',
    displayTint: 'amber',
    sub: 'RHYTHM COMPOSER · COMPUTER CONTROLLED · 16-STEP',
    specs: [
      { label: 'VOICES', value: '11 ANALOG DRUM VOICES + ACCENT' },
      { label: 'MEMORY', value: '32 PATTERNS · 12 TRACKS' },
    ],
  },
  'Linn LinnDrum': {
    accent: '#60a5fa',
    padVariant: 'linn',
    displayTint: 'blue',
    sub: 'DIGITAL DRUM COMPUTER · 16 SOUNDS · STEREO MIXER',
    specs: [
      { label: 'SOUNDS', value: '16 DIGITAL VOICES · 8 OUTS' },
      { label: 'MEMORY', value: '100 PATTERNS · CASSETTE' },
    ],
  },
  'Oberheim DMX': {
    accent: '#60a5fa',
    padVariant: 'dmx',
    displayTint: 'red',
    sub: 'PROGRAMMABLE DIGITAL DRUM MACHINE · 8 VOICE CARDS',
    specs: [
      { label: 'SYSTEM', value: '24 SOUNDS · 8 VOICES · 8 OUTPUTS' },
      { label: 'CONVERTER', value: '8-BIT μ-LAW PCM · EPROM' },
    ],
  },
  'Roland CR-78': {
    accent: '#f97316',
    padVariant: 'linn',
    displayTint: 'amber',
    sub: 'PRESET RHYTHM MACHINE · COMPU-RHYTHM',
    specs: [
      { label: 'RHYTHMS', value: 'PRESET · 2 BANKS' },
      { label: 'KIT', value: 'CR-78 ANALOG' },
    ],
  },
  'E-mu Drumulator': {
    accent: '#f59e0b',
    padVariant: 'sp12',
    displayTint: 'amber',
    sub: 'DIGITAL DRUM COMPUTER · 12-BIT PCM · 8 VOICE',
    specs: [
      { label: 'SOUNDS', value: '12 PCM SOUNDS · 8 VOICES' },
      { label: 'OUTPUTS', value: '8 INDIVIDUAL OUTS' },
    ],
  },
  'Linn Drum LM1': {
    accent: '#93c5fd',
    padVariant: 'linn',
    displayTint: 'amber',
    sub: 'DRUM COMPUTER · 8-BIT EPROM · 12 SOUNDS',
    specs: [
      { label: 'SOUNDS', value: '12 EPROM' },
      { label: 'DAC', value: '8-BIT AM6070' },
      { label: 'PATTERNS', value: '100 · 50 SONGS' },
    ],
  },
  'Linn Drum LM2': {
    accent: '#60a5fa',
    padVariant: 'linn',
    displayTint: 'blue',
    sub: 'DIGITAL DRUM MACHINE · WAV KIT · 16 SOUNDS',
    specs: [
      { label: 'KIT', value: 'LM-2 WAV SET' },
      { label: 'VOICES', value: '16 DIGITAL SOUNDS' },
    ],
  },
  'Korg M1': {
    accent: '#f59e0b',
    padVariant: 'sp12',
    displayTint: 'amber',
    sub: 'PCM DRUM KIT · AI SYNTHESIS · 16 PCM SLOTS',
    specs: [
      { label: 'KIT', value: 'M1 PCM DRUM KIT · 16 SLOTS' },
      { label: 'POLY', value: '16 VOICES · 16-BIT PCM' },
    ],
  },
  'Korg Minipops': {
    accent: '#fbbf24',
    padVariant: 'sp12',
    displayTint: 'amber',
    sub: 'ANALOG RHYTHM BOX · 10 PRESET RHYTHMS · 2 BANKS',
    specs: [
      { label: 'KIT', value: 'MINIPOPS ANALOG' },
      { label: 'RHYTHMS', value: '10 PRESET · 2 BANKS' },
    ],
  },
  'Boss DR-550': {
    accent: '#94a3b8',
    padVariant: 'rz1',
    displayTint: 'blue',
    sub: 'DR. RHYTHM · 12 PAD BANK · PCM DRUM KIT',
    specs: [
      { label: 'SOUNDS', value: '12 PAD BANK' },
      { label: 'PCM', value: '16-BIT' },
      { label: 'PATTERNS', value: '64 · 4 BANKS' },
    ],
  },
  'Simmons SD-5': {
    accent: '#22d3ee',
    padVariant: 'sp12',
    displayTint: 'blue',
    sub: 'ELECTRONIC DRUM SYSTEM · 6 HEX PADS · ANALOG VOICES',
    specs: [
      { label: 'SYSTEM', value: '6 HEX PADS · 6 SYNTH VOICES' },
      { label: 'CONTROL', value: 'PITCH · BEND · DECAY · NOISE' },
    ],
  },
  'Vermona DRM1': {
    accent: '#a3e635',
    padVariant: 'rz1',
    displayTint: 'amber',
    sub: 'ANALOG DRUM SYNTHESIZER · 8 CHANNELS · RACK',
    specs: [
      { label: 'CHANNELS', value: '8 ANALOG VOICES · 8 OUTS' },
      { label: 'CONTROLS', value: '72 FRONT PANEL FUNCTIONS' },
    ],
  },
  'VOX DrumBox': {
    accent: '#fb7185',
    padVariant: 'sp12',
    displayTint: 'amber',
    sub: 'TRANSISTOR RHYTHM MACHINE · 8 PRESET RHYTHMS',
    specs: [
      { label: 'KIT', value: 'VOX DRUMBOX' },
      { label: 'RHYTHMS', value: '8 PRESET' },
    ],
  },
  'Roland TR-909': {
    accent: '#f97316',
    padVariant: 'tr808',
    displayTint: 'amber',
    sub: 'RHYTHM COMPOSER · HYBRID ANALOG / PCM',
    specs: [
      { label: 'KIT', value: 'TR-909 ROM SET' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'Akai MPC-60': {
    accent: '#94a3b8',
    padVariant: 'sp12',
    displayTint: 'blue',
    sub: 'MIDI PRODUCTION CENTER · 12-BIT SAMPLING',
    specs: [
      { label: 'KIT', value: 'MPC-60 SET' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'E-mu SP-12': {
    accent: '#f59e0b',
    padVariant: 'sp12',
    displayTint: 'amber',
    sub: 'SAMPLING PERCUSSION · 12-BIT',
    specs: [
      { label: 'KIT', value: 'SP-12 SET' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'Ace Tone Rhythm Ace': {
    accent: '#d97757',
    padVariant: 'linn',
    displayTint: 'amber',
    sub: 'TRANSISTOR RHYTHM BOX · PRESET',
    specs: [
      { label: 'KIT', value: 'RHYTHM ACE' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'Casio MT-100': {
    accent: '#e5e7eb',
    padVariant: 'sp12',
    displayTint: 'green',
    sub: 'CASIO KEYBOARD RHYTHM · PCM',
    specs: [
      { label: 'KIT', value: 'MT-100 SET' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'Korg DDM-220': {
    accent: '#ef4444',
    padVariant: 'rz1',
    displayTint: 'red',
    sub: 'DIGITAL DRUM MACHINE · PCM',
    specs: [
      { label: 'KIT', value: 'DDM-220 SET' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'Simmons SDS-400': {
    accent: '#22d3ee',
    padVariant: 'sp12',
    displayTint: 'blue',
    sub: 'ELECTRONIC DRUM SYSTEM · ANALOG TOMS',
    specs: [
      { label: 'KIT', value: 'SDS-400 SET' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'Yamaha EX7 Drums': {
    accent: '#7fb7ff',
    padVariant: 'dmx',
    displayTint: 'blue',
    sub: 'AWM2 DRUM VOICES · PCM',
    specs: [
      { label: 'KIT', value: 'EX7 SET' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'Yamaha RY-30': {
    accent: '#9bd4b0',
    padVariant: 'sp12',
    displayTint: 'green',
    sub: 'RHYTHM PROGRAMMER · AWM2',
    specs: [
      { label: 'KIT', value: 'RY-30 SET' },
      { label: 'PADS', value: '16 PAD ROM KIT' },
    ],
  },
  'Doepfer MS-404': {
    accent: '#60a5fa',
    padVariant: 'rz1',
    displayTint: 'blue',
    sub: 'ANALOG MONOPHONIC SYNTH',
    specs: [
      { label: 'KIT', value: 'MS-404 SET' },
      { label: 'PADS', value: '6 ROM PADS' },
    ],
  },
  'Whippany Rhythm Master RM-20': {
    accent: '#d8c49a',
    padVariant: 'linn',
    displayTint: 'amber',
    sub: 'VINTAGE RHYTHM MASTER · LOOP PACK',
    specs: [
      { label: 'KIT', value: 'RM-20 LOOPS' },
      { label: 'PADS', value: '9 LOOP PADS' },
    ],
  },
};

export const DEFAULT_IDENTITY: KitIdentity = {
  accent: '#d4af37',
  padVariant: 'linn',
  displayTint: 'red',
  sub: 'ROM DRUM MACHINE · 16 PADS · 32 VOICES',
  specs: [
    { label: 'KIT', value: 'DRUMO ROM BANK' },
    { label: 'ENGINE', value: 'OPK · VST3' },
  ],
};

export const identityFor = (kitLabel: string | undefined): KitIdentity =>
  (kitLabel ? KIT_IDENTITIES[kitLabel] : undefined) ?? DEFAULT_IDENTITY;
