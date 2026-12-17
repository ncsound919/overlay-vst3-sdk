# Spec: Resonance Piano port

OPK plugin `plugins/resonance-piano`, wrapping `resonance::PianoEngine` from
the Resonance workspace project at `E:\VST PLUGINS\resonance`
(`plugin/Source/PianoEngine.hpp`, with `EngineTypes.hpp`). Instrument: MIDI
notes in, stereo piano out.

## Goal

Bring the Resonance physical piano model onto `opk::Plugin` without changing
the engine: the OPK layer owns the host parameter set, note routing, meters,
scope and state.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Piano engine | `resonance/plugin/Source/PianoEngine.hpp` | Used as-is from the Resonance tree |
| Engine types (`PhysicalVoice`, `ParamMap`, `EngineExtras`) | `resonance/plugin/Source/EngineTypes.hpp` | Used as-is |
| Parameter set | `PianoEngine`'s `ParamMap` keys | Re-expressed in `params.json` (11 parameters) |
| Host shell | Resonance's JUCE plugin wrapper | Replaced by `src/ResonancePianoPlugin.h` on `opk::Plugin` |
| UI | Resonance UI | Reconstructed as `surface.json` |

The engine tree is located with the `OPK_RESONANCE_DIR` CMake cache variable
(default `../../../../resonance/plugin/Source`).

## Engine

- Physical piano model: hammer/string excitation, modal banks (string,
  sympathetic, duplex, soundboard), soundboard and lid filtering, microphone
  placement, analog master stage.
- 14 pre-allocated voices; the pool and all delay lines/buses are built in
  `prepare()`, never on the audio thread.
- Note events keep their sample offsets: the block is rendered in segments
  split exactly at each note event.
- `EngineExtras` carries the string-level extras (bell partials, clav
  switches); defaults are used for now.

## Parameters

11 parameters. All nine piano IDs are passed through unchanged to the
engine's `ParamMap`, plus pedal and output level:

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

## Meters and scope

`out.l` and `out.r` peak meters (dB) and a stereo `opk::Scope`.

## State

Payload v1: `u32 count | count x (u64 stableId, f32 normalised value)`. The
adapter chunk header carries the version and CRC-32. Unknown parameter IDs are
ignored on load; parameters missing from an older payload keep their current
values.

## Tests

`src/ResonancePianoPluginTests.cpp`, six Catch2 cases: determinism, audible
note, damping after note off, hammer response, extreme values, state
round-trip.

## Deviations

- Only the piano engine is ported; the other Resonance engines (Rhodes,
  Wurlitzer, Clavinet, Bells) are not.
- Sustain-pedal MIDI (CC64) routing is not implemented; the pedal is a host
  parameter.
- `EngineExtras` keeps its defaults.
- The React UI bundle has not been rebuilt (blocked by a TSX error in
  `opk-ui`); the plugin uses the declarative `surface.json`.
- pluginval and the AAX build have not been run for this plugin.

## Validation

- VST3 SDK validator: 47/47 passed (recorded in the plugin README).
- Catch2: 6 cases / 56 assertions, pass (`opk_resonance_piano_tests.exe`, run
  2026-12-12).
