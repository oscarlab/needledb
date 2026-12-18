#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"
AUTHBEKV_SCRIPT="${AUTHBEKV_SCRIPT:-${SCRIPT_DIR}/run_authbekv.sh}"
SPLINTERDB_SCRIPT="${SPLINTERDB_SCRIPT:-${SCRIPT_DIR}/run_splinterdb.sh}"
ROCKSDB_SCRIPT="${ROCKSDB_SCRIPT:-${SCRIPT_DIR}/run_rocksdb.sh}"
TWEEZER_SCRIPT="${TWEEZER_SCRIPT:-${SCRIPT_DIR}/run_tweezer.sh}"
SUMMARIZER="${SUMMARIZER:-${SCRIPT_DIR}/summarize_four_systems.py}"

MEMTABLE_PROFILE="${MEMTABLE_PROFILE:-aligned96}"
case "${MEMTABLE_PROFILE}" in
  aligned96)
    FOUR_SYSTEM_SPLINTER_MEMTABLE_CAPACITY_MIB="${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}"
    FOUR_SYSTEM_ROCKSDB_WRITE_BUFFER_SIZE_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}"
    FOUR_SYSTEM_ROCKSDB_MAX_WRITE_BUFFER_NUMBER="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}"
    ;;
  aligned24)
    FOUR_SYSTEM_SPLINTER_MEMTABLE_CAPACITY_MIB=6
    FOUR_SYSTEM_ROCKSDB_WRITE_BUFFER_SIZE_BYTES=$((12 * 1024 * 1024))
    FOUR_SYSTEM_ROCKSDB_MAX_WRITE_BUFFER_NUMBER=2
    ;;
  *)
    echo "MEMTABLE_PROFILE must be aligned96 or aligned24; got ${MEMTABLE_PROFILE}." >&2
    exit 2
    ;;
esac

FOUR_SYSTEM_SPLINTER_TOTAL_MEMTABLE_MIB="$((FOUR_SYSTEM_SPLINTER_MEMTABLE_CAPACITY_MIB * AUTHBEKV_MEMTABLE_SLOTS))"
FOUR_SYSTEM_ROCKSDB_TOTAL_MEMTABLE_BYTES="$((FOUR_SYSTEM_ROCKSDB_WRITE_BUFFER_SIZE_BYTES * FOUR_SYSTEM_ROCKSDB_MAX_WRITE_BUFFER_NUMBER))"
if (( FOUR_SYSTEM_ROCKSDB_TOTAL_MEMTABLE_BYTES % (1024 * 1024) != 0 )); then
  echo "RocksDB/TWEEZER total memtable budget must be an integer number of MiB." >&2
  exit 2
fi
FOUR_SYSTEM_ROCKSDB_TOTAL_MEMTABLE_MIB="$((FOUR_SYSTEM_ROCKSDB_TOTAL_MEMTABLE_BYTES / 1024 / 1024))"
if (( FOUR_SYSTEM_SPLINTER_TOTAL_MEMTABLE_MIB != FOUR_SYSTEM_ROCKSDB_TOTAL_MEMTABLE_MIB )); then
  echo "Four-system memtable budgets differ: AuthBKV/SplinterDB=${FOUR_SYSTEM_SPLINTER_TOTAL_MEMTABLE_MIB} MiB, RocksDB/TWEEZER=${FOUR_SYSTEM_ROCKSDB_TOTAL_MEMTABLE_MIB} MiB." >&2
  exit 2
fi
FOUR_SYSTEM_TOTAL_MEMTABLE_MIB="${FOUR_SYSTEM_SPLINTER_TOTAL_MEMTABLE_MIB}"
FOUR_SYSTEM_BLOCK_CACHE_MIB="$((TOTAL_STORAGE_MEMORY_MIB_DEFAULT - FOUR_SYSTEM_TOTAL_MEMTABLE_MIB))"
if (( FOUR_SYSTEM_BLOCK_CACHE_MIB <= 0 )); then
  echo "Four-system block cache must be positive; got ${FOUR_SYSTEM_BLOCK_CACHE_MIB} MiB." >&2
  exit 2
fi
FOUR_SYSTEM_BLOCK_CACHE_BYTES="$((FOUR_SYSTEM_BLOCK_CACHE_MIB * 1024 * 1024))"

