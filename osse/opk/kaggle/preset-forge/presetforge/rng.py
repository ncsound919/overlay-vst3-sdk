"""Deterministic RNG.

``Mulberry32`` is reproduced bit-for-bit so a seed means the same stream here
and in the TypeScript UIs (``smartRandomize.ts`` / ``presets.ts`` use it).
Generation must be reproducible on Kaggle, on Windows and in the browser.
"""

from __future__ import annotations

from typing import Iterable, Sequence, TypeVar

MASK32 = 0xFFFFFFFF
T = TypeVar("T")


class Rng:
    """Mulberry32, matching the JS ``Math.imul`` sequence."""

    __slots__ = ("_state", "draws")

    def __init__(self, seed: int) -> None:
        self._state = seed & MASK32
        self.draws = 0

    @property
    def seed(self) -> int:
        return self._state

    def next(self) -> float:
        """Uniform float in [0, 1)."""
        self._state = (self._state + 0x6D2B79F5) & MASK32
        t = self._state
        t = ((t ^ (t >> 15)) * (t | 1)) & MASK32
        t = (t ^ ((t + ((t ^ (t >> 7)) * (t | 61))) & MASK32)) & MASK32
        self.draws += 1
        return ((t ^ (t >> 14)) & MASK32) / 4294967296.0

    def range(self, lo: float, hi: float) -> float:
        return lo + (hi - lo) * self.next()

    def int_range(self, lo: int, hi: int) -> int:
        if hi <= lo:
            return lo
        return lo + int(self.next() * (hi - lo + 1))

    def chance(self, p: float) -> bool:
        return self.next() < p

    def pick(self, seq: Sequence[T]) -> T:
        if not seq:
            raise ValueError("pick() needs a non-empty sequence")
        return seq[int(self.next() * len(seq)) % len(seq)]

    def weighted(self, items: Iterable[tuple[T, float]]) -> T:
        pool = [(item, max(0.0, weight)) for item, weight in items]
        total = sum(weight for _, weight in pool)
        if total <= 0:
            return self.pick([item for item, _ in pool])
        roll = self.next() * total
        upto = 0.0
        for item, weight in pool:
            upto += weight
            if roll < upto:
                return item
        return pool[-1][0]

    def fork(self, salt: int) -> "Rng":
        """Independent child stream derived from the current state."""
        mixed = (self._state ^ (salt * 0x9E3779B1)) & MASK32
        mixed = (mixed * 1664525 + 1013904223) & MASK32
        return Rng(mixed)

    def shuffle(self, items: list[T]) -> list[T]:
        out = list(items)
        for i in range(len(out) - 1, 0, -1):
            j = int(self.next() * (i + 1))
            out[i], out[j] = out[j], out[i]
        return out


def clamp(value: float, lo: float, hi: float) -> float:
    return lo if value < lo else hi if value > hi else value


def clamp01(value: float) -> float:
    return clamp(value, 0.0, 1.0)
