// Shared chop maths, extracted from EditorWorkspace.
//
// The tap-chop pad and the `S` keyboard shortcut ran the same 30-line split
// with two copies that had already drifted (one honoured snap-to-zero, one
// read stale refs). One pure function, tested here, used by both.

export interface SliceLike {
  index: number;
  startFrame: number;
  endFrame: number;
  confidence: number;
  /** Optional region label — splits keep it on the left half. */
  name?: string;
}

const MIN_GAP = 512;

export interface SplitResult {
  slices: SliceLike[];
  /** Boundary index of the new cut, for zero-snap. -1 when no cut happened. */
  boundaryIdx: number;
  /** Index the selection should move to after the cut. */
  selectIdx: number;
}

/**
 * Split `slices` at `frame`. Empty input means "first cut of the sample".
 * Returns the input unchanged when the frame is too close to an edge or to
 * an existing boundary — cutting there only makes slivers.
 */
export function splitSliceAtFrame(
  slices: SliceLike[],
  frame: number,
  totalFrames: number,
): SplitResult {
  if (!Number.isFinite(frame) || !Number.isFinite(totalFrames) || totalFrames <= 0) {
    return { slices, boundaryIdx: -1, selectIdx: 0 };
  }
  const at = Math.round(frame);

  if (slices.length === 0) {
    if (at <= MIN_GAP || at >= totalFrames - MIN_GAP) {
      return { slices, boundaryIdx: -1, selectIdx: 0 };
    }
    return {
      slices: [
        { index: 0, startFrame: 0, endFrame: at, confidence: 1 },
        { index: 1, startFrame: at, endFrame: totalFrames, confidence: 1 },
      ],
      boundaryIdx: 1,
      selectIdx: at >= totalFrames / 2 ? 1 : 0,
    };
  }

  const hostIndex = slices.findIndex(
    (s) => at > s.startFrame + MIN_GAP && at < s.endFrame - MIN_GAP,
  );
  if (hostIndex < 0) return { slices, boundaryIdx: -1, selectIdx: 0 };

  const host = slices[hostIndex];
  const left = { ...host, endFrame: at, confidence: 1 };
  const right = { index: hostIndex + 1, startFrame: at, endFrame: host.endFrame, confidence: 1 };
  const next = [
    ...slices.slice(0, hostIndex),
    left,
    right,
    ...slices.slice(hostIndex + 1),
  ].map((slice, index) => ({ ...slice, index }));
  const selectIdx = next.findIndex((s) => at >= s.startFrame && at < s.endFrame);
  return { slices: next, boundaryIdx: hostIndex + 1, selectIdx: selectIdx < 0 ? hostIndex : selectIdx };
}

export type RouteId = 'none' | 'by-bank' | 'by-pad-group' | 'single';

export const COMMIT_BANKS = ['A', 'B', 'C', 'D', 'E', 'F', 'G', 'H'] as const;
export type CommitBank = (typeof COMMIT_BANKS)[number];

/**
 * A stale target can point past the last pad (bank H full, or an old
 * snapshot's start pad). Clamping here keeps the range label and the engine
 * write on the same pad — 0-based, inside the 16-pad limit.
 */
export function clampCommitPad(startPad: number): number {
  return Math.max(0, Math.min(15, Math.round(startPad) || 0));
}

/**
 * Where the NEXT explicit Build should start so it never overwrites the bank
 * just written. Fills left-to-right, then steps to the next bank. The last
 * bank (H) never wraps to A — that would silently overwrite the first
 * program. H stays put so the user picks the next target explicitly.
 * Keeps capability: same 16-pad engine limit, just picks a fresh target.
 */
export function nextCommitTarget(
  bank: string,
  startPad: number,
  sliceCount: number,
): { bank: CommitBank; startPad: number; mapped: number; overflow: number } {
  const safePad = clampCommitPad(startPad);
  const safeCount = Math.max(0, Math.round(sliceCount) || 0);
  const mapped = Math.min(safeCount, 16 - safePad);
  const overflow = Math.max(0, safeCount - mapped);
  const idx = COMMIT_BANKS.indexOf(bank as CommitBank);
  const safeIdx = idx >= 0 ? idx : 0;
  if (mapped <= 0) return { bank: COMMIT_BANKS[safeIdx], startPad: safePad, mapped: 0, overflow: safeCount };
  // Bank still has room after this build: stay on the same bank.
  if (safePad + mapped < 16) return { bank: COMMIT_BANKS[safeIdx], startPad: safePad + mapped, mapped, overflow };
  // Bank full (or exactly filled): step to the next bank so the next Build
  // starts empty instead of overwriting the bank just written. The last bank
  // stays put — wrapping H to A would silently destroy the first program.
  if (safeIdx + 1 < COMMIT_BANKS.length) {
    return { bank: COMMIT_BANKS[safeIdx + 1], startPad: 0, mapped, overflow };
  }
  return { bank: COMMIT_BANKS[safeIdx], startPad: safePad, mapped, overflow };
}

