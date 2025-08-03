#include "mpmc.h"
#include <pthread.h>
#include <unistd.h>

#define INIT_SIZE 128
#define CAPACITY 512
#define NUM_CONSUMER_THREADS 2
#define NUM_PRODUCER_THREADS 1


static int proceed = 1;
static int test_arr[INIT_SIZE];

void* consumer_thread(void* arg) {
    spmc_ring_t* ring = (spmc_ring_t*) arg;
    int local_count = 0;
    unsigned int local_index;
    
    printf("Consumer thread started\n");
    
    while (proceed) {
        if(spmc_dequeue(ring, &local_index)) {
            printf("dequeued: %d\n", (int)local_index);
            local_count++;
        } else {
            printf("no elements!\n");
        }
        usleep(1000);
    }
    
    printf("Consumer thread finished, dequeued %d items\n", local_count);
    return NULL;
}

void* producer_thread(void* arg) {
    spmc_ring_t* ring = (spmc_ring_t*) arg;
    int local_count = 0;
    unsigned int local_index;
    
    printf("Producer thread started\n");
    
    for(int i = INIT_SIZE; i < 500; i++) {
        spmc_enqueue(ring, i);
        printf("enqueued: %d\n", i);
        usleep(1000);
    }

    
    printf("Producer thread finished, enqueued %d items\n", local_count);
    proceed = 0;
    return NULL;
}

int main() {
    spmc_ring_t ring;
    uint32_t initial_indices[INIT_SIZE];
    pthread_t consumer_threads[NUM_CONSUMER_THREADS];
    pthread_t producer_threads[NUM_PRODUCER_THREADS];
    for(int i = 0; i < INIT_SIZE; i++) {
        initial_indices[i] = i;
    }
    assert(CAPACITY > INIT_SIZE);
    bool ret = spmc_ring_init(&ring, CAPACITY, &initial_indices[0], INIT_SIZE) ;
    if(!ret) {
        assert(0);
    }

    // Create threads
    for (int i = 0; i < NUM_CONSUMER_THREADS; i++) {
        pthread_create(&consumer_threads[i], NULL, consumer_thread, &ring);
    }

    for (int i = 0; i < NUM_PRODUCER_THREADS; i++) {
        pthread_create(&producer_threads[i], NULL, producer_thread, &ring);
    }

    for (int i = 0; i < NUM_PRODUCER_THREADS; i++) {
        pthread_join(producer_threads[i], NULL);
    }

    for (int i = 0; i < NUM_CONSUMER_THREADS; i++) {
        pthread_join(consumer_threads[i], NULL);
    }
}