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

mpmc_queue_t* mpmc_queue_create(size_t num_producers, size_t total_objects) {
    platform_assert(num_producers > 0);
    platform_assert(total_objects % num_producers == 0);
    platform_assert(total_objects >= num_producers);
    
    mpmc_queue_t* queue = aligned_alloc(64, sizeof(mpmc_queue_t));
    if (!queue) return NULL;
    
    queue->num_producers = num_producers;
    queue->pool_size = total_objects;
    queue->objects_per_producer = (total_objects / num_producers);
    
    // Compute the necessary capacity - each ring must be able to hold all indices
    // to simplify implementation
    size_t ring_capacity = num_producers * queue->objects_per_producer;
    // Round to the pow of 2 for fast modulo
    size_t capacity = 1;
    while (capacity < ring_capacity) capacity <<= 1;
    
    queue->sub_queues = aligned_alloc(64, num_producers * sizeof(spmc_ring_t));
    if (!queue->sub_queues) goto error;
    
    // Buffer to initialize available indices in each sub-queue
    uint32_t* indices = malloc(queue->objects_per_producer * sizeof(uint32_t));
    if (!indices) goto error;
    
    for (size_t i = 0; i < num_producers; i++) {
        // Assign indices to the initialize for later SPMC queue
        size_t start_idx = i * queue->objects_per_producer;
        for (size_t j = 0; j < queue->objects_per_producer; j++) {
            indices[j] = start_idx + j;
        }
        
        if (!spmc_ring_init(&queue->sub_queues[i], capacity, 
                           indices, queue->objects_per_producer)) {
            for (size_t k = 0; k < i; k++) {
                spmc_ring_destroy(&queue->sub_queues[k]);
            }
            free(indices);
            goto error;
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

    // tries all sub-queues
    for (size_t i = 0; i < queue->num_producers; i++) {
        size_t queue_idx = (start + i) % queue->num_producers;
        
        if (spmc_dequeue(&queue->sub_queues[queue_idx], index)) {    
            return true;
        }
    }
    
    return false;
}