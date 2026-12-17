# Real microphone spectra

Measured with real multi-mic recordings to check the modeled mic profiles in
`MicModel.cpp`.

## Dataset

- Kaggle: [`victorazzam/microphone-fingerprinting`](https://www.kaggle.com/datasets/victorazzam/microphone-fingerprinting),
  GPL-2.0, from the master's thesis at
  [`github.com/victorazzam/mic`](https://github.com/victorazzam/mic).
- Five microphones recorded the same loudspeaker source through a TASCAM
  Model 12, in two sessions: **Shure SM7B**, **t.bone MB 7 Beta**,
  **2 x Neumann KM 184**, **RODE NT1-A**.
- The recordings are of a swept sine, a music track and two LibriVox readings,
  so the average spectrum is driven by the shared source and room.

## Pipeline

`mic-analysis.py` runs on Kaggle as the kernel
`djoochie/vocalprep-mic-analysis` (the 5 GB WAVs never come down locally):

1. read 90 seconds per file with `soundfile` (seek only, no full load);
2. average 8192-point Hann periodograms into 1/3-octave bands (62.5 Hz - 16 kHz);
3. normalise every microphone at 1 kHz.

`summary.md` and `mic-spectra.json` are the kernel output. `fit-mic-profiles.py`
and `compare-mic-profiles.py` are the local analysis scripts.

## What the data supports

- **Method check**: the two KM 184 units of the same model track each other
  within about 1 dB up to 8 kHz, so the measurement pipeline is stable.
- **Relative differences are real**: e.g. SM7B is about 4 dB down at 62 Hz
  against the five-mic mean and about 3-4 dB up around 10 kHz; the NT1-A is
  about 6 dB down at 10 kHz.

## What it does not support

- Absolute microphone response. The source, loudspeaker and room are unknown
  and common to all five mics, so only differences survive the mean.
- Retuning our profiles. Correlating our modeled curves against these
  relative curves gives weak, ambiguous matches (best Pearson 0.13-0.75 over
  100 Hz-14 kHz), and a 19-parameter band fit reaches sub-dB residuals only by
  overfitting (Q pinned at its bounds). No profile was changed.

To calibrate the profiles properly we need paired recordings with a known-flat
source or a measurement microphone reference, such as an Audio Test Kitchen
style dataset.
