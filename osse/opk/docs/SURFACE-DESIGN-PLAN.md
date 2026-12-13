# OPK surface design plan

- Date: 2026-12-11
- Goal: a surface system as high-end and simple as the best reference UIs
  (VE-1, Custom Studio Tape, Pitch-O), declarative and testable.
- Status: plan, revised after forum research.

## 1. What the forums actually say

Public discussion from KVR, the JUCE/Steinberg/Ableton forums, Reddit and
plugin-design write-ups converges on a few themes:

| Theme | What people report | Implication for OPK |
|---|---|---|
| Rigid grids look cheap | KVR: "a strict grid of controls is probably the worst possible design; break symmetry unless you want to emphasize that two sections are basically copies" | Use a grid for alignment, but vary group widths and break symmetry intentionally |
| Layout first, paint later | KVR: build generic placeholder controls and iterate on layout/feel before spending time on visual detail | Phase 1 uses one theme and real widgets; polish only after the layout is signed off |
| Resizing often breaks text | KVR: "most only change certain parts of the displayed size. Quite often TEXT does not change size" | Text must scale with the surface: relative type scale per size class, verified at min/max |
| Signal flow beats parameter groups | Vector DSP/Voger: group controls by signal flow, surface the most-used controls, bury advanced ones, give feedback for every audio state change | Groups follow the chain (Filter -> Character -> Output), primary controls larger |
| Contrast and accessibility | 4.5:1 text contrast, keyboard navigation, never colour alone, test at min/max window size in target DAWs | Token contrast check + ARIA + shape/position cues |
| HiDPI is a minefield | JUCE, Ableton and Cubase threads: host scaling doubles or blurs the editor; VST3 resize differs per host; some plugins grow on every open | Explicit strategy: fixed logical size, host scale support, no self-scaling loops |
| WebView lifecycle is fragile | JUCE forum: WebView crashes after repeated open/close, crashes pluginval, freezes DAWs, crashes when several DAWs run in parallel, memory growth in long sessions | Stress tests and per-process WebView2 state are release gates, not polish |
| Minimal can be premium or cheap | KVR: "Minimal Audio makes exceptional UIs. Very usable and well thought out, with just enough eye candy" | Restraint + one crafted detail (meter glow, knob tip) beats decoration everywhere |
| Two camps | Flat precision vs hardware skeuomorphism; both can be high-end | Theme decides the camp per plugin; geometry stays identical |

Sources: KVR "Plugin GUIs are too small", "Ui Design Tutorials", "Looking cool
VS usable GUIs"; Vector DSP "Audio Plugin UI Design Workflow 2026"; Voger
Design UX notes; JUCE forum WebView/HiDPI threads; Ableton and Cubase HiDPI
threads; HISE WebView thread.

## 2. What "high-end and simple" means, operationally

1. **One accent, one job.** Accent marks active/primary state only.
2. **Type carries hierarchy.** Three roles max: display (name), micro label,
   mono value. Minimum 4.5:1 contrast for text.
3. **One material decision per panel.** Flat precision or hardware metaphor,
   never both fighting.
4. **Air before density.** Only the 4/8/12/16/24 scale.
5. **Direct manipulation.** Vertical drag, Shift fine, double-click reset,
   arrows/Home/End, pointer capture. No hidden modes.
6. **Motion is feedback.** 70-180ms ease-out; meters 70ms linear; reduced
   motion respected.
7. **State is always visible.** Value readout, meter dB, focus ring.
8. **One screen.** Window sized to the surface; pages only when needed.
9. **Accessible by construction.** ARIA roles, keyboard, contrast, 24px hits.
10. **Cheap at 60fps.** Meters re-render only meters; visualizers draw
    imperatively.
11. **Intentional asymmetry.** A grid for alignment, not a uniform lattice.
12. **Text scales.** Every size class has a proportional type scale.

## 3. What each reference contributes

| Source | Take | Leave |
|---|---|---|
| VE-1 | Precision instrument palette, gold accent, VinylKnob/PrecisionSlider/Selector vocabulary, module cards, tooltips | Tailwind-coupled styling |
| Custom Studio Tape | Warm oxide theme, condensed display type, hardware `looks` as separable skins, 60fps direct-DOM motion | Full skeuomorphism as default |
| Pitch-O | Overlay UI protocol tokens, SVG knob anatomy (ticks, zero mark, tip glow, sizes), editable value entry, compact switch, mock bridge | Per-plugin CSS sprawl |
| producer_game `vst-ui` | Declarative surface schema, design mode, fail-closed binding validation, canonical hash | Grid/page model copied wholesale |

## 4. Information architecture

