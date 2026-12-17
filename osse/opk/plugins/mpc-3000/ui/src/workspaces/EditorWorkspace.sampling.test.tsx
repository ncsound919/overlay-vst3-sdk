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

function loadSample(id: string) {
  const sample = { id, name: `${id}.wav`, frames: 44100, channels: 2, sampleRate: 44100 };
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
  return sample;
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

describe('editor sampling flow', () => {
  test('sample processes apply immediately with Undo, no confirmation step', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    loadSample('s-process');
    setSectionVisible('editor.sampleEdit', true);
    try {
      render(<EditorWorkspace />);
      fireEvent.click(screen.getByRole('button', { name: 'Normalize' }));
      // MPC applies the process on press: no intermediate dialog.
      expect(screen.queryByRole('dialog')).toBeNull();
      expect(engineActions.editSample).toHaveBeenCalledTimes(1);
      expect(vi.mocked(engineActions.editSample).mock.calls[0][0]).toBe('normalize');
      // The selected slice's bounds travel with the op, not just the op name.
      expect(vi.mocked(engineActions.editSample).mock.calls[0][1]).toBe(0);
      expect(vi.mocked(engineActions.editSample).mock.calls[0][2]).toBe(22050);
      expect(screen.getByText(/applied — Undo to revert/)).toBeTruthy();
    } finally {
      resetStore();
      resetPreferences();
    }
  });

  test('loop audition previews the range and never touches the song transport or its loop', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    setProgramMode('drum');
    loadSample('s-loopaud');
    setSectionVisible('editor.sampleEdit', true);
    try {
      render(<EditorWorkspace />);
      fireEvent.click(screen.getByRole('button', { name: 'Loop' }));
      fireEvent.click(screen.getByRole('button', { name: /^Aud$/ }));
      expect(engineActions.previewRange).toHaveBeenCalledTimes(1);
      expect(vi.mocked(engineActions.previewRange).mock.calls[0][0]).toBe(0);
      expect(vi.mocked(engineActions.previewRange).mock.calls[0][1]).toBe(22050);
      // The old implementation converted frames to beats and started playback.
      expect(engineActions.setSequencerLoop).not.toHaveBeenCalled();
      expect(engineActions.transport).not.toHaveBeenCalled();
      expect(getState().transport.playing).toBe(false);
    } finally {
      resetStore();
      resetPreferences();
    }
  });
});
