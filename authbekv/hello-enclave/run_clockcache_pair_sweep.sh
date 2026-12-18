#!/usr/bin/env bash

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${SCRIPT_DIR}" || exit 1

usage() {
  cat <<'EOF'
Usage: sudo ./run_clockcache_pair_sweep.sh [OUTPUT_DIR]

Runs paired ClockCache sweeps with the current signed enclave:
  x:      120, 130, ..., 200 MiB
  x + 32: 152, 162, ..., 232 MiB

Set SWEEP_SERIES_MODE=single to run only x, and SWEEP_LOAD_ONLY=1 to
run only the load workload.

Each cache size is run three times.  By default, each run executes load followed
by workloads A-F with warmup enabled.  A failed load or workload is retried up
to three times, with a fresh EPC monitor for every attempt.  EPC paging is
recorded separately for load and each workload.  Completed run directories are
skipped when the same
OUTPUT_DIR is supplied again, so an interrupted sweep can be resumed.

Useful environment overrides:
  SWEEP_REPETITIONS=3
  SWEEP_SERIES_MODE=paired
  SWEEP_LOAD_ONLY=0
  SWEEP_MONITOR_PREFLIGHT=1
  SWEEP_EPC_LEAVE_GIB=0.25
  SWEEP_ENCLAVE_CONFIG=Enclave/Enclave.config.xml
  SWEEP_EXPECTED_HEAP_HEX=0x16400000
  SWEEP_MEMTABLE_MB=8
  SWEEP_CACHE_USE_STATS=0
  SWEEP_RECORD_COUNT=4000000
  SWEEP_THREADS=4
  SWEEP_RUN_WORKLOADS="workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec"
  SWEEP_RUN_RETRIES=3
  SWEEP_RETRY_DELAY_SEC=10
  SWEEP_RETRY_FAILED=0
  SWEEP_DRY_RUN=0
EOF
}

if (( $# > 1 )); then
  usage >&2
  exit 2
fi

X_MIN="${SWEEP_X_MIN:-120}"
X_MAX="${SWEEP_X_MAX:-200}"
X_STEP="${SWEEP_X_STEP:-10}"
CACHE_DELTA="${SWEEP_CACHE_DELTA_MB:-32}"
REPETITIONS="${SWEEP_REPETITIONS:-3}"
EPC_LEAVE_GIB="${SWEEP_EPC_LEAVE_GIB:-0.25}"
MEMTABLE_MB="${SWEEP_MEMTABLE_MB:-8}"
DISK_SIZE_GB="${SWEEP_DISK_SIZE_GB:-20}"
RECORD_COUNT="${SWEEP_RECORD_COUNT:-4000000}"
THREADS="${SWEEP_THREADS:-4}"
FANOUT="${SWEEP_FANOUT:-5}"
MAX_BRANCHES="${SWEEP_MAX_BRANCHES:-16}"
CACHE_USE_STATS="${SWEEP_CACHE_USE_STATS:-0}"
COOLDOWN_SEC="${SWEEP_COOLDOWN_SEC:-10}"
BETWEEN_RUN_SEC="${SWEEP_BETWEEN_RUN_SEC:-10}"
PHASE_RETRIES="${SWEEP_RUN_RETRIES:-3}"
PHASE_RETRY_DELAY_SEC="${SWEEP_RETRY_DELAY_SEC:-10}"
RETRY_FAILED="${SWEEP_RETRY_FAILED:-0}"
DRY_RUN="${SWEEP_DRY_RUN:-0}"
EXPECTED_HEAP_HEX="${SWEEP_EXPECTED_HEAP_HEX:-0x16400000}"
RESERVER_NODE="${SWEEP_RESERVER_NODE:-1}"
BENCHMARK_NODE="${SWEEP_BENCHMARK_NODE:-0}"
CPU_SET="${SWEEP_CPU_SET:-0-35}"
MEMORY_LIMIT="${SWEEP_MEMORY_LIMIT:-1.5G}"
RUN_WORKLOADS="${SWEEP_RUN_WORKLOADS:-workloada.spec workloadb.spec workloadc.spec workloadd.spec workloade.spec workloadf.spec}"
SERIES_MODE="${SWEEP_SERIES_MODE:-paired}"
LOAD_ONLY="${SWEEP_LOAD_ONLY:-0}"
MONITOR_PREFLIGHT="${SWEEP_MONITOR_PREFLIGHT:-1}"
EPC_ACCOUNTING_VERSION="per_workload_retry_v5_successful_page_in_clockcache_evictions"

PHASES=(load)
if [[ "${LOAD_ONLY}" != "1" ]]; then
  read -r -a workload_specs <<<"${RUN_WORKLOADS}"
  if (( ${#workload_specs[@]} == 0 )); then
    echo "ERROR: SWEEP_RUN_WORKLOADS must name at least one workload." >&2
    exit 2
  fi
  for workload_spec in "${workload_specs[@]}"; do
    workload_basename="${workload_spec##*/}"
    phase="${workload_basename%.spec}"
    phase="${phase#workload}"
    phase="${phase,,}"
    if [[ -z "${phase}" || ! "${phase}" =~ ^[a-z0-9_-]+$ ]]; then
      echo "ERROR: cannot derive a phase name from workload: ${workload_spec}" >&2
      exit 2
    fi
    PHASES+=("${phase}")
  done
fi

for integer_value in \
  "${X_MIN}" "${X_MAX}" "${X_STEP}" "${CACHE_DELTA}" "${REPETITIONS}" \
  "${MEMTABLE_MB}" "${DISK_SIZE_GB}" "${RECORD_COUNT}" "${THREADS}" \
  "${FANOUT}" "${MAX_BRANCHES}" "${COOLDOWN_SEC}" "${BETWEEN_RUN_SEC}" \
  "${PHASE_RETRIES}" "${PHASE_RETRY_DELAY_SEC}"; do
  if [[ ! "${integer_value}" =~ ^[0-9]+$ ]]; then
    echo "ERROR: expected a non-negative integer, got: ${integer_value}" >&2
    exit 2
  fi
done

if (( X_STEP == 0 || REPETITIONS == 0 || X_MIN > X_MAX )); then
  echo "ERROR: invalid sweep range or repetition count." >&2
  exit 2
fi

case "${RETRY_FAILED}" in
  0|1) ;;
  *) echo "ERROR: SWEEP_RETRY_FAILED must be 0 or 1." >&2; exit 2 ;;
esac
case "${DRY_RUN}" in
  0|1) ;;
  *) echo "ERROR: SWEEP_DRY_RUN must be 0 or 1." >&2; exit 2 ;;
esac
case "${LOAD_ONLY}" in
  0|1) ;;
  *) echo "ERROR: SWEEP_LOAD_ONLY must be 0 or 1." >&2; exit 2 ;;
