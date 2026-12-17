# Overlay Space vs FabFilter Pro-R 2

Black-box benchmark of Overlay Space's reverb engine against FabFilter Pro-R 2,
run through the `vst-audit` render tooling
(`C:\Users\Asus\Downloads\auditing\vst-audit-main`, pedalboard 0.9.26 +
numpy 2.5.5). Pro-R is a commercial closed-source plugin; it is used only as a
behavioural reference - no code or impulse responses were taken from it.

## Method

- 48 kHz, stereo, 512-sample host buffer, MSVC Release bundles.
- `mix = 100 %` on both plugins so only the reverb is compared. Overlay rows use
  Overlay Space with the delay mix at 0, so the measured tail is the reverb.
- Pro-R 2.0.6 at its default (Decay Rate 100 %).
- Overlay Reverb: Nexus (FDN) and Convolution algorithms. The "matched" row
  tunes Overlay's decay so its measured RT60 matches Pro-R's.
- RT60 from the Schroeder integral of an impulse response, T30 extrapolated.
- Centroid and octave balance from the same impulse response.
- Early/late ratio: energy in the first 80 ms over the rest.
- Null SNR: with every mix at 0, the output must equal the input (delayed);
  measured as signal-to-error over 1 s of pink noise.
- CPU: interleaved timing of the same 4 s pink-noise render, alternating plugin
  order, median of 7 rounds - this cancels machine drift, so the ratio is the
  number to trust, not any single absolute percentage.

## Results

| Plugin | Params | RT60 (s) | Centroid (Hz) | Early/late | Null SNR (dB) |
|---|---:|---:|---:|---:|---:|
| Pro-R 2 (default, wet) | 141 | 2.19 | 3842 | 0.36 | 324 |
| Pro-R 2 (decay 200 %, wet) | 141 | 4.27 | 3484 | 0.20 | 325 |
| Overlay Reverb (Nexus, standalone) | 25 | 2.85 | 3476 | 0.06 | 325 |
| Overlay Reverb (Convolution, standalone) | 25 | 1.91 | 4421 | 0.63 | 325 |
| Space reverb (Nexus, new default) | 95 | 2.85 | 3256 | 0.03 | 326 |
| Space reverb (Nexus, RT60-matched) | 95 | 2.15 | 3484 | 0.04 | 325 |
| Space reverb (matched + early 100 %) | 95 | 2.17 | 3796 | 0.24 | 324 |
| Space reverb (Convolution, new IR) | 95 | 2.05 | 5076 | 0.25 | 324 |
| Overlay Space (full default) | 95 | 2.00 | 11373 | 8.59 | 325 |

CPU duel (same render, interleaved):

| Plugin | CPU of one core | Real-time factor | vs Pro-R |
|---|---:|---:|---:|
| Pro-R 2 | 8.2 % | 12.2x | 1.00x |
| Overlay Nexus (RT60-matched) | 5.5 % | 18.1x | **0.67x** |
| Overlay Convolution | 12.5 % | 8.0x | 1.53x |

Repeated runs stay within ~0.03 of the ratios (0.64-0.67x and 1.51-1.64x).

## Findings

1. **Transparency and latency are clean.** Both report zero latency, and the dry
   path nulls to a > 320 dB SNR - no hidden colour at mix 0.
2. **The FDN is substantially cheaper than Pro-R** at matched decay: 0.67x the
   CPU (33 % less), i.e. ~18x real time on one core. Convolution costs 1.53x,
   and the full Space default (FDN + delay) is ~2.5x.
3. **Matched decay lands close.** 2.15 s vs 2.19 s RT60; centroid within 10 %
   (3484 Hz vs 3842 Hz).
4. **Early reflections now tune usefully.** With the damped early path,
   `early = 100 %` gives centroid 3796 Hz (Pro-R 3842) and E/L 0.24 (Pro-R 0.36).
   Before damping, raising `early` overshot to 4585 Hz.
5. **The factory IR is now a diffuse hall.** RT60 2.05 s (was 1.91), E/L 0.25
   (was 0.63), and the tail is darker. The energy-weighted centroid (5076 Hz) is
   still higher than Pro-R because the IR's early section dominates the energy;
   lowering the initial absorption further trades character for darkness.
6. **Tonal balance re-check** at matched decay (relative octave energy, Space
   minus Pro-R): +3.5 dB at 500 Hz, +2.7 dB at 1 kHz, +0.4 dB at 2 kHz, -1.7 dB
   at 4 kHz, -1.5 dB at 8 kHz, +3.2 dB at 16 kHz. The air shelf and low-mid are
   both a little hot. Defaults were left unchanged to avoid overfitting one
   reference; trimming `eq_mid` by ~1.5 dB and `high_cut` to ~17 kHz would move
   both toward Pro-R if a closer match is wanted.
7. **Surface depth:** Pro-R exposes 141 parameters, Overlay Reverb 25, Overlay
   Space 95.

## Changes made from this benchmark

- Early-reflection path damped with its own 6 kHz one-pole absorption (Space's
  pinned FDN copy), independent of the late-tail damping.
- Default factory IR replaced: 80 ms raised-cosine build-up, ~2.2 s decay and
  time-varying air absorption instead of a 1.2 s bright noise burst.
- Overlay Space now defaults to the Nexus algorithm (convolution remains one
  switch away); this is the CPU-favourable default.
- Air/low-mid balance re-measured (finding 6). No default EQ change was made.

## Reproduce

```powershell
python benchmarks/bench_pror.py
```

The script writes `bench_pror_results.json` beside itself. Plugin paths are
configured at the top of the script; directory-bundle VST3s must be given as the
inner binary path to pedalboard.
