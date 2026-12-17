# DrumCore

OPK instrument port of the JUCE plugin DrumCore
(`E:\VST PLUGINS\DrumCore\source\plugin`) onto `opk::Plugin`. Instrument (no
audio input): MIDI notes and pad triggers in, stereo drum output.

- `params.json` - 8 parameters and 3 meters (source of truth)
- `surface.json` - declarative UI layout: every parameter and meter
- `src/DrumcorePlugin.h` - the OPK plugin (parameter sync, MIDI/event
  dispatch, meters, scope, state)
- `src/drumcore/DrumKitEngine.h` - the JUCE-free realtime player (preset
  banks, 48-slot pool, hat choke, drum bus)
- `src/drumcore/` - DrumCore's JUCE-free DSP core copied verbatim
  (`drum/` headers plus `dmath`, `rng`, `json`, `wav`, `dsp`, `spec`, `voices`,
  `samples` and `presets` sources)
- `src/DrumcorePluginTests.cpp` - Catch2 suite (original checks + OPK cases)
- `vst3/DrumcoreVst3.cpp` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Spec and port scope: [`specs/drumcore.md`](../../specs/drumcore.md).

## What DrumCore is

DrumCore is a six-voice drum instrument: kick, snare, clap, closed hat, open
hat and tom. A patch describes each voice's synthesis (oscillators, noise,
metallic bank, envelopes, filters, drive), a drum bus, a pattern and optional
imported WAV layers. Voices are rendered offline by `drum::renderVoice` -
deterministically from the patch seed - and the plugin plays pre-rendered
buffers through a 48-slot pool with a hat choke and a saturating, soft-clipped
output bus.

The original UI is a React "Voice Lab" in a WebView2 editor. The OPK adapter
embeds the shared OPK React UI, and the plugin's real control surface is
re-expressed as `surface.json`.

## Engine

`src/drumcore/DrumKitEngine.h` is the framework-free port of the realtime half
of `PluginProcessor.cpp`:

- each factory preset is rendered once into its own bank (3 velocity layers per
  enabled voice), then read-only;
- a 48-slot pool plays the buffers with velocity-layer selection, per-voice
  gain/pan, oldest-slot stealing and the 4 ms open-hat choke;
- the drum bus applies glue saturation, DC blocking, the master/level trim and
  the soft-clip ceiling per sample.

The DSP core under `src/drumcore` is copied verbatim from the original
`source/core` (see `PROVENANCE.md`); it is already JUCE-free and uses its own
deterministic math, RNG and JSON. Nothing allocates, locks or throws on the
audio thread.

## Parameters

8 parameters, all lowercase OPK IDs, in the original `createParameterLayout`
order:

| Group | IDs |
|---|---|
| Kit | `preset` (19 factory presets, default `edm_kit`) |
| Output | `master` |
| Voice Levels | `level_kick` `level_snare` `level_clap` `level_hat` `level_hat_open` `level_tom` |

The full table is in the spec and in `docs/generated/drumcore-params.md`
(generated).

## MIDI

- Note-on 36 / 38 / 39 / 42 / 46 / 45 triggers kick / snare / clap / closed hat
  / open hat / tom.
- Velocity 0 note-on is not a hit.
- Note-off is ignored: every voice is a one-shot.
- CC 123 (all notes off) clears every slot.
- Surface pad buttons (`pad.01`..`pad.06`) trigger at velocity 0.9.

## State

OPK payload v1: `u32 magic "DRMC" | u32 version | u32 count |
count x (u64 stableId, f32 normalised)`. Unknown parameter IDs are ignored on
load and parameters added later keep their defaults. The adapter wraps the
payload in its CRC-checked OPKS envelope.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_drumcore opk_drumcore_tests
.\build\msvc-debug\plugins\drumcore\opk_drumcore_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/DrumCore.vst3`.

## Validation

- Catch2: **31 cases / 688 assertions, all passed** (`opk_drumcore_tests.exe`,
  run twice on 2026-12-13) - the original plugin checks and the original core
  checks for the vendored modules, plus OPK preset-bank switching, choke,
  velocity layers, slot-pool bound, determinism, extremes, mono, oversized
  blocks, sample rates, meters/scope, zero-allocation process and state
  validation.
- pluginval strictness 5 on `build/msvc-debug/VST3/Debug/DrumCore.vst3`:
  **SUCCESS** (2026-12-13).
- `bun tools/opk-port-check/check.ts drumcore`: **PASS**.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
