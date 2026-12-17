# Custom Studio Tape

Component-modelled studio tape machine: eleven swappable hardware slots, a
catalogue of 63 components and 16 tape formulas, a modular machine engine and an
embedded Neural Capture engine.

`custom-studio-tape` on OPK, ported from the JUCE VST3 plugin at
`E:\VST PLUGINS\Custom-Studio-Tape`. No JUCE code remains: the JUCE-free DSP is
reused verbatim (with the JUCE scaffolding replaced), and the host shell is
re-expressed on `opk::Plugin`.

## Signal path

```
input -> chassis -> transport -> preampIn -> eraseHead -> recordHead ->
tapeFormula -> capstan -> playHead -> replayEq -> preampOut -> meterBridge ->
knobSet -> [summing master] -> output gain -> dry/wet -> output
```

- Every slot is a `select` parameter; the chosen catalogue model drives its DSP.
- Continuous controls (drive, bias, headroom, wow, noise, crosstalk,
  print-through, input gain, and the summing controls) are published to the
  live chain through atomics, so automation does not rebuild anything.
- Structural changes (models, speed, EQ standard, oversampling, engine, role,
  performance tier) rebuild the chain on the message thread; the audio thread
  swaps chains through an atomic pointer and retired chains are freed only after
  two audio blocks.
- The dry path is delayed to the wet chain's latency before mixing.
- Neural Capture runs the embedded GRU + dense checkpoint (Maxell or Scotch)
  with RTNeural-compatible linearly-interpolated recurrence, followed by the
  capstan so the transport motion stays.

Latency is the sum of the slot group delays; the host compensates it.

## Summing: channel / master

`Role` turns an instance into a per-track stage or a mix-bus master, the same
split as the source plugin:

- **Insert** (default) - the historical full machine.
- **Channel** - per-track electronics and oxide. Skips the transport, erase
  head, capstan, meter bridge and chassis (one master owns those), caps
  oversampling by the `Performance` tier (Eco 2x, Balanced 4x, High 8x) and
  silence-gates after every tail has flushed.
- **Master** - full machine once, then the summing section: transformer
  input/output, glue compressor, calibrated THD (2x oversampled) and the
  track-density crosstalk/noise model.

Put one Channel instance on every track and one Master on the mix bus. The host
performs the sample sum; the master receives it. The process-wide instance count
drops channel instances to 2x at twelve or more instances.

## Parameters

`params.json` - 35 parameters (effect): bypass, engine, neural tape, input and
output gain, bias, drive, headroom, wow & flutter, noise, crosstalk,
print-through, dry/wet, tape speed, EQ standard, oversampling, role,
performance, summing tracks, glue, THD, THD flavor, analog, sum trim, and the
eleven component choices. See `docs/generated/custom-studio-tape-params.md`.

The 33 catalogue machines are exposed as host programs.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_custom-studio-tape opk_custom_studio_tape_tests --parallel 1
.\build\msvc-debug\plugins\custom-studio-tape\opk_custom_studio_tape_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Custom Studio Tape.vst3`.

## Validation

Run on 2026-12-13, MSVC Debug, Windows (8 GB build machine, `--parallel 1`):

- Catch2 suite (`opk_custom_studio_tape_tests.exe`): **35 test cases, 1812
  assertions, all passed** - the source's ComponentDspTests (15 slot groups,
  re-expressed in Catch2) plus OPK parameter-surface, determinism, mono,
  extremes, state round-trip, program, latency-alignment, live-rebuild, neural
  engine, summing/master DSP and performance-budget cases.
- pluginval strictness 10 with GUI tests on the built VST3
  (`Custom Studio Tape.vst3`): **SUCCESS**.
- `bun tools/opk-port-check/check.ts custom-studio-tape`: **PASS**.
- `bun tools/opk-codegen/codegen.ts` and
  `bun run --cwd ui/packages/opk-ui build`: pass.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```

`surface.json` maps the React console: model selects for the eleven slots, the
speed/EQ/oversampling selectors, the character knobs, engine and neural-tape
pickers, bypass, the machine preset selector, and the VU/peak meters.

## Data and provenance

`data/` holds the source's catalogue, tape formulas and both neural checkpoints.
`tools/embed-data.ts` turns them into `src/dsp/CatalogData.h` (checked in), and
`tools/gen-params.ts` / `tools/gen-surface.ts` regenerate `params.json` and
`surface.json` from the same data. See `specs/custom-studio-tape.md` and
`PROVENANCE.md` for the adopted sources and pinned hashes.
