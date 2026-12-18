#!/usr/bin/env bash
ARTIFACT_ENV="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/artifact-eval/env.sh"
if [[ -f "${ARTIFACT_ENV}" ]]; then source "${ARTIFACT_ENV}"; fi

set -euo pipefail

usage() {
  echo "Usage: $0 [--keep-db] [--skip-load]"
}

KEEP_DB_ON_EXIT="${KEEP_DB_ON_EXIT:-0}"
SKIP_LOAD="${SKIP_LOAD:-0}"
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

DB_NAME="rocksdb"
LOAD_SPEC="workloads/load.spec"
ROCKSDB_DATABASE_FILENAME="${ROCKSDB_DATABASE_FILENAME:-rocksdb.db}"
SNAPSHOT_DB="${SNAPSHOT_DB:-${ROCKSDB_DATABASE_FILENAME}.after_load}"

THREADS="${THREADS:-4}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"
# RECORD_COUNT="${RECORD_COUNT:-80000000}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"

# WARMUP_OPS="${WARMUP_OPS:-4000000}"
# MEASURE_OPS="${MEASURE_OPS:-40000000}"
WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
WARMUP_OPS_E="${WARMUP_OPS_E:-${WARMUP_OPS}}"
MEASURE_OPS_E="${MEASURE_OPS_E:-${MEASURE_OPS}}"
RUN_WORKLOADS="${RUN_WORKLOADS:-workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec}"

ROCKSDB_BLOCK_CACHE_BYTES="${ROCKSDB_BLOCK_CACHE_BYTES:-2147483648}"
if [[ ! -v ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION ]]; then
  ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION="{block_cache={capacity=${ROCKSDB_BLOCK_CACHE_BYTES};}}"
fi
ROCKSDB_COMPRESSION="${ROCKSDB_COMPRESSION:-}"
ROCKSDB_WRITE_BUFFER_SIZE_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES:-}"
ROCKSDB_MAX_WRITE_BUFFER_NUMBER="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER:-}"
ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE="${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE:-}"
ROCKSDB_WRITE_OPTIONS_DISABLE_WAL="${ROCKSDB_WRITE_OPTIONS_DISABLE_WAL:-}"
ROCKSDB_WRITE_OPTIONS_SYNC="${ROCKSDB_WRITE_OPTIONS_SYNC:-}"
SETTLE_TEMPLATE="${SETTLE_TEMPLATE:-0}"
ROCKSDB_DB_BENCH="${ROCKSDB_DB_BENCH:-}"
ROCKSDB_COMPACTALL_COMPRESSION="${ROCKSDB_COMPACTALL_COMPRESSION:-snappy}"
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

case "${SETTLE_TEMPLATE}" in
  0|1) ;;
  *)
    echo "SETTLE_TEMPLATE must be 0 or 1." >&2
    exit 2
    ;;
esac
if [[ "${SETTLE_TEMPLATE}" == "1" && ! -x "${ROCKSDB_DB_BENCH}" ]]; then
  echo "Missing RocksDB db_bench binary for post-load compactall: ${ROCKSDB_DB_BENCH}" >&2
  exit 1
fi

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

remove_db_path() {
  rm -rf "${ROCKSDB_DATABASE_FILENAME}"
}

copy_snapshot_to_db() {
  remove_db_path
  cp -a "${SNAPSHOT_DB}" "${ROCKSDB_DATABASE_FILENAME}"
}

