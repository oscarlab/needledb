#!/usr/bin/env bash

set -euo pipefail

# Reproduce the NeedleDB load-only EPC-pressure sweep collected on 2026-08-27.
# An optional first argument selects the output directory.
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"
BENCHMARK_DIR="${BENCHMARK_DIR:-${AUTHBEKV_DIR}}"
OUTPUT_DIR="${1:-${SCRIPT_DIR}/run-$(date +%Y%m%d_%H%M%S)}"
# The sweep uses the epc enclave profile (356 MiB heap, 5 TCS).
AUTHBEKV_APP="${AUTHBEKV_APP:-${AUTHBEKV_RATIO50_EPC_APP}}"
AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH:-${AUTHBEKV_RATIO50_EPC_ENCLAVE}}"
AUTHBEKV_CONFIG="${AUTHBEKV_CONFIG:-${AUTHBEKV_DIR}/Enclave/Enclave.epc.config.xml}"
SWEEP_X_MIN="${SWEEP_X_MIN:-90}"
SWEEP_X_MAX="${SWEEP_X_MAX:-230}"
SWEEP_X_STEP="${SWEEP_X_STEP:-20}"
SWEEP_REPETITIONS="${SWEEP_REPETITIONS:-5}"
# The paper's load size; a smaller value gives a quick functional check.
SWEEP_RECORD_COUNT="${SWEEP_RECORD_COUNT:-4000000}"
for value in "$SWEEP_X_MIN" "$SWEEP_X_MAX" "$SWEEP_X_STEP" "$SWEEP_REPETITIONS" "$SWEEP_RECORD_COUNT"; do
  if ! [[ "$value" =~ ^[1-9][0-9]*$ ]]; then
    echo "Sweep bounds, step and repetitions must be positive integers." >&2
    exit 2
  fi
done
if (( SWEEP_X_MIN > SWEEP_X_MAX || SWEEP_REPETITIONS < 2 )); then
  echo "Invalid sweep range or fewer than two repetitions." >&2
  exit 2
fi
mapfile -t expected_caches < <(seq "$SWEEP_X_MIN" "$SWEEP_X_STEP" "$SWEEP_X_MAX")

verify_ratio50_artifact "${AUTHBEKV_ENCLAVE_PATH}" "EPC sweep AuthBKV enclave"
reject_artifact_marker "${AUTHBEKV_ENCLAVE_PATH}" "${AUTHBEKV_MEASUREMENT_MARKER}" "EPC sweep AuthBKV performance enclave"
print_value_generator_config

mkdir -p "${OUTPUT_DIR}"

launcher=(env)
if (( EUID != 0 )); then
  launcher=(sudo env)
fi

"${launcher[@]}" \
  AUTHBEKV_APP="${AUTHBEKV_APP}" \
  AUTHBEKV_ENCLAVE_PATH="${AUTHBEKV_ENCLAVE_PATH}" \
  SWEEP_X_MIN="${SWEEP_X_MIN}" \
  SWEEP_X_MAX="${SWEEP_X_MAX}" \
  SWEEP_X_STEP="${SWEEP_X_STEP}" \
  SWEEP_REPETITIONS="${SWEEP_REPETITIONS}" \
  SWEEP_SERIES_MODE=single \
  SWEEP_LOAD_ONLY=1 \
  SWEEP_CACHE_USE_STATS=1 \
  SWEEP_EPC_LEAVE_GIB=0.25 \
  SWEEP_ENCLAVE_CONFIG="${AUTHBEKV_CONFIG}" \
  SWEEP_EXPECTED_HEAP_HEX="${AUTHBEKV_EPC_HEAP_HEX}" \
  SWEEP_MEMTABLE_MB="${AUTHBEKV_MEMTABLE_CAPACITY_MB_DEFAULT}" \
  SWEEP_DISK_SIZE_GB=20 \
  SWEEP_RECORD_COUNT="${SWEEP_RECORD_COUNT}" \
  SWEEP_THREADS=4 \
  SWEEP_FANOUT=5 \
  SWEEP_MAX_BRANCHES=16 \
  SWEEP_RUN_RETRIES=3 \
  SWEEP_RETRY_DELAY_SEC=10 \
  SWEEP_MONITOR_PREFLIGHT=1 \
  SWEEP_BETWEEN_RUN_SEC=10 \
  "${BENCHMARK_DIR}/run_clockcache_pair_sweep.sh" "${OUTPUT_DIR}" \
  2>&1 | tee "${OUTPUT_DIR}/sweep.log"

expected_banners=$((${#expected_caches[@]} * SWEEP_REPETITIONS))
observed_banners="$(grep -aFc "${VALUE_GENERATOR_BANNER}" "${OUTPUT_DIR}/sweep.log" || true)"
if (( observed_banners < expected_banners )); then
  echo "Expected at least ${expected_banners} ratio-0.5 runtime banners; observed ${observed_banners}." >&2
  exit 1
fi
echo "VALUE_GENERATOR_RUNTIME_OK experiment=EPC_pressure_sweep banners=${observed_banners} expected_minimum=${expected_banners}"

python3 "${SCRIPT_DIR}/summarize_epc_sweep.py" \
  "${OUTPUT_DIR}" \
  --expected "${SWEEP_REPETITIONS}" \
  --expected-caches "${expected_caches[@]}" \
  --output "${OUTPUT_DIR}/statistical-summary.tsv"
echo "EPC throughput, paging, and ClockCache eviction mean and sample SD: ${OUTPUT_DIR}/statistical-summary.tsv"
