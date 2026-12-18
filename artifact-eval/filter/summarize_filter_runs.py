#!/usr/bin/env python3

from __future__ import annotations

import argparse
import re
import statistics
from pathlib import Path


MODE_RE = re.compile(r"routing filter perf test started mode=(authenticated|plain)")
METRIC_RES = {
    "insert_ns_per_key": re.compile(r"filter insert time per key ([0-9]+(?:[.][0-9]+)?)"),
    "positive_lookup_ns_per_key": re.compile(
        r"filter positive lookup time per key ([0-9]+(?:[.][0-9]+)?)"
    ),
    "negative_lookup_ns_per_key": re.compile(
        r"filter negative lookup time per key ([0-9]+(?:[.][0-9]+)?)"
    ),
    "false_positive_rate": re.compile(
        r"filter_basic_test: false positive rate ([0-9]+(?:[.][0-9]+)?)"
    ),
}


def parse_log(path: Path) -> dict[str, dict[str, float]]:
    result: dict[str, dict[str, float]] = {}
    mode: str | None = None
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        mode_match = MODE_RE.search(line)
        if mode_match:
            mode = mode_match.group(1)
            result.setdefault(mode, {})
            continue
        if mode is None:
            continue
        for metric, pattern in METRIC_RES.items():
            match = pattern.search(line)
            if match:
                result[mode][metric] = float(match.group(1))
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description="Summarize paired routing-filter runs.")
    parser.add_argument("run_dirs", nargs="+", type=Path)
    parser.add_argument("--expected", type=int, required=True)
    parser.add_argument("--raw", type=Path, required=True)
    parser.add_argument("--summary", type=Path, required=True)
    args = parser.parse_args()

    rows: list[tuple[str, int, str, float, Path]] = []
    for repetition, run_dir in enumerate(args.run_dirs, start=1):
        log = run_dir / "filter-upstream-metrics.log"
        if not log.is_file():
            raise SystemExit(f"missing filter metrics log: {log}")
        parsed = parse_log(log)
        for mode in ("authenticated", "plain"):
            if set(parsed.get(mode, {})) != set(METRIC_RES):
                raise SystemExit(f"incomplete {mode} metrics in {log}: {parsed.get(mode)}")
            for metric, value in parsed[mode].items():
                rows.append((mode, repetition, metric, value, log))

    raw_lines = ["mode\trepetition\tmetric\tvalue\tsource_log"]
    raw_lines.extend(
        f"{mode}\t{repetition}\t{metric}\t{value:.12g}\t{source}"
        for mode, repetition, metric, value, source in rows
    )
    args.raw.write_text("\n".join(raw_lines) + "\n", encoding="utf-8")

    grouped: dict[tuple[str, str], list[float]] = {}
    for mode, _repetition, metric, value, _source in rows:
        grouped.setdefault((mode, metric), []).append(value)

    summary_lines = [
        "mode\tmetric\trepetitions\tmean\tsample_sd"
    ]
    for (mode, metric), values in sorted(grouped.items()):
        if len(values) != args.expected:
            raise SystemExit(
                f"expected {args.expected} {mode}/{metric} samples, got {len(values)}"
            )
        mean = statistics.fmean(values)
        sd = statistics.stdev(values) if len(values) > 1 else 0.0
        summary_lines.append(
            f"{mode}\t{metric}\t{len(values)}\t{mean:.12g}\t{sd:.12g}"
        )
    args.summary.write_text("\n".join(summary_lines) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
