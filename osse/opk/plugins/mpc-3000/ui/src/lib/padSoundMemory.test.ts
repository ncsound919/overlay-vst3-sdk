// @vitest-environment jsdom
import { beforeEach, describe, expect, it, vi } from 'vitest';
import {
  allPadSounds,
  lastPadSound,
  peekPendingBrowserQuery,
  savePadSound,
  setPendingBrowserQuery,
  soundSearchHint,
  takePendingBrowserQuery,
} from './padSoundMemory';

beforeEach(() => {
  localStorage.clear();
  sessionStorage.clear();
  vi.restoreAllMocks();
});

describe('pad sound memory', () => {
  it('remembers the last sound per pad', () => {
    expect(allPadSounds()).toEqual({});
    expect(lastPadSound(3)).toBeNull();

    savePadSound(3, { name: 'kick_808_01.wav', path: 'C:\\samples\\kick_808_01.wav' });
    savePadSound(8, { name: 'snare.wav', path: 'D:/samples/snare.wav' });

    expect(allPadSounds()).toEqual({
      3: { name: 'kick_808_01.wav', path: 'C:\\samples\\kick_808_01.wav' },
      8: { name: 'snare.wav', path: 'D:/samples/snare.wav' },
    });
    expect(lastPadSound(3)?.name).toBe('kick_808_01.wav');
    expect(lastPadSound(9)).toBeNull();
  });

  it('overwrites the entry for a pad that already has a sound', () => {
    savePadSound(1, { name: 'a.wav', path: 'a.wav' });
    savePadSound(1, { name: 'b.wav', path: 'b.wav' });
    expect(lastPadSound(1)).toEqual({ name: 'b.wav', path: 'b.wav' });
  });

  it('ignores corrupt or non-object storage values', () => {
    localStorage.setItem('mpc-pad-last-sound-v1', '{bad');
    expect(allPadSounds()).toEqual({});
    localStorage.setItem('mpc-pad-last-sound-v1', '"string"');
    expect(allPadSounds()).toEqual({});
    localStorage.setItem('mpc-pad-last-sound-v1', 'null');
    expect(allPadSounds()).toEqual({});
  });

  it('survives storage throwing', () => {
    vi.spyOn(Storage.prototype, 'getItem').mockImplementation(() => {
      throw new Error('blocked');
    });
    vi.spyOn(Storage.prototype, 'setItem').mockImplementation(() => {
      throw new Error('blocked');
    });
    expect(allPadSounds()).toEqual({});
    expect(lastPadSound(0)).toBeNull();
    expect(() => savePadSound(0, { name: 'x.wav', path: 'x.wav' })).not.toThrow();
    expect(peekPendingBrowserQuery()).toBeNull();
    expect(takePendingBrowserQuery()).toBeNull();
    expect(() => setPendingBrowserQuery('kick')).not.toThrow();
  });
});

describe('soundSearchHint', () => {
  it('takes the first token of the basename', () => {
    expect(soundSearchHint({ name: 'kick_808_01.wav', path: 'C:\\samples\\kick_808_01.wav' })).toBe('kick');
    expect(soundSearchHint({ name: 'deep-snare.wav', path: '/samples/deep-snare.wav' })).toBe('deep');
    expect(soundSearchHint({ name: 'clap 01.wav', path: 'clap 01.wav' })).toBe('clap');
  });

  it('falls back to the whole name when there is nothing to split', () => {
    expect(soundSearchHint({ name: 'cowbell', path: '' })).toBe('cowbell');
  });

  it('uses the name when the path has no basename', () => {
    expect(soundSearchHint({ name: 'rim', path: 'C:\\samples\\' })).toBe('rim');
  });
});

describe('pending browser query', () => {
  it('peeks without consuming and takes exactly once', () => {
    expect(peekPendingBrowserQuery()).toBeNull();
    expect(takePendingBrowserQuery()).toBeNull();

    setPendingBrowserQuery('kick');
    expect(peekPendingBrowserQuery()).toBe('kick');
    expect(peekPendingBrowserQuery()).toBe('kick');
    expect(takePendingBrowserQuery()).toBe('kick');
    expect(peekPendingBrowserQuery()).toBeNull();
    expect(takePendingBrowserQuery()).toBeNull();
  });
});
