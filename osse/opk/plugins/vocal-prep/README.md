# Vocal Prep

OPK port of the JUCE plugin `E:\VST PLUGINS\VocalPrep`. No JUCE code remains.

**Status: complete** - every parameter, the full DSP chain and the complete UI
surface are ported. The 44-parameter host surface, the 20 factory programs, the
spectral denoiser, the oversampled preamp and the linked vocal rider all run on
`opk::Plugin`.

Vocal Prep is the first stage of a vocal chain: gain staging -> filtering ->
noise reduction -> mic preamp -> vocal riding.

## Signal path

```
input trim / auto stage -> HPF -> 3 bells -> LPF -> spectral NR ->
mic preamp (4x oversampled) -> linked vocal rider (10 ms lookahead) ->
output trim
```

## What was ported

| JUCE plugin | OPK port |
|---|---|
| APVTS layout, 44 parameters | `params.json` -> `opk_params.generated.h` (lowercase OPK IDs, same ranges/defaults/choices) |
| `PluginProcessor::processBlock` (gain staging, meters, rider linking, lookahead delay) | `src/VocalPrepPlugin.h` `process()` on `opk::Plugin` |
| `Dsp/Biquad.*`, `Dsp/Smoother.h`, `Dsp/Rider.*`, `Dsp/SpectrumTap.*` | Copied verbatim to `src/dsp/` - already JUCE-free |
| `Dsp/Preamp.*` | Re-expressed JUCE-free in `src/dsp/Preamp.*`; `juce::dsp::Oversampling` replaced by the fleet's halfband FIR oversampler (`src/dsp/Halfband.h`, adopted from `dyneq::HalfbandStage`) |
| `Dsp/NoiseReducer.*` | Same wrapper, linked against the pinned `libspecbleach` v0.4.2 copy under `src/specbleach/` |
| State (APVTS XML + program index) | OPK's versioned CRC chunk via `saveState`/`loadState`, plus the program index |
| Web editor (`vocalprep.tsx`, 980x820) | `surface.json` -> shared OPK React UI: six pages covering all 44 parameters, six meters, scope, spectrum and response |
| 20 host programs | `numPrograms`/`programName`/`setProgram` with the exact preset tables |

## Parameters

44 parameters, identical ranges/defaults/choices to the JUCE build (see
`docs/generated/vocal-prep-params.md`):

- Gain staging: `gain`, `pad` (+20 dB), `in_auto`, `stage_target`, `out_trim`.
- Rider: `ride`, `target`, `attack`, `release`, `ride_mode`, `ride_amount`,
  `ride_range`, `ride_detector`.
- Filter: `hpf_on/freq/slope`, `lpf_on/freq/slope`, and three bells
  (`lo_*`, `mid_*`, `hi_*` with freq/gain/Q).
- Noise reduction: `nr`, `amount`, `floor`.
- Preamp: `pre_model`, `pre_trafo`, `pre_hyst`, `pre_h2`, `pre_h3`, `pre_out`,
  `pre_auto`, `pre_pad`, `pre_phase`, `pre_gain`, `pre_char`, `pre_low_freq`,
  `pre_low_gain`.

## Latency

`latencySamples()` = denoiser STFT latency (512) + preamp oversampling latency
(38) + rider lookahead (10 ms). At 48 kHz that is 1030 samples (~21.5 ms). The
delay is fixed topology: the denoiser always runs (even when disabled) and the
lookahead applies whether or not the rider is enabled, so toggling either never
moves host PDC.

## Meters and visualisers

`in.l`, `in.r`, `out.l`, `out.r` (60 ms peak decay), `ride_gain` (dB),
`stage_level` (dBFS) and `noise_floor` (dB, from the SpectrumTap minimum
tracker near the loudest band) are published through `opk::MeterRegistry`.
The output is written to `opk::Scope` (waveform and spectrum widgets) and the
EQ magnitude response to `opk::ResponseCurve`.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_vocal-prep opk_vocal_prep_tests
.\build\msvc-debug\plugins\vocal-prep\opk_vocal_prep_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Vocal Prep.vst3`.

## Validation

- pluginval strictness 5 (Debug, in-process, GUI): pass.
- Catch2 suite: 29 cases, 495 assertions, pass (run twice).

## Deviations

- **UI transport**: the custom ChordStudio React screens (chain cards, big
  interactive stage screens, knob rail) are replaced by the declarative OPK
  surface. The OPK `scope` widget shows the output waveform (the original had
  separate input and output scopes); the shared spectrum widget derives its
  display from the scope instead of the 32-band `SpectrumTap`; the 96-block
  ride/input history has no OPK widget. `SpectrumTap` still runs and its noise
  floor is published as a meter.
- **NoiseReducer tuning**: the pinned engine's defaults attenuate the vocal
  itself while leaving stationary noise nearly untouched. The wrapper now uses
  the Martin minimum-statistics estimator and leaves the tonal reducer neutral.
  Measured on the original probe (500 Hz sine + uniform noise): residual
  0.067 -> 0.025 RMS with the sine preserved. See `specs/vocal-prep.md`.
- **`pre_char` mapping**: the JUCE processor passes the 0..100 percent into
  `Preamp::setChar()`, which clamps to 0..1, so any value >= 1 produces the
  maximum drive. Preserved for behavioural fidelity.
- **Skew**: `skew` values are carried in `params.json` (JUCE
  `setSkewForCentre` equivalents) but the current OPK UI does not consume them,
  so frequency knobs are linear in the UI.

## Licensing

- `src/specbleach` is libspecbleach (LGPL 2.1, (c) Luciano Dato), pinned at tag
  `v0.4.2` and linked statically; its source is provided in-tree.
