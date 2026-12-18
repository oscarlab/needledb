#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ORIGINAL_ARGS=("$@")

usage() {
  cat <<'EOF'
Usage: authbekv.sh [--keep-db] [--skip-load] [--load-only] [--skip-warmup|--warmup]

Environment overrides:
  EPC_LEAVE_GIB=2                 Physical EPC left available (2 GiB)
  EPC_LEAVE_GIB=0                 Disable the synthetic EPC reservation
  SPLINTERDB_CACHE_SIZE_MB=150    Clockcache data capacity
  SPLINTERDB_DISK_SIZE_GB=20      AuthBKV database capacity
  SPLINTERDB_CACHE_USE_STATS=1    Enable ClockCache statistics (default: 0)
  AUTHBEKV_SYSTEMD_USER=1         Use the per-user systemd manager (default: 0)
  AUTHBEKV_APP=./app              Host executable
  AUTHBEKV_ENCLAVE_PATH=...       Signed enclave loaded by the host executable
EOF
}

KEEP_DB_ON_EXIT="${KEEP_DB_ON_EXIT:-0}"
SKIP_LOAD="${SKIP_LOAD:-0}"
LOAD_ONLY="${LOAD_ONLY:-0}"
DO_WARMUP="${DO_WARMUP:-1}"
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
    --skip-warmup)
      DO_WARMUP=0
      ;;
    --warmup)
      DO_WARMUP=1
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

EPC_LEAVE_GIB="${EPC_LEAVE_GIB:-2}"
if [[ "${EPC_LEAVE_GIB}" != "0"
      && ! "${EPC_LEAVE_GIB}" =~ ^[0-9]+([.][0-9]+)?$ ]]; then
  echo "EPC_LEAVE_GIB must be a positive number, or 0 to disable it." >&2
  exit 2
fi
if [[ "${EPC_LEAVE_GIB}" != "0"
      && "${NEEDLEDB_EPC_LIMIT_ACTIVE:-0}" != "1" ]]; then
  EPC_LIMITER="${SCRIPT_DIR}/with_sgx_epc_limit.sh"
  if [[ ! -x "${EPC_LIMITER}" ]]; then
    echo "Missing executable EPC limiter: ${EPC_LIMITER}" >&2
    exit 2
  fi
  exec "${EPC_LIMITER}" --leave-gib "${EPC_LEAVE_GIB}" -- \
    "${SCRIPT_DIR}/authbekv.sh" "${ORIGINAL_ARGS[@]}"
fi

cd "${SCRIPT_DIR}"

AUTHBEKV_APP="${AUTHBEKV_APP:-./app}"
AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH:-${SCRIPT_DIR}/enclave.signed.so}"
if [[ ! -x "${AUTHBEKV_APP}" ]]; then
  echo "Missing AuthBKV executable: ${AUTHBEKV_APP}" >&2
  exit 1
fi
if [[ ! -f "${AUTHBEKV_ENCLAVE_PATH}" ]]; then
  echo "Missing AuthBKV signed enclave: ${AUTHBEKV_ENCLAVE_PATH}" >&2
  exit 1
fi

DB_NAME="authbekv"
LOAD_SPEC="workloads/load.spec"
SNAPSHOT_DB="authbekv.db.after_load"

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

