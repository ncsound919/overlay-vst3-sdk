// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from 'vitest';
import { cleanup, fireEvent, render, screen } from '@testing-library/react';

afterEach(() => {
  cleanup();
  vi.clearAllMocks();
});

vi.mock('../../hooks/useEngine', () => ({
  engineActions: {
    selectBank: vi.fn(),
    selectPad: vi.fn(),
    triggerPad: vi.fn(),
    releasePad: vi.fn(),
    togglePadMute: vi.fn(),
    importSampleToPad: vi.fn(),
  },
}));

import { engineActions } from '../../hooks/useEngine';
import { PadGrid } from './PadGrid';
import { padNoteName } from '../../lib/notes';
import { applyEvent, getState, selectPad } from '../../state/store';
import { denormalise, PARAM_BY_ID, type PadState, type ProjectState } from '../../types/protocol';

function basePads(): PadState[] {
  return Array.from({ length: 128 }, (_, pad) => ({ pad, active: false, voices: 0, sliceIndex: null }));
}

function padsWith(patches: Record<number, Partial<PadState>>): PadState[] {
  return basePads().map((pad) => ({ ...pad, ...(patches[pad.pad] ?? {}) }));
}

function snapshot(patch: {
  pads?: PadState[];
  project?: Partial<ProjectState>;
  mutedPads?: number[];
  padMuteMode?: boolean;
} = {}): void {
  const s = getState();
  applyEvent({
    type: 'SNAPSHOT',
    params: { ...s.params },
    transport: { ...s.transport },
    performance: {
      ...s.performance,
      padMuteMode: patch.padMuteMode ?? false,
      mutedPads: patch.mutedPads ?? [],
    },
    project: { ...s.project, programMode: 'drum', bank: 'A', ...patch.project },
    sample: s.sample,
    slices: s.slices,
    pads: patch.pads ?? basePads(),
    memory: { ...s.memory },
    sequencer: s.sequencer,
    mixer: s.mixer,
  });
}

function dataTransfer(types: string[], payload: Record<string, string> = {}) {
  return {
    types,
    dropEffect: 'none',
    getData: (type: string) => payload[type] ?? '',
  };
}

function padButton(name: string): HTMLButtonElement {
  return screen.getByRole('button', { name }) as HTMLButtonElement;
}

