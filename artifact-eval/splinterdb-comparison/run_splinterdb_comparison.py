#!/usr/bin/env python3
"""YCSB throughput of SplinterDB and NeedleDB outside and inside the TEE (paper Figure 6).

Each repetition loads a fresh database for each variant, then runs workloads
A-F, each on a fresh copy of the post-load database.
"""
from __future__ import annotations

import argparse
import csv
import datetime as dt
import fcntl
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent
ARTIFACT_ROOT = HERE.parent
NEEDLEDB_ROOT = ARTIFACT_ROOT.parent
AUTHBEKV_DIR = Path(os.environ.get("AUTHBEKV_DIR", NEEDLEDB_ROOT / "authbekv/hello-enclave"))
EVAL_BIN = ARTIFACT_ROOT / "four-systems/bin"
ENCLAVE_APP = Path(os.environ.get("AUTHBEKV_APP", EVAL_BIN / "authbekv-app-ratio50"))
ENCLAVE = Path(os.environ.get("AUTHBEKV_ENCLAVE", EVAL_BIN / "authbekv-enclave-ratio50.signed.so"))
ENCLAVE_CONFIG = AUTHBEKV_DIR / "Enclave/Enclave.config.xml"
BASELINE_LIBRARY = Path(os.environ.get(
    "BASELINE_LIBRARY",
    ARTIFACT_ROOT / "deps/splinter_main_branch/splinterdb/build/release/lib/libsplinterdb.so"))
# Figure 6 order. "needledb" runs inside the TEE.
VARIANTS = ("splinterdb", "needledb-notee", "needledb-notee-customio", "needledb")
WORKLOADS = "abcdef"
GENERATOR = "#YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 enabled;"
MEASUREMENT_MARKER = b"AES-GCM measurement enabled"
CACHE_MIB = 2048
NATIVE_MEMORY_MAX_MIB = 4096
ENCLAVE_MEMORY_MAX_MIB = 1536
MIB = 1024**2


def sha256(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(MIB), b""):
            digest.update(block)
    return digest.hexdigest()


def executable(variant, bin_dir=HERE / "bin"):
    return ENCLAVE_APP if variant == "needledb" else bin_dir / variant / "ycsbc"


def library(variant, bin_dir=HERE / "bin"):
    return ENCLAVE if variant == "needledb" else bin_dir / variant / "libsplinterdb.so"


def memory_max_mib(variant):
    # Inside the TEE this caps untrusted memory; the ClockCache is in the enclave.
    return ENCLAVE_MEMORY_MAX_MIB if variant == "needledb" else NATIVE_MEMORY_MAX_MIB


def shape(records):
    # Repeat after every -W: the enclave's built-in workload A resets recordcount.
    result = []
    for key, value in (("recordcount", records), ("fieldlength", 1024),
                       ("fieldcount", 1), ("zeropadding", 20)):
        result += ["-w", key, str(value)]
    return result


def benchmark_command(variant, phase, *, records, ops, threads, disk_gib,
                      use_filter=1, warmup_ops=0, bin_dir=HERE / "bin"):
    enclave = variant == "needledb"
    command = [str(executable(variant, bin_dir))]
    if enclave:
        command += ["--ycsb-test"]
    command += ["-db", "authbekv" if enclave else "splinterdb", "-threads", str(threads),
                "-L" if phase == "load" else "-P", "workloads/load.spec", *shape(records)]
    if phase != "load":
        spec = f"workloads/workload{phase}.spec"
        if warmup_ops:
            command += ["-W", spec, *shape(records), "-w", "operationcount", str(warmup_ops)]
        command += ["-W", spec, *shape(records), "-w", "operationcount", str(ops)]
    properties = {
        "authbekv.enclave_cache_size_mb" if enclave else "splinterdb.cache_size_mb": CACHE_MIB,
        "splinterdb.use_filter": use_filter,
        "splinterdb.memtable_capacity": 24 * MIB,
        "splinterdb.disk_size_gb": disk_gib,
        "splinterdb.max_branches_per_node": 16,
        "splinterdb.fanout": 5,
        "splinterdb.use_stats": 0,
        "splinterdb.cache_use_stats": 0,
    }
    for key, value in properties.items():
        command += ["-p", key, str(value)]
    return command


