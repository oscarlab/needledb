#!/usr/bin/env python3
"""
Combined AuthBEKV Test Script

This script provides a flexible framework for testing AuthBEKV database corruption.
It supports different test strategies:
1. rc_allocator testing (positions 1-240)
2. Filter page detection and testing
3. Superblock region testing (around position 4096)
4. Log page testing (extract disk addresses from creation log)
5. Manual position specification
"""

import argparse
import os
import random
import subprocess
import sys
import re
from enum import Enum
from pathlib import Path


class PositionStrategy(Enum):
    RC_ALLOCATOR = 'rc_allocator'  # Test rc_allocator (random position from 1-240)
    FILTER_PAGE = 'filter'         # Find position by analyzing filter page access
    SUPERBLOCK = 'superblock'      # Superblock region
    LOG_PAGE = 'log_page'         # Log page region (extract from creation output)
    ROLLBACK = 'rollback'          # External checkpoint rollback test
    MANUAL = 'manual'              # Manually specified position


class AuthBEKVTester:
    def __init__(self):
        # Find script directory and change to parent directory
        self.script_dir = Path(__file__).parent.absolute()
        self.root_dir = self.script_dir.parent
        os.chdir(self.root_dir)
        
        # File paths
        self.db_file = "authbekv.db"
        self.tmp_log = "tmp.log"
        self.scan_log = "test_scan.log"
        self.result_file = "result.txt"
        self.authentication_debug_mode = True
        self.rollback_scenario = "both"
        
        # Default test parameters
        self.test_key = "sundry"
        self.position = None
        self.strategy = PositionStrategy.RC_ALLOCATOR
        self.position_range = (1, 240)  # Default range for rc_allocator strategy
        
        # Database creation parameters
        self.db_params = {
            "threads": 1,
            "fieldlength": 512,
            "recordcount": 40000,
            "workloada_count": 100,
            "workloadb_count": 100
        }

    def parse_args(self):
        """Parse command line arguments."""
        parser = argparse.ArgumentParser(description='AuthBEKV Database Corruption Test')
        
        parser.add_argument('--key', dest='test_key', default=self.test_key,
                          help=f'Test key for filter page strategy (default: {self.test_key}, only used with --strategy filter)')
        
        parser.add_argument('--strategy', choices=[s.value for s in PositionStrategy],
                          default=self.strategy.value,
                          help='Position selection strategy: '
                               'rc_allocator (1-240), '
                               'filter (requires --key), '
                               'superblock, '
                               'log_page (extracts from creation log), '
                               'rollback (delegates to test_rollback_auth.sh), '
                               'or manual')

        parser.add_argument('--rollback-scenario', choices=['failure', 'success', 'both'],
                          default=self.rollback_scenario,
                          help=f'Rollback test scenario (default: {self.rollback_scenario})')
        
        parser.add_argument('--position', type=int,
                          help='Manual position to corrupt (for manual strategy)')
        
        parser.add_argument('--min-pos', type=int, default=self.position_range[0],
                          help=f'Minimum position for rc_allocator strategy (default: {self.position_range[0]})')
        
        parser.add_argument('--max-pos', type=int, default=self.position_range[1],
                          help=f'Maximum position for rc_allocator strategy (default: {self.position_range[1]})')
        
        parser.add_argument('--superblock-offset', type=int, default=4096,
                          help='Base offset for superblock strategy (default: 4096)')
        
        parser.add_argument('--superblock-size', type=int, default=74,
                          help='Size range for superblock strategy (default: 74)')
        
        parser.add_argument('--threads', type=int, default=self.db_params["threads"],
                          help=f'Number of threads (default: {self.db_params["threads"]})')
        
        parser.add_argument('--fieldlength', type=int, default=self.db_params["fieldlength"],
                          help=f'Field length (default: {self.db_params["fieldlength"]})')
        
        parser.add_argument('--recordcount', type=int, default=self.db_params["recordcount"],
                          help=f'Record count (default: {self.db_params["recordcount"]})')
        
        parser.add_argument('--workloada-count', type=int, default=self.db_params["workloada_count"],
                          help=f'Workload A operation count (default: {self.db_params["workloada_count"]})')
        
        parser.add_argument('--workloadb-count', type=int, default=self.db_params["workloadb_count"],
                          help=f'Workload B operation count (default: {self.db_params["workloadb_count"]})')

        
        args = parser.parse_args()
        
        # Update object attributes from parsed arguments
        self.test_key = args.test_key
        self.strategy = PositionStrategy(args.strategy)
        self.position_range = (args.min_pos, args.max_pos)
        self.rollback_scenario = args.rollback_scenario
        
        # Update database parameters
        self.db_params["threads"] = args.threads
        self.db_params["fieldlength"] = args.fieldlength
        self.db_params["recordcount"] = args.recordcount
        self.db_params["workloada_count"] = args.workloada_count
        self.db_params["workloadb_count"] = args.workloadb_count
        
        # Special parameters for different strategies
        if self.strategy == PositionStrategy.MANUAL:
            if args.position is None:
                parser.error("--position is required when using manual strategy")
            self.position = args.position
        
        # Parameters for superblock strategy
        self.superblock_offset = args.superblock_offset
        self.superblock_size = args.superblock_size
        
        return args

    def run_rollback_test(self):
        """Run the checkpoint rollback workflow."""
        script = self.script_dir / "test_rollback_auth.sh"
        command = [str(script), self.rollback_scenario]
        print(f"Running: {' '.join(command)}")
        result = subprocess.run(command)
        if result.returncode != 0:
            sys.exit(result.returncode)

    def run_command(self, command, output_file=None, check=True):

        print(f"Running: {' '.join(command)}")
        
        if output_file:
            with open(output_file, 'w') as f:
                result = subprocess.run(command, stdout=f, stderr=subprocess.STDOUT)
        else:
            result = subprocess.run(command, capture_output=True, text=True)
        
        if check and result.returncode != 0:
            print(f"Command failed with return code {result.returncode}")
            if output_file:
                print(f"Check {output_file} for details.")
            else:
                print(f"Output: {result.stdout}")
                print(f"Error: {result.stderr}")
        
        return result

    def clean_previous_runs(self):
        """Clean up files from previous test runs."""
        print("Cleaning up previous test files...")
        for file in [self.tmp_log, self.scan_log, self.result_file]:
            if os.path.exists(file):
                os.remove(file)
                print(f"Removed file: {file}")
        
        if os.path.exists(self.db_file):
            os.remove(self.db_file)
            print(f"Removed database file: {self.db_file}")

    def create_database(self):
        """Create the AuthBEKV database."""
        print("Creating AuthBEKV database...")

        cmd = []

        if self.strategy == PositionStrategy.LOG_PAGE:
            cmd = [
                "./app", "--ycsb-test", 
                "-db", "authbekv", 
                "-threads", str(self.db_params["threads"]),
                "-L", "workloads/load.spec",
                "-w", "fieldlength", str(self.db_params["fieldlength"]),
                "-w", "recordcount", str(self.db_params["recordcount"]),
                "-W", "workloads/workloada.spec",
                "-w", "operationcount", "1000",
                "-authentication-debug-mode"
            ]
        
        else:
            cmd = [
                "./app", "--ycsb-test", 
                "-db", "authbekv", 
                "-threads", str(self.db_params["threads"]),
                "-L", "workloads/load.spec",
                "-w", "fieldlength", str(self.db_params["fieldlength"]),
                "-w", "recordcount", str(self.db_params["recordcount"]),
                "-W", "workloads/workloada.spec",
                "-w", "operationcount", str(self.db_params["workloada_count"]),
                "-W", "workloads/workloadb.spec",
                "-w", "operationcount", str(self.db_params["workloadb_count"])
            ]
        result = self.run_command(cmd, output_file=self.tmp_log)
        
        if result.returncode != 0:
            print(f"Failed to create authbekv database. Check {self.tmp_log} for details.")
            sys.exit(1)

    def find_filter_page_position(self):
        """Run a scan test to find the filter page position."""
        
        if self.test_key == "sundry":
            # random generate a key of length 1-10
            length = random.randint(1, 10)
            self.test_key = ''.join(random.choices("abcdefghijklmnopqrstuvwxyz", k=length))
        print(f"Running first scan test to find filter page for key '{self.test_key}'...")

        cmd = [
            "./app", "--scan_test", self.test_key,
            "-db", "authbekv",
            "-threads", str(self.db_params["threads"]),
            "-P", "workloads/load.spec",
            "-w", "fieldlength", str(self.db_params["fieldlength"]),
            "-w", "recordcount", str(self.db_params["recordcount"])
        ]
        
        if self.authentication_debug_mode:
            cmd.append("-authentication-debug-mode")
        
        result = self.run_command(cmd, output_file=self.scan_log)
        
        if result.returncode != 0:
            print(f"Failed to run scan test. Check {self.scan_log} for details.")
            sys.exit(1)
        
        # Extract position from scan log
        position = None
        with open(self.scan_log, 'r') as f:
            content = f.read()
            match = re.search(r'\[SGX:\] get self_auth page type 3 at disk_addr (\d+)', content)
            if match:
                position = int(match.group(1))
        
        if position is None:
            print("Could not find filter page position in scan log.")
            print("This key may not trigger filter page access.")
            sys.exit(0)
        
        print(f"Found self_auth page disk addr: {position}")
        return position

    def find_log_page_position(self):
        """Extract log page disk addresses from database creation output."""
        print("Extracting log page disk addresses from database creation...")
        
        # The tmp_log should contain the output from create_database()
        if not os.path.exists(self.tmp_log):
            print(f"Creation log {self.tmp_log} not found!")
            sys.exit(1)
        
        disk_addresses = []
        with open(self.tmp_log, 'r') as f:
            # Extract all patterns: [SGX:] new page addr: .*, new page disk addr: .*
            # But only the lines that come after the last [SGX:] shard_log_init: addr: .* meta_head: .* count
            lines = f.readlines()
            content = ''.join(lines)
            last_log_position = content.rfind("[SGX:] shard_log_init: addr:")
            if last_log_position == -1:
                print("Could not find shard_log_init in creation log.")
                sys.exit(1)
            content = content[last_log_position:]
            matches = re.findall(r'\[SGX:\] new page addr: [^,]*, new page disk addr: (\d+)', content)
            disk_addresses = [int(addr) for addr in matches]
            print(f"Found {len(disk_addresses)} log page disk addresses")
        
        if not disk_addresses:
            print("Could not find any log page disk addresses in creation log.")
            sys.exit(1)

        
        # Randomly select one disk address and add random offset (0-100)
        base_addr = random.choice(disk_addresses)
        offset = random.randint(0, 100)
        position = base_addr + offset
        
        print(f"Selected base address: {base_addr}, offset: {offset}")
        print(f"Final position: {position}")
        
        return position

    def determine_position(self):
        """Determine the position to corrupt based on the selected strategy."""
        if self.position is not None:
            return self.position
        
        if self.strategy == PositionStrategy.RC_ALLOCATOR:
            min_pos, max_pos = self.position_range
            position = random.randint(min_pos, max_pos)
            print(f"Testing rc_allocator with position: {position}")
            return position
        
        elif self.strategy == PositionStrategy.FILTER_PAGE:
            print(f"Using filter page strategy with key: '{self.test_key}'")
            return self.find_filter_page_position()
        
        elif self.strategy == PositionStrategy.LOG_PAGE:
            print("Using log page strategy (key not required)")
            return self.find_log_page_position()
        
        elif self.strategy == PositionStrategy.SUPERBLOCK:
            position = random.randint(0, self.superblock_size) + self.superblock_offset
            print(f"Using superblock position: {position}")
            return position
        
        else:
            print(f"Using manual position: {self.position}")
            return self.position

    def read_byte_at_position(self, position):
        """Read the byte at the specified position in the database file."""
        cmd = ["dd", "if=" + self.db_file, "bs=1", f"skip={position}", "count=1"]
        
        
        dd_proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        od_proc = subprocess.Popen(["od", "-An", "-t", "x1"], stdin=dd_proc.stdout, stdout=subprocess.PIPE)
        dd_proc.stdout.close()  # Allow dd_proc to receive a SIGPIPE if od_proc exits
        byte_hex = od_proc.communicate()[0].decode().strip()
        
        return byte_hex

    def write_byte_at_position(self, position, byte_value):
        """Write a byte at the specified position in the database file."""
        cmd = ["dd", "of=" + self.db_file, "bs=1", f"seek={position}", "count=1", "conv=notrunc"]

        
        # Use subprocess.Popen for writing binary data
        proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)
        proc.communicate(input=byte_value)
        
        return proc.returncode == 0

    def modify_database(self, position):
        """Modify the database at the specified position."""
        if not os.path.exists(self.db_file):
            print(f"File {self.db_file} not found! Run a workload to create one.")
            sys.exit(1)
        
        print(f"Modifying {self.db_file} at position {position}...")
        
        # Read original byte
        orig_byte = self.read_byte_at_position(position)
        print(f"Original byte at position {position}: {orig_byte}")
        
        # Determine new byte value (flip between 0x00 and 0xFF)
        if orig_byte.strip() == "00":
            new_byte = b'\xFF'
            new_byte_str = "\\xFF"
        else:
            new_byte = b'\x00'
            new_byte_str = "\\x00"
        
        # Write new byte
        success = self.write_byte_at_position(position, new_byte)
        if not success:
            print("Failed to write new byte!")
            sys.exit(1)
        
        print(f"New byte at position {position}: {new_byte_str}")
        
        return orig_byte

    def is_fail(self, content: str) -> bool:
        """Check if the content indicates a failure."""
        if "Assertion failed" in content:
            return True
        if "super block auth failed" in content:
            return True
        return False

    def run_test(self):
        """Run the scan test with the corrupted database."""
        print("Testing the corrupted database...")
        
        if self.strategy == PositionStrategy.LOG_PAGE:
            cmd = [
                "./app", "--ycsb-test",
                "-db", "authbekv",
                "-no-filter",
                "-threads", str(self.db_params["threads"]),
                "-P", "workloads/load.spec",
                "-w", "fieldlength", str(self.db_params["fieldlength"]),
                "-w", "recordcount", str(self.db_params["recordcount"]),
                "-W", "workloads/workloada.spec",
                "-w", "operationcount", str(self.db_params["workloada_count"]),
            ]
        else:
            cmd = [
                "./app", "--scan_test", self.test_key,
                "-db", "authbekv", 
                "-threads", str(self.db_params["threads"]),
                "-P", "workloads/load.spec",
                "-w", "fieldlength", str(self.db_params["fieldlength"]),
                "-w", "recordcount", str(self.db_params["recordcount"])
            ]
        
        result = self.run_command(cmd, output_file=self.result_file, check=False)
        
        # we check the failure by checking the result_file if there is Assertion failed in it
        with open(self.result_file, 'r') as f:
            content = f.read()
            if self.is_fail(content):
                print("Splinter test failed as expected.")
                return True
            else:
                print("Splinter test passed unexpectedly.")
                return False


    def restore_database(self, position, orig_byte):
        """Restore the database to its original state."""
        print(f"Restoring original byte at position {position}...")
        
        # Convert hex string back to bytes
        orig_byte_val = bytes.fromhex(orig_byte.strip())
        
        # Write original byte back
        success = self.write_byte_at_position(position, orig_byte_val)
        if not success:
            print("Failed to restore original byte!")
            sys.exit(1)

    def run(self):
        """Run the complete test workflow."""
        self.parse_args()

        if self.strategy == PositionStrategy.ROLLBACK:
            self.run_rollback_test()
            return

        self.clean_previous_runs()
        self.create_database()
        
        position = self.determine_position()
        orig_byte = self.modify_database(position)
        
        test_success = self.run_test()
        self.restore_database(position, orig_byte)
        
        if not test_success:
            sys.exit(1)


if __name__ == "__main__":
    tester = AuthBEKVTester()
    tester.run()
