# Effecto

Performance stutter, glitch and multi-effect gestures. Stereo in, stereo out;
MIDI notes C1..B2 (24..47) trigger the 24 gesture pads. Ported from the JUCE
plugin `E:\VST PLUGINS\Effecto`.

- Plugin id: `effecto` (unique id `1647389341`)
- Vendor: Overlay
- Type: audio effect (`isInstrument = false`)
- Parameters: 55 (54 from the original APVTS layout + `dictator`)
- Meters: `in.l`, `in.r`, `out.l`, `out.r` (dB)
- Latency: 0 samples (the perform engine reads live input and captured history;
  it does not delay the dry path)

## Sources

| Layer | Source | Treatment |
|---|---|---|
| Perform engine | `Effecto/Source/Engine.h` | DSP reused verbatim; JUCE substrate replaced |
| Parameter layout | `Effecto/Source/PluginProcessor.cpp` (`createLayout`) | Re-expressed as `params.json` |
| Gesture bank | `Effecto/src/bridge/spec.ts` (`GESTURES`, `CHAIN`) | Re-expressed as `src/effecto/FactoryBank.h` |
| Editor | `Effecto/src/App.tsx`, `src/panels/LivePanel.tsx` | Re-expressed as a declarative `surface.json` |
| Tests | `Effecto/tools/engine_tests.cpp`, `tools/plugin_tests.cpp` | Re-expressed in Catch2 |

## Architecture

```
plugins/effecto/
  params.json                     55 parameters + 4 meters
  surface.json                    declarative UI (6 pages)
  vst3/EffectoVst3.cpp             VST3 entry, permanent class ID
  src/EffectoPlugin.h             opk::Plugin: params, events, meters,
                                  scope, response, state, ui bridge
  src/effecto/Engine.h            the ported perform engine (JUCE-free)
  src/effecto/FactoryBank.h       the 24 factory gestures + default chain
  src/EffectoPluginTests.exe      Catch2 suite
  generated/                      opk-codegen output (do not edit)
```

### Signal flow

```
host in -> capture ring (4 s) -> [gesture chain, wet] --fade--+
                 |                                             |
                 +---------------- dry -----------------------> blend (mix)
                                                               -> output trim
                                                               -> -0.1 dBFS limiter
                                                               -> host out
```

- The ring always captures the input, so a gesture can reach back in time.
- The gesture chain is the routed module order (default:
  `stutter, glitch, varispeed, ring, filter, degrade, drop`). `stutter`,
  `glitch`, `varispeed` and `tape` share one perform stage; the rest are
  independent processors applied in chain order.
- A gesture owns the lane values that drive its modules: each lane is a
  break-point envelope over the gesture length, evaluated every 32 samples,
  and blended with the parameter value by `intensity * dictator`.
- When a gesture ends the chain keeps running through a short fade so
  filter/degrade/ring/space do not snap back to dry and click.

### Modules

| Module | Parameters | What it does |
|---|---|---|
| stutter | sdiv, sfeel, sgate, srev | Loop a slice of the ring, optional reverse and gate |
| glitch | gchop, gskip, grev, gseed | Slice looper that reseeds / skips / reverses slices from a seeded RNG |
| varispeed | vrate, vcurve, vmix | Movable read head (0.02x..2x) with crossfaded second head above unity |
| tape | trate, tcurve, tmix | Varispeed plus tape saturation |
| ring | rfreq, rfm, rres | Ring modulator with FM and feedback resonance |
| filter | cutoff, resonance, drive | 24 dB/oct TPT SVF low-pass with input saturation |
| degrade | bits, rate, noise | Sample-and-hold bit crusher, 24 dB reconstruction LP, noise bed |
| drop | droplen, dropdepth, dropcurve | Beat-timed low-pass/gain cut that re-opens on the downbeat |
| gate | gtdiv, gtlen, gtmix | Rhythmic gate against `beatsElapsed` |
| slicer | sldiv, sldepth, slmix | Half-cycle amplitude chopper |
| phaser | phrate, phdepth, phfb | Four-stage all-pass phaser with feedback |
| flutter | frate, fdepth, fmix | Fractional modulated delay (tape wobble) |
| comb | cfreq, cfb, cmix | Tuned feedback comb with damped feedback |
| shaper | shdrive, shtone, shmix | Envelope-normalised saturator + tone low-pass |
| space | spsize, spdamp, spmix | 4-comb / 2-allpass reverb, RT60 from size |

