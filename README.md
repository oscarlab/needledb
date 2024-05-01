# Code Outline
- unmodified_splinterdb: original unmodified splinterdb
- splinterdb: merklized splinterdb
- ycsb-c: original unmodified ycsb benchmark
- authbekv/hello-enclave/Enclave:
	- src: NeedleDB code
	- YCSB-C: port of YCSB-C to run inside SGX

# Environment
OS: Ubuntu 18.04
CPU: SGX1 and SGX2
Kernel: 4.19.99

Follow sgx.txt to setup sgx environment

# Build NeedleDB code and Run Tests

## Build Merklized SplinterDB

    cd code/splinterdb
    ./make.sh

## Build YSCB-C to test Merklized SplinterDB

    cd [code_dir]/ycsb-c
    make
    ./test.sh

run a different ycsb workloads by changing “-L workloads/load.spec” in the script

# Run AuthBeKV Tests

    cd code/authbekv
    ./make.sh
    ./test.sh

run ycsb workload by  changing “-L workloads/load.spec” to run different workloads.


