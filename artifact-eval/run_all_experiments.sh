#!/usr/bin/env bash

set -euo pipefail
umask 0002

SCRIPT_PATH="$(readlink -f "${BASH_SOURCE[0]}")"
ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${ROOT_DIR}/experiment_common.sh"

CONTROLLER_ID="${CONTROLLER_ID:-paper-rerun-ratio50-mem96-cache114-total210-$(date +%Y%m%d_%H%M%S)}"
ONLINE_CPUS="$(getconf _NPROCESSORS_ONLN)"
DEFAULT_BUILD_JOBS="${ONLINE_CPUS}"
if (( DEFAULT_BUILD_JOBS > 36 )); then
  DEFAULT_BUILD_JOBS=36
fi
BUILD_JOBS="${BUILD_JOBS:-${DEFAULT_BUILD_JOBS}}"
TWEEZER_IMAGE_NAME="tweezer:0.0"
MIN_FREE_GIB="${MIN_FREE_GIB:-50}"
KEEP_DATABASES="${KEEP_DATABASES:-0}"
CONTROLLER_MOUNTED_APP_TMPFS=0

DO_BUILD=1
DO_RUN=1
ONLY_STAGE=all
START_STAGE=crypto

usage() {
  cat <<'EOF'
Usage: sudo ./run_all_experiments.sh [OPTIONS]

Builds and verifies pinned ratio-0.5 artifacts, then runs every paper suite.

Options:
  --skip-build       verify existing pinned artifacts, then run
  --build-only       build and verify, but do not run experiments
  --preflight-only   verify sources, host, and existing artifacts only
  --only STAGE       run only: crypto, epc, rocksdb, thread-scaling,
                     value-sizes, or filter (build still covers all artifacts)
  --from STAGE       run STAGE and every later stage in the fixed order:
                     crypto, rocksdb, thread-scaling, value-sizes, filter, epc
  -h, --help         show this help

Environment:
  KEEP_DATABASES=0   remove completed transient DB images (default); all logs,
                     raw samples, summaries, and database-size records remain
  KEEP_DATABASES=1   retain DB images (requires roughly 130 GiB more space)
EOF
}

while (( $# > 0 )); do
  case "$1" in
    --skip-build)
      DO_BUILD=0
      shift
      ;;
    --build-only)
      DO_RUN=0
      shift
      ;;
    --preflight-only)
      DO_BUILD=0
      DO_RUN=0
      shift
      ;;
    --only)
      if (( $# < 2 )); then
        echo "--only requires a stage name" >&2
        exit 2
      fi
      ONLY_STAGE="$2"
      shift 2
      ;;
    --from)
      if (( $# < 2 )); then
        echo "--from requires a stage name" >&2
        exit 2
      fi
      START_STAGE="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

case "${ONLY_STAGE}" in
  all|crypto|epc|rocksdb|thread-scaling|value-sizes|filter) ;;
  *)
    echo "Unknown stage for --only: ${ONLY_STAGE}" >&2
    exit 2
    ;;
esac
case "${START_STAGE}" in
  crypto|rocksdb|thread-scaling|value-sizes|filter|epc) ;;
  *)
    echo "Unknown stage for --from: ${START_STAGE}" >&2
    exit 2
    ;;
esac
if [[ "${ONLY_STAGE}" != all && "${START_STAGE}" != crypto ]]; then
  echo "--only and a non-default --from cannot be combined." >&2
  exit 2
fi
if [[ ! "${CONTROLLER_ID}" =~ ^[A-Za-z0-9._-]+$ ]]; then
  echo "CONTROLLER_ID may contain only letters, digits, dot, underscore, and dash." >&2
  exit 2
fi
if ! [[ "${BUILD_JOBS}" =~ ^[1-9][0-9]*$ && "${MIN_FREE_GIB}" =~ ^[0-9]+$ ]]; then
  echo "BUILD_JOBS must be positive and MIN_FREE_GIB must be non-negative." >&2
  exit 2
fi
case "${KEEP_DATABASES}" in
  0|1) ;;
  *)
    echo "KEEP_DATABASES must be 0 or 1." >&2
    exit 2
    ;;
esac

if (( EUID != 0 )); then
  sudo_args=()
  if (( DO_BUILD == 0 && DO_RUN == 1 )); then
    sudo_args+=(--skip-build)
  elif (( DO_BUILD == 0 && DO_RUN == 0 )); then
    sudo_args+=(--preflight-only)
  elif (( DO_BUILD == 1 && DO_RUN == 0 )); then
    sudo_args+=(--build-only)
  fi
  if [[ "${ONLY_STAGE}" != all ]]; then
    sudo_args+=(--only "${ONLY_STAGE}")
  fi
  if [[ "${START_STAGE}" != crypto ]]; then
    sudo_args+=(--from "${START_STAGE}")
  fi
  echo "Requesting sudo once for Docker, EPC reservation, systemd scopes, monitors, and page-cache drops." >&2
  exec sudo env \
    CONTROLLER_ID="${CONTROLLER_ID}" \
    BUILD_JOBS="${BUILD_JOBS}" \
    TWEEZER_IMAGE_NAME="${TWEEZER_IMAGE_NAME}" \
    MIN_FREE_GIB="${MIN_FREE_GIB}" \
    KEEP_DATABASES="${KEEP_DATABASES}" \
    "${SCRIPT_PATH}" "${sudo_args[@]}"
fi

CONTROLLER_ROOT="${ROOT_DIR}/controller_runs/${CONTROLLER_ID}"
exec 9>"/tmp/needledb-paper-rerun.lock"
if ! flock -n 9; then
  echo "Another full benchmark controller holds /tmp/needledb-paper-rerun.lock." >&2
  exit 1
fi
if [[ -e "${CONTROLLER_ROOT}" ]]; then
  echo "Refusing to reuse controller directory: ${CONTROLLER_ROOT}" >&2
  exit 1
fi
mkdir -p "${CONTROLLER_ROOT}/logs"

OWNER_UID="${SUDO_UID:-0}"
OWNER_GID="${SUDO_GID:-0}"
CREATED_PATHS=("${CONTROLLER_ROOT}")

register_path() {
  CREATED_PATHS+=("$1")
}

fix_ownership() {
  local path
  if [[ "${OWNER_UID}" == 0 ]]; then
    return
  fi
  for path in "${CREATED_PATHS[@]}"; do
    if [[ -e "${path}" ]]; then
      chown -R "${OWNER_UID}:${OWNER_GID}" "${path}" 2>/dev/null || true
    fi
  done
}

release_controller_tmpfs() {
  if (( CONTROLLER_MOUNTED_APP_TMPFS == 1 )); then
    sync
    if umount "${TWEEZER_TMPFS_DIR_DEFAULT}"; then
      echo "TWEEZER_TMPFS_RELEASED directory=${TWEEZER_TMPFS_DIR_DEFAULT}"
    else
      echo "Warning: could not unmount controller-created ${TWEEZER_TMPFS_DIR_DEFAULT} tmpfs." >&2
    fi
  fi
}

finish() {
  local status=$?
  trap - EXIT
  fix_ownership
  release_controller_tmpfs
  if (( status == 0 )); then
    echo "CONTROLLER_COMPLETE id=${CONTROLLER_ID} logs=${CONTROLLER_ROOT}"
  else
    echo "CONTROLLER_FAILED id=${CONTROLLER_ID} status=${status} logs=${CONTROLLER_ROOT}" >&2
  fi
  exit "${status}"
}
trap finish EXIT

run_as_owner() {
  if [[ "${OWNER_UID}" != 0 ]]; then
    sudo -u "#${OWNER_UID}" -g "#${OWNER_GID}" -- "$@"
  else
    "$@"
  fi
}

run_logged() {
  local label="$1"
  shift
  local log="${CONTROLLER_ROOT}/logs/${label}.log"
  echo "STEP_BEGIN name=${label} log=${log}"
  # Keep this as a simple command. Putting a shell function in `if ! ...`
  # suppresses Bash's errexit behavior inside that function and can mask a
  # failed preflight check when a later command happens to succeed.
  "$@" > >(tee "${log}") 2>&1
  echo "STEP_END name=${label}"
}

stage_selected() {
  local requested_stage="$1"
  local stage
  local start_seen=0

  if [[ "${ONLY_STAGE}" != all ]]; then
    [[ "${ONLY_STAGE}" == "${requested_stage}" ]]
    return
  fi
  for stage in crypto rocksdb thread-scaling value-sizes filter epc; do
    if [[ "${stage}" == "${START_STAGE}" ]]; then
      start_seen=1
    fi
    if [[ "${stage}" == "${requested_stage}" ]]; then
      (( start_seen == 1 ))
      return
    fi
  done
  return 1
}

remove_completed_database_path() {
  local stage_root="$1"
  local target="$2"

  if [[ "${target}" != "${stage_root}/"* ]]; then
    echo "Refusing database cleanup outside stage root: ${target}" >&2
    return 1
  fi
  if [[ -e "${target}" || -L "${target}" ]]; then
    rm -rf -- "${target}"
    echo "TRANSIENT_DATABASE_REMOVED path=${target} recoverable=0"
  fi
}

