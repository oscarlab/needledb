# NeedleDB artifact evaluation

This directory holds everything needed to reproduce the evaluation of the paper
"NeedleDB: Simpler and Faster Data Protection for Key-Value Stores". The scripts build
NeedleDB (called AuthBeKV or AuthBKV in the scripts) and the systems it is compared
with, SplinterDB, RocksDB and TWEEZER, run every experiment, and summarize the
results in the form of the paper's figures and tables.

The README has two parts: **Getting Started** (build everything and
run a tiny example on every system) and **Detailed Instructions** (the full
evaluation, claim by claim).

## Repository layout

| Path | Contents |
|---|---|
| `authbekv/hello-enclave/` | NeedleDB inside an SGX enclave: `Enclave/` runs inside the TEE (memtable, trunk, branches, trusted cache, YCSB-C), `App/` is the untrusted host, `Common/splinterdb/` is the SplinterDB code both sides share. |
| `splinterdb/` | NeedleDB's code outside the TEE. |
| `unmodified_splinterdb/` | The SplinterDB version NeedleDB is built on, used for the storage-overhead comparison. |
| `ycsb-c/` | YCSB-C, the benchmark driver for SplinterDB and NeedleDB outside the TEE. |
| `tweezer/` (submodule) | TWEEZER, and the unmodified RocksDB 6.14.5 used as the RocksDB baseline. |
| `splinterdb-baseline/` (submodule) | The SplinterDB baseline: vmware/splinterdb at d3577f3. |
| `artifact-eval/` | This directory: the experiment scripts. |

Inside `artifact-eval/`:

| Path | Contents |
|---|---|
| `run_all_experiments.sh` | Builds and checks every system, then runs the experiments. |
| `hello-world/` | The Getting Started check: every system on 1K records. |
| `four-systems/` | Build scripts for every system, and the YCSB comparison of the four systems (Figure 9). Binaries go to `four-systems/bin/`. |
| `crypto/` | Cryptographic work during the load (Table 1). |
| `thread-scaling/`, `value-sizes/` | Workload C with 1-16 threads (Figure 14); workload A with 64 B to 1 KiB values (Figure 13). |
| `filter/` | Plain and authenticated maplet latency (Figure 11). |
| `epc-pressure/` | Load throughput and EPC paging as the trusted cache shrinks (Figure 12). |
| `splinterdb-comparison/` | SplinterDB and NeedleDB outside and inside the TEE (Figure 6). |
| `maplets/` | Maplets on and off (Figure 7, Table 2). |
| `trusted-memory/` | NeedleDB with a 256 MiB and a 2 GiB trusted cache (Figure 8). |
| `compaction-io/` | Compaction and I/O during the load (Table 3). |
| `storage-overhead/` | Space NeedleDB uses compared with the SplinterDB version it is built on. |
| `integrity/` | NeedleDB's integrity checks (Appendix A.8). |
| `env.sh`, `experiment_common.sh` | Source locations (override them in `env.local.sh`), and settings shared by all experiments. |

# Getting Started

## 1. The machine

The experiments need an Intel SGX2 machine with a large EPC (NeedleDB uses at most ~2 GiB of EPC), root access, two NUMA nodes, and an NVMe SSD with about
300 GiB free for the largest experiment. We ran the artifact on:

| | |
|---|---|
| CPU | 2 x Intel Xeon Platinum 8360Y (36 cores, 2.4 GHz), SGX2 |
| EPC | 15.9 GiB (7.95 GiB per socket) |
| Memory | 250 GB |
| Storage | Samsung 990 PRO 1 TB NVMe SSD (databases), separate system disk |
| OS | Ubuntu 20.04.6, Linux 6.7 with the in-kernel SGX driver |
| Software | Intel SGX SDK 2.26 and PSW, Intel SGX SSL (OpenSSL 3.0.17), GCC 13.1, Python 3.8, Docker 26.1 |

Reviewers can run the artifact on our machine, with everything installed and built.

