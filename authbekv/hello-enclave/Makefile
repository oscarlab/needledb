######## SGX SDK Settings ########

SGX_SDK ?= /opt/intel/sgxsdk
SGX_MODE ?= HW
SGX_ARCH ?= x64
SGX_DEBUG ?= 1
# Enable SGX1-optimized build: Two-level caches, OCALL/ECALL based I/O.
SGX1_OPTIMIZED ?= 0
# Build with NeedleDB's measurement counters (crypto and filter experiments).
NEEDLEDB_MEASUREMENT ?= 0
# The enclave's YCSB-C fills values from a corpus that compresses to about
# half its size, like db_bench's values (Enclave/YCSB-C/core/
# compressible_value_corpus.h). Set to 0 for YCSB-C's original values, a
# single repeated letter.
YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 ?= 1
YCSB_C_VALUE_GENERATOR_FLAGS :=
ifeq ($(YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50),1)
YCSB_C_VALUE_GENERATOR_FLAGS += -DYCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50
endif

# Enable tcmalloc allocator in enclave (1 = on, 0 = off).
# We keep it off on SGX1 as it uses more memory.
ifeq ($(SGX1_OPTIMIZED),1)
TCMALLOC ?= 0
else
TCMALLOC ?= 1
endif

ifeq ($(shell getconf LONG_BIT), 32)
	SGX_ARCH := x86
else ifeq ($(findstring -m32, $(CXXFLAGS)), -m32)
	SGX_ARCH := x86
endif

ifeq ($(SGX_ARCH), x86)
	SGX_COMMON_CFLAGS := -m32
	SGX_LIBRARY_PATH := $(SGX_SDK)/lib
	SGX_ENCLAVE_SIGNER := $(SGX_SDK)/bin/x86/sgx_sign
	SGX_EDGER8R := $(SGX_SDK)/bin/x86/sgx_edger8r
else
	SGX_COMMON_CFLAGS := -m64
	SGX_LIBRARY_PATH := $(SGX_SDK)/lib64
	SGX_ENCLAVE_SIGNER := $(SGX_SDK)/bin/x64/sgx_sign
	SGX_EDGER8R := $(SGX_SDK)/bin/x64/sgx_edger8r
	SGX_SSL := /opt/intel/sgxssl
endif

SGX_COMMON_CFLAGS += -Ofast -g
# Enclave profile. Run "make clean" after changing it.
#   default  8 GiB heap, 20 TCS, 16 workers: experiments without an EPC limit
#   tweezer  356 MiB heap, 20 TCS, 16 workers: experiments that include
#            TWEEZER and run under a 256 MiB EPC limit
#   epc      356 MiB heap, 5 TCS, 4 workers: the EPC-pressure sweep
ENCLAVE_PROFILE ?= default
ifeq ($(ENCLAVE_PROFILE),epc)
SGX_COMMON_CFLAGS += -DNEEDLEDB_EPC_PROFILE
else ifeq ($(ENCLAVE_PROFILE),tweezer)
SGX_COMMON_CFLAGS += -DNEEDLEDB_TWEEZER_PROFILE
else ifneq ($(ENCLAVE_PROFILE),default)
$(error ENCLAVE_PROFILE must be default, tweezer or epc)
endif
ifeq ($(NEEDLEDB_MEASUREMENT),1)
SGX_COMMON_CFLAGS += -DNEEDLEDB_MEASUREMENT
endif
ifeq ($(SGX1_OPTIMIZED),1)
SGX_COMMON_CFLAGS += -DSGX1_OPTIMIZED
endif

ifeq ($(SGX_DEBUG), 1)
ifeq ($(SGX_PRERELEASE), 1)
$(error Cannot set SGX_DEBUG and SGX_PRERELEASE at the same time!!)
endif
endif

######## App Settings ########

ifneq ($(SGX_MODE), HW)
	Urts_Library_Name := sgx_urts_sim
