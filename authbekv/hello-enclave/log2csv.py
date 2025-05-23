#!/usr/bin/python3

# Process log files into csv files for the paper
import csv
import re
import sys
import os

default_threads=4
default_value=1024
default_records=40000
default_ops=10000

value_sizes = [64, 128, 256, 512, 1024]

threads = [1, 2, 4]

def params2filename(db="authbekv", threads=default_threads, value_size=default_value,
                    records=default_records, ops=default_ops, maplets=True) :
    filter_string = ''
    if not maplets:
        filter_string = '-nomaplets'
    return "YCSB-" + db + filter_string+ "-"+str(threads) \
        + "threads-"+ str(value_size) + "V-" + str(records) \
        + "R-" + str(ops) + "ops.log"

def parse_needledb_log(filename):
    phases = []
    data_hashed = []
    if not os.path.exists(filename) :
        return None, None
    with open(filename, 'r') as log:
        for line in log:
            match = re.search(r'Thoughput\s+=(\d+\.\d+)', line)
            if match :
                phases.append(match.group(1))
            else :
                match2 = re.search(r'Throught\s+=(\d+\.\d+)', line)
                if match2:
                    phases.append(match2.group(1))

            match = re.search(r'hash_compute_count=(\d+)', line)
            if  match :
                bytes = int(match.group(1))
                gib = round(bytes / 1073741824, 3)
                data_hashed.append(f"{gib:.3f}")

    if (len(phases) != 7):
        print ("Test failed: " + filename + ", len is " + str(len(phases)))
        return None, None
    return phases, data_hashed


def parse_splinterdb_log(filename):
    phases = []
    if not os.path.exists(filename) :
        return None, None

    with open(filename, 'r') as log:
        for line in log:
            match = re.search(r'splinterdb\s+.*\d+\s+(\d+\.?\d*)', line)
            if match :
                phases.append(match.group(1))

    if (len(phases) != 7) :
        print("Test failed: " + filename)
        return None, None
    return (phases, 0)

def parse_tweezer_log(filename):
    phases = []
    data_hashed = []
    if not os.path.exists(filename) :
        return None, None

    with open(filename, 'r') as log:
        for line in log:
            # rocksdb ../../ycsb-c/workloads/workloadf.spec   4       33.6271
            match = re.search(r'rocksdb\s+../../ycsb-c/workloads/.*\.spec\s+\d+\s+(\d+\.?\d*)', line)
            if match :
                phases.append(match.group(1))
            # total hashed bytes:274971504
            match2 = re.search(r'total hashed bytes:(\d+)', line)
            if match2 :
                bytes = int(match2.group(1))
                gib = round(bytes / 1073741824, 3)
                data_hashed.append(f"{gib:.3f}")

    if (len(phases) != 7) :
        print ("Test failed: " + filename + ", len is " + str(len(phases)))
        return None, None
    return phases, data_hashed

def parse_rocksdb_log(filename):
    phases = []
    if not os.path.exists(filename) :
        return None, None

    with open(filename, 'r') as log:
        for line in log:
            # rocksdb ../../ycsb-c/workloads/workloadf.spec   4       33.6271
            match = re.search(r'rocksdb\s+../../ycsb-c/workloads/.*\.spec\s+\d+\s+(\d+\.?\d*)', line)
            if match :
                phases.append(match.group(1))

    if (len(phases) != 7) :
        print ("Test failed: " + filename + ", len is " + str(len(phases)))
        return None, None
    return phases, None


phase_names = ['Load', 'A', 'B', 'C', 'D', 'E', 'F']

def write_single_run_csv(outfile, db, tputs):
    fields = ['db', 'phase', 'tput']
    with open(outfile, 'w+') as csvfile:
        csvwriter = csv.writer(csvfile, delimiter=' ')
        csvwriter.writerow(fields)
        for phase in phase_names:
            csvwriter.writerow([db, phase, tputs.pop(0)])


def usage():
    print("Usage: ./log2csv.py <log directory>")
    sys.exit(1)


