#!/usr/bin/env python3

import datetime as dt
import os
import subprocess
import sys
from pathlib import Path
from statistics import mean
from typing import Dict, List, Optional, Sequence, Tuple
import shlex
import re


def die(msg: str) -> None:
    raise SystemExit(f"error: {msg}")


def shlex_quote(s: str) -> str:
    if not s:
        return "''"
    ok = set("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_@%+=:,./-")
    if all(c in ok for c in s):
        return s
    return "'" + s.replace("'", "'\"'\"'") + "'"


def ensure_dir(p: Path) -> None:
    p.mkdir(parents=True, exist_ok=True)


def paper_counts(sgx: int) -> Tuple[int, int]:
    # Paper defaults.
    if sgx == 1:
        return 2_000_000, 1_000_000
    if sgx == 2:
        return 80_000_000, 40_000_000
    die("sgx must be 1 or 2")

def prompt_missing(what: str, paths: Sequence[Path]) -> None:
    print(f"\nMissing dependency for {what}:")
    for p in paths:
        print(f"  - {p}")
    print("Please check `../../README.md` (`needledb/README.md`) for build instructions.\n")
    input("Press Enter to continue (this part will be skipped)...")


def choose_workloads_dir(repo_root: Path) -> Path:
    candidates = [Path("workloads"), Path("YCSB-C") / "workloads"]
    for rel in candidates:
        if (repo_root / rel).is_dir():
            return rel
    prompt_missing("YCSB workload specs directory", [repo_root / p for p in candidates])
    die("Missing workload specs directory (expected ./workloads or ./YCSB-C/workloads)")


def parse_cmd_from_log(log_path: Path) -> Optional[List[str]]:
    try:
        with log_path.open("r", encoding="utf-8", errors="replace") as f:
            for _ in range(50):
                line = f.readline()
                if not line:
                    return None
                if line.startswith("# CMD:"):
                    cmd_str = line[len("# CMD:") :].strip()
                    return shlex.split(cmd_str)
    except FileNotFoundError:
        return None
    return None


def workload_name_from_spec(spec: str) -> str:
    base = Path(spec).name
    stem = base[:-len(".spec")] if base.endswith(".spec") else base
    m = re.fullmatch(r"workload([a-f])", stem, flags=re.IGNORECASE)
    if m:
        return m.group(1).upper()
    if stem == "load":
        return "Load"
    return stem


def parse_ycsb_throughput_ktps(log_path: Path) -> Dict[str, float]:
    cmd = parse_cmd_from_log(log_path)
    workloads: List[str] = []
    if cmd:
        for i, tok in enumerate(cmd):
            if tok == "-W" and i + 1 < len(cmd):
                workloads.append(workload_name_from_spec(cmd[i + 1]))

    load_vals: List[float] = []
    txn_vals: List[float] = []
    expect: Optional[str] = None

    with log_path.open("r", encoding="utf-8", errors="replace") as f:
        for line in f:
            if "# Load throughput" in line:
                expect = "load"
                continue
            if "# Transaction throughput" in line:
                expect = "txn"
                continue

            if expect is None:
                continue

            m = re.search(r"Throughput\s*=\s*([0-9]+(?:\.[0-9]+)?)", line)
            if not m:
                continue

            val = float(m.group(1))
            if expect == "load":
                load_vals.append(val)
            else:
                txn_vals.append(val)
            expect = None

    out: Dict[str, float] = {}
    if load_vals:
        out["Load"] = load_vals[0]
    for i, val in enumerate(txn_vals):
        key = workloads[i] if i < len(workloads) else f"Txn{i+1}"
        out[key] = val
    return out


def avg_throughput_by_workload(log_paths: Sequence[Path]) -> Dict[str, float]:
    by_wl: Dict[str, List[float]] = {}
    for p in log_paths:
        parsed = parse_ycsb_throughput_ktps(p)
        for wl, v in parsed.items():
            by_wl.setdefault(wl, []).append(v)
    return {wl: mean(vals) for wl, vals in by_wl.items() if vals}


