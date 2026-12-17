# Spec: Wavechip port

OPK plugin `plugins/wavechip`, ported from the JUCE plugin at
`E:\VST PLUGINS\wavechip`. Instrument: MIDI in, stereo out.

## Goal

Move Wavechip (VectorChip) onto `opk::Plugin` without changing its sound. The
whole synthesis engine under `native/DSP` is already JUCE-free, so it is
vendored unchanged and the port re-implements only the JUCE shell: the APVTS
parameter layout, `syncParamsToVoice`, the `processBlock` loop, the voice
allocator, the modulation matrix, CC automation, MIDI handling, factory
programs and the XML state wrapper.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| DSP engine | `wavechip/native/DSP/*.{h,hpp,cpp}` | Copied byte-identical to `plugins/wavechip/src/wavechip/` (19 files, tree hash in `PROVENANCE.md`) |
| Parameter set, order | `VectorChipProcessor::createParameterLayout()` | 110 entries (102 engine + 8 macros), IDs snake-cased and lowercased into `params.json` in the same order |
| Ranges, defaults, choices | same layout | Re-expressed in `params.json`; choices keep `min 0 .. max N-1` with option labels in `surface.json` |
| Voice allocator | `triggerVoiceNoteOn/Off`, mono note stack | Line-for-line port |
| Modulation matrix | `applyModMatrix`, `shapeModValue`, `getModSourceValue` | Re-expressed without `juce::SpinLock`: double-buffered matrix, block-rate offsets |
| CC automation | `applyCcAutomation` + `AUTOMATION_*` state children | Re-expressed lock-free: atomic mappings, slewed targets, learn |
| Process loop | `VectorChipProcessor::processBlock()` | Re-expressed on `opk::process` events |
| MIDI | JUCE `MidiBuffer` drain | Note on/off, pitch wheel (0xE0 and legacy CC 129), mod wheel (CC1), all-notes-off |
| State | `getStateInformation`/`setStateInformation` (APVTS XML) | OPK `StateWriter`/`StateReader`: stableId + plain value per parameter, then automation and mod-matrix sections |
| UI layout | `src/App.tsx` and the panel components | Re-expressed as `surface.json` |

No JUCE code is copied; the JUCE plugin is a behavioural reference.

## Parameter layout

- `params.json` order is `createParameterLayout()` order and is permanent: the
  plugin's `Param` enum and the generated registry array are indexed by it.
- IDs are the JUCE IDs converted to snake_case and lowercased to match OPK's
  `^[a-z][a-z0-9_.-]*$` schema (`filterCutoffHz` -> `filter_cutoff_hz`). The
  VST3 parameter ID is the FNV-1a hash of the new string, so automation from
  the JUCE build does not map one-to-one.
- Ranges and defaults are the APVTS values, which differ from the DSP's own
  `kParamTable` for a few parameters (`chipPulseWidth` 0.05..0.95,
  `chorusRate` 0.05..5, `chipAttack` 0.001..5, ...). The APVTS layout wins: it
  is what the host saw.
- `kind` mirrors the JUCE parameter type: float -> `continuous`, bool ->
  `bool`, choice -> `choice`, int -> `int`.
- `skew` is set for the parameters the JUCE layout gave a logarithmic range.
  OPK normalisation is linear by contract, so this only documents the original
  knob curve; the plain values are exact. Host automation and CC automation
  therefore travel a linear curve where JUCE used the log range - the same
  plain values are reachable, the curve between them differs.
- `smoothMs` is 0 for every parameter: the DSP does its own smoothing.

## Process loop

1. `ParamValue` events update the atomic targets (normalised -> plain).
2. MIDI CC automation moves targets (sub-range + optional slew + learn).
3. Arp configuration, then note/MIDI routing (block-aligned, exactly like the
   original, which drains its MIDI ring before rendering).
4. `applyModMatrix` once per block: LFOs (free or host-synced), filter/mod
   envelope followers, then 22 destination offsets.
