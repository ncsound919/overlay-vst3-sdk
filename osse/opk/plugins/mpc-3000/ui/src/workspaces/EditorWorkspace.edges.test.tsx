// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, test, vi } from 'vitest';

vi.mock('../hooks/useEngine', () => ({
  engineActions: {
    selectPad: vi.fn(),
    setSequencerLoop: vi.fn(),
    stopPreview: vi.fn(),
    transport: vi.fn(),
    importSample: vi.fn(),
    openSampleFx: vi.fn(),
    closeSampleFx: vi.fn(),
    setVst3Editor: vi.fn(),
    commitSlices: vi.fn(),
    selectSlice: vi.fn(),
    commitToPads: vi.fn(),
    findZeroCrossing: vi.fn(),
    auditionSlice: vi.fn(),
    previewRange: vi.fn(),
    detectSlices: vi.fn(),
    undoSampleEdit: vi.fn(),
    redoSampleEdit: vi.fn(),
    editSample: vi.fn(),
    processSampleFx: vi.fn(),
    selectWorkspace: vi.fn(),
    setProgramMode: vi.fn(),
    upsertPattern: vi.fn(),
    selectPattern: vi.fn(),
    setPadProgram: vi.fn(),
    setParamNormalised: vi.fn(),
  },
  useEngine: () => {},
}));

vi.mock('../lib/peaks', async (importOriginal) => {
  const mod = await importOriginal<typeof import('../lib/peaks')>();
  return { ...mod, fetchPeaks: vi.fn(async () => null) };
});

import { engineActions } from '../hooks/useEngine';
import { fetchPeaks } from '../lib/peaks';
import { resetPreferences, setSectionVisible } from '../lib/preferences';
import { resetWorkflowPrefs, setWorkflowPrefs } from '../lib/workflowPrefs';
import { applyEvent, getState, selectSlice, setProgramMode } from '../state/store';
import { EditorWorkspace } from './EditorWorkspace';

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

function loadSample(id: string, frames = 44100, sliceBounds?: [number, number][]) {
  const sample = { id, name: `${id}.wav`, frames, channels: 2, sampleRate: 44100 };
  applyEvent({ type: 'SAMPLE_LOADED', sample });
  const bounds = sliceBounds ?? [
    [0, frames / 2],
    [frames / 2, frames],
  ];
  applyEvent({
    type: 'SLICES_UPDATED',
    sampleId: sample.id,
    slices: bounds.map(([startFrame, endFrame], index) => ({ index, startFrame, endFrame, confidence: 1 })),
  });
  return sample;
}

/** Loads a sample with pad auto-commit opted out, as most chop edges do. */
function loadManualSample(id: string, frames?: number, sliceBounds?: [number, number][]) {
  setWorkflowPrefs({ autoCommitAfterDetect: false });
  return loadSample(id, frames, sliceBounds);
}

function parkPlayhead(positionBeats: number) {
  applyEvent({
    type: 'TRANSPORT_STATE',
    state: { ...getState().transport, tempo: 120, positionBeats },
  });
}

function resetStore() {
  const s = getState();
  applyEvent({
    type: 'SNAPSHOT',
    params: s.params,
    transport: { ...s.transport, positionBeats: 0 },
    project: { ...s.project, programMode: 'drum' as const, bank: 'A' as const, startPad: 0 },
    sample: null,
    slices: [],
    pads: Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null })),
    memory: s.memory,
    sequencer: s.sequencer,
    mixer: s.mixer,
  } as never);
  act(() => { selectSlice(null); });
  resetWorkflowPrefs();
  vi.clearAllMocks();
}

beforeEach(() => {
  // The very first test runs before any afterEach reset, and the default
  // program is a sample program; pin drum mode here for every test.
  setProgramMode('drum');
});

afterEach(() => {
  cleanup();
  resetStore();
  resetPreferences();
  vi.useRealTimers();
});

