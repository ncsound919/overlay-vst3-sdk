// @vitest-environment jsdom
import { describe, expect, it } from 'vitest';
import { describeNextAction, nextActionLabel, nextWorkspace, stageForWorkspace, STAGES } from './workflow';

describe('production workflow (FL + MPC guide)', () => {
  it('covers every core screen in four steps', () => {
    const covered = new Set(STAGES.flatMap((s) => s.workspaces));
    for (const id of ['browser', 'editor', 'performance', 'piano-roll', 'playlist', 'mixer'] as const) {
      expect(covered.has(id)).toBe(true);
    }
  });

  it('maps advanced screens outside the flow', () => {
    expect(stageForWorkspace('mixology')).toBeNull();
    expect(stageForWorkspace('synths')).toBeNull();
    expect(stageForWorkspace('editor')).toBe('chop');
    expect(stageForWorkspace('browser')).toBe('find');
  });

  it('walks forward like the MPC: sample -> chop -> pads -> pattern', () => {
    expect(nextWorkspace('browser')).toBe('editor');
    expect(nextWorkspace('editor')).toBe('performance');
    expect(nextWorkspace('performance')).toBe('piano-roll');
    expect(nextWorkspace('piano-roll')).toBe('playlist');
    expect(nextWorkspace('playlist')).toBe('mixer');
    expect(nextWorkspace('mixer')).toBeNull();
  });

  it('names one next click for each production state', () => {
    expect(describeNextAction({ hasSample: false, sliceCount: 0, committedToPads: false, hasPattern: false }))
      .toMatch(/Import/i);
    expect(describeNextAction({ hasSample: true, sliceCount: 0, committedToPads: false, hasPattern: false }))
      .toMatch(/Chop/i);
    expect(describeNextAction({ hasSample: true, sliceCount: 8, committedToPads: false, hasPattern: false }))
      .toMatch(/Send to pads/i);
    expect(describeNextAction({ hasSample: true, sliceCount: 8, committedToPads: true, hasPattern: false }))
      .toMatch(/Play/i);
    expect(describeNextAction({ hasSample: true, sliceCount: 8, committedToPads: true, hasPattern: true }))
      .toMatch(/Arrange/i);
  });

  it('labels the one-tap action for each production state', () => {
    const states = [
      { hasSample: false, sliceCount: 0, committedToPads: false, hasPattern: false },
      { hasSample: true, sliceCount: 0, committedToPads: false, hasPattern: false },
      { hasSample: true, sliceCount: 8, committedToPads: false, hasPattern: false },
      { hasSample: true, sliceCount: 8, committedToPads: true, hasPattern: false },
      { hasSample: true, sliceCount: 8, committedToPads: true, hasPattern: true },
    ];
    expect(states.map(nextActionLabel)).toEqual(['Import', 'Chop it', 'To pads', 'Play', 'Arrange']);
  });
});
