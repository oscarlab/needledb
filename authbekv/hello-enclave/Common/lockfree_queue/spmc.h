#include "platform.h"

typedef struct {
    uint64 head;
    uint64 tail; 
    uint64 enqueue_count;
    uint64 dequeue_count;
    uint64 dequeue_overcommit;
} PLATFORM_CACHELINE_ALIGNED spmc_counters_t;

typedef struct {
    spmc_counters_t counters; // aligned to 64 bytes to prevent false sharing of later fields
    uint64 capacity;
    uint64 mask;
    uint64* indices;
} PLATFORM_CACHELINE_ALIGNED spmc_ring_t;

static inline bool is_power_of_2(uint32 n) {
    return n && !(n & (n - 1));
}

bool spmc_ring_init(spmc_ring_t* ring, uint64 capacity, 
                          uint64* initial_indices, uint64 num_indices);

void spmc_ring_destroy(spmc_ring_t* ring);

bool spmc_enqueue(spmc_ring_t* ring, uint64 index);

bool spmc_dequeue(spmc_ring_t* ring, uint64* index);