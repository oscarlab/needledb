#!/usr/bin/env bash
ARTIFACT_ENV="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/artifact-eval/env.sh"
if [[ -f "${ARTIFACT_ENV}" ]]; then source "${ARTIFACT_ENV}"; fi

set -euo pipefail

usage() {
  echo "Usage: $0 [--keep-db] [--skip-load] [--load-only]"
}

KEEP_DB_ON_EXIT="${KEEP_DB_ON_EXIT:-0}"
SKIP_LOAD="${SKIP_LOAD:-0}"
LOAD_ONLY="${LOAD_ONLY:-0}"
REUSED_EXISTING_DB=0
REUSED_EXISTING_SNAPSHOT=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --keep-db)
      KEEP_DB_ON_EXIT=1
      ;;
    --skip-load)
      SKIP_LOAD=1
      ;;
    --load-only)
      LOAD_ONLY=1
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown argument: $1" >&2
      usage >&2
      exit 1
      ;;
  esac
  shift
done

cd "$(dirname "$0")"

YCSB_BIN="${YCSB_BIN:-./ycsbc}"
if [[ ! -x "${YCSB_BIN}" ]]; then
  echo "Missing YCSB binary: ${YCSB_BIN}" >&2
  exit 1
fi

SPLINTER_BUILD_DIR="${SPLINTER_BUILD_DIR:-${SPLINTERDB_BASELINE_ROOT}/build}"
SPLINTER_LIB_DIR="${SPLINTER_LIB_DIR:-${SPLINTER_BUILD_DIR}/release/lib}"
export LD_LIBRARY_PATH="/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:${SPLINTER_LIB_DIR}:../rocksdb${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
echo "Using SPLINTER_BUILD_DIR=${SPLINTER_BUILD_DIR}"
echo "Using SPLINTER_LIB_DIR=${SPLINTER_LIB_DIR}"

DB_NAME="splinterdb"
LOAD_SPEC="workloads/load.spec"
SNAPSHOT_DB="splinterdb.db.after_load"

THREADS="${THREADS:-4}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"
# RECORD_COUNT="${RECORD_COUNT:-80000}"

WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
# WARMUP_OPS="${WARMUP_OPS:-40000}"
# MEASURE_OPS="${MEASURE_OPS:-40000}"
WARMUP_OPS_E="${WARMUP_OPS_E:-${WARMUP_OPS}}"
MEASURE_OPS_E="${MEASURE_OPS_E:-${MEASURE_OPS}}"
RUN_WORKLOADS="${RUN_WORKLOADS:-workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec}"

SPLINTERDB_CACHE_SIZE_MB="${SPLINTERDB_CACHE_SIZE_MB:-2048}"
SPLINTERDB_MEMTABLE_CAPACITY_MB="${SPLINTERDB_MEMTABLE_CAPACITY_MB:-24}"
SPLINTERDB_DISK_SIZE_GB="${SPLINTERDB_DISK_SIZE_GB:-350}"
SPLINTERDB_MAX_BRANCHES_PER_NODE="${SPLINTERDB_MAX_BRANCHES_PER_NODE:-16}"
SPLINTERDB_FANOUT="${SPLINTERDB_FANOUT:-5}"
COOLDOWN_SEC="${COOLDOWN_SEC:-10}"
LIMIT="${LIMIT:-4G}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
IOSTAT_INTERVAL_SEC="${IOSTAT_INTERVAL_SEC:-60}"
IOSTAT_OUT_DIR="${IOSTAT_OUT_DIR:-results/iostat}"
IOSTAT_DEVICE="${IOSTAT_DEVICE:-nvme0n1}"
RUN_LOG_OUT_DIR="${RUN_LOG_OUT_DIR:-results/run_logs}"
RUN_RETRIES="${RUN_RETRIES:-3}"
RETRY_DELAY_SEC="${RETRY_DELAY_SEC:-10}"
SPLINTERDB_SYSTEMD_USER="${SPLINTERDB_SYSTEMD_USER:-0}"

case "${SPLINTERDB_SYSTEMD_USER}" in
  0) SYSTEMD_RUN=(systemd-run --scope) ;;
  1) SYSTEMD_RUN=(systemd-run --user --scope) ;;
  *)
    echo "SPLINTERDB_SYSTEMD_USER must be 0 or 1." >&2
    exit 2
    ;;
esac

IOSTAT_PID=""
IOSTAT_LOG=""

keep_db_on_exit() {
  case "${KEEP_DB_ON_EXIT}" in
    1|true|TRUE|yes|YES)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

skip_load_phase() {
  case "${SKIP_LOAD}" in
    1|true|TRUE|yes|YES)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

load_only_mode() {
  case "${LOAD_ONLY}" in
    1|true|TRUE|yes|YES)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

