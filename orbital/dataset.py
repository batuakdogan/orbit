"""Frozen OMM-keyed GP records. All parsing and model construction is offline."""

import hashlib
import json
import math
import os
import platform
import re
from datetime import UTC, datetime
from pathlib import Path
from tempfile import NamedTemporaryFile
from typing import Any

import numpy as np
import sgp4
import skyfield
from skyfield.api import EarthSatellite, load

MAX_OBJECTS = 20
MAX_ID = 339999  # Upper bound of the pinned Satrec Alpha-5 implementation.
TS = load.timescale(builtin=True)
Record = dict[str, Any]


def versions() -> dict[str, str]:
    return dict(
        python=platform.python_version(),
        numpy=np.__version__,
        sgp4=sgp4.__version__,
        skyfield=skyfield.__version__,
    )


def utc(value: str, *, epoch: bool = False) -> datetime:
    suffix = r"Z?" if epoch else r"(?:Z|[+-]\d{2}:[0-5]\d)"
    if not isinstance(value, str) or not re.fullmatch(
        r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d(?:\.\d{1,6})?" + suffix, value
    ):
        raise ValueError(f"expected ISO timestamp with UTC offset, got {value!r}")
    date = datetime.fromisoformat(value)
    return date.astimezone(UTC) if date.tzinfo else date.replace(tzinfo=UTC)


def iso(date: datetime) -> str:
    return date.astimezone(UTC).isoformat(timespec="microseconds").replace("+00:00", "Z")


def canonical(document: Any) -> bytes:
    return (
        json.dumps(document, sort_keys=True, allow_nan=False, separators=(",", ":")) + "\n"
    ).encode()


def _unique(pairs: list[tuple[str, Any]]) -> Record:
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate JSON key {key}")
        result[key] = value
    return result


def read(path: Path, limit: int = 1_048_576) -> Any:
    with path.open("rb") as src:
        data = src.read(limit + 1)
    if len(data) > limit:
        raise ValueError(f"{path} exceeds {limit} bytes")
    obj = json.loads(data, object_pairs_hook=_unique)
    canonical(obj)  # Reject non-finite JSON numbers, including overflow to infinity.
    return obj