```
+--------------------------------------------------------------+
| header: plugin name (display) - status - theme (dev only)     |
+--------------------------------------------------------------+
| page tabs (only if >1 page)                                   |
| +----------------+ +----------------+ +----------------------+ |
| | group card     | | group card     | | group card           | |
| |  title         | |                | |                      | |
| |  [control][c]  | |  [meter][meter]| |  [readout]           | |
| +----------------+ +----------------+ +----------------------+ |
+--------------------------------------------------------------+
| footer: OPK - vendor - version (micro)                        |
+--------------------------------------------------------------+
```

- Groups follow signal flow; the primary group gets more columns.
- Header 44-56px, one line.
- Meters live in their own group, right side on wide layouts.
- A page is a 12-column CSS grid; groups and widgets declare spans.

## 5. Surface schema v1 (target)

```ts
interface SurfaceDef {
  version: 'opk.ui/2';
  theme: 'rack' | 'tape' | 'pitch';
  columns?: number;          // page grid, default 12
  pages: PageDef[];
}

interface PageDef { id: string; title: string; groups: GroupDef[] }

interface GroupDef {
  title: string;
  span?: number;             // grid columns, default 4
  tone?: 'panel' | 'inset';
  widgets: WidgetDef[];
}

interface WidgetDef {
  kind: WidgetKind;
  param?: string;            // must resolve in params.json
  meter?: string;            // must resolve in params.json
  label?: string;
  options?: string[];
  span?: number;
  size?: 'sm' | 'md' | 'lg';
}

type WidgetKind =
  | 'knob' | 'fader' | 'toggle' | 'segmented' | 'select'
  | 'meter' | 'readout' | 'xy' | 'keys'
  | 'scope' | 'spectrum' | 'stereo' | 'response';
```

Validation stays fail-closed: every `param`/`meter` exists, page ids unique,
`segmented` has options, spans fit the grid.

## 6. Component specs

### Knob (primary control)

270-degree track, value arc, hub, pointer, optional ticks and zero marker for
bipolar params, label above, value below.

| State | Visual |
|---|---|
| idle | neutral track, accent arc, text pointer |
| hover | arc glow 1, pointer brighter |
| dragging | arc glow 2, value accent-hot |
| focus-visible | focus ring |
| disabled | 40% opacity, no events |

Sizes: `sm` 42, `md` 58 (default), `lg` 68, `xl` 82. Drag 180px full range,
Shift fine, double-click reset, arrows/Page/Home/End.

### Fader

Vertical 128px, track + thumb + ticks, same gesture contract.

### Toggle

34x18 track, 8px thumb, `role="switch"`, label left or below.

### Segmented / Select

Segmented for 2-4 options, select for more; options from the schema.

### Meter

12px vertical track, block peak dBFS, colour by normalised value (green ->
amber -> red), numeric dB, peak-hold tick in phase 2. Per-id subscriptions.

### Readout

Micro label + mono value + unit.

### Panel

1px line, radius 12, top seam highlight, soft shadow, micro mono title.

### Page tabs

Inset pill container, active raised, only when needed.

## 7. Visual language

| Role | Stack | Size / weight |
|---|---|---|
| Display | Barlow Condensed | 18-22px, 600, 0.08em |
| Label | Inter | 9-10px, 600, 0.14-0.18em uppercase |
| Value | JetBrains Mono | 11-13px, tabular |
| Body | Inter | 13px |

Fonts are self-hosted OFL files (decided below). Elevation: two levels.
Radii 4/8/12/18. Motion 110/180ms, `cubic-bezier(0.2, 0.8, 0.2, 1)`.

Themes share geometry and differ only in tokens: `rack` (VE-1 graphite+gold),
`tape` (oxide+cream+amber), `pitch` (near-black+orange+cyan).

## 8. Resize, DPI and WebView robustness

This is where plugin UIs actually break, per the forums.

**Sizing model**

- The surface declares a logical design size (e.g. 720x480, 960x540).
- `IPlugView::getSize` returns the logical size scaled by the host content
  scale when `IPlugViewContentScaleSupport` is available; otherwise the
  physical size.
- No feedback loops: never resize the host window from `onSize`. Only the UI
  may request a resize, and the host answers with `onSize`.
- Min/max constraints enforced in `checkSizeConstraint`.
- Text uses a proportional type scale per size class, so a scaled surface does
  not keep 9px labels on a 4K screen.

**HiDPI checklist**

- Test at 100 / 125 / 150 / 200% Windows scaling.
- Test in Reaper, Bitwig, Cubase, Ableton, FL Studio, Studio One.
- Verify crisp text (no host bitmap upscale), correct bounds, no growth on
  repeated open.
- `put_RasterizationScale` from the window DPI; bounds in physical pixels.

**WebView lifecycle checklist**

- Open/close the editor 100 times: no crash, no handle or memory growth.
- Two OPK plugins with editors open at once.
- Two DAWs running OPK plugins at once -> per-process user data folder
  (`%LOCALAPPDATA%\Overlay\OPK\WebView2\<pid>`), not one shared across hosts.
