"""Scientific checks against published vectors and independently calculated geometry."""

from dataclasses import replace
from importlib.resources import files

import numpy as np
import pytest
from sgp4.exporter import export_omm
from skyfield.api import load, wgs84
from skyfield.framelib import itrs
from skyfield.positionlib import Geocentric
from skyfield.sgp4lib import TEME
from skyfield.units import Distance, Velocity

from orbital.dataset import TS, satellite, utc
from orbital.geometry import A_M, B_M, Settings, Station, delay_us, ground, inter_satellite
from orbital.propagation import DAY_US, inspect_position, models, positions, state
from orbital.trace import generate


def test_vallado_verification_vectors(case, reference_time):
    # Expected TEME km and km/s are tabulated in the published verification output.
    tables = {5: [], 4632: [], 6251: []}
    for line in files("sgp4").joinpath("tcppver.out").read_text().splitlines():
        cells = line.split()
        if not cells:
            continue
        if cells[-1] == "xx":
            number = int(cells[0])
        elif number in tables:
            tables[number].append([float(v) for v in cells[:7]])
    assert {key: len(rows) for key, rows in tables.items()} == {5: 13, 4632: 5, 6251: 25}
    for number, rows in tables.items():
        reference = np.array(rows)
        assert len(reference) >= 5
        tle = case(number)
        gp = satellite(export_omm(tle.model, "TEST"))
        # The full GP import path is evaluated at the original TLE times.
        times = reference_time(number) + reference[:, 0] / 1440
        for row in reference:
            error, r, velocity = tle.model.sgp4_tsince(row[0])
            assert error == 0
            np.testing.assert_allclose(r, row[1:4], rtol=0, atol=1e-7)
            np.testing.assert_allclose(velocity, row[4:7], rtol=0, atol=2e-9)
        xyz, v = state(gp, times).frame_xyz_and_velocity(TEME)
        position_error = np.linalg.norm(xyz.m.T - reference[:, 1:4] * 1000, axis=1).max()
        speed_error = np.linalg.norm(v.m_per_s.T - reference[:, 4:7] * 1000, axis=1).max()
        print(number, len(rows), "GP TEME error m and m/s", position_error, speed_error)
        # Allow a few microseconds of element epoch conversion at orbital speed.
        assert position_error < 0.03
        assert speed_error < 3e-5


def test_sidereal_rotation_with_shared_ut1_and_sgp4(case, reference_time):
    # Vallado Appendix C GMST polynomial in UT1 centuries. No Skyfield rotations here.
    sat = case(6251)
    instant = reference_time(6251)
    centuries = (instant.whole - 2451545.0 + instant.ut1_fraction) / 36525
    seconds = (
        67310.54841
        + (876600 * 3600 + 8640184.812866) * centuries
        + 0.093104 * centuries**2
        - 6.2e-6 * centuries**3
    )
    angle = seconds % 86400 * (2 * np.pi / 86400)
    c, s = np.cos(angle), np.sin(angle)
    rotation = np.array([[c, s, 0], [-s, c, 0], [0, 0, 1]])
    error, xyz, v = sat.model.sgp4_tsince(0)
    assert error == 0
    r = rotation @ np.array(xyz) * 1000
    rate = rotation @ np.array(v) * 1000 - np.cross([0, 0, 7.29211514670698e-5], r)
    expected, velocity = state(sat, instant).frame_xyz_and_velocity(itrs)
    dr = np.linalg.norm(expected.m - r)
    dv = np.linalg.norm(velocity.m_per_s - rate)
    print("ITRS error m and m/s", dr, dv)
    assert dr < 0.01
    assert dv < 1e-4


def test_published_terrestrial_state_without_propagation():
    # Vallado et al. AIAA 2006-6753 Rev 3, Appendix C, p. 32. Use the printed
    # TEME/ITRF states and time offsets, independent of Satrec and bundled DUT1.
    ts = load.timescale(builtin=True, delta_t=32 + 32.184 + 0.439961)
    t = ts.from_datetime(utc("2004-04-06T07:51:28.386Z"))
    point = Geocentric.from_time_and_frame_vectors(
        t,
        TEME,
        Distance(km=np.array([5094.18010720, 6127.64470520, 6380.34453270])),
        Velocity(km_per_s=np.array([-4.746131494, 0.785817998, 5.531931288])),
    )
    r, v = point.frame_xyz_and_velocity(itrs)
    # Undo the example's polar motion to first order for ORBIT's zero-pole frame.
    xp, yp = np.radians(np.array([-0.140682, 0.333309]) / 3600)
    remove_pole = np.array([[1, 0, -xp], [0, 1, yp], [xp, -yp, 1]])
    target = remove_pole @ np.array([-1033.47938300, 7901.29527540, 6380.35659580]) * 1000
    rate = remove_pole @ np.array([-3.225636520, -2.872451450, 5.531924446]) * 1000
    dr = np.linalg.norm(r.m - target)
    dv = np.linalg.norm(v.m_per_s - rate)
    print("Appendix C zero-pole residual m and m/s", dr, dv)
    # Allow 3 mas for differing sidereal conventions (C-1's kinematic terms
    # alone reach 2.703 mas), plus the published length-of-day correction.
    angle = np.radians(0.003 / 3600)
    assert dr < angle * np.linalg.norm(target[:2])
    assert dv < angle * np.linalg.norm(rate) + 7.293e-5 * np.linalg.norm(target) * 0.0015563 / 86400


