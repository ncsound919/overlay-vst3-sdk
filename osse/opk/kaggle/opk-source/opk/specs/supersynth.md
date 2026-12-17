# Spec: SuperSynth port

OPK plugin `plugins/supersynth`, ported from the JUCE plugin at
`E:\VST PLUGINS\SuperSynth\plugin`.
Instrument: MIDI in, stereo out.

## Goal

Move SuperSynth onto `opk::Plugin` without touching its DSP. The original is a
46-engine multitimbral synthesizer: one selected engine renders the voice, ten
global synth macros and a native modulation matrix are applied to it, and the
result is smoothed, limited and metered. The port re-implements the JUCE shell
(`createLayout`, `processBlock`, MIDI collection, state, editor bridge) and
keeps the engine DSP algorithm-for-algorithm in framework-free C++20.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, order | `PluginProcessor.cpp` `createLayout()` | 105 parameters in the same order, lowercased IDs |
| Process loop | `SuperSynthProcessor::processBlock()` | Re-expressed on `opk::process` events; same engine select, macro routing, mod matrix, gain smoothing, limiter and clamp |
| Modulation engine | `Modulation.h` (`ssmod`) | Copied and de-JUCE'd (`juce::jlimit` -> `std::clamp`) |
| Engine abstraction | `Engine.h` | Re-expressed without JUCE (`AudioBuffer`, `MidiBuffer`, `MidiMessage` are local OPK-owned primitives) |
| Model engines (16 machines) | `engines/ModelEngine.{h,cpp}`, `ModelEngineState.cpp` | Re-expressed framework-free; per-sample DSP unchanged |
| Combinator | `engines/CombinatorEngine.{h,cpp}` | Re-expressed framework-free; layer engine pool replaces the atomic `shared_ptr` |
| Clean-room FM | `engines/CleanRoomFmEngine.{h,cpp}` + `FmRateTable.h` | Ported; rate table copied verbatim |
| DX7 | `engines/Dx7Engine.{h,cpp}` + `Dx7Voice.h`, `Dx7Algo.h` | Ported; voice parser and algorithm table copied verbatim |
| PCM ROM players | `engines/{Triton,M1,Proteus,Kurzweil,Jd990,GenericRom}PcmEngine.*` | Shared `PcmRomEngine` player with each engine's rate, trim and envelope behaviour |
| Linn 9000 | `engines/LinnRomEngine.*` | Ported |
| DWGS | `engines/DwgsEngine.*` | Ported; `juce::dsp::StateVariableTPTFilter` replaced by an OPK TPT SVF |
| PPG | `engines/PpgWavetableEngine.*` | Ported |
| WAV drums | `engines/SampleWavDrumEngine.*` | Ported; JUCE audio-format reader replaced by a local RIFF/WAVE reader |
| WT+Granular | `engines/WavetableGranularEngine.h` | Ported; fixed-seed PRNG |
| Engine factory | `engines/EngineFactory.cpp` | Ported for the Combinator's eight layer engines |
| ROM search | `RomPaths.h` | Re-expressed with `std::filesystem`, same search order |
| Keymaps | `Keymap.h` | Re-expressed with the local JSON parser |
| State | `getStateInformation`/`setStateInformation` | OPK `StateWriter`/`StateReader`: stableId + normalised value per parameter, then per-engine program/state blobs |
| UI | `ui/src` React/WebView console | Reconstructed as `surface.json` (all 105 parameters, 5 pages) |

No JUCE code is copied; the JUCE plugin is a behavioural reference.

## Parameter layout

- 105 parameters in `createLayout()` order: `engine`, `gain`, `dx7.voice`,
  `linn.s0..s9.{on,gain,tune,pan}` (40), `synth.*` (14), `mod.lfo1..2.{rate,depth,shape}`
  (6), `mod.env1..2.{attack,decay,sustain,release,amount}` (10),
  `mod.slot1..8.{src,dst,amt,on}` (32).
- IDs are the JUCE IDs lowercased to match OPK's `^[a-z][a-z0-9_.-]*$` schema.
  Only three IDs changed: `synth.envAmount` -> `synth.envamount`,
  `synth.lfoRate` -> `synth.lforate`, `synth.lfoDepth` -> `synth.lfodepth`.
- `AudioParameterChoice` becomes `kind: "choice"` with `min 0 .. max N-1`
  (the engine selector is 0..45); `AudioParameterBool` becomes `kind: "bool"`;
  `AudioParameterInt` becomes `kind: "int"` (`dx7.voice` 0..63).
- Float ranges, defaults and skews are copied from the `NormalisableRange`
  arguments in the original.

## Engine registry

The engine choice order is permanent and matches the original array:

| Index | Engine | Index | Engine |
|---|---|---|---|
| 0 | Linn 9000 ROM | 23 | Moog Source |
| 1 | Triton EXB-PCM01 | 24 | Oberheim Matrix-12 |
| 2 | DX7 Voice ROM2 (FM) | 25 | Akai AX80 |
| 3 | Korg M1 AI | 26 | Elka Oscar |
| 4 | E-MU Proteus 1 XR / VK+ | 27 | Crumar Bit One |
| 5 | Kurzweil K1000 GX | 28 | Akai AX60 |
| 6 | Roland JD-990 SAS | 29 | Akai VX600 |
| 7 | Korg DW-8000 DWGS | 30 | Roland Juno-6 |
| 8 | Ensoniq ESQ-1 | 31 | Roland JP-8000 |
| 9 | Kawai K3 | 32 | Combinator 8-Layer |
| 10 | PPG Wave 2.3 | 33 | Roland TR-808 |
| 11 | E-mu SP-12 | 34 | LinnDrum LM-2 |
| 12 | Casio RZ-1 | 35 | E-mu Drumulator |
| 13 | Oberheim DMX | 36 | Boss DR-550 |
| 14 | Roland D-50 LA | 37 | Korg M1 Drums |
| 15 | Korg Wavestation EX | 38 | Korg Minipops |
| 16 | Yamaha DX11 | 39 | Linn LM-1 |
| 17 | Waldorf MicroWave | 40 | Linn LM-2 |
| 18 | Roland Jupiter-6 | 41 | Oberheim DMX WAV |
| 19 | Korg PolySix | 42 | Simmons SDS-5 |
| 20 | Casio CZ-101 | 43 | Vermona DRM1 |
| 21 | Elka Synthex | 44 | Vox DrumBox |
| 22 | Moog MemoryMoog | 45 | WT+Granular Hybrid |

## Process loop

1. Convert `opk::Event`s: `ParamValue` -> atomic parameter target
   (normalised -> plain); `NoteOn`/`NoteOff`/`Midi` -> the local MIDI buffer.
2. Drain the UI MIDI queue (lock-free SPSC) and the timed note-off scheduler.
3. Pull block parameters: engine selection (resets the previous engine), DX7
   voice, Linn slot on/gain/tune/pan.
4. Sync the modulation engine from parameters, consume MIDI sources (mod
   wheel, aftertouch, pitch bend), apply the mod matrix to the LFO/envelope
   parameters, advance one block.
5. Apply macros + modulation to the active engine through its normalized
   control surface, render it into the mix bus.
6. Smooth the master gain (~20 ms), run the safety limiter (-1 dB threshold,
   50 ms release), clamp to +/-0.98.
7. Publish `out.l`/`out.r` meters, the scope ring, peak/RMS/voice counters and
   copy to the host channels.

`prepare` prepares every engine once, so engine switching is just a pointer
change plus the old engine's `reset()`. Everything on the audio path is
fixed-capacity: no allocation, locks, I/O or logging.

## UI

`surface.json` has five pages: Main (engine selector, gain, DX7 voice, meters,
scope, keyboard), Linn 9000 (10 slot groups), Synth (filter, amp envelope,
LFO/osc, voice), Modulation (2 LFOs, 2 envelopes) and Mod Matrix (8 slots).
Engine-specific voice panels cannot be expressed by the OPK surface schema;
the plugin exposes them through `uiAction("setEngineState", "index|json")`,
matching the original WebView bridge's `setEngineState`.

## Tests

`src/SupersynthPluginTests.cpp` drives the plugin through `opk::Plugin`
(`PrepareContext{48000, 256}`): 13 Catch2 cases / 473 assertions.

- the original drum-kit wiring contract (engine order 0..45, Combinator at 32,
  the twelve drum machines at 33..44) re-expressed against `engineAt()`;
- the SampleWavDrumEngine loads a generated RIFF/WAVE and plays its slot;
- deterministic renders (two instances, bit-identical hashes), including the
  granular engine's fixed-seed grains;
- finite and audible modulation-engine output, and the mod matrix changing
  the render;
- every parameter at its minimum and maximum stays finite and bounded;
- every one of the 46 engines renders finite, bounded audio;
- state round-trip (parameters + Model engine voice JSON), engine-state UI
  action, factory programs;
- JSON parser round-trip and keymap region parsing.

## Deviations

- The engine-specific React panels are not reproduced as OPK surface widgets;
  the surface covers every host parameter and engine state goes through
  `uiAction`.
- `CombinatorEngine` keeps its layer engines in a per-layer pool published by
  an atomic pointer instead of `std::atomic<std::shared_ptr<Engine>>`, and its
  state is an eight-slot ring, so the audio thread never locks or frees.
- `WavetableGranularEngine` uses a fixed-seed PRNG (`0x5eed`) instead of
  `juce::Random`'s time seed, per OPK's determinism rule.
- `juce::dsp` filters, reverb, delay and limiter are replaced by OPK-owned
  implementations (`src/supersynth/Dsp.h`).
- The UI MIDI path uses an SPSC queue instead of `MidiMessageCollector`, and
  timed note-offs are scheduled on the audio thread.
- ROM content is not bundled. Engines resolve it through the same
  `SUPERSYNTH_ROM_DIR` / `SUPERSYNTH_HOME` / user-data / source-tree search
  order as the original and degrade identically when it is absent.

## Validation

- `opk_supersynth_tests`: 13 cases, 473 assertions, all passing (run twice).
- pluginval strictness 5 on the Debug `SuperSynth.vst3`: SUCCESS.
- `bun tools/opk-port-check/check.ts supersynth`: PASS.