esac
case "${MONITOR_PREFLIGHT}" in
  0|1) ;;
  *) echo "ERROR: SWEEP_MONITOR_PREFLIGHT must be 0 or 1." >&2; exit 2 ;;
esac
case "${CACHE_USE_STATS}" in
  0|1) ;;
  *) echo "ERROR: SWEEP_CACHE_USE_STATS must be 0 or 1." >&2; exit 2 ;;
esac
case "${SERIES_MODE}" in
  paired|single) ;;
  *) echo "ERROR: SWEEP_SERIES_MODE must be paired or single." >&2; exit 2 ;;
esac

if (( EUID != 0 )) && [[ "${DRY_RUN}" != "1" ]]; then
  echo "ERROR: run this script with sudo; EPC reservation and bpftrace require root." >&2
  exit 2
fi

MONITOR="${SCRIPT_DIR}/monitor_sgx_epc.py"
LIMITER="${SCRIPT_DIR}/with_sgx_epc_limit.sh"
AUTHBEKV="${SCRIPT_DIR}/authbekv.sh"
PHASE_RUNNER="${SCRIPT_DIR}/run_authbekv_epc_phases.sh"
ENCLAVE_CONFIG="${SWEEP_ENCLAVE_CONFIG:-${SCRIPT_DIR}/Enclave/Enclave.config.xml}"
AUTHBEKV_APP_PATH="${AUTHBEKV_APP:-${SCRIPT_DIR}/app}"
SIGNED_ENCLAVE="${AUTHBEKV_ENCLAVE_PATH:-${SCRIPT_DIR}/enclave.signed.so}"

for required_file in \
  "${MONITOR}" "${LIMITER}" "${AUTHBEKV}" "${PHASE_RUNNER}" "${ENCLAVE_CONFIG}" \
  "${AUTHBEKV_APP_PATH}" "${SIGNED_ENCLAVE}"; do
  if [[ ! -e "${required_file}" ]]; then
    echo "ERROR: missing required file: ${required_file}" >&2
    exit 2
  fi
