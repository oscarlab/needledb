#!/usr/bin/env bash

set -euo pipefail
# Commands run under the EPC reservation can write files as nobody:nogroup.
# Group-write permission keeps the results usable by members of nogroup.
umask 0002

SCRIPT_PATH="$(readlink -f "${BASH_SOURCE[0]}")"
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"
AUTHBEKV_DIR="${AUTHBEKV_DIR:-${AUTHBEKV_DIR}}"
AUTHBEKV_APP="${AUTHBEKV_APP:-${AUTHBEKV_RATIO50_TWEEZER_APP}}"
AUTHBEKV_ENCLAVE="${AUTHBEKV_ENCLAVE:-${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}}"
AUTHBEKV_CONFIG="${AUTHBEKV_CONFIG:-${AUTHBEKV_DIR}/Enclave/Enclave.tweezer.config.xml}"
EPC_LIMITER="${EPC_LIMITER:-${AUTHBEKV_DIR}/with_sgx_epc_limit.sh}"
AUTHBEKV_EXPECTED_APP_SHA256="${AUTHBEKV_EXPECTED_APP_SHA256:-}"
AUTHBEKV_EXPECTED_ENCLAVE_SHA256="${AUTHBEKV_EXPECTED_ENCLAVE_SHA256:-}"

# The performance artifact is TWEEZER with encryption and authentication
# enabled and its per-operation cycle probes compiled out.
TWEEZER_BIN="${TWEEZER_BIN:-${TWEEZER_RATIO50_BIN}}"
TWEEZER_DB_BENCH="${TWEEZER_DB_BENCH:-${TWEEZER_RATIO50_DB_BENCH}}"
TWEEZER_EXPECTED_BIN_SHA256="${TWEEZER_EXPECTED_BIN_SHA256:-}"
TWEEZER_EXPECTED_DB_BENCH_SHA256="${TWEEZER_EXPECTED_DB_BENCH_SHA256:-}"
WORKLOAD_DIR="${WORKLOAD_DIR:-${WORKLOAD_DIR}}"

RESULT_PARENT="${RESULT_PARENT:-${ARTIFACT_ROOT}/thread-scaling/results}"
SUITE_ID="${SUITE_ID:-thread-scaling-authbekv-tweezer-$(date +%Y%m%d_%H%M%S)}"
SUITE_ROOT="${SUITE_ROOT:-${RESULT_PARENT}/${SUITE_ID}}"
SUITE_LOG="${SUITE_ROOT}/suite.log"
CONFIG_LOG="${SUITE_ROOT}/config.log"
THROUGHPUT_TSV="${SUITE_ROOT}/throughput.tsv"
SUMMARY_TSV="${SUITE_ROOT}/throughput-summary.tsv"
LOAD_TSV="${SUITE_ROOT}/load-throughput.tsv"

REPETITIONS="${REPETITIONS:-5}"
THREAD_COUNTS="${THREAD_COUNTS:-1 2 4 8 16}"
LOAD_THREADS="${LOAD_THREADS:-4}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"
WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"

AUTHBEKV_CACHE_MB="${AUTHBEKV_CACHE_MB:-${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}}"
AUTHBEKV_MEMTABLE_MB="${AUTHBEKV_MEMTABLE_MB:-${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}}"
AUTHBEKV_DISK_GB="${AUTHBEKV_DISK_GB:-20}"
AUTHBEKV_FANOUT="${AUTHBEKV_FANOUT:-5}"
AUTHBEKV_MAX_BRANCHES="${AUTHBEKV_MAX_BRANCHES:-16}"
AUTHBEKV_EXPECTED_HEAP_HEX="${AUTHBEKV_EXPECTED_HEAP_HEX:-${AUTHBEKV_TWEEZER_HEAP_HEX}}"
AUTHBEKV_REQUIRED_TCS="${AUTHBEKV_REQUIRED_TCS:-${AUTHBEKV_TWEEZER_TCS}}"

SCONE_HEAP="${SCONE_HEAP:-${TWEEZER_SCONE_HEAP_DEFAULT}}"
SCONE_TCS="${SCONE_TCS:-${TWEEZER_SCONE_TCS_DEFAULT}}"
SCONE_QUEUES="${SCONE_QUEUES:-${TWEEZER_SCONE_QUEUES_DEFAULT}}"
SCONE_SLOTS="${SCONE_SLOTS:-${TWEEZER_SCONE_SLOTS_DEFAULT}}"
TWEEZER_BLOCK_CACHE_BYTES="${TWEEZER_BLOCK_CACHE_BYTES:-${TWEEZER_BLOCK_CACHE_BYTES_DEFAULT}}"
TWEEZER_WRITE_BUFFER_BYTES="${TWEEZER_WRITE_BUFFER_BYTES:-${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}}"
TWEEZER_WRITE_BUFFER_COUNT="${TWEEZER_WRITE_BUFFER_COUNT:-${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}}"
TWEEZER_TOTAL_MEMTABLE_BYTES="$((TWEEZER_WRITE_BUFFER_BYTES * TWEEZER_WRITE_BUFFER_COUNT))"
TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES="$((TWEEZER_TOTAL_MEMTABLE_BYTES + TWEEZER_BLOCK_CACHE_BYTES))"
TWEEZER_UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE:-${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}}"
TWEEZER_UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE:-${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}}"

