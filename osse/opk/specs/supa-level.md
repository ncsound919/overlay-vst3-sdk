# Spec: Supa Level port

OPK plugin `plugins/supa-level`, ported from the JUCE plugin at
`E:\VST PLUGINS\Supa-Level\source\supalevel`.

**Status 2026-12-15: retired as a standalone plugin.** The engine is absorbed
into Overlay Channel Strip and Overlay Master (`src/supalevel/` in each). This
spec describes the engine and the original plugin shell; only the engine
library and its tests remain in the build.

## Goal

Move Supa Level off JUCE onto `opk::Plugin` with the same parameters, the same
DSP and the same user-facing controls. Supa Level is a psychoacoustic
balancer/leveler, not a compressor: the gain rule reshapes the spectrum around
a masking threshold and normalises the excess energy, so Tame/Recover change
the balance rather than the level.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, ranges, defaults, choices | `Source/PluginProcessor.cpp` `createParameterLayout()` | Re-expressed in `params.json` |
| Process loop (parameter read, bypass dry delay, meters) | `Source/PluginProcessor.cpp` `processBlock()` | Mirrored in `src/SupaLevelPlugin.h` |
| DSP engine and modules | `Source/Dsp/*.{h,cpp}` | Copied verbatim to `src/dsp/` (already JUCE-free) |
| State | `Source/PluginProcessor.cpp` (`SUPL` header + XML) | Replaced by OPK's versioned CRC chunk (`saveState`/`loadState`) |
| UI | `Source/PluginEditor.cpp`, `ui/src/App.tsx` | Reconstructed as `surface.json` widgets |
| `vst-unified` standard layer | `Source/PluginProcessor.cpp` (`uniMix`, `uniOversample`, `uniAutogain`) | Dropped: OPK owns the standard layer |

`src/dsp` is a byte-identical pinned copy; no DSP line was changed.

## Engine

- 1024-point FFT, 256-sample hop (75 % overlap), periodic Hann analysis and
  synthesis, OLA scale 1/1.5.
- 24 Bark bands (`BarkModel`) with the Schroeder spreading matrix, equal-
  loudness tables and band-centre interpolation for the trim lane.
- `MaskingModel`: per-band masked threshold with near-instant attack and a
  120 ms release; per-bin threshold = band threshold - 12 dB.
- `GainComputer`: per-bin excess over threshold (optionally perception
  weighted), minus the energy-weighted mean excess; Tame on positive excess
  (0.5 slope), Recover on negative (0.3 slope), plus bias (+/-12 dB), brightness
  tilt (+/-12 dB), flat boost (6 dB), manual trim and learned tone pull;
  bounded to +/-24 dB, then 3-tap binomial smoothing.
- `MinPhase`: cepstral fold reconstruction of the gain curve (or the zero-
  phase path when `min_phase` is off).
- `LoudnessMatcher`: BS.1770 K-weighting, 100 ms sub-blocks, 400 ms gated
  windows, 350 ms smoothing, +/-6 dB match limit; also the true-peak meter.
- `ToneLearner`: asymmetric percentile tracker (4 s up, slower down) with a
  3 dB pull limit.
- Per-bin gains are time-smoothed (30 ms) and stereo-linked in dB.
- Output: dry-delay-matched listen path, smoothed output gain and a soft-clip
  limiter at a 0.9 knee.

## Parameters

15 parameters (see the plugin README). The original `vst-unified` mix,
oversample and auto-gain parameters are not registered because that JUCE-only
layer is not part of OPK; the OPK standard layer covers the same concern.

## Latency

Constant 1792 samples (`2 * 1024 - 256`). Bypass delays the dry path by the
same amount.

## UI

One Main page (Supa Level controls, Listen select, bypass, meters) and one
Analysis page (applied-gain response curve, waveform scope, spectrum).

## Tests

`src/SupaLevelPluginTests.cpp`:

- The original DSP suite: FFT vs naive DFT, Bark mapping, masking threshold
  trend, gain-computer bounds, minimum-phase magnitude, tone-learner
  convergence, BS.1770 loudness, engine latency vs measured impulse delay,
  NaN/Inf robustness.
- Plugin cases: parameter/meter registration, reported latency, bypass dry
  delay, parameter events, full state round-trip and truncated-state
  rejection, render determinism, finite/audible output, mono processing and
  all-parameter extremes.

## Deviations

- The `vst-unified` layer is dropped (see above).
- The WebView editor is replaced by the declarative OPK surface.
- `punch` and `loud_match` remain registered parameters but are not wired into
  the engine, exactly as in the original source.
