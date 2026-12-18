#!/usr/bin/env bash
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/env.sh"

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROCKSDB_DIR="${ROCKSDB_DIR:-${ROCKSDB_6_14_5_DIR}}"
YCSB_SOURCE_DIR="${YCSB_SOURCE_DIR:-${TWEEZER_ROOT}/Docker/tweezer}"
OUTPUT_DIR="${OUTPUT_DIR:-${SCRIPT_DIR}/bin}"
CXX="${CXX:-g++}"
YCSB_VALUE_GENERATOR="${YCSB_VALUE_GENERATOR:-compressible_50}"

case "${YCSB_VALUE_GENERATOR}" in
  compressible_50)
    GENERATOR_CXXFLAGS=(-DYCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50)
    DEFAULT_OUTPUT_NAME="ycsbc-rocksdb-6.14.5-ratio50"
    ;;
  repeated_char)
    GENERATOR_CXXFLAGS=()
    DEFAULT_OUTPUT_NAME="ycsbc-rocksdb-6.14.5-repeated-char"
    ;;
  *)
    echo "Unknown YCSB_VALUE_GENERATOR: ${YCSB_VALUE_GENERATOR}" >&2
    echo "Expected compressible_50 or repeated_char." >&2
    exit 2
    ;;
esac

OUTPUT_BIN="${OUTPUT_BIN:-${OUTPUT_DIR}/${DEFAULT_OUTPUT_NAME}}"

for required in \
  "${ROCKSDB_DIR}/include/rocksdb/version.h" \
  "${ROCKSDB_DIR}/librocksdb.a" \
  "${ROCKSDB_DIR}/db_bench" \
  "${YCSB_SOURCE_DIR}/ycsbc/ycsbc.cc" \
  "${YCSB_SOURCE_DIR}/ycsbc/core_workload.cc" \
  "${YCSB_SOURCE_DIR}/ycsbc/db_factory.cc" \
  "${YCSB_SOURCE_DIR}/ycsbc/rocks_db.cc"; do
  if [[ ! -e "${required}" ]]; then
    echo "Missing native RocksDB 6.14.5 build input: ${required}" >&2
    exit 1
  fi
done

if ! grep -q '^#define ROCKSDB_MAJOR 6$' "${ROCKSDB_DIR}/include/rocksdb/version.h" \
  || ! grep -q '^#define ROCKSDB_MINOR 14$' "${ROCKSDB_DIR}/include/rocksdb/version.h" \
  || ! grep -q '^#define ROCKSDB_PATCH 5$' "${ROCKSDB_DIR}/include/rocksdb/version.h"; then
  echo "ROCKSDB_DIR is not the required unmodified RocksDB 6.14.5 tree: ${ROCKSDB_DIR}" >&2
  exit 1
fi

mkdir -p "${OUTPUT_DIR}"

"${CXX}" \
  -O3 \
  -g \
  -std=c++17 \
  -pthread \
  "${GENERATOR_CXXFLAGS[@]}" \
  -I"${ROCKSDB_DIR}/include" \
  -I"${YCSB_SOURCE_DIR}/include" \
  "${YCSB_SOURCE_DIR}/ycsbc/ycsbc.cc" \
  "${YCSB_SOURCE_DIR}/ycsbc/core_workload.cc" \
  "${YCSB_SOURCE_DIR}/ycsbc/db_factory.cc" \
  "${YCSB_SOURCE_DIR}/ycsbc/rocks_db.cc" \
  "${ROCKSDB_DIR}/librocksdb.a" \
  -ldl \
  -lsnappy \
  -lgflags \
  -lz \
  -lbz2 \
  -lzstd \
  -lnuma \
  -o "${OUTPUT_BIN}"

echo "Built native RocksDB 6.14.5 YCSB binary: ${OUTPUT_BIN}"
echo "YCSB value generator: ${YCSB_VALUE_GENERATOR}"
if [[ "${YCSB_VALUE_GENERATOR}" == "compressible_50" ]]; then
  if ! grep -aFq '#YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50' "${OUTPUT_BIN}"; then
    echo "Built binary is missing the ratio-0.5 generator marker." >&2
    exit 1
  fi
fi

BUILDINFO="${OUTPUT_BIN}.buildinfo"
{
  printf 'rocksdb_source=%s\n' "${ROCKSDB_DIR}"
  printf 'ycsb_source=%s\n' "${YCSB_SOURCE_DIR}"
  printf 'optimization=-O3\n'
  printf 'ycsb_value_generator=%s\n' "${YCSB_VALUE_GENERATOR}"
  sha256sum "${ROCKSDB_DIR}/include/rocksdb/version.h"
  sha256sum "${ROCKSDB_DIR}/librocksdb.a"
  sha256sum "${ROCKSDB_DIR}/db_bench"
  sha256sum "${YCSB_SOURCE_DIR}/include/core/compressible_value_corpus.h"
  sha256sum "${YCSB_SOURCE_DIR}/include/core/core_workload.h"
  sha256sum "${YCSB_SOURCE_DIR}/ycsbc/core_workload.cc"
  sha256sum "${OUTPUT_BIN}"
} >"${BUILDINFO}"

# Only root can hand the outputs back to the sudo user. run_all_experiments.sh
# runs some builds as that user, where sudo sets SUDO_UID to 0 (root).
if (( EUID == 0 )) && [[ -n "${SUDO_UID:-}" && -n "${SUDO_GID:-}" ]]; then
  chown "${SUDO_UID}:${SUDO_GID}" "${OUTPUT_BIN}" "${BUILDINFO}"
fi
"${OUTPUT_BIN}" --help >/dev/null 2>&1 || true
