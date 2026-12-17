// @vitest-environment jsdom
import { describe, expect, it } from 'vitest';
import { clampStrength, DEFAULT_QUANTIZE_STRENGTH, timingPresetBeats, TIMING_PRESETS } from './timing';

describe('MPC timing-correct presets', () => {
  it('covers the classic note values in ascending fineness', () => {
    expect(TIMING_PRESETS.map((p) => p.id)).toEqual(['1/8', '1/16', '1/16T', '1/32']);
    const beats = TIMING_PRESETS.map((p) => p.beats);
    expect(beats[0]).toBe(0.5);
    expect(beats[1]).toBe(0.25);
    expect(beats[2]).toBeCloseTo(1 / 6, 5);
    expect(beats[3]).toBe(0.125);
  });

  it('defaults to full-strength 1/16 like the MPC', () => {
    expect(DEFAULT_QUANTIZE_STRENGTH).toBe(1);
    expect(timingPresetBeats('1/16')).toBe(0.25);
    expect(timingPresetBeats('nope')).toBe(0.25);
  });

  it('clamps strength into 0..1 and treats NaN as full', () => {
    expect(clampStrength(1.5)).toBe(1);
    expect(clampStrength(-0.2)).toBe(0);
    expect(clampStrength(0.6)).toBe(0.6);
    expect(clampStrength(NaN)).toBe(1);
  });
});
