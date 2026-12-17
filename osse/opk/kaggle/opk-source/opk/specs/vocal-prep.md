# Spec: Vocal Prep port

OPK plugin `plugins/vocal-prep`, ported from the JUCE plugin at
`E:\VST PLUGINS\VocalPrep-vox`.

## Goal

Move Vocal Prep off JUCE onto `opk::Plugin` with the same parameters, the same
DSP and the same user-facing controls. It is a vocal-channel preparation
processor: stage the level, shape the spectrum, denoise, model the mic,
colour through a mic preamp, suppress resonances and ride the result to a
target.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, ranges, defaults, choices | `Source/PluginProcessor.cpp` `makeLayout()` | Re-expressed in `params.json` (68 parameters) |
| Process loop (staging, meters, rider linking, lookahead) | `Source/PluginProcessor.cpp` `processBlock()` | Mirrored in `src/VocalPrepPlugin.h` |
| Biquad, Smoother, Rider, SpectrumTap | `Source/Dsp/*.{h,cpp}` | Copied verbatim to `src/dsp/` (already JUCE-free) |
| Preamp | `Source/Dsp/Preamp.*` | Re-expressed JUCE-free; `juce::dsp::Oversampling` replaced by the fleet halfband oversampler; the 610 tone stack, 1073 EQ and six Gearbase models ported with `src/dsp/mpm`, `src/dsp/gearbase` and `src/dsp/MpmModel` |
| Mic model | `Source/Dsp/Modeling/MicModel.*` | Copied to `src/dsp/Modeling/` |
| Analyzer, resonance detector/suppressor, static resonance, Smart engine | `Source/Dsp/{Analyzer,ResonanceDetector,ResonanceSuppressor,StaticResonance,SmartEngine}.*`, `SmartSnapshotBuffer.h` | Copied verbatim to `src/dsp/` |
| Denoiser engine | `libspecbleach` v0.4.2 (FetchContent in the JUCE build) | Pinned copy under `src/specbleach/` |
| State | APVTS XML + `program` attribute + `vocalprep` child | OPK versioned CRC chunk + program index + held bands + Smart resonance-auto flag |
| UI | `Source/PluginEditor.cpp`, shared `vocalprep.tsx` | Reconstructed as `surface.json` (eight pages) |
| 23 programs | `Source/PluginProcessor.cpp` preset tables | Same tables on the OPK program API |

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
4. **Mic modeling** - dual-capsule pressure/gradient blend, measured
   directional FIR, distance-dependent proximity and one of 20 measured
   voicing profiles. The FIR delay is always paid.
5. **Mic preamp** - model coupling HP, pad/phase trim, smoothed pre-gain,
   model saturation, 2nd/3rd harmonic injection, transformer flux +
   Jiles-Atherton-style hysteresis, DC blocker, model bandwidth LP, leakage
   roll-off, low shelf, auto-gain makeup and output trim. The non-linear core
   runs 4x oversampled through Kaiser halfband FIR stages. Models 4-9 run in
   the Gearbase circuit bank; 610 and 1073 add their tone stacks at the base
   rate.
6. **Resonance suppression** - a 2048-point analyzer on the post-preamp
   signal, a hysteresis-tracked detector on a 1/12-octave grid and a 12-band
   adaptive peaking suppressor, or the static analyze/apply held-band set.
   Zero latency.
7. **Vocal rider** - one linked gain driven by the loudest channel with peak
   or RMS detection, attack/release ballistics, direction, amount and range;
   the audio is delayed by a 10 ms lookahead that is part of the fixed
   topology.

Latency = denoiser STFT latency + mic FIR delay (64) + preamp oversampling
latency + 10 ms lookahead; fixed across every stage toggle.

## Parameters

68 parameters (see `docs/generated/vocal-prep-params.md`). IDs are lowercase
OPK IDs; the generated table is the source of truth for ranges and defaults.

## Smart

`smart` is a policy layer over the existing stages: on the rising edge it arms
`in_auto`, `nr_auto`, `ride_auto` and `res_on`/Adaptive; every 2 s it
re-evaluates the analyzer snapshot and writes `gain`, `amount`, `res_depth`
and `target` with a 3 dB deadband, a band-set check and a silence hold. A
user/host write to an owned parameter releases its auto.

## UI

`VocalPrepView.tsx` in the shared OPK UI: a header preset browser, eight
signal-flow chain cards with Smart first (Analyze / Re-smart and the autos are
one click away), and one large stage screen per card. The mic screen is a
Sphere-class section (polar pattern, capsule gradient, measured profile,
distance and proximity readouts), the preamp screen is a hardware faceplate
(model chips, input/colour/610/1073/output sections, VU needle and transfer
curve), and the scope/spectrum/response visualizers have a detailed mode. The
contextual rail holds every remaining parameter of the stage, so all 68
parameters are reachable. `surface.json` remains the declarative lab surface.

## Tests

`src/VocalPrepPluginTests.cpp`:

- The original headless suite re-expressed: biquad/shelf response, rider
  ballistics/options/silence hold, preamp saturation/models/bandwidth/
  oversampling/harmonics/transformer/hysteresis/auto gain/output trim, pad
  under auto gain, HPF/LPF cascades, chain latency, neutral identity and
  spectral purity, spectrum/scope, noise reduction, preset coverage and
  stability, stereo-linked rider, sample-rate robustness, rider onset and
  meter timing.
- OPK additions: parameter-surface invariants, render determinism, extreme
  values, mono processing, latency stability, state round-trip and truncated
  state rejection.
- Vox additions: analyzer levels/resonance detection, suppressor band cut,
  mic profile colouring with fixed latency, resonance in the chain, and the
  Smart one-shot / release / off behaviour.

## Deviations

- The WebView editor is a plugin-specific React view on the shared OPK design
  system instead of the generic declarative page grid (which stays available as
  the lab surface).
- Smart runs on the audio thread (OPK has no timer): decisions write the
  plugin's local parameter targets, which the OPK UI reads; host automation
  lanes are not notified of engine writes.
- `NoiseReducer` uses the Martin estimator and a neutral tonal reducer.
- `pre_char` is passed as 0..100 into `setChar()` (clamped to 0..1 inside).
- `skew` metadata is generated but not yet consumed by the OPK UI.
- `AnalogCore.hpp` is the Vox beta revision, not OPK's pinned copy.
