# Code Outline
- unmodified_splinterdb: original unmodified splinterdb
- splinterdb: merklized splinterdb
- ycsb-c: original unmodified ycsb benchmark to run unmodified splinterdb and merklized splinterdb
- authbekv/hello-enclave
	- Enclave: code runs inside SGX including in-memory splinterdbmemtable, trunk, branches and trusted cache
	- Common: splinterdb code shared by the untrusted cache and Enclave
	- YCSB-C: port of YCSB-C to run inside SGX

# Environment

The code is tested primarily on:

OS: Ubuntu 24.04
CPU: SGX1 and SGX2
Kernel: 6.8.0

Please install these packages:

    sudo apt-get install libxxhash-dev libaio-dev sysstat

## Prerequisite: Node.js version 14

The SGX SDK requires Node.js version 14 or above, which does not ship with Ubuntu 24.04.
The following steps add a repository to your system to pull down a more recent version.

    curl -s https://deb.nodesource.com/gpgkey/nodesource.gpg.key | sudo apt-key add -
    sudo sh -c "echo deb https://deb.nodesource.com/node_14.x noble main > /etc/apt/sources.list.d/nodesource.list"
    sudo apt-get update
    sudo apt-get install nodejs

# SGX Setup

## Install SGX SDK

    sudo apt-get install build-essential ocaml ocamlbuild automake autoconf libtool wget python-is-python3 libssl-dev git cmake perl \
                         libxxhash-dev libaio-dev libcurl4-openssl-dev protobuf-compiler libprotobuf-dev  debhelper cmake \
			 reprepro unzip sysstat

    git clone https://github.com/intel/linux-sgx.git
    cd linux-sgx
    make preparation

(a) install sdk: builds the Intel(R) SGX SDK with default    configuration firstly and then generates the target SDK Installer

    make sdk_install_pkg
    cd linux/installer/bin
    # Name of the binary installer may be different
    sudo ./sgx_linux_x64_sdk_2.26.100.0.bin --prefix /opt/intel
    source /opt/intel/sgxsdk/environment
    cd ../../../

(b) install psw: to build the Intel(R) SGX PSW installer

    make deb_psw_pkg
    cd linux/installer/deb

Cd into each directory to install packages, in this order:
libsgx-headers, libsgx-enclave-common, libsgx-urts,
libsgx-epid, libsgx-launch, libsgx-quote-ex, libsgx-uae-service, sgx-aesm-service

and run

    sudo dpkg -i *.deb

If you want to install debugging symbols, also run:

    sudo dpkg -i *.ddeb

You may also need to add an additional repository list file to find the packages without building from scratch:

    sudo vim /etc/apt/sources.list.d/intel-sgx.list
    # paste the following line into the file:
    deb [arch=amd64] https://download.01.org/intel-sgx/sgx_repo/ubuntu noble main

Then, try

    sudo apt-get install *any sgx library that misses debugging symbol*-dbgsym=CORRECT_VERSION
    # example
    sudo apt-get install libsgx-urts-dbgsym=2.26.100.0-noble1

if it complains about public key not available, do

    sudo apt-key adv --keyserver keyserver.ubuntu.com --recv-keys *WHATEVER PUBLICKEY*
    sudo apt-get update

Be sure to specify the current version; otherwise, it will auto-install the newest version and will crash your sgx.




To make use of debugging symbols, use sgx-gdb instead of gdb when debugging. Here is how to use:

    source /opt/intel/sgxsdk/environment
    # Or you can put the above line in .bashrc or similar config files
    # so that you do not have to rerun this every time you create a new process
    sgx-gdb ./app


## Install Fortanix's Linux SGX Driver

The out-of-tree SGX driver is needed if your platform doesn't support SGX launch configuration.

