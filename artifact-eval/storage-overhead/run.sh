#!/usr/bin/env bash
# Load the same YCSB data into AuthBKV and its SplinterDB base with identical
# settings, and record each system's storage report at the end of the load.
#
#   ./run.sh                      # 5 value sizes x 2 systems x 3 repetitions
#   ./run.sh --value-sizes "1024" --repetitions 1     # quick check
#   ./run.sh --dry-run            # print the commands only
#
# Needs no root: storage layout does not depend on the EPC limit or the
# systemd scope used for the throughput experiments, so neither is applied.
set -euo pipefail

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd -- "${HERE}/.." && pwd)"
# shellcheck source=../experiment_common.sh
source "${ROOT}/experiment_common.sh"

VALUE_SIZES="${VALUE_SIZES:-64 128 256 512 1024}"
REPETITIONS="${REPETITIONS:-3}"
SYSTEMS="${SYSTEMS:-authbkv base}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"
THREADS="${THREADS:-4}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"
RUN_TIMEOUT="${RUN_TIMEOUT:-3600}"
# Database file capacity. It bounds the allocator only and does not change any
# page layout. The paper's 20 GB was exhausted by AuthBKV's 1 KiB load here.
DISK_SIZE_GB="${DISK_SIZE_GB:-64}"
OUTPUT="${OUTPUT:-${HERE}/results/$(date +%Y%m%d_%H%M%S)}"
DRY_RUN=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --value-sizes) VALUE_SIZES="$2"; shift ;;
    --repetitions) REPETITIONS="$2"; shift ;;
    --systems) SYSTEMS="$2"; shift ;;
    --records) RECORD_COUNT="$2"; shift ;;
    --output) OUTPUT="$2"; shift ;;
    --dry-run) DRY_RUN=1 ;;
    -h|--help) sed -n 2,10p "$0"; exit 0 ;;
    *) echo "Unknown argument: $1" >&2; exit 2 ;;
  esac
  shift
done
# Commands run from per-system work directories, so every path must be absolute.
OUTPUT="$(realpath -m -- "${OUTPUT}")"

# Identical settings for both systems: those of the paper's value-size runs
# (four-systems/run_authbekv.sh and value-sizes/), with every value
# that a library would otherwise default stated explicitly.
CACHE_MIB="${TOTAL_STORAGE_MEMORY_MIB_DEFAULT}"                     # 210
MEMTABLE_BYTES="$((AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT * 1024 * 1024))"  # 24 MiB
COMMON_ARGS=(
  -threads "${THREADS}"
  -L workloads/load.spec
  -w fieldlength VALUE_SIZE
  -w fieldcount 1
  -w zeropadding 20
  -w recordcount "${RECORD_COUNT}"
  -p splinterdb.page_size 4096
  -p splinterdb.extent_size 131072
  -p splinterdb.disk_size_gb "${DISK_SIZE_GB}"
  -p splinterdb.memtable_capacity "${MEMTABLE_BYTES}"
  -p splinterdb.fanout 5
  -p splinterdb.max_branches_per_node 16
  -p splinterdb.btree_rough_count_height 1
  -p splinterdb.filter_remainder_size 6
  -p splinterdb.filter_index_size 256
  -p splinterdb.use_filter 1
  -p splinterdb.use_log 1
  -p splinterdb.use_stats 0
  -p splinterdb.cache_use_stats 0
  -p splinterdb.max_key_size 24
  -p splinterdb.storage_report 1
)

AUTHBKV_APP="${HERE}/bin/authbkv/app"
AUTHBKV_ENCLAVE="${HERE}/bin/authbkv/enclave.signed.so"
BASE_YCSBC="${HERE}/bin/base/ycsbc"
BASE_WORKLOADS="${HERE}/build/base/ycsb-c/workloads"

