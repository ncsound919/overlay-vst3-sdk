// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, test, vi } from 'vitest';

const engine = vi.hoisted(() => ({
  setPerformance: vi.fn(),
  eraseEvents: vi.fn(),
  clearPad: vi.fn(),
  queueSequence: vi.fn(),
  machineKey: vi.fn(),
  selectWorkspace: vi.fn(),
  selectPad: vi.fn(),
  triggerPad: vi.fn(),
  auditionSlice: vi.fn(),
  synthNote: vi.fn(),
  setPatternNotes: vi.fn(),
  selectPattern: vi.fn(),
  upsertPattern: vi.fn(),
  quantizePattern: vi.fn(),
  applySessionPlayer: vi.fn(),
  promoteGeneratedTake: vi.fn(),
  setVst3Bypass: vi.fn(),
  setVst3Editor: vi.fn(),
  setVst3Params: vi.fn(),
  selectMixerChannel: vi.fn(),
  importSampleToPad: vi.fn(),
  setPadProgram: vi.fn(),
  setParamNormalised: vi.fn(),
}));

vi.mock('../hooks/useEngine', () => ({ engineActions: engine, useEngine: () => {} }));

import { applyPreset, setSectionVisible } from '../lib/preferences';
import { applyEvent, getState } from '../state/store';
import { PerformanceWorkspace } from './PerformanceWorkspace';

beforeEach(() => {
  for (const section of ['performance.controls', 'performance.display', 'performance.voice', 'performance.pads', 'performance.steps']) {
    setSectionVisible(section as never, true);
  }
});

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

function withSlices(count = 3): void {
  applyEvent({
    type: 'SLICES_UPDATED',
    sampleId: 's-perf',
    slices: Array.from({ length: count }, (_, index) => ({
      index,
      startFrame: index * 1000,
      endFrame: index * 1000 + 1000,
      confidence: 1,
    })),
  });
}

function twoPatterns(): void {
  const sequencer = getState().sequencer;
  const base = sequencer.patterns[0];
  applyEvent({
    type: 'SEQUENCER_STATE',
    sequencer: {
      ...sequencer,
      patterns: [
        base,
        {
          ...base,
          id: 'pat-2',
          name: 'Bass Program',
          laneKind: 'melodic',
          notes: [{ id: 'b1', pitch: 40, startBeat: 0, lengthBeat: 1, velocity: 100 }],
        },
      ],
    },
  });
}

afterEach(() => {
  cleanup();
  applyPreset('simple');
  localStorage.clear();
  applyEvent({ type: 'PERFORMANCE_STATE', performance: { ...getState().performance, halfLevel: false, fullLevel: false, noteRepeatEnabled: false, noteRepeatRate: '1/16', sixteenLevelsMode: 'off', padMuteMode: false } });
  applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playMode: 'pattern', activePatternId: 'pat-1', queuedPatternId: null } });
  applyEvent({ type: 'SLICES_UPDATED', sampleId: 's-perf', slices: [] });
  vi.clearAllMocks();
});

