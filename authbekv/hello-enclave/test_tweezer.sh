#!/bin/bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "${SCRIPT_DIR}/../.." && pwd)"

TWEEZER_BIN="${TWEEZER_BIN:-${REPO_DIR}/tweezer/binary/tweezer-ycsb}"
TWEEZER_DB_BENCH="${TWEEZER_DB_BENCH:-${REPO_DIR}/tweezer/binary/tweezer}"
RUNNER_NAME="${RUNNER_NAME:-Tweezer}"
RUNNER_PREFIX="${RUNNER_PREFIX:-tweezer}"
BUILD_HINT="${BUILD_HINT:-${REPO_DIR}/artifact-eval/four-systems/build_tweezer_ratio50_ycsb.sh}"
WORKLOAD_DIR="${WORKLOAD_DIR:-${REPO_DIR}/ycsb-c/workloads}"
DB_DIR="${DB_DIR:-rocksdb.db}"
TEMPLATE_DIR="${TEMPLATE_DIR:-${DB_DIR}.template}"

THREADS="${THREADS:-4}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"
WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
RUN_WORKLOADS="${RUN_WORKLOADS:-workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec}"

# Match the existing Tweezer test harness in this repo.
SCONE_HEAP="${SCONE_HEAP:-256M}"
SCONE_VERSION="${SCONE_VERSION:-2}"
UNTRUSTED_MEMORY_FILE="${UNTRUSTED_MEMORY_FILE:-/app/untrusted_memory}"
UNTRUSTED_MEMORY_SIZE="${UNTRUSTED_MEMORY_SIZE:-8G}"

# The four-system comparison gives TWEEZER the same 114 MiB block-cache
# capacity as native RocksDB (210 MiB minus SplinterDB's four 24 MiB slots).
# Set this empty only when intentionally testing RocksDB's default cache.
TWEEZER_BLOCK_CACHE="${TWEEZER_BLOCK_CACHE:-119537664}"
ROCKSDB_WRITE_BUFFER_SIZE_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES:-67108864}"
ROCKSDB_MAX_WRITE_BUFFER_NUMBER="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER:-2}"
ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE="${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE:-1}"
ROCKSDB_COMPRESSION="${ROCKSDB_COMPRESSION:-kSnappyCompression}"
TWEEZER_DIRECT_IO="${TWEEZER_DIRECT_IO:-0}"
ROCKSDB_LINEAR_SCAN_BLOCKS="${ROCKSDB_LINEAR_SCAN_BLOCKS:-0}"
ROCKSDB_LINEAR_SCAN_RESTART_INTERVAL="${ROCKSDB_LINEAR_SCAN_RESTART_INTERVAL:-1000000}"
ROCKSDB_BLOCK_RESTART_INTERVAL="${ROCKSDB_BLOCK_RESTART_INTERVAL:-}"
SETTLE_TEMPLATE="${SETTLE_TEMPLATE:-1}"
TWEEZER_COMPACTALL_COMPRESSION="${TWEEZER_COMPACTALL_COMPRESSION:-snappy}"
LIMIT="${LIMIT:-32G}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"

CLEAN_DB="${CLEAN_DB:-1}"
REUSE_EXISTING_DB="${REUSE_EXISTING_DB:-0}"
DROP_PAGE_CACHE_AFTER_RESTORE="${DROP_PAGE_CACHE_AFTER_RESTORE:-1}"
IOSTAT_DIR="${IOSTAT_DIR:-${SCRIPT_DIR}}"
IOSTAT_PREFIX="${IOSTAT_PREFIX:-tweezer}"
IOSTAT_DEVICE="${IOSTAT_DEVICE:-/dev/nvme0n1}"
IOSTAT_INTERVAL="${IOSTAT_INTERVAL:-1}"
IOSTAT_DEVICE_NAME="${IOSTAT_DEVICE##*/}"
IOSTAT_TRIGGER_PATTERN="${IOSTAT_TRIGGER_PATTERN:-Enclave hash:}"
MPSTAT_DIR="${MPSTAT_DIR:-${SCRIPT_DIR}}"
MPSTAT_PREFIX="${MPSTAT_PREFIX:-tweezer_cpu}"
MPSTAT_INTERVAL="${MPSTAT_INTERVAL:-1}"
MPSTAT_CPUS="${MPSTAT_CPUS:-${CPU_SET}}"
SCOPESTAT_DIR="${SCOPESTAT_DIR:-${SCRIPT_DIR}}"
SCOPESTAT_PREFIX="${SCOPESTAT_PREFIX:-tweezer_scope_cpu}"
SCOPESTAT_INTERVAL="${SCOPESTAT_INTERVAL:-1}"
PIDSTAT_DIR="${PIDSTAT_DIR:-${SCRIPT_DIR}}"
PIDSTAT_PREFIX="${PIDSTAT_PREFIX:-tweezer_pidstat}"
PIDSTAT_INTERVAL="${PIDSTAT_INTERVAL:-1}"
PIDSTAT_THREADS="${PIDSTAT_THREADS:-0}"
USE_SYSTEMD_SCOPE="${USE_SYSTEMD_SCOPE:-1}"

IOSTAT_PID=""
IOSTAT_LOG=""
MPSTAT_PID=""
MPSTAT_LOG=""
SCOPESTAT_PID=""
SCOPESTAT_LOG=""
PIDSTAT_PID=""
PIDSTAT_LOG=""

