#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"
AUTHBEKV_DIR="${AUTHBEKV_DIR:-${AUTHBEKV_DIR}}"
AUTHBEKV_RUNNER="${AUTHBEKV_RUNNER:-${AUTHBEKV_DIR}/authbekv.sh}"
EPC_LIMITER="${EPC_LIMITER:-${AUTHBEKV_DIR}/with_sgx_epc_limit.sh}"
AUTHBEKV_APP="${AUTHBEKV_APP:-${AUTHBEKV_RATIO50_TWEEZER_APP}}"
AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH:-${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}}"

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

SPLINTERDB_CACHE_SIZE_MB="${SPLINTERDB_CACHE_SIZE_MB:-${EXPECTED_TOTAL_STORAGE_MEMORY_MIB}}"
SPLINTERDB_MEMTABLE_CAPACITY_MB="${SPLINTERDB_MEMTABLE_CAPACITY_MB:-${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}}"
AUTHBEKV_TOTAL_LOGICAL_MEMTABLE_MB="$((SPLINTERDB_MEMTABLE_CAPACITY_MB * AUTHBEKV_MEMTABLE_SLOTS))"
SPLINTERDB_DISK_SIZE_GB="${SPLINTERDB_DISK_SIZE_GB:-20}"
SPLINTERDB_MAX_BRANCHES_PER_NODE="${SPLINTERDB_MAX_BRANCHES_PER_NODE:-16}"
SPLINTERDB_FANOUT="${SPLINTERDB_FANOUT:-5}"
# Physical EPC left to NeedleDB; 0 runs without the EPC limit.
EPC_LEAVE_GIB="${EPC_LEAVE_GIB:-0.25}"
# For the record in config.log only; the enclave build sets the heap.
ENCLAVE_HEAP_MIB="${ENCLAVE_HEAP_MIB:-${AUTHBEKV_TWEEZER_HEAP_MIB}}"
LIMIT="${LIMIT:-1536M}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
EPC_RESERVE_CPU_NODE="${EPC_RESERVE_CPU_NODE:-1}"
COOLDOWN_SEC="${COOLDOWN_SEC:-10}"
RUN_RETRIES="${RUN_RETRIES:-3}"
RETRY_DELAY_SEC="${RETRY_DELAY_SEC:-10}"

RUN_ID="${RUN_ID:-authbekv-four-system-$(date +%Y%m%d_%H%M%S)}"
RESULT_ROOT="${RESULT_ROOT:-${SCRIPT_DIR}/results}"
RUN_ROOT="${RESULT_ROOT}/${RUN_ID}"
DRIVER_LOG="${RUN_ROOT}/driver.log"
CONFIG_LOG="${RUN_ROOT}/config.log"

if (( EUID != 0 )); then
  echo "Run this evaluation with sudo; EPC reservation and the systemd scope require root." >&2
  exit 2
fi
for required in "${AUTHBEKV_RUNNER}" "${EPC_LIMITER}" "${AUTHBEKV_APP}"; do
  if [[ ! -x "${required}" ]]; then
    echo "Missing executable: ${required}" >&2
    exit 1
  fi
done
if [[ ! -f "${AUTHBEKV_ENCLAVE_PATH}" ]]; then
  echo "Missing signed enclave: ${AUTHBEKV_ENCLAVE_PATH}" >&2
  exit 1
fi
verify_ratio50_artifact "${AUTHBEKV_ENCLAVE_PATH}" "AuthBKV enclave"
reject_artifact_marker "${AUTHBEKV_ENCLAVE_PATH}" "${AUTHBEKV_MEASUREMENT_MARKER}" "AuthBKV performance enclave"
if (( AUTHBEKV_TOTAL_LOGICAL_MEMTABLE_MB != EXPECTED_TOTAL_MEMTABLE_MIB )); then
  echo "AuthBKV total logical memtable budget must be ${EXPECTED_TOTAL_MEMTABLE_MIB} MiB; got ${AUTHBEKV_TOTAL_LOGICAL_MEMTABLE_MB} MiB." >&2
  exit 1
fi
if (( SPLINTERDB_CACHE_SIZE_MB != EXPECTED_TOTAL_STORAGE_MEMORY_MIB )); then
  echo "AuthBKV ClockCache must be ${EXPECTED_TOTAL_STORAGE_MEMORY_MIB} MiB; got ${SPLINTERDB_CACHE_SIZE_MB} MiB." >&2
  exit 1
fi
if [[ -e "${RUN_ROOT}" ]]; then
  echo "Refusing to reuse existing run directory: ${RUN_ROOT}" >&2
  exit 1
fi

mkdir -p "${RUN_ROOT}/run_logs" "${RUN_ROOT}/iostat"

