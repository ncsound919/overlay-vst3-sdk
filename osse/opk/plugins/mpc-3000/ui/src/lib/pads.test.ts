import { describe, expect, it } from 'vitest';
import { BANKS, bankOffset, isBank, padLabel, parsePadLabel } from './pads';

describe('pads', () => {
  it('maps every bank to a 16-pad block', () => {
    expect(BANKS.map(bankOffset)).toEqual([0, 16, 32, 48, 64, 80, 96, 112]);
  });

  it('falls back to bank A for unknown banks', () => {
    expect(bankOffset('Z')).toBe(0);
    expect(bankOffset('')).toBe(0);
  });

  it('labels pads across bank boundaries', () => {
    expect(padLabel(0)).toBe('A01');
    expect(padLabel(15)).toBe('A16');
    expect(padLabel(16)).toBe('B01');
    expect(padLabel(127)).toBe('H16');
  });

  it('parses pad labels case-insensitively', () => {
    expect(parsePadLabel('A01')).toBe(0);
    expect(parsePadLabel('b3')).toBe(18);
    expect(parsePadLabel('H16')).toBe(127);
    expect(parsePadLabel('A0')).toBeNull();
    expect(parsePadLabel('A17')).toBeNull();
    expect(parsePadLabel('Z01')).toBeNull();
    expect(parsePadLabel('')).toBeNull();
  });

  it('recognises only real bank letters', () => {
    expect(isBank('C')).toBe(true);
    expect(isBank('h')).toBe(false);
    expect(isBank('AA')).toBe(false);
  });
});
