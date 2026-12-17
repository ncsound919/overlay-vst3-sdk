// @vitest-environment jsdom
import { cleanup, render } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';

vi.mock('../../hooks/useEngine', () => ({
  engineActions: {
    detectSlices: vi.fn(),
    commitToPads: vi.fn(),
    selectWorkspace: vi.fn(),
  },
}));

import { engineActions } from '../../hooks/useEngine';
import { resetWorkflowPrefs, setWorkflowPrefs } from '../../lib/workflowPrefs';
import { applyEvent, getState } from '../../state/store';
import { WorkflowAutomation } from './WorkflowAutomation';

const SAMPLE = { id: 's-auto', name: 'loop.wav', frames: 44100, channels: 2, sampleRate: 44100 };

function loadSampleWith(slices: { index: number; startFrame: number; endFrame: number; confidence: number }[]) {
  applyEvent({ type: 'SAMPLE_LOADED', sample: { ...SAMPLE } });
  if (slices.length > 0) {
    applyEvent({ type: 'SLICE_CANDIDATES', sampleId: SAMPLE.id, mode: 'threshold', slices });
  } else {
    applyEvent({ type: 'SLICES_UPDATED', sampleId: SAMPLE.id, slices: [] });
  }
}

function resetStore() {
  const s = getState();
  applyEvent({
    type: 'SNAPSHOT',
    params: s.params,
    transport: s.transport,
    project: s.project,
    sample: null,
    slices: [],
    pads: Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null })),
    memory: s.memory,
    sequencer: s.sequencer,
    mixer: s.mixer,
  } as never);
}

afterEach(() => {
  cleanup();
  resetStore();
  resetWorkflowPrefs();
  vi.clearAllMocks();
});

describe('WorkflowAutomation', () => {
  it('auto-detects when a sample arrives with no slices', () => {
    loadSampleWith([]);
    render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.detectSlices)).toHaveBeenCalledTimes(1);
    expect(vi.mocked(engineActions.detectSlices)).toHaveBeenCalledWith(
      'threshold',
      expect.objectContaining({ threshold: 0.5 }),
    );
  });

  it('stays quiet when auto-detect is off', () => {
    setWorkflowPrefs({ autoDetectOnImport: false });
    loadSampleWith([]);
    render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.detectSlices)).not.toHaveBeenCalled();
  });

  it('auto-commits fresh slices to pads without yanking the workspace', () => {
    loadSampleWith([{ index: 0, startFrame: 0, endFrame: 22050, confidence: 1 }]);
    render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledTimes(1);
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledWith(
      expect.anything(),
      expect.anything(),
      expect.objectContaining({ clearUnmapped: true }),
    );
    // The automatic commit stays where the user is; only the manual bar
    // button navigates to Perform.
    expect(vi.mocked(engineActions.selectWorkspace)).not.toHaveBeenCalled();
  });

  it('clamps an out-of-range start pad before the automatic commit', () => {
    // A stale target can leave startPad past 15; a manual Build names
    // A16-A16, so the automatic commit must write the same pad.
    applyEvent({ type: 'PROJECT_STATE', project: { ...getState().project, startPad: 20 } });
    loadSampleWith([{ index: 0, startFrame: 0, endFrame: 22050, confidence: 1 }]);
    render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledWith(
      'A',
      15,
      expect.objectContaining({ clearUnmapped: true }),
    );
  });

  it('does not double-commit the same slice signature', () => {
    loadSampleWith([{ index: 0, startFrame: 0, endFrame: 22050, confidence: 1 }]);
    const { rerender } = render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledTimes(1);
    rerender(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledTimes(1);
  });

  it('re-commits when a re-detect changes the slice count', () => {
    loadSampleWith([{ index: 0, startFrame: 0, endFrame: 22050, confidence: 1 }]);
    const { unmount } = render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledTimes(1);
    unmount();
    cleanup();
    vi.clearAllMocks();
    // Same sample, new chop: pads would go stale without a fresh commit.
    applyEvent({
      type: 'SAMPLE_LOADED',
      sample: { ...SAMPLE },
    });
    applyEvent({
      type: 'SLICES_UPDATED',
      sampleId: SAMPLE.id,
      slices: [
        { index: 0, startFrame: 0, endFrame: 11025, confidence: 1 },
        { index: 1, startFrame: 11025, endFrame: 22050, confidence: 1 },
      ],
    });
    render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledTimes(1);
  });

  it('stays quiet when auto-commit is off', () => {
    setWorkflowPrefs({ autoCommitAfterDetect: false });
    loadSampleWith([{ index: 0, startFrame: 0, endFrame: 22050, confidence: 1 }]);
    render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.commitToPads)).not.toHaveBeenCalled();
  });

  it('applies the preferred auto-route on commit', () => {
    setWorkflowPrefs({ autoRoute: 'by-bank' });
    loadSampleWith([{ index: 0, startFrame: 0, endFrame: 22050, confidence: 1 }]);
    render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledWith(
      expect.anything(),
      expect.anything(),
      expect.objectContaining({ autoRoute: 'by-bank' }),
    );
  });

  it('re-arms for a newly imported sample', () => {
    loadSampleWith([]);
    const { unmount } = render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.detectSlices)).toHaveBeenCalledTimes(1);
    unmount();
    cleanup();
    resetStore();
    applyEvent({ type: 'SAMPLE_LOADED', sample: { ...SAMPLE, id: 's-auto-2', name: 'other.wav' } });
    applyEvent({ type: 'SLICES_UPDATED', sampleId: 's-auto-2', slices: [] });
    render(<WorkflowAutomation />);
    expect(vi.mocked(engineActions.detectSlices)).toHaveBeenCalledTimes(2);
  });
});