make_output_log_path() {
  local out_dir="$1"
  local run_label="$2"
  local safe_label timestamp

  safe_label="${run_label//\//_}"
  safe_label="${safe_label// /_}"
  timestamp="$(date +%Y%m%d_%H%M%S)"
  mkdir -p "${out_dir}"
  mktemp "${out_dir}/${timestamp}_${safe_label}.XXXXXX.log"
}

run_with_retries() {
  local run_label="$1"
  local run_log="$2"
  shift 2

  local callback="$1"
  shift

  local attempt attempt_log exit_code max_attempts

  max_attempts=$((RUN_RETRIES + 1))
  : >"${run_log}"

  for attempt in $(seq 1 "${max_attempts}"); do
    attempt_log="$(mktemp)"
    echo "Run ${run_label} attempt ${attempt}/${max_attempts} -> ${run_log}" >&2
    printf '[splinterdb] run %s attempt %s/%s\n' \
      "${run_label}" "${attempt}" "${max_attempts}" >>"${run_log}"

    if "${callback}" "${attempt_log}" "$@" >>"${attempt_log}" 2>&1; then
      cat "${attempt_log}" >>"${run_log}"
      rm -f "${attempt_log}"
      echo "Run ${run_label} completed on attempt ${attempt}/${max_attempts}" >&2
      echo "Saved run log: ${run_log}" >&2
      return 0
    else
      exit_code=$?
    fi
    cat "${attempt_log}" >>"${run_log}"
    rm -f "${attempt_log}"

    printf '\n[splinterdb] attempt %s/%s failed with exit code %s\n\n' \
      "${attempt}" "${max_attempts}" "${exit_code}" >>"${run_log}"

    if ((attempt < max_attempts)); then
      echo "WARNING: run ${run_label} failed with exit code ${exit_code}; retrying" >&2
      sleep "${RETRY_DELAY_SEC}"
    fi
  done

  echo "WARNING: run ${run_label} failed after ${max_attempts} attempts" >&2
  cat "${run_log}" >&2
  echo "Saved run log: ${run_log}" >&2
  return 1
}

log_has_fatal_markers() {
  local log_file="$1"

  grep -aqiE 'Assertion failed|Signature verification failed|Segmentation fault|Aborted|core dumped|panic' "${log_file}"
}

load_attempt_completed() {
  local log_file="$1"

  if log_has_fatal_markers "${log_file}"; then
    echo "[splinterdb] load attempt hit a fatal marker" >&2
    return 1
  fi

  if ! awk -v db="${DB_NAME}" -v w="${LOAD_SPEC}" '
    /# Load throughput[[:space:]]*\(KTPS\)/ {
      saw_load_header = 1
      next
    }

    $1 == db && $2 == w {
      saw_load_tput = 1
    }

    END {
      exit !(saw_load_header && saw_load_tput)
    }
  ' "${log_file}"; then
    echo "[splinterdb] load attempt did not reach load throughput output" >&2
    return 1
  fi
}

workload_attempt_completed() {
  local log_file="$1"

  if log_has_fatal_markers "${log_file}"; then
    echo "[splinterdb] workload attempt hit a fatal marker" >&2
    return 1
  fi

  if ! awk '
    /# Transaction count:/ {
      tx_count++
      next
    }

    /# Transaction throughput[[:space:]]*\(KTPS\)/ {
      if (tx_count >= 2) {
        saw_measured_throughput = 1
      }
    }

    END {
      exit !(tx_count >= 2 && saw_measured_throughput)
    }
  ' "${log_file}"; then
    echo "[splinterdb] workload attempt did not reach measured throughput" >&2
    return 1
  fi
}

prepare_run_cache_state() {
  sync

  if [[ -w /proc/sys/vm/drop_caches ]]; then
    echo 3 > /proc/sys/vm/drop_caches
  else
    echo "Warning: cannot write /proc/sys/vm/drop_caches; skipping drop_caches"
  fi

  if command -v iostat >/dev/null 2>&1; then
    iostat -m | grep nvme || true
  else
    echo "Warning: iostat not found; skipping nvme stats"
  fi

  sleep "$COOLDOWN_SEC"
}

start_iostat_capture() {
  local run_label="$1"

  stop_iostat_capture

  if ! command -v iostat >/dev/null 2>&1; then
    return 0
  fi

  IOSTAT_LOG="$(make_output_log_path "${IOSTAT_OUT_DIR}" "${run_label}")"

  if [[ -n "${IOSTAT_DEVICE}" ]]; then
    iostat -mx "${IOSTAT_DEVICE}" "${IOSTAT_INTERVAL_SEC}" >"${IOSTAT_LOG}" 2>&1 &
  else
    iostat -mx "${IOSTAT_INTERVAL_SEC}" >"${IOSTAT_LOG}" 2>&1 &
  fi
  IOSTAT_PID="$!"
  echo "Recording iostat for ${run_label}: ${IOSTAT_LOG}"
}