source_preflight() {
  local headers=(
    "${YCSB_ROOT}/core/compressible_value_corpus.h"
    "${TWEEZER_ROOT}/Docker/tweezer/include/core/compressible_value_corpus.h"
    "${AUTHBEKV_DIR}/Enclave/YCSB-C/core/compressible_value_corpus.h"
  )
  local expected_sha=""
  local header
  local actual_sha
  local canonical_workload_dir="${WORKLOAD_DIR}"
  local authbekv_workload_dirs=(
    "${AUTHBEKV_DIR}/Enclave/YCSB-C/workloads"
  )
  local workload
  local workload_dir
  local canonical_sha

  if (( ROCKSDB_BLOCK_CACHE_MIB_DEFAULT != 114 \
        || ROCKSDB_BLOCK_CACHE_BYTES_DEFAULT != 119537664 \
        || TOTAL_MEMTABLE_MIB_DEFAULT + ROCKSDB_BLOCK_CACHE_MIB_DEFAULT \
           != TOTAL_STORAGE_MEMORY_MIB_DEFAULT )); then
    echo "Invalid equal-memory defaults: memtable=${TOTAL_MEMTABLE_MIB_DEFAULT} MiB block_cache=${ROCKSDB_BLOCK_CACHE_MIB_DEFAULT} MiB total=${TOTAL_STORAGE_MEMORY_MIB_DEFAULT} MiB." >&2
    return 1
  fi
  echo "STORAGE_MEMORY_BUDGET_OK authbekv_splinterdb_clockcache_mib=${TOTAL_STORAGE_MEMORY_MIB_DEFAULT} rocksdb_tweezer_memtable_mib=${TOTAL_MEMTABLE_MIB_DEFAULT} rocksdb_tweezer_block_cache_mib=${ROCKSDB_BLOCK_CACHE_MIB_DEFAULT}"

  for header in "${headers[@]}"; do
    if [[ ! -f "${header}" ]]; then
      echo "Missing shared-corpus header: ${header}" >&2
      return 1
    fi
    actual_sha="$(sha256sum "${header}" | awk '{print $1}')"
    echo "SOURCE_CORPUS path=${header} sha256=${actual_sha}"
    if [[ -z "${expected_sha}" ]]; then
      expected_sha="${actual_sha}"
    elif [[ "${actual_sha}" != "${expected_sha}" ]]; then
      echo "The three value-generator corpus headers are not identical." >&2
      return 1
    fi
  done
  if [[ "${expected_sha}" != "${VALUE_GENERATOR_CORPUS_SHA256}" ]]; then
    echo "Shared-corpus hash is not the pinned latest generator: ${expected_sha}" >&2
    return 1
  fi
  echo "SOURCE_CORPUS_PIN_OK sha256=${expected_sha}"

  for source_file in \
    ${YCSB_ROOT}/core/core_workload.cc \
    ${TWEEZER_ROOT}/Docker/tweezer/ycsbc/core_workload.cc \
    ${AUTHBEKV_DIR}/Enclave/YCSB-C/core/core_workload.cpp; do
    grep -Fq "${VALUE_GENERATOR_STATIC_MARKER}" "${source_file}"
    grep -Fq 'shared_corpus_bytes=' "${source_file}"
    grep -Fq 'corpus_instances=1' "${source_file}"
    echo "SOURCE_GENERATOR_OK path=${source_file}"
  done

  # Native RocksDB, TWEEZER, and SplinterDB parse the canonical files. The
  # AuthBKV enclave selects an embedded property table by basename; keep both
  # checked-in AuthBKV copies byte-identical so the documented inputs cannot
  # silently drift from the other systems.
  for workload in \
    load.spec workloada.spec workloadb.spec workloadc.spec \
    workloadd.spec workloade.spec workloadf.spec; do
    if [[ ! -f "${canonical_workload_dir}/${workload}" ]]; then
      echo "Missing canonical workload: ${canonical_workload_dir}/${workload}" >&2
      return 1
    fi
    canonical_sha="$(sha256sum "${canonical_workload_dir}/${workload}" | awk '{print $1}')"
    echo "WORKLOAD_CANONICAL name=${workload} sha256=${canonical_sha}"
    for workload_dir in "${authbekv_workload_dirs[@]}"; do
      if [[ ! -f "${workload_dir}/${workload}" ]]; then
        echo "Missing AuthBKV workload copy: ${workload_dir}/${workload}" >&2
        return 1
      fi
      actual_sha="$(sha256sum "${workload_dir}/${workload}" | awk '{print $1}')"
      if [[ "${actual_sha}" != "${canonical_sha}" ]]; then
        echo "AuthBKV workload differs from canonical input: ${workload_dir}/${workload}" >&2
        return 1
      fi
      echo "WORKLOAD_COPY_OK name=${workload} path=${workload_dir}/${workload} sha256=${actual_sha}"
    done
  done

  local authbekv_ycsb_source="${AUTHBEKV_DIR}/Enclave/YCSB-C/ycsbc.cpp"
  local authbekv_properties_source="${AUTHBEKV_DIR}/Enclave/YCSB-C/core/properties.h"
  grep -Fq 'workload.props.Load(spec_name);' "${authbekv_ycsb_source}"
  for workload in \
    load.spec workloada.spec workloadb.spec workloadc.spec \
    workloadd.spec workloade.spec workloadf.spec; do
    grep -Fq "type == \"${workload}\"" "${authbekv_properties_source}"
  done
  echo "AUTHBEKV_WORKLOAD_MAPPING_OK mode=embedded_by_basename specs=load,A,B,C,D,E,F"

  grep -Fq '#define CORE_NUM_MEMTABLES (4)' \
    ${SPLINTERDB_BASELINE_ROOT}/src/core.c
  grep -Fq '#define TRUNK_NUM_MEMTABLES (4)' \
    ${AUTHBEKV_DIR}/Common/splinterdb/src/trunk.c
  echo "MEMTABLE_SLOT_COUNT_OK authbekv=4 splinterdb=4"

  for measurement_source in \
    ${TWEEZER_ROOT}/Docker/tweezer/sgx/hmac.cc \
    ${TWEEZER_ROOT}/Docker/tweezer/sgx/enc_dec.cc \
    ${TWEEZER_ROOT}/Docker/tweezer/db/db_impl/db_impl.cc; do
    grep -Fq '#ifdef TWEEZER_CRYPTO_CYCLE_MEASUREMENT' "${measurement_source}"
    echo "TWEEZER_MEASUREMENT_GUARD_OK path=${measurement_source}"
  done

  run_as_owner "${ROOT_DIR}/four-systems/test_ratio50_corpus.sh"
}

prepare_host() {
  local filesystem_type
  local command_name

  for command_name in findmnt mount mountpoint; do
    if ! command -v "${command_name}" >/dev/null 2>&1; then
      echo "Missing required command before TWEEZER tmpfs setup: ${command_name}" >&2
      return 1
    fi
  done

  mkdir -p "${TWEEZER_TMPFS_DIR_DEFAULT}"
  if mountpoint -q "${TWEEZER_TMPFS_DIR_DEFAULT}"; then
    filesystem_type="$(findmnt -n -o FSTYPE -T "${TWEEZER_TMPFS_DIR_DEFAULT}")"
    if [[ "${filesystem_type}" != "tmpfs" ]]; then
      echo "${TWEEZER_TMPFS_DIR_DEFAULT} is already a ${filesystem_type} mount; expected tmpfs." >&2
      return 1
    fi
    echo "TWEEZER_TMPFS_REUSED directory=${TWEEZER_TMPFS_DIR_DEFAULT}"
  else
    mount -t tmpfs -o "size=${TWEEZER_TMPFS_SIZE_DEFAULT}" \
      tmpfs "${TWEEZER_TMPFS_DIR_DEFAULT}"
    CONTROLLER_MOUNTED_APP_TMPFS=1
    echo "TWEEZER_TMPFS_MOUNTED directory=${TWEEZER_TMPFS_DIR_DEFAULT} size=${TWEEZER_TMPFS_SIZE_DEFAULT}"
  fi
  require_tweezer_tmpfs
}

host_preflight() {
  local command_name
  for command_name in \
    awk bpftrace docker fallocate findmnt flock g++ install iostat ldd make \
    mount mountpoint mpstat numactl objcopy objdump pidstat python3 readelf \
    readlink sha256sum strings systemd-run taskset tee umount; do
    if ! command -v "${command_name}" >/dev/null 2>&1; then
      echo "Missing required command: ${command_name}" >&2
      return 1
    fi
  done
  if ! docker info >/dev/null 2>&1; then
    echo "Cannot access the Docker daemon as root." >&2
    return 1
  fi
  if ! docker image inspect "${TWEEZER_IMAGE_NAME}" >/dev/null 2>&1; then
    echo "Missing pinned Tweezer/SCONE build image: ${TWEEZER_IMAGE_NAME}" >&2
    return 1
  fi
  if [[ ! -e /dev/sgx/enclave && ! -c /dev/sgx && ! -c /dev/sgx_enclave && ! -c /dev/isgx ]]; then
    echo "No SGX enclave device found." >&2
    return 1
  fi
  if [[ ! -w /proc/sys/vm/drop_caches ]]; then
    echo "Root cannot write /proc/sys/vm/drop_caches." >&2
    return 1
  fi
  require_tweezer_tmpfs

  local available_kib
  local minimum_kib=$((MIN_FREE_GIB * 1024 * 1024))
  available_kib="$(df -Pk "${ROOT_DIR}" | awk 'NR == 2 {print $4}')"
  if (( available_kib < minimum_kib )); then
    echo "Warning: only $((available_kib / 1024 / 1024)) GiB is free; ${MIN_FREE_GIB} GiB is recommended." >&2
  fi
  echo "HOST_PREFLIGHT_OK free_gib=$((available_kib / 1024 / 1024))"
}