def limited_command(variant, benchmark, bin_dir=HERE / "bin"):
    """Run in a memory-capped systemd scope on NUMA node 0, without swap."""
    env = ([f"AUTHBEKV_ENCLAVE_PATH={ENCLAVE}"] if variant == "needledb"
           else [f"LD_LIBRARY_PATH={bin_dir / variant}"])
    return ["systemd-run", "--scope", "--quiet",
            "-p", f"MemoryMax={memory_max_mib(variant)}M", "-p", "MemorySwapMax=0",
            "-p", "AllowedCPUs=0-35", "-p", "AllowedMemoryNodes=0",
            "numactl", "--cpunodebind=0", "--membind=0", "env", *env, *benchmark]


def parse_result(log, phase, count, warmup_ops=0):
    text = Path(log).read_text(errors="replace")
    if re.search(r"Assertion failed|Signature verification failed|Segmentation fault|"
                 r"Enclave test failed|Fail to initialize enclave|core dumped|"
                 r"(?:^|\n)(?:\[[^\n]*\]\s*)?Aborted(?:\s|\(|$)", text, re.I):
        raise RuntimeError(f"Benchmark failure marker in {log}")
    if GENERATOR not in text:
        raise RuntimeError(f"Missing ratio-0.5 value-generator banner in {log}")
    counts = [int(n) for n in re.findall(
        r"# Loading records:\s*(\d+)" if phase == "load" else r"# Transaction count:\s*(\d+)", text)]
    expected = [count] if phase == "load" or not warmup_ops else [warmup_ops, count]
    if counts != expected:
        raise RuntimeError(f"Expected operation counts {expected}; found {counts} in {log}")
    marker = "# Load throughput (KTPS)" if phase == "load" else "# Transaction throughput (KTPS)"
    if text.count(marker) != len(expected):
        raise RuntimeError(f"Missing completed throughput measurement in {log}")
    tail = text.rsplit(marker, 1)[1]
    match = re.search(r"Throughput\s*=\s*([0-9.eE+-]+)", tail)
    if not match:
        match = re.search(r"^splinterdb\s+\S+\s+\d+\s+([0-9.eE+-]+)\s*$", tail, re.M)
    if not match or not math.isfinite(float(match[1])) or float(match[1]) <= 0:
        raise RuntimeError(f"Invalid throughput in {log}")
    return float(match[1])


def write_workloads(directory):
    # The same mixes as the enclave's compiled-in workloads A-F.
    specs = {
        "a": (0.5, 0.5, 0, 0, 0, "zipfian"),
        "b": (0.95, 0.05, 0, 0, 0, "zipfian"),
        "c": (1, 0, 0, 0, 0, "zipfian"),
        "d": (0.95, 0, 0, 0.05, 0, "latest"),
        "e": (0, 0, 0.95, 0.05, 0, "zipfian"),
        "f": (0.5, 0, 0, 0, 0.5, "zipfian"),
    }
    directory.mkdir()
    common = "workload=com.yahoo.ycsb.workloads.CoreWorkload\nfieldcount=1\nreadallfields=true\n"
    (directory / "load.spec").write_text(common + "recordcount=10\n")
    names = ("readproportion", "updateproportion", "scanproportion", "insertproportion",
             "readmodifywriteproportion", "requestdistribution")
    for letter, values in specs.items():
        content = common + "operationcount=10\n"
        content += "".join(f"{key}={value}\n" for key, value in zip(names, values))
        if letter == "e":
            content += "maxscanlength=100\nscanlengthdistribution=uniform\n"
        (directory / f"workload{letter}.spec").write_text(content)


def enclave_heap_bytes():
    config = ET.parse(ENCLAVE_CONFIG).getroot()
    return {tag: int(config.findtext(tag, "0"), 0)
            for tag in ("HeapMinSize", "HeapMaxSize", "TCSNum")}


def prepare(variants, missing_only=False):
    if "needledb" in variants and not (ENCLAVE_APP.is_file() and ENCLAVE.is_file()):
        subprocess.run([str(ARTIFACT_ROOT / "four-systems/build_authbekv_ratio50.sh")], check=True)
    if any(v != "needledb" for v in variants):
        if not BASELINE_LIBRARY.is_file():
            subprocess.run([str(ARTIFACT_ROOT / "four-systems/build_splinterdb_baseline.sh")], check=True)
        missing = [v for v in variants if v != "needledb" and not executable(v).is_file()]
        if not missing_only or missing or not (HERE / "bin/SHA256SUMS").is_file():
            subprocess.run([str(HERE / "build_drivers.sh")], check=True)


