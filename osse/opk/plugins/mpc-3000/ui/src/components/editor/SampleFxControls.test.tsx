// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { applyEvent } from '../../state/store';
import { engineActions } from '../../hooks/useEngine';
import { SampleFxControls } from './SampleFxControls';
import type { Vst3ParamInfo } from '../../types/protocol';

vi.mock('../../hooks/useEngine', () => ({
  engineActions: {
    requestVst3Params: vi.fn(),
    setVst3Param: vi.fn(),
  },
}));

afterEach(() => {
  cleanup();
  vi.clearAllMocks();
});

const params: Vst3ParamInfo[] = [
  { id: 'cutoff', name: 'Cutoff', category: 'Filter', rank: 2, value: 0.5 },
  { id: 'drive', name: 'Drive', category: 'Filter', rank: 1, value: 0.25 },
];

describe('SampleFxControls', () => {
  it('shows loading state and requests params on mount', () => {
    const onClose = vi.fn();
    render(<SampleFxControls instanceId="fx-loading" onClose={onClose} />);
    expect(screen.getByText('loading plugin parameters…')).toBeTruthy();
    expect(vi.mocked(engineActions.requestVst3Params)).toHaveBeenCalledWith('fx-loading');
    fireEvent.click(screen.getByRole('button', { name: 'Close plugin controls' }));
    expect(onClose).toHaveBeenCalledTimes(1);
  });

  it('renders grouped plugin controls once params arrive', () => {
    applyEvent({ type: 'VST3_PARAMS', instanceId: 'fx-1', params });
    render(<SampleFxControls instanceId="fx-1" />);
    expect(screen.getByText('plugin controls')).toBeTruthy();
    expect(screen.getByText('Filter')).toBeTruthy();
    expect(screen.getByText('Cutoff')).toBeTruthy();
    expect(screen.getByText('Drive')).toBeTruthy();
  });

  it('requests the new instance when the hosted instance changes', () => {
    applyEvent({ type: 'VST3_PARAMS', instanceId: 'fx-old', params });
    const view = render(<SampleFxControls instanceId="fx-old" />);
    expect(screen.getByText('plugin controls')).toBeTruthy();
    vi.mocked(engineActions.requestVst3Params).mockClear();

    view.rerender(<SampleFxControls instanceId="fx-new" />);
    expect(vi.mocked(engineActions.requestVst3Params)).toHaveBeenCalledWith('fx-new');
    expect(screen.getByText('loading plugin parameters…')).toBeTruthy();

    act(() => applyEvent({ type: 'VST3_PARAMS', instanceId: 'fx-new', params }));
    expect(screen.getByText('plugin controls')).toBeTruthy();
  });

  it('moving a knob forwards the new value to the engine', () => {
    applyEvent({ type: 'VST3_PARAMS', instanceId: 'fx-2', params });
    render(<SampleFxControls instanceId="fx-2" />);
    const knob = screen.getByRole('slider', { name: /Cutoff/ });
    fireEvent.keyDown(knob, { key: 'ArrowUp' });
    expect(vi.mocked(engineActions.setVst3Param)).toHaveBeenCalled();
    const [instanceId, paramId] = vi.mocked(engineActions.setVst3Param).mock.calls[0];
    expect(instanceId).toBe('fx-2');
    expect(paramId).toBe('cutoff');
  });
});
