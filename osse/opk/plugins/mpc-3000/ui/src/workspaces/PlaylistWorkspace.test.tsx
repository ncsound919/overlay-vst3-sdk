// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, test, vi } from 'vitest';

const actions = vi.hoisted(() => ({
  upsertPattern: vi.fn(),
  upsertClip: vi.fn(),
  selectPattern: vi.fn(),
  selectMixerChannel: vi.fn(),
  setPlayMode: vi.fn(),
  setSequencerLoop: vi.fn(),
  upsertSection: vi.fn(),
  deleteSection: vi.fn(),
  saveArrangement: vi.fn(),
  recallArrangement: vi.fn(),
  deleteArrangement: vi.fn(),
  setSequencerTracks: vi.fn(),
  setMixerChannel: vi.fn(),
  deleteClip: vi.fn(),
  transport: vi.fn(),
  selectWorkspace: vi.fn(),
}));

vi.mock('../hooks/useEngine', () => ({ engineActions: actions, useEngine: () => {} }));

import type { ArrangementClip, Pattern, SequencerState } from '../types/protocol';
import { applyEvent, getState } from '../state/store';
import { PlaylistWorkspace } from './PlaylistWorkspace';

if (!(Element.prototype as unknown as { setPointerCapture?: unknown }).setPointerCapture) {
  (Element.prototype as unknown as { setPointerCapture: () => void }).setPointerCapture = () => {};
  (Element.prototype as unknown as { releasePointerCapture: () => void }).releasePointerCapture = () => {};
}

afterEach(() => cleanup());

const patterns = (): Pattern[] => [
  {
    id: 'p1',
    name: 'Drums',
    color: '#ff6b6b',
    lengthBeats: 4,
    channelId: 'ch-1',
    laneKind: 'drum',
    notes: [
      { id: 'n1', pitch: 0, startBeat: 0, lengthBeat: 0.25, velocity: 100 },
      { id: 'n2', pitch: 4, startBeat: 1, lengthBeat: 0.5, velocity: 90 },
    ],
  },
  {
    id: 'p2',
    name: 'Bass',
    color: '#e8a33d',
    lengthBeats: 8,
    channelId: 'track-2',
    laneKind: 'melodic',
    notes: [{ id: 'n3', pitch: 40, startBeat: 2, lengthBeat: 1, velocity: 80 }],
  },
];

const clips = (): ArrangementClip[] => [
  { id: 'c1', patternId: 'p1', trackIndex: 0, startBeat: 0, lengthBeat: 4, offsetBeat: 0 },
  { id: 'c2', patternId: 'p2', trackIndex: 1, startBeat: 4, lengthBeat: 8, offsetBeat: 0 },
];

function baseSequencer(over: Partial<SequencerState> = {}): SequencerState {
  return {
    patterns: patterns(),
    clips: clips(),
    tracks: [
      { id: 'track-1', name: 'Track 1', color: '#6a96ff', mixerChannel: 0 },
      { id: 'track-2', name: 'Track 2', color: '#ff6b6b', mixerChannel: 1 },
    ],
    trackCount: 8,
    selectedPatternId: 'p1',
    selectedClipId: 'c1',
    snapBeat: 1,
    sections: [],
    arrangements: [],
    ...over,
  };
}

function reset(over: Partial<SequencerState> = {}): void {
  applyEvent({ type: 'SEQUENCER_STATE', sequencer: baseSequencer(over) });
  applyEvent({
    type: 'TRANSPORT_STATE',
    state: { ...getState().transport, positionBeats: 0, playMode: 'pattern', loopEnabled: false },
  });
}

beforeEach(() => {
  vi.clearAllMocks();
  reset();
});

const gridElement = () => screen.getByTitle('Click to locate playhead').nextElementSibling as HTMLElement;
const clipElements = (container: HTMLElement) =>
  Array.from(container.querySelectorAll<HTMLElement>('div[title*="double-click Piano Roll"]'));
const sectionElements = (container: HTMLElement) =>
  Array.from(container.querySelectorAll<HTMLElement>('div[title*="click locates"]'));

function rect(el: Element, width = 100, height = 44): void {
  (el as unknown as { getBoundingClientRect: () => DOMRect }).getBoundingClientRect = () =>
    ({ left: 0, top: 0, right: width, bottom: height, width, height, x: 0, y: 0, toJSON() {} }) as DOMRect;
}

