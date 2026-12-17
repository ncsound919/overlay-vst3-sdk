import type { NoteEvent } from '../types/protocol';
import { clamp } from './format';

// Pure piano-roll note transforms (strum / arpeggiate).
// Each takes the full note list plus the target ids (selected, or all when the
// caller passes every id) and returns a new list — unselected notes untouched.
// History + engine write stay with the caller (setNotes), same as quantize.

const round3 = (v: number): number => Math.round(v * 1000) / 1000;

const STRUM_STEP_BEATS = 0.03;

/** Stagger target notes by pitch order: chord hits become strums. */
export function strumNotes(notes: NoteEvent[], targetIds: Set<string>): NoteEvent[] {
  const targets = notes
    .filter((n) => targetIds.has(n.id))
    .sort((a, b) => a.startBeat - b.startBeat || a.pitch - b.pitch);
  if (targets.length === 0) return notes;
  const offset = new Map<string, number>();
  targets.forEach((n, i) => offset.set(n.id, round3(i * STRUM_STEP_BEATS)));
  return notes.map((n) => {
    const off = offset.get(n.id);
    return off === undefined ? n : { ...n, startBeat: round3(n.startBeat + off) };
  });
}

/**
 * MPC-style paste modes for sequence events: merge keeps what is there,
 * replace clears the landing window first, insert makes room by shifting
 * later notes right (MPC Software: Paste / Paste-Replace / Paste-Insert).
 */
export type PasteMode = 'merge' | 'replace' | 'insert';

/**
 * Paste clipboard notes (startBeats relative to the copy anchor) at `base`.
 * `assignId` gives each placed note a fresh id so the copy and the paste
 * never share one. Returns the full new note list.
 */
export function pasteNotes(
  notes: NoteEvent[],
  clipboardRelative: NoteEvent[],
  base: number,
  lengthBeats: number,
  mode: PasteMode,
  assignId: () => string,
): NoteEvent[] {
  if (clipboardRelative.length === 0) return notes;
  const span = Math.max(
    0,
    ...clipboardRelative.map((n) => n.startBeat + n.lengthBeat),
  );
  const placed = clipboardRelative.map((n) => ({
    ...n,
    id: assignId(),
    startBeat: clamp(base + n.startBeat, 0, Math.max(0, lengthBeats - n.lengthBeat)),
  }));
  if (mode === 'replace') {
    const end = base + span;
    const kept = notes.filter(
      (n) => n.startBeat + n.lengthBeat <= base || n.startBeat >= end,
    );
    return [...kept, ...placed];
  }
  if (mode === 'insert') {
    const shifted = notes.map((n) =>
      n.startBeat >= base
        ? { ...n, startBeat: clamp(n.startBeat + span, 0, Math.max(0, lengthBeats - n.lengthBeat)) }
        : n,
    );
    return [...shifted, ...placed];
  }
  return [...notes, ...placed];
}

/**
 * Order target notes by pitch and redistribute them evenly across their own
 * time span (min start → max end, at least one 1/16 step). Chords become runs.
 */
export function arpeggiateNotes(
  notes: NoteEvent[],
  targetIds: Set<string>,
  lengthBeats: number,
): NoteEvent[] {
  const targets = notes
    .filter((n) => targetIds.has(n.id))
    .sort((a, b) => a.pitch - b.pitch || a.startBeat - b.startBeat);
  if (targets.length === 0) return notes;
  const minStart = Math.min(...targets.map((n) => n.startBeat));
  const maxEnd = Math.max(...targets.map((n) => n.startBeat + n.lengthBeat));
  const span = Math.max(0.25, maxEnd - minStart);
  const step = span / targets.length;
  const start = new Map<string, { startBeat: number; lengthBeat: number }>();
  targets.forEach((n, i) => {
    start.set(n.id, {
      startBeat: round3(clamp(minStart + i * step, 0, Math.max(0, lengthBeats - 0.05))),
      lengthBeat: round3(Math.max(0.05, Math.min(n.lengthBeat, step * 0.9))),
    });
  });
  return notes.map((n) => {
    const s = start.get(n.id);
    return s === undefined ? n : { ...n, ...s };
  });
}
