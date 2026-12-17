# Spec: Overlay Master port

OPK plugin `plugins/overlay-master`, ported from the JUCE plugin at
`E:\VST PLUGINS\Overlay-Master\source\overlay_master`. Stereo mastering chain.

## Goal

Move Overlay Master off JUCE onto `opk::Plugin` with the same parameters, the
same module DSP and the same metering. The plugin is a mastering chain: DC
blockers, 8-band EQ, 4-band dynamic EQ, 4-band multiband dynamics, 4-band
exciter, 4-band imager, output trim, maximizer, compare/monitor utilities,
dither and a safety clamp.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, ranges, defaults, choices | `Source/PluginProcessor.cpp` `createParameterLayout()`, `Source/Ids.h` | Re-expressed in `params.json` (185 parameters, plus 15 `sl_*` Supa Level controls absorbed 2026-12-15) |
| Module chain, process order, metering | `Source/PluginProcessor.cpp` `processBlock()` | Mirrored in `src/OverlayMasterPlugin.h` and `src/MasterDsp.h` |
| `fx::Biquad`, `Compressor`, `Crossover`, `DynamicEq`, `Dither`, `Loudness`, `MasterLimiter` | Overlay shared fx | Copied to `src/dsp/**` (all JUCE-free) |
| `juce::dsp::FFT` in the linear-phase EQ | JUCE | `src/dsp/Fft.h` (radix-2 complex FFT) + rewritten `src/dsp/LinearPhaseFir` and kernel design |
| `juce::dsp::Oversampling` in the exciter | JUCE | `src/dsp/Oversampling.h`: 4x polyphase FIR oversampler with reported latency |
| Web editor (`OverlayUI` React app) | `Source/PluginEditor.cpp`, `ui-core/` | Reconstructed as `surface.json` |
| `fx::FftAnalyzer`, `TonalAnalyzer` | Overlay shared fx | Dropped; the plugin publishes an `opk::Scope` and OPK meters |
| State | `Source/PluginProcessor.cpp` APVTS XML | Replaced by OPK's versioned CRC chunk |

## Signal path

```
input -> DC blockers -> EQ -> Dyn EQ -> Dynamics -> Exciter -> Imager ->
Supa Level -> output trim -> maximizer -> compare -> monitor utilities ->
dither -> safety clamp -> output
```

The Supa Level stage is the absorbed engine from the retired standalone plugin
(`src/supalevel/`). It is off by default; its STFT latency joins the reported
PDC while enabled.

The module chain is the original's default order, fixed. Each module has an
enable switch and per-band parameters:

- EQ: 8 bands with type, frequency, gain, Q, slope and channel.
- Dynamic EQ: 4 bands with type, frequency, Q, threshold, range, attack,
  release and channel.
- Dynamics: 4 bands with threshold, ratio, attack, release and gain, plus
  knee, detector, mix, lookahead, hold, range, auto-release, auto-gain, amount
  and sidechain HPF.
- Exciter: 4 bands with drive, mix and mode.
- Imager: 4 bands of width plus mono and solo.
- Maximizer: threshold, ceiling, release, oversampling, mode, transient, link
  and true-peak safety.
- Dither: bits, shaping and auto-blank.

Latency is the sum of the active module latencies (linear-phase EQ and the
oversampled exciter) and is reported to the host.

## Parameters

200 parameters, all lowercase OPK IDs: monitor utilities, 8 EQ bands,
4 dynamic-EQ bands, 4 dynamics bands, 4 exciter bands, 4 imager bands,
Supa Level (15 `sl_*`), maximizer, dither and global output/compare controls.
Ranges, defaults and choice indices match the JUCE plugin.

## UI

`surface.json` exposes every parameter. Metering is published as OPK meters
(`out.l`, `out.r`, `max.gr`, `corr`) and the vectorscope data as `opk::Scope`,
for the shared waveform/spectrum/stereo widgets.

## Tests

`src/OverlayMasterPluginTests.cpp`, eight Catch2 cases: finite/audible stereo
render, determinism across instances, parameter extremes, maximizer ceiling
compliance, the linear-phase EQ path, Supa Level latency/render and parameter
ids, and state round-trip.

## Deviations

- Reference-track library, monitoring, level matching and reference index are
  not ported (`target`, `refMonitor`, `refMatch`, `refIndex` are not
  registered).
- Factory presets (`Source/Presets.cpp`) are not ported.
- Module reordering is not ported: the chain is fixed to the default order.
- The bespoke FFT analyser and tonal-balance display are replaced by
  `opk::Scope` and OPK meters.
- The WebView editor is replaced by the declarative OPK surface.
- IDs are OPK's lowercase schema, so automation from the JUCE build does not
  map automatically.

## Validation

- VST3 SDK validator: 47 tests passed, 0 failed.
- pluginval strictness 5 (GUI included): SUCCESS; strictness 10: SUCCESS.
- Catch2 suite: 8 cases / 22 assertions, pass (recorded in the plugin README
  and reproduced with `opk_overlay_master_tests.exe` on 2026-12-15).