move_db_to_snapshot() {
  rm -rf "${SNAPSHOT_DB}"
  mv -f "${ROCKSDB_DATABASE_FILENAME}" "${SNAPSHOT_DB}"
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
    printf '[rocksdb] run %s attempt %s/%s\n' \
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

    printf '\n[rocksdb] attempt %s/%s failed with exit code %s\n\n' \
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

workload_attempt_completed() {
  local log_file="$1"

  if log_has_fatal_markers "${log_file}"; then
    echo "[rocksdb] workload attempt hit a fatal marker" >&2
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
    echo "[rocksdb] workload attempt did not reach measured throughput" >&2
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
  if [[ "${REUSED_EXISTING_DB}" == "1" && -e "${SNAPSHOT_DB}" ]]; then
    remove_db_path
    mv -f "${SNAPSHOT_DB}" "${ROCKSDB_DATABASE_FILENAME}"
    echo "Restored source DB at ${ROCKSDB_DATABASE_FILENAME}"
    return 0
  fi
  if [[ "${REUSED_EXISTING_SNAPSHOT}" == "1" ]]; then
    if keep_db_on_exit && [[ -e "${SNAPSHOT_DB}" ]]; then
      copy_snapshot_to_db
      echo "Preserved DB copy at ${ROCKSDB_DATABASE_FILENAME} from existing snapshot"
    else
      remove_db_path
    fi
    return 0
  fi
  if keep_db_on_exit; then
    if [[ -e "${SNAPSHOT_DB}" ]]; then
      remove_db_path
      mv -f "${SNAPSHOT_DB}" "${ROCKSDB_DATABASE_FILENAME}"
      echo "Preserved loaded DB at ${ROCKSDB_DATABASE_FILENAME}"
    fi
    return 0
  fi
  rm -rf "${ROCKSDB_DATABASE_FILENAME}" "${SNAPSHOT_DB}"
}
trap cleanup EXIT

append_requested_rocksdb_options() {
  local -n options_ref="$1"

  if [[ -n "${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}" ]]; then
    options_ref+=(
      -p rocksdb.options.write_buffer_size "${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}"
    )
  fi
  if [[ -n "${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}" ]]; then
    options_ref+=(
      -p rocksdb.options.max_write_buffer_number "${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}"
    )
  fi
  if [[ -n "${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE}" ]]; then
    options_ref+=(
      -p rocksdb.options.min_write_buffer_number_to_merge \
        "${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE}"
    )
  fi
  if [[ -n "${ROCKSDB_WRITE_OPTIONS_DISABLE_WAL}" ]]; then
    options_ref+=(
      -p rocksdb.write_options.disableWAL "${ROCKSDB_WRITE_OPTIONS_DISABLE_WAL}"
    )
  fi
  if [[ -n "${ROCKSDB_WRITE_OPTIONS_SYNC}" ]]; then
    options_ref+=(
      -p rocksdb.write_options.sync "${ROCKSDB_WRITE_OPTIONS_SYNC}"
    )
  fi
}

run_load_attempt() {
  local attempt_log="$1"
  local exit_code
  local rocksdb_extra_options=()

  if [[ -n "${ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}" ]]; then
    rocksdb_extra_options+=(
      -p rocksdb.options.block_based_table_factory "${ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}"
    )
  fi

  if [[ -n "${ROCKSDB_COMPRESSION}" ]]; then
    rocksdb_extra_options+=(
      -p rocksdb.options.compression "${ROCKSDB_COMPRESSION}"
    )
  fi
  append_requested_rocksdb_options rocksdb_extra_options

  remove_db_path
  rm -rf "${SNAPSHOT_DB}"
  prepare_run_cache_state

  start_iostat_capture "load"
  if systemd-run --scope \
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
    -p rocksdb.database_filename "${ROCKSDB_DATABASE_FILENAME}" \
    "${rocksdb_extra_options[@]}"; then
    if log_has_fatal_markers "${attempt_log}"; then
      echo "[rocksdb] load attempt hit a fatal marker" >&2
      stop_iostat_capture
      remove_db_path
      return 1
    fi
    stop_iostat_capture
    return 0
  else
    exit_code=$?
  fi

  stop_iostat_capture
  remove_db_path
  return "${exit_code}"
}

run_load() {
  local load_log

  load_log="$(make_output_log_path "${RUN_LOG_OUT_DIR}" "load")"
  run_with_retries "load" "${load_log}" run_load_attempt
}

run_compactall_attempt() {
  local attempt_log="$1"
  local exit_code

  prepare_run_cache_state
  start_iostat_capture "compactall"
  if systemd-run --scope \
    -p AllowedCPUs="${CPU_SET}" \
    -p AllowedMemoryNodes="${NUMA_NODE}" \
    -p MemoryMax="${LIMIT}" \
    -p MemorySwapMax=0 \
    numactl --membind="${NUMA_NODE}" "${ROCKSDB_DB_BENCH}" \
      --benchmarks=compactall \
      --db="${ROCKSDB_DATABASE_FILENAME}" \
      --use_existing_db=true \
      --threads=1 \
      --compression_type="${ROCKSDB_COMPACTALL_COMPRESSION}"; then
    if log_has_fatal_markers "${attempt_log}"; then
      echo "[rocksdb] compactall attempt hit a fatal marker" >&2
      stop_iostat_capture
      return 1
    fi
    stop_iostat_capture
    return 0
  else
    exit_code=$?
  fi

  stop_iostat_capture
  return "${exit_code}"
}

run_post_load_compactall() {
  local compactall_log

  compactall_log="$(make_output_log_path "${RUN_LOG_OUT_DIR}" "compactall")"
  echo "Running post-load compactall with ${ROCKSDB_COMPACTALL_COMPRESSION} compression"
  run_with_retries "compactall" "${compactall_log}" run_compactall_attempt
}

prepare_snapshot_source() {
  if [[ -e "${SNAPSHOT_DB}" ]]; then
    REUSED_EXISTING_SNAPSHOT=1
    echo "Using existing snapshot ${SNAPSHOT_DB}"
    return 0
  fi

  if [[ -e "${ROCKSDB_DATABASE_FILENAME}" ]]; then
    move_db_to_snapshot
    REUSED_EXISTING_DB=1
    echo "Using existing ${ROCKSDB_DATABASE_FILENAME} as workload source"
    return 0
  fi

  echo "ERROR: --skip-load requires either ${SNAPSHOT_DB} or ${ROCKSDB_DATABASE_FILENAME} in $(pwd)" >&2
  return 1
}

if skip_load_phase; then
  prepare_snapshot_source
else
  run_load
  if [[ "${SETTLE_TEMPLATE}" == "1" ]]; then
    run_post_load_compactall
  fi
  move_db_to_snapshot
fi

restore_db_from_snapshot() {
  copy_snapshot_to_db
}

run_workload_warm_cache() {
  local workload_spec="${1}"
  local run_log
  run_log="$(make_output_log_path "${RUN_LOG_OUT_DIR}" "${workload_spec}")"

  if ! run_with_retries "${workload_spec}" "${run_log}" run_workload_attempt "${workload_spec}"; then
    return 1
  fi

  awk -v db="${DB_NAME}" -v w="${workload_spec}" '
    $0 ~ /^\[rocksdb\] run / { line = "" }
    $1 == db && $2 == w { line = $0 }
    END {
      if (line == "") {
        print "ERROR: missing throughput line for " w > "/dev/stderr"
        exit 1
      }
      print line
    }' "${run_log}"
  remove_db_path
}

run_workload_attempt() {
  local attempt_log="$1"
  local workload_spec="$2"
  local exit_code measure_ops warmup_ops
  local rocksdb_extra_options=()

  if [[ -n "${ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}" ]]; then
    rocksdb_extra_options+=(
      -p rocksdb.options.block_based_table_factory "${ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}"
    )
  fi

  if [[ -n "${ROCKSDB_COMPRESSION}" ]]; then
    rocksdb_extra_options+=(
      -p rocksdb.options.compression "${ROCKSDB_COMPRESSION}"
    )
  fi
  append_requested_rocksdb_options rocksdb_extra_options

  warmup_ops="${WARMUP_OPS}"
  measure_ops="${MEASURE_OPS}"
  if [[ "${workload_spec}" == "workloads/workloade.spec" ]]; then
    warmup_ops="${WARMUP_OPS_E}"
    measure_ops="${MEASURE_OPS_E}"
  fi

  restore_db_from_snapshot
  prepare_run_cache_state

  start_iostat_capture "${workload_spec}"
  if systemd-run --scope \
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
    -p rocksdb.database_filename "${ROCKSDB_DATABASE_FILENAME}" \
    "${rocksdb_extra_options[@]}"; then
    if ! workload_attempt_completed "${attempt_log}"; then
      stop_iostat_capture
      remove_db_path
      return 1
    fi
    stop_iostat_capture
    return 0
  else
    exit_code=$?
  fi

  stop_iostat_capture
  remove_db_path
  return "${exit_code}"
}

for workload_name in ${RUN_WORKLOADS}; do
  run_workload_warm_cache "workloads/${workload_name}"
done
