# Spec: Overlay Delay port

OPK plugin `plugins/overlay-delay`, ported from the JUCE plugin at
`E:\VST PLUGINS\Overlay-Delay\source\overlay_delay`. Stereo delay effect.

## Goal

Move Overlay Delay off JUCE onto `opk::Plugin` with the same parameters, the
same echo engine and the same user-facing controls. The plugin is a two-stage
echo loop with per-stage character, modulation, diffusion, ducking and a
rhythm-pattern mode, followed by width and dry/wet.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, ranges, defaults, choices | `Source/PluginProcessor.cpp` `createParameterLayout()`, `Source/Ids.h` | Re-expressed in `params.json` (58 parameters) |
| Echo loop and process order | `Source/PluginProcessor.cpp` `processBlock()` | Mirrored in `src/OverlayDelayPlugin.h` |
| Delay primitives (`RingDelay`, `SchroederAllpass`, `FrequencyShifter`, `PitchShifter`) | `Source/DelayDsp.h` | Copied to `src/dsp/DelayDsp.h` and made JUCE-free (std types, local constants) |
| `SmoothTap`, `EchoStage`, Rng, soft limit | `Source/EchoEngine.h` | Copied to `src/dsp/EchoEngine.h` |
| `fx::Biquad`, `fx::Lfo` | Overlay shared fx | `src/dsp/Biquad.h`, `src/dsp/Lfo.h` |
| `fx::Saturator` per-sample path | Overlay shared fx | `src/dsp/Saturator.h`: same curves, tilt, bias and DC blocker without the oversampled block path |
| ChordSync | Overlay shared chordsync | `src/sync/ChordSync.{h,cpp}`, driven by `ProcessContext::transport` |
| `vst-unified` layer (`uniMix`, `uniOversample`, `uniAutogain`) | Workspace copy | `src/dsp/VstUnified.h`, wired as in the original but present-but-dry |
| Web editor (`OverlayUI` React app) | `Source/PluginEditor.cpp` | Reconstructed as `surface.json` |
| `fx::FftAnalyzer` | Overlay shared fx | Dropped; the plugin publishes an `opk::Scope` instead |
| State | `Source/PluginProcessor.cpp` APVTS XML | Replaced by OPK's versioned CRC chunk |
| Temporal-Delay tape engine | `Temporal-Delay/source/temporal-delay/Source/Dsp/DelayEngine.h` | Vendored as `src/dsp/TemporalDelayEngine.h`; `src/dsp/Csdsp.h` supplies its minimal JUCE surface |

No JUCE code is copied; the JUCE plugin is the behavioural reference and the
DSP files are the original's own code, re-expressed without JUCE.

## Signal path

```
input -> entry line -> two-stage echo loop (A/B) -> stage character ->
width -> output gain -> dry/wet -> output
```

- Styles: Single, Dual, PingPong, Ratio, Rhythm.
- Modes: Digital, Tape, BBD, Pitch, Reverse, Ghost.
- Each echo stage has its own modulation, filtering and saturation; `age`
  drives the stage character, `groove`/`feel`/`accent` the timing and level
  offsets, and `duck`/`duck_threshold`/`duck_release` the envelope ducking.
- Diffusion runs a Schroeder allpass chain sized by `diffusion_size`.
- `freeze` holds the loop with feedback at unity.
- The Rhythm mode reads the eight tap positions/levels plus length, grid,
  taps, shape, pan and the "One" switch.
- The `engine` switch selects the echo loop above (Overlay) or the Temporal
  tape engine (Temporal). Temporal shares time, feedback, diffusion, filters,
  drive, width, duck + release, mix and output; `wow`, `flutter` and
  `temporal_ping_pong` are its own.

## Parameters

62 parameters, all lowercase OPK IDs: mode, style, freeze, sync, time, note
division, ratio, groove, feel, accent, feedback, drive, age, saturation type,
modulation rate/depth, pitch shift and ghost shift, diffusion and size, duck,
filters, width, mix, input/output gain, the rhythm pattern, ChordSync
(group/source/tempo), the legacy `division`, the three `vst-unified` controls,
and the Temporal fusion (engine, wow, flutter, temporal ping pong). Ranges,
defaults and choice indices match the JUCE plugin; the Temporal parameters
match `Temporal-Delay`'s own OPK port.

`division` is the legacy time division: on state load it migrates into
`note_div` when the chunk has no `note_div`.

## UI

`surface.json` exposes every parameter. The original editor's actions are
`uiAction` handlers: `tapTempo`, `halveTime` and `doubleTime` (the adapter
resynchronises host parameters after a UI action, so the knobs follow). The
echo-pattern preview is `uiStateJson()` (`echo.left`/`echo.right` with time and
level per repeat), drawn by the `echo` surface widget.

The surface's `engineSwitch` binds the `engine` parameter to two palettes
(amber for Overlay, violet/teal for Temporal). The active palette is painted as
CSS accent tokens on the surface root, so the engine badge, panel borders,
knob arcs/tips/faces and the scope/echo visualizers all shift colour together.

## Tests

`src/OverlayDelayPluginTests.cpp`, thirteen Catch2 cases: finite/audible
stereo render, determinism across instances, dry passthrough at mix 0,
first-echo timing at a 100 ms delay, tap/half/double actions, tap tempo, legacy
division migration, parameter extremes, state round-trip, and four
Temporal-engine cases (finite/audible, determinism, differs from the Overlay
engine, dry passthrough at mix 0).

## Deviations

- The `vst-unified` layer is present-but-dry: the stock node library behind it
  is not part of this workspace (the available header is a no-op stub), so its
  three parameters are registered and wired but no stock delay/tape node is
  processed.
- ChordSync is driven by the host transport from `ProcessContext` instead of
  the JUCE plugin's own sync object.
- The FFT analyser display is replaced by an `opk::Scope`.
- The WebView editor is replaced by the declarative OPK surface.
- Factory presets are not ported (the original has none beyond its default
  program).
- IDs are OPK's lowercase schema, so automation from the JUCE build does not
  map automatically.
- The Overlay character controls (mode, style, age, saturation, pitch, ghost)
  are inactive while the Temporal engine runs; the surface still shows them.

## Validation

- VST3 SDK validator: 47 tests passed, 0 failed.
- pluginval strictness 5 (GUI included): SUCCESS; strictness 10: SUCCESS.
- Catch2 suite: 13 cases / 1052 assertions, pass (recorded in the plugin
  README).
