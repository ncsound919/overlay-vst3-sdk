# Beasty

OPK synth plugin wrapping `ms::Engine` from the Beasty workspace project
(`beasty/plugin/Source/Dsp.h`). Instrument (no audio input): MIDI notes in,
stereo synth out.

## Engine

- Three oscillators, classic filter models, dual envelopes, drift, unison,
  stereo spread, arpeggiator and an FX chain - all in the JUCE-free `ms::Engine`.
- API: `prepare(double)`, `setParams(const ms::Params&)`, `noteOn/noteOff`,
  `setSustain`, `allNotesOff`, `render(float* L, float* R, int n)`.
- `ms::Engine` is large, so `BeastyPlugin` must be heap-allocated (the VST3
  adapter uses `std::make_unique`; tests do too).
- `BeastyTools.h` still calls `juce::jlimit`. The plugin header provides a
  two-line `juce::jlimit` shim before including `Dsp.h`; no JUCE is linked.

The engine tree is located with the `OPK_BEASTY_DIR` CMake cache variable
(default `../../../../beasty`).

## Parameters

| Param | Range | Default | `ms::Params` field |
|---|---|---|---|
| `cutoff` | 40..18000 Hz | 1800 | `cutoffHz` |
| `resonance` | 0..1 | 0.25 | `resonance` |
| `drive` | 0..1 | 0.3 | `drive` |
| `env_amount` | 0..1 | 0.5 | `envAmount` |
| `filter_attack` | 0.001..10 s | 0.005 | `fA` |
| `filter_decay` | 0.01..10 s | 0.4 | `fD` |
| `filter_sustain` | 0..1 | 0.3 | `fS` |
| `filter_release` | 0.01..10 s | 0.3 | `fR` |
| `drift` | 0..1 | 0.3 | `drift` |
| `unison` | 1..8 | 1 | `unison` (rounded) |
| `stereo_spread` | 0..1 | 0.35 | `stereoSpread` |
| `master` | 0..1 | 0.7 | `master` |

`setParams` is called only when a smoothed value actually changed. Note events
keep their sample offsets via segmented rendering.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_beasty opk_beasty_tests
.\build\msvc-debug\plugins\beasty\opk_beasty_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Beasty.vst3`.

## Validation

- VST3 SDK validator: **47/47 passed** (recorded).
- Catch2: 6 cases / 59 assertions, all passed (`opk_beasty_tests.exe`, run
  2026-12-12): determinism, audible note, release after note off, cutoff
  response, extreme values, state round-trip.
- pluginval strictness 5 (Debug, in-process): SUCCESS.

## Status

- Not yet: shared UI bundle rebuild (blocked by a TSX error in `opk-ui`),
  AAX build, arpeggiator/MIDI clock wiring.
