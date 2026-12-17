// @vitest-environment jsdom
import { act, cleanup, fireEvent, render, screen } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

// The workspace owns no note state: it reads patterns from the store and writes
// them through engineActions, which normally round-trip through the engine. These
// two writes are applied straight to the store so interaction tests can observe
// the result without a running engine.
vi.mock('../hooks/useEngine', async () => {
  const store = await import('../state/store');
  const patchSequencer = (fn: (seq: ReturnType<typeof store.getState>['sequencer']) => ReturnType<typeof store.getState>['sequencer']) => {
    const next = fn(store.getState().sequencer);
    store.applyEvent({ type: 'SEQUENCER_STATE', sequencer: next } as never);
  };
  const actions: Record<string, unknown> = {
    setPatternNotes: (patternId: string, notes: unknown[]) => patchSequencer((seq) => ({
      ...seq,
      patterns: seq.patterns.map((p) => (p.id === patternId ? { ...p, notes: notes as typeof p.notes } : p)),
    })),
    upsertPattern: (pattern: { id: string }) => patchSequencer((seq) => ({
      ...seq,
      patterns: seq.patterns.some((p) => p.id === pattern.id)
        ? seq.patterns.map((p) => (p.id === pattern.id ? (pattern as typeof p) : p))
        : [...seq.patterns, pattern as (typeof seq.patterns)[number]],
    })),
  };
  return {
    engineActions: new Proxy(actions, { get: (target, key: string) => target[key] ?? vi.fn() }),
    useEngine: () => {},
  };
});

import { setSectionVisible } from '../lib/preferences';
import { applyEvent, getState } from '../state/store';
import type { NoteEvent, Pattern, SequencerState } from '../types/protocol';
import { PianoRollWorkspace } from './PianoRollWorkspace';

afterEach(() => cleanup());

/** The grid paints from inline geometry, and jsdom reports every rect as 0. */
const field = (container: HTMLElement) => {
  const grid = container.querySelector('div[class*="rgba(10,14,18,0.35)"]') as HTMLElement;
  const keyColumn = grid.previousElementSibling as HTMLElement;
  const keyW = Number.parseFloat(keyColumn.style.width) || 0;
  const rowH = Number.parseFloat((keyColumn.querySelector('button') as HTMLElement | null)?.style.height ?? '') || 22;
  return { grid, keyW, rowH };
};

const noteNodes = (container: HTMLElement) =>
  Array.from(container.querySelectorAll('div[title*="vel "]')) as HTMLElement[];

const counter = (container: HTMLElement, label: 'notes' | 'sel') => {
  const span = Array.from(container.querySelectorAll('span')).find((s) => s.textContent?.trim() === label);
  const parent = span?.parentElement;
  return parent ? Number((parent.textContent ?? '').replace(label, '').trim()) : NaN;
};

/** Dispatch a pointer event that carries client coordinates (jsdom has no PointerEvent). */
const pointer = (el: Element, type: 'pointerdown' | 'pointermove' | 'pointerup', x: number, y: number) => {
  act(() => {
    el.dispatchEvent(new MouseEvent(type, {
      bubbles: true,
      cancelable: true,
      clientX: x,
      clientY: y,
      button: 0,
      buttons: type === 'pointerup' ? 0 : 1,
    }));
  });
};

/** A row the demo pattern leaves alone, so the test only sees its own notes. */
const emptyRow = (container: HTMLElement, rowH: number) => {
  const tops = new Set(noteNodes(container).map((n) => Math.round(Number.parseFloat(n.style.top))));
  for (let row = 15; row >= 0; row -= 1) if (!tops.has(row * rowH + 2)) return row;
  return 15;
};

