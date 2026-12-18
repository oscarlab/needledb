#!/usr/bin/env bash
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/env.sh"

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ycsb_source="${YCSB_SOURCE_DIR:-${TWEEZER_ROOT}/Docker/tweezer}"
ycsb_include="${YCSB_INCLUDE_DIR:-${ycsb_source}/include}"
# RocksDB's own Random, which db_bench's value generator uses.
rocksdb_source="${ROCKSDB_6_14_5_SOURCE:-${TWEEZER_ROOT}/rocksdb-6.14.5-unmodified}"
test_binary="$(mktemp /tmp/test-ratio50-corpus.XXXXXX)"

cleanup() {
  rm -f -- "${test_binary}"
}
trap cleanup EXIT

g++ -O2 -std=c++17 \
  -I"${ycsb_include}" \
  -I"${rocksdb_source}" \
  -I"${rocksdb_source}/include" \
  "${script_dir}/test_ratio50_corpus.cc" \
  "${rocksdb_source}/util/random.cc" \
  -lsnappy \
  -pthread \
  -o "${test_binary}"

"${test_binary}"
