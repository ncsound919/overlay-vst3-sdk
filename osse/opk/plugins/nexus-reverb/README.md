# Nexus Reverb

OPK port of the Nexus Reverb JUCE plugin
(`E:\VST PLUGINS\Nexus-Reverb\source\nexus-reverb`). The FDN reverb engine now
runs on `opk::Plugin`; no JUCE code remains.

## Signal path

```
input -> predelay -> 4x allpass diffusion -> 8-line Hadamard FDN
      -> damping + per-line decay gain -> early reflections
      -> tone section (HP/LP/low shelf/peak/high shelf) -> mid/side width
      -> dry/wet -> output gain
```

The engine keeps a coefficient cache and only rebuilds when a setting really
changed, so the parameter atomics are read once per block and the steady-state
audio path stays allocation-free.

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `Source/Dsp/ReverbEngine.h` (`Engine`, `Settings`) | `src/dsp/ReverbEngine.h`: same FDN topology, tuning tables, diffusion, early taps, modulation, damping, tone section and width; `juce::AudioBuffer` became channel pointers and `juce::jlimit/jmax/jmin` became `std::clamp/max/min` |
| `shared/csdsp` (`DelayLine`, `Allpass`, `Biquad`) | Re-expressed JUCE-free in `src/dsp/ReverbEngine.h`; RBJ biquad coefficients from the shared ChordStudio DSP |
| APVTS parameter layout | `params.json` -> `opk_params.generated.h` (19 parameters) |
| `PluginProcessor::processBlock` / `getStateInformation` | `src/NexusReverbPlugin.h` on `opk::Plugin` (`process`, `saveState`/`loadState`) |
| Web editor (`WebUiEditor` + `NexusReverbUI`) | `surface.json` -> shared OPK React UI |
| `vst-unified` layer (`uniMix`, `uniOversample`, `uniAutogain`) | Dropped: it is a JUCE-only shared standard layer and OPK owns the standard layer (same decision as `overlay-reverb`, `overlay-modulator`, `overlay-channel-strip`) |

## Parameters

| Param | Range | Default |
|---|---|---|
| `mode` | Room / Hall / Plate / Cathedral | Hall |
| `size` | 0..100 % | 60 |
| `decay` | 0.2..20 s (log, centre 3 s) | 3.2 |
| `damping` | 0..100 % | 45 |
| `predelay` | 0..250 ms | 20 |
| `diffusion` | 0..100 % | 70 |
| `early` | 0..100 % | 40 |
| `moddepth` | 0..100 % | 20 |
| `modrate` | 0.05..8 Hz (log, centre 0.6 Hz) | 0.55 |
| `stereo` | 0..25 ms | 15 |
| `width` | 0..200 % | 100 |
| `eqlow` | -12..12 dB | 0 |
| `eqmid` | -12..12 dB | 0 |
| `eqhigh` | -12..12 dB | 0 |
| `lowcut` | 20..1000 Hz (log, centre 120 Hz) | 40 |
| `highcut` | 1000..20000 Hz (log, centre 8 kHz) | 12000 |
| `mix` | 0..100 % | 30 |
| `output` | -12..12 dB | 0 |
| `freeze` | Off / On | Off |

The log-skew values are the exact `NormalisableRange::setSkewForCentre` skews
from the JUCE build.

## UI parity notes

The original editor is a WebView UI (`WebUiEditor` + embedded `NexusReverbUI`
resources); the web assets are not part of the source tree that ships with the
plugin, so `surface.json` was reconstructed from the parameter layout:
Space / Character / Modulation / Tone / Output groups, a live tone-response
curve, output meters and an Analysis page with scope, spectrum and stereo
views. Every parameter is exposed.

Old JUCE sessions: parameter IDs follow OPK's lowercase schema, so host
automation from the JUCE build does not map automatically.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_nexus-reverb opk_nexus_reverb_tests
.\build\msvc-debug\plugins\nexus-reverb\opk_nexus_reverb_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Nexus Reverb.vst3`.

## Validation

- pluginval strictness 5: pass (Debug, `--validate-in-process`).
- Catch2 suite: 14 cases, 119 assertions, pass in Debug (run twice).

## Tests

`src/NexusReverbPluginTests.cpp`: the original suite re-expressed in Catch2
(dry-path transparency, impulse tail, state round-trip, large block, zero-size
block, allocation-free steady state) plus OPK determinism, extreme values,
freeze sustain, mode response, parameter events and the response curve.

## Deviations

- The `vst-unified` standard layer is not ported (see above).
- The original single "Default" program is not exposed: the FDN has no factory
  presets and OPK programs are optional.
- `csdsp::DelayLine::readFrac` in the shared DSP can index one past the buffer
  when a fractional delay lands exactly on the write head (float rounding).
  The port wraps in double precision and clamps the index; audible behaviour is
  unchanged.
