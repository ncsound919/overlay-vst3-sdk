#!/usr/bin/env python3
"""Build the SmokinMelody audition-synth factory preset table from forge banks.

The OPK preset forge (kaggle/preset-forge/forge.py) designs Perry Synth
patches against the same 68-parameter Perry engine that SmokinMelody uses as
its audition synth. This tool merges the per-category Perry banks
(bass / pad / lead / pluck / lofi-keys) into a compact C++ header consumed by
the plugin:

    python tools/gen_synth_presets.py --forge-out ../kaggle/preset-forge/out \
        --out src/synth/SynthPresets.generated.h

Sanitising rules for the audition context:
  - One-shot / sample params (os_*) stay under the Rompler layer's control.
  - bpm / pitch_bend / mod_wheel are host/transport controls, not patch data.
  - polyphony is forced to the engine maximum (16): the audition plays several
    parts at once (chords, bass, accents, rhythm) through one Perry instance.
  - High-pass filter patches are folded to low-pass in tonal categories (a
    high-passed bass or keys patch loses its body); leads keep the option.
  - Entries equal to the Perry engine default are omitted (the plugin resets to
    the defaults before applying a preset).
"""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DSP_HEADER = ROOT / "src" / "perry" / "Dsp.h"

# category label, forge style id, source bank directory
CATEGORIES = [
    ("Bass", "bass", "smokin-bass"),
    ("Pads", "pad", "smokin-pad"),
    ("Leads", "lead", "smokin-lead"),
    ("Plucks", "pluck", "smokin-pluck"),
    ("Keys", "lofi-keys", "smokin-keys"),
]

SKIP_PARAMS = {
    "os_enabled",
    "os_keyfollow",
    "os_vinyl_bypass",
    "os_level",
    "os_pitch",
    "os_start",
    "bpm",
    "polyphony",
    "pitch_bend",
    "mod_wheel",
}

# Friendly names for the forge's numbered fallback names ("Bass 1250", ...).
RENAME = {
    "Bass 1250": "Sub Voltage",
    "Bass 2800": "Low Tide",
}

FILTER_MODE_HP = 2
FILTER_MODE_LP = 0


def parse_perry_params(dsp_path: Path) -> dict[str, tuple[str, float]]:
    """id -> (enum constant name, default value) parsed from Dsp.h."""
    text = dsp_path.read_text(encoding="utf-8")
    enum_match = re.search(r"enum ParamID\s*:\s*int\s*\{(.*?)\};", text, re.S)
    if not enum_match:
        raise SystemExit("could not find ParamID enum in Dsp.h")
    enum_names = []
    for token in enum_match.group(1).split(","):
        token = token.strip()
        if not token:
            continue
        name = token.split("=")[0].strip()
        if name == "pNumParams":
            break
        enum_names.append(name)

    meta_match = re.search(r"kParamMeta\[pNumParams\]\s*=\s*\{(.*?)\};", text, re.S)
    if not meta_match:
        raise SystemExit("could not find kParamMeta in Dsp.h")
    rows = re.findall(
        r'\{\s*"([^"]+)"\s*,\s*"[^"]*"\s*,\s*([-0-9.eEfF]+)\s*,\s*([-0-9.eEfF]+)\s*,\s*([-0-9.eEfF]+)\s*\}',
        meta_match.group(1),
    )
    if len(rows) != len(enum_names):
        raise SystemExit(
            f"ParamID ({len(enum_names)}) and kParamMeta ({len(rows)}) disagree"
        )
    table: dict[str, tuple[str, float, float, float]] = {}
    for enum_name, (param_id, default_text, min_text, max_text) in zip(enum_names, rows):
        table[param_id] = (
            enum_name,
            float(default_text.rstrip("fF")),
            float(min_text.rstrip("fF")),
            float(max_text.rstrip("fF")),
        )
    return table


def fmt_float(value: float) -> str:
    text = f"{float(value):.6g}"
    if "e" not in text and "." not in text:
        text += ".0"
    return text + "f"


