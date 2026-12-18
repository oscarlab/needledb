#!/usr/bin/env bash
# Table 3: compaction and I/O statistics while NeedleDB and TWEEZER load 4M
# records.
#
#   sudo ./run_compaction_io.sh
#   sudo env REPETITIONS=1 ./run_compaction_io.sh       # quick check
#   sudo ./run_compaction_io.sh --authbekv-only
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"

AUTHBEKV_RUNNER="${AUTHBEKV_RUNNER:-${AUTHBEKV_DIR}/authbekv.sh}"
AUTHBEKV_APP="${AUTHBEKV_APP:-${AUTHBEKV_RATIO50_MEASURED_DEFAULT_APP}}"
AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH:-${AUTHBEKV_RATIO50_MEASURED_DEFAULT_ENCLAVE}}"
TWEEZER_BIN="${TWEEZER_BIN:-${TWEEZER_RATIO50_MEASURED_BIN}}"
LOAD_SPEC="${LOAD_SPEC:-${WORKLOAD_DIR}/load.spec}"
RESULT_ROOT="${RESULT_ROOT:-${SCRIPT_DIR}/results/compaction-io-$(date +%Y%m%d_%H%M%S)}"

REPETITIONS="${REPETITIONS:-5}"
RECORD_COUNT="${RECORD_COUNT:-4000000}"
THREADS="${THREADS:-4}"
FIELD_LENGTH="${FIELD_LENGTH:-1024}"
FIELD_COUNT="${FIELD_COUNT:-1}"
ZERO_PADDING="${ZERO_PADDING:-20}"
CPU_SET="${CPU_SET:-0-35}"
NUMA_NODE="${NUMA_NODE:-0}"

AUTHBEKV_CACHE_MB="${AUTHBEKV_CACHE_MB:-2048}"
AUTHBEKV_MEMTABLE_MB="${AUTHBEKV_MEMTABLE_MB:-${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}}"
AUTHBEKV_DISK_GB="${AUTHBEKV_DISK_GB:-350}"
AUTHBEKV_FANOUT="${AUTHBEKV_FANOUT:-5}"
AUTHBEKV_MAX_BRANCHES="${AUTHBEKV_MAX_BRANCHES:-16}"
AUTHBEKV_MEMORY_MAX="${AUTHBEKV_MEMORY_MAX:-1536M}"

TWEEZER_BLOCK_CACHE_BYTES="${TWEEZER_BLOCK_CACHE_BYTES:-$((2048 * 1024 * 1024))}"
TWEEZER_WRITE_BUFFER_BYTES="${TWEEZER_WRITE_BUFFER_BYTES:-$((12 * 1024 * 1024))}"
TWEEZER_WRITE_BUFFER_COUNT="${TWEEZER_WRITE_BUFFER_COUNT:-2}"
TWEEZER_MEMORY_MAX="${TWEEZER_MEMORY_MAX:-32G}"
SCONE_HEAP="${SCONE_HEAP:-8G}"
SCONE_TCS="${SCONE_TCS:-8}"
SCONE_QUEUES="${SCONE_QUEUES:-8}"
SCONE_SLOTS="${SCONE_SLOTS:-256}"
TWEEZER_UNTRUSTED_MEMORY_FILE="${TWEEZER_UNTRUSTED_MEMORY_FILE:-${TWEEZER_UNTRUSTED_MEMORY_FILE_DEFAULT}}"
TWEEZER_UNTRUSTED_MEMORY_SIZE="${TWEEZER_UNTRUSTED_MEMORY_SIZE:-${TWEEZER_UNTRUSTED_MEMORY_SIZE_DEFAULT}}"

RUN_TWEEZER=1
for arg in "$@"; do
  case "${arg}" in
    --authbekv-only) RUN_TWEEZER=0 ;;
    *) echo "Unknown argument: ${arg}" >&2; exit 2 ;;
  esac
done
if (( EUID != 0 )); then
  echo "Run this experiment with sudo; it runs both systems in systemd scopes." >&2
  exit 2
fi
if ! [[ "${REPETITIONS}" =~ ^[1-9][0-9]*$ ]]; then
  echo "REPETITIONS must be a positive integer." >&2
  exit 2
fi
if [[ ! -x "${AUTHBEKV_APP}" || ! -f "${AUTHBEKV_ENCLAVE_PATH}" ]]; then
  echo "Missing NeedleDB's measured default-enclave build (${AUTHBEKV_APP}, ${AUTHBEKV_ENCLAVE_PATH})." >&2
  echo "Build it with: env AUTHBEKV_MEASUREMENT=1 ../four-systems/build_authbekv_ratio50.sh" >&2
  exit 1
