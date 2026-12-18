#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"
YCSB_DIR="${YCSB_DIR:-${YCSB_ROOT}}"
SPLINTERDB_RUNNER="${SPLINTERDB_RUNNER:-${YCSB_DIR}/splinterdb.sh}"
YCSB_BIN="${YCSB_BIN:-${SPLINTERDB_RATIO50_BIN}}"

# Match the RocksDB/AuthBKV comparison workload exactly.
# One independent evaluation run. The suite wrapper owns repetition.
REPEATS="${REPEATS:-1}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"
WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
WARMUP_OPS_E="${WARMUP_OPS_E:-200000}"
MEASURE_OPS_E="${MEASURE_OPS_E:-2000000}"
RUN_WORKLOADS="${RUN_WORKLOADS:-workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec}"
THREADS="${THREADS:-4}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"

EXPECTED_TOTAL_MEMTABLE_MIB="${EXPECTED_TOTAL_MEMTABLE_MIB:-${TOTAL_MEMTABLE_MIB_DEFAULT}}"
EXPECTED_TOTAL_STORAGE_MEMORY_MIB="${EXPECTED_TOTAL_STORAGE_MEMORY_MIB:-${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}}"

# Match the selected AuthBKV operating point exactly.
SPLINTERDB_CACHE_SIZE_MB="${SPLINTERDB_CACHE_SIZE_MB:-${EXPECTED_TOTAL_STORAGE_MEMORY_MIB}}"
SPLINTERDB_MEMTABLE_CAPACITY_MB="${SPLINTERDB_MEMTABLE_CAPACITY_MB:-${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}}"
SPLINTERDB_MEMTABLE_COUNT="${AUTHBEKV_MEMTABLE_SLOTS}"
SPLINTERDB_TOTAL_LOGICAL_MEMTABLE_MB="$((SPLINTERDB_MEMTABLE_CAPACITY_MB * SPLINTERDB_MEMTABLE_COUNT))"
SPLINTERDB_DISK_SIZE_GB="${SPLINTERDB_DISK_SIZE_GB:-20}"
SPLINTERDB_MAX_BRANCHES_PER_NODE="${SPLINTERDB_MAX_BRANCHES_PER_NODE:-16}"
SPLINTERDB_FANOUT="${SPLINTERDB_FANOUT:-5}"
SPLINTER_BUILD_DIR="${SPLINTER_BUILD_DIR:-${SPLINTERDB_BASELINE_ROOT}/build}"
SPLINTER_LIB_DIR="${SPLINTER_LIB_DIR:-${SPLINTER_BUILD_DIR}/release/lib}"

LIMIT="${LIMIT:-1792M}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
COOLDOWN_SEC="${COOLDOWN_SEC:-10}"
RUN_RETRIES="${RUN_RETRIES:-3}"
RETRY_DELAY_SEC="${RETRY_DELAY_SEC:-10}"
SPLINTERDB_SYSTEMD_USER="${SPLINTERDB_SYSTEMD_USER:-0}"
RUN_ID="${RUN_ID:-splinterdb-ycsb-authbekv-settings-$(date +%Y%m%d_%H%M%S)}"
RESULT_ROOT="${RESULT_ROOT:-${SCRIPT_DIR}/results}"
RUN_ROOT="${RESULT_ROOT}/${RUN_ID}"
CONFIG_LOG="${RUN_ROOT}/config.log"

if [[ ! -x "${SPLINTERDB_RUNNER}" ]]; then
  echo "Missing SplinterDB YCSB runner: ${SPLINTERDB_RUNNER}" >&2
  exit 1
fi
if [[ ! -x "${YCSB_BIN}" ]]; then
  echo "Missing SplinterDB YCSB binary: ${YCSB_BIN}" >&2
  exit 1