stop_iostat_capture() {
  if [[ -z "${IOSTAT_PID:-}" ]]; then
    return 0
  fi

  kill "${IOSTAT_PID}" >/dev/null 2>&1 || true
  wait "${IOSTAT_PID}" 2>/dev/null || true
  IOSTAT_PID=""
  if [[ -n "${IOSTAT_LOG}" ]]; then
    echo "Saved iostat log: ${IOSTAT_LOG}"
  fi
  IOSTAT_LOG=""
}

cleanup() {
  stop_iostat_capture
  if [[ "${REUSED_EXISTING_DB}" == "1" && -f "${SNAPSHOT_DB}" ]]; then
    rm -f splinterdb.db
    mv -f "${SNAPSHOT_DB}" splinterdb.db
    echo "Restored source DB at splinterdb.db"
    return 0
  fi
  if [[ "${REUSED_EXISTING_SNAPSHOT}" == "1" ]]; then
    if keep_db_on_exit && [[ -f "${SNAPSHOT_DB}" ]]; then
      rm -f splinterdb.db
      cp "${SNAPSHOT_DB}" splinterdb.db
      echo "Preserved DB copy at splinterdb.db from existing snapshot"
    else
      rm -f splinterdb.db
    fi
    return 0
  fi
  if keep_db_on_exit; then
    if [[ -f "${SNAPSHOT_DB}" ]]; then
      rm -f splinterdb.db
      mv -f "${SNAPSHOT_DB}" splinterdb.db
      echo "Preserved loaded DB at splinterdb.db"
    fi
    return 0
  fi
  rm -f splinterdb.db "${SNAPSHOT_DB}"
}
trap cleanup EXIT

if skip_load_phase && load_only_mode; then
  echo "ERROR: --skip-load and --load-only cannot be used together" >&2
  exit 1
fi

run_load_attempt() {
  local attempt_log="$1"
  local exit_code

  rm -f splinterdb.db "${SNAPSHOT_DB}"
  prepare_run_cache_state

  start_iostat_capture "load"
  if "${SYSTEMD_RUN[@]}" \
    -p AllowedCPUs="${CPU_SET}" \
    -p AllowedMemoryNodes="${NUMA_NODE}" \
    -p MemoryMax="${LIMIT}" \
    -p MemorySwapMax=0 \
    numactl --membind="${NUMA_NODE}" "${YCSB_BIN}" -db "${DB_NAME}" \
    -threads "${THREADS}" -L "${LOAD_SPEC}" \
    -w fieldlength "${FIELD_LENGTH}" \
    -w fieldcount "${FIELD_COUNT}" \
    -w zeropadding "${ZERO_PADDING}" \
    -w recordcount "${RECORD_COUNT}" \
    -p splinterdb.cache_size_mb "${SPLINTERDB_CACHE_SIZE_MB}" \
    -p splinterdb.memtable_capacity "$((SPLINTERDB_MEMTABLE_CAPACITY_MB * 1024 * 1024))" \
    -p splinterdb.use_filter 1 \
    -p splinterdb.use_stats 0 \
    -p splinterdb.disk_size_gb "${SPLINTERDB_DISK_SIZE_GB}" \
    -p splinterdb.max_branches_per_node "${SPLINTERDB_MAX_BRANCHES_PER_NODE}" \
    -p splinterdb.fanout "${SPLINTERDB_FANOUT}"; then
    if ! load_attempt_completed "${attempt_log}"; then
      stop_iostat_capture
      rm -f splinterdb.db
      return 1
    fi
    stop_iostat_capture
    return 0
  else
    exit_code=$?
  fi

  stop_iostat_capture
  rm -f splinterdb.db
  return "${exit_code}"
}

emit_load_result() {
  local run_log="$1"

  if ! awk -v db="${DB_NAME}" -v w="${LOAD_SPEC}" '
    $0 ~ /^\[splinterdb\] run / { line = "" }
    $1 == db && $2 == w { line = $0 }
    END {
      if (line == "") {
        print "ERROR: missing load throughput line for " w > "/dev/stderr"
        exit 1
      }
      print line
    }' "${run_log}"; then
    echo "ERROR: failed to parse load throughput from ${run_log}" >&2
    echo "DEBUG: recent load throughput-related lines from run log:" >&2
    grep -aE 'load\\.spec|Load throughput|'"${DB_NAME}"'' "${run_log}" | tail -n 40 >&2 || true
    return 1
  fi
}

run_load() {
  local load_log

  load_log="$(make_output_log_path "${RUN_LOG_OUT_DIR}" "load")"
  if ! run_with_retries "load" "${load_log}" run_load_attempt; then
    return 1
  fi

  if load_only_mode; then
    emit_load_result "${load_log}"
  fi
}

