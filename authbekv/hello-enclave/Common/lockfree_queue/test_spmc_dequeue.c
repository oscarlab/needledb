#include "mpmc.h"
#include <pthread.h>

#define INIT_SIZE 128
#define CAPACITY 256
#define NUM_THREADS 4

static int test_arr[INIT_SIZE];

void* consumer_thread(void* arg) {
    spmc_ring_t* ring = (spmc_ring_t*) arg;
    int local_count = 0;
    unsigned int local_index;
    
    printf("Consumer thread started\n");
    
    while (1) {
        if(spmc_dequeue(ring, &local_index)) {
            printf("local index: %d\n", (int) local_index);
            test_arr[local_index] = 1;
            local_count++;
        } else {
            break;
        }
    }
    
    printf("Consumer thread finished, dequeued %d items\n", local_count);
    return NULL;
}

int main() {
    spmc_ring_t ring;
    uint32_t initial_indices[INIT_SIZE];
    pthread_t threads[NUM_THREADS];
    for(int i = 0; i < INIT_SIZE; i++) {
        initial_indices[i] = i;
    }
    assert(CAPACITY > INIT_SIZE);
    bool ret = spmc_ring_init(&ring, CAPACITY, &initial_indices[0], INIT_SIZE) ;
    if(!ret) {
        assert(0);
    }

    // Create consumer threads
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_create(&threads[i], NULL, consumer_thread, &ring);
    }

    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_join(threads[i], NULL);
    }

    for(int i = 0; i < INIT_SIZE; i++) {
        if(test_arr[i] == 0) { // bug if not all value has been set
            assert(0); 
        }
    }

    printf("SUCCESS\n");
}