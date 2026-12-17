// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';

const engine = vi.hoisted(() => ({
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
}));

vi.mock('../hooks/useEngine', () => ({ engineActions: engine, useEngine: () => {} }));

vi.mock('../lib/peaks', async (importOriginal) => {
  const mod = await importOriginal<typeof import('../lib/peaks')>();
  return { ...mod, fetchPeaks: vi.fn(async () => null) };
});

vi.mock('../components/editor/SampleFxControls', () => ({
  SampleFxControls: ({ onClose }: { onClose?: () => void }) => (
    <>
      <div>sample fx controls</div>
      <button type="button" onClick={() => onClose?.()}>
        fx close
      </button>
    </>
  ),
}));

import { applyPreset, setSectionVisible } from '../lib/preferences';
import { resetWorkflowPrefs } from '../lib/workflowPrefs';
import { applyEvent, getState, selectSlice, setProgramMode } from '../state/store';
import { EditorWorkspace } from './EditorWorkspace';

if (typeof (globalThis as Record<string, unknown>).ResizeObserver === 'undefined') {
  (globalThis as Record<string, unknown>).ResizeObserver = class {
    observe() {}
    unobserve() {}
    disconnect() {}
  };
}

function resetEditorState(): void {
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
  resetWorkflowPrefs();
  vi.clearAllMocks();
}

function loadSample(sliceCount = 2) {
  setProgramMode('drum');
  const sample = { id: `s-int-${sliceCount}`, name: 'break.wav', frames: 44100, channels: 2, sampleRate: 44100 };
  applyEvent({ type: 'SAMPLE_LOADED', sample });
  const slices = Array.from({ length: sliceCount }, (_, index) => ({
    index,
    startFrame: Math.round((index * sample.frames) / sliceCount),
    endFrame: Math.round(((index + 1) * sample.frames) / sliceCount),
    confidence: 1,
  }));
  applyEvent({ type: 'SLICES_UPDATED', sampleId: sample.id, slices });
  return { sample, slices };
}

afterEach(() => {
  cleanup();
  resetEditorState();
  applyPreset('simple');
});

