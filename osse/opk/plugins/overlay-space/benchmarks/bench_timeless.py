"""Black-box benchmark: FabFilter Timeless 3 vs Overlay Delay / Overlay Space.

Run:  python bench_timeless.py
Writes bench_timeless_results.json beside itself and prints a table.
"""

import json
import time
from pathlib import Path

import numpy as np
from pedalboard import load_plugin

SR = 48000
BLOCK = 512
RNG = np.random.default_rng(0xD3A7)

TIMELESS = r"C:\Program Files\Common Files\VST3\FabFilter\FabFilter Timeless 3.vst3"
OVERLAY_DELAY = (r"E:\VST PLUGINS\overlay-vst3-sdk\osse\opk\build\verify-msvc\VST3\Release"
                 r"\Overlay Delay.vst3\Contents\x86_64-win\Overlay Delay.vst3")
# Overlay Delay was retired as a standalone plugin on 2026-12-16; fall back to
# the installed copy so this historical benchmark still runs.
if not Path(OVERLAY_DELAY).exists():
    OVERLAY_DELAY = (r"C:\Users\Asus\AppData\Local\Programs\Common\VST3"
                     r"\Overlay Delay.vst3\Contents\x86_64-win\Overlay Delay.vst3")
OVERLAY_SPACE = (r"E:\VST PLUGINS\overlay-vst3-sdk\osse\opk\build\verify-msvc\VST3\Release"
                 r"\Overlay Space.vst3\Contents\x86_64-win\Overlay Space.vst3")

DELAY_MS = 250.0
FEEDBACK = 50.0


def pink_noise(seconds, channels=2):
    n = int(seconds * SR)
    white = RNG.standard_normal((channels, n)).astype(np.float64)
    out = np.empty_like(white)
    for c in range(channels):
        b0 = b1 = b2 = b3 = b4 = b5 = b6 = 0.0
        for i, w in enumerate(white[c]):
            b0 = 0.99886 * b0 + w * 0.0555179
            b1 = 0.99332 * b1 + w * 0.0750759
            b2 = 0.96900 * b2 + w * 0.1538520
            b3 = 0.86650 * b3 + w * 0.3104856
            b4 = 0.55000 * b4 + w * 0.5329522
            b5 = -0.7616 * b5 - w * 0.0168980
            out[c, i] = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362
            b6 = w * 0.115926
    out /= np.max(np.abs(out))
    return (out * 0.25).astype(np.float32)


def render(plugin, audio):
    return np.asarray(plugin(audio, SR, BLOCK), dtype=np.float64)


def set_params(plugin, config):
    for key, value in config.items():
        setattr(plugin, key, value)


