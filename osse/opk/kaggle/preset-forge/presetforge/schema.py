"""OPK parameter-schema reader.

A plugin's ``params.json`` is the source of truth for names, kinds, ranges and
defaults; ``surface.json`` carries the option labels for choice parameters.
The forge never hard-codes a parameter list - it loads the schema so a new
knob or chip variant is picked up automatically.
"""

from __future__ import annotations

import json
from dataclasses import dataclass, field
from functools import cached_property
from pathlib import Path
from typing import Any, Iterable, Iterator

from .rng import clamp, clamp01

# Plugin directory names under ``<opk>/plugins``.
OPK_ENGINE_DIRS: dict[str, str] = {
    "wavechip": "wavechip",
    "overlay80": "overlay-80",
    "perry": "perry-synth",
}

_FAMILY_RULES: tuple[tuple[str, tuple[str, ...]], ...] = (
    (
        "output",
        (
            "master", "output", "volume", "gain", "width", "spread", "pan",
            "stereo", "level", "meter", "headroom",
        ),
    ),
    (
        "envelope",
        ("attack", "decay", "sustain", "release", " adsr", "_env_", "envelope"),
    ),
    (
        "filter",
        ("cutoff", "resonance", "reso", "filter", "hpf", "lpf", "pole"),
    ),
    (
        "oscillator",
        (
            "osc", "wave", "tune", "detune", "octave", "semi", "shape", "pulse",
            "sub", "fm", "noise", "pitch", "phase", "sync", "frame", "table",
            "vector", "warp", "bend", "unison", "glide",
        ),
    ),
    (
        "fx",
        (
            "reverb", "delay", "chorus", "phaser", "flanger", "tape", "vinyl",
            "drift", "sat", "drive", "dist", "crush", "comp", "eq", "glitch",
            "reverse", "mix", "feedback", "damp", "size", "flutter", "wow",
            "crackle", "bit", "alias",
        ),
    ),
    (
        "modulation",
        ("lfo", "mod", "macro", "arp", "step", "seq", "automation", "gate", "swing"),
    ),
    (
        "chip",
        (
            "chip", "fuse", "dac", "clock", "sid", "psg", "ay", "ym", "n163",
            "namco", "waveram", "chipify", "silicon", "lfsr", "variant", "family",
        ),
    ),
)

_ROLE_RULES: tuple[tuple[str, tuple[str, ...]], ...] = (
    ("cutoff", ("cutoff", "frequency", "freq")),
    ("resonance", ("resonance", "reso")),
    ("grit", ("drive", "distort", "saturat", "crush", "fold", "bias", "alias")),
    ("attack", ("attack",)),
    ("decay", ("decay",)),
    ("sustain", ("sustain",)),
    ("release", ("release",)),
    ("lfo_rate", ("lfo_rate", "lfo.rate", "rate_hz")),
    ("lfo_depth", ("lfo_depth", "lfo.depth", "depth")),
    ("mix", ("mix",)),
    ("feedback", ("feedback",)),
    ("rate", ("rate",)),
    ("size", ("size", "decay_time", "time")),
    ("width", ("width", "spread", "stereo")),
    ("sub", ("sub",)),
    ("level", ("level", "gain", "volume")),
    ("portamento", ("glide", "portamento")),
    ("macro", ("macro",)),
    ("mod_depth", ("mod", "amount", "depth")),
)


def _lower(value: str) -> str:
    return value.lower().replace("-", "_")