REPEATS="${REPEATS:-5}"
# The paper's sizes; smaller values give a quick functional check.
RECORD_COUNT="${RECORD_COUNT:-4000000}"
WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
SUITE_ID="${SUITE_ID:-four-systems-ratio50-memtable${FOUR_SYSTEM_TOTAL_MEMTABLE_MIB}-cache${FOUR_SYSTEM_BLOCK_CACHE_MIB}-total${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}-$(date +%Y%m%d_%H%M%S)}"
RESULT_ROOT="${RESULT_ROOT:-${SCRIPT_DIR}/results}"
SUITE_ROOT="${RESULT_ROOT}/${SUITE_ID}"
SUITE_LOG="${SUITE_ROOT}/suite.log"
CONFIG_LOG="${SUITE_ROOT}/config.log"

if (( EUID != 0 )); then
  echo "Requesting sudo once for systemd scopes and EPC reservation." >&2
  exec sudo env \
    REPEATS="${REPEATS}" \
    RECORD_COUNT="${RECORD_COUNT}" \
    WARMUP_OPS="${WARMUP_OPS}" \
    MEASURE_OPS="${MEASURE_OPS}" \
    MEMTABLE_PROFILE="${MEMTABLE_PROFILE}" \
    SUITE_ID="${SUITE_ID}" \
    RESULT_ROOT="${RESULT_ROOT}" \
    AUTHBEKV_SCRIPT="${AUTHBEKV_SCRIPT}" \
    SPLINTERDB_SCRIPT="${SPLINTERDB_SCRIPT}" \
    ROCKSDB_SCRIPT="${ROCKSDB_SCRIPT}" \
    TWEEZER_SCRIPT="${TWEEZER_SCRIPT}" \
    SUMMARIZER="${SUMMARIZER}" \
    "$0" "$@"
fi
if ! [[ "${REPEATS}" =~ ^[1-9][0-9]*$ ]]; then
  echo "REPEATS must be a positive integer." >&2
  exit 2
fi
for count in "${RECORD_COUNT}" "${WARMUP_OPS}" "${MEASURE_OPS}"; do
  if ! [[ "${count}" =~ ^[1-9][0-9]*$ ]]; then
    echo "RECORD_COUNT, WARMUP_OPS and MEASURE_OPS must be positive integers." >&2
    exit 2
  fi
done
for script in "${AUTHBEKV_SCRIPT}" "${SPLINTERDB_SCRIPT}" "${ROCKSDB_SCRIPT}" "${TWEEZER_SCRIPT}" "${SUMMARIZER}"; do
  if [[ ! -x "${script}" ]]; then
    echo "Missing executable evaluation script: ${script}" >&2
    exit 1
  fi
done
verify_ratio50_artifact "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" "AuthBKV enclave"
verify_ratio50_artifact "${SPLINTERDB_RATIO50_BIN}" "SplinterDB"
verify_ratio50_artifact "${ROCKSDB_RATIO50_BIN}" "RocksDB"
verify_ratio50_artifact "${TWEEZER_RATIO50_BIN}" "TWEEZER"
reject_artifact_marker "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" "${AUTHBEKV_MEASUREMENT_MARKER}" "AuthBKV performance enclave"
reject_artifact_marker "${TWEEZER_RATIO50_BIN}" "${TWEEZER_MEASUREMENT_MARKER}" "TWEEZER performance binary"
reject_artifact_marker "${TWEEZER_RATIO50_BIN}" "${TWEEZER_COUNTER_MARKER}" "TWEEZER performance counters"
verify_tweezer_crypto_buildinfo \
  "${TWEEZER_RATIO50_BIN}" performance "TWEEZER performance binary" \
  "${TWEEZER_RATIO50_DB_BENCH}"
if [[ ! -x "${TWEEZER_RATIO50_DB_BENCH}" ]]; then
  echo "Missing matching TWEEZER db_bench: ${TWEEZER_RATIO50_DB_BENCH}" >&2
  exit 1
fi
if [[ -e "${SUITE_ROOT}" ]]; then
  echo "Refusing to reuse existing suite directory: ${SUITE_ROOT}" >&2
  exit 1
fi

