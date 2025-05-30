# change working directory to parent directory
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd ${SCRIPT_DIR}/..

# clear any previous test results
rm -f tmp.log
# clean up the database
sudo rm -f authbekv.db

# create authbekv with
echo "Creating authbekv database..."
sudo ./app --ycsb-test -db authbekv -threads 1 -L workloads/load.spec -w fieldlength 512 -w recordcount 40000 -W workloads/workloada.spec -w operationcount 100  -W workloads/workloadb.spec -w operationcount 100 > tmp.log 2>&1

if [ $? -ne 0 ]; then
    echo "Failed to create authbekv database. Check tmp.log for details."
    exit 1
fi

# random from 4096 to 4096+90-16=4170, this is the superblock size
pos=$((RANDOM % 74 + 4096)) 
test_key="sundry"

# if nothing is find, print usage and exit
if [ -z "$pos" ]; then
    echo "this key will not trigger filter page access"
    exit 0
else 
    echo "found self_auth page disk addr: $pos"
fi

# check if the file exists
if [ ! -f "authbekv.db" ]; then
    echo "File authbekv.db not found! Run a workload to create one."
    exit 1
fi

echo "Modifying authbekv.db at position $pos..."
# extract the byte at this position
orig_byte=$(dd if=authbekv.db bs=1 skip=$pos count=1 2>/dev/null | od -An -t x1 | tr -d ' ')
echo "Original byte at position $pos: $orig_byte"
# if it is not \x00, convert to \x00, else convert to \xFF
if [ "$orig_byte" != "00" ]; then
    new_byte="\x00"
else
    new_byte="\xFF"
fi
# replace the byte at this position with the new byte
printf $new_byte | sudo dd of=authbekv.db bs=1 seek=$pos count=1 conv=notrunc
# print the new byte
echo "new byte at position $pos: $new_byte"

# test the splinter
echo "Testing the splinter..."
# sudo ./app --ycsb-test -db authbekv -threads 1 -P workloads/load.spec -w fieldlength 512 -w recordcount 40000 -W workloads/workloada.spec -w operationcount 100000
sudo ./app --scan_test $test_key -db authbekv -threads 1 -P workloads/load.spec -w fieldlength 512 -w recordcount 40000 > result.txt

# check the return code
if [ $? -ne 0 ]; then
    echo "Splinter test failed as expected."
    echo "look at result.txt in hello-enclave for more details"
else

    # change the byte back to the original value
    printf "\x$orig_byte" | sudo dd of=authbekv.db bs=1 seek=$pos count=1 conv=notrunc
    echo "Splinter test passed unexpectedly."
    exit 1
fi

# change the byte back to the original value
printf "\x$orig_byte" | sudo dd of=authbekv.db bs=1 seek=$pos count=1 conv=notrunc