def test_terrestrial_geometry_and_unit_conversions():
    station = Station("EQ", 0, 0, 0, 10)
    np.testing.assert_allclose(station.xyz_m, [6378137, 0, 0], atol=1e-8, rtol=0)
    el, az, r = ground(station.xyz_m + np.array([[0, 3, 4], [100, 0, 0], [1, 1, 0]]), station)
    np.testing.assert_allclose(el, [0, 90, 45])
    assert np.isnan(az[1])
    np.testing.assert_allclose(az[[0, 2]], [36.86989765, 90])
    np.testing.assert_allclose(r, [5, 100, np.sqrt(2)])
    assert delay_us(299_792_458) == 1_000_000 and delay_us(1) == 1
    with pytest.raises(ValueError):
        delay_us(-1)


def test_segment_intersection_range_and_clearance():
    cfg = Settings(max_range_m=20_000_000)

    def visible(p, q, settings=cfg):
        a, b = np.array(p, dtype=float), np.array(q, dtype=float)
        score, distance = inter_satellite(a, b, settings)
        reverse, other = inter_satellite(b, a, settings)
        assert (score >= 0) == (reverse >= 0)
        assert distance == other
        return score >= 0

    p = [7e6, 0, 0]
    assert visible(p, [8e6, 0, 0])  # infinite line intersects, segment does not
    assert not visible(p, [-7e6, 0, 0])
    assert not visible(p, p)
    assert not visible(p, [A_M, 0, 0])
    for offset in (-0.001, 0, 0.001):
        assert visible([-1e6, A_M + offset, 0], [1e6, A_M + offset, 0]) == (offset > 0)
        assert visible([-1e6, 0, B_M + offset], [1e6, 0, B_M + offset]) == (offset > 0)
    assert not visible([-1e6, 0, B_M + 999], [1e6, 0, B_M + 999], replace(cfg, clearance_m=1000))
    assert visible(p, [7e6, 2.5e6, 0], Settings())
    assert not visible(p, [7e6, 2.5e6 + 1, 0], Settings())
    with pytest.raises(ValueError):
        inter_satellite(np.array(p), np.array([0, np.nan, 1]), cfg)


def test_pass_events_and_topocentric_cross_check(frozen):
    start = utc("2006-06-26T00:00:00Z")
    cfg = Settings()
    sat = models(frozen, start, cfg, DAY_US)[6251]
    t0 = TS.from_datetime(start)
    observer = wgs84.latlon(41.0082, 28.9784, 50)
    trace = generate(frozen, start, cfg)
    assert len(trace["ground"]) > 1
    times, kinds = sat.find_events(observer, t0, t0 + 1, altitude_degrees=10)
    expected = (times[kinds != 1] - t0) * 86400
    edges = []
    for row in trace["ground"]:
        a, b = row["start_us"], row["end_us"]
        edges.extend(t / 1e6 for t in (a, b) if 0 < t < DAY_US)
        ticks = np.array([a - 100000, a + 100000, (a + b) // 2, b - 100000, b + 100000])
        alt, _, _ = (sat - observer).at(t0 + ticks / DAY_US).altaz()
        assert (alt.degrees >= 10).tolist() == [a == 0, True, True, True, b == DAY_US]
    assert len(edges) == len(expected)
    print("ground cross-check s", np.max(np.abs(expected - edges)))
    np.testing.assert_allclose(edges, expected, rtol=0, atol=1.0)
    sample = inspect_position(frozen, start, cfg)["satellites"][0]
    alt, az, distance = (sat - observer).at(t0).altaz()
    view = sample["ground"]
    assert view["elevation_deg"] == pytest.approx(alt.degrees, abs=1e-8)
    assert view["azimuth_deg"] == pytest.approx(az.degrees, abs=1e-8)
    assert view["range_m"] == pytest.approx(distance.m, abs=1e-5)
    vector = positions({6251: sat}, t0, np.array([0, 1_000_000]))
    np.testing.assert_allclose(vector[6251][0], sample["ITRS"]["position_m"], rtol=0, atol=1e-5)


def test_invalid_propagation_is_fatal(case, monkeypatch):
    sat = case(6251)
    point = sat.at(sat.epoch)
    monkeypatch.setattr(sat, "at", lambda _: point)
    point.message = [None, "satellite has decayed"]
    with pytest.raises(ValueError, match="decayed"):
        state(sat, sat.epoch)
    point.message = None
    point.xyz.au[1] = np.nan
    with pytest.raises(ValueError, match="nonfinite"):
        state(sat, sat.epoch)
