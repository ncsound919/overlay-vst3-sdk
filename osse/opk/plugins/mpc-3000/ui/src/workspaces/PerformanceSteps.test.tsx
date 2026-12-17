// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen, within } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';

afterEach(() => cleanup());

// Stable fn per key: render-safe like a Proxy, assertion-safe like an object.
vi.mock('../hooks/useEngine', () => {
  const fns = new Map<string, ReturnType<typeof vi.fn>>();
  return {
    engineActions: new Proxy(
      {},
      {
        get: (_t, key: string) => {
          if (!fns.has(key)) fns.set(key, vi.fn());
          return fns.get(key);
        },
      },
    ),
    useEngine: () => {},
  };
});

import { engineActions } from '../hooks/useEngine';
import { applyEvent } from '../state/store';
import { PerformanceWorkspace } from './PerformanceWorkspace';

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

describe('Perform: pads and steps side by side', () => {
  test('steps panel writes into the same pattern the pads play', () => {
    render(<PerformanceWorkspace />);
    const steps = screen.getByLabelText('Steps');
    expect(within(steps).getByRole('grid', { name: 'Step sequencer' })).toBeTruthy();
    // 16 pad rows like the pad grid.
    expect(within(steps).getAllByRole('rowheader')).toHaveLength(16);
    // Header names the pattern both surfaces share (default drum pattern).
    expect(steps.textContent).toMatch(/Pattern 1/);
  });

  test('tapping an empty step adds a note and auditions the pad', () => {
    render(<PerformanceWorkspace />);
    // Default pat-1: pitch 1 is empty everywhere; step 1 = beat 0.
    fireEvent.click(screen.getByLabelText('Step 1 A02, off'));
    const setNotes = vi.mocked(engineActions.setPatternNotes);
    expect(setNotes).toHaveBeenCalledTimes(1);
    const [patternId, next] = setNotes.mock.calls[0] as [string, { pitch: number; startBeat: number }[]];
    expect(patternId).toBe('pat-1');
    expect(next).toHaveLength(9);
    expect(next.find((n) => n.pitch === 1 && n.startBeat === 0)).toBeTruthy();
    // ...and you hear the pad the moment the step lands.
    expect(vi.mocked(engineActions.triggerPad)).toHaveBeenCalledWith(1, 100);
  });

  test('tapping a filled step removes it', () => {
    render(<PerformanceWorkspace />);
    // Default pat-1 opens with pitch 0 on beat 0.
    fireEvent.click(screen.getByLabelText('Step 1 A01, on'));
    const setNotes = vi.mocked(engineActions.setPatternNotes);
    expect(setNotes).toHaveBeenCalledTimes(1);
    const next = setNotes.mock.calls[0][1] as { pitch: number; startBeat: number }[];
    expect(next).toHaveLength(7);
    expect(next.find((n) => n.pitch === 0 && n.startBeat === 0)).toBeUndefined();
  });

  test('the selected pads row lights in the grid', () => {
    render(<PerformanceWorkspace />);
    const steps = screen.getByLabelText('Steps');
    const headers = within(steps).getAllByRole('rowheader');
    // Default selectedPad is 0 -> pitch 0 row carries the marker.
    expect(headers[0].getAttribute('aria-current')).toBe('true');
    expect(headers[1].getAttribute('aria-current')).toBeNull();
  });

  test('a pad hit lights its step row while it sounds', () => {
    applyEvent({ type: 'PAD_STATE', pad: 2, active: true, voices: 1 });
    render(<PerformanceWorkspace />);
    const steps = screen.getByLabelText('Steps');
    const headers = within(steps).getAllByRole('rowheader');
    // Pad A03 / chop S3 is row 2 of the grid.
    expect(headers[2].getAttribute('data-sounding')).toBe('true');
    expect(headers[1].getAttribute('data-sounding')).toBeNull();
    applyEvent({ type: 'PAD_STATE', pad: 2, active: false, voices: 0 });
  });
});