## 2. Get the code

```bash
git clone https://github.com/oscarlab/needledb.git && cd needledb
git checkout ae-monolithic
git submodule update --init tweezer splinterdb-baseline   # the rocksdb submodule is not needed
```

## 3. Install the dependencies

**Packages.**

```bash
sudo apt-get install build-essential ocaml ocamlbuild automake autoconf libtool wget \
    python-is-python3 libssl-dev git cmake perl libxxhash-dev libaio-dev \
    libcurl4-openssl-dev protobuf-compiler libprotobuf-dev debhelper reprepro unzip \
    sysstat pkgconf libboost-dev libboost-system-dev libboost-thread-dev lsb-release \
    libsystemd0 numactl libgflags-dev libsnappy-dev libzstd-dev libbz2-dev zlib1g-dev \
    libnuma-dev libgoogle-perftools-dev
```

The SGX SDK build needs Node.js 14 or later.

**Intel SGX SDK and PSW** (into `/opt/intel/sgxsdk`; build outside the repository):

```bash
git clone https://github.com/intel/linux-sgx.git && cd linux-sgx
make preparation
make sdk_install_pkg
sudo ./linux/installer/bin/sgx_linux_x64_sdk_*.bin --prefix /opt/intel
source /opt/intel/sgxsdk/environment
make deb_psw_pkg   # then install the packages in linux/installer/deb with dpkg -i:
                   # libsgx-headers, libsgx-enclave-common, libsgx-urts, libsgx-launch,
                   # libsgx-quote-ex, libsgx-uae-service, sgx-aesm-service
```

**Intel SGX SSL** (into `/opt/intel/sgxssl`; also outside the repository):

```bash
git clone https://github.com/intel/intel-sgx-ssl.git
cd intel-sgx-ssl/openssl_source
wget https://github.com/openssl/openssl/releases/download/openssl-3.0.17/openssl-3.0.17.tar.gz
cd ../Linux && source /opt/intel/sgxsdk/environment && make all && sudo make install
```

**TWEEZER's Docker image.** TWEEZER runs under SCONE 5.8.0. Install Docker, register
for SCONE's container registry (see <https://sconedocs.github.io/>), and build
the image from the `tweezer` submodule, as in "Installation using Docker" in
`tweezer/README.md`. From the repository root:

```bash
cd tweezer && docker build -t tweezer:0.0 ./ && cd ..
```

Skip that README's SGX driver installation and its `script/compile.sh`: the
scripts here build TWEEZER (TWEEZER's own script compiles for the build machine's
CPU, and on CPUs with AVX-512 the result can crash at startup under SCONE).

## 4. Build

```bash
cd artifact-eval
sudo ./run_all_experiments.sh --build-only                               # every system, and checks
./four-systems/build_authbekv_ratio50.sh                                 # NeedleDB, default enclave
python3 splinterdb-comparison/run_splinterdb_comparison.py --prepare-only  # NeedleDB outside the TEE
```

`run_all_experiments.sh --build-only` asks for sudo once, builds NeedleDB's enclave
variants, the SplinterDB baseline, RocksDB 6.14.5 and TWEEZER, checks every build,
and ends with `Build/preflight complete; experiments were not started.` Its logs are
in `controller_runs/<id>/logs/`.

## 5. Run the tiny example

```bash
sudo ./hello-world/run_hello_world.sh
```

Every system loads 1K records and runs 1K operations of each YCSB workload A-F, with
the settings of the full experiments: SplinterDB, RocksDB, TWEEZER, NeedleDB outside
the TEE (with and without custom I/O), and NeedleDB in the TEE.

It prints a table of throughput for every system and phase, and ends with
`HELLO_WORLD_OK`. The throughput means nothing at this size; the check
shows that every system builds and runs on the machine. Logs are in
`hello-world/results/hello-world-<time>/`.

# Detailed Instructions
## Settings shared by all experiments

