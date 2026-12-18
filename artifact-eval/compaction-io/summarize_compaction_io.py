#!/usr/bin/env python3
"""Compaction and I/O statistics during the 4M-record load (paper Table 3).

Reads the runs of run_compaction_io.sh (<suite>/<system>-repNN/driver.log). The
measured builds of NeedleDB and TWEEZER both print, at the end of the load:

  needledb_compaction_summary ... completed=N ... input_bytes=B ... wall_cycles=C ...
  needledb_load_io logical_bytes=L read_bytes=R write_bytes=W ...
  needledb_compaction_heap peak_concurrent_bytes=P ...

Cycles are TSC cycles; NeedleDB's log gives the calibrated TSC frequency
(calibrated_tsc_hz), which both systems share because they run on the same
machine.
"""
import argparse
import math
import re
import statistics
import sys
from pathlib import Path

MIB = 1024 ** 2
RUN_DIR = re.compile(r"^(authbekv|tweezer)-rep([0-9]+)$")
FIELDS = re.compile(r"([a-z_]+)=([0-9.]+)")
METRICS = (
    ("completed_compactions", "Completed compactions"),
    ("mean_input_mib", "Mean input/compaction (MiB)"),
    ("mean_wall_s", "Mean wall duration/compaction (s)"),
    ("peak_heap_mib", "Peak tracked compaction heap (MiB)"),
    ("logical_mib", "Logical load bytes (MiB)"),
    ("read_mib", "Physical reads (MiB)"),
    ("write_mib", "Physical writes (MiB)"),
    ("write_amplification", "Write amplification"),
    ("total_io_amplification", "Total I/O amplification"),
)


def first_line(text, marker, nonzero):
    """The first marker line whose `nonzero` field is above zero."""
    for line in text.splitlines():
        if marker + " " in line:
            fields = {k: float(v) for k, v in FIELDS.findall(line.split(marker, 1)[1])}
            if fields.get(nonzero, 0) > 0:
                return fields
    return None


def run_metrics(log, tsc_hz):
    text = log.read_text(errors="replace")
    summary = first_line(text, "needledb_compaction_summary", "completed")
    io = first_line(text, "needledb_load_io", "logical_bytes")
    heap = first_line(text, "needledb_compaction_heap", "peak_concurrent_bytes")
    if not (summary and io and heap):
        return None
    completed = summary["completed"]
    logical, reads, writes = io["logical_bytes"], io["read_bytes"], io["write_bytes"]
    return {
        "completed_compactions": completed,
        "mean_input_mib": summary["input_bytes"] / completed / MIB,
        "mean_wall_s": summary["wall_cycles"] / completed / tsc_hz,
        "peak_heap_mib": heap["peak_concurrent_bytes"] / MIB,
        "logical_mib": logical / MIB,
        "read_mib": reads / MIB,
        "write_mib": writes / MIB,
        "write_amplification": writes / logical,
        "total_io_amplification": (reads + writes) / logical,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("suite", type=Path, help="a run_compaction_io.sh result directory")
    parser.add_argument("--tsc-hz", type=float, help="TSC frequency (default: from NeedleDB's log)")
    parser.add_argument("--raw", type=Path, help="per-run values (TSV)")
    parser.add_argument("--summary", type=Path, help="mean and sample SD per system (TSV)")
    args = parser.parse_args()

    runs = sorted((m.group(1), int(m.group(2)), d / "driver.log")
                  for d in args.suite.iterdir() if (m := RUN_DIR.match(d.name)) and d.is_dir())
    tsc_hz = args.tsc_hz
    if tsc_hz is None:
        for system, _, log in runs:
            if system == "authbekv" and log.is_file():
                found = re.search(r"calibrated_tsc_hz=([0-9]+)", log.read_text(errors="replace"))
                if found:
                    tsc_hz = float(found.group(1))
                    break
    if tsc_hz is None:
        sys.exit("No calibrated_tsc_hz in NeedleDB's logs; pass --tsc-hz.")

    rows, missing = [], []
    for system, rep, log in runs:
        values = run_metrics(log, tsc_hz) if log.is_file() else None
        if values is None:
            missing.append(f"{system}-rep{rep:02d}")
        else:
            rows.append((system, rep, values))
    if missing:
        print("No compaction/I/O counters in: " + ", ".join(missing), file=sys.stderr)
    if not rows:
        sys.exit("No runs with compaction/I/O counters.")

    if args.raw:
        with args.raw.open("w") as out:
            out.write("system\trepetition\t" + "\t".join(k for k, _ in METRICS) + "\n")
            for system, rep, values in rows:
                out.write(f"{system}\t{rep}\t" + "\t".join(f"{values[k]:.6g}" for k, _ in METRICS) + "\n")

    systems = [s for s in ("authbekv", "tweezer") if any(r[0] == s for r in rows)]
    stats = {}
    for system in systems:
        for key, _ in METRICS:
            samples = [v[key] for s, _, v in rows if s == system]
            sd = statistics.stdev(samples) if len(samples) > 1 else math.nan
            stats[system, key] = (statistics.mean(samples), sd, len(samples))
    if args.summary:
        with args.summary.open("w") as out:
            out.write("system\tmetric\truns\tmean\tsample_sd\n")
            for system in systems:
                for key, _ in METRICS:
                    mean, sd, n = stats[system, key]
                    out.write(f"{system}\t{key}\t{n}\t{mean:.6g}\t{sd:.6g}\n")

    names = {"authbekv": "NeedleDB", "tweezer": "TWEEZER"}
    print(f"TSC frequency: {tsc_hz / 1e9:.4f} GHz")
    print("Metric".ljust(38) + "".join(names[s].rjust(14) for s in systems))
    for key, label in METRICS:
        print(label.ljust(38) + "".join(f"{stats[s, key][0]:14.2f}" for s in systems))


if __name__ == "__main__":
    main()
