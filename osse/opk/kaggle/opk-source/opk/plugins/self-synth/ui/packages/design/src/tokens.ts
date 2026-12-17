// Self-Synth design tokens (typed mirror of tokens.css) — AGPL-3.0-or-later
//
// The CSS custom properties in tokens.css are the source of truth for styling.
// These constants exist for logic that needs a number (canvas layout, spacing
// maths, tests) without reading computed styles.

export const spacing = {
  1: 4,
  2: 8,
  3: 12,
  4: 16,
  5: 20,
  6: 24,
  8: 32,
  10: 40,
  12: 48,
  16: 64,
} as const;

export const radii = {
  xs: 4,
  sm: 6,
  md: 8,
  lg: 10,
  xl: 12,
  pill: 999,
} as const;

export const durations = {
  instant: 80,
  fast: 120,
  normal: 180,
} as const;

export const typeScale = {
  "2xs": 8,
  xs: 10,
  sm: 11,
  base: 12,
  md: 13,
  lg: 16,
  xl: 20,
  "2xl": 30,
} as const;

export const layout = {
  topbarHeight: 52,
  statusbarHeight: 28,
  browserWidth: 284,
  mixerWidth: 338,
  panelGap: 12,
} as const;

export const palette = {
  midnight: "#05060a",
  graphite: "#0e1117",
  slateDeep: "#141924",
  gold: "#f5c451",
  goldSoft: "#f7d983",
  cyan: "#22d3ee",
  amber: "#f59e0b",
  danger: "#e5484d",
  softWhite: "#f6f7f9",
} as const;

export type SpaceScale = keyof typeof spacing;
export type RadiusScale = keyof typeof radii;
export type DurationScale = keyof typeof durations;
