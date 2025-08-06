#include "spmc.h"

// Main multi-producer multi-consumer queue
typedef struct {
    uint64 num_producers;          // Number of sub-queues
    uint64 pool_size;              // Total number of objects
    uint64 objects_per_producer;   // Initial objects per producer
    spmc_ring_t* sub_queues;       // Array of sub-queues
} PLATFORM_CACHELINE_ALIGNED mpmc_queue_t;

void mpmc_queue_destroy(mpmc_queue_t* queue);

mpmc_queue_t* mpmc_queue_create(uint64 num_producers, uint64 num_objects, bool needs_init);

bool mpmc_enqueue(mpmc_queue_t* queue, uint64 producer_id, uint64 index);

bool mpmc_dequeue(mpmc_queue_t* queue, uint64 producer_id, uint64* index);