mkdir -p "${SUITE_ROOT}"
{
  date
  echo "suite_id=${SUITE_ID}"
  echo "memtable_profile=${MEMTABLE_PROFILE}"
  echo "repeats_per_system=${REPEATS}"
  echo "execution_order=balanced_rotation_by_repetition"
  echo "execution_order_base=authbekv,splinterdb,rocksdb,tweezer"
  echo "record_count=${RECORD_COUNT}"
  echo "warmup_ops=${WARMUP_OPS}"
  echo "measure_ops=${MEASURE_OPS}"
  echo "workloads=A,B,C,D,E,F"
  echo "threads=4"
  echo "key_bytes=24"
  echo "value_bytes=1024"
  echo "value_corpus_shared_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
  echo "value_corpus_instances=1"
  echo "value_corpus_generator=${VALUE_GENERATOR_NAME}"
  echo "value_corpus_seed=${VALUE_GENERATOR_SEED}"
  echo "value_corpus_piece_bytes=${VALUE_GENERATOR_PIECE_BYTES}"
  echo "value_corpus_random_bytes_per_piece=${VALUE_GENERATOR_RANDOM_BYTES_PER_PIECE}"
  echo "splinterdb_and_authbekv_clockcache_mib=${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}"
  echo "splinterdb_and_authbekv_memtable_capacity_mib=${FOUR_SYSTEM_SPLINTER_MEMTABLE_CAPACITY_MIB}"
  echo "splinterdb_memtable_slots=4"
  echo "all_systems_total_logical_memtable_mib=${FOUR_SYSTEM_TOTAL_MEMTABLE_MIB}"
  echo "rocksdb_and_tweezer_write_buffer_size_bytes=${FOUR_SYSTEM_ROCKSDB_WRITE_BUFFER_SIZE_BYTES}"
  echo "rocksdb_and_tweezer_max_write_buffer_number=${FOUR_SYSTEM_ROCKSDB_MAX_WRITE_BUFFER_NUMBER}"
  echo "rocksdb_block_cache_mib=${FOUR_SYSTEM_BLOCK_CACHE_MIB}"
  echo "tweezer_block_cache_mib=${FOUR_SYSTEM_BLOCK_CACHE_MIB}"
  echo "all_systems_configured_storage_memory_mib=${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}"
  echo "native_memory_max_mib=1792"
  echo "enclave_memory_max_mib=1536"
  echo "enclave_physical_epc_mib=256"
  echo "authbekv_heap_mib=${AUTHBEKV_TWEEZER_HEAP_MIB}"
  echo "tweezer_scone_heap_mib=356"
  echo "rocksdb_version=6.14.5"
  echo "tweezer_rocksdb_base_version=6.14.5"
  echo "compression=Snappy for RocksDB and TWEEZER"
  echo "authbekv_measurement_instrumentation=disabled"
  echo "tweezer_cycle_measurement_instrumentation=disabled"
  echo "tweezer_crypto=enabled"
  echo "post_load_compactall=rocksdb_and_tweezer"
  echo "rocksdb_and_tweezer_compactall_compression=snappy"
  echo "authbekv_app_sha256=$(sha256sum "${AUTHBEKV_RATIO50_TWEEZER_APP}" | awk '{print $1}')"
  echo "authbekv_enclave_sha256=$(sha256sum "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" | awk '{print $1}')"
  echo "splinterdb_ycsb_sha256=$(sha256sum "${SPLINTERDB_RATIO50_BIN}" | awk '{print $1}')"
  echo "rocksdb_ycsb_sha256=$(sha256sum "${ROCKSDB_RATIO50_BIN}" | awk '{print $1}')"
  echo "tweezer_ycsb_sha256=$(sha256sum "${TWEEZER_RATIO50_BIN}" | awk '{print $1}')"
  echo "tweezer_db_bench_sha256=$(sha256sum "${TWEEZER_RATIO50_DB_BENCH}" | awk '{print $1}')"
} >"${CONFIG_LOG}"

echo "Four-system comparison suite: ${SUITE_ROOT}" | tee "${SUITE_LOG}"
print_value_generator_config | tee -a "${SUITE_LOG}"

