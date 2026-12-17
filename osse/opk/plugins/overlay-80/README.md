# Overlay 80

Four-layer polyphonic synth (CS-80 voice, wavetable, string model, granular) with a per-layer FX rack, a combinator mixer and a modulation/arpeggiator sector.

`overlay-80` on OPK, ported from the JUCE plugin
`E:\VST PLUGINS\Overlay-80\source\juce`.

## Signal path

```
MIDI / UI notes
  -> per-layer arpeggiator (4)
  -> voices, 16 slots per layer
       A  CS-80 voice       VCO -> OTA drive -> HPF -> LPF -> ring mod -> VCA (2x)
       B  ATHENA wavetable  mipmapped table -> warp/fold/drive (4x) -> TPT VCF -> ADSR
       C  APOLLO string     waveguide / Solina ensemble -> drive (2x) -> BBD chorus
       D  NYX granular      source loop -> grain pool -> drive -> TPT VCF -> bloom/tail
  -> layer alignment delay (equalises the oversampled layers)
  -> combinator (level, pan, morph, keyzone, solo/mute)
  -> per-layer FX rack (12 units: chorus, phaser, flanger, tape, drift, delay,
     reverse, glitch, reverb, filter, eq, compressor)
  -> master gain
```

Two LFOs, four macros, a modulation matrix and 16-step automation lanes modulate
the synth, FX and master parameters. The arpeggiator supports UP, DOWN, UP/DN,
RANDOM, CHORD and CUSTOM patterns.

## Parameters

`params.json` (instrument, 374 parameters) - see
`docs/generated/overlay-80-params.md`. IDs are the lowercase form of the
source plugin's UI keys (`synth.a.cutoff`, `fx.delay.mix`, `macro.macro1`,
`mod.lfo1.rate`, `master.volume`, `morph.x`), so presets and modulation targets
stay recognisable across the port.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_overlay-80 opk_overlay_80_tests
.\build\msvc-debug\plugins\overlay-80\opk_overlay_80_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Overlay 80.vst3`.

## Validation

Recorded 2026-12-13 on Windows (MSVC 19.x, Debug):

| Check | Result |
|---|---|
| `opk_overlay_80_tests.exe` | 69 test cases, 26 763 assertions, all passed (run twice) |
| `pluginval --strictness-level 5 --validate-in-process` | SUCCESS (including Editor Automation and Automatable Parameters) |
| `bun tools/opk-port-check/check.ts overlay-80` | PASS |

The test suite covers the ported engine suites (CS-80 voice, wavetable,
wavetable voice, string model/ensemble, granular, arp, modulation, combinator,
FX rack) plus the OPK contract: parameter surface, determinism, extremes,
MIDI/sustain handling, mono output, latency and state round-trip.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```

`tools/gen_schema.ts` regenerates both JSON files and the C++ parameter enum
from the single parameter table mirrored out of the source layout.