# Default ClockCache data capacity for the constrained-EPC experiments.
SPLINTERDB_CACHE_SIZE_MB="${SPLINTERDB_CACHE_SIZE_MB:-150}"
SPLINTERDB_MEMTABLE_CAPACITY_MB="${SPLINTERDB_MEMTABLE_CAPACITY_MB:-24}"
SPLINTERDB_DISK_SIZE_GB="${SPLINTERDB_DISK_SIZE_GB:-20}"
SPLINTERDB_MAX_BRANCHES_PER_NODE="${SPLINTERDB_MAX_BRANCHES_PER_NODE:-16}"
SPLINTERDB_FANOUT="${SPLINTERDB_FANOUT:-5}"
SPLINTERDB_CACHE_USE_STATS="${SPLINTERDB_CACHE_USE_STATS:-0}"
COOLDOWN_SEC="${COOLDOWN_SEC:-10}"
LIMIT="${LIMIT:-1.5G}"
AUTHBEKV_SYSTEMD_USER="${AUTHBEKV_SYSTEMD_USER:-0}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
IOSTAT_INTERVAL_SEC="${IOSTAT_INTERVAL_SEC:-60}"
IOSTAT_OUT_DIR="${IOSTAT_OUT_DIR:-results/iostat}"
IOSTAT_DEVICE="${IOSTAT_DEVICE:-nvme0n1}"
RUN_LOG_OUT_DIR="${RUN_LOG_OUT_DIR:-results/run_logs}"
RUN_RETRIES="${RUN_RETRIES:-3}"
RETRY_DELAY_SEC="${RETRY_DELAY_SEC:-10}"

case "${SPLINTERDB_CACHE_USE_STATS}" in
  0|1) ;;
  *)
    echo "SPLINTERDB_CACHE_USE_STATS must be 0 or 1." >&2
    exit 2
    ;;
esac

case "${AUTHBEKV_SYSTEMD_USER}" in
  0) SYSTEMD_RUN=(systemd-run --scope) ;;
  1) SYSTEMD_RUN=(systemd-run --user --scope) ;;
  *)
    echo "AUTHBEKV_SYSTEMD_USER must be 0 or 1." >&2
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

load_only_phase() {
  case "${LOAD_ONLY}" in
    1|true|TRUE|yes|YES)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

do_warmup_phase() {
  case "${DO_WARMUP}" in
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
  local output_path safe_label timestamp

  safe_label="${run_label//\//_}"
  safe_label="${safe_label// /_}"
  timestamp="$(date +%Y%m%d_%H%M%S)"
  mkdir -p "${out_dir}"
  output_path="$(mktemp "${out_dir}/${timestamp}_${safe_label}.XXXXXX.log")"
  chmod 0644 "${output_path}"
  printf '%s\n' "${output_path}"
}

run_with_retries() {
  local run_label="$1"
  local run_log="$2"
  shift 2

  local callback="$1"
  shift

  local attempt attempt_log callback_pid exit_code max_attempts

  max_attempts=$((RUN_RETRIES + 1))
  : >"${run_log}"

  for attempt in $(seq 1 "${max_attempts}"); do
    attempt_log="$(mktemp)"
    echo "Run ${run_label} attempt ${attempt}/${max_attempts} -> ${run_log}" >&2
    printf '[authbekv] run %s attempt %s/%s\n' \
      "${run_label}" "${attempt}" "${max_attempts}" >>"${run_log}"

    # Keep the callback's output redirected directly to attempt_log so its
    # in-callback validation sees every completed write.  Follow the file in
    # parallel so outer tools (notably monitor_sgx_epc.py --start-marker) can
    # observe workload markers while the attempt is still running.
    "${callback}" "${attempt_log}" "$@" >>"${attempt_log}" 2>&1 &
    callback_pid=$!
    tail --pid="${callback_pid}" --sleep-interval=0.1 -n +1 -f -- \
      "${attempt_log}" || true

    if wait "${callback_pid}"; then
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

    printf '\n[authbekv] attempt %s/%s failed with exit code %s\n\n' \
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

  grep -aqiE \
    'Assertion failed|Signature verification failed|Segmentation fault|(^|[[:space:]:])Aborted([[:space:](]|$)|core dumped|(^|[[:space:]:])panic([[:space:]:]|$)' \
    "${log_file}"
}

