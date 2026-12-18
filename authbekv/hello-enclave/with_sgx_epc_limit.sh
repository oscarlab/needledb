#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SOURCE_FILE="${SCRIPT_DIR}/reserve_sgx_epc.c"
BUILD_DIR="$(mktemp -d /tmp/needledb-epc-reserver.XXXXXX)"
BINARY="${BUILD_DIR}/reserve_sgx_epc"
RESERVER_PID=""

cleanup() {
  if [[ -n "${RESERVER_PID}" ]] && kill -0 "${RESERVER_PID}" 2>/dev/null; then
    kill -TERM "${RESERVER_PID}" 2>/dev/null || true
    wait "${RESERVER_PID}" 2>/dev/null || true
  fi
  rm -f -- "${BINARY}"
  rmdir -- "${BUILD_DIR}" 2>/dev/null || true
}
trap cleanup EXIT

forward_signal() {
  local signal_name="$1"

  if [[ -n "${RESERVER_PID}" ]] && kill -0 "${RESERVER_PID}" 2>/dev/null; then
    kill -s "${signal_name}" "${RESERVER_PID}" 2>/dev/null || true
  fi
}
trap 'forward_signal INT' INT
trap 'forward_signal TERM' TERM
trap 'forward_signal HUP' HUP

if ! command -v cc >/dev/null 2>&1; then
  echo "Missing C compiler: cc" >&2
  exit 1
fi

cc -std=c11 -O2 -Wall -Wextra -Werror \
  -o "${BINARY}" "${SOURCE_FILE}"

# Let wrapped benchmark entry points know that the system-wide reservation is
# already active, so they do not try to create a nested reservation.
export NEEDLEDB_EPC_LIMIT_ACTIVE=1

"${BINARY}" "$@" &
RESERVER_PID=$!

set +e
while true; do
  wait "${RESERVER_PID}"
  status=$?
  if ! kill -0 "${RESERVER_PID}" 2>/dev/null; then
    break
  fi
done
set -e
RESERVER_PID=""
exit "${status}"
