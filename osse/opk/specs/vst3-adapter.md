# VST3 adapter spec (v0.1)

Scope: `adapters/vst3`. The only place OPK touches Steinberg types. `opk_core`
does not include any VST3 header.

SDK: pinned external `external/vst3sdk` (v3.8.1, MIT). No JUCE.

## Shape

One VST3 component class that is processor and edit controller at once
(single-component effect, stereo in / stereo out), owning one `opk::Plugin`.

```
OpkVst3Processor : SingleComponentEffect, IAudioProcessor, IEditController
  +-- opk::Plugin
```

No custom view in v0.1: hosts show the generic parameter panel. The WebView is
a later slice.

## Parameter mapping

| OPK | VST3 |
|---|---|
| `ParamInfo::id` | 31-bit ParamID = FNV-1a 32 of the string with bit 31 cleared (0 reserved), collision-checked at registration |
| `name` | `ParameterInfo::title` |
| `unit` | `ParameterInfo::units` |
| `defaultValue` | `defaultNormalized` = `normalise(defaultValue)` |
| `kind == Bool` | `stepCount = 1` |
| `kind == Choice/Int` | `stepCount = round(max - min)` |
| `skew` | UI-only; VST3 sees linear normalized values |
| `automatable` | `kCanAutomate` flag |

- Parameter IDs never change. A collision fails a unit test, not a release.
- `getParameterInfo` order is the OPK registry order.
- Parameter groups: later, from a dotted ID prefix.

## Automation

- `process(ProcessData&)` reads `data.inputParameterChanges`:
  for each queue, every point `(sampleOffset, normalized)` becomes an
  `opk::Event{ParamValue}`.
- Events are appended in queue order, then the adapter sorts by sample offset
  (stable) before calling `opk::Plugin::process`.
- `setParamNormalized(id, value)` (message thread) calls
  `Plugin::paramChanged(index, plainValue)`.
- Output parameter changes: v0.1 none (plugin parameters are host-driven).

## Audio

- `setupProcessing`: store `maxSamplesPerBlock`, `sampleRate`,
  `processMode`, `symbolicSampleSize`.
- v0.1 supports `kSample32`. `kSample64` is converted to float into a
  scratch buffer if the host insists; never a silent failure.
- Buses: one stereo input, one stereo output, `kMain` + `kAux` as required by
  the host.
- `process` fills `outputs[0].silenceFlags` only when the plugin proves it;
  v0.1 leaves them 0.

## Events

- `IEventList` note on/off -> `EventType::NoteOn/NoteOff` with sample offset
  and velocity.
- Legacy MIDI (`kLegacyMIDICCOutEvent`) -> `EventType::Midi`.
- Transport from `ProcessContext::transport` (tempo, ppq, playing, time sig).

## State

- `getState` / `setState` on `IBStream`:
  `u32 "OPKS" | u16 adapterVersion | u16 reserved | OPK state chunk bytes`.
- The OPK chunk already carries its own version and CRC.
- Older adapter versions are migrated by adapterVersion; unknown newer
  versions return `kResultFalse` rather than loading garbage.
- UI-only state is a separate blob later.

## Lifecycle

```
initialize -> setupProcessing -> setActive(true) -> setProcessing(true)
           -> process ... -> setProcessing(false) -> setActive(false) -> terminate
```

`setupProcessing` calls `Plugin::prepare`; `setActive(true)` calls
`Plugin::reset`. `initialize` must be re-entrant after `terminate` (the SDK
validator does terminate/initialize cycles): the OPK instance survives for the
object lifetime, and busses/parameters are re-registered only when absent.

## Threading

- Message thread: `setParamNormalized`, state, activation.
- Audio thread: `process` only.
- `Plugin::process` never allocates. Scratch buffers are allocated in
  `setupProcessing`/`setActive`.

## Validation gate

- VST3 SDK validator clean.
- pluginval strictness 5 and 10 with `--skip-gui-tests`.
- Render hash test through the OPK host, compared with the in-process
  `HelloAnalog` test.
