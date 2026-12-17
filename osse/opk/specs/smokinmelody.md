# SmokinMelody (OPK port)

Port of the JUCE plugin `E:\VST PLUGINS\SmokinMelody` (processor:
`source/plugin/source/PluginProcessor.{h,cpp}`) onto `opk::Plugin`.

SmokinMelody (host name "Overlay Melody") is a seeded chord-progression
generator. It blends nine genre "strains" into a harmonic personality, samples
a progression from the blended transition matrix, colours each chord, applies
harmonic techniques, and arranges the result into five MIDI parts (progression,
bass, accents, rhythm, background vocals) with an optional drum track. The JUCE
build also renders an audition through an internal sine synth.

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
| `track_<id>_mute`, `track_<id>_solo` | per-track mute/solo for progression, bass, accents, rhythm, vocals | 0/1 | 0 |
| `player_enabled` | session player advances a take per loop | 0/1 | 0 |
| `blend_mode` | 0 = A x B pair, 1 = custom nine-way mix | 0..1 | 0 |
| `weight_<strain>` | custom nine-way weights (used when `blend_mode` = 1) | 0..1 | Trap 0.5, Neo Soul 0.5 |
| `rompler_on`, `rompler_category`, `rompler_pick`, `rompler_level` | Rompler one-shot layer: on/off, bank category (0 auto/bells), one-shot pick (0 auto/seed), level % | 0/1, 0..19, 0..2047, 0..100 | 1, 0, 0, 35 |
| `style_vocals`, `track_vocals_mute`, `track_vocals_solo` | vocal player style (0 auto + 10 styles) and the Vocals track mute/solo | 0..10, 0/1, 0/1 | 0, 0, 0 |
| `vox_on`, `vox_vowel`, `vox_formant`, `vox_choir`, `vox_breath`, `vox_vibrato`, `vox_humanize`, `vox_level` | formant vox engine: on/off, vowel (0 auto, Ah..Ee), tract shift in semitones, singers per note, breath %, vibrato %, humanize %, level % | 0/1, 0..5, -12..12, 1..4, 0..100, 0..100, 0..100, 0..100 | 1, 0, 0, 3, 22, 30, 55, 75 |
| `synth_preset` | audition synth factory patch: 0 automatic (seed picks a Keys patch), 1..58 Bass/Pads/Leads/Plucks/Keys | 0..58 | 0 |
| `mix_progression_gain` .. `mix_vocals_gain`, `mix_master_gain` | mixer faders per track and master | -60..6 dB | 0 |
| `mix_progression_pan` .. `mix_vocals_pan` | mixer pan per track | -1..1 | 0 |

Meters: `out.l`, `out.r` (audition output, dBFS), plus `progression.lvl`,
`bass.lvl`, `accents.lvl`, `rhythm.lvl`, `vocals.lvl` (per-track post-fader
peaks, dBFS).

## Signal path

