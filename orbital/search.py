"""Bracketed event search on integer microsecond ticks."""

from collections.abc import Callable
from dataclasses import dataclass

import numpy as np

TOLERANCE_US = 1000
Measure = Callable[[np.ndarray], np.ndarray]


@dataclass(frozen=True)
class Window:
    start: int
    end: int
    peak: float


def _extrema(grid: np.ndarray, score: np.ndarray, measure: Measure) -> np.ndarray:
    """Refine bracketed peaks and troughs, including potential excursions near the edges."""
    if grid.size < 2:
        return np.array([], dtype=np.int64)
    up = np.diff(score) > 0
    down = np.diff(score) < 0
    high = np.flatnonzero(up[:-1] & ~up[1:]) + 1
    low = np.flatnonzero(down[:-1] & ~down[1:]) + 1
    # Clipped passes may peak or dip before the first or after the last interior sample.
    centers = np.r_[high, low, 0, len(grid) - 1, 0, len(grid) - 1]
    signs = np.r_[np.ones(len(high)), -np.ones(len(low)), 1, 1, -1, -1]
    left = grid[np.maximum(centers - 1, 0)]
    right = grid[np.minimum(centers + 1, len(grid) - 1)]
    while np.any(right - left > TOLERANCE_US):
        third = (right - left) // 3
        a, b = left + third, right - third
        x, y = np.split(measure(np.r_[a, b]), 2)
        choose_right = x * signs < y * signs
        left = np.where(choose_right, a, left)
        right = np.where(choose_right, right, b)
    return (left + right) // 2


def windows(grid: np.ndarray, score: np.ndarray, measure: Measure) -> list[Window]:
    """Include only the inner, known-usable side of each bracket. Zero is visible."""
    if grid.shape != score.shape or len(grid) < 2 or np.any(np.diff(grid) <= 0):
        raise ValueError("expected strictly increasing sample times and matching scores")
    if not np.isfinite(score).all():
        raise ValueError("nonfinite visibility margin")
    extra = np.setdiff1d(_extrema(grid, score, measure), grid)
    if len(extra):
        order = np.argsort(np.r_[grid, extra])
        grid = np.r_[grid, extra][order]
        score = np.r_[score, measure(extra)][order]
    visible = score >= 0
    edges = np.flatnonzero(visible[:-1] != visible[1:])
    # Maintain one known visible and one known hidden tick per crossing, in either order.
    closing = visible[edges]
    inner = np.where(closing, grid[edges], grid[edges + 1])
    outer = np.where(closing, grid[edges + 1], grid[edges])
    while np.any(np.abs(inner - outer) > TOLERANCE_US):
        active = np.flatnonzero(np.abs(inner - outer) > TOLERANCE_US)
        mid = (inner[active] + outer[active]) // 2
        ok = measure(mid) >= 0
        inner[active[ok]] = mid[ok]
        outer[active[~ok]] = mid[~ok]
    starts = inner[~closing]
    ends = inner[closing]
    if visible[0]:
        starts = np.r_[grid[0], starts]
    if visible[-1]:
        ends = np.r_[ends, grid[-1]]
    result = []
    for start, end in zip(starts, ends, strict=True):
        if end > start:
            segment = score[grid.searchsorted(start) : grid.searchsorted(end, side="right")]
            result.append(Window(int(start), int(end), float(segment.max())))
    return result
