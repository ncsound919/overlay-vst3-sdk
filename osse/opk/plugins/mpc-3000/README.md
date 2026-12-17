# MPC 3000

OPK instrument port of the MPC3000 VST3 plugin
(`E:\VST PLUGINS\MPC3000`) onto `opk::Plugin`. Instrument (no audio input):
MIDI notes and host transport in, stereo MPC output.

- `params.json` - 54 parameters and 3 meters (source of truth)
- `surface.json` - declarative UI layout: every parameter and meter
- `src/Mpc3000Plugin.h` - the OPK plugin (engine wrapper, parameter sync,
  MIDI routing, state, import action)
- `src/mpc3000/` - the JUCE-free MPC3000 engine, copied unmodified
  (`include/`, `src/`, `vendor/signalsmith-{stretch,linear}`)
- `vst3/Mpc3000Vst3.cpp` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Spec and port scope: [`specs/mpc-3000.md`](../../specs/mpc-3000.md).

## What MPC3000 is

MPC3000 is a JUCE DAW standalone application **and** a VST3 plugin. The
standalone app is a desktop host shell (audio device, project browser, mixer and
editor windows); OPK has no standalone adapter, so that shell is out of scope.
The VST3 plugin is a JUCE processor around `mpc3000_engine` - a sampler, pad
bank, sequencer, mixer and MPC3000 output-stage model, plus a V53 CPU/panel/DSP
hardware emulation - and that engine is what this port brings to OPK.

The plugin's JUCE-only features (WebView2 editor, VST3 hosting of third-party
synths/effects, MIDI learn, the MPC importer/exporter UI) are not ported; the
engine's own import path is available through the surface's file action. See
the spec for the full in/out list.

## Engine

`src/mpc3000/` contains byte-identical copies of the MPC3000 engine (67 files,
SHA-256 tree hash in `PROVENANCE.md`); edit them upstream, never here.
`mpc3000_engine` builds the same source list as the upstream engine library, so
the sampler, sequencer, mixer, output stage, notation/chord/session-player
helpers and the V53/panel emulation all come across unchanged.

The plugin drives it through `mpc3000::EngineHost`:

- `Engine::applyParameter` - the 54 host parameters map onto the engine's own
  `ParameterStore` entries with the engine's own (linear or log) normalisation.
- `Engine::triggerPad` / `releasePad` - notes 36-127 address pads 0-91
  (GM drum start, the original `m_baseNote = 36`); notes below 36 go to the
  melodic path.
- `Engine::noteOnMelodic` / `noteOffMelodic` - the built-in ChipString synth
  (the default `activeSynth`); CC, pitch bend and channel pressure reach it too.
- `Engine::render` - interleaved stereo, rendered through a scratch buffer.

## Parameters

54 parameters, all lowercase OPK IDs: the exact curated host surface of the
original `MPC3000AudioProcessor::createHostParameters` (the engine's internal
store also holds 128 pads x 7 and per-strip EQ parameters, which the original
plugin never exposed to the host either). Ranges, defaults, units and the
engine's log scaling are the original `ParameterStore` specs; the full table is
in the spec and `docs/generated/mpc-3000-params.md` (generated).

`outstage.osfactor` and `outstage.deemphasis` are not automatable: changing the
oversampling factor re-prepares the output stage, which the engine itself marks
as "not a per-block automation target".

## MIDI

- Note-on 36..127 triggers pad `note - 36`; note-off releases it.
- Note-on below 36 is a melodic note for the active synth (ChipString by
  default); note-off releases it.
- Velocity 0 note-on is a note-off.
- CC, pitch bend and channel pressure are forwarded to ChipString.

## State

OPK payload v1 (`u32 magic "MP31" | u32 version | u32 count |
count x (u64 stableId, f32 plain) | transport | active synth | chip patch |
project snapshot`). Unknown parameter IDs are ignored on load, and parameters
missing from an older payload keep their current values. The project snapshot is
the engine's own JSON state (pads, mappings, programs, sequencer, parameter
store), so an MPC project restored this way keeps its pad programs.

## Standalone (Windows)

`opk_mpc-3000-standalone` is a native OPK app shell around the same plugin:
WASAPI output, WinMM MIDI input, the shared React UI in a WebView2 window, and
the MPC 3000 engine. Space toggles the sequencer transport (120 BPM).

```powershell
cmake --build build --target opk_mpc-3000-standalone
.\build\plugins\mpc-3000\opk_mpc-3000-standalone.exe
```

The UI host injects an in-memory `localStorage` fallback: WebView2 documents
served with `NavigateToString` have an opaque origin where `localStorage`
throws, and the React UI reads it during mount (symptom: black window, no
`ui.ready`). Evidence: `standalone/evidence/bridge.log` records the audio
device, UI `init` and meter ticks from a real run.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_mpc-3000 opk_mpc_3000_tests
.\build\msvc-debug\plugins\mpc-3000\opk_mpc_3000_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/MPC 3000.vst3`.

One plugin instance commits roughly 130-160 MB: the MPC3000 engine's DSP wave
RAM is a fixed 128 MB array, exactly as in the original. The test suite holds
one engine instance at a time and peaks at ~160 MB; run it on a machine with
that much memory free.

## Validation

- Catch2: 18 cases / 2164 assertions, all passed (`opk_mpc_3000_tests.exe`,
  first run 2026-12-12; re-run 2026-12-16 after syncing the engine's latest
  channel-strip and output-stage fixes) - parameter surface against the engine
  catalogue, defaults, application, choices, silence, melodic and pad playback,
  note release, MIDI, extremes, determinism, state round-trip and rejection,
  mono downmix, oversized blocks, meters, latency and the import action.
- pluginval strictness 5: **SUCCESS** (re-run 2026-12-16 on the rebuilt VST3).

## Status

- Not ported: the standalone DAW application, the WebView2 editor, VST3
  hosting, MIDI learn and the JUCE MPC importer/exporter. The engine importer is
  exposed as the surface's `file.import` action.