workload_attempt_completed() {
  local log_file="$1"
  local expected_tx_count="${2:-2}"

  if log_has_fatal_markers "${log_file}"; then
    echo "[authbekv] workload attempt hit a fatal marker" >&2
    return 1
  fi

  if ! awk -v expected_tx_count="${expected_tx_count}" '
    /# Transaction count:/ {
      tx_count++
      next
    }

    /# Transaction throughput[[:space:]]*\(KTPS\)/ {
      if (tx_count >= expected_tx_count) {
        saw_measured_throughput = 1
      }
    }

    END {
      exit !(tx_count >= expected_tx_count && saw_measured_throughput)
    }
  ' "${log_file}"; then
    echo "[authbekv] workload attempt did not reach measured throughput" >&2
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
    rm -f authbekv.db
    mv -f "${SNAPSHOT_DB}" authbekv.db
    echo "Restored source DB at authbekv.db"
    return 0
  fi
  if [[ "${REUSED_EXISTING_SNAPSHOT}" == "1" ]]; then
    if keep_db_on_exit && [[ -f "${SNAPSHOT_DB}" ]]; then
      rm -f authbekv.db
      cp "${SNAPSHOT_DB}" authbekv.db
      echo "Preserved DB copy at authbekv.db from existing snapshot"
    else
      rm -f authbekv.db
    fi
    return 0
  fi
  if keep_db_on_exit; then
    if [[ -f "${SNAPSHOT_DB}" ]]; then
      rm -f authbekv.db
      mv -f "${SNAPSHOT_DB}" authbekv.db
      echo "Preserved loaded DB at authbekv.db"
    fi
    return 0
  fi
  rm -f authbekv.db "${SNAPSHOT_DB}"
}
trap cleanup EXIT

run_load_attempt() {
  local attempt_log="$1"
  local exit_code

  rm -f authbekv.db "${SNAPSHOT_DB}"
  prepare_run_cache_state

  start_iostat_capture "load"
  if "${SYSTEMD_RUN[@]}" \
    -p AllowedCPUs="${CPU_SET}" \
    -p AllowedMemoryNodes="${NUMA_NODE}" \
    -p MemoryMax="${LIMIT}" \
    -p MemorySwapMax=0 \
    numactl --membind="${NUMA_NODE}" env \
    AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH}" \
    "${AUTHBEKV_APP}" --ycsb-test -db "${DB_NAME}" \
    -threads "${THREADS}" -L "${LOAD_SPEC}" \
    -w fieldlength "${FIELD_LENGTH}" \
    -w fieldcount "${FIELD_COUNT}" \
    -w zeropadding "${ZERO_PADDING}" \
    -w recordcount "${RECORD_COUNT}" \
    -p splinterdb.use_stats 0 \
    -p splinterdb.cache_use_stats "${SPLINTERDB_CACHE_USE_STATS}" \
    -p authbekv.enclave_cache_size_mb "${SPLINTERDB_CACHE_SIZE_MB}" \
    -p splinterdb.disk_size_gb "${SPLINTERDB_DISK_SIZE_GB}" \
    -p splinterdb.memtable_capacity "$((SPLINTERDB_MEMTABLE_CAPACITY_MB * 1024 * 1024))" \
    -p splinterdb.max_branches_per_node "${SPLINTERDB_MAX_BRANCHES_PER_NODE}" \
    -p splinterdb.fanout "${SPLINTERDB_FANOUT}"; then
    # -p splinterdb.memtable_capacity "$((SPLINTERDB_MEMTABLE_CAPACITY_MB * 1024 * 1024))"; then
    if log_has_fatal_markers "${attempt_log}"; then
      echo "[authbekv] load attempt hit a fatal marker" >&2
      stop_iostat_capture
      rm -f authbekv.db
      return 1
    fi
    stop_iostat_capture
    return 0
  else
    exit_code=$?
  fi

  stop_iostat_capture
  rm -f authbekv.db
  return "${exit_code}"
}

run_load() {
  local load_log

  load_log="$(make_output_log_path "${RUN_LOG_OUT_DIR}" "load")"
  run_with_retries "load" "${load_log}" run_load_attempt
}

