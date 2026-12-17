# OPK core spec (v0.1)

Scope: the format-neutral contracts in `include/opk`. VST3 translation lives in
`adapters/vst3` and is specified separately.

## Parameters (`params.h`)

- A parameter is identified by a permanent string ID. The 64-bit stable ID is
  FNV-1a over that string; the audio thread uses the dense `ParamIndex`.
- `ParamInfo` carries name, unit, kind, range, default, UI skew, smoothing time
  and automation/modulation flags.
- Values are `float` in the parameter's own units. Hosts speak normalised
  0..1; `ParamRegistry::normalise/denormalise` is the only conversion point.
- The registry is fixed-capacity (512), filled at setup, and duplicate or
  empty IDs are rejected.

## Events (`events.h`)

- `Event` is a fixed-size POD: type, sample offset, parameter index, value,
  note, MIDI bytes.
- `ParamValue.value` is normalised 0..1. The plugin denormalises.
- `EventList` is fixed capacity (1024) and never allocates.

## Process (`process.h`)

- `AudioBlock` is a non-owning view of host buffers for one call.
- `ProcessContext` carries sample rate, max block size, absolute sample
  position and transport.
- `PrepareContext` is delivered before audio starts and on format changes.

## Voice manager (`voice.h`)

- `VoiceManager<MaxVoices>` turns note and MIDI events into `VoiceCommand`s
  (`Start`, `Release`, `Stop`) for a plugin-owned fixed pool of DSP voices.
  The plugin indexes its voices by the command's slot; the manager owns note
  lifecycle only.
- Slot allocation and stealing reuse `synth_foundation::VoiceAllocator`.
  Release tails are reclaimed before held voices; the allocator's
  `Oldest`/`LowestNote`/`HighestNote` mode applies to held voices.
- Lifecycle: a note-on starts a voice, a note-off starts its release tail, and
  the plugin calls `voiceFinished(slot)` when the tail is silent so the slot can
  be reused. A repeated note retriggers its existing slot.
- Sustain (CC64) and sostenuto (CC66) keep released notes sounding; lifting the
  pedal releases them. CC120 stops every voice, CC121 resets the pedals, CC123
  releases every voice. A note-on at velocity 0 is a note-off, both as
  `NoteOn.value == 0` and as MIDI `0x90` with data 2 zero.
- The manager is channel-agnostic: OPK note events do not carry a MIDI channel,
  so a CC applies to the whole instance.
- `handle()` is allocation-free, lock-free and bounded by `MaxVoices`; the
  returned command span is valid until the next call.

## Plugin (`plugin.h`)

Threading contract:

| Method | Thread | Real-time |
|---|---|---|
| `prepare`, `reset`, `paramChanged`, `loadState` | message | no |
| `process` | audio | **yes** |
| `params()` | setup, then read-only | read-only |

- `paramChanged` is the only host-to-plugin parameter path; implementations
  store into atomics and the audio thread consumes them.
- `paramValue` is the readback the adapter uses after `loadState` to
  resynchronise the host's parameter values.
- `saveState`/`loadState` use the versioned chunk format.

## State (`state.h`)

Chunk layout, little-endian:

```
u32 magic "OPKS" | u16 version | u16 flags | u32 payloadSize | u32 crc32 | payload
```

- The CRC-32 (IEEE) covers the payload only.
- `StateReader` validates magic, declared size and CRC on construction; every
  read is bounds-checked.
- `StateWriter` latches overflow and refuses writes after `finalize()`.
- Readers/writers are message-thread only.

## Determinism

- DSP must use seeded RNGs and fixed-capacity state.
- Tests compare exact output bytes across two identical runs, plus finiteness
  and audible-output checks.
