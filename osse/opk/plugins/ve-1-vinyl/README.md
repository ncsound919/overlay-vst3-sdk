# VE-1 Vinyl

OPK port of the VE-1 vinyl engine (`VE-1/vinyl-engine`). This is the first real
engine ported onto the OPK SDK.

## Signal path

```
input -> wow/flutter variable delay -> groove HF loss -> crackle + surface
noise + mains hum -> phono coloration shelves -> saturation -> wet/dry ->
output trim -> safety limiter
```

The chain follows VE-1's first integration slice. DSP is real-time safe:
fixed-size buffers, no allocation or locks in `process()`.

## Engine reuse

| vinyl-engine component | Used for |
|---|---|
| `vinyl::transport::PlaybackPhase` | platter rotation; wow is one cycle per revolution |
| `vinyl::noise::CrackleSource` | Poisson crackle events |
| `vinyl::core::RandomStreams` | independent seeded noise streams |
| `vinyl::dsp::SmoothedValue` | parameter smoothing before coefficient updates |
| `vinyl::rt::ScopedNoDenormals` | denormal guard on the audio thread |
| `vinyl::tracing::TracingSolver` | certified stylus envelope over the groove wall (Eco mode, escalates internally); `src/tracing/TracingSolver.cpp` is linked into `ve1_vinyl_core` |

The engine tree is located with the `OPK_VE1_VINYL_DIR` CMake cache variable
(default `../../../../VE-1/vinyl-engine`, i.e. `E:/VST PLUGINS/VE-1/vinyl-engine`).

## Parameters

Generated from `params.json` by `opk-codegen`:

| Param | Range | Default |
|---|---|---|
| `record_condition` | 0..100 % | 88 |
| `phono_colour` | 0..100 % | 28 |
| `wow_flutter` | 0..100 % | 25 |
| `crackle` | 0..100 % | 16 |
| `surface_noise` | -96..-24 dB | -68 |
| `hum` | -110..-42 dB | -86 |
| `drive` | 0..100 % | 22 |
| `mix` | 0..100 % | 100 |
| `gain` | -24..12 dB | 0 |
| `tip_radius` | 2..25 um | 7.5 |
| `tracing` | 0..100 % | 50 |

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug `
  -DOPK_BUILD_VST3=ON -DOPK_VST3_SDK_DIR="<vst3sdk>"
cmake --build --preset windows-msvc-debug --target opk_ve-1-vinyl opk_ve1_vinyl_tests
.\build\msvc-debug\plugins\ve-1-vinyl\opk_ve1_vinyl_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/VE-1 Vinyl.vst3`.

## Validation

- VST3 SDK validator: **47/47 passed** (recorded).
- Catch2: 6 cases / 35 assertions, all passed (`opk_ve1_vinyl_tests.exe`, run
  2026-12-12): determinism, finite/audible output, parameter response, extreme
  values, stylus tracing, state round-trip.
- pluginval strictness 5 (Debug, in-process): SUCCESS.

## Status

- Not yet: shared UI bundle rebuild (blocked by a TSX error in `opk-ui`),
  AAX build of this plugin, turntable dynamics (the engine lists
  `TurntableDynamics` as future work and does not ship it yet).
