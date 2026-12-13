# Spec: VE-1 Vinyl port

OPK plugin `plugins/ve-1-vinyl`, porting the VE-1 vinyl engine from
`E:\VST PLUGINS\VE-1\vinyl-engine`. Stereo vinyl-character effect.

## Goal

Bring the JUCE-free `vinyl-engine` library onto `opk::Plugin` as the first real
engine ported onto the OPK SDK. The OPK layer owns the host parameter set,
meters, scope and state; the engine owns platter phase, noise sources, smoothing
and stylus tracing.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Platter rotation | `vinyl::transport::PlaybackPhase` | Used as-is; wow is one cycle per revolution |
| Crackle events | `vinyl::noise::CrackleSource` | Used as-is (Poisson crackle) |
| Seeded noise streams | `vinyl::core::RandomStreams` | Used as-is |
| Parameter smoothing | `vinyl::dsp::SmoothedValue` | Used as-is before coefficient updates |
| Denormal guard | `vinyl::rt::ScopedNoDenormals` | Used as-is on the audio thread |
| Stylus tracing | `vinyl::tracing::TracingSolver` | Used as-is (Eco mode, escalates internally); `src/tracing/TracingSolver.cpp` is linked into `ve1_vinyl_core` |
| Parameter set | VE-1 plugin parameters | Re-expressed in `params.json` (11 parameters) |
| Host shell | VE-1's JUCE plugin wrapper | Replaced by `src/Ve1VinylPlugin.h` on `opk::Plugin` |
| UI | VE-1 UI | Reconstructed as `surface.json` |

The engine tree is located with the `OPK_VE1_VINYL_DIR` CMake cache variable
(default `../../../../VE-1/vinyl-engine`, i.e. `E:/VST PLUGINS/VE-1/vinyl-engine`).

## Signal path

```
input -> wow/flutter variable delay -> groove HF loss -> crackle + surface
noise + mains hum -> phono coloration shelves -> saturation -> wet/dry ->
output trim -> safety limiter
```

The chain follows VE-1's first integration slice. DSP is real-time safe:
fixed-size buffers, no allocation or locks in `process()`.

## Parameters

11 parameters:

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

## Meters and scope

`out.l` and `out.r` peak meters (dB) and a stereo `opk::Scope`.

## State

Payload v1: `u32 count | count x (u64 stableId, f32 normalised value)`. The
adapter chunk header carries the version and CRC-32. Unknown parameter IDs are
ignored on load; parameters missing from an older payload keep their current
values.

## Tests

`src/Ve1VinylPluginTests.cpp`, six Catch2 cases: determinism, finite/audible
output, parameter response, extreme values, stylus tracing, state round-trip.

## Deviations

- Only VE-1's first integration slice is ported; turntable dynamics
  (`TurntableDynamics`) is listed as future work by the engine and is not
  shipped there yet.
- The React UI bundle has not been rebuilt (blocked by a TSX error in
  `opk-ui`); the plugin uses the declarative `surface.json`.
- pluginval and the AAX build have not been run for this plugin.

## Validation

- VST3 SDK validator: 47/47 passed (recorded in the plugin README).
- Catch2: 6 cases / 35 assertions, pass (`opk_ve1_vinyl_tests.exe`, run
  2026-12-12).
