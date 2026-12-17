# Spec: Perry Synth port

OPK plugin `plugins/perry-synth`, ported from the JUCE plugin at
`E:\VST PLUGINS\Perry Synth`.
Instrument: MIDI in, stereo (or mono) out.

## Goal

Move Perry Synth onto `opk::Plugin` without changing its sound. The engine
(`Source/DSP/PerryDSP.h` + `Source/DSP/AnalogCore.hpp`) is already JUCE-free
except for a handful of framework helpers, so it is vendored and the helpers
are replaced locally; the port re-implements only the JUCE shell: the APVTS
parameter layout, `syncDspParams`, the `processBlock` loop, MIDI handling,
sample loading and state.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Analog primitives | `Perry Synth/Source/DSP/AnalogCore.hpp` | Copied byte-identical to `plugins/perry-synth/src/perry/AnalogCore.hpp` (SHA-256 `E1A3F4FE...`) |
| DSP engine | `Perry Synth/Source/DSP/PerryDSP.h` | Ported to `plugins/perry-synth/src/perry/Dsp.h`: `juce::jlimit/jmax/jmin/MathConstants` replaced by local helpers, `juce::SpinLock` by a local non-blocking spin lock, `juce::AudioBuffer` by channel pointers. Algorithms, tuning and per-sample order unchanged |
| Parameter set, order | `Source/DSP/PerryDSP.h` `ParamID` / `kParamMeta` | 68 parameters, same order, IDs already lowercase |
| Ranges, defaults | `kParamMeta` and `PluginProcessor.cpp` `createLayout()` | Re-expressed in `params.json` |
| Process loop | `PerryAudioProcessor::processBlock()` | Re-expressed on `opk::process` events |
| MIDI | `processBlock` MIDI loop | Note on/off, pitch wheel, mod wheel, all-notes-off |
| State | `getStateInformation`/`setStateInformation` | Re-expressed as OPK `StateWriter`/`StateReader`: stableId + plain value per parameter, FX/arp racks, sample paths |
| Programs | `getFactoryPresets()` | The five factory presets as `opk::Plugin` programs |
| UI layout | `src/App.tsx` and the bay components | Re-expressed as `surface.json` (four pages) |

No JUCE code is copied; the JUCE plugin is a behavioural reference.

## Parameter layout

- `params.json` order is `ParamID` order and is permanent: the DSP's
  `kParamMeta`, the generated registry array and the OPK surface all index by
  it. `perry-synth parameter table mirrors the DSP meta table` enforces ID,
  name, range and default equality.
- IDs are the original APVTS IDs, already lowercase and OPK-schema valid.
- Integer-like parameters (wave choices, octaves, semitones, filter mode and
  slope, sync divisions, polyphony, BPM, oversample, unison voices) keep the
  original `min`/`max` and are `kind: "int"`/`"choice"`; the original's JUCE
  `range.interval = 1` is enforced by the engine's truncation, exactly as the
  DSP consumes them.
- `smoothMs` is 0 for every parameter: the engine does its own smoothing, and
  the original APVTS had no smoothing either.
- Skew is 1 (linear) everywhere, matching the original `NormalisableRange`.

## Process loop

1. Consume `ParamValue` events into atomic targets (normalised -> plain).
2. Copy targets into the DSP once per block (the original `syncDspParams`).
3. Host transport: when the host supplies transport, its tempo overrides the
   `bpm` parameter and PPQ drives the arp and FX sequencer. Without transport
   the `bpm` parameter stays in charge.
4. Apply note events through the arp-aware input path (`handleInputNoteOn/Off`);
   `EventType::Midi` carries pitch wheel (`0xE0`), mod wheel (CC 1) and
   all-notes-off/all-sound-off (CC 120/123).
5. MIDI bend/wheel values persist across blocks until the host parameter moves
   again (same contract as the original's pending-value versions).
6. Render in place, then publish output peak meters (dBFS) and the scope.

Latency is 0: the 2x/4x oversampling path is internal to the filter and has no
compensation delay, exactly like the original.

## State

Payload version 1 (`'PRSY'` magic, u16 version):

- program index, parameter count, then `u64 stableId + f32 plain value` per
  parameter (order-independent on load, unknown IDs skipped);
- the full FX rack config and arp config (they are not host parameters in the
  original either);
- one-shot and crackle sample paths/names. The original embedded base64 blobs;
  OPK's state chunk is capped by the adapter, so samples are reloaded from
  their path on load when the file still exists. Loading a file through the UI
  actions works while the plugin runs.

## Deviations

- The original WebView UI is a bespoke React app with macro/mod-matrix and
  16-step arp/FX editors. The OPK surface language expresses knobs, toggles,
  choices, meters, scope, keys, presets and file/button actions, so the port
  covers all 68 parameters plus the sample-slot actions; the macro/mod-matrix
  overlay and the step editors are not representable as a declarative surface.
  The DSP for both remains in the port and their configuration round-trips
  through state.
- Sample decoding uses a local RIFF/WAVE reader: WAV (PCM and float) loads;
  AIFF/FLAC/MP3, which the JUCE build decoded, report a clear error.

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 - playable core | Vendored DSP, all 68 parameters, process loop, MIDI, state, full surface, tests, pluginval 5 | **Done** |
| 2 - performance | Factory programs, pitch/mod wheel, arp and FX racks in state | **Done** |
| 3 - editor parity | Macro/mod-matrix overlay and step editors (needs surface widgets OPK does not have) | Not representable |

## Tests

`src/PerrySynthPluginTests.cpp`, 28 Catch2 cases: the original DSP smoke suite
(param meta sanity, silence, note-on audibility, release, max/min extremes,
oversampling, arp/fx config round-trips, arp free-run and host-sync, FX tail,
voice stealing, one-shot sample, wow/flutter idle transitions, retrigger) plus
OPK cases: parameter-table fidelity, unique lowercase IDs, determinism across
instances, state round-trip (including a render-identity check), MIDI
notes/bend/wheel/panic, parameter events, factory programs, WAV decoding, UI
file actions, mono/tiny/large blocks, multiple sample rates and meters/scope.
