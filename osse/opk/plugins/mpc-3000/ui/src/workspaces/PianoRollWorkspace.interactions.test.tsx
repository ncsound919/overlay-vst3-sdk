// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

// The workspace owns no note state: it reads patterns from the store and writes
// them through engineActions, which normally round-trip through the engine.
// These two writes are applied straight to the store so interaction tests can
// observe the result without a running engine.
vi.mock('../hooks/useEngine', async () => {
  const store = await import('../state/store');
  const patchSequencer = (fn: (seq: ReturnType<typeof store.getState>['sequencer']) => ReturnType<typeof store.getState>['sequencer']) => {
    store.applyEvent({ type: 'SEQUENCER_STATE', sequencer: fn(store.getState().sequencer) } as never);
  };
  const actions: Record<string, unknown> = {
    setPatternNotes: (patternId: string, notes: unknown[]) => patchSequencer((seq) => ({
      ...seq,
      patterns: seq.patterns.map((p) => (p.id === patternId ? { ...p, notes: notes as typeof p.notes } : p)),
    })),
    setParamReal: vi.fn(),
    upsertPattern: (pattern: { id: string }) => patchSequencer((seq) => ({
      ...seq,
      patterns: seq.patterns.some((p) => p.id === pattern.id)
        ? seq.patterns.map((p) => (p.id === pattern.id ? (pattern as typeof p) : p))
        : [...seq.patterns, pattern as (typeof seq.patterns)[number]],
    })),
  };
  return {
    engineActions: new Proxy(actions, {
      get: (target, key: string) => { (target[key] ??= vi.fn()); return target[key]; },
    }),
    useEngine: () => {},
  };
});

import { engineActions } from '../hooks/useEngine';
import { setSectionVisible } from '../lib/preferences';
import { applyEvent, getState } from '../state/store';
import type { NoteEvent, Pattern, SequencerState } from '../types/protocol';
import { PianoRollWorkspace } from './PianoRollWorkspace';

if (!(Element.prototype as unknown as { setPointerCapture?: unknown }).setPointerCapture) {
  (Element.prototype as unknown as { setPointerCapture: () => void }).setPointerCapture = () => {};
  (Element.prototype as unknown as { releasePointerCapture: () => void }).releasePointerCapture = () => {};
}

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
  setSectionVisible('pianoroll.advanced', false);
});

const KEY_W = 78;
const ROW_H = 22;
const BEAT_W = 72;

const melodic = (over: Partial<Pattern> = {}): Pattern => ({
  id: 'm1',
  name: 'Lead',
  color: '#6ab0ff',
  lengthBeats: 4,
  channelId: 'synth',
  laneKind: 'melodic',
  notes: [
    { id: 'm-a', pitch: 60, startBeat: 0, lengthBeat: 1, velocity: 100 },
    { id: 'm-b', pitch: 64, startBeat: 1, lengthBeat: 1, velocity: 80, pan: -0.5, releaseBeat: 1, cc74: 40 },
  ],
  scaleRoot: 0,
  scaleMode: 'off',
  automationLanes: [],
  ...over,
});

const drum = (over: Partial<Pattern> = {}): Pattern => ({
  id: 'd1',
  name: 'Drums',
  color: '#ff6b6b',
  lengthBeats: 4,
  channelId: 'ch-1',
  laneKind: 'drum',
  notes: [
    { id: 'd-a', pitch: 0, startBeat: 0, lengthBeat: 1, velocity: 100 },
    { id: 'd-b', pitch: 4, startBeat: 1, lengthBeat: 0.5, velocity: 80 },
  ],
  automationLanes: [],
  ...over,
});

function show(patterns: Pattern[], selected: string, extra: Partial<SequencerState> = {}): void {
  applyEvent({
    type: 'SEQUENCER_STATE',
    sequencer: {
      patterns,
      clips: extra.clips ?? [{ id: 'c1', patternId: selected, trackIndex: 0, startBeat: 0, lengthBeat: 4, offsetBeat: 0 }],
      tracks: extra.tracks ?? [],
      trackCount: 8,
      selectedPatternId: selected,
      selectedClipId: null,
      snapBeat: 0.25,
      sections: [],
      arrangements: [],
      ...extra,
    },
  });
  applyEvent({
    type: 'TRANSPORT_STATE',
    state: {
      ...getState().transport,
      playing: false,
      positionBeats: 0,
      playMode: 'pattern',
      loopEnabled: false,
      activePatternId: selected,
    },
  });
}

const patternOf = (id: string): Pattern | undefined => getState().sequencer.patterns.find((p) => p.id === id);
const notesOf = (id: string): NoteEvent[] => patternOf(id)?.notes ?? [];

function pointer(
  el: Element | Window,
  type: 'pointerdown' | 'pointermove' | 'pointerup',
  x: number,
  y: number,
  opts: { button?: number; altKey?: boolean; shiftKey?: boolean; ctrlKey?: boolean } = {},
): void {
  act(() => {
    el.dispatchEvent(
      new MouseEvent(type, {
        bubbles: true,
        cancelable: true,
        clientX: x,
        clientY: y,
        button: opts.button ?? 0,
        buttons: type === 'pointerup' ? 0 : opts.button === 2 ? 2 : 1,
        altKey: opts.altKey ?? false,
        shiftKey: opts.shiftKey ?? false,
        ctrlKey: opts.ctrlKey ?? false,
      }),
    );
  });
}

function key(init: KeyboardEventInit & { target?: EventTarget } = {}): void {
  act(() => {
    (init.target ?? window).dispatchEvent(new KeyboardEvent('keydown', { bubbles: true, cancelable: true, ...init }));
  });
}

function field(container: HTMLElement) {
  const grid = container.querySelector('div[class*="rgba(10,14,18,0.35)"]') as HTMLElement;
  const laneStrip = container.querySelector('div[class*="h-20"]') as HTMLElement;
  return { grid, laneStrip };
}

/** Client point for a grid row/beat (the grid hit test subtracts the key column). */
const gridPoint = (row: number, beat: number) => ({ x: KEY_W + beat * BEAT_W + 4, y: row * ROW_H + ROW_H / 2 });
const rowForPitch = (pitch: number) => 84 - pitch;
const noteCount = (container: HTMLElement) =>
  container.querySelectorAll('div[title*="vel "]').length;

