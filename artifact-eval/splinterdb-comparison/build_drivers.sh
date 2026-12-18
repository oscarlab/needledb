#!/usr/bin/env bash
# Build the YCSB drivers that run outside the TEE, for the SplinterDB
# comparison (paper Figure 6) and the maplet experiment (Figure 7, Table 2):
#
#   needledb-notee           NeedleDB outside the TEE: this repository's
#                            splinterdb/, with page encryption and authentication
#   needledb-notee-customio  the same, built with CUSTOM_IO=1 (I/O worker
#                            threads); Figure 6 only
#   splinterdb      the SplinterDB baseline (four-systems/build_splinterdb_baseline.sh)
#
# Each driver goes to bin/<variant>/ next to the libsplinterdb.so it was
# compiled against, and loads that library through $ORIGIN. The drivers are
# compiled directly from ../ycsb-c, without RocksDB, so the ycsb-c tree is not
# modified.

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"

NOTEE_SOURCE="${NOTEE_SOURCE:-${NEEDLEDB_ROOT}/splinterdb}"
BASELINE_SOURCE="${BASELINE_SOURCE:-${SPLINTERDB_BASELINE_ROOT}}"
BASELINE_LIBRARY="${BASELINE_LIBRARY:-${BASELINE_SOURCE}/build/release/lib/libsplinterdb.so}"
BUILD_JOBS="${BUILD_JOBS:-16}"
BUILD_CXX="${BUILD_CXX:-g++}"
BIN_DIR="${SCRIPT_DIR}/bin"
BUILD_ROOT="${SCRIPT_DIR}/build"

if [[ ! -f "${BASELINE_LIBRARY}" ]]; then
  echo "Missing SplinterDB baseline library: ${BASELINE_LIBRARY}" >&2
  echo "Run ../four-systems/build_splinterdb_baseline.sh first." >&2
  exit 1
fi

mkdir -p "${BIN_DIR}" "${BUILD_ROOT}"
rm -f "${BIN_DIR}/SHA256SUMS"

ycsb_sources=("${YCSB_ROOT}/ycsbc.cc")
for source_file in "${YCSB_ROOT}"/core/*.cc "${YCSB_ROOT}"/db/*.cc; do
  [[ "${source_file}" == */db/rocks_db.cc ]] && continue
  ycsb_sources+=("${source_file}")
done

for variant in needledb-notee needledb-notee-customio splinterdb; do
  dest="${BIN_DIR}/${variant}"
  build="${BUILD_ROOT}/${variant}"
  mkdir -p "${dest}" "${build}"
  case "${variant}" in
    needledb-notee) source_dir="${NOTEE_SOURCE}"; custom_io=0 ;;
    needledb-notee-customio) source_dir="${NOTEE_SOURCE}"; custom_io=1 ;;
    splinterdb) source_dir="${BASELINE_SOURCE}"; custom_io=0 ;;
  esac
  echo "Building ${variant} from ${source_dir} (log: ${build}/build.log)"
  (
    if [[ "${variant}" != splinterdb ]]; then
      # The same compiler settings as splinterdb/make.sh.
      make -C "${source_dir}" -j"${BUILD_JOBS}" BUILD_MODE=release \
        CC="gcc -Wno-error=attributes" LD=gcc AR=gcc-ar CUSTOM_IO="${custom_io}" \
        BUILD_DIR="${build}" "${build}/lib/libsplinterdb.so"
      install -m 0755 "${build}/lib/libsplinterdb.so" "${dest}/libsplinterdb.so"
    else
      install -m 0755 "${BASELINE_LIBRARY}" "${dest}/libsplinterdb.so"
    fi
    # shellcheck disable=SC2016
    "${BUILD_CXX}" -std=c++17 -Ofast -g -pthread \
      -DYCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 -DYCSBC_NO_ROCKSDB \
      -DSPLINTERDB_PLATFORM_DIR=platform_linux \
      -I"${YCSB_ROOT}" -I"${source_dir}/include" \
      "${ycsb_sources[@]}" \
      -L"${dest}" -Wl,-rpath,'$ORIGIN' -lsplinterdb -o "${dest}/ycsbc"
  ) >"${build}/build.log" 2>&1 || { tail -n 60 "${build}/build.log" >&2; exit 1; }
  verify_ratio50_artifact "${dest}/ycsbc" "${variant}"
  {
    printf 'variant=%s\nsource=%s\nycsb_source=%s\n' "${variant}" "${source_dir}" "${YCSB_ROOT}"
    printf 'value_generator=compressible_50\noptimization=-Ofast\nrocksdb_adapter=0\n'
    printf 'custom_io=%s\n' "${custom_io}"
    sha256sum "${dest}/libsplinterdb.so" "${dest}/ycsbc" \
      "${source_dir}/include/splinterdb/splinterdb.h" \
      "${YCSB_ROOT}/db/splinter_db.cc" "${YCSB_ROOT}/core/core_workload.cc" \
      "${YCSB_ROOT}/core/compressible_value_corpus.h"
  } >"${dest}/buildinfo"
done

(
  cd "${BIN_DIR}"
  sha256sum needledb-notee/* needledb-notee-customio/* splinterdb/* >SHA256SUMS
)
echo "Drivers ready: ${BIN_DIR}"
