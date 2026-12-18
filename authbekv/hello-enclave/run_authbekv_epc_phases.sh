#!/usr/bin/env bash

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${SCRIPT_DIR}" || exit 1

usage() {
  cat <<'EOF'
Usage: ./run_authbekv_epc_phases.sh OUTPUT_DIR

Runs AuthBKV load and each workload named by RUN_WORKLOADS under a separate
monitor_sgx_epc.py instance.  The caller is expected to hold any synthetic EPC
reservation around this script so that the same physical-EPC limit applies to
all phases.

EPC_PHASE_RETRIES controls how many times a failed phase is retried (default:
0).  Every retry starts a new monitor instance, so the successful attempt's EPC
counts are not combined with earlier failed attempts.

Set EPC_PHASE_LOAD_ONLY=1 to stop after the monitored load phase.

Load counting begins at "# Load operations begin:".  Transaction counting
begins at the first "# Transaction operations begin:" in each workload
process, so a run with --warmup includes both its warmup and measured
transactions.  Matching end markers stop counting before enclave teardown.
All marker delays are outside the reported throughput interval.
EOF
}

if (( $# != 1 )); then
  usage >&2
  exit 2
fi

OUTPUT_DIR="$1"
MONITOR="${EPC_PHASE_MONITOR:-${SCRIPT_DIR}/monitor_sgx_epc.py}"
AUTHBEKV="${EPC_PHASE_AUTHBEKV:-${SCRIPT_DIR}/authbekv.sh}"
RUN_WORKLOADS="${RUN_WORKLOADS:-workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec}"
PHASE_RETRIES="${EPC_PHASE_RETRIES:-0}"
PHASE_RETRY_DELAY_SEC="${EPC_PHASE_RETRY_DELAY_SEC:-10}"
LOAD_ONLY="${EPC_PHASE_LOAD_ONLY:-0}"

for integer_value in "${PHASE_RETRIES}" "${PHASE_RETRY_DELAY_SEC}"; do
  if [[ ! "${integer_value}" =~ ^[0-9]+$ ]]; then
    echo "ERROR: phase retry settings must be non-negative integers; got: ${integer_value}" >&2
    exit 2
  fi
done

case "${LOAD_ONLY}" in
  0|1) ;;
  *) echo "ERROR: EPC_PHASE_LOAD_ONLY must be 0 or 1." >&2; exit 2 ;;
esac

if [[ ! -f "${MONITOR}" ]]; then
  echo "ERROR: missing EPC monitor: ${MONITOR}" >&2
  exit 2
fi
if [[ ! -x "${AUTHBEKV}" ]]; then
  echo "ERROR: missing executable AuthBKV runner: ${AUTHBEKV}" >&2
  exit 2
fi

mkdir -p "${OUTPUT_DIR}"
OUTPUT_DIR="$(cd "${OUTPUT_DIR}" && pwd)"

cleanup_database() {
  # A normal all-in-one authbekv.sh run removes these at exit.  The phased
  # runner deliberately preserves the loaded DB between processes, then
  # restores the normal cleanup behavior here.
  rm -f -- "${SCRIPT_DIR}/authbekv.db" "${SCRIPT_DIR}/authbekv.db.after_load"
}
trap cleanup_database EXIT

run_phase() {
  local phase="$1"
  local start_marker="$2"
  local stop_marker="$3"
  shift 3

  local attempt status
  local max_attempts=$((PHASE_RETRIES + 1))

  for ((attempt = 1; attempt <= max_attempts; attempt++)); do
    echo "EPC_PHASE_RUN_BEGIN phase=${phase} attempt=${attempt} max_attempts=${max_attempts}"
    python3 "${MONITOR}" \
      --start-marker "${start_marker}" \
      --stop-marker "${stop_marker}" \
      -f "${OUTPUT_DIR}/epc-paging-${phase}.png" -- \
      "$@"
    status=$?
    echo "EPC_PHASE_RUN_END phase=${phase} attempt=${attempt} status=${status}"

    if (( status == 0 )); then
      return 0
    fi
    if (( attempt < max_attempts )); then
      echo "EPC_PHASE_RETRY phase=${phase} failed_attempt=${attempt} next_attempt=$((attempt + 1)) delay_sec=${PHASE_RETRY_DELAY_SEC}"
      sleep "${PHASE_RETRY_DELAY_SEC}"
    fi
  done

  return "${status}"
}

run_phase load '# Load operations begin:' '# Load operations end:' \
  env EPC_LEAVE_GIB=0 RUN_RETRIES=0 \
    "${AUTHBEKV}" --keep-db --load-only --skip-warmup
phase_status=$?
if (( phase_status != 0 )); then
  exit "${phase_status}"
fi
if [[ "${LOAD_ONLY}" == "1" ]]; then
  exit 0
fi

read -r -a workloads <<<"${RUN_WORKLOADS}"
if (( ${#workloads[@]} == 0 )); then
  echo "ERROR: RUN_WORKLOADS must name at least one workload." >&2
  exit 2
fi

for workload in "${workloads[@]}"; do
  workload_basename="${workload##*/}"
  phase="${workload_basename%.spec}"
  phase="${phase#workload}"
  if [[ -z "${phase}" || ! "${phase}" =~ ^[A-Za-z0-9_-]+$ ]]; then
    echo "ERROR: cannot derive a phase name from workload: ${workload}" >&2
    exit 2
  fi
  phase="${phase,,}"

  run_phase "${phase}" \
    '# Transaction operations begin:' '# Transaction operations end:' \
    env EPC_LEAVE_GIB=0 RUN_RETRIES=0 RUN_WORKLOADS="${workload}" \
      "${AUTHBEKV}" --skip-load --warmup
  phase_status=$?
  if (( phase_status != 0 )); then
    exit "${phase_status}"
  fi
done
