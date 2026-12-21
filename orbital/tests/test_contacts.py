"""Search edge cases and end-to-end frozen geometry."""

from copy import deepcopy
from dataclasses import replace

import numpy as np
import pytest

from orbital.dataset import canonical, freeze, utc
from orbital.geometry import Settings
from orbital.search import TOLERANCE_US, windows
from orbital.trace import _union_us, generate, validate


def test_clipping_multiple_passes_and_grazing():
    grid = np.arange(0, 61, 10, dtype=np.int64) * 1_000_000

    def search(f):
        return windows(grid, f(grid), f)

    assert not search(lambda t: np.full_like(t, -1))
    (entire,) = search(lambda t: np.ones_like(t))
    assert (entire.start, entire.end) == (0, 60_000_000)
    (clipped,) = search(lambda t: 25 - (t / 1e6 - 2) ** 2)
    assert clipped.start == 0 and clipped.peak == pytest.approx(25, abs=1e-6)
    early, late = search(lambda t: np.abs(t - 30_000_000) - 12_123_456)
    assert early.start == 0 and late.end == 60_000_000
    assert 0 <= 17_876_544 - early.end <= TOLERANCE_US
    assert 0 <= late.start - 42_123_456 <= TOLERANCE_US

    # A 400 ms event between two negative coarse samples and its hidden-gap dual.
    def grazing(t):
        return 0.2**2 - (t / 1e6 - 23.456) ** 2

    assert np.all(grazing(grid) < 0)
    (short,) = search(grazing)
    assert 0 <= short.start - 23_256_000 <= TOLERANCE_US
    assert 0 <= 23_656_000 - short.end <= TOLERANCE_US
    first, last = search(lambda t: -grazing(t))
    assert first.end <= 23_256_000 and last.start >= 23_656_000
    assert not search(lambda t: -((t - 30_000_000) ** 2))
    assert not windows(np.array([0, 1]), np.array([-1, 0]), lambda t: t - 1)


@pytest.fixture(scope="module")
def pair_trace(case):
    # Purely synthetic close-epoch orbits with different inclinations.
    from sgp4.exporter import export_omm

    fields = export_omm(case(6251).model, "TEST")
    second = {**fields, "NORAD_CAT_ID": 6252, "INCLINATION": 120, "MEAN_ANOMALY": 210}
    records = [
        dict(elements=f, source="synthetic", retrieved_utc=None, format="GP JSON")
        for f in (second, fields)
    ]
    doc = freeze(records)
    start = utc("2006-06-26T00:00:00Z")
    cfg = Settings(step_s=40, horizon_us=12 * 3600 * 1_000_000)
    return doc, start, cfg, generate(doc, start, cfg)


def test_repeatable_trace_and_search_convergence(pair_trace):
    doc, start, cfg, coarse = pair_trace
    assert coarse["catalog_ids"] == [6251, 6252]
    assert canonical(coarse) == canonical(generate(doc, start, cfg))
    fine = generate(doc, start, replace(cfg, step_s=13))
    for group in ("ground", "inter_satellite"):
        assert len(coarse[group]) == len(fine[group]) > 0
        for a, b in zip(coarse[group], fine[group], strict=True):
            assert a.get("catalog_id") == b.get("catalog_id")
            assert a.get("pair") == b.get("pair")
            assert abs(a["start_us"] - b["start_us"]) <= TOLERANCE_US
            assert abs(a["end_us"] - b["end_us"]) <= TOLERANCE_US
            assert len({s["range_m"] for s in b["samples"]}) > 1


def test_trace_validation_rejects_inconsistent_data(pair_trace):
    *_, baseline = pair_trace
    for path, value in [
        (["model", "units", "time"], "ms"),
        (["ground", 0, "catalog_id"], 8888),
        (["ground", 0, "station_id"], "other"),
        (["ground", 0, "start_us"], -1),
        (["ground", 0, "end_us"], 10**15),
        (["ground", 0, "duration_us"], -1),
        (["ground", 0, "max_elevation_deg"], float("inf")),
        (["inter_satellite", 0, "pair"], [6251, 6251]),
        (["inter_satellite", 0, "samples", 0, "delay_us"], -1),
        (["inter_satellite", 0, "samples", 0, "range_m"], float("nan")),
        (["inter_satellite", 0, "samples", 1, "at_us"], 0),
        (["schema"], "bad"),
        (["settings", "station", "mask_deg"], 91),
    ]:
        copy = deepcopy(baseline)
        parent = copy
        for key in path[:-1]:
            parent = parent[key]
        parent[path[-1]] = value
        with pytest.raises(ValueError):
            validate(copy)
    copy = deepcopy(baseline)
    copy["ground"].insert(0, copy["ground"][0])
    with pytest.raises(ValueError, match="overlap"):
        validate(copy)


def test_link_time_union_handles_nested_and_touching_intervals():
    spans = [(5, 9), (1, 7), (2, 3), (9, 11), (13, 14)]
    rows = [dict(start_us=a, end_us=b) for a, b in spans]
    assert _union_us(rows) == 11
    assert _union_us([]) == 0


def test_convergence_requires_comparable_inputs(pair_trace):
    from orbital.trace import convergence

    doc, start, cfg, coarse = pair_trace
    fine = generate(doc, start, replace(cfg, step_s=17))
    report = convergence(coarse, fine)
    assert report["inter_satellite"]["max_boundary_delta_us"] <= TOLERANCE_US
    fine["ground"].pop()
    report = convergence(coarse, fine)
    assert not report["ground"]["matched"]
    assert report["ground"]["max_boundary_delta_us"] is None
    fine["settings"]["station"]["height_m"] += 1
    with pytest.raises(ValueError, match="comparison settings"):
        convergence(coarse, fine)
