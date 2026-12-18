#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"
ENCLAVE_DIR="${ENCLAVE_DIR:-${AUTHBEKV_DIR}}"
FILTER_APP="${FILTER_APP:-${FILTER_RATIO50_APP}}"
FILTER_ENCLAVE="${FILTER_ENCLAVE:-${FILTER_RATIO50_ENCLAVE}}"
RESULT_ROOT="${RESULT_ROOT:-${ARTIFACT_ROOT}/filter/results}"

# Match authbekv.sh's host resource-control defaults without reserving EPC.
LIMIT="${LIMIT:-1.5G}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"

MAPLET_TREES="${MAPLET_TREES:-100}"

# Match authbekv.sh's database and record-shape defaults.  The filter
# microbenchmark intentionally retains its dedicated 2 GiB ClockCache.
SPLINTERDB_CACHE_SIZE_MB="${SPLINTERDB_CACHE_SIZE_MB:-${CACHE_CAPACITY_MIB:-2048}}"
SPLINTERDB_MEMTABLE_CAPACITY_MB="${SPLINTERDB_MEMTABLE_CAPACITY_MB:-${MEMTABLE_CAPACITY_MIB:-24}}"
SPLINTERDB_DISK_SIZE_GB="${SPLINTERDB_DISK_SIZE_GB:-20}"
SPLINTERDB_MAX_BRANCHES_PER_NODE="${SPLINTERDB_MAX_BRANCHES_PER_NODE:-16}"
SPLINTERDB_FANOUT="${SPLINTERDB_FANOUT:-5}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"

DB_CAPACITY_MIB="${DB_CAPACITY_MIB:-$((SPLINTERDB_DISK_SIZE_GB * 1024))}"
KEY_SIZE="${KEY_SIZE:-24}"
DATA_SIZE="${DATA_SIZE:-$((FIELD_LENGTH * FIELD_COUNT))}"
FILTER_REMAINDER_SIZE="${FILTER_REMAINDER_SIZE:-6}"
ROUGH_COUNT_HEIGHT="${ROUGH_COUNT_HEIGHT:-1}"
RUN_ID="${RUN_ID:-filter-auth-vs-plain-$(date +%Y%m%d_%H%M%S)}"

if [[ ! -x "${FILTER_APP}" ]]; then
  echo "Missing executable: ${FILTER_APP}" >&2
  exit 1
fi
if [[ ! -f "${FILTER_ENCLAVE}" ]]; then
  echo "Missing filter enclave: ${FILTER_ENCLAVE}" >&2
  echo "Build it with ../four-systems/build_filter_enclave.sh" >&2
  exit 1
fi
for required_command in systemd-run numactl; do
  if ! command -v "${required_command}" >/dev/null 2>&1; then
    echo "Missing required command: ${required_command}" >&2
    exit 1
  fi
done

RUN_DIR="${RESULT_ROOT}/${RUN_ID}"
DB_PATH="${RUN_DIR}/filter.db"
FULL_LOG="${RUN_DIR}/filter-full.log"
UPSTREAM_METRICS="${RUN_DIR}/filter-upstream-metrics.log"

mkdir -p "${RUN_DIR}"
if [[ -e "${DB_PATH}" ]]; then
  echo "Refusing to overwrite existing benchmark database: ${DB_PATH}" >&2
  exit 1
fi

# App.cpp loads ./enclave.signed.so.  Run from an isolated directory and map
# that name to the filter build (the default enclave: 8 GiB heap, 20 TCS).
ln -s "${FILTER_ENCLAVE}" "${RUN_DIR}/enclave.signed.so"

echo "Running authenticated-versus-plain filter benchmark without EPC reservation."
echo "VALUE_GENERATOR not_applicable=1 reason=filter_microbenchmark_uses_internal_fixed_records"
echo "Execution order: authenticated then plain; ClockCache is flushed/evicted before each mode."
echo "Run directory: ${RUN_DIR}"
echo "Filter app: ${FILTER_APP} (sha256=$(sha256sum "${FILTER_APP}" | awk '{print $1}'))"
echo "Filter enclave: ${FILTER_ENCLAVE} (fixed 8 GiB heap)"
echo "Filter enclave sha256: $(sha256sum "${FILTER_ENCLAVE}" | awk '{print $1}')"
echo "ClockCache: ${SPLINTERDB_CACHE_SIZE_MB} MiB; database: ${DB_CAPACITY_MIB} MiB"
echo "Memtable: ${SPLINTERDB_MEMTABLE_CAPACITY_MB} MiB; fanout: ${SPLINTERDB_FANOUT}; max branches: ${SPLINTERDB_MAX_BRANCHES_PER_NODE}"
echo "Key size: ${KEY_SIZE} B; data size: ${DATA_SIZE} B"
echo "MemoryMax: ${LIMIT}; CPU set: ${CPU_SET}; NUMA node: ${NUMA_NODE}"

(
  cd "${RUN_DIR}"
  systemd-run --scope \
    -p AllowedCPUs="${CPU_SET}" \
    -p AllowedMemoryNodes="${NUMA_NODE}" \
    -p MemoryMax="${LIMIT}" \
    -p MemorySwapMax=0 \
    numactl --membind="${NUMA_NODE}" \
      "${FILTER_APP}" --maplet-bench \
        --maplet-trees "${MAPLET_TREES}" \
        --db-location "${DB_PATH}" \
        --db-capacity-mib "${DB_CAPACITY_MIB}" \
        --cache-capacity-mib "${SPLINTERDB_CACHE_SIZE_MB}" \
        --memtable-capacity-mib "${SPLINTERDB_MEMTABLE_CAPACITY_MB}" \
        --fanout "${SPLINTERDB_FANOUT}" \
        --max-branches-per-node "${SPLINTERDB_MAX_BRANCHES_PER_NODE}" \
        --filter-remainder-size "${FILTER_REMAINDER_SIZE}" \
        --rough-count-height "${ROUGH_COUNT_HEIGHT}" \
        --key-size "${KEY_SIZE}" \
        --data-size "${DATA_SIZE}" \
        --log \
        --no-stats \
        --unset-O_DIRECT
) 2>&1 | tee "${FULL_LOG}"

awk '
/filter_test: routing filter perf test started mode=(authenticated|plain)/ ||
/filter insert time per key/ ||
/filter positive lookup time per key/ ||
/filter negative lookup time per key/ ||
/filter_basic_test: false positive rate/
' "${FULL_LOG}" | tee "${UPSTREAM_METRICS}"

echo "Full log:         ${FULL_LOG}"
echo "Upstream metrics: ${UPSTREAM_METRICS}"