def write_report(qdir: Path, title: str, configs: Dict[str, Sequence[Path]]) -> None:
    ensure_dir(qdir)
    report_txt = qdir / "report.txt"

    avgs: Dict[str, Dict[str, float]] = {cfg: avg_throughput_by_workload(paths) for cfg, paths in configs.items()}

    workloads = ["Load", "A", "B", "C", "D", "E", "F"]
    cfg_names = list(configs.keys())

    lines: List[str] = [title, ""]
    lines.append("Avg throughput (KTPS):")
    header = ["Workload"] + cfg_names
    lines.append("\t".join(header))
    for wl in workloads:
        row = [wl]
        for cfg in cfg_names:
            v = avgs.get(cfg, {}).get(wl)
            row.append(f"{v:.3f}" if v is not None else "")
        lines.append("\t".join(row))
    text = "\n".join(lines) + "\n"
    report_txt.write_text(text)
    print(text, end="")
    print(f"Report saved to: {report_txt}")


def run_to_log(
    cmd: List[str],
    log_path: Path,
    *,
    cwd: Path,
    env: Optional[Dict[str, str]] = None,
    label: Optional[str] = None,
) -> int:
    ensure_dir(log_path.parent)

    merged_env = os.environ.copy()
    if env:
        merged_env.update(env)

    # Print only the command line to the terminal; all program output goes to the log file.
    if label:
        print(f"Running {label}...")
    print("+", " ".join(shlex_quote(x) for x in cmd))

    with log_path.open("w", encoding="utf-8") as f:
        f.write(f"# {dt.datetime.now().isoformat(timespec='seconds')}\n")
        f.write("# CMD: " + " ".join(shlex_quote(x) for x in cmd) + "\n\n")
        f.flush()

        completed = subprocess.run(
            cmd,
            cwd=str(cwd),
            env=merged_env,
            stdin=subprocess.DEVNULL,
            stdout=f,
            stderr=subprocess.STDOUT,
            check=False,
        )
        if completed.returncode != 0:
            print(f"  (exit code {completed.returncode}; see {log_path})")
        return completed.returncode


def cleanup_db_files(repo_root: Path) -> None:
    try:
        (repo_root / "splinterdb.db").unlink()
    except FileNotFoundError:
        pass
    try:
        (repo_root / "authbekv.db").unlink()
    except FileNotFoundError:
        pass


def ld_library_path(*paths: Optional[Path]) -> str:
    parts = ["/lib/x86_64-linux-gnu", "/usr/lib/x86_64-linux-gnu"]
    for p in paths:
        if p is not None:
            parts.append(str(p))
    return ":".join(parts)


class Deps:
    def __init__(self, repo_root: Path) -> None:
        self.ycsbc = (repo_root / ".." / ".." / "ycsb-c" / "ycsbc").resolve()
        self.tweezer_ycsb = (repo_root / ".." / ".." / "tweezer" / "binary" / "tweezer-ycsb").resolve()
        self.unmodified_splinterdb_lib = (repo_root / ".." / ".." / "unmodified_splinterdb" / "build" / "lib").resolve()
        self.modified_splinterdb_lib = (repo_root / ".." / ".." / "splinterdb" / "build" / "lib").resolve()
        self.rocksdb_dir = (repo_root / ".." / ".." / "rocksdb").resolve()

    def have_ycsbc(self) -> bool:
        return self.ycsbc.exists()

    def have_tweezer(self) -> bool:
        return self.tweezer_ycsb.exists()


