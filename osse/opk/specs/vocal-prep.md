# Spec: Vocal Prep port

OPK plugin `plugins/vocal-prep`, ported from the JUCE plugin at
`E:\VST PLUGINS\VocalPrep`.

## Goal

Move Vocal Prep off JUCE onto `opk::Plugin` with the same parameters, the same
DSP and the same user-facing controls. It is a vocal-channel preparation
processor: stage the level, shape the spectrum, denoise, colour through a mic
preamp model and ride the result to a target.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, ranges, defaults, choices | `Source/PluginProcessor.cpp` `makeLayout()` | Re-expressed in `params.json` |
| Process loop (staging, meters, rider linking, lookahead) | `Source/PluginProcessor.cpp` `processBlock()` | Mirrored in `src/VocalPrepPlugin.h` |
| Biquad, Smoother, Rider, SpectrumTap | `Source/Dsp/*.{h,cpp}` | Copied verbatim to `src/dsp/` (already JUCE-free) |
| Preamp | `Source/Dsp/Preamp.*` | Re-expressed JUCE-free; `juce::dsp::Oversampling` replaced by the fleet halfband oversampler |
| Denoiser engine | `libspecbleach` v0.4.2 (FetchContent in the JUCE build) | Pinned copy under `src/specbleach/` |
| State | APVTS XML + `program` attribute | OPK versioned CRC chunk + program index |
| UI | `Source/PluginEditor.cpp`, shared `vocalprep.tsx` | Reconstructed as `surface.json` |
| 20 programs | `Source/PluginProcessor.cpp` preset tables | Same tables on the OPK program API |

## Engine

Fixed chain, per channel unless noted:

1. **Gain staging** - a 2 ms smoothed input gain from `gain` (+20 dB `pad`) or,
   with `in_auto`, a ~1 s mean-square level trimmed to `stage_target`
   (+/-24 dB, held below -60 dBFS so gaps do not pump). The output trim is a
   second smoothed gain after the rider.
2. **Filtering** - Butterworth HPF/LPF cascades of 1..4 RBJ biquads
   (12/24/36/48 dB/oct) and three RBJ peaking bells, all clamped below
   Nyquist.
3. **Noise reduction** - one libspecbleach instance per channel, low-latency
   512-sample causal frame. `amount` maps to the linear gain floor, `floor` to
   residue whitening; the stage always runs so its latency is constant.
4. **Mic preamp** - model coupling HP, pad/phase trim, smoothed pre-gain,
   model saturation, 2nd/3rd harmonic injection, transformer flux +
   Jiles-Atherton-style hysteresis, DC blocker, model bandwidth LP, leakage
   roll-off, low shelf, auto-gain makeup and output trim. The non-linear core
   runs 4x oversampled through Kaiser halfband FIR stages.
5. **Vocal rider** - one linked gain driven by the loudest channel with peak
   or RMS detection, attack/release ballistics, direction, amount and range;
   the audio is delayed by a 10 ms lookahead that is part of the fixed
   topology.

Latency = 512 (STFT) + 38 (4x halfband) + 10 ms lookahead.

## Parameters

44 parameters (see the plugin README and
`docs/generated/vocal-prep-params.md`). IDs are lowercase OPK IDs; the
`docs/generated` table is the source of truth for ranges and defaults.

## UI

Six pages: Gain (staging, preset selector, output meters), Filter (HPF, three
bells, LPF, response), Noise Reduction (denoiser + spectrum), Preamp (model,
colour, I/O, scope), Rider (all rider controls, movement meters, scope) and
Analysis (scope, spectrum, response).

## Tests

`src/VocalPrepPluginTests.cpp`:

- The original headless suite: biquad and shelf response, rider
  ballistics/options/silence hold, preamp saturation/models/bandwidth/
  oversampling/harmonics/transformer/hysteresis/auto gain/output trim, pad
  under auto gain, HPF/LPF cascades, chain latency, neutral identity and
  spectral purity, spectrum/scope, noise reduction, 20-presets coverage and
  stability, stereo-linked rider, sample-rate robustness, rider onset and
  meter timing.
- Added for OPK: parameter-surface invariants, render determinism, extreme
  values, mono processing, latency stability across Ride toggles and state
  round-trip through the versioned chunk (plus truncated-state rejection).

## Deviations

- The WebView editor is replaced by the declarative OPK surface; the output
  scope replaces the dual input/output scopes and the ride history is not
  transported.
- `NoiseReducer` uses the Martin estimator and a neutral tonal reducer: the
  pinned engine's SPP-MMSE default attenuates the vocal more than the noise.
  Measured residual on the original probe drops from 0.067 to 0.025 RMS while
  the 500 Hz tone is preserved.
- `pre_char` is passed as 0..100 into `setChar()` (clamped 0..1 inside),
  exactly like the original.
- `skew` metadata is generated but not yet consumed by the OPK UI.
