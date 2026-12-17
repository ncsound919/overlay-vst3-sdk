import { bankOffset, padLabel } from './pads';
import type {
  BankId,
  HostedPluginState,
  PadState,
  Pattern,
  PlayMode,
  Slice,
} from '../types/protocol';

/**
 * Step-row sources for Perform: the grid always edits note lanes, but WHAT
 * each row represents depends on what is loaded.
 *
 * - Drum program (no slices) → one row per pad sound (pads mode).
 * - Chopped sample (slices exist) → one row per chop, in bake order A01…
 *   (chops mode). Bake chops to pads to hear them on the pads.
 * - Song mode → one row per program (sequencer pattern) plus one row per
 *   loaded VST instrument (song mode).
 *
 * Rows carry everything the grid needs: the grid pitch (unique row index),
 * the note pitch written into the bound pattern, which pattern steps write
 * into (null = the active pattern), and how to audition the row.
 */

export type StepRowMode = 'pads' | 'chops' | 'song';
export type StepRowKind = 'pad' | 'chop' | 'program';

export interface StepRowTarget {
  /** Unique row index for the grid (React keys, groove popup state). */
  gridPitch: number;
  /** Note pitch written into and read from the bound pattern. */
  notePitch: number;
  /** Pattern steps write into; null means the active pattern. */
  patternId: string | null;
  label: string;
  title: string;
  kind: StepRowKind;
  /** Absolute pad index for triggerPad audition; null when N/A. */
  auditionPad: number | null;
  /** Melodic preview via synthNote; null when N/A. */
  auditionNote: { note: number; channelId: string } | null;
  /** Slice preview via SLICE_TRIGGER (hears the chop before baking); null when N/A. */
  auditionSlice: number | null;
  /** Pad targeted by +Sound / drop / clear / reload; null hides them. */
  soundPad: number | null;
  /** Routing key for the FX jump (pattern channelId); null = plain FX. */
  routeChannelId: string | null;
  /** Hosted VST instrument to open directly; null = row opens the groove popup. */
  hostInstanceId: string | null;
  /** True when the hosted instrument is bypassed (audition stays silent). */
  bypassed: boolean;
}

export function stepRowMode(playMode: PlayMode, sliceCount: number): StepRowMode {
  if (playMode === 'song') return 'song';
  if (sliceCount > 0) return 'chops';
  return 'pads';
}

/** Groove-map key: per-pattern for bound rows, shared active lane otherwise. */
export function grooveKey(patternId: string | null, gridPitch: number): string {
  return patternId ? `${patternId}:${gridPitch}` : `active:${gridPitch}`;
}

function shortName(name: string, max = 12): string {
  return name.length > max ? name.slice(0, max - 1) + '…' : name;
}

function padNum(bank: BankId, padIndex: number): string {
  return `${bank}${String((padIndex % 16) + 1).padStart(2, '0')}`;
}

/** Drum program: 16 pad rows. Names come from per-pad sound memory. */
export function buildPadRows(
  bank: BankId,
  pads: PadState[],
  padNames: Record<number, string>,
): StepRowTarget[] {
  const offset = bankOffset(bank);
  return Array.from({ length: 16 }, (_, i) => {
    const absPad = offset + i;
    const pad = pads[absPad];
    const slice = pad?.sliceIndex !== null && pad?.sliceIndex !== undefined ? ` S${pad.sliceIndex + 1}` : '';
    const name = padNames[absPad];
    const label = `${name ? shortName(name) : padNum(bank, absPad)}${slice}`;
    return {
      gridPitch: i,
      notePitch: i,
      patternId: null,
      label,
      title: name ? `${padNum(bank, absPad)} · ${name}${slice}` : `${padNum(bank, absPad)}${slice} — click for swing / nudge / sound`,
      kind: 'pad' as const,
      auditionPad: absPad,
      auditionNote: null,
      auditionSlice: null,
      soundPad: absPad,
      routeChannelId: null,
      hostInstanceId: null,
      bypassed: false,
    };
  });
}

