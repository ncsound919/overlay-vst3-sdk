#!/usr/bin/env python3
"""Headless host automation probe for an OPK VST3.

This is a pre-check for the manual real-DAW pass in docs/DAW-AUTOMATION-PASS.md,
not a replacement for it. It loads a bundle in DawDreamer (a real VST3 host
engine), feeds it a signal, and proves that:

  * a constant parameter value changes the render,
  * an audio-rate automation curve is applied (the ramp render differs from
    both constants), and
  * the automation curve read back after rendering matches what was written.

Usage:
  python automation_probe.py --plugin "<path>.vst3" --param drive
"""

from __future__ import annotations

import argparse
import json
import sys
from dataclasses import dataclass

import numpy as np


@dataclass
class Probe:
    plugin_path: str
    param_query: str
    sample_rate: int = 48000
    block_size: int = 512
    duration_s: float = 2.0

    def _open(self):
        import dawdreamer as daw

        engine = daw.RenderEngine(self.sample_rate, self.block_size)
        plugin = engine.make_plugin_processor("opk", self.plugin_path)
        return daw, engine, plugin

    def _find_param(self, plugin) -> tuple[int, str]:
        descriptions = plugin.get_parameters_description()
        wanted = self.param_query.lower()
        for description in descriptions:
            name = str(description.get("name", ""))
            if wanted in name.lower():
                return int(description["index"]), name
        names = ", ".join(str(d.get("name", "")) for d in descriptions)
        raise SystemExit(f"parameter {self.param_query!r} not found; available: {names}")

    def _render(self, param_index: int, value=None, automation=None):
        _daw, engine, plugin = self._open()
        oscillator = engine.make_oscillator_processor("src", 220.0)
        if automation is not None:
            if not plugin.set_automation(param_index, automation):
                raise SystemExit("set_automation refused the curve")
            plugin.record_automation = True
        else:
            if not plugin.set_parameter(param_index, float(value)):
                raise SystemExit("set_parameter refused the value")
        engine.load_graph([(oscillator, []), (plugin, ["src"])])
        engine.render(self.duration_s)
        audio = np.asarray(engine.get_audio(), dtype=np.float32)
        if audio.ndim == 1:
            audio = audio[None, :]
        # Keep the engine alive with the plugin: the engine owns the plugin
        # instance and destroys it when garbage-collected.
        return audio, plugin, engine

    def run(self) -> dict:
        _daw, _engine, plugin = self._open()
        index, name = self._find_param(plugin)
        frames = int(self.sample_rate * self.duration_s)
        ramp = np.linspace(0.2, 0.8, frames, dtype=np.float32)

        low, _low_plugin, _low_engine = self._render(index, value=0.2)
        high, _high_plugin, _high_engine = self._render(index, value=0.8)
        ramped, ramped_plugin, _ramped_engine = self._render(index, automation=ramp)

        def difference(a, b) -> float:
            count = min(a.shape[-1], b.shape[-1])
            return float(np.max(np.abs(a[..., :count] - b[..., :count])))

        # The dict overload primes the per-parameter cache; the string overload
        # then returns the recorded curve.
        _ = ramped_plugin.get_automation()
        read_back = ramped_plugin.get_automation(name)
        read_back_error = float(np.max(np.abs(np.asarray(read_back)[:frames] - ramp))) \
            if read_back is not None and len(read_back) else float("inf")

        result = {
            "plugin": self.plugin_path,
            "parameter": name,
            "parameterIndex": index,
            "frames": frames,
            "silent": bool(np.max(np.abs(ramped)) < 1e-6),
            "finite": bool(np.all(np.isfinite(ramped))),
            "diffRampVsLow": difference(ramped, low),
            "diffRampVsHigh": difference(ramped, high),
            "diffLowVsHigh": difference(low, high),
            "automationReadBackMaxError": read_back_error,
        }
        result["pass"] = (
            not result["silent"]
            and result["finite"]
            and result["diffLowVsHigh"] > 1e-6
            and result["diffRampVsLow"] > 1e-6
            and result["diffRampVsHigh"] > 1e-6
            and result["automationReadBackMaxError"] < 2e-2
        )
        return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plugin", required=True, help="VST3 bundle path")
    parser.add_argument("--param", required=True, help="parameter name or substring")
    parser.add_argument("--duration", type=float, default=2.0)
    parser.add_argument("--json", help="write the result JSON here")
    args = parser.parse_args()

    probe = Probe(args.plugin, args.param, duration_s=args.duration)
    result = probe.run()
    text = json.dumps(result, indent=2)
    print(text)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            handle.write(text + "\n")
    return 0 if result["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
