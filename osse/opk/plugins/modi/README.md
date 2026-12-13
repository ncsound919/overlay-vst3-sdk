# Modi

OPK synth plugin porting the JUCE-free Modi engine (`E:\VST PLUGINS\modi\Source`)
onto `opk::Plugin`. Instrument (no audio input): MIDI notes in, stereo analog
synth out.

- `params.json` - 169 parameters and output meters (source of truth)
- `surface.json` - declarative UI layout, every parameter on a page
- `src/ModiPlugin.h` - the OPK plugin (engine, parameter sync, MIDI, state)
- `src/modi/` - byte-identical copies of `Dsp.h` and `AnalogCore.hpp`
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Slices and scope: [`specs/modi.md`](../../specs/modi.md).

## Engine

`src/modi/Dsp.h` and `src/modi/AnalogCore.hpp` are unmodified copies of the Modi
sources (SHA-256 hashes in `PROVENANCE.md`); edit them upstream, never here.
`ms::Engine` renders in 16-sample control-rate segments, allocates only in
`prepare()`, and is driven entirely through `ms::Params`.

`Dsp.h` includes `synth_foundation/SynthFoundation.h`; that path resolves
through `opk_core`'s public `synth_foundation` dependency, so the header stays
untouched.

## Parameters

All 169 entries of `ParameterIDs::all[]`, in exactly that order, lowercased
(`OSC1_RANGE` -> `osc1_range`). The `Param` enum indexes the same order, so
`raw(i)` is an array lookup; `params.json` order must never change. Ranges,
defaults and steps come from `ModiProcessor::createLayout()`; choice
parameters are `min 0 .. max N-1` with their option lists in `surface.json`.

`ModiPlugin::syncParams()` is a line-for-line port of the JUCE version,
including every clamp/round and the block-rate cutoff/master smoothing.

## MIDI

- note on/off (velocity-0 note-on is a note-off, as in JUCE)
- all-notes-off / all-sound-off (CC123 / CC120), sustain (CC64)
- pitch bend: MIDI status `0xE0` (14-bit) and the VST3 legacy CC 129
  (7-bit MSB, which is how the OPK VST3 adapter delivers pitch bend)

Rendering is sample-accurate around events: the block is split at each event
offset, exactly like `ModiProcessor::processBlock`.

## CC automation

Each parameter can be driven by one MIDI CC with a normalised sub-range
(`min`/`max`), an optional slew in ms and a learn mode, exactly like
`ModiProcessor::applyCcAutomation`: a controller sets a target once per block,
slews at block rate toward it, and seeds the ramp from the live value. The UI
surface exposes it through `uiAction` (message thread):

- `automation.learn` - payload is the parameter id; the next incoming CC binds.
- `automation.set` - `id=<param>;cc=<n>;min=<0..1>;max=<0..1>;slew=<ms>`.
- `automation.clear` - payload is the parameter id.

`uiStateJson()` returns `{"automation":{<id>:{cc,min,max,slew}}, "learning": <id|null>}`
and the Performance page's automation widget edits it. The plugin cannot
open/close host gestures itself - the adapter owns `beginEdit`/`performEdit` -
so a DAW does not record CC moves as automation; the sound is the same.

## Programs

The five factory presets of the JUCE build (`Init`, `Warm Pad`, `Pluck Bass`,
`Bright Lead`, `Ambient Drift`) are host-visible programs. Recall resets every
parameter to its default first, then applies the preset overrides, so the
result is deterministic. The Performance page has the preset selector.

## State

Payload v2 is `magic "MOD2" + (stableId, plain value) per parameter + sections`:

- `MOD_MATRIX` - schema v2 snapshot of the eight slots (src/dst/amt/offset/
  locked). The flat `MODn_*` parameters stay canonical, as in the JUCE build
  where APVTS ignores the child tree.
- `AUTOMATION_<param>` - the CC map (schema version 1: a version byte, then
  cc/min/max/slew per parameter). The pre-version payload still loads.

Unknown sections are skipped by size, so later fields stay forward compatible.
A v1 payload (bare `u32 count + entries`) migrates on load: parameters are kept,
parameters added since stay at their defaults and the automation map starts
empty - the same result as `APVTS::replaceState` in the original. The adapter
chunk header carries the version and CRC-32; `src/ModiPluginTests.cpp` covers
both the round-trip and the migration.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_modi opk_modi_tests
.\build\msvc-debug\plugins\modi\opk_modi_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Modi.vst3`.

## Validation

- Catch2: 37 cases / 619 assertions, all passed (`opk_modi_tests.exe`, run
  2026-12-12) - DSP blocks 1, 2, 4, 5, 8, 10-14, 16-18 from Modi's
  `dsp_test.cpp`, the whole analog-character suite, parameter order/count,
  state round-trip, determinism, mono fold-down, MIDI, factory programs, CC
  automation (sub-range/slew/learn/audible), automation state round-trip,
  v1 -> v2 migration and the UI scope feed.
- pluginval strictness 5 (Debug, GUI, programs): **SUCCESS** (recorded).

## Status

- UI: Performance page with preset selector, XY pad and on-screen keyboard, an
  Analysis page with scope and spectrum, and the CC automation panel (widget
  kind `automation`).
- Not yet: host gesture notification for CC-driven parameter moves (needs an
  adapter output-parameter-changes path), so DAWs do not record them as
  automation.
