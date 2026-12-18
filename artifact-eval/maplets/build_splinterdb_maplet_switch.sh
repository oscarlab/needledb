#!/usr/bin/env bash
# Build the SplinterDB baseline with a switch that turns maplet lookups off, for
# the maplet experiment (paper Figure 7, Table 2).
#
# NeedleDB has a use_filter setting; SplinterDB's current API does not. This
# script copies the baseline (four-systems/build_splinterdb_baseline.sh) to
# build/splinterdb/, adds splinterdb_set_use_maplets() and has the YCSB driver
# call it with splinterdb.use_filter. With maplets off, a lookup searches every
# branch of a trunk node, as NeedleDB does with use_filter=0. Maplets are still
# built during load and compaction. The baseline itself is not modified.

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/../experiment_common.sh"

BASELINE_SOURCE="${BASELINE_SOURCE:-${SPLINTERDB_BASELINE_ROOT}}"
BUILD_JOBS="${BUILD_JOBS:-16}"
BUILD_CXX="${BUILD_CXX:-g++}"
BUILD="${SCRIPT_DIR}/build/splinterdb"
DEST="${SCRIPT_DIR}/bin/splinterdb"

if [[ ! -f "${BASELINE_SOURCE}/src/trunk.c" ]]; then
  echo "Missing SplinterDB baseline: ${BASELINE_SOURCE}" >&2
  echo "Run ../four-systems/build_splinterdb_baseline.sh first." >&2
  exit 1
fi

rm -rf "${BUILD}"
mkdir -p "${BUILD}" "${DEST}"
cp -a "${BASELINE_SOURCE}/src" "${BASELINE_SOURCE}/include" "${BASELINE_SOURCE}/tests" \
  "${BASELINE_SOURCE}/Makefile" "${BUILD}/"
cp "${YCSB_ROOT}/db/splinter_db.cc" "${BUILD}/splinter_db.cc"

python3 - "${BUILD}" <<'PY'
from pathlib import Path
import sys

build = Path(sys.argv[1])


def replace(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise SystemExit(f"Expected one patch location in {path}: {old}")
    path.write_text(text.replace(old, new))


trunk = build / "src/trunk.c"
replace(trunk, "typedef VECTOR(routing_filter) routing_filter_vector;", """\
// Benchmark-only setting, set by YCSB before it creates or opens the database.
static bool32 benchmark_use_maplets = TRUE;

void
splinterdb_set_use_maplets(int enabled)
{
   benchmark_use_maplets = enabled != 0;
   platform_error_log("Use filter %d\\n", benchmark_use_maplets);
}

typedef VECTOR(routing_filter) routing_filter_vector;""")
# Bypass both the synchronous and the asynchronous maplet lookup. Searching
# every branch needs one bit per branch; nodes have at most 64 branches.
for bundle, result in (("bndl", "found_values"), ("state->bndl", "state->found_values")):
    old = (f"if (routing_filters_equal(&{bundle}->maplet, &NULL_ROUTING_FILTER)) {{\n"
           f"      platform_assert({bundle}->num_branches <= 1);")
    new = f"""if (!benchmark_use_maplets) {{
      platform_assert({bundle}->num_branches <= 64);
      {result} = {bundle}->num_branches == 64
                         ? ~0ULL : (1ULL << {bundle}->num_branches) - 1;
   }} else {old}"""
    replace(trunk, old, new)

driver = build / "splinter_db.cc"
replace(driver, 'extern "C" {', 'extern "C" {\nvoid splinterdb_set_use_maplets(int enabled);')
replace(driver, "  // New API exposes task scheduling knobs in splinterdb_config.",
        '  splinterdb_set_use_maplets(props.GetIntProperty("splinterdb.use_filter"));\n'
        "  // New API exposes task scheduling knobs in splinterdb_config.")
PY

ycsb_sources=("${YCSB_ROOT}/ycsbc.cc" "${BUILD}/splinter_db.cc")
for source_file in "${YCSB_ROOT}"/core/*.cc "${YCSB_ROOT}"/db/*.cc; do
  case "${source_file}" in
    */db/rocks_db.cc|*/db/splinter_db.cc) continue ;;
  esac
  ycsb_sources+=("${source_file}")
done

echo "Building SplinterDB with the maplet switch (log: ${BUILD}/build.log)"
(
  make -C "${BUILD}" -j"${BUILD_JOBS}" build/release/lib/libsplinterdb.so \
    BUILD_MODE=release 'CC=gcc -Wno-error=attributes' LD=gcc AR=gcc-ar \
    GIT_VERSION=maplet-switch
  install -m 0755 "${BUILD}/build/release/lib/libsplinterdb.so" "${DEST}/libsplinterdb.so"
  # shellcheck disable=SC2016
  "${BUILD_CXX}" -std=c++17 -Ofast -g -pthread \
    -DYCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 -DYCSBC_NO_ROCKSDB \
    -DSPLINTERDB_PLATFORM_DIR=platform_linux \
    -I"${YCSB_ROOT}" -I"${BUILD}/include" \
    "${ycsb_sources[@]}" \
    -L"${DEST}" -Wl,-rpath,'$ORIGIN' -lsplinterdb -o "${DEST}/ycsbc"
) >"${BUILD}/build.log" 2>&1 || { tail -n 60 "${BUILD}/build.log" >&2; exit 1; }
verify_ratio50_artifact "${DEST}/ycsbc" "SplinterDB with the maplet switch"
{
  printf 'variant=splinterdb-maplet-switch\nsource=%s\nycsb_source=%s\n' \
    "${BASELINE_SOURCE}" "${YCSB_ROOT}"
  printf 'maplets_off=lookup_bypass\nvalue_generator=compressible_50\noptimization=-Ofast\n'
  sha256sum "${BASELINE_SOURCE}/src/trunk.c" "${BUILD}/src/trunk.c" "${BUILD}/splinter_db.cc" \
    "${DEST}/libsplinterdb.so" "${DEST}/ycsbc"
} >"${DEST}/buildinfo"
(
  cd "${SCRIPT_DIR}/bin"
  sha256sum splinterdb/* >SHA256SUMS
)
echo "SplinterDB with the maplet switch: ${DEST}/ycsbc"