describe('PianoRollWorkspace toolbar', () => {
  beforeEach(() => {
    setSectionVisible('pianoroll.advanced', true);
    show([melodic(), { ...melodic(), id: 'm2', name: 'Chords' }], 'm1');
  });

  it('selects a pattern and creates a new one', () => {
    const { container } = render(<PianoRollWorkspace />);
    const selects = container.querySelectorAll('select');
    const patternSelect = selects[0] as HTMLSelectElement;
    expect(patternSelect.value).toBe('m1');
    fireEvent.change(patternSelect, { target: { value: 'm2' } });
    expect(getState().sequencer.selectedPatternId).toBe('m1'); // selectPattern is engine-only

    fireEvent.click(screen.getByTitle('Create new pattern'));
    const patterns = getState().sequencer.patterns;
    expect(patterns).toHaveLength(3);
    expect(patterns[2].name).toBe('Pattern 3');
    expect(patterns[2].lengthBeats).toBe(4);
  });

  it('changes snap, paste mode, length, lane kind and routing', () => {
    const { container } = render(<PianoRollWorkspace />);
    const selects = Array.from(container.querySelectorAll('select')) as HTMLSelectElement[];
    // 0 pattern, 1 snap, 2 paste mode, 3 length, 4 lane kind, 5 channel, 6 scale, 7 root, 8 lane
    fireEvent.change(selects[1], { target: { value: '1' } });
    expect(selects[1].value).toBe('1');

    fireEvent.change(selects[2], { target: { value: 'replace' } });
    expect((screen.getByTitle(/Paste mode/) as HTMLSelectElement).value).toBe('replace');
    fireEvent.change(screen.getByTitle(/Paste mode/), { target: { value: 'insert' } });

    fireEvent.change(selects[3], { target: { value: '8' } });
    expect(patternOf('m1')?.lengthBeats).toBe(8);

    fireEvent.change(selects[4], { target: { value: 'drum' } });
    expect(patternOf('m1')?.laneKind).toBe('drum');
    expect(screen.getAllByText(/^A\d\d/).length).toBeGreaterThan(0);

    fireEvent.change(selects[5], { target: { value: 'synth' } });
    expect(patternOf('m1')?.channelId).toBe('synth');
  });

  it('toggles scale mode, fold and root', () => {
    const { container } = render(<PianoRollWorkspace />);
    const selects = Array.from(container.querySelectorAll('select')) as HTMLSelectElement[];
    fireEvent.change(selects[6], { target: { value: 'major' } });
    expect(patternOf('m1')?.scaleMode).toBe('major');
    fireEvent.change(selects[6], { target: { value: 'minor' } });
    expect(patternOf('m1')?.scaleMode).toBe('minor');
    fireEvent.change(selects[6], { target: { value: 'pentatonic' } });
    fireEvent.change(selects[6], { target: { value: 'off' } });

    fireEvent.change(selects[7], { target: { value: '7' } });
    expect(patternOf('m1')?.scaleRoot).toBe(7);

    fireEvent.click(screen.getByText('Fold'));
    expect(patternOf('m1')?.foldScale).toBe(true);
    fireEvent.click(screen.getByText('Fold'));
    expect(patternOf('m1')?.foldScale).toBe(false);

    // Folding a scale hides out-of-scale rows but keeps a usable grid.
    fireEvent.change(selects[6], { target: { value: 'major' } });
    fireEvent.click(screen.getByText('Fold'));
    expect(screen.getAllByText('C').length).toBeGreaterThan(0);
  });

  it('changes the active lane strip between velocity, pan, release and CC74', () => {
    const { container } = render(<PianoRollWorkspace />);
    const lane = screen.getByTitle('Edit lane') as HTMLSelectElement;
    for (const value of ['pan', 'release', 'cc74', 'velocity']) {
      fireEvent.change(lane, { target: { value } });
      expect(lane.value).toBe(value);
      expect(container.textContent).toContain(value);
    }
  });

  it('toggles follow, audition and drum mapping filters', () => {
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Auto-scroll to follow playhead during playback'));
    fireEvent.click(screen.getByTitle('Audition notes when drawing/selecting'));

    // Drum programs offer the mapped/used-pad filter.
    const selects = Array.from(container.querySelectorAll('select')) as HTMLSelectElement[];
    fireEvent.change(selects[4], { target: { value: 'drum' } });
    fireEvent.click(screen.getByTitle('Show only mapped/used drum pads'));
    expect(container.textContent).toContain('A01');
    fireEvent.click(screen.getByTitle('Show only mapped/used drum pads'));
  });

  it('zooms horizontally, vertically and resets', () => {
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Horizontal zoom out'));
    fireEvent.click(screen.getByTitle('Horizontal zoom in'));
    fireEvent.click(screen.getByTitle('Vertical zoom out'));
    fireEvent.click(screen.getByTitle('Vertical zoom in'));
    fireEvent.click(screen.getByTitle('Horizontal zoom out'));
    fireEvent.click(screen.getByTitle('Horizontal zoom out'));
    fireEvent.click(screen.getByTitle('Reset zoom'));
    expect(screen.getByTitle('Reset zoom').textContent).toContain('100%');
  });

  it('plays the pattern mode toggle and timing-correct strip', () => {
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByText('pattern'));
    fireEvent.click(screen.getByTitle('1/16 note (0.25 beats)'));
    fireEvent.change(screen.getByLabelText('Timing correct strength percent'), { target: { value: '50' } });
    fireEvent.click(screen.getByLabelText('Timing correct: quantize pattern'));
  });

  it('quantizes, duplicates and deletes whole-pattern selections', () => {
    const { container } = render(<PianoRollWorkspace />);
    // Nothing selected: Q and Dup target the whole pattern.
    fireEvent.click(screen.getByTitle(/Quantize selected notes/));
    expect(notesOf('m1')).toHaveLength(2);
    fireEvent.click(screen.getByText('Dup'));
    expect(notesOf('m1')).toHaveLength(2); // duplicate needs a selection
    fireEvent.click(screen.getByLabelText('Delete selected notes'));
    expect(notesOf('m1')).toHaveLength(2);

    // Select a note, then delete it.
    const { grid } = field(container);
    fireEvent.click(screen.getByText('select'));
    pointer(grid, 'pointerdown', KEY_W + 10, rowForPitch(60) * ROW_H + 11);
    pointer(window, 'pointerup', KEY_W + 10, rowForPitch(60) * ROW_H + 11);
    fireEvent.click(screen.getByLabelText('Delete selected notes'));
    expect(notesOf('m1')).toHaveLength(1);
  });
});

