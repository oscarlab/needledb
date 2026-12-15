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
# Build the RocksDB adapter (db/rocks_db.cc) and link RocksDB. Set to 0 for a
# driver without RocksDB, for example to benchmark SplinterDB alone. Run
# "make clean" after changing it.
YCSBC_ROCKSDB ?= 1
ifeq ($(YCSBC_ROCKSDB),1)
ROCKSDB_CFLAGS=-I$(ROCKSDB_INCLUDE_DIR)
ROCKSDB_LIB_FLAGS=-L$(ROCKSDB_LIB_DIR)
ROCKSDB_LIBS=-lrocksdb
else
YCSB_C_FEATURE_FLAGS+=-DYCSBC_NO_ROCKSDB
endif
export YCSBC_ROCKSDB
CFLAGS=-std=c++17 -g -Wall -pthread -I./ -I$(SPLINTER_INCLUDE_DIR) $(ROCKSDB_CFLAGS)
LDFLAGS= -L$(SPLINTER_LIB_DIR) $(ROCKSDB_LIB_FLAGS) -lpthread  -lsplinterdb $(ROCKSDB_LIBS)
SUBDIRS=core db
SUBCPPSRCS=$(wildcard core/*.cc) $(wildcard db/*.cc)
ifneq ($(YCSBC_ROCKSDB),1)
SUBCPPSRCS:=$(filter-out db/rocks_db.cc,$(SUBCPPSRCS))
endif
SUBCSRCS=$(wildcard core/*.c) $(wildcard db/*.c)
OBJECTS=$(SUBCPPSRCS:.cc=.o) $(SUBCSRCS:.c=.o)
EXEC=ycsbc

all: $(SUBDIRS) $(EXEC)

$(SUBDIRS):
	$(MAKE) -C $@

# The sub-makes build the objects; without this rule a parallel make would
# also build them here, with the wrong flags.
$(OBJECTS): $(SUBDIRS) ;

$(EXEC): $(wildcard *.cc) $(OBJECTS)
	$(CC) $(YCSB_C_FEATURE_FLAGS) $(CFLAGS) $^ $(LDFLAGS) -o $@

clean:
	for dir in $(SUBDIRS); do \
		$(MAKE) -C $$dir $@; \
	done
	$(RM) $(EXEC)

.PHONY: $(SUBDIRS) $(EXEC)