describe('EditorWorkspace sample loaded', () => {
  test('renders the tooling and switches chop modes', () => {
    setSectionVisible('editor.externalFx', true);
    loadSample(2);
    render(<EditorWorkspace />);
    expect(screen.getByTitle('Detect slices (D)')).toBeTruthy();
    expect(screen.getByTitle('Zero-crossing magnet: peak-based during drag, engine-accurate snap on commit')).toBeTruthy();
    expect(screen.getByLabelText('Zoom in')).toBeTruthy();
    expect(screen.getByLabelText('Zoom out')).toBeTruthy();
    expect(screen.getByLabelText('Fit sample to view')).toBeTruthy();

    fireEvent.click(screen.getByRole('button', { name: 'Grid' }));
    expect(screen.getByText('divisions')).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'Regions' }));
    expect(screen.getByText('slices')).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'Manual' }));
    expect((screen.getByTitle('Detect slices (D)') as HTMLButtonElement).disabled).toBe(true);
    fireEvent.click(screen.getByRole('button', { name: 'Threshold' }));
    expect(screen.getByText('sensitivity')).toBeTruthy();
  });

  test('detects with each mode, including the pure UI grid chop', () => {
    loadSample(2);
    render(<EditorWorkspace />);

    fireEvent.click(screen.getByRole('button', { name: 'Grid' }));
    fireEvent.click(screen.getByTitle('Detect slices (D)'));
    expect(engine.commitSlices).toHaveBeenCalledTimes(1);
    const grid = vi.mocked(engine.commitSlices).mock.calls[0][0];
    expect(grid).toHaveLength(16);
    expect(grid[15].endFrame).toBe(44100);

    fireEvent.click(screen.getByRole('button', { name: 'Regions' }));
    fireEvent.click(screen.getByTitle('Detect slices (D)'));
    expect(engine.detectSlices).toHaveBeenLastCalledWith('regions', expect.objectContaining({ regions: 8 }));

    fireEvent.click(screen.getByRole('button', { name: 'BPM' }));
    fireEvent.click(screen.getByTitle('Detect slices (D)'));
    expect(engine.detectSlices).toHaveBeenLastCalledWith('bpm', expect.objectContaining({ minTimeMs: 25 }));

    fireEvent.click(screen.getByRole('button', { name: 'Threshold' }));
    fireEvent.click(screen.getByTitle('Detect slices (D)'));
    expect(engine.detectSlices).toHaveBeenLastCalledWith('threshold', expect.objectContaining({ threshold: 0.5 }));
  });

  test('toggles snap, zoom and fit', () => {
    loadSample(2);
    render(<EditorWorkspace />);
    const zc = screen.getByTitle('Zero-crossing magnet: peak-based during drag, engine-accurate snap on commit');
    expect(zc.getAttribute('aria-pressed')).toBe('false');
    fireEvent.click(zc);
    expect(zc.getAttribute('aria-pressed')).toBe('true');
    fireEvent.click(screen.getByLabelText('Zoom in'));
    fireEvent.click(screen.getByLabelText('Zoom out'));
    fireEvent.click(screen.getByLabelText('Fit sample to view'));
    expect(screen.getByText('none selected')).toBeTruthy();
  });

  test('runs the sample-edit actions on the selected slice', () => {
    loadSample(2);
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);
    expect(screen.getByText(/slice 01/)).toBeTruthy();

    fireEvent.click(screen.getByText('Normalize'));
    expect(engine.editSample).toHaveBeenLastCalledWith('normalize', 0, 22050);
    expect(screen.getByText(/applied — Undo to revert/)).toBeTruthy();

    fireEvent.change(screen.getByDisplayValue('-6'), { target: { value: '-3' } });
    fireEvent.click(screen.getByText('Apply'));
    expect(engine.editSample).toHaveBeenLastCalledWith('gain', -3, 0, 22050);

    fireEvent.change(screen.getAllByDisplayValue('0').at(-1) as HTMLInputElement, { target: { value: '12' } });
    fireEvent.click(screen.getByText('Shift'));
    expect(engine.editSample).toHaveBeenLastCalledWith('pitchShift', 12);

    fireEvent.change(screen.getAllByDisplayValue('1').at(-1) as HTMLInputElement, { target: { value: '2' } });
    fireEvent.click(screen.getByText('Stretch'));
    expect(engine.editSample).toHaveBeenLastCalledWith('timeStretch', 2);

    fireEvent.click(screen.getByText('Reverse'));
    fireEvent.click(screen.getByText('Fade In'));
    fireEvent.click(screen.getByText('Fade Out'));
    fireEvent.click(screen.getByText('Silence'));
    fireEvent.click(screen.getByText('Crop'));
    fireEvent.click(screen.getByText('Extract'));
    fireEvent.click(screen.getByText('Copy'));
    expect(engine.editSample).toHaveBeenLastCalledWith('copy');
    fireEvent.click(screen.getByText('Mono'));
    expect(engine.editSample).toHaveBeenLastCalledWith('stereoToMono');
    fireEvent.click(screen.getByText('Bit Red'));
    expect(engine.editSample).toHaveBeenLastCalledWith('bitReduce', 8);
    fireEvent.click(screen.getByText('Detect BPM'));
    expect(engine.editSample).toHaveBeenLastCalledWith('detectBpm');
  });

  test('auditions the active range, loops it and stops it', () => {
    loadSample(2);
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);
    fireEvent.click(screen.getByText('Aud'));
    expect(engine.previewRange).toHaveBeenLastCalledWith(0, 22050);
    expect(screen.getByText('Stop')).toBeTruthy();
    fireEvent.click(screen.getByText('Loop'));
    fireEvent.click(screen.getByText('Stop'));
    expect(engine.stopPreview).toHaveBeenCalledTimes(1);
  });

  test('covers the slice strip, rotation and bank pads', () => {
    loadSample(3);
    act(() => { selectSlice(1); });
    render(<EditorWorkspace />);

    fireEvent.click(screen.getByLabelText('Next slice'));
    expect(engine.selectSlice).toHaveBeenLastCalledWith(2);
    expect(engine.auditionSlice).toHaveBeenLastCalledWith(2);
    // Rotating left from slice 1 wraps to the first slice.
    fireEvent.click(screen.getByLabelText('Previous slice'));
    expect(engine.selectSlice).toHaveBeenLastCalledWith(0);

    fireEvent.click(screen.getByTitle(/^Slice 3 -/));
    expect(engine.selectSlice).toHaveBeenLastCalledWith(2);
    expect(engine.auditionSlice).toHaveBeenLastCalledWith(2);

    fireEvent.click(screen.getByLabelText('A05 empty'));
    expect(engine.selectPad).toHaveBeenLastCalledWith(4);
  });

  test('keyboard nudges slice boundaries and deletes slices', () => {
    loadSample(2);
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);

    fireEvent.keyDown(window, { key: 'ArrowRight' });
    const first = vi.mocked(engine.commitSlices).mock.calls.at(-1)?.[0];
    expect(first?.[0].startFrame).toBe(221);

    fireEvent.keyDown(window, { key: 'ArrowLeft' });
    const back = vi.mocked(engine.commitSlices).mock.calls.at(-1)?.[0];
    expect(back?.[0].startFrame).toBe(0);

    fireEvent.keyDown(window, { key: 'ArrowRight', shiftKey: true });
    const end = vi.mocked(engine.commitSlices).mock.calls.at(-1)?.[0];
    expect(end?.[0].endFrame).toBe(22049);

    // 'a' auditions the selected slice, then stops on the second press.
    fireEvent.keyDown(window, { key: 'a' });
    expect(engine.previewRange).toHaveBeenLastCalledWith(0, 22050);
    fireEvent.keyDown(window, { key: 'a' });
    expect(engine.stopPreview).toHaveBeenCalled();

    // Delete merges the first slice into its neighbour.
    fireEvent.keyDown(window, { key: 'Delete' });
    const merged = vi.mocked(engine.commitSlices).mock.calls.at(-1)?.[0];
    expect(merged).toHaveLength(1);
    expect(merged?.[0].startFrame).toBe(0);
    expect(engine.selectSlice).toHaveBeenLastCalledWith(0);
  });

  test('deleting the only slice clears the slices', () => {
    const { sample } = loadSample(1);
    act(() => { selectSlice(0); });
    applyEvent({
      type: 'SLICES_UPDATED',
      sampleId: sample.id,
      slices: [{ index: 0, startFrame: 0, endFrame: 44100, confidence: 1 }],
    });
    render(<EditorWorkspace />);
    fireEvent.keyDown(window, { key: 'Delete' });
    expect(engine.commitSlices).toHaveBeenLastCalledWith([]);
    expect(engine.selectSlice).toHaveBeenLastCalledWith(null);
  });

  test('ignores chop keys while typing', () => {
    loadSample(2);
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);
    const input = document.createElement('input');
    document.body.appendChild(input);
    fireEvent.keyDown(input, { key: 's' });
    expect(engine.commitSlices).not.toHaveBeenCalled();
    input.remove();
  });

  test('changes auto-commit, auto-route, program mode and the commit target', () => {
    loadSample(2);
    render(<EditorWorkspace />);

    const autoCommit = screen.getByRole('switch');
    // The shared workflow pref defaults ON.
    expect(autoCommit.getAttribute('aria-checked')).toBe('true');
    fireEvent.click(autoCommit);
    expect(autoCommit.getAttribute('aria-checked')).toBe('false');

    fireEvent.change(screen.getByTitle('Apply routing only to pads still on default channel 0'), {
      target: { value: 'by-bank' },
    });
    const build = screen.getAllByRole('button').find((button) => button.textContent?.includes('Build program')) as HTMLButtonElement;
    expect(build).toBeTruthy();
    fireEvent.click(build);
    expect(engine.commitToPads).toHaveBeenCalledTimes(1);
    expect(engine.commitToPads.mock.calls[0][2]).toMatchObject({ autoRoute: 'by-bank' });

    fireEvent.click(screen.getByRole('button', { name: 'sample' }));
    expect(engine.setProgramMode).toHaveBeenCalledWith('sample');

    fireEvent.change(screen.getByRole('spinbutton', { name: /pad/ }), { target: { value: '5' } });
    expect((screen.getByRole('spinbutton', { name: /pad/ }) as HTMLInputElement).value).toBe('5');

    fireEvent.click(screen.getByRole('button', { name: 'C' }));
    expect(screen.getByRole('button', { name: 'C' }).className).toMatch(/hardware-btn-active/);
  });

  test('opens, processes and closes sample FX', () => {
    setSectionVisible('editor.externalFx', true);
    loadSample(1);
    render(<EditorWorkspace />);
    fireEvent.click(screen.getByTitle('Open Vinyl Engine (VE-1) for sample processing'));
    expect(engine.openSampleFx).toHaveBeenCalledWith('ve1');

    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', {
        detail: { fxId: 've1', editorOpen: true, busy: false, progress: 0, previewActive: false },
      }));
    });
    expect(screen.getByText('VE-1 VINYL ENGINE')).toBeTruthy();
    expect(screen.getByText('sample fx controls')).toBeTruthy();

    fireEvent.click(screen.getByText('Keep Tail'));
    expect(screen.getByText('Trim Tail')).toBeTruthy();
    fireEvent.click(screen.getByText('Audition'));
    expect(engine.processSampleFx).toHaveBeenLastCalledWith('ve1', false, false);
    fireEvent.click(screen.getByText('Apply to Editor'));
    expect(engine.processSampleFx).toHaveBeenLastCalledWith('ve1', true, false);
    fireEvent.click(screen.getByText('Native Editor'));
    expect(engine.setVst3Editor).toHaveBeenCalledWith('samplefx-ve1', true);
    fireEvent.click(screen.getByText('Cancel'));
    expect(engine.closeSampleFx).toHaveBeenCalledWith('ve1', true);

    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', { detail: { closed: true } }));
    });
    expect(screen.queryByText('VE-1 VINYL ENGINE')).toBeNull();
  });

  test('shows busy FX progress and tape naming', () => {
    setSectionVisible('editor.externalFx', true);
    loadSample(1);
    render(<EditorWorkspace />);
    fireEvent.click(screen.getByTitle('Open Overlay Custom Tape for sample processing'));
    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', {
        detail: { fxId: 'tape', editorOpen: true, busy: true, progress: 55, previewActive: false },
      }));
    });
    expect(screen.getByText('CUSTOM STUDIO TAPE')).toBeTruthy();
    expect(screen.getByText('processing 55%')).toBeTruthy();
    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', {
        detail: { fxId: 'tape', editorOpen: true, busy: false, progress: 0, previewActive: true },
      }));
    });
    expect(screen.getByText('preview active')).toBeTruthy();
  });

  test('offers sample FX from the empty editor and closes them', () => {
    render(<EditorWorkspace />);
    fireEvent.click(screen.getByText('VE-1'));
    expect(engine.openSampleFx).toHaveBeenCalledWith('ve1');
    fireEvent.click(screen.getByText('Overlay Tape'));
    expect(engine.openSampleFx).toHaveBeenLastCalledWith('tape');
    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', {
        detail: { fxId: 've1', editorOpen: true, busy: false, progress: 0 },
      }));
    });
    expect(screen.getByText('ready — import a sample to process')).toBeTruthy();
    fireEvent.click(screen.getByText('Close'));
    expect(engine.closeSampleFx).toHaveBeenCalledWith('ve1', true);

    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', {
        detail: { fxId: 've1', editorOpen: true, busy: false, progress: 0 },
      }));
    });
    fireEvent.click(screen.getByText('Native Editor'));
    expect(engine.setVst3Editor).toHaveBeenCalledWith('samplefx-ve1', true);
  });

  test('edits the selection range and turns it into a slice', () => {
    loadSample(2);
    act(() => { selectSlice(0); });
    render(<EditorWorkspace />);

    fireEvent.change(screen.getAllByDisplayValue('0')[0], { target: { value: '1000' } });
    expect(screen.getByText('Range: selection')).toBeTruthy();
    fireEvent.change(screen.getByDisplayValue('22050'), { target: { value: '15000' } });
    fireEvent.click(screen.getByText('Zoom'));
    fireEvent.click(screen.getByText('Sel→Slice'));
    expect(engine.commitSlices).toHaveBeenCalledTimes(1);
    const next = vi.mocked(engine.commitSlices).mock.calls[0][0];
    expect(
      next.some((slice: { startFrame: number; endFrame: number }) => slice.startFrame === 1000 && slice.endFrame === 15000),
    ).toBe(true);
    expect(engine.selectSlice).toHaveBeenCalled();

    fireEvent.change(screen.getAllByDisplayValue('0')[0], { target: { value: '500' } });
    fireEvent.keyDown(window, { key: 'ArrowRight' });
    fireEvent.keyDown(window, { key: 'ArrowRight', shiftKey: true });
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(screen.queryByText('Range: selection')).toBeNull();

    fireEvent.click(screen.getByText('Clear'));
  });

  test('splits with S and the zero-crossing magnet on', () => {
    loadSample(2);
    applyEvent({
      type: 'TRANSPORT_STATE',
      state: { ...getState().transport, positionBeats: 0.7 },
    });
    render(<EditorWorkspace />);
    fireEvent.click(screen.getByTitle('Zero-crossing magnet: peak-based during drag, engine-accurate snap on commit'));
    fireEvent.keyDown(window, { key: 's' });
    expect(engine.commitSlices).toHaveBeenCalledTimes(1);
    expect(engine.findZeroCrossing).toHaveBeenCalledWith(expect.any(Number), 512, expect.stringMatching(/^slice\.boundary\./));
  });

  test('quick chop and build detects then auto-commits with drum pref on', () => {
    loadSample(0);
    render(<EditorWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: /Chop & Build Program/ }));
    expect(engine.detectSlices).toHaveBeenCalledWith('threshold', { threshold: 0.5, minTimeMs: 25 });

    act(() => {
      applyEvent({
        type: 'SLICES_UPDATED',
        sampleId: getState().sample?.id ?? '',
        slices: Array.from({ length: 4 }, (_, index) => ({
          index,
          startFrame: index * 1000,
          endFrame: index * 1000 + 1000,
          confidence: 1,
        })),
      });
    });
    expect(engine.commitToPads).toHaveBeenCalledTimes(1);
    expect(engine.selectWorkspace).toHaveBeenCalledWith('performance');
  });

  test('closes sample FX from the panel itself, with and without a sample', () => {
    setSectionVisible('editor.externalFx', true);
    render(<EditorWorkspace />);
    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', {
        detail: { fxId: 've1', editorOpen: true, busy: false, progress: 0 },
      }));
    });
    // The empty editor's VE-1 panel closes the plugin in place.
    fireEvent.click(screen.getByText('fx close'));
    expect(engine.closeSampleFx).toHaveBeenLastCalledWith('ve1', true);

    cleanup();
    loadSample(1);
    render(<EditorWorkspace />);
    act(() => {
      window.dispatchEvent(new CustomEvent('mpc:sample-fx-state', {
        detail: { fxId: 'tape', editorOpen: true, busy: false, progress: 0 },
      }));
    });
    // The in-editor panel closes the same way.
    fireEvent.click(screen.getByText('fx close'));
    expect(engine.closeSampleFx).toHaveBeenLastCalledWith('tape', true);
  });
});
