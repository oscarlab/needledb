#!/usr/bin/env python3
"""YCSB throughput with maplet lookups on and off (paper Figure 7, Table 2).

Runs SplinterDB and NeedleDB outside and inside the TEE, each with maplets on
and then off. "Off" bypasses maplet lookups (splinterdb.use_filter=0); maplets
are still built during load and compaction. Each repetition loads a fresh
database, then runs A-F, each on a fresh copy of the post-load database.
"""
import argparse
import csv
import datetime as dt
import fcntl
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys

HERE = Path(__file__).resolve().parent
COMPARISON = HERE.parent / "splinterdb-comparison"
sys.path.insert(0, str(COMPARISON))
import run_splinterdb_comparison as comparison  # noqa: E402

# Custom I/O is only part of the SplinterDB comparison.
SYSTEMS = ("splinterdb", "needledb-notee", "needledb")


def bin_dir(system):
    # SplinterDB needs the build with the maplet switch; the other two are the
    # comparison's builds.
    return HERE / "bin" if system == "splinterdb" else COMPARISON / "bin"


def confirm_setting(system, enabled):
    def check(log):
        text = Path(log).read_text(errors="replace")
        if system == "splinterdb":
            ok = f"Use filter {enabled}" in text
        elif system == "needledb":
            ok = ("Filter is disabled in authbeKV" in text) == (not enabled)
        else:
            # NeedleDB outside the TEE prints nothing; check the command.
            ok = f"-p splinterdb.use_filter {enabled} " in text.splitlines()[0] + " "
        if not ok:
            raise RuntimeError(f"Could not confirm maplets {'on' if enabled else 'off'} in {log}")
    return check


def prepare(systems, missing_only=False):
    if "splinterdb" in systems:
        if not comparison.BASELINE_LIBRARY.is_file():
            subprocess.run([str(HERE.parent / "four-systems/build_splinterdb_baseline.sh")],
                           check=True)
        if not (missing_only and (HERE / "bin/SHA256SUMS").is_file()):
            subprocess.run([str(HERE / "build_splinterdb_maplet_switch.sh")], check=True)
    comparison.prepare(tuple(s for s in systems if s != "splinterdb"), missing_only)


def preflight(systems):
    comparison.preflight(tuple(s for s in systems if s != "splinterdb"))
    if "splinterdb" in systems:
        subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=HERE / "bin", check=True)
        binary = comparison.executable("splinterdb", HERE / "bin")
        result = subprocess.run(["ldd", str(binary)], capture_output=True, text=True, check=True)
        if str(comparison.library("splinterdb", HERE / "bin")) not in result.stdout:
            raise RuntimeError(f"Wrong SplinterDB library: {result.stdout}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true", help="print the commands without running them")
    mode.add_argument("--prepare-only", action="store_true", help="build and stop")
    mode.add_argument("--preflight-only", action="store_true", help="check the builds and stop")
    parser.add_argument("--only", nargs="+", choices=SYSTEMS, help="run only these systems")
    parser.add_argument("--runs", type=int, default=3, help="repetitions per configuration (default: 3)")
    parser.add_argument("--output", type=Path, help="new results directory")
    parser.add_argument("--records", type=int, default=4_000_000)
    parser.add_argument("--ops", type=int, default=2_000_000, help="operations for each of A-F")
    parser.add_argument("--threads", type=int, default=4)
    parser.add_argument("--disk-gib", type=int, default=20)
    parser.add_argument("--cooldown-sec", type=float, default=10)
    args = parser.parse_args()
    for name in ("runs", "records", "ops", "threads", "disk_gib"):
        if getattr(args, name) <= 0:
            parser.error(f"--{name.replace('_', '-')} must be positive")
    systems = tuple(s for s in SYSTEMS if s in (args.only or SYSTEMS))
    output = (args.output or HERE / "results" /
              dt.datetime.now().strftime("maplets-%Y%m%d_%H%M%S")).resolve()
    configurations = [(system, enabled) for system in systems for enabled in (1, 0)]

    if args.dry_run:
        for system, enabled in configurations:
            print(f"\n[{system} maplets {'on' if enabled else 'off'}] x{args.runs}")
            for phase in ("load", *comparison.WORKLOADS):
                count = args.records if phase == "load" else args.ops
                print(f"{phase}: " + shlex.join(comparison.limited_command(
                    system, comparison.benchmark_command(
                        system, phase, records=args.records, ops=count, threads=args.threads,
                        disk_gib=args.disk_gib, use_filter=enabled, bin_dir=bin_dir(system)),
                    bin_dir(system))))
        return 0
    if args.prepare_only:
        prepare(systems)
        return 0
    if args.preflight_only:
        preflight(systems)
        print("Preflight passed: " + ", ".join(systems))
        return 0
    if os.geteuid() != 0:
        parser.error("run with sudo: the memory-capped systemd scopes and cache drops need root")
    if output.exists():
        parser.error(f"refusing to reuse an existing output directory: {output}")
    prepare(systems, missing_only=True)
    (HERE / "results").mkdir(exist_ok=True)
    with (HERE / "results/run.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        preflight(systems)
        output.mkdir(parents=True)
        config = {**{k: (str(v) if isinstance(v, Path) else v) for k, v in vars(args).items()},
                  "output": str(output), "systems": systems,
                  "clockcache_mib": comparison.CACHE_MIB,
                  "native_memory_max_mib": comparison.NATIVE_MEMORY_MAX_MIB,
                  "enclave_untrusted_memory_max_mib": comparison.ENCLAVE_MEMORY_MAX_MIB,
                  "epc_reservation": False, "maplets_off": "lookup_bypass",
                  "sha256": {str(path): comparison.sha256(path) for s in systems
                             for path in (comparison.executable(s, bin_dir(s)),
                                          comparison.library(s, bin_dir(s)))}}
        if "needledb" in systems:
            config["enclave_config"] = comparison.enclave_heap_bytes()
        (output / "config.json").write_text(json.dumps(config, indent=2) + "\n")
        with (output / "throughput.csv").open("w", newline="") as table:
            writer = csv.writer(table)
            writer.writerow(("system", "maplets", "run", "phase", "operations", "threads", "ktps",
                             "wall_seconds", "memory_max_mib", "log"))
            for system, enabled in configurations:
                mode = "on" if enabled else "off"
                for repetition in range(1, args.runs + 1):
                    label = f"{system}-maplets-{mode}/run{repetition:02d}"
                    comparison.run_phases(
                        output, label, output / label, system, args.records,
                        lambda phase: args.ops, args.threads, args.disk_gib, args.cooldown_sec,
                        writer, table, (system, mode, repetition), use_filter=enabled,
                        check_log=confirm_setting(system, enabled), bin_dir=bin_dir(system))
    print(f"Results: {output / 'throughput.csv'}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        raise SystemExit(1)
