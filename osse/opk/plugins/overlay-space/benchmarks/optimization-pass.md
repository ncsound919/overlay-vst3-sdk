# Overlay Space optimization + smoothing pass

Measured A/B against the pre-pass Overlay Space binary (same machine, same
session), via the pedalboard render path used by the other benchmarks:
48 kHz stereo, 512-sample buffer, 4 s pink-noise render, interleaved plugin
order, median of 11 rounds. A ratio below 1.0 means the new build is faster.

## Results

| Configuration | Ratio (new / baseline) | CPU saved |
|---|---:|---:|
| Default | 0.994 | ~1 % |
| Reverb character Dirty | 1.018 | noise |
| Delay style Telephone | 1.008 | noise |
| Mod matrix active | 1.013 | noise |
| Convolution | 1.040 | noise |
| Reverb mod depth 0 | 1.044 | noise |
| **Reverb mix 0** | **0.385** | **61.5 %** |
| **Reverb mix 0 + Telephone** | **0.488** | **51.2 %** |

Ratios within about ±5 % are measurement noise. The real win is the idle path:
delay-only use no longer pays for the reverb.

## Changes

1. **Reverb idle fast path (FDN).** When the reverb mix is 0 (and freeze is off)
   the Nexus engine is not run at all; the dry signal still gets the output
   gain and meters. Re-entering the mix resets the FDN tail instead of replaying
   stale audio. This is the 61 % saving above.
2. **Inactive-path gating.** The convolution path no longer computes the
   modulation LFO or reads the mod delay when the modulation depth is zero; the
   character saturation/absorption stage is skipped when the selected character
   profile is neutral; the delay's style stage is skipped in Clean with neutral
   tweaks; the mod matrix skips LFO evaluation when no slot is active.
3. **Block-rate smoothing (delay).** Feedback, mix, width, low/high cut and
   diffusion now move through a ~20 ms one-pole before reaching the echo loop,
   so automation and preset changes no longer step at block boundaries. The
   stage configuration reads the smoothed values, and the smoothed state snaps
   to the parameter values in prepare/reset.

## Not changed

- The convolution path is not idled at mix 0: without a reset API on the
  convolution engine, re-entry would replay a stale tail. The FDN (the default)
  covers the common case.
- The Nexus engine's own internal structure was left alone; the measured CPU is
  already ~0.67x FabFilter Pro-R at matched decay.

## Verification

- Overlay Space suite: 8 cases / 32 assertions, pass.
- VST3 SDK validator: 47/47.
- pluginval 2.0.0 strictness 10: SUCCESS.
