#!/usr/bin/python3

import getopt
import os
import signal
from datetime import date, datetime
import shutil
import subprocess
import sys

# Experiment variables

### SGX 1

threads = [1, 2] # 4 implicit in value size cross product
value_sizes = [64, 128, 256, 512, 1024]

### SGX 2
trusted_cache_sizes = [48, 1024] # mib

def start_epc_monitor(filename, interval=1.0):
    try:
        monitor_cmd = ['python3', './monitor_sgx_epc.py', '-i', str(interval), 
                       '-f', filename]
        
        monitor_process = subprocess.Popen(
            monitor_cmd,
            stderr=subprocess.STDOUT,
        )
        
        print(f"Started EPC monitoring for the test")
        return monitor_process
        
    except Exception as e:
        print(f"Failed to start EPC monitor: {e}")
        return None

def stop_epc_monitor(monitor_process):
    if monitor_process is None:
        return
    
    try:
        # Check if process is still running
        if monitor_process.poll() is not None:
            print(f"EPC monitoring already stopped for the test")
            return
        
        # Send SIGINT (Ctrl-C equivalent) to the process
        monitor_process.send_signal(signal.SIGINT)
        
        try:
            monitor_process.wait(timeout=5)
            print(f"EPC monitoring stopped for the test")
        except subprocess.TimeoutExpired:
            monitor_process.terminate()
            try:
                monitor_process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                monitor_process.kill()
                monitor_process.wait() 
                
    except Exception as e:
        print(f"Error stopping EPC monitor: {e}")
        try:
            monitor_process.terminate()
            monitor_process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            monitor_process.kill()
            monitor_process.wait()

