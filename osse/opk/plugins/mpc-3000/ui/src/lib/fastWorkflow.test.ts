/** @vitest-environment jsdom */
import { describe, expect, it } from 'vitest';
import { popRedo, popUndo, pushSnapshot } from './patternUndo';
import { soundSearchHint } from './padSoundMemory';

describe('fast workflow helpers', () => {
  it('pattern undo/redo round-trips notes', () => {
    const a = { patternId: 'p', notes: [{ id: '1', pitch: 3, startBeat: 0, lengthBeat: 0.25, velocity: 100 }] };
    const b = { patternId: 'p', notes: [] as typeof a.notes };
    let undo = pushSnapshot([], a);
    const u = popUndo(undo, [], b);
    expect(u.entry?.notes).toHaveLength(1);
    const r = popRedo(u.undo, u.redo, a);
    expect(r.entry?.notes).toHaveLength(0);
    void (undo = u.undo);
  });

  it('derives a broad browser hint from a file path', () => {
    expect(soundSearchHint({ name: 'k', path: 'E:/banks/drums/kick_808_01.wav' })).toBe('kick');
  });
});