done

heap_min="$(sed -n 's:.*<HeapMinSize>\([^<]*\)</HeapMinSize>.*:\1:p' "${ENCLAVE_CONFIG}")"
heap_init="$(sed -n 's:.*<HeapInitSize>\([^<]*\)</HeapInitSize>.*:\1:p' "${ENCLAVE_CONFIG}")"
heap_max="$(sed -n 's:.*<HeapMaxSize>\([^<]*\)</HeapMaxSize>.*:\1:p' "${ENCLAVE_CONFIG}")"

if [[ -z "${heap_min}" || -z "${heap_init}" || -z "${heap_max}" ]]; then
  echo "ERROR: failed to read heap sizes from ${ENCLAVE_CONFIG}" >&2
  exit 2
fi
if [[ "${heap_min}" != "${heap_init}" || "${heap_init}" != "${heap_max}" ]]; then
  echo "ERROR: this sweep requires a fixed enclave heap; got min=${heap_min}, init=${heap_init}, max=${heap_max}." >&2
  exit 2
fi
if [[ "${heap_min,,}" != "${EXPECTED_HEAP_HEX,,}" ]]; then
  echo "ERROR: expected fixed heap ${EXPECTED_HEAP_HEX}, but ${ENCLAVE_CONFIG} contains ${heap_min}." >&2
  exit 2
fi
if [[ "${ENCLAVE_CONFIG}" -nt "${SIGNED_ENCLAVE}" ]]; then
  echo "ERROR: ${ENCLAVE_CONFIG} is newer than ${SIGNED_ENCLAVE}; rebuild and sign before sweeping." >&2
  exit 2
fi

timestamp="$(date +%Y%m%d_%H%M%S)"
default_output="${SCRIPT_DIR}/needle-rebuttal-q2/clockcache-pair-sweep-${timestamp}"
SWEEP_DIR="${1:-${SWEEP_DIR:-${default_output}}}"
mkdir -p "${SWEEP_DIR}/runs"
SWEEP_DIR="$(cd "${SWEEP_DIR}" && pwd)"

config_count=$(((X_MAX - X_MIN) / X_STEP + 1))
series_count=2
if [[ "${SERIES_MODE}" == "single" ]]; then
  series_count=1
fi
total_suites=$((config_count * series_count * REPETITIONS))
phases_per_suite="${#PHASES[@]}"
total_phases=$((total_suites * phases_per_suite))

if [[ -f "${SWEEP_DIR}/manifest.env" ]] \
   && ! grep -qx "epc_accounting_version=${EPC_ACCOUNTING_VERSION}" \
        "${SWEEP_DIR}/manifest.env"; then
  echo "ERROR: ${SWEEP_DIR} was created by a sweep without compatible per-workload EPC accounting." >&2
  echo "Use a new output directory; completed aggregate-only runs cannot be split retroactively." >&2
  exit 2
fi

