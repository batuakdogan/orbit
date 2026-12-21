"""Generate and validate deterministic geometry-only contact traces."""

import math
import re
from dataclasses import asdict
from datetime import datetime
from itertools import combinations

import numpy as np
from skyfield.api import EarthSatellite
from skyfield.timelib import Time

from .dataset import MAX_OBJECTS, TS, Record, catalog_id, iso, utc, versions
from .geometry import (
    A_M,
    B_M,
    C_M_S,
    TANGENCY_GUARD,
    Settings,
    check,
    delay_us,
    ground,
    inter_satellite,
)
from .propagation import models, positions
from .search import TOLERANCE_US, windows

MAX_SAMPLES = 100_000


def assumptions() -> Record:
    return dict(
        propagation="SGP4 WGS72",
        native="TEME",
        intermediate="GCRS",
        geometry="ITRS",
        time_data="Skyfield builtin",
        polar_motion=False,
        refraction=False,
        earth="WGS84",
        semi_axes_m=[A_M, A_M, B_M],
        clearance="expand axes",
        tangency_guard=TANGENCY_GUARD,
        light_speed_m_s=C_M_S,
        intervals="[start_us,end_us)",
        search="grid-extrema-bisection-v1",
        tolerance_us=TOLERANCE_US,
        range_model="ceiling meters at endpoints and grid ticks",
        units=dict(time="us", range="m", angle="deg", speed="m/s"),
        symmetric_pairs=True,
    )


def _measure(vectors: dict[int, np.ndarray], cfg: Settings) -> tuple[np.ndarray, np.ndarray]:
    if len(vectors) == 1:
        elevation, _, distance = ground(next(iter(vectors.values())), cfg.station)
        return elevation - cfg.station.mask_deg, distance
    return inter_satellite(*vectors.values(), cfg)


def _contacts(
    sats: dict[int, EarthSatellite],
    start: Time,
    grid: np.ndarray,
    cfg: Settings,
    vectors: dict[int, np.ndarray],
    budget: int,
) -> tuple[list[Record], np.ndarray]:
    margin, distances = _measure(vectors, cfg)
    # Reuse the shared grid. Bound the additional cache to one link search.
    cache: dict[int, tuple[float, float]] = {}

    def values(ticks: np.ndarray) -> np.ndarray:
        missing = np.array(sorted(set(ticks.tolist()).difference(cache)), dtype=np.int64)
        if missing.size:
            if len(cache) + len(missing) > 100_000:
                raise ValueError("refinement budget exceeded, shorten the observation")
            scores, ranges = _measure(positions(sats, start, missing), cfg)
            cache.update(zip(missing.tolist(), zip(scores, ranges, strict=True), strict=True))
        return np.array([cache[t][0] for t in ticks])

    spans = windows(grid, margin, values)
    endpoints = np.array([t for span in spans for t in (span.start, span.end)], dtype=np.int64)
    if len(endpoints) > budget:
        raise ValueError("range sample budget exceeded, shorten the observation")
    for tick in endpoints:
        i = grid.searchsorted(tick)
        if grid[i] == tick:
            cache[int(tick)] = (margin[i], distances[i])
    values(endpoints)
    contacts = []
    for span in spans:
        a, b = span.start, span.end
        interior = slice(grid.searchsorted(a, side="right"), grid.searchsorted(b))
        ticks = np.r_[a, grid[interior], b]
        meters = np.r_[cache[a][1], distances[interior], cache[b][1]]
        budget -= len(ticks)
        if budget < 0:
            raise ValueError("range sample budget exceeded, shorten the observation")
        samples = [
            dict(at_us=int(t), range_m=math.ceil(d), delay_us=delay_us(math.ceil(d)))
            for t, d in zip(ticks, meters, strict=True)
        ]
        entry = dict(start_us=a, end_us=b, duration_us=b - a, samples=samples)
        if len(sats) == 1:
            entry.update(
                catalog_id=next(iter(sats)),
                station_id=cfg.station.id,
                max_elevation_deg=round(span.peak + cfg.station.mask_deg, 8),
            )
        else:
            entry.update(pair=list(sats))
        contacts.append(entry)
    return contacts, distances