{
  date
  echo "system=authbekv"
  echo "runner=${AUTHBEKV_RUNNER}"
  echo "epc_limiter=${EPC_LIMITER}"
  echo "authbekv_app=${AUTHBEKV_APP}"
  echo "authbekv_enclave=${AUTHBEKV_ENCLAVE_PATH}"
  echo "authbekv_app_sha256=$(sha256sum "${AUTHBEKV_APP}" | awk '{print $1}')"
  echo "authbekv_enclave_sha256=$(sha256sum "${AUTHBEKV_ENCLAVE_PATH}" | awk '{print $1}')"
  echo "value_generator=${VALUE_GENERATOR_NAME}"
  echo "value_generator_target_ratio=${VALUE_GENERATOR_TARGET_RATIO}"
  echo "value_generator_shared_corpus_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
  echo "record_count=${RECORD_COUNT}"
  echo "warmup_ops=${WARMUP_OPS}"
  echo "measure_ops=${MEASURE_OPS}"
  echo "run_workloads=${RUN_WORKLOADS}"
  echo "threads=${THREADS}"
  echo "field_length=${FIELD_LENGTH}"
  echo "field_count=${FIELD_COUNT}"
  echo "zero_padding=${ZERO_PADDING}"
  echo "clockcache_mb=${SPLINTERDB_CACHE_SIZE_MB}"
  echo "memtable_capacity_mb=${SPLINTERDB_MEMTABLE_CAPACITY_MB}"
  echo "memtable_slots=${AUTHBEKV_MEMTABLE_SLOTS}"
  echo "total_logical_memtable_mb=${AUTHBEKV_TOTAL_LOGICAL_MEMTABLE_MB}"
  echo "expected_total_memtable_mib=${EXPECTED_TOTAL_MEMTABLE_MIB}"
  echo "expected_total_storage_memory_mib=${EXPECTED_TOTAL_STORAGE_MEMORY_MIB}"
  echo "enclave_heap_mib=${ENCLAVE_HEAP_MIB}"
  echo "physical_epc_leave_gib=${EPC_LEAVE_GIB}"
  echo "memory_max=${LIMIT}"
  echo "cpu_set=${CPU_SET}"
  echo "numa_node=${NUMA_NODE}"
  echo "epc_reserve_cpu_node=${EPC_RESERVE_CPU_NODE}"
} >"${CONFIG_LOG}"

echo "AuthBKV evaluation: ${RUN_ROOT}" | tee "${DRIVER_LOG}"
print_value_generator_config | tee -a "${DRIVER_LOG}"
epc_limit=()
if [[ "${EPC_LEAVE_GIB}" != "0" ]]; then
  epc_limit=(numactl --cpunodebind="${EPC_RESERVE_CPU_NODE}"
    "${EPC_LIMITER}" --leave-gib "${EPC_LEAVE_GIB}" --)
fi
if ! "${epc_limit[@]}" \
  numactl --cpunodebind="${NUMA_NODE}" --membind="${NUMA_NODE}" \
  env \
    EPC_LEAVE_GIB=0 \
    AUTHBEKV_SYSTEMD_USER=0 \
    AUTHBEKV_APP="${AUTHBEKV_APP}" \
    AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH}" \
    RECORD_COUNT="${RECORD_COUNT}" \
    WARMUP_OPS="${WARMUP_OPS}" \
    MEASURE_OPS="${MEASURE_OPS}" \
    WARMUP_OPS_E="${WARMUP_OPS}" \
    MEASURE_OPS_E="${MEASURE_OPS}" \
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
    SPLINTERDB_CACHE_USE_STATS=0 \
    LIMIT="${LIMIT}" \
    CPU_SET="${CPU_SET}" \
    NUMA_NODE="${NUMA_NODE}" \
    COOLDOWN_SEC="${COOLDOWN_SEC}" \
    RUN_RETRIES="${RUN_RETRIES}" \
    RETRY_DELAY_SEC="${RETRY_DELAY_SEC}" \
    RUN_LOG_OUT_DIR="${RUN_ROOT}/run_logs" \
    IOSTAT_OUT_DIR="${RUN_ROOT}/iostat" \
    "${AUTHBEKV_RUNNER}" 2>&1 | tee -a "${DRIVER_LOG}"; then
  echo "AuthBKV evaluation failed; see ${DRIVER_LOG}" >&2
  exit 1
fi
read -r -a configured_workloads <<<"${RUN_WORKLOADS}"
require_ratio50_runtime_banner \
  "${DRIVER_LOG}" "AuthBKV" "$((1 + ${#configured_workloads[@]}))" \
  | tee -a "${DRIVER_LOG}"

echo "Done. Config: ${CONFIG_LOG}"
echo "Logs: ${RUN_ROOT}"
