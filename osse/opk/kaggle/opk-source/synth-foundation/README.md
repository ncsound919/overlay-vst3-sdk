# synth-foundation

Small, reusable cross-cutting building blocks for synth upgrades across the workspace.

## Scope

This library is intentionally narrow: RT-safe utilities and contracts for sound-design controls. It is not a DSP engine and does not depend on JUCE.

## Modules

- `ParamMeta.h` - parameter metadata contract (id, range, default, smoothing, units).
- `SmoothedValue.h` - real-time-safe parameter smoothing.
- `ModMatrix.h` - real-time-safe modulation slot evaluation.
- `MacroMapper.h` - macro-to-destination mapping.
- `StateMigration.h` - simple versioned state migration helpers.
- `MidiUtils.h` - MIDI/frequency/dB/velocity/pitch-bend helpers.
- `AdsrEnvelope.h` - real-time-safe ADSR envelope.
- `Lfo.h` - real-time-safe LFO with common shapes and S&H.
- `Glide.h` - real-time-safe portamento/glide.
- `VoiceAllocator.h` - fixed-capacity voice allocation and stealing.
- `SynthFoundation.h` - convenience umbrella include.

## Rules

- No allocations, locks, I/O, logging, or exceptions in audio-path methods.
- Callers own memory/layout; library operates on spans/pointers passed in.
- Keep APIs small and explicit so synths can adopt incrementally.

## Build tests

```powershell
cmake -S shared/synth-foundation -B shared/synth-foundation/build
cmake --build shared/synth-foundation/build --config Release
ctest --test-dir shared/synth-foundation/build -C Release --output-on-failure
```
