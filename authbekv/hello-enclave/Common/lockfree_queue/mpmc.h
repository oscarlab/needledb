#include "spmc.h"

// Main multi-producer multi-consumer queue
typedef struct {
    uint32 num_producers;          // Number of sub-queues
    uint32 pool_size;              // Total number of objects
    uint32 objects_per_producer;   // Initial objects per producer
    spmc_ring_t* sub_queues;       // Array of sub-queues
} PLATFORM_CACHELINE_ALIGNED mpmc_queue_t;

void mpmc_queue_destroy(mpmc_queue_t* queue);

mpmc_queue_t* mpmc_queue_create(uint32 num_producers, uint32 num_objects, bool needs_init);

bool mpmc_enqueue(mpmc_queue_t* queue, uint32 producer_id, uint32_t index);

bool mpmc_dequeue(mpmc_queue_t* queue, uint32 producer_id, uint32_t* index);