"""Reference checks for the offline Mission Control export."""

from hashlib import sha256

import numpy as np
import pytest

from orbital.dataset import TS, canonical, read, utc
from orbital.display import STEP_US, display, export_display
from orbital.geometry import Settings
from orbital.propagation import models, positions
from orbital.trace import generate


def test_display_table(frozen, tmp_path):
    epoch = utc("2006-06-26T00:00:00Z")
    cfg = Settings(horizon_us=120_000_001)
    plan = generate(frozen, epoch, cfg)
    dataset, trace = tmp_path / "gp.json", tmp_path / "input.json"
    dataset.write_bytes(canonical(frozen))
    trace.write_bytes(canonical(plan))
    manifest = export_display(dataset, trace, tmp_path)
    raw = (tmp_path / "positions.bin").read_bytes()
    assert manifest == read(tmp_path / "display.json")
    assert manifest["schema"] == "orbit.display.v1"
    assert manifest["frame"] == "ITRS" and manifest["distance"] == "m"
    assert manifest["time"] == "us" and manifest["step_us"] == STEP_US
    assert manifest["dataset_sha256"] == frozen["sha256"]
    assert manifest["trace_sha256"] == sha256(canonical(plan)).hexdigest()
    assert manifest["sha256"] == sha256(raw).hexdigest()
    assert manifest["start_utc"] == plan["start_utc"]
    assert manifest["satellites"][0]["id"] == 6251
    np.testing.assert_allclose(manifest["station_xyz_m"], cfg.station.xyz_m)
    rows = np.frombuffer(raw, dtype=[("tick", "<i8"), ("xyz", "<f8", 3)])
    assert rows.size == manifest["rows"]
    t = rows["tick"]
    assert t[0] == 0 and t[-1] == cfg.horizon_us
    assert 0 < np.diff(t).min() <= np.diff(t).max() <= STEP_US
    sats = models(frozen, epoch, cfg, cfg.horizon_us)
    reference = positions(sats, TS.from_datetime(epoch), t)[6251]
    np.testing.assert_allclose(rows["xyz"], reference, rtol=0, atol=1e-6)
    assert manifest["checks"] == 3 * (len(t) - 1)
    assert 1 < manifest["max_error_m"] < 30
    with pytest.raises(ValueError, match="overwrite"):
        export_display(dataset, tmp_path / "contacts.json", tmp_path)


def test_display_rejects_mismatched_geometry(frozen, monkeypatch):
    cfg = Settings()
    plan = generate(frozen, utc("2006-06-26T00:00:00Z"), cfg)
    altered = {**plan, "catalog_ids": [6252]}
    with pytest.raises(ValueError):
        display(frozen, altered)
    with pytest.raises(ValueError, match="checksum"):
        display({**frozen, "sha256": "0" * 64}, plan)
    assert plan["ground"]
    for patch in ({"ground": []}, {"start_utc": "2006-06-26T00:03:00.000000Z"}):
        with pytest.raises(ValueError, match="differs from offline propagation"):
            display(frozen, {**plan, **patch})
    monkeypatch.setattr("orbital.display.TOLERANCE_M", 0)
    with pytest.raises(ValueError, match="interpolation"):
        display(frozen, plan)
