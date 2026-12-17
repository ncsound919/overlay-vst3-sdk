# SmokinMelody (OPK port)

Port of the JUCE plugin `E:\VST PLUGINS\SmokinMelody` (processor:
`source/plugin/source/PluginProcessor.{h,cpp}`) onto `opk::Plugin`.

SmokinMelody (host name "Overlay Melody") is a seeded chord-progression
generator. It blends nine genre "strains" into a harmonic personality, samples
a progression from the blended transition matrix, colours each chord, applies
harmonic techniques, and arranges the result into four MIDI parts (progression,
bass, accents, rhythm) with an optional drum track. The JUCE build also renders
an audition through an internal sine synth.

## Sources

- Engine: `source/core` (arrange, common, harmony, midi, music) - pure C++20,
  no JUCE. Copied verbatim into `plugins/smokinmelody/src/smokin`.
- Shell: `source/plugin/source/PluginProcessor.{h,cpp}` - APVTS layout, process
  loop, snapshot handoff, player ledger, JSON bridge.
- UI: `source/ui/apps/plugin-ui` (React/WebView) - reconstructed as a
  declarative OPK surface.

## Parameters

The first ten are the original APVTS parameters, in APVTS order, with the same
ranges, defaults and choice lists; IDs are lowercased for OPK.

| # | OPK id | Original id | Type | Range | Default |
|---|---|---|---|---|---|
| 1 | `seed` | `seed` | int | 1..999999 | 1 |
| 2 | `bars` | `bars` | choice | 2 / 4 / 8 bars (index 0..2) | 4 (index 1) |
| 3 | `root` | `root` | choice | 12 pitch classes, C..B | F# (6) |
| 4 | `mode` | `mode` | choice | major / natural minor / dorian / mixolydian | natural minor |
| 5 | `strain_a` | `strainA` | choice | 9 strains | Trap |
| 6 | `strain_b` | `strainB` | choice | 9 strains | Neo Soul |
| 7 | `blend` | `blend` | float | 0..1 step 0.01 | 0.3 (share of A) |
| 8 | `audition` | `audition` | bool | 0/1 | 1 |
| 9 | `swing` | `swing` | float | 0..1 step 0.01 | 0.18 |
| 10 | `complexity` | `complexity` | float | 0..1 step 0.01 | 0.55 |

The original kept the rest of the Under-the-Hood state outside APVTS (plain
members, edited over the JSON bridge). OPK's declarative surface can only bind
parameters, so that state is exposed as further host parameters. Defaults match
the original engine settings.

| OPK id | Meaning | Range | Default |
|---|---|---|---|
| `register_low`, `register_high`, `register_span` | chord voicing register and max span | 0..127, 0..127, 1..60 | 48, 84, 18 |
| `tempo` | session tempo for free-run playback and MIDI export | 20..300 BPM | 120 |
| `bass_behavior` | 0 auto, else `BassStyle` + 1 (808, walk, pump, sub, slap, pedal, soul, 80s) | 0..8 | 0 |
| `accent_behavior` | 0 auto, else `AccentStyle` + 1 (stabs, plucks, fills, none) | 0..4 | 0 |
| `drum_bank` | 0 auto, else `Strain` + 1 for the drum pattern | 0..9 | 0 |
| `track_<id>_mute`, `track_<id>_solo` | per-track mute/solo for progression, bass, accents, rhythm | 0/1 | 0 |
| `player_enabled` | session player advances a take per loop | 0/1 | 0 |
| `blend_mode` | 0 = A x B pair, 1 = custom nine-way mix | 0..1 | 0 |
| `weight_<strain>` | custom nine-way weights (used when `blend_mode` = 1) | 0..1 | Trap 0.5, Neo Soul 0.5 |

Meters: `out.l`, `out.r` (audition output, dBFS).

## Signal path

```
message thread                           audio thread
--------------                           ------------
params / UI actions
  -> regenerate()
       blendProfiles + generateProgression
       colourChord + applyHarmonyTricks
       arrangeSection (progression, bass, accents, rhythm)
       voice_chord voicings
  -> fixed Snapshot (2048 notes)  --->   read active slot
     published in a 3-slot ring          scheduleWindow(blockStart..blockEnd)
     (atomic index)                       -> note on/off at sample offsets
                                          -> 16-voice sine audition synth
                                          -> meters + scope
```

- Generation only ever runs on the message thread (parameter changes, UI
  actions, state load, and the player worker). The audio thread never
  allocates, locks or generates.
- The snapshot handoff is the original's: three slots and an atomic active
  index. The notes are stored in a fixed array instead of `shared_ptr` so the
  audio thread never touches a refcount.
- Timing follows the host transport (`ppqPosition`, tempo, playing). With no
  host transport (all-default context) the plugin free-runs on its internal
  beat clock, mirroring JUCE's "no play head" behaviour.
- Incoming MIDI notes audition the synth (the original ignored them); CC 120
  and 123 release all voices.
- OPK's VST3 adapter has no MIDI output, so the generated notes drive the
  internal audition and the UI snapshot; there is no host MIDI out.

## Audition voice

Port of `AuditionVoice`: sine oscillator, `level += (target - level) * 0.005`
attack, `level *= 0.9995` release, target `velocity * 0.16`, 16 voices with
oldest-voice stealing.

## State

`StateWriter` payload, message thread:

```
u32 "SML1" | u32 version | u32 paramCount |
paramCount x (u64 stableId, f32 plainValue) |
u32 ledgerCount | ledgerCount x LedgerEntry |
string currentEntryId
LedgerEntry: string id, u64 seed, u32 bars, u32 root, u32 mode, u32 strainA,
             u32 strainB, f32 blend, u8 favorite, u64 createdAt,
             u32 chordCount, strings, u32 romanCount, strings
```

Unknown parameter ids are skipped on load, so old presets keep loading after a
parameter is added. The adapter's CRC header guards corruption.

## UI protocol

`uiStateJson()` returns the original snapshot payload (params, chords with
voicings, tracks with MIDI notes, weights, transport, settings, player, ledger).
`uiAction()` accepts the original commands that are not plain parameters:

| action id | effect |
|---|---|
| `generate.puff` | seed + 1 (wraps at 999999) |
| `generate.random` | deterministic dice from the seed (seed, strain A, blend) |
| `player.next` | regenerate and push the take onto the ledger |
| `player.like` | mark the current take favourite |
| `player.clear` | drop unkept takes |
| `player.reset` | empty the ledger |
| `player.load` (payload: id) | recall a ledger take |
| `blend.sync` | copy the pair mix into the nine weights, switch to custom |
| `blend.solo.<strain>` | solo one strain in custom mode |
| `midi.export` (payload: path) | write the section as a type-1 SMF |

The player worker thread is the original `Timer`: the audio thread counts
elapsed loops, the worker advances a take when the player is on.

## Deviations from the JUCE build

1. No host MIDI output (OPK's adapter has none); the generated notes feed the
   audition synth, the meters/scope and the UI snapshot instead.
2. The Under-the-Hood state, track mute/solo, player switch and custom weights
   are host parameters (see above) so the declarative surface can bind them.
3. The player ledger lives in the plugin state chunk instead of
   `AppData/OverlayMelody/ledger.json`; the host project/preset carries it.
4. The React console (piano roll, chord strip, strain cards, ledger list) is
   declarative widgets only in OPK; the full snapshot is still exposed through
   `uiStateJson()`.
5. Incoming MIDI notes play the audition synth (the original cleared MIDI).
6. `generate.random` uses a seed-derived dice instead of `juce::Random`, to
   keep generation reproducible.
