"""Checked, offline visualization export. No display values enter the simulator."""

from hashlib import sha256
from pathlib import Path

import numpy as np

from .dataset import TS, Record, atomic_write, canonical, read, utc
from .geometry import Settings
from .propagation import models, positions
from .trace import generate, validate

STEP_US = 5_000_000
MAX_BYTES = 32 * 1024 * 1024
TOLERANCE_M = 30


def display(doc: Record, trace: Record) -> tuple[Record, bytes]:
    validate(trace)
    cfg = Settings.parse(trace["settings"])
    epoch = utc(trace["start_utc"])
    sats = models(doc, epoch, cfg, cfg.horizon_us)
    if doc["sha256"] != trace["dataset_sha256"] or list(sats) != trace["catalog_ids"]:
        raise ValueError("trace and dataset identities differ")
    # A GP digest alone cannot detect a shifted epoch, wrong windows or settings.
    if generate(doc, epoch, cfg, ground_only=trace["ground_only"]) != trace:
        raise ValueError("trace differs from offline propagation")
    edges = [
        w[k] for w in trace["ground"] + trace["inter_satellite"] for k in ("start_us", "end_us")
    ]
    ticks = np.union1d(
        np.arange(0, cfg.horizon_us, STEP_US, dtype=np.int64), [*edges, cfg.horizon_us]
    )
    row = np.dtype([("tick", "<i8"), ("xyz", "<f8", (len(sats), 3))])
    if len(ticks) * row.itemsize > MAX_BYTES:
        raise ValueError("display exceeds 32 MiB")
    data = np.empty(len(ticks), dtype=row)
    data["tick"] = ticks
    start = TS.from_datetime(epoch)

    def propagate(t):
        return np.stack(list(positions(sats, start, t).values()), axis=1)

    data["xyz"] = propagate(ticks)
    spans = np.diff(ticks)
    worst = 0.0
    for index in (1, 2, 3):
        offset = spans * index // 4
        a = (offset / spans)[:, None, None]
        linear = data["xyz"][:-1] * (1 - a) + data["xyz"][1:] * a
        direct = propagate(ticks[:-1] + offset)
        worst = max(worst, float(np.linalg.norm(linear - direct, axis=-1).max()))
    if worst > TOLERANCE_M:
        raise ValueError(f"display interpolation exceeded {TOLERANCE_M} m ({worst:.3f})")
    payload = data.tobytes()
    elements = [r["elements"] for r in doc["records"]]
    manifest = dict(
        schema="orbit.display.v1",
        dataset_id=trace["dataset_id"],
        dataset_sha256=doc["sha256"],
        synthetic_elements=all(r["source"] == "orbit-synthetic" for r in doc["records"]),
        trace_sha256=sha256(canonical(trace)).hexdigest(),
        start_utc=trace["start_utc"],
        horizon_us=cfg.horizon_us,
        step_us=STEP_US,
        frame="ITRS",
        distance="m",
        time="us",
        encoding="le-i64-xyz-f64",
        station_xyz_m=cfg.station.xyz_m.tolist(),
        station=trace["settings"]["station"],
        satellites=[
            dict(
                id=int(x["NORAD_CAT_ID"]),
                name=x.get("OBJECT_NAME") or str(x["NORAD_CAT_ID"]),
                epoch=x["EPOCH"],
            )
            for x in elements
        ],
        rows=len(ticks),
        bytes=len(payload),
        sha256=sha256(payload).hexdigest(),
        checks=3 * len(spans) * len(sats),
        max_error_m=worst,
    )
    return manifest, payload


def export_display(dataset: Path, trace: Path, directory: Path) -> Record:
    outputs = [directory / name for name in ("positions.bin", "display.json", "contacts.json")]
    if {p.resolve() for p in outputs} & {dataset.resolve(), trace.resolve()}:
        raise ValueError("display output would overwrite an input")
    plan = read(trace)
    manifest, payload = display(read(dataset), plan)
    atomic_write(outputs[0], payload)
    atomic_write(outputs[2], canonical(plan))
    atomic_write(outputs[1], canonical(manifest))
    return manifest