cd "${SCRIPT_DIR}"

if [ ! -x "${TWEEZER_BIN}" ]; then
    echo "Missing ${RUNNER_NAME} binary: ${TWEEZER_BIN}" >&2
    echo "Build it first, e.g. run ${BUILD_HINT}" >&2
    exit 1
fi

if [ "${SETTLE_TEMPLATE}" = "1" ] && [ "${REUSE_EXISTING_DB}" != "1" ] && [ ! -x "${TWEEZER_DB_BENCH}" ]; then
    echo "Missing ${RUNNER_NAME} db_bench binary: ${TWEEZER_DB_BENCH}" >&2
    echo "Build it first, e.g. run ${BUILD_HINT}" >&2
    exit 1
fi

if [ ! -d /app ]; then
    echo "Missing /app tmpfs mount." >&2
    echo "Run ${REPO_DIR}/tweezer/script/generate_tmpfs.sh first." >&2
    exit 1
fi

if [ "${USE_SYSTEMD_SCOPE}" = "1" ] && ! command -v systemd-run >/dev/null 2>&1; then
    echo "Missing systemd-run in PATH." >&2
    exit 1
fi

if ! command -v numactl >/dev/null 2>&1; then
    echo "Missing numactl in PATH." >&2
    exit 1
fi

if ! command -v taskset >/dev/null 2>&1; then
    echo "Missing taskset in PATH." >&2
    exit 1
fi

if ! command -v python3 >/dev/null 2>&1; then
    echo "Missing python3 in PATH." >&2
    exit 1
fi

if [ ! -f "${UNTRUSTED_MEMORY_FILE}" ]; then
    fallocate -l "${UNTRUSTED_MEMORY_SIZE}" "${UNTRUSTED_MEMORY_FILE}"
fi

if [ "${CLEAN_DB}" = "1" ] && [ "${REUSE_EXISTING_DB}" != "1" ]; then
    rm -rf -- "${DB_DIR}" "${TEMPLATE_DIR}"
fi

read -r -a workloads <<< "${RUN_WORKLOADS}"

print_cmd() {
    printf '  CMD='
    printf '%q ' "$@"
    printf '\n'
}

print_scoped_cmd() {
    local -a cmd=()

    if [ "${USE_SYSTEMD_SCOPE}" = "1" ]; then
        cmd=(
            systemd-run --scope
            -p "AllowedCPUs=${CPU_SET}"
            -p "AllowedMemoryNodes=${NUMA_NODE}"
            -p "MemoryMax=${LIMIT}"
            -p "MemorySwapMax=0"
            env
            "SCONE_HEAP=${SCONE_HEAP}"
            "SCONE_VERSION=${SCONE_VERSION}"
            taskset --cpu-list "${CPU_SET}"
            numactl "--membind=${NUMA_NODE}"
            "$@"
        )
    else
        cmd=(
            env
            "SCONE_HEAP=${SCONE_HEAP}"
            "SCONE_VERSION=${SCONE_VERSION}"
            taskset --cpu-list "${CPU_SET}"
            numactl "--membind=${NUMA_NODE}"
            "$@"
        )
    fi

    print_cmd "${cmd[@]}"
}

log_db_dir_size() {
    local label="$1"
    local bytes

    if [ -e "${DB_DIR}" ]; then
        echo "DB size ${label}:"
        du -sh -- "${DB_DIR}"
        bytes="$(du -sb -- "${DB_DIR}" | awk '{print $1}')"
        echo "DB_SIZE_BYTES label=${label// /_} bytes=${bytes}"
    else
        echo "DB size ${label}: missing ${DB_DIR}"
    fi
}

run_with_scone_env() {
    if [ "${USE_SYSTEMD_SCOPE}" = "1" ]; then
        systemd-run --scope \
            -p "AllowedCPUs=${CPU_SET}" \
            -p "AllowedMemoryNodes=${NUMA_NODE}" \
            -p "MemoryMax=${LIMIT}" \
            -p "MemorySwapMax=0" \
            env "SCONE_HEAP=${SCONE_HEAP}" "SCONE_VERSION=${SCONE_VERSION}" \
            taskset --cpu-list "${CPU_SET}" \
            numactl "--membind=${NUMA_NODE}" "$@"
    else
        env "SCONE_HEAP=${SCONE_HEAP}" "SCONE_VERSION=${SCONE_VERSION}" \
            taskset --cpu-list "${CPU_SET}" \
            numactl "--membind=${NUMA_NODE}" "$@"
    fi
}

make_scope_unit_name() {
    local run_label="$1"
    local safe_label timestamp random_suffix

    safe_label="$(printf '%s' "${run_label}" | tr -cs '[:alnum:]' '-')"
    safe_label="${safe_label#-}"
    safe_label="${safe_label%-}"
    if [ -z "${safe_label}" ]; then
        safe_label="run"
    fi
    timestamp="$(date +%Y%m%d_%H%M%S)"
    random_suffix="${RANDOM}"
    printf '%s-%s-%s-%d-%s.scope\n' "${RUNNER_PREFIX}" "${safe_label}" "${timestamp}" "$$" "${random_suffix}"
}

