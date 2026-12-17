# Spec: Self-Synth port

OPK plugin `plugins/self-synth`, ported from the JUCE plugin at
`E:\VST PLUGINS\Self-Synth`.
Instrument/generative system: MIDI in, stereo out; the engine generates and
plays its own progressions.

## Licensing

Upstream `Self-Synth` is AGPL-3.0-or-later. The owner (ncsound919) confirmed on
2026-12-12 that they own it and relicensed it for reuse in OPK. Attribution and
provenance stay in `PROVENANCE.md`; the vendored tree keeps its original
copyright headers.

## Goal

Move Self-Synth onto `opk::Plugin` without rewriting its core. The core is
already portable C++20 (`core/`), so it is vendored unchanged and the port
re-implements only the JUCE shell: parameter layout, `processBlock`, the step
clock, state serialization, UI commands and the bridge.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Core | `Self-Synth/core` (10 modules) | Copied to `plugins/self-synth/core`, unchanged sources |
| Shell | `shells/vst/source/PluginProcessor.*` | Re-expressed on `opk::Plugin` (`process` events, `ProcessContext` transport, `StateWriter`/`StateReader`) |
| Params | seed (int 1..999999) + 8 macros (0..1) | `params.json`, same ids and ranges |
| State | JSON v2 from `getStateInformation` | Kept byte-for-byte as a versioned string payload inside the OPK state chunk; v1/v2 guard and session restore preserved |
| UI | `ui/` React app | Custom per-plugin UI bundle (needs OPK custom-UI support); the existing app talks to `uiAction`/`uiStateJson` |
| Worker | generation/session advance in `workerLoop()` | Plugin-owned worker thread; audio thread only reads published progression slots |
| Packs | `packs/`, `models/` | User-local data dirs, not vendored |

## Architecture

- `core/` is vendored as its own CMake subtree; each module keeps its
  original `CMakeLists.txt` and target name (`selfsynth_*`). Dependencies are
  the same pinned third parties as upstream (chowdsp_fft, sqlite amalgamation,
  nlohmann_json, ed25519, WAMR). `SELF_SYNTH_DEPS_DIR` can point FetchContent at
  an existing checkout to build offline.
- The plugin shell maps `opk::Event` to the core's `note_on`/`note_off`,
  `ProcessContext.transport` to tempo/playing, and renders in step-sized
  chunks into the OPK `AudioBlock`.
- Host parameters are only what the JUCE build exposes: `seed` and the eight
  `macro*` parameters. Everything else is UI/session state, carried through
  `uiAction`/`uiStateJson` and the state payload.
- The progression handoff keeps the original three rotating shared slots; the
  audio thread only reads the active slot index.
- State is the original JSON document (version 2), stored through
  `StateWriter::writeString`; `loadState` applies the same version guard
  (1..2) and migration semantics.
- The UI is Self-Synth's own React bundle, not the shared OPK surface: the
  OPK WebView host needs a per-plugin UI asset hook for this.

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 - core | Vendor `core/`, wire the module CMake in OPK, run the core Catch2 suite | **Done** - 353/354 upstream cases (1.15M assertions); the one miss is the stale `engine_reference.wav` golden (see Tests) |
| 2 - shell | `opk::Plugin` shell: seed + 8 macros, MIDI, step clock, transport, engine render, mono fold, scope | **Done** |
| 3 - state | JSON v2 save/load, v1 -> v2 guard, session restore, determinism | **Done** |
| 4 - session | Worker thread: generation, next/keep/feedback, port-in, persistence, mixer/engine UI commands | **Done** - worker, command ring, patch recall, port-in, bar regeneration, the bridge command set, snapshot/mixer/visual/pack frames and WAV reference ingest |
| 5 - UI | Per-plugin custom UI bundle in the OPK WebView host + the Self-Synth React app on `uiAction`/`uiStateJson` | **Done** - `opk_add_vst3_plugin(... UI_BUNDLE <index.html>)` selects a per-plugin bundle; the Self-Synth React app is vendored under `ui/` and assembled to one file with a bridge shim |
| 6 - release | pluginval 5/10, e2e UI, packs/models data path, docs | **Done** - pluginval 5 and 10 pass, the UI e2e suite passes, docs updated |

Known limits: the bridge accepts WAV reference/one-shot uploads (the JUCE
build also decoded AIFF/FLAC/OGG/MP3 through JUCE); the UI's native file-chooser
path for references is not wired (ingest by bytes is); OPK note events carry no
MIDI channel, so parts route by register (the JUCE shell's channel-1 fallback).

## Tests

- Core: upstream `tests/*_test.cpp` (Catch2) compiled against the vendored core
  as `opk_self_synth_tests`: 353 cases / 1,157,587 assertions pass in Debug.
  The upstream `engine_reference.wav` golden predates the current engine (it was
  committed in the initial baseline while the engine kept changing) and misses
  by the same amount in Debug and Release, so `[golden]` is kept in the binary
  but excluded from ctest until it is regenerated upstream.
- Shell: `src/SelfSynthPluginTests.cpp` (`opk_self_synth_plugin_tests`): 10
  cases / 58 assertions - parameter count/order, generated session startup,
  note rendering, transport clock, bridge command routing, visual/pack frames,
  one-shot upload, reference ingest, state round-trip and restore convergence
  over `opk::Plugin`.
- UI: the vendored Self-Synth Playwright suite (20 specs) passes against the
  fake bridge; one patch-selection spec flakes under memory pressure and passes
  serially.
- pluginval on the built `Self-Synth.vst3`: strictness 5 **22/22** and
  strictness 10 **32/32** pass (with the custom UI bundle embedded).

## Build notes

- The core's third-party deps are the same pinned packages as upstream. Pass
  `-DSELF_SYNTH_DEPS_DIR=<dir with <dep>-src folders>` to build offline from an
  existing Self-Synth checkout.
- `-DSELF_SYNTH_PACKS_DIR=<packs>` enables the upstream pack scaffold test;
  packs are user-local content and are not vendored.
- The session log lives under `%LOCALAPPDATA%/SelfSynth` (override with
  `SELF_SYNTH_DATA_DIR`).
