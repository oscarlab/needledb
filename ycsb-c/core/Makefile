CC=g++
# Fill values from a corpus that compresses to about half its size, like
# db_bench's values (core/compressible_value_corpus.h). Set to 0 for YCSB-C's
# original values, a single repeated letter.
YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50 ?= 1
YCSB_C_FEATURE_FLAGS=
ifeq ($(YCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50),1)
YCSB_C_FEATURE_FLAGS+=-DYCSB_C_VALUE_GENERATOR_COMPRESSIBLE_50
endif
CFLAGS=-std=c++11 -c -g -O3 -Wall
CPPSOURCES=$(wildcard *.cc)
CSOURCES=$(wildcard *.c)
OBJECTS=$(CPPSOURCES:.cc=.o) $(CSOURCES:.c=.o)

all: $(OBJECTS)

.cc.o:
	$(CC) $(YCSB_C_FEATURE_FLAGS) $(CFLAGS) $< -o $@

.c.o:
	$(CC) $(YCSB_C_FEATURE_FLAGS) $(CFLAGS) $< -o $@

clean:
	$(RM) $(OBJECTS)
