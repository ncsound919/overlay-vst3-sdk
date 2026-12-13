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