if [[ ! -f "${SWEEP_DIR}/manifest.env" ]]; then
  {
    printf 'created_at=%q\n' "$(date --iso-8601=seconds)"
    printf 'script_dir=%q\n' "${SCRIPT_DIR}"
    printf 'heap_min=%q\n' "${heap_min}"
    printf 'heap_init=%q\n' "${heap_init}"
    printf 'heap_max=%q\n' "${heap_max}"
    printf 'expected_heap=%q\n' "${EXPECTED_HEAP_HEX}"
    printf 'x_min=%q\n' "${X_MIN}"
    printf 'x_max=%q\n' "${X_MAX}"
    printf 'x_step=%q\n' "${X_STEP}"
    printf 'cache_delta_mb=%q\n' "${CACHE_DELTA}"
    printf 'repetitions=%q\n' "${REPETITIONS}"
    printf 'epc_leave_gib=%q\n' "${EPC_LEAVE_GIB}"
    printf 'memtable_mb=%q\n' "${MEMTABLE_MB}"
    printf 'disk_size_gb=%q\n' "${DISK_SIZE_GB}"
    printf 'record_count=%q\n' "${RECORD_COUNT}"
    printf 'threads=%q\n' "${THREADS}"
    printf 'fanout=%q\n' "${FANOUT}"
    printf 'max_branches=%q\n' "${MAX_BRANCHES}"
    printf 'cache_use_stats=%q\n' "${CACHE_USE_STATS}"
    printf 'run_workloads=%q\n' "${RUN_WORKLOADS}"
    printf 'series_mode=%q\n' "${SERIES_MODE}"
    printf 'load_only=%q\n' "${LOAD_ONLY}"
    printf 'monitor_preflight=%q\n' "${MONITOR_PREFLIGHT}"
    printf 'phase_retries=%q\n' "${PHASE_RETRIES}"
    printf 'phase_retry_delay_sec=%q\n' "${PHASE_RETRY_DELAY_SEC}"
    printf 'phase_order=%q\n' "${PHASES[*]}"
    printf 'phases_per_suite=%q\n' "${phases_per_suite}"
    printf 'epc_accounting_version=%q\n' "${EPC_ACCOUNTING_VERSION}"
    printf 'transaction_epc_scope=%q\n' 'warmup_and_measurement'
    printf 'total_suites=%q\n' "${total_suites}"
    printf 'total_phases=%q\n' "${total_phases}"
    printf 'authbekv_app=%q\n' "${AUTHBEKV_APP_PATH}"
    printf 'authbekv_app_sha256=%q\n' "$(sha256sum "${AUTHBEKV_APP_PATH}" | awk '{print $1}')"
    printf 'signed_enclave=%q\n' "${SIGNED_ENCLAVE}"
    printf 'signed_enclave_sha256=%q\n' "$(sha256sum "${SIGNED_ENCLAVE}" | awk '{print $1}')"
  } >"${SWEEP_DIR}/manifest.env"
fi

extract_throughput() {
  local phase="$1"
  local log_file="$2"

  if [[ ! -f "${log_file}" ]]; then
    printf 'NA\n'
    return 0
  fi

  if [[ "${phase}" == "load" ]]; then
    awk '
      /# Load throughput[[:space:]]*\(KTPS\)/ { in_section = 1; next }
      in_section && /Throughput[[:space:]]*=/ {
        value = $NF
        sub(/^=/, "", value)
        in_section = 0
      }
      END { if (value != "") print value; else print "NA" }
    ' "${log_file}"
  else
    awk '
      /# Transaction throughput[[:space:]]*\(KTPS\)/ { in_section = 1; next }
      in_section && /Throughput[[:space:]]*=/ {
        value = $NF
        sub(/^=/, "", value)
        in_section = 0
      }
      END { if (value != "") print value; else print "NA" }
    ' "${log_file}"
  fi
}

extract_clockcache_evictions() {
  local log_file="$1"

  if [[ ! -f "${log_file}" ]]; then
    printf 'NA\n'
    return 0
  fi

  awk '
    /CLOCKCACHE_TOTAL_EVICTIONS=/ {
      value = $0
      sub(/^.*CLOCKCACHE_TOTAL_EVICTIONS=/, "", value)
      sub(/[^0-9].*$/, "", value)
      if (value ~ /^[0-9]+$/)
        last_value = value
    }
    END { if (last_value != "") print last_value; else print "NA" }
  ' "${log_file}"
}

find_phase_log() {
  local run_dir="$1"
  local phase="$2"
  local pattern

  if [[ "${phase}" == "load" ]]; then
    pattern='*_load.*.log'
  else
    pattern="*_workloads_workload${phase}.spec.*.log"
  fi

  find "${run_dir}/authbekv" -maxdepth 1 -type f -name "${pattern}" \
    -printf '%T@ %p\n' 2>/dev/null | sort -nr | awk 'NR == 1 { $1=""; sub(/^ /, ""); print }'
}

