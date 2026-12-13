# Resonance Piano

OPK synth plugin wrapping `resonance::PianoEngine` from the Resonance workspace
project (`resonance/plugin/Source/PianoEngine.hpp`). Instrument (no audio
input): MIDI notes in, stereo piano out.

## Engine

- Physical piano model: hammer/string excitation, modal banks (string,
  sympathetic, duplex, soundboard), soundboard and lid filtering, microphone
  placement, analog master stage.
- 14 pre-allocated voices; the pool and all delay lines/buses are built in
  `prepare()`, never on the audio thread.
- Note events keep their sample offsets: the block is rendered in segments
  split exactly at each note event.
- `EngineExtras` carries the string-level extras (bell partials, clav switches);
  defaults are used for now.

The engine tree is located with the `OPK_RESONANCE_DIR` CMake cache variable
(default `../../../../resonance/plugin/Source`).

## Parameters

All nine piano IDs are passed through unchanged to the engine's `ParamMap`,
plus pedal and output level:

| Param | Range | Default |
|---|---|---|
| `piano.hammer_hardness` | 0..100 | 58 |
| `piano.inharmonicity` | 0..10 | 2.9 |
| `piano.unison_detune` | 0..12 ct | 0.7 |
| `piano.soundboard_warmth` | 0..100 | 72 |
| `piano.lid_angle` | 0..60 deg | 48 |
| `piano.sympathetic_res` | 0..100 | 64 |
| `piano.mic_close_y` | 0.2..2.5 m | 0.85 |
| `piano.mic_room_y` | 1..4.5 m | 2.4 |
| `piano.pedal_una_corda` | 0..1 | 0 |
| `pedal` | bool | off |
| `level` | 0..1.5 | 0.8 |

`ParamMap` is updated in place and `PianoEngine::setParams` is called only
when a value actually changed (it copies the map internally).

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_resonance-piano opk_resonance_piano_tests
.\build\msvc-debug\plugins\resonance-piano\opk_resonance_piano_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Resonance Piano.vst3`.

## Validation

- VST3 SDK validator: **47/47 passed** (recorded).
- Catch2: 6 cases / 56 assertions, all passed
  (`opk_resonance_piano_tests.exe`, run 2026-12-12): determinism, audible
  note, damping after note off, hammer response, extreme values, state
  round-trip.
- pluginval strictness 5 (Debug, in-process): SUCCESS.

## Status

- Not yet: shared UI bundle rebuild (blocked by a TSX error in `opk-ui`),
  AAX build, the other Resonance engines (Rhodes, Wurlitzer, Clavinet, Bells)
  and sustain-pedal MIDI (CC64) routing.