@dataclass(frozen=True)
class ParamSpec:
    """One host parameter, exactly as declared by the plugin."""

    id: str
    name: str
    kind: str  # continuous | bool | int | choice
    minimum: float
    maximum: float
    default: float
    group: str = ""
    unit: str = ""
    skew: float = 1.0
    options: tuple[str, ...] = ()
    index: int = 0

    # -- ranges ---------------------------------------------------------
    @property
    def span(self) -> float:
        return self.maximum - self.minimum

    def clamp(self, value: float) -> float:
        value = clamp(value, self.minimum, self.maximum)
        if self.kind == "bool":
            return 1.0 if value >= 0.5 else 0.0
        if self.kind in ("int", "choice"):
            return float(round(value))
        return value

    def normalize(self, value: float) -> float:
        """UI-space position 0..1, skew aware."""
        if self.span <= 0:
            return 0.5
        raw = clamp01((self.clamp(value) - self.minimum) / self.span)
        return raw ** (1.0 / self.skew) if self.skew not in (0.0, 1.0) else raw

    def denormalize(self, position: float) -> float:
        """Inverse of :meth:`normalize`."""
        position = clamp01(position)
        if self.span <= 0:
            return self.minimum
        shaped = position ** self.skew if self.skew not in (0.0, 1.0) else position
        return self.clamp(self.minimum + self.span * shaped)

    def coerce(self, value: float) -> Any:
        """A JSON-safe value of the right Python type."""
        value = self.clamp(value)
        if self.kind == "bool":
            return bool(value >= 0.5)
        if self.kind in ("int", "choice"):
            return int(round(value))
        # Continuous: keep enough precision for tiny ranges, trim float noise.
        if self.span >= 1000:
            return round(value, 2)
        if self.span >= 1:
            return round(value, 4)
        return round(value, 6)

    # -- classification -------------------------------------------------
    @cached_property
    def family(self) -> str:
        haystack = f" {_lower(self.id)} {_lower(self.name)} {_lower(self.group)} "
        for family, needles in _FAMILY_RULES:
            if any(needle in haystack for needle in needles):
                return family
        return "misc"

    @cached_property
    def role(self) -> str:
        haystack = f" {_lower(self.id)} {_lower(self.name)} "
        for role, needles in _ROLE_RULES:
            if any(needle in haystack for needle in needles):
                return role
        return "other"

    def describe(self) -> str:
        if self.options:
            return f"{self.name} [{', '.join(self.options)}]"
        return f"{self.name} ({self.minimum:g}..{self.maximum:g}{(' ' + self.unit) if self.unit else ''})"


@dataclass
class EngineSchema:
    """Every parameter of one OPK plugin, in host order."""

    id: str
    name: str
    source_dir: Path
    params: dict[str, ParamSpec] = field(default_factory=dict)
    order: list[str] = field(default_factory=list)

    def __len__(self) -> int:
        return len(self.order)

    def __iter__(self) -> Iterator[ParamSpec]:
        for param_id in self.order:
            yield self.params[param_id]

    def get(self, param_id: str) -> ParamSpec | None:
        return self.params.get(param_id)

    def by_family(self, family: str) -> list[ParamSpec]:
        return [p for p in self if p.family == family]

    def by_role(self, role: str) -> list[ParamSpec]:
        return [p for p in self if p.role == role]

    def defaults(self) -> dict[str, Any]:
        return {p.id: p.coerce(p.default) for p in self}

    def families(self) -> dict[str, int]:
        counts: dict[str, int] = {}
        for param in self:
            counts[param.family] = counts.get(param.family, 0) + 1
        return counts

    def validate(self, values: dict[str, Any]) -> list[str]:
        """Return a list of human-readable problems; empty means valid."""
        problems: list[str] = []
        for param in self:
            if param.id not in values:
                problems.append(f"missing parameter: {param.id}")
                continue
            value = values[param.id]
            if isinstance(value, bool):
                numeric = 1.0 if value else 0.0
            elif isinstance(value, (int, float)):
                numeric = float(value)
            else:
                problems.append(f"{param.id}: not numeric: {value!r}")
                continue
            if numeric < param.minimum - 1e-9 or numeric > param.maximum + 1e-9:
                problems.append(
                    f"{param.id}: {numeric:g} outside {param.minimum:g}..{param.maximum:g}"
                )
            if param.kind in ("int", "choice") and abs(numeric - round(numeric)) > 1e-9:
                problems.append(f"{param.id}: non-integer {numeric:g} for {param.kind}")
        for extra in set(values) - set(self.params):
            problems.append(f"unknown parameter: {extra}")
        return problems


