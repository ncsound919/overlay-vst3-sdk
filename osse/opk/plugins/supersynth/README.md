# SuperSynth

A 46-engine multitimbral synthesizer: vintage ROM machines, analog models, FM,
drum machines and a wavetable/granular hybrid, driven by a native modulation
matrix and ten synth macros.

`supersynth` on OPK, ported from the JUCE plugin
`E:\VST PLUGINS\SuperSynth\plugin` (behavioural reference, no JUCE code copied).

## Signal path

```
MIDI/UI events -> engine select -> engine voice render
                     ^                  |
   mod matrix + macros ----------------+
                     |
             master gain (smoothed) -> safety limiter -> +/-0.98 clamp
                     |
             out.l / out.r meters + scope
```

One engine renders at a time (the original is multitimbral through the
Combinator, which hosts up to eight layer engines of its own). `prepare()`
prepares all 46 engines so switching is a pointer change; the audio path is
allocation- and lock-free.

## Engines

| Index | Engine | Index | Engine |
|---|---|---|---|
| 0 | Linn 9000 ROM | 23 | Moog Source |
| 1 | Triton EXB-PCM01 | 24 | Oberheim Matrix-12 |
| 2 | DX7 Voice ROM2 (FM) | 25 | Akai AX80 |
| 3 | Korg M1 AI | 26 | Elka Oscar |
| 4 | E-MU Proteus 1 XR / VK+ | 27 | Crumar Bit One |
| 5 | Kurzweil K1000 GX | 28 | Akai AX60 |
| 6 | Roland JD-990 SAS | 29 | Akai VX600 |
| 7 | Korg DW-8000 DWGS | 30 | Roland Juno-6 |
| 8 | Ensoniq ESQ-1 | 31 | Roland JP-8000 |
| 9 | Kawai K3 | 32 | Combinator 8-Layer |
| 10 | PPG Wave 2.3 | 33 | Roland TR-808 |
| 11 | E-mu SP-12 | 34 | LinnDrum LM-2 |
| 12 | Casio RZ-1 | 35 | E-mu Drumulator |
| 13 | Oberheim DMX | 36 | Boss DR-550 |
| 14 | Roland D-50 LA | 37 | Korg M1 Drums |
| 15 | Korg Wavestation EX | 38 | Korg Minipops |
| 16 | Yamaha DX11 | 39 | Linn LM-1 |
| 17 | Waldorf MicroWave | 40 | Linn LM-2 |
| 18 | Roland Jupiter-6 | 41 | Oberheim DMX WAV |
| 19 | Korg PolySix | 42 | Simmons SDS-5 |
| 20 | Casio CZ-101 | 43 | Vermona DRM1 |
| 21 | Elka Synthex | 44 | Vox DrumBox |
| 22 | Moog MemoryMoog | 45 | WT+Granular Hybrid |

ROM and sample content is not bundled. Engines find it through the original
search order (`SUPERSYNTH_ROM_DIR`, `SUPERSYNTH_HOME`, `%APPDATA%/SuperSynth/roms`,
a source tree with `docs/rom-manifest.csv`, then the working directory and its
parents) and degrade exactly like the original when it is missing: fallback
waves for DWGS, procedural wavetables for the MicroWave, "not loaded" status
otherwise.

## Parameters

`params.json` (instrument): 105 parameters - engine choice (46), gain, DX7
voice, ten Linn slots (on/gain/tune/pan), 14 synth macros, 2 LFOs, 2 envelopes
and an 8-slot mod matrix. See `docs/generated/supersynth-params.md`.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_supersynth opk_supersynth_tests
.\build\msvc-debug\plugins\supersynth\opk_supersynth_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/SuperSynth.vst3`.

## Validation

- `opk_supersynth_tests`: **13 Catch2 cases / 473 assertions**, all passing
  (executed twice back to back).
- pluginval strictness 5 against the Debug VST3 bundle:
  `SUCCESS` (all groups, including Editor Automation, Automatable
  Parameters, Basic bus and Restoring default layout).
- `bun tools/opk-port-check/check.ts supersynth`: `PASS supersynth`.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```

`surface.json` has five pages (Main, Linn 9000, Synth, Modulation, Mod Matrix).
Engine-specific voice panels are configured through
`uiAction("setEngineState", "engineIndex|json")`, the OPK equivalent of the
original WebView bridge.
