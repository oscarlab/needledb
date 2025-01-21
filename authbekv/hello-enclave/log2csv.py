#!/usr/bin/python3

# Process log files into csv files for the paper
import csv
import re
import sys


def parse_needledb_log(filename):
    phases = []
    with open(filename, 'r') as log:
        for line in log:
            match = re.search(r'Thoughput\s+=(\d+\.\d+)', line)
            if match :
                phases.append(match.group(1))
            else :
                match2 = re.search(r'Throught\s+=(\d+\.\d+)', line)
                if match2:
                    phases.append(match2.group(1))

    assert(len(phases) == 7)
    return phases

phase_names = ['Load', 'A', 'B', 'C', 'D', 'E', 'F']

def write_single_run_csv(outfile, tputs):
    fields = ['db', 'phase', 'tput']
    with open(outfile, 'w+') as csvfile:
        csvwriter = csv.writer(csvfile, delimiter=' ')
        csvwriter.writerow(fields)
        for phase in phase_names:
            csvwriter.writerow(["needledb", phase, tputs.pop(0)])

def usage():
    print("Usage: ./log2csv.py <log directory>")
    sys.exit(1)

default_threads=4
default_value=1024
records=40000
ops=10000

def main() :
    # We expect the directory with the logs to be passed in
    if (len(sys.argv) != 2): usage()
    directory = sys.argv[1]

    # Baseline results in yscb-needledb-sgx1.csv and ycsb-tweezer-sgx1.csv
    results = parse_needledb_log(directory + "/YCSB-authbekv-"+str(default_threads)
                                 + "threads-"+ str(default_value) + "V-" + str(records)
                                 + "R-" + str(ops) + "O.log")
    write_single_run_csv(directory+"/ycsb-needledb-sgx1.csv", results)


if __name__ == "__main__":
    main()
