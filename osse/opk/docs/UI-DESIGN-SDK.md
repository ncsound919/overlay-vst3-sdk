# OPK UI design SDK

- Date: 2026-12-11
- Sources: the user's VST UIs (VE-1, Custom Studio Tape, Pitch-O) and
  `producer_game`'s declarative VST stack. All are the user's own projects.

## What each source contributes

| Source | Stack | What OPK takes |
|---|---|---|
| VE-1 UI | React 19, Vite, Tailwind 4, IBM Plex | Precision-instrument palette (graphite + gold), token names, component taxonomy (controls / layout / modals / visualization) |
| Custom Studio Tape | React 19, Vite, Tailwind 4, Zustand, Barlow Condensed + Plus Jakarta + JetBrains Mono | Warm oxide palette, display typography, "looks" as composable hardware skins (chassis, heads, reels, meters), motion language |
| Pitch-O | React 19, Vite, Overlay UI protocol tokens | The semantic token protocol (surfaces, lines, text, accent, semantics, type, space, radii, motion, focus), compact control set (Knob, Switch, Segmented, Readout, ParamSelect), musical widgets (PitchWheel, HarmonyRing, Meters, MidiLearn, PresetBar), mock bridge |
| `producer_game` `vst-model` / `vst-ui` | TypeScript, headless model + React surface | Declarative UI schema (pages, widgets, theme, chassis), design mode, canonical JSON + plugin hash, validation of every binding |

## OPK token architecture

One semantic layer, three themes:

```
--opk-canvas / inset / shell / panel / raised / control     surfaces
--opk-line / line-soft / line-strong / seam-hi / seam-lo    borders and seams
--opk-text / text-mid / text-low / text-dim                 text
--opk-accent / accent-hot / accent-dim / accent-line / glow  primary accent
--opk-mod / ok / warn / danger                              semantics
--opk-knob-face / knob-track / chassis                      material details
--opk-font-ui / display / mono, --opk-fs-*, --opk-sp-*, --opk-r-*, --opk-fast/med/ease
```

Themes: `rack` (default, VE-1), `tape` (Custom Studio Tape), `pitch`
(Pitch-O), selected with `data-theme` and remembered in `localStorage`.
Components never restate hex values.

## Component taxonomy (target)

| Family | Components | v0.1 |
|---|---|---|
| Controls | Knob, Fader, Toggle, Segmented, Select | Knob, Toggle |
| Display | Readout, Meter, Scope, Spectrum, Stereo, Response | Readout, Meter |
| Layout | Panel, PageTabs, Grid | Panel |
| Musical | Keys, XY, PitchWheel, HarmonyRing | - |
| Chrome | Chassis, Header, Screws, Footer | Header, Footer |
| Utility | PresetBar, MidiLearn, ErrorBoundary | - |

## Interaction rules

- Knob/fader: vertical drag with pointer capture; Shift = fine; arrows, Page
  Up/Down, Home/End; double-click resets to default; `role="slider"` with
  `aria-valuetext`.
- Every gesture sends `param.begin` / `param.set` / `param.end` so hosts record
  one automation gesture.
- Reduced motion is respected globally.
- Focus is always visible through `--opk-focus`.

## Declarative surface

Following `producer_game`'s proven model, a surface is data (implemented in
v0.1: `surface.json` -> validated -> `opk-surface.generated.ts` -> rendered by
`Surface.tsx`):

```ts
interface SurfaceDef {
  version: 'opk.ui/1';
  theme: 'rack' | 'tape' | 'pitch';
  pages: {
    id: string;
    title: string;
    groups: {
      title: string;
      widgets: {
        kind: 'knob' | 'fader' | 'toggle' | 'segmented' | 'meter' | 'readout' | 'xy' | 'keys';
        param?: string;
        meter?: string;
        label?: string;
        options?: string[];
      }[];
    }[];
  }[];
}
```

The renderer maps `kind` to a component and validates that every `param` and
`meter` exists in the generated descriptors. The same document can later drive
a design mode (drag, resize, drop parameter) exactly like VST Forge. Canonical
JSON plus a hash gives a stable UI identity for presets and Gearbase.

One shared UI bundle serves every OPK plugin: `opk-registry.generated.ts` maps
the plugin id sent in the bridge `init` message to that plugin's parameter,
meter and surface descriptors. Adding a plugin with `opk new` regenerates the
registry, so the same WebView code renders the right panel per plugin.

## Safety

- Theme accents are validated before reaching CSS custom properties.
- The UI is served from memory with a CSP that blocks every network origin.
- The bridge never lets UI code touch the audio thread: parameters go through
  the host controller, meters come from atomics.
- Imported UI bundles are data, not code: the renderer only knows its own
  component kinds.

## Status

Implemented in v0.1: token system and three themes, SVG Knob (drag, fine,
keyboard, reset), Fader, Segmented, Select, Toggle, Panel, Meter with per-meter
subscriptions, Readout, XY pad, on-screen Keys (wait-free note queue into the
audio thread), Scope/Spectrum/Stereo visualizers fed by a lock-free stereo
scope ring, mock bridge, theme switcher, embedded single-file build,
self-hosted Latin woff2 fonts, size variants, and the declarative `SurfaceDef`
v2 renderer (12-column grid, group spans/tones, widget spans and sizes, page
tabs, schema-validated bindings) plus a browser-only `?lab=1` Surface Lab
route. Editable value readouts, a browser-only design mode with live validation
and JSON export (plus cross-group drag and a live preview of the draft), and an
11-test Playwright interaction suite are also in. The same WebView2 host serves
the CLAP `clap.gui` extension as well as VST3.
Widgets carry their polished states: knob ticks, bipolar zero, wheel and drag
feedback; meter peak-hold plus clip latch; a triggered stereo scope; a
smoothed dB spectrum with peak hold; a stereo correlation readout; and a
frequency-response curve fed by the plugin's own `opk::ResponseCurve`. Host
automation flows back to the controls through the `changed` payload on each
30 Hz tick.

Next: Select, XY, Keys, Scope/Spectrum/Stereo, PresetBar, design mode, and
Playwright coverage against the mock bridge.