describe('PianoRollWorkspace advanced controls', () => {
  beforeEach(() => {
    setSectionVisible('pianoroll.advanced', true);
    show([melodic(), { ...melodic(), id: 'm2', name: 'Chords' }], 'm1');
  });

  it('opens the advanced strip and toggles ghosts', () => {
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    expect(screen.getByText('Less')).toBeTruthy();
    // Ghost notes from the other melodic pattern render as overlays by default.
    expect(container.querySelectorAll('div[style*="0.06"]').length).toBeGreaterThan(0);
    fireEvent.click(screen.getByText('Ghost'));
    expect(container.querySelectorAll('div[style*="0.06"]').length).toBe(0);
    fireEvent.click(screen.getByText('Ghost'));
    const ghostSelect = screen.getAllByRole('combobox').find((s) => (s as HTMLSelectElement).value === 'all') as HTMLSelectElement;
    fireEvent.change(ghostSelect, { target: { value: 'm2' } });
    fireEvent.click(screen.getByText('Less'));
  });

  it('runs the note tools on all notes', () => {
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.click(screen.getByTitle(/Humanize selected notes/));
    fireEvent.click(screen.getByTitle(/Strum: stagger selected notes/));
    fireEvent.click(screen.getByTitle(/Arpeggiate: spread selected notes/));
    fireEvent.click(screen.getByTitle('Legato (L)'));
    fireEvent.click(screen.getByTitle('Mute selected (M)'));
    expect(getState().sequencer.patterns[0].notes.length).toBe(2);
  });

  it('applies swing to selected notes', () => {
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.click(screen.getByTitle('Apply swing to selected notes'));
    fireEvent.change(screen.getByTitle(/Apply swing to selected notes/) ?? screen.getAllByRole('spinbutton')[0], {
      target: { value: '60' },
    });
  });

  it('generates progression, session, analysis and takes', () => {
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.click(screen.getByTitle(/Generate chord progression/));
    fireEvent.click(screen.getByTitle(/Generate session-player accompaniment/));
    fireEvent.click(screen.getByTitle(/Analyze current pattern notation/));
    fireEvent.click(screen.getByTitle(/Generate a new session take/));
    fireEvent.click(screen.getByTitle(/Promote selected take/));
    // No pattern id matches `::take-N`, so promote stays inert.
    expect(getState().sequencer.patterns[0].id).toBe('m1');
  });

  it('edits MIDI channel, track, GM map and import target', () => {
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    const numbers = Array.from(container.querySelectorAll('input[type="number"]')) as HTMLInputElement[];
    // Order: TC strength (100), swing (60), generation seed (1), MIDI channel (1), track (0).
    const chInput = numbers[3];
    fireEvent.change(chInput, { target: { value: '20' } });
    expect(chInput.value).toBe('16');
    fireEvent.change(chInput, { target: { value: '3' } });
    const trkInput = numbers[4];
    fireEvent.change(trkInput, { target: { value: '5' } });
    expect(trkInput.value).toBe('5');
    fireEvent.click(screen.getByText('GM'));
    fireEvent.click(screen.getByText('NewPat'));
    fireEvent.click(screen.getByText('MIDI In'));
  });

  it('closes same-pitch gaps with legato and swings off-beat notes', () => {
    show([melodic({
      notes: [
        { id: 'l-a', pitch: 60, startBeat: 0, lengthBeat: 0.5, velocity: 100 },
        { id: 'l-b', pitch: 60, startBeat: 2, lengthBeat: 0.5, velocity: 100 },
        { id: 'l-c', pitch: 64, startBeat: 0.5, lengthBeat: 0.5, velocity: 100 },
      ],
    })], 'm1');
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));

    fireEvent.click(screen.getByTitle('Legato (L)'));
    expect(notesOf('m1').find((n) => n.id === 'l-a')?.lengthBeat).toBe(2);

    // 50% is straight time; 60% pushes only the off-beat notes.
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, swing: 60 } });
    fireEvent.click(screen.getByTitle('Apply swing to selected notes'));
    expect(notesOf('m1').find((n) => n.id === 'l-c')?.startBeat).toBeGreaterThan(0.5);
  });

  it('snaps a drawn note onto the major scale', () => {
    const { container } = render(<PianoRollWorkspace />);
    const selects = Array.from(container.querySelectorAll('select')) as HTMLSelectElement[];
    fireEvent.change(selects[6], { target: { value: 'major' } });
    fireEvent.click(screen.getByText('draw'));

    const { grid } = field(container);
    const y = rowForPitch(61) * ROW_H + 11;
    pointer(grid, 'pointerdown', KEY_W + 2 * BEAT_W + 4, y);
    pointer(window, 'pointerup', KEY_W + 2 * BEAT_W + 4, y);
    // C# is out of C major, so the pencil moves it to the nearest scale pitch.
    expect(notesOf('m1').some((n) => n.pitch === 62 && n.startBeat === 2)).toBe(true);

    // A# is out of C pentatonic, whose nearest scale note is below it.
    fireEvent.change(selects[6], { target: { value: 'pentatonic' } });
    const down = rowForPitch(58) * ROW_H + 11;
    pointer(grid, 'pointerdown', KEY_W + 3 * BEAT_W + 4, down);
    pointer(window, 'pointerup', KEY_W + 3 * BEAT_W + 4, down);
    expect(notesOf('m1').some((n) => n.pitch === 57 && n.startBeat === 3)).toBe(true);
  });

  it('edits swing, generation style, role and seed', () => {
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));

    const swing = container.querySelector('input[type="number"][min="50"][max="75"]') as HTMLInputElement;
    // 55 differs from both the default 50 and the 60 a previous test leaves behind,
    // so React's value tracker always sees a change and fires onChange.
    fireEvent.change(swing, { target: { value: '55' } });
    expect(vi.mocked(engineActions.setParamReal)).toHaveBeenLastCalledWith('seq.swing', 55);

    const style = screen.getByTitle('Session/player style archetype (abstracted, no named artists)') as HTMLSelectElement;
    fireEvent.change(style, { target: { value: 'classic-chords' } });
    expect(style.value).toBe('classic-chords');

    const role = screen.getByTitle('Generation role: how the generated lane behaves') as HTMLSelectElement;
    fireEvent.change(role, { target: { value: 'bass' } });
    expect(role.value).toBe('bass');

    const seed = screen.getByTitle('Generation seed') as HTMLInputElement;
    fireEvent.change(seed, { target: { value: '42' } });
    expect(seed.value).toBe('42');
  });
});

