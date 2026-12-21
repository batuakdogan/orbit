"""GP validation and explicit, isolated acquisition."""

import csv
import gzip
import io
import json
from datetime import UTC, datetime, timedelta
from unittest.mock import Mock

import pytest

from orbital import acquire
from orbital.__main__ import main
from orbital.dataset import canonical, dataset, freeze, iso, read, satellite, utc
from orbital.geometry import Settings, Station
from orbital.propagation import models


def test_omitted_metadata_epoch_and_utc(fields, frozen):
    sat = satellite(fields)
    assert sat.model.satnum == 6251
    assert sat.model.radiusearthkm == 6378.135
    assert (
        abs((sat.epoch.utc_datetime() - utc("2006-06-25T19:46:43.980096Z")).total_seconds()) < 2e-6
    )
    assert iso(utc("2006-06-26T02:00:00+03:00")) == "2006-06-25T23:00:00.000000Z"
    for bad in (
        "2000-01-01",
        "2026-01-01T00:00:00",
        "2026-13-01T00:00:00Z",
        "2026-01-01T00:00:00.0000001Z",
        "2026-01-01T00:00:00+02:60",
    ):
        with pytest.raises(ValueError):
            utc(bad)
    cfg = Settings(max_age_days=1)
    when = utc("2006-06-26T00:00:00Z")
    assert 6251 in models(frozen, when, cfg, 0)
    with pytest.raises(ValueError, match="age"):
        models(frozen, when, cfg, cfg.horizon_us)
    with pytest.raises(ValueError, match="leap"):
        models(frozen, utc("2016-12-31T23:59:59Z"), cfg, 2_000_000)


def test_freshness_limit_uses_the_original_epoch_at_both_endpoints(fields):
    fields = {**fields, "EPOCH": "2000-01-01T00:00:00.000001"}
    doc = freeze([dict(elements=fields, format="GP JSON", source="synthetic", retrieved_utc=None)])
    epoch = utc(fields["EPOCH"], epoch=True)
    cfg = Settings()
    last = epoch + timedelta(days=7)
    assert 6251 in models(doc, last, cfg, 0)
    assert 6251 in models(doc, epoch - timedelta(days=7), cfg, 0)
    with pytest.raises(ValueError, match="age"):
        models(doc, last, cfg, 1)
    with pytest.raises(ValueError, match="age"):
        models(doc, epoch - timedelta(days=7, microseconds=1), cfg, 0)
    with pytest.raises(ValueError, match="offset"):
        models(doc, epoch.replace(tzinfo=None), cfg, 0)


def test_invalid_gp_fields(fields):
    bad = dict(
        NORAD_CAT_ID=True,
        MEAN_MOTION=0,
        ECCENTRICITY=1,
        INCLINATION=-5,
        MEAN_ANOMALY=360,
        RA_OF_ASC_NODE=float("nan"),
        ARG_OF_PERICENTER=-1,
        BSTAR="Infinity",
        EPOCH="2006-02-29T00:00:00",
        MEAN_MOTION_DOT=None,
        MEAN_MOTION_DDOT=float("-inf"),
        REF_FRAME="ITRS",
        TIME_SYSTEM="TAI",
        MEAN_ELEMENT_THEORY="OTHER",
        CENTER_NAME="MOON",
        EPHEMERIS_TYPE=2,
        OBJECT_ID="???",
        ELEMENT_SET_NO=-1,
        CLASSIFICATION_TYPE="S",
    )
    for key, value in bad.items():
        with pytest.raises(ValueError):
            satellite({**fields, key: value})
    for key in ("NORAD_CAT_ID", "EPOCH", "BSTAR", "MEAN_MOTION", "REV_AT_EPOCH"):
        with pytest.raises(ValueError):
            satellite({k: v for k, v in fields.items() if k != key})


def test_invalid_configuration():
    for bad in [
        dict(latitude_deg=91),
        dict(longitude_deg=181),
        dict(id=""),
        dict(height_m=None),
        dict(mask_deg=-1),
        dict(latitude_deg=float("nan")),
    ]:
        with pytest.raises(ValueError):
            Station(**bad)
    for bad in [
        dict(clearance_m=-1),
        dict(max_range_m=0),
        dict(horizon_us=1.5),
        dict(step_s=True),
        dict(step_s=1),
        dict(step_s=0),
        dict(max_age_days=-1),
    ]:
        with pytest.raises(ValueError):
            Settings(**bad)