def cmd_needledb_tee_full(
    app: Path,
    *,
    workloads_dir: Path,
    threads: int,
    recordcount: int,
    operationcount: int,
    value_size: int,
    trusted_cache_mb: int,
    memtable_mb: int,
    disk_gb: int,
    io_depth: int,
    maplets: bool,
) -> List[str]:
    memtable_bytes = memtable_mb * 1024 * 1024
    cmd = [str(app), "--ycsb-test", "-db", "authbekv"]
    if not maplets:
        cmd += ["-no-filter"]
    cmd += [
        "-threads",
        str(threads),
        "-L",
        str(workloads_dir / "load.spec"),
        "-w",
        "fieldlength",
        str(value_size),
        "-w",
        "fieldcount",
        "1",
        "-w",
        "recordcount",
        str(recordcount),
        "-W",
        str(workloads_dir / "workloada.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadb.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadc.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadd.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloade.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadf.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-p",
        "authbekv.enclave_cache_size_mb",
        str(trusted_cache_mb),
        "-p",
        "splinterdb.io_async_queue_depth",
        str(io_depth),
        "-p",
        "splinterdb.disk_size_gb",
        str(disk_gb),
        "-p",
        "splinterdb.memtable_capacity",
        str(memtable_bytes),
    ]
    return cmd


def cmd_external_ycsbc_full(
    ycsbc: Path,
    *,
    workloads_dir: Path,
    real_db: str,
    threads: int,
    recordcount: int,
    operationcount: int,
    value_size: int,
    maplets: bool,
    disk_gb: Optional[int] = None,
    memtable_bytes: Optional[int] = None,
) -> List[str]:
    cmd = [str(ycsbc), "-db", real_db]
    if not maplets:
        cmd += ["-no-filter"]
    cmd += [
        "-threads",
        str(threads),
        "-L",
        str(workloads_dir / "load.spec"),
        "-w",
        "fieldlength",
        str(value_size),
        "-w",
        "recordcount",
        str(recordcount),
        "-W",
        str(workloads_dir / "workloada.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadb.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadc.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadd.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloade.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadf.spec"),
        "-w",
        "operationcount",
        str(operationcount),
    ]
    if disk_gb is not None:
        cmd += ["-p", "splinterdb.disk_size_gb", str(disk_gb)]
    if memtable_bytes is not None:
        cmd += ["-p", "splinterdb.memtable_capacity", str(memtable_bytes)]
    return cmd
    return cmd


def cmd_tweezer_full(
    tweezer_ycsb: Path,
    *,
    workloads_dir: Path,
    threads: int,
    recordcount: int,
    operationcount: int,
    value_size: int,
) -> List[str]:
    return [
        str(tweezer_ycsb),
        "-db",
        "rocksdb",
        "-threads",
        str(threads),
        "-L",
        str(workloads_dir / "load.spec"),
        "-w",
        "fieldlength",
        str(value_size),
        "-w",
        "recordcount",
        str(recordcount),
        "-W",
        str(workloads_dir / "workloada.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadb.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadc.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadd.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloade.spec"),
        "-w",
        "operationcount",
        str(operationcount),
        "-W",
        str(workloads_dir / "workloadf.spec"),
        "-w",
        "operationcount",
        str(operationcount),
    ]


def q1(
    *,
    repo_root: Path,
    out_dir: Path,
    sgx: int,
    repeats: int,
    threads: int,
    value_size: int,
    trusted_cache_mb: int,
    memtable_mb: int,
    disk_gb: int,
    io_depth: int,
    workloads_dir: Path,
    deps: Deps,
) -> None:
    qdir = out_dir / "paper_q1"
    ensure_dir(qdir)

    recordcount, operationcount = paper_counts(sgx)
    app = repo_root / "app"
    if not app.exists():
        die(f"Missing ./app at {app} (build first)")

    # NeedleDB in TEE
    nd_dir = qdir / "needledb_tee"
    ensure_dir(nd_dir)
    for i in range(repeats):
        log = nd_dir / f"needledb_tee.{i}.log"
        cleanup_db_files(repo_root)
        cmd = cmd_needledb_tee_full(
            app,
            workloads_dir=workloads_dir,
            threads=threads,
            recordcount=recordcount,
            operationcount=operationcount,
            value_size=value_size,
            trusted_cache_mb=trusted_cache_mb,
            memtable_mb=memtable_mb,
            disk_gb=disk_gb,
            io_depth=io_depth,
            maplets=True,
        )
        run_to_log(cmd, log, cwd=repo_root, label=f"Q1 (needledb_tee) {i+1}/{repeats}")

    if not deps.have_ycsbc():
        prompt_missing("external comparisons (SplinterDB / NeedleDB-noTEE)", [deps.ycsbc])
        (qdir / "SKIPPED_external.txt").write_text(
            "Skipping external systems (SplinterDB/RocksDB/NeedleDB-noTEE): missing ../../ycsb-c/ycsbc\n"
        )
        write_report(
            qdir,
            "Q1 report: NeedleDB vs SplinterDB",
            {"needledb_tee": sorted(nd_dir.glob("*.log"))},
        )
        return

    wl = workloads_dir
    if not (deps.unmodified_splinterdb_lib.exists() and deps.rocksdb_dir.exists()):
        missing = [p for p in (deps.unmodified_splinterdb_lib, deps.rocksdb_dir) if not p.exists()]
        prompt_missing("SplinterDB comparison", missing)
        (qdir / "SKIPPED_splinterdb.txt").write_text(
            "Skipping SplinterDB: missing ../../unmodified_splinterdb/build/lib or ../../rocksdb\n"
        )
    else:
        env = {"LD_LIBRARY_PATH": ld_library_path(deps.unmodified_splinterdb_lib, deps.rocksdb_dir)}
        sp_dir = qdir / "splinterdb"
        ensure_dir(sp_dir)
        memtable_bytes = memtable_mb * 1024 * 1024
        for i in range(repeats):
            cleanup_db_files(repo_root)
            log = sp_dir / f"splinterdb.{i}.log"
            cmd = cmd_external_ycsbc_full(
                deps.ycsbc,
                workloads_dir=wl,
                real_db="splinterdb",
                threads=threads,
                recordcount=recordcount,
                operationcount=operationcount,
                value_size=value_size,
                maplets=True,
                disk_gb=disk_gb,
                memtable_bytes=memtable_bytes,
            )
            run_to_log(cmd, log, cwd=repo_root, env=env, label=f"Q1 (splinterdb) {i+1}/{repeats}")

    if not (deps.modified_splinterdb_lib.exists() and deps.rocksdb_dir.exists()):
        missing = [p for p in (deps.modified_splinterdb_lib, deps.rocksdb_dir) if not p.exists()]
        prompt_missing("NeedleDB-noTEE comparison", missing)
        (qdir / "SKIPPED_needledb_notee.txt").write_text(
            "Skipping NeedleDB-noTEE: missing ../../splinterdb/build/lib or ../../rocksdb\n"
        )
    else:
        env = {"LD_LIBRARY_PATH": ld_library_path(deps.modified_splinterdb_lib, deps.rocksdb_dir)}
        nt_dir = qdir / "needledb_notee"
        ensure_dir(nt_dir)
        memtable_bytes = memtable_mb * 1024 * 1024
        for i in range(repeats):
            cleanup_db_files(repo_root)
            log = nt_dir / f"needledb_notee.{i}.log"
            cmd = cmd_external_ycsbc_full(
                deps.ycsbc,
                workloads_dir=wl,
                real_db="splinterdb",
                threads=threads,
                recordcount=recordcount,
                operationcount=operationcount,
                value_size=value_size,
                maplets=True,
                disk_gb=disk_gb,
                memtable_bytes=memtable_bytes,
            )
            run_to_log(cmd, log, cwd=repo_root, env=env, label=f"Q1 (needledb_notee) {i+1}/{repeats}")

    configs: Dict[str, Sequence[Path]] = {"needledb_tee": sorted(nd_dir.glob("*.log"))}
    sp_dir = qdir / "splinterdb"
    if sp_dir.is_dir():
        configs["splinterdb"] = sorted(sp_dir.glob("*.log"))
    nt_dir = qdir / "needledb_notee"
    if nt_dir.is_dir():
        configs["needledb_notee"] = sorted(nt_dir.glob("*.log"))
    write_report(qdir, "Q1 report: NeedleDB vs SplinterDB", configs)


def q2(
    *,
    repo_root: Path,
    out_dir: Path,
    sgx: int,
    repeats: int,
    threads: int,
    value_size: int,
    trusted_cache_mb: int,
    memtable_mb: int,
    disk_gb: int,
    io_depth: int,
    workloads_dir: Path,
) -> None:
    qdir = out_dir / "paper_q2"
    ensure_dir(qdir)

    recordcount, operationcount = 2_000_000, 1_000_000
    app = repo_root / "app"
    if not app.exists():
        die(f"Missing ./app at {app} (build first; see ../../README.md (needledb/README.md))")

    for maplets in (True, False):
        tag = "maplets_on" if maplets else "maplets_off"
        tdir = qdir / f"needledb_tee_{tag}"
        ensure_dir(tdir)

        for i in range(repeats):
            cleanup_db_files(repo_root)

            log = tdir / f"needledb_tee.{i}.log"
            cmd = cmd_needledb_tee_full(
                app,
                workloads_dir=workloads_dir,
                threads=threads,
                recordcount=recordcount,
                operationcount=operationcount,
                value_size=value_size,
                trusted_cache_mb=trusted_cache_mb,
                memtable_mb=memtable_mb,
                disk_gb=disk_gb,
                io_depth=io_depth,
                maplets=maplets,
            )
            run_to_log(cmd, log, cwd=repo_root, label=f"Q2 ({tag}) {i+1}/{repeats}")

    write_report(
        qdir,
        "Q2 report: Maplets on vs off (NeedleDB in TEE)",
        {
            "maplets_on": sorted((qdir / "needledb_tee_maplets_on").glob("*.log")),
            "maplets_off": sorted((qdir / "needledb_tee_maplets_off").glob("*.log")),
        },
    )


def q3(
    *,
    repo_root: Path,
    out_dir: Path,
    sgx: int,
    repeats: int,
    threads: int,
    value_size: int,
    trusted_cache_sizes_mb: Sequence[int],
    memtable_mb: int,
    disk_gb: int,
    io_depth: int,
    workloads_dir: Path,
) -> None:
    qdir = out_dir / "paper_q3"
    ensure_dir(qdir)

    recordcount, operationcount = 2_000_000, 1_000_000
    app = repo_root / "app"
    if not app.exists():
        die(f"Missing ./app at {app} (build first; see ../../README.md (needledb/README.md))")

    for cache_mb in trusted_cache_sizes_mb:
        cdir = qdir / f"trusted_cache_{cache_mb}mb"
        ensure_dir(cdir)
        for i in range(repeats):
            log = cdir / f"needledb_tee.{i}.log"
            cleanup_db_files(repo_root)
            cmd = cmd_needledb_tee_full(
                app,
                workloads_dir=workloads_dir,
                threads=threads,
                recordcount=recordcount,
                operationcount=operationcount,
                value_size=value_size,
                trusted_cache_mb=cache_mb,
                memtable_mb=memtable_mb,
                disk_gb=disk_gb,
                io_depth=io_depth,
                maplets=True,
            )
            run_to_log(cmd, log, cwd=repo_root, label=f"Q3 (trusted_cache_{cache_mb}mb) {i+1}/{repeats}")

    write_report(
        qdir,
        "Q3 report: Trusted cache size sweep (NeedleDB in TEE)",
        {f"trusted_cache_{mb}mb": sorted((qdir / f"trusted_cache_{mb}mb").glob("*.log")) for mb in trusted_cache_sizes_mb},
    )


def q4(
    *,
    repo_root: Path,
    out_dir: Path,
    repeats: int,
    threads_default: int,
    threads_sweep: Sequence[int],
    value_sizes: Sequence[int],
    trusted_cache_mb: int,
    memtable_mb: int,
    disk_gb: int,
    io_depth: int,
    workloads_dir: Path,
    deps: Deps,
) -> None:
    qdir = out_dir / "paper_q4"
    ensure_dir(qdir)

    if not deps.have_tweezer():
        prompt_missing("TWEEZER comparison", [deps.tweezer_ycsb])
        (qdir / "SKIPPED.txt").write_text("Skipping Q4: missing ../../tweezer/binary/tweezer-ycsb\n")
        return

    recordcount, operationcount = paper_counts(1)
    app = repo_root / "app"
    if not app.exists():
        die(f"Missing ./app at {app} (build first)")

    tweezer_env = {"SCONE_HEAP": "90M", "SCONE_VERSION": "1"}

    odir = qdir / "overall"
    ensure_dir(odir)
    for i in range(repeats):
        cleanup_db_files(repo_root)
        nd_log = odir / f"needledb_tee.{i}.log"
        nd_cmd = cmd_needledb_tee_full(
            app,
            workloads_dir=workloads_dir,
            threads=threads_default,
            recordcount=recordcount,
            operationcount=operationcount,
            value_size=1024,
            trusted_cache_mb=trusted_cache_mb,
            memtable_mb=memtable_mb,
            disk_gb=disk_gb,
            io_depth=io_depth,
            maplets=True,
        )
        run_to_log(nd_cmd, nd_log, cwd=repo_root, label=f"Q4 (overall needledb_tee) {i+1}/{repeats}")

        tw_log = odir / f"tweezer.{i}.log"
        tw_cmd = cmd_tweezer_full(
            deps.tweezer_ycsb,
            workloads_dir=workloads_dir,
            threads=threads_default,
            recordcount=recordcount,
            operationcount=operationcount,
            value_size=1024,
        )
        run_to_log(tw_cmd, tw_log, cwd=repo_root, env=tweezer_env, label=f"Q4 (overall tweezer) {i+1}/{repeats}")

    vdir = qdir / "value_sizes"
    ensure_dir(vdir)
    for v in value_sizes:
        for i in range(repeats):
            cleanup_db_files(repo_root)
            nd_log = vdir / f"needledb_tee.v{v}.{i}.log"
            nd_cmd = cmd_needledb_tee_full(
                app,
                workloads_dir=workloads_dir,
                threads=threads_default,
                recordcount=recordcount,
                operationcount=operationcount,
                value_size=v,
                trusted_cache_mb=trusted_cache_mb,
                memtable_mb=memtable_mb,
                disk_gb=disk_gb,
                io_depth=io_depth,
                maplets=True,
            )
            run_to_log(nd_cmd, nd_log, cwd=repo_root, label=f"Q4 (value_size v={v} needledb_tee) {i+1}/{repeats}")

            tw_log = vdir / f"tweezer.v{v}.{i}.log"
            tw_cmd = cmd_tweezer_full(
                deps.tweezer_ycsb,
                workloads_dir=workloads_dir,
                threads=threads_default,
                recordcount=recordcount,
                operationcount=operationcount,
                value_size=v,
            )
            run_to_log(tw_cmd, tw_log, cwd=repo_root, env=tweezer_env, label=f"Q4 (value_size v={v} tweezer) {i+1}/{repeats}")

    tdir = qdir / "threads"
    ensure_dir(tdir)
    for t in threads_sweep:
        for i in range(repeats):
            cleanup_db_files(repo_root)
            nd_log = tdir / f"needledb_tee.t{t}.{i}.log"
            nd_cmd = cmd_needledb_tee_full(
                app,
                workloads_dir=workloads_dir,
                threads=t,
                recordcount=recordcount,
                operationcount=operationcount,
                value_size=1024,
                trusted_cache_mb=trusted_cache_mb,
                memtable_mb=memtable_mb,
                disk_gb=disk_gb,
                io_depth=io_depth,
                maplets=True,
            )
            run_to_log(nd_cmd, nd_log, cwd=repo_root, label=f"Q4 (threads t={t} needledb_tee) {i+1}/{repeats}")

            tw_log = tdir / f"tweezer.t{t}.{i}.log"
            tw_cmd = cmd_tweezer_full(
                deps.tweezer_ycsb,
                workloads_dir=workloads_dir,
                threads=t,
                recordcount=recordcount,
                operationcount=operationcount,
                value_size=1024,
            )
            run_to_log(tw_cmd, tw_log, cwd=repo_root, env=tweezer_env, label=f"Q4 (threads t={t} tweezer) {i+1}/{repeats}")


def q6(repo_root: Path, out_dir: Path, strategies: Sequence[str], sudo: bool) -> None:
    qdir = out_dir / "paper_q6"
    ensure_dir(qdir)
    script = repo_root / "auth_script" / "auth_test.py"
    if not script.exists():
        die(f"Missing corruption test script: {script}")

    for strat in strategies:
        log = qdir / f"auth_corruption_{strat}.log"
        cmd = [sys.executable, str(script), "--strategy", strat]
        if sudo:
            cmd = ["sudo"] + cmd
        run_to_log(cmd, log, cwd=repo_root, label=f"Q6 ({strat})")


def main() -> None:
    repo_root = Path(__file__).resolve().parents[1]

    if len(sys.argv) > 1 and sys.argv[1] in ("-h", "--help"):
        print(
            "Usage: python3 artifact_evaluation/artifact_evaluation.py [sgx1|sgx2]\n\n"
            "Runs the paper evaluation (Q1-Q6). If no argument is given, it prompts.\n"
        )
        return

    if len(sys.argv) > 2:
        die("too many arguments (only optional sgx1|sgx2 is supported)")

    if len(sys.argv) == 2:
        sgx = 1 if sys.argv[1] == "sgx1" else 2 if sys.argv[1] == "sgx2" else None
        if sgx is None:
            die("expected sgx1 or sgx2")
    else:
        ans = input("Which machine are you running on? (sgx1/sgx2): ").strip().lower()
        if ans not in ("sgx1", "sgx2"):
            die("please answer sgx1 or sgx2")
        sgx = 1 if ans == "sgx1" else 2

    print(
        "\nSelect paper results to reproduce:\n"
        "  1) Q1: NeedleDB vs SplinterDB (overheads)\n"
        "  2) Q2: Maplets on/off (Workload C Only)\n"
        "  3) Q3: Trusted cache sizes\n"
        "  4) Q4: Compare to TWEEZER (SGX1 only)\n"
        "  6) Q6: Corruption detection\n"
        "  a) All of the above (except Q5)\n"
    )
    sel = input("Enter choice (e.g., a or 1,2,6): ").strip().lower()
    if not sel:
        sel = "a"

    chosen: List[str]
    if sel == "a":
        chosen = ["q1", "q2", "q3", "q4", "q6"]
    else:
        m = {
            "1": "q1",
            "2": "q2",
            "3": "q3",
            "4": "q4",
            "6": "q6",
        }
        chosen = []
        for part in sel.split(","):
            part = part.strip()
            if part not in m:
                die(f"invalid selection: {part}")
            chosen.append(m[part])

    repeats = 10
    if any(x in chosen for x in ("q1", "q2", "q3", "q4")):
        ans = input(f"How many times to repeat each benchmark run? [{repeats}]: ").strip()
        if ans:
            try:
                repeats = int(ans)
            except ValueError:
                die("repeats must be an integer")
            if repeats < 1:
                die("repeats must be >= 1")

    run_id = dt.datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = (repo_root / "artifact_evaluation_out" / run_id).resolve()
    ensure_dir(out_dir)
    print("\nRun dir:", out_dir)

    workloads_dir = choose_workloads_dir(repo_root)
    if workloads_dir != Path("workloads"):
        print(f"Using workload specs from: {workloads_dir}")

    deps = Deps(repo_root)

    # Paper defaults (key/value sizes): 24B keys, values vary; defaults 1KiB.
    value_size_default = 1024

    # Paper uses 4-core SGX1 machine; default to 4 threads for most.
    threads_default = 4

    # Paper trusted cache sizes:
    # - SGX1: 48MiB trusted cache for NeedleDB
    # - SGX2: 2GiB trusted cache for most experiments; 48MiB and 1GiB for Q3
    trusted_cache_sgx1 = 48
    trusted_cache_sgx2_default = 2048
    trusted_cache_sizes_q3 = [48, 1024] if sgx == 2 else [48]

    # Default memtable size: 24 MiB.
    memtable_mb = 24

    # Disk/IO settings
    disk_gb = 400
    io_depth = 512

    if "q1" in chosen:
        q1(
            repo_root=repo_root,
            out_dir=out_dir,
            sgx=sgx,
            repeats=repeats,
            threads=threads_default,
            value_size=value_size_default,
            trusted_cache_mb=trusted_cache_sgx2_default if sgx == 2 else trusted_cache_sgx1,
            memtable_mb=memtable_mb,
            disk_gb=disk_gb,
            io_depth=io_depth,
            workloads_dir=workloads_dir,
            deps=deps,
        )

    if "q2" in chosen:
        q2(
            repo_root=repo_root,
            out_dir=out_dir,
            sgx=sgx,
            repeats=repeats,
            threads=threads_default,
            value_size=value_size_default,
            trusted_cache_mb=trusted_cache_sgx2_default if sgx == 2 else trusted_cache_sgx1,
            memtable_mb=memtable_mb,
            disk_gb=disk_gb,
            io_depth=io_depth,
            workloads_dir=workloads_dir,
        )

    if "q3" in chosen:
        q3(
            repo_root=repo_root,
            out_dir=out_dir,
            sgx=sgx,
            repeats=repeats,
            threads=threads_default,
            value_size=value_size_default,
            trusted_cache_sizes_mb=trusted_cache_sizes_q3,
            memtable_mb=memtable_mb,
            disk_gb=disk_gb,
            io_depth=io_depth,
            workloads_dir=workloads_dir,
        )

    if "q4" in chosen:
        if sgx != 1:
            qdir = out_dir / "paper_q4"
            ensure_dir(qdir)
            (qdir / "SKIPPED.txt").write_text("Skipping Q4: paper compares TWEEZER on SGX1.\n")
        else:
            q4(
                repo_root=repo_root,
                out_dir=out_dir,
                repeats=repeats,
                threads_default=threads_default,
                threads_sweep=[1, 2, 4],
                value_sizes=[64, 128, 256, 512, 1024],
                trusted_cache_mb=trusted_cache_sgx1,
                memtable_mb=memtable_mb,
                disk_gb=disk_gb,
                io_depth=io_depth,
                workloads_dir=workloads_dir,
                deps=deps,
            )

    if "q6" in chosen:
        q6_strategies = ["superblock", "filter", "rc_allocator"]
        sudo = input("Run Q6 with sudo? (y/N): ").strip().lower() == "y"
        q6(repo_root, out_dir, strategies=q6_strategies, sudo=sudo)


if __name__ == "__main__":
    main()