else
	Urts_Library_Name := sgx_urts
endif

# App_Cpp_Files := App/App.cpp $(wildcard App/Edger8rSyntax/*.cpp) $(wildcard App/TrustedLibrary/*.cpp)
App_Cpp_Files := App/App.cpp App/sgx_utils/sgx_utils.cpp
# App_Include_Paths := -IInclude -IApp -I$(SGX_SDK)/include
App_Include_Paths := -IApp  -I/usr/lib/gcc/x86_64-linux-gnu/13/include \
			-ICommon/splinterdb/tests \
			-ICommon/splinterdb/src/platform_linux \
			-ICommon/splinterdb/src \
			-ICommon/splinterdb/include \
			-ICommon/async \
			-ICommon/lockfree_queue \
			-I$(SGX_SDK)/include

# track git ref in the built library. We don't put this into CFLAGS
# directly because it causes false-positives in our config tracking.
GIT_VERSION := "$(shell git describe --abbrev=8 --dirty --always --tags)"
GIT_VERSION_CFLAGS += -DGIT_VERSION=\"$(GIT_VERSION)\"


App_C_Files := $(wildcard Common/splinterdb/src/*.c) $(wildcard Common/splinterdb/src/platform_linux/*.c) \
			App/config.c App/util.c App/authbekv.c App/test_data.c App/timer_dev.c 

App_C_Flags := $(SGX_COMMON_CFLAGS) -fPIC -Wno-attributes $(App_Include_Paths) -D_GNU_SOURCE \
                         -march=native \
                      	 -Werror -g \
			-DSPLINTERDB_PLATFORM_DIR=platform_linux $(GIT_VERSION_CFLAGS)


# Three configuration modes - Debug, prerelease, release
#   Debug - Macro DEBUG enabled.
#   Prerelease - Macro NDEBUG and EDEBUG enabled.
#   Release - Macro NDEBUG enabled.
ifeq ($(SGX_DEBUG), 1)
	App_C_Flags += -DDEBUG -UNDEBUG -UEDEBUG
else ifeq ($(SGX_PRERELEASE), 1)
	App_C_Flags += -DNDEBUG -DEDEBUG -UDEBUG
else
	App_C_Flags += -DNDEBUG -UEDEBUG -UDEBUG
endif


App_Cpp_Flags := $(App_C_Flags) -std=c++11
App_Link_Flags := $(SGX_COMMON_CFLAGS) -L$(SGX_LIBRARY_PATH) -L/opt/intel/sgxssl/lib64 -lsgx_usgxssl \
                  -l$(Urts_Library_Name) -lpthread -lxxhash -laio

ifneq ($(SGX_MODE), HW)
	App_Link_Flags += -lsgx_uae_service_sim
else
	App_Link_Flags += -lsgx_uae_service
endif

App_Cpp_Objects := $(App_Cpp_Files:.cpp=.o)
App_C_Objects := $(App_C_Files:.c=.o)
$(info $(App_C_Objects))
$(info $(App_C_Files))

App_Name := app

######## Enclave Settings ########

ifneq ($(SGX_MODE), HW)
	Trts_Library_Name := sgx_trts_sim
	Service_Library_Name := sgx_tservice_sim
else
	Trts_Library_Name := sgx_trts
	Service_Library_Name := sgx_tservice
endif
Crypto_Library_Name := sgx_tcrypto
SGX_TCRYPTO_ARCHIVE := $(SGX_LIBRARY_PATH)/lib$(Crypto_Library_Name).a
SGX_TCRYPTO_HAS_SGXSSL := $(shell ar t $(SGX_TCRYPTO_ARCHIVE) 2>/dev/null | grep -q '^tSgxSSL_api\.o$$' && echo 1 || echo 0)

Enclave_OpenSSL_Link_Flags :=

ifeq ($(SGX_TCRYPTO_HAS_SGXSSL),0)
Enclave_OpenSSL_Link_Flags += -L/opt/intel/sgxssl/lib64 -Wl,--whole-archive -lsgx_tsgxssl -Wl,--no-whole-archive -lsgx_tsgxssl_crypto
endif

Enclave_Cpp_Files := $(wildcard Enclave/Edger8rSyntax/*.cpp) $(wildcard Enclave/TrustedLibrary/*.cpp)

Enclave_Cpp_Files := Enclave/Sealing/Sealing.cpp \
                     Enclave/YCSB-C/ycsbc.cpp \
                     Enclave/YCSB-C/db/db_factory.cpp \
                     Enclave/YCSB-C/db/hashtable_db.cpp \
                     Enclave/YCSB-C/db/authbekv_db.cpp \
                     Enclave/YCSB-C/core/core_workload.cpp \

Enclave_Include_Paths := -include "tsgxsslio.h" \
		-IEnclave -I$(SGX_SDK)/include -I$(SGX_SDK)/include/tlibc \
       	-I$(SGX_SDK)/include/stlport \
		-I/opt/intel/sgxssl/include \
       	-I$(SGX_SDK)/include/libcxx \
        -IEnclave/platform_sgx \
        -IEnclave/sort_r \
		-I/usr/lib/gcc/x86_64-linux-gnu/13/include \
        -I/usr/lib/gcc/x86_64-linux-gnu/7/include \
	-ICommon/async \
	-ICommon/lockfree_queue \
	-ICommon/splinterdb/src \
	-IEnclave/src \
        -IEnclave/include \
        -IEnclave/tests \
        -IEnclave/tests/unit \
        -IEnclave/YCSB-C

Enclave_C_Files := Enclave/src/clockcache.c \
        Enclave/src/iceberg_table.c \
	Enclave/src/rc_allocator.c \
	Enclave/src/data_internal.c \
	Enclave/src/default_data_config.c \
	Enclave/src/btree.c \
	Enclave/src/shard_log.c \
	Enclave/src/splinterdb.c \
	Enclave/src/merge.c \
	Enclave/src/memtable.c \
	Enclave/src/mini_allocator.c \
	Enclave/src/routing_filter.c \
	Enclave/src/task.c \
	Enclave/src/PackedArray.c \
	Enclave/tests/config.c \
	Enclave/tests/test_common.c \
	Enclave/src/test_data.c \
	Enclave/src/util.c \
	Enclave/platform_sgx/laio.c \
	Enclave/platform_sgx/platform.c \
        Enclave/xxhash.c \
        Enclave/Enclave.c \
        Enclave/sig.c \
        Enclave/authbekv.c \
        Enclave/enclave_timer.c \
        Enclave/qsort_r.c \
        Enclave/src/trunk.c \
        Enclave/src/checkpoint.c \
        Enclave/tests/unit/btree_test.c \
        Enclave/tests/unit/btree_test_common.c \
        Enclave/tests/unit/writable_buffer_test.c \
        Enclave/tests/unit/btree_stress_test.c \
        Enclave/tests/unit/splinter_test.c \
        Enclave/tests/unit/splinterdb_quick_test.c \
        Enclave/tests/unit/util_test.c \
        Enclave/tests/unit/main.c \
	Enclave/tests/functional/test_async.c \
 	Enclave/tests/functional/btree_test.c \
 	Enclave/tests/functional/driver_test.c \
 	Enclave/tests/functional/test_dispatcher.c \
 	Enclave/tests/functional/test_functionality.c \
 	Enclave/tests/functional/test_splinter_shadow.c \
 	Enclave/tests/functional/avlTree.c \
 	Enclave/tests/functional/filter_test.c \
 	Enclave/tests/functional/log_test.c \
 	Enclave/tests/functional/splinter_test.c 

# 	Enclave/tests/functional/cache_test.c

#       Enclave/splinter_test_pthread.c
#       Enclave/splinter_test_insert_lookup.c
#       Enclave/splinter_test_insert_lookup_threaded.c \
#       Enclave/splinter_test_insert_async_lookup_threaded.c \


Enclave_C_Flags := $(SGX_COMMON_CFLAGS) -march=native -nostdinc -fcommon -fvisibility=hidden -fpie -fstack-protector $(Enclave_Include_Paths) \
	-DSGX_MEMTABLE -DSGX_MEMTABLE_DEBUG -DSGX_CODE -DSPLINTERDB_PLATFORM_DIR=platform_sgx $(GIT_VERSION_CFLAGS)
Enclave_Cpp_Flags := $(Enclave_C_Flags) -std=c++11 -nostdinc++ \
	$(YCSB_C_VALUE_GENERATOR_FLAGS)

# Optional tcmalloc flags
Enclave_TCMALLOC_Flags :=
ifeq ($(TCMALLOC),1)
Enclave_TCMALLOC_Flags := -Wl,--whole-archive -lsgx_tcmalloc -Wl,--no-whole-archive
endif

Enclave_Link_Flags := $(SGX_COMMON_CFLAGS) -Wl,--no-undefined -nostdlib -nodefaultlibs -nostartfiles -L$(SGX_LIBRARY_PATH) \
	-Wl,--whole-archive -l$(Trts_Library_Name) -Wl,--no-whole-archive \
	$(Enclave_TCMALLOC_Flags) \
	-Wl,--start-group -lsgx_tstdc -lsgx_tcxx -l$(Crypto_Library_Name) -l$(Service_Library_Name) -Wl,--end-group \
        $(Enclave_OpenSSL_Link_Flags) -lsgx_pthread -lsgx_tstdc \
	-Wl,-Bstatic -Wl,-Bsymbolic -Wl,--no-undefined \
	-Wl,-pie,-eenclave_entry -Wl,--export-dynamic  \
	-Wl,--defsym,__ImageBase=0
	# -Wl,--version-script=Enclave/Enclave.lds

ifeq ($(NEEDLEDB_MEASUREMENT),1)
Enclave_Link_Flags += -Wl,--wrap=sgx_ocall
endif

Enclave_Cpp_Objects := $(Enclave_Cpp_Files:.cpp=.o)
Enclave_C_Objects := $(Enclave_C_Files:.c=.o)

Enclave_Name := enclave.so
Signed_Enclave_Name := enclave.signed.so
Enclave_Config_File := Enclave/Enclave.config.xml
ifneq ($(ENCLAVE_PROFILE),default)
Enclave_Config_File := Enclave/Enclave.$(ENCLAVE_PROFILE).config.xml
endif

ifeq ($(SGX_MODE), HW)
ifneq ($(SGX_DEBUG), 1)
ifneq ($(SGX_PRERELEASE), 1)
Build_Mode = HW_RELEASE
endif
endif
endif


.PHONY: all run

ifeq ($(Build_Mode), HW_RELEASE)
all: $(App_Name) $(Signed_Enclave_Name)
else
all: $(App_Name) $(Signed_Enclave_Name)
endif

run: all
ifneq ($(Build_Mode), HW_RELEASE)
	@$(CURDIR)/$(App_Name)
	@echo "RUN  =>  $(App_Name) [$(SGX_MODE)|$(SGX_ARCH), OK]"
endif

#
######## App Objects ########

App/Enclave_u.c App/Enclave_u.h: $(SGX_EDGER8R) Enclave/Enclave.edl
	@cd App && $(SGX_EDGER8R) --untrusted ../Enclave/Enclave.edl --search-path ../Enclave --search-path $(SGX_SSL)/include --search-path $(SGX_SDK)/include --search-path $(SGX_SSL)/include/nofilefunc
	@echo "GEN  =>  $@"

App/Enclave_u.o: App/Enclave_u.c
	@$(CC) $(App_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
App/util.o: App/util.c
	@$(CC) $(App_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
App/authbekv.o: App/authbekv.c
	@$(CC) $(App_C_Flags) -c $< -o $@
App/timer_dev.o: App/timer_dev.c
	@$(CC) $(App_C_Flags) -c $< -o $@
App/test_data.o: App/test_data.c
	@$(CC) $(App_C_Flags) -c $< -o $@
App/config.o: App/config.c
	@$(CC) $(App_C_Flags) -c $< -o $@
Common/splinterdb/src/%.o: Common/splinterdb/src/%.c
	@$(CC) $(App_C_Flags) -c $< -o $@
	@echo "$(CC) $(App_C_Flags) <=  $<"
Common/splinterdb/src/platform_linux/%.o: Common/splinterdb/src/platform_linux/%.c
	@echo "Yes"
	@$(CC) $(App_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
App/%.o: App/%.cpp
	@$(CXX) $(App_Cpp_Flags) -c $< -o $@
	@echo "CXX  <=  $<"

App/App.o App/authbekv.o: App/Enclave_u.h

$(App_Name): App/Enclave_u.o $(App_Cpp_Objects) $(App_C_Objects)
	@echo $(App_Link_Flags)
	@$(CXX) $^ -o $@ $(App_Link_Flags)
	@echo "LINK =>  $@"


######## Enclave Objects ########

Enclave/Enclave_t.c Enclave/Enclave_t.h: $(SGX_EDGER8R) Enclave/Enclave.edl
	@cd Enclave && $(SGX_EDGER8R) --trusted ../Enclave/Enclave.edl  --search-path ../Enclave --search-path $(SGX_SSL)/include --search-path $(SGX_SDK)/include --search-path $(SGX_SSL)/include/nofilefunc
	@echo "GEN  =>  $@"

Enclave/Enclave_t.o: Enclave/Enclave_t.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "Yes 1"
	@echo "CC   <= 1 $<"

Enclave/Enclave.o Enclave/authbekv.o Enclave/enclave_timer.o Enclave/Sealing/Sealing.o: Enclave/Enclave_t.h

Enclave/src/clockcache.c:
	@echo "GEN  =>  $@"
Enclave/src/iceberg_table.c:
	@echo "GEN  =>  $@"
Enclave/src/trunk.c:
	@echo "GEN  =>  $@"
Enclave/src/checkpoint.c:
	@echo "GEN  =>  $@"
Enclave/test/unit/btree_test.c:
	@echo "GEN  =>  $@"
Enclave/test/unit/writable_buffer_test.c:
	@echo "GEN  =>  $@"
Enclave/test/unit/btree_stress_test.c:
	@echo "GEN  =>  $@"
Enclave/test/unit/splinter_test.c:
	@echo "GEN  =>  $@"
Enclave/test/unit/util_test.c:
	@echo "GEN  =>  $@"
Enclave/test/unit/btree_test_common.c:
	@echo "GEN  =>  $@"
Enclave/test/unit/main.c:
	@echo "GEN  =>  $@"
Enclave/src/rc_allocator.c:
	@echo "GEN  =>  $@"
Enclave/src/default_data_config.c:
	@echo "GEN  =>  $@"
Enclave/src/shard_log.c:
	@echo "GEN  =>  $@"
Enclave/src/splinterdb.c:
	@echo "GEN  =>  $@"
Enclave/src/btree.c:
	@echo "GEN  =>  $@"
Enclave/src/memtable.c:
	@echo "GEN  =>  $@"
Enclave/src/mini_allocator.c:
	@echo "GEN  =>  $@"
Enclave/src/test_data.c:
	@echo "GEN  =>  $@"
Enclave/tests/test_common.c:
	@echo "GEN  =>  $@"
Enclave/src/util.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/test_async.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/test_functionality.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/test_splinter_shadow.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/btree_test.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/driver_test.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/test_dispatcher.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/log_test.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/filter_test.c:
	@echo "GEN  =>  $@"
#Enclave/tests/functional/cache_test.c:
#	@echo "GEN  =>  $@"
Enclave/tests/functional/avlTree.c:
	@echo "GEN  =>  $@"
Enclave/tests/functional/splinter_test.c:
	@echo "GEN  =>  $@"
#Enclave/tests/functional/ycsb_test.c:
#	@echo "GEN  =>  $@"
Enclave/tests/config.c:
	@echo "GEN  =>  $@"
Enclave/platform_sgx/platform.c:
	@echo "GEN  =>  $@"
Enclave/platform_sgx/laio.c:
	@echo "GEN  =>  $@"
Enclave/xxhash.c:
	@echo "GEN  =>  $@"
Enclave/sig.c:
	@echo "GEN  =>  $@"
Enclave/enclave_timer.c:
	@echo "GEN  =>  $@"
Enclave/Enclave.c:
	@echo "GEN  =>  $@"
Enclave/authbekv.c:
	@echo "GEN  =>  $@"
#Enclave/splinter_test_insert_lookup.c:
#	@echo "GEN  =>  $@"
#Enclave/splinter_test_insert_lookup_threaded.c:
#	@echo "GEN  =>  $@"
#Enclave/splinter_test_insert_async_lookup_threaded.c:
#	@echo "GEN  =>  $@"
#Enclave/splinter_test_pthread.c:
#	@echo "GEN  =>  $@"
Enclave/random.c:
	@echo "GEN  =>  $@"

Enclave/Enclave.o: Enclave/Enclave.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/authbekv.o: Enclave/authbekv.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
#Enclave/splinter_test_insert_lookup.o: Enclave/splinter_test_insert_lookup.c
#	@$(CC) $(Enclave_C_Flags) -c $< -o $@
#	@echo "CC   <=  $<"
#Enclave/splinter_test_insert_lookup_threaded.o: Enclave/splinter_test_insert_lookup_threaded.c
#	@$(CC) $(Enclave_C_Flags) -c $< -o $@
#	@echo "CC   <=  $<"
#Enclave/splinter_test_insert_async_lookup_threaded.o: Enclave/splinter_test_insert_async_lookup_threaded.c
#	@$(CC) $(Enclave_C_Flags) -c $< -o $@
#	@echo "CC   <=  $<"
#Enclave/splinter_test_pthread.o: Enclave/splinter_test_pthread.c
#	@$(CC) $(Enclave_C_Flags) -c $< -o $@
#	@echo "CC   <=  $<"
Enclave/random.o: Enclave/random.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/clockcache.o: Enclave/src/clockcache.c
	@echo "CC   <=  $<"
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
Enclave/src/iceberg_table.o: Enclave/src/iceberg_table.c
	@echo "CC   <=  $<"
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
Enclave/src/trunk.o: Enclave/src/trunk.c
	@echo "CC   <=  $<"
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
Enclave/src/checkpoint.o: Enclave/src/checkpoint.c
	@echo "CC   <=  $<"
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
Enclave/tests/unit/btree_test.o: Enclave/tests/unit/btree_test.c
	@echo "CC   <=  $<"
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
Enclave/tests/unit/writable_buffer_test.o: Enclave/tests/unit/writable_buffer_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/unit/btree_stress_test.o: Enclave/tests/unit/btree_stress_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/unit/splinterdb_quick_test.o: Enclave/tests/unit/splinterdb_quick_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/unit/splinter_test.o: Enclave/tests/unit/splinter_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/unit/util_test.o: Enclave/tests/unit/util_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/unit/btree_test_common.o: Enclave/tests/unit/btree_test_common.c
	@echo "CC   <=  $<"
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
Enclave/tests/unit/main.o: Enclave/tests/unit/main.c
	@echo "CC   <=  $<"
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
Enclave/src/rc_allocator.o: Enclave/src/rc_allocator.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/default_data_config.o: Enclave/src/default_data_config.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/data_internal.o: Enclave/src/data_internal.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/shard_log.o: Enclave/src/shard_log.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/splinterdb.o: Enclave/src/splinterdb.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/merge.o: Enclave/src/merge.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/btree.o: Enclave/src/btree.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/memtable.o: Enclave/src/memtable.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/mini_allocator.o: Enclave/src/mini_allocator.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/routing_filter.o: Enclave/src/routing_filter.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC $(Enclave_C_Flags)  <=  $<"
Enclave/src/task.o: Enclave/src/task.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/PackedArray.o: Enclave/src/PackedArray.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/test_data.o: Enclave/src/test_data.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/test_common.o: Enclave/tests/test_common.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/src/util.o: Enclave/src/util.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/functional/test_functionality.o: Enclave/tests/functional/test_functionality.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/functional/test_splinter_shadow.o: Enclave/tests/functional/test_splinter_shadow.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/functional/test_async.o: Enclave/tests/functional/test_async.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/functional/btree_test.o: Enclave/tests/functional/btree_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/functional/driver_test.o: Enclave/tests/functional/driver_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/functional/test_dispatcher.o: Enclave/tests/functional/test_dispatcher.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/functional/log_test.o: Enclave/tests/functional/log_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
#Enclave/tests/functional/ycsb_test.o: Enclave/tests/functional/ycsb_test.c
#	@$(CC) $(Enclave_C_Flags) -c $< -o $@
#	@echo "CC   <=  $<"
Enclave/tests/functional/filter_test.o: Enclave/tests/functional/filter_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
#Enclave/tests/functional/cache_test.o: Enclave/tests/functional/cache_test.c
#	@$(CC) $(Enclave_C_Flags) -c $< -o $@
#	@echo "CC   <=  $<"
Enclave/tests/functional/splinter_test.o: Enclave/tests/functional/splinter_test.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/functional/avlTree.o: Enclave/tests/functional/avlTree.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/tests/config.o: Enclave/tests/config.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/platform_sgx/platform.o: Enclave/platform_sgx/platform.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/platform_sgx/laio.o: Enclave/platform_sgx/laio.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/xxhash.o: Enclave/xxhash.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/sig.o: Enclave/sig.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"
Enclave/enclave_timer.o: Enclave/enclave_timer.c
	@$(CC) $(Enclave_C_Flags) -c $< -o $@
	@echo "CC   <=  $<"

Enclave/%.o: Enclave/%.cpp
	@$(CXX) $(Enclave_Cpp_Flags) -c $< -o $@
	@echo "CXX  <=  $<"

$(Enclave_Name): Enclave/Enclave_t.o $(Enclave_C_Objects) $(Enclave_Cpp_Objects)
	@$(CXX) $^ -o $@ $(Enclave_Link_Flags)
	@echo "LINK =>  $@"

$(Signed_Enclave_Name): $(Enclave_Name) $(Enclave_Config_File)
	@$(SGX_ENCLAVE_SIGNER) sign -key Enclave/Enclave_private.pem -enclave $(Enclave_Name) -out $@ -config $(Enclave_Config_File)
	@echo "SIGN =>  $@"

.PHONY: clean

clean:
	@rm -f $(App_Name) $(Enclave_Name) $(Signed_Enclave_Name) $(App_Cpp_Objects) $(App_C_Objects) \
		App/Enclave_u.* $(Enclave_Cpp_Objects) Enclave/Enclave_t.* \
		Enclave/platform_sgx/platform.o Enclave/src/*.o \
		Enclave/platform_sgx/laio.o Enclave/src/*.o Enclave/xxhash.o Enclave/*.o \
                Enclave/tests/unit/*.o Enclave/tests/*.o \
				Common/lockfree_queue/*.o Enclave/lockfree_queue/*.o