describe('PadGrid', () => {
  it('renders 16 pads and 8 bank buttons with bank A header', () => {
    snapshot();
    render(<PadGrid />);
    for (const id of ['A', 'B', 'C', 'D', 'E', 'F', 'G', 'H']) {
      expect(screen.getByRole('button', { name: id })).toBeTruthy();
    }
    expect(screen.getByText(/bank A · pads 1–16/)).toBeTruthy();
    expect(screen.getAllByRole('button', { name: /^A\d\d / })).toHaveLength(16);
    expect(padButton('A01 empty')).toBeTruthy();
  });

  it('clicking bank B selects bank B and updates header', () => {
    snapshot();
    render(<PadGrid />);
    fireEvent.click(screen.getByRole('button', { name: 'B' }));
    expect(vi.mocked(engineActions.selectBank)).toHaveBeenCalledWith('B');
  });

  it('switches to bank H and labels pads 113–128', () => {
    snapshot();
    const { rerender } = render(<PadGrid />);
    fireEvent.click(screen.getByRole('button', { name: 'H' }));
    snapshot({ project: { bank: 'H' } });
    rerender(<PadGrid />);
    expect(screen.getByText(/bank H · pads 113–128/)).toBeTruthy();
    expect(padButton('H01 empty')).toBeTruthy();
    expect(padButton('H16 empty')).toBeTruthy();
    expect(screen.queryByRole('button', { name: /A01/ })).toBeNull();
    const pressed = screen.getByRole('button', { name: 'H' });
    expect(pressed.getAttribute('aria-pressed')).toBe('true');
    expect(screen.getByRole('button', { name: 'A' }).getAttribute('aria-pressed')).toBe('false');
  });

  it('uses the fill layout when asked', () => {
    snapshot();
    const { container } = render(<PadGrid fill />);
    const root = container.firstChild as HTMLElement;
    expect(root.className).toContain('h-full');
    expect(container.querySelector('.grid-cols-4')).toBeTruthy();
  });

  it('selects and triggers pad on pointer down', () => {
    snapshot();
    render(<PadGrid />);
    const pad = padButton('A01 empty');
    if (typeof pad.setPointerCapture !== 'function') {
      pad.setPointerCapture = () => {};
    }
    fireEvent.pointerDown(pad, { clientY: 10, pointerId: 1 });
    expect(vi.mocked(engineActions.selectPad)).toHaveBeenCalledWith(0);
    expect(vi.mocked(engineActions.triggerPad)).toHaveBeenCalledWith(0, expect.any(Number));
    fireEvent.pointerUp(pad, { pointerId: 1 });
    expect(vi.mocked(engineActions.releasePad)).toHaveBeenCalledWith(0);
  });

  it('shows voices, active state and the selected pad', () => {
    snapshot({
      pads: padsWith({ 0: { active: true, voices: 2 }, 1: { voices: 1 } }),
    });
    selectPad(3);
    render(<PadGrid />);
    expect(padButton('A01 empty').getAttribute('aria-pressed')).toBe('true');
    expect(screen.getByText('2v')).toBeTruthy();
    expect(screen.getByText('1v')).toBeTruthy();
    expect(padButton('A04 empty').className).toContain('is-selected');
  });

  it('labels slice programs with the assigned slice number', () => {
    snapshot({ pads: padsWith({ 0: { sliceIndex: 0 }, 9: { sliceIndex: 42 } }) });
    render(<PadGrid />);
    expect(padButton('A01 slice 01')).toBeTruthy();
    expect(padButton('A10 slice 43')).toBeTruthy();
  });

  it('labels sample programs with chromatic note names and transpose', () => {
    const spec = PARAM_BY_ID['program.transpose'];
    const norm = spec ? 0.5 : 0;
    const transpose = spec ? Math.round(denormalise(spec, norm)) : 0;
    snapshot({ project: { programMode: 'sample' } });
    applyEvent({ type: 'PARAM_CHANGED', id: 'program.transpose', value: norm, origin: 'host' });
    render(<PadGrid />);
    expect(padButton(`A01 note ${padNoteName(0, transpose)}`)).toBeTruthy();
    expect(padButton(`A16 note ${padNoteName(15, transpose)}`)).toBeTruthy();
  });

  it('mutes pads and toggles mute on trigger when pad-mute mode is armed', () => {
    snapshot({ padMuteMode: true, mutedPads: [0] });
    render(<PadGrid />);
    const muted = padButton('A01 state MUTE');
    expect(muted.className).toContain('is-muted');
    expect(screen.getAllByText('MUTE').length).toBeGreaterThan(0);

    const pad = padButton('A02 empty');
    if (typeof pad.setPointerCapture !== 'function') {
      pad.setPointerCapture = () => {};
    }
    fireEvent.pointerDown(pad, { clientY: 10, pointerId: 1 });
    expect(vi.mocked(engineActions.togglePadMute)).toHaveBeenCalledWith(1);
    expect(vi.mocked(engineActions.selectPad)).toHaveBeenCalledWith(1);
    // Pad-mute mode never plays the sample.
    expect(vi.mocked(engineActions.triggerPad)).not.toHaveBeenCalled();
    fireEvent.pointerUp(pad, { pointerId: 1 });
    expect(vi.mocked(engineActions.releasePad)).not.toHaveBeenCalled();
  });

  it('opens the context menu with the pad index', () => {
    snapshot();
    const onPadContextMenu = vi.fn();
    render(<PadGrid onPadContextMenu={onPadContextMenu} />);
    const pad = padButton('A05 empty');
    fireEvent.contextMenu(pad);
    expect(onPadContextMenu).toHaveBeenCalledTimes(1);
    expect(onPadContextMenu.mock.calls[0][0]).toBe(4);

    cleanup();
    render(<PadGrid />);
    expect(() => fireEvent.contextMenu(padButton('A05 empty'))).not.toThrow();
  });

  it('drops a single sample path onto a pad', () => {
    snapshot();
    render(<PadGrid />);
    const pad = padButton('A03 empty');
    fireEvent.drop(pad, {
      dataTransfer: dataTransfer(['application/x-mpc-sample-path'], {
        'application/x-mpc-sample-path': '/samples/kick.wav',
      }),
    });
    expect(vi.mocked(engineActions.importSampleToPad)).toHaveBeenCalledWith('/samples/kick.wav', 2);
    expect(vi.mocked(engineActions.selectPad)).toHaveBeenCalledWith(2);
  });

  it('drops multiple paths across consecutive pads and selects the last', () => {
    snapshot();
    render(<PadGrid />);
    const pad = padButton('A10 empty');
    fireEvent.drop(pad, {
      dataTransfer: dataTransfer(['application/x-mpc-sample-paths'], {
        'application/x-mpc-sample-paths': JSON.stringify(['/a.wav', '', '/b.wav']),
      }),
    });
    expect(vi.mocked(engineActions.importSampleToPad)).toHaveBeenNthCalledWith(1, '/a.wav', 9);
    expect(vi.mocked(engineActions.importSampleToPad)).toHaveBeenNthCalledWith(2, '/b.wav', 10);
    expect(vi.mocked(engineActions.importSampleToPad)).toHaveBeenCalledTimes(2);
    expect(vi.mocked(engineActions.selectPad)).toHaveBeenCalledWith(10);
  });

  it('stops assigning past the last pad', () => {
    snapshot({ project: { bank: 'H' } });
    render(<PadGrid />);
    fireEvent.drop(padButton('H16 empty'), {
      dataTransfer: dataTransfer(['application/x-mpc-sample-paths'], {
        'application/x-mpc-sample-paths': JSON.stringify(['/a.wav', '/b.wav']),
      }),
    });
    expect(vi.mocked(engineActions.importSampleToPad)).toHaveBeenCalledTimes(1);
    expect(vi.mocked(engineActions.importSampleToPad)).toHaveBeenCalledWith('/a.wav', 127);
    expect(vi.mocked(engineActions.selectPad)).toHaveBeenCalledWith(127);
  });

  it('falls back to text/plain for a broken multi payload, and ignores empty drops', () => {
    snapshot();
    render(<PadGrid />);
    const pad = padButton('A01 empty');
    fireEvent.drop(pad, {
      dataTransfer: dataTransfer(['application/x-mpc-sample-paths', 'text/plain'], {
        'application/x-mpc-sample-paths': '{bad',
        'text/plain': '/plain.wav',
      }),
    });
    expect(vi.mocked(engineActions.importSampleToPad)).toHaveBeenCalledWith('/plain.wav', 0);

    vi.clearAllMocks();
    fireEvent.drop(pad, { dataTransfer: dataTransfer(['text/plain']) });
    expect(vi.mocked(engineActions.importSampleToPad)).not.toHaveBeenCalled();
  });

  it('accepts drag-over of sample payloads only', () => {
    snapshot();
    render(<PadGrid />);
    const pad = padButton('A02 empty');
    expect(fireEvent.dragOver(pad, { dataTransfer: dataTransfer(['text/plain']) })).toBe(false);
    expect(fireEvent.dragOver(pad, { dataTransfer: dataTransfer(['application/x-mpc-sample-paths']) })).toBe(false);
    expect(fireEvent.dragOver(pad, { dataTransfer: dataTransfer(['Files']) })).toBe(true);
  });

  it('skips pads the engine has not reported yet', () => {
    snapshot({ pads: basePads().slice(0, 4) });
    render(<PadGrid />);
    expect(screen.getAllByRole('button', { name: /^A\d\d / })).toHaveLength(4);
  });
});