def preflight(variants):
    for tool in ("systemd-run", "numactl", "cp", "sha256sum"):
        if not shutil.which(tool):
            raise RuntimeError(f"Missing executable: {tool}")
    if any(v != "needledb" for v in variants):
        subprocess.run(["sha256sum", "--quiet", "-c", "SHA256SUMS"], cwd=HERE / "bin", check=True)
    for variant in variants:
        binary = executable(variant)
        if not os.access(binary, os.X_OK):
            raise RuntimeError(f"Missing executable: {binary}; run --prepare-only")
        artifact = ENCLAVE if variant == "needledb" else binary
        content = artifact.read_bytes()
        if b"#YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50" not in content or MEASUREMENT_MARKER in content:
            raise RuntimeError(f"Expected a performance build with the ratio-0.5 generator: {artifact}")
        if variant != "needledb":
            result = subprocess.run(["ldd", str(binary)], capture_output=True, text=True, check=True)
            if "not found" in result.stdout or str(library(variant)) not in result.stdout:
                raise RuntimeError(f"Wrong SplinterDB library for {variant}: {result.stdout}")


def run_phases(output, label, work, variant, records, ops_for, threads, disk_gib, cooldown_sec,
               writer, table, row_prefix, use_filter=1, warmup_ops=0, check_log=None,
               bin_dir=HERE / "bin", e_warmup_ops=None):
    """Load, then run A-F on fresh copies of the post-load database.

    warmup_ops unmeasured operations precede each workload, in the same process;
    E uses e_warmup_ops instead when it is given.
    """
    work.mkdir(parents=True)
    write_workloads(work / "workloads")
    db = work / ("authbekv.db" if variant == "needledb" else "splinterdb.db")
    snapshot = work / (db.name + ".after_load")
    env = dict(os.environ)
    # Do not let another experiment's library or EPC setting leak in.
    for key in ("LD_PRELOAD", "LD_LIBRARY_PATH", "NEEDLEDB_EPC_LIMIT_ACTIVE"):
        env.pop(key, None)
    try:
        for phase in ("load", *WORKLOADS):
            if phase != "load":
                subprocess.run(["cp", "--reflink=auto", "--sparse=always", str(snapshot), str(db)],
                               check=True)
            # Do not let snapshot copies warm the page cache for a measurement.
            os.sync()
            Path("/proc/sys/vm/drop_caches").write_text("3\n")
            time.sleep(cooldown_sec)
            count = records if phase == "load" else ops_for(phase)
            warmup = e_warmup_ops if phase == "e" and e_warmup_ops is not None else warmup_ops
            command = limited_command(variant, benchmark_command(
                variant, phase, records=records, ops=count, threads=threads, disk_gib=disk_gib,
                use_filter=use_filter, warmup_ops=warmup, bin_dir=bin_dir), bin_dir)
            log = work / f"{phase}.log"
            print(f"RUN {label}/{phase}: {count:,} operations -> {log}", flush=True)
            start = time.monotonic()
            with log.open("w") as stream:
                stream.write("COMMAND " + shlex.join(command) + "\n")
                stream.flush()
                result = subprocess.run(command, cwd=work, env=env, stdout=stream,
                                        stderr=subprocess.STDOUT)
            if result.returncode:
                raise RuntimeError(f"{label}/{phase} exited {result.returncode}; see {log}")
            ktps = parse_result(log, phase, count, 0 if phase == "load" else warmup)
            if check_log:
                check_log(log)
            writer.writerow((*row_prefix, phase, count, threads, ktps,
                             round(time.monotonic() - start, 3), memory_max_mib(variant),
                             str(log.relative_to(output))))
            table.flush()
            print(f"DONE {label}/{phase}: {ktps:g} KTPS", flush=True)
            if phase == "load":
                db.rename(snapshot)
            else:
                db.unlink()
    finally:
        # Free the disk space even after a failure; keep logs and results.
        db.unlink(missing_ok=True)
        snapshot.unlink(missing_ok=True)
    (work / "complete").write_text(dt.datetime.now().isoformat() + "\n")


def parser():
    p = argparse.ArgumentParser(description=__doc__)
    mode = p.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true", help="print the commands without running them")
    mode.add_argument("--prepare-only", action="store_true", help="build the variants and stop")
    mode.add_argument("--preflight-only", action="store_true", help="check the builds and stop")
    p.add_argument("--only", nargs="+", choices=VARIANTS, help="run only these variants")
    p.add_argument("--runs", type=int, default=3, help="repetitions, each with a fresh load (default: 3)")
    p.add_argument("--output", type=Path, help="new output directory")
    p.add_argument("--records", type=int, default=80_000_000)
    p.add_argument("--ops", type=int, default=40_000_000, help="operations for A-D and F")
    p.add_argument("--e-ops", type=int, default=10_000_000, help="operations for E")
    # The paper's runs warmed each workload up with 10% of its measured operations.
    p.add_argument("--warmup-ops", type=int, default=4_000_000,
                   help="unmeasured operations before each of A-D and F")
    p.add_argument("--e-warmup-ops", type=int, default=1_000_000,
                   help="unmeasured operations before E")
    p.add_argument("--threads", type=int, default=4)
    p.add_argument("--disk-gib", type=int, default=256)
    p.add_argument("--cooldown-sec", type=float, default=10)
    return p


