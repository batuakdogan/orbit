"""Simultaneous geometric measurements in the Earth-fixed ITRS frame."""

import math
import re
from dataclasses import asdict, dataclass, field
from functools import cached_property

import numpy as np
from skyfield.api import wgs84

C_M_S = 299_792_458
A_M = float(wgs84.radius.m)
B_M = A_M * (1 - 1 / wgs84.inverse_flattening)
TANGENCY_GUARD = 1e-12


def check(value: float, low: float, high: float, name: str) -> None:
    if type(value) not in (float, int) or not low <= value <= high:
        raise ValueError(f"{name} must be in [{low}, {high}]")


@dataclass(frozen=True)
class Station:
    id: str = "ISTANBUL"
    latitude_deg: float = 41.0082
    longitude_deg: float = 28.9784
    height_m: float = 50
    mask_deg: float = 10

    def __post_init__(self) -> None:
        if not isinstance(self.id, str) or not re.fullmatch("[A-Za-z][A-Za-z0-9_-]{0,63}", self.id):
            raise ValueError("invalid station ID")
        check(self.latitude_deg, -90, 90, "latitude_deg")
        check(self.longitude_deg, -180, 180, "longitude_deg")
        check(self.height_m, -500, 10000, "height_m")
        check(self.mask_deg, 0, 90, "mask_deg")

    @cached_property
    def xyz_m(self) -> np.ndarray:
        return wgs84.latlon(self.latitude_deg, self.longitude_deg, self.height_m).itrs_xyz.m

    @cached_property
    def enu(self) -> np.ndarray:
        lat, lon = np.radians([self.latitude_deg, self.longitude_deg])
        s, c, u, v = np.sin(lat), np.cos(lat), np.sin(lon), np.cos(lon)
        return np.array([[-u, v, 0], [-s * v, -s * u, c], [c * v, c * u, s]])


@dataclass(frozen=True)
class Settings:
    station: Station = field(default_factory=Station)
    max_range_m: float = 2_500_000
    clearance_m: float = 0
    max_age_days: float = 7
    step_s: int = 20
    horizon_us: int = 86_400_000_000

    def __post_init__(self) -> None:
        if not isinstance(self.station, Station):
            raise ValueError("expected a station")
        check(self.max_range_m, 1, 100_000_000, "max_range_m")
        check(self.clearance_m, 0, 10_000_000, "clearance_m")
        check(self.max_age_days, 0.000001, 365, "max_age_days")
        if type(self.step_s) is not int or type(self.horizon_us) is not int:
            raise ValueError("step_s and horizon_us must be integers")
        check(self.step_s, 1, 120, "step_s")
        check(self.horizon_us, 1, 172_800_000_000, "horizon_us")
        if self.horizon_us > self.step_s * 1_000_000 * 20000:
            raise ValueError("more than 20000 grid intervals, increase step_s or reduce horizon")

    @classmethod
    def parse(cls, data: dict) -> "Settings":
        if not isinstance(data, dict) or set(data) != set(asdict(cls())):
            raise ValueError("expected all settings as in configs/orbital-demo.json")
        station = data["station"]
        if not isinstance(station, dict) or set(station) != set(asdict(Station())):
            raise ValueError("expected complete station definition")
        return cls(**{**data, "station": Station(**station)})


def delay_us(distance_m: float) -> int:
    if not math.isfinite(distance_m) or distance_m < 0:
        raise ValueError("expected finite nonnegative range")
    return math.ceil(distance_m * 1_000_000 / C_M_S)


def ground(xyz_m: np.ndarray, station: Station) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Return geometric elevation, azimuth (NaN at zenith/nadir) and slant range."""
    delta = xyz_m - station.xyz_m
    east, north, up = np.moveaxis(delta @ station.enu.T, -1, 0)
    horizontal = np.hypot(east, north)
    distance = np.hypot(horizontal, up)
    if not np.all(np.isfinite(distance)) or np.any(distance <= 0):
        raise ValueError("invalid station-to-satellite vector")
    az = np.where(horizontal < 1e-8, np.nan, np.degrees(np.arctan2(east, north)) % 360)
    return np.degrees(np.arctan2(up, horizontal)), az, distance


def inter_satellite(a: np.ndarray, b: np.ndarray, cfg: Settings) -> tuple[np.ndarray, np.ndarray]:
    """Signed visibility margin in meters (nonnegative is usable), and separation."""
    if a.shape != b.shape or a.shape[-1] != 3 or not np.isfinite([a, b]).all():
        raise ValueError("expected matching finite ITRS vectors")
    axes = np.array([A_M, A_M, B_M]) + cfg.clearance_m
    # Clip the projection to the finite segment. A coincident pair has no usable link.
    p = a / axes
    d = (b - a) / axes
    norm2 = np.sum(d * d, axis=-1)
    t = np.divide(-np.sum(p * d, axis=-1), norm2, out=np.zeros_like(norm2), where=norm2 > 0)
    closest = p + np.clip(t, 0, 1)[..., None] * d
    clearance = (np.linalg.norm(closest, axis=-1) - 1 - TANGENCY_GUARD) * axes[2]
    distance = np.linalg.norm(b - a, axis=-1)
    margin = np.minimum(clearance, cfg.max_range_m - distance)
    return np.where(distance > 0, margin, -1.0), distance
