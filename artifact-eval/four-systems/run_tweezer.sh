#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"
AUTHBEKV_DIR="${AUTHBEKV_DIR:-${AUTHBEKV_DIR}}"
TWEEZER_HARNESS="${TWEEZER_HARNESS:-${TWEEZER_HARNESS}}"
TWEEZER_BIN="${TWEEZER_BIN:-${TWEEZER_RATIO50_BIN}}"
TWEEZER_DB_BENCH="${TWEEZER_DB_BENCH:-${TWEEZER_RATIO50_DB_BENCH}}"
EPC_LIMITER="${EPC_LIMITER:-${AUTHBEKV_DIR}/with_sgx_epc_limit.sh}"

RECORD_COUNT="${RECORD_COUNT:-4000000}"
WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
RUN_WORKLOADS="${RUN_WORKLOADS:-workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec}"
THREADS="${THREADS:-4}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"

EXPECTED_TOTAL_MEMTABLE_MIB="${EXPECTED_TOTAL_MEMTABLE_MIB:-${TOTAL_MEMTABLE_MIB_DEFAULT}}"
EXPECTED_TOTAL_STORAGE_MEMORY_MIB="${EXPECTED_TOTAL_STORAGE_MEMORY_MIB:-${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}}"

SCONE_HEAP="${SCONE_HEAP:-${TWEEZER_SCONE_HEAP_DEFAULT}}"
SCONE_TCS="${SCONE_TCS:-${TWEEZER_SCONE_TCS_DEFAULT}}"
SCONE_QUEUES="${SCONE_QUEUES:-${TWEEZER_SCONE_QUEUES_DEFAULT}}"
SCONE_SLOTS="${SCONE_SLOTS:-${TWEEZER_SCONE_SLOTS_DEFAULT}}"
TWEEZER_UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE:-${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}}"
TWEEZER_UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE:-${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}}"
ROCKSDB_WRITE_BUFFER_SIZE_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES:-${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}}"
ROCKSDB_MAX_WRITE_BUFFER_NUMBER="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER:-${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}}"
ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE="${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE:-${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE_DEFAULT}}"
TWEEZER_TOTAL_MEMTABLE_BYTES="$((ROCKSDB_WRITE_BUFFER_SIZE_BYTES * ROCKSDB_MAX_WRITE_BUFFER_NUMBER))"
TWEEZER_BLOCK_CACHE="${TWEEZER_BLOCK_CACHE:-$((EXPECTED_TOTAL_STORAGE_MEMORY_MIB * 1024 * 1024 - TWEEZER_TOTAL_MEMTABLE_BYTES))}"
TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES="$((TWEEZER_TOTAL_MEMTABLE_BYTES + TWEEZER_BLOCK_CACHE))"
ROCKSDB_COMPRESSION="kSnappyCompression"
SETTLE_TEMPLATE="${SETTLE_TEMPLATE:-1}"
TWEEZER_COMPACTALL_COMPRESSION="snappy"
EPC_LEAVE_GIB="${EPC_LEAVE_GIB:-0.25}"
LIMIT="${LIMIT:-1536M}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
EPC_RESERVE_CPU_NODE="${EPC_RESERVE_CPU_NODE:-1}"

RUN_ID="${RUN_ID:-tweezer-four-system-$(date +%Y%m%d_%H%M%S)}"
RESULT_ROOT="${RESULT_ROOT:-${SCRIPT_DIR}/results}"
RUN_ROOT="${RESULT_ROOT}/${RUN_ID}"
DB_DIR="${RUN_ROOT}/tweezer.db"
TEMPLATE_DIR="${RUN_ROOT}/tweezer.db.after_load"
DRIVER_LOG="${RUN_ROOT}/driver.log"
CONFIG_LOG="${RUN_ROOT}/config.log"

if (( EUID != 0 )); then
  echo "Run this evaluation with sudo; EPC reservation and the systemd scope require root." >&2
  exit 2
fi
for required in "${TWEEZER_HARNESS}" "${TWEEZER_BIN}" "${TWEEZER_DB_BENCH}" "${EPC_LIMITER}"; do
  if [[ ! -x "${required}" ]]; then
    echo "Missing executable: ${required}" >&2
    exit 1
  fi
