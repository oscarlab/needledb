#!/usr/bin/env python3

"""Extract per-run AuthBKV/TWEEZER crypto counters and calculate error bars."""

from __future__ import annotations

import argparse
import csv
import re
import statistics
from collections import defaultdict
from pathlib import Path



AUTH_COUNTER = re.compile(
    r"print_hash_counters: (?P<operation>aes_gcm_(?:read|write)) "
    r"type=(?P<kind>[^ ]+) (?P<values>.*)$"
)
AUTH_CLOCK = re.compile(
    r"print_hash_counters: AES-GCM measurement enabled .*"
    r"calibrated_tsc_hz=(?P<value>[0-9]+)"
)
TWEEZER_COUNTER = re.compile(
    r"tweezer_crypto (?P<counter>[^ ]+) (?P<values>.*)$"
)
KEY_VALUE = re.compile(r"([A-Za-z0-9_]+)=([-+0-9.eE]+)")
UNITS = {
    "invocations": "count",
    "bytes": "bytes",
    "cycles": "cycles",
    "avg_cycles": "cycles_per_invocation",
    "calibrated_tsc_hz": "Hz",
}


def parse_values(text: str) -> dict[str, float]:
    return {name: float(value) for name, value in KEY_VALUE.findall(text)}


def parse_log(system: str, path: Path) -> dict[tuple[str, str], float]:
    values: dict[tuple[str, str], float] = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if system == "authbekv":
            clock_match = AUTH_CLOCK.search(line)
            if clock_match:
                values[("measurement_clock", "calibrated_tsc_hz")] = float(
                    clock_match.group("value")
                )
            counter_match = AUTH_COUNTER.search(line)
            if counter_match:
                counter = (
                    f"{counter_match.group('operation')}/"
                    f"{counter_match.group('kind')}"
                )
                for metric, value in parse_values(counter_match.group("values")).items():
                    if metric in UNITS:
                        values[(counter, metric)] = value
        else:
            counter_match = TWEEZER_COUNTER.search(line)
            if counter_match:
                counter = counter_match.group("counter")
                for metric, value in parse_values(counter_match.group("values")).items():
                    if metric in UNITS:
                        values[(counter, metric)] = value
    return values


def load_run_exclusions(path: Path, systems: list[str], expected: int) -> set[tuple[str, int]]:
    """Read explicit run exclusions; raw measurements still include every run."""
    excluded: set[tuple[str, int]] = set()
    with path.open(encoding="utf-8", newline="") as stream:
        reader = csv.DictReader(stream, delimiter="\t")
        if not {"system", "repetition", "reason"}.issubset(reader.fieldnames or []):
            raise SystemExit(f"exclusion file needs system, repetition and reason columns: {path}")
        for row in reader:
            try:
                repetition = int(row["repetition"])
            except (ValueError, TypeError):
                raise SystemExit(f"invalid excluded repetition: {row}")
            key = (row["system"], repetition)
            if key[0] not in systems or not 1 <= repetition <= expected:
                raise SystemExit(f"exclusion does not match the requested runs: {key}")
            if not (row["reason"] or "").strip() or key in excluded:
                raise SystemExit(f"duplicate exclusion or missing reason: {key}")
            excluded.add(key)
    return excluded