describe('PianoRollWorkspace note editing', () => {
  beforeEach(() => show([melodic()], 'm1'));

  it('moves a selected note with the mouse', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    fireEvent.click(screen.getByText('select'));
    const start = gridPoint(rowForPitch(60), 0);
    pointer(grid, 'pointerdown', start.x + 20, start.y);
    pointer(grid, 'pointermove', start.x + 20 + BEAT_W, start.y + ROW_H);
    pointer(window, 'pointerup', start.x + 20 + BEAT_W, start.y + ROW_H);
    const moved = notesOf('m1').find((n) => n.id === 'm-a');
    expect(moved?.startBeat).toBe(1);
    expect(moved?.pitch).toBe(59);
  });

  it('resizes a note by dragging its right edge', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    fireEvent.click(screen.getByText('select'));
    const y = rowForPitch(60) * ROW_H + 11;
    pointer(grid, 'pointerdown', KEY_W + BEAT_W - 4, y);
    pointer(grid, 'pointermove', KEY_W + BEAT_W - 4 + BEAT_W, y);
    pointer(window, 'pointerup', KEY_W + BEAT_W - 4 + BEAT_W, y);
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.lengthBeat).toBe(2);
  });

  it('copies a note when dragged with Alt', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    fireEvent.click(screen.getByText('select'));
    const start = gridPoint(rowForPitch(64), 1);
    pointer(grid, 'pointerdown', start.x + 10, start.y, { altKey: true });
    pointer(grid, 'pointermove', start.x + 10 + BEAT_W, start.y);
    pointer(window, 'pointerup', start.x + 10 + BEAT_W, start.y);
    expect(notesOf('m1')).toHaveLength(3);
  });

  it('box-selects notes with a drag from empty space', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    fireEvent.click(screen.getByText('select'));
    pointer(grid, 'pointerdown', KEY_W + 2, rowForPitch(66) * ROW_H);
    pointer(grid, 'pointermove', KEY_W + 2 * BEAT_W, rowForPitch(58) * ROW_H);
    const counters = Array.from(container.querySelectorAll('span')).filter((s) => s.textContent?.trim() === 'sel');
    expect(Number(counters[0].parentElement?.textContent?.replace('sel', '').trim())).toBe(2);
    pointer(window, 'pointerup', KEY_W + 2 * BEAT_W, rowForPitch(58) * ROW_H);
  });

  it('shift-clicks to add to the selection, double-click to add and right-drag to erase', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    fireEvent.click(screen.getByText('select'));
    const a = gridPoint(rowForPitch(60), 0);
    const b = gridPoint(rowForPitch(64), 1);
    pointer(grid, 'pointerdown', a.x + 10, a.y);
    pointer(grid, 'pointerup', a.x + 10, a.y);
    pointer(grid, 'pointerdown', b.x + 10, b.y, { shiftKey: true });
    pointer(grid, 'pointerup', b.x + 10, b.y, { shiftKey: true });
    expect(notesOf('m1')).toHaveLength(2);

    // Double-click on empty space draws a note.
    const empty = gridPoint(rowForPitch(67), 2);
    fireEvent.doubleClick(grid, { clientX: empty.x, clientY: empty.y });
    expect(notesOf('m1')).toHaveLength(3);

    // Right-drag erases the swept rectangle and suppresses the browser menu.
    fireEvent.contextMenu(grid);
    const before = notesOf('m1').length;
    pointer(grid, 'pointerdown', a.x + 10, a.y, { button: 2 });
    pointer(grid, 'pointermove', b.x + 10, b.y, { button: 2 });
    pointer(window, 'pointerup', b.x + 10, b.y, { button: 2 });
    expect(notesOf('m1').length).toBeLessThan(before);
  });

  it('drawing on an existing note selects it and resizes from its edge', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    fireEvent.click(screen.getByText('draw'));
    const y = rowForPitch(60) * ROW_H + 11;
    const before = notesOf('m1').length;

    // Inside the note: the pencil picks it instead of stacking a new one.
    pointer(grid, 'pointerdown', KEY_W + BEAT_W * 0.3, y);
    pointer(window, 'pointerup', KEY_W + BEAT_W * 0.3, y);
    expect(notesOf('m1')).toHaveLength(before);
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.lengthBeat).toBe(1);

    // Its right edge turns the pencil into a resize handle.
    pointer(grid, 'pointerdown', KEY_W + BEAT_W - 4, y);
    pointer(grid, 'pointermove', KEY_W + BEAT_W - 4 + BEAT_W, y);
    pointer(window, 'pointerup', KEY_W + BEAT_W - 4 + BEAT_W, y);
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.lengthBeat).toBe(2);
  });

  it('paints backwards when the pencil is dragged to the left', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    fireEvent.click(screen.getByText('draw'));
    const y = rowForPitch(67) * ROW_H + 11;

    pointer(grid, 'pointerdown', KEY_W + 2 * BEAT_W, y);
    pointer(grid, 'pointermove', KEY_W + 10, y);
    pointer(grid, 'pointerup', KEY_W + 10, y);
    expect(notesOf('m1').filter((n) => n.pitch === 67).length).toBeGreaterThan(2);
  });

  it('shows the resize cursor only over a note edge', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    const y = rowForPitch(60) * ROW_H + 11;

    pointer(grid, 'pointermove', KEY_W + BEAT_W - 4, y);
    expect(grid.className).toContain('cursor-ew-resize');
    pointer(grid, 'pointermove', KEY_W + 2 * BEAT_W, y);
    expect(grid.className).not.toContain('cursor-ew-resize');
    fireEvent.pointerOut(grid);
    expect(grid.className).not.toContain('cursor-ew-resize');
  });

  it('auto-scrolls the view when a note drag reaches the edge', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    const scroller = grid.parentElement as HTMLElement;
    (scroller as unknown as { getBoundingClientRect: () => DOMRect }).getBoundingClientRect = () =>
      ({ left: 0, top: 0, right: 200, bottom: 100, width: 200, height: 100, x: 0, y: 0, toJSON() {} }) as DOMRect;
    scroller.scrollLeft = 100;
    scroller.scrollTop = 100;

    const y = rowForPitch(60) * ROW_H + 11;
    pointer(grid, 'pointerdown', KEY_W + 10, y);
    pointer(scroller, 'pointermove', 5, 5);
    expect(scroller.scrollLeft).toBe(84);
    expect(scroller.scrollTop).toBe(88);
    pointer(window, 'pointerup', 5, 5);
  });
});

