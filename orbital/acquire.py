"""Explicit CelesTrak acquisition. No redirects, background refresh or retries."""

import csv
import fcntl
import gzip
import io
import time
import zlib
from datetime import UTC, datetime, timedelta
from http.client import HTTPException, HTTPSConnection
from pathlib import Path

from .dataset import (
    MAX_OBJECTS,
    Record,
    atomic_write,
    canonical,
    catalog_id,
    dataset,
    freeze,
    iso,
    satellite,
    utc,
)

HOST = "celestrak.org"
LIMIT = 65536
CACHE = Path("data/raw/celestrak")


def download(query: str) -> bytes:
    connection = HTTPSConnection(HOST, timeout=20)
    try:
        connection.request(
            "GET", query, headers={"Accept-Encoding": "gzip", "User-Agent": "ORBIT/0.1"}
        )
        response = connection.getresponse()
        if response.status != 200:
            raise ValueError(
                f"CelesTrak HTTP {response.status} {response.reason} for {query}; stopped"
            )
        data = response.read(LIMIT + 1)
        if len(data) > LIMIT:
            raise ValueError("GP response too large")
        length = response.getheader("Content-Length")
        if length is not None and int(length) != len(data):
            raise ValueError("truncated GP response")
        if response.getheader("Content-Encoding") == "gzip":
            with gzip.GzipFile(fileobj=io.BytesIO(data)) as stream:
                data = stream.read(LIMIT + 1)
        if len(data) > LIMIT:
            raise ValueError("expanded GP response too large")
        return data
    except (OSError, HTTPException, EOFError, zlib.error) as exc:
        raise ValueError(f"CelesTrak {query}: {exc}") from exc
    finally:
        connection.close()


def parse_csv(data: bytes, number: int) -> Record:
    rows = csv.DictReader(io.StringIO(data.decode("utf-8-sig").strip()), strict=True)
    keys = rows.fieldnames
    if not keys or len(set(keys)) != len(keys):
        raise ValueError("missing or repeated GP CSV headers")
    items = list(rows)
    if len(items) != 1 or None in items[0] or None in items[0].values():
        raise ValueError(f"expected one complete GP CSV row for {number}")
    if satellite(items[0]).model.satnum != number:
        raise ValueError(f"provider returned a different satellite for {number}")
    return items[0]


def fetch(numbers: list[int], output: Path, cache: Path = CACHE) -> Record:
    if not 1 <= len(numbers) <= MAX_OBJECTS or len(set(numbers)) != len(numbers):
        raise ValueError(f"provide 1..{MAX_OBJECTS} distinct catalog IDs")
    ids = sorted(catalog_id(n) for n in numbers)
    if output.resolve().is_relative_to(cache.resolve()):
        raise ValueError("choose output outside the acquisition cache")
    cache.mkdir(parents=True, exist_ok=True)
    records = []
    with (cache / "lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        pause = cache / "pause"
        for number in ids:
            query = f"/NORAD/elements/gp.php?CATNR={number}&FORMAT=CSV"
            url = f"https://{HOST}{query}"
            path = cache / f"{number}.json"
            now = datetime.now(UTC)
            if path.exists():
                stored = dataset(path)["records"][0]
                if stored["source"] != url or satellite(stored["elements"]).model.satnum != number:
                    raise ValueError(f"unexpected cache entry for {number}")
                if now - utc(stored["retrieved_utc"]) < timedelta(hours=2):
                    records.append(stored)
                    continue
            if pause.exists() and now < utc(pause.read_text()):
                raise ValueError("CelesTrak cooldown active after failure, inspect previous error")
            try:
                time.sleep(2)
                fields = parse_csv(download(query), number)
            except (OSError, ValueError, csv.Error, OverflowError):
                atomic_write(pause, iso(datetime.now(UTC) + timedelta(minutes=15)).encode())
                raise
            entry = dict(
                source=url, format="GP CSV", retrieved_utc=iso(datetime.now(UTC)), elements=fields
            )
            atomic_write(path, canonical(freeze([entry])))
            records.append(entry)
        doc = freeze(records)
        atomic_write(output, canonical(doc))
        return doc
