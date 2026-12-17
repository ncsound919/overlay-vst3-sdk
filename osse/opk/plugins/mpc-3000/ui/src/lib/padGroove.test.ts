/** @vitest-environment jsdom */
import { describe, expect, it } from 'vitest';
import {
  applyGrooveDelta,
  applyGrooveDeltaAll,
  grooveDeltaForNote,
  grooveOffsetForNote,
  isSwungStep,
  nudgeBeatsToTicks,
  nudgeTicksToBeats,
  PAD_GROOVE_DEFAULT,
  swingDelayBeats,
} from './padGroove';

describe('padGroove', () => {
  it('swing delay is 0 at 50% and half-grid at 75%', () => {
    expect(swingDelayBeats(50)).toBe(0);
    expect(swingDelayBeats(75)).toBeCloseTo(0.125, 6);
  });

  it('detects odd 16th steps', () => {
    expect(isSwungStep(0)).toBe(false);
    expect(isSwungStep(0.25)).toBe(true);
    expect(isSwungStep(0.5)).toBe(false);
  });

  it('ticks clamp to the nudge range and round-trip', () => {
    expect(nudgeTicksToBeats(12)).toBeCloseTo(0.125, 6);
    expect(nudgeTicksToBeats(48)).toBeCloseTo(0.125, 6);
    expect(nudgeTicksToBeats(-48)).toBeCloseTo(-0.125, 6);
    expect(nudgeBeatsToTicks(nudgeTicksToBeats(12))).toBe(12);
    expect(nudgeBeatsToTicks(NaN)).toBe(0);
    expect(nudgeTicksToBeats(NaN)).toBe(0);
  });

  it('ignores a non-finite swing or grid', () => {
    expect(swingDelayBeats(NaN)).toBe(0);
    expect(swingDelayBeats(75, 0)).toBe(0);
  });

  it('nudge shifts every note of the row only', () => {
    const notes = [
      { id: 'a', pitch: 3, startBeat: 0 },
      { id: 'b', pitch: 3, startBeat: 0.5 },
      { id: 'c', pitch: 4, startBeat: 0.5 },
    ];
    const next = applyGrooveDelta(notes, 3, PAD_GROOVE_DEFAULT, { swing: 50, nudgeBeats: 0.05 });
    expect(next[0].startBeat).toBeCloseTo(0.05, 6);
    expect(next[1].startBeat).toBeCloseTo(0.55, 6);
    expect(next[2].startBeat).toBe(0.5);
  });

  it('whole-program groove shifts every pitch', () => {
    const notes = [
      { id: 'a', pitch: 3, startBeat: 0 },
      { id: 'b', pitch: 5, startBeat: 0.5 },
    ];
    const next = applyGrooveDeltaAll(notes, PAD_GROOVE_DEFAULT, { swing: 50, nudgeBeats: 0.05 });
    expect(next[0].startBeat).toBeCloseTo(0.05, 6);
    expect(next[1].startBeat).toBeCloseTo(0.55, 6);
  });

  it('swing touches odd steps only and stays reversible', () => {
    const prev = PAD_GROOVE_DEFAULT;
    const next = { swing: 75, nudgeBeats: 0 };
    const even = grooveDeltaForNote(0.5, prev, next);
    const odd = grooveDeltaForNote(0.25, prev, next);
    expect(even).toBe(0);
    expect(odd).toBeGreaterThan(0);
    // Round-trip returns to the base timing.
    const fwd = 0.25 + odd;
    const back = grooveDeltaForNote(fwd, next, prev);
    expect(fwd + back).toBeCloseTo(0.25, 6);
    expect(grooveOffsetForNote(0.25, next)).toBeGreaterThan(0);
  });
});