write_run_results() {
  local run_dir="$1"
  local repetition="$2"
  local x="$3"
  local variant="$4"
  local cache_mb="$5"
  local command_status="$6"
  local phase phase_log throughput total_evictions

  printf 'repetition\tx_mib\tvariant\tcache_mib\tphase\tthroughput_ktps\trun_status\n' \
    >"${run_dir}/throughput.tsv"
  for phase in "${PHASES[@]}"; do
    phase_log="$(find_phase_log "${run_dir}" "${phase}")"
    throughput="$(extract_throughput "${phase}" "${phase_log}")"
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
      "${repetition}" "${x}" "${variant}" "${cache_mb}" "${phase}" \
      "${throughput}" "${command_status}" >>"${run_dir}/throughput.tsv"
  done

  printf 'repetition\tx_mib\tvariant\tcache_mib\tphase\ttotal_evictions\trun_status\n' \
    >"${run_dir}/cache-evictions.tsv"
  for phase in "${PHASES[@]}"; do
    phase_log="$(find_phase_log "${run_dir}" "${phase}")"
    total_evictions="$(extract_clockcache_evictions "${phase_log}")"
    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
      "${repetition}" "${x}" "${variant}" "${cache_mb}" "${phase}" \
      "${total_evictions}" "${command_status}" \
      >>"${run_dir}/cache-evictions.tsv"
  done

  awk -v repetition="${repetition}" \
      -v x="${x}" \
      -v variant="${variant}" \
      -v cache_mb="${cache_mb}" \
      -v command_status="${command_status}" \
      -v phase_list="${PHASES[*]}" '
    BEGIN {
      phase_count = split(phase_list, phase_order, /[[:space:]]+/)
    }
    /^EPC_PHASE_RUN_BEGIN / {
      current_phase = ""
      for (i = 2; i <= NF; i++) {
        split($i, field, "=")
        if (field[1] == "phase")
          current_phase = field[2]
      }
    }
    /^EPC_SUMMARY / {
      if (current_phase != "") {
        for (i = 2; i <= NF; i++) {
          split($i, field, "=")
          metric[current_phase, field[1]] = field[2]
        }
        saw_summary[current_phase] = 1
      }
    }
    /^Monitored command exited with status / {
      if (current_phase != "")
        monitor_status[current_phase] = $NF
    }
    /^EPC_PHASE_RUN_END / {
      ended_phase = ""
      ended_status = ""
      for (i = 2; i <= NF; i++) {
        split($i, field, "=")
        if (field[1] == "phase")
          ended_phase = field[2]
        else if (field[1] == "status")
          ended_status = field[2]
      }
      if (ended_phase != "")
        phase_status[ended_phase] = ended_status
      current_phase = ""
    }
    /^EPC_RESERVE_VERIFY / {
      for (i = 2; i <= NF; i++) {
        split($i, field, "=")
        if (field[1] == "unchanged")
          reserve_unchanged = field[2]
      }
    }
    END {
      print "repetition\tx_mib\tvariant\tcache_mib\tphase\tpage_in_calls\tpage_out_calls\tpage_in_bytes\tpage_out_bytes\tmonitor_status\tphase_status\tsuite_status\treserve_unchanged\tsuccessful_page_in_calls\tsuccessful_page_in_bytes"
      for (phase_index = 1; phase_index <= phase_count; phase_index++) {
        phase = phase_order[phase_index]
        printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
          repetition,
          x,
          variant,
          cache_mb,
          phase,
          saw_summary[phase] ? metric[phase, "page_in_calls"] : "NA",
          saw_summary[phase] ? metric[phase, "page_out_calls"] : "NA",
          saw_summary[phase] ? metric[phase, "page_in_bytes"] : "NA",
          saw_summary[phase] ? metric[phase, "page_out_bytes"] : "NA",
          monitor_status[phase] != "" ? monitor_status[phase] : "NA",
          phase_status[phase] != "" ? phase_status[phase] : "NA",
          command_status,
          reserve_unchanged != "" ? reserve_unchanged : "NA",
          saw_summary[phase] && metric[phase, "successful_page_in_calls"] != "" \
            ? metric[phase, "successful_page_in_calls"] : "NA",
          saw_summary[phase] && metric[phase, "successful_page_in_bytes"] != "" \
            ? metric[phase, "successful_page_in_bytes"] : "NA"
      }
    }
  ' "${run_dir}/suite.log" >"${run_dir}/epc.tsv"
}

