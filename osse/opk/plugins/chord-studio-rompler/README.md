# Chord Studio Rompler

OPK instrument porting the JUCE plugin `chord-studio-rompler`
(`E:\VST PLUGINS\chord-studio-rompler`) onto `opk::Plugin`: a 16-voice
sample-playback rompler with loop / crossfade / granular / time-preserving
sustain, amp + filter envelopes, two LFOs, a 4-slot mod matrix, analog output
character, a chord progression engine, a cross-instance band relay and a
sample-pack library. MIDI notes in, stereo audio out.

- `params.json` - 111 parameters and 2 meters (source of truth)
- `surface.json` - declarative UI layout, every parameter on a page
- `src/ChordStudioRomplerPlugin.{h,cpp}` - the OPK plugin (parameter sync,
  MIDI, chord engine, transport, meters, scope, state, UI bridge)
- `src/rompler/` - the ported engine (voice, grain cloud, stretch, sample
  reader, chord engine, band relay, pack library, WAV/AIFF loader)
- `src/rompler/third_party/` - vendored signalsmith-stretch + signalsmith-linear
- `src/ChordStudioRomplerPluginTests.cpp` - Catch2 suite
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Spec and provenance: [`specs/chord-studio-rompler.md`](../../specs/chord-studio-rompler.md),
[`PROVENANCE.md`](../../PROVENANCE.md).

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `PluginProcessor` + APVTS layout | `params.json` -> `opk_params.generated.h`, atomic targets in the plugin |
| `SamplePlayerVoice` | `src/rompler/SamplePlayerVoice.*`: same read/loop/grain/stretch logic, envelopes, mod matrix, analog VCA path |
| `GrainCloud`, `SampleSource`, `SampleReader` | `src/rompler/GrainCloud.*`, `SampleSource.*` |
| `StretchStage` (signalsmith-stretch) | `src/rompler/StretchStage.*` with the vendored header |
| `RootNote`, `SampleAnalysis` | `src/rompler/RootNote.h`, `SampleAnalysis.*` (signalsmith FFT) |
| `PackLibrary` | `src/rompler/PackLibrary.*` (std::filesystem) |
| shared chord engine + band relay | `src/rompler/ChordProgression.*`, `BandCoordinator.*` |
| `AnalogCore.hpp` character | OPK's pinned `third_party/analog/AnalogCore.hpp` |
| `juce::ADSR`, TPT filter, limiter, Random, Synthesiser | framework-free equivalents in `src/rompler/` |
| `juce::AudioFormatManager` | WAV/AIFF decoding (`src/rompler/WavFile.h`); FLAC/OGG/MP3 unsupported |
| WebView2 HTML console | shared OPK React UI driven by `surface.json`, with `uiAction`/`uiStateJson` for the browser, packs and chord lists |
| Rompler standalone target | not ported (the task is the plugin) |

## Sample loading

OPK has no binary-resource mechanism, so nothing is embedded: load a sample or
bank folder from the UI file actions. `Load Bank Folder...` takes any audio
file in the folder and scans that folder; `Load Sample...` loads one file;
`Add Pack Root...` registers the file's folder as a pack root. Packs are
discovered under `%APPDATA%\Chord Studio Rompler\Packs` and the roots in
`%APPDATA%\Chord Studio Rompler\packs.json`.

## Parameters

111 parameters, all lowercase OPK IDs. The first 48 are the original APVTS
layout (same order, ranges, defaults, skews and choice lists); the rest map the
chord engine's global controls, band relay and 8 progression steps. See
[`docs/generated/chord-studio-rompler-params.md`](../../docs/generated/chord-studio-rompler-params.md).

## State

Payload v1 (`"CSR1"`): 111 parameter values by stable ID, the chord snapshot
(steps, velocity/probability/accent, current step), the sample folder and
sample path, browser index and current program. Sample files are reloaded from
disk when present.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_chord-studio-rompler opk_chord_studio_rompler_tests --parallel 1
.\build\msvc-debug\plugins\chord-studio-rompler\opk_chord_studio_rompler_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Chord Studio Rompler.vst3`.

## Validation

- Catch2: 40 cases, 3789 assertions - pass (Debug, twice).
- pluginval strictness 5 on the Debug VST3: **SUCCESS**.
- `bun tools/opk-port-check/check.ts chord-studio-rompler`: PASS.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
