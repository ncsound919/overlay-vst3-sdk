// @vitest-environment node
import { describe, expect, it } from 'vitest';
import { applyEvent, getState } from './store';

// The store is also driven from headless node tools, where there is no window
// to relay a measurement or a project snapshot to.
describe('store without a window', () => {
  it('applies window-relayed events without throwing', () => {
    expect(typeof window).toBe('undefined');
    const before = getState();
    expect(() =>
      applyEvent({ type: 'ZERO_CROSSING_RESULT', frame: 1, snappedFrame: 2, target: 'slice-0' }),
    ).not.toThrow();
    expect(() => applyEvent({ type: 'PROJECT_SNAPSHOT', payload: '{}' })).not.toThrow();
    expect(getState()).toBe(before);
  });
});
