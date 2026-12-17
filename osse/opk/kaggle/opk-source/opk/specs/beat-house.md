# Spec: Beat House port

OPK plugin `plugins/beat-house`, ported from BeatHouse at
`E:\VST PLUGINS\BeatHouse`. Instrument: MIDI notes and an internal
transport-synced sequencer in, stereo percussion out.

## Goal

Move BeatHouse's drum system onto `opk::Plugin`. BeatHouse is a JUCE DAW/host
with no plugin target and no parameter layout; its drum engine
(`source/packages/drum-engine`) is already JUCE-free, so it is vendored
unchanged and the port re-implements only what OPK needs:

- an audio source for the pads (BeatHouse routes MIDI to the Percussion VST;
  OPK has no VST hosting) - a deterministic procedural voice bank;
- the real-time path (the original engine uses `std::vector` and the app
  stops its audio callback to publish patterns);
- the parameter surface (the engine's option structs become host parameters);
- state, MIDI mapping and the declarative UI.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Pad map | `packages/drum-engine/Pads.{h,cpp}` | Copied byte-identical; drives roles, channels and session-player pad picks |
| Groove/humanize | `GrooveEngine.{h,cpp}` | Copied byte-identical; applied when building the pattern |
| Pattern grid | `StepSequencer.{h,cpp}` | Copied byte-identical |
| Pattern generation | `DrumSessionPlayer.{h,cpp}` | Copied byte-identical; `generate()` drives the pattern |
| Loop container | `DrumClip.{h,cpp}` | Copied byte-identical; `bars`/`loop` fold the pattern, grid feeds the slicer |
| Chop layout | `ChopSlicer.{h,cpp}` | Copied byte-identical; slice count becomes the chop pad's round robin |
| Choke groups | `MuteGroup.{h,cpp}`, `MpcPadBank.{h,cpp}` | Copied byte-identical and tested; mirrored allocation-free by `BhPadBank` (test-proven equal) |
| Pad scheduling | `apps/desktop/Source/Core/DrumScheduler.{h,cpp}` | Copied byte-identical; timing math ported to `BhScheduler` (test-proven equal events) |
| Percussion voice | - | New: `src/BeatHouseKit.h`, one procedural voice per pad of the percussion map |
| UI layout | BeatHouse web UI pad/rack/player surfaces | Re-expressed as `surface.json` |

No JUCE code is copied. `src/beathouse` is byte-identical to upstream (tree
hash `D37C4704...` in `PROVENANCE.md`).

## Parameter layout

BeatHouse has no `createParameterLayout`; the parameters come from the engine's
own configuration points, so every value has a source:

- `GrooveEngine::Options` (`velocityLayers` 1-3, `roundRobin` 1-8,
  `microTimingMs`) -> `groove.*`.
- `DrumSessionPlayer::Options` (`key`, `bars`, `density` 0-2, `seed`) ->
  `player.*`. `genre` and `bpm` are metadata the original `generate()` never
  reads, so they are not parameters.
- `DrumClip` (`bars`, `loop`) -> `clip.*`; `autoScale` is stored metadata that
  never affected audio, so it is not a parameter.
- `DrumScheduler` (`bars` clamp 1-64, `enabled`) -> `seq.bars`, `seq.enabled`.
- `ChopSlicer::slice(clip, slicesPerBar)` and `MpcPadBank::assignSlices` ->
  `chop.slices_per_bar` (choice 2/4/8/16), `chop.pad`.
- `DrumScheduler::lowestPercussionNote` = 36 and the Percussion full-keyboard
  wrap -> `pads.base_note`, `pads.wrap`.
- `MuteGroup` assignments -> `choke.hats` (pads 10-16), `choke.cymbals`
  (pads 19-20).
- The 24-pad map -> `pad.01.mute` .. `pad.24.mute`.
- `kit.*` belongs to the port's voice bank: BeatHouse has no audio DSP of its
  own, so these are the only parameters not derived from the engine.

Deviations from source defaults, all deliberate:

- `seq.bars` defaults to 4 (the source scheduler defaults to 1) so the default
  4-bar session pattern plays as generated.
- `player.seed` is an int 1-65535 (the source seed is a 64-bit value;
  `0x5EED1234` cannot be represented exactly in float, the default is its low
  half `0x1234` = 4660).
- `groove.micro_timing` is bounded to +-20 ms (the source option is unbounded).

Pattern-shaping parameters (`groove.*`, `player.*`, `clip.*`, `chop.*`) are
`automatable: false`: hosts deliver them on the message thread through
`paramChanged`, where the pattern can be rebuilt. `seq.*`, `choke.*`, the pad
map and pad mutes are applied live from atomics on the audio thread.

## Process loop

1. `ScopedNoDenormals`; clear the output buffers.
2. `ParamValue` events -> atomic plain targets.
3. Consume the newest pattern snapshot from the SPSC ring (message thread
   builds patterns, audio thread never allocates).
4. Apply live scheduler/choke settings from the atomics.
5. Ported scheduler emits pad hits for this block.
6. Merge sequencer hits and MIDI notes by sample offset and render in
   segments; pad triggers go through the pad bank (choke + slice round robin)
   into the voice bank.
7. Publish peak meters, voice count, sequencer step and the scope ring.

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 - engine | Vendored DrumEngine + DrumScheduler, RT ports, procedural voices, 47 parameters, full surface, state, tests, pluginval 5 | **Done** |
| 2 - editable grid | Step-grid editor (needs a grid widget in `@opk/ui`) | Not started |
| 3 - DAW shell | Host/device/project/mixer features of the BeatHouse app | Out of scope (JUCE framework code) |

## Tests

`src/BeatHousePluginTests.cpp` drives both the bare engine and the plugin
through `opk::Plugin` (`PrepareContext{48000, 512}`): 24 Catch2 cases.

- The complete `DrumEngineTests.cpp` suite (pads, groove, step sequencer,
  session player, drum clip, chop slicer, mute group, pad bank), plus
  degenerate-input checks.
- `BhPadBank` vs `MpcPadBank+MuteGroup` over 500 random triggers: identical
  slices and released sets.
- `BhScheduler` vs `DrumScheduler` over 60 blocks including a transport seek:
  identical events (offset, pad, velocity, note-off).
- Scheduler timing (16th positions at 120 bpm), loop, seek flush, disabled
  state.
- Voice bank: every pad audible/finite, velocity scaling, choke tail cut,
  bit-identical deterministic render.
- Plugin: parameter registry matches `params.json` (count, order, defaults,
  unique wire IDs), note map + wrap + pad mutes + zero-velocity note-on,
  transport-driven sequencer (playing/stopped/disabled/seed changes), state
  round-trip and reject of a bad payload, bit-identical determinism, extreme
  parameter values finite and bounded, mono host output, meters, block-size
  independence.

pluginval strictness 5 (Debug, GUI) passes on the built `Beat House.vst3`.
