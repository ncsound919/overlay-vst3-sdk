# Supa Level

OPK port of the Supa Level JUCE plugin
(`E:\VST PLUGINS\Supa-Level\source\supalevel`). No JUCE code remains.

**Status: retired as a standalone plugin.** The engine is absorbed into
Overlay Channel Strip and Overlay Master (`src/supalevel/` in each), which own
the `sl_*` parameter surfaces. This directory keeps the engine library and its
host-free tests as the shared reference implementation.

Supa Level is a psychoacoustic balancer: a 1024/256 Hann STFT, 24-Bark masking
with temporal (forward) masking, an excess-normalised Tame/Recover gain rule
with Bias/Brighten/Boost, cepstral minimum-phase reconstruction, stereo link,
a delay-matched bypass/delta listen path, an output soft-clip limiter and a
K-weighted loudness-matched A/B.

## What was ported

| JUCE plugin | OPK port |
|---|---|
| `Source/Dsp/{Fft,BarkModel,MaskingModel,GainComputer,MinPhase,LoudnessMatcher,ToneLearner,SupaLevelEngine}` | Copied verbatim to `src/dsp/` - the engine never included JUCE |
| `PluginProcessor` APVTS layout (15 parameters) | `params.json` -> `opk_params.generated.h` |
| `PluginProcessor::processBlock` (parameter read, bypass/dry delay, meters) | `src/SupaLevelPlugin.h` `process()` on `opk::Plugin` |
| `PluginProcessor` state chunk (`SUPL` magic + XML) | OPK's versioned CRC chunk via `saveState`/`loadState` |
| `Source/PluginEditor` + WebView UI | `surface.json` -> shared OPK React UI (knobs, toggles, listen mode, meters, gain curve, scope, spectrum) |
| `vst-unified` layer (`uniMix`, `uniOversample`, `uniAutogain`) | Dropped: OPK owns the standard layer (same decision as `overlay-reverb`, `overlay-modulator`, `overlay-channel-strip`) |

The meter snapshot (`truePeakDb`, `matchDb`, `punch`, `limitActive`, 64-bin
gain curve) is published through `opk::MeterRegistry` and `opk::ResponseCurve`;
the output is written to `opk::Scope` for the waveform and spectrum widgets.

## Parameters

15 parameters, ranges/defaults/choices identical to the JUCE build:

- Recover, Tame, Boost: 0..1 (default 0).
- Bias, Brighten: -1..1 (default 0).
- Output: -12..12 dB (default 0).
- Listen: Processed / Bypass / Delta (default Processed).
- Limiter, Stereo Link, Min Phase, Punch, Ear Weight, Loud Match, Tone Learn:
  off/on (default on).
- Bypass: off/on (default off).

IDs are the original lowercase names (`recover`, `tame`, `bias`, `brighten`,
`boost`, `listen`, `limit`, `out_gain`, `link`, `min_phase`, `punch`,
`ear_wt`, `loud_match`, `tone_learn`, `bypass`).

Notes carried over from the original engine (behaviour preserved, not fixed):

- The `punch` flag never lights: `punchHold_` is never set by the engine.
- `loud_match` is not consulted by the engine; the loudness matcher always
  runs. Its result is only used by the Bypass listen path.
- `truePeakDb` is a running maximum that only a reset clears.

## Latency

The engine reports a constant 1792 samples (`2 * 1024 - 256`: analysis
prefill plus STFT/OLA group delay). `latencySamples()` returns it, and the
Bypass path delays the dry signal by the same amount so toggling bypass does
not shift timing.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_supa-level opk_supa_level_tests
.\build\msvc-debug\plugins\supa-level\opk_supa_level_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Supa Level.vst3`.

## Validation

- pluginval strictness 5 (Debug, in-process): pass.
- Catch2 suite: 20 cases, 110 assertions, pass (run twice).
