# Beat House

OPK drum-machine instrument porting BeatHouse's drum system
(`E:\VST PLUGINS\BeatHouse`) onto `opk::Plugin`. Instrument (no audio input):
MIDI notes and a transport-synced 16th-note sequencer in, stereo percussion
out.

- `params.json` - 47 parameters and 5 meters (source of truth)
- `surface.json` - declarative UI layout, every parameter on a page
- `src/BeatHousePlugin.h` - the OPK plugin (engine, parameter sync, MIDI,
  sequencer, state)
- `src/BeatHouseKit.h` - the deterministic 24-pad percussion voice bank
- `src/BeatHouseRt.h` - allocation-free port of the pad bank and scheduler
- `src/beathouse/` - verbatim copies of the BeatHouse drum engine
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Spec and slice scope: [`specs/beat-house.md`](../../specs/beat-house.md).

## What BeatHouse actually is

BeatHouse is a JUCE desktop DAW/host (`BeatHouseHost`, `BeatHouseApp`) that
hosts a curated VST roster; it has no plugin target and no parameter layout of
its own. Its drum engine is `packages/drum-engine` - already JUCE-free - and
`apps/desktop/Source/Core/DrumScheduler.cpp` turns its grid into sample-accurate
pad hits. That engine is what this port brings to OPK.

OPK cannot host the Percussion VST that the JUCE app feeds, so the port adds a
procedural 24-pad percussion voice bank (one voice character per pad of the
Percussion map). Everything else is the original engine.

## Engine

`src/beathouse/` contains byte-identical copies of Pads, GrooveEngine,
StepSequencer, DrumSessionPlayer, DrumClip, ChopSlicer, MuteGroup, MpcPadBank
and DrumScheduler (SHA-256 tree hash in `PROVENANCE.md`); edit them upstream,
never here.

- `DrumSessionPlayer` generates the pattern from key/bars/density/seed.
- `GrooveEngine` applies velocity layers, round robin and micro timing.
- `DrumClip` is the loop container; its bars/loop fold the pattern.
- `ChopSlicer` lays the clip out in slices; the chop pad cycles them.
- `MuteGroup`/`MpcPadBank` semantics (choke, slice round robin) are mirrored
  allocation-free by `BhPadBank`; a test proves the two agree.
- `DrumScheduler`'s timing math is ported to `BhScheduler` (same events, proven
  by a cross-check test) so it can read a lock-free pattern snapshot.

## Parameters

47 parameters, all lowercase OPK IDs:

| Group | IDs | Source |
|---|---|---|
| Kit | `kit.level` `kit.tune` `kit.decay` `kit.tone` `kit.punch` `kit.width` | port's voice bank (BeatHouse has no DSP parameters) |
| Groove | `groove.velocity_layers` `groove.round_robin` `groove.micro_timing` | `GrooveEngine::Options` |
| Sequencer | `seq.enabled` `seq.bars` | `DrumScheduler::setEnabled/setBars` |
| Session Player | `player.key` `player.bars` `player.density` `player.seed` | `DrumSessionPlayer::Options` |
| Clip | `clip.bars` `clip.loop` | `DrumClip::setBars/setLoop` |
| Chop | `chop.slices_per_bar` `chop.pad` | `ChopSlicer::slice`, `MpcPadBank::assignSlices` |
| Choke | `choke.hats` `choke.cymbals` | `MuteGroup` groups |
| Pad Map | `pads.base_note` `pads.wrap` | `DrumScheduler::lowestPercussionNote`, PERCUSSION-MAPPING |
| Pad Mutes | `pad.01.mute` .. `pad.24.mute` | 24-pad Percussion map |

`DrumSessionPlayer::Options::genre` and `bpm` are not exposed: the original
`generate()` never reads them.

## MIDI

- Note-on triggers a pad: `note = pads.base_note + pad` (default 36 = pad 1).
  With `pads.wrap` on, notes outside the 24-pad block wrap around the keyboard,
  matching the Percussion VST's full-keyboard wrap.
- Velocity 0 note-on is a note-off.
- Note-off fast-releases chokeable voices (open hats, cymbals); one-shot drums
  keep their body, as on the Percussion VST.
- Choke groups: hats (pads 10-16) and cymbals (pads 19-20), each switchable.

## Sequencer

The generated pattern plays in sync with the host transport
(`ProcessContext::samplePosition` + tempo), looping every `seq.bars` bars. The
transport jump handling (pending note-off flush) is the original's. When the
host is not playing the sequencer is silent; MIDI pads still play.

## State

Payload v1: `u32 magic "BH01" | u32 count | count x (u64 stableId, f32 plain)`.
Unknown parameters are ignored on load and parameters added later keep their
defaults. Pattern parameters are regenerated from the restored values.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_beat-house opk_beat_house_tests
.\build\msvc-debug\plugins\beat-house\opk_beat_house_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Beat House.vst3`.

## Validation

- Catch2: 24 cases / 145962 assertions, all passed
  (`opk_beat_house_tests.exe`, run 2026-12-12) - the complete DrumEngine
  suite, scheduler and pad-bank cross-checks against the originals, voice-bank
  checks, and the plugin contract (parameter registry, note map, pad mutes,
  transport, state round-trip, determinism, extremes, mono, meters, block
  sizes).
- pluginval strictness 5: **SUCCESS** (recorded).

## Status

- Not ported: the JUCE host/DAW shell (audio device, VST hosting, project file,
  mixer); it is platform/framework code, not the drum engine.