EPC_LEAVE_GIB="${EPC_LEAVE_GIB:-0.25}"
MEMORY_MAX="${MEMORY_MAX:-1536M}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
EPC_RESERVE_CPU_NODE="${EPC_RESERVE_CPU_NODE:-1}"

AUTH_DB_LINK="${AUTHBEKV_DIR}/authbekv.db"
AUTH_STALE_SNAPSHOT="${AUTHBEKV_DIR}/authbekv.db.after_load"
AUTH_DB="${SUITE_ROOT}/databases/authbekv.db.after_load"
TWEEZER_DB="${SUITE_ROOT}/databases/tweezer.db.after_load"

PREFLIGHT_ONLY=0
INSIDE_EPC_LIMIT=0
RUN_TWEEZER="${RUN_TWEEZER:-1}"
for arg in "$@"; do
  case "${arg}" in
    --preflight-only) PREFLIGHT_ONLY=1 ;;
    --authbekv-only) RUN_TWEEZER=0 ;;
    --inside-epc-limit) INSIDE_EPC_LIMIT=1 ;;
    *)
      echo "Unknown argument: ${arg}" >&2
      exit 2
      ;;
  esac
done

if [[ "${RUN_TWEEZER}" != 0 && "${RUN_TWEEZER}" != 1 ]]; then
  echo "RUN_TWEEZER must be 0 or 1: ${RUN_TWEEZER}" >&2
  exit 2
fi
# Preserve system selection when the EPC wrapper re-executes this script.
export RUN_TWEEZER

require_positive_integer() {
  local name="$1"
  local value="$2"
  if ! [[ "${value}" =~ ^[1-9][0-9]*$ ]]; then
    echo "${name} must be a positive integer: ${value}" >&2
    exit 2
  fi
}

authbekv_config_value() {
  local tag="$1"
  sed -n "s:.*<${tag}>\([^<]*\)</${tag}>.*:\1:p" "${AUTHBEKV_CONFIG}" | tail -n 1
}

