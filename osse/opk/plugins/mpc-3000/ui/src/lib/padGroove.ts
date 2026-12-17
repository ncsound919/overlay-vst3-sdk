import type { NoteEvent } from '../types/protocol';

/**
 * Per-pad (per step-row) groove: a fast swing + nudge pair that pops up from
 * the step grid row header so timing can be fixed without leaving Perform.
 *
 * Both values bake directly into the pattern notes for that pitch (delta-based
 * so dragging a knob never compounds): nudge shifts every note of the row,
 * swing delays only the odd 16th steps MPC-style.
 */

export interface PadGroove {
  /** MPC swing %, 50 = straight, 75 = full triplet feel. */
  swing: number;
  /** Nudge in beats, +/- a quarter beat (± half a 16th at 0.25 grid). */
  nudgeBeats: number;
}

export const PAD_GROOVE_DEFAULT: PadGroove = { swing: 50, nudgeBeats: 0 };

export const SWING_MIN = 50;
export const SWING_MAX = 75;
/** +/- half a 16th step in beats. */
export const NUDGE_RANGE_BEATS = 0.125;
/** MPC ticks per beat shown in the popup (classic 96 PPQ). */
export const TICKS_PER_BEAT = 96;

export function clampGroove(g: PadGroove): PadGroove {
  return {
    swing: Math.min(SWING_MAX, Math.max(SWING_MIN, Number.isFinite(g.swing) ? g.swing : 50)),
    nudgeBeats: Math.min(
      NUDGE_RANGE_BEATS,
      Math.max(-NUDGE_RANGE_BEATS, Number.isFinite(g.nudgeBeats) ? g.nudgeBeats : 0),
    ),
  };
}

/** Swing delay added to odd 16th steps, in beats. 0 at 50%, half a grid at 75%. */
export function swingDelayBeats(swing: number, gridBeats = 0.25): number {
  if (!Number.isFinite(swing) || !Number.isFinite(gridBeats) || gridBeats <= 0) return 0;
  const t = (Math.min(SWING_MAX, Math.max(SWING_MIN, swing)) - SWING_MIN) / (SWING_MAX - SWING_MIN);
  return t * gridBeats * 0.5;
}

export function nudgeTicksToBeats(ticks: number): number {
  // Clamp to the documented nudge range (± half a 16th), not a half beat:
  // the popup slider and keyboard nudges must agree on the same limits.
  const maxTicks = NUDGE_RANGE_BEATS * TICKS_PER_BEAT;
  return Math.max(-maxTicks, Math.min(maxTicks, Math.round(ticks) || 0)) / TICKS_PER_BEAT;
}

export function nudgeBeatsToTicks(beats: number): number {
  return Number.isFinite(beats) ? Math.round(beats * TICKS_PER_BEAT) : 0;
}

/** True when this startBeat sits on an odd grid step (the swung 16ths). */
export function isSwungStep(startBeat: number, gridBeats = 0.25): boolean {
  if (!Number.isFinite(startBeat) || gridBeats <= 0) return false;
  return Math.round(startBeat / gridBeats) % 2 === 1;
}

/** Total timing contribution of a groove for one note start. */
export function grooveOffsetForNote(startBeat: number, groove: PadGroove, gridBeats = 0.25): number {
  const g = clampGroove(groove);
  return g.nudgeBeats + (isSwungStep(startBeat - g.nudgeBeats, gridBeats) ? swingDelayBeats(g.swing, gridBeats) : 0);
}

/**
 * Delta to add to a note when moving from prev groove to next groove.
 * Subtracting the old contribution first keeps knob drags reversible.
 */
export function grooveDeltaForNote(
  startBeat: number,
  prev: PadGroove,
  next: PadGroove,
  gridBeats = 0.25,
): number {
  const p = clampGroove(prev);
  const n = clampGroove(next);
  // Recover odd/even from the straight-grid base. A swung odd note sits up to
  // half a grid late, so rounding its delayed position misreads it as even;
  // instead test the odd hypothesis (remove the old swing delay first).
  const baseIfOdd = startBeat - p.nudgeBeats - swingDelayBeats(p.swing, gridBeats);
  const odd = isSwungStep(baseIfOdd, gridBeats);
  const prevTotal = p.nudgeBeats + (odd ? swingDelayBeats(p.swing, gridBeats) : 0);
  const nextTotal = n.nudgeBeats + (odd ? swingDelayBeats(n.swing, gridBeats) : 0);
  return nextTotal - prevTotal;
}

function shiftNote<T extends Pick<NoteEvent, 'id' | 'pitch' | 'startBeat'>>(
  note: T,
  prev: PadGroove,
  next: PadGroove,
  gridBeats: number,
): T {
  const delta = grooveDeltaForNote(note.startBeat, prev, next, gridBeats);
  if (delta === 0) return note;
  return { ...note, startBeat: Math.max(0, note.startBeat + delta) };
}

/** Shift every note of one drum row by its groove delta, clamped to >= 0. */
export function applyGrooveDelta<T extends Pick<NoteEvent, 'id' | 'pitch' | 'startBeat'>>(
  notes: T[],
  pitch: number,
  prev: PadGroove,
  next: PadGroove,
  gridBeats = 0.25,
): T[] {
  return notes.map((n) => (n.pitch !== pitch ? n : shiftNote(n, prev, next, gridBeats)));
}

/**
 * Shift every note of a whole program (song program rows span pitches, so a
 * lane-scoped delta would silently edit nothing audible on melodic programs).
 */
export function applyGrooveDeltaAll<T extends Pick<NoteEvent, 'id' | 'pitch' | 'startBeat'>>(
  notes: T[],
  prev: PadGroove,
  next: PadGroove,
  gridBeats = 0.25,
): T[] {
  return notes.map((n) => shiftNote(n, prev, next, gridBeats));
}
