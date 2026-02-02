#!/bin/bash

start=$(date +%s%N)

SGX_BEFORE=`cat /proc/sgx_stats`
BEFORE=`iostat /dev/nvme0n1 | grep nvme0n1`

./app --ycsb-test -db authbekv \
        -threads 4 -L workloads/load.spec \
        -w fieldlength 1024 \
        -w fieldcount  1 \
        -w recordcount 4000000 \
        -W workloads/workloada.spec \
        -w operationcount 1000000 \
        -W workloads/workloadb.spec \
        -w operationcount 1000000 \
        -W workloads/workloadc.spec \
        -w operationcount 1000000 \
        -W workloads/workloadd.spec \
        -w operationcount 1000000 \
        -W workloads/workloade.spec \
        -w operationcount 1000000 \
        -W workloads/workloadf.spec \
        -w operationcount 1000000 \
        -p authbekv.enclave_cache_size_mb 2048 \
        -p splinterdb.io_async_queue_depth 512 \
        -p splinterdb.disk_size_gb 400 \
        -p splinterdb.memtable_capacity 25165824

iostat /dev/nvme0n1 | grep Device

AFTER=`iostat /dev/nvme0n1 | grep nvme0n1`
SGX_AFTER=`cat /proc/sgx_stats`

echo $BEFORE
echo $AFTER