def main(argv=None):
    p = parser()
    args = p.parse_args(argv)
    for name in ("runs", "records", "ops", "e_ops", "threads", "disk_gib"):
        if getattr(args, name) <= 0:
            p.error(f"--{name.replace('_', '-')} must be positive")
    if max(args.records, args.ops, args.e_ops, args.warmup_ops, args.e_warmup_ops) > 2**31 - 1:
        p.error("YCSB operation counts must fit a signed 32-bit integer")
    if args.threads > 16:
        p.error("the enclave runs at most 16 YCSB threads")
    if min(args.warmup_ops, args.e_warmup_ops, args.cooldown_sec) < 0:
        p.error("warmup and cooldown must be nonnegative")
    variants = tuple(v for v in VARIANTS if v in (args.only or VARIANTS))
    output = (args.output or HERE / "results" /
              dt.datetime.now().strftime("splinterdb-comparison-%Y%m%d_%H%M%S")).resolve()

    def ops_for(phase):
        return args.e_ops if phase == "e" else args.ops

    def warmup_for(phase):
        return args.e_warmup_ops if phase == "e" else args.warmup_ops

    if args.dry_run:
        print(f"Output: {output}\nLoad: {args.records:,}; A-D, F: {args.ops:,} "
              f"(warm-up {args.warmup_ops:,}); E: {args.e_ops:,} (warm-up {args.e_warmup_ops:,})")
        for repetition in range(1, args.runs + 1):
            for variant in variants:
                print(f"\n[run{repetition:02d}/{variant}]")
                for phase in ("load", *WORKLOADS):
                    count = args.records if phase == "load" else ops_for(phase)
                    print(f"{phase}: " + shlex.join(limited_command(variant, benchmark_command(
                        variant, phase, records=args.records, ops=count, threads=args.threads,
                        disk_gib=args.disk_gib,
                        warmup_ops=0 if phase == "load" else warmup_for(phase)))))
        return 0
    if args.prepare_only:
        prepare(variants)
        return 0
    if args.preflight_only:
        preflight(variants)
        print("Preflight passed: " + ", ".join(variants))
        return 0
    if os.geteuid() != 0:
        p.error("run with sudo: the memory-capped systemd scopes and cache drops need root")
    if output.exists():
        p.error(f"refusing to reuse an existing output directory: {output}")
    prepare(variants, missing_only=True)
    (HERE / "results").mkdir(exist_ok=True)
    with (HERE / "results/run.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        preflight(variants)
        output.mkdir(parents=True)
        config = {**{k: (str(v) if isinstance(v, Path) else v) for k, v in vars(args).items()},
                  "output": str(output), "variants": variants,
                  "clockcache_mib": CACHE_MIB, "native_memory_max_mib": NATIVE_MEMORY_MAX_MIB,
                  "enclave_untrusted_memory_max_mib": ENCLAVE_MEMORY_MAX_MIB,
                  "epc_reservation": False, "memtable_capacity_mib": 24, "field_length": 1024,
                  "value_generator": "compressible_50",
                  "sha256": {str(path): sha256(path) for v in variants
                             for path in (executable(v), library(v))}}
        if "needledb" in variants:
            config["enclave_config"] = enclave_heap_bytes()
        (output / "config.json").write_text(json.dumps(config, indent=2) + "\n")
        with (output / "throughput.csv").open("w", newline="") as table:
            writer = csv.writer(table)
            writer.writerow(("variant", "run", "phase", "operations", "threads", "ktps",
                             "wall_seconds", "memory_max_mib", "log"))
            for repetition in range(1, args.runs + 1):
                for variant in variants:
                    run_phases(output, f"run{repetition:02d}/{variant}",
                               output / f"run{repetition:02d}" / variant, variant,
                               args.records, ops_for, args.threads, args.disk_gib,
                               args.cooldown_sec, writer, table, (variant, repetition),
                               warmup_ops=args.warmup_ops, e_warmup_ops=args.e_warmup_ops)
    print(f"Results: {output / 'throughput.csv'}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        raise SystemExit(1)
