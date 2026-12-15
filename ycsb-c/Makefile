CC=g++
SPLINTER_INCLUDE_DIR ?= ../splinterdb/include
SPLINTER_LIB_DIR ?= ../splinterdb/build/lib
ROCKSDB_INCLUDE_DIR ?= ../rocksdb/include
ROCKSDB_LIB_DIR ?= ../rocksdb
# Fill values from a corpus that compresses to about half its size, like
# db_bench's values (core/compressible_value_corpus.h). Set to 0 for YCSB-C's
# original values, a single repeated letter.
YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 ?= 1
YCSB_C_FEATURE_FLAGS=
ifeq ($(YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50),1)
YCSB_C_FEATURE_FLAGS+=-DYCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50
endif
export YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50
CFLAGS=-std=c++17 -g -Wall -pthread -I./ -I$(SPLINTER_INCLUDE_DIR) -I$(ROCKSDB_INCLUDE_DIR)
LDFLAGS= -L$(SPLINTER_LIB_DIR) -L$(ROCKSDB_LIB_DIR) -lpthread  -lsplinterdb -lrocksdb
SUBDIRS=core db
SUBCPPSRCS=$(wildcard core/*.cc) $(wildcard db/*.cc)
SUBCSRCS=$(wildcard core/*.c) $(wildcard db/*.c)
OBJECTS=$(SUBCPPSRCS:.cc=.o) $(SUBCSRCS:.c=.o)
EXEC=ycsbc

all: $(SUBDIRS) $(EXEC)

$(SUBDIRS):
	$(MAKE) -C $@

$(EXEC): $(wildcard *.cc) $(OBJECTS)
	$(CC) $(YCSB_C_FEATURE_FLAGS) $(CFLAGS) $^ $(LDFLAGS) -o $@

clean:
	for dir in $(SUBDIRS); do \
		$(MAKE) -C $$dir $@; \
	done
	$(RM) $(EXEC)

.PHONY: $(SUBDIRS) $(EXEC)

