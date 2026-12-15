CC=g++
CFLAGS=-std=c++17 -c -g -O3 -Wall -D SPLINTERDB_PLATFORM_DIR=platform_linux
SPLINTER_ROOT ?= ../../splinterdb
SPLINTER_INCLUDE_DIR ?= $(SPLINTER_ROOT)/include
ROCKSDB_INCLUDE_DIR ?= ../../rocksdb/include
INCLUDES=-I../ -I$(SPLINTER_INCLUDE_DIR) -I$(ROCKSDB_INCLUDE_DIR)
SOURCES=$(wildcard *.cc)
OBJECTS=$(SOURCES:.cc=.o)

all: $(SOURCES) $(OBJECTS)

.cc.o:
	$(CC) $(CFLAGS) $(INCLUDES) $< -o $@

clean:
	$(RM) $(OBJECTS)

