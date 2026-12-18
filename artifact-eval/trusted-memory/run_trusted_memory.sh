#!/usr/bin/env bash
# Figure 8: NeedleDB's YCSB throughput (load and A-F) with a 256 MiB and a
# 2 GiB trusted cache.
#
# NeedleDB runs with the default enclave (8 GiB heap, 20 TCS) and no EPC
# limit. Everything else is as in the four-systems experiment
# (../four-systems/run_authbekv.sh): 4M records, 200K warm-up and 2M measured
# operations per workload, 4 threads, 1 KiB values, four 24 MiB memtables
# inside the cache, fanout 5, 16 branches per node, and 1.5 GiB of untrusted
# memory.
#
#   sudo ./run_trusted_memory.sh
#   sudo env REPETITIONS=1 ./run_trusted_memory.sh       # quick check
#   sudo env CACHE_SIZES_MIB="256 512 1024 2048" ./run_trusted_memory.sh
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"

CACHE_SIZES_MIB="${CACHE_SIZES_MIB:-256 2048}"
REPETITIONS="${REPETITIONS:-5}"
RESULT_ROOT="${RESULT_ROOT:-${SCRIPT_DIR}/results/trusted-memory-$(date +%Y%m%d_%H%M%S)}"
APP="${AUTHBEKV_RATIO50_APP}"
ENCLAVE="${AUTHBEKV_RATIO50_ENCLAVE}"

if (( EUID != 0 )); then
  echo "Run this experiment with sudo; it runs NeedleDB in systemd scopes." >&2
  exit 2
fi
if [[ ! -x "${APP}" || ! -f "${ENCLAVE}" ]]; then
  echo "Missing the default NeedleDB build (${APP}, ${ENCLAVE})." >&2
  echo "Build it with ../four-systems/build_authbekv_ratio50.sh." >&2
  exit 1
fi
if ! grep -qx 'enclave_profile=default' "${ENCLAVE}.buildinfo" 2>/dev/null; then
  echo "${ENCLAVE} is not a build of the default enclave profile." >&2
  exit 1
fi
heap_mib="$(python3 - "${AUTHBEKV_DIR}/Enclave/Enclave.config.xml" <<'PY'
import sys, xml.etree.ElementTree as ET
print(int(ET.parse(sys.argv[1]).getroot().findtext("HeapMaxSize"), 0) // 2**20)
PY
)"

mkdir -p "${RESULT_ROOT}"
{
  echo "experiment=trusted_memory"
  echo "cache_sizes_mib=${CACHE_SIZES_MIB}"
  echo "repetitions=${REPETITIONS}"
  echo "enclave_heap_mib=${heap_mib}"
  echo "epc_limit=none"
  echo "authbekv_app=${APP}"
  echo "authbekv_enclave=${ENCLAVE}"
} >"${RESULT_ROOT}/config.log"

read -r -a sizes <<<"${CACHE_SIZES_MIB}"
for rep in $(seq 1 "${REPETITIONS}"); do
  order=("${sizes[@]}")
  # Alternate which cache size runs first in each repetition.
  if (( rep % 2 == 0 )); then
    order=()
    for (( i = ${#sizes[@]} - 1; i >= 0; i-- )); do order+=("${sizes[i]}"); done
  fi
  for cache in "${order[@]}"; do
    echo "== repetition ${rep}, ${cache} MiB trusted cache"
    env RESULT_ROOT="${RESULT_ROOT}/cache${cache}mib" \
        RUN_ID="$(printf 'authbekv-rep%02d' "${rep}")" \
        AUTHBEKV_APP="${APP}" \
        AUTHBEKV_ENCLAVE_PATH="${ENCLAVE}" \
        ENCLAVE_HEAP_MIB="${heap_mib}" \
        EPC_LEAVE_GIB=0 \
        SPLINTERDB_CACHE_SIZE_MB="${cache}" \
        EXPECTED_TOTAL_STORAGE_MEMORY_MIB="${cache}" \
        "${SCRIPT_DIR}/../four-systems/run_authbekv.sh"
  done
done

summary="${RESULT_ROOT}/throughput-summary.tsv"
for cache in "${sizes[@]}"; do
  python3 "${SCRIPT_DIR}/../four-systems/summarize_four_systems.py" \
    "${RESULT_ROOT}/cache${cache}mib" --systems authbekv \
    --expected-repetitions "${REPETITIONS}" \
    -o "${RESULT_ROOT}/cache${cache}mib/throughput.tsv" \
    --summary "${RESULT_ROOT}/cache${cache}mib/throughput-summary.tsv"
done
{
  head -n 1 "${RESULT_ROOT}/cache${sizes[0]}mib/throughput-summary.tsv" | sed 's/^/cache_mib\t/'
  for cache in "${sizes[@]}"; do
    tail -n +2 "${RESULT_ROOT}/cache${cache}mib/throughput-summary.tsv" | sed "s/^/${cache}\t/"
  done
} >"${summary}"
echo "Results: ${RESULT_ROOT}"
echo "Summary: ${summary}"
