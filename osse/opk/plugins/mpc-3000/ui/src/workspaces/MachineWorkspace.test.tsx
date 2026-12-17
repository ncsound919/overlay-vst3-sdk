// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';

afterEach(() => cleanup());

vi.mock('../hooks/useEngine', () => ({
  engineActions: { machineKey: vi.fn() },
  useEngine: () => {},
}));

import { engineActions } from '../hooks/useEngine';
import { MachineWorkspace } from './MachineWorkspace';

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

describe('MachineWorkspace', () => {
  test('renders soft keys and navigates fields', () => {
    render(<MachineWorkspace />);
    expect(screen.getByText('Soft keys')).toBeTruthy();
    for (const label of ['MAIN', 'PROGRAM', 'SEQ', 'MIX', 'FX']) {
      expect(screen.getByText(label)).toBeTruthy();
    }
    fireEvent.click(screen.getByText('MAIN'));
    expect((engineActions.machineKey as ReturnType<typeof vi.fn>)).toHaveBeenCalledWith(2);
    fireEvent.click(screen.getByLabelText('Previous field'));
    expect((engineActions.machineKey as ReturnType<typeof vi.fn>)).toHaveBeenCalledWith(0);
    fireEvent.click(screen.getByLabelText('Next field'));
    expect((engineActions.machineKey as ReturnType<typeof vi.fn>)).toHaveBeenCalledWith(1);
  });

  test('sends a machine key for every soft key', () => {
    render(<MachineWorkspace />);
    const softKeys: [string, number][] = [
      ['MAIN', 2],
      ['PROGRAM', 3],
      ['SEQ', 4],
      ['MIX', 5],
      ['FX', 6],
    ];
    for (const [label, code] of softKeys) {
      fireEvent.click(screen.getByText(label));
      expect((engineActions.machineKey as ReturnType<typeof vi.fn>)).toHaveBeenLastCalledWith(code);
    }
  });

  test('explains the framebuffer contract', () => {
    render(<MachineWorkspace />);
    expect(screen.getByText('Why this pane exists')).toBeTruthy();
    expect(screen.getByText('Contract')).toBeTruthy();
    expect(screen.getByText(/240×64 framebuffer/)).toBeTruthy();
  });
});
