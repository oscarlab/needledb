#!/usr/bin/env python3

from __future__ import annotations

import argparse
import re
import statistics
import sys
from pathlib import Path


SYSTEM_DIR_RE = re.compile(r"^(authbekv|splinterdb|rocksdb|tweezer)-rep([0-9]+)$")
PHASE_RE = re.compile(r"(load|workload[a-f])\.spec")
TABLE_ROW_RE = re.compile(
    r"^(?:\[SGX:\]\s*)?(?:rocksdb|splinterdb|authbekv)\s+"
    r"(\S*(?:load|workload[a-f])\.spec)\s+[0-9]+\s+"
    r"([0-9]+(?:\.[0-9]+)?)\s*$"
)
AUTH_THROUGHPUT_RE = re.compile(
    r"Throughput\s*=\s*([0-9]+(?:\.[0-9]+)?)"
)


def phase_name(spec_name: str) -> str:
    base = Path(spec_name).name
    if base == "load.spec":
        return "load"
    return base[len("workload") : -len(".spec")]


def fallback_phase(path: Path) -> str | None:
    match = PHASE_RE.search(path.name)
    if match:
        return phase_name(match.group(1) + ".spec")
    if re.search(r"(?:^|_)load(?:\.|_)", path.name):
        return "load"
    return None


def parse_log(path: Path) -> list[tuple[str, float]]:
    measurements: list[tuple[str, float]] = []
    pending_phase = fallback_phase(path)

    text = path.read_text(encoding="utf-8", errors="replace")
    for raw_line in text.splitlines():
        line = raw_line.replace("\\t", "\t")
        phase_match = PHASE_RE.search(line)
        if phase_match:
            pending_phase = phase_name(phase_match.group(1) + ".spec")

        row_match = TABLE_ROW_RE.match(line)
        if row_match:
            measurements.append((phase_name(row_match.group(1)), float(row_match.group(2))))
            continue

        auth_match = AUTH_THROUGHPUT_RE.search(line)
        if auth_match and pending_phase is not None:
            measurements.append((pending_phase, float(auth_match.group(1))))

    return measurements


def logs_for_run(system: str, run_dir: Path) -> list[Path]:
    if system == "tweezer":
        return [run_dir / "driver.log"]

    logs = sorted((run_dir / "run_logs").glob("*.log"))
    if logs:
        return logs

    # The native RocksDB and SplinterDB repetition wrappers place their
    # single evaluation run one level deeper (run_01/run_logs).  Search that
    # layout before falling back to the wrapper's driver log, which does not
    # contain the load-phase throughput.
    nested_logs = sorted(run_dir.glob("run_*/run_logs/*.log"))
    if nested_logs:
        return nested_logs

    nested_drivers = sorted(run_dir.glob("run_*/driver.log"))
    if nested_drivers:
        return nested_drivers

    return [run_dir / "driver.log"]


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Extract load and measured (never warm-up) throughput from a four-system suite."
    )
    parser.add_argument("suite_root", type=Path)
    parser.add_argument("--systems", nargs="+", choices=("authbekv", "splinterdb", "rocksdb", "tweezer"), default=["authbekv", "splinterdb", "rocksdb", "tweezer"])
    parser.add_argument("-o", "--output", type=Path)
    parser.add_argument(
        "--summary",
        type=Path,
        help="write the mean and sample standard deviation",
    )
    parser.add_argument(
        "--expected-repetitions",
        type=int,
        help="fail unless every system/phase has exactly this repetition set",
    )
    args = parser.parse_args()

    rows: list[tuple[str, int, str, float, Path]] = []
    expected_phases = {"load", "a", "b", "c", "d", "e", "f"}

    for run_dir in sorted(args.suite_root.iterdir()):
        match = SYSTEM_DIR_RE.match(run_dir.name)
        if not match or not run_dir.is_dir():
            continue
        system = match.group(1)
        if system not in args.systems:
            continue
        repetition = int(match.group(2))
        latest_by_phase: dict[str, tuple[float, Path]] = {}

        for log_path in logs_for_run(system, run_dir):
            if not log_path.is_file():
                continue
            for phase, throughput in parse_log(log_path):
                # A workload process emits warm-up first and measurement second.
                # Keeping the last value for each phase selects measured throughput.
                latest_by_phase[phase] = (throughput, log_path)

        missing = expected_phases - latest_by_phase.keys()
        if missing:
            message = (
                f"{run_dir.name} missing throughput phases: "
                + ",".join(sorted(missing))
            )
            if args.expected_repetitions is not None:
                raise SystemExit(message)
            print(f"warning: {message}", file=sys.stderr)

        for phase in ("load", "a", "b", "c", "d", "e", "f"):
            if phase in latest_by_phase:
                throughput, source = latest_by_phase[phase]
                rows.append((system, repetition, phase, throughput, source))

    if args.expected_repetitions is not None:
        if args.expected_repetitions < 1:
            raise SystemExit("--expected-repetitions must be positive")
        observed = {(system, repetition, phase) for system, repetition, phase, *_ in rows}
        expected = {
            (system, repetition, phase)
            for system in args.systems
            for repetition in range(1, args.expected_repetitions + 1)
            for phase in ("load", "a", "b", "c", "d", "e", "f")
        }
        missing = expected - observed
        unexpected = observed - expected
        if missing or unexpected:
            raise SystemExit(
                "four-system sample matrix mismatch: "
                f"missing={sorted(missing)} unexpected={sorted(unexpected)}"
            )

    output_lines = ["system\trepetition\tphase\tthroughput_ktps\tsource_log"]
    output_lines.extend(
        f"{system}\t{repetition}\t{phase}\t{throughput:.9g}\t{source}"
        for system, repetition, phase, throughput, source in rows
    )
    output_text = "\n".join(output_lines) + "\n"

    if args.output:
        args.output.write_text(output_text, encoding="utf-8")
    else:
        sys.stdout.write(output_text)

    if args.summary:
        grouped: dict[tuple[str, str], list[float]] = {}
        for system, _repetition, phase, throughput, _source in rows:
            grouped.setdefault((system, phase), []).append(throughput)

        phase_order = {name: index for index, name in enumerate(("load", "a", "b", "c", "d", "e", "f"))}
        summary_lines = [
            "system\tphase\trepetitions\tmean_ktps\tsample_sd_ktps"
        ]
        for (system, phase), values in sorted(
            grouped.items(), key=lambda item: (item[0][0], phase_order[item[0][1]])
        ):
            n = len(values)
            if args.expected_repetitions is not None and n != args.expected_repetitions:
                raise SystemExit(
                    f"expected {args.expected_repetitions} samples for {system}/{phase}, got {n}"
                )
            mean = statistics.fmean(values)
            sample_sd = statistics.stdev(values) if n > 1 else 0.0
            summary_lines.append(
                f"{system}\t{phase}\t{n}\t{mean:.9g}\t{sample_sd:.9g}"
            )
        args.summary.write_text("\n".join(summary_lines) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