def atomic_write(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(dir=path.parent, delete=False) as temp:
        try:
            temp.write(data)
            temp.close()
            os.replace(temp.name, path)
        finally:
            Path(temp.name).unlink(missing_ok=True)


def catalog_id(value: Any) -> int:
    if type(value) is not int or not 1 <= value <= MAX_ID:
        raise ValueError(f"catalog ID must be an integer in 1..{MAX_ID}")
    return value


def _number(fields: Record, key: str, *, integer: bool = False) -> float | int:
    value = fields.get(key)
    if isinstance(value, str):
        value = value.strip()
        if not re.fullmatch(r"[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?", value):
            raise ValueError(f"invalid {key}")
        value = int(value) if integer else float(value)
    if type(value) not in (float, int) or not math.isfinite(value):
        raise ValueError(f"missing or invalid {key}")
    if integer and type(value) is not int:
        raise ValueError(f"{key} must be integral")
    return value


def satellite(fields: Record) -> EarthSatellite:
    if not isinstance(fields, dict):
        raise ValueError("expected GP object")
    for key, expected in {
        "CENTER_NAME": "EARTH",
        "TIME_SYSTEM": "UTC",
        "REF_FRAME": "TEME",
        "MEAN_ELEMENT_THEORY": "SGP4",
    }.items():
        if fields.get(key, expected) != expected:
            raise ValueError(f"unsupported {key}")
    model = fields.copy()
    for key in ("NORAD_CAT_ID", "EPHEMERIS_TYPE", "ELEMENT_SET_NO", "REV_AT_EPOCH"):
        model[key] = _number(fields, key, integer=True)
        if not 0 <= model[key] <= 2_147_483_647:
            raise ValueError(f"invalid {key}")
    number = catalog_id(model["NORAD_CAT_ID"])
    if model["EPHEMERIS_TYPE"] != 0 or fields.get("CLASSIFICATION_TYPE") != "U":
        raise ValueError("expected public GP ephemeris type 0 and classification U")
    for key in ("OBJECT_NAME", "OBJECT_ID"):
        if fields.get(key) is None:
            model[key] = ""
        if not isinstance(model[key], str):
            raise ValueError(f"invalid {key}")
    if model["OBJECT_ID"] and not re.fullmatch(r"\d{4}-\d{3}[A-Z]{1,3}", model["OBJECT_ID"]):
        raise ValueError("invalid OBJECT_ID")
    epoch = utc(fields.get("EPOCH"), epoch=True)
    if not 1957 <= epoch.year <= 2056:
        raise ValueError("epoch outside supported years 1957–2056")
    model["EPOCH"] = iso(epoch)[:-1]
    for key in (
        "MEAN_MOTION",
        "ECCENTRICITY",
        "INCLINATION",
        "RA_OF_ASC_NODE",
        "ARG_OF_PERICENTER",
        "MEAN_ANOMALY",
        "BSTAR",
        "MEAN_MOTION_DOT",
        "MEAN_MOTION_DDOT",
    ):
        model[key] = _number(fields, key)
    if not 0 < model["MEAN_MOTION"] <= 18 or not 0 <= model["ECCENTRICITY"] < 1:
        raise ValueError("invalid mean motion (rev/day) or eccentricity")
    if not 0 <= model["INCLINATION"] <= 180:
        raise ValueError("invalid inclination")
    for key in ("RA_OF_ASC_NODE", "ARG_OF_PERICENTER", "MEAN_ANOMALY"):
        if not 0 <= model[key] < 360:
            raise ValueError(f"invalid angle {key}")
    sat = EarthSatellite.from_omm(TS, model)
    if sat.model.satnum != number or sat.model.error:
        raise ValueError(f"SGP4 initialization failed for {number}: code {sat.model.error}")
    if abs((sat.epoch.utc_datetime() - epoch).total_seconds()) > 0.000002:
        raise ValueError(f"SGP4 epoch mismatch for {number}")
    return sat


def freeze(records: list[Record], software: Record | None = None) -> Record:
    if not isinstance(records, list) or not 1 <= len(records) <= MAX_OBJECTS:
        raise ValueError(f"expected 1..{MAX_OBJECTS} GP records")
    by_id = {}
    for record in records:
        if not isinstance(record, dict) or set(record) != {
            "format",
            "source",
            "retrieved_utc",
            "elements",
        }:
            raise ValueError("invalid record structure")
        if (
            record["format"] not in ("GP CSV", "GP JSON")
            or not isinstance(record["source"], str)
            or not record["source"].strip()
        ):
            raise ValueError("invalid record format or source")
        if record["retrieved_utc"] is not None:
            utc(record["retrieved_utc"])
        number = satellite(record["elements"]).model.satnum
        if number in by_id:
            raise ValueError(f"duplicate catalog ID {number}")
        by_id[number] = record
    if software is not None and (
        set(software) != set(versions())
        or not all(isinstance(v, str) and v for v in software.values())
    ):
        raise ValueError("invalid dataset software versions")
    payload = dict(
        schema="orbit.gp.v1",
        records=[by_id[k] for k in sorted(by_id)],
        software=versions() if software is None else software,
    )
    data = canonical(payload)
    if len(data) > 1_048_320:
        raise ValueError("frozen dataset exceeds 1 MiB limit")
    digest = hashlib.sha256(data).hexdigest()
    return dict(**payload, dataset_id="gp-" + digest[:16], sha256=digest)


def verify_dataset(doc: Record) -> None:
    if not isinstance(doc, dict) or not isinstance(doc.get("software"), dict):
        raise ValueError("expected frozen GP dataset")
    if doc != freeze(doc.get("records"), doc["software"]):
        raise ValueError("dataset schema, ordering or checksum mismatch")


def dataset(path: Path) -> Record:
    doc = read(path)
    verify_dataset(doc)
    return doc