fi
verify_ratio50_artifact "${YCSB_BIN}" "SplinterDB"
if (( SPLINTERDB_TOTAL_LOGICAL_MEMTABLE_MB != EXPECTED_TOTAL_MEMTABLE_MIB )); then
  echo "SplinterDB total logical memtable budget must be ${EXPECTED_TOTAL_MEMTABLE_MIB} MiB; got ${SPLINTERDB_TOTAL_LOGICAL_MEMTABLE_MB} MiB." >&2
  exit 1
fi
if (( SPLINTERDB_CACHE_SIZE_MB != EXPECTED_TOTAL_STORAGE_MEMORY_MIB )); then
  echo "SplinterDB ClockCache must be ${EXPECTED_TOTAL_STORAGE_MEMORY_MIB} MiB; got ${SPLINTERDB_CACHE_SIZE_MB} MiB." >&2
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
  echo "splinterdb_runner=${SPLINTERDB_RUNNER}"
  echo "ycsb_bin=${YCSB_BIN}"
  echo "ycsb_bin_sha256=$(sha256sum "${YCSB_BIN}" | awk '{print $1}')"
  echo "value_generator=${VALUE_GENERATOR_NAME}"
  echo "value_generator_target_ratio=${VALUE_GENERATOR_TARGET_RATIO}"
  echo "value_generator_shared_corpus_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
  echo "repeats=${REPEATS}"
  echo "record_count=${RECORD_COUNT}"
  echo "warmup_ops=${WARMUP_OPS}"
  echo "measure_ops=${MEASURE_OPS}"
  echo "warmup_ops_e=${WARMUP_OPS_E}"
  echo "measure_ops_e=${MEASURE_OPS_E}"
  echo "run_workloads=${RUN_WORKLOADS}"
  echo "threads=${THREADS}"
  echo "key_size_bytes=${KEY_SIZE_BYTES}"
  echo "field_length=${FIELD_LENGTH}"
  echo "field_count=${FIELD_COUNT}"
  echo "zero_padding=${ZERO_PADDING}"
  echo "cache_size_mb=${SPLINTERDB_CACHE_SIZE_MB}"
  echo "memtable_capacity_mb=${SPLINTERDB_MEMTABLE_CAPACITY_MB}"
  echo "memtable_count=${SPLINTERDB_MEMTABLE_COUNT}"
  echo "total_logical_memtable_mb=${SPLINTERDB_TOTAL_LOGICAL_MEMTABLE_MB}"
  echo "expected_total_memtable_mib=${EXPECTED_TOTAL_MEMTABLE_MIB}"
  echo "expected_total_storage_memory_mib=${EXPECTED_TOTAL_STORAGE_MEMORY_MIB}"
  echo "disk_size_gb=${SPLINTERDB_DISK_SIZE_GB}"
  echo "max_branches_per_node=${SPLINTERDB_MAX_BRANCHES_PER_NODE}"
  echo "fanout=${SPLINTERDB_FANOUT}"
  echo "splinter_build_dir=${SPLINTER_BUILD_DIR}"
  echo "splinter_lib_dir=${SPLINTER_LIB_DIR}"
  echo "memory_max=${LIMIT}"
  echo "cpu_set=${CPU_SET}"
  echo "numa_node=${NUMA_NODE}"
  echo "systemd_user=${SPLINTERDB_SYSTEMD_USER}"
} >"${CONFIG_LOG}"

echo "SplinterDB YCSB evaluation: ${RUN_ROOT}"
print_value_generator_config
echo "ClockCache: ${SPLINTERDB_CACHE_SIZE_MB} MiB; memtables: ${SPLINTERDB_MEMTABLE_CAPACITY_MB} MiB x ${SPLINTERDB_MEMTABLE_COUNT} slots = ${SPLINTERDB_TOTAL_LOGICAL_MEMTABLE_MB} MiB logical maximum; disk: ${SPLINTERDB_DISK_SIZE_GB} GiB"
echo "Tree settings: fanout=${SPLINTERDB_FANOUT}; max branches/node=${SPLINTERDB_MAX_BRANCHES_PER_NODE}"
echo "Record shape: ${KEY_SIZE_BYTES}-byte key, $((FIELD_LENGTH * FIELD_COUNT))-byte value; threads=${THREADS}"
echo "Scale: load=${RECORD_COUNT}; measured A-F=${MEASURE_OPS}"

