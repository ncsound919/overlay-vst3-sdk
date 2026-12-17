# Spec: Overlay Space (split-screen Reverb + Delay)

OPK plugin `plugins/overlay-space`, combining the Overlay Reverb and Overlay
Delay engines into one split-screen plugin.

## Goal

One VST3 with two panels: reverb on the left, delay on the right. The engines
run in series (reverb -> delay) and both keep their original controls, so the
plugin behaves like the two source plugins chained, with one combined surface
and one state chunk.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Reverb engine and shell | `plugins/overlay-reverb/src/OverlayReverbPlugin.h` | Pinned copy in `src/reverb/` |
| Reverb parameter header | `plugins/overlay-reverb/generated/opk_params.generated.h` | Pinned copy; metadata constants renamed `kReverbPlugin*` |
| Delay engine and shell | `plugins/overlay-delay/src/OverlayDelayPlugin.h` | Pinned copy in `src/delay/` |
| Delay parameter header | `plugins/overlay-delay/generated/opk_params.generated.h` | Pinned copy; metadata constants renamed `kDelayPlugin*` |
| Combined parameter set | both `params.json` files | Merged with `rv_` / `dl_` prefixes, 111 parameters |
| UI | both `surface.json` files | Interleaved 6-column groups plus an analysis page |
| Merge tool | own | `plugins/overlay-space/tools/merge-surfaces.ts` |

## Character extensions

Space-only parameters are appended to the pinned engine copies:

- Reverb (`src/reverb`): `character` (Vintage/70s/80s/Modern/Dirty/Lo-Fi colour
  profiles retuning damping, diffusion, modulation, tilt and wet saturation),
  `mod_shape` (Sine/Random/Chorus), and `ir_attack` / `ir_decay` / `ir_balance`
  (Altiverb-style IR shaping applied on the IR worker). The pinned FDN engine
  (`src/reverb/dsp/NexusReverbEngine.h`) adds 6 kHz absorption to the early
  reflections, the default factory IR is a diffuse 1.8 s hall, and the default
  algorithm is Nexus. These came from the Pro-R benchmark in
  `plugins/overlay-space/benchmarks/pror-comparison.md`.
- Delay (`src/delay`): `char_style` (Clean/Studio Tape/Analog/BBD/Digital/Tube/
  Telephone/Dirty, EchoBoy-inspired) plus `tweak1` / `tweak2`, whose meaning is
  style-dependent (drive, tone, bit depth, wow/flutter scaling). A compact
  modulation matrix adds two LFOs (rate + six shapes) and four
  source -> target -> amount slots over Time, Feedback, Low/High Cut, Diffusion
  and Mix; it updates at block rate and is applied to the values the echo loop
  reads.

The copied `opk_params.generated.h` files are hand-extended (the source plugins
do not have these parameters); the merge tool regenerates the combined schema
and split surface from the sources and re-applies the extensions.

No DSP is rewritten. The copies exist so the two engines never share a
generated-parameter namespace or a link-time symbol; each section is compiled in
its own static library.

## Architecture

- `ReverbSection` / `DelaySection` each own one instance of the corresponding
  plugin class behind a pimpl, so the combined header never includes either
  engine header.
- `OverlaySpacePlugin` registers its own merged `ParamRegistry` and
  `MeterRegistry`, builds a route table from each merged ID's prefix to the
  sub-plugin `ParamIndex`, and pushes changed values into the engines.
- Parameters are delivered from the audio thread. The pinned reverb copy makes
  `requestIrRebuild()` lock-free (atomic flag + condition-variable notify), so
  IR-shape automation is safe.
- UI state JSON from both engines is merged; actions are routed by prefix, with
  an un-prefixed fallback (reverb first, then delay).
- State is the merged parameter list plus each engine's own versioned chunk.
  Loading resyncs the merged surface from the engines.

## Performance and smoothing

- The Nexus FDN is skipped when the reverb mix is 0 (tail reset on re-entry),
  measured at 61 % less CPU for delay-only use.
- Inactive character / style / modulation stages are gated out.
- Delay feedback, mix, width, low/high cut and diffusion are smoothed with a
  ~20 ms block-rate one-pole; smoothed state snaps in prepare/reset.
- Details: `plugins/overlay-space/benchmarks/optimization-pass.md`.

## Latency

Reported latency is the sum of both engines' reported latency. Neither engine
currently adds latency to the path (the reverb convolution is zero-latency,
the delay has no lookahead in this configuration).

## Tests

`src/OverlaySpacePluginTests.cpp`, seven Catch2 cases: deterministic render,
finite/audible stereo output, dry passthrough with both mixes at zero, prefixed
parameter routing to each engine, UI-state merge/action routing, extension
controls (reverb character/mod shape, IR shaping, delay style) changing the
render, and state round-trip through both engines.
