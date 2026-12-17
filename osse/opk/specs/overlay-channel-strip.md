# Spec: Overlay Channel Strip port

OPK plugin `plugins/overlay-channel-strip`, ported from the JUCE plugin at
`E:\VST PLUGINS\Overlay-Channel-Strip`.

## Goal

Move the strip off JUCE onto `opk::Plugin`. The JUCE plugin is the Overlay
console stack: 8-band dynamic EQ, a five-topology compressor and a saturator
with chain-order routing. It is ported in slices, each a working plugin.

## Slices

| Slice | Scope | Status |
|---|---|---|
| 1 | HPF/LPF, eight EQ bands with shapes/slopes/console voicing/per-band dynamics, response curve, utility (input, mono, width, output); params, surface, VST3, tests | Implemented |
| 2a | SuperComp circuit compressor (10 models, 5 mapped to the strip's types), sidechain filter, lookahead with fixed PDC reporting | Implemented |
| 2b | Swap the EQ core to the newer `dyneq-band` iteration (`DynamicBand`, `Svf`, `MatchedBiquad`) | Implemented |
| 2c | Saturator (`dyneq::OversampledSaturator`), chain order | Implemented |
| 3 | Factory presets | Implemented |

The `vst-unified` standard layer is dropped: OPK owns the standard layer.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set and ranges | `PluginProcessor.cpp` `makeLayout()` | Re-expressed in `params.json` |
| EQ engine | `C:\Users\Asus\Downloads\Param Eq\dyneq-band\include\dyneq` | Adopted as a pinned copy in `src/dyneq/` (supersedes `shared/fx/DynamicEq.h`) |
| Console voicing | `PluginProcessor::updateDsp()` | Preserved |
| Sample loop | `PluginProcessor::processBlock` | Mirrored |
| Compressor / saturator | `shared/fx/Compressor.h`, `Saturator.h` | Superseded by the SuperComp engine |
| Compressor engine | `C:\Users\Asus\Downloads\SuperComp\src\dsp` | Adopted as a pinned copy in `src/supercomp/` |
| UI | `ui-core/src/panels/StripPanel.tsx` | Surface groups |

The EQ engine is the workspace's own JUCE-free code (reuse before rewrite);
no JUCE code is copied.

## Slice 1 details

- 78 parameters. Band order: HPF, Low, LMF, HMF, High, Band 5-8, LPF.
- Console voicing: Clean (1.0 Q), SSL (1.25 Q), Neve (0.8 Q, +6% gain),
  API (proportional Q, +3% gain).
- Each band runs 1-4 cascaded biquad sections (slope 12-48 dB/oct); cut and
  shelf shapes use Butterworth Q per section.
- Per-band dynamic stage detects the band level and scales the EQ delta,
  bounded by the range parameter.
- The response curve is updated only when parameters change.

## Absorbed modules (2026-12-15)

- **Supa Level** (`src/supalevel/`): the full spectral balancer from
  `plugins/supa-level`, exposed as fifteen `sl_*` parameters. The standalone
  plugin is retired. Its STFT latency joins the reported PDC while enabled and
  the padding ring keeps the output aligned.
- **Vocal Prep extras** (`src/vocal/`): hardware EQ laws (`eq_hw_mode`),
  resonance analyzer + 12-band suppressor (`res_*`), linked vocal rider
  (`ride_*`) with 10 ms lookahead, the Smart policy layer (`smart`) and a second
  SuperComp stage (`comp2_*`). Only `Ids.h` was adapted (`Target` -> `ride_target`).

## Tests

`src/OverlayChannelStripPluginTests.cpp`: deterministic render, finite/audible
output, EQ gain response, console voicing response, extreme values, state
round-trip.