done
require_tweezer_tmpfs
verify_ratio50_artifact "${TWEEZER_BIN}" "TWEEZER"
reject_artifact_marker "${TWEEZER_BIN}" "${TWEEZER_MEASUREMENT_MARKER}" "TWEEZER performance binary"
reject_artifact_marker "${TWEEZER_BIN}" "${TWEEZER_COUNTER_MARKER}" "TWEEZER performance counters"
verify_tweezer_crypto_buildinfo \
  "${TWEEZER_BIN}" performance "TWEEZER performance binary" "${TWEEZER_DB_BENCH}"
verify_scone_artifact "${TWEEZER_BIN}" "TWEEZER"
if (( TWEEZER_TOTAL_MEMTABLE_BYTES != EXPECTED_TOTAL_MEMTABLE_MIB * 1024 * 1024 )); then
  echo "TWEEZER total memtable budget must be ${EXPECTED_TOTAL_MEMTABLE_MIB} MiB; got $((TWEEZER_TOTAL_MEMTABLE_BYTES / 1024 / 1024)) MiB." >&2
  exit 1
fi
if (( TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES != EXPECTED_TOTAL_STORAGE_MEMORY_MIB * 1024 * 1024 )); then
  echo "TWEEZER memtables + block cache must total ${EXPECTED_TOTAL_STORAGE_MEMORY_MIB} MiB; got $((TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES / 1024 / 1024)) MiB." >&2
  exit 1
fi
if [[ -e "${RUN_ROOT}" ]]; then
  echo "Refusing to reuse existing run directory: ${RUN_ROOT}" >&2
  exit 1
fi

mkdir -p "${RUN_ROOT}/iostat" "${RUN_ROOT}/mpstat" "${RUN_ROOT}/scopestat" "${RUN_ROOT}/pidstat"

{
  date
  echo "system=tweezer"
  echo "harness=${TWEEZER_HARNESS}"
  echo "binary=${TWEEZER_BIN}"
  echo "db_bench_binary=${TWEEZER_DB_BENCH}"
  echo "binary_sha256=$(sha256sum "${TWEEZER_BIN}" | awk '{print $1}')"
  echo "db_bench_sha256=$(sha256sum "${TWEEZER_DB_BENCH}" | awk '{print $1}')"
  echo "value_generator=${VALUE_GENERATOR_NAME}"
  echo "value_generator_target_ratio=${VALUE_GENERATOR_TARGET_RATIO}"
  echo "value_generator_shared_corpus_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
  echo "rocksdb_base_version=6.14.5"
  echo "record_count=${RECORD_COUNT}"
  echo "warmup_ops=${WARMUP_OPS}"
  echo "measure_ops=${MEASURE_OPS}"
  echo "run_workloads=${RUN_WORKLOADS}"
  echo "threads=${THREADS}"
  echo "field_length=${FIELD_LENGTH}"
  echo "field_count=${FIELD_COUNT}"
  echo "zero_padding=${ZERO_PADDING}"
  echo "scone_heap=${SCONE_HEAP}"
  echo "scone_tcs=${SCONE_TCS}"
  echo "scone_queues=${SCONE_QUEUES}"
  echo "scone_slots=${SCONE_SLOTS}"
  echo "scone_version_selector=${SCONE_RUNTIME_VERSION_SELECTOR}"
  echo "scone_runtime_expected=${SCONE_RUNTIME_VERSION_EXPECTED}"
  echo "untrusted_memory_file=${TWEEZER_UNTRUSTED_MEMORY_FILE}"
  echo "untrusted_memory_size=${TWEEZER_UNTRUSTED_MEMORY_SIZE}"
  echo "block_cache_bytes=${TWEEZER_BLOCK_CACHE}"
  echo "write_buffer_size_bytes=${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}"
  echo "max_write_buffer_number=${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}"
  echo "min_write_buffer_number_to_merge=${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE}"
  echo "total_memtable_bytes=${TWEEZER_TOTAL_MEMTABLE_BYTES}"
  echo "expected_total_memtable_mib=${EXPECTED_TOTAL_MEMTABLE_MIB}"
  echo "expected_total_storage_memory_mib=${EXPECTED_TOTAL_STORAGE_MEMORY_MIB}"
  echo "total_memtable_and_block_cache_bytes=${TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES}"
  echo "compression=${ROCKSDB_COMPRESSION}"
  echo "settle_template=${SETTLE_TEMPLATE}"
  echo "compactall_compression=${TWEEZER_COMPACTALL_COMPRESSION}"
  echo "physical_epc_leave_gib=${EPC_LEAVE_GIB}"
  echo "memory_max=${LIMIT}"
  echo "cpu_set=${CPU_SET}"
  echo "numa_node=${NUMA_NODE}"
  echo "epc_reserve_cpu_node=${EPC_RESERVE_CPU_NODE}"
} >"${CONFIG_LOG}"

