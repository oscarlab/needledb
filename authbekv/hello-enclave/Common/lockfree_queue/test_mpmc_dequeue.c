#include "mpmc.h"
#include <pthread.h>

#define INIT_SIZE 128
#define NUM_THREADS 4

static int test_arr[INIT_SIZE * NUM_THREADS];

void* consumer_thread(void* arg) {
    mpmc_queue_t* queue = (mpmc_queue_t*) arg;
    int local_count = 0;
    unsigned int local_index;
    
    printf("Consumer thread started\n");
    
    while (1) {
        if(mpmc_dequeue(queue, 0, &local_index)) {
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
    pthread_t threads[NUM_THREADS];

    mpmc_queue_t* queue = mpmc_queue_create(NUM_THREADS, NUM_THREADS * INIT_SIZE, false);
    if(!queue) {
        assert(0);
    }

    // Create consumer threads
    for (int i = 0; i < NUM_THREADS; i++) {
        pthread_create(&threads[i], NULL, consumer_thread, queue);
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