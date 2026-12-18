#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"

AUTHBEKV_DIR="${AUTHBEKV_DIR:-${AUTHBEKV_DIR}}"
AUTHBEKV_RUNNER="${AUTHBEKV_RUNNER:-${AUTHBEKV_DIR}/authbekv.sh}"
EPC_LIMITER="${EPC_LIMITER:-${AUTHBEKV_DIR}/with_sgx_epc_limit.sh}"
AUTHBEKV_APP="${AUTHBEKV_APP:-${AUTHBEKV_RATIO50_MEASURED_APP}}"
AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH:-${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}}"
TWEEZER_BIN="${TWEEZER_BIN:-${TWEEZER_RATIO50_MEASURED_BIN}}"
LOAD_SPEC="${LOAD_SPEC:-${WORKLOAD_DIR}/load.spec}"
RESULT_PARENT="${RESULT_PARENT:-${SCRIPT_DIR}/results}"
SUITE_ROOT="${SUITE_ROOT:-${RESULT_PARENT}/crypto-load-authbekv-tweezer-$(date +%Y%m%d_%H%M%S)}"

REPETITIONS="${REPETITIONS:-5}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"
THREADS="${THREADS:-4}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"
EPC_LEAVE_GIB="${EPC_LEAVE_GIB:-0.25}"
MEMORY_MAX="${MEMORY_MAX:-1536M}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
EPC_RESERVE_CPU_NODE="${EPC_RESERVE_CPU_NODE:-1}"

AUTHBEKV_CACHE_MB="${AUTHBEKV_CACHE_MB:-${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}}"
AUTHBEKV_MEMTABLE_MB="${AUTHBEKV_MEMTABLE_MB:-${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}}"
AUTHBEKV_DISK_GB="${AUTHBEKV_DISK_GB:-20}"
AUTHBEKV_FANOUT="${AUTHBEKV_FANOUT:-5}"
AUTHBEKV_MAX_BRANCHES="${AUTHBEKV_MAX_BRANCHES:-16}"

SCONE_HEAP="${SCONE_HEAP:-${TWEEZER_SCONE_HEAP_DEFAULT}}"
SCONE_TCS="${SCONE_TCS:-${TWEEZER_SCONE_TCS_DEFAULT}}"
SCONE_QUEUES="${SCONE_QUEUES:-${TWEEZER_SCONE_QUEUES_DEFAULT}}"
SCONE_SLOTS="${SCONE_SLOTS:-${TWEEZER_SCONE_SLOTS_DEFAULT}}"
TWEEZER_UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE:-${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}}"
TWEEZER_UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE:-${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}}"
TWEEZER_BLOCK_CACHE_BYTES="${TWEEZER_BLOCK_CACHE_BYTES:-${TWEEZER_BLOCK_CACHE_BYTES_DEFAULT}}"
TWEEZER_WRITE_BUFFER_BYTES="${TWEEZER_WRITE_BUFFER_BYTES:-${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}}"
TWEEZER_WRITE_BUFFER_COUNT="${TWEEZER_WRITE_BUFFER_COUNT:-${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}}"
TWEEZER_TOTAL_MEMTABLE_BYTES="$((TWEEZER_WRITE_BUFFER_BYTES * TWEEZER_WRITE_BUFFER_COUNT))"
TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES="$((TWEEZER_TOTAL_MEMTABLE_BYTES + TWEEZER_BLOCK_CACHE_BYTES))"

PREFLIGHT_ONLY=0
RUN_TWEEZER="${RUN_TWEEZER:-1}"
for arg in "$@"; do
  case "$arg" in
    --authbekv-only) RUN_TWEEZER=0 ;;
    --preflight-only) PREFLIGHT_ONLY=1 ;;
    *) echo "Unknown argument: $arg" >&2; exit 2 ;;
  esac
done
if [[ "$RUN_TWEEZER" != 0 && "$RUN_TWEEZER" != 1 ]]; then
  echo "RUN_TWEEZER must be 0 or 1." >&2
  exit 2
fi
if (( EUID != 0 && PREFLIGHT_ONLY == 0 )); then
  echo "Run this script with sudo." >&2
  exit 2
