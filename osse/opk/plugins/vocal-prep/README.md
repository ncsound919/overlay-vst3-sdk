# Vocal Prep

OPK port of the JUCE plugin `E:\VST PLUGINS\VocalPrep-vox`. No JUCE code
remains.

**Status: 1.0.0-beta** - the full Vox surface is ported: 147 parameters (the
original 68 with the filter upgraded to an eight-band EQ and a dual SuperComp
compressor stage), 23 factory programs, the spectral denoiser, the mic-model
front end, the resonance analyzer/suppressor (adaptive + static), the Smart
decision engine and the oversampled preamp with the 610 tone stack and 1073 EQ.

Vocal Prep is the first stage of a vocal chain: mic modeling -> mic preamp ->
filtering -> noise reduction -> gain staging -> resonance suppression ->
vocal riding. Smart sits above the chain as the analyze-and-set layer.

## Signal path

```
mic model (FIR delay always paid) -> mic preamp (4x oversampled) ->
eight-band EQ -> spectral NR -> input trim / auto stage ->
resonance analyzer -> 12-band suppressor -> linked vocal rider (10 ms
lookahead) -> dual compressor (A -> B) -> output trim
```

The trim detector still measures the raw input, but the gain is applied after
the front end and the cleanup, so the stage feeds the back half of the chain.

## What was ported

| JUCE plugin | OPK port |
|---|---|
| APVTS layout (147 parameters after the EQ and compressor upgrades) | `params.json` -> `opk_params.generated.h` (lowercase OPK IDs, same ranges/defaults/choices/skews) |
| `PluginProcessor::processBlock` | `src/VocalPrepPlugin.h` `process()` on `opk::Plugin` |
| `Dsp/Biquad.*`, `Dsp/Smoother.h`, `Dsp/Rider.*`, `Dsp/SpectrumTap.*` | Copied verbatim to `src/dsp/` - already JUCE-free |
| `Dsp/Preamp.*` | Re-expressed JUCE-free in `src/dsp/Preamp.*`; `juce::dsp::Oversampling` replaced by the fleet's halfband FIR oversampler (`src/dsp/Halfband.h`); the 6 Gearbase circuit models, 610 tone stack and 1073 EQ are ported with `src/dsp/mpm/`, `src/dsp/gearbase/AnalogCore.hpp` and `src/dsp/MpmModel.*` |
| `Dsp/Modeling/MicModel.*` | Copied to `src/dsp/Modeling/` (JUCE-free; 12 measured profiles, directional FIR, proximity) |
| `Dsp/Analyzer.*`, `Dsp/ResonanceDetector.*`, `Dsp/ResonanceSuppressor.*`, `Dsp/StaticResonance.*`, `Dsp/SmartEngine.*`, `Dsp/SmartSnapshotBuffer.h` | Copied verbatim to `src/dsp/` |
| `Dsp/NoiseReducer.*` | Same wrapper, linked against the pinned `libspecbleach` v0.4.2 copy under `src/specbleach/` |
| State (APVTS XML + program index) | OPK's versioned CRC chunk via `saveState`/`loadState`, plus the program index, held resonance bands and the Smart resonance-auto flag |
| Web editor (`vocalprep.tsx`, 980x820) | `opk-ui/src/plugins/VocalPrepView.tsx` in the shared OPK UI: header preset browser, Smart-first chain cards, one large stage screen (Sphere-class mic section, hardware preamp faceplate, detailed visualizers) and a contextual control rail; `surface.json` stays as the declarative lab/design-mode surface |
| 23 host programs | `numPrograms`/`programName`/`setProgram` with the exact preset tables |

## Parameters

147 parameters: the ported Vox set with the three-bell filter replaced by an
eight-band EQ and a dual SuperComp compressor added as the final stage (see
`opk/docs/generated/vocal-prep-params.md`).

- Gain staging: `gain`, `pad` (+20 dB), `in_auto`, `stage_target`, `out_trim`.
- Rider: `ride`, `target`, `attack`, `release`, `ride_mode`, `ride_amount`,
  `ride_range`, `ride_detector`, `ride_auto`.
- EQ: eight bands, each `eqN_on/type/freq/gain/q` plus per-band dynamics
  `eqN_dyn_on/thresh/ratio/range` (N = 1..8). Types: Bell, Low/High Shelf,
  Low/High Cut (12 or 24 dB/oct) and Notch. `eq_hw_mode` selects the
  Modern/Pultec/1073/SSL/API control laws (see below).
- Noise reduction: `nr`, `amount`, `floor`, `nr_auto`.
- Mic model: `mic_on`, `mic_profile`, `mic_pattern`, `mic_dist`, plus the
  split-band de-esser `mic_deess_freq`, `mic_deess_amt`, `mic_deess_q`.
