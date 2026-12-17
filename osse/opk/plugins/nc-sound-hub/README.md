# NC-Sound-Hub

OPK instrument port of the **808 Designer** plugin target from the
NC-Sound-Hub JUCE hub (`E:\VST PLUGINS\NC-Sound-Hub\source\plugins\eightoheight`).
MIDI notes in, stereo audio out, 25 parameters.

The hub ships two instrument plugin targets. **Chop Station** is already ported
in this fleet as [`plugins/chop-station`](../chop-station) (the hub tree carries
a different revision of the same plugin: 624 vs 795 lines in
`PluginProcessor.cpp`), so it is not duplicated here. This plugin ports the
remaining target, **808 Designer**.

This is not the same engine as the fleet's [`plugins/808-designer`](../808-designer):
that port comes from `E:\VST PLUGINS\808-Designer` (62 parameters, a different
architecture). The NC-Sound-Hub 808 Designer is the 25-parameter
`EightOHeightProcessor` engine, ported here under its own plugin identity.

## Signal path

```
MIDI note/CC events
  -> 8-voice pool (voice limit 1..8, round-robin steal, legato glide)
     per voice:
       pitch envelope (attack st -> decay st, curve, time)
       oscillator (sine / triangle / saw / square / supersaw)
       sub-harmonic stack (2x..6x partials, damping + tilt spectral envelope)
       amp envelope (decay toward sustain, fast release)
  -> voice sum
  -> mono-lock (one-pole split, low band collapsed to mono)
  -> subsonic DC blocker
  -> analog character section (6 circuit models, drive / iron / tone / output)
  -> tanh clipper (ceiling) -> output gain
```

## Files

| Path | Contents |
|---|---|
| `params.json` | 25 parameters and the two output meters (source of truth) |
| `surface.json` | declarative UI layout covering every parameter |
| `src/NcSoundHubPlugin.h` | the `opk::Plugin` shell: parameters, MIDI, meters, scope, programs, state |
| `src/nc/EightOHeightEngine.h` | the voice engine, ported JUCE-free |
| `src/nc/AnalogCharacter.hpp` | the hub's analog character section, copied unmodified (already JUCE-free) |
| `src/NcSoundHubPluginTests.cpp` | Catch2 suite |
| `vst3/NcSoundHubVst3.cpp` | VST3 entry point with a permanent class ID |
| `generated/` | `opk-codegen` output (do not edit) |

Spec and provenance: [`specs/nc-sound-hub.md`](../../specs/nc-sound-hub.md),
[`PROVENANCE.md`](../../PROVENANCE.md).

## Parameters

25 parameters, original IDs (already lowercase), order, ranges, defaults and
choice lists - see [`specs/nc-sound-hub.md`](../../specs/nc-sound-hub.md) for the
full table. Groups: Voice, Pitch, Amp, Sub, Glide, Mono, Output, Character.

## Programs

The four factory programs of the original (`Sub 808`, `Long Boom`,
`Punch 808`, `Distorted Slide`) are exposed as host programs. Recall touches
the same seven parameters the original `setCurrentProgram` touched.

## State

Payload v1 (`"N808"`): every parameter value by stable 64-bit ID. The OPK
header adds the version and CRC-32, replacing the APVTS XML blob.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_nc-sound-hub opk_nc_sound_hub_tests
.\build\msvc-debug\plugins\nc-sound-hub\opk_nc_sound_hub_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/NC-Sound-Hub.vst3`.

## Validation

- Catch2 (`opk_nc_sound_hub_tests.exe`, Debug): **21 test cases, 12,091
  assertions - pass**, run three times.
- pluginval strictness 5 on the Debug VST3
  (`--validate-in-process`): **SUCCESS**, run twice (the second after the final
  UI embed).
- UI bundle: `bun run --cwd ui/packages/opk-ui build` succeeds with this
  surface.
- Port gate: `bun tools/opk-port-check/check.ts nc-sound-hub` - PASS.

## Change the UI or parameters

Edit `params.json` / `surface.json`, then:

```powershell
bun tools/opk-codegen/codegen.ts
bun run --cwd ui/packages/opk-ui build
```
