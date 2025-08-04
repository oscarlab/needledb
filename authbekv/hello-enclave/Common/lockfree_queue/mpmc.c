#include "mpmc.h"

void mpmc_queue_destroy(mpmc_queue_t* queue) {
    if (!queue) return;
    
    if (queue->sub_queues) {
        for (size_t i = 0; i < queue->num_producers; i++) {
            spmc_ring_destroy(&queue->sub_queues[i]);
        }
        free(queue->sub_queues);
    }
    
    free(queue);
}

mpmc_queue_t* mpmc_queue_create(size_t num_producers, size_t num_objects, bool needs_init) {
    platform_assert(num_producers > 0);
    platform_assert(num_objects % num_producers == 0);
    platform_assert(num_objects >= num_producers);
    
    mpmc_queue_t* queue = aligned_alloc(64, sizeof(mpmc_queue_t));
    if (!queue) return NULL;
    
    queue->num_producers = num_producers;
    queue->pool_size = num_objects;
    
    // Compute the necessary capacity - each ring must be able to hold all indices
    // to simplify implementation
    size_t ring_capacity = num_objects + 1;
    // round to the nearest power of two for fast modulo
    size_t capacity = 1;
    while (capacity < ring_capacity) capacity <<= 1;
    
    queue->sub_queues = aligned_alloc(64, num_producers * sizeof(spmc_ring_t));
    if (!queue->sub_queues) goto error;
    platform_default_log("Allocated sub_queues at %p, size %zu\n", 
                         queue->sub_queues, num_producers * sizeof(spmc_ring_t));
    
    // Buffer to initialize available indices in each sub-queue
    uint32_t* indices = malloc(num_objects * sizeof(uint32_t));
    if (!indices) goto error;
    
    if(needs_init) {
        uint64_t objects_assigned = 0;
        for (size_t i = 0; i < num_producers; i++) {
            uint64_t curr_average = (num_objects - objects_assigned) / (num_producers - i);
            
            // Assign indices to the initialize for later SPMC queue
            size_t start_idx = objects_assigned;
            for (size_t j = 0; j < curr_average; j++) {
                indices[j] = start_idx + j;
            }
            platform_default_log("subqueue at idx %d is of address %p\n", (int)i, &queue->sub_queues[i]);
            if (!spmc_ring_init(&queue->sub_queues[i], capacity, 
                            indices, curr_average)) {
                for (size_t k = 0; k < i; k++) {
                    spmc_ring_destroy(&queue->sub_queues[k]);
                }
                free(indices);
                goto error;
            }

            objects_assigned += curr_average;
        }

        platform_assert(objects_assigned == num_objects);
    } else {
        for (size_t i = 0; i < num_producers; i++) {
            if (!spmc_ring_init(&queue->sub_queues[i], capacity, 
                            NULL, 0)) {
                for (size_t k = 0; k < i; k++) {
                    spmc_ring_destroy(&queue->sub_queues[k]);
                }
                free(indices);
                goto error;
            }
        }
    }

    free(indices);
    return queue;
error:
    mpmc_queue_destroy(queue);
    return NULL;
}

bool mpmc_enqueue(mpmc_queue_t* queue, size_t producer_id, uint32_t index) {
    platform_assert(producer_id < queue->num_producers);
    
    // should always succeed due to no contention
    return spmc_enqueue(&queue->sub_queues[producer_id], index);
}

bool mpmc_dequeue(mpmc_queue_t* queue, size_t producer_id, uint32_t* index) {
    int start = (int) producer_id;

    platform_default_log("mpmc queue is %p,  producer id is %d\n", queue, (int)producer_id);
    // tries all sub-queues
    for (size_t i = 0; i < queue->num_producers; i++) {
        size_t queue_idx = (start + i) % queue->num_producers;
        platform_default_log("ring from mpmc perspective is %p at index %d\n", &queue->sub_queues[queue_idx], (int)queue_idx);
        if (spmc_dequeue(&queue->sub_queues[queue_idx], index)) {    
            return TRUE;
        }
    }
    
    return FALSE;
}