function pointer(
  el: Element | Window,
  type: 'pointerdown' | 'pointermove' | 'pointerup',
  opts: { x: number; y: number; button?: number; altKey?: boolean; ctrlKey?: boolean; shiftKey?: boolean },
): void {
  act(() => {
    el.dispatchEvent(
      new MouseEvent(type, {
        bubbles: true,
        cancelable: true,
        clientX: opts.x,
        clientY: opts.y,
        button: opts.button ?? 0,
        buttons: type === 'pointerup' ? 0 : 1,
        altKey: opts.altKey ?? false,
        ctrlKey: opts.ctrlKey ?? false,
        shiftKey: opts.shiftKey ?? false,
      }),
    );
  });
}

function key(opts: KeyboardEventInit & { target?: EventTarget }): void {
  act(() => {
    (opts.target ?? window).dispatchEvent(new KeyboardEvent('keydown', { bubbles: true, ...opts }));
  });
}

function dataTransfer(store: Record<string, string> = {}) {
  const data: Record<string, string> = { ...store };
  return {
    types: ['application/x-bh-pattern-id'],
    effectAllowed: '',
    dropEffect: '',
    setData: (kind: string, value: string) => {
      data[kind] = value;
    },
    getData: (kind: string) => data[kind] ?? '',
  };
}

/** Click a clip once to select it (without moving). */
function selectClip(clip: HTMLElement): void {
  rect(clip, 100);
  pointer(clip, 'pointerdown', { x: 10, y: 10 });
  pointer(window, 'pointerup', { x: 10, y: 10 });
}

describe('PlaylistWorkspace toolbar', () => {
  test('renders playlist header and mode buttons', () => {
    render(<PlaylistWorkspace />);
    expect(screen.getByText('Playlist')).toBeTruthy();
    expect(screen.getByTitle('Play the full arrangement')).toBeTruthy();
    expect(screen.getByTitle('Loop the selected pattern')).toBeTruthy();
    expect(screen.getByText('BLOCKS')).toBeTruthy();
    expect(screen.getByText('ARRANGEMENTS')).toBeTruthy();
    expect(screen.getByText(/No saved arrangements/)).toBeTruthy();
  });

  test('switches SONG/PATTERN mode and paint/select tools', () => {
    const { container } = render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByTitle('Play the full arrangement'));
    expect(actions.setPlayMode).toHaveBeenCalledWith('song');
    fireEvent.click(screen.getByTitle('Loop the selected pattern'));
    expect(actions.setPlayMode).toHaveBeenCalledWith('pattern');

    fireEvent.click(screen.getByRole('button', { name: 'SELECT' }));
    expect(screen.getByText(/Select: drag to move, edge to resize/)).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: 'PAINT' }));
    expect(screen.getByText(/Paint: click\/drag to place pattern/)).toBeTruthy();
    expect(container.querySelector('footer')).toBeNull();
  });

  test('toggles follow, zoom, snap and edit', () => {
    render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByTitle('Follow playhead'));
    fireEvent.change(screen.getByTitle('Grid snap').querySelector('select') as HTMLSelectElement, {
      target: { value: '4' },
    });
    fireEvent.change(screen.getByTitle('Zoom').querySelector('input') as HTMLInputElement, {
      target: { value: '44' },
    });
    fireEvent.click(screen.getByTitle('Edit selected pattern'));
    expect(actions.selectPattern).toHaveBeenCalledWith('p1');
    expect(actions.selectWorkspace).toHaveBeenCalledWith('piano-roll');
  });

  test('adds a section at the playhead', () => {
    render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByTitle(/Add a named song section/));
    expect(actions.upsertSection).toHaveBeenCalledTimes(1);
    expect(actions.upsertSection.mock.calls[0][0]).toMatchObject({
      name: 'Section 1',
      startBeat: 0,
      lengthBeats: 4,
    });
  });

  test('shows the selected clip in the status bar', () => {
    const { container } = render(<PlaylistWorkspace />);
    selectClip(clipElements(container)[0]);
    expect(screen.getByText(/Selected: Drums @ bar/)).toBeTruthy();
  });
});

