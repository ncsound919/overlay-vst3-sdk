// MPC Timing Correct presets, shared by the piano roll and the pad screen.
//
// On the MPC, timing correction is one screen: note value (1/8, 1/16, 1/16T,
// 1/32), strength, and Apply — reachable from Main Mode, not buried in step
// edit. FL Studio agrees: quantize is Ctrl+Q with last-used settings, always
// one gesture away. Previously this codebase kept whole-pattern quantize and
// its strength control behind the advanced-only toolbar, so Simple-preset
// users could not reach them at all. These presets are the single source of
// truth for the shared TimingCorrect control.

export interface TimingPreset {
  id: string;
  /** Button label, MPC-style. */
  label: string;
  /** Grid size in beats. */
  beats: number;
}

export const TIMING_PRESETS: TimingPreset[] = [
  { id: '1/8', label: '1/8', beats: 0.5 },
  { id: '1/16', label: '1/16', beats: 0.25 },
  { id: '1/16T', label: '1/16T', beats: 1 / 6 },
  { id: '1/32', label: '1/32', beats: 0.125 },
];

export const DEFAULT_TIMING_PRESET_ID = '1/16';

/** Full correction by default, like the MPC with strength at 100%. */
export const DEFAULT_QUANTIZE_STRENGTH = 1;

/** Beats for a preset id; unknown ids fall back to 1/16 rather than 0. */
export function timingPresetBeats(id: string, fallback = 0.25): number {
  return TIMING_PRESETS.find((p) => p.id === id)?.beats ?? fallback;
}

/** Clamp a 0–1 strength; NaN becomes full (the MPC default). */
export function clampStrength(value: number): number {
  if (!Number.isFinite(value)) return 1;
  return Math.min(1, Math.max(0, value));
}
