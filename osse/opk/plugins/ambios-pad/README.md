# Ambios Pad

OPK synth plugin wrapping `ambios::PadEngine` from the Ambios workspace project
(`Ambios/PadEngine.h`). Instrument (no audio input): MIDI notes in, stereo pad
out.

## Engine

- 8-voice polyphony, up to 7 unison oscillators per voice.
- Band-limited wavetable oscillator, 8 morphable frames, 10 mip levels.
- Per-oscillator analog motion, sub oscillator, ADSR envelope.
- Real-time safe: `prepare()` builds tables; `process()` and note handling do
  not allocate.
- The wavetable set is built once per sample rate and shared across `prepare()`
  calls.

The engine tree is located with the `OPK_AMBIOS_DIR` CMake cache variable
(default `../../../../Ambios`, i.e. `E:/VST PLUGINS/Ambios`).

## Parameters

| Param | Range | Default | PadEngine field |
|---|---|---|---|
| `morph` | 0..1 | 0.3 | `morph` |
| `detune` | 0..60 ct | 14 | `detuneCents` |
| `unison` | 1..7 | 5 | `unison` (rounded) |
| `stereo_spread` | 0..1 | 0.7 | `stereoSpread` |
| `sub_level` | 0..1 | 0 | `subLevel` |
| `motion` | 0..1 | 0.3 | `motion` |
| `attack` | 0.002..10 s | 1.5 | `attackSec` |
| `decay` | 0.01..10 s | 2 | `decaySec` |
| `sustain` | 0..1 | 1 | `sustain` |
| `release` | 0.01..15 s | 3 | `releaseSec` |
| `level` | 0..1.5 | 0.7 | `level` |

Note events are forwarded sample-accurately through `PadEngine::process`'s
`NoteEvent` overload.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_ambios-pad opk_ambios_pad_tests
.\build\msvc-debug\plugins\ambios-pad\opk_ambios_pad_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Ambios Pad.vst3`.

## Validation

- VST3 SDK validator: **47/47 passed** (recorded).
- Catch2: 6 cases / 56 assertions, all passed
  (`opk_ambios_pad_tests.exe`, run 2026-12-12): determinism, audible note,
  release decay, morph response, extreme values, state round-trip.
- pluginval strictness 5 (Debug, in-process): SUCCESS.

## Status

- Not yet: shared UI bundle rebuild (blocked by a TSX error in `opk-ui`),
  AAX build, modulation matrix (`ParamModCore`) integration.