def generate(doc: Record, start: datetime, cfg: Settings, *, ground_only: bool = False) -> Record:
    sats = models(doc, start, cfg, cfg.horizon_us)
    t0 = TS.from_datetime(start)
    grid = np.r_[
        np.arange(0, cfg.horizon_us, cfg.step_s * 1_000_000, dtype=np.int64), cfg.horizon_us
    ]
    table = positions(sats, t0, grid)
    trace = dict(
        schema="orbit.contacts.v1",
        dataset_id=doc["dataset_id"],
        dataset_sha256=doc["sha256"],
        software=versions(),
        start_utc=iso(start),
        catalog_ids=list(sats),
        settings=asdict(cfg),
        model=assumptions(),
        ground_only=ground_only,
        ground=[],
        inter_satellite=[],
        sampled_separation_m=None,
    )
    remaining = MAX_SAMPLES
    for size in (1, 2):
        if ground_only and size == 2:
            break
        for keys in combinations(sats, size):
            contacts, ranges = _contacts(
                {k: sats[k] for k in keys}, t0, grid, cfg, {k: table[k] for k in keys}, remaining
            )
            remaining -= sum(len(c["samples"]) for c in contacts)
            trace["ground" if size == 1 else "inter_satellite"].extend(contacts)
            if size == 2:
                lo, hi = round(float(ranges.min()), 3), round(float(ranges.max()), 3)
                bounds = trace["sampled_separation_m"]
                trace["sampled_separation_m"] = (
                    [lo, hi] if bounds is None else [min(bounds[0], lo), max(bounds[1], hi)]
                )
    validate(trace)
    return trace


def _require(ok: bool, label: str) -> None:
    if not ok:
        raise ValueError(f"invalid trace {label}")


def _fields(obj: Record, names: str) -> None:
    _require(isinstance(obj, dict) and set(obj) == set(names.split()), f"fields (expected {names})")


