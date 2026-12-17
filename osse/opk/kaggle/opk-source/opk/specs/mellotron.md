# Spec: Mellotron port

OPK plugin `plugins/mellotron`, ported from the JUCE plugin at
`E:\VST PLUGINS\Mellotron\plugin` (plus its WebView UI at
`E:\VST PLUGINS\Mellotron\ui`). Instrument: MIDI in, stereo out.

## Goal

Move the Mellotron M400 tape-replay instrument onto `opk::Plugin` without
touching its DSP. The original engine is a JUCE shell around a sample-playback
voice engine; the port re-expresses the shell (APVTS layout, process loop,
JSON state, WebView bridge) on OPK and keeps the DSP algorithms verbatim,
JUCE-free.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| DSP engine | `Mellotron/plugin/src/MellotronEngine.{h,cpp}` | Re-expressed JUCE-free as `src/mellotron/MellotronEngine.h`: algorithms, tuning, clamps and per-sample order kept; framework glue replaced |
| Parameter set, order | `MellotronAudioProcessor::createLayout()` in `PluginProcessor.cpp` | 20 entries, ids lowercased into `params.json` in the same order |
| Ranges, defaults | same `createLayout()` | Exact `AudioParameterFloat`/`Choice`/`Bool` ranges and defaults |
| Process loop | `MellotronAudioProcessor::processBlock()` + `MellotronEngine::process()` | Re-expressed on `opk::process` events; same per-block parameter read and per-sample render |
| MIDI | `MellotronEngine::handleMidi()` | Note on/off (velocity-0 note-on = off, as JUCE), all-notes-off / all-sound-off |
| Rack loading | `loadRackFromDir()`, `resolveMellotronBase()` | `src/mellotron/RackLibrary.h` + `WavFile.h`; folder resolution kept (env var, workspace path, relative paths) but only through explicit UI actions |
| State | `getStateInformation()` / `setStateInformation()` (JSON) | Re-expressed as OPK `StateWriter`/`StateReader`: stableId + plain value per parameter plus the last sample folder |
| Factory presets | `ui/src/App.tsx` `PRESETS` | 14 snapshots as host programs (`numPrograms`/`setProgram`) |
| UI layout | `ui/src/App.tsx` (`RACKS`, `TRACK_MODES`, knob grids, keyboard, tape scope, meters) | Reconstructed as a four-page declarative `surface.json` covering all 20 parameters |
| Original tests | `ui/test/logic.test.mjs` | `midiFromName` cases ported to `noteFromFileName` in Catch2; `clamp`/`fmtMs` are UI-only helpers with no C++ counterpart |

No JUCE code is copied; the JUCE plugin is a behavioural reference. The WAV
decode path is adapted from the OPK fleet decoder
`plugins/chord-studio-rompler/src/rompler/WavFile.h` (itself from
`plugins/chop-station/src/chop/WavFile.h`).

## Parameter layout

`params.json` keeps `createLayout()`'s order and is permanent: the `Param`
enum in `MellotronPlugin.h`, the generated registry and the engine snapshot
are all indexed by it.

- IDs are the JUCE IDs lowercased to match OPK's
  `^[a-z][a-z0-9_.-]*$` schema: `mixA -> mixa`, `tapeWear -> tapewear`,
  `reverbMix -> reverbmix`, `velocityAmt -> velocityamt`, `halfSpeed ->
  halfspeed`. The VST3 parameter ID is the FNV-1a hash of the lowercase string,
  so automation from the JUCE build does not map one-to-one.
- `rack` is `AudioParameterChoice` -> `kind: "choice"`, `min 0 .. max 9`; the
  ten rack names live in the surface `select` options.
- `halfSpeed` is `AudioParameterBool` -> `kind: "bool"`, `0..1`, default 0.
- `smoothMs` is 0 for every parameter: the original engine reads the atomics
  once per block and does its own per-voice smoothing.

| ID | Original | Range | Default |
|---|---|---|---|
| `rack` | Rack (choice) | 0..9 | 0 |
| `mixa` | Mix A | 0..1 | 1 |
| `mixb` | Mix B | 0..1 | 0 |
| `mixc` | Mix C | 0..1 | 0 |
| `tone` | Tone | 0..1 | 0.62 |
| `volume` | Volume | 0..1.5 | 0.82 |
| `pitch` | Pitch | -1..1 | 0 |
| `wow` | Wow | 0..1 | 0.12 |
| `flutter` | Flutter | 0..1 | 0.08 |
| `attack` | Attack (ms) | 0..2000 | 18 |
| `release` | Release (ms) | 5..5000 | 260 |
| `tapewear` | Tape Wear | 0..1 | 0.18 |
| `mechanics` | Mechanics | 0..1 | 0.12 |
| `spread` | Spread | 0..1 | 0.35 |
| `detune` | Detune | 0..1 | 0.08 |
| `drive` | Drive | 0..1 | 0.15 |
| `reverbmix` | Reverb Mix | 0..1 | 0.18 |
| `reverbsize` | Reverb Size | 0..1 | 0.55 |
| `velocityamt` | Velocity Amount | 0..1 | 0.75 |
| `halfspeed` | Half Speed (bool) | 0..1 | 0 |

Meters: `out.l`, `out.r` (dBFS, -60..6).