def load_throughput_summary(
    path: Path, systems: list[str], expected: int, excluded: set[tuple[str, int]]
) -> str:
    with path.open(encoding="utf-8", newline="") as stream:
        rows = list(csv.DictReader(stream, delimiter="\t"))
    lines = ["system\trepetitions\tmean_ktps\tsample_sd_ktps"]
    for system in systems:
        runs = [r for r in rows if r["system"] == system]
        if sorted(int(r["repetition"]) for r in runs) != list(range(1, expected + 1)):
            raise SystemExit(f"expected repetitions 1..{expected} for {system} throughput: {path}")
        samples = [float(r["throughput_ktps"]) for r in runs
                   if (system, int(r["repetition"])) not in excluded]
        if len(samples) < 2:
            raise SystemExit(f"need at least two retained throughput samples for {system}")
        mean = statistics.fmean(samples)
        sd = statistics.stdev(samples)
        lines.append(f"{system}\t{len(samples)}\t{mean:.12g}\t{sd:.12g}")
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Summarize crypto counters and load throughput: mean and sample standard deviation."
    )
    parser.add_argument("suite_root", type=Path)
    parser.add_argument("--expected", type=int, default=5)
    parser.add_argument("--systems", nargs="+", choices=("authbekv", "tweezer"), default=["authbekv", "tweezer"])
    parser.add_argument("--raw", type=Path)
    parser.add_argument("--summary", type=Path)
    parser.add_argument("--exclusions", type=Path,
                        help="Run exclusions TSV; defaults to suite_root/run-exclusions.tsv if present. Raw data stays complete.")
    args = parser.parse_args()
    if args.expected < 2:
        raise SystemExit("--expected must be at least 2 for an error bar")
    args.suite_root = args.suite_root.resolve()

    raw_path = args.raw or args.suite_root / "crypto-counters.tsv"
    summary_path = args.summary or args.suite_root / "crypto-counters-summary.tsv"
    exclusion_path = args.exclusions or args.suite_root / "run-exclusions.tsv"
    excluded = (load_run_exclusions(exclusion_path, args.systems, args.expected)
                if args.exclusions or exclusion_path.exists() else set())
    grouped: dict[tuple[str, str, str], list[tuple[int, float]]] = defaultdict(list)
    raw_rows: list[tuple[str, int, str, str, float, Path]] = []

    for system in args.systems:
        for repetition in range(1, args.expected + 1):
            log = args.suite_root / f"{system}-rep{repetition:02d}" / "driver.log"
            if not log.is_file():
                raise SystemExit(f"missing crypto run log: {log}")
            parsed = parse_log(system, log)
            if not parsed:
                raise SystemExit(f"no {system} crypto counters found in {log}")
            for (counter, metric), value in sorted(parsed.items()):
                grouped[(system, counter, metric)].append((repetition, value))
                raw_rows.append((system, repetition, counter, metric, value, log))

    required_counters = {
        "authbekv": {
            "aes_gcm_write/branch",
            "aes_gcm_write/memtable",
            "aes_gcm_write/log",
        },
        "tweezer": {
            "hmac_sha3_384",
            "aes_gcm",
            "wal_aes_gcm_auth",
            "memtable_aes_gcm_auth",
        },
    }
    for system in args.systems:
        required = required_counters[system]
        observed = {counter for observed_system, counter, _metric in grouped if observed_system == system}
        missing = required - observed
        if missing:
            raise SystemExit(f"missing {system} crypto counters: {sorted(missing)}")

    raw_lines = ["system\trepetition\tcounter\tmetric\tunit\tvalue\tsource_log"]
    raw_lines.extend(
        f"{system}\t{repetition}\t{counter}\t{metric}\t{UNITS[metric]}\t"
        f"{value:.12g}\t{log}"
        for system, repetition, counter, metric, value, log in raw_rows
    )
    summary_lines = [
        "system\tcounter\tmetric\tunit\trepetitions\tmean\tsample_sd\tmin\tmax"
    ]
    for (system, counter, metric), runs in sorted(grouped.items()):
        if len(runs) != args.expected:
            raise SystemExit(
                f"expected {args.expected} samples for {system}/{counter}/{metric}, "
                f"got {len(runs)}"
            )
        samples = [value for repetition, value in runs if (system, repetition) not in excluded]
        if len(samples) < 2:
            raise SystemExit(f"need at least two retained samples for {system}/{counter}/{metric}")
        mean = statistics.fmean(samples)
        sample_sd = statistics.stdev(samples)
        summary_lines.append(
            f"{system}\t{counter}\t{metric}\t{UNITS[metric]}\t{len(samples)}\t"
            f"{mean:.12g}\t{sample_sd:.12g}\t{min(samples):.12g}\t{max(samples):.12g}"
        )
    throughput_raw = args.suite_root / "load-throughput.tsv"
    throughput_text = (load_throughput_summary(throughput_raw, args.systems, args.expected, excluded)
                       if throughput_raw.is_file() else None)
    raw_path.write_text("\n".join(raw_lines) + "\n", encoding="utf-8")
    summary_path.write_text("\n".join(summary_lines) + "\n", encoding="utf-8")
    if throughput_text is not None:
        throughput_path = args.suite_root / "load-throughput-summary.tsv"
        throughput_path.write_text(throughput_text, encoding="utf-8")
        print(f"Load throughput mean and sample SD: {throughput_path}")
    if excluded:
        print(f"Run exclusions applied to all counter and throughput summaries: {sorted(excluded)} ({exclusion_path})")
    print(f"Crypto counter raw samples: {raw_path}")
    print(f"Crypto counter mean and sample SD: {summary_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
