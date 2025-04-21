
# create authbekv with
# sudo ./app --ycsb-test -db authbekv -threads 1 -L workloads/load.spec -w fieldlength 512 -w recordcount 40000 -W workloads/workloada.spec -w operationcount 100000



pos=$1
# if no argument is given, print usage and exit
if [ -z "$pos" ]; then
    echo "Usage: $0 <position>"
    exit 1
fi

# check if the file exists
if [ ! -f "authbekv.db" ]; then
    echo "File authbekv.db not found! Run a workload to create one."
    exit 1
fi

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
sudo ./app --ycsb-test -db authbekv -threads 1 -P workloads/load.spec -w fieldlength 512 -w recordcount 40000 -W workloads/workloada.spec -w operationcount 100000

# check the return code
if [ $? -ne 0 ]; then
    echo "Splinter test failed as expected."
else

    # change the byte back to the original value
    printf "\x$orig_byte" | sudo dd of=authbekv.db bs=1 seek=$pos count=1 conv=notrunc
    echo "Splinter test passed unexpectedly."
    exit 1
fi

# change the byte back to the original value
printf "\x$orig_byte" | sudo dd of=authbekv.db bs=1 seek=$pos count=1 conv=notrunc