describe('PlaylistWorkspace timeline', () => {
  test('clicking the ruler locates the playhead', () => {
    render(<PlaylistWorkspace />);
    pointer(screen.getByTitle('Click to locate playhead'), 'pointerdown', { x: 84, y: 10 });
    expect(actions.transport).toHaveBeenCalledWith('locate', 3);
  });

  test('paints a clip on the grid and continues the run while dragging', () => {
    render(<PlaylistWorkspace />);
    const grid = gridElement();
    pointer(grid, 'pointerdown', { x: 56, y: 10 });
    expect(actions.upsertClip).toHaveBeenCalledTimes(1);
    expect(actions.upsertClip.mock.calls[0][0]).toMatchObject({
      patternId: 'p1',
      trackIndex: 0,
      startBeat: 2,
      lengthBeat: 4,
      offsetBeat: 0,
    });
    pointer(window, 'pointermove', { x: 280, y: 10 });
    expect(actions.upsertClip.mock.calls.length).toBeGreaterThan(1);
    pointer(window, 'pointerup', { x: 280, y: 10 });
    expect(actions.upsertClip.mock.calls[0][0].id).not.toBe('c1');
  });

  test('selecting an empty area clears the selection', () => {
    const { container } = render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SELECT' }));
    selectClip(clipElements(container)[0]);
    pointer(gridElement(), 'pointerdown', { x: 700, y: 300 });
    expect(actions.upsertClip).not.toHaveBeenCalled();
    expect(screen.queryByTitle('Repeat (Ctrl+D)')).toBeNull();
  });

  test('moves a selected clip and routes its pattern and mixer channel', () => {
    const { container } = render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SELECT' }));
    const clip = clipElements(container)[0];
    rect(clip, 100);
    pointer(clip, 'pointerdown', { x: 10, y: 10 });
    expect(actions.selectPattern).toHaveBeenCalledWith('p1');
    expect(actions.selectMixerChannel).toHaveBeenCalledWith('ch-1');
    pointer(window, 'pointermove', { x: 38, y: 10 });
    const moved = actions.upsertClip.mock.calls.at(-1)?.[0];
    expect(moved).toMatchObject({ id: 'c1', startBeat: 1, trackIndex: 0 });
    pointer(window, 'pointerup', { x: 38, y: 10 });
  });

  test('resizes from the right edge', () => {
    const { container } = render(<PlaylistWorkspace />);
    const clip = clipElements(container)[0];
    rect(clip, 100);
    pointer(clip, 'pointerdown', { x: 95, y: 10 });
    pointer(window, 'pointermove', { x: 123, y: 10 });
    expect(actions.upsertClip.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'c1', lengthBeat: 5 });
    pointer(window, 'pointerup', { x: 123, y: 10 });
  });

  test('alt-drag copies the clip and moves the copy', () => {
    const { container } = render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByRole('button', { name: 'SELECT' }));
    const clip = clipElements(container)[0];
    rect(clip, 100);
    pointer(clip, 'pointerdown', { x: 10, y: 10, altKey: true });
    pointer(window, 'pointermove', { x: 66, y: 54 });
    const calls = actions.upsertClip.mock.calls.map((c) => c[0] as ArrangementClip);
    expect(calls.some((c) => c.id !== 'c1' && c.patternId === 'p1')).toBe(true);
    expect(calls.at(-1)).toMatchObject({ patternId: 'p1', startBeat: 2, trackIndex: 1 });
    // The copy took the selection; the toolbar now targets it.
    expect(screen.getByTitle('Repeat (Ctrl+D)')).toBeTruthy();
  });

  test('right-click deletes a clip and alt-click toggles multi-selection', () => {
    const { container } = render(<PlaylistWorkspace />);
    const clips = clipElements(container);
    fireEvent.contextMenu(clips[0]);
    expect(actions.deleteClip).toHaveBeenCalledWith('c1');

    pointer(clips[0], 'pointerdown', { x: 10, y: 10, ctrlKey: true });
    pointer(window, 'pointerup', { x: 10, y: 10 });
    pointer(clips[1], 'pointerdown', { x: 10, y: 10, ctrlKey: true });
    pointer(window, 'pointerup', { x: 10, y: 10 });
    // Deleting c1 then toggling the second clip leaves Bass selected.
    expect(screen.getByText(/Selected: Bass/)).toBeTruthy();
  });

  test('double-click opens the pattern in the piano roll', () => {
    const { container } = render(<PlaylistWorkspace />);
    fireEvent.doubleClick(clipElements(container)[0]);
    expect(actions.selectPattern).toHaveBeenCalledWith('p1');
    expect(actions.selectWorkspace).toHaveBeenCalledWith('piano-roll');
  });

  test('grid drag-over shows a ghost and drop places the pattern', () => {
    const { container } = render(<PlaylistWorkspace />);
    const blocks = Array.from(
      container.querySelectorAll<HTMLElement>('div[title="Drag to timeline, double-click to open in Piano Roll"]'),
    );
    const grid = gridElement();
    const dt = dataTransfer();
    fireEvent.dragStart(blocks[1], { dataTransfer: dt });
    expect(dt.getData('application/x-bh-pattern-id')).toBe('p2');
    // jsdom's DragEvent drops the mouse coordinates, so dispatch a MouseEvent
    // carrying the dataTransfer instead.
    const dragEvent = (type: 'dragover' | 'drop', x: number, y: number) => {
      const ev = new MouseEvent(type, { bubbles: true, cancelable: true, clientX: x, clientY: y });
      Object.defineProperty(ev, 'dataTransfer', { value: dt });
      act(() => {
        grid.dispatchEvent(ev);
      });
    };
    dragEvent('dragover', 56, 10);
    expect(screen.getByText('Bass', { selector: 'div[class*="border-dashed"] div' })).toBeTruthy();
    dragEvent('drop', 56, 10);
    expect(actions.upsertClip).toHaveBeenCalled();
    expect(actions.upsertClip.mock.calls.at(-1)?.[0]).toMatchObject({
      patternId: 'p2',
      trackIndex: 0,
    });
    fireEvent.dragEnd(blocks[1]);
    expect(actions.setPlayMode).toHaveBeenCalledWith('song');
  });

  test('dropping a foreign payload is ignored and drag-leave drops the ghost', () => {
    const { container } = render(<PlaylistWorkspace />);
    const grid = gridElement();
    const dt = dataTransfer({ 'text/plain': 'nope' });
    dt.getData = () => '';
    fireEvent.dragOver(grid, { dataTransfer: dt });
    fireEvent.dragLeave(grid, { dataTransfer: dt });
    fireEvent.drop(grid, { dataTransfer: dt });
    expect(actions.upsertClip).not.toHaveBeenCalled();

    const block = container.querySelector<HTMLElement>(
      'div[title="Drag to timeline, double-click to open in Piano Roll"]',
    )!;
    const dt2 = dataTransfer();
    fireEvent.dragStart(block, { dataTransfer: dt2 });
    fireEvent.dragOver(grid, { dataTransfer: dt2 });
    fireEvent.dragLeave(grid, { dataTransfer: dt2 });
    expect(screen.queryByText('Drums', { selector: 'div[class*="border-dashed"] div' })).toBeNull();
  });
});