- Handler removal and `Close()` on teardown; no callback after `removed()`.
- No timer or post after the UI is gone.
- pluginval GUI 5/10 and a DAW soak.

## 9. Engineering architecture

```
src/
  tokens.css
  surface.ts                 SurfaceDef types + validation
  bridge.ts                  JSON transport + mock
  meters.ts                  per-meter subscription store
  components/
    Knob  Fader  Toggle  Segmented  Select
    Meter  Readout  Panel  PageTabs
    Surface
    visualizers/
```

Rules:

- Controls are controlled components: `param` in, gesture messages out.
- Value math in pure helpers with unit tests.
- Visualizers receive refs and draw imperatively.
- Everything has a browser-mock path.

## 10. Testing

| Layer | Tool | Gate |
|---|---|---|
| Value math, schema, hash | `bun test` | every exported helper |
| Component render | SSR snapshot | presence + ARIA |
| Interaction | Playwright + mock bridge | drag, fine, reset, keyboard, gesture order |
| Visual | Playwright screenshots per theme | review |
| DPI/host | manual matrix | 100-200%, six DAWs |
| Lifecycle | stress script | 100 open/close, two instances, two hosts |
| Native | pluginval GUI 5/10 | editor opens, survives, automates |

## 11. Phased delivery

| Phase | Scope | Exit criteria |
|---|---|---|
| 1 | Schema v1 + grid + Knob/Fader/Toggle/Segmented/Meter/Readout/Panel/PageTabs; both plugins from generated surfaces; three themes; self-hosted fonts | UI builds, pluginval GUI passes, all widgets schema-driven |
| 2 | Editable value entry, Select, XY, Keys, PresetBar, Scope/Spectrum/Stereo/Response | Pitch-O-class feature set |
| 3 | Design mode: drag/resize/drop parameter, live validation, export surface JSON | A surface can be built without editing JSON |
| 4 | Lab gallery, Playwright visual/behavior evidence, DPI/host matrix | Every widget and theme has evidence |

## 12. Decisions (from the research)

| # | Decision | Choice | Why |
|---|---|---|---|
| 1 | Layout | 12-column grid with spans, varied group widths | Alignment without the "strict grid" look the forums warn about |
| 2 | Theme | `rack` house default; `tape`/`pitch` opt-in per surface | One identity, per-plugin override already in the schema |
| 3 | Fonts | Self-host OFL: Inter + JetBrains Mono + Barlow Condensed | Legibility is the top complaint; cost is small next to a 160 KB bundle |
| 4 | Control size | 58px default, 42/68/82 variants | Pitch-O proved 54 reads well; 76 is too big for dense panels |
| 5 | First showcase | `?lab=1` Surface Lab route in the shared UI | Design review without a second app; real plugins stay real |
| 6 | WebView user data | Per process (`...\<pid>`) | Multi-DAW parallel crashes reported in the JUCE forum |
| 7 | DPI | Logical size + host scale, no host-resize loops | HiDPI is the most reported host bug class |
| 8 | Text scaling | Proportional per size class | "Text does not change size" is a recurring complaint |

## 13. Progress

Phase 1:

- [x] Per-process WebView2 user data folder (`...\WebView2\<pid>`)
- [x] Self-hosted Latin woff2 fonts (Inter 400/500/600, JetBrains Mono
      400/500, Barlow Condensed 600); UI bundle 350 KB embedded
- [x] Surface schema v2: `columns`, group `span`/`tone`, widget `span`/`size`,
      validated fail-closed by codegen
- [x] Grid renderer with narrow-host single-column collapse
- [x] Knob and Fader size variants
- [x] `?lab=1` Surface Lab review route (browser only)
- [x] Select, XY (dual binding) and Keys widgets; on-screen notes go through a
      wait-free SPSC queue into the audio thread
- [x] Scope, Spectrum and Stereo visualizers: a lock-free stereo `opk::Scope`
      ring in the audio thread, 256-frame snapshots at 30 Hz, JS FFT
- [x] Editable value entry (click the readout, type, Enter/blur commit, Escape
      cancels, clamped to range)
- [x] Design mode: group/widget spans and sizes, add/remove/reorder (including
      across groups), page-title editing, live binding validation, a live
      preview of the draft surface, JSON copy/download
- [x] Playwright interaction tests against the mock bridge (8/8): surface
      population, keyboard, drag, typed entry, Escape, theme tokens, lab design
      export, XY pad
- [x] Widget/visualizer polish: knob tick marks, bipolar zero marker, wheel
      input, drag glow; meter peak-hold and clip latch; triggered stereo scope
      with DC removal; smoothed dB spectrum with peak hold; stereo correlation
      readout; fader keyboard gestures and double-click reset
- [x] Response visualiser: `opk::ResponseCurve` transport, HelloAnalog
      publishes its ladder response from the message thread, UI draws the
      log-frequency curve with a 0 dB reference
- [ ] Playwright visual screenshot diffs