build_artifacts() {
  run_logged build-authbekv-performance \
    run_as_owner env \
      BUILD_JOBS="${BUILD_JOBS}" \
      MAKEFLAGS= \
      AUTHBEKV_DIR=${AUTHBEKV_DIR} \
      AUTHBEKV_MEASUREMENT=0 \
      ENCLAVE_PROFILE=tweezer \
      AUTHBEKV_RATIO50_OUTPUT_DIR="${EVAL_BIN_DIR}" \
      AUTHBEKV_RATIO50_OUTPUT_APP="${AUTHBEKV_RATIO50_TWEEZER_APP}" \
      AUTHBEKV_RATIO50_OUTPUT_ENCLAVE="${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" \
      "${ROOT_DIR}/four-systems/build_authbekv_ratio50.sh"

  run_logged build-authbekv-measured \
    run_as_owner env \
      BUILD_JOBS="${BUILD_JOBS}" \
      MAKEFLAGS= \
      AUTHBEKV_DIR=${AUTHBEKV_DIR} \
      AUTHBEKV_MEASUREMENT=1 \
      ENCLAVE_PROFILE=tweezer \
      AUTHBEKV_RATIO50_OUTPUT_DIR="${EVAL_BIN_DIR}" \
      AUTHBEKV_RATIO50_OUTPUT_APP="${AUTHBEKV_RATIO50_MEASURED_APP}" \
      AUTHBEKV_RATIO50_OUTPUT_ENCLAVE="${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}" \
      "${ROOT_DIR}/four-systems/build_authbekv_ratio50.sh"

  run_logged build-authbekv-epc \
    run_as_owner env \
      BUILD_JOBS="${BUILD_JOBS}" \
      MAKEFLAGS= \
      AUTHBEKV_DIR=${AUTHBEKV_DIR} \
      AUTHBEKV_MEASUREMENT=0 \
      ENCLAVE_PROFILE=epc \
      AUTHBEKV_RATIO50_OUTPUT_DIR="${EVAL_BIN_DIR}" \
      AUTHBEKV_RATIO50_OUTPUT_APP="${AUTHBEKV_RATIO50_EPC_APP}" \
      AUTHBEKV_RATIO50_OUTPUT_ENCLAVE="${AUTHBEKV_RATIO50_EPC_ENCLAVE}" \
      "${ROOT_DIR}/four-systems/build_authbekv_ratio50.sh"

  run_logged build-filter \
    run_as_owner env \
      BUILD_JOBS="${BUILD_JOBS}" \
      MAKEFLAGS= \
      AUTHBEKV_DIR=${AUTHBEKV_DIR} \
      FILTER_OUTPUT_APP="${FILTER_RATIO50_APP}" \
      FILTER_OUTPUT_ENCLAVE="${FILTER_RATIO50_ENCLAVE}" \
      "${ROOT_DIR}/four-systems/build_filter_enclave.sh"

  run_logged build-splinterdb-baseline \
    run_as_owner env \
      BUILD_JOBS="${BUILD_JOBS}" \
      "${ROOT_DIR}/four-systems/build_splinterdb_baseline.sh"

  run_logged build-splinterdb \
    run_as_owner env \
      BUILD_JOBS="${BUILD_JOBS}" \
      MAKEFLAGS= \
      YCSB_DIR=${YCSB_ROOT} \
      OUTPUT_BIN="${SPLINTERDB_RATIO50_BIN}" \
      SPLINTER_ROOT=${SPLINTERDB_BASELINE_ROOT} \
      SPLINTER_INCLUDE_DIR=${SPLINTERDB_BASELINE_ROOT}/include \
      SPLINTER_LIB_DIR=${SPLINTERDB_BASELINE_ROOT}/build/release/lib \
      "${ROOT_DIR}/four-systems/build_splinterdb_ratio50_ycsb.sh"

  run_logged build-rocksdb-6.14.5 \
    run_as_owner env \
      BUILD_JOBS="${BUILD_JOBS}" \
      CXX=g++ \
      "${ROOT_DIR}/four-systems/build_rocksdb_6_14_5.sh"

  run_logged build-rocksdb \
    run_as_owner env \
      BUILD_JOBS="${BUILD_JOBS}" \
      CXX=g++ \
      ROCKSDB_DIR=${ROCKSDB_6_14_5_DIR} \
      YCSB_SOURCE_DIR=${TWEEZER_ROOT}/Docker/tweezer \
      OUTPUT_DIR="${EVAL_BIN_DIR}" \
      OUTPUT_BIN="${ROCKSDB_RATIO50_BIN}" \
      YCSB_VALUE_GENERATOR=compressible_50 \
      "${ROOT_DIR}/four-systems/build_native_rocksdb_6_14_5_ycsb.sh"

  run_logged build-tweezer-performance \
    env \
      BUILD_JOBS="${BUILD_JOBS}" \
      TWEEZER_IMAGE_NAME="${TWEEZER_IMAGE_NAME}" \
      TWEEZER_SOURCE_ROOT=${TWEEZER_ROOT}/Docker/tweezer \
      TWEEZER_GPERFTOOLS_ROOT=${TWEEZER_ROOT}/Docker/gperftools \
      TWEEZER_RATIO50_OUTPUT_DIR="${EVAL_BIN_DIR}" \
      TWEEZER_RATIO50_OUTPUT_BIN="${TWEEZER_RATIO50_BIN}" \
      TWEEZER_RATIO50_OUTPUT_DB_BENCH="${TWEEZER_RATIO50_DB_BENCH}" \
      TWEEZER_CRYPTO_CYCLE_MEASUREMENT=0 \
      OPTIMIZE_LEVEL=-O2 \
      "${ROOT_DIR}/four-systems/build_tweezer_ratio50_ycsb.sh"

  run_logged build-tweezer-measured \
    env \
      BUILD_JOBS="${BUILD_JOBS}" \
      TWEEZER_IMAGE_NAME="${TWEEZER_IMAGE_NAME}" \
      TWEEZER_SOURCE_ROOT=${TWEEZER_ROOT}/Docker/tweezer \
      TWEEZER_GPERFTOOLS_ROOT=${TWEEZER_ROOT}/Docker/gperftools \
      TWEEZER_RATIO50_OUTPUT_DIR="${EVAL_BIN_DIR}" \
      TWEEZER_RATIO50_OUTPUT_BIN="${TWEEZER_RATIO50_MEASURED_BIN}" \
      TWEEZER_RATIO50_OUTPUT_DB_BENCH="${TWEEZER_RATIO50_MEASURED_DB_BENCH}" \
      TWEEZER_CRYPTO_CYCLE_MEASUREMENT=1 \
      OPTIMIZE_LEVEL=-O2 \
      "${ROOT_DIR}/four-systems/build_tweezer_ratio50_ycsb.sh"
}