describe('PianoRollWorkspace lanes and automation', () => {
  beforeEach(() => {
    setSectionVisible('pianoroll.advanced', true);
    show([melodic()], 'm1');
  });

  it('drags notes in the velocity, pan, release and CC74 lanes', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { laneStrip } = field(container);
    const laneSelect = screen.getByTitle('Edit lane') as HTMLSelectElement;
    fireEvent.change(laneSelect, { target: { value: 'velocity' } });
    pointer(laneStrip, 'pointerdown', BEAT_W * 0.5, 60);
    pointer(laneStrip, 'pointermove', BEAT_W * 0.5, 40);
    pointer(window, 'pointerup', BEAT_W * 0.5, 40);
    expect(notesOf('m1')[0].velocity).toBeGreaterThan(100);

    for (const lane of ['pan', 'release', 'cc74']) {
      fireEvent.change(laneSelect, { target: { value: lane } });
      pointer(laneStrip, 'pointerdown', BEAT_W * 1.5, 40);
      pointer(laneStrip, 'pointermove', BEAT_W * 1.5, 20);
      pointer(window, 'pointerup', BEAT_W * 1.5, 20);
    }
    const b = notesOf('m1').find((n) => n.id === 'm-b')!;
    expect(b.pan).toBeGreaterThan(-0.5);
    expect(b.releaseBeat).toBeGreaterThan(1);
    expect(b.cc74).toBeGreaterThan(40);
  });

  it('adds an automation lane and edits its points', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { laneStrip } = field(container);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.change(screen.getByTitle('Edit lane'), { target: { value: 'auto' } });
    fireEvent.click(screen.getByText('+Lane'));
    const pattern = patternOf('m1')!;
    expect(pattern.automationLanes?.length).toBe(1);
    const laneId = pattern.automationLanes![0].id;

    // Add a point by clicking empty lane space.
    pointer(laneStrip, 'pointerdown', BEAT_W * 1.25, 40);
    expect(patternOf('m1')!.automationLanes![0].points.length).toBe(3);

    // Drag a point, then commit sorts them on pointer-up.
    pointer(laneStrip, 'pointerdown', BEAT_W * 1.25, 40);
    pointer(laneStrip, 'pointermove', BEAT_W * 2, 30);
    // The lane owns pointer-up; a window event never reaches its handler.
    pointer(laneStrip, 'pointerup', BEAT_W * 2, 30);
    const lane = patternOf('m1')!.automationLanes![0];
    expect(lane.id).toBe(laneId);
    expect(lane.points.length).toBe(3);
  });

  it('edits the lane target, curve, tension, templates and deletes it', () => {
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.change(screen.getByTitle('Edit lane'), { target: { value: 'auto' } });
    fireEvent.click(screen.getByText('+Lane'));

    const target = screen.getByTitle('Target (cc:74, param:...)') as HTMLInputElement;
    fireEvent.change(target, { target: { value: 'param:cutoff' } });
    expect(patternOf('m1')!.automationLanes![0].target).toBe('param:cutoff');

    const selects = Array.from(container.querySelectorAll('select')) as HTMLSelectElement[];
    const curve = selects.find((s) => Array.from(s.options).some((o) => o.value === 'smooth'))!;
    fireEvent.change(curve, { target: { value: 'smooth' } });
    expect(patternOf('m1')!.automationLanes![0].curve).toBe('smooth');
    fireEvent.change(curve, { target: { value: 'step' } });

    const tension = screen.getByTitle('Tension') as HTMLInputElement;
    fireEvent.change(tension, { target: { value: '0.9' } });
    expect(patternOf('m1')!.automationLanes![0].tension).toBeCloseTo(0.9, 5);

    const onOff = Array.from(container.querySelectorAll('button')).find((b) => b.textContent === 'On')!;
    fireEvent.click(onOff);
    expect(patternOf('m1')!.automationLanes![0].enabled).toBe(false);
    fireEvent.click(Array.from(container.querySelectorAll('button')).find((b) => b.textContent === 'Off')!);

    const template = Array.from(container.querySelectorAll('select')).find((s) =>
      Array.from(s.options).some((o) => o.value === 'triangle'),
    ) as HTMLSelectElement;
    fireEvent.change(template, { target: { value: 'triangle' } });
    expect(patternOf('m1')!.automationLanes![0].points.length).toBe(3);

    fireEvent.click(screen.getByText('Clear'));
    expect(patternOf('m1')!.automationLanes![0].points).toHaveLength(2);

    fireEvent.click(screen.getByText('Del'));
    expect(patternOf('m1')!.automationLanes).toHaveLength(0);
  });
});

describe('PianoRollWorkspace inspector and banners', () => {
  beforeEach(() => show([melodic()], 'm1'));

  it('edits the selected note in the inspector', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    fireEvent.click(screen.getByText('select'));
    const p = gridPoint(rowForPitch(60), 0);
    pointer(grid, 'pointerdown', p.x + 10, p.y);
    pointer(window, 'pointerup', p.x + 10, p.y);
    expect(screen.getByText('Selected')).toBeTruthy();

    const inputs = Array.from(container.querySelectorAll('aside input')) as HTMLInputElement[];
    const pitch = inputs[0];
    fireEvent.change(pitch, { target: { value: '62' } });
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.pitch).toBe(62);
    const start = inputs[1];
    fireEvent.change(start, { target: { value: '1.5' } });
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.startBeat).toBe(1.5);
    const len = inputs[2];
    fireEvent.change(len, { target: { value: '0.5' } });
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.lengthBeat).toBe(0.5);

    const ranges = Array.from(container.querySelectorAll('aside input[type="range"]')) as HTMLInputElement[];
    fireEvent.change(ranges[0], { target: { value: '42' } });
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.velocity).toBe(42);
    fireEvent.change(ranges[1], { target: { value: '0.5' } });
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.pan).toBe(0.5);
    fireEvent.change(ranges[2], { target: { value: '2' } });
    expect(notesOf('m1').find((n) => n.id === 'm-a')?.releaseBeat).toBe(2);
  });

  it('renders the notation analysis banner for the active pattern', () => {
    applyEvent({
      type: 'NOTATION_ANALYSIS',
      patternId: 'm1',
      report: {
        valid: true,
        key: 'Cm',
        scaleRoot: 0,
        scaleMode: 'minor',
        detectedMode: 'minor',
        meterNumerator: 4,
        meterDenominator: 4,
        lengthBeats: 4,
        noteCount: 2,
        registerMin: 60,
        registerMax: 64,
        registerCenter: 62,
        density: 0.5,
        generatedLane: true,
        scalePitchClasses: [],
        progression: ['Cm', 'Gm'],
        romanProgression: ['i', 'v'],
        chords: [],
      },
    });
    render(<PianoRollWorkspace />);
    expect(screen.getByText('Cm')).toBeTruthy();
    expect(screen.getByText('generated')).toBeTruthy();
    expect(screen.getByText('Cm Gm')).toBeTruthy();
  });

  it('renders the session-player result banner', () => {
    applyEvent({
      type: 'SESSION_PLAYER_RESULT',
      patternId: 'm1',
      seed: 7,
      styleArchetype: 'classic-melody',
      motifId: 'motif-a',
      pushPullBeats: 0.125,
      chosenTake: 1,
      agentScores: [{ agent: 'composer', score: 88, rationale: 'strong motif' }],
      takes: [{ variation: 1, motifId: 'motif-a', theoryScore: 80, producerScore: 82, totalScore: 81, rationale: 'take' }],
    });
    render(<PianoRollWorkspace />);
    expect(screen.getByText('classic-melody')).toBeTruthy();
    expect(screen.getByText('composer')).toBeTruthy();
    expect(screen.getByText('2/1')).toBeTruthy();
  });
});

