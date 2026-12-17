"""Style vocabulary and the sound-design rule layer.

The generator does not roll every knob uniformly. It first samples a *trait*
vector for a style (brightness, transient, motion, space, grit, width,
low-end, density, wildness), then maps those traits onto parameter families
and roles. This is what keeps a "bass" patch bass-like while still exploring.

Everything is deterministic for a given RNG stream.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any

from .rng import Rng, clamp, clamp01
from .schema import OPK_ENGINE_DIRS, EngineSchema, ParamSpec

TRAIT_NAMES: tuple[str, ...] = (
    "brightness",
    "resonance",
    "grit",
    "transient",
    "motion",
    "space",
    "width",
    "lowend",
    "density",
    "wildness",
)

# Base trait ranges per musical archetype: (low, high).
ARCHETYPE_TRAITS: dict[str, dict[str, tuple[float, float]]] = {
    "keys": {
        "brightness": (0.45, 0.70), "resonance": (0.15, 0.40),
        "grit": (0.10, 0.35), "transient": (0.60, 0.85),
        "motion": (0.10, 0.40), "space": (0.25, 0.55),
        "width": (0.30, 0.60), "lowend": (0.35, 0.60),
        "density": (0.20, 0.45), "wildness": (0.05, 0.20),
    },
    "pad": {
        "brightness": (0.35, 0.65), "resonance": (0.10, 0.35),
        "grit": (0.05, 0.25), "transient": (0.05, 0.25),
        "motion": (0.30, 0.65), "space": (0.45, 0.80),
        "width": (0.50, 0.85), "lowend": (0.30, 0.55),
        "density": (0.35, 0.65), "wildness": (0.10, 0.35),
    },
    "bass": {
        "brightness": (0.15, 0.45), "resonance": (0.10, 0.40),
        "grit": (0.25, 0.65), "transient": (0.55, 0.90),
        "motion": (0.05, 0.30), "space": (0.05, 0.25),
        "width": (0.05, 0.25), "lowend": (0.60, 0.90),
        "density": (0.15, 0.40), "wildness": (0.05, 0.25),
    },
    "pluck": {
        "brightness": (0.50, 0.80), "resonance": (0.20, 0.50),
        "grit": (0.10, 0.40), "transient": (0.80, 1.00),
        "motion": (0.15, 0.45), "space": (0.20, 0.50),
        "width": (0.25, 0.55), "lowend": (0.20, 0.45),
        "density": (0.20, 0.45), "wildness": (0.10, 0.30),
    },
    "lead": {
        "brightness": (0.55, 0.85), "resonance": (0.15, 0.45),
        "grit": (0.20, 0.55), "transient": (0.55, 0.85),
        "motion": (0.25, 0.55), "space": (0.20, 0.50),
        "width": (0.30, 0.60), "lowend": (0.25, 0.50),
        "density": (0.25, 0.50), "wildness": (0.10, 0.35),
    },
    "texture": {
        "brightness": (0.20, 0.70), "resonance": (0.10, 0.50),
        "grit": (0.10, 0.50), "transient": (0.10, 0.50),
        "motion": (0.50, 0.90), "space": (0.50, 0.90),
        "width": (0.40, 0.80), "lowend": (0.15, 0.45),
        "density": (0.40, 0.70), "wildness": (0.30, 0.60),
    },
    "seq": {
        "brightness": (0.40, 0.75), "resonance": (0.20, 0.50),
        "grit": (0.20, 0.55), "transient": (0.65, 0.95),
        "motion": (0.55, 0.90), "space": (0.25, 0.55),
        "width": (0.30, 0.60), "lowend": (0.25, 0.50),
        "density": (0.40, 0.70), "wildness": (0.15, 0.40),
    },
    "fx": {
        "brightness": (0.20, 0.80), "resonance": (0.20, 0.60),
        "grit": (0.20, 0.60), "transient": (0.10, 0.60),
        "motion": (0.60, 1.00), "space": (0.60, 1.00),
        "width": (0.40, 0.80), "lowend": (0.10, 0.40),
        "density": (0.50, 0.85), "wildness": (0.40, 0.80),
    },
    "organ": {
        "brightness": (0.40, 0.70), "resonance": (0.05, 0.25),
        "grit": (0.05, 0.30), "transient": (0.60, 0.90),
        "motion": (0.10, 0.35), "space": (0.25, 0.55),
        "width": (0.35, 0.65), "lowend": (0.35, 0.60),
        "density": (0.20, 0.40), "wildness": (0.05, 0.20),
    },
    "bell": {
        "brightness": (0.55, 0.85), "resonance": (0.10, 0.35),
        "grit": (0.02, 0.20), "transient": (0.75, 1.00),
        "motion": (0.10, 0.40), "space": (0.35, 0.70),
        "width": (0.35, 0.65), "lowend": (0.15, 0.40),
        "density": (0.20, 0.45), "wildness": (0.10, 0.30),
    },
    "brass": {
        "brightness": (0.45, 0.75), "resonance": (0.10, 0.35),
        "grit": (0.15, 0.40), "transient": (0.45, 0.75),
        "motion": (0.15, 0.40), "space": (0.20, 0.50),
        "width": (0.30, 0.60), "lowend": (0.30, 0.55),
        "density": (0.20, 0.45), "wildness": (0.05, 0.20),
    },
}


@dataclass(frozen=True)
class Style:
    id: str
    label: str
    archetype: str
    traits: dict[str, tuple[float, float]]
    sustain: tuple[float, float] = (0.35, 0.85)
    preferred_waves: tuple[str, ...] = ()
    preferred_filter: tuple[str, ...] = ()
    bpm: tuple[int, int] = (70, 150)
    weight: float = 1.0
    notes: str = ""

    def trait_targets(self, rng: Rng) -> dict[str, float]:
        """Sample a personality, biased toward the edges of each style range.

        Uniform sampling collapses toward the middle of the descriptor space
        once values are averaged over many parameters. Drawing a quarter of the
        traits from the low band and a quarter from the high band keeps the
        bank full of clear personalities instead of mild variations.
        """
        targets: dict[str, float] = {}
        for name in TRAIT_NAMES:
            lo, hi = self.traits.get(name, ARCHETYPE_TRAITS[self.archetype].get(name, (0.2, 0.6)))
            span = hi - lo
            roll = rng.next()
            if roll < 0.25:
                value = rng.range(lo, lo + span * 0.3)
            elif roll > 0.75:
                value = rng.range(hi - span * 0.3, hi)
            else:
                value = rng.range(lo, hi)
            targets[name] = value
        return targets


@dataclass(frozen=True)
class EngineStyles:
    engine: str
    styles: tuple[Style, ...]

    def by_id(self, style_id: str) -> Style | None:
        for style in self.styles:
            if style.id == style_id:
                return style
        return None

    def pick(self, rng: Rng, exclude: Iterable[str] = ()) -> Style:
        excluded = set(exclude)
        pool = [style for style in self.styles if style.id not in excluded]
        if not pool:
            pool = list(self.styles)
        return rng.weighted((style, style.weight) for style in pool)


def _style(style_id: str, label: str, archetype: str, **kwargs: Any) -> Style:
    base = dict(ARCHETYPE_TRAITS[archetype])
    overrides: dict[str, tuple[float, float]] = kwargs.pop("traits", {})
    base.update(overrides)
    return Style(id=style_id, label=label, archetype=archetype, traits=base, **kwargs)


ENGINE_STYLE_TABLE: dict[str, EngineStyles] = {
    "wavechip": EngineStyles(
        "wavechip",
        (
            _style("chip-lead", "Chip Lead", "lead", preferred_waves=("pulse", "saw"), preferred_filter=("LP",)),
            _style("chip-bass", "Chip Bass", "bass", preferred_waves=("pulse", "tri"), preferred_filter=("LP",)),
            _style("vector-pad", "Vector Pad", "pad", preferred_waves=("tri", "sine"), preferred_filter=("LP", "BP")),
            _style("arcade-arp", "Arcade Arp", "seq", preferred_waves=("pulse", "tri")),
            _style("drift-texture", "Drift Texture", "texture", preferred_waves=("tri", "sine")),
            _style("fuse-fx", "Fuse FX", "fx", preferred_waves=("saw", "pulse")),
            _style("chip-pluck", "Chip Pluck", "pluck", preferred_waves=("pulse", "tri")),
            _style("wave-organ", "Wave Organ", "organ", preferred_waves=("sine", "tri")),
        ),
    ),
    "overlay80": EngineStyles(
        "overlay80",
        (
            _style("poly-analog", "Poly Analog", "brass", preferred_waves=("saw", "pulse"), preferred_filter=("LP24", "LP12")),
            _style("wavetable-pad", "Wavetable Pad", "pad", preferred_waves=("wt",), preferred_filter=("LP12", "BP12")),
            _style("string-ensemble", "String Ensemble", "pad", traits={"transient": (0.25, 0.45)}, preferred_waves=("string",)),
            _style("granular-atmos", "Granular Atmos", "texture", preferred_waves=("grain",)),
            _style("quad-layer", "Quad Layer", "pad", traits={"density": (0.55, 0.85)}, preferred_waves=("wt", "saw", "string", "grain")),
            _style("arp-seq", "Arp Sequence", "seq", preferred_waves=("pulse", "saw")),
            _style("analog-bass", "Analog Bass", "bass", preferred_waves=("saw", "pulse"), preferred_filter=("LP24",)),
            _style("wavetable-lead", "Wavetable Lead", "lead", preferred_waves=("wt", "saw"), preferred_filter=("LP12", "BP12")),
        ),
    ),
    "perry": EngineStyles(
        "perry",
        (
            _style("lofi-keys", "Lo-Fi Keys", "keys", preferred_waves=("tri", "saw"), preferred_filter=("LP",)),
            _style("pad", "Pad", "pad", preferred_waves=("saw", "tri")),
            _style("bass", "Bass", "bass", preferred_waves=("saw", "pulse"), preferred_filter=("LP",)),
            _style("pluck", "Pluck", "pluck", preferred_waves=("saw", "pulse")),
            _style("lead", "Lead", "lead", preferred_waves=("saw", "pulse")),
            _style("texture", "Texture", "texture", preferred_waves=("sine", "tri")),
            _style("seq", "Sequence", "seq", preferred_waves=("saw", "pulse")),
            _style("fx", "FX", "fx", preferred_waves=("sine", "tri", "saw")),
        ),
    ),
}


def styles_for(engine: str) -> EngineStyles:
    if engine not in ENGINE_STYLE_TABLE:
        raise KeyError(f"no style table for engine '{engine}'")
    return ENGINE_STYLE_TABLE[engine]


def styles_for_schema(
    schema: EngineSchema,
    category: str = "synth",
    fx_units: tuple[str, ...] = (),
) -> EngineStyles:
    """Style vocabulary for any instrument, not just the three synths.

    Known synths keep their curated table. Effects get one style per FX unit
    they actually expose; drums and generic synths get a compact archetype set.
    """
    if schema.id in ENGINE_STYLE_TABLE:
        return ENGINE_STYLE_TABLE[schema.id]
    for alias, directory in OPK_ENGINE_DIRS.items():
        if directory == schema.id and alias in ENGINE_STYLE_TABLE:
            return ENGINE_STYLE_TABLE[alias]
    if category == "effect":
        units = fx_units or ("reverb", "delay", "chorus", "tape")
        styles = tuple(
            _style(
                f"{unit}-shape",
                f"{unit.title()} Shape",
                "texture" if unit in ("reverb", "chorus", "delay", "phaser", "flanger") else "fx",
            )
            for unit in units[:6]
        )
        return EngineStyles(schema.id, styles)
    if category == "drum":
        return EngineStyles(
            schema.id,
            (
                _style("punch", "Punch", "pluck"),
                _style("deep", "Deep", "bass"),
                _style("lofi", "Lo-Fi", "keys"),
                _style("metallic", "Metallic", "bell"),
            ),
        )
    return EngineStyles(
        schema.id,
        (
            _style("keys", "Keys", "keys"),
            _style("pad", "Pad", "pad"),
            _style("bass", "Bass", "bass"),
            _style("pluck", "Pluck", "pluck"),
            _style("lead", "Lead", "lead"),
            _style("texture", "Texture", "texture"),
            _style("seq", "Sequence", "seq"),
            _style("fx", "FX", "fx"),
        ),
    )


# ---------------------------------------------------------------------------
# Parameter assignment
# ---------------------------------------------------------------------------

_FX_WEIGHTS: tuple[tuple[str, float], ...] = (
    ("reverb", 1.0),
    ("delay", 0.85),
    ("chorus", 0.6),
    ("dist", 0.55),
    ("tape", 0.5),
    ("vinyl", 0.5),
    ("phaser", 0.45),
    ("flanger", 0.45),
    ("glitch", 0.4),
    ("reverse", 0.35),
    ("comp", 0.3),
    ("eq", 0.3),
)

_SIGNATURE_HINTS: tuple[str, ...] = (
    "fuse", "chip", "variant", "family", "mod", "matrix", "lfo", "macro",
    "arp", "wave", "frame", "vector", "algo", "lfsr", "curve", "mode",
)

# Musical value ranges per archetype. These are real units (Hz / seconds),
# converted back through each parameter's own skew so the same rule works for
# Wavechip's 20..20000 Hz skewed cutoff and Overlay 80's 0..100 UI cutoff.
_CUTOFF_HZ: dict[str, tuple[float, float]] = {
    "bass": (90, 700),
    "keys": (700, 4500),
    "pad": (500, 5500),
    "pluck": (1200, 9000),
    "lead": (1200, 9000),
    "texture": (300, 7500),
    "seq": (700, 7000),
    "fx": (200, 12000),
    "organ": (1200, 7000),
    "bell": (2000, 10000),
    "brass": (900, 6000),
}
_ATTACK_S: dict[str, tuple[float, float]] = {
    "bass": (0.001, 0.03),
    "pluck": (0.001, 0.02),
    "keys": (0.003, 0.08),
    "lead": (0.003, 0.12),
    "pad": (0.15, 2.5),
    "texture": (0.03, 1.8),
    "seq": (0.001, 0.05),
    "fx": (0.001, 1.8),
    "organ": (0.002, 0.05),
    "bell": (0.001, 0.01),
    "brass": (0.02, 0.25),
}
_DECAY_S: dict[str, tuple[float, float]] = {
    "bass": (0.05, 0.5),
    "pluck": (0.05, 0.45),
    "keys": (0.15, 1.4),
    "lead": (0.08, 0.8),
    "pad": (0.6, 3.5),
    "texture": (0.3, 3.0),
    "seq": (0.05, 0.5),
    "fx": (0.05, 2.5),
    "organ": (0.05, 0.5),
    "bell": (0.2, 1.8),
    "brass": (0.1, 0.8),
}
_RELEASE_S: dict[str, tuple[float, float]] = {
    "bass": (0.04, 0.3),
    "pluck": (0.06, 0.4),
    "keys": (0.15, 0.9),
    "lead": (0.1, 0.7),
    "pad": (0.7, 4.5),
    "texture": (0.4, 3.5),
    "seq": (0.05, 0.35),
    "fx": (0.2, 4.0),
    "organ": (0.05, 0.4),
    "bell": (0.2, 1.5),
    "brass": (0.1, 0.8),
}


def _is_hz(param: ParamSpec) -> bool:
    if param.unit.lower() == "hz":
        return True
    return param.maximum >= 1000 and any(
        needle in param.id.lower() for needle in ("cutoff", "frequency", "_freq")
    )


def _is_seconds(param: ParamSpec) -> bool:
    if param.unit.lower() in ("s", "sec", "seconds"):
        return True
    if "second" in param.id.lower():
        return True
    # Envelope-shaped parameter on a seconds scale (0..8, 0..16, ...).
    return param.role in ("attack", "decay", "release") and 0 < param.maximum <= 32 and param.minimum < 1


def _to_norm(param: ParamSpec, value: float) -> float:
    """Normalise a value that may sit outside the parameter's declared range."""
    if param.span <= 0:
        return 0.5
    raw = clamp01((param.clamp(value) - param.minimum) / param.span)
    return raw ** (1.0 / param.skew) if param.skew not in (0.0, 1.0) else raw