fi
if ! [[ "${REPETITIONS}" =~ ^[1-9][0-9]*$ ]]; then
  echo "REPETITIONS must be a positive integer." >&2
  exit 2
fi
required_paths=("${AUTHBEKV_RUNNER}" "${EPC_LIMITER}" "${AUTHBEKV_APP}" "${AUTHBEKV_ENCLAVE_PATH}")
if (( RUN_TWEEZER == 1 )); then
  required_paths+=("${TWEEZER_BIN}" "${LOAD_SPEC}")
fi
for required in "${required_paths[@]}"; do
  if [[ ! -e "${required}" ]]; then
    echo "Missing required path: ${required}" >&2
    exit 1
  fi
done
if (( RUN_TWEEZER == 1 )); then
  require_tweezer_tmpfs
  if (( PREFLIGHT_ONLY == 0 )) && [[ ! -f "${TWEEZER_UNTRUSTED_MEMORY_FILE}" ]]; then
    fallocate -l "${TWEEZER_UNTRUSTED_MEMORY_SIZE}" "${TWEEZER_UNTRUSTED_MEMORY_FILE}"
  fi
fi
verify_ratio50_artifact "${AUTHBEKV_ENCLAVE_PATH}" "AuthBKV enclave"
if (( RUN_TWEEZER == 1 )); then
  verify_ratio50_artifact "${TWEEZER_BIN}" "TWEEZER"
fi
require_artifact_marker "${AUTHBEKV_ENCLAVE_PATH}" "${AUTHBEKV_MEASUREMENT_MARKER}" "crypto AuthBKV enclave"
if (( RUN_TWEEZER == 1 )); then
  require_artifact_marker "${TWEEZER_BIN}" "${TWEEZER_MEASUREMENT_MARKER}" "crypto TWEEZER"
  verify_tweezer_crypto_buildinfo "${TWEEZER_BIN}" measured "crypto TWEEZER"
  verify_scone_artifact "${TWEEZER_BIN}" "crypto TWEEZER"
fi
if (( AUTHBEKV_MEMTABLE_MB * AUTHBEKV_MEMTABLE_SLOTS != TOTAL_MEMTABLE_MIB_DEFAULT )); then
  echo "AuthBKV total memtable budget is not ${TOTAL_MEMTABLE_MIB_DEFAULT} MiB." >&2
  exit 1
fi
if (( AUTHBEKV_CACHE_MB != TOTAL_STORAGE_MEMORY_MIB_DEFAULT )); then
  echo "AuthBKV ClockCache must be ${TOTAL_STORAGE_MEMORY_MIB_DEFAULT} MiB." >&2
  exit 1
fi
if (( RUN_TWEEZER == 1 )); then
  if (( TWEEZER_TOTAL_MEMTABLE_BYTES != TOTAL_MEMTABLE_MIB_DEFAULT * 1024 * 1024 )); then
    echo "TWEEZER total memtable budget is not ${TOTAL_MEMTABLE_MIB_DEFAULT} MiB." >&2
    exit 1
  fi
  if (( TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES != TOTAL_STORAGE_MEMORY_MIB_DEFAULT * 1024 * 1024 )); then
    echo "TWEEZER memtables + block cache must total ${TOTAL_STORAGE_MEMORY_MIB_DEFAULT} MiB." >&2
    exit 1
  fi
fi
if (( PREFLIGHT_ONLY == 1 )); then
  echo "PREFLIGHT_OK crypto repetitions=${REPETITIONS} run_tweezer=${RUN_TWEEZER}"
  exit 0
fi
if [[ -e "${SUITE_ROOT}" ]]; then
  echo "Refusing to reuse existing result directory: ${SUITE_ROOT}" >&2
  exit 1
fi

mkdir -p "${SUITE_ROOT}"
THROUGHPUT_TSV="${SUITE_ROOT}/load-throughput.tsv"
THROUGHPUT_SUMMARY_TSV="${SUITE_ROOT}/load-throughput-summary.tsv"
printf 'system\trepetition\tthroughput_ktps\tsource_log\n' >"${THROUGHPUT_TSV}"

extract_authbekv_load_throughput() {
  awk -F= '/Throughput[[:space:]]*=/ { value=$NF } END { gsub(/[[:space:]]/, "", value); if (value == "") exit 1; print value }' "$1"
}

