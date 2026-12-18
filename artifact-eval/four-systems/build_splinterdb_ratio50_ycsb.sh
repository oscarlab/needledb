#!/usr/bin/env bash
# Build the YCSB driver for the SplinterDB baseline from ycsb-c, with the 50%
# compressible value generator and without ycsb-c's RocksDB adapter
# (YCSBC_ROCKSDB=0), so the driver does not depend on RocksDB.

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"

YCSB_DIR="${YCSB_DIR:-${YCSB_ROOT}}"
OUTPUT_BIN="${OUTPUT_BIN:-${SPLINTERDB_RATIO50_BIN}}"
SPLINTER_ROOT="${SPLINTER_ROOT:-${SPLINTERDB_BASELINE_ROOT}}"
SPLINTER_INCLUDE_DIR="${SPLINTER_INCLUDE_DIR:-${SPLINTER_ROOT}/include}"
SPLINTER_LIB_DIR="${SPLINTER_LIB_DIR:-${SPLINTER_ROOT}/build/release/lib}"
SPLINTER_SHARED_LIBRARY="${SPLINTER_LIB_DIR}/libsplinterdb.so"
OPTIMIZATION="-Ofast"

for required in \
  "${YCSB_DIR}/core/compressible_value_corpus.h" \
  "${YCSB_DIR}/core/core_workload.cc" \
  "${SPLINTER_SHARED_LIBRARY}"; do
  if [[ ! -e "${required}" ]]; then
    echo "Missing SplinterDB YCSB build input: ${required}" >&2
    exit 1
  fi
done
if ! grep -q 'YCSBC_ROCKSDB' "${YCSB_DIR}/Makefile"; then
  echo "${YCSB_DIR} cannot build a driver without RocksDB (no YCSBC_ROCKSDB switch)." >&2
  exit 1
fi

make_vars=(YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50=1 YCSBC_ROCKSDB=0)
make -C "${YCSB_DIR}" clean
make -C "${YCSB_DIR}/core" "${make_vars[@]}" \
  CFLAGS="-std=c++17 -c -g ${OPTIMIZATION} -Wall -I.."
make -C "${YCSB_DIR}/db" "${make_vars[@]}" \
  SPLINTER_ROOT="${SPLINTER_ROOT}" \
  SPLINTER_INCLUDE_DIR="${SPLINTER_INCLUDE_DIR}" \
  CFLAGS="-std=c++17 -c -g ${OPTIMIZATION} -Wall -D SPLINTERDB_PLATFORM_DIR=platform_linux"
make -C "${YCSB_DIR}" ycsbc "${make_vars[@]}" \
  SPLINTER_INCLUDE_DIR="${SPLINTER_INCLUDE_DIR}" \
  SPLINTER_LIB_DIR="${SPLINTER_LIB_DIR}" \
  CFLAGS="-std=c++17 -g ${OPTIMIZATION} -Wall -pthread -I./ -I${SPLINTER_INCLUDE_DIR}"

test -s "${YCSB_DIR}/ycsbc"
needed="$(readelf -d "${YCSB_DIR}/ycsbc" | awk '/NEEDED/ {print $NF}')"
if grep -q rocksdb <<<"${needed}"; then
  echo "The SplinterDB YCSB driver still links RocksDB:" >&2
  echo "${needed}" >&2
  exit 1
fi
mkdir -p "$(dirname -- "${OUTPUT_BIN}")"
install -m 0755 "${YCSB_DIR}/ycsbc" "${OUTPUT_BIN}"
verify_ratio50_artifact "${OUTPUT_BIN}" "SplinterDB"

BUILDINFO="${OUTPUT_BIN}.buildinfo"
{
  printf 'source=%s\n' "${YCSB_DIR}"
  printf 'splinter_source=%s\n' "${SPLINTER_ROOT}"
  printf 'splinter_shared_library=%s\n' "${SPLINTER_SHARED_LIBRARY}"
  printf 'rocksdb_adapter=0\n'
  printf 'optimization=%s\n' "${OPTIMIZATION}"
  printf 'ycsb_value_generator=compressible_50\n'
  printf 'shared_corpus_bytes=%s\n' "${VALUE_GENERATOR_SHARED_CORPUS_BYTES}"
  sha256sum "${YCSB_DIR}/core/compressible_value_corpus.h"
  sha256sum "${YCSB_DIR}/core/core_workload.h"
  sha256sum "${YCSB_DIR}/core/core_workload.cc"
  sha256sum "${SPLINTER_SHARED_LIBRARY}"
  sha256sum "${OUTPUT_BIN}"
} >"${BUILDINFO}"

# Only root can hand the outputs back to the sudo user. run_all_experiments.sh
# runs some builds as that user, where sudo sets SUDO_UID to 0 (root).
if (( EUID == 0 )) && [[ -n "${SUDO_UID:-}" && -n "${SUDO_GID:-}" ]]; then
  chown "${SUDO_UID}:${SUDO_GID}" "${OUTPUT_BIN}" "${BUILDINFO}"
fi

echo "Built ratio-0.5 SplinterDB YCSB binary: ${OUTPUT_BIN}"
cat "${BUILDINFO}"
