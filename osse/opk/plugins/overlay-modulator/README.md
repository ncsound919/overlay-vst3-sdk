# Overlay Modulator

OPK port of the Overlay Modulator JUCE plugin
(`E:\VST PLUGINS\Overlay-Modulator`). No JUCE code remains.

**Status: slice 3 (curve editor)** - the classic engine, the six shapers and
the shared React curve editor are ported and validated. Factory presets remain
(see `opk/specs/overlay-modulator.md`).

## Signal path (slice 1)

```
input -> ring mod -> LFO filter mod -> chorus -> flanger -> phaser ->
tremolo -> auto-pan -> rotary -> output
```

## Effects

| Effect | Controls |
|---|---|
| Ring mod | on, frequency, mix |
| Filter mod | on, rate, depth, cutoff, resonance, mix |
| Chorus | on, rate, depth, mix, feedback, stereo width |
| Flanger | on, rate, depth, mix, feedback |
| Phaser | on, rate, depth, mix, feedback, 4/6/8/12 stages |
| Tremolo | on, rate, depth, shape, stereo phase |
| Auto-pan | on, rate, depth |
| Rotary | on, rate, depth, mix |

The shared LFO (`wave`) drives ring/filter/chorus/flanger/phaser/pan/rotary;
tremolo has its own shape control.

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `fx::Lfo` | `src/dsp/Lfo.h` (six shapes, stereo phase offset) |
| `fx::ModDelay` + `juce::dsp::DelayLine` | `src/dsp/ModDelay.h` |
| `juce::dsp::StateVariableTPTFilter` | `src/dsp/Svf.h` (TPT SVF) |
| `fx::AllPass1` | `src/dsp/Svf.h` |
| APVTS parameters | `params.json` -> `opk_params.generated.h` |
| Web editor | `surface.json` -> shared OPK React UI |
| `vst-unified` layer | Dropped: OPK owns the standard layer |

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_overlay-modulator opk_overlay_modulator_tests
.\build\msvc-debug\plugins\overlay-modulator\opk_overlay_modulator_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Overlay Modulator.vst3`.

## Validation

- pluginval strictness 5 (Debug, GUI): pass.
- Catch2 suite: 8 cases, 175 assertions, pass.

## Shapers (slice 2)

Six curve-driven shapers run before the classic effects: volume, filter, pan,
width, crush and drive. Each has on/rate/depth/envelope controls; the curve
itself is a `CV1|...` text stored in the plugin state (defaults per shaper).
The beat clock follows the host PPQ while the transport plays and a free
counter otherwise; MIDI note-ons or audio transients retrigger it.

Curves are edited through the UI action `setCurve` (`<shaper>|<CV1 text>`) and
read back from `uiStateJson()`; the shared curve editor is the next slice.
