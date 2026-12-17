#!/usr/bin/env python3
"""Measure the forge against a naive randomizer.

The baseline mimics the old "variant" approach: keep a good patch, jitter a
handful of fields. The forge is judged on the same bank size and the same
descriptor space, so the comparison is about the selection strategy, not the
parameter ranges.

  python compare.py --engine wavechip --count 64 --seed 20261214
"""

from __future__ import annotations

import argparse
import statistics
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from presetforge.archive import Archive
from presetforge.descriptors import ARCHIVE_DIMS, describe
from presetforge.forge import ForgeConfig, forge
from presetforge.rng import Rng
from presetforge.schema import load_engine


def baseline_bank(schema, count: int, seed: int) -> list[dict]:
    """Jitter-around-defaults, the behavior the forge replaces."""
    rng = Rng(seed)
    base = schema.defaults()
    bank = []
    for _ in range(count):
        values = dict(base)
        for param in rng.shuffle(list(schema))[: max(8, len(schema) // 5)]:
            center = param.normalize(param.default)
            values[param.id] = param.coerce(param.denormalize(max(0.0, min(1.0, center + rng.range(-0.35, 0.35)))))
        bank.append(values)
    return bank


def stats(schema, bank: list[dict], buckets: int) -> dict:
    descriptors = [describe(schema, values) for values in bank]
    archive: Archive[int] = Archive(buckets=buckets)
    for index, descriptor in enumerate(descriptors):
        archive.offer(descriptor, 0.5, index)
    pair = []
    for i, left in enumerate(descriptors):
        for right in descriptors[i + 1:]:
            pair.append(left.distance(right))
    axis_std = {
        dim: round(statistics.pstdev([d[dim] for d in descriptors]), 4) for dim in ARCHIVE_DIMS
    }
    return {
        "coverage": round(archive.coverage(), 4),
        "cells": len(archive),
        "pair_mean": round(sum(pair) / len(pair), 4) if pair else 0.0,
        "pair_min": round(min(pair), 4) if pair else 0.0,
        "spread": round(sum(axis_std.values()) / len(axis_std), 4),
        "axis_std": axis_std,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--opk-root", default=str(HERE.parent.parent))
    parser.add_argument("--engine", default="wavechip")
    parser.add_argument("--count", type=int, default=64)
    parser.add_argument("--seed", type=lambda s: int(s, 0), default=0xC0FFEE)
    parser.add_argument("--buckets", type=int, default=4)
    args = parser.parse_args()

    schema = load_engine(args.opk_root, args.engine)
    base = stats(schema, baseline_bank(schema, args.count, args.seed), args.buckets)
    bank = forge(
        schema,
        ForgeConfig(engine=args.engine, count=args.count, seed=args.seed, buckets=args.buckets),
    )
    forged = stats(schema, [preset.params for preset in bank.presets], args.buckets)

    print(f"{schema.name}: {args.count} presets, seed {args.seed}")
    print(f"{'metric':<20}{'baseline':>12}{'forge':>12}")
    for key in ("cells", "coverage", "pair_mean", "pair_min", "spread"):
        print(f"{key:<20}{base[key]:>12}{forged[key]:>12}")
    print()
    print("descriptor std per axis (higher is more diverse)")
    for dim in ARCHIVE_DIMS:
        print(f"  {dim:<12} baseline {base['axis_std'][dim]:.4f}   forge {forged['axis_std'][dim]:.4f}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
