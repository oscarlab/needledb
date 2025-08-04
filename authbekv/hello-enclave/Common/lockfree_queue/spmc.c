#include "spmc.h"

bool spmc_ring_init(spmc_ring_t* ring, uint32 capacity, 
                          uint32* initial_indices, uint32 num_indices) {
    platform_assert(is_power_of_2(capacity));
    if(num_indices > 0) {
        platform_assert(initial_indices != NULL);
    }
    
    ring->indices = malloc(capacity * sizeof(uint32));
    if (!ring->indices) return FALSE;
    
    ring->capacity = capacity;
    ring->mask = capacity - 1;

    ring->counters.head = 0;
    ring->counters.tail = num_indices;
    ring->counters.enqueue_count = num_indices;
    ring->counters.dequeue_count = 0;
    ring->counters.dequeue_overcommit = 0;
    
    // Initialize with provided indices
    for (uint32 i = 0; i < num_indices; i++) {
        ring->indices[i] = initial_indices[i];
    }
    
    return TRUE;
}

// Destroy a single sub-queue
void spmc_ring_destroy(spmc_ring_t* ring) {
    free(ring->indices);
}

// Producer enqueue to sub-queue (single producer, no contention)
bool spmc_enqueue(spmc_ring_t* ring, uint32 index) {
    uint64 tail = ring->counters.tail;
    
    ring->indices[tail & ring->mask] = index;
    ring->counters.tail++;
    __sync_synchronize();
    ring->counters.enqueue_count++;
    return TRUE;
}

// Consumer dequeue from sub-queue (multiple consumers, needs CAS)
bool spmc_dequeue(spmc_ring_t* ring, uint32* index) {
    uint64 head, dequeue_count;
    platform_default_log("ring is %p\n", ring);
    platform_default_log("head = %lu, tail = %lu\n", ring->counters.head, ring->counters.tail);
    if(ring->counters.head < ring->counters.tail) {
        dequeue_count = __atomic_fetch_add(&ring->counters.dequeue_count, 1, __ATOMIC_RELAXED);
        if(dequeue_count - ring->counters.dequeue_overcommit < ring->counters.enqueue_count) {
            head = __atomic_fetch_add(&ring->counters.head, 1, __ATOMIC_RELAXED);
            *index = ring->indices[head & ring->mask];  
            return TRUE;
        } else {
            __atomic_fetch_add(&ring->counters.dequeue_overcommit, 1, __ATOMIC_RELAXED);
            return FALSE;
        }
    } else {
        return FALSE;
    }
}