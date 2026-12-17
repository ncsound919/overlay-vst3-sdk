import { describe, expect, it } from 'vitest';
import { clamp, formatBarBeat, formatBytes, formatFramesAsClock } from './format';

describe('formatBytes', () => {
  it('formats megabytes with one decimal below 100 MB', () => {
    expect(formatBytes(1024 * 1024)).toBe('1.0 MB');
    expect(formatBytes(5.25 * 1024 * 1024)).toBe('5.3 MB');
  });

  it('formats large payloads without decimals', () => {
    expect(formatBytes(150 * 1024 * 1024)).toBe('150 MB');
  });

  it('rejects negative and non-finite input', () => {
    expect(formatBytes(-1)).toBe('—');
    expect(formatBytes(Number.NaN)).toBe('—');
  });
});

describe('formatFramesAsClock', () => {
  it('formats frames at the given sample rate', () => {
    expect(formatFramesAsClock(44100, 44100)).toBe('0:01.000');
    expect(formatFramesAsClock(66150, 44100)).toBe('0:01.500');
    expect(formatFramesAsClock(44100 * 61.25, 44100)).toBe('1:01.250');
  });

  it('handles invalid rates defensively', () => {
    expect(formatFramesAsClock(100, 0)).toBe('0:00.000');
    expect(formatFramesAsClock(Number.NaN, 44100)).toBe('0:00.000');
  });
});

describe('formatBarBeat', () => {
  it('renders 1-based bars and beats with 96 PPQ ticks', () => {
    expect(formatBarBeat(0)).toBe('001.1.00');
    expect(formatBarBeat(1.5)).toBe('001.2.48');
    expect(formatBarBeat(4)).toBe('002.1.00');
  });

  it('clamps negative input to the transport origin', () => {
    expect(formatBarBeat(-3)).toBe('001.1.00');
  });
});

describe('clamp', () => {
  it('bounds values inclusively', () => {
    expect(clamp(-1, 0, 10)).toBe(0);
    expect(clamp(11, 0, 10)).toBe(10);
    expect(clamp(5, 0, 10)).toBe(5);
  });
});