artifact_preflight() {
  local executable
  local required_dependency
  local splinter_link_map
  local pair_preflight_env=(
    env
    "AUTHBEKV_DIR=${AUTHBEKV_DIR}"
    "AUTHBEKV_CONFIG=${AUTHBEKV_DIR}/Enclave/Enclave.tweezer.config.xml"
    "EPC_LIMITER=${AUTHBEKV_DIR}/with_sgx_epc_limit.sh"
    "AUTHBEKV_APP=${AUTHBEKV_RATIO50_TWEEZER_APP}"
    "AUTHBEKV_ENCLAVE=${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}"
    "AUTHBEKV_EXPECTED_APP_SHA256="
    "AUTHBEKV_EXPECTED_ENCLAVE_SHA256="
    "AUTHBEKV_CACHE_MB=${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}"
    "AUTHBEKV_MEMTABLE_MB=${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}"
    "AUTHBEKV_DISK_GB=20"
    "AUTHBEKV_FANOUT=5"
    "AUTHBEKV_MAX_BRANCHES=16"
    "AUTHBEKV_EXPECTED_HEAP_HEX=${AUTHBEKV_TWEEZER_HEAP_HEX}"
    "AUTHBEKV_REQUIRED_TCS=${AUTHBEKV_TWEEZER_TCS}"
    "TWEEZER_BIN=${TWEEZER_RATIO50_BIN}"
    "TWEEZER_DB_BENCH=${TWEEZER_RATIO50_DB_BENCH}"
    "TWEEZER_EXPECTED_BIN_SHA256="
    "TWEEZER_EXPECTED_DB_BENCH_SHA256="
    "WORKLOAD_DIR=${WORKLOAD_DIR}"
    "SCONE_HEAP=${TWEEZER_SCONE_HEAP_DEFAULT}"
    "SCONE_TCS=${TWEEZER_SCONE_TCS_DEFAULT}"
    "SCONE_QUEUES=${TWEEZER_SCONE_QUEUES_DEFAULT}"
    "SCONE_SLOTS=${TWEEZER_SCONE_SLOTS_DEFAULT}"
    "TWEEZER_BLOCK_CACHE_BYTES=${TWEEZER_BLOCK_CACHE_BYTES_DEFAULT}"
    "TWEEZER_WRITE_BUFFER_BYTES=${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}"
    "TWEEZER_WRITE_BUFFER_COUNT=${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}"
    "TWEEZER_UNTRUSTED_MEMORY_FILE=${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}"
    "TWEEZER_UNTRUSTED_MEMORY_SIZE=${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}"
    "EPC_LEAVE_GIB=0.25"
    "MEMORY_MAX=1536M"
    "CPU_SET=0-35"
    "NUMA_NODE=0"
    "EPC_RESERVE_CPU_NODE=1"
  )
  for executable in \
    "${AUTHBEKV_RATIO50_TWEEZER_APP}" \
    "${AUTHBEKV_RATIO50_MEASURED_APP}" \
    "${SPLINTERDB_RATIO50_BIN}" \
    "${ROCKSDB_RATIO50_BIN}" \
    "${TWEEZER_RATIO50_BIN}" \
    "${TWEEZER_RATIO50_DB_BENCH}" \
    "${TWEEZER_RATIO50_MEASURED_BIN}" \
    "${TWEEZER_RATIO50_MEASURED_DB_BENCH}" \
    "${FILTER_RATIO50_APP}"; do
    if [[ ! -x "${executable}" ]]; then
      echo "Missing executable artifact: ${executable}" >&2
      return 1
    fi
  done

  for required_dependency in \
    ${SPLINTERDB_BASELINE_ROOT}/build/release/lib/libsplinterdb.so \
    ${ROCKSDB_6_14_5_DIR}/librocksdb.a \
    ${ROCKSDB_6_14_5_DIR}/db_bench; do
    if [[ ! -f "${required_dependency}" ]]; then
      echo "Missing pinned runtime/build dependency: ${required_dependency}" >&2
      return 1
    fi
  done
  splinter_link_map="$(
    LD_LIBRARY_PATH=${SPLINTERDB_BASELINE_ROOT}/build/release/lib \
      ldd "${SPLINTERDB_RATIO50_BIN}"
  )"
  grep -Fq "libsplinterdb.so => ${SPLINTERDB_BASELINE_ROOT}/build/release/lib/libsplinterdb.so" \
    <<<"${splinter_link_map}"
  if grep -q rocksdb <<<"${splinter_link_map}"; then
    echo "The SplinterDB YCSB driver should not link RocksDB." >&2
    return 1
  fi
  grep -Fq '#define ROCKSDB_MAJOR 6' \
    ${ROCKSDB_6_14_5_DIR}/include/rocksdb/version.h
  grep -Fq '#define ROCKSDB_MINOR 14' \
    ${ROCKSDB_6_14_5_DIR}/include/rocksdb/version.h
  grep -Fq '#define ROCKSDB_PATCH 5' \
    ${ROCKSDB_6_14_5_DIR}/include/rocksdb/version.h
  echo "PINNED_DEPENDENCIES_OK splinterdb=exact rocksdb=6.14.5"

  verify_ratio50_artifact "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" "AuthBKV performance enclave"
  verify_ratio50_artifact "${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}" "AuthBKV measured enclave"
  verify_ratio50_artifact "${AUTHBEKV_RATIO50_EPC_ENCLAVE}" "AuthBKV EPC-profile enclave"
  verify_ratio50_artifact "${SPLINTERDB_RATIO50_BIN}" "SplinterDB"
  verify_ratio50_artifact "${ROCKSDB_RATIO50_BIN}" "RocksDB"
  verify_ratio50_artifact "${TWEEZER_RATIO50_BIN}" "TWEEZER performance"
  verify_ratio50_artifact "${TWEEZER_RATIO50_MEASURED_BIN}" "TWEEZER measured"
  verify_ratio50_artifact "${FILTER_RATIO50_ENCLAVE}" "filter enclave"
  require_artifact_marker "${ROCKSDB_RATIO50_BIN}" \
    '#YCSB_ROCKSDB_OPTIONS_APPLIED' "RocksDB runtime-option reporting"
  require_artifact_marker "${TWEEZER_RATIO50_BIN}" \
    '#YCSB_ROCKSDB_OPTIONS_APPLIED' "TWEEZER performance runtime-option reporting"
  require_artifact_marker "${TWEEZER_RATIO50_MEASURED_BIN}" \
    '#YCSB_ROCKSDB_OPTIONS_APPLIED' "TWEEZER measured runtime-option reporting"

  verify_buildinfo_artifact_hash \
    "${AUTHBEKV_RATIO50_TWEEZER_APP}" "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}.buildinfo" \
    "AuthBKV performance app"
  verify_buildinfo_artifact_hash \
    "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}.buildinfo" \
    "AuthBKV performance enclave"
  verify_buildinfo_artifact_hash \
    "${AUTHBEKV_RATIO50_MEASURED_APP}" \
    "${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}.buildinfo" "AuthBKV measured app"
  verify_buildinfo_artifact_hash \
    "${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}" \
    "${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}.buildinfo" "AuthBKV measured enclave"
  verify_buildinfo_artifact_hash \
    "${AUTHBEKV_RATIO50_EPC_APP}" \
    "${AUTHBEKV_RATIO50_EPC_ENCLAVE}.buildinfo" "AuthBKV EPC-profile app"
  verify_buildinfo_artifact_hash \
    "${AUTHBEKV_RATIO50_EPC_ENCLAVE}" \
    "${AUTHBEKV_RATIO50_EPC_ENCLAVE}.buildinfo" "AuthBKV EPC-profile enclave"
  verify_buildinfo_artifact_hash \
    "${SPLINTERDB_RATIO50_BIN}" "${SPLINTERDB_RATIO50_BIN}.buildinfo" \
    "SplinterDB YCSB"
  verify_buildinfo_artifact_hash \
    "${ROCKSDB_RATIO50_BIN}" "${ROCKSDB_RATIO50_BIN}.buildinfo" \
    "RocksDB YCSB"
  verify_buildinfo_artifact_hash \
    "${FILTER_RATIO50_APP}" "${FILTER_RATIO50_ENCLAVE}.buildinfo" \
    "filter app"
  verify_buildinfo_artifact_hash \
    "${FILTER_RATIO50_ENCLAVE}" "${FILTER_RATIO50_ENCLAVE}.buildinfo" \
    "filter enclave"

  local auth_performance_buildinfo="${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}.buildinfo"
  local auth_measured_buildinfo="${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}.buildinfo"
  local auth_epc_buildinfo="${AUTHBEKV_RATIO50_EPC_ENCLAVE}.buildinfo"
  local splinter_buildinfo="${SPLINTERDB_RATIO50_BIN}.buildinfo"
  local rocksdb_buildinfo="${ROCKSDB_RATIO50_BIN}.buildinfo"
  local filter_buildinfo="${FILTER_RATIO50_ENCLAVE}.buildinfo"
  local auth_source=${AUTHBEKV_DIR}
  local splinter_ycsb_source=${YCSB_ROOT}
  local tweezer_ycsb_source=${TWEEZER_ROOT}/Docker/tweezer
  local buildinfo

  for buildinfo in "${auth_performance_buildinfo}" "${auth_measured_buildinfo}" \
      "${auth_epc_buildinfo}"; do
    require_buildinfo_line "${buildinfo}" "source=${auth_source}" "AuthBKV"
    require_buildinfo_line "${buildinfo}" 'optimization=-Ofast' "AuthBKV"
    require_buildinfo_line "${buildinfo}" 'sgx_mode=HW' "AuthBKV"
    require_buildinfo_line "${buildinfo}" 'sgx_debug=1' "AuthBKV"
    require_buildinfo_line "${buildinfo}" 'ycsb_value_generator=compressible_50' "AuthBKV"
    require_buildinfo_line "${buildinfo}" \
      "shared_corpus_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}" "AuthBKV"
    verify_buildinfo_input_hash \
      "${auth_source}/Enclave/YCSB-C/core/compressible_value_corpus.h" \
      "${buildinfo}" "AuthBKV corpus"
    verify_buildinfo_input_hash \
      "${auth_source}/Enclave/YCSB-C/core/core_workload.h" \
      "${buildinfo}" "AuthBKV workload header"
    verify_buildinfo_input_hash \
      "${auth_source}/Enclave/YCSB-C/core/core_workload.cpp" \
      "${buildinfo}" "AuthBKV workload implementation"
  done
  require_buildinfo_line "${auth_performance_buildinfo}" \
    'variant=performance' "AuthBKV performance"
  require_buildinfo_line "${auth_performance_buildinfo}" \
    'needledb_measurement=0' "AuthBKV performance"
  require_buildinfo_line "${auth_measured_buildinfo}" \
    'variant=measured' "AuthBKV measured"
  require_buildinfo_line "${auth_measured_buildinfo}" \
    'needledb_measurement=1' "AuthBKV measured"
  require_buildinfo_line "${auth_performance_buildinfo}" \
    'enclave_profile=tweezer' "AuthBKV performance"
  require_buildinfo_line "${auth_measured_buildinfo}" \
    'enclave_profile=tweezer' "AuthBKV measured"
  require_buildinfo_line "${auth_epc_buildinfo}" \
    'variant=performance' "AuthBKV EPC profile"
  require_buildinfo_line "${auth_epc_buildinfo}" \
    'needledb_measurement=0' "AuthBKV EPC profile"
  require_buildinfo_line "${auth_epc_buildinfo}" \
    'enclave_profile=epc' "AuthBKV EPC profile"

  require_buildinfo_line "${splinter_buildinfo}" \
    "source=${splinter_ycsb_source}" "SplinterDB"
  require_buildinfo_line "${splinter_buildinfo}" \
    "splinter_source=${SPLINTERDB_BASELINE_ROOT}" \
    "SplinterDB"
  require_buildinfo_line "${splinter_buildinfo}" \
    "splinter_shared_library=${SPLINTERDB_BASELINE_ROOT}/build/release/lib/libsplinterdb.so" \
    "SplinterDB"
  require_buildinfo_line "${splinter_buildinfo}" 'rocksdb_adapter=0' "SplinterDB"
  require_buildinfo_line "${splinter_buildinfo}" 'optimization=-Ofast' "SplinterDB"
  require_buildinfo_line "${splinter_buildinfo}" \
    'ycsb_value_generator=compressible_50' "SplinterDB"
  require_buildinfo_line "${splinter_buildinfo}" \
    "shared_corpus_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}" "SplinterDB"
  verify_buildinfo_input_hash \
    "${splinter_ycsb_source}/core/compressible_value_corpus.h" \
    "${splinter_buildinfo}" "SplinterDB corpus"
  verify_buildinfo_input_hash \
    "${splinter_ycsb_source}/core/core_workload.h" \
    "${splinter_buildinfo}" "SplinterDB workload header"
  verify_buildinfo_input_hash \
    "${splinter_ycsb_source}/core/core_workload.cc" \
    "${splinter_buildinfo}" "SplinterDB workload implementation"
  verify_buildinfo_input_hash \
    ${SPLINTERDB_BASELINE_ROOT}/build/release/lib/libsplinterdb.so \
    "${splinter_buildinfo}" "SplinterDB shared library"

  require_buildinfo_line "${rocksdb_buildinfo}" \
    "rocksdb_source=${ROCKSDB_6_14_5_DIR}" \
    "RocksDB"
  require_buildinfo_line "${rocksdb_buildinfo}" \
    "ycsb_source=${tweezer_ycsb_source}" "RocksDB"
  require_buildinfo_line "${rocksdb_buildinfo}" 'optimization=-O3' "RocksDB"
  require_buildinfo_line "${rocksdb_buildinfo}" \
    'ycsb_value_generator=compressible_50' "RocksDB"
  verify_buildinfo_input_hash \
    ${ROCKSDB_6_14_5_DIR}/include/rocksdb/version.h \
    "${rocksdb_buildinfo}" "RocksDB version header"
  verify_buildinfo_input_hash \
    ${ROCKSDB_6_14_5_DIR}/librocksdb.a \
    "${rocksdb_buildinfo}" "RocksDB static library"
  verify_buildinfo_input_hash \
    ${ROCKSDB_6_14_5_DIR}/db_bench \
    "${rocksdb_buildinfo}" "RocksDB db_bench"
  verify_buildinfo_input_hash \
    "${tweezer_ycsb_source}/include/core/compressible_value_corpus.h" \
    "${rocksdb_buildinfo}" "RocksDB corpus"
  verify_buildinfo_input_hash \
    "${tweezer_ycsb_source}/include/core/core_workload.h" \
    "${rocksdb_buildinfo}" "RocksDB workload header"
  verify_buildinfo_input_hash \
    "${tweezer_ycsb_source}/ycsbc/core_workload.cc" \
    "${rocksdb_buildinfo}" "RocksDB workload implementation"

  require_buildinfo_line "${filter_buildinfo}" \
    "source=${auth_source}" "filter"
  require_buildinfo_line "${filter_buildinfo}" \
    'variant=filter_microbenchmark' "filter"
  require_buildinfo_line "${filter_buildinfo}" 'optimization=-Ofast' "filter"
  require_buildinfo_line "${filter_buildinfo}" 'sgx_mode=HW' "filter"
  require_buildinfo_line "${filter_buildinfo}" 'sgx_debug=1' "filter"
  require_buildinfo_line "${filter_buildinfo}" 'needledb_measurement=1' "filter"
  require_buildinfo_line "${filter_buildinfo}" 'filter_heap=8GiB' "filter"
  require_buildinfo_line "${filter_buildinfo}" 'enclave_profile=default' "filter"
  require_buildinfo_line "${filter_buildinfo}" \
    'ycsb_generator_compiled_but_not_used=compressible_50' "filter"
  verify_buildinfo_input_hash \
    "${auth_source}/Enclave/Enclave.config.xml" \
    "${filter_buildinfo}" "filter enclave configuration"
  verify_buildinfo_input_hash \
    "${auth_source}/Common/splinterdb/tests/functional/filter_test.c" \
    "${filter_buildinfo}" "filter benchmark implementation"
  verify_buildinfo_input_hash \
    "${auth_source}/Common/splinterdb/src/routing_filter.c" \
    "${filter_buildinfo}" "routing-filter implementation"

  reject_artifact_marker "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" \
    "${AUTHBEKV_MEASUREMENT_MARKER}" "AuthBKV performance enclave"
  require_artifact_marker "${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}" \
    "${AUTHBEKV_MEASUREMENT_MARKER}" "AuthBKV measured enclave"
  reject_artifact_marker "${TWEEZER_RATIO50_BIN}" \
    "${TWEEZER_MEASUREMENT_MARKER}" "TWEEZER performance"
  reject_artifact_marker "${TWEEZER_RATIO50_DB_BENCH}" \
    "${TWEEZER_MEASUREMENT_MARKER}" "TWEEZER performance db_bench"
  reject_artifact_marker "${TWEEZER_RATIO50_BIN}" \
    "${TWEEZER_COUNTER_MARKER}" "TWEEZER performance counters"
  reject_artifact_marker "${TWEEZER_RATIO50_DB_BENCH}" \
    "${TWEEZER_COUNTER_MARKER}" "TWEEZER performance db_bench counters"
  require_artifact_marker "${TWEEZER_RATIO50_MEASURED_BIN}" \
    "${TWEEZER_MEASUREMENT_MARKER}" "TWEEZER measured"
  require_artifact_marker "${TWEEZER_RATIO50_MEASURED_DB_BENCH}" \
    "${TWEEZER_MEASUREMENT_MARKER}" "TWEEZER measured db_bench"
  require_artifact_marker "${FILTER_RATIO50_ENCLAVE}" \
    "${AUTHBEKV_MEASUREMENT_MARKER}" "filter measured enclave"
  verify_scone_artifact "${TWEEZER_RATIO50_BIN}" "TWEEZER performance"
  verify_scone_artifact "${TWEEZER_RATIO50_DB_BENCH}" "TWEEZER performance db_bench"
  verify_scone_artifact "${TWEEZER_RATIO50_MEASURED_BIN}" "TWEEZER measured"
  verify_scone_artifact "${TWEEZER_RATIO50_MEASURED_DB_BENCH}" "TWEEZER measured db_bench"

  verify_tweezer_crypto_buildinfo \
    "${TWEEZER_RATIO50_BIN}" performance "TWEEZER performance" \
    "${TWEEZER_RATIO50_DB_BENCH}"
  verify_tweezer_crypto_buildinfo \
    "${TWEEZER_RATIO50_MEASURED_BIN}" measured "TWEEZER measured" \
    "${TWEEZER_RATIO50_MEASURED_DB_BENCH}"

  "${pair_preflight_env[@]}" \
    REPETITIONS=5 \
    THREAD_COUNTS="1 2 4 8 16" \
    LOAD_THREADS=4 \
    RECORD_COUNT=4000000 \
    WARMUP_OPS=200000 \
    MEASURE_OPS=2000000 \
    FIELD_LENGTH=1024 \
    FIELD_COUNT=1 \
    ZERO_PADDING=20 \
    "${ROOT_DIR}/thread-scaling/run_thread_scaling_authbekv_tweezer.sh" \
      --preflight-only

  "${pair_preflight_env[@]}" \
    REPETITIONS=5 \
    VALUE_SIZES="64 128 256 512 1024" \
    THREADS=4 \
    RECORD_COUNT=4000000 \
    WARMUP_OPS=200000 \
    MEASURE_OPS=2000000 \
    FIELD_COUNT=1 \
    ZERO_PADDING=20 \
    RUN_RETRIES=3 \
    RETRY_DELAY_SEC=10 \
    "${ROOT_DIR}/value-sizes/run_value_size_authbekv_tweezer.sh" \
      --preflight-only

  echo "ARTIFACT_PREFLIGHT_OK"
}

