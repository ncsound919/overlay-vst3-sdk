# Real-DAW automation pass

This is the manual check that the automated bridge tests cannot replace: a real
host records, edits and replays automation against a loaded OPK plugin.

Status: **automated pass PASS**. Lemon Studio is available at
`C:\Users\Asus\Lemon-Studio`; `tools/opk-daw-pass/lemon_pass.py` builds a real
project over its control plane, saves it, renders it offline and proves a
parameter automation changes the audio (`reports/lemon-daw-pass.json`). The
steps below remain the manual UI checklist (undo, editor, gesture recording)
that a scripted pass does not cover.

## Build under test

Use a signed-off release tree, not a debug build:

```
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release --target opk_hello_analog opk_mellotron
```

The bundles land in `opk/build/msvc-release/VST3/Release/`. Install them by
copying each `<Name>.vst3` folder into `C:\Program Files\Common Files\VST3\` (or
the DAW's per-user VST3 folder). Record the bundle version from
`Contents/moduleinfo.json`.

## Headless pre-check

`tools/opk-daw-probe/automation_probe.py` loads a bundle in DawDreamer (the
host engine OSSE already uses), renders a constant low value, a constant high
value and an audio-rate ramp, and checks that the ramp differs from both
constants and that the recorded curve matches what was written:

```powershell
python tools/opk-daw-probe/automation_probe.py `
  --plugin "build/msvc-release/VST3/Release/Tone Wheel.vst3" --param drive
```

It is a pre-check, not the pass: no editor, undo, project save/reload or MIDI
recording. It runs on a single-bus effect (Tone Wheel) and on the multi-bus
sidechain plugin (Hello Analog); the latter also proves the host can enable an
optional aux bus without crashing the adapter.

The VST3 SDK validator (47/47) and pluginval at strictness 5 and 10 pass on
Hello Analog, including enabling and disabling its sidechain bus. That is ABI
and host-conformance evidence, not a DAW automation pass.

NC Sound Hub's `NCMixRackTests` VST3 gate was also built from
`E:\VST PLUGINS\NC-Sound-Hub\source` and run with `NC_TEST_VST3` pointing at
Tone Wheel and then Hello Analog. Both pass the same sequence: load, process
four 512-sample blocks, save/restore plugin state, bypass, un-bypass and remove.
This proves a second real DAW host can hold an OPK insert; it still does not
record or edit automation.

## Automated result (Lemon Studio)

| Check | Result |
|---|---|
| Plugin / parameter | KR-106 / VCF Cutoff (parameter index 4) |
| Render | 48 kHz, 5 s, offline |
| Flat peak / ramp peak | 0.779 / 0.779 |
| Max sample difference | 1.488 |
| Verdict | **PASS** (`reports/lemon-daw-pass.json`) |

The project is built and saved through Lemon Studio's control plane, then
rendered in a fresh `lemonstudio --render` process, so the saved project - not
in-memory state - is what plays.

## Host matrix

Run at least one host from each list, and say which build was used.

| Host | Version | Platform | Why |
|---|---|---|---|
| Lemon Studio | 0.0.1 | Windows x64 | Open-source DAW with a scriptable control plane; used by `tools/opk-daw-pass` |
| REAPER | current | Windows x64 | Most permissive VST3 host; fast automation iteration |
| Bitwig Studio | current | Windows x64 | Strict VST3 parameter/event ordering |
| FL Studio | current | Windows x64 | Different gesture model |
| Cubase | current | Windows x64 | Steinberg reference host |

One host passing is not a pass; the point is the disagreement between hosts.

## Procedure

For an effect (`Hello Analog`) and an instrument (`Mellotron` where a rack is
loaded):

1. **Load and identify.** Insert the plugin on a track. Confirm name, vendor and
   version match `moduleinfo.json`. Open the editor once.
2. **Touch automation.** Enable host automation for `cutoff` (effect) or
   `volume` (instrument). Move the knob in the OPK UI while the host records
   automation. The host must receive one gesture: `beginEdit`, a stream of
   `performEdit`, `endEdit` - not one gesture per sample.
3. **Read automation.** Draw an envelope with at least three points, including
   one inside a block boundary and one at a block boundary. Play back. The OPK
   UI knob must follow the host value, and the sound must change at the drawn
   positions (sample-accurate within the block).
4. **Host-side edits.** Move the envelope point, delete it, undo, redo. No
   stale value may remain in the UI or the audio path.
5. **Parameter readback.** Save the project, close the plugin, reopen it. Every
   automated parameter must show the host value, not the default.
6. **State round-trip.** Save the project with a non-default state, reopen it in
   a fresh host instance, and compare the sound/parameter values. The OPK
   versioned CRC chunk must load without a migration warning.
7. **Instrument notes.** Record MIDI notes plus sustain (CC64). The notes must
   allocate voices in order, the pedal must hold released notes, and lifting it
   must release them. No stuck notes after stop, locate or panic (CC123/CC120).
8. **Offline render.** Render the same section offline. The result must match
   realtime playback sample for sample (OPK's offline contract is the same
   correctness, relaxed timing).
9. **Repeated open/close.** Open and close the editor ten times while playing.
   No crash, no orphaned WebView2 process, no audio dropout.
10. **Host panic.** Send All Notes Off, then All Sound Off. The instrument must
    be silent afterwards.

## Evidence to keep

- Host name/version, plugin bundle version, Windows build.
- A short screen recording or screenshots of the automation lane and the OPK
  editor.
- The saved project file (or a stripped session) for each host.
- Offline and realtime renders for the same section, plus their hashes.
- Any failure with the exact parameter, host action and expected/actual value.

## Pass criteria

- Gesture counts are correct in every host (no per-sample gesture spam).
- Automation is applied sample-accurately within the block.
- UI and audio agree after playback, undo, project reload and program change.
- No stuck notes after pedal, stop, locate, panic or editor close.
- Offline and realtime renders are identical.

## Known host differences to watch

- Some hosts send MIDI CC as `kLegacyMIDICCOutEvent`, others as parameters or
  note expressions. The OPK adapter translates what arrives; a sustain that
  does not reach an instrument is a host-mapping finding, not a voice-manager
  bug. Record the event type the host actually sends.
- Some hosts call `setParamNormalized` on the message thread and also enqueue
  the same value in `inputParameterChanges`. The adapter must not double-apply
  a gesture.
- Some hosts do not call `endEdit` when the editor closes mid-gesture. The
  adapter should end the gesture on view removal.
