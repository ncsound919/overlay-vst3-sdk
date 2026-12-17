# Spec: Overlay Lo-Fi port

OPK plugin `plugins/overlay-lo-fi`, ported from the JUCE plugin at
`E:\VST PLUGINS\Overlay-Lo-Fi\source\overlay_lo-fi`. Stereo degradation effect.

## Goal

Move Overlay Lo-Fi off JUCE onto `opk::Plugin` with the same parameters, the
same module chain and the same DSP. The plugin is a chain of lo-fi modules -
drift, noise, wobble, distortion, saturation, digital, space, magnetic/codec
and echo - followed by master EQ, noise post, compressor, clip, width and
output gain.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, ranges, defaults, choices | `Source/PluginProcessor.cpp` `createParameterLayout()`, `Source/Ids.h` | Re-expressed in `params.json` (121 parameters, plus 22 preamp controls from Vocal Prep) |
| Module chain and process order | `Source/PluginProcessor.cpp` `processBlock()` | Mirrored in `src/OverlayLoFiPlugin.h` |
| `LoFiDsp.h` (walkers, crackle, dropout, predelay, shaping) | `Source/LoFiDsp.h` | Copied to `src/dsp/LoFiDsp.h` |
| `fx::Biquad` / `BiquadCoeffs` | Overlay shared fx | `src/dsp/Biquad.h` (same RBJ coefficients) |
| `fx::Lfo` | Overlay shared fx | `src/dsp/Lfo.h` |
| `fx::ModDelay` (`juce::dsp::DelayLine`) | Overlay shared fx | `src/dsp/ModDelay.h`, JUCE-free |
| `juce::Reverb` | JUCE | `src/dsp/Reverb.h`, Freeverb-style stereo reverb |
| `juce::dsp::FFT` in the spectral freeze | JUCE | `src/dsp/Fft.h` (radix-2 complex FFT) + rewritten `src/codec/SpectralFreeze.h` |
| shine MP3 encoder + minimp3 decoder | `Source/codec/**` | Copied to `src/codec/**`; the shine C sources build as C |
| Opus-style PLC model | `Source/codec/OpusPlcModel.h` | Copied to `src/codec/OpusPlcModel.h` |
| `vst-unified` layer (`uniMix`, `uniOversample`, `uniAutogain`) | Workspace copy | Dropped: OPK owns the standard layer |
| Web editor (`OverlayUI` React app) | `Source/PluginEditor.cpp` | Reconstructed as `surface.json` |
| State | `Source/PluginProcessor.cpp` APVTS XML | Replaced by OPK's versioned CRC chunk |

## Signal path

```
input -> width in -> drift -> noise -> wobble -> distort -> circuit sat ->
digital -> space -> magnetic / codec -> echo -> master EQ -> noise post ->
compressor -> clip -> width -> output gain -> output
```

The module chain is the original's default order, fixed. Each module has an
enable switch, a mix and its own set of shape controls (for example the codec
section exposes bitrate, quality, dropouts, formant, smear, gate and jitter,
and the echo section time/sync/division/feedback/tone/width/duck/mod/ping-pong).

`codec_disorder` is registered but does not affect the sound - the original
reads it and never uses it either.

## Preamp (2026-12-15)

The full mic preamp from Vocal Prep runs at the top of the chain, after input gain:
ten circuit models, drive, 2nd/3rd harmonics, transformer + hysteresis, the 610
tone stack, the 1073 EQ, low shelf, auto gain, pad/phase and output. The DSP is a
verbatim copy under `src/preamp/` (4x oversampled). The stage reports a constant
38-sample latency and a bypass ring keeps the dry path aligned when `pre_on` is off.

## Parameters

143 parameters, all lowercase OPK IDs, grouped as Drift, Noise, Wobble,
Distortion, Saturation, Digital, Space, Magnetic, Codec, Echo, Master and
Preamp. Ranges, defaults and choice indices match the JUCE plugin; the 22
preamp controls come from Vocal Prep.

## UI

`surface.json` exposes every parameter in the shared OPK React UI. The plugin
publishes a stereo `opk::Scope`, so the shared waveform/spectrum/stereo widgets
work in place of the bespoke FFT analyser display.

## Tests

`src/OverlayLoFiPluginTests.cpp`, ten Catch2 cases: finite/audible stereo
render, determinism across instances, neutral-settings passthrough (delayed by
the reported preamp latency), parameter extremes, the real MP3 encode/decode
path, state round-trip, preamp parameter ids, preamp render, preamp bypass with
constant latency, and measured-vs-reported latency for all ten preamp models.

## Deviations

- The reorderable module chain is fixed to the original's default order; the
  original persists a user order in its state, which OPK v1 does not.
- The `vst-unified` layer is dropped (OPK owns the standard layer).
- User noise-sample upload is not ported: `noise_type = Sample` is silent,
  because the original loads a WAV from the editor and OPK would need a file
  action plus a lock-free sample snapshot.
- Factory presets (`Source/Presets.cpp`) are not ported.
- The bespoke FFT analyser is replaced by `opk::Scope`.
- The WebView editor is replaced by the declarative OPK surface.
- IDs are OPK's lowercase schema, so automation from the JUCE build does not
  map automatically.

## Validation

- VST3 SDK validator: 47 tests passed, 0 failed.
- pluginval strictness 5 (GUI included): SUCCESS; strictness 10: SUCCESS.
- Catch2 suite: 10 cases / 547 assertions, pass (recorded in the plugin README
  and reproduced with `opk_overlay_lo_fi_tests.exe` on 2026-12-15).
