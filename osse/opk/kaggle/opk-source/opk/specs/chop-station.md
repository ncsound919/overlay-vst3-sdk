# Spec: Chop Station port

OPK plugin `plugins/chop-station`, ported from the JUCE plugin at
`E:\VST PLUGINS\Chop-Station` (`source/Chop Station`). Instrument: MIDI notes
in, stereo sampler audio out.

## Goal

Chop Station is a sampler/slicer with a 16-step sequencer, note repeat,
arpeggiator, sample zones (keygroups, velocity layers, round robin), MPC-style
resampling and a master FX chain. The JUCE plugin is a `juce::AudioProcessor`
around `Source/Dsp/ChopEngine.h` plus a WebView2 React console.

The port keeps the engine algorithms and re-expresses them on `opk::Plugin`:

- every host parameter of the original layout;
- the DSP: slicing, zones, 24 voices, time-stretch grains, sequencer, repeat,
  arp, delay/reverb sends, master FX, resampling capture;
- state (parameters, step mask/velocities, mute groups, markers, sends,
  sample and zone paths);
- the declarative UI surface and the plugin/UI bridge (`uiStateJson`,
  `uiAction`).

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter layout | `Source/PluginProcessor.cpp::createLayout` | Re-expressed as `params.json` (42 parameters, same IDs, ranges, defaults, units) |
| Process loop | `PluginProcessor::processBlock`, `readSettings` | Re-expressed on `opk::Plugin::process` |
| Sampler engine | `Source/Dsp/ChopEngine.h` | Ported to `src/chop/ChopEngine.h`; same algorithms, JUCE types replaced |
| DSP primitives | `shared/csdsp/Csdsp.h` (workspace copy at `Percussion/source/shared/csdsp/Csdsp.h`) | `src/chop/Csdsp.h`: Biquad/DelayLine/BitCrusher/softClip/detectSlices re-expressed without JUCE |
| WAV decoding | `plugins/overlay-reverb/src/dsp/IrLoader.h` (same fleet) | `src/chop/WavFile.h` adapted: RIFF/WAVE decode, no resampling (samples play at source rate) |
| State | `getStateInformation` / `setStateInformation` | Re-expressed as OPK payload v1 (magic, version, params, engine fields, zone paths) |
| UI | `src/` React console + `fx::WebEditorBase` config | `surface.json` for the shared OPK React UI; bespoke console features through `uiAction`/`uiStateJson` |
| Tests | `tests/ChopTests.cpp` | Re-expressed in Catch2 plus determinism/extremes/state/block-size cases |

No JUCE code is copied. The engine is a port of the original algorithms; the
csdsp primitives are the shared ChordStudio DSP re-expressed with std instead of
juce helpers.

## Parameter layout

The original `createLayout` has 45 parameters: the 42 musical parameters plus
the shared `vst-unified` standard layer (`uniMix`, `uniOversample`,
`uniAutogain`). OPK owns the standard layer, so the three unified parameters are
dropped (same decision as the Overlay Reverb port) and the 42 Chop Station
parameters are kept in the original order with the original IDs.

