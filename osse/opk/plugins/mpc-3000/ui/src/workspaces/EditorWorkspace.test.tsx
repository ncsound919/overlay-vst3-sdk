// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';

afterEach(() => cleanup());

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

describe('EditorWorkspace', () => {
  test('shows empty state when no sample loaded', () => {
    render(<EditorWorkspace />);
    expect(screen.getByText('no sample loaded')).toBeTruthy();
    expect(screen.getByText('Import sample')).toBeTruthy();
  });

  test('import button triggers engine action', () => {
    render(<EditorWorkspace />);
    fireEvent.click(screen.getByText('Import sample'));
    expect(engineActions.importSample).toHaveBeenCalled();
  });

  test('tap chop stays manual in sample programs even when the shared pref is on', () => {
    // Shared pref ON (the override), sample program by default.
    setWorkflowPrefs({ autoCommitAfterDetect: true });
    setProgramMode('sample');
    const sample = { id: 's-chop', name: 'chop.wav', frames: 44100, channels: 2, sampleRate: 44100 };
    applyEvent({ type: 'SAMPLE_LOADED', sample });
    applyEvent({ type: 'SLICES_UPDATED', sampleId: sample.id, slices: [] });
    // Park the playhead mid-sample so the tap split lands an interior cut.
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, positionBeats: 0.7 } });
    try {
      render(<EditorWorkspace />);
      // The switch still shows the shared pref (the override), not a fork.
      expect(screen.getByRole('switch').getAttribute('aria-checked')).toBe('true');
      const tapPad = screen.getByTitle(/Tap to split/);
      fireEvent.pointerDown(tapPad);
      // The chop itself lands, but pads are left alone in sample mode.
      expect(engineActions.commitSlices).toHaveBeenCalledTimes(1);
      // Every tap is heard immediately so there is no separate audition click.
      expect(engineActions.auditionSlice).toHaveBeenCalledTimes(1);
      expect(engineActions.commitToPads).not.toHaveBeenCalled();
      // Same chop in a drum program follows the pref and auto-commits.
      act(() => { setProgramMode('drum'); });
      fireEvent.pointerDown(tapPad);
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      expect(engineActions.auditionSlice).toHaveBeenCalledTimes(2);
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: { ...s.transport, positionBeats: 0 },
        project: { ...s.project, programMode: 'drum' as const },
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
  });
  test('renaming a slice commits the name on the slice', () => {
    setProgramMode('drum');
    const sample = { id: 's-rename', name: 'loop.wav', frames: 44100, channels: 2, sampleRate: 44100 };
    applyEvent({ type: 'SAMPLE_LOADED', sample });
    applyEvent({
      type: 'SLICES_UPDATED',
      sampleId: sample.id,
      slices: [
        { index: 0, startFrame: 0, endFrame: 22050, confidence: 1 },
        { index: 1, startFrame: 22050, endFrame: 44100, confidence: 1 },
      ],
    });
    act(() => { selectSlice(0); });
    try {
      render(<EditorWorkspace />);
      const input = screen.getByPlaceholderText(/Region name/) as HTMLInputElement;
      fireEvent.change(input, { target: { value: 'kick' } });
      fireEvent.blur(input);
      expect(engineActions.commitSlices).toHaveBeenCalledTimes(1);
      const committed = vi.mocked(engineActions.commitSlices).mock.calls[0][0];
      expect(committed[0].name).toBe('kick');
      expect(committed[1].name).toBeUndefined();
    } finally {
      act(() => { selectSlice(null); });
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
        project: { ...s.project, programMode: 'drum' as const },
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
  });
  test('full-bank Build steps to the next bank instead of overwriting', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const sample = { id: 's-fullbank', name: 'full.wav', frames: 44100, channels: 2, sampleRate: 44100 };
    applyEvent({ type: 'SAMPLE_LOADED', sample });
    const slices = Array.from({ length: 16 }, (_, index) => ({
      index,
      startFrame: index * 100,
      endFrame: index * 100 + 100,
      confidence: 1,
    }));
    applyEvent({ type: 'SLICES_UPDATED', sampleId: sample.id, slices });
    try {
      render(<EditorWorkspace />);
      fireEvent.click(screen.getByRole('button', { name: /Build program \(16 slices\)/ }));
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      expect(vi.mocked(engineActions.commitToPads).mock.calls[0][0]).toBe('A');
      expect(vi.mocked(engineActions.commitToPads).mock.calls[0][1]).toBe(0);
      // Next target is B01, not A01 again.
      const padInput = screen.getByRole('spinbutton', { name: /pad/ }) as HTMLInputElement;
      expect(padInput.value).toBe('1');
      const bankB = screen.getByRole('button', { name: 'B' });
      expect(bankB.className).toMatch(/hardware-btn-active/);
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
        project: { ...s.project, programMode: 'drum' as const, startPad: 0 },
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
  });
  test('explicit Build advances the start pad so a second build never overwrites', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const sample = { id: 's-build', name: 'build.wav', frames: 44100, channels: 2, sampleRate: 44100 };
    applyEvent({ type: 'SAMPLE_LOADED', sample });
    applyEvent({
      type: 'SLICES_UPDATED',
      sampleId: sample.id,
      slices: [
        { index: 0, startFrame: 0, endFrame: 1000, confidence: 1 },
        { index: 1, startFrame: 1000, endFrame: 2000, confidence: 1 },
      ],
    });
    try {
      render(<EditorWorkspace />);
      fireEvent.click(screen.getByRole('button', { name: /Build program \(2 slices\)/ }));
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      const padInput = screen.getByRole('spinbutton', { name: /pad/ }) as HTMLInputElement;
      expect(padInput.value).toBe('3');
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
        project: { ...s.project, programMode: 'drum' as const, startPad: 0 },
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
  });
  test('full-bank H Build stays on H instead of wrapping to A', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const s0 = getState();
    applyEvent({
      type: 'SNAPSHOT',
      params: s0.params,
      transport: s0.transport,
      project: { ...s0.project, programMode: 'drum' as const, bank: 'H' as const, startPad: 0 },
      sample: { id: 's-hbank', name: 'h.wav', frames: 44100, channels: 2, sampleRate: 44100 },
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
    try {
      render(<EditorWorkspace />);
      fireEvent.click(screen.getByRole('button', { name: /Build program \(16 slices\)/ }));
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      expect(vi.mocked(engineActions.commitToPads).mock.calls[0][0]).toBe('H');
      // Stays on H — never jumps to A and wipes the first program.
      expect(screen.getByRole('button', { name: 'H' }).className).toMatch(/hardware-btn-active/);
      expect(screen.getByRole('button', { name: 'A' }).className).not.toMatch(/hardware-btn-active/);
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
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
  });
  test('second Build to a full H target is blocked until a new target is picked', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const s0 = getState();
    applyEvent({
      type: 'SNAPSHOT',
      params: s0.params,
      transport: s0.transport,
      project: { ...s0.project, programMode: 'drum' as const, bank: 'H' as const, startPad: 0 },
      sample: { id: 's-hfull', name: 'h.wav', frames: 44100, channels: 2, sampleRate: 44100 },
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
    try {
      render(<EditorWorkspace />);
      const buildBtn = screen.getByRole('button', { name: /Build program \(16 slices\)/ });
      fireEvent.click(buildBtn);
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      // Same H target again would overwrite the program just built: blocked.
      fireEvent.click(buildBtn);
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      expect(screen.getByText(/bank H full — pick a target/)).toBeTruthy();
      // Picking a fresh target clears the latch.
      fireEvent.click(screen.getByRole('button', { name: 'G' }));
      fireEvent.click(buildBtn);
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(2);
      expect(vi.mocked(engineActions.commitToPads).mock.calls[1][0]).toBe('G');
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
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
  });
  test('commit target follows external project bank changes', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const sample = { id: 's-sync', name: 'sync.wav', frames: 44100, channels: 2, sampleRate: 44100 };
    applyEvent({ type: 'SAMPLE_LOADED', sample });
    applyEvent({
      type: 'SLICES_UPDATED',
      sampleId: sample.id,
      slices: [{ index: 0, startFrame: 0, endFrame: 1000, confidence: 1 }],
    });
    try {
      render(<EditorWorkspace />);
      expect(screen.getByRole('button', { name: 'A' }).className).toMatch(/hardware-btn-active/);
      act(() => {
        const s = getState();
        applyEvent({ type: 'PROJECT_STATE', project: { ...s.project, bank: 'C' as const, startPad: 4 } });
      });
      expect(screen.getByRole('button', { name: 'C' }).className).toMatch(/hardware-btn-active/);
      expect((screen.getByRole('spinbutton', { name: /pad/ }) as HTMLInputElement).value).toBe('5');
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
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
  });
  test('an out-of-range project start pad clamps the Build summary to A16', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    // A stale engine target must clamp instead of printing an inverted A21-A16 range.
    applyEvent({ type: 'PROJECT_STATE', project: { ...getState().project, bank: 'A' as const, startPad: 20 } });
    const sample = { id: 's-padclamp', name: 'clamp.wav', frames: 44100, channels: 2, sampleRate: 44100 };
    applyEvent({ type: 'SAMPLE_LOADED', sample });
    applyEvent({
      type: 'SLICES_UPDATED',
      sampleId: sample.id,
      slices: [
        { index: 0, startFrame: 0, endFrame: 1000, confidence: 1 },
        { index: 1, startFrame: 1000, endFrame: 2000, confidence: 1 },
      ],
    });
    try {
      render(<EditorWorkspace />);
      fireEvent.click(screen.getByRole('button', { name: /Build program \(2 slices\)/ }));
      // Pad 20 clamps to the last pad in the bank, so the toast never shows A21.
      expect(screen.getByText(/Built 2 slices → A16-A16/)).toBeTruthy();
      // The build still advances to a fresh bank for the next Build.
      expect(screen.getByRole('button', { name: 'B' }).className).toMatch(/hardware-btn-active/);
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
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
  });
  test('H-full latch offers a one-click suggestion that unblocks Build', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const s0 = getState();
    applyEvent({
      type: 'SNAPSHOT',
      params: s0.params,
      transport: s0.transport,
      project: { ...s0.project, programMode: 'drum' as const, bank: 'H' as const, startPad: 0 },
      sample: { id: 's-suggest', name: 's.wav', frames: 44100, channels: 2, sampleRate: 44100 },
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
    try {
      render(<EditorWorkspace />);
      const buildBtn = screen.getByRole('button', { name: /Build program \(16 slices\)/ });
      fireEvent.click(buildBtn);
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      // All pads are empty so the suggestion is the first free run: A01,
      // rendered beside the disabled Build.
      const useSuggestions = screen.getAllByRole('button', { name: 'Use A01' });
      expect(useSuggestions.length).toBeGreaterThan(0);
      fireEvent.click(useSuggestions[0]);
      // Latch cleared, target moved, Build enabled again (the toast lingers
      // on its timer, so enabled state — not toast text — is the assertion).
      expect(screen.getByRole('button', { name: 'A' }).className).toMatch(/hardware-btn-active/);
      expect((screen.getByRole('spinbutton', { name: /pad/ }) as HTMLInputElement).value).toBe('1');
      expect((screen.getByRole('button', { name: /Build program \(16 slices\)/ }) as HTMLButtonElement).disabled).toBe(false);
      fireEvent.click(screen.getByRole('button', { name: /Build program \(16 slices\)/ }));
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(2);
      expect(vi.mocked(engineActions.commitToPads).mock.calls[1][0]).toBe('A');
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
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
  });
  test('latch clears when the slice count shrinks back into H', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const s0 = getState();
    applyEvent({
      type: 'SNAPSHOT',
      params: s0.params,
      transport: s0.transport,
      project: { ...s0.project, programMode: 'drum' as const, bank: 'H' as const, startPad: 0 },
      sample: { id: 's-shrink', name: 's.wav', frames: 44100, channels: 2, sampleRate: 44100 },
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
    try {
      render(<EditorWorkspace />);
      const buildBtn = screen.getByRole('button', { name: /Build program \(16 slices\)/ });
      fireEvent.click(buildBtn);
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      expect(screen.getByText(/bank H full — pick a target/)).toBeTruthy();
      // A new detect that finds only 2 slices fits back into H: no conflict.
      act(() => {
        applyEvent({
          type: 'SLICES_UPDATED',
          sampleId: 's-shrink',
          slices: [
            { index: 0, startFrame: 0, endFrame: 1000, confidence: 1 },
            { index: 1, startFrame: 1000, endFrame: 2000, confidence: 1 },
          ],
        });
      });
      // The toast lingers on its timer; Build enabled state proves the clear.
      const rebuilt = screen.getByRole('button', { name: /Build program \(2 slices\)/ }) as HTMLButtonElement;
      expect(rebuilt.disabled).toBe(false);
      fireEvent.click(rebuilt);
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(2);
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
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
  });
  test('latch clears on sample change', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const s0 = getState();
    applyEvent({
      type: 'SNAPSHOT',
      params: s0.params,
      transport: s0.transport,
      project: { ...s0.project, programMode: 'drum' as const, bank: 'H' as const, startPad: 0 },
      sample: { id: 's-old', name: 'old.wav', frames: 44100, channels: 2, sampleRate: 44100 },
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
    try {
      render(<EditorWorkspace />);
      fireEvent.click(screen.getByRole('button', { name: /Build program \(16 slices\)/ }));
      expect(screen.getByText(/bank H full — pick a target/)).toBeTruthy();
      // Loading a different sample starts with no conflict.
      act(() => {
        applyEvent({
          type: 'SAMPLE_LOADED',
          sample: { id: 's-new', name: 'new.wav', frames: 44100, channels: 2, sampleRate: 44100 },
        });
      });
      // The toast lingers on its timer; Build enabled state proves the clear.
      const afterSample = screen.getByRole('button', { name: /Build program \(16 slices\)/ }) as HTMLButtonElement;
      expect(afterSample.disabled).toBe(false);
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: s.transport,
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
  });
  test('first tap chop of a fresh sample commits 2 slices, not 1', () => {
    // The first cut turns 0 slices into 2; the auto-commit count must come
    // from the array actually committed, never pre-split length + 1.
    setWorkflowPrefs({ autoCommitAfterDetect: true });
    setProgramMode('drum');
    const sample = { id: 's-firstcut', name: 'cut.wav', frames: 44100, channels: 2, sampleRate: 44100 };
    applyEvent({ type: 'SAMPLE_LOADED', sample });
    applyEvent({ type: 'SLICES_UPDATED', sampleId: sample.id, slices: [] });
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, positionBeats: 0.7 } });
    try {
      render(<EditorWorkspace />);
      fireEvent.pointerDown(screen.getByTitle(/Tap to split/));
      expect(engineActions.commitSlices).toHaveBeenCalledTimes(1);
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      expect(screen.getByText(/Built 2 slices/)).toBeTruthy();
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: { ...s.transport, positionBeats: 0 },
        project: { ...s.project, programMode: 'drum' as const, startPad: 0 },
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
  });
  test('opted out: tap, S, detect and quick-build never write pads — only Build does', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    const sample = { id: 's-optout', name: 'opt.wav', frames: 44100, channels: 2, sampleRate: 44100 };
    applyEvent({ type: 'SAMPLE_LOADED', sample });
    applyEvent({ type: 'SLICES_UPDATED', sampleId: sample.id, slices: [] });
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, positionBeats: 0.7 } });
    try {
      render(<EditorWorkspace />);
      // Tap chops but never commits.
      fireEvent.pointerDown(screen.getByTitle(/Tap to split/));
      expect(engineActions.commitSlices).toHaveBeenCalledTimes(1);
      expect(engineActions.commitToPads).not.toHaveBeenCalled();
      // S chops but never commits.
      fireEvent.keyDown(window, { key: 's' });
      expect(engineActions.commitSlices).toHaveBeenCalledTimes(2);
      expect(engineActions.commitToPads).not.toHaveBeenCalled();
      // Detect only detects.
      fireEvent.click(screen.getByTitle('Detect slices (D)'));
      expect(engineActions.detectSlices).toHaveBeenCalled();
      expect(engineActions.commitToPads).not.toHaveBeenCalled();
      // Quick-build only detects when opted out (no silent pad writes).
      fireEvent.click(screen.getByRole('button', { name: /Chop & Build Program/ }));
      expect(engineActions.commitToPads).not.toHaveBeenCalled();
      // The explicit Build button is the only writer.
      act(() => {
        applyEvent({
          type: 'SLICES_UPDATED',
          sampleId: sample.id,
          slices: [
            { index: 0, startFrame: 0, endFrame: 1000, confidence: 1 },
            { index: 1, startFrame: 1000, endFrame: 2000, confidence: 1 },
          ],
        });
      });
      vi.clearAllMocks();
      // B is the keyboard Build: same explicit commit as the button.
      fireEvent.keyDown(window, { key: 'b' });
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
      vi.clearAllMocks();
      // D detects, F fits (no throw, no pad write).
      fireEvent.keyDown(window, { key: 'd' });
      expect(engineActions.detectSlices).toHaveBeenCalledTimes(1);
      expect(engineActions.commitToPads).not.toHaveBeenCalled();
      fireEvent.keyDown(window, { key: 'f' });
      fireEvent.click(screen.getByRole('button', { name: /Build program \(2 slices\)/ }));
      expect(engineActions.commitToPads).toHaveBeenCalledTimes(1);
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: { ...s.transport, positionBeats: 0 },
        project: { ...s.project, programMode: 'drum' as const, startPad: 0 },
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
  });
  test('send to piano roll writes one absolute-pad note per slice', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    // 2 s loop at 120 bpm = 4 beats.
    const sample = { id: 's-send', name: 'loop.wav', frames: 88200, channels: 2, sampleRate: 44100 };
    const s0 = getState();
    applyEvent({
      type: 'SNAPSHOT',
      params: s0.params,
      transport: s0.transport,
      project: { ...s0.project, programMode: 'drum' as const, bank: 'A' as const, startPad: 0 },
      sample,
      slices: [],
      pads: Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null })),
      memory: s0.memory,
      sequencer: s0.sequencer,
      mixer: s0.mixer,
    } as never);
    applyEvent({
      type: 'SLICES_UPDATED',
      sampleId: sample.id,
      slices: [
        { index: 0, startFrame: 0, endFrame: 44100, confidence: 1 },
        { index: 1, startFrame: 44100, endFrame: 88200, confidence: 1 },
      ],
    });
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, tempo: 120 } });
    try {
      render(<EditorWorkspace />);
      fireEvent.click(screen.getByRole('button', { name: 'Normal' }));
      expect(engineActions.upsertPattern).toHaveBeenCalledTimes(1);
      const pattern = vi.mocked(engineActions.upsertPattern).mock.calls[0][0];
      expect(pattern.laneKind).toBe('drum');
      expect(pattern.absolutePads).toBe(true);
      expect(pattern.notes).toHaveLength(2);
      expect(pattern.notes.map((n) => n.pitch)).toEqual([0, 1]);
      expect(pattern.notes.map((n) => n.startBeat)).toEqual([0, 2]);
      expect(engineActions.selectPattern).toHaveBeenCalledTimes(1);
      vi.clearAllMocks();
      fireEvent.click(screen.getByRole('button', { name: 'Original' }));
      const original = vi.mocked(engineActions.upsertPattern).mock.calls[0][0];
      expect(original.notes.map((n) => n.startBeat)).toEqual([0, 2]);
    } finally {
      const s = getState();
      applyEvent({
        type: 'SNAPSHOT',
        params: s.params,
        transport: { ...s.transport, positionBeats: 0 },
        project: { ...s.project, programMode: 'drum' as const, startPad: 0 },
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
  });
});