preflight() {
  local max_threads=0
  local thread_count
  local configured_tcs
  local heap_min
  local heap_max
  local actual_sha

  require_positive_integer REPETITIONS "${REPETITIONS}"
  require_positive_integer LOAD_THREADS "${LOAD_THREADS}"
  require_positive_integer RECORD_COUNT "${RECORD_COUNT}"
  require_positive_integer WARMUP_OPS "${WARMUP_OPS}"
  require_positive_integer MEASURE_OPS "${MEASURE_OPS}"
  if (( RUN_TWEEZER == 1 )); then
    require_positive_integer SCONE_TCS "${SCONE_TCS}"
    require_tweezer_tmpfs
  fi

  for thread_count in ${THREAD_COUNTS}; do
    require_positive_integer THREAD_COUNT "${thread_count}"
    if (( thread_count > max_threads )); then
      max_threads="${thread_count}"
    fi
  done
  if (( max_threads > 16 )); then
    echo "AuthBKV currently supports at most 16 YCSB workers; requested ${max_threads}." >&2
    exit 2
  fi
  if (( RUN_TWEEZER == 1 && SCONE_TCS < max_threads + 1 )); then
    echo "SCONE_TCS=${SCONE_TCS} is too small for ${max_threads} workers." >&2
    exit 2
  fi

  local required
  local required_paths=(
    "${AUTHBEKV_APP}"
    "${AUTHBEKV_ENCLAVE}"
    "${AUTHBEKV_CONFIG}"
    "${EPC_LIMITER}"
    "${WORKLOAD_DIR}/load.spec"
    "${WORKLOAD_DIR}/workloadc.spec"
  )
  if (( RUN_TWEEZER == 1 )); then
    required_paths+=("${TWEEZER_BIN}" "${TWEEZER_DB_BENCH}")
  fi
  for required in "${required_paths[@]}"; do
    if [[ ! -e "${required}" ]]; then
      echo "Missing required path: ${required}" >&2
      exit 1
    fi
  done

  configured_tcs="$(authbekv_config_value TCSNum)"
  heap_min="$(authbekv_config_value HeapMinSize)"
  heap_max="$(authbekv_config_value HeapMaxSize)"
  if ! [[ "${configured_tcs}" =~ ^[0-9]+$ ]] \
      || (( configured_tcs < AUTHBEKV_REQUIRED_TCS )); then
    echo "AuthBKV needs at least ${AUTHBEKV_REQUIRED_TCS} TCSs; config has ${configured_tcs:-none}." >&2
    exit 1
  fi
  if [[ "${heap_min}" != "${AUTHBEKV_EXPECTED_HEAP_HEX}" \
        || "${heap_max}" != "${AUTHBEKV_EXPECTED_HEAP_HEX}" ]]; then
    echo "Unexpected AuthBKV heap: min=${heap_min} max=${heap_max}; expected ${AUTHBEKV_EXPECTED_HEAP_HEX}." >&2
    exit 1
  fi

  actual_sha="$(sha256sum "${AUTHBEKV_APP}" | awk '{print $1}')"
  if [[ -n "${AUTHBEKV_EXPECTED_APP_SHA256}" \
        && "${actual_sha}" != "${AUTHBEKV_EXPECTED_APP_SHA256}" ]]; then
    echo "Unexpected AuthBKV app hash: ${actual_sha}" >&2
    echo "Expected: ${AUTHBEKV_EXPECTED_APP_SHA256}" >&2
    exit 1
  fi
  actual_sha="$(sha256sum "${AUTHBEKV_ENCLAVE}" | awk '{print $1}')"
  if [[ -n "${AUTHBEKV_EXPECTED_ENCLAVE_SHA256}" \
        && "${actual_sha}" != "${AUTHBEKV_EXPECTED_ENCLAVE_SHA256}" ]]; then
    echo "Unexpected AuthBKV enclave hash: ${actual_sha}" >&2
    echo "Expected: ${AUTHBEKV_EXPECTED_ENCLAVE_SHA256}" >&2
    exit 1
  fi
  if (( RUN_TWEEZER == 1 )); then
    actual_sha="$(sha256sum "${TWEEZER_BIN}" | awk '{print $1}')"
    if [[ -n "${TWEEZER_EXPECTED_BIN_SHA256}" \
          && "${actual_sha}" != "${TWEEZER_EXPECTED_BIN_SHA256}" ]]; then
      echo "Unexpected TWEEZER YCSB binary hash: ${actual_sha}" >&2
      echo "Expected: ${TWEEZER_EXPECTED_BIN_SHA256}" >&2
      exit 1
    fi
    actual_sha="$(sha256sum "${TWEEZER_DB_BENCH}" | awk '{print $1}')"
    if [[ -n "${TWEEZER_EXPECTED_DB_BENCH_SHA256}" \
          && "${actual_sha}" != "${TWEEZER_EXPECTED_DB_BENCH_SHA256}" ]]; then
      echo "Unexpected TWEEZER db_bench binary hash: ${actual_sha}" >&2
      echo "Expected: ${TWEEZER_EXPECTED_DB_BENCH_SHA256}" >&2
      exit 1
    fi
  fi

  if grep -a -q 'AES-GCM measurement enabled' "${AUTHBEKV_ENCLAVE}"; then
    echo "AuthBKV still contains NEEDLEDB_MEASUREMENT instrumentation; rebuild without it." >&2
    exit 1
  fi
  if (( RUN_TWEEZER == 1 )); then
    if grep -a -q 'tweezer_crypto hmac_sha3_384' "${TWEEZER_BIN}"; then
      echo "TWEEZER binary contains cycle-level crypto instrumentation; use the performance binary." >&2
      exit 1
    fi
    if grep -a -q "${TWEEZER_COUNTER_MARKER}" "${TWEEZER_BIN}"; then
      echo "TWEEZER performance binary contains measurement counters." >&2
      exit 1
    fi
    verify_tweezer_crypto_buildinfo \
      "${TWEEZER_BIN}" performance "thread-scaling TWEEZER" "${TWEEZER_DB_BENCH}"
    verify_scone_artifact "${TWEEZER_BIN}" "thread-scaling TWEEZER"
    verify_ratio50_artifact "${TWEEZER_BIN}" "thread-scaling TWEEZER"
  fi
  verify_ratio50_artifact "${AUTHBEKV_ENCLAVE}" "thread-scaling AuthBKV enclave"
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

  echo "PREFLIGHT_OK max_threads=${max_threads} authbekv_tcs=${configured_tcs} authbekv_measurement=disabled"
  if (( RUN_TWEEZER == 1 )); then
    echo "PREFLIGHT_OK systems=authbekv,tweezer scone_tcs=${SCONE_TCS} tweezer_cycle_measurement=disabled tweezer_crypto=enabled"
  else
    echo "PREFLIGHT_OK systems=authbekv"
  fi
  print_value_generator_config
}

