# Spec: DrumCore port

OPK plugin `plugins/drumcore`, ported from the JUCE plugin `DrumCore`
(`E:\VST PLUGINS\DrumCore\source\plugin`). Instrument: MIDI notes and pad
triggers in, stereo drum output.

## Goal

DrumCore is a six-voice drum instrument (kick, snare, clap, closed hat, open
hat, tom) built around an offline one-shot renderer. A patch is a full
instrument description - synthesis parameters per voice, a drum bus, a pattern
and optional imported sample layers - and `drum::renderVoice` renders a voice to
a peak-normalised mono buffer, deterministically from the patch seed.

The realtime plugin pre-renders the selected factory preset at three velocity
layers and plays those immutable buffers from a fixed 48-slot pool, with a hat
choke and a saturating/limiting drum bus. The port keeps that architecture and
the complete DSP on `opk::Plugin`; the WebView "Voice Lab" is re-expressed as a
declarative `surface.json`.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| DSP core | `source/core/{include,src}`: `dmath`, `rng`, `json`, `wav`, `dsp`, `spec`, `voices`, `samples`, `presets` | Copied verbatim to `src/drumcore` (19 files, tree hash in `PROVENANCE.md`) |
| Realtime player | `plugin/PluginProcessor.cpp` (`renderBank`, `handleNoteOn`, `renderSlots`, `processBlock`, `reloadPresetNow`) | Re-expressed JUCE-free in `src/drumcore/DrumKitEngine.h` |
| Parameter layout | `DrumCoreAudioProcessor::createParameterLayout` | Re-expressed as `params.json`: same ranges, defaults and choice list |
| Plugin shell | `PluginProcessor.{h,cpp}` (APVTS, timer, state, pad trigger) | Re-expressed on `opk::Plugin` in `src/DrumcorePlugin.h` |
| State | `getStateInformation` / `setStateInformation` (APVTS XML) | OPK payload v1: `u32 magic "DRMC" | u32 version | u32 count | count x (u64 stableId, f32 normalised)` |
| UI | `plugin/PluginEditor.cpp` + `web/index.html` (WebView Voice Lab) | Re-expressed as `surface.json` |
| Tests | `plugin/PluginTests.cpp`, `tests/test_core.cpp`, `tests/test_drum.cpp`, `tests/test_samples.cpp` (the parts that cover the vendored modules) | Re-expressed in Catch2 plus OPK contract cases |

No JUCE code is copied. The vendored core is already JUCE-free (its own
`drum::dmath`, `drum::Rng` and `drum::Json` replace the standard library and no
JUCE header appears anywhere in it).

The original VST3 parameter surface is small by design: the Voice Lab's layer
editor, macro knobs, A/B workflow and variant browser edit patch data that the
plugin never exposed to the host. Those tools are out of scope for the port;
the host-visible surface, the pad triggers and the preset/one-shot playback
are the whole plugin.

## Parameter layout

8 parameters, all lowercase OPK IDs, in the original `createParameterLayout`
order. Ranges and defaults are the original ones (`NormalisableRange
<float>(-24, 12, 0.1)` for the dB parameters; OPK has no step metadata, the
range is linear).

| # | OPK ID | Name | Range | Default | Unit | Kind |
|---|---|---|---|---|---|---|
| 1 | preset | Preset | 0..18 | 16 | - | choice (19 factory presets, default `edm_kit`) |
| 2 | master | Master | -24..12 | 0 | dB | continuous |
| 3 | level_kick | Kick Level | -24..12 | 0 | dB | continuous |
| 4 | level_snare | Snare Level | -24..12 | 0 | dB | continuous |
| 5 | level_clap | Clap Level | -24..12 | 0 | dB | continuous |
| 6 | level_hat | Hat Level | -24..12 | 0 | dB | continuous |
| 7 | level_hat_open | Open Hat Level | -24..12 | 0 | dB | continuous |
| 8 | level_tom | Tom Level | -24..12 | 0 | dB | continuous |