### Pads and MIDI

- Notes 24..47 map to slots 0..23. Note-on triggers, note-off releases.
- Release modes per gesture: `cut` (stop now), `finish` (run to length),
  `hold` (keep until release/retrigger), `grid` (end on the next grid line).
- `triggerquantize` delays a trigger to the next grid line when the host
  reports a playing transport (otherwise it waits the grid interval).
- `sync` follows the host tempo; off runs at a fixed 90 BPM.
- `macrorate` multiplies gesture speed (0.25x..4x).

### Factory bank

The 24 gestures from the original UI spec (names, modules, lengths, release
modes and lanes) are compiled in. The bank is part of the plugin state, so a
saved project restores edited gestures. The default chain is the original
`chainIds` order.

### UI surface

`surface.json` re-expresses the editor as six pages:

| Page | Content |
|---|---|
| Live | sync, midi thru, trigger quantize, dictator, mix/intensity/macro rate/output, in/out meters, scope |
| Stutter & Glitch | stutter, glitch, varispeed, tape, drop |
| Tone | filter (+ response curve), degrade, shaper, space |
| Rhythm | gate, slicer, phaser, flutter, comb, ring |
| Pads | 24 pad trigger buttons, panic, factory-bank restore |
| Analysis | scope, spectrum, stereo, filter response, output meters |

Every parameter appears on a page. The pad buttons dispatch `trigger.N`
UI actions; `panic` stops every pad and `bank.factory` restores the factory
bank.

## Parameters

All IDs are lowercase and permanent. `skew` is UI metadata only (OPK's
normalisation is linear); ranges, defaults and choice counts match the JUCE
`NormalisableRange`s exactly.

