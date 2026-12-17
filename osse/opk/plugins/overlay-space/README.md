# Overlay Space

Split-screen Reverb + Delay, built from the Overlay Reverb and Overlay Delay
engines. One VST3, one parameter surface, two panels: reverb on the left, delay
on the right.

## Signal path

```
input -> Overlay Reverb engine -> Overlay Delay engine -> output
```

The engines run in series (reverb into delay). Each keeps its own dry/wet mix,
so the reverb return feeds the delay and the delay's dry path still carries the
reverb output. Bypass either by setting its mix to zero or switching its engine
controls off.

## Architecture

`OverlaySpacePlugin` is a thin shell:

- `ReverbSection` and `DelaySection` each own one instance of the corresponding
  Overlay plugin (`OverlayReverbPlugin` / `OverlayDelayPlugin`).
- Each section is compiled in its own static library with its own copy of the
  generated parameter header. The copies rename the shared `opk::generated`
  plugin metadata constants (`kReverbPluginName`, `kDelayPluginName`, ...) so
  the two engines never collide at link time.
- The shell's parameter surface is the concatenation of both engines'
  parameters with `rv_` / `dl_` prefixes (`params.json`, 111 parameters, four
  output meters). Every `rv_*` value routes to the reverb, every `dl_*` value
  to the delay; parameter IDs are permanent.
- `uiStateJson()` merges both engines' UI state, so the IR envelope graph and
  the delay echo preview both stay live. `uiAction()` routes the reverb's IR
  chooser and the delay's tap/half/double buttons.
- State is the combined parameter list plus each engine's own versioned chunk
  (so the reverb IR path survives a save/load).
- `src/reverb/` and `src/delay/` hold pinned copies of the source plugins'
  headers and generated parameter headers (with the shared metadata constants
  renamed). The reverb copy also makes the IR rebuild request lock-free
  (atomic flag + condition-variable notify) so IR-shape automation can be
  delivered from the audio thread. Re-sync the copies when the source plugins'
  parameter sets change.

## Space character

Three classic units informed the character controls; only behaviour was
borrowed, no code (all three are closed source):

- **Reverb character / era modes** (VintageVerb-inspired): `rv_character`
  (Vintage, 70s, 80s, Modern, Dirty, Lo-Fi) retunes damping, diffusion,
  modulation depth, tilt and wet saturation. Modern is neutral. `rv_mod_shape`
  (Sine, Random, Chorus) changes the modulation shape; the FDN only adds the
  extra shaped modulation for Random/Chorus so the default sound is unchanged.
- **IR shaping** (Altiverb-inspired): `rv_ir_attack` (raised-cosine fade-in),
  `rv_ir_decay` (temporal envelope trim around the neutral 50 %) and
  `rv_ir_balance` (early/late balance at a 60 ms split) are applied when the
  convolution IR is rebuilt, so the UI envelope graph shows the shaped result.
- **Delay character styles** (EchoBoy-inspired): `dl_char_style` (Clean,
  Studio Tape, Analog, BBD, Digital, Tube, Telephone, Dirty) colours the wet
  repeats and scales wow/flutter; `dl_tweak1` / `dl_tweak2` change what each
  style's two tweak controls do (drive, tone, bit depth ...).
- **Delay modulation matrix** (Timeless-inspired, compact): two LFOs
  (`dl_lfo1_*`, `dl_lfo2_*`: rate and Sine/Triangle/Saw/Square/Random shape)
  feed four source -> target slots (`dl_modN_source/target/amount`), targeting
  Time, Feedback, Low Cut, High Cut, Diffusion or Mix. It runs at block rate
  and the echo engine's own smoothers absorb the steps.

The Space-only parameters live in the pinned engine copies (`src/reverb`,
`src/delay`); `tools/merge-surfaces.ts` regenerates the combined schema and
surface from the source plugins and re-applies the extensions.

## Reverb tuning from the Pro-R benchmark

`benchmarks/pror-comparison.md` measures Space against FabFilter Pro-R 2. Three
changes came out of it:

- The early-reflection path has its own 6 kHz absorption, so raising `early`
  adds density without the previous over-brightening.
- The default factory IR is a diffuse hall (80 ms build-up, ~2.2 s decay,
  time-varying air absorption) instead of a short bright noise burst.
- The default algorithm is **Nexus** (FDN): it benchmarks at ~0.67x Pro-R's CPU
  at matched decay, while convolution costs ~1.53x.

At matched decay the FDN's spectral centroid is within 10 % of Pro-R's, and
`early = 100 %` brings it to within 2 %.

## Performance and smoothing

- The FDN is skipped entirely when the reverb mix is 0 (the tail resets on
  re-entry): measured **61 % less CPU** in delay-only use.
- Inactive character, style and modulation stages are gated, and the delay's
  feedback / mix / width / cuts / diffusion move through a ~20 ms block-rate
  one-pole so automation does not step at block boundaries.
- Details and A/B numbers: `benchmarks/optimization-pass.md`.

## UI

`surface.json` lays the two engines out as interleaved 6-column groups: each
row is one reverb group beside one delay group, so the window reads as a true
split screen. A second page carries the waveform, spectrum and stereo views.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release --target opk_overlay-space opk_overlay_space_tests
.\build\msvc-release\plugins\overlay-space\opk_overlay_space_tests.exe
```

The VST3 bundle lands in
`build/msvc-release/VST3/Release/Overlay Space.vst3`.

## Tests

Six Catch2 cases: deterministic render, finite/audible stereo output, dry
passthrough with both mixes at zero, prefixed parameter routing to each engine,
UI-state merge/action routing, and state round-trip through both engines.

## Licensing notes

The reverb and delay DSP stay under their original projects' terms; this plugin
only adds the split-screen shell.
