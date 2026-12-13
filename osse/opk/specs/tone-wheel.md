# Spec: Tone Wheel

OPK SDK example plugin `plugins/tone-wheel`. It is an original OPK effect with
its own implementation - not a port of an external plugin - and exists to show
the complete plugin model in a small, readable package.

## Goal

A genuinely useful organ-flavoured tone shaper that demonstrates every part of
`opk::Plugin`: a generated parameter registry, meters, the waveform scope,
smoothed controls, sample-accurate parameter events, mono and stereo processing
and versioned state chunks. It doubles as the reference for how a new OPK
effect is structured (schema + surface + plugin + VST3 entry + Catch2 suite).

## Signal path

```
input
  -> tube drive: fastTanh(x * (1 + 9 * drive)) + even-harmonic term,
     crossfaded by drive, then a DC blocker (coupling cap)
  -> drawbar tone stack, summed from three OTA state-variable filters:
       bass   = low shelf  at  250 Hz  (LP output)
       mid    = mid peak   at 1000 Hz  (BP output, scaled by k)
       treble = high shelf at 3500 Hz  (HP output)
  -> output trim
  -> dry/wet mix
```

Design notes:

- The drive stage is `x + drive * (shaped - x)`, so `drive = 0` is bit-exact
  unity; a makeup `1 / (1 + 3 * drive)` keeps the level in check.
- Each tone band is added as `(gain - 1) * band`, so all drawbars at 0 dB sum
  back to the input exactly.
- The mid band uses the SVF band-pass output scaled by its damping `k`, so a
  +12 dB drawbar is +12 dB at the centre frequency.
- Control smoothing runs on a 16-sample counter that persists across blocks;
  the render is therefore identical for any block partition, which the test
  suite checks.
- Parameter events are applied at their sample offset.

## Parameters

Six parameters (`bass`, `mid`, `treble`, `drive`, `mix`, `output`) and two
output meters (`out.l`, `out.r`). `params.json` is the source of truth; the
generated header is produced by `bun tools/opk-codegen/codegen.ts`.

## UI

`surface.json` has two pages: Main (drawbars, character, output + meters) and
Analysis (waveform scope).

## Sources

Own design. The DSP reuses the workspace's analog character primitives from
`third_party/analog/AnalogCore.hpp` (`OtaFilter`, `fastTanh`, `DcBlocker`) and
`synth_foundation::SmoothedValue`. The plugin shell follows the same
`opk::Plugin` contract as `examples/hello_analog`.

## Tests

`src/ToneWheelPluginTests.cpp` (Catch2): parameter registry, deterministic
render, finite/audible output, drawbar band response, drive response, mix
bypass law, parameter events, extremes, state round-trip, mono/stereo
equivalence and block-size independence.