You can look this up by `cpuid | grep -i sgx` and check `SGX_LC: SGX launch config supported      = `.

    git clone https://github.com/fortanix/linux-sgx-driver.git
    cd linux-sgx-driver
    make
    sudo mkdir -p "/lib/modules/"`uname -r`"/kernel/drivers/intel/sgx"
    sudo cp isgx.ko "/lib/modules/"`uname -r`"/kernel/drivers/intel/sgx"
    sudo sh -c "cat /etc/modules | grep -Fxq isgx || echo isgx >> /etc/modules"
    sudo /sbin/depmod
    sudo /sbin/modprobe isgx

Note: You need to reboot the machine to make sgx module take effect

## (Optional) Install Fortanix's sgxtop and sgxstat

This is optional, but it lets you use `sgxtop` and `sgxstat` to export SGX usage information. These tools require Fortanix's SGX driver.

They'll list the enclave count, overall enclave memory use, paging rates, and the enclaves in use, along with their memory usage and information about the owning process.

    git clone https://github.com/fortanix/sgxtop.git
    cd sgxtop
    ./maintainer.sh
    sudo make install

Go back to Fortanix's SGX driver directory to rebuild the driver, reinstall it, and restart the AESM daemon:

    cd ../linux-sgx-driver
    make
    sudo make install
    sudo systemctl stop aesmd
    sudo rmmod isgx
    sudo insmod isgx.ko
    sudo systemctl start aesmd

## SGX "Hello World"

    cd linux-sgx
    cd SampleCode/LocalAttestation
    make
    cd bin
    ./app


## Install SGX SSL Library

    git clone git@github.com:intel/intel-sgx-ssl.git
    cd intel-sgx-ssl/openssl_source
    source /opt/intel/sgxsdk/environment
    wget https://github.com/openssl/openssl/releases/download/openssl-3.1.8/openssl-3.1.8.tar.gz
    cd ../Linux
    make all FIPS=1
    sudo make install


# Build NeedleDB code and Run Tests

## Build RocksDB v6.11.4

    cd rocksdb
    make shared_lib
    sudo make install-shared

## Build Merklized SplinterDB

    cd splinterdb
    ./make.sh

## Build YCSB-C to test Merklized SplinterDB

    cd ycsb-c
    make
    ./test.sh

run a different ycsb workloads by changing “-L workloads/load.spec” in the script

# Run AuthBeKV Tests

    cd authbekv/hello-enclave
    ./make.sh
    ./test.sh

The tests must run as root.

run ycsb workload by changing “-L workloads/load.spec” to run different workloads.

# Run Tweezer

For convenience, we have a fork of the tweezer repository
with the needed steps to compile YCSB with tweezer.
The instructions in the README.md are the same as baseline
tweezer, except for running the benchmark.

To clone the module:

   git submodule update --init

Follow the instructions in this link (https://github.com/cssl-unist/tweezer) to build and run tweezer, recapped here for
convenience:

   cd tweezer

## Installation using Docker
* Please install docker before proceeding. [Install Docker](https://docs.docker.com/engine/install/ubuntu/)
* Please register [scone container registry](https://sconedocs.github.io/) to pull cross compiler.
~~~{.sh}
# In project root directory
$ docker build -t tweezer:0.0 ./
~~~

## Preparation for testing.
* Compiling db_bench for each instance.
* Each db_bench will installed in \{Root project dir\}/binary
~~~{.sh}
# Prepare vanilla rocksdb
$ script/compile_unmodified.sh

# Prepare tweezer & speicher version of rocksdb.
$ script/compile.sh
~~~

~~~{.sh}
# Generate tmpfs for untrusted memory
$ cd script
$ sudo ./generate_tmpfs.sh
~~~

When you are finished, you can delete the tempfs as follows:

~~~{.sh}
# Delete tmpfs
$ cd script
$ sudo ./delete_tmpfs.sh
~~~

This is actually invoked the same way as other YCSB variants, and will be run
by the script in authbekv/hello-enclave/tests.py

# Misc Debugging Tips

If you need to use a debugger in sgx, you need to set the optimization level to 0 in SGX_COMMON_CFLAGS
in authbekv/hello-enclave/Makefile.
