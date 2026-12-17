"""Generation loop: candidate -> score -> archive -> bank.

Selection is novelty-driven. A candidate earns its place by landing in an
unoccupied region of the descriptor grid (or by beating the current occupant),
which is what makes a 64-preset batch cover 64 different corners instead of
64 variations of the first lucky roll.
"""

from __future__ import annotations

import math
from dataclasses import dataclass, field
from typing import Any, Iterable, Sequence
from .archive import Archive
from .descriptors import ARCHIVE_DIMS, Descriptor, describe
from .design import EngineStyles, Style, generate_candidate, styles_for_schema
from .naming import name_for
from .rng import Rng, clamp01
from .schema import EngineSchema, load_opk_engines


@dataclass(frozen=True)
class Preset:
    id: str
    name: str
    engine: str
    style: str
    style_label: str
    seed: int
    score: float
    musicality: float
    novelty: float
    descriptor: Descriptor
    traits: dict[str, float]
    params: dict[str, Any]

    def to_dict(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "name": self.name,
            "engine": self.engine,
            "style": self.style,
            "styleLabel": self.style_label,
            "seed": self.seed,
            "score": round(self.score, 4),
            "musicality": round(self.musicality, 4),
            "novelty": round(self.novelty, 4),
            "descriptors": self.descriptor.as_dict(),
            "traits": {key: round(value, 4) for key, value in self.traits.items()},
            "params": self.params,
        }


@dataclass
class Bank:
    engine: str
    engine_name: str
    seed: int
    presets: list[Preset]
    report: dict[str, Any] = field(default_factory=dict)

    def to_dict(self) -> dict[str, Any]:
        return {
            "schemaVersion": 1,
            "format": "opk.preset.bank",
            "engine": self.engine,
            "engineName": self.engine_name,
            "seed": self.seed,
            "count": len(self.presets),
            "presets": [preset.to_dict() for preset in self.presets],
            "report": self.report,
        }


@dataclass(frozen=True)
class ForgeConfig:
    engine: str
    count: int = 64
    seed: int = 0xC0FFEE
    buckets: int = 4
    candidates: int = 14
    max_attempts: int = 1200
    styles: tuple[str, ...] = ()
    novelty_floor: float = 0.10
    min_musicality: float = 0.55
    trait_bias: dict[str, float] = field(default_factory=dict)
    style_table: EngineStyles | None = None


def musicality(
    schema: EngineSchema,
    values: dict[str, Any],
    descriptor: Descriptor,
    style: Style,
) -> float:
    """How good does this sound design look on paper? 0..1."""
    score = 0.55

    target = {
        dim: (style.traits.get(dim, (0.3, 0.6))[0] + style.traits.get(dim, (0.3, 0.6))[1]) / 2
        for dim in ARCHIVE_DIMS
    }
    mismatch = sum((descriptor[dim] - target[dim]) ** 2 for dim in ARCHIVE_DIMS) / len(ARCHIVE_DIMS)
    score += 0.22 * (1.0 - math.sqrt(mismatch))

    # Ear safety and coherence.
    harshness = descriptor["brightness"] * descriptor["resonance"] * descriptor["grit"]
    if harshness > 0.45:
        score -= (harshness - 0.45) * 0.7
    if descriptor["space"] > 0.85 and style.archetype not in ("pad", "texture", "fx"):
        score -= 0.14
    if descriptor["complexity"] < 0.08:
        score -= 0.30
    if descriptor["complexity"] > 0.85:
        score -= 0.10
    if descriptor["density"] < 0.05 and style.archetype not in ("bass", "pluck"):
        score -= 0.08

    # Style-specific articulation checks.
    if style.archetype == "pluck" and descriptor["transient"] < 0.65:
        score -= 0.20
    if style.archetype == "pad" and descriptor["transient"] > 0.55:
        score -= 0.20
    if style.archetype == "bass" and descriptor["width"] > 0.45:
        score -= 0.20
    if style.archetype not in ("bass",) and descriptor["motion"] < 0.05:
        score -= 0.10
    if style.archetype == "pad" and descriptor["motion"] < 0.1:
        score -= 0.06

    # Validity is checked when a candidate is banked; generation clamps by
    # construction, so paying for a full schema scan on every candidate is waste.
    return clamp01(score)


def _style_pool(styles: EngineStyles, requested: Sequence[str]) -> list[Style]:
    if not requested:
        return list(styles.styles)
    pool = [style for style in styles.styles if style.id in requested]
    if not pool:
        raise KeyError(
            f"no matching styles; known: {', '.join(style.id for style in styles.styles)}"
        )
    return pool