- Preamp: `pre_model` (10 circuits), `pre_trafo`, `pre_hyst`, `pre_h2`,
  `pre_h3`, `pre_out`, `pre_auto`, `pre_pad`, `pre_phase`, `pre_gain`,
  `pre_char`, `pre_low_freq`, `pre_low_gain`, `pre_tone_lo_f/g`,
  `pre_tone_hi_f/g`, `pre_eq_lo_g`, `pre_eq_mid_f/g`, `pre_eq_hi_g`.
- Resonance: `res_on`, `res_mode`, `res_depth`, `res_sens`, `res_sharp`,
  `res_speed`, `res_mix`, `res_lo`, `res_hi`.
- Dual compressor: `comp1_*` and `comp2_*` (on, model, threshold, ratio,
  attack, release, knee, makeup, mix), ten SuperComp circuit models each.
- Smart: `smart`.

## Hardware EQ modes

`eq_hw_mode` re-maps the eight bands onto the control laws of four classic
units while keeping the modern 8-band layout. The mapping is behavioural
(switch detents, gain ranges, Q laws), not a circuit solver; the nonlinear
stages of the originals are not modelled. Details and sources:
[`docs/EQ-HARDWARE-MODES.md`](docs/EQ-HARDWARE-MODES.md).

| Mode | Frequency points | Gain | Q |
|---|---|---|---|
| Modern | continuous | continuous | user |
| Pultec EQP-1A | 20/30/60/100 Hz, 3–16 kHz (+20 kHz atten) | 13.5 dB low boost, 18 dB high boost, 17.5/16 dB cut | user bandwidth 0.4–3, broad shelves |
| Neve 1073 | 35/50/60/80/110/160/220/300 Hz, 360 Hz–7.2 kHz, 12 kHz | ±16 dB shelf, ±18 dB mid | fixed (1.25 mid, 0.707 shelf) |
| SSL 4000 E | continuous, 30 Hz–16 kHz ranges | ±18 dB | 0.5–4, proportional to gain on bells |
| API 550A | 21 detents (LF/MF/HF) | ±12 dB in 2/4/6/9/12 steps | proportional 0.1–1.2, reciprocal cut |

## OSS-derived aids

- **Noise / resonance**: the Bark mapping, Schroeder spreading and 12 dB masking
  offset follow Supa-Level's `BarkModel` / `MaskingModel`
  (`E:/VST PLUGINS/Supa-Level`, `Source/Dsp`). `MaskingEstimator` folds the
  SpectrumTap bands into 24 Bark bands and its perceptual floor feeds Smart's
  NR decision; `ResonanceDetector` uses the same threshold to avoid treating
  masked bands as resonances.
- **Riding**: the RMS detector is K-weighted with the BS.1770 shelf/high-pass
  design from Supa-Level's `LoudnessMatcher`, so the rider follows perceived
  loudness rather than raw RMS.
- **Mic**: earshot (`D:/assets/earshot-main`, MIT) remains an offline analysis
  reference for mic voicing; its simple `dsp.mic` colour model is not a better
  runtime model than the measured dual-capsule `MicModel`, so nothing is
  vendored for it.
- open-jev is a text decision model and has no audio role.

## Latency

`latencySamples()` = denoiser STFT latency + preamp oversampling latency +
rider lookahead (10 ms) + dual-compressor latency. The mic model's 512-tap
minimum-phase FIR adds no bulk delay, and the delay is fixed topology: the
denoiser, mic FIR and lookahead always run, the preamp bank is
latency-compensated, and the compressor runs with no oversampling and no
lookahead (0 samples by design), so toggling a stage never moves host PDC.
Measured against a host that compensates the reported value, the residual is
-12 samples at 48 kHz (sub-millisecond).

## Parameter smoothing

Audible controls that can move under automation are smoothed on the audio
thread with fixed-size state: no allocation, lock or blocking call in the
callback.

- **Preamp**: PRE GAIN, Drive, 2nd/3rd harmonics, output trim and the auto-gain
  makeup are one-pole smoothed (2-120 ms). The pad/phase input trim and the
  transformer drive are smoothed as well, and the core path follows the
  smoothed transformer amount, so toggling PAD, PHASE or TRANSFORMER does not
  step the signal. The base-rate coupling, tone-stack and 1073 filters ramp
  their coefficients over 5 ms once the filter has run (the first design after
  a reset applies immediately, when there is no state to protect).
- **Eight-band EQ**: bell/shelf bands run on magnitude-matched biquads with
  5 ms coefficient ramps; cuts and notch ramp their TPT-SVF coefficients over
  the same window; turning a band on/off (or changing its shape) resets the
  state and fades the new response in from dry over 5 ms. A static gain band at
  0 dB is still an exact identity and is skipped.
- **Rider**: toggling Ride crossfades between the held rider gain and unity.
- **Dual compressor**: threshold/ratio/knee ramp at block rate, and stage
  bypass is a mix crossfade through each model's own smoothed mix (which blends
  the model's latency-compensated dry path), so on/off never steps the gain
  reduction or makeup.

