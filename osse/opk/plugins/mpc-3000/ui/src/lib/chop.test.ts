// @vitest-environment jsdom
import { describe, expect, it } from 'vitest';
import { clampCommitPad, commitSummary, nextCommitTarget, routeLabel, sliceSendNotes, splitSliceAtFrame, suggestFreeTarget } from './chop';

describe('splitSliceAtFrame', () => {
  it('makes the first cut of a fresh sample', () => {
    const { slices, boundaryIdx } = splitSliceAtFrame([], 10000, 44100);
    expect(slices).toHaveLength(2);
    expect(slices[0].endFrame).toBe(10000);
    expect(slices[1].startFrame).toBe(10000);
    expect(boundaryIdx).toBe(1);
  });

  it('refuses cuts that would leave slivers', () => {
    const { slices, boundaryIdx } = splitSliceAtFrame([], 100, 44100);
    expect(slices).toHaveLength(0);
    expect(boundaryIdx).toBe(-1);
  });

  it('splits the hosting slice and reindexes', () => {
    const start = [
      { index: 0, startFrame: 0, endFrame: 20000, confidence: 1 },
      { index: 1, startFrame: 20000, endFrame: 44100, confidence: 1 },
    ];
    const { slices, boundaryIdx, selectIdx } = splitSliceAtFrame(start, 10000, 44100);
    expect(slices).toHaveLength(3);
    expect(slices.map((s) => s.index)).toEqual([0, 1, 2]);
    expect(slices[0].endFrame).toBe(10000);
    expect(slices[1].startFrame).toBe(10000);
    expect(boundaryIdx).toBe(1);
    expect(selectIdx).toBe(1);
  });

  it('ignores taps on an existing boundary', () => {
    const start = [{ index: 0, startFrame: 0, endFrame: 44100, confidence: 1 }];
    const { slices, boundaryIdx } = splitSliceAtFrame(start, 200, 44100);
    expect(slices).toHaveLength(1);
    expect(boundaryIdx).toBe(-1);
  });

  it('rejects a non-finite sample length instead of building NaN slices', () => {
    const start: { index: number; startFrame: number; endFrame: number; confidence: number }[] = [];
    expect(splitSliceAtFrame(start, 1000, NaN)).toEqual({ slices: start, boundaryIdx: -1, selectIdx: 0 });
    expect(splitSliceAtFrame(start, NaN, 44100).slices).toHaveLength(0);
  });

  it('selects the half the cut landed in', () => {
    expect(splitSliceAtFrame([], 10000, 44100).selectIdx).toBe(0);
    expect(splitSliceAtFrame([], 30000, 44100).selectIdx).toBe(1);
  });
});

describe('commit summary', () => {
  it('labels every routing mode the same way everywhere', () => {
    expect(routeLabel('by-bank')).toBe('route: by bank');
    expect(routeLabel('none')).toBe('route: unchanged');
  });

  it('names the pad range MPC-style (A01-A08)', () => {
    expect(commitSummary(8, 'A', 0, 'by-bank')).toContain('A01-A08');
    expect(commitSummary(1, 'B', 4, 'none')).toContain('1 slice');
  });

  it('clamps out-of-range start pads before naming the range', () => {
    const past = commitSummary(8, 'A', 20, 'none');
    expect(past).toContain('A16-A16');
    expect(past).toContain('+7 overflow');
    expect(past).not.toContain('A21');
    expect(commitSummary(3, 'A', -4, 'none')).toContain('A01-A03');
  });
});

describe('commit pad clamp', () => {
  it('keeps a stale target inside the 16-pad engine limit', () => {
    expect(clampCommitPad(20)).toBe(15);
    expect(clampCommitPad(-4)).toBe(0);
    expect(clampCommitPad(3.6)).toBe(4);
    expect(clampCommitPad(Number.NaN)).toBe(0);
  });
});

describe('next commit target', () => {
  it('stays on the same bank when room remains', () => {
    expect(nextCommitTarget('A', 0, 2)).toEqual({ bank: 'A', startPad: 2, mapped: 2, overflow: 0 });
  });

  it('steps to the next bank when the bank fills exactly', () => {
    expect(nextCommitTarget('A', 0, 16)).toEqual({ bank: 'B', startPad: 0, mapped: 16, overflow: 0 });
  });

  it('steps to the next bank on partial fill that hits the edge', () => {
    expect(nextCommitTarget('A', 14, 8)).toEqual({ bank: 'B', startPad: 0, mapped: 2, overflow: 6 });
  });

  it('never wraps H to A — H stays put so the first program survives', () => {
    expect(nextCommitTarget('H', 8, 8)).toEqual({ bank: 'H', startPad: 8, mapped: 8, overflow: 0 });
  });

  it('steps G to H on a full bank', () => {
    expect(nextCommitTarget('G', 0, 16)).toEqual({ bank: 'H', startPad: 0, mapped: 16, overflow: 0 });
  });

  it('falls back to bank A for an unknown bank and maps zero slices', () => {
    expect(nextCommitTarget('Z', 0, 2)).toEqual({ bank: 'A', startPad: 2, mapped: 2, overflow: 0 });
    expect(nextCommitTarget('A', 3, 0)).toEqual({ bank: 'A', startPad: 3, mapped: 0, overflow: 0 });
  });
});

