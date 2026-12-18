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

# Crypto-enabled performance binaries with parser/corpus fixes and without
# per-operation cycle instrumentation.
TWEEZER_BIN="${TWEEZER_BIN:-${TWEEZER_RATIO50_BIN}}"
TWEEZER_DB_BENCH="${TWEEZER_DB_BENCH:-${TWEEZER_RATIO50_DB_BENCH}}"
TWEEZER_EXPECTED_BIN_SHA256="${TWEEZER_EXPECTED_BIN_SHA256:-}"
TWEEZER_EXPECTED_DB_BENCH_SHA256="${TWEEZER_EXPECTED_DB_BENCH_SHA256:-}"
WORKLOAD_DIR="${WORKLOAD_DIR:-${WORKLOAD_DIR}}"

RESULT_PARENT="${RESULT_PARENT:-${ARTIFACT_ROOT}/value-sizes/results}"
SUITE_ID="${SUITE_ID:-value-size-workloada-authbekv-tweezer-$(date +%Y%m%d_%H%M%S)}"
SUITE_ROOT="${SUITE_ROOT:-${RESULT_PARENT}/${SUITE_ID}}"
SUITE_LOG="${SUITE_ROOT}/suite.log"
CONFIG_LOG="${SUITE_ROOT}/config.log"
THROUGHPUT_TSV="${SUITE_ROOT}/throughput.tsv"
SUMMARY_TSV="${SUITE_ROOT}/throughput-summary.tsv"
LOAD_TSV="${SUITE_ROOT}/load-throughput.tsv"
DB_SIZE_TSV="${SUITE_ROOT}/database-sizes.tsv"

VALUE_SIZES="${VALUE_SIZES:-64 128 256 512 1024}"
REPETITIONS="${REPETITIONS:-5}"
THREADS="${THREADS:-4}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"
WARMUP_OPS="${WARMUP_OPS:-200000}"
MEASURE_OPS="${MEASURE_OPS:-2000000}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"
RUN_RETRIES="${RUN_RETRIES:-3}"
RETRY_DELAY_SEC="${RETRY_DELAY_SEC:-10}"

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
  echo "RUN_TWEEZER must be 0 or 1." >&2
  exit 2
