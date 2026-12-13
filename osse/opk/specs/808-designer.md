# Spec: 808 Designer port

OPK plugin `plugins/808-designer`, ported from the JUCE plugin at
`E:\VST PLUGINS\808-Designer\source\808-designer`.

## Goal

Move the 808 Designer off JUCE onto `opk::Plugin` with no behaviour loss in
the voice/effects path, the sample layer or presets.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set and ranges | `Source/PluginProcessor.cpp` APVTS layout | Re-expressed in `params.json` (62 params) |
| Voice + effects DSP | `Source/PluginProcessor.cpp` | Ported into `src/Designer808Dsp.h` |
| Sample layer | `Source/PluginProcessor.cpp` | Ported into `src/Designer808Sample.h` (non-owning `SampleView`, no `juce::AudioBuffer`) |
| Analog character | `AnalogCore.hpp` | Reused from OPK's `third_party/analog` |
| State chunk | `getStateInformation`/`setStateInformation` | OPK versioned state |
| UI | Web editor command bridge | `surface.json`; console actions as `uiAction`s |

The JUCE plugin is a behavioural reference; no JUCE code is copied.

## Deliberate deviations

- The sub-layer noise uses a seeded xorshift RNG instead of
  `juce::Random::getSystemRandom()`, so a render is reproducible.
- Parameters are consumed as a snapshot refreshed every control tick instead
  of reading APVTS atomics per sample.
- The original web UI's command bridge (`browseSample`, `clearSample`,
  `setCube`, `applyPreset`, `randomize`, `noteOn`, `noteOff`) is split between
  the standard OPK bridge (parameters, keybed) and `uiAction`s
  (`loadSample`, `clearSample`, `randomize`, `init`).
- The shared `vst-unified` layer is not carried: OPK owns the standard layer.

## Tests

`src/Drum808PluginTests.cpp`: the original suite plus determinism, extreme
values and state round-trip - 25 cases, 26,742 assertions. Validated with
pluginval strictness 5.
