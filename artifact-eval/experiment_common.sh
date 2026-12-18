#!/usr/bin/env bash

# Shared, paper-wide benchmark settings. Individual scripts may still accept
# explicit environment overrides, but their defaults should come from here so
# that a stale binary or memory setting cannot silently enter a rerun.

EXPERIMENT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${EXPERIMENT_ROOT}/env.sh"
EVAL_ROOT="${EXPERIMENT_ROOT}/four-systems"
EVAL_BIN_DIR="${EVAL_ROOT}/bin"

VALUE_GENERATOR_NAME="rocksdb_db_bench_compressible_50"
VALUE_GENERATOR_BANNER="#YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 enabled;"
VALUE_GENERATOR_STATIC_MARKER="#YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50"
VALUE_GENERATOR_OLD_MARKER="#YCSB_C_VALUE_GENERATOR_LESS_COMPRESSIBLE enabled;"
VALUE_GENERATOR_TARGET_RATIO="0.5"
VALUE_GENERATOR_SHARED_CORPUS_BYTES="1048576"
VALUE_GENERATOR_CORPUS_SHA256="d2d12fcea56936441ee1526ceafa9b11012450e7e75c453472387230f9c40a08"
VALUE_GENERATOR_SEED="301"
VALUE_GENERATOR_PIECE_BYTES="100"
VALUE_GENERATOR_RANDOM_BYTES_PER_PIECE="50"

AUTHBEKV_RATIO50_APP="${EVAL_BIN_DIR}/authbekv-app-ratio50"
AUTHBEKV_RATIO50_ENCLAVE="${EVAL_BIN_DIR}/authbekv-enclave-ratio50.signed.so"
AUTHBEKV_RATIO50_TWEEZER_APP="${EVAL_BIN_DIR}/authbekv-app-ratio50-tweezer"
AUTHBEKV_RATIO50_TWEEZER_ENCLAVE="${EVAL_BIN_DIR}/authbekv-enclave-ratio50-tweezer.signed.so"
AUTHBEKV_RATIO50_MEASURED_APP="${EVAL_BIN_DIR}/authbekv-app-ratio50-measured"
AUTHBEKV_RATIO50_MEASURED_ENCLAVE="${EVAL_BIN_DIR}/authbekv-enclave-ratio50-measured.signed.so"
AUTHBEKV_RATIO50_MEASURED_DEFAULT_APP="${EVAL_BIN_DIR}/authbekv-app-ratio50-measured-default"
AUTHBEKV_RATIO50_MEASURED_DEFAULT_ENCLAVE="${EVAL_BIN_DIR}/authbekv-enclave-ratio50-measured-default.signed.so"
AUTHBEKV_RATIO50_EPC_APP="${EVAL_BIN_DIR}/authbekv-app-ratio50-epc"
AUTHBEKV_RATIO50_EPC_ENCLAVE="${EVAL_BIN_DIR}/authbekv-enclave-ratio50-epc.signed.so"
SPLINTERDB_RATIO50_BIN="${EVAL_BIN_DIR}/ycsbc-splinterdb-ratio50"
ROCKSDB_RATIO50_BIN="${EVAL_BIN_DIR}/ycsbc-rocksdb-6.14.5-ratio50"
TWEEZER_RATIO50_BIN="${EVAL_BIN_DIR}/tweezer-ycsb-ratio50"
TWEEZER_RATIO50_DB_BENCH="${EVAL_BIN_DIR}/tweezer-db-bench-ratio50"
TWEEZER_RATIO50_MEASURED_BIN="${EVAL_BIN_DIR}/tweezer-ycsb-ratio50-measured"
TWEEZER_RATIO50_MEASURED_DB_BENCH="${EVAL_BIN_DIR}/tweezer-db-bench-ratio50-measured"
FILTER_RATIO50_APP="${EVAL_BIN_DIR}/authbekv-filter-app"
FILTER_RATIO50_ENCLAVE="${EVAL_BIN_DIR}/authbekv-filter-enclave.signed.so"