run_with_scone_env_logged() {
    local run_label="$1"
    local scope_unit=""
    shift

    if [ "${USE_SYSTEMD_SCOPE}" = "1" ]; then
        scope_unit="$(make_scope_unit_name "${run_label}")"
        echo "Run scope [${run_label}]: ${scope_unit}"

        systemd-run --scope \
            --unit="${scope_unit}" \
            -p "AllowedCPUs=${CPU_SET}" \
            -p "AllowedMemoryNodes=${NUMA_NODE}" \
            -p "MemoryMax=${LIMIT}" \
            -p "MemorySwapMax=0" \
            env \
            "SCONE_HEAP=${SCONE_HEAP}" \
            "SCONE_VERSION=${SCONE_VERSION}" \
            "TWEEZER_RUN_LABEL=${run_label}" \
            taskset --cpu-list "${CPU_SET}" \
            numactl "--membind=${NUMA_NODE}" \
            python3 - "$@" <<'PY'
import os
import signal
import subprocess
import sys

IO_FIELDS = (
    "rchar",
    "wchar",
    "syscr",
    "syscw",
    "read_bytes",
    "write_bytes",
    "cancelled_write_bytes",
)


def read_io_fd(fd):
    os.lseek(fd, 0, os.SEEK_SET)
    data = os.read(fd, 8192).decode("utf-8", errors="replace")
    metrics = {}
    for line in data.splitlines():
        if ":" not in line:
            continue
        key, value = line.split(":", 1)
        try:
            metrics[key.strip()] = int(value.strip())
        except ValueError:
            continue
    return metrics


def format_metrics(metrics):
    return " ".join(f"{field}={metrics.get(field, 0)}" for field in IO_FIELDS)


def format_delta(start_metrics, end_metrics):
    return {
        field: end_metrics.get(field, 0) - start_metrics.get(field, 0)
        for field in IO_FIELDS
    }


label = os.environ.get("TWEEZER_RUN_LABEL", "")
cmd = sys.argv[1:]
proc = subprocess.Popen(cmd)

print(f"Run PID [{label}]: {proc.pid}", flush=True)

io_fd = None
start_metrics = {}
try:
    io_fd = os.open(f"/proc/{proc.pid}/io", os.O_RDONLY)
    start_metrics = read_io_fd(io_fd)
except OSError as exc:
    print(f"Run IO warning [{label}]: pid={proc.pid} open_failed={exc}", flush=True)


def forward_signal(signum, _frame):
    try:
        proc.send_signal(signum)
    except ProcessLookupError:
        pass


signal.signal(signal.SIGINT, forward_signal)
signal.signal(signal.SIGTERM, forward_signal)

try:
    os.waitid(os.P_PID, proc.pid, os.WEXITED | os.WNOWAIT)
    if io_fd is not None:
        end_metrics = read_io_fd(io_fd)
        print(
            f"Run IO final [{label}]: pid={proc.pid} {format_metrics(end_metrics)}",
            flush=True,
        )
        print(
            f"Run IO delta [{label}]: pid={proc.pid} {format_metrics(format_delta(start_metrics, end_metrics))}",
            flush=True,
        )
finally:
    if io_fd is not None:
        os.close(io_fd)

returncode = proc.wait()
if returncode < 0:
    sys.exit(128 + (-returncode))
sys.exit(returncode)
PY
    else
        echo "Run scope [${run_label}]: disabled"
        env \
            "SCONE_HEAP=${SCONE_HEAP}" \
            "SCONE_VERSION=${SCONE_VERSION}" \
            "TWEEZER_RUN_LABEL=${run_label}" \
            taskset --cpu-list "${CPU_SET}" \
            numactl "--membind=${NUMA_NODE}" \
            python3 - "$@" <<'PY'
import os
import signal
import subprocess
import sys

IO_FIELDS = (
    "rchar",
    "wchar",
    "syscr",
    "syscw",
    "read_bytes",
    "write_bytes",
    "cancelled_write_bytes",
)


def read_io_fd(fd):
    os.lseek(fd, 0, os.SEEK_SET)
    data = os.read(fd, 8192).decode("utf-8", errors="replace")
    metrics = {}
    for line in data.splitlines():
        if ":" not in line:
            continue
        key, value = line.split(":", 1)
        try:
            metrics[key.strip()] = int(value.strip())
        except ValueError:
            continue
    return metrics


def format_metrics(metrics):
    return " ".join(f"{field}={metrics.get(field, 0)}" for field in IO_FIELDS)


def format_delta(start_metrics, end_metrics):
    return {
        field: end_metrics.get(field, 0) - start_metrics.get(field, 0)
        for field in IO_FIELDS
    }


label = os.environ.get("TWEEZER_RUN_LABEL", "")
cmd = sys.argv[1:]
proc = subprocess.Popen(cmd)

print(f"Run PID [{label}]: {proc.pid}", flush=True)

io_fd = None
start_metrics = {}
try:
    io_fd = os.open(f"/proc/{proc.pid}/io", os.O_RDONLY)
    start_metrics = read_io_fd(io_fd)
except OSError as exc:
    print(f"Run IO warning [{label}]: pid={proc.pid} open_failed={exc}", flush=True)


def forward_signal(signum, _frame):
    try:
        proc.send_signal(signum)
    except ProcessLookupError:
        pass


signal.signal(signal.SIGINT, forward_signal)
signal.signal(signal.SIGTERM, forward_signal)

try:
    os.waitid(os.P_PID, proc.pid, os.WEXITED | os.WNOWAIT)
    if io_fd is not None:
        end_metrics = read_io_fd(io_fd)
        print(
            f"Run IO final [{label}]: pid={proc.pid} {format_metrics(end_metrics)}",
            flush=True,
        )
        print(
            f"Run IO delta [{label}]: pid={proc.pid} {format_metrics(format_delta(start_metrics, end_metrics))}",
            flush=True,
        )
finally:
    if io_fd is not None:
        os.close(io_fd)

returncode = proc.wait()
if returncode < 0:
    sys.exit(128 + (-returncode))
sys.exit(returncode)
PY
    fi
}

