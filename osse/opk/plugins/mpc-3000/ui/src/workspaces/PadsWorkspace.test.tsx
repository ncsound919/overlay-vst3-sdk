// @vitest-environment jsdom
import { cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, describe, expect, test, vi } from 'vitest';

afterEach(() => {
  cleanup();
  resetStore();
  vi.clearAllMocks();
});

vi.mock('../hooks/useEngine', () => ({
  engineActions: {
    selectPad: vi.fn(),
    selectBank: vi.fn(),
    triggerPad: vi.fn(),
    releasePad: vi.fn(),
    clearPad: vi.fn(),
    selectWorkspace: vi.fn(),
    setPadProgram: vi.fn(),
    setParamNormalised: vi.fn(),
  },
  useEngine: () => {},
}));

import { engineActions } from '../hooks/useEngine';
import { applyEvent, getState } from '../state/store';
import { padParamId } from '../types/protocol';
import { PadsWorkspace } from './PadsWorkspace';

/** Param edits and pad slices are store state, so each case needs a fresh one. */
function resetStore() {
  const s = getState();
  applyEvent({
    type: 'SNAPSHOT',
    params: {},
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

/** The grid shows bank A, so every pad reachable here is A01–A16. */
function padButton(label: string) {
  return screen.getByRole('button', { name: `${label} empty` });
}

function openMenu(label: string) {
  fireEvent.contextMenu(padButton(label));
}

describe('PadsWorkspace', () => {
  test('renders pad matrix with actions and bank switch', () => {
    render(<PadsWorkspace />);
    expect(screen.getByText('pad matrix')).toBeTruthy();
    expect(screen.getByText('Copy')).toBeTruthy();
    expect(screen.getByText('Paste')).toBeTruthy();
    // Bank buttons A-H
    for (const b of ['A', 'B', 'C', 'D']) {
      expect(screen.getByText(b)).toBeTruthy();
    }
    fireEvent.click(screen.getByText('B'));
  });

  test('cut pad writes the named pad as mute target', async () => {
    const { setPadProgram } = engineActions as unknown as { setPadProgram: ReturnType<typeof vi.fn> };
    render(<PadsWorkspace />);
    fireEvent.change(screen.getByPlaceholderText('B02'), { target: { value: 'B02' } });
    fireEvent.click(screen.getByTitle('Set cut pad'));
    expect(setPadProgram).toHaveBeenCalledWith(expect.any(Number), { muteTargets: [17, -1, -1, -1] });
    fireEvent.change(screen.getByPlaceholderText('B02'), { target: { value: 'nope' } });
    vi.clearAllMocks();
    fireEvent.click(screen.getByTitle('Set cut pad'));
    expect(setPadProgram).not.toHaveBeenCalled();
    fireEvent.click(screen.getByTitle('Clear cut pad'));
    expect(setPadProgram).toHaveBeenCalledWith(expect.any(Number), { muteTargets: [-1, -1, -1, -1] });
  });

  test('copy then paste enabled', () => {
    render(<PadsWorkspace />);
    const copyBtn = screen.getAllByText('Copy')[0];
    fireEvent.click(copyBtn);
    // Paste stays in DOM; clipboard state may enable it
    expect(screen.getByText('Paste')).toBeTruthy();
  });

  test('right-click opens the pad menu, Escape and an outside click close it', () => {
    render(<PadsWorkspace />);
    openMenu('A02');
    expect(screen.getByText('Copy Pad Params')).toBeTruthy();
    expect(screen.getByText('Swap With Copied')).toBeTruthy();
    fireEvent.keyDown(window, { key: 'Escape' });
    expect(screen.queryByText('Copy Pad Params')).toBeNull();

    openMenu('A03');
    expect(screen.getByText('Copy Pad Params')).toBeTruthy();
    fireEvent.mouseDown(document.body);
    expect(screen.queryByText('Copy Pad Params')).toBeNull();
  });

  test('the pad menu suppresses the browser menu except over a button', () => {
    const { container } = render(<PadsWorkspace />);
    const root = container.firstElementChild as HTMLElement;
    const onRoot = new MouseEvent('contextmenu', { bubbles: true, cancelable: true });
    root.dispatchEvent(onRoot);
    expect(onRoot.defaultPrevented).toBe(true);
    // A right-click on a pad or button must keep its own menu/native action.
    const onButton = new MouseEvent('contextmenu', { bubbles: true, cancelable: true });
    screen.getByText('Copy').dispatchEvent(onButton);
    expect(onButton.defaultPrevented).toBe(false);
  });

  test('menu copy then paste writes the copied params to another pad', () => {
    applyEvent({ type: 'PARAM_CHANGED', id: padParamId(0, 'level'), value: 0.75, origin: 'host' });
    render(<PadsWorkspace />);
    openMenu('A01');
    fireEvent.click(screen.getByText('Copy Pad Params'));
    expect(screen.getByText('Clipboard: A01 params')).toBeTruthy();

    openMenu('A06');
    fireEvent.click(screen.getByText('Paste Pad Params'));
    expect(vi.mocked(engineActions.setParamNormalised)).toHaveBeenCalledWith(padParamId(5, 'level'), 0.75);
    expect(vi.mocked(engineActions.setParamNormalised)).toHaveBeenCalledWith(padParamId(5, 'pan'), 0);
    expect(screen.queryByText('Copy Pad Params')).toBeNull();
  });

  test('swap exchanges params both ways and moves the clipboard', () => {
    applyEvent({ type: 'PARAM_CHANGED', id: padParamId(0, 'level'), value: 0.75, origin: 'host' });
    applyEvent({ type: 'PARAM_CHANGED', id: padParamId(9, 'level'), value: 0.25, origin: 'host' });
    render(<PadsWorkspace />);
    openMenu('A01');
    fireEvent.click(screen.getByText('Copy Pad Params'));
    openMenu('A10');
    fireEvent.click(screen.getByText('Swap With Copied'));
    expect(vi.mocked(engineActions.setParamNormalised)).toHaveBeenCalledWith(padParamId(9, 'level'), 0.75);
    expect(vi.mocked(engineActions.setParamNormalised)).toHaveBeenCalledWith(padParamId(0, 'level'), 0.25);
    // The clipboard now holds what A10 had, so a second swap reverses cleanly.
    expect(screen.getByText('Clipboard: A10 params')).toBeTruthy();
  });

  test('assign sample opens the browser for the panel and the menu pad', () => {
    render(<PadsWorkspace />);
    fireEvent.click(screen.getAllByText('Assign Sample…')[0]);
    expect(vi.mocked(engineActions.selectPad)).toHaveBeenCalledWith(0);
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('browser');

    vi.clearAllMocks();
    openMenu('A05');
    fireEvent.click(screen.getAllByText('Assign Sample…').at(-1) as HTMLElement);
    expect(vi.mocked(engineActions.selectPad)).toHaveBeenCalledWith(4);
    expect(vi.mocked(engineActions.selectWorkspace)).toHaveBeenCalledWith('browser');
  });

  test('choke group clamps out-of-range entry before Set writes it', () => {
    render(<PadsWorkspace />);
    const input = screen.getByRole('spinbutton');
    fireEvent.change(input, { target: { value: '20' } });
    fireEvent.click(screen.getAllByRole('button', { name: 'Set' })[0]);
    expect(vi.mocked(engineActions.setPadProgram)).toHaveBeenCalledWith(0, { muteGroup: 16 });

    fireEvent.change(input, { target: { value: '-3' } });
    fireEvent.click(screen.getAllByRole('button', { name: 'Set' })[0]);
    expect(vi.mocked(engineActions.setPadProgram)).toHaveBeenLastCalledWith(0, { muteGroup: 0 });

    // The menu writes the same group to the pad it was opened on.
    fireEvent.change(input, { target: { value: '4' } });
    openMenu('A03');
    fireEvent.click(screen.getByText('Set Choke Group (4)'));
    expect(vi.mocked(engineActions.setPadProgram)).toHaveBeenLastCalledWith(2, { muteGroup: 4 });
  });

  test('clear pad works from the panel and from the menu', () => {
    render(<PadsWorkspace />);
    fireEvent.click(screen.getAllByRole('button', { name: 'Clear' })[0]);
    expect(vi.mocked(engineActions.clearPad)).toHaveBeenCalledWith(0);

    openMenu('A04');
    fireEvent.click(screen.getByText('Clear Pad'));
    expect(vi.mocked(engineActions.clearPad)).toHaveBeenCalledWith(3);
  });

  test('a set cut target never cuts the pad itself', () => {
    render(<PadsWorkspace />);
    fireEvent.change(screen.getByPlaceholderText('B02'), { target: { value: 'A01' } });
    fireEvent.click(screen.getByTitle('Set cut pad'));
    expect(vi.mocked(engineActions.setPadProgram)).not.toHaveBeenCalled();
  });

  test('shows the selected pad slice and voice count', () => {
    const s = getState();
    const pads = Array.from({ length: 128 }, (_, pad) => ({
      pad,
      active: false,
      voices: 0,
      sliceIndex: null as number | null,
    }));
    pads[0] = { pad: 0, active: true, voices: 2, sliceIndex: 3 };
    applyEvent({
      type: 'SNAPSHOT',
      params: {},
      transport: s.transport,
      project: s.project,
      sample: null,
      slices: [],
      pads,
      memory: s.memory,
      sequencer: s.sequencer,
      mixer: s.mixer,
    } as never);
    render(<PadsWorkspace />);
    // One 04 on the pad face, one in the slice readout.
    expect(screen.getAllByText('04')).toHaveLength(2);
    expect(screen.getByText('2')).toBeTruthy();
  });
});
