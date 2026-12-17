"""Perceptual descriptors.

A preset is a point in a high-dimensional parameter space, but "diverse"
should mean *sounds* different, not *numbers* differ. These descriptors
collapse the parameter map onto a handful of interpretable axes (brightness,
grit, motion, space, ...) used for archive keys, novelty and reports.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Iterable

from .rng import clamp01
from .schema import EngineSchema, ParamSpec

# Axes that key the diversity archive. Order matters: it is the archive grid.
ARCHIVE_DIMS: tuple[str, ...] = (
    "brightness",
    "transient",
    "motion",
    "space",
    "grit",
    "width",
)

# Every descriptor carried in the output JSON / report.
ALL_DIMS: tuple[str, ...] = ARCHIVE_DIMS + (
    "resonance",
    "tail",
    "lowend",
    "density",
    "complexity",
)

DESCRIPTOR_NOTES: dict[str, str] = {
    "brightness": "filter cutoff / high-frequency tilt",
    "transient": "fast attack and short decay (1 = plucky, 0 = slow swell)",
    "motion": "LFO, modulation, arp and drift activity",
    "space": "delay / reverb / chorus wetness",
    "grit": "drive, distortion, saturation, fold and bit reduction",
    "width": "stereo spread, unison and detune",
    "resonance": "filter resonance and emphasis",
    "tail": "release and decay length",
    "lowend": "sub / low-frequency weight",
    "density": "share of FX blocks active",
    "complexity": "share of parameters moved off their default",
}


@dataclass(frozen=True)
class Descriptor:
    values: dict[str, float]

    def __getitem__(self, dim: str) -> float:
        return self.values[dim]

    def as_dict(self) -> dict[str, float]:
        return {dim: round(value, 4) for dim, value in self.values.items()}

    def distance(self, other: "Descriptor") -> float:
        """Root-mean-square distance over the archive axes."""
        total = 0.0
        for dim in ARCHIVE_DIMS:
            delta = self.values[dim] - other.values[dim]
            total += delta * delta
        return (total / len(ARCHIVE_DIMS)) ** 0.5


def _matches(param: ParamSpec, needles: Iterable[str]) -> bool:
    haystack = f"{param.id} {param.name} {param.group}".lower()
    return any(needle in haystack for needle in needles)


def _mean_normalized(
    schema: EngineSchema, values: dict[str, Any], params: Iterable[ParamSpec]
) -> float | None:
    acc = 0.0
    count = 0
    for param in params:
        if param.id not in values:
            continue
        acc += param.normalize(float(values[param.id]))
        count += 1
    if count == 0:
        return None
    return acc / count


def _fallback(parts: list[float | None], default: float = 0.5) -> float:
    present = [p for p in parts if p is not None]
    if not present:
        return default
    return clamp01(sum(present) / len(present))


def describe(schema: EngineSchema, values: dict[str, Any]) -> Descriptor:
    """Compute the descriptor vector for one parameter map."""
    all_params = list(schema)
    grouped: dict[str, list[ParamSpec]] = {}
    for param in all_params:
        grouped.setdefault(param.family, []).append(param)

    def family(name: str) -> list[ParamSpec]:
        return grouped.get(name, [])

    def with_role(params: Iterable[ParamSpec], role: str) -> list[ParamSpec]:
        return [p for p in params if p.role == role]

    filter_params = family("filter")
    fx_params = family("fx")
    mod_params = family("modulation")
    env_params = family("envelope")
    osc_params = family("oscillator")
    out_params = family("output")

    brightness = _fallback([
        _mean_normalized(schema, values, with_role(filter_params, "cutoff")),
        _mean_normalized(schema, values, [p for p in fx_params if _matches(p, ("tone", "highcut", "high_cut", "cutoff"))]),
    ], default=0.55)

    resonance = _fallback([
        _mean_normalized(schema, values, with_role(filter_params, "resonance")),
        _mean_normalized(schema, values, [p for p in fx_params if _matches(p, ("reso",))]),
    ], default=0.3)

    grit = _fallback([
        _mean_normalized(schema, values, with_role(filter_params, "grit")),
        _mean_normalized(schema, values, [p for p in fx_params if _matches(p, ("drive", "dist", "sat", "crush", "fold", "bit"))]),
    ], default=0.25)

    attack = _mean_normalized(schema, values, with_role(env_params, "attack"))
    decay = _mean_normalized(schema, values, with_role(env_params, "decay"))
    release = _mean_normalized(schema, values, with_role(env_params, "release"))
    transient = clamp01(1.0 - _fallback([attack], default=0.35) * 0.75 - (decay or 0.5) * 0.25)
    tail = _fallback([release, decay], default=0.4)

    motion = _fallback([
        _mean_normalized(schema, values, [p for p in mod_params if _matches(p, ("lfo", "depth", "rate", "mod", "amount"))]),
        _mean_normalized(schema, values, [p for p in mod_params if _matches(p, ("drift", "wobble", "flutter", "arp", "step", "seq"))]),
        _mean_normalized(schema, values, [p for p in osc_params if _matches(p, ("mod", "drift"))]),
    ], default=0.25)

    space = _fallback([
        _mean_normalized(schema, values, [p for p in fx_params if _matches(p, ("reverb", "delay", "chorus")) and _matches(p, ("mix", "size", "damp", "feedback", "depth"))]),
        _mean_normalized(schema, values, [p for p in fx_params if _matches(p, ("mix",))]),
    ], default=0.2)

    width = _fallback([
        _mean_normalized(schema, values, with_role([p for p in all_params if p.family in ("output", "oscillator", "fx")], "width")),
        _mean_normalized(schema, values, [p for p in osc_params if _matches(p, ("unison", "detune", "spread"))]),
    ], default=0.4)

    lowend = _fallback([
        _mean_normalized(schema, values, with_role(all_params, "sub")),
        _mean_normalized(schema, values, [p for p in all_params if _matches(p, ("sub_level", "sub_level_db", "bass", "low_gain", "low_gain_db"))]),
    ], default=0.4)

    # Density: active FX toggles / FX params above their default.
    active = 0
    considered = 0
    for param in fx_params:
        if param.id not in values:
            continue
        considered += 1
        value = float(values[param.id])
        if param.kind == "bool":
            active += 1 if value >= 0.5 else 0
        elif param.kind == "choice":
            active += 1 if value != param.default else 0
        elif value > param.default + param.span * 0.05:
            active += 1
    density = active / considered if considered else 0.0

    moved = 0
    for param in all_params:
        if param.id not in values:
            continue
        value = float(values[param.id])
        if abs(value - param.default) > max(1e-9, param.span * 0.02):
            moved += 1
    complexity = moved / len(all_params) if len(all_params) else 0.0

    return Descriptor(
        {
            "brightness": clamp01(brightness),
            "transient": clamp01(transient),
            "motion": clamp01(motion),
            "space": clamp01(space),
            "grit": clamp01(grit),
            "width": clamp01(width),
            "resonance": clamp01(resonance),
            "tail": clamp01(tail),
            "lowend": clamp01(lowend),
            "density": clamp01(density),
            "complexity": clamp01(complexity),
        }
    )