make_monitor_log_path() {
    local output_dir="$1"
    local prefix="$2"
    local run_label="$3"
    local safe_label timestamp

    safe_label="${run_label//\//_}"
    safe_label="${safe_label// /_}"
    timestamp="$(date +%Y%m%d_%H%M%S)"
    mkdir -p -- "${output_dir}"
    if [ -n "${prefix}" ]; then
        mktemp "${output_dir}/${timestamp}_${prefix}_${safe_label}.XXXXXX.log"
    else
        mktemp "${output_dir}/${timestamp}_${safe_label}.XXXXXX.log"
    fi
}

current_iostat_line() {
    if ! command -v iostat >/dev/null 2>&1; then
        return 0
    fi

    iostat -m "${IOSTAT_DEVICE}" 2>/dev/null \
        | awk -v device="${IOSTAT_DEVICE_NAME}" '$1 == device { print; exit }'
}

start_iostat_capture() {
    local run_label="$1"

    stop_iostat_monitor
    if ! command -v iostat >/dev/null 2>&1; then
        IOSTAT_LOG=""
        return
    fi

    IOSTAT_LOG="$(make_monitor_log_path "${IOSTAT_DIR}" "${IOSTAT_PREFIX}" "${run_label}")"
    if command -v stdbuf >/dev/null 2>&1; then
        stdbuf -oL -eL iostat -m -x -t -y "${IOSTAT_INTERVAL}" "${IOSTAT_DEVICE}" \
            > "${IOSTAT_LOG}" 2>&1 &
    else
        iostat -m -x -t -y "${IOSTAT_INTERVAL}" "${IOSTAT_DEVICE}" \
            > "${IOSTAT_LOG}" 2>&1 &
    fi
    IOSTAT_PID=$!
    echo "Recording iostat for ${run_label}: ${IOSTAT_LOG}"
}

stop_iostat_monitor() {
    if [ -n "${IOSTAT_PID}" ] && kill -0 "${IOSTAT_PID}" 2>/dev/null; then
        kill "${IOSTAT_PID}" 2>/dev/null || true
        wait "${IOSTAT_PID}" 2>/dev/null || true
    fi
    IOSTAT_PID=""
    if [ -n "${IOSTAT_LOG}" ]; then
        echo "Saved iostat log: ${IOSTAT_LOG}"
    fi
    IOSTAT_LOG=""
}

start_mpstat_capture() {
    local run_label="$1"

    stop_mpstat_monitor
    if ! command -v mpstat >/dev/null 2>&1; then
        MPSTAT_LOG=""
        return
    fi

    MPSTAT_LOG="$(make_monitor_log_path "${MPSTAT_DIR}" "${MPSTAT_PREFIX}" "${run_label}")"
    if command -v stdbuf >/dev/null 2>&1; then
        stdbuf -oL -eL mpstat -P "${MPSTAT_CPUS}" "${MPSTAT_INTERVAL}" \
            > "${MPSTAT_LOG}" 2>&1 &
    else
        mpstat -P "${MPSTAT_CPUS}" "${MPSTAT_INTERVAL}" \
            > "${MPSTAT_LOG}" 2>&1 &
    fi
    MPSTAT_PID=$!
    echo "Recording mpstat for ${run_label}: ${MPSTAT_LOG}"
}

stop_mpstat_monitor() {
    if [ -n "${MPSTAT_PID}" ] && kill -0 "${MPSTAT_PID}" 2>/dev/null; then
        kill "${MPSTAT_PID}" 2>/dev/null || true
        wait "${MPSTAT_PID}" 2>/dev/null || true
    fi
    MPSTAT_PID=""
    if [ -n "${MPSTAT_LOG}" ]; then
        echo "Saved mpstat log: ${MPSTAT_LOG}"
    fi
    MPSTAT_LOG=""
}