describe('PlaylistWorkspace clip editing', () => {
  test('repeats, splits and deletes the selected clip', () => {
    const { container } = render(<PlaylistWorkspace />);
    selectClip(clipElements(container)[0]);

    fireEvent.click(screen.getByTitle('Repeat (Ctrl+D)'));
    expect(actions.upsertClip.mock.calls.at(-1)?.[0]).toMatchObject({ startBeat: 4, patternId: 'p1' });

    // DUP re-selects the copy; move the selection back to the original clip.
    selectClip(clipElements(container)[0]);
    act(() => {
      applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, positionBeats: 2 } });
    });
    fireEvent.click(screen.getByTitle('Split at playhead'));
    const splitCalls = actions.upsertClip.mock.calls.slice(-2).map((c) => c[0] as ArrangementClip);
    expect(splitCalls[0]).toMatchObject({ id: 'c1', lengthBeat: 2 });
    expect(splitCalls[1]).toMatchObject({ startBeat: 2, lengthBeat: 2, offsetBeat: 2 });

    fireEvent.click(screen.getByTitle('Delete (Del)'));
    // SPLIT selects the right-hand half, so Delete removes that half.
    expect(actions.deleteClip).toHaveBeenCalledTimes(1);
    expect(actions.deleteClip.mock.calls[0][0]).not.toBe('c1');
  });

  test('drives clips from the keyboard', () => {
    const { container } = render(<PlaylistWorkspace />);
    selectClip(clipElements(container)[0]);

    key({ key: 'ArrowRight' });
    expect(actions.upsertClip.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'c1', startBeat: 1 });
    key({ key: 'ArrowLeft', shiftKey: true });
    expect(actions.upsertClip.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'c1', startBeat: 0 });
    key({ key: 'ArrowDown' });
    expect(actions.upsertClip.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'c1', trackIndex: 1 });

    key({ key: 'm' });
    expect(actions.upsertClip.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'c1', mute: true });
    key({ key: 'u' });
    expect(actions.upsertPattern).toHaveBeenCalledTimes(1);
    expect(actions.upsertPattern.mock.calls[0][0].id).not.toBe('p1');

    key({ key: 'a', ctrlKey: true });
    key({ key: 'd', ctrlKey: true });
    expect(actions.upsertClip.mock.calls.at(-1)?.[0].id).not.toBe('c1');

    key({ key: 'Delete' });
    expect(actions.deleteClip).toHaveBeenCalled();
    key({ key: 'Escape' });
    expect(screen.queryByTitle('Repeat (Ctrl+D)')).toBeNull();
  });

  test('ignores key presses while typing', () => {
    render(<PlaylistWorkspace />);
    const input = document.createElement('input');
    document.body.appendChild(input);
    input.focus();
    key({ key: 'Delete', target: input });
    key({ key: 'm', target: input });
    expect(actions.deleteClip).not.toHaveBeenCalled();
    input.remove();
  });

  test('uses the saved arrangement clips when nothing is selected for split', () => {
    reset({ selectedClipId: null });
    const { container } = render(<PlaylistWorkspace />);
    // No selection: SPLIT is not rendered at all.
    expect(screen.queryByTitle('Split at playhead')).toBeNull();
    expect(clipElements(container)).toHaveLength(2);
  });
});

