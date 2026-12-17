"""Fit VocalPrep mic profiles (hpf + 6 biquad bands) to the real measured curves."""
import json
import math

import numpy as np
from scipy.optimize import least_squares

SR = 48000.0
data = json.load(open(r'C:\Users\Asus\AppData\Local\Temp\opencode\kaggle-mic-output3\mic-spectra.json'))
bands = np.array(data['bands_hz'])
curves = data['relative_to_mean_db']
# Average the two KM 184 units; they should be nearly identical.
curves['KM184'] = ((np.array(curves['KM184 A']) + np.array(curves['KM184 B'])) / 2).tolist()
for key in ['KM184 A', 'KM184 B']:
    del curves[key]


def biquad(kind, f0, q, gain_db, sr=SR):
    A = 10 ** (gain_db / 40.0)
    w0 = 2 * math.pi * min(f0, sr * 0.49) / sr
    cw, sw = math.cos(w0), math.sin(w0)
    alpha = sw / (2 * max(q, 0.05))
    if kind == 'peak':
        b0, b1, b2 = 1 + alpha * A, -2 * cw, 1 - alpha * A
        a0, a1, a2 = 1 + alpha / A, -2 * cw, 1 - alpha / A
    elif kind == 'lowShelf':
        s = 2 * math.sqrt(A) * alpha
        b0, b1, b2 = A * ((A + 1) - (A - 1) * cw + s), 2 * A * ((A - 1) - (A + 1) * cw), A * ((A + 1) - (A - 1) * cw - s)
        a0, a1, a2 = (A + 1) + (A - 1) * cw + s, -2 * ((A - 1) + (A + 1) * cw), (A + 1) + (A - 1) * cw - s
    elif kind == 'highShelf':
        s = 2 * math.sqrt(A) * alpha
        b0, b1, b2 = A * ((A + 1) + (A - 1) * cw + s), -2 * A * ((A - 1) + (A + 1) * cw), A * ((A + 1) + (A - 1) * cw - s)
        a0, a1, a2 = (A + 1) - (A - 1) * cw + s, 2 * ((A - 1) - (A + 1) * cw), (A + 1) - (A - 1) * cw - s
    else:  # highpass
        b0, b1, b2 = (1 + cw) / 2, -(1 + cw), (1 + cw) / 2
        a0, a1, a2 = 1 + alpha, -2 * cw, 1 - alpha
    return np.array([b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0])


def mag_db(coeffs, hz):
    w = 2 * math.pi * min(hz, SR * 0.499) / SR
    z1 = np.exp(-1j * w)
    z2 = z1 * z1
    b0, b1, b2, a1, a2 = coeffs
    num = b0 + b1 * z1 + b2 * z2
    den = 1 + a1 * z1 + a2 * z2
    return 20 * np.log10(max(abs(num / den), 1e-9))


KINDS = ['lowShelf', 'peak', 'peak', 'peak', 'peak', 'highShelf']


def curve_from(params, freqs):
    hpf, *rest = params
    out = np.array([mag_db(biquad('highpass', hpf, 0.707, 0.0), f) for f in freqs])
    for i, kind in enumerate(KINDS):
        f0, gain, q = rest[i * 3:i * 3 + 3]
        out += np.array([mag_db(biquad(kind, f0, q, gain), f) for f in freqs])
    return out


mask = (bands >= 80) & (bands <= 16000)
target_freqs = bands[mask]

for mic, curve in curves.items():
    target = np.array(curve)[mask]
    x0 = [80.0]
    lower = [20.0]
    upper = [300.0]
    for i, kind in enumerate(KINDS):
        x0 += [1000.0, 0.0, 0.7]
        lower += [40.0, -18.0, 0.3]
        upper += [18000.0, 18.0, 8.0]
    res = least_squares(lambda p: curve_from(p, target_freqs) - target, x0,
                        bounds=(lower, upper), max_nfev=4000, xtol=1e-12, ftol=1e-12)
    err = curve_from(res.x, target_freqs) - target
    print(f'\n{mic}: rms {np.sqrt(np.mean(err**2)):.2f} dB, max {np.max(np.abs(err)):.2f} dB, hpf {res.x[0]:.1f}')
    for i, kind in enumerate(KINDS):
        f0, gain, q = res.x[1 + i * 3:4 + i * 3]
        print(f'  {kind}: {f0:.1f} Hz {gain:+.1f} dB Q {q:.2f}')
