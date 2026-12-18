#!/usr/bin/env python3
"""Summarize storage-overhead runs: AuthBKV versus its SplinterDB base.

Usage: summarize.py RESULTS_DIR   (writes raw.tsv and summary.md there)

Each log holds one storage report taken at the end of a load, after queued
compaction work was drained. Page counts of the live structure depend on how
far compaction has progressed, so the comparison normalizes them per stored
record (B-tree pages per tuple, filter pages per fingerprint, WAL pages per
loaded record) before computing AuthBKV's overhead.
"""

import re
import statistics
import sys
from pathlib import Path

PAGES_PER_EXTENT = 131072 // 4096
LOG_NAME = re.compile(r"^(authbkv|base)-v(\d+)-r(\d+)\.log$")
TABLE_ROW = re.compile(r"\|\s*([a-z_]+)\s*\|\s*(\d+)\s*\|\s*(\d+)\s*\|\s*(-?\d+)\s*\(")
CURRENT = re.compile(r"Currently Allocated:\s*(\d+)\s*extents")


def parse_log(path: Path, records: int) -> dict:
    values, footprint, inside, done = {}, {}, False, False
    leaf_fill, branches = {}, 0
    for line in path.read_text(errors="replace").splitlines():
        if "STORAGE_REPORT_LEAF_FILL" in line:
            pairs = dict(t.split("=", 1) for t in line.split() if "=" in t)
            leaf_fill[int(pairs["tuples"])] = int(pairs["leaves"])
            continue
        if "STORAGE_REPORT_BRANCH" in line:
            branches += 1
            continue
        if "STORAGE_REPORT" in line:
            body = line[line.index("STORAGE_REPORT") + len("STORAGE_REPORT"):]
            pairs = dict(token.split("=", 1) for token in body.split() if "=" in token)
            if pairs.get("event") == "begin":
                inside = True
            if pairs.get("event") == "end":
                inside, done = False, True
            for key, value in pairs.items():
                if key not in ("event", "system"):
                    values[key] = int(value)
                elif key == "system":
                    values["system_label"] = value
            continue
        if inside:
            if (m := CURRENT.search(line)):
                values["allocator_current_extents"] = int(m.group(1))
            elif (m := TABLE_ROW.search(line)):
                footprint[m.group(1)] = int(m.group(4))
        if "Allocated at dismount:" in line:
            # Printed at close, after queued frees (AuthBKV's delayed GC) are
            # drained and the memtable is flushed. Rounded to whole MiB.
            values["dismount_allocated_mib"] = int(line.split("dismount:")[1].split()[0])
        if line.startswith("DATABASE_FILE"):
            for token in line.split()[1:]:
                key, value = token.split("=", 1)
                values[f"db_{key}"] = int(value)
    if not done:
        print(f"WARNING: skipping {path}: storage report incomplete", file=sys.stderr)
        return None

    r = dict(values)
    if leaf_fill:
        # Leaves by tuple count, most common first, e.g. "7:635000,6:3700,...".
        r["leaf_fill"] = ",".join(f"{n}:{c}" for n, c in
                                  sorted(leaf_fill.items(), key=lambda x: -x[1]))
        full = max(leaf_fill)
        r["leaves_below_max_fraction"] = 1 - leaf_fill[full] / sum(leaf_fill.values())
    for page_type, extents in footprint.items():
        r[f"footprint_{page_type}_extents"] = extents
    r["tuples_per_leaf"] = r["branch_tuples"] / r["branch_leaf_pages"]
    r["branch_pages_per_tuple"] = r["branch_pages"] / r["branch_tuples"]
    r["branch_index_pages_per_tuple"] = r["branch_index_pages"] / r["branch_tuples"]
    fingerprints = r["filter_fingerprints"]
    r["filter_pages_per_fingerprint"] = (
        (r["filter_pages"] + r["filter_index_pages"]) / fingerprints if fingerprints else 0.0)
    r["log_pages_per_record"] = footprint.get("log", 0) * PAGES_PER_EXTENT / records
    r["trunk_pages_per_record"] = r["trunk_nodes"] / records
    r["pages_per_record"] = (r["branch_pages_per_tuple"] + r["filter_pages_per_fingerprint"]
                             + r["log_pages_per_record"] + r["trunk_pages_per_record"])
    return r