def _time_target(param: ParamSpec, role: str, style: Style, traits: dict[str, float], rng: Rng) -> float:
    table = {"attack": _ATTACK_S, "decay": _DECAY_S, "release": _RELEASE_S}[role]
    lo, hi = table.get(style.archetype, (0.01, 1.0))
    if role == "attack":
        fraction = clamp01(1.0 - traits["transient"])
    elif role == "decay":
        fraction = clamp01(0.25 + 0.75 * (1.0 - traits["transient"]))
    else:
        fraction = clamp01(0.2 + (1.0 - traits["transient"]) * 0.35 + traits["space"] * 0.45)
    seconds = lo * (hi / lo) ** fraction * rng.range(0.85, 1.18)
    return _to_norm(param, seconds)


def _fx_weight(param: ParamSpec) -> float:
    haystack = param.id.lower()
    for needle, weight in _FX_WEIGHTS:
        if needle in haystack:
            return weight
    return 0.4


def _choice_index(param: ParamSpec, style: Style, traits: dict[str, float], rng: Rng) -> int:
    count = int(round(param.maximum - param.minimum)) + 1
    if param.options:
        count = len(param.options)
    if count <= 1:
        return int(param.minimum)
    default_index = int(round(param.default - param.minimum))

    haystack = f"{param.id} {param.name}".lower()
    if "wave" in haystack and style.preferred_waves:
        for preferred in style.preferred_waves:
            for index, label in enumerate(param.options):
                if preferred in label.lower():
                    return index
    if "filter" in haystack and style.preferred_filter:
        for preferred in style.preferred_filter:
            for index, label in enumerate(param.options):
                if preferred.lower() in label.lower():
                    return index
    if "mode" in haystack and style.preferred_filter:
        for preferred in style.preferred_filter:
            for index, label in enumerate(param.options):
                if preferred.lower() in label.lower():
                    return index

    if rng.chance(0.35 + traits["wildness"] * 0.5):
        return rng.int_range(0, count - 1)
    return default_index


