# Locations used by the artifact-evaluation scripts.
#
# Every scripted experiment loads this file. Each value can be overridden from
# the environment, or from env.local.sh next to this file (not committed).

ARTIFACT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
NEEDLEDB_ROOT="$(cd -- "${ARTIFACT_ROOT}/.." && pwd)"
export ARTIFACT_ROOT NEEDLEDB_ROOT

if [[ -f "${ARTIFACT_ROOT}/env.local.sh" ]]; then
  source "${ARTIFACT_ROOT}/env.local.sh"
fi

# NeedleDB's enclave application and the scripts that run it.
export AUTHBEKV_DIR="${AUTHBEKV_DIR:-${NEEDLEDB_ROOT}/authbekv/hello-enclave}"

# YCSB-C, which drives SplinterDB and RocksDB, and the YCSB workload files.
export YCSB_ROOT="${YCSB_ROOT:-${NEEDLEDB_ROOT}/ycsb-c}"
export WORKLOAD_DIR="${WORKLOAD_DIR:-${YCSB_ROOT}/workloads}"

# Unmodified SplinterDB, the baseline for the storage-overhead measurement.
export UNMODIFIED_SPLINTERDB_ROOT="${UNMODIFIED_SPLINTERDB_ROOT:-${NEEDLEDB_ROOT}/unmodified_splinterdb}"

# Script that runs TWEEZER.
export TWEEZER_HARNESS="${TWEEZER_HARNESS:-${AUTHBEKV_DIR}/test_tweezer.sh}"

# TWEEZER (the tweezer submodule). It also holds the unmodified RocksDB 6.14.5
# that is the RocksDB baseline.
export TWEEZER_ROOT="${TWEEZER_ROOT:-${NEEDLEDB_ROOT}/tweezer}"
# Where four-systems/build_rocksdb_6_14_5.sh builds that RocksDB.
export ROCKSDB_6_14_5_DIR="${ROCKSDB_6_14_5_DIR:-${ARTIFACT_ROOT}/four-systems/build/rocksdb-6.14.5}"

# Working copies and builds of source trees from outside this repository.
export DEPS_ROOT="${DEPS_ROOT:-${ARTIFACT_ROOT}/deps}"
# The SplinterDB baseline: vmware/splinterdb at d3577f3 (the splinterdb-baseline
# submodule) with scan prefetch off. four-systems/build_splinterdb_baseline.sh
# copies the submodule to SPLINTERDB_BASELINE_ROOT, patches it and builds it there.
export SPLINTERDB_BASELINE_SOURCE="${SPLINTERDB_BASELINE_SOURCE:-${NEEDLEDB_ROOT}/splinterdb-baseline}"
export SPLINTERDB_BASELINE_ROOT="${SPLINTERDB_BASELINE_ROOT:-${DEPS_ROOT}/splinter_main_branch/splinterdb}"