```
message thread                           audio thread
--------------                           ------------
params / UI actions
  -> regenerate()
       blendProfiles + generateProgression
       colourChord + applyHarmonyTricks
       arrangeSection (progression, bass, accents, rhythm, vocals)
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

The Perry engine (`src/perry/Dsp.h`) renders the synth bed with its own patch
configured in `configurePerryPatch`; host MIDI notes audition through it. The
background-vocal notes (channel 5) render through the formant vox engine when
`vox_on` is enabled and fall back to Perry when it is off (see Background
vocals).

## Background vocals

The fifth arranged part (`Vocals`, channel 5) sings Take-6-style closes on
chord tones. The arranger voices each chord in the singer register (C3..C6)
and writes the close according to the selected vocal style: block harmony,
gospel stack, ooh/aah pad, doo-wop arpeggio with a bass singer, barbershop,
call and response, vocal chop, gang vocals, jazz stack or whisper bed. A
chip-formant scoop (a short note a semitone under the top voice) marks the
syllable onset and the entries are staggered like a section breathing
together. The style also brings the part's performance traits from the player
catalogue. `style_vocals`, `track_vocals_mute` and `track_vocals_solo` expose
it on the surface.

### Formant vox engine (`src/vox/VoxEngine.h`)

When `vox_on` is set, channel-5 notes sing through a dedicated formant engine
instead of the Perry synth patch; every other note stays on Perry. The engine
renders additively after Perry lays down the synth bed.

- **Voices and ensemble** - each note is a choir of 1..4 singers (`vox_choir`):
  detuned band-limited saw glottal sources with independent vibrato (delayed
  onset, 4.7..6.1 Hz, per-singer depth), slow pitch drift, onset stagger,
  velocity-dependent timing and gain.
- **Formants** - a parallel four-resonator Klatt-style bank with a vowel table
  (Ah, Oh, Ooh, Eh, Ee). Every note starts on a more open attack vowel and
  morphs into its target vowel, the formants wobble slowly on held notes, and
  `vox_formant` shifts the tract scale -12..+12 semitones. Auto picks a warm
  vowel from the note hash, so a seed stays deterministic.
- **Humanity** - `vox_humanize` scales detune spread, drift, formant jitter,
  onset stagger, stereo pan spread and the pitch scoop into each note;
  `vox_breath` adds aspiration noise through the same formant bank;
  `vox_vibrato` sets the delayed vibrato depth; `vox_level` sets the vocal
  bus gain. The mix is soft-limited with tanh so stacked closes never clip.
- **Lifecycle** - 16 voices, deterministic stealing of the oldest voice,
  exponential release (fades to silence after note-off), full reset on
  transport stop and engine toggle. Rendering is allocation-free and
  deterministic.

`vox_on`, `vox_vowel`, `vox_formant`, `vox_choir`, `vox_breath`,
`vox_vibrato`, `vox_humanize` and `vox_level` are live host parameters
(no loop regeneration is triggered).

## Audition synth presets

`src/synth/SynthPresets.generated.h` holds 58 factory patches for the Perry
audition synth, designed by the OPK preset forge (`kaggle/preset-forge`, which
targets the same 68-parameter Perry engine) and merged per category by
`tools/gen_synth_presets.py`: Bass (10), Pads (12), Leads (12), Plucks (12) and
Keys (12). The generator also folds high-pass modes to low-pass outside Leads,
clamps values to the engine schema, and leaves one-shot (`os_*`), tempo,
transport controllers and polyphony out of the table - the plugin forces full
polyphony (16) and keeps the Rompler layer authoritative over the one-shot gain.

`synth_preset` = 0 is Automatic: the seed selects one of the 12 Keys patches,
so a seed remains a complete preset. Values 1..58 are explicit picks. The
patch is compiled on the audio thread with no allocation: `applySynthPatch`
resets the engine defaults, applies the table entries and the Rompler one-shot
level, and `applySynthPatchIfNeeded` only re-runs when the resolved patch, seed
or Rompler level changes.

Regenerate the table after re-running the forge banks:

```powershell
python kaggle/preset-forge/forge.py --instrument "Perry Synth" --styles bass --count 12 --out kaggle/preset-forge/out/smokin-bass
# ... repeat for pad / lead / pluck / lofi-keys into smokin-pad ... smokin-keys
python plugins/smokinmelody/tools/gen_synth_presets.py
bun tools/opk-codegen/codegen.ts
```

## Mixer

`src/mixer/MixerFx.h` is a self-contained mixer DSP header (no Perry/JUCE
dependency): five track channels (Progression, Bass, Accents, Rhythm,
Background Vocals) plus Master, three insert slots each. Each slot holds one
of the built-in effects (EQ, Compressor, Drive, Chorus, Delay, Reverb, Filter,
Limiter) with up to eight plain-unit parameters; every effect's DSP lives in
`FxSlotDsp`, and `FxChain` runs the three slots in order, sanitising each
block so torn or corrupt parameters stay finite and in range.

The plugin runs one Perry engine per track so each strip processes and meters
its own part; the Background Vocals strip adds the formant vox engine on top
of its Perry bed. `mixdown()` applies each track's inserts, smoothed gain and
constant-power pan, sums the tracks, runs the master inserts and smoothed
master fader, then writes to the host buffer (mono host layouts fold L/R down
with 0.7071 gain). Per-track post-fader peaks feed the `progression.lvl` ..
`vocals.lvl` meters. All buffers are allocated in `prepareMixer()`;
`process()` never allocates or locks, and a mixer reset requested by
`mixer.reset` or a state load is flushed on the audio thread before the next
block.

The UI payload is appended to `uiStateJson()` as a `mixer` object (channels,
slots, parameter values and the FX catalogue). UI edits use
`uiAction("mixer.slot", "channel|slot|type|enabled|p0,p1,...")` and
`uiAction("mixer.reset", "")`; malformed payloads are ignored. The React
console in `ui/packages/opk-ui/src/plugins/SmokinmelodyView.tsx` renders the
Mixer tab (strips, inserts, FX picker, tooltips, per-strip loaded/active
counts) and the Rack tab (the declarative surface).

## Rompler one-shot layer

`rompler_on`, `rompler_category`, `rompler_pick` and `rompler_level` drive the
Perry engine's one-shot sample slot under the audition. The bank is
`E:\Soundbanks\Rompler` (category = top-level folder, one-shot = a sorted WAV
inside it). Category 0 is automatic (pitched bell material across the bank) and
pick 0 follows the seed, so a seed stays a full preset (progression + synth
patch + sample). A missing bank is guarded and leaves the synth-only patch.
The scan runs on prepare; reloads run on the player worker, and the audio
thread only swaps the sample under a try-lock.

## State

`StateWriter` payload, message thread:

```
u32 "SML1" | u32 version | u32 paramCount |
paramCount x (u64 stableId, f32 plainValue) |
u32 ledgerCount | ledgerCount x LedgerEntry |
string currentEntryId |
[u32 version >= 2] mixer strips: 6 channels x 3 slots x
    (u32 type, u8 enabled, 8 x f32 params)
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