The preset choice list is `drum::factoryPresets()` in its compiled order
(19 presets: 16 one-shots and 3 kits). The default index is `edm_kit`, exactly
as in the original.

Meters (3): `out.l`, `out.r` (dB, -60..6) and `voices` (0..48 active slots; an
OPK addition so the slot pool is observable, the original had no meters).

## Engine

### Realtime player

`drumcore::DrumKit` mirrors `DrumCoreAudioProcessor`:

- **Bank**: one `drum::Patch` plus, for every enabled voice, three pre-rendered
  velocity layers (`0.35`, `0.7`, `1.0`) rendered by `drum::renderVoice` at the
  host sample rate with salt 0 - the original `renderBank`.
- **Slots**: 48 slots. A note-on picks the nearest velocity layer, allocates the
  first free slot (or steals the oldest by order), and stores gain
  (`voiceGainDb + level` dB, velocity `clamp(v,0.01,1)^1.2`), equal-power pan
  gains and a play position. Rendering adds `sample * gain` into the block.
- **Choke**: a closed-hat or open-hat hit fades every active open-hat slot over
  4 ms (`1 / (0.004 * sampleRate)` per sample), like the original.
- **Note map**: 36 kick, 38 snare, 39 clap, 42 closed hat, 46 open hat, 45 tom.
- **Pad triggers**: `pad.01..pad.06` surface actions queue a bitmask that the
  audio thread drains at the next block with velocity 0.9 (the original
  editor's `triggerPad`).
- **Drum bus**: per sample `saturate(x, patch.bus.drive)` -> DC blocker ->
  `gain_db(bus.level_db) * gain_db(master)` -> `softClip(x, ceiling_db)`. The DC
  blockers are reset on prepare.

### Preset banks

The original renders the selected preset on the message thread from a 20 Hz
timer, gating audio with an `audioIdle`/`inProcessBlock` handshake while it
swaps a double bank. The port keeps the same "render on the message thread,
read on the audio thread" split but drops the handshake: every preset bank is
rendered at most once and then read-only, guarded by a per-bank atomic ready
flag. `paramChanged` (message thread) renders the requested bank if needed;
`beginBlock` (audio thread) swaps to it when ready and clears the slots. No
lock, allocation or wait ever happens on the audio thread, and a preset change
can never race with the bank being read.

## MIDI

- Note-on triggers a voice: velocity 0 is ignored (not a hit).
- Note-off does nothing: the voices are one-shots, exactly as in the original.
- CC 123 (all notes off) clears every slot.

## State

OPK payload v1: `u32 magic "DRMC" | u32 version | u32 count |
count x (u64 stableId, f32 normalised)` over the 8 parameters (the preset
included). Unknown IDs are ignored on load; parameters missing from an older
payload keep their current value. The adapter wraps the payload in the
CRC-checked OPKS envelope.

## Determinism

The renderer is integer-RNG and `drum::dmath` based (no libm transcendentals in
the audio path), so the same patch/sample rate/velocity renders the same bytes.
The test suite pins a FNV-1a hash of the `edm_kick` kick render and compares two
identical plugin runs sample for sample.

## Tests

`src/DrumcorePluginTests.cpp` (Catch2, 31 cases):

- original plugin checks: parameter count, preset list, every voice producing
  audio, pad trigger, preset switching, state round-trip, audio after restore;
- original core checks for the vendored modules: `dmath` against libm, RNG
  streams, JSON, WAV, factory preset well-formedness and JSON round-trip, voice
  renders, NaN sanitising, invalid voice/sample-rate rejection, sample-cache
  layering;
- OPK contract/robustness: parameter registry, preset bank switching, velocity
  layer/gain, hat choke, all-notes-off, note-off behaviour, slot-pool bound,
  master/level response, meters/scope, determinism, extremes, mono host,
  oversized blocks, sample rates, zero-allocation process, state validation.

## Build

See `plugins/drumcore/README.md`. The VST3 bundle is
`build/msvc-debug/VST3/Debug/DrumCore.vst3`.