start_scope_cpu_capture() {
    local run_label="$1"
    local process_pid="$2"
    local scope_unit="${3:-}"

    stop_scope_cpu_monitor
    SCOPESTAT_LOG="$(make_monitor_log_path "${SCOPESTAT_DIR}" "${SCOPESTAT_PREFIX}" "${run_label}")"
    python3 - "${process_pid}" "${SCOPESTAT_INTERVAL}" "${scope_unit}" > "${SCOPESTAT_LOG}" 2>&1 <<'PY' &
import pathlib
import signal
import sys
import time


def find_cpu_source(control_group):
    relative = control_group.lstrip("/")
    v2_path = pathlib.Path("/sys/fs/cgroup") / relative / "cpu.stat"
    if v2_path.exists():
        return v2_path, "v2"

    v1_candidates = [
        pathlib.Path("/sys/fs/cgroup/cpu,cpuacct") / relative / "cpuacct.usage",
        pathlib.Path("/sys/fs/cgroup/cpuacct") / relative / "cpuacct.usage",
        pathlib.Path("/sys/fs/cgroup/cpu") / relative / "cpuacct.usage",
    ]
    for stat_path in v1_candidates:
        if stat_path.exists():
            return stat_path, "v1"
    return None, None


def find_control_group_for_pid(pid):
    cgroup_path = pathlib.Path(f"/proc/{pid}/cgroup")
    for _ in range(100):
        try:
            lines = cgroup_path.read_text(encoding="utf-8").splitlines()
        except FileNotFoundError:
            return None

        unified = None
        cpu_v1 = None
        for line in lines:
            parts = line.split(":", 2)
            if len(parts) != 3:
                continue
            _hierarchy, controllers, path = parts
            if controllers == "":
                unified = path
                break
            controller_set = set(controllers.split(","))
            if {"cpu", "cpuacct"} & controller_set:
                cpu_v1 = path

        chosen = unified or cpu_v1
        if chosen:
            return chosen
        time.sleep(0.1)
    return None


def read_usage(stat_path, version):
    if version == "v2":
        metrics = {"usage_usec": 0, "user_usec": 0, "system_usec": 0}
        for line in stat_path.read_text(encoding="utf-8").splitlines():
            parts = line.split()
            if len(parts) != 2:
                continue
            key, value = parts
            if key in metrics:
                metrics[key] = int(value)
        return metrics

    usage_ns = int(stat_path.read_text(encoding="utf-8").strip() or "0")
    usage_usec = usage_ns / 1000.0
    return {"usage_usec": usage_usec, "user_usec": 0.0, "system_usec": 0.0}


def wait_for_stat_path(pid):
    control_group = find_control_group_for_pid(pid)
    if not control_group:
        return None, None, None
    stat_path, version = find_cpu_source(control_group)
    if stat_path is None:
        return control_group, None, None
    return control_group, stat_path, version


running = True


def stop(_signum, _frame):
    global running
    running = False


signal.signal(signal.SIGINT, stop)
signal.signal(signal.SIGTERM, stop)

pid = sys.argv[1]
interval = float(sys.argv[2])
unit_name = sys.argv[3]
control_group, stat_path, version = wait_for_stat_path(pid)

print(f"# pid={pid} unit={unit_name or '-'} interval_s={interval:g}", flush=True)
if stat_path is None:
    print(
        f"# warning: could not resolve cgroup cpu stats for pid={pid} control_group={control_group or '-'}",
        flush=True,
    )
    sys.exit(0)

print(f"# control_group={control_group} cpu_source={stat_path} format={version}", flush=True)
print(
    "timestamp epoch_s total_pct user_pct system_pct delta_total_usec delta_user_usec delta_system_usec",
    flush=True,
)

try:
    previous = read_usage(stat_path, version)
except FileNotFoundError:
    sys.exit(0)
previous_time = time.time()

while running:
    time.sleep(interval)
    if not stat_path.exists():
        break
    current_time = time.time()
    try:
        current = read_usage(stat_path, version)
    except FileNotFoundError:
        break
    elapsed = current_time - previous_time
    if elapsed <= 0:
        previous = current
        previous_time = current_time
        continue

    delta_total = current["usage_usec"] - previous["usage_usec"]
    delta_user = current["user_usec"] - previous["user_usec"]
    delta_system = current["system_usec"] - previous["system_usec"]
    total_pct = 100.0 * delta_total / (elapsed * 1_000_000.0)
    user_pct = 100.0 * delta_user / (elapsed * 1_000_000.0)
    system_pct = 100.0 * delta_system / (elapsed * 1_000_000.0)

    print(
        f"{time.strftime('%Y-%m-%dT%H:%M:%S', time.localtime(current_time))} "
        f"{current_time:.3f} {total_pct:.2f} {user_pct:.2f} {system_pct:.2f} "
        f"{delta_total:.0f} {delta_user:.0f} {delta_system:.0f}",
        flush=True,
    )
    previous = current
    previous_time = current_time
PY
    SCOPESTAT_PID=$!
    echo "Recording scope CPU for ${run_label} (pid ${process_pid}${scope_unit:+, scope ${scope_unit}}): ${SCOPESTAT_LOG}"
}

stop_scope_cpu_monitor() {
    if [ -n "${SCOPESTAT_PID}" ] && kill -0 "${SCOPESTAT_PID}" 2>/dev/null; then
        kill "${SCOPESTAT_PID}" 2>/dev/null || true
        wait "${SCOPESTAT_PID}" 2>/dev/null || true
    fi
    SCOPESTAT_PID=""
    if [ -n "${SCOPESTAT_LOG}" ]; then
        echo "Saved scope CPU log: ${SCOPESTAT_LOG}"
    fi
    SCOPESTAT_LOG=""
}

