# SuperComp on OPK

The SuperComp compressor as an OPK plugin: the ten circuit-model families from
the JUCE-free SuperComp DSP core behind OPK's parameter, meter and state model,
built by the VST3 adapter.

## Provenance

- DSP upstream: `C:\Users\Asus\Downloads\SuperComp\src\dsp` (the user's SuperComp
  project, namespace `supercomp::dsp`).
- `dsp/` is a pinned copy of upstream, taken 2026-12-15. Modified: nothing.
  Refresh by re-copying the tree; do not edit the copy in place.
- Plugin shell (`src/SuperCompPlugin.h`, `vst3/SuperCompVst3.cpp`), parameter
  schema and surface: written for OPK.

## Layout

```
params.json                31 parameters + 5 meters (opk-codegen source)
surface.json               declarative UI layout for the shared OPK React UI
generated/                 opk-codegen output (header + manifest)
src/SuperCompPlugin.h      opk::Plugin implementation over the DSP core
vst3/SuperCompVst3.cpp      VST3 entry point and factory
tests/                     host-free Catch2 tests
dsp/                       pinned SuperComp DSP library (SuperComp::dsp)
```

Parameters mirror the upstream JUCE plugin: model (10), input/threshold/ratio/
attack/release/knee/output, mode + secondary (model-specific option slots),
saturation (amount/mode/bias/enable), oversampling, quality tier, mix, auto
gain, bypass and the sidechain filter/detector set.

## Build

From the workspace root (`E:\VST PLUGINS\overlay-vst3-sdk`), in an MSVC
developer environment:

```powershell
cmake -S osse/opk -B osse/opk/build/verify-msvc
cmake --build osse/opk/build/verify-msvc --target opk_supercomp opk_supercomp_tests
```

The VST3 lands at
`osse/opk/build/verify-msvc/VST3/Release/SuperComp.vst3`.

Parameter code is generated (committed) from `params.json`/`surface.json`:

```powershell
bun tools/opk-codegen/codegen.ts
bun tools/opk-codegen/codegen.ts --check
```

## Validation

- `opk_supercomp_tests`: 5 Catch2 cases / 1150 assertions - processing with GR,
  model switching across all 10 models, constant latency + impulse alignment
  (all models x oversampling), mono sidechain with stereo audio, bypass
  finiteness. Pass.
- pluginval 2.0.0, strictness 10, headless: SUCCESS (includes allocations
  during process and parameter fuzzing).
- pluginval 2.0.0, strictness 10, GUI: SUCCESS (Editor, open editor whilst
  processing, editor automation, editor stress, DPI awareness). The shared OPK
  UI bundle is embedded and contains the SuperComp surface.

## Notes

- Latency is a constant reported value for every model / oversampling /
  lookahead setting; the plugin compensates model latency differences
  internally, so host PDC never has to change.
- Model/oversampling/lookahead switches are click-safe (8 ms fade to silence,
  switch, fade back).
- The UI follows host automation and state restores (init, `param.changed` and
  the tick `changed` list); it never pushes those values back.
