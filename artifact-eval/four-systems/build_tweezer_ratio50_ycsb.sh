#!/usr/bin/env bash
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/env.sh"

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source_root="${TWEEZER_SOURCE_ROOT:-${TWEEZER_ROOT}/Docker/tweezer}"
gperftools_root="${TWEEZER_GPERFTOOLS_ROOT:-${TWEEZER_ROOT}/Docker/gperftools}"
image_name="${TWEEZER_IMAGE_NAME:-tweezer:0.0}"
output_dir="${TWEEZER_RATIO50_OUTPUT_DIR:-${script_dir}/bin}"
cycle_measurement="${TWEEZER_CRYPTO_CYCLE_MEASUREMENT:-0}"
case "${cycle_measurement}" in
  0)
    variant="performance"
    default_output_bin="${output_dir}/tweezer-ycsb-ratio50"
    default_output_db_bench="${output_dir}/tweezer-db-bench-ratio50"
    ;;
  1)
    variant="measured"
    default_output_bin="${output_dir}/tweezer-ycsb-ratio50-measured"
    default_output_db_bench="${output_dir}/tweezer-db-bench-ratio50-measured"
    ;;
  *)
    echo "TWEEZER_CRYPTO_CYCLE_MEASUREMENT must be 0 or 1: ${cycle_measurement}" >&2
    exit 2
    ;;
esac
output_bin="${TWEEZER_RATIO50_OUTPUT_BIN:-${default_output_bin}}"
output_db_bench="${TWEEZER_RATIO50_OUTPUT_DB_BENCH:-${TWEEZER_RATIO50_DB_BENCH:-${default_output_db_bench}}}"
build_jobs="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN)}"
optimize_level="${OPTIMIZE_LEVEL:--O2}"

required_files=(
  "${source_root}/Makefile"
  "${source_root}/include/core/compressible_value_corpus.h"
  "${source_root}/include/core/core_workload.h"
  "${source_root}/ycsbc/core_workload.cc"
  "${source_root}/ycsbc/ycsbc.cc"
  "${source_root}/sgx/encryptedblock.cc"
  "${gperftools_root}/src/page_heap.cc"
)

for required_file in "${required_files[@]}"; do
  if [[ ! -f "${required_file}" ]]; then
    echo "Missing build input: ${required_file}" >&2
    exit 1
  fi
done

if ! docker info >/dev/null 2>&1; then
  echo "Cannot access the Docker daemon. Run this script with sudo." >&2
  exit 1
fi

container_name="tweezer-ratio50-build-$$"
mkdir -p "${output_dir}"
stage_dir="$(mktemp -d "${output_dir}/.tweezer-ratio50.XXXXXX")"

cleanup() {
  docker rm -f "${container_name}" >/dev/null 2>&1 || true
  rm -rf -- "${stage_dir}"
}
trap cleanup EXIT

# The container only compiles, so it needs no SGX device.
docker run --name "${container_name}" \
  --mount "type=bind,src=${source_root},dst=/host/tweezer,readonly" \
  --mount "type=bind,src=${gperftools_root},dst=/host/gperftools,readonly" \
  -e "BUILD_JOBS=${build_jobs}" \
  -e "OPTIMIZE_LEVEL=${optimize_level}" \
  -e "TWEEZER_CYCLE_MEASUREMENT=${cycle_measurement}" \
  "${image_name}" \
  bash -lc '
    set -euo pipefail

    rm -rf /root/tweezer /root/gperftools
    cp -a /host/tweezer /root/tweezer
    cp -a /host/gperftools /root/gperftools

    if [[ "${TWEEZER_CYCLE_MEASUREMENT}" == 1 ]]; then
      measurement_flag=-DTWEEZER_CRYPTO_CYCLE_MEASUREMENT
    else
      measurement_flag=-UTWEEZER_CRYPTO_CYCLE_MEASUREMENT
    fi

    cd /root/gperftools
    make distclean >/dev/null 2>&1 || true
    ./configure --disable-shared --enable-static
    make -j"${BUILD_JOBS}" libtcmalloc_minimal.la
    cp -f .libs/libtcmalloc_minimal.a /root/libs/libtcmalloc_minimal.a

    make -C /root/tweezer clean
    make -C /root/tweezer \
      -j"${BUILD_JOBS}" \
      ycsbc_bin db_bench \
      DEBUG_LEVEL=0 PORTABLE=1 \
      NEEDLEDB_MEASUREMENT="${TWEEZER_CYCLE_MEASUREMENT}" \
      OPTIMIZE_LEVEL="${OPTIMIZE_LEVEL}" \
      EXTRA_CXXFLAGS="-DYCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 ${measurement_flag}"
  '