describe('PerformanceWorkspace controls', () => {
  test('toggles note repeat, levels, mute mode and pad actions', () => {
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByTitle('Hold pads to repeat notes at the selected rate'));
    expect(engine.setPerformance).toHaveBeenLastCalledWith({ noteRepeatEnabled: true });

    fireEvent.change(screen.getByLabelText('Note repeat rate'), { target: { value: '1/4' } });
    expect(engine.setPerformance).toHaveBeenLastCalledWith({ noteRepeatRate: '1/4' });

    fireEvent.click(screen.getByTitle('Half level: pads play at reduced velocity'));
    expect(engine.setPerformance).toHaveBeenLastCalledWith({ halfLevel: true, fullLevel: false });
    fireEvent.click(screen.getByTitle('Full level: pads play at max velocity'));
    expect(engine.setPerformance).toHaveBeenLastCalledWith({ fullLevel: true, halfLevel: false });

    fireEvent.change(screen.getByLabelText('16 levels mode'), { target: { value: 'velocity' } });
    expect(engine.setPerformance).toHaveBeenLastCalledWith({ sixteenLevelsMode: 'velocity', sixteenLevelsPad: 0 });
    act(() => {
      applyEvent({
        type: 'PERFORMANCE_STATE',
        performance: { ...getState().performance, sixteenLevelsMode: 'velocity', sixteenLevelsPad: 0 },
      });
    });
    expect(screen.getByText('src 01')).toBeTruthy();

    fireEvent.click(screen.getByTitle('Pad mute mode: click pads to mute/unmute'));
    expect(engine.setPerformance).toHaveBeenLastCalledWith({ padMuteMode: true });

    fireEvent.click(screen.getByTitle('Erase events for selected pad in active pattern loop region'));
    expect(engine.eraseEvents).toHaveBeenCalledWith(0);
    fireEvent.click(screen.getByTitle('Clear sample assignment from selected pad'));
    expect(engine.clearPad).toHaveBeenCalledWith(0);
  });

  test('toggles the step audition and persists it', () => {
    render(<PerformanceWorkspace />);
    const aud = screen.getByTitle(/Step taps audition the pad/);
    expect(aud.getAttribute('aria-pressed')).toBe('true');
    fireEvent.click(aud);
    expect(localStorage.getItem('mpc-audition-fx')).toBe('0');
    expect(screen.getByTitle(/Silent step entry/)).toBeTruthy();
    fireEvent.click(screen.getByTitle(/Silent step entry/));
    expect(localStorage.getItem('mpc-audition-fx')).toBe('1');
  });

  test('edits the pad program filter type, cutoff and resonance', () => {
    render(<PerformanceWorkspace />);
    const voice = screen.getByText('pad program filter').closest('section') as HTMLElement;

    fireEvent.change(voice.querySelector('select')!, { target: { value: 'highpass' } });
    expect(engine.setPadProgram).toHaveBeenCalledWith(0, { filterType: 'highpass' });

    const ranges = voice.querySelectorAll<HTMLInputElement>('input[type="range"]');
    fireEvent.change(ranges[0], { target: { value: '8000' } });
    expect(engine.setPadProgram).toHaveBeenLastCalledWith(0, { filterCutoffHz: 8000 });
    fireEvent.change(ranges[1], { target: { value: '0.5' } });
    expect(engine.setPadProgram).toHaveBeenLastCalledWith(0, { filterRes: 0.5 });
  });

  test('sizes the voice knobs from the measured panel width', () => {
    const original = (globalThis as unknown as { ResizeObserver: unknown }).ResizeObserver;
    const callbacks: ResizeObserverCallback[] = [];
    class CapturingResizeObserver {
      constructor(cb: ResizeObserverCallback) { callbacks.push(cb); }
      observe() {}
      unobserve() {}
      disconnect() {}
    }
    (globalThis as unknown as { ResizeObserver: unknown }).ResizeObserver = CapturingResizeObserver;
    try {
      render(<PerformanceWorkspace />);
      const voice = screen.getByText('pad program filter').closest('section') as HTMLElement;
      const widthOf = () => voice.querySelector('svg[aria-hidden="true"]')?.getAttribute('width');
      expect(widthOf()).toBe('44');

      act(() => {
        for (const cb of callbacks) {
          cb([{ contentRect: { width: 700 } } as ResizeObserverEntry], {} as ResizeObserver);
        }
      });
      expect(widthOf()).toBe('56');
    } finally {
      (globalThis as unknown as { ResizeObserver: unknown }).ResizeObserver = original;
    }
  });

  test('falls back to pad rows when the stored row role is unreadable', () => {
    const getItem = vi.spyOn(Storage.prototype, 'getItem').mockImplementation(() => {
      throw new Error('blocked');
    });
    try {
      render(<PerformanceWorkspace />);
      expect(screen.getByRole('button', { name: 'PADS' }).getAttribute('aria-pressed')).toBe('true');
      expect(screen.getAllByRole('gridcell').length).toBeGreaterThan(0);
    } finally {
      getItem.mockRestore();
    }
  });

  test('queues the next pattern from the sequence select', () => {
    const { container } = render(<PerformanceWorkspace />);
    const queue = Array.from(container.querySelectorAll('select')).find((select) =>
      Array.from(select.options).some((option) => option.textContent === 'Pattern 1'),
    ) as HTMLSelectElement;
    fireEvent.change(queue, { target: { value: 'pat-1' } });
    expect(engine.queueSequence).toHaveBeenCalledWith('pat-1');
  });

  test('drives the machine fields and soft keys', () => {
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByLabelText('Previous field'));
    expect(engine.machineKey).toHaveBeenLastCalledWith(0);
    fireEvent.click(screen.getByLabelText('Next field'));
    expect(engine.machineKey).toHaveBeenLastCalledWith(1);
    fireEvent.click(screen.getByText('F1'));
    expect(engine.machineKey).toHaveBeenLastCalledWith(2);
    fireEvent.click(screen.getByText('F6'));
    expect(engine.machineKey).toHaveBeenLastCalledWith(7);
  });
});

