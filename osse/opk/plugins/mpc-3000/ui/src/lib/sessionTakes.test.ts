/** @vitest-environment jsdom */
import { describe, expect, it } from 'vitest';
import { sessionSummaryFor, sessionTakeInfo } from './sessionTakes';

describe('sessionTakeInfo', () => {
  it('derives a fresh lane with no takes', () => {
    const info = sessionTakeInfo(['pat-1'], 'pat-1');
    expect(info).toMatchObject({
      baseSrc: 'pat-1',
      base: 'session-pat-1',
      maxN: 0,
      nextTakeId: 'session-pat-1::take-1',
      latestTakeId: null,
    });
  });
  it('labels summaries by generated lane, not run candidate index', () => {
    expect(sessionSummaryFor({ patternId: 'session-pat-1', styleArchetype: 'classic-melody', seed: 7 }, 'session-pat-1'))
      .toBe('Session classic-melody · seed 7');
    expect(sessionSummaryFor({ patternId: 'session-pat-1::take-3', styleArchetype: 'classic-bass', seed: 9 }, 'session-pat-1'))
      .toBe('Session classic-bass · seed 9 · take 3');
    expect(sessionSummaryFor({ patternId: 'session-other', styleArchetype: 'classic-melody', seed: 7 }, 'session-pat-1')).toBeNull();
    expect(sessionSummaryFor(null, 'session-pat-1')).toBeNull();
  });

  it('numbers takes and strips a take suffix from the source', () => {
    const info = sessionTakeInfo(
      ['pat-1', 'session-pat-1', 'session-pat-1::take-1', 'session-pat-1::take-3', 'session-other::take-2'],
      'session-pat-1::take-3',
    );
    expect(info.baseSrc).toBe('session-pat-1');
    expect(info.base).toBe('session-pat-1');
    expect(info.maxN).toBe(3);
    expect(info.nextTakeId).toBe('session-pat-1::take-4');
    expect(info.latestTakeId).toBe('session-pat-1::take-3');
  });
});
