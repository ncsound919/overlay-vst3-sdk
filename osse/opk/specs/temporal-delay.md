# Spec: Temporal Delay port

OPK plugin `plugins/temporal-delay`, wrapping `temporal::Engine` from the
Temporal-Delay workspace project at
`E:\VST PLUGINS\Temporal-Delay\source\temporal-delay`
(`Source/Dsp/DelayEngine.h`). Stereo delay effect.

## Goal

Bring the Temporal Delay engine onto `opk::Plugin` without changing its DSP:
the OPK layer owns the host parameter set, the transport-independent settings,
meters, scope and state.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Delay engine | `Source/Dsp/DelayEngine.h` (`temporal::Engine`, `temporal::Settings`) | Used as-is from the Temporal-Delay tree |
| `csdsp` primitives used by the engine | `Source/Dsp/Csdsp.h` | Shadowed by a local minimal `src/Csdsp.h` |
| Parameter set | `temporal::Settings` fields | Re-expressed in `params.json` (10 parameters) |
| Host shell | `Source/PluginProcessor.cpp` | Re-expressed in `src/TemporalDelayPlugin.h` |
| UI | `Source/PluginEditor.cpp` | Reconstructed as `surface.json` |

The engine tree is located with the `OPK_TEMPORAL_DELAY_DIR` CMake cache
variable (default `../../../../Temporal-Delay/source/temporal-delay`).

## Engine and shim

The delay engine is JUCE-flavoured: it takes a `juce::AudioBuffer` and depends
on `Csdsp.h`. The plugin supplies a local, minimal `src/Csdsp.h` that shadows
the JUCE-based one and provides only what the engine uses:

- `juce::jlimit/jmin/jmax`, `juce::MathConstants`, and a non-owning
  `juce::AudioBuffer<float>` view over host channel pointers.
- `csdsp::DelayLine`, `Biquad`, `Allpass`, `EnvFollower`, `softClip`,
  `clamp01`, `dbToGain`.

No JUCE is linked. The shim is a compatibility layer, not a JUCE replacement.

## Parameters

10 parameters:

| Param | Range | Default | `Settings` field |
|---|---|---|---|
| `time_ms` | 2..2000 ms | 375 | `timeMs` |
| `feedback` | 0..0.97 | 0.42 | `feedback` |
| `diffusion` | 0..1 | 0.25 | `diffusion` |
| `ping_pong` | 0..1 | 0 | `pingPong` |
| `low_cut` | 20..1000 Hz | 90 | `lowCut` |
| `high_cut` | 500..20000 Hz | 9000 | `highCut` |
| `drive` | 0..1 | 0.15 | `drive` |
| `width` | 0..2 | 1 | `width` |
| `mix` | 0..1 | 0.3 | `mix` |
| `output` | -24..12 dB | 0 | `outputDb` |

Tempo sync is disabled (`synced = false`); delay time is always in ms.

## Meters and scope

`out.l` and `out.r` peak meters (dB) and a stereo `opk::Scope`.

## State

Payload v1: `u32 count | count x (u64 stableId, f32 normalised value)`. The
adapter chunk header carries the version and CRC-32. Unknown parameter IDs are
ignored on load; parameters missing from an older payload keep their current
values.

## Tests

`src/TemporalDelayPluginTests.cpp`, six Catch2 cases: determinism, echo tail,
dry pass-through at mix 0, delay-time response, extreme values, state
round-trip.

## Deviations

- Tempo-synced delay divisions are not ported (`synced` stays false).
- The engine's `wow`, `flutter`, `ducking`, `duckSpeed`, `bpm` and `division`
  settings are not exposed as parameters and keep their defaults.
- The React UI bundle has not been rebuilt (blocked by a TSX error in
  `opk-ui`); the plugin uses the declarative `surface.json`.
- pluginval and the AAX build have not been run for this plugin.

## Validation

- VST3 SDK validator: 47/47 passed (recorded in the plugin README).
- Catch2: 6 cases / 1044 assertions, pass (`opk_temporal_delay_tests.exe`, run
  2026-12-12).