start_pidstat_capture() {
    local run_label="$1"
    local process_pid="$2"
    local -a cmd=(pidstat -u -h -p "${process_pid}" "${PIDSTAT_INTERVAL}")

    stop_pidstat_monitor
    if ! command -v pidstat >/dev/null 2>&1; then
        PIDSTAT_LOG=""
        return
    fi

    if [ "${PIDSTAT_THREADS}" = "1" ]; then
        cmd=(pidstat -u -t -h -p "${process_pid}" "${PIDSTAT_INTERVAL}")
    fi

    PIDSTAT_LOG="$(make_monitor_log_path "${PIDSTAT_DIR}" "${PIDSTAT_PREFIX}" "${run_label}")"
    if command -v stdbuf >/dev/null 2>&1; then
        stdbuf -oL -eL "${cmd[@]}" > "${PIDSTAT_LOG}" 2>&1 &
    else
        "${cmd[@]}" > "${PIDSTAT_LOG}" 2>&1 &
    fi
    PIDSTAT_PID=$!
    echo "Recording pidstat for ${run_label} (pid ${process_pid}): ${PIDSTAT_LOG}"
}

stop_pidstat_monitor() {
    if [ -n "${PIDSTAT_PID}" ] && kill -0 "${PIDSTAT_PID}" 2>/dev/null; then
        kill "${PIDSTAT_PID}" 2>/dev/null || true
        wait "${PIDSTAT_PID}" 2>/dev/null || true
    fi
    PIDSTAT_PID=""
    if [ -n "${PIDSTAT_LOG}" ]; then
        echo "Saved pidstat log: ${PIDSTAT_LOG}"
    fi
    PIDSTAT_LOG=""
}

log_process_affinity() {
    local run_label="$1"
    local process_pid="$2"
    local affinity=""

    if ! command -v taskset >/dev/null 2>&1; then
        return
    fi

    affinity="$(taskset -pc "${process_pid}" 2>/dev/null | awk -F': ' 'NR == 1 {print $2}')"
    if [ -n "${affinity}" ]; then
        echo "Run affinity [${run_label}]: pid=${process_pid} requested=${CPU_SET} current=${affinity}"
    fi
}

cleanup() {
    stop_iostat_monitor
    stop_mpstat_monitor
    stop_scope_cpu_monitor
    stop_pidstat_monitor
}

run_with_delayed_iostat_capture() {
    local run_label="$1"
    shift

    local app_pid=""
    local line=""
    local saw_trigger=0
    local scope_started=0
    local run_scope=""
    local run_pid=""
    local status=0
    local stream_dir=""
    local stream_path=""

    stop_iostat_monitor
    stop_mpstat_monitor
    stop_scope_cpu_monitor
    stop_pidstat_monitor
    stream_dir="$(mktemp -d)"
    stream_path="${stream_dir}/app.output"
    mkfifo "${stream_path}"

    echo "Waiting for iostat trigger: ${IOSTAT_TRIGGER_PATTERN}"

    set +e
    run_with_scone_env_logged "${run_label}" "$@" > "${stream_path}" 2>&1 &
    app_pid="$!"
    while IFS= read -r line || [ -n "${line}" ]; do
        printf '%s\n' "${line}"
        if [ -z "${run_scope}" ] && [[ "${line}" =~ ^Run\ scope\ \[[^]]+\]:\ (.+)$ ]]; then
            run_scope="${BASH_REMATCH[1]}"
        fi
        if [ -z "${run_pid}" ] && [[ "${line}" =~ ^Run\ PID\ \[[^]]+\]:\ ([0-9]+)$ ]]; then
            run_pid="${BASH_REMATCH[1]}"
        fi
        if [ "${scope_started}" -eq 0 ] && [ -n "${run_pid}" ]; then
            log_process_affinity "${run_label}" "${run_pid}"
            start_scope_cpu_capture "${run_label}" "${run_pid}" "${run_scope}"
            scope_started=1
            start_pidstat_capture "${run_label}" "${run_pid}"
        fi
        if [ "${saw_trigger}" -eq 0 ] && [[ "${line}" == *"${IOSTAT_TRIGGER_PATTERN}"* ]]; then
            saw_trigger=1
            start_iostat_capture "${run_label}"
            start_mpstat_capture "${run_label}"
        fi
    done < "${stream_path}"
    wait "${app_pid}"
    status=$?
    set -e

    rm -f -- "${stream_path}"
    rmdir -- "${stream_dir}" 2>/dev/null || true

    if [ "${saw_trigger}" -eq 0 ]; then
        echo "Warning: never saw iostat trigger: ${IOSTAT_TRIGGER_PATTERN}" >&2
    fi

    stop_iostat_monitor
    stop_mpstat_monitor
    stop_scope_cpu_monitor
    stop_pidstat_monitor
    return "${status}"
}

evict_linux_page_cache() {
    if [ "${DROP_PAGE_CACHE_AFTER_RESTORE}" != "1" ]; then
        return
    fi

    echo "Flushing restored DB data and dropping Linux page cache"
    sync

    if [ -w /proc/sys/vm/drop_caches ]; then
        echo 3 > /proc/sys/vm/drop_caches
    else
        echo "Warning: cannot write /proc/sys/vm/drop_caches; skipping page-cache drop" >&2
    fi
}