write_config() {
  local auth_app_sha
  local auth_enclave_sha
  local tweezer_sha
  local tweezer_db_bench_sha

  auth_app_sha="$(sha256sum "${AUTHBEKV_APP}" | awk '{print $1}')"
  auth_enclave_sha="$(sha256sum "${AUTHBEKV_ENCLAVE}" | awk '{print $1}')"
  if (( RUN_TWEEZER == 1 )); then
    tweezer_sha="$(sha256sum "${TWEEZER_BIN}" | awk '{print $1}')"
    tweezer_db_bench_sha="$(sha256sum "${TWEEZER_DB_BENCH}" | awk '{print $1}')"
  fi

  {
    date
    echo "experiment=authbekv_tweezer_thread_scaling"
    if (( RUN_TWEEZER == 1 )); then
      echo "execution_order=repetition_then_ascending_threads_then_authbekv_then_tweezer"
      echo "systems=authbekv tweezer"
    else
      echo "execution_order=repetition_then_ascending_threads_then_authbekv"
      echo "systems=authbekv"
    fi
    echo "thread_counts=${THREAD_COUNTS}"
    echo "repetitions=${REPETITIONS}"
    echo "load_once_per_system=1"
    echo "load_threads=${LOAD_THREADS}"
    echo "record_count=${RECORD_COUNT}"
    echo "workload=workloadc.spec"
    echo "warmup_ops=${WARMUP_OPS}"
    echo "measured_ops=${MEASURE_OPS}"
    echo "warmup_and_measurement_same_process=1"
    echo "linux_page_cache_dropped_before_each_trial=1"
    echo "database_restored_between_read_only_trials=0"
    echo "field_length=${FIELD_LENGTH}"
    echo "field_count=${FIELD_COUNT}"
    echo "zero_padding=${ZERO_PADDING}"
    echo "value_generator=${VALUE_GENERATOR_NAME}"
    echo "value_generator_target_ratio=${VALUE_GENERATOR_TARGET_RATIO}"
    echo "value_corpus_shared_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
    echo "value_corpus_instances=1"
    echo "physical_epc_leave_gib=${EPC_LEAVE_GIB}"
    echo "epc_reserved_once_for_entire_suite=1"
    echo "memory_max=${MEMORY_MAX}"
    echo "cpu_set=${CPU_SET}"
    echo "numa_node=${NUMA_NODE}"
    echo "epc_reserve_cpu_node=${EPC_RESERVE_CPU_NODE}"
    echo "authbekv_app=${AUTHBEKV_APP}"
    echo "authbekv_app_sha256=${auth_app_sha}"
    echo "authbekv_enclave=${AUTHBEKV_ENCLAVE}"
    echo "authbekv_enclave_sha256=${auth_enclave_sha}"
    echo "authbekv_heap_hex=${AUTHBEKV_EXPECTED_HEAP_HEX}"
    echo "authbekv_tcs=$(authbekv_config_value TCSNum)"
    echo "authbekv_clockcache_mib=${AUTHBEKV_CACHE_MB}"
    echo "authbekv_memtable_capacity_mib=${AUTHBEKV_MEMTABLE_MB}"
    echo "authbekv_memtable_slots=${AUTHBEKV_MEMTABLE_SLOTS}"
    echo "authbekv_total_logical_memtable_mib=$((AUTHBEKV_MEMTABLE_MB * AUTHBEKV_MEMTABLE_SLOTS))"
    echo "authbekv_disk_capacity_gib=${AUTHBEKV_DISK_GB}"
    echo "authbekv_fanout=${AUTHBEKV_FANOUT}"
    echo "authbekv_max_branches_per_node=${AUTHBEKV_MAX_BRANCHES}"
    echo "authbekv_untrusted_workers=16 (compiled default)"
    echo "authbekv_measurement_instrumentation=disabled"
    if (( RUN_TWEEZER == 1 )); then
      echo "tweezer_binary=${TWEEZER_BIN}"
      echo "tweezer_binary_sha256=${tweezer_sha}"
      echo "tweezer_db_bench=${TWEEZER_DB_BENCH}"
      echo "tweezer_db_bench_sha256=${tweezer_db_bench_sha}"
      echo "tweezer_scone_heap=${SCONE_HEAP}"
      echo "tweezer_scone_tcs=${SCONE_TCS}"
      echo "tweezer_scone_queues=${SCONE_QUEUES}"
      echo "tweezer_scone_slots=${SCONE_SLOTS}"
      echo "tweezer_block_cache_bytes=${TWEEZER_BLOCK_CACHE_BYTES}"
      echo "tweezer_write_buffer_size_bytes=${TWEEZER_WRITE_BUFFER_BYTES}"
      echo "tweezer_max_write_buffer_number=${TWEEZER_WRITE_BUFFER_COUNT}"
      echo "tweezer_total_memtable_bytes=${TWEEZER_TOTAL_MEMTABLE_BYTES}"
      echo "tweezer_total_memtable_and_block_cache_bytes=${TWEEZER_TOTAL_MEMTABLE_AND_BLOCK_CACHE_BYTES}"
      echo "tweezer_min_write_buffer_number_to_merge=1"
      echo "tweezer_compression=kSnappyCompression"
      echo "tweezer_post_load_compactall=1"
      echo "tweezer_compactall_compression=snappy"
      echo "tweezer_crypto=enabled"
      echo "tweezer_cycle_measurement_instrumentation=disabled"
      echo "tweezer_scone_version_selector=${SCONE_RUNTIME_VERSION_SELECTOR}"
      echo "tweezer_scone_runtime_expected=${SCONE_RUNTIME_VERSION_EXPECTED}"
      echo "tweezer_database=${TWEEZER_DB}"
    fi
    echo "authbekv_database=${AUTH_DB}"
  } >"${CONFIG_LOG}"
}

