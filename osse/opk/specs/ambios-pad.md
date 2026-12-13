# Spec: Ambios Pad port

OPK plugin `plugins/ambios-pad`, wrapping `ambios::PadEngine` from the Ambios
workspace project at `E:\VST PLUGINS\Ambios` (`PadEngine.h`, with
`AmbiosDefs.h`). Instrument: MIDI notes in, stereo pad out.

## Goal

Bring the JUCE-free Ambios pad engine onto `opk::Plugin` as a playable synth
without changing the engine: the OPK layer owns parameters, note routing,
meters, scope and state, and the engine owns the sound.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Pad engine, wavetables, voice allocation | `Ambios/PadEngine.h`, `Ambios/AmbiosDefs.h` | Used as-is from the Ambios tree; not copied into the repo |
| Parameter set | `PadEngine` fields (`morph`, `detuneCents`, `unison`, ...) | Re-expressed in `params.json` (11 parameters) |
| Host shell | Ambios' own plugin wrapper | Replaced by `src/AmbiosPadPlugin.h` on `opk::Plugin` |
| UI | Ambios UI | Reconstructed as `surface.json` |

The engine tree is located with the `OPK_AMBIOS_DIR` CMake cache variable
(default `../../../../Ambios`, i.e. `E:/VST PLUGINS/Ambios`).

## Engine

- 8-voice polyphony, up to 7 unison oscillators per voice.
- Band-limited wavetable oscillator, 8 morphable frames, 10 mip levels.
- Per-oscillator analog motion, sub oscillator, ADSR envelope.
- Real-time safe: `prepare()` builds the tables; `process()` and note handling
  do not allocate.
- Deterministic: seeded PCG32 and 32-bit integer phase accumulators, with
  control updates on an absolute 16-sample grid.
- The wavetable set is built once per sample rate and shared across
  `prepare()` calls (`PadTables::build`).

## Parameters

11 parameters:

| Param | Range | Default | `PadEngine` field |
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

Values are smoothed with `synth_foundation::SmoothedValue` using each
parameter's `smoothMs`. Note events are forwarded sample-accurately through
`PadEngine::process`'s `NoteEvent` overload.

## Meters and scope

`out.l` and `out.r` peak meters (dB) and a stereo `opk::Scope` are published
every block.

## State

Payload v1: `u32 count | count x (u64 stableId, f32 normalised value)`. The
adapter chunk header carries the version and CRC-32. Unknown parameter IDs are
ignored on load; parameters missing from an older payload keep their current
values.

## Tests

`src/AmbiosPadPluginTests.cpp`, six Catch2 cases: determinism, audible note,
release decay, morph response, extreme values, state round-trip.

## Deviations

- Only the Pad engine of Ambios is ported; the other Ambios engines and the
  modulation matrix (`ParamModCore`) are not integrated.
- The React UI bundle has not been rebuilt (blocked by a TSX error in
  `opk-ui`); the plugin uses the declarative `surface.json`.
- pluginval and the AAX build have not been run for this plugin.

## Validation

- VST3 SDK validator: 47/47 passed (recorded in the plugin README).
- Catch2: 6 cases / 56 assertions, pass (`opk_ambios_pad_tests.exe`, run
  2026-12-12).