build_ycsb_cmd() {
    local mode="$1"
    local workload="${2:-}"

    local -a cmd=(
        "${TWEEZER_BIN}"
        -db rocksdb
        -threads "${THREADS}"
    )

    if [ "${mode}" = "load" ]; then
        cmd+=(
            -L "${WORKLOAD_DIR}/load.spec"
            -w fieldlength "${FIELD_LENGTH}"
            -w fieldcount "${FIELD_COUNT}"
            -w zeropadding "${ZERO_PADDING}"
            -w recordcount "${RECORD_COUNT}"
        )
    else
        cmd+=(
            -P "${WORKLOAD_DIR}/load.spec"
            -w fieldlength "${FIELD_LENGTH}"
            -w fieldcount "${FIELD_COUNT}"
            -w zeropadding "${ZERO_PADDING}"
            -w recordcount "${RECORD_COUNT}"
            -W "${WORKLOAD_DIR}/${workload}"
            -w operationcount "${WARMUP_OPS}"
            -W "${WORKLOAD_DIR}/${workload}"
            -w operationcount "${MEASURE_OPS}"
        )

        # if [ "${workload}" = "workloadc.spec" ]; then
        #     cmd+=(
        #         -p rocksdb.options.disable_auto_compactions true
        #     )
        # fi
    fi

    cmd+=(
        -p rocksdb.database_filename "${DB_DIR}"
        -p rocksdb.options.write_buffer_size "${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}"
        -p rocksdb.options.max_write_buffer_number "${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}"
        -p rocksdb.options.min_write_buffer_number_to_merge "${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE}"
        -p rocksdb.options.compression "${ROCKSDB_COMPRESSION}"
    )

    # if [ "${TWEEZER_DIRECT_IO}" = "1" ]; then
    #     cmd+=(
    #         -p rocksdb.options.allow_mmap_reads false
    #         -p rocksdb.options.use_direct_reads true
    #         -p rocksdb.options.use_direct_io_for_flush_and_compaction true
    #     )
    # fi

    if [ -n "${TWEEZER_BLOCK_CACHE}" ]; then
        cmd+=(
            -p rocksdb.options.block_based_table_factory
            "{block_cache=${TWEEZER_BLOCK_CACHE};}"
        )
    fi

    printf '%s\n' "${cmd[@]}"
}

effective_block_restart_interval() {
    if [ -n "${ROCKSDB_BLOCK_RESTART_INTERVAL}" ]; then
        printf '%s\n' "${ROCKSDB_BLOCK_RESTART_INTERVAL}"
    elif [ "${ROCKSDB_LINEAR_SCAN_BLOCKS}" = "1" ]; then
        printf '%s\n' "${ROCKSDB_LINEAR_SCAN_RESTART_INTERVAL}"
    fi
}

append_restart_interval_ycsb_props() {
    local -n cmd_ref="$1"
    local block_restart_interval

    block_restart_interval="$(effective_block_restart_interval)"
    if [ -n "${block_restart_interval}" ]; then
        cmd_ref+=(
            -p rocksdb.options.block_restart_interval "${block_restart_interval}"
        )
    fi
}

append_restart_interval_db_bench_flags() {
    local -n cmd_ref="$1"
    local block_restart_interval

    block_restart_interval="$(effective_block_restart_interval)"
    if [ -n "${block_restart_interval}" ]; then
        cmd_ref+=(
            "--block_restart_interval=${block_restart_interval}"
        )
    fi
}

run_ycsb_phase() {
    local mode="$1"
    local workload="${2:-}"
    local iostat_label=""
    local -a cmd=()

    while IFS= read -r line; do
        cmd+=("${line}")
    done < <(build_ycsb_cmd "${mode}" "${workload}")
    append_restart_interval_ycsb_props cmd

    if [ "${mode}" = "load" ]; then
        echo "Preparing template DB with load.spec"
        iostat_label="load"
    else
        echo "Running ${workload} from template state"
        iostat_label="${workload}"
    fi
    print_scoped_cmd "${cmd[@]}"
    if ! run_with_delayed_iostat_capture "${iostat_label}" "${cmd[@]}"; then
        return 1
    fi
}

settle_template_db() {
    local -a cmd=(
        "${TWEEZER_DB_BENCH}"
        "--benchmarks=compactall"
        "--db=${DB_DIR}"
        "--use_existing_db=true"
        "--threads=1"
        "--compression_type=${TWEEZER_COMPACTALL_COMPRESSION}"
    )
    append_restart_interval_db_bench_flags cmd

    echo "Settling template DB with compactall"
    print_scoped_cmd "${cmd[@]}"
    run_with_scone_env "${cmd[@]}"
}

snapshot_template_db() {
    rm -rf -- "${TEMPLATE_DIR}"
    cp -a "${DB_DIR}" "${TEMPLATE_DIR}"
}

restore_template_db() {
    rm -rf -- "${DB_DIR}"
    cp -a "${TEMPLATE_DIR}" "${DB_DIR}"
}

prepare_template_db() {
    if [ "${REUSE_EXISTING_DB}" = "1" ]; then
        if [ ! -d "${DB_DIR}" ]; then
            echo "Missing existing DB for reuse mode: ${DB_DIR}" >&2
            exit 1
        fi

        echo "Using existing DB as template source: ${DB_DIR}"
        snapshot_template_db
        return
    fi

    if [ -d "${TEMPLATE_DIR}" ]; then
        echo "Reusing existing template DB: ${TEMPLATE_DIR}"
        return
    fi

    rm -rf -- "${DB_DIR}"
    run_ycsb_phase load
    log_db_dir_size "after load"
    if [ "${SETTLE_TEMPLATE}" = "1" ]; then
        settle_template_db
        log_db_dir_size "after compactall"
    fi
    snapshot_template_db
}

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

