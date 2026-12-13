# Aero Amp

OPK port of the Aero Amp JUCE plugin
(`E:\VST PLUGINS\Aero-Amp\source\aero-amp`). No JUCE code remains.

A guitar/bass amp simulator: a TS-808 style boost into an asymmetric triode
stage with power-supply sag, a model-specific tone stack, a master saturation
stage, a cabinet low-pass and a dry/wet mix, finished with a DC blocker.

## Signal path

```
input
  -> TS-808 boost (tanh drive + tone peaking filter, optional)
  -> triode stage (asymmetric tanh, sag)          x2 (L/R)
  -> amp model tone stack (bass / mid / treble)   x2
  -> master saturation (tanh)
  -> cabinet low-pass (per model)
  -> dry/wet mix
  -> DC blocker -> clamp [-1, 1]
```

The whole chain is sample-aligned: there is no oversampling and the cab is an
IIR low-pass (despite the original `ConvolutionCab` name), so the plugin
reports zero latency.

## Parameters

15 parameters, in the original APVTS order:

| ID | Name | Range | Default |
|---|---|---|---|
| `gain` | Gain | 0..100 % | 50 |
| `bass` | Bass | 0..100 % | 50 |
| `mid` | Mid | 0..100 % | 50 |
| `treble` | Treble | 0..100 % | 50 |
| `presence` | Presence | 0..100 % | 50 |
| `master` | Master | -24..12 dB | 0 |
| `sag` | Sag | 0..100 % | 35 |
| `model` | Model | 0..8 (9 amps) | 0 |
| `cab` | Cab | 0..5 (6 cabs) | 0 |
| `ts_enable` | TS Enable | 0/1 | 0 |
| `ts_drive` | TS Drive | 0..100 % | 40 |
| `ts_tone` | TS Tone | 0..100 % | 50 |
| `ts_level` | TS Level | 0..100 % | 70 |
| `mix` | Mix | 0..100 % | 100 |
| `bypass` | Bypass | 0/1 | 0 |

Amp models: B15 Bass, SVT Bass, Tweed 5F6, Plexi 1959, JCM 800, Twin Reverb,
AC30, Mark IIC+, Dual Rectifier.
Cabs: B15 1x15, SVT 8x10, Tweed 4x10, 1960 4x12, Twin 2x12, Bypass.

`presence` and `ts_level` exist in the original parameter layout but are not
read by the original DSP; they are kept so presets and automation stay
compatible. `bypass` leaves the audio buffer untouched.

## Files

- `params.json` - parameters and meters (source of truth)
- `surface.json` - declarative UI layout (all controls, meters, scope, response)
- `src/AeroAmpPlugin.h` - the `opk::Plugin` implementation
- `src/aero/` - the original JUCE-free DSP headers, copied verbatim (pinned in
  `PROVENANCE.md`)
- `src/AeroAmpPluginTests.cpp` - host-free Catch2 tests
- `vst3/` - the VST3 entry point
- `generated/` - `opk-codegen` output (do not edit)

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_aero-amp opk_aero_amp_tests
.\build\msvc-debug\plugins\aero-amp\opk_aero_amp_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Aero Amp.vst3`.

## Validation

- Catch2: 12 cases, 142 assertions, pass.
- pluginval strictness 5 (Debug, GUI): SUCCESS.

See `specs/aero-amp.md` in the opk root for the porting notes and deviations.