describe('PlaylistWorkspace pattern blocks', () => {
  test('selects, duplicates and opens patterns', () => {
    const { container } = render(<PlaylistWorkspace />);
    const blocks = Array.from(
      container.querySelectorAll<HTMLElement>('div[title="Drag to timeline, double-click to open in Piano Roll"]'),
    );

    fireEvent.click(blocks[1]);
    expect(actions.selectPattern).toHaveBeenCalledWith('p2');
    expect(actions.selectMixerChannel).toHaveBeenCalledWith('ch-2');

    fireEvent.doubleClick(blocks[0]);
    expect(actions.selectWorkspace).toHaveBeenCalledWith('piano-roll');

    const dup = blocks[1].querySelector<HTMLElement>('button[title="Duplicate pattern"]');
    fireEvent.click(dup!);
    const clone = actions.upsertPattern.mock.calls.at(-1)?.[0] as Pattern;
    expect(clone.name).toBe('Drums Copy');
    expect(clone.id).not.toBe('p1');
    expect(actions.selectPattern).toHaveBeenCalledWith(clone.id);

    // The row's Piano Roll button opens the block without duplicating it.
    const editorButton = blocks[0].querySelector<HTMLElement>('button[title="Edit in Piano Roll"]');
    fireEvent.click(editorButton!);
    expect(actions.selectWorkspace).toHaveBeenCalledWith('piano-roll');
  });

  test('edits the selected pattern through the inspector', () => {
    const { container } = render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByText('DETAILS'));
    expect(screen.getByText('PATTERN INSPECTOR')).toBeTruthy();
    expect(screen.getByText('HIDE DETAILS')).toBeTruthy();

    const inputs = container.querySelectorAll<HTMLInputElement>('div[class*="bg-[var(--mpc-console-ink)]"] input');
    const name = Array.from(inputs).find((i) => i.value === 'Drums')!;
    fireEvent.change(name, { target: { value: 'Kick + Snare' } });
    expect(actions.upsertPattern.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'p1', name: 'Kick + Snare' });

    const length = Array.from(inputs).find((i) => i.type === 'number')!;
    fireEvent.change(length, { target: { value: '8' } });
    expect(actions.upsertPattern.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'p1', lengthBeats: 8 });

    const lane = Array.from(container.querySelectorAll<HTMLSelectElement>('select')).find(
      (s) => s.value === 'drum',
    )!;
    fireEvent.change(lane, { target: { value: 'melodic' } });
    expect(actions.upsertPattern.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'p1', laneKind: 'melodic' });

    const channel = Array.from(inputs).find((i) => i.value === 'ch-1')!;
    fireEvent.change(channel, { target: { value: 'ch-3' } });
    expect(actions.upsertPattern.mock.calls.at(-1)?.[0]).toMatchObject({ id: 'p1', channelId: 'ch-3' });
  });

  test('renders no pattern blocks when the playlist is empty', () => {
    reset({ patterns: [], clips: [], selectedPatternId: null, selectedClipId: null });
    const { container } = render(<PlaylistWorkspace />);
    expect(container.querySelectorAll('div[title="Drag to timeline, double-click to open in Piano Roll"]')).toHaveLength(0);
    expect((screen.getByTitle('Edit selected pattern') as HTMLButtonElement).disabled).toBe(true);
    expect(screen.getByText(/No saved arrangements/)).toBeTruthy();
  });
});