prepare_snapshot_source() {
  if [[ -f "${SNAPSHOT_DB}" ]]; then
    REUSED_EXISTING_SNAPSHOT=1
    echo "Using existing snapshot ${SNAPSHOT_DB}"
    return 0
  fi

  if [[ -f authbekv.db ]]; then
    mv -f authbekv.db "${SNAPSHOT_DB}"
    REUSED_EXISTING_DB=1
    echo "Using existing authbekv.db as workload source"
    return 0
  fi

  echo "ERROR: --skip-load requires either ${SNAPSHOT_DB} or authbekv.db in $(pwd)" >&2
  return 1
}

if skip_load_phase; then
  if load_only_phase; then
    echo "ERROR: --load-only cannot be used with --skip-load" >&2
    exit 1
  fi
  prepare_snapshot_source
else
  run_load
  mv authbekv.db "${SNAPSHOT_DB}"
  if load_only_phase; then
    exit 0
  fi
fi

restore_db_from_snapshot() {
  rm -f authbekv.db
  cp "${SNAPSHOT_DB}" authbekv.db
}

run_workload_attempt() {
  local attempt_log="$1"
  local workload_spec="${2}"
  local exit_code measure_ops warmup_ops expected_tx_count
  local -a workload_args

  warmup_ops="${WARMUP_OPS}"
  measure_ops="${MEASURE_OPS}"
  if [[ "${workload_spec}" == "workloads/workloade.spec" ]]; then
    warmup_ops="${WARMUP_OPS_E}"
    measure_ops="${MEASURE_OPS_E}"
  fi

  expected_tx_count=1
  workload_args=(
    --ycsb-test -db "${DB_NAME}"
    -threads "${THREADS}" -P "${LOAD_SPEC}"
    -w fieldlength "${FIELD_LENGTH}"
    -w fieldcount "${FIELD_COUNT}"
    -w zeropadding "${ZERO_PADDING}"
    -w recordcount "${RECORD_COUNT}"
  )

  if do_warmup_phase; then
    expected_tx_count=2
    workload_args+=(
      -W "${workload_spec}" -w operationcount "${warmup_ops}"
    )
    echo "[authbekv] warmup enabled for ${workload_spec}: ${warmup_ops} ops"
  else
    echo "[authbekv] warmup disabled for ${workload_spec}"
  fi

  workload_args+=(
    -W "${workload_spec}" -w operationcount "${measure_ops}"
    -p splinterdb.use_stats 0
    -p splinterdb.cache_use_stats "${SPLINTERDB_CACHE_USE_STATS}"
    -p authbekv.enclave_cache_size_mb "${SPLINTERDB_CACHE_SIZE_MB}"
    -p splinterdb.disk_size_gb "${SPLINTERDB_DISK_SIZE_GB}"
    -p splinterdb.memtable_capacity "$((SPLINTERDB_MEMTABLE_CAPACITY_MB * 1024 * 1024))" \
    -p splinterdb.max_branches_per_node "${SPLINTERDB_MAX_BRANCHES_PER_NODE}"
    -p splinterdb.fanout "${SPLINTERDB_FANOUT}"
  )

  restore_db_from_snapshot
  prepare_run_cache_state

  start_iostat_capture "${workload_spec}"
  if "${SYSTEMD_RUN[@]}" \
    -p AllowedCPUs="${CPU_SET}" \
    -p AllowedMemoryNodes="${NUMA_NODE}" \
    -p MemoryMax="${LIMIT}" \
    -p MemorySwapMax=0 \
    numactl --membind="${NUMA_NODE}" env \
    AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH}" \
    "${AUTHBEKV_APP}" "${workload_args[@]}"; then
    if ! workload_attempt_completed "${attempt_log}" "${expected_tx_count}"; then
      stop_iostat_capture
      rm -f authbekv.db
      return 1
    fi
    stop_iostat_capture
    return 0
  else
    exit_code=$?
  fi

  stop_iostat_capture
  rm -f authbekv.db
  return "${exit_code}"
}

