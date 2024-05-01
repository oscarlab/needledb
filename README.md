# Code Outline
- unmodified_splinterdb: original unmodified splinterdb
- splinterdb: merklized splinterdb
- ycsb-c: original unmodified ycsb benchmark to run unmodified splinterdb and merklized splinterdb
- authbekv/hello-enclave
	- Enclave: code runs inside SGX including in-memory splinterdbmemtable, trunk, branches and trusted cache
	- Common: splinterdb code shared by the untrusted cache and Enclave
	- YCSB-C: port of YCSB-C to run inside SGX

# Environment
OS: Ubuntu 18.04
CPU: SGX1 and SGX2
Kernel: 4.19.99

Follow sgx.txt to setup sgx environment

# Run Tweezer
Follow the instructions in this link (https://github.com/cssl-unist/tweezer) to build and run tweezer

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

run ycsb workload by changing “-L workloads/load.spec” to run different workloads.


