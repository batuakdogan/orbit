"""Command line for freezing elements and predicting geometry offline."""

import argparse
import csv
import sys
from dataclasses import replace
from datetime import UTC, datetime
from pathlib import Path
from time import perf_counter

from .acquire import fetch
from .dataset import Record, atomic_write, canonical, dataset, freeze, iso, read, utc
from .display import export_display
from .geometry import Settings
from .propagation import inspect_position
from .trace import convergence, generate, validate


def parser() -> argparse.ArgumentParser:
    cli = argparse.ArgumentParser(prog="python -m orbital", description=__doc__)
    commands = cli.add_subparsers(dest="command", required=True)
    get = commands.add_parser("fetch", help="Fetch selected CelesTrak GP records (network)")
    get.add_argument(
        "--catalog-id", type=int, action="append", required=True, help="repeat for each ID"
    )
    get.add_argument("--output", type=Path, required=True)
    save = commands.add_parser("freeze", help="Validate and freeze a local GP JSON array")
    save.add_argument("--input", type=Path, required=True)
    save.add_argument("--source", required=True, help="Original source URL or identifier")
    save.add_argument("--output", type=Path, required=True)
    inspect = commands.add_parser("inspect", help="Verify dataset checksum and list element epochs")
    inspect.add_argument("--dataset", type=Path, required=True)
    inspect.add_argument("--json", action="store_true")
    for command, help_text in (
        ("position", "Predict simultaneous TEME and ITRS states and geometric views (JSON)"),
        ("passes", "Predict ground passes only (JSON, Istanbul by default)"),
        ("contacts", "Write a versioned ground and inter-satellite trace"),
    ):
        sub = commands.add_parser(command, help=help_text)
        sub.add_argument("--dataset", type=Path, required=True)
        sub.add_argument(
            "--config", type=Path, help="Settings JSON, including one synthetic station"
        )
        sub.add_argument(
            "--max-age-days", type=float, help="Reject stale elements at either endpoint"
        )
        sub.add_argument(
            "--at" if command == "position" else "--start",
            required=True,
            help="ISO 8601 timestamp with timezone, e.g. 2026-12-21T16:00:00Z",
        )
        if command != "position":
            sub.add_argument("--duration-hours", type=int, help="Override horizon (1 to 48 hours)")
            sub.add_argument("--step-s", type=int, help="Search grid spacing in seconds")
        if command == "contacts":
            sub.add_argument("--output", required=True, type=Path)
    view = commands.add_parser("display", help="Export matched Mission Control geometry offline")
    for key in ("dataset", "trace", "output"):
        view.add_argument("--" + key, type=Path, required=True)
    verify = commands.add_parser("validate", help="Check a local trace against the v1 schema")
    verify.add_argument("trace", type=Path)
    compare = commands.add_parser(
        "convergence", help="Compare two search grids for one frozen experiment"
    )
    compare.add_argument("coarse", type=Path)
    compare.add_argument("fine", type=Path)
    return cli


def describe(doc: Record) -> None:
    print(f"{doc['dataset_id']}  SHA256 {doc['sha256']}")
    for record in doc["records"]:
        fields = record["elements"]
        print(
            fields["NORAD_CAT_ID"],
            fields.get("OBJECT_NAME") or "-",
            "epoch UTC",
            fields["EPOCH"],
            "retrieved",
            record["retrieved_utc"] or "unknown",
        )


def predict(args: argparse.Namespace) -> None:
    doc = read(args.dataset)  # models() verifies the frozen manifest before propagation.
    cfg = Settings.parse(read(args.config)) if args.config else Settings()
    if args.max_age_days is not None:
        cfg = replace(cfg, max_age_days=args.max_age_days)
    if args.command == "position":
        print(canonical(inspect_position(doc, utc(args.at), cfg)).decode(), end="")
        return
    cfg = replace(
        cfg,
        step_s=cfg.step_s if args.step_s is None else args.step_s,
        horizon_us=cfg.horizon_us
        if args.duration_hours is None
        else args.duration_hours * 3_600_000_000,
    )
    if args.command == "contacts" and any(
        p and p.resolve() == args.output.resolve() for p in (args.dataset, args.config)
    ):
        raise ValueError("trace output must differ from input files")
    before = perf_counter()
    trace = generate(doc, utc(args.start), cfg, ground_only=args.command == "passes")
    content = canonical(trace)
    if args.command == "passes":
        print(content.decode(), end="")
        return
    atomic_write(args.output, content)
    elapsed = perf_counter() - before
    print(
        f"{len(trace['ground'])} ground, {len(trace['inter_satellite'])} inter-satellite windows, "
        f"{len(content)} bytes in {elapsed:.3f} s, generated {iso(datetime.now(UTC))}"
    )


def main(argv: list[str] | None = None) -> int:
    args = parser().parse_args(argv)
    try:
        if args.command == "fetch":
            describe(fetch(args.catalog_id, args.output))
        elif args.command == "freeze":
            items = read(args.input)
            if not isinstance(items, list) or args.input.resolve() == args.output.resolve():
                raise ValueError("expected a GP JSON array and distinct output path")
            doc = freeze(
                [
                    dict(elements=row, format="GP JSON", source=args.source, retrieved_utc=None)
                    for row in items
                ]
            )
            atomic_write(args.output, canonical(doc))
            describe(doc)
        elif args.command == "inspect":
            doc = dataset(args.dataset)
            if args.json:
                print(canonical(doc).decode(), end="")
            else:
                describe(doc)
        elif args.command == "display":
            print(canonical(export_display(args.dataset, args.trace, args.output)).decode(), end="")
        elif args.command == "validate":
            validate(read(args.trace, limit=32 * 1024 * 1024))
            print("Valid orbit.contacts.v1 trace")
        elif args.command == "convergence":
            report = convergence(
                read(args.coarse, 32 * 1024 * 1024), read(args.fine, 32 * 1024 * 1024)
            )
            print(canonical(report).decode(), end="")
        else:
            predict(args)
    except (OSError, ValueError, OverflowError, csv.Error) as exc:
        print(f"orbital: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
