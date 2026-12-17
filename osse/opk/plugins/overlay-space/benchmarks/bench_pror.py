"""Black-box benchmark: FabFilter Pro-R 2 vs Overlay Reverb (and Overlay Space).

Run:  python bench_pror.py
Writes bench_pror_results.json next to the script and prints a table.
"""

import json
import time
from pathlib import Path

import numpy as np
from pedalboard import load_plugin

SR = 48000
BLOCK = 512
RNG = np.random.default_rng(0x5EED)

PROR = r"C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-R 2.vst3"
OVERLAY_REVERB = (r"E:\VST PLUGINS\overlay-vst3-sdk\osse\opk\build\verify-msvc\VST3\Release"
                  r"\Overlay Reverb.vst3\Contents\x86_64-win\Overlay Reverb.vst3")
# Overlay Reverb was retired as a standalone plugin on 2026-12-16; fall back to
# the installed copy so this historical benchmark still runs.
if not Path(OVERLAY_REVERB).exists():
    OVERLAY_REVERB = (r"C:\Users\Asus\AppData\Local\Programs\Common\VST3"
                      r"\Overlay Reverb.vst3\Contents\x86_64-win\Overlay Reverb.vst3")
OVERLAY_SPACE = (r"E:\VST PLUGINS\overlay-vst3-sdk\osse\opk\build\verify-msvc\VST3\Release"
                 r"\Overlay Space.vst3\Contents\x86_64-win\Overlay Space.vst3")


def pink_noise(seconds, channels=2):
    n = int(seconds * SR)
    white = RNG.standard_normal((channels, n)).astype(np.float64)
    # Simple pink-ish filter (Paul Kellet) applied per channel.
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