describe('PianoRollWorkspace', () => {
  it('renders Piano Roll header and grid', () => {
    const { container } = render(<PianoRollWorkspace />);
    expect(container.firstChild).toBeTruthy();
    expect(screen.getAllByText('Piano Roll').length).toBeGreaterThan(0);
  });

  it('offers draw/select tools and snap control', () => {
    render(<PianoRollWorkspace />);
    // tool toggle buttons
    expect(screen.getByRole('button', { name: /^draw$/i })).toBeTruthy();
    expect(screen.getByRole('button', { name: /^select$/i })).toBeTruthy();
    fireEvent.click(screen.getByRole('button', { name: /^select$/i }));
    fireEvent.click(screen.getByRole('button', { name: /^draw$/i }));
  });

  it('pattern controls do not crash', () => {
    render(<PianoRollWorkspace />);
    const add = screen.queryByText('+ PAT') ?? screen.queryByText(/PAT/i);
    if (add) fireEvent.click(add);
    const undo = screen.queryByText('Undo');
    if (undo) fireEvent.click(undo);
    const follow = screen.queryByText('Follow');
    if (follow) fireEvent.click(follow);
  });

  it('shows notes counter', () => {
    render(<PianoRollWorkspace />);
    expect(screen.getByText('notes')).toBeTruthy();
  });

  it('offers strum and arp note tools without crashing', () => {
    render(<PianoRollWorkspace />);
    const more = screen.queryByText('More');
    if (more) fireEvent.click(more);
    for (const name of ['Strum', 'Arp', 'Human']) {
      const btn = screen.queryByText(name);
      if (btn) fireEvent.click(btn);
    }
    // No duplicate whole-pattern tool rows.
    expect(screen.queryByText('Q All')).toBeNull();
    expect(screen.queryByText('Hum All')).toBeNull();
  });

  it('offers paste modes in the main toolbar', () => {
    render(<PianoRollWorkspace />);
    const select = screen.getByTitle(/Paste mode/) as HTMLSelectElement;
    expect(select.value).toBe('merge');
    fireEvent.change(select, { target: { value: 'insert' } });
    expect(select.value).toBe('insert');
  });

  it('paints a run of notes when the pencil is dragged', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid, keyW, rowH } = field(container);
    fireEvent.click(screen.getByRole('button', { name: /^draw$/i }));
    const row = emptyRow(container, rowH);
    const y = row * rowH + rowH / 2;
    const before = counter(container, 'notes');

    pointer(grid, 'pointerdown', keyW + 4, y);
    pointer(grid, 'pointermove', keyW + 148, y);
    pointer(grid, 'pointerup', keyW + 148, y);

    // One press, then a sweep of the same row: FL's pencil paints every cell it crosses.
    expect(counter(container, 'notes') - before).toBeGreaterThan(4);
    const painted = noteNodes(container)
      .filter((n) => Math.abs(Number.parseFloat(n.style.top) - (row * rowH + 2)) < 0.5)
      .map((n) => Number.parseFloat(n.style.left));
    expect(new Set(painted).size).toBeGreaterThan(4);
  });

  it('selects a short note when the click lands inside it', () => {
    const { container } = render(<PianoRollWorkspace />);
    const { grid, keyW, rowH } = field(container);
    fireEvent.click(screen.getByRole('button', { name: /^draw$/i }));
    const row = emptyRow(container, rowH);
    const y = row * rowH + rowH / 2;
    const existing = new Set(noteNodes(container).map((n) => `${n.style.left}|${n.style.top}`));
    const before = counter(container, 'notes');

    pointer(grid, 'pointerdown', keyW + 100, y);
    pointer(grid, 'pointerup', keyW + 100, y);
    const drawn = noteNodes(container).find((n) => !existing.has(`${n.style.left}|${n.style.top}`));
    expect(drawn).toBeTruthy();
    const left = Number.parseFloat(drawn!.style.left);
    const width = Number.parseFloat(drawn!.style.width);

    fireEvent.click(screen.getByRole('button', { name: /^select$/i }));
    // Left half of the note, which a snapped hit-test could resolve past its end.
    pointer(grid, 'pointerdown', keyW + left + width * 0.3, y);
    pointer(grid, 'pointerup', keyW + left + width * 0.3, y);
    expect(counter(container, 'sel')).toBe(1);

    // Deeper inside the same note, past the snap midpoint: still a hit, not a new note.
    pointer(grid, 'pointerdown', keyW + left + width * 0.75, y);
    pointer(grid, 'pointerup', keyW + left + width * 0.75, y);
    expect(counter(container, 'sel')).toBe(1);
    expect(counter(container, 'notes')).toBe(before + 1);
  });

  it('routes whole-pattern quantize through the shared TC strip only', () => {
    render(<PianoRollWorkspace />);
    // Old duplicates are gone: no Q All / Hum All / Str anywhere.
    expect(screen.queryByText('Q All')).toBeNull();
    expect(screen.queryByText('Hum All')).toBeNull();
    // One way: the always-visible Timing Correct strip.
    expect(screen.getByLabelText('Timing correct: quantize pattern')).toBeTruthy();
    expect(screen.getByText('1/16T')).toBeTruthy();
  });
});