# Writes output to path: results/[date]/YCSB-[db]-[threads]-[value]-[record_count]-[operation-count]-[time].log
def run_ycsb(date, sgx_version=1, threads=4, value_size=1024, maplets=True, trusted_cache_size=48, db='authbekv', enable_epc_monitoring=False) :

    # Keep it short for development; increase once script works
    record_count    = "40000"
    operation_count = "10000"
    env = {}
    workload_prefix = ''

    success = False
    max_retries = retries = 3
    real_db = db

    # Set a reasonable timeout for hung jobs.
    # Say 2 minutes for startup/teardown
    # If we can easily do 1k ops/s in range workload, then ops / 1k * 7?
    #
    # 5/23: Empirically, running one thread x 1m ops takes about
    # 1911 minutes, which comes to about 11 s/op
    my_timeout = 120 + ((int(operation_count) * 11) / 100)

    if db == 'authbekv' :
        cmdline = ['./app', '--ycsb-test']
    elif db == 'tweezer' :
        if not os.path.exists('/app/untrusted_memory') :
            os.system('fallocate -l 4G /app/untrusted_memory')
        cmdline = ['../../tweezer/binary/tweezer-ycsb']
        env = {"SCONE_HEAP" : "90M", "SCONE_VERSION": "1"}
        workload_prefix = '../../ycsb-c/'
        real_db = "rocksdb"
    elif db == 'splinterdb' :
        cmdline = ['../../ycsb-c/ycsbc']
        env = {"LD_LIBRARY_PATH" : "/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:../../unmodified_splinterdb/build/lib:../../rocksdb"}
        workload_prefix = '../../ycsb-c/'
    elif db == 'rocksdb' :
        cmdline = ['../../ycsb-c/ycsbc']
        env = {"LD_LIBRARY_PATH" : "/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:../../unmodified_splinterdb/build/lib:../../rocksdb"}
        workload_prefix = '../../ycsb-c/'
    elif db == 'authbekv-notee' :
        cmdline = ['../../ycsb-c/ycsbc']
        env = {"LD_LIBRARY_PATH" : "/lib/x86_64-linux-gnu:/usr/lib/x86_64-linux-gnu:../../splinterdb/build/lib:../../rocksdb"}
        workload_prefix = '../../ycsb-c/'
        real_db = "splinterdb"
    else :
        print("Unknown database")
        sys.exit(1)

    cmdline = cmdline + ['-db', real_db]

    if not maplets :
        cmdline  = cmdline + ['-no-filter']

    cmdline = cmdline + ['-threads', str(threads),
                         '-L', workload_prefix + 'workloads/load.spec',
                         '-w', 'fieldlength', str(value_size),
                         '-w', 'recordcount', record_count,
                         '-W', workload_prefix + 'workloads/workloada.spec',
                         '-w', 'operationcount', operation_count,
                         '-W', workload_prefix + 'workloads/workloadb.spec',
                         '-w', 'operationcount', operation_count,
                         '-W', workload_prefix + 'workloads/workloadc.spec',
                         '-w', 'operationcount', operation_count,
                         '-W', workload_prefix + 'workloads/workloadd.spec',
                         '-w', 'operationcount', operation_count,
                         '-W', workload_prefix + 'workloads/workloade.spec',
                         '-w', 'operationcount', operation_count,
                         '-W', workload_prefix + 'workloads/workloadf.spec',
                         '-w', 'operationcount', operation_count
    ]

    if (db == 'authbekv'):
        cmdline = cmdline + ['-p', 'authbekv.enclave_cache_size_mb', str(trusted_cache_size)]

    while not success and retries :
        os.system("rm -rf rocksdb.db")
        os.system("rm -rf splinterdb.db")
        os.system("rm -rf authbekv.db")

        if maplets :
            nomaplets = ''
        else :
            nomaplets = '-nomaplets'
        path = "results/"+date+"/YCSB-"+"SGX"+str(sgx_version)+"-"+db+nomaplets+"-"+str(threads)+"threads-"+str(value_size)+"V-" \
                +str(trusted_cache_size)+"trusted_cache-"+str(record_count)+"R-"+str(operation_count)+"ops.log"

        with open(path, 'w') as outfile :
            epc_monitor_proc = None
            try :
                if enable_epc_monitoring:
                    epc_monitor_proc = start_epc_monitor(path+".png", 1.0)

                test = subprocess.run(cmdline,
                                      universal_newlines = True,
                                      stdout = outfile,
                                      stderr=subprocess.STDOUT,
                                      env=env,
                                      timeout = my_timeout,
                )

                test.check_returncode()

            except subprocess.TimeoutExpired as e:
                save_path = path+".error."+str(max_retries-retries)
                print("Job appears to have hung.  Saving log as " + save_path +".  Retrying...")
                shutil.copyfile(path, save_path)
                retries -= 1
                continue

            except Exception as e:
                save_path = path+".error."+str(max_retries-retries)
                print("Unexpected error running test, retrying: " + str(e) + ".  Saving log as " + save_path)
                shutil.copyfile(path, save_path)
                retries -= 1
                continue

            finally:
                if enable_epc_monitoring:
                    stop_epc_monitor(epc_monitor_proc)

        success = True

    if not success :
        print("TEST FAILED")


def usage() :
    print(
        "Usage: tests.py [options] [sgx1|sgx2]\n"
        "\n"
        "Options (you may combine several):\n"
        "  -t, --tweezer          run only the Tweezer tests\n"
        "  -r, --rocksdb          run only the plain RocksDB tests\n"
        "  -n, --needledb         run only NeedleDB tests inside the TEE\n"
        "  -o, --needledb-notee   run only NeedleDB tests outside the TEE\n"
        "  -s, --splinter         run only the unmodified SplinterDB tests\n"
        "  -e, --epc-monitor      enable EPC paging monitoring during tests,\n" 
        "                         the paging results will be generated as a graph after each test run\n"
        "\n"
        "If no options are given the script runs all the above tests with EPC paging monitoring disabled.\n"
    )

