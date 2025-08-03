App_Include_Paths := -IApp  -I/usr/lib/gcc/x86_64-linux-gnu/7/include \
			-I../splinterdb/tests \
			-I../splinterdb/src/platform_linux \
			-I../splinterdb/src \
			-I../splinterdb/include \
			-I../async \
			-I../lockfree_queue 

App_C_Flags := $(SGX_COMMON_CFLAGS) -fPIC -Wno-attributes $(App_Include_Paths) -D_GNU_SOURCE \
                         -march=native \
                        -DSPLINTER_DEBUG  -Werror -g \
			-DSPLINTERDB_PLATFORM_DIR=platform_linux $(GIT_VERSION_CFLAGS)

# Define common source files
COMMON_SOURCES := mpmc.c spmc.c
COMMON_FLAGS := -pthread $(App_C_Flags)

# Define targets
TARGETS := test_spmc_dequeue test_mpmc_dequeue test_spmc_overcommit

.PHONY: all clean

all: $(TARGETS)

# Explicit rules (alternative to pattern rule above)
test_spmc_dequeue: test_spmc_dequeue.c $(COMMON_SOURCES)
	gcc $< $(COMMON_SOURCES) $(COMMON_FLAGS) -o $@

test_mpmc_dequeue: test_mpmc_dequeue.c $(COMMON_SOURCES)
	gcc $< $(COMMON_SOURCES) $(COMMON_FLAGS) -o $@

test_spmc_overcommit: test_spmc_overcommit.c $(COMMON_SOURCES)
	gcc $< $(COMMON_SOURCES) $(COMMON_FLAGS) -o $@

clean:
	rm -f $(TARGETS)

# Debug rule to check flags
debug:
	@echo "Include paths: $(App_Include_Paths)"
	@echo "C flags: $(App_C_Flags)"
	@echo "Common flags: $(COMMON_FLAGS)"