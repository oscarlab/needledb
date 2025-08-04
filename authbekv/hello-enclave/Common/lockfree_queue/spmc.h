#include "platform.h"

typedef struct {
    uint64 head;
    uint64 tail; 
    uint64 enqueue_count;
    uint64 dequeue_count;
    uint64 dequeue_overcommit;
} __attribute__((aligned(64))) spmc_counters_t;

typedef struct {
    spmc_counters_t counters; // aligned to 64 bytes to prevent false sharing of later fields
    uint32 capacity;
    uint32 mask;
    uint32* indices;
} __attribute__((aligned(64))) spmc_ring_t;

static inline bool is_power_of_2(uint32 n) {
    return n && !(n & (n - 1));
}

bool spmc_ring_init(spmc_ring_t* ring, uint32 capacity, 
                          uint32_t* initial_indices, uint32 num_indices);

void spmc_ring_destroy(spmc_ring_t* ring);

bool spmc_enqueue(spmc_ring_t* ring, uint32_t index);

bool spmc_dequeue(spmc_ring_t* ring, uint32_t* index);