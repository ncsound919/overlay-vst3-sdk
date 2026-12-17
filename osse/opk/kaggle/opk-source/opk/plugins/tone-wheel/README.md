# Tone Wheel

Tone Wheel is an OPK SDK example effect: an organ-flavoured tone shaper built
on `opk::Plugin`. A tube-ish asymmetric drive stage feeds a three-band
"drawbar" tone stack (low shelf, mid peak, high shelf) made from the analog OTA
state-variable filter, followed by mix and output trim. It is a small but
complete plugin: generated parameters, a declarative surface, meters and a
scope, smoothed controls, sample-accurate parameter events and versioned state.

## Signal path

```
input
  -> tube drive (asymmetric soft clip, even-harmonic "organ" term, DC blocker)
  -> drawbar tone stack
       16' bass   low shelf   @  250 Hz
       8' body    mid peak    @ 1000 Hz
       1' brilliance high shelf @ 3500 Hz
  -> output trim
  -> dry/wet mix
  -> output meters + scope
```

The drive stage is a crossfade (`drive = 0` is bit-exact unity), and the three
tone filters are summed as `x + (gain - 1) * band`, so every drawbar at 0 dB is
also exactly unity. All controls are one-pole smoothed and refreshed on a
16-sample grid that runs across block boundaries, so the render does not depend
on the host's block size.

## Parameters

| ID | Name | Unit | Range | Default |
|---|---|---|---|---|
| `bass` | 16' Bass | dB | -18..18 | 0 |
| `mid` | 8' Body | dB | -18..18 | 0 |
| `treble` | 1' Brilliance | dB | -18..18 | 0 |
| `drive` | Drive | % | 0..1 | 0.2 |
| `mix` | Mix | % | 0..1 | 1 |
| `output` | Output | dB | -24..6 | 0 |

Meters: `out.l`, `out.r` (peak, dBFS).

## Build and test

From the opk root, in a vcvars64 shell:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_tone-wheel opk_tone_wheel_tests --parallel 1
.\build\msvc-debug\plugins\tone-wheel\opk_tone_wheel_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Tone Wheel.vst3`.

## Validation

- Catch2 suite `opk_tone_wheel_tests`: 11 cases, 76 assertions, pass (ran twice).
  Coverage: parameter registry, deterministic render, finite/audible output,
  drawbar band response, drive response, mix bypass law, parameter events,
  extreme values, state round-trip, mono/stereo equivalence, block sizes
  32/512/1024 and irregular 64/1/257.
- pluginval strictness 5 on `build/msvc-debug/VST3/Debug/Tone Wheel.vst3`
  (in-process): SUCCESS. Scan, cold/warm open, plugin info, programs, editor,
  editor-while-processing, audio processing (44.1/48/96 kHz, blocks 64-1024),
  state, automation, editor automation, automatable parameters, buses.