docker cp "${container_name}:/root/tweezer/ycsbc_bin" "${stage_dir}/tweezer-ycsb-ratio50"
docker cp "${container_name}:/root/tweezer/db_bench" "${stage_dir}/tweezer-db-bench-ratio50"
artifact="${stage_dir}/tweezer-ycsb-ratio50"
db_bench_artifact="${stage_dir}/tweezer-db-bench-ratio50"
test -s "${artifact}"
test -s "${db_bench_artifact}"
chmod 0755 "${artifact}" "${db_bench_artifact}"
readelf -h "${artifact}" >/dev/null
readelf -h "${db_bench_artifact}" >/dev/null
strings_dump="${stage_dir}/ratio50.strings"
strings "${artifact}" >"${strings_dump}"
grep -q '#YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50' "${strings_dump}"
grep -aFq '5.8.0 (2023-06-08 15:13:27)' "${artifact}"
grep -aFq '5.8.0 (2023-06-08 15:13:27)' "${db_bench_artifact}"
if [[ "${cycle_measurement}" == 1 ]]; then
  grep -aFq 'total aes-gcm ops:' "${artifact}"
  grep -aFq 'total aes-gcm ops:' "${db_bench_artifact}"
  grep -aFq 'tweezer_crypto hmac_sha3_384' "${artifact}"
  grep -aFq 'tweezer_crypto hmac_sha3_384' "${db_bench_artifact}"
  # Compaction and I/O counters (NEEDLEDB_MEASUREMENT), for Table 3.
  grep -aFq 'needledb_compaction_summary' "${artifact}"
else
  if grep -aFq 'tweezer_crypto hmac_sha3_384' "${artifact}" \
      || grep -aFq 'tweezer_crypto hmac_sha3_384' "${db_bench_artifact}" \
      || grep -aFq 'total aes-gcm ops:' "${artifact}" \
      || grep -aFq 'total aes-gcm ops:' "${db_bench_artifact}" \
      || grep -aFq 'needledb_compaction_summary' "${artifact}"; then
    echo "TWEEZER performance artifact contains measurement instrumentation" >&2
    exit 1
  fi
fi

enclave="${stage_dir}/ratio50.enclave"
copied="${stage_dir}/ratio50.copy"
encryption_dump="${stage_dir}/ratio50.encryption"
digest_dump="${stage_dir}/ratio50.digest"
objcopy --dump-section ".enclave=${enclave}" "${artifact}" "${copied}"
objdump -d -C \
  --disassemble='rocksdb::Encryption(rocksdb::Slice, unsigned char*, unsigned char*, unsigned char*, unsigned char*)' \
  "${enclave}" >"${encryption_dump}"
objdump -d -C \
  --disassemble='rocksdb::digest(unsigned char*, rocksdb::Slice, std::__cxx11::basic_string<char, std::char_traits<char>, std::allocator<char> >)' \
  "${enclave}" >"${digest_dump}"
grep -q '<EVP_aes_256_gcm>' "${encryption_dump}"
grep -q '<EVP_EncryptInit_ex>' "${encryption_dump}"
grep -q '<HMAC>' "${digest_dump}"

install -m 0755 "${artifact}" "${output_bin}"
install -m 0755 "${db_bench_artifact}" "${output_db_bench}"
buildinfo="${output_bin}.buildinfo"
{
  printf 'source=%s\n' "${source_root}"
  printf 'optimization=%s\n' "${optimize_level}"
  printf 'portable=1\n'
  printf 'scone_runtime=5.8.0 (2023-06-08 15:13:27)\n'
  printf 'crypto_flags=BLOCK_ENC,LOG_ENC,MEMTABLE,CACHE\n'
  printf 'crypto_enabled=1\n'
  printf 'crypto_disassembly_verified=1\n'
  printf 'variant=%s\n' "${variant}"
  printf 'tweezer_crypto_cycle_measurement=%s\n' "${cycle_measurement}"
  printf 'ycsb_value_generator=compressible_50\n'
  printf 'shared_corpus_bytes=1048576\n'
  printf 'ycsb_sha256=%s\n' "$(sha256sum "${output_bin}" | awk '{print $1}')"
  printf 'db_bench_sha256=%s\n' "$(sha256sum "${output_db_bench}" | awk '{print $1}')"
  sha256sum "${source_root}/include/core/compressible_value_corpus.h"
  sha256sum "${source_root}/include/core/core_workload.h"
  sha256sum "${source_root}/ycsbc/core_workload.cc"
  sha256sum "${output_bin}"
  sha256sum "${output_db_bench}"
} >"${buildinfo}"

# Only root can hand the outputs back to the sudo user. run_all_experiments.sh
# runs some builds as that user, where sudo sets SUDO_UID to 0 (root).
if (( EUID == 0 )) && [[ -n "${SUDO_UID:-}" && -n "${SUDO_GID:-}" ]]; then
  chown "${SUDO_UID}:${SUDO_GID}" \
    "${output_bin}" "${output_db_bench}" "${buildinfo}"
fi

echo "Built ratio-0.5 Tweezer ${variant} YCSB binary: ${output_bin}"
echo "Built matching Tweezer ${variant} db_bench binary: ${output_db_bench}"
cat "${buildinfo}"