def _load_json(path: Path) -> Any:
    with path.open("r", encoding="utf-8") as handle:
        return json.load(handle)


def _choice_options(surface: Any) -> dict[str, tuple[str, ...]]:
    """Collect ``param -> option labels`` from any widget in surface.json."""
    options: dict[str, tuple[str, ...]] = {}

    def walk(node: Any) -> None:
        if isinstance(node, dict):
            param = node.get("param")
            labels = node.get("options")
            if isinstance(param, str) and isinstance(labels, list) and labels:
                options[param] = tuple(str(label) for label in labels)
            for value in node.values():
                walk(value)
        elif isinstance(node, list):
            for value in node:
                walk(value)

    walk(surface)
    return options


def load_engine(opk_root: str | Path, engine_id: str) -> EngineSchema:
    """Load one engine by alias (``wavechip``, ``overlay80``, ``perry``) or
    plugin directory name (``overlay-reverb``, ``shredder``, ...)."""
    plugin_dir_name = OPK_ENGINE_DIRS.get(engine_id, engine_id)
    plugin_dir = Path(opk_root) / "plugins" / plugin_dir_name
    params_path = plugin_dir / "params.json"
    if not params_path.exists():
        known = ", ".join(sorted(p.name for p in (Path(opk_root) / "plugins").glob("*") if (p / "params.json").exists()))
        raise FileNotFoundError(
            f"params.json not found for '{engine_id}' at {params_path}. "
            f"Known instruments: {known or 'none'}. "
            "Pass --opk-root pointing at the opk source tree."
        )
    params_json = _load_json(params_path)
    surface_json: Any = {}
    surface_path = plugin_dir / "surface.json"
    if surface_path.exists():
        surface_json = _load_json(surface_path)
    choices = _choice_options(surface_json)

    plugin = params_json.get("plugin", {})
    schema = EngineSchema(
        id=engine_id,
        name=str(plugin.get("name") or engine_id),
        source_dir=plugin_dir,
    )
    for index, raw in enumerate(params_json.get("params", [])):
        param_id = str(raw["id"])
        kind = str(raw.get("kind") or "continuous")
        spec = ParamSpec(
            id=param_id,
            name=str(raw.get("name") or param_id),
            kind=kind,
            minimum=float(raw.get("min", 0.0)),
            maximum=float(raw.get("max", 1.0)),
            default=float(raw.get("default", 0.0)),
            group=str((raw.get("ui") or {}).get("group") or ""),
            unit=str(raw.get("unit") or ""),
            skew=float(raw.get("skew", 1.0) or 1.0),
            options=choices.get(param_id, ()),
            index=index,
        )
        schema.params[param_id] = spec
        schema.order.append(param_id)
    return schema


def load_opk_engines(opk_root: str | Path) -> dict[str, EngineSchema]:
    """Load every engine the forge knows about that exists in the tree."""
    engines: dict[str, EngineSchema] = {}
    for engine_id in OPK_ENGINE_DIRS:
        try:
            engines[engine_id] = load_engine(opk_root, engine_id)
        except FileNotFoundError:
            continue
    if not engines:
        raise FileNotFoundError(f"no forgeable OPK plugins found under {opk_root}")
    return engines


def discover_plugin_dirs(opk_root: str | Path) -> list[Path]:
    """Every OPK plugin directory with a params.json, sorted by name."""
    root = Path(opk_root) / "plugins"
    if not root.is_dir():
        return []
    return sorted((p for p in root.iterdir() if (p / "params.json").exists()), key=lambda p: p.name)


def engine_catalog(engines: Iterable[EngineSchema]) -> dict[str, dict[str, Any]]:
    """Compact description of loaded engines, used in reports."""
    return {
        engine.id: {
            "name": engine.name,
            "params": len(engine),
            "families": engine.families(),
        }
        for engine in engines
    }