AUTHBEKV_MEASUREMENT_MARKER="AES-GCM measurement enabled"

AUTHBEKV_TWEEZER_HEAP_HEX="0x16400000"
AUTHBEKV_TWEEZER_HEAP_MIB="356"
AUTHBEKV_TWEEZER_TCS="20"
AUTHBEKV_EPC_HEAP_HEX="0x16400000"
AUTHBEKV_EPC_HEAP_MIB="356"
AUTHBEKV_EPC_TCS="5"
TWEEZER_MEASUREMENT_MARKER="tweezer_crypto hmac_sha3_384"
TWEEZER_COUNTER_MARKER="total aes-gcm ops:"
SCONE_RUNTIME_VERSION_SELECTOR="2"
SCONE_RUNTIME_VERSION_EXPECTED="5.8.0"
SCONE_RUNTIME_BUILD_MARKER="5.8.0 (2023-06-08 15:13:27)"
TWEEZER_SCONE_HEAP_DEFAULT="356M"
TWEEZER_SCONE_TCS_DEFAULT="20"
TWEEZER_SCONE_QUEUES_DEFAULT="8"
TWEEZER_SCONE_SLOTS_DEFAULT="256"
TWEEZER_TMPFS_DIR_DEFAULT="/app"
TWEEZER_TMPFS_SIZE_DEFAULT="8G"
TWEEZER_TMPFS_MIN_BYTES_DEFAULT="8589934592"
TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT="/app/untrusted_memory"
TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT="8G"

# AuthBKV/SplinterDB use four 24 MiB memtable slots. RocksDB/TWEEZER use two
# 48 MiB write buffers, giving every system a 96 MiB logical maximum.
AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT="24"
AUTHBEKV_MEMTABLE_SLOTS="4"
TOTAL_MEMTABLE_MIB_DEFAULT="96"
ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT="50331648"
ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT="2"
ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE_DEFAULT="1"

# Equalize the explicitly configured storage-engine memory budget. The 210 MiB
# AuthBKV/SplinterDB ClockCache contains their 96 MiB logical memtable budget,
# so RocksDB/TWEEZER receive 210 - 96 = 114 MiB of block cache in addition to
# their 96 MiB total write-buffer capacity.
TOTAL_STORAGE_MEMORY_MIB_DEFAULT="210"
ROCKSDB_BLOCK_CACHE_MIB_DEFAULT="$((TOTAL_STORAGE_MEMORY_MIB_DEFAULT - TOTAL_MEMTABLE_MIB_DEFAULT))"
ROCKSDB_BLOCK_CACHE_BYTES_DEFAULT="$((ROCKSDB_BLOCK_CACHE_MIB_DEFAULT * 1024 * 1024))"
TWEEZER_BLOCK_CACHE_BYTES_DEFAULT="${ROCKSDB_BLOCK_CACHE_BYTES_DEFAULT}"

print_value_generator_config() {
  printf 'VALUE_GENERATOR name=%s target_ratio=%s shared_corpus_bytes=%s corpus_sha256=%s seed=%s piece_bytes=%s random_bytes_per_piece=%s\n' \
    "${VALUE_GENERATOR_NAME}" \
    "${VALUE_GENERATOR_TARGET_RATIO}" \
    "${VALUE_GENERATOR_SHARED_CORPUS_BYTES}" \
    "${VALUE_GENERATOR_CORPUS_SHA256}" \
    "${VALUE_GENERATOR_SEED}" \
    "${VALUE_GENERATOR_PIECE_BYTES}" \
    "${VALUE_GENERATOR_RANDOM_BYTES_PER_PIECE}"
}