/** Chopped sample: one row per slice in bake order (pad A01… = slice 0…). */
export function buildChopRows(
  bank: BankId,
  slices: Slice[],
  sampleRate: number | null,
): StepRowTarget[] {
  const offset = bankOffset(bank);
  return slices.map((slice, i) => {
    const absPad = offset + i <= 127 ? offset + i : null;
    const label = slice.name ? shortName(slice.name) : `S${i + 1}`;
    const frames = Math.max(0, slice.endFrame - slice.startFrame);
    const dur = sampleRate && sampleRate > 0 ? ` · ${(frames / sampleRate).toFixed(2)}s` : ` · ${frames}f`;
    // Chops past A16 land on the next bank, so the hint has to name the pad
    // they actually bake onto (B01…), not wrap the slot back into bank A.
    const padHint = absPad !== null ? padLabel(absPad) : null;
    return {
      gridPitch: i,
      notePitch: i,
      patternId: null,
      label,
      title: `Slice ${i + 1}${dur} — click to hear${padHint ? `, bake chops to play on ${padHint}` : ''}`,
      kind: 'chop' as const,
      auditionPad: null,
      auditionNote: null,
      auditionSlice: i,
      soundPad: absPad,
      routeChannelId: null,
      hostInstanceId: null,
      bypassed: false,
    };
  });
}

function firstNotePitch(pattern: Pattern, fallback: number): number {
  return pattern.notes[0]?.pitch ?? fallback;
}

function truncate(name: string, max = 10): string {
  return name.length > max ? name.slice(0, max - 1) + '…' : name;
}

/**
 * Song mode: one row per program (pattern) plus one row per loaded VST
 * instrument. Pattern rows write into their OWN pattern at a representative
 * lane pitch (focus pad for drum, first-note pitch for melodic); instrument
 * rows without a pattern share the active drum pattern lane.
 */
export function buildSongRows(args: {
  patterns: Pattern[];
  instruments: HostedPluginState[];
  focusPadInBank: number;
  focusPadAbs: number;
}): StepRowTarget[] {
  const { patterns, instruments, focusPadInBank, focusPadAbs } = args;
  const rows: StepRowTarget[] = patterns.map((pattern, i) => {
    const isDrum = pattern.laneKind === 'drum';
    const lanePitch = isDrum ? focusPadInBank : firstNotePitch(pattern, 60);
    return {
      gridPitch: i,
      notePitch: lanePitch,
      patternId: pattern.id,
      label: truncate(pattern.name || `P${i + 1}`),
      title: `${pattern.name || pattern.id} · ${pattern.laneKind} · ${pattern.notes.length} notes`,
      kind: 'program' as const,
      auditionPad: isDrum ? focusPadAbs : null,
      auditionNote: isDrum ? null : { note: lanePitch, channelId: pattern.channelId },
      auditionSlice: null,
      soundPad: isDrum ? focusPadAbs : null,
      routeChannelId: pattern.channelId,
      hostInstanceId: null,
      bypassed: false,
    };
  });
  instruments.forEach((hosted, j) => {
    const gridPitch = patterns.length + j;
    const isBypassed = hosted.bypassed ?? false;
    rows.push({
      gridPitch,
      notePitch: gridPitch,
      patternId: null,
      label: truncate(hosted.name || 'VSTi'),
      title: isBypassed
        ? `${hosted.name} · VST instrument — bypassed, un-bypass in FX to hear`
        : `${hosted.name} · VST instrument — click to hear, open its editor`,
      kind: 'program',
      auditionPad: null,
      // Middle-C preview: native SYNTH_NOTE resolves the exact instanceId to
      // the hosted instrument. Bypassed ones stay silent natively, so drop
      // the audition target and let the menu offer an un-bypass instead.
      auditionNote: isBypassed ? null : { note: 60, channelId: hosted.instanceId },
      auditionSlice: null,
      soundPad: null,
      routeChannelId: null,
      hostInstanceId: hosted.instanceId,
      bypassed: isBypassed,
    });
  });
  return rows;
}
