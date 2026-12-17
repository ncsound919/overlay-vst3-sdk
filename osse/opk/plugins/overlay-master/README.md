# Overlay Master

OPK port of the Overlay Master JUCE plugin (`E:\VST PLUGINS\Overlay-Master`).
The mastering chain now runs on `opk::Plugin`; no JUCE code remains.

## Signal path

```
input -> DC blockers -> EQ -> Dyn EQ -> Dynamics -> Exciter -> Imager ->
output trim -> maximizer -> compare -> monitor utilities -> dither ->
safety clamp -> output
```

The module chain is the original's default order, fixed. The original lets the
user reorder modules and persists that order; OPK v1 does not.

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `fx::Biquad`, `Compressor`, `Crossover`, `DynamicEq`, `Dither`, `Loudness`, `MasterLimiter` | `src/dsp/**`, copied from the Overlay shared fx (all JUCE-free) |
| `juce::dsp::FFT` in the linear-phase EQ | `src/dsp/Fft.h` (radix-2 complex FFT) + rewritten `LinearPhaseFir` and kernel design |
| `juce::dsp::Oversampling` in the exciter | `src/dsp/Oversampling.h`: 4x polyphase FIR oversampler with reported latency |
| APVTS parameters (185, plus 15 `sl_*` Supa Level controls) | `params.json` -> `opk_params.generated.h` |
| Web editor (`OverlayUI` React app) | `surface.json` -> shared OPK React UI |
| `fx::FftAnalyzer`, `TonalAnalyzer` | Dropped; the plugin publishes an `opk::Scope` for the shared waveform/spectrum/stereo widgets |

## Not ported (yet)

- Reference-track library, monitoring, level matching and reference index
  (`target`, `refMonitor`, `refMatch`, `refIndex` are not registered).
- Factory presets (`Presets.cpp`).
- Module reordering (fixed default order above).
- The bespoke FFT analyser and tonal-balance display; metering is exposed as
  OPK meters and the vectorscope data as `opk::Scope`.

## Supa Level (absorbed)

The standalone Supa Level plugin is retired into the master chain: its
spectral balancer engine (`src/supalevel/`) runs after the Imager and before
the output trim / maximizer. Fifteen `sl_*` parameters mirror the original
controls (recover, tame, bias, brighten, boost, listen, limiter, output, link,
min phase, punch, ear weight, loud match, tone learn, on). Its STFT latency is
included in the reported PDC while the stage is enabled.

## Parameters

185 parameters generated from `params.json` before the Supa Level merge (200
with its fifteen `sl_*` controls): EQ (8 bands), Dynamic EQ
(4 bands), multiband Dynamics (4 bands), Excise, Imager, Maximizer, Dither,
Monitor utilities and global output/compare controls. Ranges, defaults and
choice indices match the JUCE plugin. IDs are OPK's lowercase schema, so
automation from the JUCE build does not map automatically.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_overlay-master opk_overlay_master_tests
.\build\msvc-debug\plugins\overlay-master\opk_overlay_master_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Overlay Master.vst3`.

## Validation

- VST3 SDK validator: **47 tests passed, 0 failed**.
- pluginval strictness 5 including GUI: **SUCCESS**.
- pluginval strictness 10: **SUCCESS**.
- Catch2 suite: **8 cases, 22 assertions**, pass.

## Tests

Six Catch2 cases: finite/audible stereo render, determinism across instances,
parameter extremes, maximizer ceiling compliance, the linear-phase EQ path,
and state round-trip.
