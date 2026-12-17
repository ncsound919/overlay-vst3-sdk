# Spec: PitchO port

OPK plugin `plugins/pitcho`, ported from the JUCE plugin at
`C:\Users\Asus\Downloads\pitch o\PitchO`.

## Goal

Move PitchO - a real-time pitch shifter and harmonizer with a React/WebView2 UI -
off JUCE onto `opk::Plugin`. The engine is already JUCE-free, so the port keeps
the DSP and replaces the shell (processor, parameters, state, events, meters and,
in a later slice, the UI bridge).

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 | Shifter and harmonizer engine, 78 parameters, versioned state, meters, note/bend/hold events, VST3 adapter, host-free tests | Implemented |
| 2 | The PitchO React UI embedded as an `opk_add_vst3_plugin(... UI_BUNDLE ...)` bundle, talking to OPK's WebView2 bridge through a clean-room relay shim | Implemented |
| 3 | Cross-instance pitch sync, MIDI learn, A/B compare, factory programs, UI actions for them | Implemented |

## Sources

| Piece | Source | Treatment |
|---|---|---|
| DSP core (`FFT`, `PhaseVocoderEngine`, `GranularEngine`, `Harmonizer`, `PitchDetector`, `GestureProcessor`, `Scale`, `PitchShifterCore`) | `PitchO/Source/DSP/*.h` | Adopted unchanged under `src/dsp/` (JUCE-free, header-only) |
| Parameter set, ranges and defaults | `PluginProcessor.cpp` `makeLayout()` | Re-expressed in `params.json` (78 parameters) |
| Process loop, MIDI/MPE handling, dry/wet latency alignment | `PluginProcessor::processBlock` | Mirrored in `PitchoPlugin::process` |
| State | APVTS XML with `schemaVersion` | OPK versioned + CRC-checked chunk, parameters keyed by stable ID, plus the MIDI-learn map |
| Cross-instance sync | `PitchSync.h` (JUCE shared memory + seqlock) | `src/PitchSync.h`, same seqlock on raw Win32/POSIX shm |
| A/B, factory presets, MIDI learn | `PluginProcessor.cpp` | Parameter snapshots, OPK programs and a CC map in the plugin |

No JUCE code is copied into the port; the JUCE plugin is the behavioural
reference.

## Slice 1 details

- 78 parameters: 37 main controls, 8 voices x 5 (on, degree, detune, level, pan),
  and `prime_cap`. IDs keep the original names where OPK's lowercase schema
  allows them; camelCase IDs became snake_case (`outputGain` -> `output_gain`,
  `v0on` unchanged). The React UI will need the same rename map.
- The engines are prepared for two channels. A mono host block mirrors channel 0
  into a scratch channel, so the engines never see a null pointer.
- Blocks larger than the prepared size are sliced, matching the original.
- Choice parameters round host-normalised values to the nearest index.
- Quality changes take effect at the next `prepare()`: re-preparing from
  `paramChanged()` races the audio thread, and OPK has no re-prepare request.

## Slice 2 details

- The UI source lives in `ui/` (moved from the JUCE plugin). `npm run build`
  runs `tsc`, Vite and `assemble.mjs`, which inlines CSS, JS and fonts into the
  single-file `ui/dist/ui.html` passed to `UI_BUNDLE`.
- `juce-framework-frontend` is gone: `ui/src/opkBridge.ts` is a clean-room
  reimplementation of the relay API the components use (slider/toggle/combo
  states, native functions, named events) on OPK's WebView2 protocol
  (`ui.ready`, `param.begin/set/end`, `action`; `init`, `meters`,
  `plugin.state`). No JUCE code is copied.
- Parameter ids keep the app's camelCase names and are aliased onto OPK's
  lowercase schema in the bridge. Choice labels are mirrored there because the
  init message does not carry them.
- The dev mock of the JUCE backend is no longer imported by the app entry.

## Slice 3 details

- Pitch sync: `src/PitchSync.h` is the original seqlock ported onto raw
  Win32/POSIX shared memory (the `SharedState` is placement-constructed on
  first mapping, never memset). The hub is opened/closed from `paramChanged()`
  or `loadState()` (message thread, allocates), and read/written from
  `process()` under an `atomic_flag` try-lock. Sync values are also published
  as meters.
- A/B compare: two full parameter snapshots; `switchAB` through `uiAction`.
- Factory programs: the original six factory presets as OPK programs
  (`numPrograms`/`programName`/`setProgram`), applied on top of the defaults.
- MIDI learn: CC-to-parameter map applied on the audio thread, persisted in
  the state chunk (trailing section; older presets without it still load), and
  mirrored to the UI through `uiStateJson()`.
- `uiAction` serves `switchAB`, `resetParameters`, `startMidiLearn`,
  `clearMidiLearn`, `getAB`, `getMidiMap` and the preset queries; preset
  save/load stays adapter-owned.

## Gap-closing pass (framework changes)

Three gaps were closed in the framework itself rather than worked around:

| Gap | Framework change | Use in PitchO |
|---|---|---|
| Note channel dropped by the adapter | `opk::Event` gained a `channel` field; the VST3 and CLAP adapters fill it from the note events | MIDI channel filter and MPE per-note bends (notes tracked per channel, bends applied with `setNoteBend`) |
| MIDI-learned values invisible to the host | New `opk::ParamChangeQueue` (`paramChanges()` on `opk::Plugin`); the VST3 adapter drains it into `outputParameterChanges` in `process()` - the RT-safe host path | Learned CC values are queued alongside the internal application |
| No undo/redo | - | Coalescing undo/redo in the plugin: OPK delivers no gesture boundaries, so a 600 ms window merges one burst into one undo point; `undo`/`redo` UI actions |

Covered by the PitchO suite (17 cases / 158 assertions) and the framework
suites (`opk_core_tests` 24 cases, `opk_vst3_tests` 16 cases, both green).

## Known gaps

- Quality changes apply at the next `prepare()`: re-preparing allocates, and a
  VST3 plugin cannot suspend its own processing to do it safely.
- Pitch sync assumes exactly one Master instance (the seqlock is single-writer).

## Tests

`src/PitchoPluginTests.cpp` (Catch2, 15 cases / 148 assertions): parameter
registry (78 params, stable IDs), state round-trip through the versioned chunk
plus CRC rejection, latency reporting, octave-up pitch accuracy on a sine,
mix=0 delayed-dry, harmonizer note-on audibility, hold swallowing note-offs,
mono block after a stereo prepare, oversized blocks, non-finite input
sanitising, choice-index rounding, factory programs, A/B compare, MIDI learn
(binding, application and state persistence) and cross-instance pitch sync
between two plugin instances.

`ui/tests/bridge.test.ts` (node --test): the OPK bridge protocol in both
directions - ui.ready, init state, camelCase aliasing, slider/toggle/combo
gesture messages, automation updates, named events and native-function
resolution.
