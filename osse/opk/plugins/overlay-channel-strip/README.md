# Overlay Channel Strip

OPK port of the Overlay Channel Strip JUCE plugin
(`E:\VST PLUGINS\Overlay-Channel-Strip`). No JUCE code remains.

**Status: complete** - the console EQ, utility stages, SuperComp dynamics,
dyneq-band saturation with chain-order routing, and factory presets are
ported and validated.

## Signal path (slice 1)

```
input trim -> HPF -> 8 EQ bands (shapes, slopes, console voicing,
per-band dynamics) -> LPF -> mono/width -> output trim
```

## What was ported

| JUCE plugin | OPK port |
|---|---|
| Saturator | `dyneq::OversampledSaturator` from the `dyneq-band` iteration |
| Chain order | `chain_order` parameter (six permutations) |
| `fx::DynamicEqBand` / `fx::Biquad` | Superseded by the newer `dyneq-band` engine (`src/dyneq/DynamicBand.h`, `Svf.h`, `MatchedBiquad.h`) |
| Console voicing (Clean/SSL/Neve/API) | Same Q law and gain staging over the band parameters |
| Per-band dynamics | `dyneq::DynamicBand` detector, threshold, range, attack/release |
| APVTS parameters | `params.json` -> `opk_params.generated.h` (143 params after the Supa Level and Vocal Prep merges) |
| Web editor | `surface.json` -> shared OPK React UI, with a live response curve |
| `vst-unified` layer | Dropped: OPK owns the standard layer |

The EQ publishes its magnitude response through `opk::ResponseCurve` using
`dyneq::DynamicBand::addResponse()`, so the shared UI draws the curve.

## Parameters

Eight bands (Low, LMF, HMF, High, Band 5-8), each with gain/freq/Q, shape
(Bell, Low/High Shelf, Notch, Band Pass, All Pass), slope (12/24/36/48 dB/oct),
and optional dynamics (threshold, range). Plus HPF/LPF, EQ mode, dynamic EQ
attack/release, input/output, width and mono.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_overlay-channel-strip opk_overlay_channel_strip_tests
.\build\msvc-debug\plugins\overlay-channel-strip\opk_overlay_channel_strip_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/Overlay Channel Strip.vst3`.

## Validation

- pluginval strictness 5 (Debug, GUI): pass.
- Catch2 suite: 13 cases, 324 assertions, pass.

## Presets

Seven factory programs (Init, Modern Rap Lead Vocal, Pop Lead Vocal,
808 Weight, Kick Punch, Drum Bus Glue, Mix Bus Glue) ported from the JUCE
`Presets.cpp`. They are exposed through OPK's program API: the adapter sends the
list to the UI (a `preset` widget renders the selector) and resyncs every host
parameter after recall. Parameters a preset does not name return to their
default, so recall is deterministic. The host's own program menu is not
populated yet (that needs VST3 `IUnitInfo`).

## Dynamics (slice 2)

The compressor is the SuperComp circuit engine, adopted as a pinned copy under
`src/supercomp/` and linked as `overlay_strip_supercomp`:

- Five strip compressor types map onto the SuperComp models: VCA -> SSL G-Bus,
  FET -> 1176, LA-2A -> LA-2A, CL-1B -> CL-1B, VariMu -> Manley VariMu.
- Controls: on, type, threshold, ratio, attack, release, knee, makeup, mix,
  sidechain HPF/EQ, lookahead and auto-gain.
- The engine runs at 2x oversampling. The plugin reports a fixed worst-case
  latency (max oversampling + 20 ms lookahead) and pads its output to it, so
  host PDC stays constant.
- The strip's own saturator stays off inside the model
  (`saturationEnabled = false`); the strip's saturator is a separate stage.

## Saturation + chain order

- `dyneq::OversampledSaturator` (Kaiser halfband 2x/4x) with four curves:
  Clean, Console, Tube, Transformer; drive and mix controls.
- `chain_order` chooses any of the six EQ / Dynamics / Saturation permutations
  (default EQ > Dynamics > Saturation).
- Latency is fixed and reported: max SuperComp oversampling + 20 ms lookahead +
  38 samples of saturator delay. The plugin pads its output to that total, so
  host PDC is constant across every chain configuration.

## Supa Level (absorbed)

The standalone Supa Level plugin is retired into the strip: its spectral
balancer engine (`src/supalevel/`, 1024/256 Hann STFT, 24-Bark masking,
tame/recover gain, min-phase reconstruction, loudness-matched A/B) runs after
the chain and before the utility stage. Fifteen `sl_*` parameters mirror the
original controls. Its STFT latency is added to the reported PDC only while
`sl_on` is enabled; the padding ring keeps the output aligned either way.

## Vocal-grade extras (ported from Vocal Prep)

- `eq_hw_mode` applies the Pultec / 1073 / SSL / API switch detents, gain laws
  and Q behaviour to the eight console bands (`src/vocal/EqHardware.h`).
- Resonance analyzer + 12-band suppressor (`res_*`): adaptive detection or a
  static Analyze / Apply / Clear set, with depth, sensitivity, sharpness,
  speed, mix and a frequency window.
- Linked vocal rider (`ride_*`) with a 10 ms detector lookahead, direction,
  amount, range, peak/RMS detector and auto.
- Smart (`smart`) is the Vocal Prep policy layer: on a 2 s cadence it may
  rewrite the resonance depth and rider target from the analyzer snapshot.
- A second SuperComp stage (`comp2_*`) runs after the rider, each stage with
  its own circuit model.