describe('PianoRollWorkspace keyboard and drum grid', () => {
  beforeEach(() => show([drum()], 'd1'));

  it('auditions drum rows and renders pad labels', () => {
    const { container } = render(<PianoRollWorkspace />);
    expect(container.textContent).toContain('A01');
    const rowButton = screen.getByTitle('Audition A01');
    fireEvent.click(rowButton);
    fireEvent.click(screen.getByTitle('Audition A05'));
  });

  it('handles keyboard shortcuts for selection, editing and tools', () => {
    const { container } = render(<PianoRollWorkspace />);
    key({ key: 'a', ctrlKey: true });
    key({ key: 'ArrowRight' });
    key({ key: 'ArrowLeft', shiftKey: true });
    key({ key: 'ArrowUp' });
    key({ key: 'ArrowDown' });
    key({ key: 'm' });
    key({ key: 'l' });
    key({ key: 'q' });
    key({ key: 'c', ctrlKey: true });
    key({ key: 'v', ctrlKey: true });
    key({ key: 'd', ctrlKey: true });
    key({ key: 'z', ctrlKey: true });
    key({ key: 'z', ctrlKey: true, shiftKey: true });
    key({ key: 'y', ctrlKey: true });
    key({ key: 'Escape' });

    // Tool letters and the follow toggle.
    key({ key: 'd' });
    key({ key: 'v' });
    key({ key: 'f' });
    expect(screen.getByText('select')).toBeTruthy();

    // Delete removes the selection.
    key({ key: 'Delete' });
    // Inputs keep their own keys: the workspace ignores them.
    const input = document.createElement('input');
    document.body.appendChild(input);
    key({ key: 'a', ctrlKey: true, target: input });
    input.remove();
    expect(container.textContent).toContain('notes');
  });
});

describe('PianoRollWorkspace MIDI export', () => {
  let createObjectURL: ReturnType<typeof vi.fn>;
  let revokeObjectURL: ReturnType<typeof vi.fn>;
  let anchorClick: ReturnType<typeof vi.spyOn>;

  beforeEach(() => {
    setSectionVisible('pianoroll.advanced', true);
    createObjectURL = vi.fn(() => 'blob:midi');
    revokeObjectURL = vi.fn();
    Object.assign(URL, { createObjectURL, revokeObjectURL });
    anchorClick = vi.spyOn(HTMLAnchorElement.prototype, 'click').mockImplementation(() => {});
    show(
      [
        drum({
          notes: [
            { id: 'd-a', pitch: 0, startBeat: 0, lengthBeat: 0.5, velocity: 100, cc74: 64 },
            { id: 'd-b', pitch: 4, startBeat: 1, lengthBeat: 0.5, velocity: 0 },
          ],
          automationLanes: [
            { id: 'al-cc', target: 'cc:11', points: [{ beat: 0, value: 0.25 }, { beat: 2, value: 1 }], enabled: true },
            { id: 'al-off', target: 'cc:1', points: [{ beat: 1, value: 0.5 }], enabled: false },
            { id: 'al-param', target: 'param:cutoff', points: [{ beat: 1, value: 0.5 }] },
          ],
        }),
        { ...melodic(), id: 'm2', name: 'Chords' },
      ],
      'd1',
      {
        clips: [
          { id: 'c1', patternId: 'd1', trackIndex: 0, startBeat: 0, lengthBeat: 2, offsetBeat: 0 },
          { id: 'c2', patternId: 'm2', trackIndex: 0, startBeat: 2, lengthBeat: 4, offsetBeat: 0 },
          { id: 'c3', patternId: 'm2', trackIndex: 1, startBeat: 0, lengthBeat: 2, offsetBeat: 0, mute: true },
        ],
      },
    );
  });

  afterEach(() => {
    anchorClick.mockRestore();
  });

  it('exports the active pattern with drum map, CC lanes and CC74', () => {
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.click(screen.getByText('MIDI Out'));
    expect(createObjectURL).toHaveBeenCalledTimes(1);
    expect(revokeObjectURL).toHaveBeenCalledTimes(1);
    expect(anchorClick).toHaveBeenCalledTimes(1);

    // GM off maps drum pitches from 0 instead of 36.
    fireEvent.click(screen.getByText('GM'));
    fireEvent.click(screen.getByText('MIDI Out'));
    expect(createObjectURL).toHaveBeenCalledTimes(2);
  });

  it('exports every pattern and the arrangement', () => {
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.click(screen.getByText('MIDI All'));
    expect(createObjectURL).toHaveBeenCalledTimes(1);
    fireEvent.click(screen.getByText('MIDI Arr'));
    expect(createObjectURL).toHaveBeenCalledTimes(2);

    // Arrangement export with no clips still writes the conductor track.
    show([drum()], 'd1', { clips: [] });
    fireEvent.click(screen.getByText('MIDI All'));
    fireEvent.click(screen.getByText('MIDI Arr'));
    expect(createObjectURL).toHaveBeenCalledTimes(4);
  });

  it('exports a melodic pattern with note CC74 and disabled lanes', () => {
    show([melodic({ automationLanes: [] })], 'm1');
    render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.click(screen.getByText('MIDI Out'));
    expect(createObjectURL).toHaveBeenCalledTimes(1);
  });
});

