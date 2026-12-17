import type { NoteEvent } from '../types/protocol';

// FL Channel Rack + MPC 16-step hybrid: the drum pattern as a fixed grid of
// steps instead of a piano roll. One grid division (16ths, like the MPC's
// classic timing), one gesture per cell (click toggles), no drawing.

/** Grid division in beats: 16th notes, the MPC/FL drum default. */
export const STEP_GRID_BEATS = 0.25;

/** Drum rows are pad indices within the bank. */
export const STEP_PITCHES: number[] = Array.from({ length: 16 }, (_, i) => i);

/** Default velocity/length for a newly tapped step (FL taps full, MPC taps loud). */
export const STEP_VELOCITY = 100;

/** How many step columns a pattern of this length has at the grid. */
export function stepCount(lengthBeats: number, gridBeats = STEP_GRID_BEATS): number {
  if (!Number.isFinite(lengthBeats) || lengthBeats <= 0) return 0;
  if (!Number.isFinite(gridBeats) || gridBeats <= 0) return 0;
  return Math.max(1, Math.round(lengthBeats / gridBeats));
}

/** Start beat of a step column. */
export function stepStartBeat(step: number, gridBeats = STEP_GRID_BEATS): number {
  return step * gridBeats;
}

/** Which column the playhead is in, or -1 when the position is not finite. */
export function stepAtBeat(positionBeats: number, count: number, gridBeats = STEP_GRID_BEATS): number {
  if (!Number.isFinite(positionBeats) || !Number.isFinite(gridBeats) || gridBeats <= 0) return -1;
  if (!Number.isFinite(count) || count < 1) return -1;
  const wrapped = ((positionBeats % (count * gridBeats)) + count * gridBeats) % (count * gridBeats);
  return Math.floor(wrapped / gridBeats);
}

const EPS = 1e-6;

/** The note sounding at a cell, if any. Exact grid hits match by equality. */
export function noteAtCell<T extends Pick<NoteEvent, 'id' | 'pitch' | 'startBeat'>>(
  notes: T[],
  pitch: number,
  startBeat: number,
): T | undefined {
  return notes.find((n) => n.pitch === pitch && Math.abs(n.startBeat - startBeat) < EPS);
}

export interface ToggleStepResult {
  notes: NoteEvent[];
  /** True when a note was added, false when one was removed. */
  added: boolean;
}

/**
 * Pure toggle: remove the note at the cell, or add one at full velocity.
 * makeId is injected so tests stay deterministic (the workspace passes uid()).
 */
export function toggleStepNote(
  notes: NoteEvent[],
  pitch: number,
  startBeat: number,
  makeId: () => string,
  velocity = STEP_VELOCITY,
  lengthBeat = STEP_GRID_BEATS,
): ToggleStepResult {
  // A cell can hold stacked duplicates (piano-roll edits, imported MIDI);
  // turning the step off must clear the cell, not peel one note per click.
  const existing = notes.filter((n) => n.pitch === pitch && Math.abs(n.startBeat - startBeat) < EPS);
  if (existing.length > 0) {
    const ids = new Set(existing.map((n) => n.id));
    return { notes: notes.filter((n) => !ids.has(n.id)), added: false };
  }
  return {
    notes: [...notes, { id: makeId(), pitch, startBeat, lengthBeat, velocity }],
    added: true,
  };
}
