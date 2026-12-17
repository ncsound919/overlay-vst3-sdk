// Pure playlist helpers: song sections (named beat ranges) and saved
// arrangements (named clip-list snapshots). Engine write stays with the
// caller (engineActions); these only shape the values.

import type { ArrangementClip, SavedArrangement, SectionMarker } from '../types/protocol';

const round2 = (v: number): number => Math.round(v * 100) / 100;

export interface SectionInput {
  name?: string;
  startBeat: number;
  lengthBeats: number;
}

/**
 * Clamp a section into a valid range: start >= 0, length >= 1 beat.
 * Overflow past the timeline is allowed — the timeline grows to fit clips.
 */
export function normalizeSection(input: SectionInput): { startBeat: number; lengthBeats: number } {
  const startBeat = Number.isFinite(input.startBeat) ? Math.max(0, round2(input.startBeat)) : 0;
  const lengthBeats = Number.isFinite(input.lengthBeats) ? Math.max(1, round2(input.lengthBeats)) : 1;
  return { startBeat, lengthBeats };
}

/** First unused "Section N" label. */
export function suggestSectionName(sections: Pick<SectionMarker, 'name'>[]): string {
  const used = new Set(sections.map((s) => s.name));
  let n = sections.length + 1;
  while (used.has(`Section ${n}`)) n += 1;
  return `Section ${n}`;
}

/** First unused "Arrangement N" label. */
export function suggestArrangementName(arrangements: Pick<SavedArrangement, 'name'>[]): string {
  const used = new Set(arrangements.map((a) => a.name));
  let n = arrangements.length + 1;
  while (used.has(`Arrangement ${n}`)) n += 1;
  return `Arrangement ${n}`;
}

/** Section containing `beat`, or null (first match wins on overlaps). */
export function sectionAt(sections: SectionMarker[], beat: number): SectionMarker | null {
  return sections.find((s) => beat >= s.startBeat && beat < s.startBeat + s.lengthBeats) ?? null;
}

/** Deep-enough copy of a clip list for an arrangement snapshot. */
export function snapshotClips(clips: ArrangementClip[]): ArrangementClip[] {
  return clips.map((c) => ({ ...c }));
}
