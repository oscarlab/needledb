#!/usr/bin/env bash
# Quick check of a machine's setup. Every system in the evaluation loads 1K
# records and then runs 1K operations of each YCSB workload A-F (after 100
# unmeasured warm-up operations), once:
#
#   four-systems setup (../four-systems/run_four_systems.sh):
#     SplinterDB, RocksDB, TWEEZER, and NeedleDB in the TEE with the 356 MiB
#     enclave, under the 256 MiB EPC limit
#   SplinterDB-comparison setup (../splinterdb-comparison/run_splinterdb_comparison.py):
#     NeedleDB outside the TEE, outside the TEE with custom I/O, and in the TEE
#     with the default 8 GiB enclave
#
# The numbers mean nothing at this size; the check passes when every system
# completes every phase. It needs root and the builds from:
#
#   sudo ./run_all_experiments.sh --build-only
#   ./four-systems/build_authbekv_ratio50.sh
#   python3 splinterdb-comparison/run_splinterdb_comparison.py --prepare-only
#
# Usage, from artifact-eval/:
#   sudo ./hello-world/run_hello_world.sh
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "${SCRIPT_DIR}/.." && pwd)"
source "${ROOT_DIR}/experiment_common.sh"

RECORDS="${RECORDS:-1000}"
OPS="${OPS:-1000}"
WARMUP="${WARMUP:-100}"
RESULT_ROOT="${RESULT_ROOT:-${SCRIPT_DIR}/results/hello-world-$(date +%Y%m%d_%H%M%S)}"

if (( EUID != 0 )); then
  echo "Run with sudo: the benchmarks run in systemd scopes and reserve EPC." >&2
  exit 2
fi
missing=0
for artifact in \
  "${AUTHBEKV_RATIO50_TWEEZER_APP}" "${AUTHBEKV_RATIO50_TWEEZER_ENCLAVE}" \
  "${SPLINTERDB_RATIO50_BIN}" "${ROCKSDB_RATIO50_BIN}" \
  "${TWEEZER_RATIO50_BIN}" "${TWEEZER_RATIO50_DB_BENCH}" \
  "${AUTHBEKV_RATIO50_APP}" "${AUTHBEKV_RATIO50_ENCLAVE}" \
  "${ROOT_DIR}/splinterdb-comparison/bin/needledb-notee/ycsbc" \
  "${ROOT_DIR}/splinterdb-comparison/bin/needledb-notee-customio/ycsbc"; do
  if [[ ! -e "${artifact}" ]]; then
    echo "Missing build: ${artifact}" >&2
    missing=1
  fi
done
if (( missing )); then
  echo "Build everything first (see the top of this script)." >&2
  exit 1
fi
if [[ -e "${RESULT_ROOT}" ]]; then
  echo "Refusing to reuse existing result directory: ${RESULT_ROOT}" >&2
  exit 1
fi

mounted_app=0
finish() {
  if (( mounted_app == 1 )); then
    sync
    umount "${TWEEZER_TMPFS_DIR_DEFAULT}" || true
  fi
  # Hand the results back to the user who ran sudo.
  if [[ -n "${SUDO_UID:-}" && -d "${RESULT_ROOT}" ]]; then
    chown -R "${SUDO_UID}:${SUDO_GID}" "${RESULT_ROOT}" || true
  fi
}
trap finish EXIT
if ! mountpoint -q "${TWEEZER_TMPFS_DIR_DEFAULT}"; then
  mkdir -p "${TWEEZER_TMPFS_DIR_DEFAULT}"
  mount -t tmpfs -o "size=${TWEEZER_TMPFS_SIZE_DEFAULT}" tmpfs "${TWEEZER_TMPFS_DIR_DEFAULT}"
  mounted_app=1
fi
mkdir -p "${RESULT_ROOT}"
cd "${ROOT_DIR}"