write_manifest() {
  local manifest="${CONTROLLER_ROOT}/manifest.log"
  local artifacts=(
    "${AUTHBEKV_RATIO50_TWEEZER_APP}"
    "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}"
    "${AUTHBEKV_RATIO50_MEASURED_APP}"
    "${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}"
    "${SPLINTERDB_RATIO50_BIN}"
    "${ROCKSDB_RATIO50_BIN}"
    "${TWEEZER_RATIO50_BIN}"
    "${TWEEZER_RATIO50_DB_BENCH}"
    "${TWEEZER_RATIO50_MEASURED_BIN}"
    "${TWEEZER_RATIO50_MEASURED_DB_BENCH}"
    "${FILTER_RATIO50_APP}"
    "${FILTER_RATIO50_ENCLAVE}"
  )
  local linked_dependencies=(
    "${SPLINTERDB_BASELINE_ROOT}/build/release/lib/libsplinterdb.so"
    "${ROCKSDB_6_14_5_DIR}/librocksdb.a"
    "${ROCKSDB_6_14_5_DIR}/db_bench"
  )
  local buildinfo_files=(
    "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}.buildinfo"
    "${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}.buildinfo"
    "${SPLINTERDB_RATIO50_BIN}.buildinfo"
    "${ROCKSDB_RATIO50_BIN}.buildinfo"
    "${TWEEZER_RATIO50_BIN}.buildinfo"
    "${TWEEZER_RATIO50_MEASURED_BIN}.buildinfo"
    "${FILTER_RATIO50_ENCLAVE}.buildinfo"
  )
  local orchestration_files=(
    "${ROOT_DIR}/experiment_common.sh"
    "${ROOT_DIR}/run_all_experiments.sh"
    "${ROOT_DIR}/crypto/run_crypto_load_authbekv_tweezer_5x.sh"
    "${ROOT_DIR}/crypto/summarize_crypto_load.py"
    "${ROOT_DIR}/epc-pressure/run_epc_pressure_sweep.sh"
    "${ROOT_DIR}/epc-pressure/summarize_epc_sweep.py"
    "${ROOT_DIR}/four-systems/build_authbekv_ratio50.sh"
    "${ROOT_DIR}/four-systems/build_filter_enclave.sh"
    "${ROOT_DIR}/four-systems/build_splinterdb_baseline.sh"
    "${ROOT_DIR}/four-systems/splinterdb-scan-prefetch-off.patch"
    "${ROOT_DIR}/four-systems/build_splinterdb_ratio50_ycsb.sh"
    "${ROOT_DIR}/four-systems/build_rocksdb_6_14_5.sh"
    "${ROOT_DIR}/four-systems/build_native_rocksdb_6_14_5_ycsb.sh"
    "${ROOT_DIR}/four-systems/build_tweezer_ratio50_ycsb.sh"
    "${ROOT_DIR}/four-systems/test_ratio50_corpus.sh"
    "${ROOT_DIR}/four-systems/test_ratio50_corpus.cc"
    "${ROOT_DIR}/four-systems/run_four_systems.sh"
    "${ROOT_DIR}/four-systems/run_authbekv.sh"
    "${ROOT_DIR}/four-systems/run_splinterdb.sh"
    "${ROOT_DIR}/four-systems/run_rocksdb.sh"
    "${ROOT_DIR}/four-systems/run_tweezer.sh"
    "${ROOT_DIR}/four-systems/summarize_four_systems.py"
    "${ROOT_DIR}/thread-scaling/run_thread_scaling_authbekv_tweezer.sh"
    "${ROOT_DIR}/value-sizes/run_value_size_authbekv_tweezer.sh"
    "${ROOT_DIR}/filter/run_authenticated_filter_benchmark.sh"
    "${ROOT_DIR}/filter/summarize_filter_runs.py"
    "${AUTHBEKV_DIR}/authbekv.sh"
    "${AUTHBEKV_DIR}/run_clockcache_pair_sweep.sh"
    "${AUTHBEKV_DIR}/run_authbekv_epc_phases.sh"
    "${AUTHBEKV_DIR}/with_sgx_epc_limit.sh"
    "${AUTHBEKV_DIR}/monitor_sgx_epc.py"
    "${YCSB_ROOT}/splinterdb.sh"
    "${YCSB_ROOT}/rocksdb.sh"
    "${TWEEZER_HARNESS}"
    "${TWEEZER_ROOT}/script/generate_tmpfs.sh"
    "${TWEEZER_ROOT}/Docker/gperftools/src/system-alloc.cc"
  )
  local artifact
  local linked_dependency
  local buildinfo_file
  local orchestration_file
  local workload

  {
    date --iso-8601=seconds
    echo "controller_id=${CONTROLLER_ID}"
    echo "controller=${SCRIPT_PATH}"
    echo "controller_sha256=$(sha256sum "${SCRIPT_PATH}" | awk '{print $1}')"
    echo "stage_order=crypto,rocksdb,thread-scaling,value-sizes,filter,epc"
    echo "selected_only_stage=${ONLY_STAGE}"
    echo "selected_start_stage=${START_STAGE}"
    echo "repetitions_per_configuration=5"
    echo "filter_paired_repetitions=10"
    echo "matrix_crypto=authbekv,tweezer x load x 5"
    echo "matrix_epc=authbekv x cache_mib(90,110,130,150,170,190,210,230) x load x 5"
    echo "matrix_four_systems=authbekv,splinterdb,rocksdb,tweezer x load,A,B,C,D,E,F x 5"
    echo "matrix_thread_scaling=authbekv,tweezer x threads(1,2,4,8,16) x workload_C x 5"
    echo "matrix_value_sizes=authbekv,tweezer x bytes(64,128,256,512,1024) x workload_A x 5"
    echo "matrix_filter=authenticated,plain x 10_paired_invocations"
    echo "instrumentation_performance_suites=disabled"
    echo "instrumentation_crypto_suite=enabled"
    echo "filter_value_generator=not_applicable_internal_fixed_records"
    echo "keep_completed_database_images=${KEEP_DATABASES}"
    echo "controller_mounted_tweezer_tmpfs=${CONTROLLER_MOUNTED_APP_TMPFS}"
    echo "tweezer_tmpfs_dir=${TWEEZER_TMPFS_DIR_DEFAULT}"
    echo "tweezer_tmpfs_size=${TWEEZER_TMPFS_SIZE_DEFAULT}"
    echo "tweezer_untrusted_memory_backing=tmpfs"
    echo "tweezer_tmpfs_reference=${TWEEZER_ROOT}/script/generate_tmpfs.sh"
    echo "tweezer_untrusted_memory_file=${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}"
    echo "tweezer_untrusted_memory_size=${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}"
    echo "value_generator=${VALUE_GENERATOR_NAME}"
    echo "value_generator_target_ratio=${VALUE_GENERATOR_TARGET_RATIO}"
    echo "value_generator_shared_corpus_bytes=${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
    echo "value_generator_corpus_sha256=${VALUE_GENERATOR_CORPUS_SHA256}"
    echo "value_generator_corpus_instances=1"
    echo "all_systems_total_logical_memtable_mib=${TOTAL_MEMTABLE_MIB_DEFAULT}"
    echo "authbekv_splinterdb_memtable=${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}MiB_x_${AUTHBEKV_MEMTABLE_SLOTS}"
    echo "rocksdb_tweezer_memtable=${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}B_x_${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}"
    echo "rocksdb_tweezer_block_cache_mib=${ROCKSDB_BLOCK_CACHE_MIB_DEFAULT}"
    echo "rocksdb_tweezer_block_cache_bytes=${ROCKSDB_BLOCK_CACHE_BYTES_DEFAULT}"
    echo "authbekv_splinterdb_clockcache_mib=${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}"
    echo "all_systems_configured_storage_memory_mib=${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}"
    echo "scone_version_selector=${SCONE_RUNTIME_VERSION_SELECTOR}"
    echo "scone_runtime_expected=${SCONE_RUNTIME_VERSION_EXPECTED}"
    echo "tweezer_scone_heap=${TWEEZER_SCONE_HEAP_DEFAULT}"
    echo "tweezer_scone_tcs=${TWEEZER_SCONE_TCS_DEFAULT}"
    echo "tweezer_scone_queues=${TWEEZER_SCONE_QUEUES_DEFAULT}"
    echo "tweezer_scone_slots=${TWEEZER_SCONE_SLOTS_DEFAULT}"
    echo "tweezer_source=${TWEEZER_ROOT}/Docker/tweezer"
    echo "tweezer_build_image=${TWEEZER_IMAGE_NAME}"
    echo "authbekv_optimization=-Ofast"
    echo "splinterdb_ycsb_optimization=-Ofast"
    echo "rocksdb_ycsb_optimization=-O3"
    echo "tweezer_optimization=-O2"
    docker image inspect --format='tweezer_build_image_id={{.Id}} created={{.Created}}' \
      "${TWEEZER_IMAGE_NAME}"
    echo "kernel=$(uname -srvo)"
    echo "cpu_governors=$(cat /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor 2>/dev/null | sort -u | tr '\n' ',' || true)"
    echo "intel_pstate_no_turbo=$(cat /sys/devices/system/cpu/intel_pstate/no_turbo 2>/dev/null || echo unavailable)"
    for artifact in "${artifacts[@]}"; do
      printf 'artifact_sha256=%s path=%s\n' \
        "$(sha256sum "${artifact}" | awk '{print $1}')" "${artifact}"
    done
    for linked_dependency in "${linked_dependencies[@]}"; do
      printf 'linked_dependency_sha256=%s path=%s\n' \
        "$(sha256sum "${linked_dependency}" | awk '{print $1}')" \
        "${linked_dependency}"
    done
    for buildinfo_file in "${buildinfo_files[@]}"; do
      printf 'buildinfo_sha256=%s path=%s\n' \
        "$(sha256sum "${buildinfo_file}" | awk '{print $1}')" \
        "${buildinfo_file}"
    done
    for orchestration_file in "${orchestration_files[@]}"; do
      printf 'orchestration_sha256=%s path=%s\n' \
        "$(sha256sum "${orchestration_file}" | awk '{print $1}')" \
        "${orchestration_file}"
    done
    for workload in \
      load.spec workloada.spec workloadb.spec workloadc.spec \
      workloadd.spec workloade.spec workloadf.spec; do
      printf 'workload_sha256=%s path=%s\n' \
        "$(sha256sum "${WORKLOAD_DIR}/${workload}" | awk '{print $1}')" \
        "${WORKLOAD_DIR}/${workload}"
    done
  } >"${manifest}"
  print_value_generator_config | tee -a "${manifest}"
  echo "Manifest: ${manifest}"
}

