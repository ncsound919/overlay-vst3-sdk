# Mixology

OPK port of the Mixology JUCE plugin
(`E:\VST PLUGINS\Mixology\source\mixology`): the assistant mix console's
mastering strip - a peaking EQ, a feed-forward compressor, a lookahead limiter,
a reference A/B monitor, loudness/spectrum/onset analysis and the assistant
engine that resolves ChordStudio signal chains into
`chordstudio.overlay-session/v1` documents.

- `params.json` - 20 parameters and 25 meters (source of truth)
- `surface.json` - declarative UI, every parameter bound on a page
- `src/MixologyPlugin.h` - the OPK plugin (parameter sync, process loop,
  meters, scope, response, state, reference A/B, UI bridge)
- `src/mixology/Dsp/` - the plugin's JUCE-free DSP, reused from the JUCE source
- `src/mixology/Engine/` - chain resolver, mix console, ChordStudio bridge,
  overlay-session writer
- `src/mixology/Data/` - technique library, instrument presets, host capability
  catalogue
- `src/MixologyPluginTests.cpp` - Catch2 suite
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Spec and provenance: [`specs/mixology.md`](../../specs/mixology.md),
[`PROVENANCE.md`](../../PROVENANCE.md).

## Signal path

```
input -> peaking EQ (L/R) -> compressor (L/R) -> master gain + stereo balance
      -> lookahead limiter -> reference A/B mix -> fixed-latency pad
      -> unified standard layer (DC blocker + dry/wet)
      -> meters, scope, response, LUFS / spectrum / onset analysis
```

- `bypass` is bit-transparent: the buffer is returned exactly as it arrived.
- `pan` is a stereo balance (unity at centre), matching the original.
- The limiter delays the chain by its lookahead. The plugin reports the
  maximum lookahead (20 ms) as its latency and pads the output up to it, so
  host PDC never changes while `limit_lookahead` moves.
- The fleet's SuperComp/dyneq engines were considered for dynamics/EQ and not
  adopted: Mixology's own compressor and peaking EQ are already JUCE-free and
  their exact behaviour is the port contract (see the spec).

## What was ported

| JUCE plugin | OPK port |
|---|---|
| APVTS layout (20 parameters) | `params.json` -> `opk_params.generated.h`, atomics in `MixologyPlugin` |
| `PluginProcessor::processBlock` | `MixologyPlugin::process`: EQ -> comp -> gain/pan -> limiter -> reference -> pad -> unified layer -> analysis |
| `Source/Dsp/{Biquad,Compressor,Limiter,LufsMeter,SpectrumAnalyzer,OnsetDetector}.{h,cpp}` | `src/mixology/Dsp/`, reused (framework glue only where JUCE was included for `ScopedNoDenormals`) |
| `Source/Dsp/ReferencePlayer.h` | Re-expressed without JUCE; a hazard-pointer swap replaces the spin lock the audio thread used to try-lock |
| `Source/Engine/*` + `Source/Data/*` | `src/mixology/{Engine,Data}/`, copied unmodified except `OverlaySessionWriter`'s `juce::var` JSON, re-expressed with a small local JSON writer |
| APVTS XML state (`StateBlob`) | OPK versioned CRC chunk: parameter values by stable ID + the reference file path |
| WebView React console | Shared OPK React UI driven by `surface.json`; assistant actions through `uiAction`/`uiStateJson` |
| `tests/MixologyTests.cpp` | Re-expressed in Catch2 plus determinism, extremes, latency, mono, allocation, meters, response and UI cases |

## Parameters

20 parameters, all lowercase OPK IDs, in the original APVTS order with the
original ranges, defaults and choice lists. The three `uni*` parameters keep
their meaning under snake_case IDs (`uni_mix`, `uni_oversample`, `uni_autogain`).
Groups: Equalizer, Dynamics, Limiter, Reference, Output, Autonomy, Utility,
Standard Layer. See [`docs/generated/mixology-params.md`](../../docs/generated/mixology-params.md).

## Reference A/B

`ab_source` crossfades between the processed mix (A) and a reference file (B),
`ab_match` level-matches B to A's integrated loudness and `ab_ref_gain` trims it.
The reference is loaded from the surface's file action (`load_reference`) and
played back through a WAV decoder at the file's own rate, interpolated to the
host rate, delayed by the chain latency so the two paths line up. WAV (PCM
8/16/24/32, float 32/64, extensible) is supported; other formats are rejected
with a message. Memory is bounded to 16,777,216 frames per channel.

## Assistant

The assistant engine is the original `ChainResolver` + `OverlaySessionWriter`
logic. `uiStateJson` reports the masking proposals, the plan status, the
reference, the autonomy mode, the control targets, a session summary and the
ChordStudio bridge queue. `uiAction` handles `load_reference`,
`clear_reference`, `apply_plan`, `revert_plan`, `measure`,
`apply_proposal:<id>` and `skip_proposal:<id>`.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_mixology opk_mixology_tests
.\build\msvc-debug\plugins\mixology\opk_mixology_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Mixology.vst3`.

## Validation

- Catch2: **23 test cases, 377 assertions - all pass** (Debug, run twice).
- pluginval strictness 5 on the Debug VST3 (in-process):
  **SUCCESS**.
- `bun tools/opk-port-check/check.ts mixology`: **PASS**.
- `bun tools/opk-codegen/codegen.ts` and
  `bun run --cwd ui/packages/opk-ui build`: both clean.

## Deviations

| Original | Port | Why |
|---|---|---|
| Latency = current lookahead, updated from the editor timer | Fixed latency = maximum lookahead, output padded | OPK's adapter has no latency-change notification; constant PDC is correct in every host |
| Analysis (LUFS/FFT/onset) only while the editor is open | Runs every block | OPK has no editor-presence signal in the plugin; meters are lock-free and cheap |
| Unified layer only while the editor is open | Runs every block | Same reason |
| Reference file via `juce::AudioFormatManager` (wav/aif/flac/mp3) | WAV decoder, bounded to 16.7 M frames | JUCE is banned and OPK has no audio-format dependency; WAV is the reference format |
| Reference buffer behind a spin lock (audio thread try-locks) | Hazard-pointer swap, audio thread never locks | OPK RT rule |
| Editor proposals used `808_sub` as source and lead vocal as sibling (never produced a dip) | Lead vocal as source, 808 as sibling | The library only proposes when the source body sits in the sibling's danger band; the original pair never matched |

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