5. `syncParams` once per block pushes every target into the eight voice slots
   (WavetableVoice + ChipCore) and the Fuse/Vector/Mixer/FX modules.
6. Render in chunks: per slot voice -> chip -> Fuse (chipify, hard sync, RAM
   drive, chip-to-wave) -> VectorMixer; sum the slots, then run the master FX
   rack (analog stage, chorus, tape delay, plate reverb, compressor, width).
7. Publish output peak meters, the active voice count and the waveform scope.

Chunking at `maxBlockSize` keeps scratch buffers fixed (nothing is allocated in
`process`), and mono hosts get `(L+R)/2`.

## State

Payload v2 (inside OPK's CRC chunk):

```
u32 magic "WVC2" | u32 paramCount | paramCount x (u64 stableId, f32 plain)
u8 automationSchemaVersion | kNumParams x (u8 cc+1, f32 min, f32 max, f32 slewMs)
u8 modMatrixSchemaVersion  | 8 x (32-byte source, 32-byte destination,
                                f32 depth, u8 flags, u8 curve)
```

A legacy payload (`u32 count + entries`) migrates on load. Unknown parameters
are skipped, so a preset from a build with fewer parameters still loads.

## Programs

The six factory presets of the JUCE build (`Init`, `Classic Chip Lead`,
`Wide Vector Pad`, `Dirty Bass`, `Ambient Drift`, `Arp Pluck`) are host
programs. Recall resets every parameter to its default first, then applies the
preset overrides, so it is deterministic. The VST3 adapter does not implement
`IUnitInfo`, so pluginval reports 0 host programs; the plugin's program list
still reaches the UI through the adapter's init message and `program.set`.

## UI

`surface.json` is an eight-page declarative surface (Wave, Fuse, Chip, Drift,
Mod, FX, Perform, Macros) with every one of the 110 parameters, the XY pad,
on-screen keyboard, scope/spectrum/stereo views, meters, program selector and
the CC automation panel.

The original editor is a free-form React canvas (3D wavetable view, chip robot
face, cable overlay, step sequencer, wavetable import/sculpt). OPK's surface
schema has no custom-canvas widget, so those views cannot be represented. The
wavetable and Wave RAM editors remain reachable through UI actions
(`wavetable.load` with 2048 floats, `wavetable.sine`, `wavetable.saw`,
`waveram.set` with 32 nibbles), and the 8-slot mod matrix through
`modmatrix.set` / `modmatrix.clear`; both are documented in the plugin README.

## Tests

`src/WavechipPluginTests.cpp` - Catch2, host-free:

- the complete `DSPTests.cpp` suite: tuning (FFT peak), ADSR attack, drift
  reproducibility, NaN/Inf at extremes, drift temp/seed handling, ChipCore
  families, FuseEngine, FxRack, VectorMixer, silicon integrity (filter
  stability, PSG noise clock, Haas widener), chip fidelity, 10-minute soak and
  the competitive-synth components;
- the complete `AnalogCharacterTests.cpp` suite: tolerance determinism, PSU
  sag/recovery, exponential VCA, output stage, multi-rate stability, 10 s soak
  and chip-slot personality;
- OPK plugin-level cases: 110-parameter registry and unique permanent IDs,
  bit-identical render determinism, min/max parameter extremes, MIDI
  note-on/off, oversized host blocks, mono fold-down, factory program recall,
  state round-trip (parameters + CC automation + mod matrix), truncated-state
  rejection, legacy v1 migration, CC learn/drive/clear and wavetable action
  audibility.

Two known upstream behaviours are kept explicit:

- `Analog: driven ladder at the cutoff clamp edge` is tagged `[!mayfail]`: the
  upstream `analog::Ladder` leaves the finite range at maximum drive and
  resonance. This reproduces with the original standalone
  `AnalogCharacterTests` build from `E:\VST PLUGINS\wavechip`, so it is an
  engine bug, not a port regression.

pluginval strictness 5 (Debug, in-process, GUI) passes on the built
`Wavechip.vst3`.