run_crypto_stage() {
  local result="${ROOT_DIR}/crypto/results/${CONTROLLER_ID}-crypto"
  register_path "${result}"
  run_logged experiment-crypto env \
    REPETITIONS=5 \
    RECORD_COUNT=4000000 \
    THREADS=4 \
    FIELD_LENGTH=1024 \
    FIELD_COUNT=1 \
    ZERO_PADDING=20 \
    EPC_LEAVE_GIB=0.25 \
    MEMORY_MAX=1536M \
    CPU_SET=0-35 \
    NUMA_NODE=0 \
    EPC_RESERVE_CPU_NODE=1 \
    AUTHBEKV_DIR=${AUTHBEKV_DIR} \
    AUTHBEKV_RUNNER=${AUTHBEKV_DIR}/authbekv.sh \
    EPC_LIMITER=${AUTHBEKV_DIR}/with_sgx_epc_limit.sh \
    LOAD_SPEC=${WORKLOAD_DIR}/load.spec \
    SUITE_ROOT="${result}" \
    AUTHBEKV_APP="${AUTHBEKV_RATIO50_MEASURED_APP}" \
    AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_RATIO50_MEASURED_ENCLAVE}" \
    AUTHBEKV_CACHE_MB="${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}" \
    AUTHBEKV_MEMTABLE_MB="${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}" \
    AUTHBEKV_DISK_GB=20 \
    AUTHBEKV_FANOUT=5 \
    AUTHBEKV_MAX_BRANCHES=16 \
    TWEEZER_BIN="${TWEEZER_RATIO50_MEASURED_BIN}" \
    SCONE_HEAP="${TWEEZER_SCONE_HEAP_DEFAULT}" \
    SCONE_TCS="${TWEEZER_SCONE_TCS_DEFAULT}" \
    SCONE_QUEUES="${TWEEZER_SCONE_QUEUES_DEFAULT}" \
    SCONE_SLOTS="${TWEEZER_SCONE_SLOTS_DEFAULT}" \
    TWEEZER_BLOCK_CACHE_BYTES="${TWEEZER_BLOCK_CACHE_BYTES_DEFAULT}" \
    TWEEZER_WRITE_BUFFER_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}" \
    TWEEZER_WRITE_BUFFER_COUNT="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}" \
    TWEEZER_UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}" \
    TWEEZER_UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}" \
    "${ROOT_DIR}/crypto/run_crypto_load_authbekv_tweezer_5x.sh"
  if [[ "${KEEP_DATABASES}" == 0 ]]; then
    local run_index
    local rep
    for run_index in $(seq 1 5); do
      rep="$(printf '%02d' "${run_index}")"
      remove_completed_database_path \
        "${result}" "${result}/tweezer-rep${rep}/tweezer.db"
    done
  fi
}