describe('PianoRollWorkspace MIDI import', () => {
  function midiFile(tracks: number[][]): File {
    const u32 = (n: number) => [(n >>> 24) & 0xff, (n >>> 16) & 0xff, (n >>> 8) & 0xff, n & 0xff];
    const u16 = (n: number) => [(n >>> 8) & 0xff, n & 0xff];
    const chunks = tracks.map((tr) => [0x4d, 0x54, 0x72, 0x6b, ...u32(tr.length), ...tr]);
    // The importer skips 14 + headerLength bytes, so pad the header data to
    // land exactly on the first track chunk.
    const bytes = [
      0x4d, 0x54, 0x68, 0x64, ...u32(6), ...u16(1), ...u16(tracks.length), ...u16(480),
      0, 0, 0, 0, 0, 0,
      ...chunks.flat(),
    ];
    return { name: 'in.mid', arrayBuffer: async () => new Uint8Array(bytes).buffer } as unknown as File;
  }

  const noteTrack = [
    0x00, 0xb0, 74, 64, // CC74
    0x00, 0x90, 60, 100, // note on
    0x83, 0x60, 0x80, 60, 0, // note off after 480 ticks (one beat)
    0x00, 0xc0, 5, // program change (two data bytes)
    0x00, 0xa0, 60, 40, // poly aftertouch
    0x00, 0xe0, 0, 64, // pitch bend
    0x00, 0xf1, 0x00, // MTC quarter frame: one data byte, skipped
    0x00, 0xff, 0x03, 4, 0x54, 0x65, 0x73, 0x74, // track name meta
    0x00, 0xf0, 2, 0x7e, 0x7f, // sysex-ish payload
    0x00, 0xff, 0x2f, 0,
  ];

  beforeEach(() => {
    setSectionVisible('pianoroll.advanced', true);
    show([melodic({ notes: [] })], 'm1');
  });

  it('imports notes and CC automation into the active pattern', async () => {
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    const input = container.querySelector('input[type="file"]') as HTMLInputElement;
    await act(async () => {
      fireEvent.change(input, { target: { files: [midiFile([noteTrack])] } });
      await Promise.resolve();
    });
    const notes = notesOf('m1');
    expect(notes).toHaveLength(1);
    expect(notes[0].pitch).toBe(60);
    expect(notes[0].velocity).toBe(100);
    const lanes = patternOf('m1')!.automationLanes ?? [];
    expect(lanes[0].target).toBe('cc:74');
    expect(lanes[0].points[0].value).toBeCloseTo(64 / 127, 4);
  });

  it('imports into a new pattern and skips unmatched tracks', async () => {
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.click(screen.getByText('NewPat'));
    const input = container.querySelector('input[type="file"]') as HTMLInputElement;
    await act(async () => {
      fireEvent.change(input, { target: { files: [midiFile([noteTrack, noteTrack])] } });
      await Promise.resolve();
    });
    // Both MIDI tracks are read by default: two notes land in a fresh pattern.
    const created = getState().sequencer.patterns.filter((p) => p.name === 'Lead Import');
    expect(created).toHaveLength(1);
    expect(created[0].notes).toHaveLength(2);

    // Only the second track is read.
    const numbers = Array.from(container.querySelectorAll('input[type="number"]')) as HTMLInputElement[];
    fireEvent.change(numbers[4], { target: { value: '2' } });
    await act(async () => {
      fireEvent.change(input, { target: { files: [midiFile([noteTrack, noteTrack])] } });
      await Promise.resolve();
    });
    const imports = getState().sequencer.patterns.filter((p) => p.name === 'Lead Import');
    expect(imports).toHaveLength(2);
    expect(imports.map((p) => p.notes.length).sort()).toEqual([1, 2]);
  });

  it('ignores files without a MIDI header', async () => {
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    const before = notesOf('m1').length;
    const bad = { name: 'bad.mid', arrayBuffer: async () => new Uint8Array([1, 2, 3, 4, 5, 6, 7, 8]).buffer } as unknown as File;
    const input = container.querySelector('input[type="file"]') as HTMLInputElement;
    await act(async () => {
      fireEvent.change(input, { target: { files: [bad] } });
      await Promise.resolve();
    });
    expect(notesOf('m1')).toHaveLength(before);
  });
});

describe('PianoRollWorkspace automation editing', () => {
  beforeEach(() => {
    setSectionVisible('pianoroll.advanced', true);
    show(
      [
        melodic({
          automationLanes: [
            {
              id: 'al1',
              target: 'cc:74',
              points: [{ beat: 0, value: 0.2 }, { beat: 2, value: 0.8 }],
              enabled: true,
              curve: 'linear',
            },
          ],
        }),
      ],
      'm1',
    );
  });

  const laneEl = (container: HTMLElement) => container.querySelector('div[class*="h-20"]') as HTMLElement;
  const openAuto = (container: HTMLElement) => {
    fireEvent.click(screen.getByTitle('Show advanced piano roll controls'));
    fireEvent.change(screen.getByTitle('Edit lane'), { target: { value: 'auto' } });
    const laneSelect = Array.from(container.querySelectorAll('select')).find((s) =>
      Array.from((s as HTMLSelectElement).options).some((o) => o.value === 'al1'),
    ) as HTMLSelectElement;
    fireEvent.change(laneSelect, { target: { value: 'al1' } });
  };
  const lanePoints = () => patternOf('m1')!.automationLanes![0].points;

  it('selects a point and edits it with the point fields', () => {
    const { container } = render(<PianoRollWorkspace />);
    openAuto(container);
    const lane = laneEl(container);
    pointer(lane, 'pointerdown', 2, 59);
    const ptLabel = Array.from(container.querySelectorAll('span')).find((s) => s.textContent?.trim() === 'pt');
    expect(ptLabel).toBeTruthy();
    const [beatField, valueField] = Array.from(ptLabel!.parentElement!.querySelectorAll('input')) as HTMLInputElement[];
    fireEvent.change(beatField, { target: { value: '1' } });
    expect(lanePoints()[0].beat).toBe(1);
    fireEvent.change(valueField, { target: { value: '0.5' } });
    expect(lanePoints()[0].value).toBeCloseTo(0.5, 4);
  });

  it('deletes a selected point with Alt-click and with Delete', () => {
    const { container } = render(<PianoRollWorkspace />);
    openAuto(container);
    const lane = laneEl(container);
    pointer(lane, 'pointerdown', 2, 59, { altKey: true });
    expect(lanePoints()).toHaveLength(1);

    pointer(lane, 'pointerdown', 144, 21);
    key({ key: 'Delete' });
    expect(lanePoints()).toHaveLength(0);
  });

  it('box-selects points and renders smooth handles', () => {
    const { container } = render(<PianoRollWorkspace />);
    openAuto(container);
    const lane = laneEl(container);
    pointer(lane, 'pointerdown', 10, 10, { shiftKey: true });
    pointer(lane, 'pointermove', 200, 70);
    const selected = Array.from(container.querySelectorAll('span')).filter((s) => s.textContent?.trim() === 'pt');
    expect(selected.length).toBeGreaterThan(0);

    const curve = Array.from(container.querySelectorAll('select')).find((s) =>
      Array.from((s as HTMLSelectElement).options).some((o) => o.value === 'smooth'),
    ) as HTMLSelectElement;
    fireEvent.change(curve, { target: { value: 'smooth' } });
    expect(container.querySelectorAll('svg circle').length).toBeGreaterThan(0);
    fireEvent.change(curve, { target: { value: 'step' } });
    expect(container.querySelectorAll('svg path').length).toBeGreaterThan(0);
  });

  it('adds a point by clicking empty space and drags it', () => {
    const { container } = render(<PianoRollWorkspace />);
    openAuto(container);
    const lane = laneEl(container);
    pointer(lane, 'pointerdown', 72, 30);
    expect(lanePoints()).toHaveLength(3);
    pointer(lane, 'pointerdown', 72, 30);
    pointer(lane, 'pointermove', 110, 20);
    pointer(lane, 'pointerup', 110, 20);
    expect(lanePoints()).toHaveLength(3);
  });

  it('drags a smooth bezier handle and commits it on pointer-up', () => {
    show([melodic({
      automationLanes: [
        { id: 'al1', target: 'cc:74', points: [{ beat: 0, value: 0.2 }, { beat: 2, value: 0.8 }], enabled: true, curve: 'smooth' },
      ],
    })], 'm1');
    const { container } = render(<PianoRollWorkspace />);
    openAuto(container);
    const lane = laneEl(container);

    // Shift-click toggles a point into the selection instead of replacing it.
    pointer(lane, 'pointerdown', 2, 59, { shiftKey: true });
    pointer(lane, 'pointerup', 2, 59);
    expect(Array.from(container.querySelectorAll('span')).some((s) => s.textContent?.trim() === 'pt')).toBe(true);

    // The out-handle of the first point sits mid-way towards the second.
    pointer(lane, 'pointerdown', 72, 59);
    pointer(lane, 'pointermove', 92, 49);
    pointer(lane, 'pointerup', 92, 49);
    expect(lanePoints()[0].handleOut).toBeDefined();
    expect(lanePoints()).toHaveLength(2);

    // The in-handle of the second point drags too.
    pointer(lane, 'pointerdown', 72, 21);
    pointer(lane, 'pointermove', 60, 30);
    pointer(lane, 'pointerup', 60, 30);
    expect(lanePoints()[1].handleIn).toBeDefined();
  });
});

