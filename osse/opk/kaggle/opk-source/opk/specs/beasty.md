# Spec: Beasty port

OPK plugin `plugins/beasty`, wrapping `ms::Engine` from the Beasty workspace
project at `E:\VST PLUGINS\beasty` (`plugin/Source/Dsp.h`). Instrument: MIDI
notes in, stereo synth out.

## Goal

Bring the JUCE-free `ms::Engine` onto `opk::Plugin` without changing the
engine: the OPK layer owns the host parameter set, note routing, meters, scope
and state.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Synth engine | `beasty/plugin/Source/Dsp.h` (`ms::Engine`) | Used as-is from the Beasty tree |
| Voice helpers | `beasty/plugin/Source/BeastyTools.h`, `BeastyArp.h` | Used as-is; `juce::jlimit` supplied by a two-line shim in the plugin header |
| Analog character | `beasty/plugin/Source/AnalogCore.hpp` | Used as-is |
| Parameter set | `ms::Params` fields | Re-expressed in `params.json` (12 parameters) |
| Host shell | Beasty's JUCE plugin wrapper | Replaced by `src/BeastyPlugin.h` on `opk::Plugin` |
| UI | Beasty UI | Reconstructed as `surface.json` |

The engine tree is located with the `OPK_BEASTY_DIR` CMake cache variable
(default `../../../../beasty`).

## Engine

- Three oscillators, classic filter models, dual envelopes, drift, unison,
  stereo spread, arpeggiator and an FX chain - all in the JUCE-free
  `ms::Engine`.
- API: `prepare(double)`, `setParams(const ms::Params&)`, `noteOn/noteOff`,
  `setSustain`, `allNotesOff`, `render(float* L, float* R, int n)`.
- `ms::Engine` is large, so `BeastyPlugin` must be heap-allocated (the VST3
  adapter uses `std::make_unique`; tests do too).
- `BeastyTools.h` still calls `juce::jlimit`. The plugin header provides that
  helper before including `Dsp.h`; no JUCE is linked.

## Parameters

12 parameters:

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

`setParams` is called only when a smoothed value actually changed. Note
events keep their sample offsets via segmented rendering.

## Meters and scope

`out.l` and `out.r` peak meters (dB) and a stereo `opk::Scope` are published
every block.

## State

Payload v1: `u32 count | count x (u64 stableId, f32 normalised value)`. The
adapter chunk header carries the version and CRC-32. Unknown parameter IDs are
ignored on load; parameters missing from an older payload keep their current
values.

## Tests

`src/BeastyPluginTests.cpp`, six Catch2 cases: determinism, audible note,
release after note off, cutoff response, extreme values, state round-trip.

## Deviations

- Only the filter/amp/drift/unison subset of `ms::Params` is exposed as host
  parameters; the oscillator, arpeggiator and FX fields keep their engine
  defaults.
- Arpeggiator/MIDI clock wiring is not ported.
- The React UI bundle has not been rebuilt (blocked by a TSX error in
  `opk-ui`); the plugin uses the declarative `surface.json`.
- pluginval and the AAX build have not been run for this plugin.

## Validation

- VST3 SDK validator: 47/47 passed (recorded in the plugin README).
- Catch2: 6 cases / 59 assertions, pass (`opk_beasty_tests.exe`, run
  2026-12-12).
