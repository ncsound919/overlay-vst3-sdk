# PitchO 0.1.0 Beta 1 - release notes (OPK edition)

Date: 2026-12-15
Platform: Windows x64 - VST3
Built from: `osse/opk/plugins/pitcho` in the Overlay VST3 SDK (OPK framework,
Steinberg VST3 3.8.1, WebView2 UI host)

This is the OPK port of PitchO: the same DSP core and React editor as the JUCE
build, running on `opk::Plugin`. Expect rough edges; please report anything
that crashes, loses state or behaves differently across hosts.

## What's in the box

- `PitchO.vst3` - VST3 plugin (copy to `C:\Program Files\Common Files\VST3\`)
- `README.md` - install, requirements and controls
- `LICENSE` (AGPL-3.0), `THIRD-PARTY-NOTICES.md`, `licenses/`
- `SHA256SUMS.txt`

There is no installer yet: unzip and copy the bundle yourself.

## Highlights

- Pitch shifting with phase-vocoder and granular engines, formant shift and
  preservation
- Gesture pitch model (spring/mass/damping) with a tempo-synced LFO
- 8-voice harmonizer (MIDI or diatonic), scale snapping, MPE, per-voice
  controls
- Cross-instance pitch sync (master/follower), MIDI learn, A/B compare,
  undo/redo, six factory programs
- Resizable WebView2 editor

## Fixed in this beta gate

UI (the bridge to OPK's WebView2 protocol):

- Level meters, live pitch, detected note and the harmony ring were dead in
  the real host: the bridge dropped the host's meter values. They now drive
  the named UI events (dBFS converted to amplitude for the meter ballistic).
- A/B, preset and MIDI-map native calls now resolve to the shape the UI
  expects instead of the whole plugin-state object (the A/B chip no longer
  sticks on "B").
- MIDI learn and clear use the host's parameter ids, so aliased parameters
  (e.g. `rightOffset` -> `right_offset`) bind and show their CC.
- Knob angles and value typing use the host's normalized value and the
  parameter skew (now part of the init message) instead of assuming linear.
- Pending native actions are matched by response kind and no longer time out
  after 500 ms, which dropped slow file dialogs (save/load preset).
- The embedded page's CSP is emitted before the inlined style/script tags, so
  it actually governs them.

Plugin:

- Loading a state replaces the MIDI-learn map (bindings from the previous
  preset no longer survive) and older chunks with fewer parameters keep
  defaults for the missing ones.
- MPE: the master channel (1) bend stays global like the original plugin;
  all-notes-off and hold release clear the per-channel note/bend tracking.
- Channel-mode CCs (120-127) can no longer be MIDI-learned.
- Host program automation no longer does message-thread work (undo history)
  on the audio thread, and the current program is atomic.

VST3 adapter:

- The parameter-change drain inside `process()` no longer re-enters the
  plugin (`paramChanged` -> undo history / shared-memory setup); it updates the
  adapter cache and the UI mirror only.
- The init message now carries each parameter's UI skew.

Accessibility:

- Voice cells announce their state; segmented controls are a single-tab-stop
  radiogroup with arrow/Home/End keys; knobs keep focus after a click and
  after typed entry; `+2.5` style values parse when typed back.

## Known issues / limitations

- Quality changes apply at the next `prepare()` (host reload or restart).
- Pitch sync assumes exactly one Master instance.
- The preset browser lists Init only: user presets are saved and loaded
  through the adapter's file dialogs, not the dropdown.
- After MIDI learn the "move a CC" overlay can stay until the next action.
- The WebView editor is a manual-test surface - there is no automated editor
  test.
- This build links the MSVC runtime dynamically: the Microsoft Visual C++
  2015-2022 Redistributable (x64) is required.
- No code signing: Windows SmartScreen warns on first run ("More info" ->
  "Run anyway").
- High quality with many harmonizer voices is CPU-heavy on slow machines.
- Windows x64 only.
- `ui/src/mock/devJuce.ts` is a leftover mock for the removed JUCE backend; it
  is not imported.

## Verification

- `opk_pitcho_tests` (Catch2, MSVC Release, `/W4`): **19 cases, 169
  assertions, all pass**.
- `opk_vst3_tests` (the adapter this build uses): **16 cases, 383
  assertions, all pass**.
- UI: `tsc --noEmit` clean; `node --test` **18/18** (including the bridge
  protocol contract and the meter-value mapping).
- `pluginval` 1.0.4, strictness 5 and 10, headless, 44.1/48/96 kHz, block
  sizes 64/512/2048, realtime check enabled, `--validate` on the packaged
  bundle: **SUCCESS** at both levels.
- `bun tools/opk-codegen/codegen.ts --check`: up to date.
- `bun tools/opk-port-check/check.ts pitcho`: PASS.

## License

PitchO is AGPL-3.0 (see `LICENSE`). The OPK framework is MIT; third-party
notices are in `THIRD-PARTY-NOTICES.md`.
