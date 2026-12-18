#!/usr/bin/env bash
# Appendix A.8: NeedleDB's integrity checks. Each test builds a small
# database, then tampers with it, and passes only if NeedleDB refuses it:
#
#   rollback      restore an older database image while an external ledger
#                 holds the checkpoint of a newer one; the image must be
#                 rejected, and accepted again with its own checkpoint
#   rc_allocator  flip a byte in the allocator's reference counts
#   filter        flip a byte in a maplet (routing filter) page
#   superblock    flip a byte in the superblock
#   log_page      flip a byte in a log page
#
# The tests are ../../authbekv/hello-enclave/auth_script/. They run ./app and
# enclave.signed.so in that directory, so this script builds NeedleDB there
# first (default enclave profile). Needs no root.
#
#   ./run_integrity_tests.sh [result-dir]
set -uo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../env.sh"

RESULT_DIR="${1:-${SCRIPT_DIR}/results/integrity-$(date +%Y%m%d_%H%M%S)}"
BUILD_JOBS="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN)}"
tests=(
  "rollback --rollback-scenario both"
  "rc_allocator"
  "filter --key sundry"
  "superblock"
  "log_page"
)
outputs=(result.txt tmp.log test_scan.log rollback_tmp.log rollback_advance.log
         rollback_scan.log rollback_old.ledger rollback_new.ledger)

mkdir -p "${RESULT_DIR}"
cd "${AUTHBEKV_DIR}" || exit 1

echo "Building NeedleDB in ${AUTHBEKV_DIR} (log: ${RESULT_DIR}/build.log)"
if ! { make clean && make -j"${BUILD_JOBS}" SGX_MODE=HW SGX_DEBUG=1; } \
    >"${RESULT_DIR}/build.log" 2>&1; then
  tail -n 40 "${RESULT_DIR}/build.log" >&2
  exit 1
fi

printf 'test\tresult\tseconds\n' >"${RESULT_DIR}/summary.tsv"
failed=0
for test in "${tests[@]}"; do
  name="${test%% *}"
  mkdir -p "${RESULT_DIR}/${name}"
  rm -f authbekv.db authbekv.db.rollback_old "${outputs[@]}"
  start=$(date +%s)
  python3 auth_script/auth_test.py --strategy ${test} >"${RESULT_DIR}/${name}/test.log" 2>&1
  rc=$?
  seconds=$(( $(date +%s) - start ))
  for output in "${outputs[@]}"; do
    [[ -f "${output}" ]] && mv "${output}" "${RESULT_DIR}/${name}/"
  done
  rm -f authbekv.db authbekv.db.rollback_old
  if (( rc == 0 )); then result=pass; else result=FAIL; failed=1; fi
  printf '%s\t%s\t%s\n' "${name}" "${result}" "${seconds}" >>"${RESULT_DIR}/summary.tsv"
  printf '%-13s %s (%ss): %s\n' "${name}" "${result}" "${seconds}" \
    "$(grep -a -E 'as expected|passed|FAIL' "${RESULT_DIR}/${name}/test.log" | tail -n 1)"
done

echo "Results: ${RESULT_DIR}"
exit "${failed}"
