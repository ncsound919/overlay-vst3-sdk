# Vocal Prep

OPK port of the JUCE plugin `E:\VST PLUGINS\VocalPrep-vox`. No JUCE code
remains.

**Status: 1.0.0-beta** - the full Vox surface is ported: 68 parameters, 23
factory programs, the spectral denoiser, the mic-model front end, the
resonance analyzer/suppressor (adaptive + static), the Smart decision engine
and the oversampled preamp with the 610 tone stack and 1073 EQ.

Vocal Prep is the first stage of a vocal chain: mic modeling -> mic preamp ->
filtering -> noise reduction -> gain staging -> resonance suppression ->
vocal riding. Smart sits above the chain as the analyze-and-set layer.

## Signal path

```
mic model (FIR delay always paid) -> mic preamp (4x oversampled) ->
HPF -> 3 bells -> LPF -> spectral NR -> input trim / auto stage ->
resonance analyzer -> 12-band suppressor -> linked vocal rider (10 ms
lookahead) -> output trim
```

The trim detector still measures the raw input, but the gain is applied after
the front end and the cleanup, so the stage feeds the back half of the chain.

## What was ported

| JUCE plugin | OPK port |
|---|---|
| APVTS layout, 68 parameters | `params.json` -> `opk_params.generated.h` (lowercase OPK IDs, same ranges/defaults/choices/skews) |
| `PluginProcessor::processBlock` | `src/VocalPrepPlugin.h` `process()` on `opk::Plugin` |
| `Dsp/Biquad.*`, `Dsp/Smoother.h`, `Dsp/Rider.*`, `Dsp/SpectrumTap.*` | Copied verbatim to `src/dsp/` - already JUCE-free |
| `Dsp/Preamp.*` | Re-expressed JUCE-free in `src/dsp/Preamp.*`; `juce::dsp::Oversampling` replaced by the fleet's halfband FIR oversampler (`src/dsp/Halfband.h`); the 6 Gearbase circuit models, 610 tone stack and 1073 EQ are ported with `src/dsp/mpm/`, `src/dsp/gearbase/AnalogCore.hpp` and `src/dsp/MpmModel.*` |
| `Dsp/Modeling/MicModel.*` | Copied to `src/dsp/Modeling/` (JUCE-free; 20 measured profiles, directional FIR, proximity) |
| `Dsp/Analyzer.*`, `Dsp/ResonanceDetector.*`, `Dsp/ResonanceSuppressor.*`, `Dsp/StaticResonance.*`, `Dsp/SmartEngine.*`, `Dsp/SmartSnapshotBuffer.h` | Copied verbatim to `src/dsp/` |
| `Dsp/NoiseReducer.*` | Same wrapper, linked against the pinned `libspecbleach` v0.4.2 copy under `src/specbleach/` |
| State (APVTS XML + program index) | OPK's versioned CRC chunk via `saveState`/`loadState`, plus the program index, held resonance bands and the Smart resonance-auto flag |
| Web editor (`vocalprep.tsx`, 980x820) | `opk-ui/src/plugins/VocalPrepView.tsx` in the shared OPK UI: header preset browser, Smart-first chain cards, one large stage screen (Sphere-class mic section, hardware preamp faceplate, detailed visualizers) and a contextual control rail; `surface.json` stays as the declarative lab/design-mode surface |
| 23 host programs | `numPrograms`/`programName`/`setProgram` with the exact preset tables |

## Parameters

68 parameters, identical ranges/defaults/choices to the JUCE build (see
`docs/generated/vocal-prep-params.md`).

- Gain staging: `gain`, `pad` (+20 dB), `in_auto`, `stage_target`, `out_trim`.
- Rider: `ride`, `target`, `attack`, `release`, `ride_mode`, `ride_amount`,
  `ride_range`, `ride_detector`, `ride_auto`.
- Filter: `hpf_on/freq/slope`, `lpf_on/freq/slope`, and three bells
  (`lo_*`, `mid_*`, `hi_*` with freq/gain/Q).
- Noise reduction: `nr`, `amount`, `floor`, `nr_auto`.
- Mic model: `mic_on`, `mic_profile`, `mic_pattern`, `mic_dist`.
- Preamp: `pre_model` (10 circuits), `pre_trafo`, `pre_hyst`, `pre_h2`,
  `pre_h3`, `pre_out`, `pre_auto`, `pre_pad`, `pre_phase`, `pre_gain`,
  `pre_char`, `pre_low_freq`, `pre_low_gain`, `pre_tone_lo_f/g`,
  `pre_tone_hi_f/g`, `pre_eq_lo_g`, `pre_eq_mid_f/g`, `pre_eq_hi_g`.