rebuild_aggregates() {
  local table

  table="${SWEEP_DIR}/throughput.tsv"
  printf 'repetition\tx_mib\tvariant\tcache_mib\tphase\tthroughput_ktps\trun_status\n' >"${table}"
  while IFS= read -r file; do
    awk -F '\t' 'BEGIN { OFS = "\t" } NR > 1 { sub(/^=/, "", $6); print }' \
      "${file}" >>"${table}"
  done < <(find "${SWEEP_DIR}/runs" -mindepth 2 -maxdepth 2 -type f \
    -name throughput.tsv -print | sort)

  table="${SWEEP_DIR}/epc.tsv"
  printf 'repetition\tx_mib\tvariant\tcache_mib\tphase\tpage_in_calls\tpage_out_calls\tpage_in_bytes\tpage_out_bytes\tmonitor_status\tphase_status\tsuite_status\treserve_unchanged\tsuccessful_page_in_calls\tsuccessful_page_in_bytes\n' >"${table}"
  while IFS= read -r file; do
    tail -n +2 "${file}" >>"${table}"
  done < <(find "${SWEEP_DIR}/runs" -mindepth 2 -maxdepth 2 -type f \
    -name epc.tsv -print | sort)

  table="${SWEEP_DIR}/cache-evictions.tsv"
  printf 'repetition\tx_mib\tvariant\tcache_mib\tphase\ttotal_evictions\trun_status\n' \
    >"${table}"
  while IFS= read -r file; do
    tail -n +2 "${file}" >>"${table}"
  done < <(find "${SWEEP_DIR}/runs" -mindepth 2 -maxdepth 2 -type f \
    -name cache-evictions.tsv -print | sort)

  awk -F '\t' '
    BEGIN {
      OFS = "\t"
      print "cache_mib", "phase", "completed_runs", "mean_throughput_ktps", "min_throughput_ktps", "max_throughput_ktps"
    }
    NR > 1 && $6 != "NA" && $7 == 0 {
      key = $4 SUBSEP $5
      count[key]++
      sum[key] += $6
      if (!(key in min) || $6 < min[key]) min[key] = $6
      if (!(key in max) || $6 > max[key]) max[key] = $6
    }
    END {
      for (key in count) {
        split(key, part, SUBSEP)
        printf "%s\t%s\t%d\t%.6f\t%.6f\t%.6f\n",
          part[1], part[2], count[key], sum[key] / count[key], min[key], max[key]
      }
    }
  ' "${SWEEP_DIR}/throughput.tsv" | {
    IFS= read -r header
    printf '%s\n' "${header}"
    sort -t $'\t' -k1,1n -k2,2
  } >"${SWEEP_DIR}/throughput-summary.tsv"

  awk -F '\t' '
    BEGIN {
      OFS = "\t"
      print "cache_mib", "phase", "completed_runs", "mean_page_in_calls", "mean_page_out_calls", "min_page_in_calls", "max_page_in_calls", "min_page_out_calls", "max_page_out_calls", "successful_page_in_completed_runs", "mean_successful_page_in_calls", "min_successful_page_in_calls", "max_successful_page_in_calls"
    }
    NR > 1 && $6 != "NA" && $7 != "NA" \
           && $10 == 0 && $11 == 0 && $12 == 0 && $13 == 1 {
      key = $4 SUBSEP $5
      count[key]++
      in_sum[key] += $6
      out_sum[key] += $7
      if (!(key in in_min) || $6 < in_min[key]) in_min[key] = $6
      if (!(key in in_max) || $6 > in_max[key]) in_max[key] = $6
      if (!(key in out_min) || $7 < out_min[key]) out_min[key] = $7
      if (!(key in out_max) || $7 > out_max[key]) out_max[key] = $7
      if ($14 != "" && $14 != "NA") {
        successful_count[key]++
        successful_sum[key] += $14
        if (!(key in successful_min) || $14 < successful_min[key])
          successful_min[key] = $14
        if (!(key in successful_max) || $14 > successful_max[key])
          successful_max[key] = $14
      }
    }
    END {
      for (key in count) {
        split(key, part, SUBSEP)
        printf "%s\t%s\t%d\t%.3f\t%.3f\t%d\t%d\t%d\t%d\t%d\t%s\t%s\t%s\n",
          part[1], part[2], count[key],
          in_sum[key] / count[key], out_sum[key] / count[key],
          in_min[key], in_max[key], out_min[key], out_max[key],
          successful_count[key],
          successful_count[key] \
            ? sprintf("%.3f", successful_sum[key] / successful_count[key]) \
            : "NA",
          successful_count[key] ? successful_min[key] : "NA",
          successful_count[key] ? successful_max[key] : "NA"
      }
    }
  ' "${SWEEP_DIR}/epc.tsv" | {
    IFS= read -r header
    printf '%s\n' "${header}"
    sort -t $'\t' -k1,1n -k2,2
  } >"${SWEEP_DIR}/epc-summary.tsv"

  awk -F '\t' '
    BEGIN {
      OFS = "\t"
      print "cache_mib", "phase", "completed_runs", "mean_total_evictions", "min_total_evictions", "max_total_evictions"
    }
    NR > 1 && $6 != "NA" && $7 == 0 {
      key = $4 SUBSEP $5
      count[key]++
      sum[key] += $6
      if (!(key in min) || $6 < min[key]) min[key] = $6
      if (!(key in max) || $6 > max[key]) max[key] = $6
    }
    END {
      for (key in count) {
        split(key, part, SUBSEP)
        printf "%s\t%s\t%d\t%.3f\t%d\t%d\n",
          part[1], part[2], count[key], sum[key] / count[key], min[key], max[key]
      }
    }
  ' "${SWEEP_DIR}/cache-evictions.tsv" | {
    IFS= read -r header
    printf '%s\n' "${header}"
    sort -t $'\t' -k1,1n -k2,2
  } >"${SWEEP_DIR}/cache-evictions-summary.tsv"
}

