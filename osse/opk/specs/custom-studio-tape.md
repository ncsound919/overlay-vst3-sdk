# Spec: Custom Studio Tape

OPK plugin `plugins/custom-studio-tape`, ported from the JUCE VST3 plugin at
`E:\VST PLUGINS\Custom-Studio-Tape` (`native/CMakeLists.txt`, `native/Source`,
`native/Tests`, `src/` React UI). The `ml/` training pipeline and the standalone /
host-check targets are out of scope; the port covers the VST3 plugin target.

## Identity

| Field | Value |
|---|---|
| OPK plugin id | `custom-studio-tape` |
| Display name | Custom Studio Tape |
| Vendor | Overlay |
| Version | 0.1.0 |
| uniqueId | 451496807 |
| Category | effect (stereo/mono insert, no MIDI) |

## What the plugin is

A component-modelled studio tape machine. Eleven swappable slots (chassis,
transport, capstan, erase head, record head, play head, input preamp, output
preamp, tape formula, meter bridge, knob set) each select one of the catalogue's
models; the chain runs

```
input -> chassis -> transport -> preampIn -> eraseHead -> recordHead ->
tapeFormula -> capstan -> playHead -> replayEq -> preampOut -> meterBridge ->
knobSet -> output gain -> dry/wet -> output
```

Two engines: the modular machine above, or a Neural Capture snapshot (a GRU +
dense model embedded from the source checkpoint) followed by the capstan so the
transport wow/flutter remains.

## Parameters

27 parameters, ids lowercased for the OPK schema, `params.json` is the source
of truth and `docs/generated/custom-studio-tape-params.md` lists them.

| OPK id | Source APVTS id | Kind | Range | Default |
|---|---|---|---|---|
| `bypass` | `bypass` | bool | 0..1 | 0 |
| `engine` | `engine` | choice (Modular, Neural Capture) | 0..1 | 0 |
| `neural_tape` | `neuralTape` | choice (Maxell 7.5, Scotch 3.75) | 0..1 | 0 |
| `input_gain_db` | `inputGainDb` | float | -24..24 dB | 0 |
| `output_gain_db` | `outputGainDb` | float | -24..24 dB | 0 |
| `bias` | `bias` | float | -1..1 | -0.15 |
| `drive` | `drive` | float | 0..1 | 0.65 |
| `headroom` | `headroom` | float | 0..1 | 0.7 |
| `wow_flutter` | `wowFlutter` | float | 0..1 | 0.3 |
| `noise` | `noise` | float | 0..1 | 0.4 |
| `crosstalk` | `crosstalk` | float | 0..1 | 0.2 |
| `print_through` | `printThrough` | float | 0..1 | 0.15 |
| `dry_wet` | `dryWet` | float | 0..1 | 1 |
| `tape_speed` | `tapeSpeed` | choice (3.75/7.5/15/30 ips) | 0..3 | 2 |
| `eq_standard` | `eqStandard` | choice (NAB/IEC/CCIR/AES) | 0..3 | 0 |
| `oversampling` | `oversampling` | choice (2x/4x/8x/16x) | 0..3 | 3 |
| `component.chassis` | `component.chassis` | choice, 13 models | 0..12 | 0 |
| `component.transport` | `component.transport` | choice, 7 models | 0..6 | 0 |
| `component.preampin` | `component.preampIn` | choice, 6 models | 0..5 | 0 |
| `component.erasehead` | `component.eraseHead` | choice, 4 models | 0..3 | 1 |
| `component.recordhead` | `component.recordHead` | choice, 5 models | 0..4 | 1 |
| `component.tapeformula` | `component.tapeFormula` | choice, 16 formulas | 0..15 | 6 |
| `component.capstan` | `component.capstan` | choice, 6 models | 0..5 | 1 |
| `component.playhead` | `component.playHead` | choice, 6 models | 0..5 | 1 |
| `component.preampout` | `component.preampOut` | choice, 5 models | 0..4 | 0 |
| `component.meterbridge` | `component.meterBridge` | choice, 5 models | 0..4 | 0 |
| `component.knobset` | `component.knobSet` | choice, 6 models | 0..5 | 0 |

The source's `Globals.h` UI table also lists the twelve globals with the same
ranges; it defaults `bias` to 0 while the APVTS (the actual plugin default) is
-0.15. The port has one table, the parameter registry, and keeps the APVTS
default.

### Choice lists

Choice ids and labels come from the embedded catalogue at run time
(`tape::componentIdsFor`), so the plugin's `max` and `default` always agree with
the data. The defaults are the source's `DEFAULT_MACHINE_CONFIG`:

| Slot | Default id |
|---|---|
| chassis, transport | `helvetia-s80` |
| capstan, recordHead | `pacific-m350` |
| eraseHead | `atlantic-c110` |
| playHead | `kuroda-kr90` |
| preampIn | `britannia-73` |
| preampOut | `klangwerk-v76` |
| tapeFormula | `mtc-456` |
| meterBridge | `pacific-350-vu` |
| knobSet | `helvetia-machined` |

The source `oversampling` parameter offers 2x/4x/8x/16x but both
`configuredOversamplingFactor()` and `buildGlobals()` map the choices with a
three-entry table, so the fourth choice resolves to 8x. The port preserves that
exactly (`tape::oversamplingFactorFor`).

## DSP

The component algorithms are the source's, kept line for line where they were
JUCE-free. The port replaces `juce::AudioBuffer` with a small compatible buffer,
`juce::var` with `nlohmann::json`, and JUCE scalar helpers with local ones
(`src/dsp/Compat.h`). `juce::SmoothedValue` is re-implemented as the same linear
ramp.