echo "TWEEZER evaluation: ${RUN_ROOT}" | tee "${DRIVER_LOG}"
print_value_generator_config | tee -a "${DRIVER_LOG}"
if ! numactl --cpunodebind="${EPC_RESERVE_CPU_NODE}" \
  "${EPC_LIMITER}" --leave-gib "${EPC_LEAVE_GIB}" -- \
  numactl --cpunodebind="${NUMA_NODE}" --membind="${NUMA_NODE}" \
  env \
    TWEEZER_BIN="${TWEEZER_BIN}" \
    TWEEZER_DB_BENCH="${TWEEZER_DB_BENCH}" \
    SCONE_HEAP="${SCONE_HEAP}" \
    SCONE_TCS="${SCONE_TCS}" \
    SCONE_QUEUES="${SCONE_QUEUES}" \
    SCONE_SLOTS="${SCONE_SLOTS}" \
    SCONE_VERSION="${SCONE_RUNTIME_VERSION_SELECTOR}" \
    UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE}" \
    UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE}" \
    RECORD_COUNT="${RECORD_COUNT}" \
    WARMUP_OPS="${WARMUP_OPS}" \
    MEASURE_OPS="${MEASURE_OPS}" \
    RUN_WORKLOADS="${RUN_WORKLOADS}" \
    THREADS="${THREADS}" \
    FIELD_LENGTH="${FIELD_LENGTH}" \
    FIELD_COUNT="${FIELD_COUNT}" \
    ZERO_PADDING="${ZERO_PADDING}" \
    TWEEZER_BLOCK_CACHE="${TWEEZER_BLOCK_CACHE}" \
    ROCKSDB_WRITE_BUFFER_SIZE_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}" \
    ROCKSDB_MAX_WRITE_BUFFER_NUMBER="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}" \
    ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE="${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE}" \
    ROCKSDB_COMPRESSION="${ROCKSDB_COMPRESSION}" \
    SETTLE_TEMPLATE="${SETTLE_TEMPLATE}" \
    TWEEZER_COMPACTALL_COMPRESSION="${TWEEZER_COMPACTALL_COMPRESSION}" \
    LIMIT="${LIMIT}" \
    CPU_SET="${CPU_SET}" \
    NUMA_NODE="${NUMA_NODE}" \
    USE_SYSTEMD_SCOPE=1 \
    CLEAN_DB=1 \
    REUSE_EXISTING_DB=0 \
    DROP_PAGE_CACHE_AFTER_RESTORE=1 \
    DB_DIR="${DB_DIR}" \
    TEMPLATE_DIR="${TEMPLATE_DIR}" \
    IOSTAT_DIR="${RUN_ROOT}/iostat" \
    MPSTAT_DIR="${RUN_ROOT}/mpstat" \
    SCOPESTAT_DIR="${RUN_ROOT}/scopestat" \
    PIDSTAT_DIR="${RUN_ROOT}/pidstat" \
    bash "${TWEEZER_HARNESS}" 2>&1 | tee -a "${DRIVER_LOG}"; then
  echo "TWEEZER evaluation failed; see ${DRIVER_LOG}" >&2
  exit 1
fi
read -r -a configured_workloads <<<"${RUN_WORKLOADS}"
expected_ycsb_invocations=$((1 + ${#configured_workloads[@]}))
require_ratio50_runtime_banner \
  "${DRIVER_LOG}" "TWEEZER" "${expected_ycsb_invocations}" \
  | tee -a "${DRIVER_LOG}"
require_rocksdb_runtime_config \
  "${DRIVER_LOG}" \
  "${TWEEZER_BLOCK_CACHE}" \
  "${ROCKSDB_WRITE_BUFFER_SIZE_BYTES}" \
  "${ROCKSDB_MAX_WRITE_BUFFER_NUMBER}" \
  "${expected_ycsb_invocations}" \
  "TWEEZER" \
  | tee -a "${DRIVER_LOG}"
require_scone_runtime_version "${DRIVER_LOG}" "TWEEZER" | tee -a "${DRIVER_LOG}"

echo "Done. Config: ${CONFIG_LOG}"
echo "Logs: ${RUN_ROOT}"