| # | ID | Range | Default | Unit | Kind |
|---|---|---|---|---|---|
| 1 | `pitch` | -24..24 | 0 | st | continuous |
| 2 | `fine` | -100..100 | 0 | ct | continuous |
| 3 | `gain` | 0..2 | 1 | - | continuous |
| 4 | `pan` | -1..1 | 0 | - | continuous |
| 5 | `reverse` | 0/1 | 0 | - | bool |
| 6 | `attack` | 0.0005..2 | 0.002 | s | continuous |
| 7 | `decay` | 0.001..4 | 0.35 | s | continuous |
| 8 | `sustain` | 0..1 | 1 | - | continuous |
| 9 | `release` | 0.005..4 | 0.08 | s | continuous |
| 10 | `choke` | 0..4 | 0 | - | int |
| 11 | `filtertype` | 0..3 | 1 | - | choice |
| 12 | `cutoff` | 20..20000 | 18000 | Hz | continuous |
| 13 | `resonance` | 0.1..20 | 1 | - | continuous |
| 14 | `drive` | 0..1 | 0 | - | continuous |
| 15 | `bits` | 4..16 | 16 | bit | continuous |
| 16 | `stretch` | 0.5..2 | 1 | x | continuous |
| 17 | `lofi` | 0/1 | 0 | - | bool |
| 18 | `lofibits` | 4..16 | 12 | bit | continuous |
| 19 | `lofirate` | 1..16 | 1 | - | int |
| 20 | `delaymix` | 0..1 | 0 | - | continuous |
| 21 | `delaytime` | 0.01..2 | 0.25 | s | continuous |
| 22 | `delayfb` | 0..0.95 | 0.35 | - | continuous |
| 23 | `reverbmix` | 0..1 | 0 | - | continuous |
| 24 | `mastergain` | 0..2 | 0.85 | - | continuous |
| 25 | `bpm` | 40..240 | 120 | - | continuous |
| 26 | `seqplay` | 0/1 | 0 | - | bool |
| 27 | `sensitivity` | 0..1 | 0.45 | - | continuous |
| 28 | `slices` | 1..32 | 16 | - | int |
| 29 | `swing` | 50..75 | 50 | % | continuous |
| 30 | `noterepeat` | 0/1 | 0 | - | bool |
| 31 | `repeatrate` | 0..3 | 2 | - | choice |
| 32 | `chopmode` | 0..2 | 0 | - | choice |
| 33 | `griddiv` | 0..4 | 3 | - | choice |
| 34 | `warpmode` | 0..1 | 0 | - | choice |
| 35 | `srctempo` | 40..240 | 120 | BPM | continuous |
| 36 | `scaletype` | 0..5 | 0 | - | choice |
| 37 | `arpon` | 0/1 | 0 | - | bool |
| 38 | `arpmode` | 0..3 | 0 | - | choice |
| 39 | `arprate` | 0..3 | 2 | - | choice |
| 40 | `arpoctaves` | 1..4 | 1 | - | int |
| 41 | `arpgate` | 0.05..1 | 0.6 | - | continuous |
| 42 | `clocksync` | 0/1 | 1 | - | bool |

Choice meanings (same order as the original `StringArray`s):

- `filtertype`: None, Low Pass, High Pass, Band Pass.
- `repeatrate`, `arprate`: 1/4, 1/8, 1/16, 1/32.
- `chopmode`: Threshold, Grid, Manual.
- `griddiv`: 1/2, 1/4, 1/8, 1/16, 1/32 (2/4/8/16/32 slices).
- `warpmode`: Off, Tempo.
- `scaletype`: Off, Major, Minor, Pentatonic, Dorian, Harmonic Minor.
- `arpmode`: Up, Down, Up/Down, Random.

