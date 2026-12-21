"""Skyfield's offline SGP4 and terrestrial frame path, with checked vector results."""

from datetime import UTC, datetime, timedelta
from itertools import combinations

import numpy as np
from skyfield.api import EarthSatellite
from skyfield.framelib import itrs
from skyfield.positionlib import Geocentric
from skyfield.sgp4lib import TEME
from skyfield.timelib import Time

from .dataset import TS, Record, iso, satellite, utc, verify_dataset
from .geometry import Settings, delay_us, ground, inter_satellite

DAY_US = 86_400_000_000
CHUNK = 512


def models(
    doc: Record, start: datetime, cfg: Settings, horizon_us: int
) -> dict[int, EarthSatellite]:
    verify_dataset(doc)
    if start.utcoffset() is None:
        raise ValueError("an explicit UTC offset is required")
    start = start.astimezone(UTC)
    end = start + timedelta(microseconds=horizon_us)
    first = TS.from_datetime(start)
    last = TS.from_datetime(end)
    if abs(float(last - first) * 86400 - horizon_us / 1e6) > 0.1:
        raise ValueError("split intervals crossing a UTC leap second")
    result = {}
    for row in doc["records"]:
        sat = satellite(row["elements"])
        # Apply the inclusive gate to the published epoch, before SGP4's float-day
        # conversion. Skyfield differences count SI seconds across leap seconds.
        epoch = TS.from_datetime(utc(row["elements"]["EPOCH"], epoch=True))
        age_us = max(round(abs(float(t - epoch)) * DAY_US) for t in (first, last))
        if age_us > cfg.max_age_days * DAY_US:
            raise ValueError(
                f"{sat.model.satnum}: element age {age_us} µs exceeds {cfg.max_age_days} d"
            )
        result[sat.model.satnum] = sat
    return result


def state(sat: EarthSatellite, times: Time) -> Geocentric:
    position = sat.at(times)
    messages = position.message
    if isinstance(messages, str):
        messages = [messages]
    if messages:
        for i, message in enumerate(messages):
            if message:
                raise ValueError(f"SGP4 {sat.model.satnum} sample {i}: {message}")
    if not np.isfinite(position.xyz.au).all() or not np.isfinite(position.velocity.au_per_d).all():
        raise ValueError(f"nonfinite SGP4 state for {sat.model.satnum}")
    return position


def positions(
    sats: dict[int, EarthSatellite], start: Time, ticks: np.ndarray
) -> dict[int, np.ndarray]:
    """One shared timescale and rotation per grid chunk, output shape (samples, 3)."""
    xyz = {k: np.empty((len(ticks), 3)) for k in sats}
    for offset in range(0, len(ticks), CHUNK):
        part = slice(offset, offset + CHUNK)
        times = start + ticks[part] / DAY_US
        for k, sat in sats.items():
            vectors = state(sat, times).frame_xyz(itrs).m.T
            if not np.isfinite(vectors).all():
                raise ValueError(f"nonfinite ITRS position for {k}")
            xyz[k][part] = vectors
    return xyz


def inspect_position(doc: Record, when: datetime, cfg: Settings) -> Record:
    sats = models(doc, when, cfg, 0)
    time = TS.from_datetime(when)
    states = []
    vectors = {}
    for k, sat in sats.items():
        point = state(sat, time)
        frames = {}
        for name, frame in (("TEME", TEME), ("ITRS", itrs)):
            xyz, velocity = point.frame_xyz_and_velocity(frame)
            frames[name] = dict(position_m=xyz.m.tolist(), velocity_m_s=velocity.m_per_s.tolist())
        vectors[k] = np.array(frames["ITRS"]["position_m"])
        el, az, distance = ground(vectors[k], cfg.station)
        view = dict(
            elevation_deg=float(el),
            azimuth_deg=None if np.isnan(az) else float(az),
            range_m=float(distance),
            delay_us=delay_us(distance),
            visible=bool(el >= cfg.station.mask_deg),
        )
        states.append(dict(catalog_id=k, **frames, ground=view))
    pairs = []
    for a, b in combinations(sats, 2):
        margin, distance = inter_satellite(vectors[a], vectors[b], cfg)
        pairs.append(
            dict(
                pair=[a, b],
                range_m=float(distance),
                delay_us=delay_us(distance),
                visible=bool(margin >= 0),
            )
        )
    return dict(
        at_utc=iso(when),
        dataset_id=doc["dataset_id"],
        station_id=cfg.station.id,
        satellites=states,
        pairs=pairs,
    )
