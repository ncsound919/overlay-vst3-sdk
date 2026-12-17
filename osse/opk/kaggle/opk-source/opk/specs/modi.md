# Spec: Modi port

OPK plugin `plugins/modi`, ported from the JUCE plugin at `E:\VST PLUGINS\modi`.
Instrument: MIDI in, stereo out.

## Goal

Move Modi onto `opk::Plugin` without touching its DSP. The engine
(`Source/Dsp.h` + `Source/AnalogCore.hpp`) is already JUCE-free, so it is
vendored unchanged and the port re-implements only the JUCE shell:
`createLayout`, `syncParams`, the `processBlock` loop, MIDI handling and state.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| DSP engine | `modi/Source/Dsp.h` | Copied byte-identical to `plugins/modi/src/modi/Dsp.h` |
| Analog primitives | `modi/Source/AnalogCore.hpp` | Copied byte-identical to `plugins/modi/src/modi/AnalogCore.hpp` |
| Parameter set, order | `modi/Source/ParameterIDs.h` `ParameterIDs::all[]` | 169 entries, lowercased into `params.json` in the same order |
| Ranges, defaults, choices | `modi/Source/PluginProcessor.cpp` `createLayout()` | Re-expressed in `params.json` |
| Parameter sync | `ModiProcessor::syncParams()` | Line-for-line port with the same clamps/rounding and block-rate smoothing |
| Process loop | `ModiProcessor::processBlock()` | Re-expressed on `opk::process` events with the same sample-accurate splitting |
| MIDI | `ModiProcessor::handleMidi()` | Note on/off, all-notes-off, sustain, pitch bend |
| State | `getStateInformation`/`setStateInformation` | Re-expressed as OPK `StateWriter`/`StateReader`: stableId + plain value per parameter |
| UI layout | Modi web editor parameter groups | Re-expressed as `surface.json` |

No JUCE code is copied; the JUCE plugin is a behavioural reference.

## Parameter layout

- `params.json` order is `ParameterIDs::all[]` order and is permanent: the
  plugin's `Param` enum, the generated registry array and `ms::Params` are all
  indexed by it.
- IDs are the JUCE IDs lowercased to match OPK's
  `^[a-z][a-z0-9_.-]*$` schema. The VST3 parameter ID is the FNV-1a hash of the
  lowercase string, so automation from the JUCE build does not map one-to-one.
- `AudioParameterChoice` becomes `kind: "choice"` with `min 0 .. max N-1`;
  `AudioParameterFloat` ranges keep their JUCE interval/skew as OPK
  `min`/`max`/`skew` (the step is enforced by the plugin's rounding, as in the
  original).
- `smoothMs` is 0 for every parameter: the engine does its own smoothing.

## Process loop

1. Consume `ParamValue` events into atomic targets (normalised -> plain).
2. `syncParams()` once per block, then `engine.setParams()`.
3. Clear the output; split the block at each note/MIDI event offset and render
   the segments in between.
4. Stereo hosts render in place; mono hosts get the engine rendered in 64-sample
   chunks and folded to `(L+R)/2`.
5. Publish output peak meters.

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 - playable core | Byte-identical DSP, all 169 parameters, process/splitting, `syncParams`, MIDI (notes, sustain, all-notes-off, pitch bend), state, full surface, tests, pluginval 5 | **Done** |
| 2 - performance | Factory presets as host programs, MIDI CC automation + learn, on-screen keyboard, XY pad and scope visuals | **Done** |
| 3 - editor parity | Automation panel, mod-matrix schema versioning/migration, preset browser | **Done** (host gesture notification for CC moves is adapter work, not plugin work) |

CC automation is engine-side: a mapped controller sweeps a normalised
sub-range with optional slew, `learn` binds the next controller, and the map
persists in the state payload. The plugin cannot open/close host automation
gestures itself (the VST3 adapter owns `beginEdit`/`performEdit`), so DAW
automation recording of CC moves needs an adapter output-parameter-changes
path; the audio result is identical either way.

## Tests

`src/ModiPluginTests.cpp` drives the plugin through `opk::Plugin`
(`PrepareContext{48000, 512}`): 37 Catch2 cases / 619 assertions.

- `dsp_test.cpp` block 1 (stress/extremes), block 2 (release + sustain), block 4
  (oscillator waveforms, direct on the vendored class), block 5 (ladder filter,
  direct), block 8 (all six FX stages at once), block 10 (FX filter models,
  direct on `ms::FxFilter`), block 11 (saturation modes, direct on
  `ms::FxSaturation`), block 12 (five synthesis modes), block 13 (combinator
  modes), block 14 (XY pad X axis), block 16 (signature controls), block 17
  (every synth mode at defaults), block 18 (10 s soak at 44.1/48/88.2/96 kHz);
- all of `analog_test.cpp` (dB-linear release, supply compression, rails + DC
  blocking, component tolerance, determinism) adapted from `activeVoices()` to
  output probes;
- parameter count/order, state round-trip for all 169 parameters, bit-identical
  determinism, mono fold-down, pitch bend and all-notes-off;
- slice 3: factory programs (names, deterministic recall, out-of-range ignore),
  CC mapping with sub-range, slew seeded from the live value, learn, unmapped
  CC leaves every parameter untouched, audible level change, automation
  mappings in the state round-trip (the restored instance still obeys them),
  v1 payload migration (params kept, added params at defaults, empty automation
  map), on-screen keyboard note events and the UI scope feed.

pluginval strictness 5 (Debug, GUI, programs) passes on the built `Modi.vst3`
(the VST3 SDK validator is not configured in this environment).
