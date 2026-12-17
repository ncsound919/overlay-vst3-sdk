# Overlay Lo-Fi

OPK port of the Overlay Lo-Fi JUCE plugin (`E:\VST PLUGINS\Overlay-Lo-Fi`).
The whole degradation chain now runs on `opk::Plugin`; no JUCE code remains.

## Signal path

```
input -> width in -> drift -> noise -> wobble -> distort -> circuit sat ->
digital -> space -> magnetic / codec -> echo -> master EQ -> noise post ->
compressor -> clip -> width -> output gain -> output
```

The module chain is the original's default order, fixed. The original lets the
user reorder modules and persists that order in its state; OPK v1 does not.

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `LoFiDsp.h` (walkers, crackle, dropout, predelay, shaping) | `src/dsp/LoFiDsp.h`, copied |
| `fx::Biquad` / `BiquadCoeffs` | `src/dsp/Biquad.h` (same RBJ coefficients) |
| `fx::Lfo` | `src/dsp/Lfo.h` |
| `fx::ModDelay` (`juce::dsp::DelayLine`) | `src/dsp/ModDelay.h`, JUCE-free |
| `juce::Reverb` | `src/dsp/Reverb.h`, Freeverb-style stereo reverb |
| `juce::dsp::FFT` in the spectral freeze | `src/dsp/Fft.h` (radix-2 complex FFT) + rewritten `SpectralFreeze.h` |
| shine MP3 encoder + minimp3 decoder | `src/codec/**`, copied; the shine C sources build as C |
| Opus-style PLC model | `src/codec/OpusPlcModel.h`, copied |
| APVTS parameters (121, plus 22 preamp controls from Vocal Prep) | `params.json` -> `opk_params.generated.h` |
| Web editor (`OverlayUI` React app) | `surface.json` -> shared OPK React UI |
| `vst-unified` layer (`uniMix`, `uniOversample`, `uniAutogain`) | Dropped: OPK owns the standard layer |

## Not ported (yet)

- User noise-sample upload (`noise_type = Sample` is silent). The original loads
  a WAV from the editor; OPK would need a file action plus a lock-free sample
  snapshot.
- Module reordering (fixed default order above).
- Factory presets (`Presets.cpp`).
- The bespoke FFT analyser display; the plugin still publishes a stereo
  `opk::Scope`, so the shared waveform/spectrum/stereo widgets work.

## Preamp (ported from Vocal Prep)

The full mic preamp from Vocal Prep now runs at the top of the chain, after the
input gain: ten circuit models, smoothed pre-gain, 2nd/3rd harmonic injection,
a transformer core with Jiles-Atherton hysteresis, the 610 tone stack, the
1073 three-band EQ, low shelf, pad/phase, auto gain and output trim. It runs at
4x oversampling (`src/preamp/`, a verbatim copy of Vocal Prep's JUCE-free DSP).
The stage reports a constant 38-sample latency and a bypass ring keeps the dry
path aligned when `pre_on` is off.

## Parameters

143 parameters generated from `params.json`, grouped as Drift, Noise, Wobble,
Distortion, Saturation, Digital, Space, Magnetic, Codec, Echo, Master and
Preamp.
Ranges, defaults and choice indices match the JUCE plugin. IDs are OPK's
lowercase schema, so automation from the JUCE build does not map automatically.

`codec_disorder` is registered but does not affect the sound - the original
reads it and never uses it either.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_overlay-lo-fi opk_overlay_lo_fi_tests
.\build\msvc-debug\plugins\overlay-lo-fi\opk_overlay_lo_fi_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Overlay Lo-Fi.vst3`.

## Validation

- VST3 SDK validator: **47 tests passed, 0 failed**.
- pluginval strictness 5 including GUI: **SUCCESS**.
- pluginval strictness 10: **SUCCESS**.
- Catch2 suite: **10 cases, 547 assertions**, pass.

## Tests

Six Catch2 cases: finite/audible stereo render, determinism across instances,
neutral-settings passthrough, parameter extremes, the real MP3 encode/decode
path, and state round-trip.