def main() :

    sgx_version = 1
    enable_epc_monitoring = False

    run_all = True
    run_tweezer = False
    run_rocksdb = False
    run_needledb = False
    run_needledb_notee = False
    run_splinter = False

    try:
        opts, args = getopt.getopt(sys.argv[1:], "tronse", ["tweezer", "rocksdb", "needledb-notee", "needledb", "splinter", "epc-monitor"])
    except getopt.GetoptError as err:
        # print help information and exit:
        print(err)  # will print something like "option -a not recognized"
        usage()
        sys.exit(2)


    for o, a in opts:
        if o in ("-t", "--tweezer"):
            run_all = False
            run_tweezer = True
        elif o in ("-r", "--rocksdb"):
            run_rocksdb = True
            run_all = False
        elif o in ("-n", "--needledb"):
            run_all = False
            run_needledb = True
        elif o in ("-o", "--needledb-notee"):
            run_all = False
            run_needledb_notee = True
        elif o in ("-s", "--splinter"):
            run_all = False
            run_splinter = True
        elif o in ("-e", "--epc-monitor"):
            enable_epc_monitoring = True
            print("EPC paging monitoring is enabled. The output graph will share the same filename as the log file.")
        else:
            assert False, "unhandled option"

    # Expects either sgx1 or sgx2, depending on machine
    for arg in args :
        if arg == "sgx1" :
            sgx_version = 1
        elif arg == "sgx2" :
            sgx_version = 2
        else :
            print("Invalid option: " + arg)
            sys.exit(2)

    # Make results directory if it doesn't exist
    if (not os.path.exists('results')):
        os.mkdir('results', 0o755)

    today = str(date.today())

    if (not os.path.exists('results/'+today)) :
        os.mkdir('results/'+today, 0o755)


    if (sgx_version == 1) :

        if run_all or run_splinter:
            print ("Running unmodified splinter.")
            # Run YCSB with unmodified splinter
            run_ycsb(today, db="splinterdb")

        if run_all or run_needledb_notee:
            # Run YCSB with needle, outside of the TEE
            print ("Running needledb, outside the TEE.")
            run_ycsb(today, db="authbekv-notee")

        if run_all or run_rocksdb :
            # Run YCSB with unmodified RocksDB
            print ("Running unmodified RocksDB.")
            run_ycsb(today, db="rocksdb")

        # Run YCSB with varying threads, both needle and tweezer
        for thread in threads:
            if run_all or run_needledb:
                print ("Running needledb with " + str(thread) + " threads.")
                run_ycsb(today, threads=thread, enable_epc_monitoring=enable_epc_monitoring)
            if run_all or run_tweezer:
                print ("Running tweezer with " + str(thread) + " threads.")
                run_ycsb(today, db="tweezer", threads=thread, enable_epc_monitoring=enable_epc_monitoring)

        # Run YCSB with varying value sizes
        for value_size in value_sizes:
            if run_all or run_needledb:
                print ("Running needledb with " + str(value_size) + " value size.")
                run_ycsb(today, value_size=value_size, enable_epc_monitoring=enable_epc_monitoring)
            if run_all or run_tweezer:
                print ("Running tweezer with " + str(value_size) + " value size.")
                run_ycsb(today, db="tweezer", value_size=value_size, enable_epc_monitoring=enable_epc_monitoring)

        # Collect data without maplets
        if run_all or run_splinter:
            print ("Running unmodified splinter without maplets.")
            run_ycsb(today, db="splinterdb", maplets=False)
        if run_all or run_needledb_notee:
            print ("Running needledb without maplets, outside the TEE.")
            run_ycsb(today, db="authbekv-notee", maplets=False)
        if run_all or run_needledb:
            print ("Running needledb without maplets.")
            run_ycsb(today, maplets=False, enable_epc_monitoring=enable_epc_monitoring)

        # Todo: Figure out how to get data hashed, both in needle and tweezer

    elif (sgx_version == 2):
        if run_all or run_needledb:
            for cache_size in trusted_cache_sizes:
                print ("Running needledb in SGX 2 with " + str(cache_size) + " MiB trusted cache size.")
                run_ycsb(today, sgx_version=2, trusted_cache_size=cache_size)

if __name__ == "__main__":
    main()
