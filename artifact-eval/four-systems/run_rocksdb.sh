#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"
YCSB_DIR="${YCSB_DIR:-${YCSB_ROOT}}"
ROCKSDB_RUNNER="${ROCKSDB_RUNNER:-${YCSB_DIR}/rocksdb.sh}"
YCSB_BIN="${YCSB_BIN:-${ROCKSDB_RATIO50_BIN}}"
ROCKSDB_DB_BENCH="${ROCKSDB_DB_BENCH:-${ROCKSDB_6_14_5_DIR}/db_bench}"

# One independent evaluation run. The suite wrapper owns repetition.
REPEATS="${REPEATS:-1}"
# Evaluation scale: load 4M records, then run 2M operations for each
# workload A-F after a 200K-operation warm-up.
RECORD_COUNT="${RECORD_COUNT:-4000000}"
WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
WARMUP_OPS_E="${WARMUP_OPS_E:-200000}"
MEASURE_OPS_E="${MEASURE_OPS_E:-2000000}"
RUN_WORKLOADS="${RUN_WORKLOADS:-workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec}"
LOAD_ONLY="${LOAD_ONLY:-0}"

# Match the YCSB-based TWEEZER evaluation's record shape and parallelism.
THREADS="${THREADS:-4}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"

EXPECTED_TOTAL_MEMTABLE_MIB="${EXPECTED_TOTAL_MEMTABLE_MIB:-${TOTAL_MEMTABLE_MIB_DEFAULT}}"
EXPECTED_TOTAL_STORAGE_MEMORY_MIB="${EXPECTED_TOTAL_STORAGE_MEMORY_MIB:-${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}}"

# TWEEZER inherits these RocksDB defaults. Set them explicitly so that a
# RocksDB upgrade cannot silently change the comparison.
ROCKSDB_WRITE_BUFFER_SIZE_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES:-${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}}"
ROCKSDB_MAX_WRITE_BUFFER_NUMBER="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER:-${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}}"
ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE="${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE:-${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE_DEFAULT}}"
# Keep the SplinterDB values in the config log for comparison and derive the
# block cache from the selected common storage-engine memory budget.
SPLINTERDB_CLOCKCACHE_BUDGET_BYTES="${SPLINTERDB_CLOCKCACHE_BUDGET_BYTES:-$((EXPECTED_TOTAL_STORAGE_MEMORY_MIB * 1024 * 1024))}"
SPLINTERDB_MEMTABLE_CAPACITY_MB="${SPLINTERDB_MEMTABLE_CAPACITY_MB:-${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}}"
SPLINTERDB_MEMTABLE_COUNT=4
SPLINTERDB_TOTAL_LOGICAL_MEMTABLE_BYTES="$((SPLINTERDB_MEMTABLE_CAPACITY_MB * SPLINTERDB_MEMTABLE_COUNT * 1024 * 1024))"
TOTAL_MEMTABLE_BYTES="$((ROCKSDB_WRITE_BUFFER_SIZE_BYTES * ROCKSDB_MAX_WRITE_BUFFER_NUMBER))"
ROCKSDB_BLOCK_CACHE_BYTES="${ROCKSDB_BLOCK_CACHE_BYTES:-$((EXPECTED_TOTAL_STORAGE_MEMORY_MIB * 1024 * 1024 - TOTAL_MEMTABLE_BYTES))}"
ROCKSDB_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES="$((TOTAL_MEMTABLE_BYTES + ROCKSDB_BLOCK_CACHE_BYTES))"

# TWEEZER's YCSB path otherwise uses RocksDB's ordinary defaults.
ROCKSDB_BLOCK_SIZE_BYTES="${ROCKSDB_BLOCK_SIZE_BYTES:-4096}"
# This evaluation has one configuration only: compression is always enabled.
ROCKSDB_COMPRESSION="kSnappyCompression"
SETTLE_TEMPLATE="${SETTLE_TEMPLATE:-1}"
ROCKSDB_COMPACTALL_COMPRESSION="snappy"
ROCKSDB_WRITE_OPTIONS_DISABLE_WAL="${ROCKSDB_WRITE_OPTIONS_DISABLE_WAL:-0}"
ROCKSDB_WRITE_OPTIONS_SYNC="${ROCKSDB_WRITE_OPTIONS_SYNC:-0}"

