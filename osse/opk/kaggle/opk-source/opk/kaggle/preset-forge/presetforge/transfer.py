"""Cross-instrument preset transfer.

A preset is only portable if its *intent* survives the move: the cutoff stays
the cutoff, the reverb tail stays a reverb tail, the pluck stays plucky. This
module matches controls by semantic role (and FX unit) and maps values through
each parameter's normalised range, so a Wavechip patch can seed a Perry Synth
patch without either schema knowing about the other.
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field
from typing import Any

from .design import _is_hz, _is_seconds, _to_norm
from .rng import clamp01
from .schema import EngineSchema, ParamSpec


@dataclass(frozen=True)
class TransferMatch:
    target: str
    source: str
    role: str
    unit: str
    source_value: Any
    target_value: Any

    def to_dict(self) -> dict[str, Any]:
        return {
            "target": self.target,
            "source": self.source,
            "role": self.role,
            "unit": self.unit,
            "sourceValue": self.source_value,
            "targetValue": self.target_value,
        }


@dataclass
class TransferResult:
    source_engine: str
    target_engine: str
    strength: float
    values: dict[str, Any]
    matches: list[TransferMatch] = field(default_factory=list)
    unmatched_targets: list[str] = field(default_factory=list)

    def to_dict(self) -> dict[str, Any]:
        return {
            "source": self.source_engine,
            "target": self.target_engine,
            "strength": self.strength,
            "matches": [match.to_dict() for match in self.matches],
            "unmatchedTargets": self.unmatched_targets,
            "values": self.values,
        }


_UNIT_NEEDLES: tuple[tuple[str, tuple[str, ...]], ...] = (
    ("reverb", ("reverb",)),
    ("delay", ("delay", "echo")),
    ("chorus", ("chorus", "ensemble")),
    ("phaser", ("phaser",)),
    ("flanger", ("flanger",)),
    ("tape", ("tape",)),
    ("vinyl", ("vinyl", "crackle", "wow", "flutter")),
    ("distortion", ("distort", "drive", "saturat")),
    ("compressor", ("compress", "comp_")),
    ("eq", ("eq_", "_eq")),
    ("filter", ("filter",)),
    ("lfo", ("lfo",)),
    ("arp", ("arp",)),
    ("mod", ("mod",)),
)


def unit_key(param: ParamSpec) -> str:
    haystack = f"{param.id} {param.group}".lower()
    if "master" in haystack or "volume" in haystack:
        return "master"
    if "osc" in haystack and "level" in haystack:
        return "osc-level"
    for unit, needles in _UNIT_NEEDLES:
        if any(needle in haystack for needle in needles):
            return unit
    return param.family


def _canonical(param: ParamSpec, value: Any) -> float:
    """Map a value onto a perceptual 0..1 axis shared by every instrument.

    Frequencies travel as log-Hz and envelope times as log-seconds, so a
    cutoff means the same brightness on a 0..100 UI knob and a 20..20000 Hz
    parameter. Everything else travels as its normalised UI position.
    """
    if param.role == "cutoff":
        hz = float(value) if _is_hz(param) else 20.0 * (1000.0 ** param.normalize(float(value)))
        hz = max(20.0, min(20000.0, hz))
        return math.log(hz / 20.0) / math.log(1000.0)
    if param.role in ("attack", "decay", "release"):
        seconds = max(0.001, float(value)) if _is_seconds(param) else 0.001 * (10000.0 ** param.normalize(float(value)))
        seconds = max(0.001, min(10.0, seconds))
        return math.log(seconds / 0.001) / math.log(10000.0)
    return param.normalize(float(value))


def _from_canonical(param: ParamSpec, fraction: float) -> float:
    """Inverse of :func:`_canonical`, returned as a normalised position."""
    fraction = clamp01(fraction)
    if param.role == "cutoff":
        if _is_hz(param):
            return _to_norm(param, 20.0 * (1000.0 ** fraction))
        return fraction
    if param.role in ("attack", "decay", "release"):
        if _is_seconds(param):
            return _to_norm(param, 0.001 * (10000.0 ** fraction))
        return fraction
    return fraction


def _moved(param: ParamSpec, value: Any) -> bool:
    return abs(float(value) - param.default) > max(1e-9, param.span * 0.02)


def _option_label(param: ParamSpec, value: Any) -> str | None:
    if param.kind != "choice" or not param.options:
        return None
    index = int(round(float(value) - param.minimum))
    if 0 <= index < len(param.options):
        return param.options[index]
    return None


def transfer(
    source_schema: EngineSchema,
    source_values: dict[str, Any],
    target_schema: EngineSchema,
    strength: float = 0.85,
) -> TransferResult:
    strength = clamp01(strength)
    by_key: dict[tuple[str, str], ParamSpec] = {}
    for param in source_schema:
        if param.id not in source_values or not _moved(param, source_values[param.id]):
            continue
        by_key.setdefault((param.role, unit_key(param)), param)

    target_values = target_schema.defaults()
    matches: list[TransferMatch] = []
    unmatched: list[str] = []
    for target in target_schema:
        if target.role == "other":
            unmatched.append(target.id)
            continue
        source = by_key.get((target.role, unit_key(target)))
        if source is None:
            unmatched.append(target.id)
            continue
        canon = _canonical(source, source_values[source.id])
        target_canon = _canonical(target, target_values[target.id])
        mapped = _from_canonical(
            target, clamp01(target_canon + (canon - target_canon) * strength)
        )

        # Identical enum labels are better than index interpolation.
        label = _option_label(source, source_values[source.id])
        if label and target.kind == "choice" and target.options:
            for index, option in enumerate(target.options):
                if option.lower() == label.lower():
                    mapped = target.normalize(target.minimum + index)
                    break
        target_values[target.id] = target.coerce(target.denormalize(mapped))
        matches.append(
            TransferMatch(
                target=target.id,
                source=source.id,
                role=target.role,
                unit=unit_key(target),
                source_value=source_values[source.id],
                target_value=target_values[target.id],
            )
        )
    return TransferResult(
        source_engine=source_schema.id,
        target_engine=target_schema.id,
        strength=strength,
        values=target_values,
        matches=matches,
        unmatched_targets=unmatched,
    )