def mean_sd(values):
    values = list(values)
    m = statistics.fmean(values)
    sd = statistics.stdev(values) if len(values) > 1 else 0.0
    return m, sd


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    out = Path(sys.argv[1])
    config = dict(line.split("=", 1) for line in (out / "config.txt").read_text().splitlines()
                  if "=" in line and not line.startswith("#"))
    records = int(config["record_count"])

    runs = []
    for path in sorted((out / "logs").glob("*.log")):
        m = LOG_NAME.match(path.name)
        if not m:
            continue
        r = parse_log(path, records)
        if r is None:
            continue
        r.update(system=m.group(1), value_size=int(m.group(2)), repetition=int(m.group(3)))
        runs.append(r)
    if not runs:
        raise SystemExit(f"No logs in {out / 'logs'}")

    columns = ["system", "value_size", "repetition"] + sorted(
        {k for r in runs for k in r} - {"system", "value_size", "repetition", "system_label"})
    with open(out / "raw.tsv", "w") as f:
        f.write("\t".join(columns) + "\n")
        for r in sorted(runs, key=lambda r: (r["value_size"], r["system"], r["repetition"])):
            f.write("\t".join(str(r.get(c, "")) for c in columns) + "\n")

    metrics = [
        ("**Allocated space after close (MiB)**", "dismount_allocated_mib", 1, False),
        ("Records per leaf page", "tuples_per_leaf", 3, False),
        ("B-tree pages per 1,000 records", "branch_pages_per_tuple", 3, True),
        ("  of which internal (index) pages", "branch_index_pages_per_tuple", 4, True),
        ("Filter pages per 1,000 fingerprints", "filter_pages_per_fingerprint", 3, True),
        ("WAL pages per 1,000 records", "log_pages_per_record", 3, True),
        ("Trunk pages per 1,000 records", "trunk_pages_per_record", 4, True),
        ("Total pages per 1,000 records", "pages_per_record", 3, True),
    ]
    lines = [f"# Storage overhead: AuthBKV vs. its SplinterDB base\n",
             f"Results: `{out}`. {records:,} records per load; "
             f"mean ± sample SD over repetitions. Overhead = AuthBKV / base − 1.\n",
             "Allocated space after close is the end-to-end result: all extents "
             "still allocated when the database is closed, after queued frees are "
             "drained and the memtable is flushed (includes the WAL). Per-record "
             "values come from the end-of-load walk of the live structure and break "
             "the result down by structure. The raw end-of-load allocator footprint "
             "also includes space awaiting reclamation (AuthBKV frees with a 20 s "
             "delay), so it is not a measure of overhead.\n"]
    for value_size in sorted({r["value_size"] for r in runs}):
        by_system = {s: [r for r in runs if r["system"] == s and r["value_size"] == value_size]
                     for s in ("base", "authbkv")}
        lines.append(f"\n## {value_size} B values "
                     f"(n = {len(by_system['base'])} base, {len(by_system['authbkv'])} AuthBKV)\n")
        lines.append("| Metric | SplinterDB base | AuthBKV | Overhead |")
        lines.append("|---|---:|---:|---:|")
        for label, key, digits, per_thousand in metrics:
            scale = 1000 if per_thousand else 1
            cells, means = [], {}
            for system in ("base", "authbkv"):
                if not by_system[system]:
                    cells.append("–")
                    continue
                m, sd = mean_sd(r[key] * scale for r in by_system[system])
                means[system] = m
                cells.append(f"{m:.{digits}f} ± {sd:.{digits}f}")
            overhead = (f"{(means['authbkv'] / means['base'] - 1) * 100:+.2f}%"
                        if len(means) == 2 and means["base"] else "–")
            lines.append(f"| {label} | {cells[0]} | {cells[1]} | {overhead} |")

        lines.append("\nRaw end-of-load allocator footprint (extents of 128 KiB):\n")
        page_types = sorted({k[len("footprint_"):-len("_extents")]
                             for r in by_system["base"] + by_system["authbkv"]
                             for k in r if k.startswith("footprint_") and r[k]})
        lines.append("| Page type | SplinterDB base | AuthBKV |")
        lines.append("|---|---:|---:|")
        for page_type in page_types + ["TOTAL"]:
            key = ("allocator_current_extents" if page_type == "TOTAL"
                   else f"footprint_{page_type}_extents")
            cells = []
            for system in ("base", "authbkv"):
                if not by_system[system]:
                    cells.append("–")
                    continue
                m, sd = mean_sd(r.get(key, 0) for r in by_system[system])
                cells.append(f"{m:,.0f} ± {sd:,.0f}")
            lines.append(f"| {page_type} | {cells[0]} | {cells[1]} |")

    (out / "summary.md").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"\nWrote {out / 'raw.tsv'} and {out / 'summary.md'}")


if __name__ == "__main__":
    main()