extract_tweezer_load_throughput() {
  awk '$1 == "rocksdb" && $2 ~ /load[.]spec$/ { value=$4 } END { if (value == "") exit 1; print value }' "$1"
}

summarize_throughput() {
  awk -F '\t' -v expected="${REPETITIONS}" '
    BEGIN { OFS="\t" }
    NR > 1 {
      n[$1]++
      sum[$1]+=$3
      sumsq[$1]+=$3*$3
    }
    END {
      print "system", "repetitions", "mean_ktps", "sample_sd_ktps"
      for (sys in n) {
        if (n[sys] != expected) {
          printf "Expected %d successful repetitions for %s, got %d\n", expected, sys, n[sys] > "/dev/stderr"
          failed=1
        }
        mean=sum[sys]/n[sys]
        sd=(n[sys] > 1 ? sqrt((sumsq[sys]-sum[sys]*sum[sys]/n[sys])/(n[sys]-1)) : 0)
        print sys, n[sys], mean, sd
      }
      exit failed
    }
  ' "${THROUGHPUT_TSV}" >"${THROUGHPUT_SUMMARY_TSV}"
}

extract_summary() {
  local summary="${SUITE_ROOT}/measurement-summary.log"
  find "${SUITE_ROOT}" -mindepth 2 -maxdepth 2 -name driver.log -type f \
    -exec grep -H -E \
      'AES-GCM measurement enabled|aes_gcm_(read|write)|needledb_compaction_(summary|heap|clockcache)|needledb_load_io|enclave_transitions|tweezer_crypto |Load throughput|Throughput[[:space:]]*=|rocksdb .*load[.]spec' {} + \
    >"${summary}" 2>/dev/null || true
  echo "Extracted counters: ${summary}"
}

finish() {
  local status=$?
  extract_summary
  echo "Results: ${SUITE_ROOT}"
  exit "${status}"
}
trap finish EXIT

{
  date
  if (( RUN_TWEEZER == 1 )); then
    echo "execution_order=repetition_then_authbekv_then_tweezer"
    echo "systems=authbekv tweezer"
  else
    echo "execution_order=repetition_then_authbekv"
    echo "systems=authbekv"
  fi
  echo "repetitions=${REPETITIONS}"
  echo "record_count=${RECORD_COUNT}"
  echo "threads=${THREADS}"
  echo "field_length=${FIELD_LENGTH}"
  echo "field_count=${FIELD_COUNT}"
  echo "value_generator=${VALUE_GENERATOR_NAME}"
  echo "value_generator_target_ratio=${VALUE_GENERATOR_TARGET_RATIO}"
  echo "value_corpus_shared_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
  echo "value_corpus_instances=1"
  echo "authbekv_measurement_instrumentation=enabled"
  if (( RUN_TWEEZER == 1 )); then echo "tweezer_cycle_measurement_instrumentation=enabled"; fi
  echo "authbekv_app=${AUTHBEKV_APP}"
  echo "authbekv_enclave=${AUTHBEKV_ENCLAVE_PATH}"
  echo "authbekv_app_sha256=$(sha256sum "${AUTHBEKV_APP}" | awk '{print $1}')"
  echo "authbekv_enclave_sha256=$(sha256sum "${AUTHBEKV_ENCLAVE_PATH}" | awk '{print $1}')"
  if (( RUN_TWEEZER == 1 )); then
    echo "tweezer_binary=${TWEEZER_BIN}"
    echo "tweezer_binary_sha256=$(sha256sum "${TWEEZER_BIN}" | awk '{print $1}')"
  fi
  echo "physical_epc_leave_gib=${EPC_LEAVE_GIB}"
  echo "memory_max=${MEMORY_MAX}"
  echo "authbekv_enclave_heap_mib=${AUTHBEKV_TWEEZER_HEAP_MIB}"
  echo "authbekv_clockcache_mib=${AUTHBEKV_CACHE_MB}"
  echo "authbekv_memtable_mib=${AUTHBEKV_MEMTABLE_MB}"
  if (( RUN_TWEEZER == 1 )); then
    echo "tweezer_scone_heap=${SCONE_HEAP}"
    echo "tweezer_scone_tcs=${SCONE_TCS}"
    echo "tweezer_scone_queues=${SCONE_QUEUES}"
    echo "tweezer_scone_slots=${SCONE_SLOTS}"
    echo "tweezer_untrusted_memory_file=${TWEEZER_UNTRUSTED_MEMORY_FILE}"
    echo "tweezer_untrusted_memory_size=${TWEEZER_UNTRUSTED_MEMORY_SIZE}"
    echo "tweezer_block_cache_bytes=${TWEEZER_BLOCK_CACHE_BYTES}"
    echo "tweezer_write_buffer_size_bytes=${TWEEZER_WRITE_BUFFER_BYTES}"
    echo "tweezer_max_write_buffer_number=${TWEEZER_WRITE_BUFFER_COUNT}"
    echo "tweezer_total_memtable_bytes=${TWEEZER_TOTAL_MEMTABLE_BYTES}"
    echo "tweezer_total_memtable_and_block_cache_bytes=${TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES}"
    echo "tweezer_compression=kSnappyCompression"
    echo "tweezer_scone_version_selector=${SCONE_RUNTIME_VERSION_SELECTOR}"
    echo "tweezer_scone_runtime_expected=${SCONE_RUNTIME_VERSION_EXPECTED}"
  fi
} >"${SUITE_ROOT}/config.log"

