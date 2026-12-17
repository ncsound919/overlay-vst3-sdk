// @vitest-environment jsdom
import { describe, expect, it } from 'vitest';
import { arpeggiateNotes, pasteNotes, strumNotes } from './noteTools';
import type { NoteEvent } from '../types/protocol';

const note = (id: string, pitch: number, startBeat: number, lengthBeat = 1, velocity = 100): NoteEvent => ({
  id,
  pitch,
  startBeat,
  lengthBeat,
  velocity,
});

describe('strumNotes', () => {
  it('staggers a chord by pitch order and leaves others alone', () => {
    const notes = [note('a', 72, 0), note('b', 64, 0), note('c', 67, 2)];
    const next = strumNotes(notes, new Set(['a', 'b']));
    expect(next.find((n) => n.id === 'b')!.startBeat).toBe(0);
    expect(next.find((n) => n.id === 'a')!.startBeat).toBe(0.03);
    expect(next.find((n) => n.id === 'c')!.startBeat).toBe(2);
  });

  it('is a no-op with no targets', () => {
    const notes = [note('a', 64, 0)];
    expect(strumNotes(notes, new Set())).toBe(notes);
  });
});

describe('pasteNotes', () => {
  const clip = [note('c1', 64, 0, 1), note('c2', 67, 1, 1)]; // span 2
  let seq = 0;
  const id = () => `pasted-${seq++}`;

  it('merge keeps existing notes under the landing window', () => {
    const notes = [note('a', 60, 0, 1)];
    const next = pasteNotes(notes, clip, 0, 16, 'merge', id);
    expect(next).toHaveLength(3);
    expect(next.find((n) => n.id === 'a')).toBeTruthy();
  });

  it('replace clears notes overlapping the landing window', () => {
    const notes = [note('a', 60, 0, 1), note('b', 62, 5, 1)];
    const next = pasteNotes(notes, clip, 0, 16, 'replace', id);
    expect(next.find((n) => n.id === 'a')).toBeUndefined();
    expect(next.find((n) => n.id === 'b')).toBeTruthy();
    expect(next).toHaveLength(3);
  });

  it('insert shifts later notes right by the clipboard span', () => {
    const notes = [note('a', 60, 4, 1)];
    const next = pasteNotes(notes, clip, 2, 16, 'insert', id);
    expect(next.find((n) => n.id === 'a')!.startBeat).toBe(6);
    expect(next).toHaveLength(3);
  });

  it('is a no-op with an empty clipboard', () => {
    const notes = [note('a', 60, 0)];
    expect(pasteNotes(notes, [], 4, 16, 'insert', id)).toBe(notes);
  });
});

describe('arpeggiateNotes', () => {
  it('spreads a chord across its span in pitch order', () => {
    const notes = [note('a', 72, 0), note('b', 64, 0), note('c', 67, 0)];
    const next = arpeggiateNotes(notes, new Set(['a', 'b', 'c']), 16);
    const starts = next.map((n) => n.startBeat);
    expect(starts).toEqual([0.667, 0, 0.333]);
    expect(next.every((n) => n.startBeat >= 0)).toBe(true);
  });
});