drop_host_page_cache() {
  echo "Dropping Linux page cache"
  sync
  echo 3 >/proc/sys/vm/drop_caches
}

run_authbekv() {
  local log="$1"
  shift
  (
    cd "${AUTHBEKV_DIR}"
    systemd-run --scope \
      -p "AllowedCPUs=${CPU_SET}" \
      -p "AllowedMemoryNodes=${NUMA_NODE}" \
      -p "MemoryMax=${MEMORY_MAX}" \
      -p MemorySwapMax=0 \
      taskset --cpu-list "${CPU_SET}" \
      numactl --membind="${NUMA_NODE}" \
      env AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE}" \
      "${AUTHBEKV_APP}" "$@"
  ) 2>&1 | tee "${log}"
}

run_tweezer() {
  local log="$1"
  shift
  if ! systemd-run --scope \
    -p "AllowedCPUs=${CPU_SET}" \
    -p "AllowedMemoryNodes=${NUMA_NODE}" \
    -p "MemoryMax=${MEMORY_MAX}" \
    -p MemorySwapMax=0 \
    env \
      "SCONE_HEAP=${SCONE_HEAP}" \
      "SCONE_TCS=${SCONE_TCS}" \
      "SCONE_QUEUES=${SCONE_QUEUES}" \
      "SCONE_SLOTS=${SCONE_SLOTS}" \
      SCONE_VERSION="${SCONE_RUNTIME_VERSION_SELECTOR}" \
    taskset --cpu-list "${CPU_SET}" \
    numactl --membind="${NUMA_NODE}" \
    "$@" 2>&1 | tee "${log}"; then
    return 1
  fi
  require_scone_runtime_version "${log}" "thread-scaling TWEEZER invocation"
}

authbekv_common_args() {
  printf '%s\n' \
    -p splinterdb.use_stats 0 \
    -p splinterdb.cache_use_stats 0 \
    -p authbekv.enclave_cache_size_mb "${AUTHBEKV_CACHE_MB}" \
    -p splinterdb.disk_size_gb "${AUTHBEKV_DISK_GB}" \
    -p splinterdb.memtable_capacity "$((AUTHBEKV_MEMTABLE_MB * 1024 * 1024))" \
    -p splinterdb.max_branches_per_node "${AUTHBEKV_MAX_BRANCHES}" \
    -p splinterdb.fanout "${AUTHBEKV_FANOUT}"
}

tweezer_common_args() {
  printf '%s\n' \
    -p rocksdb.database_filename "${TWEEZER_DB}" \
    -p rocksdb.options.write_buffer_size "${TWEEZER_WRITE_BUFFER_BYTES}" \
    -p rocksdb.options.max_write_buffer_number "${TWEEZER_WRITE_BUFFER_COUNT}" \
    -p rocksdb.options.min_write_buffer_number_to_merge 1 \
    -p rocksdb.options.compression kSnappyCompression \
    -p rocksdb.options.block_based_table_factory \
       "{block_cache=${TWEEZER_BLOCK_CACHE_BYTES};}"
}

extract_authbekv_throughput() {
  local log="$1"
  awk '
    {
      line = $0
      sub(/^\[[^]]+\][[:space:]]*/, "", line)
    }
    line ~ /# Transaction throughput[[:space:]]*\(KTPS\)/ {
      in_transaction = 1
      next
    }
    in_transaction && line ~ /Throughput[[:space:]]*=/ {
      if (match(line, /=[[:space:]]*([-+0-9.eE]+)/, value)) {
        throughput = value[1]
      }
    }
    END {
      if (throughput == "") exit 1
      print throughput
    }
  ' "${log}"
}

extract_authbekv_load_throughput() {
  local log="$1"
  awk '
    {
      line = $0
      sub(/^\[[^]]+\][[:space:]]*/, "", line)
    }
    line ~ /# Load throughput[[:space:]]*\(KTPS\)/ {
      in_load = 1
      next
    }
    in_load && line ~ /Throughput[[:space:]]*=/ {
      if (match(line, /=[[:space:]]*([-+0-9.eE]+)/, value)) {
        throughput = value[1]
      }
    }
    END {
      if (throughput == "") exit 1
      print throughput
    }
  ' "${log}"
}

extract_tweezer_throughput() {
  local log="$1"
  awk '
    $1 == "rocksdb" && $2 ~ /workloadc[.]spec$/ { throughput = $NF }
    END {
      if (throughput == "") exit 1
      print throughput
    }
  ' "${log}"
}

extract_tweezer_load_throughput() {
  local log="$1"
  awk '
    $1 == "rocksdb" && $2 ~ /load[.]spec$/ { throughput = $NF }
    END {
      if (throughput == "") exit 1
      print throughput
    }
  ' "${log}"
}

