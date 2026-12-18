#!/usr/bin/env bash
# Build the SplinterDB baseline: vmware/splinterdb at d3577f3 (the
# splinterdb-baseline submodule) with range-scan prefetch turned off
# (splinterdb-scan-prefetch-off.patch).
#
# Prefetch only runs when a range scan starts, and of the YCSB workloads only
# E scans, so the patch changes workload E alone; Load and A-D and F run the
# same code with or without it. All SplinterDB runs use this one build.
#
# The build works on a copy of the submodule in SPLINTERDB_BASELINE_ROOT (see
# env.sh), so the submodule stays clean. An existing copy is reused if it is at
# d3577f3 and has no changes other than the patch.
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/env.sh"

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source_repo="${SPLINTERDB_BASELINE_SOURCE}"
commit="d3577f30c51870a4514ddeb2e29ceca096e4e23e"
patch="${script_dir}/splinterdb-scan-prefetch-off.patch"
root="${SPLINTERDB_BASELINE_ROOT}"
build_jobs="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN)}"
library="${root}/build/release/lib/libsplinterdb.so"

if [[ ! -e "${root}" ]]; then
  if ! git -C "${source_repo}" cat-file -e "${commit}^{commit}" 2>/dev/null; then
    echo "Missing the SplinterDB baseline source at ${commit}: ${source_repo}" >&2
    echo "Run 'git submodule update --init splinterdb-baseline' in ${NEEDLEDB_ROOT}." >&2
    exit 1
  fi
  mkdir -p "$(dirname -- "${root}")"
  git clone --quiet --no-checkout "${source_repo}" "${root}"
  git -C "${root}" -c advice.detachedHead=false checkout --quiet "${commit}"
fi

if [[ "$(git -C "${root}" rev-parse HEAD)" != "${commit}" ]]; then
  if [[ -n "$(git -C "${root}" status --porcelain --untracked-files=no)" ]]; then
    echo "SplinterDB checkout has local changes and is not at ${commit}: ${root}" >&2
    exit 1
  fi
  git -C "${root}" -c advice.detachedHead=false checkout "${commit}"
fi

# Apply the patch unless it is already applied. Any other change is refused.
if git -C "${root}" apply --check "${patch}" 2>/dev/null; then
  if [[ -n "$(git -C "${root}" status --porcelain --untracked-files=no)" ]]; then
    echo "SplinterDB checkout has unexpected local changes: ${root}" >&2
    exit 1
  fi
  git -C "${root}" apply "${patch}"
elif ! git -C "${root}" apply --check --reverse "${patch}" 2>/dev/null; then
  echo "Cannot apply ${patch} to ${root}" >&2
  exit 1
fi
changed="$(git -C "${root}" status --porcelain --untracked-files=no)"
if [[ "${changed}" != " M src/core.c" ]]; then
  echo "SplinterDB checkout should differ from ${commit} only in src/core.c:" >&2
  echo "${changed}" >&2
  exit 1
fi

# SplinterDB's Makefile links src/*.c in whatever order the file system lists
# them, and with link-time optimization that order changes the generated
# library. Link in the order of the paper's build. The result matches the
# paper's library except for the version string, which here ends in "-dirty"
# because of the patch.
link_order=(
  src/platform_linux/platform_io.c src/platform_linux/platform_assert.c
  src/platform_linux/platform_mutex.c src/platform_linux/platform_log.c
  src/platform_linux/platform_buffer.c src/platform_linux/platform_threads.c
  src/platform_linux/platform_condvar.c src/platform_linux/laio.c
  src/platform_linux/shmalloc.c src/platform_linux/platform_heap.c
  src/clockcache.c src/default_data_config.c src/splinterdb.c src/btree.c
  src/merge.c src/trunk.c src/data_internal.c src/core.c src/histogram.c
  src/shard_log.c src/task.c src/util.c src/batch_rwlock.c src/memtable.c
  src/rc_allocator.c src/PackedArray.c src/mini_allocator.c
  src/routing_filter.c src/allocator.c
)
if [[ "$(cd "${root}" && find src -name '*.c' | LC_ALL=C sort)" \
      != "$(printf '%s\n' "${link_order[@]}" | LC_ALL=C sort)" ]]; then
  echo "The source files in ${root}/src do not match the link order list." >&2
  exit 1
fi

# The command the paper's build used (BUILD_MODE=release), with that order.
make -C "${root}" -j"${build_jobs}" \
  CC="gcc -Wno-error=attributes" LD=gcc CXX="${SPLINTERDB_CXX:-g++-13}" AR=gcc-ar \
  BUILD_MODE=release SRC="${link_order[*]}"

if [[ ! -s "${library}" ]]; then
  echo "SplinterDB build did not produce ${library}" >&2
  exit 1
fi

buildinfo="${library}.buildinfo"
{
  printf 'source=%s\n' "${root}"
  printf 'commit=%s\n' "${commit}"
  printf 'patch=%s\n' "$(basename -- "${patch}")"
  printf 'patch_sha256=%s\n' "$(sha256sum "${patch}" | awk '{print $1}')"
  printf 'compiler=%s\n' "$(gcc --version | head -n 1)"
  printf 'build_mode=release\n'
  sha256sum "${library}"
} >"${buildinfo}"

echo "Built the SplinterDB baseline: ${library}"
cat "${buildinfo}"