run_epc_stage() {
  local result="${ROOT_DIR}/epc-pressure/results/${CONTROLLER_ID}-epc-pressure"
  register_path "${result}"
  run_logged experiment-epc-pressure env \
    BENCHMARK_DIR=${AUTHBEKV_DIR} \
    AUTHBEKV_APP="${AUTHBEKV_RATIO50_EPC_APP}" \
    AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_RATIO50_EPC_ENCLAVE}" \
    "${ROOT_DIR}/epc-pressure/run_epc_pressure_sweep.sh" "${result}"
}

run_rocksdb_stage() {
  local result="${ROOT_DIR}/four-systems/results/${CONTROLLER_ID}-four-systems"
  register_path "${result}"
  run_logged experiment-rocksdb-splinter env \
    REPEATS=5 \
    SUITE_ID="${CONTROLLER_ID}-four-systems" \
    RESULT_ROOT="${ROOT_DIR}/four-systems/results" \
    AUTHBEKV_SCRIPT="${ROOT_DIR}/four-systems/run_authbekv.sh" \
    SPLINTERDB_SCRIPT="${ROOT_DIR}/four-systems/run_splinterdb.sh" \
    ROCKSDB_SCRIPT="${ROOT_DIR}/four-systems/run_rocksdb.sh" \
    TWEEZER_SCRIPT="${ROOT_DIR}/four-systems/run_tweezer.sh" \
    SUMMARIZER="${ROOT_DIR}/four-systems/summarize_four_systems.py" \
    AUTHBEKV_DIR=${AUTHBEKV_DIR} \
    AUTHBEKV_RUNNER=${AUTHBEKV_DIR}/authbekv.sh \
    EPC_LIMITER=${AUTHBEKV_DIR}/with_sgx_epc_limit.sh \
    YCSB_DIR=${YCSB_ROOT} \
    SPLINTERDB_RUNNER=${YCSB_ROOT}/splinterdb.sh \
    ROCKSDB_RUNNER=${YCSB_ROOT}/rocksdb.sh \
    ROCKSDB_DB_BENCH=${ROCKSDB_6_14_5_DIR}/db_bench \
    TWEEZER_HARNESS=${TWEEZER_HARNESS} \
    SCONE_HEAP="${TWEEZER_SCONE_HEAP_DEFAULT}" \
    SCONE_TCS="${TWEEZER_SCONE_TCS_DEFAULT}" \
    SCONE_QUEUES="${TWEEZER_SCONE_QUEUES_DEFAULT}" \
    SCONE_SLOTS="${TWEEZER_SCONE_SLOTS_DEFAULT}" \
    TWEEZER_UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}" \
    TWEEZER_UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}" \
    LOAD_ONLY=0 \
    SETTLE_TEMPLATE=1 \
    SPLINTERDB_DISK_SIZE_GB=20 \
    SPLINTERDB_MAX_BRANCHES_PER_NODE=16 \
    SPLINTERDB_FANOUT=5 \
    SPLINTER_BUILD_DIR=${SPLINTERDB_BASELINE_ROOT}/build \
    SPLINTER_LIB_DIR=${SPLINTERDB_BASELINE_ROOT}/build/release/lib \
    SPLINTERDB_SYSTEMD_USER=0 \
    ROCKSDB_BLOCK_SIZE_BYTES=4096 \
    ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION="{block_size=4096;block_cache=${ROCKSDB_BLOCK_CACHE_BYTES_DEFAULT};}" \
    ROCKSDB_WRITE_OPTIONS_DISABLE_WAL=0 \
    ROCKSDB_WRITE_OPTIONS_SYNC=0 \
    EPC_LEAVE_GIB=0.25 \
    CPU_SET=0-35 \
    NUMA_NODE=0 \
    EPC_RESERVE_CPU_NODE=1 \
    COOLDOWN_SEC=10 \
    RUN_RETRIES=3 \
    RETRY_DELAY_SEC=10 \
    "${ROOT_DIR}/four-systems/run_four_systems.sh"
  if [[ "${KEEP_DATABASES}" == 0 ]]; then
    local run_index
    local rep
    for run_index in $(seq 1 5); do
      rep="$(printf '%02d' "${run_index}")"
      remove_completed_database_path \
        "${result}" "${result}/tweezer-rep${rep}/tweezer.db"
      remove_completed_database_path \
        "${result}" "${result}/tweezer-rep${rep}/tweezer.db.after_load"
    done
  fi
}

