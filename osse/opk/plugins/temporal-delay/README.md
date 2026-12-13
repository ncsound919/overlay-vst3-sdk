# Temporal Delay

OPK effect plugin wrapping `temporal::Engine` from the Temporal-Delay workspace
project (`Temporal-Delay/source/temporal-delay/Source/Dsp/DelayEngine.h`).

## Engine and shim

The delay engine is JUCE-flavoured: it takes a `juce::AudioBuffer` and depends on
`Csdsp.h`. This plugin supplies a local, minimal `src/Csdsp.h` that shadows the
JUCE-based one and provides only what the engine uses:

- `juce::jlimit/jmin/jmax`, `juce::MathConstants`, and a non-owning
  `juce::AudioBuffer<float>` view over host channel pointers.
- `csdsp::DelayLine`, `Biquad`, `Allpass`, `EnvFollower`, `softClip`, `clamp01`,
  `dbToGain`.

No JUCE is linked. The shim is a compatibility layer, not a JUCE replacement.

Engine tree: `OPK_TEMPORAL_DELAY_DIR` CMake cache variable (default
`../../../../Temporal-Delay/source/temporal-delay`).

## Parameters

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

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_temporal-delay opk_temporal_delay_tests
.\build\msvc-debug\plugins\temporal-delay\opk_temporal_delay_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Temporal Delay.vst3`.

## Validation

- VST3 SDK validator: **47/47 passed** (recorded).
- Catch2: 6 cases / 1044 assertions, all passed
  (`opk_temporal_delay_tests.exe`, run 2026-12-12): determinism, echo tail,
  dry pass-through at mix 0, delay-time response, extreme values, state
  round-trip.
- pluginval strictness 5 (Debug, in-process): SUCCESS.

## Status

- Not yet: shared UI bundle rebuild (blocked by a TSX error in `opk-ui`),
  AAX build, tempo-synced delay divisions.