echo "Crypto LOAD suite: ${SUITE_ROOT}"
print_value_generator_config

for run_index in $(seq 1 "${REPETITIONS}"); do
  rep="$(printf '%02d' "${run_index}")"

  auth_dir="${SUITE_ROOT}/authbekv-rep${rep}"
  mkdir -p "${auth_dir}/run_logs" "${auth_dir}/iostat"
  echo "RUN_BEGIN system=authbekv repetition=${run_index}/${REPETITIONS}"
  numactl --cpunodebind="${EPC_RESERVE_CPU_NODE}" \
    "${EPC_LIMITER}" --leave-gib "${EPC_LEAVE_GIB}" -- \
    numactl --cpunodebind="${NUMA_NODE}" --membind="${NUMA_NODE}" \
    env \
      EPC_LEAVE_GIB=0 \
      AUTHBEKV_SYSTEMD_USER=0 \
      AUTHBEKV_APP="${AUTHBEKV_APP}" \
      AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH}" \
      RECORD_COUNT="${RECORD_COUNT}" \
      THREADS="${THREADS}" \
      FIELD_LENGTH="${FIELD_LENGTH}" \
      FIELD_COUNT="${FIELD_COUNT}" \
      ZERO_PADDING="${ZERO_PADDING}" \
      SPLINTERDB_CACHE_SIZE_MB="${AUTHBEKV_CACHE_MB}" \
      SPLINTERDB_MEMTABLE_CAPACITY_MB="${AUTHBEKV_MEMTABLE_MB}" \
      SPLINTERDB_DISK_SIZE_GB="${AUTHBEKV_DISK_GB}" \
      SPLINTERDB_FANOUT="${AUTHBEKV_FANOUT}" \
      SPLINTERDB_MAX_BRANCHES_PER_NODE="${AUTHBEKV_MAX_BRANCHES}" \
      SPLINTERDB_CACHE_USE_STATS=0 \
      LIMIT="${MEMORY_MAX}" \
      CPU_SET="${CPU_SET}" \
      NUMA_NODE="${NUMA_NODE}" \
      RUN_RETRIES=3 \
      KEEP_DB_ON_EXIT=0 \
      RUN_LOG_OUT_DIR="${auth_dir}/run_logs" \
      IOSTAT_OUT_DIR="${auth_dir}/iostat" \
      "${AUTHBEKV_RUNNER}" --load-only --skip-warmup \
    2>&1 | tee "${auth_dir}/driver.log"
  require_ratio50_runtime_banner "${auth_dir}/driver.log" "crypto AuthBKV repetition ${run_index}"
  auth_throughput="$(extract_authbekv_load_throughput "${auth_dir}/driver.log")"
  printf 'authbekv\t%s\t%s\t%s\n' \
    "${run_index}" "${auth_throughput}" "${auth_dir}/driver.log" >>"${THROUGHPUT_TSV}"
  echo "RUN_END system=authbekv repetition=${run_index}/${REPETITIONS}"

  if (( RUN_TWEEZER == 1 )); then
    tweezer_dir="${SUITE_ROOT}/tweezer-rep${rep}"
    mkdir -p "${tweezer_dir}"
    echo "RUN_BEGIN system=tweezer repetition=${run_index}/${REPETITIONS}"
    sync
    echo 3 >/proc/sys/vm/drop_caches
    numactl --cpunodebind="${EPC_RESERVE_CPU_NODE}" \
      "${EPC_LIMITER}" --leave-gib "${EPC_LEAVE_GIB}" -- \
      systemd-run --scope \
        -p "AllowedCPUs=${CPU_SET}" \
        -p "AllowedMemoryNodes=${NUMA_NODE}" \
        -p "MemoryMax=${MEMORY_MAX}" \
        -p MemorySwapMax=0 \
        env \
          SCONE_HEAP="${SCONE_HEAP}" \
          SCONE_TCS="${SCONE_TCS}" \
          SCONE_QUEUES="${SCONE_QUEUES}" \
          SCONE_SLOTS="${SCONE_SLOTS}" \
          SCONE_VERSION="${SCONE_RUNTIME_VERSION_SELECTOR}" \
        taskset --cpu-list "${CPU_SET}" \
        numactl --membind="${NUMA_NODE}" \
        "${TWEEZER_BIN}" \
          -db rocksdb \
          -threads "${THREADS}" \
          -L "${LOAD_SPEC}" \
          -w fieldlength "${FIELD_LENGTH}" \
          -w fieldcount "${FIELD_COUNT}" \
          -w zeropadding "${ZERO_PADDING}" \
          -w recordcount "${RECORD_COUNT}" \
          -p rocksdb.database_filename "${tweezer_dir}/tweezer.db" \
          -p rocksdb.options.write_buffer_size "${TWEEZER_WRITE_BUFFER_BYTES}" \
          -p rocksdb.options.max_write_buffer_number "${TWEEZER_WRITE_BUFFER_COUNT}" \
          -p rocksdb.options.min_write_buffer_number_to_merge 1 \
          -p rocksdb.options.compression kSnappyCompression \
          -p rocksdb.options.block_based_table_factory \
            "{block_cache=${TWEEZER_BLOCK_CACHE_BYTES};}" \
      2>&1 | tee "${tweezer_dir}/driver.log"
    require_ratio50_runtime_banner "${tweezer_dir}/driver.log" "crypto TWEEZER repetition ${run_index}"
    require_rocksdb_runtime_config \
      "${tweezer_dir}/driver.log" \
      "${TWEEZER_BLOCK_CACHE_BYTES}" \
      "${TWEEZER_WRITE_BUFFER_BYTES}" \
      "${TWEEZER_WRITE_BUFFER_COUNT}" \
      1 \
      "crypto TWEEZER repetition ${run_index}"
    require_scone_runtime_version "${tweezer_dir}/driver.log" "crypto TWEEZER repetition ${run_index}"
    tweezer_throughput="$(extract_tweezer_load_throughput "${tweezer_dir}/driver.log")"
    printf 'tweezer\t%s\t%s\t%s\n' \
      "${run_index}" "${tweezer_throughput}" "${tweezer_dir}/driver.log" >>"${THROUGHPUT_TSV}"
    echo "RUN_END system=tweezer repetition=${run_index}/${REPETITIONS}"
  fi
done

summarize_throughput
systems=(authbekv)
if (( RUN_TWEEZER == 1 )); then systems+=(tweezer); fi
python3 "${SCRIPT_DIR}/summarize_crypto_load.py" \
  "${SUITE_ROOT}" \
  --expected "${REPETITIONS}" \
  --systems "${systems[@]}" \
  --raw "${SUITE_ROOT}/crypto-counters.tsv" \
  --summary "${SUITE_ROOT}/crypto-counters-summary.tsv"
echo "RUN_COMPLETE authbekv=${REPETITIONS} tweezer=$((RUN_TWEEZER * REPETITIONS))"
echo "Mean and sample standard deviation: ${THROUGHPUT_SUMMARY_TSV}"
