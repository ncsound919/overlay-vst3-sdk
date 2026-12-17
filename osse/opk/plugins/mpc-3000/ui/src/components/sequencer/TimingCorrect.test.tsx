// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';

vi.mock('../../hooks/useEngine', () => ({
  engineActions: { quantizePattern: vi.fn() },
}));

import { engineActions } from '../../hooks/useEngine';
import { TimingCorrect } from './TimingCorrect';

afterEach(() => {
  cleanup();
  vi.clearAllMocks();
});

describe('TimingCorrect', () => {
  it('offers the MPC note values with 1/16 selected', () => {
    render(<TimingCorrect patternId="pat-1" />);
    for (const label of ['1/8', '1/16', '1/16T', '1/32']) {
      expect(screen.getByText(label)).toBeTruthy();
    }
    expect(screen.getByText('1/16').getAttribute('aria-pressed')).toBe('true');
  });

  it('quantizes the pattern at the chosen grid and strength', () => {
    render(<TimingCorrect patternId="pat-1" />);
    fireEvent.click(screen.getByText('1/32'));
    fireEvent.change(screen.getByLabelText('Timing correct strength percent'), { target: { value: '50' } });
    fireEvent.click(screen.getByLabelText('Timing correct: quantize pattern'));
    expect(vi.mocked(engineActions.quantizePattern)).toHaveBeenCalledWith('pat-1', 0.125, 0.5);
  });

  it('falls back to the active pattern when no id is passed', () => {
    render(<TimingCorrect />);
    fireEvent.click(screen.getByLabelText('Timing correct: quantize pattern'));
    // Store default: transport.activePatternId is pat-1, default 1/16 at 100%.
    expect(vi.mocked(engineActions.quantizePattern)).toHaveBeenCalledWith('pat-1', 0.25, 1);
  });
});
