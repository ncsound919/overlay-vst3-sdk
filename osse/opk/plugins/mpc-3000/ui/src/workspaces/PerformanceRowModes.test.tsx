// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen, within } from '@testing-library/react';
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
import { applyEvent, getState, setLocalSlices } from '../state/store';
import { PerformanceWorkspace } from './PerformanceWorkspace';

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

const SLICES = Array.from({ length: 8 }, (_, i) => ({
  index: i,
  startFrame: i * 1000,
  endFrame: (i + 1) * 1000,
  confidence: 1,
}));

function restoreTransport() {
  applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'pattern' } });
}

const BASE_SEQUENCER = getState().sequencer;
function restoreSequencer() {
  applyEvent({ type: 'SEQUENCER_STATE', sequencer: BASE_SEQUENCER });
}

const HOSTED = {
  instanceId: 'inst-1', pluginId: 'serum', name: 'Serum', vendor: 'x', category: 'Synth',
  role: 'instrument' as const, status: 'loaded' as const, bypassed: false,
  latencySamples: 0, latencyMs: 0, editorOpen: false,
};

function setHosted(empty: boolean) {
  applyEvent({ type: 'PLUGIN_HOST_STATE', state: { ...getState().pluginHost, hosted: empty ? [] : [HOSTED] } });
}

afterEach(() => {
  vi.useRealTimers();
  setLocalSlices([]);
  restoreTransport();
  restoreSequencer();
  setHosted(true);
  vi.clearAllMocks();
});