def measure_latency(plugin, mix_keys):
    saved = {key: plugin.parameters[key].raw_value for key in mix_keys}
    for key in mix_keys:
        setattr(plugin, key, 0.0)
    impulse = np.zeros((2, SR // 2), dtype=np.float32)
    impulse[:, 64] = 0.5
    out = np.abs(render(plugin, impulse)[0])
    above = np.flatnonzero(out > 1e-5)
    latency = int(above[0] - 64) if above.size else -1
    for key, raw in saved.items():
        plugin.parameters[key].raw_value = raw
    return latency


def null_check(plugin, mix_keys):
    saved = {key: plugin.parameters[key].raw_value for key in mix_keys}
    for key in mix_keys:
        setattr(plugin, key, 0.0)
    latency = measure_latency(plugin, mix_keys)
    noise = pink_noise(1.0)
    out = render(plugin, noise)
    for key, raw in saved.items():
        plugin.parameters[key].raw_value = raw
    if latency > 0:
        ref = np.zeros_like(noise)
        ref[:, latency:] = noise[:, :-latency]
    else:
        ref = noise
    error = out - ref
    return {
        "latency": latency,
        "max_error": float(np.max(np.abs(error))),
        "snr_db": float(10.0 * np.log10(max(np.sum(ref ** 2), 1e-30) /
                                      max(np.sum(error ** 2), 1e-30))),
    }


def cpu_duel(configs, audio, rounds=7):
    seconds = audio.shape[1] / SR
    samples = {name: [] for name, _ in configs}
    for _, plugin in configs:
        plugin(audio, SR, BLOCK)
    for round_index in range(rounds):
        order = configs if round_index % 2 == 0 else list(reversed(configs))
        for name, plugin in order:
            start = time.perf_counter()
            plugin(audio, SR, BLOCK)
            samples[name].append(time.perf_counter() - start)
    baseline = float(np.median(samples[configs[0][0]]))
    out = {}
    for name, _ in configs:
        median = float(np.median(samples[name]))
        out[name] = {
            "median_wall_s": median,
            "cpu_percent": 100.0 * median / seconds,
            "rt_factor": seconds / median,
            "vs_first": median / baseline,
        }
    return out


def echo_peaks(ir, delay_samples, threshold=1e-4):
    mono = np.abs(ir.mean(axis=0))
    window = max(16, int(delay_samples * 0.5))
    peaks = []
    i = 0
    while i < mono.size:
        if mono[i] < threshold:
            i += 1
            continue
        end = min(mono.size, i + window)
        j = i + int(np.argmax(mono[i:end]))
        if mono[j] < threshold:
            i = end
            continue
        peaks.append((j, float(mono[j])))
        i = j + window
    return peaks


def spectral_centroid(segment):
    spec = np.abs(np.fft.rfft(segment * np.hanning(segment.size))) ** 2
    freqs = np.fft.rfftfreq(segment.size, 1.0 / SR)
    total = spec.sum() + 1e-30
    return float((freqs * spec).sum() / total)


def describe(name, plugin, config, mix_keys):
    set_params(plugin, config)

    # Impulse first: a preceding noise render leaves feedback residue in the
    # delay line that would contaminate the tail measurement.
    impulse = np.zeros((2, 6 * SR), dtype=np.float32)
    impulse[:, 0] = 0.5
    ir = render(plugin, impulse)

    null = null_check(plugin, mix_keys)
    set_params(plugin, config)
    delay_samples = DELAY_MS * 0.001 * SR
    peaks = echo_peaks(ir, delay_samples)

    # Skip the direct sound (the first peak sits at the input) and fit the
    # echo decay in dB per repeat.
    echoes = peaks[1:] if peaks and peaks[0][0] < delay_samples * 0.5 else peaks
    levels_db = [20.0 * np.log10(max(level, 1e-12)) for _, level in echoes[:12]]
    slope_db = float(np.polyfit(np.arange(len(levels_db)), levels_db, 1)[0]) if len(levels_db) > 2 else float("nan")

    centroids = []
    period = max(64, int(delay_samples))
    for position, level in echoes[:5]:
        # Below -50 dBFS the period is mostly noise.
        if 20.0 * np.log10(max(level, 1e-12)) < -50.0:
            break
        start = max(0, position - period // 4)
        segment = ir[0, start:start + period]
        if segment.size == period:
            centroids.append(spectral_centroid(segment))

    return {
        "name": name,
        "params": len(plugin.parameters),
        "null": null,
        "echo_times_ms": [round(position / SR * 1000.0, 1) for position, _ in echoes[:8]],
        "echo_levels_db": [round(v, 1) for v in levels_db[:8]],
        "decay_db_per_echo": round(slope_db, 2),
        "implied_feedback": round(float(10.0 ** (slope_db / 20.0)), 3) if np.isfinite(slope_db) else None,
        "centroids_hz": [round(c) for c in centroids],
        "echo_count_above_1e4": int(np.sum(np.array([lvl for _, lvl in echoes]) > 1e-4)),
    }


def main():
    results = []

    timeless = load_plugin(TIMELESS)
    results.append(describe(
        "Timeless 3 (Tape, filters/drive off)",
        timeless,
        {
            "mix": 100.0,
            "delay_sync": "Free",
            "delay_time": DELAY_MS,
            "feedback": FEEDBACK,
            "filter_1_enabled": False,
            "filter_2_enabled": False,
            "filter_3_enabled": False,
            "filter_4_enabled": False,
            "drive_enabled": False,
            "diffuse_enabled": False,
            "dynamics_enabled": False,
        },
        ("mix",),
    ))

    overlay = load_plugin(OVERLAY_DELAY)
    overlay_config = {
        "sync": False,
        "time_ms": DELAY_MS,
        "feedback": FEEDBACK * 0.01,
        "mix": 1.0,
        "mode": "Digital",
        "low_cut_hz": 20.0,
        "high_cut_hz": 20000.0,
        "drive_db": 0.0,
        "age": 0.0,
        "mod_depth": 0.0,
        "diffusion": 0.0,
        "duck": 0.0,
        "width": 1.0,
        "output_db": 0.0,
        "input_db": 0.0,
    }
    results.append(describe("Overlay Delay (Digital, clean)", overlay, overlay_config, ("mix",)))

    overlay_tape = load_plugin(OVERLAY_DELAY)
    results.append(describe("Overlay Delay (Tape, age 40)", overlay_tape,
                            {**overlay_config, "mode": "Tape", "age": 0.4}, ("mix",)))

    space = load_plugin(OVERLAY_SPACE)
    space_config = {
        "reverb_mix": 0.0,
        "delay_sync": False,
        "delay_time_ms": DELAY_MS,
        "delay_feedback": FEEDBACK * 0.01,
        "delay_mix": 1.0,
        "delay_mode": "Digital",
        "delay_low_cut_hz": 20.0,
        "delay_high_cut_hz": 20000.0,
        "delay_drive_db": 0.0,
        "delay_age": 0.0,
        "delay_mod_depth": 0.0,
        "delay_diffusion": 0.0,
        "delay_duck": 0.0,
        "delay_width": 1.0,
        "delay_output_db": 0.0,
        "delay_input_db": 0.0,
    }
    results.append(describe("Space delay (Digital, clean)", space, space_config,
                            ("reverb_mix", "delay_mix")))

    duel = cpu_duel(
        [
            ("Timeless 3", timeless),
            ("Overlay Delay", overlay),
            ("Overlay Space (delay)", space),
        ],
        pink_noise(4.0),
    )

    out = Path(__file__).with_name("bench_timeless_results.json")
    out.write_text(json.dumps({"plugins": results, "cpu_duel": duel}, indent=2),
                   encoding="utf-8")

    header = (f"{'plugin':36s} {'params':>6s} {'lat':>4s} {'null':>7s} {'1st echo':>8s} "
              f"{'dB/echo':>8s} {'fb':>5s} {'centroid':>16s}")
    print(header)
    print("-" * len(header))
    for r in results:
        first = r["echo_times_ms"][0] if r["echo_times_ms"] else float("nan")
        centroid = "/".join(str(c) for c in r["centroids_hz"])
        print(f"{r['name']:36s} {r['params']:6d} {r['null']['latency']:4d} "
              f"{r['null']['snr_db']:7.1f} {first:8.1f} {r['decay_db_per_echo']:8.2f} "
              f"{(r['implied_feedback'] or 0):5.2f} {centroid:>16s}")
    print("\nCPU duel (interleaved, median of 7 rounds):")
    for name, row in duel.items():
        print(f"  {name:28s} {row['cpu_percent']:6.1f}% CPU  {row['rt_factor']:6.1f}x RT  "
              f"{row['vs_first']:5.2f}x Timeless")
    print(f"\nwrote {out}")


if __name__ == "__main__":
    main()
