#include "spmc.h"

// Main multi-producer multi-consumer queue
typedef struct {
    uint64 num_producers;          // Number of sub-queues
    uint64 pool_size;              // Total number of objects
    uint64 objects_per_producer;   // Initial objects per producer
    spmc_ring_t* sub_queues;       // Array of sub-queues
} PLATFORM_CACHELINE_ALIGNED mpmc_queue_t;

void mpmc_queue_destroy(const platform_heap_id hid, mpmc_queue_t* queue) {
    if (!queue) return;
    
    if (queue->sub_queues) {
        for (uint64 i = 0; i < queue->num_producers; i++) {
            spmc_ring_destroy(hid, &queue->sub_queues[i]);
        }
        platform_free(hid, queue->sub_queues);
    }
    
    platform_free(hid, queue);
}

static inline mpmc_queue_t* mpmc_queue_create(const platform_heap_id hid, uint64 num_producers, uint64 num_objects, bool needs_init) {
    platform_assert(num_producers > 0);
    platform_assert(num_objects % num_producers == 0);
    platform_assert(num_objects >= num_producers);
    
    mpmc_queue_t* queue = platform_aligned_zalloc(hid, PLATFORM_CACHELINE_SIZE, sizeof(mpmc_queue_t));
    if (!queue) return NULL;
    
    queue->num_producers = num_producers;
    queue->pool_size = num_objects;
    
    // Compute the necessary capacity - each ring must be able to hold all indices
    // to simplify implementation
    uint64 ring_capacity = num_objects + 1;
    // round to the nearest power of two for fast modulo
    uint64 capacity = 1;
    while (capacity < ring_capacity) capacity <<= 1;
    
    queue->sub_queues = platform_aligned_zalloc(hid, PLATFORM_CACHELINE_SIZE, num_producers * sizeof(spmc_ring_t));
    if (!queue->sub_queues) goto error;
    
    // Buffer to initialize available indices in each sub-queue
    
    uint64* indices = TYPED_ARRAY_MALLOC(hid, indices, num_objects);
    if (!indices) goto error;
    
    if(needs_init) {
        uint64 objects_assigned = 0;
        for (uint64 i = 0; i < num_producers; i++) {
            // iteratively assigning remaining objects to the sub-queues
            uint64 curr_average = (num_objects - objects_assigned) / (num_producers - i);
            
            // Assign indices to the initialize for later SPMC queue
            uint64 start_idx = objects_assigned;
            for (uint64 j = 0; j < curr_average; j++) {
                indices[j] = start_idx + j;
            }

            platform_default_log("ring initialized at %p\n", &queue->sub_queues[i]);
            if (!spmc_ring_init(hid, &queue->sub_queues[i], capacity, 
                            indices, curr_average)) {
                for (uint64 k = 0; k < i; k++) {
                    spmc_ring_destroy(hid, &queue->sub_queues[k]);
                }
                platform_free(hid, indices);
                goto error;
            }

            objects_assigned += curr_average;
        }

        platform_assert(objects_assigned == num_objects);
    } else {
        // for submission queue and response queue, there are no initial objects
        for (uint64 i = 0; i < num_producers; i++) {
            if (!spmc_ring_init(hid, &queue->sub_queues[i], capacity, 
                            NULL, 0)) {
                for (uint64 k = 0; k < i; k++) {
                    spmc_ring_destroy(hid, &queue->sub_queues[k]);
                }
                platform_free(hid, indices);
                goto error;
            }
        }
    }

    platform_free(hid, indices);
    return queue;
error:
    mpmc_queue_destroy(hid, queue);
    return NULL;
}

static inline bool mpmc_enqueue(mpmc_queue_t* queue, uint64 producer_id, uint64 index) {
    platform_assert(producer_id < queue->num_producers);
    
    // should always succeed due to no contention
    return spmc_enqueue(&queue->sub_queues[producer_id], index);
}

static inline bool mpmc_dequeue(mpmc_queue_t* queue, uint64 producer_id, uint64* index) {
    int start = (int) producer_id;

    // tries all sub-queues
    for (uint64 i = 0; i < queue->num_producers; i++) {
        uint64 queue_idx = (start + i) % queue->num_producers;
        if (spmc_dequeue(&queue->sub_queues[queue_idx], index)) {    
            return TRUE;
        }
    }
    
    return FALSE;
}