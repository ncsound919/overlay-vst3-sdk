"""Preference ranking, following the Recourse SoundLab rating-loop design.

The forge's archive guarantees spread; this layer decides which of the spread
is *better*. Pairwise forced choice is the reliable unit of taste, so ratings
enter as A/B comparisons and are aggregated with Elo (online) and
Bradley-Terry (batch). The output is a parent ranking the next generation can
use - the same loop the Recourse composer's learner closes for note material.

Ratings are plain JSON so a human session, an LLM judge or a rendered-audio
benchmark can all produce them:

  [{"a": "forge-wavechip-0001", "b": "forge-wavechip-0002", "choice": "A"}, ...]
"""

from __future__ import annotations

import json
import math
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Iterable

RATING_SYSTEM = "elo_128"
BASE_RATING = 1000.0


@dataclass(frozen=True)
class Comparison:
    a: str
    b: str
    choice: str  # 'A' | 'B' | 'tie'

    @property
    def score_a(self) -> float:
        return 0.5 if self.choice.lower() == "tie" else (1.0 if self.choice.upper() == "A" else 0.0)

    @classmethod
    def from_dict(cls, raw: dict[str, Any]) -> "Comparison":
        return cls(a=str(raw["a"]), b=str(raw["b"]), choice=str(raw.get("choice", "A")))


def load_comparisons(path: str | Path) -> list[Comparison]:
    payload = json.loads(Path(path).read_text(encoding="utf-8"))
    if isinstance(payload, dict):
        payload = payload.get("comparisons", [])
    return [Comparison.from_dict(item) for item in payload]


def expected_score(rating_a: float, rating_b: float) -> float:
    return 1.0 / (1.0 + 10.0 ** ((rating_b - rating_a) / 400.0))


@dataclass
class Standing:
    id: str
    rating: float = BASE_RATING
    wins: float = 0.0
    losses: float = 0.0
    games: int = 0
    bradley_terry: float = 1.0

    @property
    def win_rate(self) -> float:
        return self.wins / self.games if self.games else 0.5

    def to_dict(self) -> dict[str, Any]:
        return {
            "id": self.id,
            "rating": round(self.rating, 2),
            "bradleyTerry": round(self.bradley_terry, 4),
            "wins": self.wins,
            "losses": self.losses,
            "games": self.games,
            "winRate": round(self.win_rate, 4),
        }


@dataclass
class PreferenceTable:
    k: float = 32.0
    standings: dict[str, Standing] = field(default_factory=dict)

    def ensure(self, preset_id: str) -> Standing:
        if preset_id not in self.standings:
            self.standings[preset_id] = Standing(preset_id)
        return self.standings[preset_id]

    def update(self, comparison: Comparison) -> None:
        a = self.ensure(comparison.a)
        b = self.ensure(comparison.b)
        expected_a = expected_score(a.rating, b.rating)
        score_a = comparison.score_a
        delta = self.k * (score_a - expected_a)
        a.rating += delta
        b.rating -= delta
        a.wins += score_a
        b.wins += 1.0 - score_a
        a.losses += 1.0 - score_a
        b.losses += score_a
        a.games += 1
        b.games += 1

    def run(self, comparisons: Iterable[Comparison], passes: int = 1) -> "PreferenceTable":
        items = list(comparisons)
        for _ in range(max(1, passes)):
            for comparison in items:
                self.update(comparison)
        self._bradley_terry(items)
        return self

    def _bradley_terry(self, comparisons: list[Comparison], iterations: int = 60) -> None:
        """Batch fit: s_i <- w_i / sum_j n_ij / (s_i + s_j)."""
        if not comparisons:
            return
        pairs: dict[tuple[str, str], int] = {}
        wins: dict[str, float] = {}
        for comparison in comparisons:
            key = tuple(sorted((comparison.a, comparison.b)))
            pairs[key] = pairs.get(key, 0) + 1
            wins[comparison.a if comparison.score_a >= 0.5 else comparison.b] = (
                wins.get(comparison.a if comparison.score_a >= 0.5 else comparison.b, 0.0) + 1.0
            )
        strengths = {preset_id: 1.0 for standing in self.standings.values() for preset_id in [standing.id]}
        for _ in range(iterations):
            updated: dict[str, float] = {}
            for preset_id, strength in strengths.items():
                denominator = 0.0
                for (left, right), count in pairs.items():
                    if preset_id not in (left, right):
                        continue
                    other = right if preset_id == left else left
                    denominator += count / max(1e-9, strength + strengths.get(other, 1.0))
                updated[preset_id] = (wins.get(preset_id, 0.0) + 0.5) / max(1e-9, denominator + 0.5)
            total = sum(updated.values()) or 1.0
            strengths = {key: value * len(updated) / total for key, value in updated.items()}
        for preset_id, strength in strengths.items():
            self.ensure(preset_id).bradley_terry = strength

    def ranked(self) -> list[Standing]:
        return sorted(self.standings.values(), key=lambda s: (s.rating, s.bradley_terry), reverse=True)

    def to_dict(self) -> dict[str, Any]:
        return {
            "schemaVersion": 1,
            "ratingSystem": RATING_SYSTEM,
            "standings": [standing.to_dict() for standing in self.ranked()],
        }


def rank_bank(
    presets: list[dict[str, Any]],
    comparisons: Iterable[Comparison],
    k: float = 32.0,
    passes: int = 1,
) -> PreferenceTable:
    table = PreferenceTable(k=k)
    for preset in presets:
        table.ensure(str(preset["id"]))
    return table.run(comparisons, passes=passes)


def select_parents(table: PreferenceTable, count: int, min_games: int = 1) -> list[Standing]:
    """Top-rated presets that have actually been heard at least once."""
    eligible = [standing for standing in table.ranked() if standing.games >= min_games]
    return eligible[:count]
