// @vitest-environment jsdom
import { describe, expect, it } from 'vitest';
import { normalizeSection, sectionAt, snapshotClips, suggestArrangementName, suggestSectionName } from './arrange';

describe('normalizeSection', () => {
  it('clamps negative starts and sub-beat lengths', () => {
    expect(normalizeSection({ startBeat: -4, lengthBeats: 0.2 })).toEqual({ startBeat: 0, lengthBeats: 1 });
  });

  it('rounds to centibeats', () => {
    expect(normalizeSection({ startBeat: 4.123, lengthBeats: 8 })).toEqual({ startBeat: 4.12, lengthBeats: 8 });
  });

  it('falls back on non-finite input', () => {
    expect(normalizeSection({ startBeat: NaN, lengthBeats: Infinity })).toEqual({ startBeat: 0, lengthBeats: 1 });
  });
});

describe('suggestSectionName / suggestArrangementName', () => {
  it('numbers from the list size and skips taken labels', () => {
    expect(suggestSectionName([])).toBe('Section 1');
    expect(suggestSectionName([{ name: 'Section 1' }, { name: 'Section 2' }])).toBe('Section 3');
    expect(suggestSectionName([{ name: 'Intro' }])).toBe('Section 2');
  });

  it('suggests arrangement names the same way', () => {
    expect(suggestArrangementName([])).toBe('Arrangement 1');
    expect(suggestArrangementName([{ name: 'Arrangement 1' }])).toBe('Arrangement 2');
  });
});

describe('sectionAt', () => {
  const sections = [
    { id: 's1', name: 'Intro', startBeat: 0, lengthBeats: 16 },
    { id: 's2', name: 'Verse', startBeat: 16, lengthBeats: 16 },
  ];

  it('finds the containing section and returns null outside', () => {
    expect(sectionAt(sections, 4)?.id).toBe('s1');
    expect(sectionAt(sections, 16)?.id).toBe('s2');
    expect(sectionAt(sections, 40)).toBeNull();
  });
});

describe('snapshotClips', () => {
  it('copies the list so later edits do not leak into the snapshot', () => {
    const clips = [{ id: 'c1', patternId: 'p1', trackIndex: 0, startBeat: 0, lengthBeat: 4, offsetBeat: 0 }];
    const snap = snapshotClips(clips);
    clips[0].startBeat = 99;
    expect(snap[0].startBeat).toBe(0);
    expect(snap).not.toBe(clips);
  });
});