| # | ID | Name | Range | Default | Unit | Group |
|---|---|---|---|---|---|---|
| 1 | `sdiv` | Stutter Division | 1/4 / 1/8 / 1/16 / 1/32 / 1/64 | 2 | - | Stutter |
| 2 | `sfeel` | Stutter Feel | STRAIGHT / TRIPLET / DOTTED | 0 | - | Stutter |
| 3 | `sgate` | Stutter Gate | 0..1 | 0.55 | % | Stutter |
| 4 | `srev` | Reverse Stutter | OFF / ON | 0 | - | Stutter |
| 5 | `gchop` | Glitch Chop | 0..1 | 0.4 | % | Glitch |
| 6 | `gskip` | Glitch Skip | 0..1 | 0.2 | % | Glitch |
| 7 | `grev` | Glitch Reverse | 0..1 | 0.15 | % | Glitch |
| 8 | `gseed` | Glitch Seed | 0..999 | 1 | - | Glitch |
| 9 | `vrate` | Varispeed Rate | 0.05..2 | 1 | x | Varispeed |
| 10 | `vcurve` | Varispeed Curve | 0..1 | 0.5 | % | Varispeed |
| 11 | `vmix` | Varispeed Mix | 0..1 | 1 | % | Varispeed |
| 12 | `rfreq` | Ring Frequency | 20..4000 | 220 | Hz | Ring |
| 13 | `rfm` | Ring FM Depth | 0..1 | 0.3 | % | Ring |
| 14 | `rres` | Ring Resonance | 0.5..20 | 4 | :1 | Ring |
| 15 | `cutoff` | Filter Cutoff | 20..20000 | 12000 | Hz | Filter |
| 16 | `resonance` | Filter Resonance | 0.71..8 | 1.2 | :1 | Filter |
| 17 | `drive` | Filter Drive | 0..1 | 0.2 | % | Filter |
| 18 | `bits` | Bit Depth | 4..16 | 16 | bit | Degrade |
| 19 | `rate` | Sample Rate | 1..48 | 48 | kHz | Degrade |
| 20 | `noise` | Noise Bed | 0..1 | 0.1 | % | Degrade |
| 21 | `droplen` | Drop Length | 0.25..4 | 1 | bt | Drop |
| 22 | `dropdepth` | Drop Depth | 0..1 | 0.8 | % | Drop |
| 23 | `dropcurve` | Drop Curve | 0..1 | 0.35 | % | Drop |
| 24 | `trate` | Tape Rate | 0.25..2 | 0.5 | x | Tape |
| 25 | `tcurve` | Tape Curve | 0..1 | 0.5 | % | Tape |
| 26 | `tmix` | Tape Mix | 0..1 | 0.8 | % | Tape |
| 27 | `gtdiv` | Gate Division | 1/4 / 1/8 / 1/16 / 1/32 | 2 | - | Gate |
| 28 | `gtlen` | Gate Length | 0.05..1 | 0.35 | % | Gate |
| 29 | `gtmix` | Gate Mix | 0..1 | 1 | % | Gate |
| 30 | `phrate` | Phaser Rate | 0.05..8 | 0.8 | Hz | Phaser |
| 31 | `phdepth` | Phaser Depth | 0..1 | 0.6 | % | Phaser |
| 32 | `phfb` | Phaser Feedback | 0..1 | 0.35 | % | Phaser |
| 33 | `sldiv` | Slicer Division | 1/4 / 1/8 / 1/16 / 1/32 | 2 | - | Slicer |
| 34 | `sldepth` | Slicer Depth | 0..1 | 0.6 | % | Slicer |
| 35 | `slmix` | Slicer Mix | 0..1 | 1 | % | Slicer |
| 36 | `frate` | Flutter Rate | 0.1..12 | 3.2 | Hz | Flutter |
| 37 | `fdepth` | Flutter Depth | 0..1 | 0.35 | % | Flutter |
| 38 | `fmix` | Flutter Mix | 0..1 | 0.6 | % | Flutter |
| 39 | `cfreq` | Comb Tuning | 20..2000 | 320 | Hz | Comb |
| 40 | `cfb` | Comb Feedback | 0..0.95 | 0.55 | % | Comb |
| 41 | `cmix` | Comb Mix | 0..1 | 0.6 | % | Comb |
| 42 | `shdrive` | Shaper Drive | 0..24 | 6 | dB | Shaper |
| 43 | `shtone` | Shaper Tone | 0..1 | 0.5 | % | Shaper |
| 44 | `shmix` | Shaper Mix | 0..1 | 0.7 | % | Shaper |
| 45 | `spsize` | Space Size | 0..1 | 0.5 | % | Space |
| 46 | `spdamp` | Space Damp | 0..1 | 0.4 | % | Space |
| 47 | `spmix` | Space Mix | 0..1 | 0.35 | % | Space |
| 48 | `triggerquantize` | Trigger Quantize | OFF / 1/4 / 1/2 / 1 BEAT / 2 BEATS | 0 | - | Performance |
| 49 | `mix` | Mix | 0..1 | 1 | % | Macro |
| 50 | `intensity` | Macro Intensity | 0..1 | 1 | % | Macro |
| 51 | `macrorate` | Macro Rate | 0.25..4 | 1 | x | Macro |
| 52 | `sync` | Tempo Sync | OFF / ON | 1 | - | Performance |
| 53 | `midithru` | MIDI Thru | OFF / ON | 1 | - | Performance |
| 54 | `output` | Output Trim | -24..6 | 0 | dB | Macro |
| 55 | `dictator` | Dictator | 0..2 | 1 | % | Performance |