| Source file | OPK file |
|---|---|
| `TapeMachine/Dsp.h` | `src/dsp/TapeDsp.h` |
| `TapeMachine/TapeMachineApi.h` | `src/dsp/TapeMachineApi.h` |
| `TapeMachine/ComponentSpec.cpp` | `src/dsp/ComponentSpec.cpp` |
| `TapeMachine/ChassisComponent.cpp` | `src/dsp/ChassisComponent.cpp` |
| `TapeMachine/TransportComponent.cpp` | `src/dsp/TransportComponent.cpp` |
| `TapeMachine/CapstanComponent.cpp` | `src/dsp/CapstanComponent.cpp` |
| `TapeMachine/EraseHeadComponent.cpp` | `src/dsp/EraseHeadComponent.cpp` |
| `TapeMachine/RecordHeadComponent.cpp` | `src/dsp/RecordHeadComponent.cpp` |
| `TapeMachine/PlayHeadComponent.cpp` | `src/dsp/PlayHeadComponent.cpp` |
| `TapeMachine/PreampInComponent.cpp` | `src/dsp/PreampInComponent.cpp` |
| `TapeMachine/PreampOutComponent.cpp` | `src/dsp/PreampOutComponent.cpp` |
| `TapeMachine/ReplayEqComponent.cpp` | `src/dsp/ReplayEqComponent.cpp` |
| `TapeMachine/TapeFormulaComponent.cpp` | `src/dsp/TapeFormulaComponent.cpp` |
| `TapeMachine/MeterBridgeComponent.cpp` | `src/dsp/MeterBridgeComponent.cpp` |
| `ComponentFactory.cpp` + `Slots.h` | `src/dsp/ComponentFactory.cpp`, `MachineData.cpp` |
| `Plugin/NeuralCapture.cpp` (RTNeural) | `src/dsp/NeuralCapture.cpp` (self-contained GRU) |
| `Plugin/PluginProcessor.cpp` | `src/CustomStudioTapePlugin.{h,cpp}` |

The Neural Capture GRU re-implements RTNeural's `GRULayerT` math including the
`LinInterp` sample-rate correction (two-sample output interpolation feeding the
recurrence), so the 44.1 kHz checkpoint runs unchanged at 48/96 kHz. The two
embedded checkpoints are 32-unit GRUs; 16/32/64 are supported like the source.

## Host integration

- `opk::Plugin`: `prepare`, `reset`, `process`, `paramChanged`, `paramValue`,
  `saveState`, `loadState`, `latencySamples`, programs and `uiStateJson`.
- Continuous machine controls go through `RuntimeGlobals` atomics, so
  automation never rebuilds the chain.
- Structural changes (component/global choices) rebuild on the message thread.
  The audio thread loads the active chain through an atomic pointer; retired
  chains are freed by the message thread only after two audio blocks, so no
  audio-thread free ever happens.
- The dry path is delayed by the wet chain's latency before the mix, exactly as
  in the source processor.
- Latency is the sum of the slot latencies (oversampler group delays, the
  capstan's 48-sample base delay and the play head's gap-loss FIR). It is
  reported through `latencySamples()`.
- Programs: the 33 catalogue machines, recalled through `setProgram`; the
  adapter resynchronises host parameters afterwards.
- State: parameter count + stable id/normalised value pairs, then the program
  index and machine name, inside OPK's versioned CRC chunk.

## UI

`surface.json` maps the React console's controls onto the OPK declarative UI:

| Source UI | OPK surface |
|---|---|
| Component browser (11 slots) | `select` per slot, options are the catalogue models |
| Tape speed / EQ standard selectors | `select` widgets |
| Drive, headroom, bias, wow, noise, crosstalk, print-through knobs | `knob` widgets |
| Engine switch + neural tape picker | `select` widgets |
| Bypass | `toggle` |
| Machine preset modal (33 machines) | `preset` widget |
| VU + peak bridge | `meter` widgets (`vu.l`, `vu.r`, `peak.l`, `peak.r`) |
| Tape path / reel animation, zoom, A/B, undo | not parameters: UI-only affordances with no host state |

`params.json` also carries the input/output gain, dry/wet and oversampling
controls that exist only in the native plugin's parameter list, not in the web
UI.

## State and migration

Version 1 payload: `u32 count`, then per parameter `u64 stableId + f32
normalised`, then `u32 programIndex` and a machine-name string. Unknown ids are
skipped, so old presets load; the OPK chunk header carries the version and CRC.

## Deviations

- The source's `juce::Random` streams are replaced by a fixed xorshift RNG. All
  consumers are statistical (hum/noise/jitter), and seeded determinism is
  preserved; exact sample values differ from the JUCE build. The capstan's
  mechanical-jitter walk was reseeded from the system RNG in the source (so two
  instances differed); OPK requires reproducible renders, so the seed is
  derived from the slot/model identity - identical machines agree, different
  models keep different walks.
- The source ComponentDspTests attack-time case measured the output envelope,
  which includes the oversampler's group delay. The port probes the live gain
  reduction instead and asserts the same 63 % intent in a 5..11 ms band (the
  source band 9..15 ms included ~3.7 ms of group delay).
- The source's golden render hashes (`native/Tests/golden/manifest.json`) are
  not reproducible here: the golden audio files are not checked in. Determinism
  is covered by the OPK render-hash tests instead.
- The React machine animation, A/B slots, undo history, zoom levels and the
  component browser's visual dressing are UI-only and have no OPK parameter or
  surface equivalent.
- `ml/` (training, evaluation, captures) is out of scope by instruction.