echo "ClockCache sweep"
echo "  output:       ${SWEEP_DIR}"
echo "  enclave heap: ${heap_min} (fixed)"
echo "  EPC left:     ${EPC_LEAVE_GIB} GiB"
echo "  x range:      ${X_MIN}..${X_MAX} MiB by ${X_STEP}"
echo "  series mode:  ${SERIES_MODE}"
if [[ "${SERIES_MODE}" == "paired" ]]; then
  echo "  paired cache: x + ${CACHE_DELTA} MiB"
fi
echo "  load only:    ${LOAD_ONLY}"
echo "  cache stats:  ${CACHE_USE_STATS}"
echo "  repetitions:  ${REPETITIONS}"
echo "  phase retries: ${PHASE_RETRIES}"
echo "  suites:       ${total_suites}"
echo "  phases:       ${total_phases}"

if [[ "${DRY_RUN}" != "1" && "${MONITOR_PREFLIGHT}" == "1" ]]; then
  preflight_log="${SWEEP_DIR}/epc-monitor-preflight.log"
  echo "Checking EPC monitor probes before the sweep"
  if ! python3 "${MONITOR}" \
      -i 0.1 \
      -f "${SWEEP_DIR}/epc-monitor-preflight.png" -- \
      /bin/true >"${preflight_log}" 2>&1; then
    cat "${preflight_log}" >&2
    echo "ERROR: EPC monitor preflight failed; no benchmark runs were started." >&2
    exit 2
  fi
  cat "${preflight_log}"
fi

completed_this_invocation=0
failed_this_invocation=0

