"""Measure real multi-mic recordings and summarise each microphone's colour.

Dataset: victorazzam/microphone-fingerprinting
Five microphones recorded the same loudspeaker source through a TASCAM
Model 12, in two sessions. The notebook that ships with the dataset lists
the microphones as SM7B, t.bone MB 7 Beta, two Neumann KM 184 and NT1-A.
Only short windows are read, so the multi-GB WAVs never have to fit in RAM.
"""

import json
import os

import numpy as np
import soundfile as sf

DATA = '/kaggle/input/datasets/victorazzam/microphone-fingerprinting'
OUT = '/kaggle/working'

MIC_NAMES = ['SM7B', 't.bone MB7 Beta', 'KM184 A', 'KM184 B', 'NT1-A']
CENTERS = 1000.0 * 2.0 ** (np.arange(-12, 13) / 3.0)  # 1/3 octave, 62.5 Hz .. 16 kHz
WINDOW = 8192
SECONDS = 90


def band_spectrum(mono, sample_rate):
    window = np.hanning(WINDOW)
    acc = np.zeros(WINDOW // 2 + 1)
    count = 0
    for start in range(0, len(mono) - WINDOW, WINDOW):
        frame = mono[start:start + WINDOW]
        if np.max(np.abs(frame)) < 1.0e-4:
            continue
        acc += np.abs(np.fft.rfft(frame * window)) ** 2
        count += 1
    if count == 0:
        return None
    acc /= count
    freqs = np.fft.rfftfreq(WINDOW, 1.0 / sample_rate)
    out = []
    for centre in CENTERS:
        mask = (freqs >= centre / 2.0 ** (1 / 6)) & (freqs < centre * 2.0 ** (1 / 6))
        out.append(10.0 * np.log10(max(acc[mask].mean(), 1.0e-20)))
    return np.array(out)


def main():
    if not os.path.exists(DATA):
        print('input root:', os.listdir('/kaggle/input'))
        for root, dirs, files in os.walk('/kaggle/input'):
            print('walk:', root, dirs[:6], files[:6])
            if root != '/kaggle/input':
                break
        raise SystemExit(f'dataset not mounted at {DATA}')

    per_mic = {}
    for session in sorted(os.listdir(DATA)):
        folder = os.path.join(DATA, session)
        if not os.path.isdir(folder):
            continue
        for index, mic in enumerate(MIC_NAMES, start=1):
            path = os.path.join(folder, f'mic-{index}.wav')
            if not os.path.exists(path):
                continue
            info = sf.info(path)
            start = int(info.frames * 0.3)
            frames = min(int(SECONDS * info.samplerate), info.frames - start)
            audio, rate = sf.read(path, start=start, frames=frames, dtype='float32', always_2d=False)
            if audio.ndim > 1:
                audio = audio.mean(axis=1)
            spectrum = band_spectrum(audio, rate)
            if spectrum is not None:
                per_mic.setdefault(mic, []).append(spectrum)
            print(f'{session}/mic-{index} {mic}: {rate} Hz, {len(audio)} samples', flush=True)

    if not per_mic:
        raise SystemExit('no recordings read')

    centre_index = int(np.argmin(np.abs(CENTERS - 1000.0)))
    curves = {}
    for mic, spectra in per_mic.items():
        curve = np.mean(spectra, axis=0)
        curve -= curve[centre_index]
        curves[mic] = curve

    stack = np.stack(list(curves.values()))
    average = stack.mean(axis=0)
    relative = {mic: (curve - average).tolist() for mic, curve in curves.items()}

    payload = {
        'bands_hz': CENTERS.tolist(),
        'absolute_db_at_1k': {mic: curve.tolist() for mic, curve in curves.items()},
        'relative_to_mean_db': relative,
        'sessions': {mic: len(sp) for mic, sp in per_mic.items()},
    }
    with open(os.path.join(OUT, 'mic-spectra.json'), 'w', encoding='utf-8') as handle:
        json.dump(payload, handle, indent=2)

    lines = ['# Real microphone spectra', '', '1/3-octave average, normalised at 1 kHz.', '',
             '| Hz | ' + ' | '.join(curves) + ' |',
             '|---:|' + '---:|' * len(curves)]
    for i, centre in enumerate(CENTERS):
        lines.append('| ' + f'{centre:.0f}' + ' | ' + ' | '.join(
            f'{curves[mic][i]:.1f}' for mic in curves) + ' |')
    lines += ['', '## Relative to the five-mic mean', '']
    for mic in curves:
        worst = np.argmax(np.abs(np.array(relative[mic])))
        lines.append(f'- {mic}: biggest deviation {relative[mic][worst]:+.1f} dB at {CENTERS[worst]:.0f} Hz')
    with open(os.path.join(OUT, 'summary.md'), 'w', encoding='utf-8') as handle:
        handle.write('\n'.join(lines) + '\n')
    print('\n'.join(lines))


if __name__ == '__main__':
    main()