def test_frozen_record_integrity(tmp_path, frozen):
    with pytest.raises(ValueError, match="duplicate"):
        freeze(frozen["records"] * 2)
    path = tmp_path / "copy.json"
    path.write_bytes(canonical(frozen))
    assert dataset(path) == frozen
    frozen["records"][0]["elements"]["INCLINATION"] = 20
    path.write_bytes(canonical(frozen))
    with pytest.raises(ValueError, match="checksum"):
        dataset(path)
    for bad in ('{"id":1,"id":2}', '{"a":NaN}', '{"a":1e400}'):
        path.write_text(bad)
        with pytest.raises(ValueError):
            read(path)


def wire(fields):
    output = io.StringIO()
    writer = csv.DictWriter(output, fieldnames=list(fields))
    writer.writeheader()
    writer.writerow(fields)
    return output.getvalue().encode()


def test_fetch_cache_gzip_and_atomic_failure(monkeypatch, tmp_path, fields):
    monkeypatch.setattr(acquire.time, "sleep", lambda _: None)
    connection = Mock()
    monkeypatch.setattr(acquire, "HTTPSConnection", connection)
    response = connection.return_value.getresponse.return_value
    response.status = 200
    response.getheader.side_effect = {"Content-Encoding": "gzip"}.get
    response.read.return_value = gzip.compress(wire(fields))
    cache = tmp_path / "cache"
    out = tmp_path / "demo.json"
    doc = acquire.fetch([6251], out, cache)
    assert dataset(out) == doc
    assert acquire.fetch([6251], tmp_path / "other.json", cache) == doc
    connection.assert_called_once_with("celestrak.org", timeout=20)
    request = connection.return_value.request
    assert request.call_args.args == ("GET", "/NORAD/elements/gp.php?CATNR=6251&FORMAT=CSV")
    assert request.call_args.kwargs["headers"]["Accept-Encoding"] == "gzip"
    cached = cache / "6251.json"
    old = doc["records"][0]
    old["retrieved_utc"] = iso(datetime.now(UTC) - timedelta(hours=3))
    previous = canonical(freeze([old]))
    cached.write_bytes(previous)
    initial = out.read_bytes()
    response.status = 503
    with pytest.raises(ValueError, match="HTTP 503"):
        acquire.fetch([6251, 6252], out, cache)
    assert cached.read_bytes() == previous and out.read_bytes() == initial
    with pytest.raises(ValueError, match="cooldown"):
        acquire.fetch([6251], out, cache)
    assert connection.call_count == 2


def test_fetch_rejects_invalid_response_without_publishing(fields, tmp_path, monkeypatch):
    monkeypatch.setattr(acquire.time, "sleep", lambda _: None)
    out = tmp_path / "demo.json"
    for i, response in enumerate([b"", b"<html>", wire(fields), wire({**fields, "BSTAR": "nan"})]):
        monkeypatch.setattr(acquire, "download", Mock(return_value=response))
        cache = tmp_path / str(i)
        with pytest.raises(ValueError):
            acquire.fetch([6252], out, cache)
        assert not out.exists() and not list(cache.glob("*.json"))
    with pytest.raises(ValueError):
        acquire.fetch([1] * 21, out, tmp_path / "overflow")


def test_cli_offline(tmp_path, capsys, fields):
    raw = tmp_path / "gp.json"
    raw.write_text(json.dumps([fields]))
    path = str(tmp_path / "snapshot.json")
    output = str(tmp_path / "contacts.json")
    assert main(["freeze", "--source", "Vallado", "--input", str(raw), "--output", path]) == 0
    assert main(["inspect", "--dataset", path]) == 0
    assert "6251" in capsys.readouterr().out
    args = ["--dataset", path]
    date = "2006-06-26T00:00:00Z"
    assert main(["position", *args, "--at", date]) == 0
    assert json.loads(capsys.readouterr().out)["satellites"][0]["catalog_id"] == 6251
    args.extend(["--start", date, "--duration-hours", "2"])
    assert main(["passes", *args]) == 0
    assert json.loads(capsys.readouterr().out)["ground_only"]
    assert main(["contacts", *args, "--output", output]) == 0
    assert main(["validate", output]) == 0
    assert main(["contacts", *args, "--output", path]) == 1
    assert "differ" in capsys.readouterr().err
    assert main(["position", "--dataset", path, "--at", "2007-01-01T00:00:00Z"]) == 1
    assert "age" in capsys.readouterr().err