describe('PianoRollWorkspace view interactions', () => {
  beforeEach(() => show([melodic()], 'm1'));

  it('zooms and pans with Ctrl+wheel and Shift+Ctrl+wheel', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    const scroller = grid.parentElement as HTMLElement;
    act(() => {
      scroller.dispatchEvent(new WheelEvent('wheel', { ctrlKey: true, deltaY: -1, clientX: 200, clientY: 100, bubbles: true, cancelable: true }));
    });
    act(() => {
      scroller.dispatchEvent(new WheelEvent('wheel', { ctrlKey: true, shiftKey: true, deltaY: 1, clientX: 200, clientY: 100, bubbles: true, cancelable: true }));
    });
    // Out to the clamp.
    for (let i = 0; i < 30; i++) {
      act(() => {
        scroller.dispatchEvent(new WheelEvent('wheel', { ctrlKey: true, deltaY: 1, clientX: 200, clientY: 100, bubbles: true, cancelable: true }));
        scroller.dispatchEvent(new WheelEvent('wheel', { ctrlKey: true, deltaY: -1, clientX: 200, clientY: 100, bubbles: true, cancelable: true }));
        scroller.dispatchEvent(new WheelEvent('wheel', { ctrlKey: true, shiftKey: true, deltaY: 1, clientX: 200, clientY: 100, bubbles: true, cancelable: true }));
      });
    }
    expect(container.textContent).toContain('Piano Roll');
  });

  it('re-anchors the view after a wheel zoom', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    const scroller = grid.parentElement as HTMLElement;
    const originalRaf = globalThis.requestAnimationFrame;
    (globalThis as unknown as { requestAnimationFrame: typeof originalRaf }).requestAnimationFrame =
      ((cb: FrameRequestCallback) => { cb(0); return 1; }) as typeof originalRaf;
    try {
      act(() => {
        scroller.dispatchEvent(new WheelEvent('wheel', {
          ctrlKey: true, deltaY: -1, clientX: 200, clientY: 100, bubbles: true, cancelable: true,
        }));
      });
      // Zoom keeps the beat under the cursor in place by scrolling the grid.
      expect(scroller.scrollLeft).toBeGreaterThan(0);
    } finally {
      (globalThis as unknown as { requestAnimationFrame: typeof originalRaf }).requestAnimationFrame = originalRaf;
    }
  });

  it('keeps the lane strip and grid scroll positions in sync', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid, laneStrip } = field(container);
    const scroller = grid.parentElement as HTMLElement;

    scroller.scrollLeft = 120;
    fireEvent.scroll(scroller);
    expect(laneStrip.scrollLeft).toBe(120);

    laneStrip.scrollLeft = 40;
    fireEvent.scroll(laneStrip);
    expect(scroller.scrollLeft).toBe(40);
  });

  it('middle-drags the grid and pinches on touch', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid } = field(container);
    const scroller = grid.parentElement as HTMLElement;

    pointer(scroller, 'pointerdown', 100, 100, { button: 1 });
    pointer(scroller, 'pointermove', 40, 70);
    pointer(window, 'pointerup', 40, 70);

    const touch = (type: string, touches: { clientX: number; clientY: number }[]) => {
      const ev = new Event(type, { bubbles: true, cancelable: true });
      Object.defineProperty(ev, 'touches', { value: touches });
      scroller.dispatchEvent(ev);
    };
    act(() => touch('touchstart', [{ clientX: 100, clientY: 100 }, { clientX: 200, clientY: 160 }]));
    act(() => touch('touchmove', [{ clientX: 60, clientY: 90 }, { clientX: 240, clientY: 170 }]));
    act(() => touch('touchend', []));
    act(() => touch('touchstart', [{ clientX: 100, clientY: 100 }]));
    expect(container.textContent).toContain('Piano Roll');
  });

  it('follows the playhead and highlights sounding notes', () => {
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playing: true, positionBeats: 0.5 } });
    applyEvent({ type: 'ACTIVE_NOTES', notes: [60] } as never);
    applyEvent({
      type: 'SEQUENCER_PLAYBACK',
      on: true,
      pitch: 60,
      velocity: 100,
      isMelodic: true,
      pad: 0,
      sampleOffset: 0,
      absoluteSample: 0,
      beat: 0,
      patternId: 'm1',
      noteId: 'm-a',
    } as never);
    const { container } = render(<PianoRollWorkspace />);
    const titles = Array.from(container.querySelectorAll('div[title*="vel "]')).map((n) => n.getAttribute('title'));
    expect(titles.some((t) => t?.includes('PLAYING'))).toBe(true);

    // Turn follow off and play far from the view to exercise both branches.
    fireEvent.click(screen.getByTitle('Auto-scroll to follow playhead during playback'));
    applyEvent({ type: 'TRANSPORT_STATE', state: { ...getState().transport, playing: true, positionBeats: 60 } });
    expect(container.textContent).toContain('Piano Roll');
  });

  it('keeps a muted, out-of-range note selectable', () => {
    show([melodic({ notes: [{ id: 'm-a', pitch: 84, startBeat: 3.9, lengthBeat: 2, velocity: 999, mute: true }] })], 'm1');
    const { container } = render(<PianoRollWorkspace />);
    fireEvent.click(screen.getByText('select'));
    const { grid } = field(container);
    pointer(grid, 'pointerdown', KEY_W + 3.9 * BEAT_W + 5, 11);
    pointer(window, 'pointerup', KEY_W + 3.9 * BEAT_W + 5, 11);
    expect(container.textContent).toContain('Selected');
  });
});
