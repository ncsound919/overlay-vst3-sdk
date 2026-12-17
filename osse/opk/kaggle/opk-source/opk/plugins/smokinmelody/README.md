# SmokinMelody

A seeded chord-progression generator with an audition synth: nine genre
"strains" blend into a harmonic personality, a progression is sampled from the
blended transition matrix, coloured and re-harmonised, then arranged into four
MIDI parts (progression, bass, accents, rhythm).

`smokinmelody` on OPK, ported from the JUCE plugin
`E:\VST PLUGINS\SmokinMelody` (`source/plugin/source/PluginProcessor.{h,cpp}`).
The JUCE-free engine in `src/smokin` is the original `source/core`, copied
verbatim; the shell is re-expressed on `opk::Plugin`.

## Signal path

1. Generation (message thread): `generateProgression` samples four takes from
   the blended strain profile and keeps the most coherent; `arrangeSection`
   renders the four parts with the strain's groove, bass and accent patterns;
   `voice_chord` materialises chord voicings.
2. Handoff: the notes land in a fixed-capacity snapshot published through a
   three-slot ring with an atomic index. The audio thread only reads.
3. Playback (audio thread): notes inside the block window are scheduled at
   sample offsets and played by a 16-voice sine audition synth (the original
   `AuditionVoice`), then metered and written to the scope.

OPK's VST3 adapter has no MIDI output, so the generated MIDI feeds the audition
and the UI snapshot rather than the host.

## Parameters

36 host parameters, `params.json` (instrument) - see
`docs/generated/smokinmelody-params.md`.

- The first ten are the original APVTS parameters in order: `seed`, `bars`,
  `root`, `mode`, `strain_a`, `strain_b`, `blend`, `audition`, `swing`,
  `complexity`.
- The rest expose the Under-the-Hood state that the original kept outside
  APVTS (register, tempo, bass/accent behavior, drum bank, track mute/solo,
  player, custom strain weights) so the declarative surface can bind it.

Details and deviations: [`specs/smokinmelody.md`](../../specs/smokinmelody.md).

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_smokinmelody opk_smokinmelody_tests
.\build\msvc-debug\plugins\smokinmelody\opk_smokinmelody_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/SmokinMelody.vst3`.

## Validation

Recorded on 2026-12-13 with the shared `windows-msvc-debug` build:

- `opk_smokinmelody_tests`: **26 test cases, 101776 assertions, all passing**
  (run twice; the strain matrix alone covers 9 strains x {2,4,8} bars x 4 seeds).
- pluginval strictness 5 on `SmokinMelody.vst3`: **SUCCESS** (all tests,
  including state save/load, parameter automation and bus layouts).
- `bun tools/opk-port-check/check.ts smokinmelody`: **PASS**.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