def measure_latency(plugin, mix_keys=("mix",)):
    """Dry-path impulse delay in samples (mix = 0)."""
    for key in mix_keys:
        setattr(plugin, key, 0.0)
    impulse = np.zeros((2, SR // 2), dtype=np.float32)
    impulse[:, 64] = 0.5
    out = np.abs(render(plugin, impulse)[0])
    above = np.flatnonzero(out > 1e-5)
    return int(above[0] - 64) if above.size else -1


def measure_cpu(plugin, audio, repeats=5):
    plugin(audio, SR, BLOCK)  # warm-up / state priming
    times = []
    for _ in range(repeats):
        start = time.perf_counter()
        plugin(audio, SR, BLOCK)
        times.append(time.perf_counter() - start)
    seconds = audio.shape[1] / SR
    median = float(np.median(times))
    return {
        "seconds_audio": seconds,
        "median_wall_s": median,
        "rt_factor": seconds / median,
        "cpu_percent": 100.0 * median / seconds,
    }


def rt60(ir):
    mono = ir.mean(axis=0)
    energy = mono.astype(np.float64) ** 2
    edc = np.cumsum(energy[::-1])[::-1]
    edc_db = 10.0 * np.log10(np.maximum(edc / max(edc[0], 1e-30), 1e-12))
    t = np.arange(edc_db.size) / SR
    i5 = int(np.argmax(edc_db <= -5.0))
    i35 = int(np.argmax(edc_db <= -35.0))
    if i35 <= i5:
        return float("nan")
    return float(2.0 * (t[i35] - t[i5]))


def null_check(plugin, mix_keys=("mix",)):
    """Dry-path transparency: every mix = 0 must return the input (delayed)."""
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


def early_late_ratio(ir, split_s=0.08):
    split = int(split_s * SR)
    early = float(np.sum(ir[:, :split] ** 2))
    late = float(np.sum(ir[:, split:] ** 2))
    return early / max(late, 1e-30)


def octave_bands(ir):
    mono = ir.mean(axis=0).astype(np.float64)
    spec = np.abs(np.fft.rfft(mono)) ** 2
    freqs = np.fft.rfftfreq(mono.size, 1.0 / SR)
    centres = [63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000]
    bands = {}
    total = spec.sum() + 1e-30
    for fc in centres:
        lo, hi = fc / np.sqrt(2.0), fc * np.sqrt(2.0)
        mask = (freqs >= lo) & (freqs < hi)
        bands[str(fc)] = float(10.0 * np.log10(max(spec[mask].sum() / total, 1e-12)))
    centroid = float(np.sum(freqs * spec) / total)
    return bands, centroid


def stereo_stats(ir):
    l, r = ir[0], ir[1]
    mid = (l + r) * 0.5
    side = (l - r) * 0.5
    corr = float(np.corrcoef(l, r)[0, 1]) if np.std(l) > 0 and np.std(r) > 0 else float("nan")
    side_ratio = float(np.sum(side ** 2) / max(np.sum(mid ** 2), 1e-30))
    return corr, side_ratio


def cpu_duel(configs, audio, rounds=7):
    """Interleaved timing: alternates plugin order so slow drift cancels."""
    seconds = audio.shape[1] / SR
    samples = {name: [] for name, _ in configs}
    for _, plugin in configs:
        plugin(audio, SR, BLOCK)  # warm up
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


def describe(name, plugin, config, mix_keys=("mix",)):
    for key, value in config.items():
        setattr(plugin, key, value)

    null = null_check(plugin, mix_keys)
    latency = null["latency"]
    for key, value in config.items():
        setattr(plugin, key, value)

    noise = pink_noise(4.0)
    cpu = measure_cpu(plugin, noise)

    impulse = np.zeros((2, 12 * SR), dtype=np.float32)
    impulse[:, 0] = 0.5
    ir = render(plugin, impulse)

    bands, centroid = octave_bands(ir)
    corr, side_ratio = stereo_stats(ir)
    return {
        "name": name,
        "params": len(plugin.parameters),
        "latency_samples": latency,
        "null": null,
        "rt60_s": rt60(ir),
        "cpu": cpu,
        "centroid_hz": centroid,
        "octave_db": bands,
        "correlation": corr,
        "side_to_mid": side_ratio,
        "early_late": early_late_ratio(ir),
        "peak": float(np.max(np.abs(ir))),
        "finite": bool(np.all(np.isfinite(ir))),
    }


def set_decay(plugin, seconds, name="decay_s"):
    """Decay is a discrete parameter: pick the closest legal value."""
    param = plugin.parameters[name]
    options = [float(v.split()[0]) for v in param.valid_values]
    best = min(range(len(options)), key=lambda i: abs(options[i] - seconds))
    setattr(plugin, name, param.valid_values[best])
    return options[best]


def match_decay(plugin, target_rt60, name="decay_s"):
    """Find the decay value whose measured RT60 is closest to target."""
    best = (None, float("inf"))
    impulse = np.zeros((2, 12 * SR), dtype=np.float32)
    impulse[:, 0] = 0.5
    for decay in np.linspace(1.2, 4.0, 15):
        set_decay(plugin, float(decay), name)
        measured = rt60(render(plugin, impulse))
        if abs(measured - target_rt60) < abs(best[1] - target_rt60):
            best = (float(decay), measured)
    set_decay(plugin, best[0], name)
    return best


def space_reverb(algorithm="Nexus", **params):
    """Overlay Space with the delay dry, so the measured tail is the reverb."""
    plugin = load_plugin(OVERLAY_SPACE)
    plugin.delay_mix = 0.0
    plugin.reverb_mix = 1.0
    plugin.reverb_algorithm = algorithm
    for key, value in params.items():
        setattr(plugin, key, value)
    return plugin


def main():
    results = []

    pror = load_plugin(PROR)
    results.append(describe("Pro-R 2 (default, wet)", pror, {"mix": 100.0}))

    pror_long = load_plugin(PROR)
    results.append(describe("Pro-R 2 (decay 200%, wet)", pror_long,
                            {"mix": 100.0, "decay_rate": 200.0}))

    overlay_nexus = load_plugin(OVERLAY_REVERB)
    results.append(describe("Overlay Reverb (Nexus, wet)", overlay_nexus,
                            {"mix": 1.0, "algorithm": "Nexus"}))

    overlay_conv = load_plugin(OVERLAY_REVERB)
    results.append(describe("Overlay Reverb (Convolution, wet)", overlay_conv,
                            {"mix": 1.0, "algorithm": "Convolution"}))

    # The audited plugin: Overlay Space's reverb half (delay dry).
    space_keys = ("reverb_mix", "delay_mix")
    space_nexus = space_reverb()
    results.append(describe("Space reverb (Nexus, new default)", space_nexus, {},
                            mix_keys=space_keys))

    target = results[0]["rt60_s"]
    matched_space = space_reverb()
    decay, measured = match_decay(matched_space, target, name="reverb_decay_s")
    results.append(describe(f"Space reverb (Nexus, RT60~{target:.2f}s)", matched_space, {},
                            mix_keys=space_keys))
    print(f"matched decay: Pro-R RT60 {target:.2f}s -> Space decay {decay:.2f}s "
          f"(measured {measured:.2f}s)")

    early_space = space_reverb()
    set_decay(early_space, decay, name="reverb_decay_s")
    results.append(describe("Space reverb (matched + early 100)", early_space,
                            {"reverb_early_refl": 100.0}, mix_keys=space_keys))

    conv_space = space_reverb("Convolution")
    results.append(describe("Space reverb (Convolution, new IR)", conv_space, {},
                            mix_keys=space_keys))

    space_default = load_plugin(OVERLAY_SPACE)
    results.append(describe("Overlay Space (default)", space_default, {},
                            mix_keys=space_keys))

    matched_reference = load_plugin(OVERLAY_REVERB)
    matched_reference.mix = 1.0
    matched_reference.algorithm = "Nexus"
    set_decay(matched_reference, decay)

    duel = cpu_duel(
        [
            ("Pro-R 2", load_plugin(PROR)),
            ("Overlay Nexus (matched)", matched_reference),
            ("Overlay Convolution", overlay_conv),
        ],
        pink_noise(4.0),
    )

    out = Path(__file__).with_name("bench_pror_results.json")
    out.write_text(json.dumps({"plugins": results, "cpu_duel": duel}, indent=2),
                   encoding="utf-8")

    header = (f"{'plugin':36s} {'params':>6s} {'lat':>4s} {'RT60':>6s} {'CPU%':>6s} "
              f"{'RTx':>6s} {'centroid':>8s} {'corr':>6s} {'S/M':>5s} {'E/L':>7s} {'null SNR':>8s}")
    print(header)
    print("-" * len(header))
    for r in results:
        print(f"{r['name']:36s} {r['params']:6d} {r['latency_samples']:4d} "
              f"{r['rt60_s']:6.2f} {r['cpu']['cpu_percent']:6.1f} {r['cpu']['rt_factor']:6.1f} "
              f"{r['centroid_hz']:8.0f} {r['correlation']:6.2f} {r['side_to_mid']:5.2f} "
              f"{r['early_late']:7.2f} {r['null']['snr_db']:8.1f}")
    print("\nCPU duel (interleaved, median of 7 rounds, same 4 s pink-noise render):")
    for name, row in duel.items():
        print(f"  {name:28s} {row['cpu_percent']:6.1f}% CPU  {row['rt_factor']:6.1f}x RT  "
              f"{row['vs_first']:5.2f}x Pro-R")
    print(f"\nwrote {out}")


if __name__ == "__main__":
    main()