for ((repetition = 1; repetition <= REPETITIONS; repetition++)); do
  x_values=()
  if (( repetition % 2 == 1 )); then
    for ((x = X_MIN; x <= X_MAX; x += X_STEP)); do
      x_values+=("${x}")
    done
  else
    for ((x = X_MAX; x >= X_MIN; x -= X_STEP)); do
      x_values+=("${x}")
    done
  fi

  if [[ "${SERIES_MODE}" == "single" ]]; then
    variants=(base)
  elif (( repetition % 2 == 1 )); then
    variants=(base plus32)
  else
    variants=(plus32 base)
  fi

  for x in "${x_values[@]}"; do
    for variant in "${variants[@]}"; do
      if [[ "${variant}" == "base" ]]; then
        cache_mb="${x}"
      else
        cache_mb=$((x + CACHE_DELTA))
      fi

      printf -v run_name 'rep%02d-x%03d-%s-cache%03dm' \
        "${repetition}" "${x}" "${variant}" "${cache_mb}"
      run_dir="${SWEEP_DIR}/runs/${run_name}"

      if [[ -f "${run_dir}/.finished" ]]; then
        if [[ -f "${run_dir}/.failed" && "${RETRY_FAILED}" == "1" ]]; then
          echo "RETRY ${run_name}"
          rm -f "${run_dir}/.finished" "${run_dir}/.failed"
        else
          echo "SKIP completed ${run_name}"
          continue
        fi
      fi

      if [[ "${DRY_RUN}" == "1" ]]; then
        echo "PLAN ${run_name}"
        continue
      fi

      mkdir -p "${run_dir}/authbekv" "${run_dir}/iostat"
      {
        printf 'started_at=%q\n' "$(date --iso-8601=seconds)"
        printf 'repetition=%q\n' "${repetition}"
        printf 'x_mib=%q\n' "${x}"
        printf 'variant=%q\n' "${variant}"
        printf 'cache_mib=%q\n' "${cache_mb}"
      } >"${run_dir}/config.env"

      echo "RUN_START name=${run_name} cache_mib=${cache_mb} repetition=${repetition}"

      env \
        EPC_LEAVE_GIB=0 \
        SPLINTERDB_MEMTABLE_CAPACITY_MB="${MEMTABLE_MB}" \
        SPLINTERDB_CACHE_SIZE_MB="${cache_mb}" \
        SPLINTERDB_DISK_SIZE_GB="${DISK_SIZE_GB}" \
        SPLINTERDB_FANOUT="${FANOUT}" \
        SPLINTERDB_MAX_BRANCHES_PER_NODE="${MAX_BRANCHES}" \
        SPLINTERDB_CACHE_USE_STATS="${CACHE_USE_STATS}" \
        RECORD_COUNT="${RECORD_COUNT}" \
        THREADS="${THREADS}" \
        RUN_RETRIES=0 \
        RUN_WORKLOADS="${RUN_WORKLOADS}" \
        RUN_LOG_OUT_DIR="${run_dir}/authbekv" \
        IOSTAT_OUT_DIR="${run_dir}/iostat" \
        COOLDOWN_SEC="${COOLDOWN_SEC}" \
        CPU_SET="${CPU_SET}" \
        NUMA_NODE="${BENCHMARK_NODE}" \
        LIMIT="${MEMORY_LIMIT}" \
        EPC_PHASE_RETRIES="${PHASE_RETRIES}" \
        EPC_PHASE_RETRY_DELAY_SEC="${PHASE_RETRY_DELAY_SEC}" \
        numactl --cpunodebind="${RESERVER_NODE}" \
          "${LIMITER}" --leave-gib "${EPC_LEAVE_GIB}" -- \
            numactl --cpunodebind="${BENCHMARK_NODE}" --membind="${BENCHMARK_NODE}" \
              env EPC_PHASE_MONITOR="${MONITOR}" \
                EPC_PHASE_AUTHBEKV="${AUTHBEKV}" \
                EPC_PHASE_LOAD_ONLY="${LOAD_ONLY}" \
                "${PHASE_RUNNER}" "${run_dir}" \
        2>&1 | tee "${run_dir}/suite.log"
      pipeline_status=("${PIPESTATUS[@]}")
      command_status="${pipeline_status[0]}"
      if (( pipeline_status[1] != 0 && command_status == 0 )); then
        command_status="${pipeline_status[1]}"
      fi

      write_run_results \
        "${run_dir}" "${repetition}" "${x}" "${variant}" "${cache_mb}" \
        "${command_status}"

      {
        printf 'finished_at=%q\n' "$(date --iso-8601=seconds)"
        printf 'command_status=%q\n' "${command_status}"
      } >"${run_dir}/status.env"
      touch "${run_dir}/.finished"

      if (( command_status == 0 )); then
        touch "${run_dir}/.success"
        rm -f "${run_dir}/.failed"
        completed_this_invocation=$((completed_this_invocation + 1))
        echo "RUN_DONE name=${run_name} status=0"
      else
        touch "${run_dir}/.failed"
        rm -f "${run_dir}/.success"
        failed_this_invocation=$((failed_this_invocation + 1))
        echo "RUN_DONE name=${run_name} status=${command_status} result=failed-continuing"
      fi

      rebuild_aggregates
      sleep "${BETWEEN_RUN_SEC}"
    done
  done
done

if [[ "${DRY_RUN}" == "1" ]]; then
  echo "Dry run complete; no benchmarks were launched."
  exit 0
fi

rebuild_aggregates
echo "Sweep invocation complete"
echo "  successful this invocation: ${completed_this_invocation}"
echo "  failed this invocation:     ${failed_this_invocation}"
echo "  raw throughput:             ${SWEEP_DIR}/throughput.tsv"
echo "  mean throughput summary:    ${SWEEP_DIR}/throughput-summary.tsv"
echo "  per-workload EPC results:   ${SWEEP_DIR}/epc.tsv"
echo "  mean EPC summary:           ${SWEEP_DIR}/epc-summary.tsv"
echo "  ClockCache evictions:       ${SWEEP_DIR}/cache-evictions.tsv"
echo "  mean eviction summary:      ${SWEEP_DIR}/cache-evictions-summary.tsv"
