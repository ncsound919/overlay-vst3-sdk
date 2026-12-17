# Effecto

OPK effect porting the JUCE plugin `Effecto` (`E:\VST PLUGINS\Effecto`) onto
`opk::Plugin`: a performance engine that captures the input into a 4-second
ring and plays multi-effect gestures from 24 pads (MIDI C1..B2).

- `params.json` - 55 parameters and 4 meters (source of truth)
- `surface.json` - declarative UI layout (6 pages, every parameter)
- `src/EffectoPlugin.h` - the OPK plugin (parameter sync, MIDI, transport,
  meters, scope, filter response, state, UI bridge)
- `src/effecto/Engine.h` - the ported perform engine
- `src/effecto/FactoryBank.h` - the 24 factory gestures and default chain
- `src/EffectoPluginTests.cpp` - Catch2 suite
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Spec and provenance: [`specs/effecto.md`](../../specs/effecto.md),
[`PROVENANCE.md`](../../PROVENANCE.md).

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `PluginProcessor` + APVTS layout (54 params) | `params.json` -> `opk_params.generated.h`, atomics in `EffectoPlugin` (+ `dictator` as param 55) |
| `Source/Engine.h` (1566 lines) | `src/effecto/Engine.h`: the same perform engine, bank, lanes and 15 modules |
| `juce::AudioBuffer` ring | two fixed `std::vector<float>` channels |
| `juce::String`/`StringArray` bank | fixed char arrays + a module bitset (POD bank) |
| `juce::SpinLock` routing + atomic `shared_ptr` bank | seqlock snapshots, no locks or frees on the audio thread |
| `juce::Random`-free seeded xorshift | seeded xorshift (kept, deterministic) |
| `juce::MidiBuffer` | `opk::Event` list |
| WebView2 React editor | shared OPK React UI driven by `surface.json` |
| Standalone demo loop | Not ported: an OPK effect always processes the host's audio |

## Pads

MIDI notes 24..47 trigger slots 0..23 (C1..B2), matching the original. Note-off
follows each gesture's release mode (cut / finish / hold / grid). The Pads page
also has a trigger button per slot, a panic button and a factory-bank restore.

## Notes

- 4-second capture ring at the host rate; zero latency.
- The output limiter holds -0.1 dBFS no matter what the chain or trim does.
- `sync` follows the host tempo (or free-runs at 90 BPM); `macrorate` scales
  gesture speed; `intensity` and `dictator` scale lane depth.
- The gesture bank is part of the state, so a reloaded project keeps its pads.

## State

Payload v1 (`"EF01"`): 55 parameter values by stable ID, the module chain and
bypass list, and every present gesture (name, modules, length, release, lanes
with shape and points). The OPK CRC chunk rejects corrupted data.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_effecto opk_effecto_tests
.\build\msvc-debug\plugins\effecto\opk_effecto_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Effecto.vst3`.

## Validation

- Catch2: 27 cases, 402 assertions - pass (Debug, twice).
- pluginval strictness 5 on the Debug VST3: **SUCCESS**.
