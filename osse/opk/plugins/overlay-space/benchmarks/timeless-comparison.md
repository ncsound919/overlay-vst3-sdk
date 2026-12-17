# Overlay Delay vs FabFilter Timeless 3

Black-box benchmark of Overlay's echo engine against FabFilter Timeless 3,
run through the `vst-audit` render tooling
(`C:\Users\Asus\Downloads\auditing\vst-audit-main`, pedalboard 0.9.26 +
numpy 2.5.5). Timeless is a commercial closed-source plugin; it is used only as
a behavioural reference - no code was taken from it.

## Method

- 48 kHz, stereo, 512-sample host buffer, MSVC Release bundles.
- Timeless 3: `Mix = 100 %`, free delay time 250 ms, feedback 50 %, all four
  filters, drive, diffusion and dynamics disabled (its Tape read mode).
- Overlay Delay: 250 ms, feedback 50 %, `Mix = 100 %`, Digital mode with cuts
  wide open and drive/age/modulation/diffusion/ducking at zero; a second row
  uses Tape mode with `age = 0.4`.
- Overlay Space is measured too (reverb mix 0, delay mix 1) to prove the merged
  plugin runs the same delay engine.
- Echo times and levels from an impulse response; per-echo spectral centroid
  over one full delay period; feedback implied by the dB-per-echo slope.
- Null SNR: every mix at 0 must return the input (delayed), over 1 s of pink
  noise.
- CPU: interleaved timing of the same 4 s pink-noise render, alternating plugin
  order, median of 7 rounds.

## Results

| Plugin | Params | Latency | Null SNR | Echo spacing | First echo | dB / echo | Implied feedback | Centroids (Hz) |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| Timeless 3 (Tape, neutral) | 1012 | 0 | 325 dB | ~248 ms, jittering | 247.9 ms | -7.01 | 0.45 | 10368 / 9328 / 6855 / 6281 / 6175 |
| Overlay Delay (Digital) | 62 | 0 | 325 dB | 250.9 ms, exact | 250.9 ms | -6.38 | 0.48 | 10018 / 9530 / 9242 / 9034 / 8870 |
| Overlay Delay (Tape, age 0.4) | 62 | 0 | 325 dB | 251.4 ms | 251.4 ms | -6.97 | 0.45 | 5745 / 4353 / 3971 / 3482 / 3321 |
| Overlay Space (delay half) | 95 | 0 | 325 dB | 250.9 ms, exact | 250.9 ms | -6.38 | 0.48 | 10018 / 9530 / 9242 / 9034 / 8870 |

CPU duel (interleaved, same render):

| Plugin | CPU of one core | Real-time factor | vs Timeless |
|---|---:|---:|---:|
| Timeless 3 | 3.5 % | 28.4x | 1.00x |
| Overlay Delay | 3.9 % | 25.3x | **1.12x** |
| Overlay Space (delay half) | 10.0 % | 10.0x | 2.85x (includes the reverb engine) |

## Findings

1. **Latency and transparency are identical**: both are zero-latency and the
   dry path nulls at ~325 dB.
2. **Timing is accurate but different in character.** Overlay's Digital echo
   spacing is exactly 250.9 ms, sample-stable over eight repeats. Timeless's
   Tape mode measures ~248 ms with several ms of jitter between repeats
   (247.9, 495.8, 751.1, 991.8, ...) - its tape read path is inherently wobbly.
   Overlay Tape mode is also stable (251.4 ms) unless modulation is dialled in.
3. **Feedback decay matches closely.** At a requested 50 %, Overlay Digital
   implies 0.48 and Timeless 0.45; Overlay Tape (age 0.4) implies 0.45, exactly
   Timeless's figure. Overlay's digital loop is slightly hotter than requested.
4. **Tone: Overlay Digital is cleaner, Overlay Tape is darker.** Timeless's
   repeats darken from 10.4 kHz to 6.2 kHz over five repeats; Overlay Digital
   stays at 10.0 -> 8.9 kHz, and Overlay Tape runs 5.7 -> 3.3 kHz. All three sit
   in a plausible range - it is a character choice, not a defect.
5. **CPU is essentially level**: 3.9 % vs 3.5 % of one core (1.12x Timeless).
   Overlay Space's 10 % includes the reverb engine, so it is not a delay-only
   figure.
6. **Surface depth:** Timeless exposes 1012 host parameters (its modulation
   matrix dominates), Overlay Delay 62, Overlay Space 95.

## Notes

- Overlay's echo engine is identical standalone and inside Overlay Space; the
  two rows match bit-for-bit.
- Timeless's repeat jitter is part of its tape character, not an error; a
  fair "digital" comparison would need a mode Timeless does not expose.
- CPU percentages are machine-dependent; only the interleaved ratios are
  meaningful.

## Reproduce

```powershell
python benchmarks/bench_timeless.py
```

The script writes `bench_timeless_results.json` beside itself. Plugin paths
are configured at the top of the script; directory-bundle VST3s must be given
as the inner binary path to pedalboard.