def _bool_value(param: ParamSpec, style: Style, traits: dict[str, float], rng: Rng) -> bool:
    haystack = f"{param.id} {param.name}".lower()
    if any(needle in haystack for needle in ("reverb", "delay", "chorus")):
        return rng.chance(0.15 + traits["space"] * 0.85)
    if any(needle in haystack for needle in ("dist", "drive", "sat", "crush", "fold")):
        return rng.chance(0.08 + traits["grit"] * 0.85)
    if any(needle in haystack for needle in ("lfo", "mod", "drift")):
        return rng.chance(0.15 + traits["motion"] * 0.8)
    if "arp" in haystack:
        return rng.chance(0.05 + traits["motion"] * 0.7) if style.archetype in ("seq", "texture", "fx") else rng.chance(0.08)
    if any(needle in haystack for needle in ("osc", "filter", "wave", "chip", "fuse")):
        return rng.chance(0.75 + traits["wildness"] * 0.2)
    if any(needle in haystack for needle in ("enabled", "enable", "on")):
        return rng.chance(0.25 + traits["density"] * 0.6)
    return rng.chance(0.3 + traits["density"] * 0.5)


def _role_target(role: str, family: str, param: ParamSpec, style: Style, traits: dict[str, float], rng: Rng) -> float | None:
    """Normalised 0..1 target for a parameter role, or None to keep default."""
    jitter = lambda amount=0.06: (rng.next() * 2 - 1) * amount  # noqa: E731
    archetype = style.archetype

    if role == "cutoff":
        if _is_hz(param):
            lo, hi = _CUTOFF_HZ.get(archetype, (300, 8000))
            fraction = clamp01(0.12 + traits["brightness"] * 0.88)
            return _to_norm(param, lo * (hi / lo) ** fraction)
        return clamp01(0.10 + traits["brightness"] * 0.82 + jitter(0.05))
    if role == "resonance":
        return clamp01(traits["resonance"] + jitter(0.05))
    if role == "grit":
        return clamp01(traits["grit"] + jitter(0.06))
    if role in ("attack", "decay", "release"):
        if _is_seconds(param):
            return _time_target(param, role, style, traits, rng)
        if role == "attack":
            return clamp01((1.0 - traits["transient"]) * 0.75 + jitter(0.05))
        if role == "decay":
            return clamp01(0.2 + (1.0 - traits["transient"]) * 0.55 + jitter(0.08))
        return clamp01(0.15 + (1.0 - traits["transient"]) * 0.4 + traits["space"] * 0.3 + jitter(0.06))
    if role == "sustain":
        low, high = style.sustain
        return clamp01(rng.range(low, high))
    if role == "lfo_rate":
        return clamp01(0.15 + traits["motion"] * 0.7 + jitter(0.05))
    if role == "lfo_depth":
        return clamp01(traits["motion"] * 0.85 + jitter(0.05))
    if role == "mix":
        if family == "oscillator":
            return clamp01(0.35 + rng.range(0.0, 0.35))
        weight = _fx_weight(param)
        return clamp01(traits["space"] * weight + jitter(0.05))
    if role == "feedback":
        return clamp01(traits["space"] * 0.55 + jitter(0.05))
    if role == "rate":
        if family == "modulation":
            return clamp01(0.15 + traits["motion"] * 0.7 + jitter(0.05))
        return clamp01(0.2 + traits["motion"] * 0.5 + jitter(0.08))
    if role == "size":
        return clamp01(0.2 + traits["space"] * 0.7 + jitter(0.06))
    if role == "width":
        return clamp01(traits["width"] + jitter(0.05))
    if role == "sub":
        base = traits["lowend"]
        if archetype not in ("bass",):
            base *= 0.65
        return clamp01(base + jitter(0.05))
    if role == "level":
        haystack = param.id.lower()
        if any(needle in haystack for needle in ("crackle", "wow", "flutter", "noise", "vinyl")):
            # Character noise: idiomatic on lo-fi / texture, restrained on
            # clean or bass patches.
            base = 0.08 + traits["grit"] * 0.25
            if archetype in ("keys", "texture", "fx"):
                base += 0.35
            if archetype == "bass":
                base *= 0.5
            return clamp01(base + jitter(0.05))
        if family == "output":
            return clamp01(0.72 + jitter(0.04))
        return clamp01(0.55 + traits["density"] * 0.3 + jitter(0.06))
    if role == "portamento":
        if archetype in ("lead", "bass", "pad"):
            return clamp01(0.1 + traits["motion"] * 0.35)
        return 0.0
    if role == "macro":
        return clamp01(traits["motion"] * 0.8 + jitter(0.05))
    if role == "mod_depth":
        return clamp01(traits["motion"] * 0.85 + jitter(0.05))
    return None