run_workload_warm_cache() {
  local workload_spec="${1}"
  local run_log
  run_log="$(make_output_log_path "${RUN_LOG_OUT_DIR}" "${workload_spec}")"

  if ! run_with_retries "${workload_spec}" "${run_log}" run_workload_attempt "${workload_spec}"; then
    return 1
  fi

  if ! awk -v db="${DB_NAME}" -v w="${workload_spec}" -v default_threads="${THREADS}" '
    function canon(path, p) {
      p = path
      sub(/^&+/, "", p)
      sub(/^\.\//, "", p)
      return p
    }

    BEGIN {
      target = canon(w)
    }

    {
      line = $0
      # SGX logs are prefixed as: [SGX:] ...
      sub(/^\[[^]]+\][[:space:]]*/, "", line)
      # Some SGX lines may include control bytes before payload fields.
      gsub(/[[:cntrl:]]/, "", line)
    }

    line ~ /^\[authbekv\] run / {
      legacy_line = ""
      enclave_line = ""
      tx_throughput = ""
      tx_threads = ""
      current_workload = ""
      current_threads = ""
      in_transaction_section = 0
      next
    }

    # Legacy host YCSB format:
    #   db<TAB>workload<TAB>threads<TAB>throughput
    {
      split(line, fields, /[[:space:]]+/)
      if (fields[1] == db && canon(fields[2]) == target) {
        legacy_line = line
        next
      }
    }

    # Enclave YCSB format:
    #   db, filename=workload, num_thread=N, ...
    #   Throughput = X
    line ~ /# Transaction throughput[[:space:]]*\(KTPS\)/ {
      in_transaction_section = 1
      next
    }

    line ~ /# Load throughput[[:space:]]*\(KTPS\)/ {
      in_transaction_section = 0
      next
    }

    line ~ "^" db ", " {
      current_workload = ""
      current_threads = ""
      if (match(line, /filename=([^,[:space:]]+)/, m_workload)) {
        current_workload = canon(m_workload[1])
      }
      if (match(line, /num_thread=([0-9]+)/, m_threads)) {
        current_threads = m_threads[1]
      }
      next
    }

    line ~ /Throughput[[:space:]]*=/ {
      if (current_workload == target && match(line, /=[[:space:]]*([-+0-9.eE]+)/, m_tput)) {
        enclave_line = db "\t" target "\t" current_threads "\t" m_tput[1]
      }
      if (in_transaction_section && match(line, /=[[:space:]]*([-+0-9.eE]+)/, m_tx_tput)) {
        tx_throughput = m_tx_tput[1]
        if (current_threads != "") {
          tx_threads = current_threads
        }
      }
      next
    }

    END {
      if (legacy_line != "") {
        print legacy_line
        exit 0
      }
      if (enclave_line != "") {
        print enclave_line
        exit 0
      }
      # Fallback for enclave runs where filename is corrupted (e.g. filename=!).
      # In this script each run has one measured workload, so last transaction throughput is valid.
      if (tx_throughput != "") {
        if (tx_threads == "") {
          tx_threads = default_threads
        }
        print db "\t" target "\t" tx_threads "\t" tx_throughput
        exit 0
      }
      print "ERROR: missing throughput line for " w > "/dev/stderr"
      exit 1
    }' "${run_log}"; then
    echo "ERROR: failed to parse throughput from ${workload_spec}" >&2
    echo "DEBUG: recent throughput-related lines from workload run log:" >&2
    grep -aE 'filename=|Throughput|Transaction throughput|Load throughput|'"${DB_NAME}"'' "${run_log}" | tail -n 60 >&2 || true
    return 1
  fi
  rm -f authbekv.db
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
  if [[ ! -f "Enclave/YCSB-C/${workload_spec}" ]]; then
    echo "ERROR: workload does not exist: ${workload_spec}" >&2
    exit 2
  fi
  run_workload_warm_cache "${workload_spec}"
done