def main() :
    # We expect the directory with the logs to be passed in
    if (len(sys.argv) != 2): usage()
    directory = sys.argv[1]

    # Baseline results in yscb-needledb-sgx1.csv and ycsb-tweezer-sgx1.csv
    results, needledb_data_hashed = parse_needledb_log(directory + "/" + params2filename())
    if (results) :
            write_single_run_csv(directory+"/ycsb-needledb-sgx1.csv", "needledb", results)

    results, tweezer_data_hashed = parse_tweezer_log(directory + "/" + params2filename(db="tweezer"))
    if (results) :
            write_single_run_csv(directory+"/ycsb-tweezer-sgx1.csv", "tweezer", results)

    # Write the comparison of hashed data CSV vile
    if needledb_data_hashed or tweezer_data_hashed:
        fields = ['DB', 'Load', 'A', 'B', 'C', 'D', 'E', 'F']
        hash_csvfile =  open(directory + "/ycsb-hashed-data.csv", 'w+')
        hash_csvwriter = csv.writer(hash_csvfile, delimiter=' ')
        hash_csvwriter.writerow(fields)
        if needledb_data_hashed :
            hash_csvwriter.writerow(["NeedleDB"] + needledb_data_hashed)
        if tweezer_data_hashed :
            hash_csvwriter.writerow(["Tweezer"] + tweezer_data_hashed)

    # Gather results for tput as a function of value size
    fields = ['db', 'valuesize', 'tput']
    load_csvfile =  open(directory + "/load-value-size.csv", 'w+')
    load_csvwriter = csv.writer(load_csvfile, delimiter=' ')
    a_csvfile =  open(directory + "/a-value-size.csv", 'w+')
    a_csvwriter = csv.writer(a_csvfile, delimiter=' ')
    load_csvwriter.writerow(fields)
    a_csvwriter.writerow(fields)
    for size in value_sizes :
        results, data_hashed = parse_needledb_log(directory + "/" + params2filename(value_size=size))
        if results :
            load_csvwriter.writerow(["needledb", size, results[0]])
            a_csvwriter.writerow(["needledb", size, results[1]])
    for size in value_sizes :
        results, data_hashed = parse_tweezer_log(directory + "/" + params2filename(db="tweezer", value_size=size))
        if results :
            load_csvwriter.writerow(["tweezer", size, results[0]])
            a_csvwriter.writerow(["tweezer", size, results[1]])

    # And as a function of the number of threads
    fields = ['db', 'threads', 'tput']
    load_csvfile =  open(directory + "/load-threads.csv", 'w+')
    load_csvwriter = csv.writer(load_csvfile, delimiter=' ')
    c_csvfile =  open(directory + "/c-threads.csv", 'w+')
    c_csvwriter = csv.writer(c_csvfile, delimiter=' ')
    load_csvwriter.writerow(fields)
    c_csvwriter.writerow(fields)
    for thread in threads :
        results, data_hashed = parse_needledb_log(directory + "/" + params2filename(threads=thread))
        if results:
            load_csvwriter.writerow(["needledb", thread, results[0]])
            c_csvwriter.writerow(["needledb", thread, results[3]])
    for thread in threads :
        results, data_hashed = parse_tweezer_log(directory + "/" + params2filename(db="tweezer", threads=thread))
        if results:
            load_csvwriter.writerow(["tweezer", thread, results[0]])
            c_csvwriter.writerow(["tweezer", thread, results[3]])

    # Parse the rocksdb log(s)
    results, data_hashed = parse_rocksdb_log(directory+"/"+params2filename(db="rocksdb"))
    if results:
        write_single_run_csv(directory+"/ycsb-rocksdb.csv", "rocksdb", results)

    # Parse the splinterdb log(s)
    results, data_hashed = parse_splinterdb_log(directory+"/"+params2filename(db="splinterdb"))
    if results:
        write_single_run_csv(directory+"/ycsb-splinter.csv", "splinterdb", results)

    # Parse the authbek (notee) logs
    results, data_hashed = parse_splinterdb_log(directory+"/"+params2filename(db="authbekv-notee"))
    if results:
        write_single_run_csv(directory+"/ycsb-needledb-notee.csv", "authbekv", results)

    # Parse the no-maplet logs
    results, data_hashed = parse_splinterdb_log(directory+"/"+params2filename(db="splinterdb", maplets=False))
    if results:
        write_single_run_csv(directory+"/ycsb-splinter-nomaplets.csv", "splinterdb", results)

    results, data_hashed = parse_splinterdb_log(directory+"/"+params2filename(db="authbekv-notee", maplets=False))
    if results:
        write_single_run_csv(directory+"/ycsb-needledb-notee-nomaplets.csv", "authbekv", results)

    results, data_hashed = parse_needledb_log(directory+"/"+params2filename(maplets=False))
    if results:
        write_single_run_csv(directory+"/ycsb-needledb-sgx1-nomaplets.csv", "needledb", results)


if __name__ == "__main__":
    main()
