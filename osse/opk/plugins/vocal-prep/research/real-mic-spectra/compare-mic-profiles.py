"""Compare the 20 modeled VocalPrep mic profiles with the real measured spectra."""
import json
import math
import re

import numpy as np

SR = 48000.0
SRC = r'E:\VST PLUGINS\overlay-vst3-sdk\osse\opk\plugins\vocal-prep\src\dsp\Modeling\MicModel.cpp'
text = open(SRC, encoding='utf-8').read()

profiles = {}
for line in text.splitlines():
    name = re.search(r'p\[(\d+)\]\.name = "([^"]+)"', line)
    if name:
        profiles[int(name.group(1))] = {'name': name.group(2), 'hpf': 20.0, 'bands': []}
        continue
    hpf = re.search(r'p\[(\d+)\]\.hpfHz = ([\d.]+)f', line)
    if hpf:
        profiles[int(hpf.group(1))]['hpf'] = float(hpf.group(2))
        continue
    band = re.search(r'p\[(\d+)\]\.bands\[(\d+)\] = \{ MicModel::Band::Type::(\w+), ([\d.]+)f, (-?[\d.]+)f, ([\d.]+)f \}', line)
    if band:
        profiles[int(band.group(1))]['bands'].append(
            (band.group(3), float(band.group(4)), float(band.group(5)), float(band.group(6))))

data = json.load(open(r'C:\Users\Asus\AppData\Local\Temp\opencode\kaggle-mic-output3\mic-spectra.json'))
bands = np.array(data['bands_hz'])
measured = data['relative_to_mean_db']
measured['KM184'] = ((np.array(measured['KM184 A']) + np.array(measured['KM184 B'])) / 2).tolist()
for key in ['KM184 A', 'KM184 B']:
    del measured[key]


def biquad(kind, f0, q, gain_db):
    A = 10 ** (gain_db / 40.0)
    w0 = 2 * math.pi * min(f0, SR * 0.49) / SR
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2 * max(q, 0.05))
    if kind == 'peaking':
        b0, b1, b2 = 1 + alpha * A, -2 * cw, 1 - alpha * A
        a0, a1, a2 = 1 + alpha / A, -2 * cw, 1 - alpha / A
    elif kind == 'shelfLow':
        s = 2 * math.sqrt(A) * alpha
        b0, b1, b2 = A * ((A + 1) - (A - 1) * cw + s), 2 * A * ((A - 1) - (A + 1) * cw), A * ((A + 1) - (A - 1) * cw - s)
        a0, a1, a2 = (A + 1) + (A - 1) * cw + s, -2 * ((A - 1) + (A + 1) * cw), (A + 1) + (A - 1) * cw - s
    elif kind == 'shelfHigh':
        s = 2 * math.sqrt(A) * alpha
        b0, b1, b2 = A * ((A + 1) + (A - 1) * cw + s), -2 * A * ((A - 1) + (A + 1) * cw), A * ((A + 1) + (A - 1) * cw - s)
        a0, a1, a2 = (A + 1) - (A - 1) * cw + s, 2 * ((A - 1) - (A + 1) * cw), (A + 1) - (A - 1) * cw - s
    else:  # highpass
        b0, b1, b2 = (1 + cw) / 2, -(1 + cw), (1 + cw) / 2
        a0, a1, a2 = 1 + alpha, -2 * cw, 1 - alpha
    return np.array([b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0])


def mag_db(c, hz):
    w = 2 * math.pi * min(hz, SR * 0.499) / SR
    z1 = np.exp(-1j * w)
    z2 = z1 * z1
    b0, b1, b2, a1, a2 = c
    return 20 * np.log10(max(abs((b0 + b1 * z1 + b2 * z2) / (1 + a1 * z1 + a2 * z2)), 1e-9))


def profile_curve(profile, freqs):
    out = np.array([mag_db(biquad('hpf', profile['hpf'], 0.707, 0.0), f) for f in freqs])
    for kind, f0, gain, q in profile['bands']:
        out += np.array([mag_db(biquad(kind, f0, q, gain), f) for f in freqs])
    return out


mask = (bands >= 100) & (bands <= 14000)
freqs = bands[mask]
print(f'{"profile":20s} {"closest measured":18s} {"corr":>6s} {"rms":>6s}')
for index in sorted(profiles):
    profile = profiles[index]
    curve = profile_curve(profile, freqs)
    curve -= curve[np.argmin(np.abs(freqs - 1000))]
    best = None
    for mic, target in measured.items():
        t = np.array(target)[mask]
        corr = float(np.corrcoef(curve, t)[0, 1])
        rms = float(np.sqrt(np.mean((curve - t) ** 2)))
        if best is None or corr > best[1]:
            best = (mic, corr, rms)
    print(f'{profile["name"]:20s} {best[0]:18s} {best[1]:+6.2f} {best[2]:6.2f}')
