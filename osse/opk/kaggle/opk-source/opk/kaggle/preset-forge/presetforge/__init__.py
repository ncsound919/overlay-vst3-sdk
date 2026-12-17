"""Preset Forge - diversity-aware generative preset design for OPK synths.

The forge reads a plugin's ``params.json`` / ``surface.json`` schema and
generates complete, valid parameter maps rather than hand-picked presets.
Selection is driven by a MAP-Elites style archive over perceptual descriptors,
so a batch spreads across the sound space instead of collapsing onto one
region.

Engine adapters are pure schema readers: nothing here is synth-specific
except the style vocabulary in :mod:`presetforge.design`.
"""

from __future__ import annotations

__version__ = "0.1.0"

from .archive import Archive, ArchiveEntry
from .brief import Brief, parse_brief
from .catalog import (
    InstrumentProfile,
    build_catalog,
    catalog_markdown,
    catalog_prompt,
    resolve_instrument,
)
from .design import EngineStyles, Style, styles_for
from .forge import Bank, ForgeConfig, Preset, forge, forge_all
from .schema import EngineSchema, ParamSpec, load_engine, load_opk_engines
from .transfer import TransferResult, transfer

__all__ = [
    "__version__",
    "Archive",
    "ArchiveEntry",
    "Bank",
    "Brief",
    "EngineSchema",
    "EngineStyles",
    "ForgeConfig",
    "InstrumentProfile",
    "ParamSpec",
    "Preset",
    "Style",
    "TransferResult",
    "build_catalog",
    "catalog_markdown",
    "catalog_prompt",
    "forge",
    "forge_all",
    "load_engine",
    "load_opk_engines",
    "parse_brief",
    "resolve_instrument",
    "styles_for",
    "transfer",
]
