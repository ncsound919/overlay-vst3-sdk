"""Fleet-wide instrument catalog.

Every OPK plugin declares its controls in ``params.json``. This module turns
that declaration into an instrument profile the generative systems can reason
about: category, capabilities, FX units, semantic roles and the styles that fit
it. One vocabulary, every instrument - so a brief, a preset or an LLM prompt
means the same thing whether it targets Wavechip, Overlay 80, Perry Synth or an
effect like Overlay Reverb.
"""

from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Iterable

from .design import EngineStyles, styles_for_schema
from .schema import EngineSchema, ParamSpec, discover_plugin_dirs, load_engine

# FX unit vocabulary: key -> (label, id/group needles).
FX_UNITS: dict[str, tuple[str, tuple[str, ...]]] = {
    "reverb": ("Reverb", ("reverb",)),
    "delay": ("Delay", ("delay", "echo")),
    "chorus": ("Chorus", ("chorus", "ensemble")),
    "phaser": ("Phaser", ("phaser",)),
    "flanger": ("Flanger", ("flanger",)),
    "tape": ("Tape", ("tape",)),
    "drift": ("Drift", ("drift", "wobble")),
    "vinyl": ("Vinyl", ("vinyl", "crackle", "wow", "flutter")),
    "glitch": ("Glitch", ("glitch", "stutter")),
    "reverse": ("Reverse", ("reverse",)),
    "compressor": ("Compressor", ("compress", "comp_")),
    "eq": ("EQ", ("eq_", "_eq", "equalizer")),
    "filter": ("Filter", ("filter",)),
    "distortion": ("Drive", ("distort", "drive", "saturat", "overdrive")),
}

_CATEGORY_HINTS: tuple[tuple[str, tuple[str, ...]], ...] = (
    ("drum", ("drum", "kick", "snare", "hihat", "hat_", "percussion", "808", "mpc")),
    ("rompler", ("rompler", "mellotron", "piano", "orchestra", "sample")),
    ("effect", ("reverb", "delay", "channel_strip", "channel-strip", "modulator", "master", "lo-fi", "lofi", "temporal")),
)


@dataclass(frozen=True)
class FxUnit:
    id: str
    label: str
    params: tuple[str, ...]

    def to_dict(self) -> dict[str, Any]:
        return {"id": self.id, "label": self.label, "params": list(self.params)}


@dataclass
class InstrumentProfile:
    engine: str
    name: str
    directory: str
    plugin_dir: Path
    category: str
    param_count: int
    capabilities: tuple[str, ...]
    families: dict[str, int]
    fx_units: tuple[FxUnit, ...]
    roles: dict[str, tuple[str, ...]]
    styles: EngineStyles
    schema: EngineSchema = field(repr=False, compare=False)

    def has(self, capability: str) -> bool:
        return capability in self.capabilities

    def fx_ids(self) -> tuple[str, ...]:
        return tuple(unit.id for unit in self.fx_units)

    def style_ids(self) -> tuple[str, ...]:
        return tuple(style.id for style in self.styles.styles)

    def to_dict(self) -> dict[str, Any]:
        return {
            "engine": self.engine,
            "name": self.name,
            "directory": self.directory,
            "category": self.category,
            "paramCount": self.param_count,
            "capabilities": list(self.capabilities),
            "families": self.families,
            "fxUnits": [unit.to_dict() for unit in self.fx_units],
            "roles": {role: list(params) for role, params in self.roles.items()},
            "styles": [style.id for style in self.styles.styles],
        }


def _matches(param: ParamSpec, needles: Iterable[str]) -> bool:
    haystack = f"{param.id} {param.group}".lower()
    return any(needle in haystack for needle in needles)