def cpp_string(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--forge-out", default=str(ROOT.parents[1] / "kaggle" / "preset-forge" / "out"))
    parser.add_argument("--out", default=str(ROOT / "src" / "synth" / "SynthPresets.generated.h"))
    args = parser.parse_args()

    forge_out = Path(args.forge_out).resolve()
    params = parse_perry_params(DSP_HEADER)

    presets: list[dict] = []
    for label, style, folder in CATEGORIES:
        bank_path = forge_out / folder / "perry-bank.json"
        if not bank_path.exists():
            raise SystemExit(f"missing forge bank: {bank_path}")
        bank = json.loads(bank_path.read_text(encoding="utf-8"))
        picked = [p for p in bank["presets"] if p.get("style") == style]
        if not picked:
            raise SystemExit(f"no {style} presets in {bank_path}")
        picked.sort(key=lambda p: (-round(float(p.get("score", 0.0)), 6), p.get("id", "")))
        for preset in picked:
            values: dict[str, float] = {}
            for param_id, raw in preset["params"].items():
                if param_id in SKIP_PARAMS or param_id.startswith("os_"):
                    continue
                if param_id not in params:
                    raise SystemExit(f"{bank_path}: unknown Perry param {param_id}")
                value = float(raw)
                if param_id == "filter_mode" and label != "Leads":
                    if int(round(value)) == FILTER_MODE_HP:
                        value = float(FILTER_MODE_LP)
                enum_name, default, minimum, maximum = params[param_id]
                value = min(max(value, minimum), maximum)
                if abs(value - default) <= 1e-6:
                    continue
                values[enum_name] = value
            name = preset.get("name", preset["id"])
            name = RENAME.get(name, name)
            presets.append(
                {
                    "id": preset["id"],
                    "name": name,
                    "category": label,
                    "style": style,
                    "score": float(preset.get("score", 0.0)),
                    "values": values,
                }
            )

    # Categories stay contiguous (Bass, Pads, Leads, Plucks, Keys) and each
    # block is ordered by forge score, so the picker reads naturally.
    lines: list[str] = []
    lines.append("#pragma once")
    lines.append("")
    lines.append("// Generated by tools/gen_synth_presets.py from the OPK preset forge banks.")
    lines.append("// Do not edit by hand; re-run the generator after regenerating the banks.")
    lines.append("")
    lines.append("#include <cstdint>")
    lines.append("#include <span>")
    lines.append("")
    lines.append('#include "perry/Dsp.h"')
    lines.append("")
    lines.append("namespace opk::plugins::synth_presets {")
    lines.append("")
    lines.append("struct ParamValue {")
    lines.append("    unsigned char param; // perry::ParamID")
    lines.append("    float value;")
    lines.append("};")
    lines.append("")
    lines.append("struct Preset {")
    lines.append("    const char* name;")
    lines.append("    const char* category;")
    lines.append("    std::span<const ParamValue> params;")
    lines.append("};")
    lines.append("")
    lines.append(f"inline constexpr int kPresetCount = {len(presets)};")
    keys_indices = [i for i, preset in enumerate(presets) if preset["category"] == "Keys"]
    auto_first = keys_indices[0] if keys_indices else 0
    auto_count = len(keys_indices) if keys_indices else len(presets)
    lines.append("")
    lines.append("// Automatic mode (preset 0) picks among the Keys block by seed.")
    lines.append(f"inline constexpr int kAutoPresetFirst = {auto_first};")
    lines.append(f"inline constexpr int kAutoPresetCount = {auto_count};")
    lines.append("")

    for index, preset in enumerate(presets):
        values = preset["values"]
        lines.append(
            f"// {index + 1}: {preset['name']} ({preset['category']}, forge score {preset['score']:.3f})"
        )
        if not values:
            lines.append(f"inline constexpr ParamValue kPresetParams{index:02d}[] = {{}};")
        else:
            lines.append(f"inline constexpr ParamValue kPresetParams{index:02d}[] = {{")
            for enum_name, value in values.items():
                lines.append(f"    {{static_cast<unsigned char>(perry::{enum_name}), {fmt_float(value)}}},")
            lines.append("};")
    lines.append("")
    lines.append("inline constexpr Preset kPresets[kPresetCount] = {")
    for index, preset in enumerate(presets):
        count = len(preset["values"])
        if count:
            span = f"std::span<const ParamValue>(kPresetParams{index:02d}, {count})"
        else:
            span = "std::span<const ParamValue>()"
        lines.append(
            f"    {{{cpp_string(preset['name'])}, {cpp_string(preset['category'])}, {span}}},"
        )
    lines.append("};")
    lines.append("")
    lines.append("} // namespace opk::plugins::synth_presets")
    lines.append("")

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")

    counts: dict[str, int] = {}
    for preset in presets:
        counts[preset["category"]] = counts.get(preset["category"], 0) + 1
    print(f"wrote {out_path} with {len(presets)} presets: " + ", ".join(f"{k}={v}" for k, v in counts.items()))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
