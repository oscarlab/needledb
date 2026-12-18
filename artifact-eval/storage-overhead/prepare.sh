#!/usr/bin/env bash
# Build AuthBKV and the SplinterDB version it is based on, each with the same
# storage report compiled in. Sources are copied into build/ and patched there;
# the source trees in this repository are never modified.
set -euo pipefail
umask 0002

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd -- "${HERE}/.." && pwd)"
# shellcheck source=../experiment_common.sh
source "${ROOT}/experiment_common.sh"

# AuthBKV: this repository's enclave application.
AUTHBKV_SOURCE="${AUTHBKV_SOURCE:-${AUTHBEKV_DIR}}"
# Baseline: the SplinterDB tree AuthBKV was forked from (not upstream main).
BASE_SOURCE="${BASE_SOURCE:-${UNMODIFIED_SPLINTERDB_ROOT}}"
# Native YCSB driver (supports the old SplinterDB API used by the base tree).
YCSB_SOURCE="${YCSB_SOURCE:-${YCSB_ROOT}}"
BUILD_JOBS="${BUILD_JOBS:-16}"
BUILD_CXX="${BUILD_CXX:-g++-13}"

BUILD="${HERE}/build"
BIN="${HERE}/bin"
mkdir -p "${BUILD}" "${BIN}"
exec 9>"${BUILD}/build.lock"
flock -n 9 || { echo "Another storage-overhead build is running." >&2; exit 1; }
exec 8>"${HERE}/run.lock"
flock -n 8 || { echo "A storage-overhead run is active; not replacing its binaries." >&2; exit 1; }
rm -f "${BIN}/SHA256SUMS"

