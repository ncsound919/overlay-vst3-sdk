# Spec: Stringer port

OPK plugin `plugins/stringer`, ported from the JUCE plugin at
`E:\VST PLUGINS\stringer` (product "Forme"). Instrument: MIDI in, stereo out.

## Goal

Move Stringer onto `opk::Plugin` with the same physics and the same 35-control
surface. The DSP headers (`src/dsp/Engine.h`, `StringerTools.h`,
`AnalogCore.hpp`) are the original engine sources; the JUCE shell
(`PluginProcessor`, `Params.h`, `Presets.h`, the WebView editor) is
re-expressed on OPK. No JUCE code is linked or copied.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Waveguide engine | `stringer/src/dsp/Engine.h` | Copied to `plugins/stringer/src/stringer/Engine.h`; only its JUCE include was replaced by `StringerCompat.h` |
| Analog primitives | `stringer/src/dsp/AnalogCore.hpp` | Copied byte-identical to `plugins/stringer/src/stringer/AnalogCore.hpp` (byte-identical to `third_party/analog/AnalogCore.hpp`) |
| String helpers | `stringer/src/dsp/StringerTools.h` | Copied; `synth_foundation` include replaced by `StringerCompat.h` |
| JUCE utility surface | `juce::jlimit/jmin/jmax`, `MathConstants`, `uint32` | Re-expressed in `StringerCompat.h` as one-line standard-library helpers (not a JUCE replacement) |
| Parameter set, order | `stringer/src/Params.h` `ParamIndex` | 35 entries, ids lowercased into `params.json` in the same order |
| Ranges, defaults, choices | `stringer/src/Params.h` `paramDesc()` | Re-expressed in `params.json` (choices become `kind: "choice"`, `min 0 .. max N-1`) |
| Settings mapping | `FormeAudioProcessor::readSettings()` | Line-for-line port with the same clamps and derived quantities |
| Voice allocation, string model | `startNote`, `handleMidiMessage`, `renderChunk` | Re-expressed on `opk::process` events, same sample-accurate splitting |
| Sympathetic bank | `startSympatheticString`, `configureSympathy`, `restartFreeSympatheticStrings` | Ported unchanged |
| Presets | `stringer/src/Presets.h` | 7 factory patches, ids lowercased; exposed as OPK host programs |
| State | `getStateInformation`/`setStateInformation` | Re-expressed as OPK `StateWriter`/`StateReader`: stableId + normalised value per parameter, plus program index and modified flag |
| UI layout | stringer `ui/src` (Instrument / Performance / Output workspaces) | Re-expressed as `surface.json` (four pages) |
| Rumble guard | `juce::IIRFilter` high-pass at 48 Hz | Rewritten as an RBJ biquad (same bilinear response) |

## Parameter layout

- `params.json` order is `Params.h` `ParamIndex` order and is permanent: the
  plugin `Param` enum and the generated registry array are indexed by it.
- IDs are the JUCE camelCase ids lowercased to match OPK's
  `^[a-z][a-z0-9_.-]*$` schema (`outputLevel` -> `outputlevel`). The VST3
  parameter ID is the FNV-1a hash of the lowercase string, so automation from
  the JUCE build does not map one-to-one.
- Every range and default is the original table's, unrounded
  (`pluckposition 0.02..0.48 default 0.14`, `outputlevel -24..12 dB`,
  `bendrange 1..24 st`, ...).
- `smoothMs` is 0 for every parameter: the engine reads its controls once per
  block and does its own internal smoothing.

## DSP

- The string is a digital waveguide: 4-point Lagrange fractional delay, loop
  one-pole lowpass, 1-3 first-order allpass dispersion stages, loop gain from
  T60. Two polarisations per string with a detune ratio.
- The dispersion coefficient is solved per note/B/damping/order into a
  `DispersionBank` in `prepare()` (the design depends only on the note, never
  on the voice), and interpolated afterwards.
- The modal body bank supplies colour and the conductance-only bridge load
  (a real per-pass loss, so it damps without retuning). The sympathetic bank is
  a one-way H -> V matrix, unconditionally stable.
- The electric path is pickup models -> passive RC tone -> valve/transformer
  output stage; the acoustic path is body -> distance delay -> capture tilt.
- All randomness is seeded (`voiceSeed`, per-component seeds): the same input
  renders the same bytes.

## Process loop

1. Consume `ParamValue` events into atomic targets (normalised -> plain).
2. Snapshot the settings once per block (`readSettings`), refresh the
   fretboard, the body profile and the sympathetic matrix.
3. Clear the output; split the block at each note/MIDI event offset and render
   the segments in between.
4. Publish output peak meters, voice count, clip count, CPU load and the scope.
5. Update course busy flags and restart freed sympathetic strings.

MIDI: note on/off (velocity-0 note-on is a note-off), all-notes-off /
all-sound-off (CC123/120), pitch bend (status `0xE0` and the VST3 legacy CC129
MSB path), 12-string pairing and legato retarget.

## Deviations from the JUCE build

- Parameter IDs are lowercased (OPK id schema), so they are new stable IDs.
- The preset selection is a host program plus one field in the state payload,
  not a property on an APVTS tree; the modified flag is kept alongside it.
- `juce::IIRFilter` rumble guard is an equivalent RBJ biquad.
- The WebView canvas (instrument drawing, fretboard, graphs) has no OPK
  surface widget. The declarative surface uses `keys`, `scope`, `response`,
  meters and controls; the sounding-note map is still published in
  `uiStateJson()`. The response curve is the body bank's admittance magnitude
  (normalised), recomputed only when the body profile changes.
- CPU load is measured with `std::chrono::steady_clock` instead of
  `juce::Time` and published as a meter.

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 - playable core | Engine headers, all 35 parameters, process/splitting, settings mapping, MIDI, presets as programs, state, four-page surface, tests, pluginval 5 | **Done** |

## Tests

`src/StringerPluginTests.cpp` drives both the engine classes directly and the
plugin through `opk::Plugin` (`PrepareContext{48000, 512}`): 24 Catch2 cases /
526 assertions.

- all ten DSP groups of `dsp_test.cpp` (tuning, determinism, extremes, tuning
  tables, chain stability, 60 s soak, body-load absorption vs retuning,
  max-coupling stability, sympathetic beating, 12-string pairing);
- all five groups of `analog_test.cpp` (setup tolerance, pickup resonance vs
  cable/load, amp rails/DC/sag/recovery, 10 s full-chain soak, VCA law);
- the preset-bank contract of `preset_test.cpp` (known ids, in-range values,
  unique names), parameter count/order/ranges, state round-trip including the
  program and modified flag, bit-identical determinism, extremes at every
  parameter bound, mono output, empty blocks, MIDI/pitch bend, scope/meters.

pluginval strictness 5 on the built `Stringer.vst3`: **SUCCESS**.