def _sample_values(
    schema: EngineSchema,
    style: Style,
    traits: dict[str, float],
    rng: Rng,
) -> dict[str, Any]:
    values: dict[str, Any] = {}
    for param in schema:
        role = param.role
        family = param.family

        if param.kind == "choice":
            values[param.id] = param.coerce(
                param.minimum + _choice_index(param, style, traits, rng)
            )
            continue
        if param.kind == "bool":
            values[param.id] = param.coerce(1.0 if _bool_value(param, style, traits, rng) else 0.0)
            continue

        target = _role_target(role, family, param, style, traits, rng)
        if target is None:
            # Untouched by the role layer: keep the default, with an occasional
            # wildcard so obscure corners of a plugin still get explored.
            if rng.chance(traits["wildness"] * 0.35):
                target = rng.next()
            else:
                values[param.id] = param.coerce(param.default)
                continue
        if param.kind == "int":
            count = int(round(param.maximum - param.minimum))
            index = int(round(clamp01(target) * count))
            values[param.id] = param.coerce(param.minimum + index)
        else:
            values[param.id] = param.coerce(param.denormalize(target))

    _signature_pass(schema, values, style, traits, rng)
    return values


def _signature_pass(
    schema: EngineSchema,
    values: dict[str, Any],
    style: Style,
    traits: dict[str, float],
    rng: Rng,
) -> None:
    """Force two or three distinctive moves so no preset is generic."""
    pool = [
        param
        for param in schema
        if any(hint in f"{param.id} {param.name}".lower() for hint in _SIGNATURE_HINTS)
        and param.kind in ("continuous", "choice", "int")
    ]
    if not pool:
        return
    moves = 2 + (1 if rng.chance(traits["wildness"]) else 0)
    for param in rng.shuffle(pool)[:moves]:
        if param.kind == "choice":
            count = len(param.options) or int(round(param.maximum - param.minimum)) + 1
            index = rng.int_range(0, max(0, count - 1))
            values[param.id] = param.coerce(param.minimum + index)
        elif param.kind == "int":
            values[param.id] = param.coerce(rng.int_range(int(param.minimum), int(param.maximum)))
        else:
            values[param.id] = param.coerce(param.denormalize(rng.range(0.2, 0.95)))


