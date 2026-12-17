// @vitest-environment jsdom
import { describe, expect, it } from 'vitest';
import type { NoteEvent } from '../types/protocol';
import { noteAtCell, STEP_GRID_BEATS, stepAtBeat, stepCount, stepStartBeat, toggleStepNote } from './steps';

const mk = (id: string, pitch: number, startBeat: number): NoteEvent => ({
  id, pitch, startBeat, lengthBeat: STEP_GRID_BEATS, velocity: 100,
});

describe('step grid model (FL rack / MPC 16-step)', () => {
  it('sizes the grid to the pattern at 16ths', () => {
    expect(stepCount(16)).toBe(64);
    expect(stepCount(4)).toBe(16);
    expect(stepStartBeat(4)).toBe(1);
    expect(stepCount(0)).toBe(0);
    expect(stepCount(NaN)).toBe(0);
  });

  it('tracks the playhead column with wraparound', () => {
    expect(stepAtBeat(0, 64)).toBe(0);
    expect(stepAtBeat(1, 64)).toBe(4);
    expect(stepAtBeat(16, 64)).toBe(0);
    expect(stepAtBeat(NaN, 64)).toBe(-1);
    expect(stepAtBeat(-0.25, 4)).toBe(3);
  });

  it('rejects a bad grid or column count instead of returning NaN', () => {
    expect(stepAtBeat(1, 4, 0)).toBe(-1);
    expect(stepAtBeat(1, 4, NaN)).toBe(-1);
    expect(stepAtBeat(1, 0)).toBe(-1);
    expect(stepAtBeat(1, NaN)).toBe(-1);
    expect(stepCount(4, 0)).toBe(0);
    expect(stepCount(4, NaN)).toBe(0);
  });

  it('finds the note at a cell', () => {
    const notes = [mk('a', 0, 0), mk('b', 4, 1)];
    expect(noteAtCell(notes, 0, 0)?.id).toBe('a');
    expect(noteAtCell(notes, 0, 0.25)).toBeUndefined();
    expect(noteAtCell(notes, 5, 1)).toBeUndefined();
  });

  it('toggles: empty cell adds at full velocity, filled cell removes', () => {
    let id = 0;
    const makeId = () => `t-${++id}`;
    const empty = toggleStepNote([], 4, 1, makeId);
    expect(empty.added).toBe(true);
    expect(empty.notes).toHaveLength(1);
    expect(empty.notes[0]).toMatchObject({ pitch: 4, startBeat: 1, velocity: 100, lengthBeat: STEP_GRID_BEATS });

    const filled = toggleStepNote(empty.notes, 4, 1, makeId);
    expect(filled.added).toBe(false);
    expect(filled.notes).toHaveLength(0);

    // Other cells are untouched.
    const notes = [mk('a', 0, 0), mk('b', 4, 1)];
    const removed = toggleStepNote(notes, 4, 1, makeId);
    expect(removed.notes.map((n) => n.id)).toEqual(['a']);
  });

  it('clears every note stacked on the cell', () => {
    const stacked = [mk('a', 0, 0), mk('b', 0, 0), mk('c', 1, 0)];
    const res = toggleStepNote(stacked, 0, 0, () => 'new');
    expect(res.added).toBe(false);
    expect(res.notes.map((n) => n.id)).toEqual(['c']);
  });

  it('matches cells within the grid epsilon', () => {
    const near = [mk('a', 2, 0.25 + 5e-7)];
    expect(noteAtCell(near, 2, 0.25)?.id).toBe('a');
    expect(toggleStepNote(near, 2, 0.25, () => 'new').notes).toHaveLength(0);
  });

  it('accepts a custom velocity and length for the new step', () => {
    const res = toggleStepNote([], 1, 0.5, () => 'n', 64, 0.1);
    expect(res.notes[0]).toMatchObject({ id: 'n', pitch: 1, startBeat: 0.5, velocity: 64, lengthBeat: 0.1 });
  });
});
