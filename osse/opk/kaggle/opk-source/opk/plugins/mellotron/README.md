# Mellotron

Mellotron M400 tape-replay instrument: a 16-voice sample player over ten tape
racks, with a three-track (A/B/C) tape mix, wow/flutter, tape wear, tape
mechanics, saturation drive, stereo spread/detune, a Schroeder reverb and
half-speed mode.

`mellotron` on OPK, ported from the JUCE plugin at
`E:\VST PLUGINS\Mellotron\plugin` (engine `MellotronEngine.{h,cpp}`, processor
`PluginProcessor.{h,cpp}`) and its WebView UI at `E:\VST PLUGINS\Mellotron\ui`.
The DSP is the original re-expressed without JUCE; the shell is rewritten on
`opk::Plugin`. See `specs/mellotron.md` for the full port record and
deviations.

## Signal path

```
MIDI in -> 16-voice allocator -> 10 tape racks (A/B/C tracks read one shared
sample zone list) -> wow/flutter pitch wobble -> per-voice attack/release
envelope -> tape wear + mechanics noise -> tanh drive -> per-voice one-pole
tone filter -> A/B/C stereo spread -> volume -> Schroeder reverb -> stereo out
```

The engine is `src/mellotron/MellotronEngine.h`; racks are decoded by
`src/mellotron/RackLibrary.h` + `WavFile.h` and published to the audio thread
as an immutable snapshot.

## Parameters

`params.json` (instrument) - 20 parameters, listed in
`docs/generated/mellotron-params.md`.

## Samples

The original decoded `Mellotron Samples\<Rack>\*.wav` at startup. OPK has no
binary-resource mechanism, so the sample library is loaded from files through
the UI:

- **Library page -> "Load rack folder"**: pick any WAV inside a rack folder
  (`MK2 Violins/C3.wav`) or inside the base folder; the plugin loads that rack
  or every rack subfolder it finds.
- **Auto-detect**: searches `MELLOTRON_SAMPLES_DIR`, the original's workspace
  path (`E:/VST PLUGINS/Mellotron/Mellotron Samples`) and common relative
  paths.
- **Reload last folder / Unload samples**.

Only WAV is decoded (PCM 8/16/24/32, float 32/64, extensible). The shipped
library is 350 `.wav` files. Sample bytes are never stored in the plugin or the
host state chunk; the last folder path is saved so a reopened project reloads
them.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_mellotron opk_mellotron_tests
.\build\msvc-debug\plugins\mellotron\opk_mellotron_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Mellotron.vst3`.

## Validation

- `opk_mellotron_tests.exe`: **33 Catch2 test cases, 12795 assertions, all
  passing** (run twice, 2026-12-13).
- `pluginval --strictness-level 5 --validate-in-process
  build/msvc-debug/VST3/Debug/Mellotron.vst3`: **SUCCESS** (all tests,
  including editor, state, automation and bus checks).
- `bun tools/opk-port-check/check.ts mellotron`: **PASS**.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
