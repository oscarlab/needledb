#!/bin/bash

export LD_LIBRARY_PATH=../splinterdb/build/lib:../rocksdb:$LD_LIBRARY_PATH

rm -rf rocksdb.db
rm -rf splinterdb.db


./ycsbc -db splinterdb \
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
        -p splinterdb.disk_size_gb 20 \
        -p splinterdb.cache_size_mb 2048 \
