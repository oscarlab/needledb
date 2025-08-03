#include "spmc.h"

bool spmc_ring_init(spmc_ring_t* ring, size_t capacity, 
                          uint32_t* initial_indices, size_t num_indices) {
    platform_assert(is_power_of_2(capacity));
    
    ring->indices = malloc(capacity * sizeof(uint32_t));
    if (!ring->indices) return false;
    
    ring->capacity = capacity;
    ring->mask = capacity - 1;
    atomic_init(&ring->counters.head, 0);
    atomic_init(&ring->counters.tail, num_indices);

    ring->counters.enqueue_count = num_indices;
    ring->counters.dequeue_count = 0;
    ring->counters.dequeue_overcommit = 0;
    
    // Initialize with provided indices
    for (size_t i = 0; i < num_indices; i++) {
        ring->indices[i] = initial_indices[i];
    }
    
    return true;
}

// Destroy a single sub-queue
void spmc_ring_destroy(spmc_ring_t* ring) {
    free(ring->indices);
}

// Producer enqueue to sub-queue (single producer, no contention)
bool spmc_enqueue(spmc_ring_t* ring, uint32_t index) {
    uint64_t tail = ring->counters.tail;
    
    ring->indices[tail & ring->mask] = index;
    atomic_store_explicit(&ring->counters.tail, tail + 1, memory_order_seq_cst);
    ring->counters.enqueue_count++;
    return true;
}

// Consumer dequeue from sub-queue (multiple consumers, needs CAS)
bool spmc_dequeue(spmc_ring_t* ring, uint32_t* index) {
    uint64_t head, tail, dequeue_count;

    if(ring->counters.head < ring->counters.tail) {
        dequeue_count = atomic_fetch_add(&ring->counters.dequeue_count, 1);
        if(dequeue_count - ring->counters.dequeue_overcommit < ring->counters.enqueue_count) {
            head = atomic_fetch_add(&ring->counters.head, 1);
            *index = ring->indices[head & ring->mask];  
            return true;
        } else {
            atomic_fetch_add(&ring->counters.dequeue_overcommit, 1);
        }
    } else {
        return false;
    }

    *index = ring->indices[head & ring->mask];  
    return true;
}