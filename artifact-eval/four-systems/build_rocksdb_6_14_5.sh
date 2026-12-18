#!/usr/bin/env bash
# Build the RocksDB 6.14.5 baseline: librocksdb.a, which the native RocksDB
# YCSB driver links, and db_bench, which compacts the loaded database.
#
# The source is the unmodified RocksDB 6.14.5 tree in the tweezer submodule.
# Its committed files are copied to ROCKSDB_6_14_5_DIR and built there, so
# the submodule stays clean. The build matches the one behind the paper's
# numbers: a release build (DEBUG_LEVEL=0: -O2, assertions off) for this
# machine's CPU, with snappy, gflags, zlib, bzip2, zstd and numa, and without
# lz4, jemalloc, TBB and memkind. The native YCSB driver links exactly those
# libraries.
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/env.sh"

set -euo pipefail

source_dir="${ROCKSDB_6_14_5_SOURCE:-${TWEEZER_ROOT}/rocksdb-6.14.5-unmodified}"
build_dir="${ROCKSDB_6_14_5_DIR}"
build_jobs="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN)}"
cxx="${CXX:-g++}"
# The Git tree of rocksdb-6.14.5-unmodified. It is the same in the TWEEZER
# authors' repository, in oscarlab/tweezer and in the tweezer submodule.
expected_tree="1728e4ecd882caf34e84d32c1adf4d3dafb758d5"
marker=".artifact-eval-source-tree"
buildinfo="${build_dir}/rocksdb-6.14.5.buildinfo"

if ! actual_tree="$(git -C "${source_dir}" rev-parse HEAD:./ 2>/dev/null)"; then
  echo "Not a Git checkout of RocksDB 6.14.5: ${source_dir}" >&2
  echo "Run 'git submodule update --init tweezer' in ${NEEDLEDB_ROOT}." >&2
  exit 1
fi
if [[ "${actual_tree}" != "${expected_tree}" ]]; then
  echo "Unexpected RocksDB 6.14.5 tree in ${source_dir}" >&2
  echo "  expected ${expected_tree}, found ${actual_tree}" >&2
  exit 1
fi
if [[ -n "$(git -C "${source_dir}" status --porcelain --untracked-files=no -- .)" ]]; then
  echo "RocksDB 6.14.5 has local changes: ${source_dir}" >&2
  exit 1
fi

if [[ -d "${build_dir}" && "$(cat "${build_dir}/${marker}" 2>/dev/null)" != "${expected_tree}" ]]; then
  if [[ -n "$(ls -A "${build_dir}")" && ! -f "${build_dir}/${marker}" ]]; then
    echo "Refusing to replace ${build_dir}: it was not created by this script." >&2
    exit 1
  fi
  rm -rf -- "${build_dir}"
fi
if [[ ! -d "${build_dir}" ]]; then
  mkdir -p "${build_dir}"
  # Run git archive from the top level: in a subdirectory it would look for
  # that subdirectory's path inside the tree.
  git -C "$(git -C "${source_dir}" rev-parse --show-toplevel)" \
    archive --format=tar "${expected_tree}" | tar -xf - -C "${build_dir}"
  printf '%s\n' "${expected_tree}" >"${build_dir}/${marker}"
fi

# RocksDB 6.14.5 predates GCC 13. Some of its headers use uint64_t without
# including <cstdint>, the bundled folly code also uses std::system_error
# without including <system_error>, and GCC 13 warns about redundant
# std::move, which RocksDB turns into errors. The folly objects are built
# first, with both headers; make then keeps them while building the rest with
# <cstdint> only. This is how the paper's library was built: every object
# compiled this way is identical to the paper's, except build_version.o,
# which records the build time.
folly_objects=(
  third-party/folly/folly/detail/Futex.o
  third-party/folly/folly/synchronization/AtomicNotification.o
  third-party/folly/folly/synchronization/DistributedMutex.o
  third-party/folly/folly/synchronization/ParkingLot.o
  third-party/folly/folly/synchronization/WaitOptions.o
)
rocksdb_make() {
  (
    cd "${build_dir}"
    env CXX="${cxx}" \
      ROCKSDB_DISABLE_LZ4=1 \
      ROCKSDB_DISABLE_JEMALLOC=1 \
      ROCKSDB_DISABLE_TBB=1 \
      ROCKSDB_DISABLE_MEMKIND=1 \
      make -j"${build_jobs}" DEBUG_LEVEL=0 DISABLE_WARNING_AS_ERROR=1 "$@"
  )
}
rocksdb_make EXTRA_CXXFLAGS="-include cstdint -include system_error" "${folly_objects[@]}"
rocksdb_make EXTRA_CXXFLAGS="-include cstdint" static_lib db_bench

for output in librocksdb.a db_bench; do
  if [[ ! -s "${build_dir}/${output}" ]]; then
    echo "RocksDB 6.14.5 build did not produce ${build_dir}/${output}" >&2
    exit 1
  fi
done

# The native YCSB driver links these compression and NUMA libraries, so
# RocksDB must have been built with all of them and with nothing else.
platform_cxxflags="$(sed -n 's/^PLATFORM_CXXFLAGS=//p' "${build_dir}/make_config.mk")"
for flag in -DSNAPPY -DGFLAGS=1 -DZLIB -DBZIP2 -DZSTD -DNUMA; do
  if ! grep -qw -- "${flag}" <<<"${platform_cxxflags}"; then
    echo "RocksDB 6.14.5 was built without ${flag}; install that library's" \
      "development package and run this script again." >&2
    exit 1
  fi
done
for flag in -DLZ4 -DROCKSDB_JEMALLOC -DTBB -DMEMKIND; do
  if grep -qw -- "${flag}" <<<"${platform_cxxflags}"; then
    echo "RocksDB 6.14.5 was unexpectedly built with ${flag}." >&2
    exit 1
  fi
done

{
  printf 'source=%s\n' "${source_dir}"
  printf 'source_tree=%s\n' "${expected_tree}"
  printf 'compiler=%s\n' "$("${cxx}" --version | head -n 1)"
  printf 'debug_level=0\n'
  printf 'platform_cxxflags=%s\n' "$(tr ' ' '\n' <<<"${platform_cxxflags}" | grep -E '^-(D|m|std)' | tr '\n' ' ')"
  printf 'platform_ldflags=%s\n' "$(sed -n 's/^PLATFORM_LDFLAGS=//p' "${build_dir}/make_config.mk")"
  (cd "${build_dir}" && sha256sum librocksdb.a db_bench include/rocksdb/version.h)
} >"${buildinfo}"

echo "Built RocksDB 6.14.5 in ${build_dir}"
cat "${buildinfo}"
