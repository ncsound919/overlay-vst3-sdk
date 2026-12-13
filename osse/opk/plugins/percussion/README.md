# Percussion

OPK instrument port of the JUCE plugin Percussion
(`E:\VST PLUGINS\Percussion\source\PERCUSSION VST`) onto `opk::Plugin`.
Instrument (no audio input): MIDI notes and host transport in, stereo
percussion out.

- `params.json` - 31 parameters and 27 meters (source of truth)
- `surface.json` - declarative UI layout: every parameter and meter
- `src/PercussionPlugin.h` - the OPK plugin (parameter sync, MIDI, meters,
  scope, response, programs, state)
- `src/percussion/PercussionEngine.h` - the JUCE-free 24-pad drum engine
- `src/percussion/PercussionDsp.h` - JUCE-free csdsp primitives and the
  Freeverb reverb that replaces `juce::Reverb`
- `src/PercussionPluginTests.cpp` - Catch2 suite (original checks + OPK cases)
- `vst3/PercussionVst3.cpp` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Spec and port scope: [`specs/percussion.md`](../../specs/percussion.md).

## What Percussion is

Percussion is a 24-pad procedural drum instrument. Each pad (kicks, snares,
clap, rim, cowbell, seven hats, shaker, clave, ride, crash, tamb and three
toms) is synthesised from an oscillator, a sub oscillator, a metallic cluster,
noise and a click, shaped by an exponential envelope and an optional high
pass. It has 16 voices, per-pad choke groups, MPC-style performance features
(16 Levels, round robin, velocity layers, per-pad FX sends), internal note
repeat and arp driven by the host clock or the BPM parameter, a master
low-pass, a delay and reverb return, and an analog power-supply / output
transformer boundary.

The original UI is a React/Web Audio console in a WebView2 editor; the OPK
adapter embeds the shared OPK React UI, and the layout is re-expressed as
`surface.json`.

## Engine

`src/percussion/PercussionEngine.h` is the framework-free port of
`Source/Dsp/PercussionEngine.h`: the same pad table, voice synthesis, choke
logic, voice stealing, 16 Levels transfer, round-robin variants, velocity
layers, note repeat, arp, delay and reverb sends, master filter, safety
limiter and `analog::PowerSupply` / `analog::OutputStage` output boundary.
The analog stage comes from OPK's pinned `third_party/analog/AnalogCore.hpp`,
which is byte-identical to the source's `AnalogCore.hpp`.

JUCE-only pieces were re-expressed (see the spec for the full table):

- `juce::Random` -> `analog::Rng` (deterministic xorshift32),
- `juce::SmoothedValue` -> `synth_foundation::SmoothedValue`,
- `juce::Reverb` -> the fleet's JUCE-free Freeverb implementation,
- `csdsp::{Biquad, OnePoleHP, DelayLine, softClip}` -> local JUCE-free copies,
- `juce::AudioBuffer` / `juce::MidiBuffer` -> `opk::AudioBlock` and
  `std::span<const opk::Event>`.

## Parameters

31 parameters, all lowercase OPK IDs, in the original `createLayout` order:

| Group | IDs |
|---|---|
| Voice | `tune` `decay` `tone` `snap` `drive` `level` |
| Synthesis | `wave` `pitchdrop` `pitchdecay` `submix` `cutoff` `resonance` `glide` `glidetime` |
| Performance | `bpm` `noterepeat` `repeatrate` `levels` `levelsbase` `roundrobin` `velocitylayers` `arpmode` `arprate` `clocksync` |
| Delay / Reverb | `delaytime` `delayfb` `delayreturn` `reverbreturn` |
| Unified standard | `uni_mix` `uni_oversample` `uni_autogain` |

The full table is in the spec and in
`docs/generated/percussion-params.md` (generated).

`uni_*` mirrors the source's shared vst-unified layer. In the source workspace
that library is a no-op stub (`VstUnified.h` says so): an empty FX chain, a
passthrough auto-gain and oversampler, a DC blocker and the dry/wet mix. The
port reproduces exactly that observable behaviour and stores the oversample /
auto-gain parameters so the host surface matches the original.

## MIDI

- Note-on triggers a pad: `pad = (note - 36) mod 24`, so the whole keyboard
  plays and notes outside the 36..59 block wrap into it.
- Velocity 0 note-on is a note-off.
- Note-off releases the held-note bookkeeping (note repeat / arp); one-shot
  drum voices keep their body, as in the original.
- CC 123 (all notes off) clears every voice.

## State

OPK payload v1: `u32 magic "PRCS" | u32 version | u32 count |
count x (u64 stableId, f32 normalised) | u32 padCount |
padCount x (u8 muteGroup, f32 delaySend, f32 reverbSend)`. Unknown parameter
IDs are ignored on load and parameters added later keep their defaults. The
adapter wraps the payload in its CRC-checked OPKS envelope.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_percussion opk_percussion_tests
.\build\msvc-debug\plugins\percussion\opk_percussion_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Percussion.vst3`.

## Validation

- Catch2: **24 cases / 733 assertions, all passed** (`opk_percussion_tests.exe`,
  run twice on 2026-12-13) - the original suite re-expressed (note render,
  all-notes-off, state round-trip, mute groups, note repeat, 16 Levels, round
  robin, velocity layers, pad sends, host clock, delay/reverb returns, arp)
  plus OPK determinism, extremes, mono, oversized blocks, sample rates,
  meters/scope, response, programs, UI pad triggers, zero-allocation process
  and state validation.
- pluginval strictness 5 on `build/msvc-debug/VST3/Debug/Percussion.vst3`:
  **SUCCESS** (2026-12-13).
- `bun tools/opk-port-check/check.ts percussion`: **PASS**.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
