#include "spmc.h"

// Main multi-producer multi-consumer queue
typedef struct {
    spmc_ring_t* sub_queues;       // Array of sub-queues
    size_t num_producers;          // Number of sub-queues
    size_t pool_size;              // Total number of objects
    size_t objects_per_producer;   // Initial objects per producer
} __attribute__((aligned(64))) mpmc_queue_t;

void mpmc_queue_destroy(mpmc_queue_t* queue);

mpmc_queue_t* mpmc_queue_create(size_t num_producers, size_t num_objects, bool needs_init);

bool mpmc_enqueue(mpmc_queue_t* queue, size_t producer_id, uint32_t index);

bool mpmc_dequeue(mpmc_queue_t* queue, size_t producer_id, uint32_t* index);