Structural switches are deliberately not crossfaded: the preamp circuit model
(state reset, then the new model's filters ramp in), mic profile/enable,
noise-reducer enable (the denoiser always runs to keep its latency), de-esser
frequency/Q (TPT SVF is modulation-safe and the gain path has its own
ballistics) and compressor model choice.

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

- pluginval 2.0.0 strictness 5 (GUI tests) and 10, `--rtcheck enabled`,
  44.1/48/88.2/96/192 kHz, blocks 16-2048, repeat 2: pass (2026-12-14, again
  2026-12-15 after the state/RT fixes, and 2026-12-16 after optimization
  round 2; strictness 10 + rtcheck re-run 2026-12-16 after parameter
  smoothing, 48 kHz). Validator 47/47 tests pass; VST3 adapter suite 16 cases
  / 383 assertions pass.
- Catch2 suite: 56 cases, 2162 assertions, pass.
- Bundle checks: x64, moduleinfo 1.0.0, no non-system imports; dynamic MSVC
  runtime (the Microsoft Visual C++ 2015-2022 Redistributable is required on
  the target machine); unsigned (release-policy waiver).

## Linux profiling and sanitizers (Kaggle)

`kaggle/profile/` builds the plugin on Linux (opk_core + vocal-prep DSP +
Catch2, no VST3 adapter) and runs it on Kaggle compute:

- **kernel** `djoochie/vocalprep-profile`, **dataset** `djoochie/vocalprep-profile-source`
- Catch2 suite, CPU benchmarks, Callgrind profile of the render driver,
  Address+UndefinedBehaviorSanitizer and RealtimeSanitizer.
- latest run (clang 18, 2026-12-16): suite pass, ASan+UBSan pass, RTSan pass.
  Render driver 9.9x realtime in the latest run (Kaggle machines vary ~20%).
  ThreadSanitizer is skipped: the container blocks its ASLR re-exec
  (`personality()`) and `/proc/sys` is read-only.
- the Callgrind profile drove three optimization rounds: sliding-window median
  in `src/specbleach/.../tonal_detector.c` (recently rewritten again as a
  bounded second binary search plus `memmove` shifts), mirrored-history
  halfband in `src/dsp/Halfband.h`, plus cached dB/energy buffers, log2-domain
  conversions in the spectral/denoiser path, an interpolation cache in masking
  veto, merged median-window remove/insert, rational tanh in the preamp,
  precomputed rider targets, register-held biquad state and a settled-value
  fast path in `Smoother`. Program instructions went 1.747B -> 0.916B
  (-47.6%) and render 3.79x -> 9.94x realtime (150-block Callgrind profile
  915,551,536 Ir; 2000-block render 2.146 s). Compare instruction counts
  across runs, not wall-clock.
- two round-3 candidates were measured and rejected on evidence, and are not
  in the tree: a degree-6/8 polynomial `exp2f`/`log2f` pair inlined at the
  masking call sites (glibc's float `exp2f`/`log2f` cost ~39/~87 Ir per call,
  so the polynomial plus range reduction and edge-case guards cost more than
  the call it replaced: log2 -53M libm but +67M inline, exp2 -56M but +96M),
  and SSE2 lane-shuffled halfband dot products (+6.4M Ir, the unaligned loads
  and shuffles ate the multiply savings).

The same harness is the plugin's Linux build: it also surfaced the
portability fixes in `ResonanceDetector.h`, `BjtStage.h` and the test's
`std::fabsf` uses.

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
  titles (e.g. `output_trim_db`, `auto_gain`). The audit toolkit's
  `param-verify` render probe looks for `output` and therefore reports a
  missing write; `output` is not a parameter, and `output_db` is the *preamp*
  output, not the plugin output. A direct render with `output_trim_db=12`
  applies the write (measured +12 dB).
- **AnalogCore revision**: `src/dsp/gearbase/AnalogCore.hpp` is the revision the
  Vox beta was tuned against (SHA-256 `BC7384...`), not OPK's pinned
  `third_party/analog` copy.

## Licensing

See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) for the full notices.

- First-party (this product): the Vocal Prep DSP/UI, OPK integration, `mpm`,
  `supercomp`, `Svf.h` and `MatchedBiquad.h` - original works, no third-party
  obligations.
- `src/dsp/gearbase/AnalogCore.hpp` is Gearbase ISC.
- `src/specbleach` is libspecbleach (LGPL 2.1, (c) Luciano Dato), pinned at tag
  `v0.4.2`, linked statically; its source is provided in-tree. Binary
  distributions carry the LGPL text and satisfy section 6a/6c (object-code kit
  or written offer) - see `THIRD_PARTY_NOTICES.md`.
- The VST3 SDK is Steinberg MIT.