fi
for line in enclave_profile=default needledb_measurement=1; do
  if ! grep -qx "${line}" "${AUTHBEKV_ENCLAVE_PATH}.buildinfo" 2>/dev/null; then
    echo "${AUTHBEKV_ENCLAVE_PATH} is not a measured build of the default enclave (${line})." >&2
    exit 1
  fi
done
verify_buildinfo_artifact_hash "${AUTHBEKV_APP}" "${AUTHBEKV_ENCLAVE_PATH}.buildinfo" "NeedleDB app"
verify_buildinfo_artifact_hash "${AUTHBEKV_ENCLAVE_PATH}" "${AUTHBEKV_ENCLAVE_PATH}.buildinfo" "NeedleDB enclave"
verify_ratio50_artifact "${AUTHBEKV_ENCLAVE_PATH}" "NeedleDB enclave"
require_artifact_marker "${AUTHBEKV_ENCLAVE_PATH}" needledb_compaction_summary "NeedleDB enclave"
if (( RUN_TWEEZER == 1 )); then
  if [[ ! -x "${TWEEZER_BIN}" || ! -f "${LOAD_SPEC}" ]]; then
    echo "Missing TWEEZER's measured build or the load spec (${TWEEZER_BIN}, ${LOAD_SPEC})." >&2
    echo "Build TWEEZER with ../run_all_experiments.sh --build-only." >&2
    exit 1
  fi
  verify_tweezer_crypto_buildinfo "${TWEEZER_BIN}" measured "TWEEZER"
  verify_ratio50_artifact "${TWEEZER_BIN}" "TWEEZER"
  verify_scone_artifact "${TWEEZER_BIN}" "TWEEZER"
  require_artifact_marker "${TWEEZER_BIN}" needledb_compaction_summary "TWEEZER"
  # TWEEZER keeps untrusted memory in a file on a tmpfs at /app; mount one for
  # this run if needed (run_all_experiments.sh unmounts its own when it ends).
  if ! mountpoint -q "${TWEEZER_TMPFS_DIR_DEFAULT}"; then
    mkdir -p "${TWEEZER_TMPFS_DIR_DEFAULT}"
    mount -t tmpfs -o "size=${TWEEZER_TMPFS_SIZE_DEFAULT}" tmpfs "${TWEEZER_TMPFS_DIR_DEFAULT}"
    trap 'sync; umount "${TWEEZER_TMPFS_DIR_DEFAULT}" || true' EXIT
  fi
  require_tweezer_tmpfs
  if [[ ! -f "${TWEEZER_UNTRUSTED_MEMORY_FILE}" ]]; then
    fallocate -l "${TWEEZER_UNTRUSTED_MEMORY_SIZE}" "${TWEEZER_UNTRUSTED_MEMORY_FILE}"
  fi
fi
if [[ -e "${RESULT_ROOT}" ]]; then
  echo "Refusing to reuse existing result directory: ${RESULT_ROOT}" >&2
  exit 1
fi
heap_mib="$(python3 - "${AUTHBEKV_DIR}/Enclave/Enclave.config.xml" <<'PY'
import sys, xml.etree.ElementTree as ET
print(int(ET.parse(sys.argv[1]).getroot().findtext("HeapMaxSize"), 0) // 2**20)
PY
)"

mkdir -p "${RESULT_ROOT}"
{
  date
  echo "experiment=compaction_io"
  echo "repetitions=${REPETITIONS}"
  echo "record_count=${RECORD_COUNT}"
  echo "threads=${THREADS}"
  echo "field_length=${FIELD_LENGTH}"
  echo "field_count=${FIELD_COUNT}"
  echo "value_generator=${VALUE_GENERATOR_NAME}"
  echo "epc_limit=none"
  echo "cpu_set=${CPU_SET}"
  echo "numa_node=${NUMA_NODE}"
  echo "authbekv_app=${AUTHBEKV_APP}"
  echo "authbekv_enclave=${AUTHBEKV_ENCLAVE_PATH}"
  echo "authbekv_enclave_sha256=$(sha256sum "${AUTHBEKV_ENCLAVE_PATH}" | awk '{print $1}')"
  echo "authbekv_enclave_heap_mib=${heap_mib}"
  echo "authbekv_clockcache_mib=${AUTHBEKV_CACHE_MB}"
  echo "authbekv_memtable_mib=${AUTHBEKV_MEMTABLE_MB}"
  echo "authbekv_disk_gb=${AUTHBEKV_DISK_GB}"
  echo "authbekv_fanout=${AUTHBEKV_FANOUT}"
  echo "authbekv_max_branches=${AUTHBEKV_MAX_BRANCHES}"
  echo "authbekv_memory_max=${AUTHBEKV_MEMORY_MAX}"
  if (( RUN_TWEEZER == 1 )); then
    echo "tweezer_binary=${TWEEZER_BIN}"
    echo "tweezer_binary_sha256=$(sha256sum "${TWEEZER_BIN}" | awk '{print $1}')"
    echo "tweezer_block_cache_bytes=${TWEEZER_BLOCK_CACHE_BYTES}"
    echo "tweezer_write_buffer_size_bytes=${TWEEZER_WRITE_BUFFER_BYTES}"
    echo "tweezer_max_write_buffer_number=${TWEEZER_WRITE_BUFFER_COUNT}"
    echo "tweezer_compression=kSnappyCompression"
    echo "tweezer_memory_max=${TWEEZER_MEMORY_MAX}"
    echo "tweezer_scone_heap=${SCONE_HEAP}"
    echo "tweezer_scone_tcs=${SCONE_TCS}"
    echo "tweezer_scone_queues=${SCONE_QUEUES}"
    echo "tweezer_scone_slots=${SCONE_SLOTS}"
    echo "tweezer_untrusted_memory_file=${TWEEZER_UNTRUSTED_MEMORY_FILE}"
  fi
} >"${RESULT_ROOT}/config.log"
print_value_generator_config

