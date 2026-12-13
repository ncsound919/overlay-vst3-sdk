# Wavechip

OPK synth plugin porting the JUCE plugin `E:\VST PLUGINS\wavechip` (VectorChip)
onto `opk::Plugin`. Instrument (no audio input): MIDI notes in, stereo
wavetable + chip synthesis out.

- `params.json` - 110 parameters and output meters (source of truth)
- `surface.json` - eight-page declarative UI, every parameter on a page
- `src/WavechipPlugin.h` - the OPK plugin (voice allocator, Fuse/Vector chain,
  mod matrix, CC automation, MIDI, programs, state)
- `src/wavechip/` - byte-identical copies of the JUCE-free `native/DSP` engine
- `src/WavechipPluginTests.cpp` - Catch2 tests
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Slices and scope: [`specs/wavechip.md`](../../specs/wavechip.md).

## Engine

Eight polyphonic slots, each `WavetableVoice` + `ChipCore` + `FuseEngine` +
`VectorMixer`, followed by the `FxRack` master chain and the `Arpeggiator`.
The DSP sources are unmodified copies of the upstream files (SHA-256 hashes in
`PROVENANCE.md`); edit them upstream, never here. `WavetableVoice.h`,
`ChipCore.h` and `FxRack.h` include `synth_foundation/SynthFoundation.h`; that
path resolves through `opk_core`'s public `synth_foundation` dependency, so the
headers stay untouched.

## Parameters

All 110 entries of `VectorChipProcessor::createParameterLayout()`, in exactly
that order, with the JUCE IDs converted to lowercase snake_case
(`filterCutoffHz` -> `filter_cutoff_hz`). The `Param` enum indexes the same
order. Ranges and defaults are the APVTS values (the host-visible surface), not
the DSP's internal table. Choice parameters are `min 0 .. max N-1` with their
option lists in `surface.json`.

## MIDI

- note on/off (velocity-0 note-on is a note-off, as in JUCE), poly or mono with
  the original note-stack behaviour
- pitch wheel (`0xE0` and the VST3 legacy CC 129 MSB form), mod wheel (CC1)
- all-notes-off / all-sound-off (CC123 / CC120)
- the arpeggiator (Up, Down, Up/Down, Random, Chord; gate, octaves)

Events are handled block-aligned, exactly like the original, which drains its
MIDI ring before rendering.

## CC automation

Each parameter can be driven by one MIDI CC with a normalised sub-range
(`min`/`max`), an optional slew in ms and a learn mode, exactly like
`VectorChipProcessor::applyCcAutomation`: a controller sets a target once per
block, the target slews at block rate and the ramp is seeded from the live
value. The UI's `automation` widget (Mod page) edits it through `uiAction`:

- `automation.learn` - payload is the parameter id; the next incoming CC binds.
- `automation.set` - `id=<param>;cc=<n>;min=<0..1>;max=<0..1>;slew=<ms>`.
- `automation.clear` - payload is the parameter id.

The plugin cannot open/close host gestures itself (the adapter owns
`beginEdit`/`performEdit`), so a DAW does not record CC moves as automation;
the sound is identical.

## Mod matrix

Eight slots (`source`, `destination`, `depth`, `enabled`, `bipolar`, `curve`),
evaluated once per block against 22 destination offsets - the same sources
(LFO 1/2, filter/mod envelopes, amp envelope, velocity, mod wheel, aftertouch,
macros 1-8) and the same destination aliases as the JUCE build. OPK's surface
schema has no mod-matrix widget, so it is edited through `uiAction` and
reported in `uiStateJson`:

- `modmatrix.set` - `slot=<0..7>;source=<id>;destination=<id>;depth=<-1..1>;enabled=<0|1>;bipolar=<0|1>;curve=<linear|exp+|exp-|bipolarExp>`
- `modmatrix.clear` - resets all slots.

## Wavetable and Wave RAM

The upstream editor streams wavetable frames from React; the OPK surface has
no wavetable canvas. The plugin starts from a built-in sine cycle and accepts:

- `wavetable.load` - payload is 2048 whitespace/comma-separated floats.
- `wavetable.sine` / `wavetable.saw` - built-in cycles.
- `waveram.set` - 32 comma-separated nibbles (0..15) written to every chip slot.

## Programs and state

The six factory presets of the JUCE build are host programs (`Init`,
`Classic Chip Lead`, `Wide Vector Pad`, `Dirty Bass`, `Ambient Drift`,
`Arp Pluck`); recall resets to defaults first, then applies the overrides.

State payload v2 is `magic "WVC2" + (stableId, plain value) per parameter +
automation section + mod-matrix section`; a legacy `u32 count + entries`
payload migrates on load. Unknown parameters are skipped, and the adapter chunk
header carries the version and CRC-32.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_wavechip opk_wavechip_tests
.\build\msvc-debug\plugins\wavechip\opk_wavechip_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Wavechip.vst3`.

## Validation

- Catch2: 32 cases / 13149 assertions - 31 cases passed and one upstream-only
  case failed as expected (`[!mayfail]`: 5 assertions), run 2026-12-12 with
  `opk_wavechip_tests.exe`. The suite covers the whole upstream `DSPTests.cpp`
  and `AnalogCharacterTests.cpp`, plus OPK parameter-registry, determinism,
  min/max extremes, MIDI, oversized host blocks, mono fold-down, programs, CC
  automation, wavetable action and state round-trip/legacy-migration cases.
- pluginval strictness 5 (Debug, in-process, GUI): **SUCCESS** (recorded).
- The `[!mayfail]` case is `analog::Ladder` at the top of its cutoff clamp with
  maximum drive/resonance leaving the finite range. It reproduces with the
  original standalone `AnalogCharacterTests` build, so it is an engine bug
  rather than a port regression.

## Status

- UI: eight pages covering all 110 parameters plus XY pad, keyboard, scope,
  spectrum, stereo, meters, preset selector and the CC automation panel. The
  original free-form canvas views (3D wavetable, chip face, cable overlay, step
  sequencer) are not representable in OPK's declarative surface schema.
