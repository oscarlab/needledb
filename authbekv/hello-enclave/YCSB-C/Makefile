PROJ_PATH=/mnt/authbekv/hello-enclave
APP_PATH=$(PROJ_PATH)/App
SPLINTER_PATH=$(PROJ_PATH)/Common/splinterdb

CC=g++
CFLAGS=-std=c++17 -g -Wall -pthread -I./ \
        -I$(PROJ_PATH)/Common/splinterdb/include \
        -I$(PROJ_PATH)/App \
        -I/opt/intel/sgxsdk/include -Werror

LDFLAGS= -L$(SPLINTER_PATH)/build/lib -lpthread \
         -lm -lpthread -laio -lxxhash -lssl -lcrypto \
         -L/opt/intel/sgxsdk/lib64  -L/opt/intel/sgxsdk/sdk_libs \
         -L/opt/intel/sgxssl/lib64 \
         -lsgx_urts -lsgx_uae_service -lsgx_usgxssl

SUBDIRS=core db
SUBCPPSRCS=$(wildcard core/*.cc) $(wildcard db/*.cc)
SUBCSRCS=$(wildcard core/*.c) $(wildcard db/*.c)
OBJECTS=$(SUBCPPSRCS:.cc=.o) $(SUBCSRCS:.c=.o)
EXEC=ycsbc

App_C_Files := $(wildcard $(SPLINTER_PATH)/src/*.c) \
               $(wildcard $(SPLINTER_PATH)/src/platform_linux/*.c) \
               $(APP_PATH)/authbekv.c $(APP_PATH)/Enclave_u.c \
               $(APP_PATH)/config.c $(APP_PATH)/util.c \
               $(APP_PATH)/test_data.c \
               $(APP_PATH)/timer_dev.c

App_Cpp_Files := $(APP_PATH)/sgx_utils/sgx_utils.cpp

App_C_Objects := $(App_C_Files:.c=.o)
App_Cpp_Objects := $(App_Cpp_Files:.cpp=.o)

all: AUTHBEKV $(SUBDIRS) $(EXEC)

AUTHBEKV:
	@cd $(PROJ_PATH) && ./make.sh
	@echo "GEN  =>  $@"

$(SUBDIRS):
	$(MAKE) -C $@

$(EXEC): $(wildcard *.cc) $(OBJECTS) $(App_C_Objects) $(App_Cpp_Objects)
	$(CC) $(CFLAGS) $^ $(LDFLAGS) -o $@

clean:
	for dir in $(SUBDIRS); do \
		$(MAKE) -C $$dir $@; \
	done
	$(RM) $(EXEC)

.PHONY: $(SUBDIRS) $(EXEC)