## Sample library

The original decoded `Mellotron Samples\<Rack>\*.wav|aif` at construction and
could embed its WebView UI assets via BinaryData. OPK has no binary-resource
mechanism, so:

- Samples are loaded from files through the UI `file` action `samples.load`
  (the user picks any WAV inside a rack folder or base folder), the
  `samples.autodetect` button (env `MELLOTRON_SAMPLES_DIR`, the original's
  workspace path, or common relative paths), `samples.reload` and
  `samples.clear`. The same API is public on the plugin for tests.
- Only WAV is decoded (PCM 8/16/24/32, float 32/64, extensible). The shipped
  library is 350 `.wav` files; AIFF and the compressed formats JUCE's
  `AudioFormatManager` could read are not decoded.
- The sample bytes never enter the plugin binary or the host state chunk; the
  state stores only the last folder path so a reopened project can reload it.

An immutable `RackSet` is published to the audio thread through an atomic
pointer (shared per-rack `shared_ptr`s). The audio thread only dereferences it;
the message thread frees the previous set after a two-second grace period, so
no lock, allocation or free happens on the audio thread.

## Process loop

1. `ParamValue` events are denormalised into atomic targets.
2. The live rack snapshot is read; when the pointer changed, voices are
   dropped (the reverb tail survives).
3. One parameter snapshot per block; note/MIDI events are handled at block
   start exactly like the original's `MidiBuffer` loop.
4. Per sample: LFO wobble, per-voice envelope/release, three-track read with
   the same linear interpolation and increment clamps, tape wear/mechanics
   noise, tanh drive, per-voice one-pole low-pass, A/B/C stereo spread, volume,
   Schroeder reverb, meter ballistics.
5. The output feeds the UI scope ring and the `out.l`/`out.r` meters (dBFS).

## State

Payload v1 (`StateWriter`/`StateReader`, wrapped in OPK's versioned CRC chunk):

```
u32 magic "MEL1" | u32 version | u32 count
count x (u64 stableId, f32 plain) | string lastSamplePath
```

A legacy count-first payload (no magic) migrates on load: known parameters are
kept, the rest stay at their defaults and no sample folder is reloaded.

## UI

`surface.json` (theme `tape`, four pages) reconstructs the WebView editor:

- **Tape**: rack `select`, on-screen `keys`, `scope`, A/B/C mix knobs, the five
  track-mode buttons (actions `track.a/ab/b/c/bc`), pitch, tone, half-speed,
  volume, program selector and output meters.
- **Character**: attack, release, wow, flutter, tape wear, mechanics.
- **Studio**: spread, detune, drive, reverb mix/size, velocity amount.
- **Library**: sample file action and auto-detect/reload/unload buttons.

## Deviations

1. **Samples are explicit, not automatic.** The original loaded every rack in
   the processor constructor (with machine-specific hardcoded paths). The port
   loads them through UI actions / the public message-thread API.
2. **WAV only.** The original's `AudioFormatManager` also read AIFF, FLAC and
   OGG; the shipped library is WAV-only and the port decodes WAV.
3. **Deterministic noise.** `juce::Random` is unseeded in the original, so its
   wear/mechanics noise changed every run. The port uses a fixed-seed
   xorshift32 (re-seeded on `reset()`), which OPK's determinism rule requires.
4. **Rack fallback does not move the host parameter.** The original wrote the
   fallback rack index back into its `rack` atomic (the UI knob jumped). OPK
   parameters are host-owned, so the fallback is internal only.
5. **User presets become host presets.** The original saved JSON presets to
   `Documents/MellotronM400/Presets`. The port exposes the 14 factory
   snapshots as host programs and leaves user preset management to the host.
6. **Shared zone list.** The original copied each decoded sample into tracks
   A/B/C; all three tracks read identical data, so the port keeps one zone
   list per rack (bit-identical output, a third of the memory).
7. **Deterministic file order.** Rack files are sorted by path before decoding
   (the original used filesystem order); duplicate root notes resolve
   deterministically.
8. **Editor keyboard.** The original had a 37-key keyboard with octave shift
   and computer-key mapping; the surface uses OPK's shared `keys` widget
   (C3-C5).
9. **Meters are dBFS.** OPK meters are dB (-60..6), the original UI displayed
   linear values.

## Tests

`src/MellotronPluginTests.cpp` drives the plugin through `opk::Plugin`
(`PrepareContext{48000, 512}`): 33 Catch2 cases / 12795 assertions.

- Original UI logic (`logic.test.mjs`): the `midiFromName` table, the reject
  list and the full G2-F5 range check, ported to `noteFromFileName`.
- OPK: parameter surface (ids, ranges, defaults, kinds, meters), rack decoding
  (sorted zones, source rate, base-folder loads, missing folder), playback
  (audible note, nearest-zone fallback), pitch tracking, source-rate
  resampling, half-speed, ±2-semitone pitch parameter, velocity amount,
  release, all-notes-off, 16-voice stealing, reverb tail, mono fold-down,
  determinism (two instances byte-identical, reset replay), extremes
  (min/max/mid over a 3-note chord), parameter events, clamping, factory
  programs, track-mode actions, UI state, state round-trip (parameters and
  sample path), corrupt/unknown-version rejection and legacy migration.
