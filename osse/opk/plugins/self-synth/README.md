# Self-Synth

OPK port of Self-Synth (`E:\VST PLUGINS\Self-Synth`): a generative music
instrument. MIDI in, stereo out; the engine generates and plays its own
progressions. The owner relicensed the AGPL-3.0 upstream code for OPK (see
[`specs/self-synth.md`](../../specs/self-synth.md) and `PROVENANCE.md`).

- `core/` - the portable Self-Synth core, vendored unmodified (10 modules:
  common, music, harness, taste, generator, analysis, log, session, engine,
  components)
- `src/SelfSynthPlugin.h` - the OPK plugin: engine, step clock, session worker,
  state, bridge commands
- `src/SelfSynthPluginTests.cpp` - host-free shell tests
- `params.json` - the nine host parameters the JUCE build exposes (`seed` +
  eight macros) and the output meters
- `surface.json` - declarative fallback UI layout (shared OPK UI)
- `ui/` - the vendored Self-Synth React UI and `assemble.mjs`, which produces the
  single-file bundle `ui/dist/index.html` (the plugin's own UI)
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)
- `tests/` - the upstream Catch2 suite (golden data + fixtures)

## Architecture

The core is unchanged; only the JUCE shell is re-expressed on `opk::Plugin`:

- `process()` maps OPK events to the core engine and runs the same bar/step
  clock as `PluginProcessor::processBlock`, splitting the block at step
  boundaries so triggers stay sample-accurate. Host tempo/transport comes from
  `ProcessContext`.
- A plugin-owned worker thread owns the `SessionRunner`, generation, taste
  feedback and SQLite session log. Progressions reach the audio thread through
  the original three rotating slots (the audio thread reads only the active
  slot index).
- The UI protocol is the original JSON message set, carried through
  `uiAction("bridge", <json message>)`; `uiStateJson()` returns queued worker
  frames (notices, ingest verdicts) or the session snapshot. The OPK bridge is
  pull-based, so the UI polls `requestVisual`.
- State is the original JSON document (version 2, with the v1 fallback and
  schema guard) written as one string into the OPK state chunk. Only played
  progressions are stored: the lookahead pool regenerates from the seed, so a
  load/save cycle round-trips exactly.
- The plugin ships its own UI bundle: `opk_add_vst3_plugin(... UI_BUNDLE ...)`
  picks `ui/dist/index.html` instead of the shared OPK React app.

## Build

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_self-synth opk_self_synth_tests opk_self_synth_plugin_tests
```

The core's third-party dependencies (chowdsp_fft, sqlite, nlohmann_json,
ed25519, WAMR) are the same pinned packages as upstream. To build offline from an
existing Self-Synth checkout:

```powershell
cmake --preset windows-msvc-debug "-DSELF_SYNTH_DEPS_DIR=E:/VST PLUGINS/Self-Synth/build/_deps"
```

Optional: `-DSELF_SYNTH_PACKS_DIR=<packs>` enables the upstream pack scaffold
test. The session log is written under `%LOCALAPPDATA%/SelfSynth` (override with
`SELF_SYNTH_DATA_DIR`).

## Test

```powershell
.\build\msvc-debug\plugins\self-synth\opk_self_synth_tests.exe "~[golden]"
.\build\msvc-debug\plugins\self-synth\opk_self_synth_plugin_tests.exe
```

The upstream `engine_reference.wav` golden predates the current engine and is
excluded from ctest; the recorded results are in Validation below.

## Validation

- Core suite (`opk_self_synth_tests.exe "~[golden]"`): 353 cases /
  1157591 assertions, pass on two consecutive runs (2026-12-12). One earlier
  invocation reported a single failed assertion (1157587 assertions) that did
  not reproduce.
- OPK shell suite (`opk_self_synth_plugin_tests.exe`): 10 cases / 58
  assertions, pass.
- pluginval strictness 5: 22/22 pass; strictness 10: 32/32 pass (recorded, on
  the built bundle).

## Build the UI

The UI bundle is a build artifact: `ui/dist/index.html` must exist before the
plugin embeds it (a placeholder is served otherwise).

```powershell
cd ui
bun install        # or npm ci; on Windows without symlink permission use bun
cd apps/plugin-ui
../../node_modules/.bin/vite build     # tsc -b first for type checking
cd ../..
node assemble.mjs  # inlines assets + injects the OPK bridge shim
```

`assemble.mjs` keeps the React app untouched: it defines
`window.selfsynth_native` and re-dispatches `plugin.state` frames as
`MessageEvent('message')`, which is the transport the protocol already expects.

The UI suite runs from `ui/`:

```powershell
bun x playwright test --workers=1
```

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