echo "== SplinterDB, RocksDB, TWEEZER, NeedleDB in the TEE (four-systems setup)"
# The same settings as run_all_experiments.sh's four-systems stage, except the
# sizes, one repetition, and shorter pauses.
env \
  REPEATS=1 RECORD_COUNT="${RECORDS}" WARMUP_OPS="${WARMUP}" MEASURE_OPS="${OPS}" \
  SUITE_ID=four-systems RESULT_ROOT="${RESULT_ROOT}" \
  AUTHBEKV_RUNNER="${AUTHBEKV_DIR}/authbekv.sh" \
  EPC_LIMITER="${AUTHBEKV_DIR}/with_sgx_epc_limit.sh" \
  YCSB_DIR="${YCSB_ROOT}" \
  SPLINTERDB_RUNNER="${YCSB_ROOT}/splinterdb.sh" \
  ROCKSDB_RUNNER="${YCSB_ROOT}/rocksdb.sh" \
  ROCKSDB_DB_BENCH="${ROCKSDB_6_14_5_DIR}/db_bench" \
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
  SPLINTER_BUILD_DIR="${SPLINTERDB_BASELINE_ROOT}/build" \
  SPLINTER_LIB_DIR="${SPLINTERDB_BASELINE_ROOT}/build/release/lib" \
  SPLINTERDB_SYSTEMD_USER=0 \
  ROCKSDB_BLOCK_SIZE_BYTES=4096 \
  ROCKSDB_BLOCK_BASED_TABLE_FACTORY_OPTION="{block_size=4096;block_cache=${ROCKSDB_BLOCK_CACHE_BYTES_DEFAULT};}" \
  ROCKSDB_WRITE_OPTIONS_DISABLE_WAL=0 \
  ROCKSDB_WRITE_OPTIONS_SYNC=0 \
  EPC_LEAVE_GIB=0.25 \
  CPU_SET=0-35 \
  NUMA_NODE=0 \
  EPC_RESERVE_CPU_NODE=1 \
  COOLDOWN_SEC=1 \
  RUN_RETRIES=1 \
  RETRY_DELAY_SEC=5 \
  "${ROOT_DIR}/four-systems/run_four_systems.sh" >"${RESULT_ROOT}/four-systems.log" 2>&1 \
  || { echo "Failed; see ${RESULT_ROOT}/four-systems.log" >&2; exit 1; }

echo "== NeedleDB outside the TEE, with custom I/O, and in the TEE (SplinterDB-comparison setup)"
python3 "${ROOT_DIR}/splinterdb-comparison/run_splinterdb_comparison.py" \
  --only needledb-notee needledb-notee-customio needledb \
  --runs 1 --records "${RECORDS}" --ops "${OPS}" --e-ops "${OPS}" \
  --warmup-ops "${WARMUP}" --e-warmup-ops "${WARMUP}" --cooldown-sec 1 \
  --output "${RESULT_ROOT}/splinterdb-comparison" \
  >"${RESULT_ROOT}/splinterdb-comparison.log" 2>&1 \
  || { echo "Failed; see ${RESULT_ROOT}/splinterdb-comparison.log" >&2; exit 1; }

python3 - "${RESULT_ROOT}" <<'PY'
import csv, sys
from pathlib import Path
root = Path(sys.argv[1])
names = {"splinterdb": "SplinterDB", "rocksdb": "RocksDB", "tweezer": "TWEEZER",
         "authbekv": "NeedleDB, TEE (356 MiB, EPC limit)",
         "needledb-notee": "NeedleDB, no TEE",
         "needledb-notee-customio": "NeedleDB, no TEE, custom I/O",
         "needledb": "NeedleDB, TEE (8 GiB)"}
phases = ("load", "a", "b", "c", "d", "e", "f")
results = {}
with open(root / "four-systems/throughput.tsv") as f:
    for row in csv.DictReader(f, delimiter="\t"):
        results[row["system"], row["phase"]] = float(row["throughput_ktps"])
with open(root / "splinterdb-comparison/throughput.csv") as f:
    for row in csv.DictReader(f):
        results[row["variant"], row["phase"]] = float(row["ktps"])
print("\nThroughput (K ops/s; meaningless at this size)")
print(f"{'system':38s}" + "".join(f"{p:>9s}" for p in phases))
missing = []
for system, label in names.items():
    cells = []
    for phase in phases:
        value = results.get((system, phase))
        if value is None:
            missing.append(f"{system}/{phase}")
        cells.append(f"{value:9.1f}" if value is not None else f"{'-':>9s}")
    print(f"{label:38s}" + "".join(cells))
if missing:
    sys.exit("HELLO_WORLD_FAILED missing: " + ", ".join(missing))
print("\nHELLO_WORLD_OK: all 7 systems completed load and A-F")
PY
echo "Results: ${RESULT_ROOT}"
