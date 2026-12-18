#!/usr/bin/env bash
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/env.sh"

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ycsb_dir="${YCSB_DIR:-${YCSB_ROOT}}"
ycsb_bin="${YCSB_BIN:-${script_dir}/bin/ycsbc-rocksdb-6.14.5-ratio50}"
result_root="${RESULT_ROOT:-${script_dir}/results}"
run_id="${RUN_ID:-rocksdb-load-ratio50-memtable96-cache114m-total210m-direct-$(date +%Y%m%d_%H%M%S)}"
run_root="${result_root}/${run_id}"
database_path="${run_root}/rocksdb.db"
driver_log="${run_root}/driver.log"
config_log="${run_root}/config.log"

record_count="${RECORD_COUNT:-4000000}"
threads="${THREADS:-4}"
field_length="${FIELD_LENGTH:-1024}"
field_count="${FIELD_COUNT:-1}"
zero_padding="${ZERO_PADDING:-20}"
write_buffer_size_bytes="${ROCKSDB_WRITE_BUFFER_SIZE_BYTES:-50331648}"
max_write_buffer_number="${ROCKSDB_MAX_WRITE_BUFFER_NUMBER:-2}"
min_write_buffer_number_to_merge="${ROCKSDB_MIN_WRITE_BUFFER_NUMBER_TO_MERGE:-1}"
block_cache_bytes="${ROCKSDB_BLOCK_CACHE_BYTES:-119537664}"
block_size_bytes="${ROCKSDB_BLOCK_SIZE_BYTES:-4096}"
cpu_set="${CPU_SET:-0-35}"
numa_node="${NUMA_NODE:-0}"
cooldown_sec="${COOLDOWN_SEC:-10}"

if [[ ! -x "${ycsb_bin}" ]]; then
  echo "Missing ratio-0.5 RocksDB YCSB binary: ${ycsb_bin}" >&2
  exit 1
fi
if [[ -e "${run_root}" ]]; then
  echo "Refusing to reuse result directory: ${run_root}" >&2
  exit 1
fi
if ! grep -a -q 'YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50' "${ycsb_bin}"; then
  echo "Binary does not contain the ratio-0.5 generator marker: ${ycsb_bin}" >&2
  exit 1
fi

if (( write_buffer_size_bytes * max_write_buffer_number + block_cache_bytes != 210 * 1024 * 1024 )); then
  echo "RocksDB write buffers + block cache must total 210 MiB." >&2
  exit 1
fi

mkdir -p "${run_root}"
sync
sleep "${cooldown_sec}"

taskset --cpu-list "${cpu_set}" \
  numactl --membind="${numa_node}" \
  "${ycsb_bin}" \
  -db rocksdb \
  -threads "${threads}" \
  -L "${ycsb_dir}/workloads/load.spec" \
  -w fieldlength "${field_length}" \
  -w fieldcount "${field_count}" \
  -w zeropadding "${zero_padding}" \
  -w recordcount "${record_count}" \
  -p rocksdb.database_filename "${database_path}" \
  -p rocksdb.options.write_buffer_size "${write_buffer_size_bytes}" \
  -p rocksdb.options.max_write_buffer_number "${max_write_buffer_number}" \
  -p rocksdb.options.min_write_buffer_number_to_merge "${min_write_buffer_number_to_merge}" \
  -p rocksdb.options.compression kSnappyCompression \
  -p rocksdb.options.block_based_table_factory \
    "{block_size=${block_size_bytes};block_cache=${block_cache_bytes};}" \
  2>&1 | tee "${driver_log}"

load_throughput_ktps="$(awk '
  /# Load throughput[[:space:]]*\(KTPS\)/ { expect = 1; next }
  expect && $1 == "rocksdb" { print $NF; exit }
' "${driver_log}")"
if [[ -z "${load_throughput_ktps}" ]]; then
  echo "Failed to parse RocksDB load throughput" >&2
  exit 1
fi
database_size_bytes="$(du -sb "${database_path}" | awk '{print $1}')"
binary_sha256="$(sha256sum "${ycsb_bin}" | awk '{print $1}')"

{
  echo "system=rocksdb"
  echo "rocksdb_version=6.14.5"
  echo "execution=direct_numactl_without_systemd_scope"
  echo "binary=${ycsb_bin}"
  echo "binary_sha256=${binary_sha256}"
  echo "value_generator=rocksdb_upstream_compressible_50"
  echo "value_generator_target_fraction=0.5"
  echo "value_corpus_shared_bytes=1048576"
  echo "record_count=${record_count}"
  echo "threads=${threads}"
  echo "key_size_bytes=$((4 + zero_padding))"
  echo "field_length=${field_length}"
  echo "field_count=${field_count}"
  echo "write_buffer_size_bytes=${write_buffer_size_bytes}"
  echo "max_write_buffer_number=${max_write_buffer_number}"
  echo "min_write_buffer_number_to_merge=${min_write_buffer_number_to_merge}"
  echo "total_memtable_bytes=$((write_buffer_size_bytes * max_write_buffer_number))"
  echo "block_cache_bytes=${block_cache_bytes}"
  echo "block_size_bytes=${block_size_bytes}"
  echo "compression=kSnappyCompression"
  echo "disable_wal=0"
  echo "sync=0"
  echo "cpu_set=${cpu_set}"
  echo "numa_node=${numa_node}"
  echo "memory_max_enforced=0"
  echo "drop_caches_performed=0"
  echo "load_throughput_ktps=${load_throughput_ktps}"
  echo "database_size_bytes=${database_size_bytes}"
} >"${config_log}"

echo "ROCKSDB_RATIO50_RESULT throughput_ktps=${load_throughput_ktps} database_size_bytes=${database_size_bytes}"
echo "Result directory: ${run_root}"
