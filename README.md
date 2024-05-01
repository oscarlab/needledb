# Setup SGX Environment

## Install SGX SDK

    sudo apt-get install build-essential ocaml ocamlbuild automake autoconf libtool wget python libssl-dev git cmake perl
    sudo apt-get install libssl-dev libcurl4-openssl-dev protobuf-compiler libprotobuf-dev debhelper cmake reprepro unzip
    git clone https://github.com/intel/linux-sgx.git
    cd linux-sgx
    git checkout sgx_2.12
    make preparation
    sudo cp external/toolset/ubuntu18.04/* /usr/local/bin/

(a) install sdk: builds the Intel(R) SGX SDK with default configuration firstly and then generates the target SDK Installer

    make sdk_install_pkg
    cd linux/installer/bin
    ./sgx_linux_x64_sdk_${version}.bin

NOTE: set install path as /opt/intel

    source /opt/intel/sgxsdk/environment

(b) install psw: to build the Intel(R) SGX PSW installer
    make deb_psw_pkg
    cd /mnt/linux-sgx/linux/installer/deb
    cd to each directory and run 
    sudo dpkg -i *.deb

Then install the deb files, order to take: libsgx-headers, libsgx-enclave-common, libsgx-urts,
libsgx-epid, libsgx-launch, libsgx-quote-ex, libsgx-uae-service, sgx-aesm-service

## Install Linux SGX Driver
    git clone https://github.com/intel/linux-sgx-driver.git
    cd linux-sgx-driver
    make
    sudo mkdir -p "/lib/modules/"`uname -r`"/kernel/drivers/intel/sgx"
    sudo cp isgx.ko "/lib/modules/"`uname -r`"/kernel/drivers/intel/sgx"
    sudo sh -c "cat /etc/modules | grep -Fxq isgx || echo isgx >> /etc/modules"
    sudo /sbin/depmod
    sudo /sbin/modprobe isgx

Note: You need to reboot the machine to make sgx module take effect

## Uninstall Linux SGX Driver
    sudo /sbin/modprobe -r isgx
    sudo rm -rf "/lib/modules/"`uname -r`"/kernel/drivers/intel/sgx"
    sudo /sbin/depmod
    sudo /bin/sed -i '/^isgx$/d' /etc/modules

## SGX "Hello World"
    cd linux-sgx
    cd SampleCode/LocalAttestation
    make
    cd bin
    ./app

# Build NeedleDB code and Run Tests

## Build Merklized SplinterDB
    cd [code_dir]/splinterdb
    ./make.sh

## Build YSCB-C to test Merklized SplinterDB
    cd [code_dir]/ycsb-c
    make
    ./test.sh

run a different ycsb workloads by changing “-L workloads/load.spec” in the script

 
# Run AuthBeKV Tests
    cd code/authbekv
    ./make.sh
    ./test.sh

run a different ycsb workload by changing “-L workloads/load.spec” in the scripts