start=$(date +%s%N)
SGX_BEFORE="$(cat /proc/sgx_stats 2>/dev/null || true)"
BEFORE="$(current_iostat_line || true)"

echo "Running ${RUNNER_NAME} with:"
echo "  SCONE_HEAP=${SCONE_HEAP}"
echo "  SCONE_VERSION=${SCONE_VERSION}"
echo "  DB_DIR=${DB_DIR}"
echo "  TEMPLATE_DIR=${TEMPLATE_DIR}"
echo "  RECORD_COUNT=${RECORD_COUNT}"
echo "  WARMUP_OPS=${WARMUP_OPS}"
echo "  MEASURE_OPS=${MEASURE_OPS}"
echo "  FIELD_LENGTH=${FIELD_LENGTH}"
echo "  FIELD_COUNT=${FIELD_COUNT}"
echo "  ZERO_PADDING=${ZERO_PADDING}"
if [ -n "${TWEEZER_BLOCK_CACHE}" ]; then
echo "  TWEEZER_BLOCK_CACHE=${TWEEZER_BLOCK_CACHE}"
fi
echo "  ROCKSDB_WRITE_BUFFER_SIZE_BYTES=${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}"
echo "  ROCKSDB_MAX_WRITE_BUFFER_NUMBER=${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}"
echo "  ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE=${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE}"
echo "  ROCKSDB_COMPRESSION=${ROCKSDB_COMPRESSION}"
echo "  TWEEZER_DIRECT_IO=${TWEEZER_DIRECT_IO}"
echo "  ROCKSDB_LINEAR_SCAN_BLOCKS=${ROCKSDB_LINEAR_SCAN_BLOCKS}"
echo "  ROCKSDB_LINEAR_SCAN_RESTART_INTERVAL=${ROCKSDB_LINEAR_SCAN_RESTART_INTERVAL}"
echo "  ROCKSDB_BLOCK_RESTART_INTERVAL=${ROCKSDB_BLOCK_RESTART_INTERVAL}"
echo "  SETTLE_TEMPLATE=${SETTLE_TEMPLATE}"
echo "  TWEEZER_COMPACTALL_COMPRESSION=${TWEEZER_COMPACTALL_COMPRESSION}"
echo "  LIMIT=${LIMIT}"
echo "  REUSE_EXISTING_DB=${REUSE_EXISTING_DB}"
echo "  CPU_SET=${CPU_SET}"
echo "  NUMA_NODE=${NUMA_NODE}"
echo "  DROP_PAGE_CACHE_AFTER_RESTORE=${DROP_PAGE_CACHE_AFTER_RESTORE}"
echo "  RUN_WORKLOADS=${RUN_WORKLOADS}"
echo "  IOSTAT_DEVICE=${IOSTAT_DEVICE}"
echo "  IOSTAT_INTERVAL=${IOSTAT_INTERVAL}"
echo "  IOSTAT_DIR=${IOSTAT_DIR}"
echo "  IOSTAT_PREFIX=${IOSTAT_PREFIX}"
echo "  IOSTAT_TRIGGER_PATTERN=${IOSTAT_TRIGGER_PATTERN}"
echo "  MPSTAT_INTERVAL=${MPSTAT_INTERVAL}"
echo "  MPSTAT_DIR=${MPSTAT_DIR}"
echo "  MPSTAT_PREFIX=${MPSTAT_PREFIX}"
echo "  MPSTAT_CPUS=${MPSTAT_CPUS}"
echo "  SCOPESTAT_INTERVAL=${SCOPESTAT_INTERVAL}"
echo "  SCOPESTAT_DIR=${SCOPESTAT_DIR}"
echo "  SCOPESTAT_PREFIX=${SCOPESTAT_PREFIX}"
echo "  PIDSTAT_INTERVAL=${PIDSTAT_INTERVAL}"
echo "  PIDSTAT_DIR=${PIDSTAT_DIR}"
echo "  PIDSTAT_PREFIX=${PIDSTAT_PREFIX}"
echo "  PIDSTAT_THREADS=${PIDSTAT_THREADS}"

prepare_template_db

skip_restore_once=0
if [ "${REUSE_EXISTING_DB}" = "1" ]; then
    skip_restore_once=1
fi

for workload in "${workloads[@]}"; do
    if [ "${skip_restore_once}" = "1" ]; then
        echo "Using current DB state for first workload: ${workload}"
        skip_restore_once=0
    else
        restore_template_db
    fi
    log_db_dir_size "before ${workload}"
    evict_linux_page_cache
    run_ycsb_phase run "${workload}"
    log_db_dir_size "after ${workload}"
done

iostat "${IOSTAT_DEVICE}" 2>/dev/null | grep Device || true

AFTER="$(current_iostat_line || true)"
SGX_AFTER="$(cat /proc/sgx_stats 2>/dev/null || true)"
end=$(date +%s%N)

echo "${BEFORE}"
echo "${AFTER}"

if [ -n "${SGX_BEFORE}" ] || [ -n "${SGX_AFTER}" ]; then
    echo "SGX before:"
    echo "${SGX_BEFORE}"
    echo "SGX after:"
    echo "${SGX_AFTER}"
fi

elapsed_ns=$((end - start))
echo "Elapsed ns: ${elapsed_ns}"
