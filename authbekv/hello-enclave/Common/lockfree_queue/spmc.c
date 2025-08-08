#include "spmc.h"

bool spmc_ring_init(spmc_ring_t* ring, uint64 capacity, 
                          uint64* initial_indices, uint64 num_indices) {
    platform_assert(is_power_of_2(capacity));
    if(num_indices > 0) {
        platform_assert(initial_indices != NULL);
    }
    
    ring->indices = malloc(capacity * sizeof(uint64));
    if (!ring->indices) return FALSE;
    
    ring->capacity = capacity;
    ring->mask = capacity - 1;

    ring->counters.head = 0;
    ring->counters.tail = num_indices;
    ring->counters.enqueue_count = num_indices;
    ring->counters.dequeue_count = 0;
    ring->counters.dequeue_overcommit = 0;
    
    // Initialize with provided indices
    for (uint64 i = 0; i < num_indices; i++) {
        ring->indices[i] = initial_indices[i];
    }
    
    return TRUE;
}

// Destroy a single sub-queue
void spmc_ring_destroy(spmc_ring_t* ring) {
    free(ring->indices);
}

// Producer enqueue to sub-queue (single producer, no contention)
bool spmc_enqueue(spmc_ring_t* ring, uint64 index) {
    uint64 curr_tail = __atomic_load_n(&ring->counters.tail, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->indices[curr_tail & ring->mask], index, __ATOMIC_RELAXED);
    uint64 new_tail = curr_tail + 1;
    __atomic_store_n(&ring->counters.tail, new_tail, __ATOMIC_RELEASE);
    return TRUE;
}

// multiple consumers
bool spmc_dequeue(spmc_ring_t* ring, uint64* index) {
    uint64 tail = __atomic_load_n(&ring->counters.tail, __ATOMIC_RELAXED);
    uint64 overcommit = __atomic_load_n(&ring->counters.dequeue_overcommit, __ATOMIC_RELAXED);
    uint64 optimistic = __atomic_load_n(&ring->counters.dequeue_count, __ATOMIC_RELAXED);
    
    if (optimistic - overcommit < tail) {
        __atomic_thread_fence(__ATOMIC_ACQUIRE); 
        
        uint64 my_dequeue = __atomic_fetch_add(&ring->counters.dequeue_count, 1, __ATOMIC_RELAXED);
        
        // Reload tail to see most recent value
        tail = __atomic_load_n(&ring->counters.tail, __ATOMIC_ACQUIRE);
        
        if (my_dequeue - overcommit < tail) {
            uint64 head = __atomic_fetch_add(&ring->counters.head, 1, __ATOMIC_ACQ_REL);
            *index = ring->indices[head & ring->mask];
            return TRUE;
        } else {
            __atomic_fetch_add(&ring->counters.dequeue_overcommit, 1, __ATOMIC_RELEASE);
        }
    }
    return FALSE;
}

// bool spmc_dequeue(spmc_ring_t* ring, uint64* index) {
//     uint64 head, tail;
    
//     // Keep trying until we successfully claim a slot or queue is empty
//     head = __atomic_load_n(&ring->counters.head, __ATOMIC_ACQUIRE);
//     tail = __atomic_load_n(&ring->counters.tail, __ATOMIC_ACQUIRE);
        
//         // Check if queue is empty
//     if (head  < tail) {
//         if (__atomic_compare_exchange_n(&ring->counters.head, 
//                                         &head, 
//                                         head + 1,
//                                         0,  // weak
//                                         __ATOMIC_ACQ_REL,
//                                         __ATOMIC_ACQUIRE)) {
//             *index = __atomic_load_n(&ring->indices[head & ring->mask], __ATOMIC_ACQUIRE);
//             return TRUE;
//         } else {
//             return FALSE;
//         }
//     } else {
//         return FALSE;
//     }
// }