def validate(trace: Record) -> None:
    _fields(
        trace,
        "schema dataset_id dataset_sha256 software start_utc catalog_ids settings model "
        "ground_only ground inter_satellite sampled_separation_m",
    )
    _require(
        trace["schema"] == "orbit.contacts.v1" and trace["model"] == assumptions(), "model or units"
    )
    digest = trace["dataset_sha256"]
    _require(
        isinstance(digest, str)
        and bool(re.fullmatch("[a-f0-9]{64}", digest))
        and trace["dataset_id"] == "gp-" + digest[:16],
        "dataset",
    )
    _fields(trace["software"], "python numpy sgp4 skyfield")
    _require(all(isinstance(v, str) and v for v in trace["software"].values()), "software versions")
    _require(iso(utc(trace["start_utc"])) == trace["start_utc"], "start_utc")
    cfg = Settings.parse(trace["settings"])
    ids = trace["catalog_ids"]
    _require(
        isinstance(ids, list)
        and 1 <= len(ids) <= MAX_OBJECTS
        and ids == sorted({catalog_id(k) for k in ids}),
        "satellite list",
    )
    _require(type(trace["ground_only"]) is bool, "scope")
    bounds = trace["sampled_separation_m"]
    if trace["ground_only"] or len(ids) == 1:
        _require(bounds is None and trace["inter_satellite"] == [], "unexpected pair data")
    else:
        _require(isinstance(bounds, list) and len(bounds) == 2, "separation bounds")
        check(bounds[0], 0, 1e10, "minimum separation")
        check(bounds[1], bounds[0], 1e10, "maximum separation")
    remaining = MAX_SAMPLES
    for group in ("ground", "inter_satellite"):
        _require(isinstance(trace[group], list), "contact array")
        previous = ()
        end = 0
        for item in trace[group]:
            common = "start_us end_us duration_us samples "
            if group == "ground":
                _fields(item, common + "catalog_id station_id max_elevation_deg")
                key = (catalog_id(item["catalog_id"]),)
                _require(item["station_id"] == cfg.station.id, "station")
                check(item["max_elevation_deg"], cfg.station.mask_deg, 90, "peak elevation")
            else:
                _fields(item, common + "pair")
                pair = item["pair"]
                _require(
                    isinstance(pair, list)
                    and len(pair) == 2
                    and catalog_id(pair[0]) < catalog_id(pair[1]),
                    "pair",
                )
                key = tuple(pair)
            _require(all(k in ids for k in key), "unknown satellite")
            a, b, d = item["start_us"], item["end_us"], item["duration_us"]
            _require(
                all(type(t) is int for t in (a, b, d))
                and 0 <= a < b <= cfg.horizon_us
                and d == b - a,
                "interval",
            )
            _require(key > previous or (key == previous and a >= end), "ordering or overlap")
            previous, end = key, b
            samples = item["samples"]
            _require(isinstance(samples, list) and 2 <= len(samples) <= remaining, "sample count")
            remaining -= len(samples)
            last = None
            for sample in samples:
                _fields(sample, "at_us range_m delay_us")
                tick, r, delay = sample["at_us"], sample["range_m"], sample["delay_us"]
                _require(
                    type(tick) is int
                    and (tick == a if last is None else 0 < tick - last <= cfg.step_s * 1_000_000)
                    and (tick in (a, b) or tick % (cfg.step_s * 1_000_000) == 0),
                    "sample times",
                )
                _require(
                    type(r) is int
                    and 0 < r <= 1e10
                    and type(delay) is int
                    and delay == delay_us(r),
                    "range or delay",
                )
                if group == "inter_satellite":
                    _require(r <= math.ceil(cfg.max_range_m), "range exceeds configured limit")
                last = tick
            _require(last == b, "end sample")


def _union_us(rows: list[Record]) -> int:
    """Elapsed time with at least one visible link in this group."""
    total = end = 0
    for row in sorted(rows, key=lambda item: item["start_us"]):
        total += max(0, row["end_us"] - max(end, row["start_us"]))
        end = max(end, row["end_us"])
    return total


def convergence(coarse: Record, fine: Record) -> Record:
    """Compare only matched experiments. Never align shifted link lists by index alone."""
    validate(coarse)
    validate(fine)
    steps = [doc["settings"]["step_s"] for doc in (coarse, fine)]
    _require(steps[0] > steps[1], "steps (supply coarser trace first)")
    for key in ("dataset_sha256", "start_utc", "ground_only", "catalog_ids", "software"):
        _require(coarse[key] == fine[key], f"comparison {key}")
    _require({**coarse["settings"], "step_s": steps[1]} == fine["settings"], "comparison settings")
    result = {"steps_s": steps}
    for group in ("ground", "inter_satellite"):
        a, b = coarse[group], fine[group]
        durations = [sum(c["duration_us"] for c in rows) for rows in (a, b)]
        link = "catalog_id" if group == "ground" else "pair"
        matched = len(a) == len(b) and all(
            x[link] == y[link] and max(x["start_us"], y["start_us"]) < min(x["end_us"], y["end_us"])
            for x, y in zip(a, b, strict=True)
        )
        worst = None
        if matched and a:
            worst = max(
                abs(x[k] - y[k]) for x, y in zip(a, b, strict=True) for k in ("start_us", "end_us")
            )
        result[group] = dict(
            counts=[len(a), len(b)],
            total_us=durations,
            union_us=[_union_us(a), _union_us(b)],
            delta_us=durations[1] - durations[0],
            matched=matched,
            max_boundary_delta_us=worst,
        )
    return result