- Resonance: `res_on`, `res_mode`, `res_depth`, `res_sens`, `res_sharp`,
  `res_speed`, `res_mix`, `res_lo`, `res_hi`.
- Smart: `smart`.

## Latency

`latencySamples()` = denoiser STFT latency + mic-model FIR delay (64) +
preamp oversampling latency + rider lookahead (10 ms). The delay is fixed
topology: the denoiser, mic FIR and lookahead always run and the preamp bank
is latency-compensated, so toggling a stage never moves host PDC.

## Smart

`smart` is off by default and adds no DSP: it is a policy layer over the
existing stages. Turning it on arms `in_auto`, `nr_auto`, `ride_auto` and
`ResOn`/Adaptive, and the engine re-evaluates the take every 2 s from the
analyzer snapshot, writing only `gain`, `amount`, `res_depth` and `target`
with a 3 dB deadband, a band-set check and a silence hold. A user/host write
to an owned parameter releases its auto; Smart off stops every auto and keeps
the decided values as manual settings.

## Meters and visualisers

`in.l`, `in.r`, `out.l`, `out.r` (60 ms peak decay), `ride_gain` (dB),
`stage_level` (dBFS), `noise_floor`, `res_reduction` (dB) and `res_bands`
(from `MeterRegistry`). The output is written to `opk::Scope` (waveform and
spectrum widgets) and the EQ magnitude response to `opk::ResponseCurve`.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release --target opk_vocal-prep opk_vocal_prep_tests
.\build\msvc-release\plugins\vocal-prep\opk_vocal_prep_tests.exe
```

The VST3 bundle lands in `build/msvc-release/VST3/Release/Vocal Prep.vst3`.

## Validation

- pluginval 2.0.0 strictness 5 (22/22) and 10 (32/32), GUI tests and
  `--rtcheck enabled`, 44.1/48/96 kHz, blocks 16-2048: pass (2026-12-14).
- Catch2 suite: 36 cases, 790 assertions, pass.
- Bundle checks: x64, moduleinfo 1.0.0, static CRT, no non-system imports;
  unsigned (release-policy waiver).

## Deviations

- **UI transport**: the editor is a plugin-specific React view
  (`VocalPrepView.tsx`) on the shared OPK design system, not the generic page
  grid. Smart leads the strip; a header preset browser steps the host programs;
  the mic screen shows the live polar pattern, capsule blend, distance and
  proximity; the preamp screen is a hardware faceplate with model chips, a VU
  needle, the transfer curve and the 610/1073 sections; the shared scope,
  spectrum and response visualizers gained a detailed mode. The OPK `scope`
  widget shows the output waveform (the original had separate input and output
  scopes); the ride trace is kept client-side from the `ride_gain` meter.
  `SpectrumTap` still runs and its noise floor is published as a meter.
- **Smart transport**: OPK has no message-thread timer, so `SmartEngine`
  runs on the audio thread (cadence, deadband and silence hold are inside the
  engine). Parameter moves are written to the plugin's local targets, which
  the OPK UI reads; a host automation lane is not notified of engine writes.
  The one-shot and release logic match the JUCE processor.
- **NoiseReducer tuning**: the pinned engine's defaults attenuate the vocal
  itself while leaving stationary noise nearly untouched. The wrapper uses
  the Martin minimum-statistics estimator and a neutral tonal reducer.
- **`pre_char` mapping**: the 0..100 percent is passed into `setChar()`,
  which clamps to 0..1, exactly like the original.
- **Skew**: `skew` values are carried in `params.json` but the current OPK UI
  does not consume them, so frequency knobs are linear in the UI.
- **Host parameter names**: the VST3 adapter exposes slugified `name_unit`
  titles (e.g. `output_db`, `hp_freq_hz`). The audit toolkit's `param-verify`
  render probe looks for `output` and therefore reports a missing write; a
  direct render with `output_db=12` applies all three writes, and the Catch2
  case "Preamp output trim applies on the OPK parameter surface" verifies the
  +12 dB gain.
- **AnalogCore revision**: `src/dsp/gearbase/AnalogCore.hpp` is the revision the
  Vox beta was tuned against (SHA-256 `BC7384...`), not OPK's pinned
  `third_party/analog` copy.

## Licensing

- `src/mpm` (mic-preamp-modeler) has no upstream license file; do not ship
  without permission (see the Vox `THIRD_PARTY_NOTICES.md`).
- `src/specbleach` is libspecbleach (LGPL 2.1, (c) Luciano Dato), pinned at
  tag `v0.4.2` and linked statically; its source is provided in-tree.
- `src/dsp/gearbase/AnalogCore.hpp` is Gearbase ISC.
