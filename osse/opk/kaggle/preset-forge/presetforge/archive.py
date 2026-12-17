"""MAP-Elites archive.

Each descriptor axis is bucketed into a grid cell. A candidate is kept only
when its cell is empty or when it scores better than the current occupant.
That single rule is what turns "randomize a lot" into "cover the sound
space": the archive refuses to fill with near-duplicates.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any, Generic, TypeVar

from .descriptors import ARCHIVE_DIMS, Descriptor
from .rng import clamp01

T = TypeVar("T")


@dataclass
class ArchiveEntry(Generic[T]):
    key: tuple[int, ...]
    descriptor: Descriptor
    score: float
    payload: T
    meta: dict[str, Any] = field(default_factory=dict)


class Archive(Generic[T]):
    def __init__(self, buckets: int = 4, dims: tuple[str, ...] = ARCHIVE_DIMS) -> None:
        self.buckets = max(2, int(buckets))
        self.dims = dims
        self._cells: dict[tuple[int, ...], ArchiveEntry[T]] = {}

    # -- keys -----------------------------------------------------------
    def key_for(self, descriptor: Descriptor) -> tuple[int, ...]:
        key: list[int] = []
        for dim in self.dims:
            bucket = int(clamp01(descriptor[dim]) * self.buckets)
            key.append(min(self.buckets - 1, bucket))
        return tuple(key)

    # -- selection ------------------------------------------------------
    def novelty(self, descriptor: Descriptor) -> float:
        """Distance to the nearest archived descriptor (0..~1)."""
        if not self._cells:
            return 1.0
        return min(entry.descriptor.distance(descriptor) for entry in self._cells.values())

    def offer(self, descriptor: Descriptor, score: float, payload: T, **meta: Any) -> bool:
        """Insert when the cell is empty or the score improves it."""
        key = self.key_for(descriptor)
        current = self._cells.get(key)
        if current is not None and current.score >= score:
            return False
        self._cells[key] = ArchiveEntry(
            key=key, descriptor=descriptor, score=score, payload=payload, meta=dict(meta)
        )
        return True

    # -- inspection -----------------------------------------------------
    def __len__(self) -> int:
        return len(self._cells)

    def entries(self) -> list[ArchiveEntry[T]]:
        return sorted(self._cells.values(), key=lambda entry: entry.score, reverse=True)

    @property
    def capacity(self) -> int:
        return self.buckets ** len(self.dims)

    def coverage(self) -> float:
        return len(self) / self.capacity if self.capacity else 0.0

    def axis_coverage(self) -> dict[str, int]:
        """How many distinct buckets each axis occupies."""
        used: dict[str, set[int]] = {dim: set() for dim in self.dims}
        for key in self._cells:
            for dim, bucket in zip(self.dims, key):
                used[dim].add(bucket)
        return {dim: len(values) for dim, values in used.items()}