drop_page_cache() {
  sync
  echo 3 >/proc/sys/vm/drop_caches
}

for run_index in $(seq 1 "${REPETITIONS}"); do
  rep="$(printf '%02d' "${run_index}")"

  auth_dir="${RESULT_ROOT}/authbekv-rep${rep}"
  mkdir -p "${auth_dir}/run_logs" "${auth_dir}/iostat"
  echo "RUN_BEGIN system=authbekv repetition=${run_index}/${REPETITIONS}"
  drop_page_cache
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
    LIMIT="${AUTHBEKV_MEMORY_MAX}" \
    CPU_SET="${CPU_SET}" \
    NUMA_NODE="${NUMA_NODE}" \
    RUN_RETRIES=3 \
    KEEP_DB_ON_EXIT=0 \
    RUN_LOG_OUT_DIR="${auth_dir}/run_logs" \
    IOSTAT_OUT_DIR="${auth_dir}/iostat" \
    "${AUTHBEKV_RUNNER}" --load-only --skip-warmup \
    2>&1 | tee "${auth_dir}/driver.log"
  require_ratio50_runtime_banner "${auth_dir}/driver.log" "NeedleDB repetition ${run_index}"
  echo "RUN_END system=authbekv repetition=${run_index}/${REPETITIONS}"

  if (( RUN_TWEEZER == 1 )); then
    tweezer_dir="${RESULT_ROOT}/tweezer-rep${rep}"
    mkdir -p "${tweezer_dir}"
    echo "RUN_BEGIN system=tweezer repetition=${run_index}/${REPETITIONS}"
    drop_page_cache
    systemd-run --scope \
      -p "AllowedCPUs=${CPU_SET}" \
      -p "AllowedMemoryNodes=${NUMA_NODE}" \
      -p "MemoryMax=${TWEEZER_MEMORY_MAX}" \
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
    require_ratio50_runtime_banner "${tweezer_dir}/driver.log" "TWEEZER repetition ${run_index}"
    require_rocksdb_runtime_config \
      "${tweezer_dir}/driver.log" \
      "${TWEEZER_BLOCK_CACHE_BYTES}" \
      "${TWEEZER_WRITE_BUFFER_BYTES}" \
      "${TWEEZER_WRITE_BUFFER_COUNT}" \
      1 \
      "TWEEZER repetition ${run_index}"
    require_scone_runtime_version "${tweezer_dir}/driver.log" "TWEEZER repetition ${run_index}"
    # Keep RocksDB's own log and options file, then drop the database.
    mkdir -p "${tweezer_dir}/rocksdb"
    cp -p "${tweezer_dir}/tweezer.db/LOG" "${tweezer_dir}/tweezer.db"/OPTIONS-* \
      "${tweezer_dir}/rocksdb/" 2>/dev/null || true
    du -sb "${tweezer_dir}/tweezer.db" >"${tweezer_dir}/rocksdb/db-size.txt"
    rm -rf -- "${tweezer_dir}/tweezer.db"
    echo "RUN_END system=tweezer repetition=${run_index}/${REPETITIONS}"
  fi
done

python3 "${SCRIPT_DIR}/summarize_compaction_io.py" \
  "${RESULT_ROOT}" \
  --raw "${RESULT_ROOT}/compaction-io.tsv" \
  --summary "${RESULT_ROOT}/compaction-io-summary.tsv"
echo "Results: ${RESULT_ROOT}"