run_thread_stage() {
  local result="${ROOT_DIR}/thread-scaling/results/${CONTROLLER_ID}-thread-scaling"
  register_path "${result}"
  run_logged experiment-thread-scaling env \
    REPETITIONS=5 \
    THREAD_COUNTS="1 2 4 8 16" \
    LOAD_THREADS=4 \
    RECORD_COUNT=4000000 \
    WARMUP_OPS=200000 \
    MEASURE_OPS=2000000 \
    FIELD_LENGTH=1024 \
    FIELD_COUNT=1 \
    ZERO_PADDING=20 \
    SUITE_ID="${CONTROLLER_ID}-thread-scaling" \
    SUITE_ROOT="${result}" \
    AUTHBEKV_DIR=${AUTHBEKV_DIR} \
    AUTHBEKV_CONFIG=${AUTHBEKV_DIR}/Enclave/Enclave.tweezer.config.xml \
    EPC_LIMITER=${AUTHBEKV_DIR}/with_sgx_epc_limit.sh \
    AUTHBEKV_APP="${AUTHBEKV_RATIO50_TWEEZER_APP}" \
    AUTHBEKV_ENCLAVE="${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" \
    AUTHBEKV_CACHE_MB="${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}" \
    AUTHBEKV_MEMTABLE_MB="${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}" \
    AUTHBEKV_DISK_GB=20 \
    AUTHBEKV_FANOUT=5 \
    AUTHBEKV_MAX_BRANCHES=16 \
    AUTHBEKV_EXPECTED_HEAP_HEX="${AUTHBEKV_TWEEZER_HEAP_HEX}" \
    AUTHBEKV_REQUIRED_TCS="${AUTHBEKV_TWEEZER_TCS}" \
    TWEEZER_BIN="${TWEEZER_RATIO50_BIN}" \
    TWEEZER_DB_BENCH="${TWEEZER_RATIO50_DB_BENCH}" \
    WORKLOAD_DIR=${WORKLOAD_DIR} \
    SCONE_HEAP="${TWEEZER_SCONE_HEAP_DEFAULT}" \
    SCONE_TCS="${TWEEZER_SCONE_TCS_DEFAULT}" \
    SCONE_QUEUES="${TWEEZER_SCONE_QUEUES_DEFAULT}" \
    SCONE_SLOTS="${TWEEZER_SCONE_SLOTS_DEFAULT}" \
    TWEEZER_BLOCK_CACHE_BYTES="${TWEEZER_BLOCK_CACHE_BYTES_DEFAULT}" \
    TWEEZER_WRITE_BUFFER_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}" \
    TWEEZER_WRITE_BUFFER_COUNT="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}" \
    TWEEZER_UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}" \
    TWEEZER_UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}" \
    EPC_LEAVE_GIB=0.25 \
    MEMORY_MAX=1536M \
    CPU_SET=0-35 \
    NUMA_NODE=0 \
    EPC_RESERVE_CPU_NODE=1 \
    "${ROOT_DIR}/thread-scaling/run_thread_scaling_authbekv_tweezer.sh"
  if [[ "${KEEP_DATABASES}" == 0 ]]; then
    remove_completed_database_path \
      "${result}" "${result}/databases/authbekv.db.after_load"
    remove_completed_database_path \
      "${result}" "${result}/databases/tweezer.db.after_load"
  fi
}

run_value_size_stage() {
  local result="${ROOT_DIR}/value-sizes/results/${CONTROLLER_ID}-value-sizes"
  register_path "${result}"
  run_logged experiment-value-sizes env \
    REPETITIONS=5 \
    VALUE_SIZES="64 128 256 512 1024" \
    THREADS=4 \
    RECORD_COUNT=4000000 \
    WARMUP_OPS=200000 \
    MEASURE_OPS=2000000 \
    FIELD_COUNT=1 \
    ZERO_PADDING=20 \
    RUN_RETRIES=3 \
    RETRY_DELAY_SEC=10 \
    SUITE_ID="${CONTROLLER_ID}-value-sizes" \
    SUITE_ROOT="${result}" \
    AUTHBEKV_DIR=${AUTHBEKV_DIR} \
    AUTHBEKV_CONFIG=${AUTHBEKV_DIR}/Enclave/Enclave.tweezer.config.xml \
    EPC_LIMITER=${AUTHBEKV_DIR}/with_sgx_epc_limit.sh \
    AUTHBEKV_APP="${AUTHBEKV_RATIO50_TWEEZER_APP}" \
    AUTHBEKV_ENCLAVE="${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" \
    AUTHBEKV_CACHE_MB="${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}" \
    AUTHBEKV_MEMTABLE_MB="${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}" \
    AUTHBEKV_DISK_GB=20 \
    AUTHBEKV_FANOUT=5 \
    AUTHBEKV_MAX_BRANCHES=16 \
    AUTHBEKV_EXPECTED_HEAP_HEX="${AUTHBEKV_TWEEZER_HEAP_HEX}" \
    AUTHBEKV_REQUIRED_TCS="${AUTHBEKV_TWEEZER_TCS}" \
    TWEEZER_BIN="${TWEEZER_RATIO50_BIN}" \
    TWEEZER_DB_BENCH="${TWEEZER_RATIO50_DB_BENCH}" \
    WORKLOAD_DIR=${WORKLOAD_DIR} \
    SCONE_HEAP="${TWEEZER_SCONE_HEAP_DEFAULT}" \
    SCONE_TCS="${TWEEZER_SCONE_TCS_DEFAULT}" \
    SCONE_QUEUES="${TWEEZER_SCONE_QUEUES_DEFAULT}" \
    SCONE_SLOTS="${TWEEZER_SCONE_SLOTS_DEFAULT}" \
    TWEEZER_BLOCK_CACHE_BYTES="${TWEEZER_BLOCK_CACHE_BYTES_DEFAULT}" \
    TWEEZER_WRITE_BUFFER_BYTES="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES_DEFAULT}" \
    TWEEZER_WRITE_BUFFER_COUNT="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER_DEFAULT}" \
    TWEEZER_UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}" \
    TWEEZER_UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}" \
    EPC_LEAVE_GIB=0.25 \
    MEMORY_MAX=1536M \
    CPU_SET=0-35 \
    NUMA_NODE=0 \
    EPC_RESERVE_CPU_NODE=1 \
    "${ROOT_DIR}/value-sizes/run_value_size_authbekv_tweezer.sh"
  if [[ "${KEEP_DATABASES}" == 0 ]]; then
    remove_completed_database_path \
      "${result}" "${result}/databases"
    remove_completed_database_path \
      "${result}" "${result}/working"
  fi
}

filter_stage_body() {
  local filter_dirs=()
  local run_index
  local rep
  local result
  local summary_root="${ROOT_DIR}/filter/results/${CONTROLLER_ID}-filter-summary"

  mkdir -p "${summary_root}"
  register_path "${summary_root}"
  for run_index in $(seq 1 10); do
    rep="$(printf '%02d' "${run_index}")"
    result="${ROOT_DIR}/filter/results/${CONTROLLER_ID}-filter-rep${rep}"
    register_path "${result}"
    env \
      ENCLAVE_DIR=${AUTHBEKV_DIR} \
      FILTER_APP="${FILTER_RATIO50_APP}" \
      FILTER_ENCLAVE="${FILTER_RATIO50_ENCLAVE}" \
      RESULT_ROOT="${ROOT_DIR}/filter/results" \
      RUN_ID="${CONTROLLER_ID}-filter-rep${rep}" \
      LIMIT=1.5G \
      CPU_SET=0-35 \
      NUMA_NODE=0 \
      MAPLET_TREES=100 \
      SPLINTERDB_CACHE_SIZE_MB=2048 \
      SPLINTERDB_MEMTABLE_CAPACITY_MB="${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}" \
      SPLINTERDB_DISK_SIZE_GB=20 \
      SPLINTERDB_MAX_BRANCHES_PER_NODE=16 \
      SPLINTERDB_FANOUT=5 \
      DB_CAPACITY_MIB=20480 \
      KEY_SIZE=24 \
      DATA_SIZE=1024 \
      FILTER_REMAINDER_SIZE=6 \
      ROUGH_COUNT_HEIGHT=1 \
      FIELD_LENGTH=1024 \
      FIELD_COUNT=1 \
      "${ROOT_DIR}/filter/run_authenticated_filter_benchmark.sh"
    filter_dirs+=("${result}")
    if [[ "${KEEP_DATABASES}" == 0 ]]; then
      remove_completed_database_path "${result}" "${result}/filter.db"
    fi
  done

  python3 "${ROOT_DIR}/filter/summarize_filter_runs.py" \
    --expected 10 \
    --raw "${summary_root}/filter-raw.tsv" \
    --summary "${summary_root}/filter-summary.tsv" \
    "${filter_dirs[@]}"
  echo "FILTER_RUN_COMPLETE authenticated=10 plain=10"
  echo "Filter mean and sample standard deviation: ${summary_root}/filter-summary.tsv"
}

echo "Controller: ${CONTROLLER_ID}"
echo "Modes: build=${DO_BUILD} run=${DO_RUN} only=${ONLY_STAGE} from=${START_STAGE}"

run_logged preflight-source source_preflight
run_logged prepare-host prepare_host
run_logged preflight-host host_preflight

if (( DO_BUILD == 1 )); then
  build_artifacts
fi

run_logged preflight-artifacts artifact_preflight
write_manifest

if (( DO_RUN == 0 )); then
  echo "Build/preflight complete; experiments were not started."
  exit 0
fi

if stage_selected crypto; then
  run_crypto_stage
fi
if stage_selected rocksdb; then
  run_rocksdb_stage
fi
if stage_selected thread-scaling; then
  run_thread_stage
fi
if stage_selected value-sizes; then
  run_value_size_stage
fi
if stage_selected filter; then
  run_logged experiment-filter filter_stage_body
fi
if stage_selected epc; then
  run_epc_stage
fi

echo "All selected experiments completed successfully."