describe('PerformanceWorkspace step-row roles', () => {
  test('switches PADS, CHOPS and SONG and persists the choice', () => {
    render(<PerformanceWorkspace />);
    const pads = screen.getByRole('button', { name: 'PADS' });
    expect(pads.getAttribute('aria-pressed')).toBe('true');

    fireEvent.click(screen.getByRole('button', { name: 'CHOPS' }));
    expect(screen.getByText(/No chops yet/)).toBeTruthy();
    expect(localStorage.getItem('mpc-step-rows')).toBe('chops');

    fireEvent.click(screen.getByRole('button', { name: 'SONG' }));
    expect(localStorage.getItem('mpc-step-rows')).toBe('song');
    expect(screen.getByText(/Song · 1 program/)).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'PADS' }));
    expect(localStorage.getItem('mpc-step-rows')).toBe('pads');
  });

  test('auto-role follows play mode and slice count', () => {
    withSlices(2);
    render(<PerformanceWorkspace />);
    // Slices suggest CHOPS until the user picks a role.
    expect(screen.getByText(/2 chops/)).toBeTruthy();

    act(() => {
      applyEvent({
        type: 'TRANSPORT_STATE',
        state: { ...getState().transport, playMode: 'song' },
      });
    });
    // Song mode wins over the slice suggestion.
    expect(screen.getByText(/Song ·/)).toBeTruthy();
  });

  test('filters song programs from the header input', () => {
    twoPatterns();
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SONG' }));
    const filter = screen.getByLabelText('Filter song programs');
    fireEvent.change(filter, { target: { value: 'zzz' } });
    expect(screen.getByText(/No programs match/)).toBeTruthy();
    fireEvent.change(filter, { target: { value: 'bass' } });
    expect(screen.queryByText(/No programs match/)).toBeNull();
    expect(screen.getByText(/Bass Program/)).toBeTruthy();
  });
});