describe('PlaylistWorkspace sections', () => {
  test('adds, names, loops and deletes song sections', () => {
    reset({
      sections: [
        { id: 'sec1', name: 'Verse', startBeat: 0, lengthBeats: 4, color: '#ff0000' },
        { id: 'sec2', name: 'Chorus', startBeat: 8, lengthBeats: 4, color: '#00ff00' },
      ],
    });
    const { container } = render(<PlaylistWorkspace />);
    const sections = sectionElements(container);
    expect(sections).toHaveLength(2);

    fireEvent.click(sections[0]);
    expect(actions.transport).toHaveBeenCalledWith('locate', 0);

    // Clicking the already-selected section opens its rename input.
    fireEvent.click(sections[0]);
    const input = sections[0].querySelector('input') as HTMLInputElement;
    expect(input).toBeTruthy();
    fireEvent.change(input, { target: { value: 'Intro' } });
    fireEvent.blur(input);
    expect(actions.upsertSection).toHaveBeenCalledWith(expect.objectContaining({ id: 'sec1', name: 'Intro' }));

    // Pointer-down on a section must not locate through the ruler beneath it.
    vi.clearAllMocks();
    pointer(sections[0], 'pointerdown', { x: 5, y: 5 });
    expect(actions.transport).not.toHaveBeenCalled();

    // Clicking inside the rename field keeps editing instead of re-locating.
    fireEvent.click(sections[0]);
    const editAgain = sections[0].querySelector('input') as HTMLInputElement;
    fireEvent.click(editAgain);
    fireEvent.doubleClick(editAgain);
    expect(sections[0].querySelector('input')).toBeTruthy();
    fireEvent.keyDown(editAgain, { key: 'Escape' });

    fireEvent.click(sections[1]);
    fireEvent.doubleClick(sections[1]);
    expect(actions.setSequencerLoop).toHaveBeenCalledWith(true, 8, 12);

    fireEvent.contextMenu(sections[1]);
    expect(actions.deleteSection).toHaveBeenCalledWith('sec2');
  });

  test('Enter commits and Escape cancels a section rename', () => {
    reset({
      sections: [{ id: 'sec1', name: 'Verse', startBeat: 0, lengthBeats: 4, color: '#ff0000' }],
    });
    const { container } = render(<PlaylistWorkspace />);
    const section = sectionElements(container)[0];
    fireEvent.click(section);
    fireEvent.click(section);
    const input = section.querySelector('input') as HTMLInputElement;
    fireEvent.change(input, { target: { value: 'Bridge' } });
    fireEvent.keyDown(input, { key: 'Escape' });
    fireEvent.blur(input);
    // Escape cleared the editor, so the blur has nothing to commit.
    expect(actions.upsertSection).not.toHaveBeenCalled();

    fireEvent.click(section);
    fireEvent.click(section);
    const again = section.querySelector('input') as HTMLInputElement;
    fireEvent.change(again, { target: { value: 'Bridge' } });
    fireEvent.keyDown(again, { key: 'Enter' });
    expect(actions.upsertSection).toHaveBeenCalledWith(
      expect.objectContaining({ id: 'sec1', name: 'Bridge' }),
    );
  });
});

