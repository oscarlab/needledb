#!/bin/bash

mkdir -p results

# SCRIPT_ONE_PATH="./test_100k_branch_2.sh"
# SCRIPT_TWO_PATH="./test_100k_branch_4.sh"
# SCRIPT_THREE_PATH="./test_100k_branch_8.sh"
# SCRIPT_FOUR_PATH="./test_100k_branch_12.sh"
# SCRIPT_FIVE_PATH="./test_100k_fanout_3.sh"
# SCRIPT_SIX_PATH="./test_100k_fanout_6.sh"

SCRIPT_DEFAULT_PATH="./test.sh"
SCRIPT_TWO_PATH="./test_filter.sh"

for i in $(seq 1 10); do
    # $SCRIPT_DEFAULT_PATH > "./results/output_1M_no-filter_$i.log" 2>&1
    # rm -f authbekv.db
    $SCRIPT_TWO_PATH > "./results/output_1M_filter_$i.log" 2>&1
    rm -f authbekv.db
    # $SCRIPT_TWO_PATH > "./results/output_100k_async_$i.log" 2>&1
    # rm -f authbekv.db
    # $SCRIPT_THREE_PATH > "./results/output_100k_branch_8_original_$i.log" 2>&1
    # rm -f authbekv.db
    # $SCRIPT_FOUR_PATH > "./results/output_100k_branch_12_original_$i.log" 2>&1
    # rm -f authbekv.db
    # $SCRIPT_FIVE_PATH > "./results/output_100k_fanout_3_original_$i.log" 2>&1
    # rm -f authbekv.db
    # $SCRIPT_SIX_PATH > "./results/output_100k_fanout_6_original_$i.log" 2>&1
    # rm -f authbekv.db
done

# nohup ./test_multiple_bg.sh > /dev/null 2>&1 &
