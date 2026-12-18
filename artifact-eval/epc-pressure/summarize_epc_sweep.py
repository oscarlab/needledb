#!/usr/bin/env python3

"""Validate an EPC sweep and add Student-t error bars to every metric."""

from __future__ import annotations

import argparse
import csv
import statistics
from collections import defaultdict
from pathlib import Path




def read_rows(path: Path) -> list[dict[str, str]]:
    if not path.is_file():
        raise SystemExit(f"missing sweep table: {path}")
    with path.open(newline="", encoding="utf-8") as stream:
        return list(csv.DictReader(stream, delimiter="\t"))


def require_success(row: dict[str, str], fields: tuple[str, ...], path: Path) -> None:
    bad = [field for field in fields if row.get(field) != "0"]
    if bad:
        identity = ", ".join(
            f"{name}={row.get(name, '')}"
            for name in ("repetition", "cache_mib", "phase")
        )
        statuses = ", ".join(f"{field}={row.get(field, '')}" for field in bad)
        raise SystemExit(f"unsuccessful row in {path} ({identity}; {statuses})")


def add_metric(
    grouped: dict[tuple[int, str, str, str], list[tuple[int, float]]],
    row: dict[str, str],
    source: str,
    metric: str,
) -> None:
    raw_value = row.get(metric, "")
    if not raw_value or raw_value == "NA":
        raise SystemExit(
            f"missing {metric}: repetition={row.get('repetition')} "
            f"cache_mib={row.get('cache_mib')} phase={row.get('phase')}"
        )
    try:
        cache_mib = int(row["cache_mib"])
        repetition = int(row["repetition"])
        value = float(raw_value)
    except (KeyError, ValueError) as exc:
        raise SystemExit(f"invalid {source}/{metric} row: {row}") from exc
    key = (cache_mib, row["phase"], source, metric)
    grouped[key].append((repetition, value))


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Validate EPC sweep samples and summarize them: mean and sample standard deviation."
    )
    parser.add_argument("sweep_dir", type=Path)
    parser.add_argument("--expected", type=int, default=5)
    parser.add_argument(
        "--expected-caches",
        type=int,
        nargs="+",
        help="fail unless every listed cache size has all load-phase metrics",
    )
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.expected < 2:
        raise SystemExit("--expected must be at least 2 for an error bar")

    output = args.output or args.sweep_dir / "statistical-summary.tsv"
    grouped: dict[tuple[int, str, str, str], list[tuple[int, float]]] = defaultdict(list)

    throughput_path = args.sweep_dir / "throughput.tsv"
    for row in read_rows(throughput_path):
        require_success(row, ("run_status",), throughput_path)
        add_metric(grouped, row, "throughput", "throughput_ktps")

    eviction_path = args.sweep_dir / "cache-evictions.tsv"
    for row in read_rows(eviction_path):
        require_success(row, ("run_status",), eviction_path)
        add_metric(grouped, row, "clockcache", "total_evictions")

    epc_path = args.sweep_dir / "epc.tsv"
    epc_metrics = (
        "page_in_calls",
        "page_out_calls",
        "page_in_bytes",
        "page_out_bytes",
        "successful_page_in_calls",
        "successful_page_in_bytes",
    )
    for row in read_rows(epc_path):
        require_success(
            row, ("monitor_status", "phase_status", "suite_status"), epc_path
        )
        if row.get("reserve_unchanged") != "1":
            raise SystemExit(f"EPC reservation changed during row: {row}")
        for metric in epc_metrics:
            add_metric(grouped, row, "epc", metric)

    if not grouped:
        raise SystemExit(f"no samples found under {args.sweep_dir}")

    if args.expected_caches:
        metric_sets = {
            "throughput": ("throughput_ktps",),
            "clockcache": ("total_evictions",),
            "epc": epc_metrics,
        }
        expected_keys = {
            (cache_mib, "load", source, metric)
            for cache_mib in args.expected_caches
            for source, metrics in metric_sets.items()
            for metric in metrics
        }
        observed_keys = set(grouped)
        missing_keys = expected_keys - observed_keys
        unexpected_keys = observed_keys - expected_keys
        if missing_keys or unexpected_keys:
            raise SystemExit(
                "EPC sweep configuration matrix mismatch: "
                f"missing={sorted(missing_keys)} unexpected={sorted(unexpected_keys)}"
            )

    lines = [
        "cache_mib\tphase\tsource\tmetric\trepetitions\tmean\tsample_sd\tmin\tmax"
    ]
    for key in sorted(grouped):
        samples = grouped[key]
        repetitions = [item[0] for item in samples]
        if len(samples) != args.expected or len(set(repetitions)) != args.expected:
            raise SystemExit(
                f"expected {args.expected} distinct repetitions for {key}, "
                f"got repetitions={sorted(repetitions)}"
            )
        values = [item[1] for item in samples]
        mean = statistics.fmean(values)
        sample_sd = statistics.stdev(values)
        cache_mib, phase, source, metric = key
        lines.append(
            f"{cache_mib}\t{phase}\t{source}\t{metric}\t{len(values)}\t"
            f"{mean:.12g}\t{sample_sd:.12g}\t{min(values):.12g}\t{max(values):.12g}"
        )

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(
        f"Validated {args.expected} successful samples per EPC-sweep configuration: "
        f"{output}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