/**
 * First bank/pad range with `sliceCount` consecutive free pads (sliceIndex
 * null), scanning A01 → H16. Null when nothing fits. All commit routes
 * write the same consecutive pads (route only sets mixer channels), so no
 * route parameter is needed.
  */
export function suggestFreeTarget(
  pads: { sliceIndex: number | null }[],
  sliceCount: number,
): { bank: CommitBank; startPad: number } | null {
  const safeCount = Math.max(0, Math.round(sliceCount) || 0);
  if (safeCount === 0 || safeCount > 16 || pads.length < 128) return null;
  for (let b = 0; b < COMMIT_BANKS.length; b++) {
    for (let start = 0; start + safeCount <= 16; start++) {
      let free = true;
      for (let i = 0; i < safeCount; i++) {
        // A hole in the list is an unassigned pad, not an occupied one.
        const pad = pads[b * 16 + start + i];
        if (pad && pad.sliceIndex !== null) { free = false; break; }
      }
      if (free) return { bank: COMMIT_BANKS[b], startPad: start };
    }
  }
  return null;
}

/** One label for the commit toast, the history entry and the tests. */
export function routeLabel(route: RouteId): string {
  switch (route) {
    case 'by-bank':
      return 'route: by bank';
    case 'by-pad-group':
      return 'route: by pad group';
    case 'single':
      return 'route: single channel';
    default:
      return 'route: unchanged';
  }
}

function padName(bank: string, pad: number): string {
  return `${bank}${String(pad + 1).padStart(2, '0')}`;
}

export type SliceSendMode = 'normal' | 'original';

export interface SliceSendNote {
  pitch: number;
  startBeat: number;
  lengthBeat: number;
}

/**
 * One piano-roll note per slice, Lemon-Slicer-SEND style. `basePad` is the
 * absolute pad the first slice maps to (bank offset + start pad); slices past
 * pad 127 are skipped. `normal` spreads notes evenly over the loop length;
 * `original` places each note at its real time in the loop. Pure for tests.
 */
export function sliceSendNotes(
  slices: { startFrame: number; endFrame: number }[],
  sampleFrames: number,
  sampleRate: number,
  tempo: number,
  basePad: number,
  mode: SliceSendMode,
): { notes: SliceSendNote[]; lengthBeats: number } {
  if (
    slices.length === 0 ||
    !Number.isFinite(sampleFrames) ||
    !Number.isFinite(sampleRate) ||
    !Number.isFinite(tempo) ||
    sampleFrames <= 0 ||
    sampleRate <= 0 ||
    tempo <= 0
  ) {
    return { notes: [], lengthBeats: 16 };
  }
  const totalBeats = (sampleFrames / sampleRate) * (tempo / 60);
  const round3 = (v: number) => Math.round(v * 1000) / 1000;
  const step = totalBeats / slices.length;
  const notes: SliceSendNote[] = [];
  slices.forEach((s, i) => {
    const pitch = Math.round(basePad) + i;
    if (pitch < 0 || pitch > 127) return;
    // Real-time placement must stay inside the sample; a stale slice end
    // would otherwise put a note past the loop's last beat.
    const startFrame = Math.min(sampleFrames, Math.max(0, s.startFrame));
    const endFrame = Math.min(sampleFrames, Math.max(startFrame, s.endFrame));
    const startBeat = mode === 'normal' ? i * step : (startFrame / sampleFrames) * totalBeats;
    const len = mode === 'normal' ? step * 0.9 : ((endFrame - startFrame) / sampleFrames) * totalBeats;
    notes.push({ pitch, startBeat: round3(startBeat), lengthBeat: round3(Math.max(0.05, len)) });
  });
  return { notes, lengthBeats: Math.max(4, Math.ceil(totalBeats)) };
}

/** "Built 8 slices → A01-A08 · cleared unmapped · route: by bank". Overflow is explicit. */
export function commitSummary(sliceCount: number, bank: string, startPad: number, route: RouteId): string {
  // Clamp once: computing `mapped` from a clamped pad but the label from the
  // raw one produced ranges like A21-A16.
  const safePad = clampCommitPad(startPad);
  const safeCount = Math.max(0, Math.round(sliceCount) || 0);
  const mapped = Math.min(safeCount, 16 - safePad);
  const endPad = Math.min(16, safePad + Math.max(1, mapped));
  const noun = safeCount === 1 ? 'slice' : 'slices';
  const range = `${padName(bank, safePad)}-${padName(bank, endPad - 1)}`;
  const overflow = safeCount - mapped;
  const overflowNote = overflow > 0 ? ` · +${overflow} overflow` : '';
  return `Built ${safeCount} ${noun} → ${range} · cleared unmapped · ${routeLabel(route)}${overflowNote}`;
}
