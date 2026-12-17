# Overlay Delay

OPK port of the Overlay Delay JUCE plugin (`E:\VST PLUGINS\Overlay-Delay`).
The echo engine now runs on `opk::Plugin`; no JUCE code remains.

**Status: retired as a standalone plugin (2026-12-16).** The delay engine ships
inside Overlay Space (`plugins/overlay-space`), which pins this plugin's
header and parameter surface. This directory keeps the engine and its
host-free tests as the reference implementation.

## Signal path

```
input -> entry line -> two-stage echo loop (A/B) -> stage character ->
width -> output gain -> dry/wet -> output
```

Styles: Single, Dual, PingPong, Ratio, Rhythm. Modes: Digital, Tape, BBD,
Pitch, Reverse, Ghost. Groove, feel, accent, ducking, freeze and diffusion are
the original's.

The **Engine** switch selects the echo loop above (Overlay) or Temporal-Delay's
tape engine (Temporal), vendored in `src/dsp/TemporalDelayEngine.h` with
`src/dsp/Csdsp.h` supplying its minimal JUCE surface. In Temporal mode the
shared controls map as: time (sync/free) -> delay time, feedback, diffusion,
low/high cut, drive (0..24 dB -> 0..1), width, duck + duck release -> ducking
and its release, mix and output. Wow, Flutter and Temporal Ping Pong are
Temporal-only parameters.

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `RingDelay`, `SchroederAllpass`, `FrequencyShifter`, `PitchShifter` | `src/dsp/DelayDsp.h`, copied and made JUCE-free (std types, local constants) |
| `SmoothTap`, `EchoStage`, Rng, soft limit | `src/dsp/EchoEngine.h`, copied; `fx::Saturator` replaced with a JUCE-free per-sample port |
| `fx::Biquad`, `fx::Lfo` | `src/dsp/Biquad.h`, `src/dsp/Lfo.h` from the Overlay shared fx |
| `fx::Saturator` (per-sample path) | `src/dsp/Saturator.h`: same curves, tilt, bias and DC blocker without the oversampled block path |
| APVTS parameters (51) | `params.json` -> `opk_params.generated.h` |
| Web editor (`OverlayUI` React app) | `surface.json` -> shared OPK React UI |
| ChordSync | `src/sync/ChordSync.{h,cpp}`, copied from the Overlay shared chordsync; the sync section is driven by `ProcessContext::transport` |
| `vst-unified` layer (`uniMix`, `uniOversample`, `uniAutogain`) | `src/dsp/VstUnified.h`, copied from the workspace copy; wired as in the original |
| `fx::FftAnalyzer` | Dropped; the plugin publishes an `opk::Scope` instead |

## Editor actions and preview

- **Tap / 1/2 / 2x** are `uiAction` handlers (`tapTempo`, `halveTime`,
  `doubleTime`) exposed as surface buttons. The VST3 adapter resynchronises
  host parameters after a UI action, so the knobs follow.
- **Echo pattern preview** is `uiStateJson()` (`echo.left/right` with time and
  level per repeat), drawn by the `echo` surface widget.
- **Engine palette**: the surface's `engineSwitch` repaints the accent tokens
  (badge, panel borders, knobs and visualizers) when the Engine changes.
- **Legacy `division`** is registered and migrated into `note_div` on state
  load when the chunk has no `note_div`.

## Not ported (yet)

- The stock node library behind `vst-unified` is not part of this workspace
  (the available header is a no-op stub), so the layer is present-but-dry:
  its three parameters are registered and wired, but no stock delay/tape node
  is processed.
- Factory presets (the original has none beyond its default program).

## Parameters

62 parameters generated from `params.json`: mode, style, freeze, tempo sync
and note division, time/ratio/groove/feel/accent/feedback, drive/age/saturation,
modulation, diffusion and ducking, output filters/width/mix/gain, the Rhythm
Echo pattern (length, grid, taps, shape, pan, One, 8 positions and 8 levels),
ChordSync (group, source, tempo), the legacy division, the shared unified layer
and the Temporal fusion (engine, wow, flutter, Temporal ping pong). Ranges,
defaults and choice indices match the JUCE plugin. IDs are OPK's lowercase
schema, so automation from the JUCE build does not map automatically.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_overlay-delay opk_overlay_delay_tests
.\build\msvc-debug\plugins\overlay-delay\opk_overlay_delay_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Overlay Delay.vst3`.

## Validation

- VST3 SDK validator: **47 tests passed, 0 failed**.
- pluginval strictness 5 including GUI: **SUCCESS**.
- pluginval strictness 10: **SUCCESS**.
- Catch2 suite: **13 cases, 1052 assertions**, pass.

## Tests

Thirteen Catch2 cases: finite/audible stereo render, determinism across
instances, dry passthrough at mix 0, first-echo timing at a 100 ms delay,
tap/half/double actions, tap tempo, legacy division migration, parameter
extremes, state round-trip, and four Temporal-engine cases (finite/audible,
determinism, differs from the Overlay engine, dry passthrough at mix 0).
