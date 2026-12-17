/**
 * Single source of colour values for code that cannot consume CSS variables
 * (canvas 2D contexts, SVG gradients built in JS, serialisable defaults).
 *
 * `index.css` remains the design-token source of truth; `palette.test.ts`
 * asserts every value here matches the corresponding `--mpc-*` declaration.
 * UI components should prefer `var(--mpc-*)` in className/style; use this file
 * only where a concrete colour string is required.
 *
 * Values follow the Overlay UI protocol surface/text ladder
 * (`E:\ui protocol`) with the house amber preserved.
 */
export const palette = {
  'bg': '#0e0e11',
  'bg-deep': '#08080a',
  'panel': '#141417',
  'panel-2': '#1a1a1f',
  'elevated': '#202026',
  'border': '#26262c',
  'border-soft': '#1c1c21',
  'text': '#f1eee7',
  'text-bright': '#fbf9f5',
  'muted': '#b5b0a6',
  'faint': '#8b867d',
  'accent': '#e5a63f',
  'accent-hot': '#ffc76b',
  'ok': '#55d18b',
  'warn': '#e0a356',
  'danger': '#ff5a4a',
  'info': '#35d0d8',
  'cyan': '#35d0d8',
  'violet': '#b98cff',
  'rose': '#e0567a',
  'console-paper': '#b5b0a6',
  'console-paper-2': '#8b867d',
  'console-paper-3': '#fbf9f5',
  'console-paper-hi': '#f1eee7',
  'console-paper-lo': '#63605a',
  'console-ink': '#0a0a0c',
  'console-ink-2': '#08080a',
  'console-groove': '#26262c',
  'console-label': '#8b867d',
  'console-metal': '#202026',
  'console-blue': '#35d0d8',
  'console-blue-hi': '#35d0d8',
  'console-blue-lo': '#35d0d8',
  'console-red': '#ff5a4a',
  'console-red-hi': '#ff5a4a',
  'console-green': '#55d18b',
  'console-green-hi': '#55d18b',
  'console-amber': '#e5a63f',
  'console-amber-hi': '#ffc76b',
  'console-muted': '#8b867d',
  'console-slate': '#b5b0a6',
  'lcd': '#ffb347',
  'lcd-ink': '#ffb347',
} as const;

export type PaletteKey = keyof typeof palette;

/** CSS variable reference for the same token. */
export const cssVar = (key: PaletteKey): string => `var(--mpc-${key})`;
