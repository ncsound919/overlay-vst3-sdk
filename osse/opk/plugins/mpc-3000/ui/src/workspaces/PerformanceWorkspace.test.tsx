// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';

afterEach(() => cleanup());

vi.mock('../hooks/useEngine', () => ({
  engineActions: new Proxy(
    {},
    {
      get: () => vi.fn(),
    },
  ),
  useEngine: () => {},
}));

import { PerformanceWorkspace } from './PerformanceWorkspace';

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

describe('PerformanceWorkspace', () => {
  test('renders selected pad header', () => {
    render(<PerformanceWorkspace />);
    expect(screen.getByText('selected pad')).toBeTruthy();
    expect(screen.getByText('pads')).toBeTruthy();
  });

  test('renders play and sequence sections', () => {
    render(<PerformanceWorkspace />);
    expect(screen.getByText('play')).toBeTruthy();
    expect(screen.getByText('sequence')).toBeTruthy();
  });

  test('interacting with a control does not crash', () => {
    render(<PerformanceWorkspace />);
    const buttons = screen.getAllByRole('button');
    expect(buttons.length).toBeGreaterThan(0);
    fireEvent.click(buttons[0]);
    expect(screen.getByText('selected pad')).toBeTruthy();
  });
});
