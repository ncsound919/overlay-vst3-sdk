# Spec: NC-Sound-Hub port

OPK plugin `plugins/nc-sound-hub`, ported from the NC-Sound-Hub JUCE hub at
`E:\VST PLUGINS\NC-Sound-Hub`. Instrument: MIDI notes in, stereo audio out.

## Goal and scope

The hub is a DAW application with two instrument plugin targets inside
`source/plugins`. Only the plugin targets are in scope; the desktop app, the UI
and the hub engine are not ported.

- `source/plugins/chopstation` - **Chop Station**, already ported in this fleet
  as [`plugins/chop-station`](../plugins/chop-station). The hub tree carries a
  different revision of the same plugin (624 vs 795 lines in
  `PluginProcessor.cpp`, no factory include), and the existing OPK port was
  made from `E:\VST PLUGINS\Chop-Station`. It is not duplicated here.
- `source/plugins/eightoheight` - **808 Designer**, ported by this plugin. It
  is a 25-parameter mono/stereo 808 synth (`EightOHeightProcessor`).

The fleet also has [`plugins/808-designer`](../plugins/808-designer), ported
from `E:\VST PLUGINS\808-Designer` (62 parameters, different architecture).
The two share a display name only; this port keeps the scaffold's
`nc-sound-hub` identity and uniqueId so both coexist.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter layout | `source/plugins/eightoheight/Source/PluginProcessor.cpp::createLayout` | Re-expressed as `params.json`: 25 parameters, same order, IDs, ranges, defaults, units and choice lists |
| Voice engine | same file: `startNote`, `stopNote`, `allNotesOff`, `renderVoices` | `src/nc/EightOHeightEngine.h`; JUCE types replaced, algorithms and per-sample order kept |
| Analog character | `source/engine/include/nc/engine/AnalogCharacter.hpp` | `src/nc/AnalogCharacter.hpp`, copied unmodified (already JUCE-free, std only) |
| Process loop | same file: `processBlock`, `latchParams` | `opk::Plugin::process`; APVTS reads become one atomic snapshot per block |
| Programs | same file: `setCurrentProgram`, `getProgramName` | `opk::Plugin` program hooks, same four presets and the same seven recalled parameters |
| State | `getStateInformation` / `setStateInformation` (APVTS XML) | OPK payload v1 (`"N808"`) inside the versioned CRC chunk |
| UI | `Source/PluginEditor.h/.cpp` (JUCE rotaries, combo boxes, toggles) | `surface.json`: three pages covering all 25 parameters, meters, scope and keybed |
| Tests | `Source/EightOHeightTests.cpp` | Re-expressed in Catch2 plus OPK determinism/extremes/state cases |

No JUCE code is copied. The only verbatim copy is the hub's own JUCE-free
character section.

## Parameter layout

All 25 parameters of the original `createLayout`, in order. IDs are the
original strings, which are already lowercase and valid OPK IDs. `kind` is
`choice` for the combo parameters and `bool` for the toggles; OPK has no step
field, so the original `NormalisableRange` interval is not represented (see
Deviations).

| # | ID | Name | Range | Default | Unit | Kind |
|---|---|---|---|---|---|---|
| 1 | `a_wave` | Wave | 0..4 | 0 | - | choice |
| 2 | `a_pitch_atk` | Pitch Attack | -24..24 | 12 | st | continuous |
| 3 | `a_pitch_dec` | Pitch Decay | -24..24 | -24 | st | continuous |
| 4 | `a_pitch_curve` | Pitch Curve | 0.05..1 | 0.7 | - | continuous |
| 5 | `a_pitch_time` | Pitch Time | 5..4000 | 350 | ms | continuous |
| 6 | `a_decay` | Amp Decay | 10..8000 | 1200 | ms | continuous |
| 7 | `a_sustain` | Sustain | 0..1 | 0 | - | continuous |
| 8 | `a_level` | Level | -60..0 | 0 | dB | continuous |
| 9 | `c_level` | Sub Level | 0..1 | 0 | - | continuous |
| 10 | `c_damping` | Sub Damping | 0..1 | 0.4 | - | continuous |
| 11 | `c_tilt` | Sub Tilt | -100..100 | 0 | % | continuous |
| 12 | `g_glide_time` | Glide Time | 0..2000 | 80 | ms | continuous |
| 13 | `g_glide_mode` | Glide Mode | 0..1 | 0 | - | choice |
| 14 | `g_voices` | Voices | 1..8 | 8 | - | int |
| 15 | `m_lock_on` | Mono Lock | 0/1 | 1 | - | bool |
| 16 | `m_xover` | Mono Crossover | 40..300 | 120 | Hz | continuous |
| 17 | `out_sub_filter` | Subsonic | 20..80 | 30 | Hz | continuous |
| 18 | `out_clip` | Clipper | -6..0 | -1 | dBTP | continuous |
| 19 | `out_level` | Output | -24..12 | 0 | dB | continuous |
| 20 | `pc_on` | Character | 0/1 | 0 | - | bool |
| 21 | `pc_circuit` | Circuit | 0..5 | 0 | - | choice |
| 22 | `pc_drive` | Char Drive | 0..24 | 6 | dB | continuous |
| 23 | `pc_iron` | Char Iron | 0..1 | 0.3 | - | continuous |
| 24 | `pc_tone` | Char Tone | -1..1 | 0 | - | continuous |
| 25 | `pc_out` | Char Out | -24..12 | 0 | dB | continuous |

