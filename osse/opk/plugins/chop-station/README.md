# Chop Station

OPK instrument porting the JUCE plugin `Chop-Station`
(`E:\VST PLUGINS\Chop-Station`) onto `opk::Plugin`: a sampler/slicer with a
16-step sequencer, note repeat, arpeggiator, sample zones and MPC-style
resampling. MIDI notes in, stereo audio out.

- `params.json` - 42 parameters and 2 meters (source of truth)
- `surface.json` - declarative UI layout, every parameter on a page
- `src/ChopStationPlugin.h` - the OPK plugin (parameter sync, MIDI, transport,
  meters, scope, state, UI bridge)
- `src/chop/ChopEngine.h` - the ported sampler engine
- `src/chop/Csdsp.h` - JUCE-free DSP primitives (biquad, delay, bitcrusher,
  drive, onset detection, reverb)
- `src/chop/WavFile.h` - RIFF/WAVE loader
- `src/chop/AudioBuffer.h` - the small buffer type the engine needs
- `src/ChopStationPluginTests.cpp` - Catch2 suite
- `vst3/` - the VST3 entry point with a permanent class ID
- `generated/` - `opk-codegen` output (do not edit)

Spec and provenance: [`specs/chop-station.md`](../../specs/chop-station.md),
[`PROVENANCE.md`](../../PROVENANCE.md).

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `PluginProcessor` + APVTS layout | `params.json` -> `opk_params.generated.h`, atomics in `ChopStationPlugin` |
| `Dsp/ChopEngine.h` (1249 lines) | `src/chop/ChopEngine.h`: same voices, slicing, zones, sequencer, repeat, arp, capture and FX algorithms |
| `juce::Reverb` | `csdsp::Reverb`, Freeverb-family comb/allpass reverb |
| `juce::Random` | seeded xorshift (deterministic) |
| `juce::AudioFormatManager` | `WavFile.h` (PCM 8/16/24/32, float 32/64, extensible) |
| `juce::MidiBuffer` | `opk::Event` list |
| WebView2 React console | shared OPK React UI driven by `surface.json`, with `uiAction`/`uiStateJson` for the bespoke parts |
| `vst-unified` layer (`uniMix`, `uniOversample`, `uniAutogain`) | Dropped: OPK owns the standard layer |

## Parameters

42 parameters, all lowercase OPK IDs, in the original order and with the
original ranges/defaults/units - see
[`specs/chop-station.md`](../../specs/chop-station.md) for the full table.
Groups: Voice, Amp, Filter, Texture, Space, Sequencer, Chop, Arp, Output.

## Notes

- Note input: note-on/off; note 36+ plays slices, zones decide key/velocity
  mapping. Velocity-0 note-on is a note-off. CC 120/123 is all-notes-off.
- The arp is deterministic per instance (seeded RNG).
- Resampling records 30 seconds of output at the host rate and publishes it as
  the primary sample, normalised to -1 dBFS.
- The embedded factory loop is not shipped: OPK has no binary-resource
  mechanism. Load a sample through the UI file action.

## State

Payload v1 (`"CS01"`): 42 parameter values by stable ID, step mask and
velocities, slice mute groups, manual markers, per-slice delay/reverb sends,
the primary sample path and the 4 zone paths/mappings. Sample files are
reloaded from disk when present.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_chop-station opk_chop_station_tests
.\build\msvc-debug\plugins\chop-station\opk_chop_station_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Chop Station.vst3`.

## Validation

- Catch2: 17 cases, 1805 assertions - pass (Debug, twice).
- pluginval strictness 5 on the Debug VST3: **SUCCESS**.