Keys are 24 B and values 1 KiB (except the value-size experiment), from a
50%-compressible generator modeled on RocksDB's db_bench. YCSB uses four threads
(except thread scaling). NeedleDB and SplinterDB use 24 MiB memtables, four of them
inside the cache, fanout 5 and at most 16 branches per trunk node. Every benchmark
runs in a systemd scope on NUMA node 0 without swap, and the page cache is dropped
before each phase. NeedleDB's enclave depends on the experiment:

| Enclave | Heap | TCS | EPC | Experiments |
|---|---|---|---|---|
| `tweezer` | 356 MiB | 20 | limited to 256 MiB | those with TWEEZER: Figures 9, 13, 14, Table 1; storage overhead |
| `epc` | 356 MiB | 5 | limited to 256 MiB | Figure 12 |
| `default` | 8 GiB | 20 | not limited | Figures 6, 7, 8, 11, Tables 2, 3, integrity checks |

In the experiments with TWEEZER, every system gets the same 210 MiB of cache
memory: NeedleDB and SplinterDB a 210 MiB cache that holds their 96 MiB of
memtables, RocksDB and TWEEZER two 48 MiB write buffers and a 114 MiB block cache.
Systems inside the TEE may use 1.5 GiB of untrusted memory, and the others 1.75 GiB.

## Running the experiments

All commands run from `artifact-eval/` after the build in Getting Started. Every
experiment writes its results under its own `results/` directory.

### Figures 9, 11, 12, 13, 14 and Table 1: `run_all_experiments.sh`

```bash
sudo ./run_all_experiments.sh --skip-build              # every stage
sudo ./run_all_experiments.sh --skip-build --only crypto  # one stage
sudo ./run_all_experiments.sh --help
```

The stages run in this order. Each writes `<directory>/results/<id>-<stage>/`, where
`<id>` is printed at the start:

| Stage | Paper | Repetitions | Summary to compare |
|---|---|---|---|
| `crypto` | Table 1 | 5 | `crypto-counters-summary.tsv`, `load-throughput-summary.tsv` |
| `rocksdb` | Figure 9 | 5 | `four-systems/results/<id>-four-systems/throughput-summary.tsv` |
| `thread-scaling` | Figure 14 | 5 | `throughput-summary.tsv` |
| `value-sizes` | Figure 13 | 5 | `throughput-summary.tsv`, `database-sizes.tsv` |
| `filter` | Figure 11 | 10 | `filter/results/<id>-filter-summary/filter-summary.tsv` |
| `epc` | Figure 12 | 5 | `statistical-summary.tsv` |

Each summary gives the mean and standard deviation.
`run_all_experiments.sh` warns when less than 50 GiB of disk is free, and deletes
each database once its stage is done (`KEEP_DATABASES=1` keeps them, which needs
about 130 GiB more).

### Figure 6: SplinterDB comparison

```bash
python3 splinterdb-comparison/run_splinterdb_comparison.py --dry-run   # print every command
sudo python3 splinterdb-comparison/run_splinterdb_comparison.py
```

SplinterDB, NeedleDB outside the TEE, the same with custom I/O, and NeedleDB in
the TEE. Each repetition loads 80M records, then runs 40M operations of each of A-D
and F and 10M of E, each on a fresh copy of the loaded database and after an
unmeasured warm-up of 10% of those operations. Every variant has a 2 GiB cache;
memory is capped at 4 GiB outside the TEE and untrusted memory at 1.5 GiB inside it;
EPC is not limited. Three repetitions; it needs about 300 GiB of free disk.

Results: `splinterdb-comparison/results/<time>/throughput.csv`.

### Figure 7 and Table 2: maplets on and off

```bash
sudo python3 maplets/run_maplets.py           # --dry-run prints every command
```

