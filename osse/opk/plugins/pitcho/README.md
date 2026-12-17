# PitchO

OPK port of the PitchO JUCE plugin
(`C:\Users\Asus\Downloads\pitch o\PitchO`). No JUCE code remains.

**Status: slice 3** - the shifter and harmonizer engine runs on `opk::Plugin`
with all 78 parameters, versioned state, meters and MIDI note/bend/hold input;
the original React UI is embedded as an `UI_BUNDLE` over OPK's WebView2 bridge;
and cross-instance pitch sync, MIDI learn, A/B compare and the six factory
programs are ported. See `opk/specs/pitcho.md`.

## Signal path

```
input -> dry/wet (latency aligned) -> pitch shifter (phase vocoder | granular)
      -> or harmonizer (8 voices, MIDI | diatonic) -> mix -> output gain
```

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `Source/DSP/*.h` (JUCE-free engine) | `src/dsp/` - adopted unchanged |
| 78-parameter APVTS layout | `params.json` -> `opk_params.generated.h` |
| `processBlock` (slicing, dry ring, MIDI/MPE, hold) | `src/PitchOPlugin.h` |
| APVTS XML state | OPK versioned + CRC chunk keyed by stable parameter IDs |
| Level / pitch / note readouts | OPK meters |
| Web editor | the React app as a single-file `UI_BUNDLE`; `juce-framework-frontend` replaced by the clean-room `ui/src/opkBridge.ts` over OPK's bridge protocol |
| `PitchSync.h` (shared-memory seqlock) | `src/PitchSync.h` on raw Win32/POSIX shm |
| A/B compare, factory presets, MIDI learn | Parameter snapshots, six OPK programs, a CC map in state |

## Build and test

From the OPK root, in an MSVC environment:

```powershell
cmake -S . -B build/pitcho-msvc -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/pitcho-msvc --target opk_pitcho opk_pitcho_tests
ctest --test-dir build/pitcho-msvc -R pitcho --output-on-failure
```

The VST3 bundle lands under `build/pitcho-msvc/VST3/Release/PitchO.vst3`.

The embedded UI is rebuilt separately (it needs node_modules, not the C++ toolchain):

```powershell
cd ui
npm install
npm run build    # tsc, vite, then assemble.mjs -> dist/ui.html
```

## Validation

- `opk_pitcho_tests` (Catch2, MSVC Release, `/W4`): **19 cases, 169 assertions, all pass**.
- `ui/tests` (node --test): **18 tests**, including the bridge protocol contract.
- Framework suites after the core changes: `opk_core_tests`, `opk_vst3_tests`,
  `opk_hello_analog_tests` all pass.
- `pluginval` 1.0.4 strictness 5 and 10 on the built bundle (44.1/48/96 kHz,
  blocks 64/512/2048, rtcheck enabled): **SUCCESS** at both levels.
- `bun tools/opk-codegen/codegen.ts --check` and `bun tools/opk-port-check/check.ts pitcho`: pass.

Results are also recorded in `docs/AUDIT-v0.1.md`.

## Known gaps

- Quality changes apply at the next `prepare()`.
- Pitch sync assumes exactly one Master instance.
- Preset save/load uses the adapter's file-based state chunk.

The note channel, MIDI-learn host reporting and undo/redo gaps were closed in
the framework: `opk::Event::channel`, the plugin `ParamChangeQueue` drained into
VST3 `outputParameterChanges`, and a coalescing undo stack in the plugin.
