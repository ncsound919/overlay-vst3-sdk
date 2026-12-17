// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';

vi.mock('../../hooks/useEngine', () => ({
  engineActions: {
    selectWorkspace: vi.fn(),
    importSample: vi.fn(),
    detectSlices: vi.fn(),
    commitToPads: vi.fn(),
  },
}));

vi.mock('../../state/store', async (importOriginal) => {
  const mod = await importOriginal<typeof import('../../state/store')>();
  return { ...mod, getState: vi.fn(mod.getState) };
});

import { engineActions } from '../../hooks/useEngine';
import { getState } from '../../state/store';
import { WorkflowBar } from './WorkflowBar';

const mockedGetState = vi.mocked(getState);

afterEach(() => {
  cleanup();
  vi.clearAllMocks();
});

/** advance() only reads these fields; the rendered labels come from the real store. */
function stateWith(overrides: Record<string, unknown>) {
  return {
    sample: null,
    slices: [],
    pads: [],
    project: { bank: 'A', startPad: 0 },
    workspace: 'editor',
    ...overrides,
  };
}

/** The action button is the only one whose accessible name starts this way. */
function actionButton() {
  return screen.getByRole('button', { name: /Production flow action:/i });
}

describe('WorkflowBar', () => {
  it('renders the four production steps in FL/MPC order', () => {
    render(<WorkflowBar />);
    expect(screen.getByLabelText('Production flow')).toBeTruthy();
    expect(screen.getByTitle(/Find.*Pick a loop/i)).toBeTruthy();
    const buttons = screen.getAllByRole('button');
    const labels = buttons.map((b) => b.textContent ?? '');
    expect(labels.findIndex((t) => t.includes('Find'))).toBeLessThan(
      labels.findIndex((t) => t.includes('Chop')),
    );
    expect(labels.findIndex((t) => t.includes('Groove'))).toBeLessThan(
      labels.findIndex((t) => t.includes('Arrange')),
    );
  });

  it('imports when there is no sample yet', () => {
    render(<WorkflowBar />);
    expect(screen.getByRole('status').textContent).toMatch(/Import/i);
    fireEvent.click(actionButton());
    expect(vi.mocked(engineActions.importSample)).toHaveBeenCalled();
  });

  it('runs threshold detect when the sample has no slices', () => {
    mockedGetState.mockReturnValue(
      stateWith({
        sample: { id: 's1', name: 'loop.wav', frames: 44100, channels: 2, sampleRate: 44100 },
        slices: [],
        workspace: 'browser',
      }) as never,
    );
    render(<WorkflowBar />);
    fireEvent.click(actionButton());
    expect(vi.mocked(engineActions.detectSlices)).toHaveBeenCalledWith(
      'threshold',
      expect.objectContaining({ threshold: 0.5 }),
    );
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('editor');
  });

  it('commits slices to pads and jumps to Perform', () => {
    mockedGetState.mockReturnValue(
      stateWith({
        sample: { id: 's1', name: 'loop.wav', frames: 44100, channels: 2, sampleRate: 44100 },
        slices: [{ index: 0, startFrame: 0, endFrame: 22050, confidence: 1 }],
        pads: [{ pad: 0, active: false, voices: 0, sliceIndex: null }],
        workspace: 'editor',
      }) as never,
    );
    render(<WorkflowBar />);
    fireEvent.click(actionButton());
    expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledWith(
      expect.anything(),
      expect.anything(),
      expect.objectContaining({ clearUnmapped: true }),
    );
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('performance');
  });

  it('passes the preferred auto-route on manual commit', async () => {
    const { setWorkflowPrefs, resetWorkflowPrefs } = await import('../../lib/workflowPrefs');
    setWorkflowPrefs({ autoRoute: 'by-bank' });
    try {
      mockedGetState.mockReturnValue(
        stateWith({
          sample: { id: 's1', name: 'loop.wav', frames: 44100, channels: 2, sampleRate: 44100 },
          slices: [{ index: 0, startFrame: 0, endFrame: 22050, confidence: 1 }],
          pads: [{ pad: 0, active: false, voices: 0, sliceIndex: null }],
          workspace: 'editor',
        }) as never,
      );
      render(<WorkflowBar />);
      fireEvent.click(actionButton());
      expect(vi.mocked(engineActions.commitToPads)).toHaveBeenCalledWith(
        expect.anything(),
        expect.anything(),
        expect.objectContaining({ clearUnmapped: true, autoRoute: 'by-bank' }),
      );
    } finally {
      resetWorkflowPrefs();
    }
  });

  it('jumps straight to a step on click', () => {
    render(<WorkflowBar />);
    fireEvent.click(screen.getByTitle(/Chop.*cut it/i));
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('editor');
  });
});