if (( ! DRY_RUN )); then
  if [[ ! -f "${HERE}/bin/SHA256SUMS" ]]; then
    echo "Binaries missing; run ./prepare.sh first." >&2
    exit 1
  fi
  (cd "${HERE}/bin" && sha256sum --quiet -c SHA256SUMS)
  exec 9>"${HERE}/run.lock"
  flock -n 9 || { echo "Another storage-overhead run is active." >&2; exit 1; }
  if [[ -e "${OUTPUT}" ]]; then
    echo "Refusing to reuse ${OUTPUT}" >&2
    exit 1
  fi
  mkdir -p "${OUTPUT}/logs" "${OUTPUT}/work"
  {
    echo "date=$(date --iso-8601=seconds)"
    echo "host=$(hostname)"
    echo "value_sizes=${VALUE_SIZES}"
    echo "repetitions=${REPETITIONS}"
    echo "systems=${SYSTEMS}"
    echo "record_count=${RECORD_COUNT}"
    echo "threads=${THREADS}"
    echo "cpu_set=${CPU_SET}"
    echo "numa_node=${NUMA_NODE}"
    echo "authbkv_cache_mib=${CACHE_MIB}"
    echo "base_cache_mib=${CACHE_MIB}"
    printf 'common_args='; printf '%q ' "${COMMON_ARGS[@]}"; echo
    echo "# binaries"
    cat "${HERE}/bin/SHA256SUMS"
    echo "# build"
    cat "${HERE}/bin/buildinfo"
  } >"${OUTPUT}/config.txt"
fi

args_for_size() {
  local value_size="$1"
  local arg
  for arg in "${COMMON_ARGS[@]}"; do
    if [[ "${arg}" == VALUE_SIZE ]]; then
      printf '%s\n' "${value_size}"
    else
      printf '%s\n' "${arg}"
    fi
  done
}

run_one() {
  local system="$1" value_size="$2" repetition="$3"
  local label="${system}-v${value_size}-r${repetition}"
  local log="${OUTPUT}/logs/${label}.log"
  local work="${OUTPUT}/work/${system}"
  local database
  local -a args command
  mapfile -t args < <(args_for_size "${value_size}")

  case "${system}" in
    authbkv)
      # The host app opens ./authbekv.db; workload specs are built in.
      command=(env "AUTHBEKV_ENCLAVE_PATH=${AUTHBKV_ENCLAVE}" "${AUTHBKV_APP}"
               --ycsb-test -db authbekv "${args[@]}"
               -p authbekv.enclave_cache_size_mb "${CACHE_MIB}")
      database="${work}/authbekv.db"
      ;;
    base)
      args=("${args[@]/#workloads\/load.spec/${BASE_WORKLOADS}/load.spec}")
      command=("${BASE_YCSBC}" -db splinterdb "${args[@]}"
               -p splinterdb.cache_size_mb "${CACHE_MIB}"
               -p splinterdb.filename "${work}/splinterdb.db")
      database="${work}/splinterdb.db"
      ;;
    *) echo "Unknown system: ${system}" >&2; exit 2 ;;
  esac
  command=(timeout "${RUN_TIMEOUT}" taskset --cpu-list "${CPU_SET}"
           numactl --membind="${NUMA_NODE}" "${command[@]}")

  if (( DRY_RUN )); then
    printf '[%s] cd %q &&' "${label}" "${work}"; printf ' %q' "${command[@]}"; echo
    return
  fi
  mkdir -p "${work}"
  rm -f -- "${database}"
  echo "RUN_BEGIN ${label} $(date --iso-8601=seconds)"
  local status=0
  (cd "${work}" && "${command[@]}") >"${log}" 2>&1 || status=$?
  {
    echo "RUN_EXIT_STATUS=${status}"
    if [[ -f "${database}" ]]; then
      echo "DATABASE_FILE apparent_bytes=$(du -s --apparent-size -B1 "${database}" | awk '{print $1}') allocated_bytes=$(du -s -B1 "${database}" | awk '{print $1}')"
    fi
  } >>"${log}"
  rm -f -- "${database}"
  if (( status != 0 )) || ! grep -aq 'STORAGE_REPORT event=end' "${log}"; then
    echo "RUN_FAILED ${label} status=${status}; see ${log}" >&2
    exit 1
  fi
  echo "RUN_END ${label} $(date --iso-8601=seconds)"
}

for repetition in $(seq 1 "${REPETITIONS}"); do
  for value_size in ${VALUE_SIZES}; do
    systems=(${SYSTEMS})
    # Alternate the order between repetitions.
    if (( repetition % 2 == 0 )); then
      systems=($(printf '%s\n' "${systems[@]}" | tac))
    fi
    for system in "${systems[@]}"; do
      run_one "${system}" "${value_size}" "${repetition}"
    done
  done
done

if (( ! DRY_RUN )); then
  rmdir "${OUTPUT}/work/"* "${OUTPUT}/work" 2>/dev/null || true
  python3 "${HERE}/summarize.py" "${OUTPUT}"
fi