require_tweezer_tmpfs() {
  local directory="${1:-${TWEEZER_TMPFS_DIR_DEFAULT}}"
  local filesystem_type
  local filesystem_size

  if [[ ! -d "${directory}" ]]; then
    echo "Missing TWEEZER tmpfs directory: ${directory}" >&2
    return 1
  fi
  filesystem_type="$(findmnt -n -o FSTYPE -T "${directory}" 2>/dev/null || true)"
  if [[ "${filesystem_type}" != "tmpfs" ]]; then
    echo "TWEEZER requires ${directory} on tmpfs; found ${filesystem_type:-no mount}." >&2
    return 1
  fi
  filesystem_size="$(findmnt -b -n -o SIZE -T "${directory}" 2>/dev/null || true)"
  if ! [[ "${filesystem_size}" =~ ^[0-9]+$ ]] \
      || (( filesystem_size < TWEEZER_TMPFS_MIN_BYTES_DEFAULT )); then
    echo "TWEEZER tmpfs at ${directory} is too small: ${filesystem_size:-unknown} bytes." >&2
    return 1
  fi
  printf 'TWEEZER_TMPFS_OK directory=%q fstype=tmpfs size_bytes=%s\n' \
    "${directory}" "${filesystem_size}"
}

verify_ratio50_artifact() {
  local artifact="$1"
  local label="${2:-${artifact}}"

  if [[ ! -f "${artifact}" ]]; then
    echo "Missing ratio-0.5 artifact for ${label}: ${artifact}" >&2
    return 1
  fi
  if ! grep -aFq "${VALUE_GENERATOR_STATIC_MARKER}" "${artifact}"; then
    echo "${label} does not contain the ratio-0.5 generator marker: ${artifact}" >&2
    return 1
  fi
  if grep -aFq "${VALUE_GENERATOR_OLD_MARKER}" "${artifact}"; then
    echo "${label} also contains the old less-compressible generator: ${artifact}" >&2
    return 1
  fi

  printf 'VALUE_GENERATOR_ARTIFACT_OK label=%q path=%q sha256=%s\n' \
    "${label}" "${artifact}" "$(sha256sum "${artifact}" | awk '{print $1}')"
}

require_ratio50_runtime_banner() {
  local log_file="$1"
  local label="${2:-${log_file}}"
  local expected_count="${3:-1}"
  local observed_count

  if [[ ! -f "${log_file}" ]]; then
    echo "Missing runtime log for ${label}: ${log_file}" >&2
    return 1
  fi
  observed_count="$(grep -aFc "${VALUE_GENERATOR_BANNER}" "${log_file}" || true)"
  if (( observed_count < expected_count )); then
    echo "Expected at least ${expected_count} ratio-0.5 runtime generator banner(s) for ${label}; found ${observed_count}: ${log_file}" >&2
    return 1
  fi
  printf 'VALUE_GENERATOR_RUNTIME_OK label=%q count=%s log=%q\n' \
    "${label}" "${observed_count}" "${log_file}"
}