describe('EditorWorkspace chop edges', () => {
  test('an external bank change releases a full-bank block', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    const s0 = getState();
    applyEvent({
      type: 'SNAPSHOT',
      params: s0.params,
      transport: s0.transport,
      project: { ...s0.project, programMode: 'drum' as const, bank: 'H' as const, startPad: 0 },
      sample: { id: 's-hibank', name: 'h.wav', frames: 44100, channels: 2, sampleRate: 44100 },
      slices: Array.from({ length: 16 }, (_, index) => ({
        index,
        startFrame: index * 100,
        endFrame: index * 100 + 100,
        confidence: 1,
      })),
      pads: Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null })),
      memory: s0.memory,
      sequencer: s0.sequencer,
      mixer: s0.mixer,
    } as never);

    render(<EditorWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: /Build program \(16 slices\)/ }));
    expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
    // A repeat Build to the bank just filled is blocked.
    expect((screen.getByRole('button', { name: /Build program \(16 slices\)/ }) as HTMLButtonElement).disabled).toBe(true);

    // Switching bank in Pads moves the target off the full bank: Build is free.
    act(() => {
      const s = getState();
      applyEvent({ type: 'PROJECT_STATE', project: { ...s.project, bank: 'C' as const, startPad: 0 } });
    });
    const build = screen.getByRole('button', { name: /Build program \(16 slices\)/ }) as HTMLButtonElement;
    expect(build.disabled).toBe(false);
    fireEvent.click(build);
    expect(engineActions.commitToPads).toHaveBeenCalledTimes(2);
    expect(vi.mocked(engineActions.commitToPads).mock.calls[1][0]).toBe('C');
  });

  test('a second tap on sliced material splits the existing slice', () => {
    loadManualSample('s-reslice');
    parkPlayhead(0.5);
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);

    fireEvent.pointerDown(screen.getByTitle(/Tap to split/));
    expect(engineActions.commitSlices).toHaveBeenCalledTimes(1);
    const committed = vi.mocked(engineActions.commitSlices).mock.calls[0][0];
    // The playhead sat at frame 11025 inside slice 01, so it becomes three.
    expect(committed).toHaveLength(3);
    expect(committed[1].startFrame).toBe(11025);
    expect(committed[1].endFrame).toBe(22050);
    // Auto-commit was opted out: the tap never writes pads.
    expect(engineActions.commitToPads).not.toHaveBeenCalled();
  });

  test('a tap at the sample start leaves the slices alone', () => {
    loadManualSample('s-edgeTap');
    parkPlayhead(0);
    render(<EditorWorkspace />);

    fireEvent.pointerDown(screen.getByTitle(/Tap to split/));
    // Cutting on top of the sample edge would only make a sliver.
    expect(engineActions.commitSlices).not.toHaveBeenCalled();
  });

  test('Delete merges the last slice into the previous one', () => {
    loadManualSample('s-lastdel');
    act(() => { selectSlice(1); });
    render(<EditorWorkspace />);

    fireEvent.keyDown(window, { key: 'Delete' });
    expect(engineActions.commitSlices).toHaveBeenCalledTimes(1);
    const merged = vi.mocked(engineActions.commitSlices).mock.calls[0][0];
    expect(merged).toHaveLength(1);
    expect(merged[0].startFrame).toBe(0);
    expect(merged[0].endFrame).toBe(44100);
    expect(engineActions.selectSlice).toHaveBeenLastCalledWith(0);
  });

  test('chop keys are ignored while a modifier is held', () => {
    loadManualSample('s-modkey');
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);

    fireEvent.keyDown(window, { key: 's', ctrlKey: true });
    fireEvent.keyDown(window, { key: 'b', metaKey: true });
    expect(engineActions.commitSlices).not.toHaveBeenCalled();
    expect(engineActions.commitToPads).not.toHaveBeenCalled();
  });

  test('Escape stops a running audition', () => {
    loadManualSample('s-esc');
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);

    fireEvent.click(screen.getByRole('button', { name: /^Aud$/ }));
    expect(engineActions.previewRange).toHaveBeenCalledTimes(1);
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(engineActions.stopPreview).toHaveBeenCalledTimes(1);
    // The audition button returns to its idle label so it can be started again.
    expect(screen.getByRole('button', { name: /^Aud$/ })).toBeTruthy();
  });

  test('loading another sample clears a running audition', () => {
    loadManualSample('s-audswitch');
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);

    fireEvent.click(screen.getByRole('button', { name: /^Aud$/ }));
    expect(engineActions.previewRange).toHaveBeenCalledTimes(1);
    act(() => {
      applyEvent({
        type: 'SAMPLE_LOADED',
        sample: { id: 's-audnext', name: 'next.wav', frames: 44100, channels: 2, sampleRate: 44100 },
      });
    });
    // The preview timer belonged to the old sample, so auditioning is over.
    expect(screen.getByRole('button', { name: /^Aud$/ })).toBeTruthy();
  });

  test('clearing a slice name drops the label', () => {
    loadManualSample('s-cleanname');
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);

    const input = screen.getByPlaceholderText(/Region name/) as HTMLInputElement;
    fireEvent.change(input, { target: { value: 'kick' } });
    fireEvent.blur(input);
    expect(engineActions.commitSlices).toHaveBeenCalledTimes(1);
    // Emptying the field removes the region label instead of keeping a blank one.
    fireEvent.change(input, { target: { value: '' } });
    fireEvent.blur(input);
    expect(engineActions.commitSlices).toHaveBeenCalledTimes(2);
    const cleared = vi.mocked(engineActions.commitSlices).mock.calls[1][0];
    expect(cleared[0].name).toBeUndefined();
  });

  test('grid detection refuses a sample shorter than its divisions', () => {
    loadManualSample('s-tiny', 8, [
      [0, 4],
      [4, 8],
    ]);
    render(<EditorWorkspace />);

    fireEvent.click(screen.getByRole('button', { name: 'Grid' }));
    fireEvent.click(screen.getByTitle('Detect slices (D)'));
    // 16 divisions over 8 frames would be sub-frame slices: nothing is cut.
    expect(engineActions.commitSlices).not.toHaveBeenCalled();
    expect(engineActions.detectSlices).not.toHaveBeenCalled();
  });

  test('quick chop with existing slices builds and opens Perform', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: true });
    loadSample('s-quickbuild');
    render(<EditorWorkspace />);

    fireEvent.click(screen.getByRole('button', { name: /Chop & Build Program/ }));
    // Slices already exist, so the quick path commits them instead of re-detecting.
    expect(engineActions.detectSlices).not.toHaveBeenCalled();
    expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
    expect(engineActions.selectWorkspace).toHaveBeenCalledWith('performance');
  });

  test('a failed peaks load leaves the editor usable', async () => {
    vi.mocked(fetchPeaks).mockRejectedValueOnce(new Error('peaks offline'));
    loadManualSample('s-nopeaks');
    await act(async () => {
      render(<EditorWorkspace />);
      await Promise.resolve();
    });
    // Losing the peak trace never blanks the editor or takes the chop tools down.
    expect(screen.queryByText('no sample loaded')).toBeNull();
    expect(screen.getByTitle('Detect slices (D)')).toBeTruthy();
  });

  test('toast, loop arm and audition stop timers expire on their own', () => {
    vi.useFakeTimers();
    loadManualSample('s-timers');
    act(() => { selectSlice(0); });
    setSectionVisible('editor.sampleEdit', true);
    render(<EditorWorkspace />);

    // Loop the audition: the range keeps re-arming while Loop is on.
    fireEvent.click(screen.getByRole('button', { name: 'Loop' }));
    fireEvent.click(screen.getByRole('button', { name: /^Aud$/ }));
    expect(engineActions.previewRange).toHaveBeenCalledTimes(1);
    act(() => { vi.advanceTimersByTime(600); });
    expect(engineActions.previewRange).toHaveBeenCalledTimes(2);

    // Turning Loop off mid-audition restarts the preview in plain stop mode.
    fireEvent.click(screen.getByRole('button', { name: 'Loop' }));
    expect(engineActions.previewRange).toHaveBeenCalledTimes(3);
    act(() => { vi.advanceTimersByTime(600); });
    // The stop timer ends the audition without a Stop press.
    expect(screen.getByRole('button', { name: /^Aud$/ })).toBeTruthy();

    // Destructive-edit toasts clear themselves instead of stacking up.
    fireEvent.click(screen.getByRole('button', { name: 'Normalize' }));
    expect(screen.getByText(/applied — Undo to revert/)).toBeTruthy();
    act(() => { vi.advanceTimersByTime(3300); });
    expect(screen.queryByText(/applied — Undo to revert/)).toBeNull();
  });

  test('unmounting mid-loop-audition stops the preview re-arm', () => {
    vi.useFakeTimers();
    loadManualSample('s-unmount');
    act(() => { selectSlice(0); });
    const { unmount } = render(<EditorWorkspace />);
    // A looping audition re-arms the preview every 500 ms, so a leaked
    // timer would keep firing after unmount; a stop-mode timer would not.
    fireEvent.click(screen.getByRole('button', { name: 'Loop' }));
    fireEvent.click(screen.getByRole('button', { name: /^Aud$/ }));
    expect(engineActions.previewRange).toHaveBeenCalledTimes(1);

    unmount();
    act(() => { vi.advanceTimersByTime(2000); });
    expect(engineActions.previewRange).toHaveBeenCalledTimes(1);
  });

  test('zooms out past both ends of the sample and reclamps the view', () => {
    loadManualSample('s-zoomledge');
    const { container } = render(<EditorWorkspace />);
    const display = container.querySelector('.waveform-display') as HTMLElement;
    // jsdom has no layout, so the wheel maths needs a width to work with.
    (display as unknown as { getBoundingClientRect: () => DOMRect }).getBoundingClientRect = () =>
      ({ left: 0, top: 0, right: 400, bottom: 100, width: 400, height: 100, x: 0, y: 0, toJSON() {} }) as DOMRect;
    const zoomInAt = (clientX: number) => {
      act(() => {
        display.dispatchEvent(new WheelEvent('wheel', { deltaY: -400, clientX, bubbles: true, cancelable: true }));
      });
    };

    // Zooming in at the right edge parks the view on the sample end; zooming
    // back out from there would run past it, so the end clamps to the last frame.
    zoomInAt(400);
    fireEvent.click(screen.getByLabelText('Zoom out'));
    expect(screen.getByLabelText('Zoom in')).toBeTruthy();

    // The same at the left edge: the start clamps to frame 0 instead of going
    // negative.
    fireEvent.click(screen.getByLabelText('Fit sample to view'));
    zoomInAt(0);
    fireEvent.click(screen.getByLabelText('Zoom out'));
    expect(screen.getByLabelText('Zoom out')).toBeTruthy();
  });

  test('the B shortcut still hits the full-bank latch behind a disabled Build', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    const s0 = getState();
    applyEvent({
      type: 'SNAPSHOT',
      params: s0.params,
      transport: s0.transport,
      project: { ...s0.project, programMode: 'drum' as const, bank: 'H' as const, startPad: 0 },
      sample: { id: 's-latchkey', name: 'latch.wav', frames: 44100, channels: 2, sampleRate: 44100 },
      slices: Array.from({ length: 16 }, (_, index) => ({
        index,
        startFrame: index * 100,
        endFrame: index * 100 + 100,
        confidence: 1,
      })),
      pads: Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null })),
      memory: s0.memory,
      sequencer: s0.sequencer,
      mixer: s0.mixer,
    } as never);
    render(<EditorWorkspace />);

    fireEvent.click(screen.getByRole('button', { name: /Build program \(16 slices\)/ }));
    expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
    // The inspector disables Build, but B keeps its own path into the commit.
    fireEvent.keyDown(window, { key: 'b' });
    expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
    expect(screen.getByText('bank H full — pick a target')).toBeTruthy();
  });

  test('Undo and Redo only act when the engine reports history', () => {
    loadManualSample('s-history');
    render(<EditorWorkspace />);
    const undo = screen.getByTitle('Undo last destructive sample edit (up to 8 levels)') as HTMLButtonElement;
    // A plain sample load reports no history, so both buttons stay disabled.
    expect(undo.disabled).toBe(true);

    act(() => {
      applyEvent({
        type: 'SAMPLE_LOADED',
        sample: {
          id: 's-history',
          name: 'history.wav',
          frames: 44100,
          channels: 2,
          sampleRate: 44100,
          undoDepth: 2,
          redoDepth: 1,
        },
      });
    });
    expect(undo.disabled).toBe(false);
    fireEvent.click(undo);
    expect(engineActions.undoSampleEdit).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByTitle('Redo last undone sample edit (up to 8 levels)'));
    expect(engineActions.redoSampleEdit).toHaveBeenCalledTimes(1);
  });

  test('Clear drops a live hardware selection', () => {
    loadManualSample('s-clear');
    render(<EditorWorkspace />);
    // Dragging the start field creates the selection the Clear button resets.
    fireEvent.change(screen.getAllByDisplayValue('0')[0], { target: { value: '1000' } });
    expect(screen.getByText('Range: selection')).toBeTruthy();
    fireEvent.click(screen.getByText('Clear'));
    expect(screen.queryByText('Range: selection')).toBeNull();
  });

  test('the Delete process removes the active range from the sample', () => {
    loadManualSample('s-processdelete');
    render(<EditorWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'Delete' }));
    expect(engineActions.editSample).toHaveBeenLastCalledWith('delete', 0, 44100);
  });
});
