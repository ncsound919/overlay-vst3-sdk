// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';

afterEach(() => {
  cleanup();
  try { localStorage.removeItem('mpc-step-rows'); } catch { /* jsdom storage optional */ }
});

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

import { applyEvent, getState, setLocalSlices } from '../state/store';
import { PerformanceWorkspace } from './PerformanceWorkspace';

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

const SLICES = Array.from({ length: 4 }, (_, i) => ({
  index: i,
  startFrame: i * 1000,
  endFrame: (i + 1) * 1000,
  confidence: 1,
}));

function restore() {
  setLocalSlices([]);
  applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'pattern' } });
}

afterEach(restore);

const role = (name: RegExp) => screen.getByRole('button', { name });

describe('step row roles', () => {
  test('the automatic source is marked when nothing is chosen', () => {
    setLocalSlices(SLICES);
    render(<PerformanceWorkspace />);
    expect(role(/^CHOPS/).getAttribute('aria-pressed')).toBe('true');
    expect(role(/^PADS/).getAttribute('aria-pressed')).toBe('false');
  });

  test('PADS takes the grid back from chops in one click', () => {
    setLocalSlices(SLICES);
    render(<PerformanceWorkspace />);
    fireEvent.click(role(/^PADS/));
    expect(role(/^PADS/).getAttribute('aria-pressed')).toBe('true');
    expect(role(/^CHOPS/).getAttribute('aria-pressed')).toBe('false');
    // Drum program rows are back: one row per pad, starting at A01.
    expect(screen.getByRole('rowheader', { name: /^A01 row options/ })).toBeTruthy();
  });

  test('CHOPS lists chops when a sliced sample is loaded', () => {
    setLocalSlices(SLICES);
    render(<PerformanceWorkspace />);
    fireEvent.click(role(/^CHOPS/));
    expect(screen.getByRole('rowheader', { name: /^S1 row options/ })).toBeTruthy();
  });

  test('CHOPS with no slices explains where chops come from', () => {
    setLocalSlices([]);
    render(<PerformanceWorkspace />);
    fireEvent.click(role(/^CHOPS/));
    expect(screen.getByText(/No chops yet/)).toBeTruthy();
  });

  test('SONG turns the rows into programs and instruments', () => {
    setLocalSlices(SLICES);
    render(<PerformanceWorkspace />);
    fireEvent.click(role(/^SONG/));
    expect(screen.getByRole('rowheader', { name: /^Pattern 1 row options/ })).toBeTruthy();
  });

  test('the chosen role survives a remount', () => {
    const first = render(<PerformanceWorkspace />);
    fireEvent.click(role(/^SONG/));
    first.unmount();
    render(<PerformanceWorkspace />);
    expect(role(/^SONG/).getAttribute('aria-pressed')).toBe('true');
  });
});
