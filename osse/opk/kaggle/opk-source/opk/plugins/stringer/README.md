# Stringer

OPK instrument plugin porting the FORME physically modelled guitar/bass engine
(`E:\VST PLUGINS\stringer`) onto `opk::Plugin`. MIDI notes in, stereo out.

- `params.json` - 35 parameters and five meters (source of truth)
- `surface.json` - declarative UI layout, every parameter on a page
- `src/StringerPlugin.h` - the OPK plugin (engine, settings, MIDI, programs, state)
- `src/stringer/` - the engine headers from the stringer project
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Slices and scope: [`specs/stringer.md`](../../specs/stringer.md).

## Engine

`src/stringer/Engine.h`, `StringerTools.h` and `AnalogCore.hpp` come from the
stringer sources. `AnalogCore.hpp` is byte-identical to the pinned
`third_party/analog` copy. `Engine.h` and `StringerTools.h` are unchanged
except for their includes: the JUCE utility surface they used
(`jlimit/jmax/jmin`, `MathConstants`, `uint32`) is supplied by
`StringerCompat.h`, a minimal one-line-helper shim in the same style as the
beasty and temporal-delay ports. No JUCE is linked. Edit the engine upstream,
never here.

`DispersionBank::prepare()` runs the per-note allpass solve once in
`prepare()`; `reset()` (host activation) only clears state.

## Parameters

All 35 entries of `Params.h` `ParamIndex`, in exactly that order, lowercased
(`outputLevel` -> `outputlevel`). The `Param` enum indexes the same order, so
`raw(i)` is an array lookup; `params.json` order must never change. Ranges,
defaults and choice lists come from `paramDesc()`.

## MIDI

- note on/off (velocity-0 note-on is a note-off)
- all-notes-off / all-sound-off (CC123 / CC120)
- pitch bend: MIDI status `0xE0` (14-bit) and the VST3 legacy CC 129
  (7-bit MSB)
- 12-string course pairing, legato retarget and per-string voice stealing as
  in the original

## Programs

The seven factory patches of the JUCE build (`Acoustic Fingerstyle`,
`Acoustic Strum`, `12-String`, `Nylon-ish`, `Electric Clean`, `Electric
Crunch`, `Bass`) are host-visible programs. Recall resets every parameter to
its default first, then applies the preset overrides, so the result is
deterministic.

## State

Payload v1 is `magic "STRG" + u32 count + (stableId, normalised value) per
parameter + u32 program + u8 modified`. The adapter chunk header carries the
version and CRC-32. A payload that ends after the parameter entries keeps
program 0 and a clean modified flag.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_stringer opk_stringer_tests
.\build\msvc-debug\plugins\stringer\opk_stringer_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Stringer.vst3`.

## Validation

- Catch2: 24 cases / 526 assertions, all passed (`opk_stringer_tests.exe`,
  run 2026-12-12) - all original DSP and analog groups, preset-bank contract,
  parameter surface, state round-trip, determinism, extremes, mono/empty
  blocks, MIDI, scope/meters.
- pluginval strictness 5 (Debug, in-process): **SUCCESS** (recorded).

## Status

- UI: four pages (Instrument, Performance, Pickups, Output) covering all 35
  parameters, presets, keys, scope, meters and a live body-admittance response
  curve.
- The original WebView canvas (instrument drawing, fretboard, graphs) has no
  OPK surface widget; the sounding-note map is still in `uiStateJson()`.