case "${LOAD_ONLY}" in
  0) ;;
  1)
    # The underlying RocksDB harness treats a non-empty whitespace-only value
    # as an empty workload list. This retains its LOAD logging and cleanup.
    RUN_WORKLOADS=" "
    SETTLE_TEMPLATE=0
    ;;
  *)
    echo "LOAD_ONLY must be 0 or 1." >&2
    exit 2
    ;;
esac
if [[ ! -v ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION ]]; then
  ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION="{block_size=${ROCKSDB_BLOCK_SIZE_BYTES};block_cache=${ROCKSDB_BLOCK_CACHE_BYTES};}"
fi
EXPECTED_ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION="{block_size=${ROCKSDB_BLOCK_SIZE_BYTES};block_cache=${ROCKSDB_BLOCK_CACHE_BYTES};}"

LIMIT="${LIMIT:-1792M}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
COOLDOWN_SEC="${COOLDOWN_SEC:-10}"
RUN_RETRIES="${RUN_RETRIES:-3}"
RETRY_DELAY_SEC="${RETRY_DELAY_SEC:-10}"
RUN_ID="${RUN_ID:-rocksdb-ycsb-tweezer-memory-$(date +%Y%m%d_%H%M%S)}"
RESULT_ROOT="${RESULT_ROOT:-${SCRIPT_DIR}/results}"
RUN_ROOT="${RESULT_ROOT}/${RUN_ID}"
CONFIG_LOG="${RUN_ROOT}/config.log"

if [[ ! -x "${ROCKSDB_RUNNER}" ]]; then
  echo "Missing RocksDB YCSB runner: ${ROCKSDB_RUNNER}" >&2
  exit 1
fi
if [[ ! -x "${YCSB_BIN}" ]]; then
  echo "Missing native RocksDB 6.14.5 YCSB binary: ${YCSB_BIN}" >&2
  echo "Build it with ${SCRIPT_DIR}/build_native_rocksdb_6_14_5_ycsb.sh" >&2
  exit 1
fi
verify_ratio50_artifact "${YCSB_BIN}" "RocksDB"
if [[ ! -x "${ROCKSDB_DB_BENCH}" ]]; then
  echo "Missing unmodified RocksDB 6.14.5 db_bench binary: ${ROCKSDB_DB_BENCH}" >&2
  exit 1
fi
if (( ROCKSDB_BLOCK_CACHE_BYTES <= 0 )); then
  echo "ROCKSDB_BLOCK_CACHE_BYTES must be positive." >&2
  exit 1
fi
if [[ "${ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}" != "${EXPECTED_ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}" ]]; then
  echo "RocksDB block-table option does not match the requested block cache: ${ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}" >&2
  echo "Expected: ${EXPECTED_ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}" >&2
  exit 1
fi
if (( TOTAL_MEMTABLE_BYTES != EXPECTED_TOTAL_MEMTABLE_MIB * 1024 * 1024 )); then
  echo "RocksDB total memtable budget must be ${EXPECTED_TOTAL_MEMTABLE_MIB} MiB; got $((TOTAL_MEMTABLE_BYTES / 1024 / 1024)) MiB." >&2
  exit 1
fi
if (( ROCKSDB_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES != EXPECTED_TOTAL_STORAGE_MEMORY_MIB * 1024 * 1024 )); then
  echo "RocksDB memtables + block cache must total ${EXPECTED_TOTAL_STORAGE_MEMORY_MIB} MiB; got $((ROCKSDB_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES / 1024 / 1024)) MiB." >&2
  exit 1
fi
if [[ -e "${RUN_ROOT}" ]]; then
  echo "Refusing to reuse existing run directory: ${RUN_ROOT}" >&2
  exit 1
fi
mkdir -p "${RUN_ROOT}"