for run_idx in $(seq 1 "${REPEATS}"); do
  RUN_DIR="${RUN_ROOT}/run_$(printf '%02d' "${run_idx}")"
  DRIVER_LOG="${RUN_DIR}/driver.log"
  RUN_LOG_DIR="${RUN_DIR}/run_logs"
  IOSTAT_LOG_DIR="${RUN_DIR}/iostat"

  mkdir -p "${RUN_LOG_DIR}" "${IOSTAT_LOG_DIR}"

  echo "SplinterDB run ${run_idx}/${REPEATS} -> ${RUN_DIR}" | tee "${DRIVER_LOG}"
  if ! env \
    RECORD_COUNT="${RECORD_COUNT}" \
    WARMUP_OPS="${WARMUP_OPS}" \
    MEASURE_OPS="${MEASURE_OPS}" \
    WARMUP_OPS_E="${WARMUP_OPS_E}" \
    MEASURE_OPS_E="${MEASURE_OPS_E}" \
    RUN_WORKLOADS="${RUN_WORKLOADS}" \
    THREADS="${THREADS}" \
    FIELD_LENGTH="${FIELD_LENGTH}" \
    FIELD_COUNT="${FIELD_COUNT}" \
    ZERO_PADDING="${ZERO_PADDING}" \
    SPLINTERDB_CACHE_SIZE_MB="${SPLINTERDB_CACHE_SIZE_MB}" \
    SPLINTERDB_MEMTABLE_CAPACITY_MB="${SPLINTERDB_MEMTABLE_CAPACITY_MB}" \
    SPLINTERDB_DISK_SIZE_GB="${SPLINTERDB_DISK_SIZE_GB}" \
    SPLINTERDB_MAX_BRANCHES_PER_NODE="${SPLINTERDB_MAX_BRANCHES_PER_NODE}" \
    SPLINTERDB_FANOUT="${SPLINTERDB_FANOUT}" \
    SPLINTER_BUILD_DIR="${SPLINTER_BUILD_DIR}" \
    SPLINTER_LIB_DIR="${SPLINTER_LIB_DIR}" \
    LIMIT="${LIMIT}" \
    CPU_SET="${CPU_SET}" \
    NUMA_NODE="${NUMA_NODE}" \
    COOLDOWN_SEC="${COOLDOWN_SEC}" \
    RUN_RETRIES="${RUN_RETRIES}" \
    RETRY_DELAY_SEC="${RETRY_DELAY_SEC}" \
    SPLINTERDB_SYSTEMD_USER="${SPLINTERDB_SYSTEMD_USER}" \
    RUN_LOG_OUT_DIR="${RUN_LOG_DIR}" \
    IOSTAT_OUT_DIR="${IOSTAT_LOG_DIR}" \
    YCSB_BIN="${YCSB_BIN}" \
    "${SPLINTERDB_RUNNER}" 2>&1 | tee -a "${DRIVER_LOG}"; then
    echo "SplinterDB run ${run_idx}/${REPEATS} failed; see ${DRIVER_LOG}" >&2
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
    echo "Expected ${expected_ycsb_logs} SplinterDB YCSB phase logs; found ${#ycsb_phase_logs[@]} in ${RUN_LOG_DIR}." >&2
    exit 1
  fi
  for ycsb_phase_log in "${ycsb_phase_logs[@]}"; do
    require_ratio50_runtime_banner \
      "${ycsb_phase_log}" "SplinterDB run ${run_idx} phase"
  done
done

echo "Done. Config: ${CONFIG_LOG}"
echo "Logs: ${RUN_ROOT}/run_*/"
