import { describe, expect, it } from 'vitest';
import { midiNoteName, padNoteName } from './notes';

describe('midiNoteName', () => {
  it('maps middle C to C4', () => {
    expect(midiNoteName(60)).toBe('C4');
  });

  it('handles sharps and octave boundaries', () => {
    expect(midiNoteName(61)).toBe('C#4');
    expect(midiNoteName(59)).toBe('B3');
    expect(midiNoteName(0)).toBe('C-1');
    expect(midiNoteName(127)).toBe('G9');
  });

  it('wraps out-of-range integers into the note grid', () => {
    expect(midiNoteName(-1)).toBe('B-2');
    expect(midiNoteName(133)).toBe('C#10');
  });
});

describe('padNoteName', () => {
  it('starts bank A at C3 and ends at D#4', () => {
    expect(padNoteName(0)).toBe('C3');
    expect(padNoteName(15)).toBe('D#4');
  });

  it('applies the transpose', () => {
    expect(padNoteName(0, 12)).toBe('C4');
    expect(padNoteName(0, -12)).toBe('C2');
  });
});