def _scaled(param: ParamSpec, value: Any, factor: float) -> Any:
    current = float(value)
    return param.coerce(param.minimum + (current - param.minimum) * clamp(factor, 0.0, 1.0))


def _constrain(
    schema: EngineSchema,
    values: dict[str, Any],
    style: Style,
    traits: dict[str, float],
    rng: Rng,
) -> None:
    """Musical guard rails applied after sampling."""
    by_id = schema.params

    def norm(param_id: str) -> float | None:
        param = by_id.get(param_id)
        if param is None or param_id not in values:
            return None
        return param.normalize(float(values[param_id]))

    def set_norm(param_id: str, position: float) -> None:
        param = by_id.get(param_id)
        if param is not None:
            values[param_id] = param.coerce(param.denormalize(position))

    # Wetness budget: reverb + delay + chorus mixes together stay usable.
    wet_params = [
        p for p in schema
        if p.family == "fx" and p.role == "mix" and any(
            needle in p.id.lower() for needle in ("reverb", "delay", "chorus")
        )
    ]
    wet_total = sum(norm(p.id) or 0.0 for p in wet_params)
    if wet_total > 1.65 and wet_total > 0:
        factor = 1.65 / wet_total
        for param in wet_params:
            set_norm(param.id, (norm(param.id) or 0.0) * factor)

    # Harshness: bright + resonant + driven is the classic ear-splitter.
    cutoff = next((norm(p.id) for p in schema.by_role("cutoff") if norm(p.id) is not None), None)
    reso = next((norm(p.id) for p in schema.by_role("resonance") if norm(p.id) is not None), None)
    drive = next((norm(p.id) for p in schema.by_role("grit") if norm(p.id) is not None), None)
    if cutoff is not None and reso is not None and drive is not None:
        harshness = cutoff * reso * drive
        if harshness > 0.42:
            for param in schema.by_role("grit"):
                set_norm(param.id, (norm(param.id) or 0.0) * 0.7)
            for param in schema.by_role("resonance"):
                set_norm(param.id, (norm(param.id) or 0.0) * 0.85)

    # Role-shaped envelope sanity.
    if style.archetype == "pad":
        for param in schema.by_role("attack"):
            current = norm(param.id)
            if current is not None and current < 0.3:
                set_norm(param.id, rng.range(0.32, 0.6))
        for param in schema.by_role("release"):
            current = norm(param.id)
            if current is not None and current < 0.35:
                set_norm(param.id, rng.range(0.4, 0.75))
    if style.archetype == "pluck":
        for param in schema.by_role("attack"):
            current = norm(param.id)
            set_norm(param.id, min(current if current is not None else 0.1, 0.16))
        for param in schema.by_role("sustain"):
            current = norm(param.id)
            set_norm(param.id, min(current if current is not None else 0.3, 0.45))
    if style.archetype == "bass":
        for param in schema.by_role("width"):
            current = norm(param.id)
            set_norm(param.id, min(current if current is not None else 0.2, 0.3))
        for param in schema.by_role("sub"):
            current = norm(param.id)
            set_norm(param.id, max(current if current is not None else 0.5, 0.55))

    # Output safety: audible but never slamming.
    output_params = [
        p for p in schema
        if p.family == "output" and p.kind == "continuous" and p.role in ("level", "other")
    ]
    for param in output_params:
        position = norm(param.id)
        if position is None:
            continue
        if any(needle in param.id.lower() for needle in ("master", "volume", "gain", "output")):
            set_norm(param.id, clamp(position, 0.62, 0.85))

    # Never ship a silent patch.
    moved = sum(
        1 for p in schema
        if abs(float(values[p.id]) - p.default) > max(1e-9, p.span * 0.02)
    )
    if moved < 8:
        for param in rng.shuffle([p for p in schema if p.kind == "continuous"])[:10]:
            values[param.id] = param.coerce(param.denormalize(rng.range(0.3, 0.8)))


def generate_candidate(
    schema: EngineSchema,
    style: Style,
    rng: Rng,
    bias: dict[str, float] | None = None,
) -> tuple[dict[str, Any], dict[str, float]]:
    """One coherent candidate: sampled traits -> parameters -> guard rails."""
    traits = style.trait_targets(rng)
    if bias:
        traits = {key: clamp01(value + bias.get(key, 0.0)) for key, value in traits.items()}
    values = _sample_values(schema, style, traits, rng)
    _constrain(schema, values, style, traits, rng)
    return values, traits
