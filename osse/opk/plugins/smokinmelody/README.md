# SmokinMelody

A seeded chord-progression generator with an audition synth: nine genre
"strains" blend into a harmonic personality, a progression is sampled from the
blended transition matrix, coloured and re-harmonised, then arranged into five
MIDI parts (progression, bass, accents, rhythm, background vocals). A dedicated
reharmonization pass can then reshape the progression with its own flavour,
intensity and technique switches.

`smokinmelody` on OPK, ported from the JUCE plugin
`E:\VST PLUGINS\SmokinMelody` (`source/plugin/source/PluginProcessor.{h,cpp}`).
The JUCE-free engine in `src/smokin` is the original `source/core`, copied
verbatim; the shell is re-expressed on `opk::Plugin`.

## Signal path

1. Generation (message thread): `generateProgression` samples four takes from
   the blended strain profile and keeps the most coherent; the reharmonization
   pass reshapes the progression (flavour, intensity, per-move switches);
   `arrangeSection` renders the five parts with the strain's groove, bass and
   accent patterns and applies a per-instrument player style (timing, swing,
   velocity contour, articulation, ghosts, grace notes, strum, octave answers);
   `voice_chord` materialises chord voicings. The background-vocal part sings
   Take-6-style closes on chord tones with a chip-formant scoop into each hit.
2. Handoff: the notes land in a fixed-capacity snapshot published through a
   three-slot ring with an atomic index. The audio thread only reads.
3. Playback (audio thread): notes inside the block window are scheduled at
   sample offsets into one Perry Synth engine per track (`src/perry/Dsp.h`,
   reused from `opk/plugins/perry-synth`), with the background-vocal track
   adding the formant vox engine on top of its Perry bed. Each track renders
   into its own scratch buffer, runs its three-slot insert chain and fader/pan,
   sums into the master bus and runs the master chain (`src/mixer/MixerFx.h`)
   before metering and scoping.

OPK's VST3 adapter has no MIDI output, so the generated MIDI feeds the audition
and the UI snapshot rather than the host.

## Parameters

87 host parameters, `params.json` (instrument) - see
`docs/generated/smokinmelody-params.md`.

- The first ten are the original APVTS parameters in order: `seed`, `bars`,
  `root`, `mode`, `strain_a`, `strain_b`, `blend`, `audition`, `swing`,
  `complexity`.
- The rest expose the Under-the-Hood state that the original kept outside
  APVTS (register, tempo, bass/accent behavior, drum bank, track mute/solo,
  player, custom strain weights) so the declarative surface can bind it.
- Eight `reharm_*` parameters are the reharmonization controls: enable,
  flavour (functional/jazz/gospel/neo-soul/cinematic/pop), intensity and one
  switch per move family (substitutions, modal interchange, extensions,
  passing chords, inversions). The Reharm page in `surface.json` is their own
  control setup; the Studio page keeps the three quick controls.
- Seven `style_*` parameters pick the play style per instrument (0 = Auto, a
  seeded choice; otherwise an index inside that instrument's block of the
  player catalogue). The Reharm page's Players group binds all seven.
- Ten `agent_*` / `song_*` parameters drive the deterministic agent team
  (critic, melodic shaper, creativity, cohesion - each on/off plus shift) and
  song mode (expand the take into intro/verse/pre/chorus/bridge/outro and loop
  the whole form). The Team & Song page binds them.
- Four `rompler_*` parameters drive the one-shot sample layer of the audition:
  on/off, a category picker (0 = Auto, i.e. pitched bell material across the
  bank; 1.. = a top-level folder of `E:\Soundbanks\Rompler`), a one-shot index
  (0 = Auto, the seed's pick; 1.. = a sorted file in the category) and the
  layer level. A missing bank is guarded and leaves the synth-only patch.
- Eight `vox_*` parameters drive the humanized formant vocal engine that sings
  the background-vocal part: engine on/off (off falls back to the Perry synth
  patch for vocal notes), vowel (Auto, Ah, Oh, Ooh, Eh, Ee), formant shift
  (-12..+12 semitones of vocal-tract scale), choir size (1..4 singers per
  note), breath, vibrato, humanize (detune, drift, onset stagger, pan, vowel
  and formant variation) and vox level. The Vocals group on the Studio page
  binds them.
- `synth_preset` selects the audition synth's factory patch: 0 = Automatic
  (the seed picks a Keys patch), 1..58 = one of five categories - Bass (10),
  Pads (12), Leads (12), Plucks (12) and Keys (12). The Synth group on the
  Studio page lists every patch. Patches are live parameters (no loop
  regeneration).
- Eleven `mix_*` parameters are the five track faders (`mix_<track>_gain`, dB),
  their pan controls (`mix_<track>_pan`, -1..1) and the master fader
  (`mix_master_gain`). The five strip level meters (`progression.lvl` ..
  `vocals.lvl`) join `out.l` / `out.r`.

Details and deviations: [`specs/smokinmelody.md`](../../specs/smokinmelody.md).

## Mixer

The plugin's UI is a React console (`ui/packages/opk-ui/src/plugins/SmokinmelodyView.tsx`)
with two tabs: **Mixer** (Pro Tools-style) and **Rack** (the declarative
`surface.json` studio/harmony/groove/tracks/vocals/synth pages).

- **Strips:** five colour-coded track strips (Progression, Bass, Accents,
  Rhythm, Background Vocals) plus Master, each with a fader (dB), a pan
  control, a post-fader level meter and three insert slots (A/B/C).
- **Inserts:** each slot can host one of the built-in effects in
  `src/mixer/MixerFx.h` - EQ, Compressor, Drive, Chorus, Delay, Reverb,
  Filter, Limiter - with an active/bypass LED, one-click bypass, an FX picker
  on empty slots, live parameter-summary tooltips and a loaded/active count.
  The payload (strips, slots, catalogue) is written into `uiStateJson()`
  under `mixer`; edits arrive as compact `mixer.slot` / `mixer.reset`
  actions.
- **Audio path:** every track owns its Perry engine (and the vocal strip adds
  the formant vox mix), renders into preallocated scratch buffers, passes
  through its insert chain and smoothed fader/pan, sums into the master bus,
  runs the master inserts and fader, then feeds the meters/scope. All DSP
  buffers are prepared up front; the audio thread never allocates or locks.
  Mono host buffers fold both pan sides down instead of dropping the right
  channel.
- **State:** the chunk is version 2; the mixer strips are appended after the
  ledger and version 1 states load with neutral strips.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_smokinmelody opk_smokinmelody_tests
.\build\msvc-debug\plugins\smokinmelody\opk_smokinmelody_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/SmokinMelody.vst3`.

## Validation

Recorded on 2026-12-16 with the shared `verify-msvc` Release build:

- `opk_smokinmelody_tests`: **46 test cases, 174235 assertions, all passing**
  (the strain matrix alone covers 9 strains x {2,4,8} bars x 4 seeds; the
  reharmonization pass, the per-instrument play styles, all ten background
  vocal stylings, the Rompler bank/picker cases, the humanized formant vox
  engine, the 58-patch factory synth bank and the 5-track mixer DSP/UI/state
  suite are exercised through the parameter matrix).
- pluginval strictness 5 and 10 on `SmokinMelody.vst3`: **SUCCESS** (all tests,
  including state save/load, parameter automation, bus layouts and GUI).
- `bun tools/opk-port-check/check.ts smokinmelody`: **PASS**.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
