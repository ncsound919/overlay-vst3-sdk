# Perry Synth

Polyphonic subtractive synthesizer: two oscillators with unison/supersaw,
a multimode transistor-ladder filter, filter and amp envelopes, an LFO, sub,
noise and FM, a vinyl/tape character section (crackle, wow/flutter,
saturation, high/low cut), a one-shot sampler, an arpeggiator and an FX rack
(drive, filter, chorus, delay, reverb).

`perry-synth` on OPK, ported from the JUCE plugin at `E:\VST PLUGINS\Perry Synth`.

## Signal path

```
MIDI notes -> arp/chord -> 16-voice engine (2 osc + sub + noise + one-shot)
           -> multimode ladder filter (12/24 dB, 2x/4x oversampling)
           -> amp envelope -> stereo spread
           -> crackle + wow/flutter delay + saturation + vinyl filter
           -> FX rack (drive, filter, chorus, delay, reverb)
           -> analog output stage -> meters/scope -> stereo out
```

The DSP lives in `src/perry/Dsp.h` (engine) and `src/perry/AnalogCore.hpp`
(analog character primitives), both framework-free.

## Parameters

68 host parameters in `params.json` - see
`docs/generated/perry-synth-params.md`. The arp and FX racks were not host
parameters in the original either; their configuration is persisted in the
plugin state. The sample slots are driven by the surface's file actions
(`load.oneshot`, `load.crackle`, `clear.oneshot`, `clear.crackle`).

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_perry-synth opk_perry_synth_tests
.\build\msvc-debug\plugins\perry-synth\opk_perry_synth_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Perry Synth.vst3`.

## Validation

- Host-free suite: **28 Catch2 test cases, 27198 assertions, all passing**
  (`opk_perry_synth_tests.exe`, run twice with identical results).
- pluginval strictness 5 on `Perry Synth.vst3` (Debug, GUI, programs,
  automation, state): **SUCCESS**.
- Port gate: `bun tools/opk-port-check/check.ts perry-synth` - **PASS**.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```

Then rebuild the plugin so the embedded UI bundle is refreshed.
