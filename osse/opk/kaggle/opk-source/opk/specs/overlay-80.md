# Spec: Overlay 80 port

OPK plugin `plugins/overlay-80`, ported from the JUCE plugin at
`E:\VST PLUGINS\Overlay-80\source\juce`.

## Goal

Move Overlay 80 off JUCE onto `opk::Plugin`. The source is the largest Overlay
plugin (~18.5k lines of C++): a four-layer synth with a per-layer FX rack, a
combinator mixer and a modulation/arp sector. The port keeps the complete
parameter set, the complete DSP and the full UI surface.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, ranges, defaults, choices | `Source/Params.cpp` `createLayout()` | Re-expressed in `params.json` (374 parameters, IDs lowercased) |
| Process loop, voice allocation, layer mix, latency alignment | `Source/PluginProcessor.cpp` | Mirrored on `opk::Plugin` (`src/Overlay80Plugin.h`) |
| CS-80 voice | `Source/dsp/Cs80Voice.h` | Ported to `src/dsp/Cs80Voice.h`; JUCE types replaced by `Compat.h` |
| Wavetable | `Source/Synth/Wavetable.{h,cpp}`, `WavetableBank`, `WavetableOscillator`, `WavetableLayerProcessor`, `WavetableVoice` | Ported to `src/dsp/Synth/`; `juce::dsp::FFT` replaced by an own radix-2 FFT |
| String model | `Source/Synth/StringModel`, `StringLayerProcessor`, `Resonator`, `SolinaPhaseGenerator`, `EnsembleChorus`, `PolyBlepOscillator` | Ported to `src/dsp/Synth/` |
| Granular | `Source/Synth/GranularLayerProcessor.{h,cpp}` | Ported to `src/dsp/Synth/` |
| Modulation | `Source/Modulation/{Lfo,ModMatrix,ModulationTypes,StepLane,ModulationEngine,ArpEngine}` | Ported to `src/dsp/Modulation/` |
| Combinator | `Source/Combinator/{CombinatorEngine,Morph}` | Ported to `src/dsp/Combinator/` |
| FX rack | `Source/Fx/{FxRackEngine,ImplCore,Units/*}` | Ported to `src/dsp/Fx/` (one chain per layer) |
| Shared DSP | `Source/Shared/fx/{Biquad,Lfo,Compressor,Saturator,ModDelay}`, `Source/Shared/csdsp/Csdsp.h` | Ported to `src/dsp/Shared/` |
| State schema helpers | `Source/State/{PresetSchema,StateVersion}.h`, `Source/Params/ParamKeys.h` | Ported to `src/dsp/State/` and `src/dsp/Params/` |
| UI | React console under `source/src` (`App.tsx`, `QuadSynthGrid`, `FxRackPage`, `CombinatorMixerPage`, `AutomationPage`) | Reconstructed as an 18-page OPK declarative surface covering every parameter |

No JUCE code is included, linked or copied. `src/dsp/Compat.h` is an
independently written helper surface (`AudioBuffer`, delay line, oversampler,
FFT, deterministic RNG, string/scalar helpers) that lets the JUCE-free DSP keep
its original shape; it is not JUCE.

## Architecture

`src/Overlay80Plugin.h` is the whole host-facing plugin:

- `ParamRegistry`/`MeterRegistry` from `generated/opk_params.generated.h`
  (374 parameters, two output meters `out.l`/`out.r`).
- Four layers, 16 voice slots each: `Cs80Voice` (A), `WavetableVoice` (B),
  `StringLayerProcessor` (C), `GranularLayerProcessor` (D).
- One `FxRackEngine` per layer (12 units), a `CombinatorRuntime` snapshot, a
  `ModulationEngine`, four `ArpEngine`s and the CUSTOM arp pattern slots.
- `prepare()` reports the longest layer latency through `latencySamples()` and
  delays the early layers so the four stay sample-aligned.
- `process()` handles `NoteOn`/`NoteOff`/`ParamValue`/`Midi` events (including
  CC1, CC64, CC120/123, pitch bend and aftertouch when a host sends them),
  block-quantised arp events, modulation, per-layer FX and the final fold to
  mono or stereo. Meters and the scope are published from the same loop.

## Parameters

374 parameters, all lowercase IDs and all permanent:

- `master.{volume,transpose,pitch,voicemode}`, `morph.{x,y}`, `macro.macro1..4`
- `mod.lfo{1,2}.{shape,rate,sync,phase}`
- `synth.{a,b,c,d}.*`: the shared layer set (enabled/solo/mute, waveform,
  octave, detune, subOrIndex, shapeOrFold, filter type/cutoff/resonance/env
  amount/drive, ADSR, level/pan/fx send, keyzone, glide, arp.*) plus the
  engine-specific trims (`synth.a` CS-80 circuit trims, `synth.b.wtbank` and
  ATHENA trims, `synth.d` NYX grain controls).
- `fx.<unit>.*` for chorus, phaser, flanger, tape, drift, delay, reverse,
  glitch, reverb, filter, eq and compressor, each with `enabled` and
  `routeto.{a,b,c,d}`.

The source APVTS uses flat 0..100 (or documented ranges) for every parameter;
the OPK schema keeps the same ranges, defaults and choice lists. Continuous
parameters use the original 0..100 UI units, so the DSP conversion code is
unchanged.

## DSP details

- CS-80 voice: PolyBLEP saw/pulse/tri/sine + noise, asymmetric OTA drive,
  serial TPT HPF/LPF, ring modulator with decaying pitch envelope, VCA contour,
  run at 2x with a halfband oversampler.
- Wavetable: 64-frame, 11-mip PPG-style ROMs (ANLG/FORM/GLAS/DIGI), phase warp
  and wave folding, TPT VCF (LP24/LP12/BP12/HP12), 4x oversampling.
- String: Karplus-Strong/Jaffe-Smith twin waveguide with fractional delay,
  damping and body resonator, plus the Solina divide-down ensemble with the
  3-phase BBD chorus; 2x oversampling.
- Granular: per-voice source loop, 64-grain pool, windowed grains with
  per-grain pitch/pan/direction, ADAA tanh drive and a resonant TPT filter.
- FX: the twelve units of the source rack, including the Freeverb/plate
  reverb, Moog ladder and Matrix-12 filter models, tape wow/flutter/wear and
  the filter LFO/sequencer.
- Modulation: two LFOs, four macros, a routing matrix with a lock-free
  two-bank mailbox, and 16-step automation lanes.
- Arp: UP/DOWN/UP-DN/RANDOM/CHORD/CUSTOM with gate, swing, octaves and rate
  divisions.

## State

`saveState`/`loadState` use OPK's versioned CRC chunk:

```
u32 schemaVersion (1)
u32 paramCount, then paramCount x (u64 stableId, f32 normalised)
4 x 16 arp steps (u8 active, u8 semitone+12, u8 accent)
u32 routingCount, then (string id, u8 source, string target, f32 depth, u8 enabled)
u32 laneCount, then (string id, string paramKey, u8 enabled, u8 rateDiv, 16 x f32)
```

A chunk with a newer schema version is refused instead of half-applied.
`loadState` re-reads the modulation matrix, automation lanes and CUSTOM arp
patterns, which live outside the parameter set.

## UI surface

`surface.json` mirrors the WebUI tabs: one page per layer (with its arp group),
one page per FX unit, a Combinator page (master, morph XY, macros, per-layer
mixer, output meters) and an Automation page (LFO1/LFO2). The source console's
free-form editors (modulation matrix, automation lanes, CUSTOM arp steps) are
exposed through `uiAction`/`uiStateJson` with the same data model.

## Deviations

- Parameter IDs are lowercase (`synth.a.cutoff`), so JUCE host automation IDs
  do not map one-to-one; the stable ID is the FNV-1a hash of the OPK ID.
- `juce::dsp::Oversampling` (polyphase IIR) is replaced by a Kaiser-windowed
  FIR halfband oversampler; the reported latency differs and is fed to the
  host through `latencySamples()`.
- `juce::dsp::FFT` is replaced by an own radix-2 FFT with the same real-only
  interleaved layout, so the wavetable mip builder is unchanged.
- The APVTS XML state blob is replaced by OPK's versioned CRC chunk plus the
  non-parameter trees (modulation, lanes, arp steps).
- The React WebView console is replaced by the OPK declarative surface; the
  plugin-specific editors go through `uiAction`.
- The local `Compat.h` namespace is named `juce` to keep the adopted DSP
  verbatim; nothing from JUCE is included or linked.

## Tests

`src/Overlay80PluginTests.cpp` (69 cases): the ported engine suites (CS-80
voice incl. aliasing, wavetable, wavetable voice, string/ensemble, granular,
arp, modulation, combinator, FX rack) plus OPK parameter-surface, determinism,
extremes, MIDI/sustain/pitch-bend/pressure, mono, latency, block-size,
sample-rate and state round-trip cases (parameters, modulation matrix,
automation lanes and CUSTOM arp steps).
