#!/usr/bin/env bash

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
source "${script_dir}/../experiment_common.sh"

authbekv_dir="${AUTHBEKV_DIR:-${AUTHBEKV_DIR}}"
output_app="${FILTER_OUTPUT_APP:-${FILTER_RATIO50_APP}}"
output_enclave="${FILTER_OUTPUT_ENCLAVE:-${FILTER_RATIO50_ENCLAVE}}"
build_jobs="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN)}"

for required_file in \
  "${authbekv_dir}/Makefile" \
  "${authbekv_dir}/Enclave/Enclave.config.xml" \
  "${authbekv_dir}/Common/splinterdb/tests/functional/filter_test.c" \
  "${authbekv_dir}/Common/splinterdb/src/routing_filter.c" \
  "${authbekv_dir}/Enclave/Enclave_private.pem"; do
  if [[ ! -f "${required_file}" ]]; then
    echo "Missing filter build input: ${required_file}" >&2
    exit 1
  fi
done

mkdir -p "$(dirname -- "${output_app}")" "$(dirname -- "${output_enclave}")"
stage_dir="$(mktemp -d "${script_dir}/bin/.filter-build.XXXXXX")"
originals=(app enclave.so enclave.signed.so)

restore_originals() {
  local artifact
  for artifact in "${originals[@]}"; do
    if [[ -f "${stage_dir}/original-${artifact}" ]]; then
      cp -p "${stage_dir}/original-${artifact}" "${authbekv_dir}/${artifact}"
    fi
  done
}

cleanup() {
  restore_originals
  rm -rf -- "${stage_dir}"
}
trap cleanup EXIT

for artifact in "${originals[@]}"; do
  if [[ -f "${authbekv_dir}/${artifact}" ]]; then
    cp -p "${authbekv_dir}/${artifact}" "${stage_dir}/original-${artifact}"
  fi
done

make -C "${authbekv_dir}" clean
make -C "${authbekv_dir}" \
  -j"${build_jobs}" \
  all \
  SGX_MODE=HW \
  SGX_DEBUG=1 \
  NEEDLEDB_MEASUREMENT=1 \
  ENCLAVE_PROFILE=default \
  YCSB_C_VALUE_GENERATOR_LESS_COMPRESSIBLE=0 \
  YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50=1 \
  App_Name=app.filter.ratio50 \
  Enclave_Name=enclave.filter.ratio50.so \
  Signed_Enclave_Name=enclave.filter.ratio50.signed.so

built_app="${authbekv_dir}/app.filter.ratio50"
built_enclave="${authbekv_dir}/enclave.filter.ratio50.signed.so"
test -s "${built_app}"
test -s "${built_enclave}"
grep -aFq "${VALUE_GENERATOR_STATIC_MARKER}" "${built_enclave}"
grep -aFq "${AUTHBEKV_MEASUREMENT_MARKER}" "${built_enclave}"

install -m 0755 "${built_app}" "${output_app}"
install -m 0644 "${built_enclave}" "${output_enclave}"
buildinfo="${output_enclave}.buildinfo"
{
  printf 'source=%s\n' "${authbekv_dir}"
  printf 'variant=filter_microbenchmark\n'
  printf 'optimization=-Ofast\n'
  printf 'sgx_mode=HW\n'
  printf 'sgx_debug=1\n'
  printf 'needledb_measurement=1\n'
  printf 'filter_heap=8GiB\n'
  printf 'enclave_profile=default\n'
  printf 'ycsb_generator_compiled_but_not_used=compressible_50\n'
  sha256sum "${authbekv_dir}/Enclave/Enclave.config.xml"
  sha256sum "${authbekv_dir}/Common/splinterdb/tests/functional/filter_test.c"
  sha256sum "${authbekv_dir}/Common/splinterdb/src/routing_filter.c"
  sha256sum "${output_app}"
  sha256sum "${output_enclave}"
} >"${buildinfo}"

restore_originals
trap - EXIT
rm -rf -- "${stage_dir}"

echo "Built pinned filter app: ${output_app}"
echo "Built pinned filter enclave: ${output_enclave}"
cat "${buildinfo}"
