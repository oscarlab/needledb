#include "mpmc.h"

void mpmc_queue_destroy(mpmc_queue_t* queue) {
    if (!queue) return;
    
    if (queue->sub_queues) {
        for (uint32 i = 0; i < queue->num_producers; i++) {
            spmc_ring_destroy(&queue->sub_queues[i]);
        }
        free(queue->sub_queues);
    }
    
    free(queue);
}

mpmc_queue_t* mpmc_queue_create(uint32 num_producers, uint32 num_objects, bool needs_init) {
    platform_assert(num_producers > 0);
    platform_assert(num_objects % num_producers == 0);
    platform_assert(num_objects >= num_producers);
    
    mpmc_queue_t* queue = aligned_alloc(64, sizeof(mpmc_queue_t));
    if (!queue) return NULL;
    
    queue->num_producers = num_producers;
    queue->pool_size = num_objects;
    
    // Compute the necessary capacity - each ring must be able to hold all indices
    // to simplify implementation
    uint32 ring_capacity = num_objects + 1;
    // round to the nearest power of two for fast modulo
    uint32 capacity = 1;
    while (capacity < ring_capacity) capacity <<= 1;
    
    queue->sub_queues = aligned_alloc(64, num_producers * sizeof(spmc_ring_t));
    if (!queue->sub_queues) goto error;
    
    // Buffer to initialize available indices in each sub-queue
    uint32* indices = malloc(num_objects * sizeof(uint32));
    if (!indices) goto error;
    
    if(needs_init) {
        uint64 objects_assigned = 0;
        for (uint32 i = 0; i < num_producers; i++) {
            uint64 curr_average = (num_objects - objects_assigned) / (num_producers - i);
            
            // Assign indices to the initialize for later SPMC queue
            uint32 start_idx = objects_assigned;
            for (uint32 j = 0; j < curr_average; j++) {
                indices[j] = start_idx + j;
            }

            platform_default_log("ring initialized at %p\n", &queue->sub_queues[i]);
            if (!spmc_ring_init(&queue->sub_queues[i], capacity, 
                            indices, curr_average)) {
                for (uint32 k = 0; k < i; k++) {
                    spmc_ring_destroy(&queue->sub_queues[k]);
                }
                free(indices);
                goto error;
            }

            objects_assigned += curr_average;
        }

        platform_assert(objects_assigned == num_objects);
    } else {
        for (uint32 i = 0; i < num_producers; i++) {
            if (!spmc_ring_init(&queue->sub_queues[i], capacity, 
                            NULL, 0)) {
                for (uint32 k = 0; k < i; k++) {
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

bool mpmc_enqueue(mpmc_queue_t* queue, uint32 producer_id, uint32 index) {
    platform_assert(producer_id < queue->num_producers);
    
    // should always succeed due to no contention
    return spmc_enqueue(&queue->sub_queues[producer_id], index);
}

bool mpmc_dequeue(mpmc_queue_t* queue, uint32 producer_id, uint32* index) {
    int start = (int) producer_id;

    // tries all sub-queues
    platform_default_log("how many producers?? %u\n", queue->num_producers);
    for (uint32 i = 0; i < queue->num_producers; i++) {
        platform_default_log("index: %u\n", (start + i) % queue->num_producers);
        uint32 queue_idx = (start + i) % queue->num_producers;
        if (spmc_dequeue(&queue->sub_queues[queue_idx], index)) {    
            return TRUE;
        }
    }
    
    return FALSE;
}