The original log-skewed ranges (`attack`, `decay`, `release`, `cutoff`,
`resonance`, `bits`, `lofibits`, `delaytime`) keep their `setSkewForCentre`
curve as `skew` metadata. OPK host automation is linear in plain units (the
adapter's normalisation is `ParamInfo::normalise`); `skew` is a UI hint.

## Process loop

`ChopStationPlugin::process` on the audio thread:

1. `rt::ScopedNoDenormals`.
2. `ParamValue` events -> atomic plain targets (`paramChanged` is the same
   store on the message thread). Parameters are consumed at block start, like
   the original APVTS read.
3. Build `chopstation::Settings` from the atomics; host transport fills
   `hostBpm`, `ppq` and `hostPlaying`.
4. `Engine::process`: clear the output, dispatch note events (note-on/off,
   all-notes-off), run the sequencer / note repeat / arp for the block, render
   in 1024-sample chunks, then the master FX.
5. If a resample capture is armed, append the finished output to the capture
   ring (audio thread only try-locks; it never waits).
6. Publish output peaks to the `out.l` / `out.r` meters and the stereo scope.

## Engine

- **Voices**: 24 slots; ADSR with quick-release choke; per-voice bitcrusher +
  tube drive; linear-interpolated sample read at `pitch * zone pitch * source
  rate / host rate`; reverse playback; two-grain overlap-add time stretch when
  `stretch` is outside 1 +/- 0.002.
- **Slicing**: threshold onset detection (10 ms energy frames, positive flux,
  zero-crossing snap), grid (equal divisions) or manual markers (sorted
  fractions, sample start always included). The slice map is per zone.
- **Zones**: 4 zones with key/velocity windows, optional keygroup root note,
  round robin groups and gain. A note can stack zones unless they share a
  round-robin group.
- **Sequencer**: 16 steps, per-step velocity, swing pair timing, host PPQ lock
  (`clocksync`) or internal clock.
- **Note repeat**: held-note retrigger at 1/4..1/32 of the effective clock.
- **Arp**: up/down/up-down/random over held notes, octave range, gate.
- **Capture/resample**: 30 s stereo ring at the host rate; finish normalises to
  -1 dBFS and publishes the result as zone 0.
- **Sends**: per-slice delay and reverb sends on their own buses.
- **Master FX**: lo-fi crusher, state-variable-ish RBJ biquad (LP/HP/BP),
  feedback delay, reverb.

## Threading and real-time safety

- Sample data, slice maps and zone mappings are behind one `std::mutex`.
  Message-thread operations (load, reslice, state) take it; the audio thread
  only `try_lock`s at note-on and drops the note if a load is in flight.
- Voices hold `std::shared_ptr` references to their sample. A replaced sample is
  moved to a retired list; the audio thread only decrements a refcount, and the
  message thread frees the buffer once no voice can reach it
  (`Engine::pruneRetired`).
- The capture ring uses a try-lock on the audio thread.
- The arp random is a seeded xorshift (deterministic per instance), replacing
  `juce::Random`.

## State

OPK payload v1:

```
u32 magic "CS01" | u32 version (1) | u32 count |
count x (u64 stableId, f32 plain) |
u32 stepMask | 16 x f32 stepVelocity |
32 x u8 sliceMuteGroup | u32 markerCount | markerCount x f32 |
32 x f32 sliceDelaySend | 32 x f32 sliceReverbSend |
string samplePath |
4 x (string zonePath, f32 keyLo, keyHi, velLo, velHi, rrGroup, rootNote, gain)
```

- Unknown parameter IDs are ignored; missing ones keep their current value.
- Non-finite values are dropped, counts are bounds-checked.
- Sample and zone paths reload from disk when the files exist; the slice map is
  re-derived from the restored parameters and markers.
- A foreign magic, a future version or a truncated payload is rejected.
- The original JUCE XML/`CHOPS` blob is not readable through the OPK adapter's
  CRC envelope; old sessions must be re-saved/imported through their sample and
  mapping values.

## UI

`surface.json` (`opk.ui/2`, rack theme) covers all 42 parameters on seven
pages: Sampler (load/re-slice/arm zone, voice, amp, output + scope + keys),
Sequencer, Chop, Filter & Texture, Space, Arp and Analysis.

The original console is a bespoke React app. Everything that has a declarative
widget is in the surface; the rest is served by the plugin bridge:

- `uiStateJson`: sample name, waveform peaks (128 buckets), slice fractions,
  16 step states, manual markers, per-zone mapping/hits, arp/repeat counts,
  resampling flag, armed zone.
- `uiAction`: `loadSample` (file action, loads the primary sample or the armed
  zone), `reslice`, `resample.start`, `resample.finish`, `zoneTarget.N`,
  `zoneClear.N`, `marker.add`/`marker.move`/`marker.remove`/`marker.clear`,
  `zoneMapping` (`index,keyLo,keyHi,velLo,velHi,rrGroup,rootNote,gain`).

Not representable in the declarative surface (no widget yet): the waveform
marker editor, the 4x4 pad grid with per-step velocity/mute-group editing, and
the zone mapping table. Their bridge actions exist and are tested; a richer
widget would expose them visually.

## Deviations

| Original | Port | Why |
|---|---|---|
| `uniMix`, `uniOversample`, `uniAutogain` | dropped | OPK owns the shared standard layer |
| `juce::Reverb` | `csdsp::Reverb` (Freeverb family) | JUCE is banned; same comb/allpass topology |
| `juce::Random` arp | seeded xorshift | OPK determinism rule |
| Embedded factory loop extracted to disk | not embedded | OPK has no binary-resource mechanism; load a sample through the file action |
| APVTS skew curves host-side | `skew` UI metadata only | OPK's parameter normalisation is linear |
| Web console with bespoke widgets | surface + `uiAction`/`uiStateJson` | Share the OPK React UI |

## Tests

`src/ChopStationPluginTests.cpp`, Catch2, 17 cases / 1805 assertions:

- The original suite: silence without a sample, load+trigger, chop modes
  (grid/manual/threshold), zones (key range, round robin, keygroup), swing/warp/
  clock/scale math, note repeat, arp, resampling capture, console marker/zone/
  send edits surviving a state round-trip.
- OPK additions: parameter registry matches the generated schema (IDs, order,
  defaults, lowercase, unique stable IDs), `paramChanged` clamps/NaN/paramValue,
  bit-identical determinism across two instances, extremes on every parameter,
  oversized and zero-size blocks, mono output, meters, UI state JSON, and a
  release-only allocation probe.

## Build and verify

From the OPK root in a `vcvars64` shell:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_chop-station opk_chop_station_tests
.\build\msvc-debug\plugins\chop-station\opk_chop_station_tests.exe
```

pluginval strictness 5 on `build/msvc-debug/VST3/Debug/Chop Station.vst3`:
**SUCCESS**.
