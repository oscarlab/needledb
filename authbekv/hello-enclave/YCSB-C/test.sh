#gdb --args  
#./ycsbc -db splinterdb -threads 1 -L workloads/load.spec \
#        -w fieldlength 256 \
#        -w fieldcount  1 \
#        -w recordcount 1400000 \
#        -W workloads/workloada.spec \
#        -w operationcount 1000000 \
#        -p splinterdb.disk_size_gb 256


#./ycsbc -db splinterdb -threads 1 -L workloads/load.spec \
#        -w fieldlength 256 \
#        -w fieldcount  1 \
#        -w recordcount 5400000 \
#        -W workloads/workloadc.spec \
#        -w operationcount 2000000 \
#        -p splinterdb.disk_size_gb 256


rm -rf /mnt/splinterdb.db
rm -rf /mnt/splinterdb.cache_log


#/opt/intel/sgxsdk/bin/sgx-gdb --args \
#./ycsbc -db basic -threads 1 -L workloads/load.spec \
#        -w fieldlength 1024 \
#        -w fieldcount  1 \
#        -w recordcount 2000000 \
#        -W workloads/workloadf.spec \
#        -w operationcount 1000000 \
#        -p splinterdb.disk_size_gb 7

io_start=`iostat -p | grep nvme`
#cat /proc/sgx_stats

./ycsbc -db authbekv -threads 1 -L workloads/load.spec \
        -w fieldlength 1024 \
        -w fieldcount  1 \
        -w recordcount 2000000 \
        -W workloads/workloadc.spec \
        -w operationcount 1000000 \
        -p splinterdb.disk_size_gb 7

#cat /proc/sgx_stats
io_end=`iostat -p | grep nvme`

iostat -p | grep Device
echo $io_start
echo $io_end