describe('PlaylistWorkspace arrangements', () => {
  const saved = {
    id: 'arr1',
    name: 'Take 1',
    clips: clips(),
    createdAt: 1,
  };

  test('saves, recalls and deletes arrangements', () => {
    reset({ arrangements: [{ ...saved }] });
    render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByTitle('Snapshot the current timeline clips as a named arrangement'));
    expect(actions.saveArrangement.mock.calls.at(-1)?.[0]).toMatchObject({
      name: 'Arrangement 2',
      clips: clips(),
    });

    fireEvent.click(screen.getByTitle('Replace the timeline with this arrangement (patterns are shared)'));
    expect(actions.recallArrangement).toHaveBeenCalledWith('arr1');
    expect(actions.setPlayMode).toHaveBeenCalledWith('song');

    fireEvent.click(screen.getByTitle('Delete arrangement'));
    expect(actions.deleteArrangement).toHaveBeenCalledWith('arr1');
  });

  test('renames an arrangement and cancels with Escape', () => {
    reset({ arrangements: [{ ...saved }] });
    const { container } = render(<PlaylistWorkspace />);
    const rename = container.querySelector<HTMLElement>('button[title="Double-click to rename"]');
    fireEvent.doubleClick(rename!);
    const input = container.querySelector<HTMLInputElement>('input[maxlength="32"]');
    fireEvent.change(input!, { target: { value: 'Final' } });
    fireEvent.blur(input!);
    expect(actions.saveArrangement).toHaveBeenCalledWith(
      expect.objectContaining({ id: 'arr1', name: 'Final' }),
    );

    const reopen = container.querySelector<HTMLElement>('button[title="Double-click to rename"]');
    fireEvent.doubleClick(reopen!);
    const again = container.querySelector<HTMLInputElement>('input[maxlength="32"]');
    fireEvent.change(again!, { target: { value: 'Nope' } });
    fireEvent.keyDown(again!, { key: 'Escape' });
    fireEvent.blur(again!);
    expect(actions.saveArrangement).toHaveBeenCalledTimes(1);
  });
});

describe('PlaylistWorkspace tracks', () => {
  test('renames, mutes, solos, colors and creates patterns per track', () => {
    const { container } = render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByText('SHOW'));
    expect(screen.getByText('HIDE')).toBeTruthy();

    const mute = screen.getAllByTitle('Mute track');
    expect(mute).toHaveLength(8);
    fireEvent.click(mute[0]);
    expect(actions.setSequencerTracks.mock.calls.at(-1)?.[0][0]).toMatchObject({
      id: 'track-1',
      mute: true,
    });

    fireEvent.click(screen.getAllByTitle('Solo track')[1]);
    expect(actions.setSequencerTracks.mock.calls.at(-1)?.[0][1]).toMatchObject({
      id: 'track-2',
      solo: true,
    });

    const color = container.querySelector<HTMLInputElement>('input[type="color"]');
    fireEvent.change(color!, { target: { value: '#00ff00' } });
    expect(actions.setSequencerTracks.mock.calls.at(-1)?.[0][0].color).toBe('#00ff00');

    const rename = container.querySelector<HTMLElement>('button[title*="double-click to rename"]');
    fireEvent.doubleClick(rename!);
    const input = container.querySelector<HTMLInputElement>(
      'div[class*="bg-[var(--mpc-console-ink)]"] input:not([type="color"])',
    );
    fireEvent.change(input!, { target: { value: 'Drums Bus' } });
    fireEvent.blur(input!);
    expect(actions.setSequencerTracks.mock.calls.at(-1)?.[0][0].name).toBe('Drums Bus');

    // Enter commits the rename; Escape drops it without touching the tracks.
    fireEvent.doubleClick(container.querySelector<HTMLElement>('button[title*="double-click to rename"]')!);
    const enterInput = container.querySelector<HTMLInputElement>(
      'div[class*="bg-[var(--mpc-console-ink)]"] input:not([type="color"])',
    )!;
    enterInput.focus();
    fireEvent.change(enterInput, { target: { value: 'Keys Bus' } });
    const commits = actions.setSequencerTracks.mock.calls.length;
    fireEvent.keyDown(enterInput, { key: 'Enter' });
    expect(actions.setSequencerTracks.mock.calls.at(-1)?.[0][0].name).toBe('Keys Bus');
    expect(actions.setSequencerTracks.mock.calls.length).toBe(commits + 1);

    fireEvent.doubleClick(container.querySelector<HTMLElement>('button[title*="double-click to rename"]')!);
    const escInput = container.querySelector<HTMLInputElement>(
      'div[class*="bg-[var(--mpc-console-ink)]"] input:not([type="color"])',
    )!;
    escInput.focus();
    fireEvent.change(escInput, { target: { value: 'Nope' } });
    fireEvent.keyDown(escInput, { key: 'Escape' });
    expect(actions.setSequencerTracks.mock.calls.length).toBe(commits + 1);

    const plus = screen.getAllByTitle('Create/select pattern for this track');
    fireEvent.click(plus[1]);
    expect(actions.selectPattern).toHaveBeenCalledWith('p2');
    fireEvent.click(plus[0]);
    expect(actions.upsertPattern).toHaveBeenCalledTimes(1);

    fireEvent.click(screen.getByText('+ Add Instrument Track'));
    expect(actions.setSequencerTracks).toHaveBeenCalled();
    expect(actions.upsertPattern).toHaveBeenCalledTimes(2);
    expect(actions.selectPattern).toHaveBeenCalledTimes(3);
  });

  test('hides the track list again', () => {
    render(<PlaylistWorkspace />);
    fireEvent.click(screen.getByText('SHOW'));
    fireEvent.click(screen.getByText('HIDE'));
    expect(screen.queryByTitle('Mute track')).toBeNull();
  });
});