prepare_snapshot_source() {
  if [[ -f "${SNAPSHOT_DB}" ]]; then
    REUSED_EXISTING_SNAPSHOT=1
    echo "Using existing snapshot ${SNAPSHOT_DB}"
    return 0
  fi

  if [[ -f splinterdb.db ]]; then
    mv -f splinterdb.db "${SNAPSHOT_DB}"
    REUSED_EXISTING_DB=1
    echo "Using existing splinterdb.db as workload source"
    return 0
  fi

  echo "ERROR: --skip-load requires either ${SNAPSHOT_DB} or splinterdb.db in $(pwd)" >&2
  return 1
}

if skip_load_phase; then
  prepare_snapshot_source
else
  run_load
  if load_only_mode; then
    exit 0
  fi
  mv splinterdb.db "${SNAPSHOT_DB}"
fi

restore_db_from_snapshot() {
  rm -f splinterdb.db
  cp "${SNAPSHOT_DB}" splinterdb.db
}

run_workload_warm_cache() {
  local workload_spec="${1}"
  local run_log
  run_log="$(make_output_log_path "${RUN_LOG_OUT_DIR}" "${workload_spec}")"

  if ! run_with_retries "${workload_spec}" "${run_log}" run_workload_attempt "${workload_spec}"; then
    return 1
  fi

  awk -v db="${DB_NAME}" -v w="${workload_spec}" '
    $0 ~ /^\[splinterdb\] run / { line = "" }
    $1 == db && $2 == w { line = $0 }
    END {
      if (line == "") {
        print "ERROR: missing throughput line for " w > "/dev/stderr"
        exit 1
      }
      print line
    }' "${run_log}"
  rm -f splinterdb.db
}

run_workload_attempt() {
  local attempt_log="$1"
  local workload_spec="$2"
  local exit_code measure_ops warmup_ops

  warmup_ops="${WARMUP_OPS}"
  measure_ops="${MEASURE_OPS}"
  if [[ "${workload_spec}" == "workloads/workloade.spec" ]]; then
    warmup_ops="${WARMUP_OPS_E}"
    measure_ops="${MEASURE_OPS_E}"
  fi

  restore_db_from_snapshot
  prepare_run_cache_state

  start_iostat_capture "${workload_spec}"
  if "${SYSTEMD_RUN[@]}" \
    -p AllowedCPUs="${CPU_SET}" \
    -p AllowedMemoryNodes="${NUMA_NODE}" \
    -p MemoryMax="${LIMIT}" \
    -p MemorySwapMax=0 \
    numactl --membind="${NUMA_NODE}" "${YCSB_BIN}" -db "${DB_NAME}" \
    -threads "${THREADS}" -P "${LOAD_SPEC}" \
    -w fieldlength "${FIELD_LENGTH}" \
    -w fieldcount "${FIELD_COUNT}" \
    -w zeropadding "${ZERO_PADDING}" \
    -w recordcount "${RECORD_COUNT}" \
    -W "${workload_spec}" -w operationcount "${warmup_ops}" \
    -W "${workload_spec}" -w operationcount "${measure_ops}" \
    -p splinterdb.use_filter 1 \
    -p splinterdb.use_stats 0 \
    -p splinterdb.cache_size_mb "${SPLINTERDB_CACHE_SIZE_MB}" \
    -p splinterdb.memtable_capacity "$((SPLINTERDB_MEMTABLE_CAPACITY_MB * 1024 * 1024))" \
    -p splinterdb.disk_size_gb "${SPLINTERDB_DISK_SIZE_GB}" \
    -p splinterdb.max_branches_per_node "${SPLINTERDB_MAX_BRANCHES_PER_NODE}" \
    -p splinterdb.fanout "${SPLINTERDB_FANOUT}"; then
    if ! workload_attempt_completed "${attempt_log}"; then
      stop_iostat_capture
      rm -f splinterdb.db
      return 1
    fi
    stop_iostat_capture
    return 0
  else
    exit_code=$?
  fi

  stop_iostat_capture
  rm -f splinterdb.db
  return "${exit_code}"
}

read -r -a run_workloads <<<"${RUN_WORKLOADS}"
if (( ${#run_workloads[@]} == 0 )); then
  echo "ERROR: RUN_WORKLOADS must name at least one workload." >&2
  exit 2
fi

for workload_spec in "${run_workloads[@]}"; do
  if [[ "${workload_spec}" != workloads/* ]]; then
    workload_spec="workloads/${workload_spec}"
  fi
  if [[ ! -f "${workload_spec}" ]]; then
    echo "ERROR: workload does not exist: ${workload_spec}" >&2
    exit 2
  fi
  run_workload_warm_cache "${workload_spec}"
done