describe('suggest free target', () => {
  const free = (used: number[]) =>
    Array.from({ length: 128 }, (_, pad) => ({ pad, sliceIndex: used.includes(pad) ? 0 : null }));
  it('picks A01 on an empty kit', () => {
    expect(suggestFreeTarget(free([]), 8)).toEqual({ bank: 'A', startPad: 0 });
  });
  it('skips a full A bank to B01', () => {
    expect(suggestFreeTarget(free(Array.from({ length: 16 }, (_, i) => i)), 4)).toEqual({ bank: 'B', startPad: 0 });
  });
  it('returns null when no bank fits', () => {
    expect(suggestFreeTarget(free(Array.from({ length: 128 }, (_, i) => i)), 1)).toBeNull();
  });
  it('finds the first free run', () => {
    const pads = free(Array.from({ length: 16 }, (_, i) => i));
    expect(suggestFreeTarget(pads, 4)).toEqual({ bank: 'B', startPad: 0 });
  });
  it('treats a hole in the pad list as a free pad', () => {
    const pads = Array.from({ length: 128 }, (_, pad) => (pad === 3 ? undefined : { sliceIndex: null }));
    expect(suggestFreeTarget(pads as { sliceIndex: number | null }[], 4)).toEqual({ bank: 'A', startPad: 0 });
  });
  it('refuses counts no bank can hold', () => {
    expect(suggestFreeTarget(free([]), 17)).toBeNull();
    expect(suggestFreeTarget(free([]), 0)).toBeNull();
  });
});

describe('sliceSendNotes', () => {
  // 2 s loop at 120 bpm = 4 beats.
  const slices = [
    { startFrame: 0, endFrame: 22050 },
    { startFrame: 22050, endFrame: 44100 },
    { startFrame: 44100, endFrame: 66150 },
    { startFrame: 66150, endFrame: 88200 },
  ];
  it('normal spreads notes evenly over the loop', () => {
    const { notes, lengthBeats } = sliceSendNotes(slices, 88200, 44100, 120, 0, 'normal');
    expect(notes).toHaveLength(4);
    expect(notes.map((n) => n.pitch)).toEqual([0, 1, 2, 3]);
    expect(notes.map((n) => n.startBeat)).toEqual([0, 1, 2, 3]);
    expect(lengthBeats).toBe(4);
  });
  it('original places notes at real time', () => {
    const { notes } = sliceSendNotes(slices, 88200, 44100, 120, 16, 'original');
    expect(notes.map((n) => n.pitch)).toEqual([16, 17, 18, 19]);
    expect(notes.map((n) => n.startBeat)).toEqual([0, 1, 2, 3]);
  });
  it('skips slices past pad 127 and guards empty input', () => {
    const { notes } = sliceSendNotes(slices, 88200, 44100, 120, 126, 'normal');
    expect(notes.map((n) => n.pitch)).toEqual([126, 127]);
    expect(sliceSendNotes([], 88200, 44100, 120, 0, 'normal').notes).toEqual([]);
  });
  it('clamps original-mode notes to the sample length', () => {
    const { notes, lengthBeats } = sliceSendNotes(
      [{ startFrame: 0, endFrame: 999999 }], 88200, 44100, 120, 0, 'original',
    );
    expect(notes[0].startBeat).toBe(0);
    expect(notes[0].lengthBeat).toBeCloseTo(4, 3);
    expect(lengthBeats).toBe(4);
  });
  it('guards non-finite timing inputs', () => {
    expect(sliceSendNotes(slices, 88200, 44100, NaN, 0, 'normal').notes).toEqual([]);
    expect(sliceSendNotes(slices, NaN, 44100, 120, 0, 'normal').notes).toEqual([]);
    expect(sliceSendNotes(slices, 88200, NaN, 120, 0, 'normal').notes).toEqual([]);
  });
});

describe('commit summary overflow', () => {
  it('flags slices that did not fit', () => {
    expect(commitSummary(8, 'A', 14, 'none')).toContain('+6 overflow');
    expect(commitSummary(2, 'A', 0, 'none')).not.toContain('overflow');
  });
});
