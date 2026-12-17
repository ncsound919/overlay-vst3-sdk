#!/usr/bin/env python3
"""Rank a forge bank from pairwise A/B ratings (Recourse SoundLab loop).

  python rank.py --bank out/wavechip-bank.json --ratings ratings.json --top 16
  python rank.py --bank out/perry-bank.json --ratings ratings.json --out ranked.json

Ratings JSON: [{"a": "<preset id>", "b": "<preset id>", "choice": "A"|"B"|"tie"}]
or {"comparisons": [...]}.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from presetforge.preference import load_comparisons, rank_bank, select_parents


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Rank presets from pairwise ratings")
    parser.add_argument("--bank", required=True, help="bank JSON produced by forge.py")
    parser.add_argument("--ratings", required=True, help="pairwise ratings JSON")
    parser.add_argument("--k", type=float, default=32.0, help="Elo K factor")
    parser.add_argument("--passes", type=int, default=1)
    parser.add_argument("--top", type=int, default=0, help="print only the top N parents")
    parser.add_argument("--out", default="", help="write the standings JSON here")
    args = parser.parse_args(argv)

    bank = json.loads(Path(args.bank).read_text(encoding="utf-8"))
    presets = bank.get("presets", bank if isinstance(bank, list) else [])
    table = rank_bank(presets, load_comparisons(args.ratings), k=args.k, passes=args.passes)
    standings = table.ranked()
    shown = select_parents(table, args.top) if args.top else standings
    for index, standing in enumerate(shown, 1):
        print(
            f"{index:>3}  {standing.id:<28} elo {standing.rating:8.2f}  "
            f"bt {standing.bradley_terry:6.3f}  {standing.games:>3} games  "
            f"win {standing.win_rate * 100:5.1f}%"
        )
    if args.out:
        Path(args.out).write_text(json.dumps(table.to_dict(), indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
