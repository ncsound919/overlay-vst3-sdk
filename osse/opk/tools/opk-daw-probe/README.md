# DAW automation probe

A headless VST3 host probe used as a pre-check for the manual pass in
`docs/DAW-AUTOMATION-PASS.md`. It uses DawDreamer (already used by OSSE) to:

- load an OPK bundle,
- render a constant low value, a constant high value and a ramp automation,
- verify the three renders differ,
- verify the automation curve read back after rendering matches the curve that
  was written.

It is **not** a substitute for the DAW pass: it has no editor, no undo, no
project save/reload and no MIDI recording. It has been run on a single-bus
effect (Tone Wheel) and on the multi-bus sidechain plugin (Hello Analog).

## Run

```powershell
python tools/opk-daw-probe/automation_probe.py `
  --plugin "build/msvc-release/VST3/Release/Tone Wheel.vst3" `
  --param drive --json reports/automation-probe.json
```

Requires Python with `numpy` and `dawdreamer` installed. Exit code 0 means pass.
