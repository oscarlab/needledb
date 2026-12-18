#!/usr/bin/env bash

# Rollback test using the in-enclave checkpoint API.
#
# Setup: NeedleDB emits a `[CHECKPOINT]` line on stdout at every clean
# dismount (when --dump-checkpoint is passed). The line contains the four
# fields that an external append-only ledger would anchor: 
# db_id, root_hash, previous_log_magic, and the head log page's auth checksum. 
#On the next mount, --verify-checkpoint <blob> reads those four fields from
# the on-disk superblock and the log head page (before this session mutates them) and
# aborts mount with `[CHECKPOINT-MISMATCH] field=<name>` if any differ.
#
# This script simulates the external ledger as two local files (the saved
# blob from a clean shutdown) and the rollback attack as restoring an older
# .db while the ledger still holds the newer blob.

set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "${SCRIPT_DIR}/.."

DB_NAME="authbekv"
DB_FILE="${DB_NAME}.db"
OLD_DB_FILE="${DB_FILE}.rollback_old"
OLD_LEDGER="rollback_old.ledger"
NEW_LEDGER="rollback_new.ledger"
TMP_LOG="rollback_tmp.log"
ADVANCE_LOG="rollback_advance.log"
SCAN_LOG="rollback_scan.log"
TEST_KEY="${TEST_KEY:-sundry}"

FIELD_LENGTH="${FIELD_LENGTH:-512}"
RECORD_COUNT="${RECORD_COUNT:-40000}"
INITIAL_OPS="${INITIAL_OPS:-100}"
ADVANCE_OPS="${ADVANCE_OPS:-100}"

usage() {
    echo "Usage: $0 [failure|success|both]"
    echo "  failure: old DB image + new ledger blob must be rejected"
    echo "  success: old DB image + matching old ledger blob must be accepted"
    echo "  both: run both scenarios"
}

cleanup_start() {
    rm -f "${TMP_LOG}" "${ADVANCE_LOG}" "${SCAN_LOG}"
    rm -f "${OLD_DB_FILE}" "${OLD_LEDGER}" "${NEW_LEDGER}"
    rm -f "${DB_FILE}"
}

# Extract the last "[CHECKPOINT]" line from a log and reformat the four
# fields as a colon-separated blob suitable for --verify-checkpoint.
extract_blob() {
    local log_file="$1"
    grep '\[CHECKPOINT\] ' "${log_file}" \
        | tail -1 \
        | sed -E 's/.*db_id=([^ ]+) root_hash=([^ ]+) log_magic=([^ ]+) log_checksum=([^ ]+).*/\1:\2:\3:\4/'
}

create_initial_db() {
    echo "Creating initial AuthBEKV database (dumps checkpoint at dismount)..."
    ./app --ycsb-test \
        -db "${DB_NAME}" \
        -threads 1 \
        -L workloads/load.spec \
        -w fieldlength "${FIELD_LENGTH}" \
        -w recordcount "${RECORD_COUNT}" \
        -W workloads/workloada.spec \
        -w operationcount "${INITIAL_OPS}" \
        --dump-checkpoint > "${TMP_LOG}" 2>&1
    if [ $? -ne 0 ]; then
        echo "Initial DB creation failed. See ${TMP_LOG}."
        exit 1
    fi
    local blob
    blob="$(extract_blob "${TMP_LOG}")"
    if [ -z "${blob}" ]; then
        echo "No [CHECKPOINT] line in ${TMP_LOG}; --dump-checkpoint not honored?"
        exit 1
    fi
    echo "${blob}" > "${OLD_LEDGER}"
    echo "Saved old ledger entry: ${blob}"
}

advance_db() {
    echo "Advancing database with workloadb (dumps new checkpoint at dismount)..."
    ./app --ycsb-test \
        -db "${DB_NAME}" \
        -threads 1 \
        -P workloads/load.spec \
        -w fieldlength "${FIELD_LENGTH}" \
        -w recordcount "${RECORD_COUNT}" \
        -W workloads/workloadb.spec \
        -w operationcount "${ADVANCE_OPS}" \
        --dump-checkpoint > "${ADVANCE_LOG}" 2>&1
    if [ $? -ne 0 ]; then
        echo "Advance phase failed. See ${ADVANCE_LOG}."
        exit 1
    fi
    local blob
    blob="$(extract_blob "${ADVANCE_LOG}")"
    if [ -z "${blob}" ]; then
        echo "No [CHECKPOINT] line in ${ADVANCE_LOG}."
        exit 1
    fi
    echo "${blob}" > "${NEW_LEDGER}"
    echo "Saved new ledger entry: ${blob}"
}

restore_old_image() {
    echo "Restoring old database image..."
    cp "${OLD_DB_FILE}" "${DB_FILE}"
}

# Runs scan with --verify-checkpoint <blob>. Returns 0 iff the enclave
# reported [CHECKPOINT-OK] and did not also emit [CHECKPOINT-MISMATCH].
run_scan_with_blob() {
    local blob="$1"
    local log_file="$2"
    ./app --scan_test "${TEST_KEY}" \
        -db "${DB_NAME}" \
        -threads 1 \
        -P workloads/load.spec \
        -w fieldlength "${FIELD_LENGTH}" \
        -w recordcount "${RECORD_COUNT}" \
        --verify-checkpoint "${blob}" > "${log_file}" 2>&1

    if grep -q '\[CHECKPOINT-MISMATCH\]' "${log_file}"; then
        return 2
    fi
    if grep -q '\[CHECKPOINT-OK\]' "${log_file}"; then
        return 0
    fi
    return 1
}

run_expected_failure() {
    restore_old_image
    local new_blob
    new_blob="$(cat "${NEW_LEDGER}")"
    echo "Running scan with restored old image + new ledger blob (expect mismatch)..."
    run_scan_with_blob "${new_blob}" "${SCAN_LOG}"
    local rc=$?
    if [ ${rc} -eq 2 ]; then
        local field
        field=$(grep -oE '\[CHECKPOINT-MISMATCH\] field=\S+' "${SCAN_LOG}" | head -1)
        echo "Rollback rejected as expected: ${field}"
        return 0
    fi
    echo "Rollback test FAILED: gate did not reject the old image. See ${SCAN_LOG}."
    return 1
}

run_expected_success() {
    restore_old_image
    local old_blob
    old_blob="$(cat "${OLD_LEDGER}")"
    echo "Running scan with restored old image + old ledger blob (expect accept)..."
    run_scan_with_blob "${old_blob}" "${SCAN_LOG}"
    local rc=$?
    if [ ${rc} -eq 0 ]; then
        echo "Matching ledger accepted as expected ([CHECKPOINT-OK])."
        return 0
    fi
    echo "Success scenario FAILED. See ${SCAN_LOG}."
    return 1
}

SCENARIO="${1:-failure}"
case "${SCENARIO}" in
    failure|success|both)
        ;;
    -h|--help)
        usage
        exit 0
        ;;
    *)
        usage
        exit 1
        ;;
esac

cleanup_start
create_initial_db
cp "${DB_FILE}" "${OLD_DB_FILE}"
echo "Saved old database image."

advance_db

overall_rc=0
case "${SCENARIO}" in
    failure)
        run_expected_failure || overall_rc=1
        ;;
    success)
        run_expected_success || overall_rc=1
        ;;
    both)
        run_expected_failure || overall_rc=1
        run_expected_success || overall_rc=1
        ;;
esac

if [ ${overall_rc} -eq 0 ]; then
    echo "Rollback ${SCENARIO} scenario passed."
fi
exit ${overall_rc}
