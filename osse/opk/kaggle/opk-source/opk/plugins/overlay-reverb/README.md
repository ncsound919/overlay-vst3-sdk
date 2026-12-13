# Overlay Reverb

OPK port of the Overlay Reverb JUCE plugin (`E:\VST PLUGINS\Overlay-Reverb`).
The IR-convolution engine now runs on `opk::Plugin`; no JUCE code remains.

## Signal path

```
input -> predelay -> convolution -> low/high cut -> tilt ->
modulated delay -> width -> output gain -> dry/wet -> output
```

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `juce::dsp::Convolution` | `src/dsp/Convolution.h`: zero-latency partitioned convolution (direct head FIR + FFT tail), host-rate IR |
| `juce::AudioFormatManager` IR load | `src/dsp/IrLoader.h`: RIFF/WAVE PCM 8/16/24/32 + float 32/64, windowed-sinc resample to the host rate |
| `fx::Biquad` / `fx::StereoBand` | `src/dsp/Biquad.h` (same RBJ coefficients) |
| `fx::Lfo` | `dsp::SineLfo` |
| `juce::dsp::DelayLine` | `dsp::DelayLine` |
| APVTS parameters | `params.json` -> `opk_params.generated.h` |
| Web editor (`OverlayUI` React app) | `surface.json` -> shared OPK React UI |
| `vst-unified` layer (`uniMix`, `uniOversample`, `uniAutogain`) | Dropped: OPK owns the standard layer |

The convolution reports no latency: the first IR partition is a direct FIR,
so the wet path is sample-aligned with the dry path.

## Parameters

| Param | Range | Default |
|---|---|---|
| `ir_length` | 10..100 % | 100 |
| `reverse_ir` | Off/On | Off |
| `normalise` | Off/On | On |
| `quality` | Zero Latency / Balanced / Low CPU | Balanced |
| `predelay` | 0..250 ms | 0 |
| `low_cut` | 20..1000 Hz | 20 |
| `high_cut` | 1000..20000 Hz | 20000 |
| `tilt` | -1..1 | 0 |
| `width` | 0..2 | 1 |
| `mod_rate` | 0.05..5 Hz | 0.3 |
| `mod_depth` | 0..1 | 0.15 |
| `mix` | 0..1 | 0.25 |
| `output` | -24..12 dB | 0 |

`quality` selects the FFT partition size (128/256/512 samples). Bigger
partitions are cheaper; smaller ones keep the direct head shorter.

## UI parity notes

The `surface.json` layout covers every control on the original panel plus
meters, waveform, spectrum and stereo visualisers. The two bespoke features -
the IR file chooser and the IR envelope graph - are covered by a small bridge
extension: a `file` widget forwards an action to the plugin, and an `ir` widget
draws the envelope from the plugin's `uiStateJson()`. The VST3 adapter shows the
native file dialog. The React panel source
(`Overlay-Master/.../ui-core/src/panels/ReverbPanel.tsx`) maps one-to-one onto
the surface groups.

Old JUCE sessions: parameter IDs changed to OPK's lowercase schema, so host
automation from the JUCE build does not map automatically. The IR path is
persisted in the state chunk.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_overlay-reverb opk_overlay_reverb_tests
.\build\msvc-debug\plugins\overlay-reverb\opk_overlay_reverb_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Overlay Reverb.vst3`.

## Validation

- pluginval strictness 5: pass (Debug).
- pluginval strictness 10 including GUI and parameter thread-safety: pass
  (Release; the Debug binary is CPU-bound in that test at `/Od`).
- Catch2 suite: 8 cases, 1096 assertions, pass in Debug and Release.

## Tests

Eight Catch2 cases: exact short-IR convolution, zero-latency tail alignment,
sub-partition block sizes, deterministic render, finite/audible output, mix
response, extreme parameter values, and state round-trip including the IR path.
