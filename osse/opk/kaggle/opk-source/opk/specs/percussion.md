# Spec: Percussion port

OPK plugin `plugins/percussion`, ported from the JUCE plugin `Percussion`
(`E:\VST PLUGINS\Percussion\source\PERCUSSION VST`). Instrument: MIDI notes and
host transport in, stereo percussion out.

## Goal

Percussion is a 24-pad procedural drum instrument: every pad (808/909/acoustic
kicks, snares, clap, rim, cowbell, seven hats, shaker, clave, ride, crash, tamb,
three toms) is synthesised from oscillators, noise, a metallic cluster and a
click, with 16 voices, per-pad choke groups, MPC-style performance features
(16 Levels, round robin, velocity layers, per-pad FX sends), an internal note
repeat and arp, a master low-pass, a delay and reverb return, and an analog
power-supply / output-transformer boundary.

The port keeps the parameter layout, the process loop and the engine
algorithm-for-algorithm on `opk::Plugin`; the WebView2 console is re-expressed
as a declarative `surface.json`.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter layout | `Source/PluginProcessor.cpp::createLayout` (31 parameters) | Re-expressed as `params.json`, same order, ranges, defaults and choice counts |
| Parameter read / settings | `Processor::readSettings` | Re-expressed in `PercussionPlugin::readSettings` |
| Process loop | `Processor::processBlock`, `updateUiPeaks`, `processUniLayer` | Re-expressed on `opk::Plugin::process` |
| Drum engine | `Source/Dsp/PercussionEngine.h` | Re-expressed JUCE-free in `src/percussion/PercussionEngine.h` (voices, pads, choke, 16 Levels, round robin, velocity layers, note repeat, arp, delay/reverb sends) |
| csdsp primitives | `source/shared/csdsp/Csdsp.h` (`Biquad`, `OnePoleHP`, `DelayLine`, `softClip`) | Re-expressed without JUCE in `src/percussion/PercussionDsp.h` |
| Reverb | `juce::Reverb` in `PercussionEngine::renderChunk` | Replaced by the fleet's JUCE-free Freeverb implementation (`plugins/chop-station/src/chop/Csdsp.h`, same tuning and parameter law) |
| Analog boundary | `Source/Dsp/AnalogCore.hpp` (`PowerSupply`, `OutputStage`) | The pinned `opk/third_party/analog/AnalogCore.hpp` copy is byte-identical to the source file; used unmodified |
| Unified layer | `source/shared/vst-unified/VstUnified.h` | The source workspace copy is a no-op stub; the port reproduces its observable behaviour (DC blocker + dry/wet mix) and stores the oversample / auto-gain parameters |
| State | `Processor::getStateInformation` / `setStateInformation` | Re-expressed as OPK payload v1 (parameters by stable ID + per-pad mute groups and sends) |
| Factory presets | `Processor::getFactoryPresets` | Ported to `PercussionPlugin::presets()` |
| Tests | `tests/PercussionTests.cpp` | Ported to Catch2 plus OPK contract cases |
| UI | `src/*` React/Web Audio console, `Source/PluginEditor.cpp` | Re-expressed as `surface.json` (the WebView editor is JUCE/WebView2 code) |

No JUCE code is copied. The only framework header the port uses is the
JUCE-free `AnalogCore.hpp` already pinned under `third_party/analog`.

## Parameter layout

