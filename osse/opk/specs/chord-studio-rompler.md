# Spec: Chord Studio Rompler port

OPK plugin `plugins/chord-studio-rompler`, ported from the JUCE plugin at
`E:\VST PLUGINS\chord-studio-rompler` (`Source/PluginProcessor`,
`Source/SamplePlayerVoice`, `Source/GrainCloud`, `Source/StretchStage`,
`Source/SampleSource`, `Source/SampleAnalysis`, `Source/RootNote`,
`Source/PackLibrary`, the shared chord engine and `webui/index.html`).
Instrument: MIDI notes in, stereo sample-playback audio out.

## Goal

The original builds two targets, a VST3 (`Rompler`) and a Standalone app. This
port is the **plugin**: the 16-voice sample-playback engine (loop / crossfade /
granular / time-preserving sustain), the amp and filter envelopes, two LFOs, a
4-slot mod matrix, the analog character layer, the chord progression engine,
the band relay, the pack library and the WebView control surface. The
standalone target, the DX7 factory-ROM tests and the drum assets belong to the
original app and are out of scope.

Every host parameter of the original APVTS layout is kept with its exact
range, default, skew and choice list; IDs are lowercased for the OPK schema.
The chord engine's user-facing controls (which the original drove through its
WebView rather than APVTS) are mapped to OPK parameters so the generic surface
can render them.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter layout | `Source/PluginProcessor.cpp::createParameterLayout` | 48 parameters re-expressed in `params.json` (lowercase IDs, same ranges/defaults/skews/choice lists) |
| Chord engine controls | `shared/chord-engine` + `webui/index.html` chord drawer | 23 global controls + 8 steps x 5 fields mapped to OPK parameters |
| Process loop | `PluginProcessor::processBlock` | Re-expressed on `opk::Plugin::process` |
| Voice | `Source/SamplePlayerVoice.{h,cpp}` | Ported to `src/rompler/SamplePlayerVoice.*`; juce::SynthesiserVoice/ADSR/StateVariableTPTFilter/Random replaced |
| Sample source + reader | `Source/SampleSource.{h,cpp}` | Ported to `src/rompler/SampleSource.*`; juce::AudioBuffer replaced by `rompler::AudioBuffer` |
| Grain cloud | `Source/GrainCloud.{h,cpp}` | Ported to `src/rompler/GrainCloud.*`; juce::Random replaced by seeded xorshift |
| Stretch | `Source/StretchStage.{h,cpp}` + `third_party/signalsmith-stretch` | Ported to `src/rompler/StretchStage.*`; signalsmith-stretch/linear vendored in `src/rompler/third_party` |
| Root note | `Source/RootNote.h` | Ported to `src/rompler/RootNote.h` with std::string |
| Pitch analysis | `Source/SampleAnalysis.{h,cpp}` | Ported to `src/rompler/SampleAnalysis.*`; signalsmith FFT replaces juce::dsp::FFT |
| Packs | `Source/PackLibrary.{h,cpp}` | Ported to `src/rompler/PackLibrary.*`; std::filesystem replaces juce::File/JSON |
| Synth/voice allocation | `Source/RomplerSynthesiser.h` + juce::Synthesiser | `src/rompler/RomplerSynthesiser.*` |
| Chord engine | `shared/chord-engine` (`ChordProgression`, `BandCoordinator`) | `src/rompler/ChordProgression.*`, `src/rompler/BandCoordinator.*`; JUCE types replaced |
| Analog character | `Source/AnalogCore.hpp` (vendored) | OPK's pinned `third_party/analog/AnalogCore.hpp` (`opk_analog`), same primitives |
| WAV decoding | `plugins/chop-station/src/chop/WavFile.h` (same fleet) | Adapted in `src/rompler/WavFile.h`; AIFF decoding added |
| UI | `webui/index.html` (single-page WebView console) | `surface.json` on the shared OPK React UI; browser/pack/chord list actions through `uiAction`/`uiStateJson` |
| Tests | `tests/RomplerTests.cpp`, `tests/ChordTests.cpp` | Re-expressed in Catch2 plus OPK determinism/extremes/state/block/mono/UI cases |

No JUCE code is copied. The engine is a port of the original algorithms; JUCE
utility types are replaced by std types, the OPK core and synth-foundation.

## Signal path

```
MIDI in
  -> chord engine (input remap -> sequencer -> UI triggers -> detected notes)
  -> 16 voices:
       sample reader (mipmapped Catmull-Rom, root-note repitch)
       [grain cloud | signalsmith stretch | direct loop/crossfade/one-shot]
       -> tanh drive -> TPT SVF -> slew -> DC servo
       -> 2-pole OTA reconstruction -> exponential VCA (amp envelope)
       -> per-voice pan/level trim (analog tolerance)
  -> shared power-supply sag -> volume
  -> DC blocker -> peak limiter
  -> analog output stage (coupling cap, transformer, hiss/hum, rails)
  -> meters + scope
```

## Parameters

111 parameters in `params.json` (source of truth; `docs/generated/` has the
table). Groups:

- **Sampler / Output** - `volume`, `sustainmode`, `pitchmode`, `genmode`,
  `genprobability`.
- **Loop** - `loopstart`, `loopend`, `crossfade`, `crossfadecurve`,
  `loopenabled`.
- **Grain** - `grainsize`, `density`, `spray`, `spread`, `graindrift`,
  `grainwindow`.
- **Filter / Filter Env** - `filtertype`, `filtercutoff`, `filterreso`,
  `filterdrive`, `filterenvamount`, `filterkeytrack`, and the filter ADSR.
- **Amp / LFO** - the amp ADSR, `lfo1*`/`lfo2*` rate/shape/depth.
- **Mod** - four slots of `modNsource`/`modNdest`/`modNamount`.
- **Chord** - `chordenabled`, `chordmode`, `chordinputmode`, `chordlength`,
  `chordrate`, `chordlatch`, `chordkeyroot`, `chordkeyscale`, `chordstyle`,
  `chordseed`, `chordremapvelocity`, `chordgate`, `chordstrumms`,
  `chordhumanize`, `chordplaymode`, `chordbasssplit`, `chordswing`,
  `chordvelcurve`, `chordtiminghumanize`.
- **Band** - `bandslot` (0 = Default, 1..15 = Band N), `bandrole`,
  `bandfollow`, `bandleader`.
- **Steps** - for each of 8 steps: root, quality, octave, inversion, enabled.

Continuous parameters keep the original `skew` as UI metadata (OPK host
normalisation is linear in plain units).

Meters: `out.l`, `out.r` (dBFS).

## Process loop

`ChordStudioRomplerPlugin::process` on the audio thread:

1. `rt::ScopedNoDenormals`.
2. `ParamValue` events -> atomic plain targets (`paramChanged` is the same
   store on the message thread).
3. If chord controls changed, apply all of them under one `try_lock`.
4. Zero the output, publish the current sample/pool pointers to the voices and
   push the parameter snapshot (ADSR, loop, grain, filter, LFO, mod matrix,
   analog spread).
5. Band relay (every 4096 samples): a follower reads the leader's progression
   from a lock-free seqlock under a `try_lock` on the band settings.
6. Chord engine: input MIDI remap, sequencer, one-shot auditions, UI trigger
   queue; the resulting event list is merged and sorted.
7. Tick the shared `analog::PowerSupply` once per sample with the voice demand.
8. `RomplerSynthesiser::renderNextBlock` renders the voices with sample-accurate
   events.
9. Master chain: volume -> DC blocker (~5 Hz) -> limiter (-1 dB, 50 ms release)
   -> two `analog::OutputStage`s (noise/hum decorrelated).
10. Publish peak meters and the stereo scope.

## Voice engine

- 16 voices, `voiceSeed = index + 1` (deterministic across instances), tolerance
  from `analog::Tolerance::forVoice(seed, 0.30 + 0.70*drift)`.
- Sample read rate = `2^((note-root+bend)/12) * sourceRate/hostRate`; mip level
  chosen from the true read rate.
- Sustain modes: `loop` (wrap), `crossfade` (pre-roll crossfade across the
  seam, gain or power curve), `granular` (windowed grain cloud, 192 grains,
  Hann/Tukey, seeded xorshift).
- Pitch modes: `chromatic` (repitch) or `time preserve` (signalsmith-stretch
  for loop/crossfade; granular is natively time-preserving). Latency is
  reported only when the stretch path is active.
- Mod sources: LFO1/2, filter env, amp env, velocity, mod wheel, key track;
  destinations cutoff/resonance/pitch/level/grain size/grain density.

## Chord engine

`src/rompler/ChordProgression.*` keeps the original tables (18 qualities, 10
styles, detection templates), the 8-step progression, deterministic generation
(xorshift seed), randomise, chord detection and the MIDI remap modes (note
map, root transpose, chord trigger, follow detected). `src/rompler/BandCoordinator.*`
shares leader state between instances of the same module; the audio thread
reads the leader progression through a seqlock (no lock, no allocation).

## Sample loading and packs

The original embedded the WebView assets via `juce_add_binary_data` and decoded
samples through `juce::AudioFormatManager`. OPK has no binary-resource
mechanism, so:

- The WebView console becomes the shared OPK React surface (`surface.json`).
- Samples are loaded from disk through UI file actions: `loadbank` (pick any
  file in a folder -> the folder becomes the bank), `loadsample`, and
  `addpackroot` (register the file's folder as a pack root). `sample.prev`,
  `sample.next`, `packs.rescan`, chord generate/reroll/randomize, step
  triggers and release are plain button actions.
- Decoding supports WAV (PCM 8/16/24/32, float 32/64, extensible) and
  AIFF/AIFC PCM. FLAC/OGG/MP3, which the JUCE original decoded, are not decoded
  in this port (the file dialog still lists them, and the plugin reports an
  unreadable-file error).
- Packs live in `%APPDATA%\Chord Studio Rompler\Packs` plus the roots in
  `%APPDATA%\Chord Studio Rompler\packs.json`.

## State

OPK payload v1:

```
u32 magic "CSR1" | u32 version (1) | u32 count |
count x (u64 stableId, f32 plain) |
chord engine snapshot (fixed fields + 8 steps) |
string folder | string samplePath | u32 browserIndex | u32 program
```

- Unknown parameter IDs are ignored; missing ones keep their value.
- The chord snapshot restores step velocity/probability/accent and the current
  step; the parameterised step fields are then re-applied from the parameters.
- The sample folder is rescanned and the browser index reselected when the
  folder still exists; otherwise the saved sample path is loaded.
- A foreign magic, a future version or a truncated payload is rejected.
- The original APVTS XML blob is not readable through the OPK CRC envelope.

## UI

`surface.json` (`opk.ui/2`, rack theme) covers all 111 parameters on eight
pages: Sampler (file actions, voice, output, scope, keys), Loop & Grain,
Filter, Amp & LFO, Mod Matrix, Chord (engine, generate, articulation,
triggers), Steps (8 step editors) and Band.

The original console is bespoke WebView HTML. Everything with a declarative
widget is in the surface; the rest is served by the plugin bridge:

- `uiStateJson`: sample name/path, folder, browser index/count, error, auto-map
  info, mono, sustain/pitch/generative mode, active voices, waveform peaks
  (256 min/max buckets), pack list, the full chord snapshot (steps, qualities,
  styles, detected chord) and band state (members, leader, detected symbol).
- `uiAction`: `loadbank`, `loadsample`, `addpackroot` (file actions),
  `packs.rescan`, `sample.prev`, `sample.next`, `chord.generate`,
  `chord.reroll`, `chord.randomize`, `chord.trigger.1..8`, `chord.release`.

Not representable in the declarative surface (no widget yet): the scrollable
sample browser, the pack drawer and per-step velocity/probability/accent.
Their data and actions exist and are tested; a richer widget would expose
them visually.

## Deviations

| Original | Port | Why |
|---|---|---|
| `juce::ADSR` | `synth_foundation::AdsrEnvelope` | JUCE is banned; linear attack, exponential decay/release |
| `juce::dsp::StateVariableTPTFilter` | own TPT SVF | JUCE is banned; same TPT topology |
| `juce::dsp::Limiter` | own peak limiter | JUCE is banned; stereo-linked, no lookahead |
| `juce::Random` (time seeded) | seeded xorshift | OPK determinism rule |
| `juce::Synthesiser` | `RomplerSynthesiser` | JUCE is banned; same allocation/steal rules |
| `juce::AudioFormatManager` | WAV/AIFF loader | only in-tree decoders exist; compressed formats unsupported |
| BinaryData WebView assets | shared OPK React surface | OPK has no binary-resource mechanism |
| Browser/pack/chord lists in HTML | `uiStateJson` + button/file actions | the declarative surface has no list widget |
| Band ID / role / instrument text inputs | `bandslot` / `bandrole` / fixed "Rompler" | OPK parameters are numeric; text entry has no widget |
| Chord engine set through WebView JSON | chord controls as OPK parameters | so they automate and render in the surface |
| Pitch bend from host | handled when delivered as a MIDI event | the VST3 adapter only forwards CC-style MIDI events |
| `juce::CriticalSection` on the audio thread | `std::mutex` try_lock only | OPK real-time rule |
| 1 Hz timer (retired-buffer reclaim, genMode poll) | reclaim on UI/pack/state activity; the generative pool rebuilds when the UI next polls | OPK has no timer thread in the plugin |
| Rompler standalone target | not ported | out of scope: the task is the plugin |

## Tests

`src/ChordStudioRomplerPluginTests.cpp`, Catch2, 40 cases / 3789 assertions:

- Original RomplerTests: root-note parsing and rendering, pitch analysis
  (sine notes accepted, noise rejected), mipmaps and band-limiting, chromatic
  repitch, crossfade seam, granular sound/pitch/drain, stretch transpose,
  generative cycle/random, mip level selection, one-shot declick, velocity
  curve, filter LP/HP attenuation, LFO shapes, mod matrix, analog tolerance,
  power supply, VCA law, output stage, pack library.
- Original ChordTests: notes/labels, detection, generation/randomise,
  follow-detected and note-map remap, band coordinator, state round-trip.
- OPK additions: registry matches generated schema (lowercase, unique stable
  ids), `paramChanged` clamps/NaN/readback, bit-identical determinism across
  two instances, every parameter at both extremes stays finite, block sizes
  1..2048, mono output, meters/scope, latency for the stretch path, factory
  programs, state round-trip and rejection of foreign state, UI JSON and all
  UI actions, WAV decode, limiter bounds and grain determinism.

## Build and verify

From the OPK root in a `vcvars64` shell:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_chord-studio-rompler opk_chord_studio_rompler_tests --parallel 1
.\build\msvc-debug\plugins\chord-studio-rompler\opk_chord_studio_rompler_tests.exe
```

pluginval strictness 5 on the Debug VST3: **SUCCESS**.