check_trial_log() {
  local log="$1"
  if grep -aEq 'Assertion failed|std::bad_alloc|Segmentation fault|Illegal instruction|check corruption fail|Enclave test failed' "${log}"; then
    echo "Fatal marker found in ${log}" >&2
    return 1
  fi
}

summarize_throughput() {
  local unsorted="${SUMMARY_TSV}.unsorted"
  local thread_config_count
  thread_config_count="$(wc -w <<<"${THREAD_COUNTS}")"
  awk -F '\t' -v expected="${REPETITIONS}" \
      -v expected_groups="$(((1 + RUN_TWEEZER) * thread_config_count))" '
    BEGIN { OFS="\t" }
    NR > 1 {
      key=$1 SUBSEP $3
      system_name[key]=$1
      threads[key]=$3
      n[key]++
      sum[key]+=$4
      sumsq[key]+=$4*$4
    }
    END {
      for (key in n) {
        mean[key]=sum[key]/n[key]
        if (threads[key] == 1) baseline[system_name[key]]=mean[key]
      }
      for (key in n) {
        groups++
        if (n[key] != expected) {
          printf "Expected %d samples for %s/%s threads, got %d\n", expected, system_name[key], threads[key], n[key] > "/dev/stderr"
          failed=1
        }
        sd=(n[key] > 1 ? sqrt((sumsq[key]-sum[key]*sum[key]/n[key])/(n[key]-1)) : 0)
        speedup=mean[key]/baseline[system_name[key]]
        efficiency=100*speedup/threads[key]
        printf "%s\t%d\t%d\t%.8f\t%.8f\t%.8f\t%.4f\n", system_name[key], threads[key], n[key], mean[key], sd, speedup, efficiency
      }
      if (groups != expected_groups) {
        printf "Expected %d thread-scaling configurations, got %d\n", expected_groups, groups > "/dev/stderr"
        failed=1
      }
      exit failed
    }
  ' "${THROUGHPUT_TSV}" >"${unsorted}"
  {
    printf 'system\tthreads\trepetitions\tmean_ktps\tsample_sd_ktps\tspeedup_vs_1t\tscaling_efficiency_percent\n'
    sort -t $'\t' -k1,1 -k2,2n "${unsorted}"
  } >"${SUMMARY_TSV}"
  rm -f "${unsorted}"
}

cleanup_authbekv_link() {
  if [[ -L "${AUTH_DB_LINK}" ]]; then
    local target
    target="$(readlink "${AUTH_DB_LINK}" 2>/dev/null || true)"
    if [[ "${target}" == "${AUTH_DB}" ]]; then
      rm -f "${AUTH_DB_LINK}"
    fi
  fi
}

preflight
if (( PREFLIGHT_ONLY == 1 )); then
  exit 0
fi

if (( EUID != 0 )); then
  echo "Run this script once with sudo; EPC reservation, systemd scopes, and page-cache drops require root." >&2
  exit 2
fi

if (( INSIDE_EPC_LIMIT == 0 )); then
  if [[ -e "${SUITE_ROOT}" ]]; then
    echo "Refusing to reuse existing suite directory: ${SUITE_ROOT}" >&2
    exit 1
  fi
  if [[ -e "${AUTH_DB_LINK}" || -e "${AUTH_STALE_SNAPSHOT}" ]]; then
    echo "Refusing to overwrite existing AuthBKV database files in ${AUTHBEKV_DIR}." >&2
    exit 1
  fi

  mkdir -p "${SUITE_ROOT}/databases"
  write_config
  cp -p "${SCRIPT_PATH}" "${SUITE_ROOT}/run_thread_scaling_authbekv_tweezer.sh"
  printf 'system\trepetition\tthreads\tthroughput_ktps\tsource_log\n' >"${THROUGHPUT_TSV}"
  printf 'system\tthreads\tthroughput_ktps\tsource_log\n' >"${LOAD_TSV}"

  echo "Thread-scaling suite: ${SUITE_ROOT}"
  set +e
  numactl --cpunodebind="${EPC_RESERVE_CPU_NODE}" \
    "${EPC_LIMITER}" --leave-gib "${EPC_LEAVE_GIB}" -- \
    env \
      SUITE_ROOT="${SUITE_ROOT}" \
      SUITE_ID="${SUITE_ID}" \
      THREAD_SCALING_EPC_ACTIVE=1 \
    numactl --cpunodebind="${NUMA_NODE}" --membind="${NUMA_NODE}" \
      "${SCRIPT_PATH}" --inside-epc-limit \
    2>&1 | tee "${SUITE_LOG}"
  status=${PIPESTATUS[0]}
  set -e
  echo "Results: ${SUITE_ROOT}"
  exit "${status}"
fi

if [[ "${THREAD_SCALING_EPC_ACTIVE:-0}" != "1" \
      || "${NEEDLEDB_EPC_LIMIT_ACTIVE:-0}" != "1" ]]; then
  echo "Internal error: benchmark entered without the EPC reservation wrapper." >&2
  exit 1
fi

trap cleanup_authbekv_link EXIT