31 parameters, all lowercase OPK IDs, in the original `createLayout` order.
Ranges and defaults are the original ones; `choice` parameters keep the
original zero-based numeric range. Skew values reproduce the original
`setSkewForCentre` curves for the UI (`juce::NormalisableRange` skew is not
part of OPK's linear host normalisation).

| # | OPK ID | Name | Range | Default | Unit | Kind |
|---|---|---|---|---|---|---|
| 1 | tune | Tune | -24..24 | 0 | st | continuous |
| 2 | decay | Decay | 0.1..4 | 1 | x | continuous |
| 3 | tone | Tone | 0..100 | 50 | % | continuous |
| 4 | snap | Snap | 0..100 | 50 | % | continuous |
| 5 | drive | Drive | 0..100 | 0 | % | continuous |
| 6 | level | Level | 0..1.5 | 0.9 | - | continuous |
| 7 | wave | Kick Wave | 0..3 | 2 | - | choice (Sine, Triangle, Fat Sub, Analog Square) |
| 8 | pitchdrop | Pitch Drop | 0..36 | 12 | st | continuous |
| 9 | pitchdecay | Drop Decay | 5..200 | 30 | ms | continuous |
| 10 | submix | Sub Mix | 0..1 | 0.5 | - | continuous |
| 11 | cutoff | Cutoff | 200..20000 | 12000 | Hz | continuous |
| 12 | resonance | Resonance | 0..1 | 0.15 | - | continuous |
| 13 | glide | 808 Glide | 0..1 | 1 | - | choice (Off, On) |
| 14 | glidetime | Glide Time | 5..500 | 120 | ms | continuous |
| 15 | bpm | BPM | 40..240 | 120 | - | continuous |
| 16 | noterepeat | Note Repeat | 0..1 | 0 | - | choice (Off, On) |
| 17 | repeatrate | Repeat Rate | 0..3 | 2 | - | choice (1/4, 1/8, 1/16, 1/32) |
| 18 | levels | 16 Levels | 0..5 | 0 | - | choice (Off, Tune, Decay, Tone, Snap, Level) |
| 19 | levelsbase | Levels Base Pad | 1..24 | 1 | - | int |
| 20 | roundrobin | Round Robin | 1..8 | 1 | - | int |
| 21 | velocitylayers | Velocity Layers | 1..3 | 1 | - | int |
| 22 | delaytime | Delay Time | 0.01..2 | 0.25 | s | continuous |
| 23 | delayfb | Delay Feedback | 0..0.9 | 0.35 | - | continuous |
| 24 | delayreturn | Delay Return | 0..1 | 0 | - | continuous |
| 25 | reverbreturn | Reverb Return | 0..1 | 0 | - | continuous |
| 26 | arpmode | Arp | 0..3 | 0 | - | choice (Off, Up, Down, Random) |
| 27 | arprate | Arp Rate | 0..3 | 2 | - | choice (1/4, 1/8, 1/16, 1/32) |
| 28 | clocksync | Clock Sync | 0..1 | 1 | - | choice (Off, On) |
| 29 | uni_mix | Uni Mix | 0..100 | 100 | % | continuous |
| 30 | uni_oversample | Uni Oversample | 0..2 | 0 | - | choice (1x, 2x, 4x) |
| 31 | uni_autogain | Uni Auto Gain | 0..1 | 1 | - | choice (Off, On) |

`levelsbase` is one-based in the host (`1..24`); the engine uses `value - 1`
as the pad index, exactly as the original.

Meters (27): `out.l`, `out.r` (dB, -60..6), `voices` (0..16) and
`pad.01`..`pad.24` (0..1 pad activity, the same values the original console
draws on its pad grid).

## Engine

Voice synthesis (`Engine::render`) is unchanged: one phase-accumulating
oscillator per voice with four waves, an optional half-frequency sub
oscillator, a six-partial metallic cluster, seeded noise, an exponentially
decaying click, an exponential amplitude envelope scaled by `decay`, a
one-pole high pass per pad, and a soft attack for the clap and crash. The pad
table (`padDef`) is copied value for value: centre frequencies, pitch sweeps,
noise/metal/click amounts, decay times, high-pass frequencies and choke
groups.

Per-voice performance state:

- **16 Levels** (`levels`, `levelsbase`): pads 0-15 replay the base pad with
  one parameter swept from minimum to maximum (tune +-12 st, decay x0.25..x4,
  tone, snap or gain).
- **Round robin** (`roundrobin`): deterministic per-pad variant cycling with
  the original cent offsets.
- **Velocity layers** (`velocitylayers`): 1-3 timbre/decay bands by velocity.

Pad handling:

- 24 pads, 16 voices. A new hit takes a free voice, else steals the oldest
  (largest voice time).
- Choke groups: a pad with a non-zero group cuts every active voice in the
  same group (hats default to group 1). Groups are assignable at runtime and
  per-pad, and the pad mute mask silences a pad's voices.
- Per-pad delay and reverb sends feed the FX returns.

Clock features:

- **Note repeat**: while a pad is held and `noterepeat` is on, the pad
  retriggers at `repeatrate` divisions of the beat.
- **Arp**: held pads play in Up / Down / Random order at `arprate`.
- Both use `effectiveBpm`: the host tempo when `clocksync` is on and the host
  provides one, otherwise the `bpm` parameter clamped to 30 or more.

Effects and output boundary:

- Master low-pass biquad (cutoff, resonance `Q = 0.7 + 0.3 * resonance`),
  `tanh` soft clip by `drive`, `level` gain and a 0.9 ceiling safety limiter.
- A mono delay line (up to 2 s) fed by the per-pad sends and returned by
  `delayreturn`.
- A Freeverb-family reverb fed by the per-pad sends and returned by
  `reverbreturn`.
- `analog::PowerSupply` rail sag and `analog::OutputStage` (coupling cap,
  transformer core/HF loss, noise floor, rail clip) per output channel.

## Process loop

`PercussionPlugin::process` runs on the audio thread:

1. `ScopedNoDenormals`; clear every output channel.
2. Events: `ParamValue` -> atomic parameter targets (denormalised and
   clamped); `NoteOn` (velocity 0 is a note-off) / `NoteOff`; raw MIDI note
   on/off and CC 123 (all notes off). Like the original, all events of a block
   are applied before rendering, so sample offsets do not split the block.
3. `readSettings`: every parameter plus the host tempo and play state from
   `ProcessContext`.
4. `Engine::processBlock`: performance settings, UI pad queue, note repeat,
   arp, smoother targets, master filter update, rendering in 1024-sample
   chunks, delay and reverb returns, analog output boundary, voice/pad
   telemetry.
5. Unified layer: DC blocker and dry/wet mix (see below).
6. Meters (decaying output peaks in dB, voice count, pad activity), the scope
   ring and the master-filter response curve.

`paramChanged` only stores a clamped plain value in the target atomic; the
audio thread consumes it on the next block.

## Framework replacements

| JUCE | OPK | Note |
|---|---|---|
| `juce::AudioProcessorValueTreeState` | `opk::ParamRegistry` + atomic targets | Permanent string IDs, generated metadata |
| `juce::AudioBuffer`, `juce::MidiBuffer` | `opk::AudioBlock`, `std::span<const opk::Event>` | Same event ordering as the original |
| `juce::Random` | `analog::Rng` (xorshift32) | Deterministic sequence; noise waveforms differ sample-for-sample but keep the same distribution |
| `juce::SmoothedValue` | `synth_foundation::SmoothedValue` | One-pole instead of linear ramp, same 20 ms time constant |
| `juce::Reverb` | `dsp::Reverb` (Freeverb) | Same comb/allpass tuning, feedback and damping law |
| `csdsp::{Biquad, OnePoleHP, DelayLine, softClip}` | `dsp::*` | Algorithms copied, JUCE calls replaced by `std` |
| `juce::XmlElement` state | OPK binary payload v1 | Versioned, CRC-checked envelope by the adapter |

## State

OPK state payload v1:

```
u32 magic "PRCS" | u32 version (1) | u32 count |
count x (u64 stableId, f32 normalised value) |
u32 padCount | padCount x (u8 muteGroup, f32 delaySend, f32 reverbSend)
```

- Unknown parameter IDs are ignored; parameters missing from an older payload
  keep their current values.
- Non-finite values are skipped; pad extras are range-checked by the engine.
- A foreign magic, a future version, an impossible count or a truncated
  payload is rejected with `false`.

## UI

`surface.json` (`opk.ui/2`, rack theme) covers all 31 parameters and all 27
meters on five pages:

- **Main** - Voice (six knobs), Synthesis (wave, pitch drop, drop decay, sub
  mix), Filter (cutoff, resonance), Glide, Tone x Snap XY pad, Audition keys,
  output meters.
- **Performance** - 16 Levels mode and base pad, round robin / velocity
  layers, arp mode and rate, note repeat and rate, BPM and clock sync.
- **FX** - delay (time, feedback, return), reverb return, unified standard
  (mix, oversample, auto gain).
- **Analysis** - scope, master-filter response, output meters.
- **Pads** - the 24 pad trigger buttons (`pad.NN` actions drained through the
  engine's lock-free message-to-audio queue) and the 24 pad-activity meters.

## Out of scope

| Feature | Why |
|---|---|
| WebView2 React console (`src/App.tsx`, `Source/PluginEditor.cpp`) | The OPK adapter embeds the shared OPK React UI; the layout is re-expressed as `surface.json` |
| Web Audio sequencer, sample bank browser, Engine 808 view, randomiser, MIDI/WAV export (`src/audio`, `src/services`, `src/components`) | These live in the browser app around the plugin, not in the JUCE processor |
| The unified FX chain itself | `vst-unified` is a no-op stub in the source workspace; the port realises the observable DC blocker + mix and stores the other parameters |
| Host tail length (4 s) | Not part of the OPK plugin contract; the VST3 adapter reports 0 |

## Tests

`src/PercussionPluginTests.cpp`, 24 Catch2 cases / 733 assertions, run through
`opk::Plugin` at 48 kHz unless noted:

- **Registry** - 31 parameters in order, unique stable IDs, original ranges and
  defaults, 27 meters.
- **Playback** - a kick renders finite, audible audio; all-notes-off and CC 123
  clear voices; a velocity-0 note-on is a note-off; the pad map wraps the
  keyboard (note 60 -> pad 0, note 35 -> pad 23).
- **MPC features** - mute groups cut voices, note repeat fires ~8 times per
  second at 120 BPM 1/16 and stops on release, 16 Levels reaches +-12 st,
  round robin cycles in order, velocity layers select by velocity, pad sends
  round-trip, the host clock overrides BPM, delay/reverb returns render audio,
  the arp fires ~8 steps per second.
- **Robustness** - two instances render bit-identical output (determinism,
  including the random arp), every parameter at min and max stays finite and
  bounded, mono hosts, oversized blocks and 44.1/96 kHz.
- **Contract** - meters and scope carry signal, the response curve follows the
  cutoff, the four factory programs apply and reset.
- **UI triggers** - the message-thread pad queue (`pad.NN` surface buttons) is
  drained by the next audio block and malformed actions are ignored.
- **Real-time** - 400 process calls perform zero heap allocations (probed with
  a counting global `operator new`).
- **State** - full round-trip (parameters, mute groups, sends), byte-identical
  re-save, and rejection of foreign magic, future versions, impossible counts
  and truncated payloads.

The original test executable is JUCE-bound and does not compile without JUCE;
its checks are represented above.

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 - engine + plugin contract | 31 parameters, 24-pad engine, MIDI, note repeat/arp, FX sends, state, meters, surface, tests, pluginval 5 | **Done** |
| 2 - richer pad UI | Editable pad grid / sequencer widgets (needs richer surface widgets) | Not started |

## Build and verify

From the OPK root in a `vcvars64` shell:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_percussion opk_percussion_tests
.\build\msvc-debug\plugins\percussion\opk_percussion_tests.exe
```

pluginval strictness 5 on `build/msvc-debug/VST3/Debug/Percussion.vst3`:
**SUCCESS**.