def _detect_fx_units(schema: EngineSchema) -> tuple[FxUnit, ...]:
    units: list[FxUnit] = []
    instrument_name = f"{schema.id} {schema.name}".lower()
    dedicated_unit = next((unit_id for unit_id in FX_UNITS if unit_id in instrument_name), None)
    for unit_id, (label, needles) in FX_UNITS.items():
        dedicated = unit_id == dedicated_unit
        if dedicated:
            # A dedicated effect (Nexus Reverb, Overlay Delay) owns its whole
            # parameter set; the generic id needles miss names like `pre_delay`.
            needles = needles + (unit_id,)
        params = tuple(
            p.id
            for p in schema
            if (p.family == "fx" or dedicated)
            and (dedicated or _matches(p, needles))
        )
        if dedicated_unit and not dedicated and len(params) < 3:
            continue
        if params:
            units.append(FxUnit(unit_id, label, params))
    return tuple(units)


def _detect_capabilities(schema: EngineSchema, families: dict[str, int], fx_units: tuple[FxUnit, ...]) -> tuple[str, ...]:
    caps: set[str] = set()
    ids = " ".join(p.id for p in schema).lower()
    if any(p.family == "filter" and p.role == "cutoff" for p in schema):
        caps.add("filter")
    if any(p.role == "attack" for p in schema):
        caps.add("envelope")
    if "lfo" in ids:
        caps.add("lfo")
    if "arp" in ids:
        caps.add("arp")
    if any("matrix" in p.id for p in schema):
        caps.add("mod-matrix")
    if any("macro" in p.id for p in schema):
        caps.add("macros")
    if "unison" in ids:
        caps.add("unison")
    if "sub_level" in ids or "sublevel" in ids:
        caps.add("sub")
    if "_fm_" in ids or "fm_" in ids:
        caps.add("fm")
    if "wavetable" in ids or "frame" in ids:
        caps.add("wavetable")
    if "chip" in ids or "fuse" in ids:
        caps.add("chip")
    if "grain" in ids:
        caps.add("granular")
    if "string" in ids or "resonat" in ids:
        caps.add("physical")
    if "sample" in ids or "oneshot" in ids:
        caps.add("sampler")
    if "drift" in ids:
        caps.add("drift")
    if families.get("fx", 0) >= 4:
        caps.add("fx-rack")
    if any(unit.id == "eq" for unit in fx_units):
        caps.add("eq")
    if any(unit.id == "compressor" for unit in fx_units):
        caps.add("compressor")
    if families.get("modulation", 0) >= 2:
        caps.add("modulation")
    return tuple(sorted(caps))


def _detect_category(schema: EngineSchema, families: dict[str, int], capabilities: tuple[str, ...]) -> str:
    text = f"{schema.id} {schema.name}".lower()
    if families.get("oscillator", 0) >= 5 and ("envelope" in capabilities or "filter" in capabilities):
        return "synth"
    for category, hints in _CATEGORY_HINTS:
        if any(hint in text for hint in hints):
            return category
    if families.get("fx", 0) >= max(4, len(schema) * 0.3):
        return "effect"
    if families.get("oscillator", 0) >= 3:
        return "synth"
    return "utility"


def _detect_roles(schema: EngineSchema) -> dict[str, tuple[str, ...]]:
    roles: dict[str, list[str]] = {}
    for param in schema:
        roles.setdefault(param.role, []).append(param.id)
    return {role: tuple(params) for role, params in sorted(roles.items())}


def build_profile(schema: EngineSchema, engine: str | None = None) -> InstrumentProfile:
    families = schema.families()
    fx_units = _detect_fx_units(schema)
    capabilities = _detect_capabilities(schema, families, fx_units)
    category = _detect_category(schema, families, capabilities)
    styles = styles_for_schema(schema, category, tuple(unit.id for unit in fx_units))
    return InstrumentProfile(
        engine=engine or schema.id,
        name=schema.name,
        directory=schema.source_dir.name,
        plugin_dir=schema.source_dir,
        category=category,
        param_count=len(schema),
        capabilities=capabilities,
        families=families,
        fx_units=fx_units,
        roles=_detect_roles(schema),
        styles=styles,
        schema=schema,
    )