`docs/generated/effecto-params.md` is the codegen-verified copy of this table.

## Real-time safety

The original used a `juce::SpinLock` around routing and an atomic
`shared_ptr` for the bank. Both are replaced so the audio thread never locks,
allocates or frees:

- **Bank**: `SeqTransfer<Bank>` - the message thread writes a POD bank under a
  seqlock; the audio thread validates a snapshot in private scratch storage and
  adopts it at block start. A gesture copies its own `GestureData` when it
  starts, so a later bank edit cannot invalidate a running gesture.
- **Routing**: the same seqlock over a fixed `RoutingTable` (module bits, not
  strings).
- **Events**: the original SPSC queue (`enqueueTrigger/Release/Stop`).
- **Parameters**: atomics; the engine reads them once per block.
- The ring buffer, delay lines and all module state are fixed-capacity
  `std::vector`s allocated in `prepare()`.
- Denormals are flushed with `opk::rt::ScopedNoDenormals`.

## State

Payload v1 (`"EF01"`):

```
u32 magic | u32 version | u32 paramCount |
paramCount x (u64 stableId, f32 plain) |
u32 chainCount | chainCount x string |
u32 bypassCount | bypassCount x string |
u32 gestureCount | gestureCount x gesture

gesture: u32 slot | string name | u32 modules | f32 lengthBeats |
         u32 release | u32 laneCount | laneCount x lane
lane:    string paramId | u32 shape | u32 pointCount |
         pointCount x (f32 t, f32 v, f32 curve)
```

The OPK CRC chunk wraps the payload, so a truncated or corrupted state is
rejected before load. Unknown parameter IDs are ignored (forward compatible);
invalid module ids, slots, or counts reject the state.

## Deviations from the JUCE plugin

- `dictator` was a UI-only performance fader (not an APVTS parameter); it is
  promoted to parameter 55 so the declarative surface can drive it. It is
  saved with the state.
- `midiThru` is kept as a parameter for state/preset compatibility, but OPK's
  VST3 adapter does not expose MIDI output, so it gates nothing. The original
  used it to clear the outgoing MIDI buffer.
- The standalone app's built-in demo loop is not ported: OPK plugins are hosted
  effects and must never replace the host's audio (the original's own tests
  guard exactly that regression).
- The WebView editor's free-form pad editor, gesture customizer, randomizer,
  undo history and browser are not expressible in OPK's declarative surface.
  The pads can be triggered from the surface or by MIDI, every parameter is
  editable, and the bank still round-trips through state.
- `juce::AudioParameterBool`-style switches stay two-choice parameters
  (`srev`, `sync`, `midithru`), matching the original's deliberate choice.
- The engine's `normFn`/`convertFn` take a dense parameter index instead of a
  string: the mapping is checked by `static_assert` against the engine enum.

## Tests

`src/EffectoPluginTests.cpp` (Catch2, 27 cases, 402 assertions):

- Engine (original `engine_tests.cpp`): quiet signal bit-exact, output trim the
  only gain below the ceiling, hot input and boosted trim held at the ceiling,
  limiter recovery after a hot burst, sustained hot burst at the ceiling,
  triggered stutter stays active.
- Plugin (original `plugin_tests.cpp`): defaults pass host audio unchanged,
  silence stays silent, a MIDI gesture processes host audio, the gesture
  follows the input, a gesture on silence stays silent, parameter and bank
  state round-trips.
- OPK additions: parameter surface vs generated schema, ranges/defaults,
  `paramChanged` clamping/NaN, determinism (bit-identical instances),
  extremes (finite, bounded by the ceiling), 1/17/4096/0-sample blocks, mono
  host, meters, response curve, trigger quantize, factory bank/chain, every
  factory gesture altering the audio within bounds, and UI pad actions.
