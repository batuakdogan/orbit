"""Use only the published verification cases shipped in the locked sgp4 wheel."""

import socket
from datetime import UTC, datetime, timedelta
from decimal import Decimal
from importlib.resources import files

import pytest
from sgp4.exporter import export_omm
from skyfield.api import EarthSatellite

from orbital.dataset import TS, freeze


@pytest.fixture(autouse=True)
def offline(monkeypatch):
    def reject(*args, **kwargs):
        pytest.fail("network attempted during offline tests")

    monkeypatch.setattr(socket, "getaddrinfo", reject)
    monkeypatch.setattr(socket.socket, "connect", reject)


def tle(number):
    lines = files("sgp4").joinpath("SGP4-VER.TLE").read_text().splitlines()
    index = next(i for i, line in enumerate(lines) if line.startswith(f"1 {number:05}"))
    return lines[index][:69], lines[index + 1][:69]


@pytest.fixture(scope="module")
def reference_time():
    # These three published cases have epochs in 2000–2006. Avoid rounding
    # fractional day-of-year through a single large Julian date.
    def get(number):
        line, _ = tle(number)
        year = 2000 + int(line[18:20])
        ticks = int((Decimal(line[20:32]) - 1) * 86_400_000_000)
        return TS.from_datetime(datetime(year, 1, 1, tzinfo=UTC) + timedelta(microseconds=ticks))

    return get


@pytest.fixture(scope="module")
def case():
    def get(number):
        return EarthSatellite(*tle(number), ts=TS)

    return get


@pytest.fixture
def fields(case):
    record = export_omm(case(6251).model, "TEST")
    for key in ("REF_FRAME", "MEAN_ELEMENT_THEORY", "TIME_SYSTEM", "CENTER_NAME"):
        del record[key]
    return record


@pytest.fixture
def frozen(fields):
    return freeze(
        [dict(elements=fields, format="GP JSON", source="Vallado 6251", retrieved_utc=None)]
    )