def build_catalog(opk_root: str | Path) -> dict[str, InstrumentProfile]:
    """Profile every OPK plugin that declares a params.json."""
    from .schema import OPK_ENGINE_DIRS

    reverse = {directory: alias for alias, directory in OPK_ENGINE_DIRS.items()}
    catalog: dict[str, InstrumentProfile] = {}
    for plugin_dir in discover_plugin_dirs(opk_root):
        engine = reverse.get(plugin_dir.name, plugin_dir.name)
        schema = load_engine(opk_root, engine)
        catalog[engine] = build_profile(schema, engine)
    return catalog


def resolve_instrument(catalog: dict[str, InstrumentProfile], query: str) -> InstrumentProfile:
    """Fuzzy-resolve 'overlay 80', 'wavechip', 'perry', 'Overlay Reverb', ..."""
    needle = query.strip().lower().replace("_", " ").replace("-", " ")
    exact = [
        profile
        for profile in catalog.values()
        if needle in (
            profile.engine.lower().replace("_", " ").replace("-", " "),
            profile.name.lower().replace("_", " ").replace("-", " "),
            profile.directory.lower().replace("_", " ").replace("-", " "),
        )
    ]
    if exact:
        return exact[0]
    partial = [
        profile
        for profile in catalog.values()
        if needle
        and (
            needle in profile.engine.lower()
            or needle in profile.name.lower()
            or needle in profile.directory.lower()
        )
    ]
    if len(partial) == 1:
        return partial[0]
    if partial:
        names = ", ".join(profile.name for profile in partial[:12])
        raise KeyError(f"'{query}' is ambiguous: {names}")
    known = ", ".join(sorted(profile.name for profile in catalog.values()))
    raise KeyError(f"no instrument matches '{query}'. Known: {known}")


def catalog_to_dict(catalog: dict[str, InstrumentProfile]) -> dict[str, Any]:
    return {
        "schemaVersion": 1,
        "format": "opk.instrument.catalog",
        "instruments": {engine: profile.to_dict() for engine, profile in catalog.items()},
    }


def catalog_markdown(catalog: dict[str, InstrumentProfile]) -> str:
    lines = [
        "# OPK instrument catalog",
        "",
        f"{len(catalog)} instruments with declared parameter schemas.",
        "",
        "| instrument | category | params | capabilities | FX units | styles |",
        "|---|---|---|---|---|---|",
    ]
    for profile in sorted(catalog.values(), key=lambda p: (p.category, p.name.lower())):
        caps = ", ".join(profile.capabilities)
        fx = ", ".join(profile.fx_ids()) or "-"
        styles = ", ".join(profile.style_ids()[:6])
        lines.append(
            f"| {profile.name} | {profile.category} | {profile.param_count} | {caps} | {fx} | {styles} |"
        )
    return "\n".join(lines) + "\n"


def catalog_prompt(catalog: dict[str, InstrumentProfile], max_controls: int = 28) -> str:
    """A compact, LLM-ready description of every instrument and its controls."""
    lines = ["INSTRUMENT CATALOG (every sound design target shares this vocabulary):"]
    for profile in sorted(catalog.values(), key=lambda p: (p.category, p.name.lower())):
        lines.append("")
        lines.append(
            f"## {profile.name} [{profile.category}] id={profile.engine} "
            f"params={profile.param_count} caps={','.join(profile.capabilities)}"
        )
        if profile.fx_units:
            lines.append("FX: " + ", ".join(f"{u.label}({len(u.params)})" for u in profile.fx_units))
        for role, params in profile.roles.items():
            if role == "other":
                continue
            shown = ", ".join(params[:max_controls])
            lines.append(f"- {role}: {shown}")
        lines.append("styles: " + ", ".join(profile.style_ids()))
    return "\n".join(lines) + "\n"
