"""Markdown rendering for forge output."""

from __future__ import annotations

from typing import Iterable

from .descriptors import DESCRIPTOR_NOTES
from .forge import Bank

_AXES = ("brightness", "transient", "motion", "space", "grit", "width", "resonance", "lowend", "density", "complexity")
_BARS = " .:-=+*#%@"


def _spark(value: float) -> str:
    index = min(len(_BARS) - 1, max(0, int(round(value * (len(_BARS) - 1)))))
    return _BARS[index]


def _bar(value: float, width: int = 20) -> str:
    filled = int(round(value * width))
    return "#" * filled + "-" * (width - filled)


def bank_markdown(bank: Bank) -> str:
    report = bank.report
    lines: list[str] = []
    lines.append(f"# {bank.engine_name} preset forge")
    lines.append("")
    lines.append(
        f"- Engine id: `{bank.engine}` - {report['parameterCount']} parameters"
    )
    lines.append(f"- Seed: `{bank.seed}`")
    lines.append(
        f"- Generated: **{report['generated']}** / {report['requested']} requested "
        f"({report['attempts']} attempts, {report['archiveRejections']} archive rejections)"
    )
    lines.append(
        f"- Archive coverage: **{report['archiveCoverage'] * 100:.1f}%** "
        f"({report['archiveCells']}/{report['archiveCapacity']} cells, "
        f"{report.get('buckets', '')} buckets per descriptor axis)"
    )
    lines.append(
        f"- Musicality: mean {report['musicality']['mean']:.3f}, min {report['musicality']['min']:.3f}"
    )
    lines.append(
        f"- Novelty: mean {report['novelty']['mean']:.3f}, min {report['novelty']['min']:.3f}"
    )
    lines.append(
        f"- Pairwise descriptor distance: mean {report['pairwiseDistance']['mean']:.3f}, "
        f"min {report['pairwiseDistance']['min']:.3f}"
    )
    lines.append(
        f"- Parameter coverage: {report['parameterCoverage']['touched']}/{report['parameterCoverage']['total']} "
        f"({report['parameterCoverage']['fraction'] * 100:.0f}%)"
    )
    lines.append(f"- Invalid presets: {report['invalidPresets']}")
    lines.append("")
    lines.append("## Styles")
    lines.append("")
    for style in report["stylePool"]:
        lines.append(f"- `{style}`: {report['styles'].get(style, 0)}")
    lines.append("")
    lines.append("## Descriptor profile")
    lines.append("")
    lines.append("| axis | mean | what it means |")
    lines.append("|---|---|---|")
    for axis in _AXES:
        value = report["descriptorMeans"].get(axis, 0.0)
        lines.append(f"| {axis} | `{_bar(value)}` {value:.3f} | {DESCRIPTOR_NOTES.get(axis, '')} |")
    lines.append("")
    lines.append("## Bank")
    lines.append("")
    lines.append("| # | name | style | score | brightness | motion | space | grit |")
    lines.append("|---|---|---|---|---|---|---|---|")
    for index, preset in enumerate(bank.presets, 1):
        d = preset.descriptor
        lines.append(
            f"| {index} | {preset.name} | {preset.style} | {preset.score:.3f} | "
            f"{_spark(d['brightness'])} | {_spark(d['motion'])} | {_spark(d['space'])} | {_spark(d['grit'])} |"
        )
    lines.append("")
    return "\n".join(lines)


def summary_markdown(banks: Iterable[Bank]) -> str:
    banks = list(banks)
    lines = ["# Preset Forge run", ""]
    lines.append("| engine | presets | coverage | musicality | novelty | min pair distance | valid |")
    lines.append("|---|---|---|---|---|---|---|")
    for bank in banks:
        report = bank.report
        lines.append(
            f"| {bank.engine_name} | {report['generated']}/{report['requested']} | "
            f"{report['archiveCoverage'] * 100:.1f}% | {report['musicality']['mean']:.3f} | "
            f"{report['novelty']['mean']:.3f} | {report['pairwiseDistance']['min']:.3f} | "
            f"{'yes' if report['invalidPresets'] == 0 else 'NO'} |"
        )
    lines.append("")
    return "\n".join(lines)