require_rocksdb_runtime_config() {
  local log_file="$1"
  local expected_block_cache_bytes="$2"
  local expected_write_buffer_bytes="$3"
  local expected_write_buffer_count="$4"
  local expected_count="${5:-1}"
  local label="${6:-${log_file}}"
  local lines=()
  local line
  local expected_option

  if [[ ! -f "${log_file}" ]]; then
    echo "Missing RocksDB runtime log for ${label}: ${log_file}" >&2
    return 1
  fi
  mapfile -t lines < <(grep -aF '#YCSB_ROCKSDB_OPTIONS_APPLIED ' "${log_file}" || true)
  if (( ${#lines[@]} < expected_count )); then
    echo "Expected at least ${expected_count} applied-options banner(s) for ${label}; found ${#lines[@]}: ${log_file}" >&2
    return 1
  fi
  for line in "${lines[@]}"; do
    for expected_option in \
      "block_cache=${expected_block_cache_bytes};" \
      "write_buffer_size=${expected_write_buffer_bytes};" \
      "max_write_buffer_number=${expected_write_buffer_count};" \
      "min_write_buffer_number_to_merge=${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE_DEFAULT};" \
      'compression=kSnappyCompression;'; do
      if [[ "${line}" != *"${expected_option}"* ]]; then
        echo "Missing applied RocksDB option '${expected_option}' for ${label}: ${line}" >&2
        return 1
      fi
    done
  done
  printf 'ROCKSDB_RUNTIME_CONFIG_OK label=%q count=%s block_cache_bytes=%s write_buffer_bytes=%s write_buffer_count=%s\n' \
    "${label}" "${#lines[@]}" "${expected_block_cache_bytes}" \
    "${expected_write_buffer_bytes}" "${expected_write_buffer_count}"
}

require_artifact_marker() {
  local artifact="$1"
  local marker="$2"
  local label="${3:-${artifact}}"

  if ! grep -aFq "${marker}" "${artifact}"; then
    echo "Missing required marker for ${label}: ${marker}" >&2
    return 1
  fi
  printf 'ARTIFACT_MARKER_OK label=%q marker=%q path=%q\n' \
    "${label}" "${marker}" "${artifact}"
}

reject_artifact_marker() {
  local artifact="$1"
  local marker="$2"
  local label="${3:-${artifact}}"

  if grep -aFq "${marker}" "${artifact}"; then
    echo "Unexpected marker for ${label}: ${marker}" >&2
    return 1
  fi
  printf 'ARTIFACT_MARKER_ABSENT_OK label=%q marker=%q path=%q\n' \
    "${label}" "${marker}" "${artifact}"
}

verify_buildinfo_artifact_hash() {
  local artifact="$1"
  local buildinfo="$2"
  local label="${3:-${artifact}}"
  local artifact_sha

  if [[ ! -f "${buildinfo}" ]]; then
    echo "Missing build provenance for ${label}: ${buildinfo}" >&2
    return 1
  fi
  artifact_sha="$(sha256sum "${artifact}" | awk '{print $1}')"
  if ! grep -Fxq "${artifact_sha}  ${artifact}" "${buildinfo}"; then
    echo "${label} does not match its recorded build provenance." >&2
    return 1
  fi
  printf 'BUILDINFO_ARTIFACT_OK label=%q sha256=%s artifact=%q buildinfo=%q\n' \
    "${label}" "${artifact_sha}" "${artifact}" "${buildinfo}"
}

require_buildinfo_line() {
  local buildinfo="$1"
  local expected_line="$2"
  local label="${3:-${buildinfo}}"

  if [[ ! -f "${buildinfo}" ]]; then
    echo "Missing build provenance for ${label}: ${buildinfo}" >&2
    return 1
  fi
  if ! grep -Fxq "${expected_line}" "${buildinfo}"; then
    echo "Unexpected build provenance for ${label}; missing: ${expected_line}" >&2
    return 1
  fi
  printf 'BUILDINFO_FIELD_OK label=%q field=%q buildinfo=%q\n' \
    "${label}" "${expected_line}" "${buildinfo}"
}

verify_buildinfo_input_hash() {
  local input_file="$1"
  local buildinfo="$2"
  local label="${3:-${input_file}}"
  local input_sha

  if [[ ! -f "${input_file}" ]]; then
    echo "Missing current build input for ${label}: ${input_file}" >&2
    return 1
  fi
  input_sha="$(sha256sum "${input_file}" | awk '{print $1}')"
  require_buildinfo_line \
    "${buildinfo}" "${input_sha}  ${input_file}" "${label}"
}

verify_scone_artifact() {
  local artifact="$1"
  local label="${2:-${artifact}}"
  require_artifact_marker \
    "${artifact}" "${SCONE_RUNTIME_BUILD_MARKER}" "${label} SCONE runtime"
}

verify_tweezer_crypto_buildinfo() {
  local artifact="$1"
  local expected_variant="$2"
  local label="${3:-${artifact}}"
  local db_bench_artifact="${4:-}"
  local buildinfo="${artifact}.buildinfo"
  local expected_cycle_measurement=0
  local artifact_sha
  local db_bench_sha

  if [[ "${expected_variant}" == "measured" ]]; then
    expected_cycle_measurement=1
  elif [[ "${expected_variant}" != "performance" ]]; then
    echo "Unknown TWEEZER build variant for ${label}: ${expected_variant}" >&2
    return 1
  fi
  if [[ ! -f "${buildinfo}" ]]; then
    echo "Missing TWEEZER build provenance for ${label}: ${buildinfo}" >&2
    return 1
  fi
  grep -Fxq "source=${TWEEZER_ROOT}/Docker/tweezer" "${buildinfo}"
  grep -Fxq 'optimization=-O2' "${buildinfo}"
  grep -Fxq 'portable=1' "${buildinfo}"
  grep -Fxq "scone_runtime=${SCONE_RUNTIME_BUILD_MARKER}" "${buildinfo}"
  grep -Fxq 'crypto_flags=BLOCK_ENC,LOG_ENC,MEMTABLE,CACHE' "${buildinfo}"
  grep -Fxq "variant=${expected_variant}" "${buildinfo}"
  grep -Fxq "tweezer_crypto_cycle_measurement=${expected_cycle_measurement}" "${buildinfo}"
  grep -Fxq 'crypto_enabled=1' "${buildinfo}"
  grep -Fxq 'crypto_disassembly_verified=1' "${buildinfo}"
  grep -Fxq 'ycsb_value_generator=compressible_50' "${buildinfo}"
  grep -Fxq "shared_corpus_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}" "${buildinfo}"
  verify_buildinfo_input_hash \
    ${TWEEZER_ROOT}/Docker/tweezer/include/core/compressible_value_corpus.h \
    "${buildinfo}" "${label} corpus"
  verify_buildinfo_input_hash \
    ${TWEEZER_ROOT}/Docker/tweezer/include/core/core_workload.h \
    "${buildinfo}" "${label} workload header"
  verify_buildinfo_input_hash \
    ${TWEEZER_ROOT}/Docker/tweezer/ycsbc/core_workload.cc \
    "${buildinfo}" "${label} workload implementation"
  artifact_sha="$(sha256sum "${artifact}" | awk '{print $1}')"
  if ! grep -Fxq "ycsb_sha256=${artifact_sha}" "${buildinfo}"; then
    echo "TWEEZER YCSB binary does not match its build provenance for ${label}." >&2
    return 1
  fi
  if [[ -n "${db_bench_artifact}" ]]; then
    if [[ ! -x "${db_bench_artifact}" ]]; then
      echo "Missing matching TWEEZER db_bench for ${label}: ${db_bench_artifact}" >&2
      return 1
    fi
    db_bench_sha="$(sha256sum "${db_bench_artifact}" | awk '{print $1}')"
    if ! grep -Fxq "db_bench_sha256=${db_bench_sha}" "${buildinfo}"; then
      echo "TWEEZER db_bench does not match the YCSB build for ${label}." >&2
      return 1
    fi
  fi
  printf 'TWEEZER_CRYPTO_BUILD_OK label=%q variant=%q artifact=%q buildinfo=%q\n' \
    "${label}" "${expected_variant}" "${artifact}" "${buildinfo}"
}

require_scone_runtime_version() {
  local log_file="$1"
  local label="${2:-${log_file}}"
  local marker="SCONE version: ${SCONE_RUNTIME_VERSION_EXPECTED}"

  if ! grep -aFq "${marker}" "${log_file}"; then
    echo "Missing expected SCONE runtime version for ${label}: ${marker}" >&2
    return 1
  fi
  printf 'SCONE_RUNTIME_OK label=%q version=%q log=%q\n' \
    "${label}" "${SCONE_RUNTIME_VERSION_EXPECTED}" "${log_file}"
}
