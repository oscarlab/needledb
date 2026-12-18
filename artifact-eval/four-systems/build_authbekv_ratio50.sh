#!/usr/bin/env bash
source "$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)/env.sh"

set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
authbekv_dir="${AUTHBEKV_DIR:-${AUTHBEKV_DIR}}"
output_dir="${AUTHBEKV_RATIO50_OUTPUT_DIR:-${script_dir}/bin}"
measurement="${AUTHBEKV_MEASUREMENT:-0}"
profile="${ENCLAVE_PROFILE:-default}"
# Enclave profiles are described in ../../authbekv/hello-enclave/Makefile. The
# measured builds are for the crypto experiment, which includes TWEEZER
# (tweezer profile), and for the compaction and I/O experiment (default profile).
case "${measurement}:${profile}" in
  0:default) suffix="" ;;
  0:tweezer) suffix="-tweezer" ;;
  0:epc) suffix="-epc" ;;
  1:tweezer) suffix="-measured" ;;
  1:default) suffix="-measured-default" ;;
  *)
    echo "Unsupported build: AUTHBEKV_MEASUREMENT=${measurement} ENCLAVE_PROFILE=${profile}" >&2
    echo "ENCLAVE_PROFILE is default, tweezer or epc; measured builds use tweezer or default." >&2
    exit 2
    ;;
esac
if [[ "${measurement}" == 1 ]]; then
  variant="measured"
else
  variant="performance"
fi
default_output_app="${output_dir}/authbekv-app-ratio50${suffix}"
default_output_enclave="${output_dir}/authbekv-enclave-ratio50${suffix}.signed.so"
build_stem="ratio50${suffix//-/.}"
output_app="${AUTHBEKV_RATIO50_OUTPUT_APP:-${default_output_app}}"
output_enclave="${AUTHBEKV_RATIO50_OUTPUT_ENCLAVE:-${default_output_enclave}}"
build_jobs="${BUILD_JOBS:-$(getconf _NPROCESSORS_ONLN)}"

required_files=(
  "${authbekv_dir}/Makefile"
  "${authbekv_dir}/App/App.cpp"
  "${authbekv_dir}/Enclave/Enclave.config.xml"
  "${authbekv_dir}/Enclave/Enclave_private.pem"
  "${authbekv_dir}/Enclave/YCSB-C/core/compressible_value_corpus.h"
  "${authbekv_dir}/Enclave/YCSB-C/core/core_workload.cpp"
  "${authbekv_dir}/Enclave/YCSB-C/core/core_workload.h"
)
for required_file in "${required_files[@]}"; do
  if [[ ! -f "${required_file}" ]]; then
    echo "Missing AuthBKV build input: ${required_file}" >&2
    exit 1
  fi
done

mkdir -p "${output_dir}"
stage_dir="$(mktemp -d "${output_dir}/.authbekv-ratio50.XXXXXX")"
originals=(app enclave.so enclave.signed.so enclave.filter.signed.so)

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
  NEEDLEDB_MEASUREMENT="${measurement}" \
  ENCLAVE_PROFILE="${profile}" \
  YCSB_C_VALUE_GENERATOR_LESS_COMPRESSIBLE=0 \
  YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50=1 \
  App_Name="app.${build_stem}" \
  Enclave_Name="enclave.${build_stem}.so" \
  Signed_Enclave_Name="enclave.${build_stem}.signed.so"

built_app="${authbekv_dir}/app.${build_stem}"
built_enclave="${authbekv_dir}/enclave.${build_stem}.signed.so"
test -s "${built_app}"
test -s "${built_enclave}"
strings "${built_enclave}" >"${stage_dir}/enclave.strings"
grep -q '^#YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 enabled; target_ratio=0.5;' \
  "${stage_dir}/enclave.strings"
if grep -q '^#YCSB_C_VALUE_GENERATOR_LESS_COMPRESSIBLE enabled;' \
  "${stage_dir}/enclave.strings"; then
  echo "AuthBKV ratio-0.5 enclave unexpectedly contains the old generator" >&2
  exit 1
fi
if [[ "${measurement}" == 1 ]]; then
  grep -q 'AES-GCM measurement enabled' "${stage_dir}/enclave.strings"
else
  if grep -q 'AES-GCM measurement enabled' "${stage_dir}/enclave.strings"; then
    echo "AuthBKV performance enclave contains measurement instrumentation" >&2
    exit 1
  fi
fi

install -m 0755 "${built_app}" "${output_app}"
install -m 0644 "${built_enclave}" "${output_enclave}"
buildinfo="${output_enclave}.buildinfo"
{
  printf 'source=%s\n' "${authbekv_dir}"
  printf 'optimization=-Ofast\n'
  printf 'sgx_mode=HW\n'
  printf 'sgx_debug=1\n'
  printf 'variant=%s\n' "${variant}"
  printf 'needledb_measurement=%s\n' "${measurement}"
  printf 'enclave_profile=%s\n' "${profile}"
  printf 'ycsb_value_generator=compressible_50\n'
  printf 'shared_corpus_bytes=1048576\n'
  sha256sum "${authbekv_dir}/Enclave/YCSB-C/core/compressible_value_corpus.h"
  sha256sum "${authbekv_dir}/Enclave/YCSB-C/core/core_workload.h"
  sha256sum "${authbekv_dir}/Enclave/YCSB-C/core/core_workload.cpp"
  sha256sum "${output_app}"
  sha256sum "${output_enclave}"
} >"${buildinfo}"

restore_originals
trap - EXIT
rm -rf -- "${stage_dir}"

echo "Built AuthBKV ratio-0.5 ${variant} app: ${output_app}"
echo "Built AuthBKV ratio-0.5 ${variant} enclave: ${output_enclave}"
cat "${buildinfo}"
