# Spec: Aero Amp port

OPK plugin `plugins/aero-amp`, ported from the JUCE plugin at
`E:\VST PLUGINS\Aero-Amp\source\aero-amp`. Stereo effect (mono in/out also
handled, like the original).

## Goal

Move Aero Amp onto `opk::Plugin` without changing its sound. The DSP headers
are already JUCE-free, so they are vendored unchanged and the port
re-implements only the JUCE shell: the APVTS layout, `processBlock` wiring,
`juce::SmoothedValue`, the meter, and the web editor.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| DSP | `Source/{ToneStack,TubeStage,AmpModel,ConvolutionCab,Meter}.h` | Copied byte-identical to `plugins/aero-amp/src/aero/` |
| Parameter set, order | `PluginProcessor::createParameterLayout()` | 15 entries re-expressed in `params.json`, same order, ranges and defaults |
| Sample loop | `AeroAmpProcessor::processBlock()` | Mirrored on `opk::Plugin::process`, including coefficient caching and the DC blocker |
| Parameter smoothing | `juce::SmoothedValue` (20 ms) for gain, master, mix, sag, TS drive | `synth_foundation::SmoothedValue` (one-pole, 20 ms) at the same points |
| Metering | `dsp::Meter` peak hold | Kept, published to OPK meters `in.l`, `in.r`, `out.l`, `out.r` |
| UI | `ui/src/App.tsx` | Re-expressed as `surface.json` (all 15 parameters, meters, scope, response) |
| Editor | `PluginEditor.cpp` (WebUiEditor) | Replaced by the shared OPK React UI |
| Shared `vst-unified` layer | `uniMix`, `uniOversample`, `uniAutogain` + stock FX chain | Dropped: it is a JUCE-only shared standard layer and OPK owns the standard layer (same decision as `overlay-channel-strip`) |

No JUCE code is copied; the JUCE plugin is a behavioural reference. The DSP
headers are the original's own JUCE-free code, reused verbatim.

## Parameter layout

`params.json` order is the APVTS creation order and is permanent:

`gain, bass, mid, treble, presence, master, sag, model, cab, ts_enable,
ts_drive, ts_tone, ts_level, mix, bypass`

- IDs are the original string IDs. They already match OPK's
  `^[a-z][a-z0-9_.-]*$`, so the VST3 wire IDs are FNV-1a of the same strings.
- `AudioParameterChoice` becomes `kind: "choice"` with `min 0 .. max N-1`
  (`model` 0..8, `cab` 0..5). `ts_enable` and `bypass` were two-entry choices
  ("Off"/"On"); they are OPK `bool` with the identical 0..1 range (step count 1
  either way), and the surface renders them as toggles.
- `presence` and `ts_level` are present in the original layout but never read
  by the original DSP (`cacheParameters()` does not even cache them). They are
  ported unchanged for preset/automation compatibility; wiring them would
  change the sound.
- Units are display metadata: the JUCE layout declared none, so the 0..100
  controls are labelled `%` and `master` is labelled `dB` (which the original
  editor already displayed). Ranges and defaults are unchanged.
- The three `vst-unified` parameters are not ported (see Sources).

## Signal path

```
boost (optional): x * (1 + ts_drive * 0.15) -> tanhSat -> peaking(300..4000 Hz)
triode:           asymmetric tanh (1.3x positive, 0.85x negative) * sag
tone stack:       low shelf -> mid peak -> high shelf (per amp model)
master:           tanhSat(x * 10^(master/20))
cab:              low-pass at the cab's cutoff (bypassed for "Bypass")
mix:              dry * (1 - mix) + wet * mix
dc blocker:       y = x - x[-1] + 0.995 * y[-1]
output:           clamp(y, -1, 1)
```

Coefficients are recomputed only when the relevant parameter changes (the
original comment notes this fixed zipper noise). The `ts_tone` control drives
the boost's peaking filter (dead in the first JUCE revision, wired here exactly
as the final original does: 0-100 -> 300-4000 Hz).

## Deviations

- **vst-unified dropped**: the JUCE build also ran a shared "unified standard"
  layer (mix / oversample / auto-gain over stock saturation, channel-strip EQ
  and tape nodes). That layer is not part of the plugin's own source (the
  `source/shared` tree is not even present in this checkout) and OPK owns the
  standard layer. Same decision as `overlay-channel-strip`.
- **Smoother shape**: `juce::SmoothedValue` is a linear ramp;
  `synth_foundation::SmoothedValue` is one-pole. Same targets, same 20 ms time
  constant, same per-sample update points - only the interpolation curve
  differs by a fraction of a dB during fast moves.
- **DC blocker reset**: the original `prepareToPlay()` did not clear the DC
  blocker state, so a re-prepare kept it. `reset()` here clears it, as the OPK
  contract requires reset to return the plugin to its initial state.
- **Response curve**: new. It is measured by pushing an impulse through
  scratch copies of the live tone-stack and cab filters, so the drawn curve
  matches the actual DSP rather than a re-derived formula.
- **Meters**: OPK meters are in dB; the original readout was a linear peak with
  a per-block 0.9 decay, preserved in `dsp::Meter` and converted to dB.

## UI

`surface.json` reproduces the original editor's controls and adds the ones the
original web editor did not expose: TS tone/level, mix and bypass.

- Amp page: Amplifier (model, cab), Tone Stack (gain, bass, mid, treble,
  presence, sag), Screwdriver boost (enable, drive, tone, level), Output
  (master, mix, bypass, four meters).
- Analysis page: waveform scope and the tone-stack response curve.

## Tests

`src/AeroAmpPluginTests.cpp`, 12 Catch2 cases / 142 assertions:

- Ported from the JUCE suite: bypass is bit-transparent, NaN/Inf input does not
  poison the output, `process` performs no heap allocation in steady state
  (global allocator probe, 400 blocks), state round-trip.
- Determinism: two instances render identical hashes; re-preparing the same
  instance renders identically.
- Extreme values: every parameter at both ends stays finite and within the
  [-1, 1] output clamp.
- DSP: model, cab, bass, mid, treble, gain, sag and master each change the
  render; the TS boost changes it too.
- Mono buffer processing stays finite.
- State: every parameter round-trips; a truncated chunk is rejected.
- Response: the curve is finite, flat at default settings with the cab
  bypassed, and shows the bass shelf when bass is boosted.

## Validation

- `opk_aero_amp_tests.exe`: all tests passed (142 assertions in 12 test cases).
- pluginval strictness 5, in-process, GUI tests included: SUCCESS.
