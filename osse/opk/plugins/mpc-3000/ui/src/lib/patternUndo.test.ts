import { describe, expect, it } from 'vitest';
import { popRedo, popUndo, pushSnapshot, type PatternSnapshot } from './patternUndo';

function snap(patternId: string, startBeats: number[]): PatternSnapshot {
  return {
    patternId,
    notes: startBeats.map((startBeat, i) => ({
      id: `${patternId}-${i}`,
      pitch: i,
      startBeat,
      lengthBeat: 0.25,
      velocity: 100,
    })),
  };
}

describe('pattern undo stack', () => {
  it('pushes snapshots in order and clones their notes', () => {
    const first = snap('a', [0]);
    const stack = pushSnapshot([], first);
    first.notes[0].startBeat = 99;
    expect(stack).toHaveLength(1);
    expect(stack[0].notes[0].startBeat).toBe(0);
    expect(stack[0].patternId).toBe('a');
  });

  it('caps the stack at the newest entries', () => {
    let stack: PatternSnapshot[] = [];
    for (let i = 0; i < 5; i++) stack = pushSnapshot(stack, snap('a', [i]), 3);
    expect(stack).toHaveLength(3);
    expect(stack.map((s) => s.notes[0].startBeat)).toEqual([2, 3, 4]);
  });

  it('returns the same stacks when there is nothing to undo', () => {
    const undo: PatternSnapshot[] = [];
    const redo: PatternSnapshot[] = [];
    const current = snap('a', [0]);
    const result = popUndo(undo, redo, current);
    expect(result.entry).toBeNull();
    expect(result.undo).toBe(undo);
    expect(result.redo).toBe(redo);
  });

  it('pops the newest snapshot and pushes the current notes onto redo', () => {
    const undo = pushSnapshot(pushSnapshot([], snap('a', [0])), snap('a', [1]));
    const current = snap('a', [2]);
    const result = popUndo(undo, [], current);
    expect(result.entry?.notes[0].startBeat).toBe(1);
    expect(result.undo).toHaveLength(1);
    expect(result.redo).toHaveLength(1);
    expect(result.redo[0].notes[0].startBeat).toBe(2);
    // The redo entry is a copy, not the live notes array.
    current.notes[0].startBeat = 77;
    expect(result.redo[0].notes[0].startBeat).toBe(2);
  });

  it('returns the same stacks when there is nothing to redo', () => {
    const undo: PatternSnapshot[] = [];
    const redo: PatternSnapshot[] = [];
    const current = snap('a', [0]);
    const result = popRedo(undo, redo, current);
    expect(result.entry).toBeNull();
    expect(result.undo).toBe(undo);
    expect(result.redo).toBe(redo);
  });

  it('redoes back onto the undo stack and snapshots the current notes', () => {
    const redo = [snap('a', [1])];
    const current = snap('a', [3]);
    const result = popRedo([snap('a', [0])], redo, current);
    expect(result.entry?.notes[0].startBeat).toBe(1);
    expect(result.redo).toHaveLength(0);
    expect(result.undo).toHaveLength(2);
    expect(result.undo[1].notes[0].startBeat).toBe(3);
  });
});