if [[ -e "${AUTH_DB_LINK}" || -e "${AUTH_STALE_SNAPSHOT}" ]]; then
  echo "Refusing to overwrite existing AuthBKV database files in ${AUTHBEKV_DIR}." >&2
  exit 1
fi
if [[ -e "${AUTH_DB}" ]] || { (( RUN_TWEEZER == 1 )) && [[ -e "${TWEEZER_DB}" ]]; }; then
  echo "Refusing to overwrite an existing post-load database in ${SUITE_ROOT}." >&2
  exit 1
fi

if (( RUN_TWEEZER == 1 )); then
  if [[ ! -d /app ]]; then
    echo "Missing /app tmpfs mount required by TWEEZER." >&2
    exit 1
  fi
  if [[ ! -f "${TWEEZER_UNTRUSTED_MEMORY_FILE}" ]]; then
    fallocate -l "${TWEEZER_UNTRUSTED_MEMORY_SIZE}" "${TWEEZER_UNTRUSTED_MEMORY_FILE}"
  fi
fi

ln -s "${AUTH_DB}" "${AUTH_DB_LINK}"

auth_load_log="${SUITE_ROOT}/authbekv-load.log"
mapfile -t auth_common < <(authbekv_common_args)
echo "LOAD_BEGIN system=authbekv records=${RECORD_COUNT} threads=${LOAD_THREADS}"
run_authbekv "${auth_load_log}" \
  --ycsb-test -db authbekv \
  -threads "${LOAD_THREADS}" \
  -L workloads/load.spec \
  -w fieldlength "${FIELD_LENGTH}" \
  -w fieldcount "${FIELD_COUNT}" \
  -w zeropadding "${ZERO_PADDING}" \
  -w recordcount "${RECORD_COUNT}" \
  "${auth_common[@]}"
check_trial_log "${auth_load_log}"
require_ratio50_runtime_banner "${auth_load_log}" "thread-scaling AuthBKV load"
auth_load_throughput="$(extract_authbekv_load_throughput "${auth_load_log}")"
printf 'authbekv\t%s\t%s\t%s\n' \
  "${LOAD_THREADS}" "${auth_load_throughput}" "${auth_load_log}" >>"${LOAD_TSV}"
if [[ ! -f "${AUTH_DB}" ]]; then
  echo "AuthBKV load did not create ${AUTH_DB}." >&2
  exit 1
fi
echo "LOAD_END system=authbekv throughput_ktps=${auth_load_throughput}"
du -h "${AUTH_DB}"

if (( RUN_TWEEZER == 1 )); then
  tweezer_load_log="${SUITE_ROOT}/tweezer-load.log"
  mapfile -t tweezer_common < <(tweezer_common_args)
  echo "LOAD_BEGIN system=tweezer records=${RECORD_COUNT} threads=${LOAD_THREADS}"
  run_tweezer "${tweezer_load_log}" \
    "${TWEEZER_BIN}" \
    -db rocksdb \
    -threads "${LOAD_THREADS}" \
    -L "${WORKLOAD_DIR}/load.spec" \
    -w fieldlength "${FIELD_LENGTH}" \
    -w fieldcount "${FIELD_COUNT}" \
    -w zeropadding "${ZERO_PADDING}" \
    -w recordcount "${RECORD_COUNT}" \
    "${tweezer_common[@]}"
  check_trial_log "${tweezer_load_log}"
  require_ratio50_runtime_banner "${tweezer_load_log}" "thread-scaling TWEEZER load"
  require_rocksdb_runtime_config \
    "${tweezer_load_log}" \
    "${TWEEZER_BLOCK_CACHE_BYTES}" \
    "${TWEEZER_WRITE_BUFFER_BYTES}" \
    "${TWEEZER_WRITE_BUFFER_COUNT}" \
    1 \
    "thread-scaling TWEEZER load"
  tweezer_load_throughput="$(extract_tweezer_load_throughput "${tweezer_load_log}")"
  printf 'tweezer\t%s\t%s\t%s\n' \
    "${LOAD_THREADS}" "${tweezer_load_throughput}" "${tweezer_load_log}" >>"${LOAD_TSV}"
  echo "LOAD_END system=tweezer throughput_ktps=${tweezer_load_throughput}"

  tweezer_compact_log="${SUITE_ROOT}/tweezer-compactall.log"
  echo "COMPACTALL_BEGIN system=tweezer"
  run_tweezer "${tweezer_compact_log}" \
    "${TWEEZER_DB_BENCH}" \
    --benchmarks=compactall \
    "--db=${TWEEZER_DB}" \
    --use_existing_db=true \
    --threads=1 \
    --compression_type=snappy
  check_trial_log "${tweezer_compact_log}"
  echo "COMPACTALL_END system=tweezer"
  du -sh "${TWEEZER_DB}"
fi