copy_report_sources() {
  install -m 0644 "${HERE}"/src/storage_report_common.h "${HERE}"/src/*.inc "$1/"
}

echo "== AuthBKV: copying ${AUTHBKV_SOURCE}"
rm -rf "${BUILD}/authbkv"
mkdir -p "${BUILD}/authbkv"
# Only the build inputs: the directory also holds built binaries and databases.
rsync -a --exclude='*.o' --exclude='*.d' \
  "${AUTHBKV_SOURCE}/Makefile" "${AUTHBKV_SOURCE}/App" \
  "${AUTHBKV_SOURCE}/Common" "${AUTHBKV_SOURCE}/Enclave" "${BUILD}/authbkv/"
copy_report_sources "${BUILD}/authbkv/Common/splinterdb/src"
python3 "${HERE}/patch_sources.py" authbkv "${BUILD}/authbkv"
# The value-size experiment's enclave (356 MiB heap, 20 TCS).
AUTHBKV_MAKE=(SGX_MODE=HW SGX_DEBUG=1 NEEDLEDB_MEASUREMENT=0 ENCLAVE_PROFILE=tweezer
  YCSB_C_VALUE_GENERATOR_LESS_COMPRESSIBLE=0 YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50=1
  App_Name=app.storage Enclave_Name=enclave.storage.so
  Signed_Enclave_Name=enclave.storage.signed.so)
echo "== AuthBKV: building (log: ${BUILD}/authbkv-build.log)"
(cd "${BUILD}/authbkv" && make -j"${BUILD_JOBS}" all "${AUTHBKV_MAKE[@]}") \
  >"${BUILD}/authbkv-build.log" 2>&1 \
  || { tail -n 60 "${BUILD}/authbkv-build.log" >&2; exit 1; }
mkdir -p "${BIN}/authbkv"
install -m 0755 "${BUILD}/authbkv/app.storage" "${BIN}/authbkv/app"
install -m 0644 "${BUILD}/authbkv/enclave.storage.signed.so" "${BIN}/authbkv/enclave.signed.so"
install -m 0644 "${BUILD}/authbkv/Enclave/Enclave.tweezer.config.xml" "${BIN}/authbkv/Enclave.config.xml"
verify_ratio50_artifact "${BIN}/authbkv/enclave.signed.so" "storage-overhead AuthBKV enclave"
reject_artifact_marker "${BIN}/authbkv/enclave.signed.so" "${AUTHBEKV_MEASUREMENT_MARKER}" \
  "storage-overhead AuthBKV enclave"
require_artifact_marker "${BIN}/authbkv/enclave.signed.so" "STORAGE_REPORT" \
  "storage-overhead AuthBKV enclave"

echo "== Base SplinterDB: copying ${BASE_SOURCE}"
rm -rf "${BUILD}/base"
mkdir -p "${BUILD}/base/splinterdb" "${BUILD}/base/ycsb-c"
rsync -a --exclude='*.o' --exclude='*.d' \
  "${BASE_SOURCE}/Makefile" "${BASE_SOURCE}/src" "${BASE_SOURCE}/include" \
  "${BASE_SOURCE}/tests" "${BUILD}/base/splinterdb/"
copy_report_sources "${BUILD}/base/splinterdb/src"
python3 "${HERE}/patch_sources.py" base-lib "${BUILD}/base/splinterdb"
BASE_MAKE=(BUILD_MODE=release 'CC=gcc -Wno-error=attributes' "CXX=${BUILD_CXX}"
  LD=gcc AR=gcc-ar "BUILD_DIR=${BUILD}/base/out")
echo "== Base SplinterDB: building library (log: ${BUILD}/base-build.log)"
make -C "${BUILD}/base/splinterdb" -j"${BUILD_JOBS}" "${BASE_MAKE[@]}" \
  "${BUILD}/base/out/lib/libsplinterdb.so" >"${BUILD}/base-build.log" 2>&1 \
  || { tail -n 60 "${BUILD}/base-build.log" >&2; exit 1; }

echo "== Base SplinterDB: building native YCSB driver"
rsync -a --exclude='*.o' --exclude='*.d' \
  "${YCSB_SOURCE}/ycsbc.cc" "${YCSB_SOURCE}/core" "${YCSB_SOURCE}/db" \
  "${YCSB_SOURCE}/lib" "${YCSB_SOURCE}/workloads" "${BUILD}/base/ycsb-c/"
python3 "${HERE}/patch_sources.py" base-ycsb "${BUILD}/base/ycsb-c"
cat >"${BUILD}/base/ycsb-c/db_factory_splinter.cc" <<'CPP'
#include "db/db_factory.h"
#include "db/splinter_db.h"
ycsbc::DB *ycsbc::DBFactory::CreateDB(utils::Properties &props, bool preloaded) {
  if (props["dbname"] == "splinterdb") return new SplinterDB(props, preloaded);
  return nullptr;
}
CPP
mkdir -p "${BIN}/base"
install -m 0755 "${BUILD}/base/out/lib/libsplinterdb.so" "${BIN}/base/libsplinterdb.so"
# shellcheck disable=SC2016
(cd "${BUILD}/base/ycsb-c" && "${BUILD_CXX}" -std=c++17 -Ofast -g -pthread \
  -DYCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 -DSPLINTERDB_PLATFORM_DIR=platform_linux \
  -I. -I"${BUILD}/base/splinterdb/include" \
  ycsbc.cc core/core_workload.cc db/splinter_db.cc db_factory_splinter.cc \
  -L"${BIN}/base" -Wl,-rpath,'$ORIGIN' -lsplinterdb -o "${BIN}/base/ycsbc") \
  >>"${BUILD}/base-build.log" 2>&1 \
  || { tail -n 60 "${BUILD}/base-build.log" >&2; exit 1; }
verify_ratio50_artifact "${BIN}/base/ycsbc" "storage-overhead base YCSB driver"
require_artifact_marker "${BIN}/base/libsplinterdb.so" "STORAGE_REPORT" \
  "storage-overhead base library"

{
  echo "build_date=$(date --iso-8601=seconds)"
  echo "authbkv_source=${AUTHBKV_SOURCE}"
  echo "base_source=${BASE_SOURCE}"
  echo "base_source_git=$(git -C "${BASE_SOURCE}" rev-parse HEAD 2>/dev/null || echo unknown)"
  echo "ycsb_source=${YCSB_SOURCE}"
  printf 'authbkv_make='; printf '%q ' "${AUTHBKV_MAKE[@]}"; echo
  printf 'base_make='; printf '%q ' "${BASE_MAKE[@]}"; echo
  echo "# report sources"
  sha256sum "${HERE}"/src/* "${HERE}/patch_sources.py"
  echo "# key inputs"
  sha256sum "${AUTHBKV_SOURCE}/Enclave/Enclave.tweezer.config.xml" \
    "${BASE_SOURCE}/src/btree.c" "${BASE_SOURCE}/src/trunk.c" "${BASE_SOURCE}/src/routing_filter.c" \
    "${YCSB_SOURCE}/ycsbc.cc" "${YCSB_SOURCE}/db/splinter_db.cc" "${YCSB_SOURCE}/core/core_workload.cc"
} >"${BIN}/buildinfo"
(cd "${BIN}" && sha256sum authbkv/* base/* >SHA256SUMS)
echo "Storage-overhead binaries ready: ${BIN}"