Choice meanings, in the original order:

- `a_wave`: Sine, Triangle, Saw, Square, Supersaw.
- `g_glide_mode`: Const Time, Const Rate.
- `pc_circuit`: NEVE BA283, API 2520, AVALON M5, SSL 4000 E, REDD.47 EF86,
  REDD.47 6DJ8.

Meters: `out.l`, `out.r` (dBFS, -60..6).

## DSP

One engine per plugin instance, 8 voices, all state fixed-size:

- **Voice allocation**: free voice first, round-robin steal otherwise, capped
  by `g_voices`. With glide on, a note-on while any voice sounds retargets the
  first active voice (legato) instead of starting a new one.
- **Glide**: constant time (exponential in log frequency) or constant rate
  (one octave per second), from the voice's current frequency.
- **Pitch envelope**: `attack + (decay - attack) * pow(progress, exponent)`,
  `exponent = 0.4 + (curve - 0.05) / 0.95 * 2.6`.
- **Oscillator**: sine, triangle, PolyBLEP saw, PolyBLEP square, and a
  two-saw supersaw (1.004 detune, 0.6/0.4 mix).
- **Sub stack**: five partials at 2x..6x, weight
  `level * (1/h)^(1 + damping*2) * (1 + tilt * ((h-2)/4) * 0.8)`.
- **Amp envelope**: linear decay toward sustain over `a_decay`, exponential
  release (`exp(-1/(0.008*fs))`) after note-off.
- **Mono-lock**: one-pole low band per channel, low band replaced by its mono
  average below `m_xover`.
- **Subsonic**: one-pole DC blocker at `out_sub_filter`.
- **Character**: the hub's six-circuit gain-stage model (drive, iron, tone,
  output) before the clipper.
- **Clipper**: `ceiling * tanh(value / ceiling)` at `out_clip`, then
  `out_level`; non-finite samples become 0.

### Process loop

1. `rt::ScopedNoDenormals`.
2. `ParamValue` events -> atomic plain targets (`paramChanged` is the same
   store on the message thread).
3. Note/MIDI events -> one fixed-capacity POD list: note-on, note-off
   (velocity-0 note-on included), CC 123 all-notes-off (tail), CC 120
   all-sound-off (panic). As in the original, all events of a block apply
   before rendering.
4. Latch the parameter snapshot, render the voices, run mono-lock, subsonic,
   character and clipper.
5. Publish peak meters and the scope ring.

The audio thread never allocates, locks or logs: the engine holds fixed arrays,
the event list is a stack array, and the character section publishes settings
through its own lock-free snapshot ring.

## State

Payload v1:

```
u32 magic "N808" | u32 version | u32 count | count x (u64 stableId, f32 plain value)
```

The OPK chunk header supplies the format version and CRC-32. Unknown stable IDs
are skipped; values are clamped to the parameter range. Version 0 and future
versions are rejected.

## Threading

`paramChanged` stores atomics only; `process` consumes them once per block.
`prepare`/`reset` run with audio stopped. `saveState`/`loadState` and the
program hooks run on the message thread.

## Tests

`src/NcSoundHubPluginTests.cpp`, 21 Catch2 cases:

- the original eight cases: complete parameter set, note-on audio, clipper
  ceiling, mono-lock, pitch sweep, sub-harmonic energy, state round-trip,
  all-notes-off / all-sound-off;
- OPK additions: defaults, every-parameter state round-trip, corrupted-chunk
  rejection, exact determinism across two instances, parameter extremes,
  all five wave shapes, voice limit, glide retargeting, mono layout, meters and
  scope, factory programs, range clamping, velocity scaling.

## Deviations

- `NormalisableRange` intervals (e.g. 0.01 st) are not part of the OPK schema;
  host automation is continuous and the DSP clamps. Endpoints and defaults are
  exact.
- The original program recall calls `setValueNotifyingHost`; OPK's `setProgram`
  writes the same seven parameter targets and the adapter owns host
  notification.
- `getTailLengthSeconds()` (12 s) has no counterpart in `opk::Plugin`; the VST3
  adapter reports no tail.
- The original's `highpassState` member and `pitchAttackStage` flag were never
  read; they are dropped with no behaviour change.
- The subsonic stage restarts its state every block in the original; that
  behaviour is preserved.
- The scaffold's initial three-parameter placeholder DSP was replaced.
- The JUCE editor is reconstructed as `surface.json`; there is no WebView
  console in the original plugin either.