KEY_SIZE_BYTES="$((4 + ZERO_PADDING))"
{
  date
  echo "ycsb_dir=${YCSB_DIR}"
  echo "rocksdb_runner=${ROCKSDB_RUNNER}"
  echo "ycsb_bin=${YCSB_BIN}"
  echo "db_bench_binary=${ROCKSDB_DB_BENCH}"
  echo "rocksdb_version=6.14.5"
  echo "value_generator=${VALUE_GENERATOR_NAME}"
  echo "value_generator_target_ratio=${VALUE_GENERATOR_TARGET_RATIO}"
  echo "value_generator_shared_corpus_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
  echo "ycsb_bin_sha256=$(sha256sum "${YCSB_BIN}" | awk '{print $1}')"
  echo "repeats=${REPEATS}"
  echo "record_count=${RECORD_COUNT}"
  echo "warmup_ops=${WARMUP_OPS}"
  echo "measure_ops=${MEASURE_OPS}"
  echo "warmup_ops_e=${WARMUP_OPS_E}"
  echo "measure_ops_e=${MEASURE_OPS_E}"
  echo "load_only=${LOAD_ONLY}"
  echo "run_workloads=${RUN_WORKLOADS}"
  echo "threads=${THREADS}"
  echo "key_size_bytes=${KEY_SIZE_BYTES}"
  echo "field_length=${FIELD_LENGTH}"
  echo "field_count=${FIELD_COUNT}"
  echo "zero_padding=${ZERO_PADDING}"
  echo "write_buffer_size_bytes=${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}"
  echo "max_write_buffer_number=${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}"
  echo "min_write_buffer_number_to_merge=${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE}"
  echo "total_memtable_bytes=${TOTAL_MEMTABLE_BYTES}"
  echo "expected_total_memtable_mib=${EXPECTED_TOTAL_MEMTABLE_MIB}"
  echo "expected_total_storage_memory_mib=${EXPECTED_TOTAL_STORAGE_MEMORY_MIB}"
  echo "splinterdb_clockcache_budget_bytes=${SPLINTERDB_CLOCKCACHE_BUDGET_BYTES}"
  echo "splinterdb_memtable_capacity_mb=${SPLINTERDB_MEMTABLE_CAPACITY_MB}"
  echo "splinterdb_memtable_count=${SPLINTERDB_MEMTABLE_COUNT}"
  echo "splinterdb_total_logical_memtable_bytes=${SPLINTERDB_TOTAL_LOGICAL_MEMTABLE_BYTES}"
  echo "block_cache_bytes=${ROCKSDB_BLOCK_CACHE_BYTES}"
  echo "rocksdb_total_memtable_and_block_cache_bytes=${ROCKSDB_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES}"
  echo "block_size_bytes=${ROCKSDB_BLOCK_SIZE_BYTES}"
  echo "compression=${ROCKSDB_COMPRESSION}"
  echo "settle_template=${SETTLE_TEMPLATE}"
  echo "compactall_compression=${ROCKSDB_COMPACTALL_COMPRESSION}"
  echo "disable_wal=${ROCKSDB_WRITE_OPTIONS_DISABLE_WAL}"
  echo "sync=${ROCKSDB_WRITE_OPTIONS_SYNC}"
  echo "block_based_table_factory=${ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}"
  echo "memory_max=${LIMIT}"
  echo "cpu_set=${CPU_SET}"
  echo "numa_node=${NUMA_NODE}"
} >"${CONFIG_LOG}"

echo "RocksDB YCSB evaluation: ${RUN_ROOT}"
print_value_generator_config
echo "Block cache: $((ROCKSDB_BLOCK_CACHE_BYTES / 1024 / 1024)) MiB"
echo "RocksDB memory components: $((TOTAL_MEMTABLE_BYTES / 1024 / 1024)) MiB across ${ROCKSDB_MAX_WRITE_BUFFER_NUMBER} write buffers + $((ROCKSDB_BLOCK_CACHE_BYTES / 1024 / 1024)) MiB block cache = $((ROCKSDB_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES / 1024 / 1024)) MiB"
echo "Record shape: ${KEY_SIZE_BYTES}-byte key, $((FIELD_LENGTH * FIELD_COUNT))-byte value; threads=${THREADS}"
echo "Scale: load=${RECORD_COUNT}; measured A-F=${MEASURE_OPS}"