fi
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
  local value_size
  local configured_tcs
  local heap_min
  local heap_max
  local actual_sha

  require_positive_integer REPETITIONS "${REPETITIONS}"
  require_positive_integer THREADS "${THREADS}"
  require_positive_integer RECORD_COUNT "${RECORD_COUNT}"
  require_positive_integer WARMUP_OPS "${WARMUP_OPS}"
  require_positive_integer MEASURE_OPS "${MEASURE_OPS}"
  require_positive_integer RUN_RETRIES "${RUN_RETRIES}"
  if (( RUN_TWEEZER == 1 )); then
    require_positive_integer SCONE_TCS "${SCONE_TCS}"
    require_tweezer_tmpfs
  fi
  if (( THREADS > 16 )); then
    echo "AuthBKV currently supports at most 16 YCSB workers; requested ${THREADS}." >&2
    exit 2
  fi
  if (( RUN_TWEEZER == 1 && SCONE_TCS < THREADS + 1 )); then
    echo "SCONE_TCS=${SCONE_TCS} is too small for ${THREADS} workers." >&2
    exit 2
  fi
  for value_size in ${VALUE_SIZES}; do
    require_positive_integer VALUE_SIZE "${value_size}"
  done

  local required
  local required_paths=(
    "${AUTHBEKV_APP}" "${AUTHBEKV_ENCLAVE}" "${AUTHBEKV_CONFIG}"
    "${EPC_LIMITER}" "${WORKLOAD_DIR}/load.spec" "${WORKLOAD_DIR}/workloada.spec"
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
    exit 1
  fi
  actual_sha="$(sha256sum "${AUTHBEKV_ENCLAVE}" | awk '{print $1}')"
  if [[ -n "${AUTHBEKV_EXPECTED_ENCLAVE_SHA256}" \
        && "${actual_sha}" != "${AUTHBEKV_EXPECTED_ENCLAVE_SHA256}" ]]; then
    echo "Unexpected AuthBKV enclave hash: ${actual_sha}" >&2
    exit 1
  fi
  if (( RUN_TWEEZER == 1 )); then
    actual_sha="$(sha256sum "${TWEEZER_BIN}" | awk '{print $1}')"
    if [[ -n "${TWEEZER_EXPECTED_BIN_SHA256}" \
          && "${actual_sha}" != "${TWEEZER_EXPECTED_BIN_SHA256}" ]]; then
      echo "Unexpected TWEEZER YCSB binary hash: ${actual_sha}" >&2
      exit 1
    fi
    actual_sha="$(sha256sum "${TWEEZER_DB_BENCH}" | awk '{print $1}')"
    if [[ -n "${TWEEZER_EXPECTED_DB_BENCH_SHA256}" \
          && "${actual_sha}" != "${TWEEZER_EXPECTED_DB_BENCH_SHA256}" ]]; then
      echo "Unexpected TWEEZER db_bench hash: ${actual_sha}" >&2
      exit 1
    fi
  fi

  if grep -a -q 'AES-GCM measurement enabled' "${AUTHBEKV_ENCLAVE}"; then
    echo "AuthBKV still contains NEEDLEDB_MEASUREMENT instrumentation." >&2
    exit 1
  fi
  if (( RUN_TWEEZER == 1 )); then
    if grep -a -q 'tweezer_crypto hmac_sha3_384' "${TWEEZER_BIN}"; then
      echo "TWEEZER contains cycle-level crypto instrumentation." >&2
      exit 1
    fi
    if grep -a -q "${TWEEZER_COUNTER_MARKER}" "${TWEEZER_BIN}"; then
      echo "TWEEZER performance binary contains measurement counters." >&2
      exit 1
    fi
    verify_tweezer_crypto_buildinfo \
      "${TWEEZER_BIN}" performance "value-size TWEEZER" "${TWEEZER_DB_BENCH}"
    verify_scone_artifact "${TWEEZER_BIN}" "value-size TWEEZER"
  fi
  verify_ratio50_artifact "${AUTHBEKV_ENCLAVE}" "value-size AuthBKV enclave"
  if (( RUN_TWEEZER == 1 )); then
    verify_ratio50_artifact "${TWEEZER_BIN}" "value-size TWEEZER"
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

  echo "PREFLIGHT_OK value_sizes=${VALUE_SIZES} threads=${THREADS} repetitions=${REPETITIONS}"
  echo "PREFLIGHT_OK authbekv_tcs=${configured_tcs} run_tweezer=${RUN_TWEEZER} crypto=enabled cycle_measurement=disabled"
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
    echo "experiment=authbekv_tweezer_workloada_value_sizes"
    if (( RUN_TWEEZER == 1 )); then
      echo "execution_order=load_templates_then_repetition_then_ascending_value_then_authbekv_then_tweezer"
      echo "systems=authbekv tweezer"
    else
      echo "execution_order=load_templates_then_repetition_then_ascending_value_then_authbekv"
      echo "systems=authbekv"
    fi
    echo "value_sizes_bytes=${VALUE_SIZES}"
    echo "repetitions=${REPETITIONS}"
    echo "threads=${THREADS}"
    echo "record_count=${RECORD_COUNT}"
    echo "workload=workloada.spec"
    echo "read_proportion=0.5"
    echo "update_proportion=0.5"
    echo "request_distribution=zipfian"
    echo "warmup_ops=${WARMUP_OPS}"
    echo "measured_ops=${MEASURE_OPS}"
    echo "warmup_and_measurement_same_process=1"
    echo "one_load_per_value_size_per_system=1"
    echo "database_restored_from_post_load_template_before_each_trial=1"
    echo "linux_page_cache_dropped_after_restore_before_each_trial=1"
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
    echo "authbekv_filter_enabled=1"
    echo "authbekv_filter_authentication_enabled=1"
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
      echo "tweezer_crypto=enabled"
      echo "tweezer_cycle_measurement_instrumentation=disabled"
      echo "tweezer_scone_version_selector=${SCONE_RUNTIME_VERSION_SELECTOR}"
      echo "tweezer_scone_runtime_expected=${SCONE_RUNTIME_VERSION_EXPECTED}"
    fi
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
  require_scone_runtime_version "${log}" "value-size TWEEZER invocation"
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
  local database="$1"
  printf '%s\n' \
    -p rocksdb.database_filename "${database}" \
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
      if (match(line, /=[[:space:]]*([-+0-9.eE]+)/, value)) throughput = value[1]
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
      if (match(line, /=[[:space:]]*([-+0-9.eE]+)/, value)) throughput = value[1]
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
    $1 == "rocksdb" && $2 ~ /workloada[.]spec$/ { throughput = $NF }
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

check_log() {
  local log="$1"
  if grep -aEq 'Assertion failed|std::bad_alloc|Segmentation fault|Illegal instruction|check corruption fail|Enclave test failed' "${log}"; then
    echo "Fatal marker found in ${log}" >&2
    return 1
  fi
}

set_authbekv_database() {
  local database="$1"
  rm -f -- "${AUTH_DB_LINK}"
  ln -s "${database}" "${AUTH_DB_LINK}"
}

copy_authbekv_database() {
  local source="$1"
  local destination="$2"
  rm -f -- "${destination}"
  cp --reflink=auto --sparse=always "${source}" "${destination}"
}

copy_tweezer_database() {
  local source="$1"
  local destination="$2"
  rm -rf -- "${destination}"
  cp -a --reflink=auto "${source}" "${destination}"
}

record_database_size() {
  local system_name="$1"
  local value_size="$2"
  local database="$3"
  local apparent_bytes
  local allocated_bytes

  apparent_bytes="$(du -s --apparent-size -B1 "${database}" | awk '{print $1}')"
  allocated_bytes="$(du -s -B1 "${database}" | awk '{print $1}')"
  printf '%s\t%s\t%s\t%s\t%s\n' \
    "${system_name}" "${value_size}" "${apparent_bytes}" "${allocated_bytes}" "${database}" \
    >>"${DB_SIZE_TSV}"
}

summarize_throughput() {
  local unsorted="${SUMMARY_TSV}.unsorted"
  local value_config_count
  value_config_count="$(wc -w <<<"${VALUE_SIZES}")"
  awk -F '\t' -v expected="${REPETITIONS}" \
      -v expected_groups="$(((1 + RUN_TWEEZER) * value_config_count))" '
    BEGIN { OFS="\t" }
    NR > 1 {
      key=$1 SUBSEP $3
      system_name[key]=$1
      value_size[key]=$3
      n[key]++
      sum[key]+=$4
      sumsq[key]+=$4*$4
    }
    END {
      for (key in n) {
        groups++
        if (n[key] != expected) {
          printf "Expected %d samples for %s/%s-byte values, got %d\n", expected, system_name[key], value_size[key], n[key] > "/dev/stderr"
          failed=1
        }
        mean=sum[key]/n[key]
        sd=(n[key] > 1 ? sqrt((sumsq[key]-sum[key]*sum[key]/n[key])/(n[key]-1)) : 0)
        printf "%s\t%d\t%d\t%.8f\t%.8f\n", system_name[key], value_size[key], n[key], mean, sd
      }
      if (groups != expected_groups) {
        printf "Expected %d value-size configurations, got %d\n", expected_groups, groups > "/dev/stderr"
        failed=1
      }
      exit failed
    }
  ' "${THROUGHPUT_TSV}" >"${unsorted}"
  {
    printf 'system\tvalue_size_bytes\trepetitions\tmean_ktps\tsample_sd_ktps\n'
    sort -t $'\t' -k1,1 -k2,2n "${unsorted}"
  } >"${SUMMARY_TSV}"
  rm -f -- "${unsorted}"
}

cleanup() {
  local target=""
  if [[ -L "${AUTH_DB_LINK}" ]]; then
    target="$(readlink "${AUTH_DB_LINK}" 2>/dev/null || true)"
    case "${target}" in
      "${SUITE_ROOT}"/*) rm -f -- "${AUTH_DB_LINK}" ;;
    esac
  fi
}

export AUTHBEKV_DIR AUTHBEKV_APP AUTHBEKV_ENCLAVE AUTHBEKV_CONFIG EPC_LIMITER
export AUTHBEKV_EXPECTED_APP_SHA256 AUTHBEKV_EXPECTED_ENCLAVE_SHA256
export TWEEZER_BIN TWEEZER_DB_BENCH TWEEZER_EXPECTED_BIN_SHA256
export TWEEZER_EXPECTED_DB_BENCH_SHA256 WORKLOAD_DIR RESULT_PARENT SUITE_ID SUITE_ROOT
export VALUE_SIZES REPETITIONS THREADS RECORD_COUNT WARMUP_OPS MEASURE_OPS
export FIELD_COUNT ZERO_PADDING RUN_RETRIES RETRY_DELAY_SEC
export AUTHBEKV_CACHE_MB AUTHBEKV_MEMTABLE_MB AUTHBEKV_DISK_GB
export AUTHBEKV_FANOUT AUTHBEKV_MAX_BRANCHES AUTHBEKV_EXPECTED_HEAP_HEX
export AUTHBEKV_REQUIRED_TCS SCONE_HEAP SCONE_TCS SCONE_QUEUES SCONE_SLOTS
export TWEEZER_BLOCK_CACHE_BYTES TWEEZER_WRITE_BUFFER_BYTES
export TWEEZER_WRITE_BUFFER_COUNT TWEEZER_UNTRUSTED_MEMORY_FILE
export TWEEZER_UNTRUSTED_MEMORY_SIZE EPC_LEAVE_GIB MEMORY_MAX CPU_SET
export NUMA_NODE EPC_RESERVE_CPU_NODE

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
  if [[ -e "${AUTH_DB_LINK}" || -L "${AUTH_DB_LINK}" || -e "${AUTH_STALE_SNAPSHOT}" ]]; then
    echo "Refusing to overwrite existing AuthBKV database files in ${AUTHBEKV_DIR}." >&2
    exit 1
  fi

  mkdir -p "${SUITE_ROOT}/databases" "${SUITE_ROOT}/working"
  write_config
  cp -p "${SCRIPT_PATH}" "${SUITE_ROOT}/run_value_size_authbekv_tweezer.sh"
  printf 'system\trepetition\tvalue_size_bytes\tthroughput_ktps\tsource_log\n' >"${THROUGHPUT_TSV}"
  printf 'system\tvalue_size_bytes\tthreads\tthroughput_ktps\tsource_log\n' >"${LOAD_TSV}"
  printf 'system\tvalue_size_bytes\tapparent_bytes\tallocated_bytes\tpath\n' >"${DB_SIZE_TSV}"

  echo "Value-size suite: ${SUITE_ROOT}"
  set +e
  numactl --cpunodebind="${EPC_RESERVE_CPU_NODE}" \
    "${EPC_LIMITER}" --leave-gib "${EPC_LEAVE_GIB}" -- \
    env THREAD_SCALING_EPC_ACTIVE=1 \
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

trap cleanup EXIT

if [[ -e "${AUTH_DB_LINK}" || -L "${AUTH_DB_LINK}" || -e "${AUTH_STALE_SNAPSHOT}" ]]; then
  echo "Refusing to overwrite existing AuthBKV database files in ${AUTHBEKV_DIR}." >&2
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

mapfile -t auth_common < <(authbekv_common_args)

echo "TEMPLATE_LOADS_BEGIN"
for value_size in ${VALUE_SIZES}; do
  value_root="${SUITE_ROOT}/databases/value${value_size}b"
  mkdir -p "${value_root}"
  auth_template="${value_root}/authbekv.db.after_load"
  auth_load_work="${SUITE_ROOT}/working/authbekv-value${value_size}b-load.db"
  tweezer_template="${value_root}/tweezer.db.after_load"

  auth_load_log="${value_root}/authbekv-load.log"
  set_authbekv_database "${auth_load_work}"
  rm -f -- "${auth_load_work}" "${auth_template}"
  echo "LOAD_BEGIN system=authbekv value_size_bytes=${value_size} records=${RECORD_COUNT}"
  run_authbekv "${auth_load_log}" \
    --ycsb-test -db authbekv \
    -threads "${THREADS}" \
    -L workloads/load.spec \
    -w fieldlength "${value_size}" \
    -w fieldcount "${FIELD_COUNT}" \
    -w zeropadding "${ZERO_PADDING}" \
    -w recordcount "${RECORD_COUNT}" \
    "${auth_common[@]}"
  check_log "${auth_load_log}"
  require_ratio50_runtime_banner "${auth_load_log}" "value-size AuthBKV load ${value_size} B"
  auth_load_throughput="$(extract_authbekv_load_throughput "${auth_load_log}")"
  if [[ ! -f "${auth_load_work}" ]]; then
    echo "AuthBKV load did not create ${auth_load_work}." >&2
    exit 1
  fi
  mv "${auth_load_work}" "${auth_template}"
  printf 'authbekv\t%s\t%s\t%s\t%s\n' \
    "${value_size}" "${THREADS}" "${auth_load_throughput}" "${auth_load_log}" >>"${LOAD_TSV}"
  record_database_size authbekv "${value_size}" "${auth_template}"
  echo "LOAD_END system=authbekv value_size_bytes=${value_size} throughput_ktps=${auth_load_throughput}"

  if (( RUN_TWEEZER == 1 )); then
    tweezer_load_log="${value_root}/tweezer-load.log"
    rm -rf -- "${tweezer_template}"
    mapfile -t tweezer_template_common < <(tweezer_common_args "${tweezer_template}")
    echo "LOAD_BEGIN system=tweezer value_size_bytes=${value_size} records=${RECORD_COUNT}"
    run_tweezer "${tweezer_load_log}" \
      "${TWEEZER_BIN}" \
      -db rocksdb \
      -threads "${THREADS}" \
      -L "${WORKLOAD_DIR}/load.spec" \
      -w fieldlength "${value_size}" \
      -w fieldcount "${FIELD_COUNT}" \
      -w zeropadding "${ZERO_PADDING}" \
      -w recordcount "${RECORD_COUNT}" \
      "${tweezer_template_common[@]}"
    check_log "${tweezer_load_log}"
    require_ratio50_runtime_banner "${tweezer_load_log}" "value-size TWEEZER load ${value_size} B"
    require_rocksdb_runtime_config \
      "${tweezer_load_log}" \
      "${TWEEZER_BLOCK_CACHE_BYTES}" \
      "${TWEEZER_WRITE_BUFFER_BYTES}" \
      "${TWEEZER_WRITE_BUFFER_COUNT}" \
      1 \
      "value-size TWEEZER load ${value_size} B"
    tweezer_load_throughput="$(extract_tweezer_load_throughput "${tweezer_load_log}")"
    printf 'tweezer\t%s\t%s\t%s\t%s\n' \
      "${value_size}" "${THREADS}" "${tweezer_load_throughput}" "${tweezer_load_log}" >>"${LOAD_TSV}"
    echo "LOAD_END system=tweezer value_size_bytes=${value_size} throughput_ktps=${tweezer_load_throughput}"

    tweezer_compact_log="${value_root}/tweezer-compactall.log"
    echo "COMPACTALL_BEGIN system=tweezer value_size_bytes=${value_size}"
    run_tweezer "${tweezer_compact_log}" \
      "${TWEEZER_DB_BENCH}" \
      --benchmarks=compactall \
      "--db=${tweezer_template}" \
      --use_existing_db=true \
      --threads=1 \
      --compression_type=snappy
    check_log "${tweezer_compact_log}"
    record_database_size tweezer "${value_size}" "${tweezer_template}"
    echo "COMPACTALL_END system=tweezer value_size_bytes=${value_size}"
  fi
done
rm -f -- "${AUTH_DB_LINK}"
echo "TEMPLATE_LOADS_END"

for repetition in $(seq 1 "${REPETITIONS}"); do
  rep="$(printf '%02d' "${repetition}")"
  echo "REPETITION_BEGIN index=${repetition}/${REPETITIONS}"

  for value_size in ${VALUE_SIZES}; do
    value_root="${SUITE_ROOT}/databases/value${value_size}b"
    auth_template="${value_root}/authbekv.db.after_load"
    tweezer_template="${value_root}/tweezer.db.after_load"
    auth_work="${SUITE_ROOT}/working/authbekv-value${value_size}b.db"
    tweezer_work="${SUITE_ROOT}/working/tweezer-value${value_size}b.db"

    auth_success=0
    for attempt in $(seq 1 "${RUN_RETRIES}"); do
      auth_run_dir="${SUITE_ROOT}/authbekv/value${value_size}b/rep${rep}"
      mkdir -p "${auth_run_dir}"
      auth_log="${auth_run_dir}/attempt${attempt}.log"
      copy_authbekv_database "${auth_template}" "${auth_work}"
      set_authbekv_database "${auth_work}"
      drop_host_page_cache
      echo "RUN_BEGIN system=authbekv repetition=${repetition}/${REPETITIONS} value_size_bytes=${value_size} attempt=${attempt}/${RUN_RETRIES}"
      if run_authbekv "${auth_log}" \
          --ycsb-test -db authbekv \
          -threads "${THREADS}" \
          -P workloads/load.spec \
          -w fieldlength "${value_size}" \
          -w fieldcount "${FIELD_COUNT}" \
          -w zeropadding "${ZERO_PADDING}" \
          -w recordcount "${RECORD_COUNT}" \
          -W workloads/workloada.spec -w operationcount "${WARMUP_OPS}" \
          -W workloads/workloada.spec -w operationcount "${MEASURE_OPS}" \
          "${auth_common[@]}" \
          && check_log "${auth_log}" \
          && require_ratio50_runtime_banner \
             "${auth_log}" "value-size AuthBKV repetition ${repetition} value ${value_size} B" \
          && grep -aEq "# Transaction count:[[:space:]]*${MEASURE_OPS}" "${auth_log}" \
          && auth_throughput="$(extract_authbekv_throughput "${auth_log}")"; then
        auth_success=1
        break
      fi
      echo "RUN_RETRY system=authbekv repetition=${repetition} value_size_bytes=${value_size} failed_attempt=${attempt}"
      sleep "${RETRY_DELAY_SEC}"
    done
    rm -f -- "${AUTH_DB_LINK}" "${auth_work}"
    if (( auth_success != 1 )); then
      echo "AuthBKV failed after ${RUN_RETRIES} attempts for value size ${value_size}, repetition ${repetition}." >&2
      exit 1
    fi
    printf 'authbekv\t%s\t%s\t%s\t%s\n' \
      "${repetition}" "${value_size}" "${auth_throughput}" "${auth_log}" >>"${THROUGHPUT_TSV}"
    echo "RUN_END system=authbekv repetition=${repetition}/${REPETITIONS} value_size_bytes=${value_size} throughput_ktps=${auth_throughput}"

    if (( RUN_TWEEZER == 1 )); then
      tweezer_success=0
      for attempt in $(seq 1 "${RUN_RETRIES}"); do
        tweezer_run_dir="${SUITE_ROOT}/tweezer/value${value_size}b/rep${rep}"
        mkdir -p "${tweezer_run_dir}"
        tweezer_log="${tweezer_run_dir}/attempt${attempt}.log"
        copy_tweezer_database "${tweezer_template}" "${tweezer_work}"
        mapfile -t tweezer_work_common < <(tweezer_common_args "${tweezer_work}")
        drop_host_page_cache
        echo "RUN_BEGIN system=tweezer repetition=${repetition}/${REPETITIONS} value_size_bytes=${value_size} attempt=${attempt}/${RUN_RETRIES}"
        if run_tweezer "${tweezer_log}" \
            "${TWEEZER_BIN}" \
            -db rocksdb \
            -threads "${THREADS}" \
            -P "${WORKLOAD_DIR}/load.spec" \
            -w fieldlength "${value_size}" \
            -w fieldcount "${FIELD_COUNT}" \
            -w zeropadding "${ZERO_PADDING}" \
            -w recordcount "${RECORD_COUNT}" \
            -W "${WORKLOAD_DIR}/workloada.spec" -w operationcount "${WARMUP_OPS}" \
            -W "${WORKLOAD_DIR}/workloada.spec" -w operationcount "${MEASURE_OPS}" \
            "${tweezer_work_common[@]}" \
            && check_log "${tweezer_log}" \
            && require_ratio50_runtime_banner \
               "${tweezer_log}" "value-size TWEEZER repetition ${repetition} value ${value_size} B" \
            && require_rocksdb_runtime_config \
               "${tweezer_log}" \
               "${TWEEZER_BLOCK_CACHE_BYTES}" \
               "${TWEEZER_WRITE_BUFFER_BYTES}" \
               "${TWEEZER_WRITE_BUFFER_COUNT}" \
               1 \
               "value-size TWEEZER repetition ${repetition} value ${value_size} B" \
            && grep -aEq "# Transaction count:[[:space:]]*${MEASURE_OPS}" "${tweezer_log}" \
            && tweezer_throughput="$(extract_tweezer_throughput "${tweezer_log}")"; then
          tweezer_success=1
          break
        fi
        echo "RUN_RETRY system=tweezer repetition=${repetition} value_size_bytes=${value_size} failed_attempt=${attempt}"
        sleep "${RETRY_DELAY_SEC}"
      done
      rm -rf -- "${tweezer_work}"
      if (( tweezer_success != 1 )); then
        echo "TWEEZER failed after ${RUN_RETRIES} attempts for value size ${value_size}, repetition ${repetition}." >&2
        exit 1
      fi
      printf 'tweezer\t%s\t%s\t%s\t%s\n' \
        "${repetition}" "${value_size}" "${tweezer_throughput}" "${tweezer_log}" >>"${THROUGHPUT_TSV}"
      echo "RUN_END system=tweezer repetition=${repetition}/${REPETITIONS} value_size_bytes=${value_size} throughput_ktps=${tweezer_throughput}"
    fi
  done

  echo "REPETITION_END index=${repetition}/${REPETITIONS}"
done

summarize_throughput
cleanup
trap - EXIT

value_config_count="$(wc -w <<<"${VALUE_SIZES}")"
echo "RUN_COMPLETE authbekv=$((REPETITIONS * value_config_count)) tweezer=$((RUN_TWEEZER * REPETITIONS * value_config_count))"
echo "Retained templates: ${SUITE_ROOT}/databases"
echo "Raw throughput: ${THROUGHPUT_TSV}"
echo "Summary: ${SUMMARY_TSV}"