for repetition in $(seq 1 "${REPETITIONS}"); do
  rep="$(printf '%02d' "${repetition}")"
  echo "REPETITION_BEGIN index=${repetition}/${REPETITIONS}"

  for threads in ${THREAD_COUNTS}; do
    auth_run_dir="${SUITE_ROOT}/authbekv/threads${threads}/rep${rep}"
    mkdir -p "${auth_run_dir}"

    auth_log="${auth_run_dir}/driver.log"
    echo "RUN_BEGIN system=authbekv repetition=${repetition}/${REPETITIONS} threads=${threads}"
    drop_host_page_cache
    run_authbekv "${auth_log}" \
      --ycsb-test -db authbekv \
      -threads "${threads}" \
      -P workloads/load.spec \
      -w fieldlength "${FIELD_LENGTH}" \
      -w fieldcount "${FIELD_COUNT}" \
      -w zeropadding "${ZERO_PADDING}" \
      -w recordcount "${RECORD_COUNT}" \
      -W workloads/workloadc.spec -w operationcount "${WARMUP_OPS}" \
      -W workloads/workloadc.spec -w operationcount "${MEASURE_OPS}" \
      "${auth_common[@]}"
    check_trial_log "${auth_log}"
    require_ratio50_runtime_banner \
      "${auth_log}" "thread-scaling AuthBKV repetition ${repetition} threads ${threads}"
    if ! grep -aEq "# Transaction count:[[:space:]]*${MEASURE_OPS}" "${auth_log}"; then
      echo "Missing measured transaction count in ${auth_log}." >&2
      exit 1
    fi
    auth_throughput="$(extract_authbekv_throughput "${auth_log}")"
    printf 'authbekv\t%s\t%s\t%s\t%s\n' \
      "${repetition}" "${threads}" "${auth_throughput}" "${auth_log}" >>"${THROUGHPUT_TSV}"
    echo "RUN_END system=authbekv repetition=${repetition}/${REPETITIONS} threads=${threads} throughput_ktps=${auth_throughput}"

    if (( RUN_TWEEZER == 1 )); then
      tweezer_run_dir="${SUITE_ROOT}/tweezer/threads${threads}/rep${rep}"
      mkdir -p "${tweezer_run_dir}"
      tweezer_log="${tweezer_run_dir}/driver.log"
      echo "RUN_BEGIN system=tweezer repetition=${repetition}/${REPETITIONS} threads=${threads}"
      drop_host_page_cache
      run_tweezer "${tweezer_log}" \
        "${TWEEZER_BIN}" \
        -db rocksdb \
        -threads "${threads}" \
        -P "${WORKLOAD_DIR}/load.spec" \
        -w fieldlength "${FIELD_LENGTH}" \
        -w fieldcount "${FIELD_COUNT}" \
        -w zeropadding "${ZERO_PADDING}" \
        -w recordcount "${RECORD_COUNT}" \
        -W "${WORKLOAD_DIR}/workloadc.spec" -w operationcount "${WARMUP_OPS}" \
        -W "${WORKLOAD_DIR}/workloadc.spec" -w operationcount "${MEASURE_OPS}" \
        "${tweezer_common[@]}"
      check_trial_log "${tweezer_log}"
      require_ratio50_runtime_banner \
        "${tweezer_log}" "thread-scaling TWEEZER repetition ${repetition} threads ${threads}"
      require_rocksdb_runtime_config \
        "${tweezer_log}" \
        "${TWEEZER_BLOCK_CACHE_BYTES}" \
        "${TWEEZER_WRITE_BUFFER_BYTES}" \
        "${TWEEZER_WRITE_BUFFER_COUNT}" \
        1 \
        "thread-scaling TWEEZER repetition ${repetition} threads ${threads}"
      if ! grep -aEq "# Transaction count:[[:space:]]*${MEASURE_OPS}" "${tweezer_log}"; then
        echo "Missing measured transaction count in ${tweezer_log}." >&2
        exit 1
      fi
      tweezer_throughput="$(extract_tweezer_throughput "${tweezer_log}")"
      printf 'tweezer\t%s\t%s\t%s\t%s\n' \
        "${repetition}" "${threads}" "${tweezer_throughput}" "${tweezer_log}" >>"${THROUGHPUT_TSV}"
      echo "RUN_END system=tweezer repetition=${repetition}/${REPETITIONS} threads=${threads} throughput_ktps=${tweezer_throughput}"
    fi
  done

  echo "REPETITION_END index=${repetition}/${REPETITIONS}"
done

summarize_throughput
cleanup_authbekv_link
trap - EXIT

thread_config_count="$(wc -w <<<"${THREAD_COUNTS}")"
echo "RUN_COMPLETE authbekv=$((REPETITIONS * thread_config_count)) tweezer=$((RUN_TWEEZER * REPETITIONS * thread_config_count))"
echo "Post-load AuthBKV database: ${AUTH_DB}"
if (( RUN_TWEEZER == 1 )); then
  echo "Post-load TWEEZER database: ${TWEEZER_DB}"
fi
echo "Raw throughput: ${THROUGHPUT_TSV}"
echo "Summary: ${SUMMARY_TSV}"