describe('Perform step row modes', () => {
  test('chopped sample shows one row per chop', () => {
    setLocalSlices(SLICES);
    render(<PerformanceWorkspace />);
    const steps = screen.getByLabelText('Steps');
    expect(within(steps).getAllByRole('rowheader')).toHaveLength(8);
    expect(within(steps).getByRole('rowheader', { name: /S1 row options/ })).toBeTruthy();
    expect(steps.textContent).toMatch(/8 chops/);
  });

  test('chopped row toggle writes the chop pitch and auditions its pad', () => {
    setLocalSlices(SLICES);
    render(<PerformanceWorkspace />);
    // Step 2 (beat 0.25) of slice 1 is empty in default pat-1.
    fireEvent.click(screen.getByLabelText('Step 2 S1, off'));
    const setNotes = vi.mocked(engineActions.setPatternNotes);
    expect(setNotes).toHaveBeenCalledTimes(1);
    expect(setNotes.mock.calls[0][0]).toBe('pat-1');
    const next = setNotes.mock.calls[0][1] as { pitch: number; startBeat: number }[];
    expect(next.find((n) => n.pitch === 0 && n.startBeat === 0.25)).toBeTruthy();
    // Chops preview straight from the sample: no bake needed.
    expect(vi.mocked(engineActions.auditionSlice)).toHaveBeenCalledWith(0);
    expect(vi.mocked(engineActions.triggerPad)).not.toHaveBeenCalled();
  });

  test('chop row menu offers slice audition without baking', () => {
    setLocalSlices(SLICES);
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByLabelText('S1 row options: swing and nudge'));
    fireEvent.click(within(screen.getByRole('dialog')).getByText('▶ Pad'));
    expect(vi.mocked(engineActions.auditionSlice)).toHaveBeenCalledWith(0);
  });

  test('song mode shows one row per program', () => {
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    const steps = screen.getByLabelText('Steps');
    // Default sequencer holds a single drum pattern.
    expect(within(steps).getAllByRole('rowheader')).toHaveLength(1);
    expect(steps.textContent).toMatch(/Song · 1 program/);
  });

  test('song program row opens a mini menu with session musician', () => {
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByLabelText('Pattern 1 row options: swing and nudge'));
    const dialog = screen.getByRole('dialog');
    expect(within(dialog).getByText('Piano Roll')).toBeTruthy();
    expect(within(dialog).getByText('Duplicate')).toBeTruthy();
    expect(within(dialog).getByText('Q 16ths')).toBeTruthy();
    expect(within(dialog).getByText('session musician')).toBeTruthy();
    fireEvent.click(within(dialog).getByText('Session'));
    expect(vi.mocked(engineActions.applySessionPlayer)).toHaveBeenCalledWith(expect.objectContaining({
      sourcePatternId: 'pat-1',
      generatedPatternId: 'session-pat-1',
    }));
    // Close the loop: the fresh lane is selected so it appears in the grid.
    expect(vi.mocked(engineActions.selectPattern)).toHaveBeenCalledWith('session-pat-1');
  });

  test('song mini menu promotes the latest take without leaving Perform', () => {
    const seq = getState().sequencer;
    const take = { id: 'session-pat-1::take-1', name: 'Take 1', color: '#fff', lengthBeats: 16, channelId: 'generated.session', laneKind: 'melodic' as const, notes: [] };
    applyEvent({ type: 'SEQUENCER_STATE', sequencer: { ...seq, patterns: [...seq.patterns, take] } });
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByLabelText('Pattern 1 row options: swing and nudge'));
    fireEvent.click(within(screen.getByRole('dialog')).getByText('Promote take 1'));
    expect(vi.mocked(engineActions.promoteGeneratedTake)).toHaveBeenCalledWith('session-pat-1::take-1', 'session-pat-1');
    expect(vi.mocked(engineActions.selectPattern)).toHaveBeenCalledWith('session-pat-1');
  });

  test('song filter narrows the grid to matching programs', () => {
    setHosted(false);
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    const steps = screen.getByLabelText('Steps');
    expect(within(steps).getAllByRole('rowheader')).toHaveLength(2);
    fireEvent.change(screen.getByLabelText('Filter song programs'), { target: { value: 'ser' } });
    expect(within(steps).getAllByRole('rowheader')).toHaveLength(1);
    expect(within(steps).getByRole('rowheader', { name: /Serum row options/ })).toBeTruthy();
    fireEvent.change(screen.getByLabelText('Filter song programs'), { target: { value: '' } });
    expect(within(steps).getAllByRole('rowheader')).toHaveLength(2);
  });

  test('arrow keys walk the menu, Enter auditions the open row', () => {
    render(<PerformanceWorkspace />);
    fireEvent.keyDown(window, { key: 'ArrowDown' });
    expect(screen.getByRole('dialog', { name: 'Row groove A01' })).toBeTruthy();
    fireEvent.keyDown(window, { key: 'ArrowDown' });
    expect(screen.getByRole('dialog', { name: 'Row groove A02' })).toBeTruthy();
    fireEvent.keyDown(window, { key: 'Enter' });
    expect(vi.mocked(engineActions.triggerPad)).toHaveBeenCalledWith(1, 100);
  });

  test('song mini menu duplicates the program without leaving Perform', () => {
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByLabelText('Pattern 1 row options: swing and nudge'));
    fireEvent.click(within(screen.getByRole('dialog')).getByText('Duplicate'));
    const upsert = vi.mocked(engineActions.upsertPattern);
    expect(upsert).toHaveBeenCalledTimes(1);
    const copy = upsert.mock.calls[0][0];
    expect(copy.name).toBe('Pattern 1 Copy');
    expect(copy.notes).toHaveLength(8);
    expect(vi.mocked(engineActions.selectPattern)).toHaveBeenCalledWith(copy.id);
  });

  test('song instrument row opens a bare audition menu', () => {
    // The audition releases its note on a timer; run it inside this test so it
    // cannot land on the next test's "never called" assertion.
    vi.useFakeTimers();
    setHosted(false);
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    const steps = screen.getByLabelText('Steps');
    expect(within(steps).getAllByRole('rowheader')).toHaveLength(2);
    fireEvent.click(screen.getByLabelText('Serum row options: swing and nudge'));
    const dialog = screen.getByRole('dialog');
    // No groove knobs, no erase, no session: audition plus editor jump only.
    expect(within(dialog).queryByText('session musician')).toBeNull();
    expect(within(dialog).queryByText('Erase row')).toBeNull();
    fireEvent.click(within(dialog).getByText('▶ Pad'));
    expect(vi.mocked(engineActions.synthNote)).toHaveBeenCalledWith(60, 100, true, 'inst-1');
    act(() => { vi.advanceTimersByTime(120); });
    // The note-on is matched by a note-off even when the menu is left.
    expect(vi.mocked(engineActions.synthNote)).toHaveBeenLastCalledWith(60, 0, false, 'inst-1');
    fireEvent.click(within(dialog).getByText('FX \u2192'));
    expect(vi.mocked(engineActions.setVst3Editor)).toHaveBeenCalledWith('inst-1', true);
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('fx');
  });

  test('bypassed instrument row offers un-bypass instead of audition', () => {
    const bypassed = { ...HOSTED, instanceId: 'inst-b', name: 'Bypassed', bypassed: true };
    applyEvent({ type: 'PLUGIN_HOST_STATE', state: { ...getState().pluginHost, hosted: [bypassed] } });
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByLabelText('Bypassed row options: swing and nudge'));
    const dialog = screen.getByRole('dialog');
    expect(within(dialog).queryByText('▶ Pad')).toBeNull();
    expect(within(dialog).getByText('Un-bypass to hear')).toBeTruthy();
    fireEvent.click(within(dialog).getByText('Un-bypass to hear'));
    expect(vi.mocked(engineActions.setVst3Bypass)).toHaveBeenCalledWith('inst-b', false);
    expect(vi.mocked(engineActions.synthNote)).not.toHaveBeenCalled();
  });

  test('keyboard nudge on a hosted instrument row leaves the drum lane alone', () => {
    setHosted(false);
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByLabelText('Serum row options: swing and nudge'));
    fireEvent.keyDown(window, { key: 'ArrowRight' });
    expect(vi.mocked(engineActions.setPatternNotes)).not.toHaveBeenCalled();
  });

  test('song program menu quantizes its own program', () => {
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByLabelText('Pattern 1 row options: swing and nudge'));
    fireEvent.click(within(screen.getByRole('dialog')).getByText('Q 16ths'));
    expect(vi.mocked(engineActions.quantizePattern)).toHaveBeenCalledWith('pat-1', 0.25, 1);
  });

  test('song program row toggles its own pattern lane', () => {
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'song' } });
    render(<PerformanceWorkspace />);
    // Step 1 (beat 0) carries pitch 0 in default pat-1 → removal.
    fireEvent.click(screen.getByLabelText('Step 1 Pattern 1, on'));
    const setNotes = vi.mocked(engineActions.setPatternNotes);
    expect(setNotes).toHaveBeenCalledTimes(1);
    expect(setNotes.mock.calls[0][0]).toBe('pat-1');
    const next = setNotes.mock.calls[0][1] as { pitch: number; startBeat: number }[];
    expect(next).toHaveLength(7);
  });
});