SplinterDB and NeedleDB outside and inside the TEE, with maplet lookups on and then
off, with the settings of Figure 6 but 4M records and 2M operations of each of A-F;
three repetitions. "Off" bypasses maplet lookups, so a
lookup searches every branch of a trunk node. The SplinterDB
baseline has no such switch, so `maplets/build_splinterdb_maplet_switch.sh` builds a
copy with one. 

Results: `maplets/results/<time>/throughput.csv`; Figure 7 is workload C.

### Figure 8: trusted memory

```bash
sudo ./trusted-memory/run_trusted_memory.sh
```

NeedleDB in the TEE with a 256 MiB and a 2 GiB trusted cache, default enclave, otherwise as in Figure 9; five repetitions.

Results: `trusted-memory/results/<time>/throughput-summary.tsv`.

### Table 3: compaction and I/O

```bash
env AUTHBEKV_MEASUREMENT=1 ./four-systems/build_authbekv_ratio50.sh   # NeedleDB's measured build
sudo ./compaction-io/run_compaction_io.sh                             # --authbekv-only for NeedleDB alone
```

NeedleDB and TWEEZER each load 4M records five times.

Results: `compaction-io/results/compaction-io-<time>/compaction-io-summary.tsv`, and
the table printed at the end.

### Storage overhead

```bash
./storage-overhead/prepare.sh   # copy, patch and build both systems
./storage-overhead/run.sh       # 5 value sizes x 2 systems x 3 repetitions; no root needed
```

NeedleDB and `unmodified_splinterdb` load the same 4M records with identical
settings for values of 64 B to 1 KiB. At the end of the load each reports its B-tree, maplet, trunk and log pages.

Results: `storage-overhead/results/<time>/summary.md`.

### Appendix A.8: integrity checks

```bash
./integrity/run_integrity_tests.sh   # no root needed
```

Each test builds a small database, tampers with it, and passes only if NeedleDB
refuses it: `rollback` (an older database image while the external ledger holds a newer checkpoint), `rc_allocator`, `filter`, `superblock` and `log_page` (one
flipped byte in that kind of page). The script builds NeedleDB in
`authbekv/hello-enclave/` and runs the tests in `authbekv/hello-enclave/auth_script/`.

Results: `integrity/results/integrity-<time>/summary.tsv`, one `pass` per test.

## Changes to the systems NeedleDB is compared with

### TWEEZER

The `tweezer` submodule is the `wenhan/tweezer-fixes` branch of
forkthus/tweezer: the TWEEZER authors' code (oscarlab/tweezer) with the changes
below. The paper's TWEEZER numbers come from this code.

- Fixes to encrypted data blocks: a seek uses binary search instead of scanning
  every entry; seeking backward from the first entry, seeking to the last entry and
  stepping past the end of a block now work; SST keys and block metadata are
  checked, and the SST key is read under a lock; a failed integrity check of an
  index entry returns an error instead of ending the process.
- A memtable entry for a value kept outside the enclave no longer writes one byte
  past its allocation.
- YCSB driver: values come from the same 50%-compressible generator as the other
  systems, modeled on db_bench's.
- tcmalloc no longer prints a line each time it maps untrusted memory.
- Optional measurement, compiled in only for the measured build: crypto cycle
  counters (`TWEEZER_CRYPTO_CYCLE_MEASUREMENT`) for Table 1, and compaction and I/O
  counters (`NEEDLEDB_MEASUREMENT`) for Table 3.

### RocksDB

The RocksDB baseline is unmodified RocksDB 6.14.5, the version TWEEZER is built on.
Its YCSB driver is TWEEZER's, compiled natively, so the driver changes above apply
to it as well.

### SplinterDB

The SplinterDB baseline is `vmware/splinterdb` at d3577f3 with scan prefetch turned
off (`four-systems/splinterdb-scan-prefetch-off.patch`, one line in
`core_range_iterator_init`). Prefetch only runs when a range scan starts, and only
workload E scans, so the patch affects workload E alone. We turn it off because
upstream SplinterDB's scan prefetch has a performance issue, which the SplinterDB
maintainers confirmed.