def forge(schema: EngineSchema, config: ForgeConfig) -> Bank:
    styles = _style_pool(
        config.style_table or styles_for_schema(schema),
        config.styles,
    )
    archive: Archive[Preset] = Archive(buckets=config.buckets)
    accepted: list[Preset] = []
    used_names: set[str] = set()
    best_rejected = 0
    style_index = 0
    attempts = 0
    stalls = 0
    floor = config.novelty_floor
    order = Rng(config.seed).shuffle(list(range(len(styles))))

    while len(archive) < config.count and attempts < config.max_attempts:
        style = styles[order[style_index % len(order)]]
        style_index += 1
        attempts += 1

        best: Preset | None = None
        best_score = -1.0
        for candidate_index in range(config.candidates):
            seed = (
                config.seed
                ^ (attempts * 0x9E3779B1)
                ^ (candidate_index * 0x85EBCA6B)
            ) & 0xFFFFFFFF
            rng = Rng(seed)
            values, traits = generate_candidate(schema, style, rng, config.trait_bias)
            descriptor = describe(schema, values)
            quality = musicality(schema, values, descriptor, style)
            novelty = archive.novelty(descriptor)
            score = quality * 0.68 + novelty * 0.32
            if novelty < config.novelty_floor:
                score -= 0.2
            if score <= best_score:
                continue
            preset = Preset(
                id=f"forge-{config.engine}-{len(accepted) + 1:04d}",
                name=name_for(config.engine, style, rng, used_names),
                engine=config.engine,
                style=style.id,
                style_label=style.label,
                seed=seed,
                score=score,
                musicality=quality,
                novelty=novelty,
                descriptor=descriptor,
                traits=traits,
                params=values,
            )
            best = preset
            best_score = score

        if best is None:
            continue
        if best.musicality < config.min_musicality:
            best_rejected += 1
            continue
        if best.novelty < floor:
            # Too close to something already banked: reject and relax the floor
            # slowly so a saturated region cannot deadlock the run.
            best_rejected += 1
            stalls += 1
            if stalls % 10 == 0:
                floor = max(0.05, floor * 0.94)
            continue
        if schema.validate(best.params):
            best_rejected += 1
            continue
        if archive.offer(best.descriptor, best.score, best):
            accepted.append(best)
            stalls = 0
            floor = min(config.novelty_floor, floor * 1.05)
        else:
            best_rejected += 1

    # The bank is the final archive, not the acceptance log: an entry that was
    # later evicted by a better neighbour must not ship alongside it.
    presets = [entry.payload for entry in archive.entries()]
    presets.sort(key=lambda preset: preset.id)
    report = _report(schema, archive, presets, styles, config, attempts, best_rejected)
    return Bank(
        engine=config.engine,
        engine_name=schema.name,
        seed=config.seed,
        presets=presets,
        report=report,
    )


def _report(
    schema: EngineSchema,
    archive: Archive[Preset],
    presets: list[Preset],
    styles: list[Style],
    config: ForgeConfig,
    attempts: int,
    best_rejected: int,
) -> dict[str, Any]:
    style_hist: dict[str, int] = {}
    for preset in presets:
        style_hist[preset.style] = style_hist.get(preset.style, 0) + 1

    means = {
        dim: round(sum(p.descriptor[dim] for p in presets) / len(presets), 4) if presets else 0.0
        for dim in ("brightness", "transient", "motion", "space", "grit", "width", "resonance", "lowend", "density", "complexity")
    }

    pair_distances: list[float] = []
    for i, left in enumerate(presets):
        for right in presets[i + 1:]:
            pair_distances.append(left.descriptor.distance(right.descriptor))

    touched: set[str] = set()
    for preset in presets:
        for param in schema:
            if abs(float(preset.params[param.id]) - param.default) > max(1e-9, param.span * 0.02):
                touched.add(param.id)

    scores = [p.score for p in presets]
    musicalities = [p.musicality for p in presets]
    novelties = [p.novelty for p in presets]
    invalid = sum(1 for p in presets if schema.validate(p.params))

    return {
        "engine": config.engine,
        "engineName": schema.name,
        "parameterCount": len(schema),
        "seed": config.seed,
        "requested": config.count,
        "generated": len(presets),
        "attempts": attempts,
        "archiveCoverage": round(archive.coverage(), 4),
        "archiveCells": len(archive),
        "archiveCapacity": archive.capacity,
        "buckets": archive.buckets,
        "axisCoverage": archive.axis_coverage(),
        "styles": style_hist,
        "stylePool": [style.id for style in styles],
        "descriptorMeans": means,
        "pairwiseDistance": {
            "mean": round(sum(pair_distances) / len(pair_distances), 4) if pair_distances else 0.0,
            "min": round(min(pair_distances), 4) if pair_distances else 0.0,
            "max": round(max(pair_distances), 4) if pair_distances else 0.0,
        },
        "parameterCoverage": {
            "touched": len(touched),
            "total": len(schema),
            "fraction": round(len(touched) / len(schema), 4) if len(schema) else 0.0,
        },
        "score": {
            "mean": round(sum(scores) / len(scores), 4) if scores else 0.0,
            "min": round(min(scores), 4) if scores else 0.0,
            "max": round(max(scores), 4) if scores else 0.0,
        },
        "musicality": {
            "mean": round(sum(musicalities) / len(musicalities), 4) if musicalities else 0.0,
            "min": round(min(musicalities), 4) if musicalities else 0.0,
        },
        "novelty": {
            "mean": round(sum(novelties) / len(novelties), 4) if novelties else 0.0,
            "min": round(min(novelties), 4) if novelties else 0.0,
        },
        "invalidPresets": invalid,
        "archiveRejections": best_rejected,
    }


def forge_all(
    opk_root: str,
    engines: Iterable[str] | None = None,
    count: int = 64,
    seed: int = 0xC0FFEE,
    buckets: int = 4,
) -> dict[str, Bank]:
    schemas = load_opk_engines(opk_root)
    wanted = list(engines) if engines else list(schemas)
    banks: dict[str, Bank] = {}
    for index, engine_id in enumerate(wanted):
        if engine_id not in schemas:
            raise KeyError(f"engine '{engine_id}' not found under {opk_root}")
        banks[engine_id] = forge(
            schemas[engine_id],
            ForgeConfig(
                engine=engine_id,
                count=count,
                seed=(seed + index * 0x9E3779B1) & 0xFFFFFFFF,
                buckets=buckets,
            ),
        )
    return banks