describe('PlaylistWorkspace boot and timeline', () => {
  test('seeds the starter patterns and clips on first boot', () => {
    const snap = getState();
    // A fresh engine boots with no patterns or clips, which is the one state
    // the starter arrangement is seeded from.
    act(() => {
      applyEvent({
        type: 'SNAPSHOT',
        params: snap.params,
        transport: { ...snap.transport, playMode: 'pattern' },
        project: snap.project,
        sample: null,
        slices: [],
        pads: snap.pads,
        memory: snap.memory,
        sequencer: baseSequencer({
          patterns: [],
          clips: [],
          selectedPatternId: null,
          selectedClipId: null,
          sections: [],
          arrangements: [],
        }),
        mixer: snap.mixer,
        midi: snap.midi,
      });
    });

    render(<PlaylistWorkspace />);
    expect(actions.upsertPattern).toHaveBeenCalledTimes(4);
    expect(actions.upsertPattern.mock.calls.map(([p]) => (p as Pattern).name)).toEqual([
      'Drums', 'Bass', 'Keys', 'Melody',
    ]);
    expect(actions.upsertClip).toHaveBeenCalledTimes(4);
    expect(actions.selectPattern).toHaveBeenCalledTimes(1);
    expect(actions.selectPattern.mock.calls[0][0]).toBe(
      (actions.upsertPattern.mock.calls[0][0] as Pattern).id,
    );
    expect(actions.setPlayMode).toHaveBeenCalledWith('song');
  });

  test('paint creates the first pattern when the playlist is empty', () => {
    // With nothing to fall back to, the first paint creates the pattern.
    reset({ patterns: [], clips: [], selectedPatternId: null, selectedClipId: null });
    render(<PlaylistWorkspace />);
    pointer(gridElement(), 'pointerdown', { x: 56, y: 10 });
    // A previous boot test can leave the engine ready, which seeds its own
    // patterns first; this paint is the one that has to create Pattern 1.
    const created = actions.upsertPattern.mock.calls
      .map(([p]) => p as Pattern)
      .find((p) => p.name === 'Pattern 1');
    expect(created).toBeTruthy();
    expect(actions.selectPattern).toHaveBeenCalledWith(created!.id);
    // The new pattern has no block yet, so the paint places no clip for it.
    expect(
      actions.upsertClip.mock.calls.some(([c]) => (c as ArrangementClip).patternId === created!.id),
    ).toBe(false);
  });

  test('follows the playhead, blocks the default menu and syncs the ruler', () => {
    render(<PlaylistWorkspace />);
    const grid = gridElement();
    rect(grid, 100, 100);
    act(() => {
      applyEvent({
        type: 'TRANSPORT_STATE',
        state: { ...getState().transport, playing: true, positionBeats: 100 },
      });
    });
    // With the playhead far outside the view, follow scrolls the grid to it.
    expect(grid.scrollLeft).toBeGreaterThan(0);

    expect(fireEvent.contextMenu(grid)).toBe(false);

    const ruler = screen.getByTitle('Click to locate playhead');
    grid.scrollLeft = 56;
    fireEvent.scroll(grid);
    expect(ruler.scrollLeft).toBe(56);
  });
});
