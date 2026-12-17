# 808 Designer

OPK port of the 808 Designer JUCE plugin
(`E:\VST PLUGINS\808-Designer\source\808-designer`). No JUCE code remains.

## What was ported

- The full 808 voice (oscillator, sub, noise, decay/pitch envelopes) and the
  effects chain, in `src/Designer808Dsp.h`.
- The sample layer (loading, playback) in `src/Designer808Sample.h` with a
  non-owning sample view instead of `juce::AudioBuffer`.
- All 62 parameters in the original order and ranges (`params.json`).
- The factory presets and the state chunk (OPK versioned state).
- The analog character stage via OPK's `third_party/analog`.

## UI

`surface.json` exposes every parameter plus the keybed. The console actions
from the original web UI are `uiAction`s: `loadSample` (file widget),
`clearSample`, `randomize` and `init`.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_808-designer opk_808_designer_tests
.\build\msvc-debug\plugins\808-designer\opk_808_designer_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/808 Designer.vst3`.

## Validation

- Catch2: 25 cases, 26,742 assertions, pass (run twice).
- pluginval strictness 5 (Debug, GUI): pass.
