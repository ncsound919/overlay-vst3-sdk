# DrumCore

TODO: one-line description of the ported plugin.

`drumcore` on OPK, ported from the JUCE plugin `<source path>`.

## Signal path

TODO: the processing chain.

## Parameters

`params.json` (instrument) - see
`docs/generated/drumcore-params.md`.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_drumcore opk_drumcore_tests
.\build\msvc-debug\plugins\drumcore\opk_drumcore_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/DrumCore.vst3`.

## Validation

TODO: record test counts and the pluginval verdict.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