for run_idx in $(seq 1 "${REPEATS}"); do
  RUN_DIR="${RUN_ROOT}/run_$(printf '%02d' "${run_idx}")"
  DRIVER_LOG="${RUN_DIR}/driver.log"
  RUN_LOG_DIR="${RUN_DIR}/run_logs"
  IOSTAT_LOG_DIR="${RUN_DIR}/iostat"
  DB_PATH="${RUN_DIR}/rocksdb.db"

  mkdir -p "${RUN_LOG_DIR}" "${IOSTAT_LOG_DIR}"
  echo "RocksDB run ${run_idx}/${REPEATS} -> ${RUN_DIR}" | tee "${DRIVER_LOG}"

  if ! env \
    RECORD_COUNT="${RECORD_COUNT}" \
    YCSB_BIN="${YCSB_BIN}" \
    ROCKSDB_DB_BENCH="${ROCKSDB_DB_BENCH}" \
    WARMUP_OPS="${WARMUP_OPS}" \
    MEASURE_OPS="${MEASURE_OPS}" \
    WARMUP_OPS_E="${WARMUP_OPS_E}" \
    MEASURE_OPS_E="${MEASURE_OPS_E}" \
    RUN_WORKLOADS="${RUN_WORKLOADS}" \
    THREADS="${THREADS}" \
    FIELD_LENGTH="${FIELD_LENGTH}" \
    FIELD_COUNT="${FIELD_COUNT}" \
    ZERO_PADDING="${ZERO_PADDING}" \
    ROCKSDB_DATABASE_FILENAME="${DB_PATH}" \
    ROCKSDB_BLOCK_CACHE_BYTES="${ROCKSDB_BLOCK_CACHE_BYTES}" \
    ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION="${ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION}" \
    ROCKSDB_COMPRESSION="${ROCKSDB_COMPRESSION}" \
    SETTLE_TEMPLATE="${SETTLE_TEMPLATE}" \
    ROCKSDB_COMPACTALL_COMPRESSION="${ROCKSDB_COMPACTALL_COMPRESSION}" \
    ROCKSDB_WRITE_BUFFER_SIZE_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}" \
    ROCKSDB_MAX_WRITE_BUFFER_NUMBER="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}" \
    ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE="${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE}" \
    ROCKSDB_WRITE_OPTIONS_DISABLE_WAL="${ROCKSDB_WRITE_OPTIONS_DISABLE_WAL}" \
    ROCKSDB_WRITE_OPTIONS_SYNC="${ROCKSDB_WRITE_OPTIONS_SYNC}" \
    LIMIT="${LIMIT}" \
    CPU_SET="${CPU_SET}" \
    NUMA_NODE="${NUMA_NODE}" \
    COOLDOWN_SEC="${COOLDOWN_SEC}" \
    RUN_RETRIES="${RUN_RETRIES}" \
    RETRY_DELAY_SEC="${RETRY_DELAY_SEC}" \
    RUN_LOG_OUT_DIR="${RUN_LOG_DIR}" \
    IOSTAT_OUT_DIR="${IOSTAT_LOG_DIR}" \
    "${ROCKSDB_RUNNER}" 2>&1 | tee -a "${DRIVER_LOG}"; then
    echo "RocksDB run ${run_idx}/${REPEATS} failed; see ${DRIVER_LOG}" >&2
    exit 1
  fi
  read -r -a configured_workloads <<<"${RUN_WORKLOADS}"
  expected_ycsb_logs=$((1 + ${#configured_workloads[@]}))
  shopt -s nullglob
  ycsb_phase_logs=(
    "${RUN_LOG_DIR}"/*_load.*.log
    "${RUN_LOG_DIR}"/*_workloads_*.log
  )
  shopt -u nullglob
  if (( ${#ycsb_phase_logs[@]} != expected_ycsb_logs )); then
    echo "Expected ${expected_ycsb_logs} RocksDB YCSB phase logs; found ${#ycsb_phase_logs[@]} in ${RUN_LOG_DIR}." >&2
    exit 1
  fi
  for ycsb_phase_log in "${ycsb_phase_logs[@]}"; do
    require_ratio50_runtime_banner \
      "${ycsb_phase_log}" "RocksDB run ${run_idx} phase"
    require_rocksdb_runtime_config \
      "${ycsb_phase_log}" \
      "${ROCKSDB_BLOCK_CACHE_BYTES}" \
      "${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}" \
      "${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}" \
      1 \
      "RocksDB run ${run_idx} phase"
  done

  if [[ "${LOAD_ONLY}" == "1" ]]; then
    load_logs=("${RUN_LOG_DIR}"/*_load.*.log)
    load_log="${load_logs[${#load_logs[@]} - 1]}"
    if [[ ! -f "${load_log}" ]]; then
      echo "ERROR: missing LOAD-only result log in ${RUN_LOG_DIR}" >&2
      exit 1
    fi
    if ! awk '
      $1 == "rocksdb" && $2 == "workloads/load.spec" { line = $0 }
      END {
        if (line == "") {
          print "ERROR: missing RocksDB LOAD throughput line" > "/dev/stderr"
          exit 1
        }
        print line
      }
    ' "${load_log}" | tee -a "${DRIVER_LOG}"; then
      exit 1
    fi
  fi
done

echo "Done. Config: ${CONFIG_LOG}"
echo "Logs: ${RUN_ROOT}/run_*/"
