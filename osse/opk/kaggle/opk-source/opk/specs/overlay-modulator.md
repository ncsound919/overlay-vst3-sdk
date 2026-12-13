# Spec: Overlay Modulator port

OPK plugin `plugins/overlay-modulator`, ported from the JUCE plugin at
`E:\VST PLUGINS\Overlay-Modulator`.

## Goal

Move the Modulator off JUCE onto `opk::Plugin`. The plugin is large (six
curve-driven shapers, eight classic modulation effects, tempo sync, presets),
so it is ported in slices. Each slice is a working plugin.

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 | Classic engine: ring mod, LFO filter mod, chorus, flanger, phaser, tremolo, auto-pan, rotary, output; params, surface, VST3, tests | Implemented |
| 2 | Six curve-driven shapers, curve state, envelope follower, trigger modes, host tempo sync | Implemented |
| 3a | Curve editor widget in the shared React UI | Implemented |
| 3b | Factory presets | Pending |

The `vst-unified` standard layer (`uniMix`, `uniOversample`, `uniAutogain`) is
dropped: OPK owns the standard layer.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set and ranges | `PluginProcessor.cpp` `makeLayout()` | Re-expressed in `params.json` |
| Per-sample effect chain | `PluginProcessor::processBlock` | Mirrored line by line |
| LFO | `shared/fx/Lfo.h` | Reimplemented (`dsp/Lfo.h`) |
| Modulated delay | `shared/fx/ModDelay.h` | Reimplemented (`dsp/ModDelay.h`) |
| TPT filter / all-pass | JUCE `StateVariableTPTFilter`, `fx::AllPass1` | Reimplemented (`dsp/Svf.h`) |
| Shaper engine | `ShaperEngine.h`, `fx/Curve.h` | Slice 2 |
| UI | `ui-core/src/panels/ModulatorPanel.tsx` | Surface groups; curve editor is slice 3 |

No JUCE code is copied; the JUCE plugin is a behavioural reference.

## Slice 1 details

- 40 parameters, all in `params.json`; IDs follow OPK's lowercase schema, so
  JUCE automation does not map one-to-one.
- LFO shapes: sine, triangle, saw up/down, square, sample & hold, with the
  original stereo phase offsets.
- The phaser runs 4/6/8/12 first-order all-pass stages with feedback.
- The filter-mod stage uses a TPT state-variable filter with the same
  resonance mapping.
- Chorus/flanger use a linearly interpolated modulated delay with feedback.

## Tests

`src/OverlayModulatorPluginTests.cpp`: deterministic render, finite/audible
output, effect-enable response, extreme parameter values, state round-trip.