describe('PerformanceWorkspace row groove popup', () => {
  test('opens from the row header and nudges the row', () => {
    render(<PerformanceWorkspace />);
    expect(screen.getAllByRole('gridcell').length).toBeGreaterThan(0);
    fireEvent.click(screen.getAllByRole('rowheader')[0]);
    const dialog = screen.getByRole('dialog');
    expect(dialog).toBeTruthy();

    fireEvent.change(screen.getByLabelText(/swing percent/), { target: { value: '61' } });
    expect(engine.setPatternNotes).toHaveBeenCalledWith('pat-1', expect.any(Array));
    const shifted = vi.mocked(engine.setPatternNotes).mock.calls.at(-1)?.[1] as { startBeat: number }[];
    expect(shifted.some((note) => note.startBeat > 0.25)).toBe(true);

    fireEvent.click(screen.getByTitle("Remove this row's steps from the pattern"));
    expect(engine.setPatternNotes).toHaveBeenCalledTimes(2);

    fireEvent.click(screen.getByTitle('Hear this row'));
    expect(engine.triggerPad).toHaveBeenCalledWith(0, 100);

    fireEvent.click(screen.getByLabelText('Close row groove'));
    expect(screen.queryByRole('dialog')).toBeNull();

    // FX closes the menu and jumps to the rack.
    fireEvent.click(screen.getAllByRole('rowheader')[0]);
    fireEvent.click(screen.getByTitle('Open FX rack for this channel'));
    expect(engine.selectWorkspace).toHaveBeenCalledWith('fx');
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  test('opens with the keyboard and walks rows plus presets', () => {
    render(<PerformanceWorkspace />);
    fireEvent.keyDown(window, { key: 'ArrowDown' });
    expect(screen.getByRole('dialog')).toBeTruthy();
    fireEvent.keyDown(window, { key: 'ArrowDown' });
    fireEvent.keyDown(window, { key: 'ArrowUp' });

    fireEvent.click(screen.getByLabelText('Swing preset 61 percent'));
    expect(engine.setPatternNotes).toHaveBeenCalled();

    fireEvent.keyDown(window, { key: 'ArrowRight' });
    expect(engine.setPatternNotes).toHaveBeenCalled();
    const calls = vi.mocked(engine.setPatternNotes).mock.calls.length;
    fireEvent.keyDown(window, { key: 'ArrowRight', shiftKey: true });
    expect(vi.mocked(engine.setPatternNotes).mock.calls.length).toBeGreaterThan(calls);

    fireEvent.keyDown(window, { key: 'Enter' });
    expect(engine.triggerPad).toHaveBeenCalled();
  });

  test('keyboard nudges stop at half a 16th in both directions', () => {
    render(<PerformanceWorkspace />);
    fireEvent.keyDown(window, { key: 'ArrowDown' });
    const nudge = () => screen.getByLabelText('A01 nudge ticks') as HTMLInputElement;
    // Shift+Right is +10 ticks a press, so two presses want +20 and stop at +12.
    for (let i = 0; i < 2; i += 1) fireEvent.keyDown(window, { key: 'ArrowRight', shiftKey: true });
    expect(nudge().value).toBe('12');

    // Extra nudges in the same direction stay clamped instead of wrapping.
    fireEvent.keyDown(window, { key: 'ArrowRight', shiftKey: true });
    expect(nudge().value).toBe('12');

    // 5 × Shift+Left from +12 reaches −12 and stays there.
    for (let i = 0; i < 5; i += 1) fireEvent.keyDown(window, { key: 'ArrowLeft', shiftKey: true });
    expect(nudge().value).toBe('-12');
    fireEvent.keyDown(window, { key: 'ArrowLeft', shiftKey: true });
    expect(nudge().value).toBe('-12');

    // No emitted groove moves a note by more than half a 16th (0.125 beats).
    const baseNotes = getState().sequencer.patterns.find((p) => p.id === 'pat-1')?.notes ?? [];
    for (const call of vi.mocked(engine.setPatternNotes).mock.calls) {
      for (const note of call[1] as { id: string; startBeat: number }[]) {
        const base = baseNotes.find((n) => n.id === note.id);
        expect(Math.abs(note.startBeat - (base?.startBeat ?? 0))).toBeLessThanOrEqual(0.125 + 1e-9);
      }
    }
  });

  test('opens the sound browser for a row', () => {
    render(<PerformanceWorkspace />);
    fireEvent.keyDown(window, { key: 'ArrowDown' });
    fireEvent.click(screen.getAllByText('＋ Sound').at(-1) as HTMLElement);
    expect(engine.selectPad).toHaveBeenCalledWith(0);
    expect(engine.selectWorkspace).toHaveBeenCalledWith('browser');
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  test('drops a sample on a row, then reloads and clears the pad', () => {
    render(<PerformanceWorkspace />);
    const row = screen.getAllByRole('rowheader')[0];
    const dt = {
      types: ['text/plain'],
      getData: (type: string) => (type === 'text/plain' ? 'C:\\samples\\kick_07.wav' : ''),
      dropEffect: 'none',
    };
    fireEvent.dragOver(row, { dataTransfer: dt });
    fireEvent.drop(row, { dataTransfer: dt });
    expect(engine.selectPad).toHaveBeenCalledWith(0);
    expect(engine.importSampleToPad).toHaveBeenCalledWith('C:\\samples\\kick_07.wav', 0);

    fireEvent.click(row);
    fireEvent.click(screen.getByTitle('Reload the last sample onto this pad'));
    expect(engine.importSampleToPad).toHaveBeenLastCalledWith('C:\\samples\\kick_07.wav', 0);

    fireEvent.click(screen.getByTitle('Unload the sample from this pad'));
    expect(engine.clearPad).toHaveBeenCalledWith(0);
  });

  test('ignores arrow keys while typing', () => {
    render(<PerformanceWorkspace />);
    const input = document.createElement('input');
    document.body.appendChild(input);
    fireEvent.keyDown(input, { key: 'ArrowDown' });
    expect(screen.queryByRole('dialog')).toBeNull();
    input.remove();
  });
});

describe('PerformanceWorkspace song mini-menu', () => {
  test('duplicates, quantizes and opens a program from the row menu', () => {
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SONG' }));
    fireEvent.click(screen.getAllByRole('rowheader')[0]);
    expect(screen.getByText('program')).toBeTruthy();

    fireEvent.click(screen.getByTitle('Duplicate this program into a new pattern'));
    expect(engine.upsertPattern).toHaveBeenCalledTimes(1);
    expect(engine.upsertPattern.mock.calls[0][0]).toMatchObject({ name: 'Pattern 1 Copy' });
    // Duplicating closes the menu; reopen it for the next action.
    fireEvent.click(screen.getAllByRole('rowheader')[0]);

    fireEvent.click(screen.getByTitle('Quantize this whole program to 16ths at full strength'));
    expect(engine.quantizePattern).toHaveBeenCalledWith('pat-1', 0.25, 1);

    fireEvent.click(screen.getByTitle('Edit this program in the piano roll'));
    expect(engine.selectPattern).toHaveBeenCalledWith('pat-1');
    expect(engine.selectWorkspace).toHaveBeenCalledWith('piano-roll');

    twoPatterns();
    const bassRow = screen.getAllByRole('rowheader').find((row) => row.textContent?.includes('Bass'));
    expect(bassRow).toBeTruthy();
    fireEvent.click(bassRow as HTMLElement);
    fireEvent.click(screen.getByTitle('Make this the active pattern without leaving Perform'));
    expect(engine.selectPattern).toHaveBeenCalledWith('pat-2');
  });

  test('generates a session take and promotes it', () => {
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SONG' }));
    fireEvent.click(screen.getAllByRole('rowheader')[0]);

    fireEvent.change(screen.getByLabelText('Session style'), { target: { value: 'classic-bass' } });
    fireEvent.change(screen.getByLabelText('Session role'), { target: { value: 'bass' } });
    fireEvent.click(screen.getByTitle('Generate session-player accompaniment from pat-1'));
    expect(engine.applySessionPlayer).toHaveBeenCalledWith(expect.objectContaining({
      styleId: 'classic-bass',
      role: 'bass',
      registerMin: 48,
      registerMax: 84,
      velocity: 96,
    }));
    expect(engine.selectPattern).toHaveBeenCalled();

    fireEvent.click(screen.getByTitle('Generate another take as a separate lane'));
    expect(engine.applySessionPlayer).toHaveBeenCalledTimes(2);
  });

  test('opens the VST instrument editor from a hosted instrument row', () => {
    applyEvent({
      type: 'PLUGIN_HOST_STATE',
      state: {
        scanned: true,
        scanning: false,
        scanProgress: 1,
        plugins: [{ id: 'vst3:fabfilter:twin-3', name: 'Twin 3', vendor: 'FabFilter', version: '3', category: 'Synth', path: 'x', isInstrument: true }],
        hosted: [{
          instanceId: 'i1',
          pluginId: 'vst3:fabfilter:twin-3',
          name: 'Twin 3',
          vendor: 'FabFilter',
          category: 'Synth',
          role: 'instrument',
          status: 'loaded',
          bypassed: false,
          midiChannel: 0,
          receivesMidi: false,
          mixerChannel: -1,
          insertSlot: -1,
          latencySamples: 0,
          latencyMs: 0,
          editorOpen: false,
        }],
      },
    });
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SONG' }));
    const instrumentRow = screen.getAllByRole('rowheader').find((row) => row.textContent?.includes('Twin 3'));
    expect(instrumentRow).toBeTruthy();
    fireEvent.click(instrumentRow as HTMLElement);
    fireEvent.click(screen.getByTitle('Open FX rack for this channel'));
    expect(engine.setVst3Editor).toHaveBeenCalledWith('i1', true);
    expect(engine.selectWorkspace).toHaveBeenCalledWith('fx');
    applyEvent({
      type: 'PLUGIN_HOST_STATE',
      state: { scanned: false, scanning: false, scanProgress: 0, plugins: [], hosted: [] },
    });
  });

  test('opens the FX rack from a program row channel', () => {
    twoPatterns();
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SONG' }));
    fireEvent.click(screen.getAllByRole('rowheader')[0]);
    fireEvent.click(screen.getByTitle('Open FX rack for this channel'));
    expect(engine.selectWorkspace).toHaveBeenCalledWith('fx');
    expect(screen.queryByRole('dialog')).toBeNull();
  });

  test('opens the browser from the song header sound button', () => {
    render(<PerformanceWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SONG' }));
    fireEvent.click(screen.getByTitle('Add sounds: open browser, then Send to Pad or drag onto a pad'));
    expect(engine.selectWorkspace).toHaveBeenCalledWith('browser');
  });
});