systems=(authbekv splinterdb rocksdb tweezer)
system_count="${#systems[@]}"
for run_idx in $(seq 1 "${REPEATS}"); do
  rep="$(printf '%02d' "${run_idx}")"
  rotation=$(((run_idx - 1) % system_count))
  run_order=()
  for ((order_idx = 0; order_idx < system_count; order_idx++)); do
    run_order+=("${systems[$(((rotation + order_idx) % system_count))]}")
  done
  echo "REPETITION_BEGIN index=${run_idx}/${REPEATS}" | tee -a "${SUITE_LOG}"
  echo "REPETITION_ORDER index=${run_idx} systems=${run_order[*]}" | tee -a "${SUITE_LOG}"

  for system in "${run_order[@]}"; do
    system_env=()
    case "${system}" in
      authbekv)
        script="${AUTHBEKV_SCRIPT}"
        memory_limit=1536M
        system_env=(
          "AUTHBEKV_APP=${AUTHBEKV_RATIO50_TWEEZER_APP}"
          "AUTHBEKV_ENCLAVE_PATH=${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}"
        )
        ;;
      splinterdb)
        script="${SPLINTERDB_SCRIPT}"
        memory_limit=1792M
        system_env=("YCSB_BIN=${SPLINTERDB_RATIO50_BIN}")
        ;;
      rocksdb)
        script="${ROCKSDB_SCRIPT}"
        memory_limit=1792M
        system_env=("YCSB_BIN=${ROCKSDB_RATIO50_BIN}")
        ;;
      tweezer)
        script="${TWEEZER_SCRIPT}"
        memory_limit=1536M
        system_env=(
          "TWEEZER_BIN=${TWEEZER_RATIO50_BIN}"
          "TWEEZER_DB_BENCH=${TWEEZER_RATIO50_DB_BENCH}"
        )
        ;;
    esac

    echo "RUN_BEGIN system=${system} repetition=${run_idx}/${REPEATS}" | tee -a "${SUITE_LOG}"
    if ! env \
      "${system_env[@]}" \
      REPEATS=1 \
      RUN_ID="${system}-rep${rep}" \
      RESULT_ROOT="${SUITE_ROOT}" \
      RECORD_COUNT="${RECORD_COUNT}" \
      WARMUP_OPS="${WARMUP_OPS}" \
      MEASURE_OPS="${MEASURE_OPS}" \
      WARMUP_OPS_E="${WARMUP_OPS}" \
      MEASURE_OPS_E="${MEASURE_OPS}" \
      RUN_WORKLOADS="workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec" \
      THREADS=4 \
      FIELD_LENGTH=1024 \
      FIELD_COUNT=1 \
      ZERO_PADDING=20 \
      EXPECTED_TOTAL_MEMTABLE_MIB="${FOUR_SYSTEM_TOTAL_MEMTABLE_MIB}" \
      EXPECTED_TOTAL_STORAGE_MEMORY_MIB="${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}" \
      SPLINTERDB_CACHE_SIZE_MB="${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}" \
      SPLINTERDB_MEMTABLE_CAPACITY_MB="${FOUR_SYSTEM_SPLINTER_MEMTABLE_CAPACITY_MIB}" \
      SPLINTERDB_CLOCKCACHE_BUDGET_BYTES="$((TOTAL_STORAGE_MEMORY_MIB_DEFAULT * 1024 * 1024))" \
      ROCKSDB_WRITE_BUFFER_SIZE_BYTES="${FOUR_SYSTEM_ROCKSDB_WRITE_BUFFER_SIZE_BYTES}" \
      ROCKSDB_MAX_WRITE_BUFFER_NUMBER="${FOUR_SYSTEM_ROCKSDB_MAX_WRITE_BUFFER_NUMBER}" \
      ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE="${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE_DEFAULT}" \
      ROCKSDB_BLOCK_CACHE_BYTES="${FOUR_SYSTEM_BLOCK_CACHE_BYTES}" \
      TWEEZER_BLOCK_CACHE="${FOUR_SYSTEM_BLOCK_CACHE_BYTES}" \
      LIMIT="${memory_limit}" \
      "${script}" 2>&1 | tee -a "${SUITE_LOG}"; then
      echo "RUN_FAILED system=${system} repetition=${run_idx}/${REPEATS}" | tee -a "${SUITE_LOG}" >&2
      exit 1
    fi
    echo "RUN_END system=${system} repetition=${run_idx}/${REPEATS}" | tee -a "${SUITE_LOG}"
  done

  echo "REPETITION_END index=${run_idx}/${REPEATS}" | tee -a "${SUITE_LOG}"
done

python3 "${SUMMARIZER}" "${SUITE_ROOT}" \
  -o "${SUITE_ROOT}/throughput.tsv" \
  --summary "${SUITE_ROOT}/throughput-summary.tsv" \
  --expected-repetitions "${REPEATS}"
echo "Suite complete: ${SUITE_ROOT}" | tee -a "${SUITE_LOG}"
echo "Config: ${CONFIG_LOG}" | tee -a "${SUITE_LOG}"
echo "Measured throughput: ${SUITE_ROOT}/throughput.tsv" | tee -a "${SUITE_LOG}"
echo "Mean and sample standard deviation: ${SUITE_ROOT}/throughput-summary.tsv" | tee -a "${SUITE_LOG}"
