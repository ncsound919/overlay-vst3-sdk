import type { NoteEvent } from '../types/protocol';

/**
 * UI-local pattern undo/redo for the header: the engine owns no pattern
 * history, so TopBar snapshots the active pattern's notes (cap 50) and
 * restores them via setPatternNotes. Pure stack helpers, tested below.
 */

export interface PatternSnapshot {
  patternId: string;
  notes: NoteEvent[];
}

function cloneNotes(notes: NoteEvent[]): NoteEvent[] {
  return notes.map((n) => ({ ...n }));
}

export function pushSnapshot(
  undo: PatternSnapshot[],
  snap: PatternSnapshot,
  cap = 50,
): PatternSnapshot[] {
  const next = [...undo, { patternId: snap.patternId, notes: cloneNotes(snap.notes) }];
  return next.length > cap ? next.slice(next.length - cap) : next;
}

/** Pop an undo entry; returns the entry plus the new stacks. */
export function popUndo(
  undo: PatternSnapshot[],
  redo: PatternSnapshot[],
  current: PatternSnapshot,
): { undo: PatternSnapshot[]; redo: PatternSnapshot[]; entry: PatternSnapshot | null } {
  const entry = undo[undo.length - 1] ?? null;
  if (!entry) return { undo, redo, entry: null };
  return {
    undo: undo.slice(0, -1),
    redo: [...redo, { patternId: current.patternId, notes: cloneNotes(current.notes) }],
    entry,
  };
}

export function popRedo(
  undo: PatternSnapshot[],
  redo: PatternSnapshot[],
  current: PatternSnapshot,
): { undo: PatternSnapshot[]; redo: PatternSnapshot[]; entry: PatternSnapshot | null } {
  const entry = redo[redo.length - 1] ?? null;
  if (!entry) return { undo, redo, entry: null };
  return {
    undo: [...undo, { patternId: current.patternId, notes: cloneNotes(current.notes) }],
    redo: redo.slice(0, -1),
    entry,
  };
}
