#include "mpmc.h"
#include <pthread.h>
#include <unistd.h>

#define CAPACITY 4096
#define NUM_CONSUMER_THREADS 8
#define NUM_PRODUCER_THREADS 4

typedef struct {
    mpmc_queue_t* queue;
    int           id;
} producer_arg;

void* consumer_thread(void* arg) {
    mpmc_queue_t* queue = (mpmc_queue_t* ) arg;
    int local_count = 0;
    unsigned int local_index;
    
    printf("Consumer thread started\n");
    
    while (true) {
        if(mpmc_dequeue(queue, 0, &local_index)) {
            printf("dequeued %d\n", (int)local_index);
        } else {
            printf("no elements!\n");
        }
    }
    
    printf("Consumer thread finished, dequeued %d items\n", local_count);
    return NULL;
}

void* producer_thread(void* arg) {
    producer_arg* producer_arguments = (producer_arg*) arg;
    mpmc_queue_t* queue = producer_arguments->queue;
    int id = producer_arguments->id;
    
    printf("Producer thread started\n");

    uint32_t index;
    int start = 0;
    while(true) {
        mpmc_enqueue(queue, id, id + NUM_PRODUCER_THREADS * start);
        printf("enqueued %d\n", id + NUM_PRODUCER_THREADS * start);
        start++;
    }

    
    return NULL;
}

int main() {
    pthread_t consumer_threads[NUM_CONSUMER_THREADS];
    pthread_t producer_threads[NUM_PRODUCER_THREADS];
    producer_arg producer_args[NUM_PRODUCER_THREADS];
    mpmc_queue_t* queue = mpmc_queue_create(NUM_PRODUCER_THREADS, CAPACITY, false);
    if(!queue) {
        assert(0);
    }

    // Create threads
    for (int i = 0; i < NUM_CONSUMER_THREADS; i++) {
        pthread_create(&consumer_threads[i], NULL, consumer_thread, queue);
    }

    for (int i = 0; i < NUM_PRODUCER_THREADS; i++) {
        producer_args[i].id = i;
        producer_args[i].queue = queue;
        pthread_create(&producer_threads[i], NULL, producer_thread, &producer_args[i]);
    }

    for (int i = 0; i < NUM_PRODUCER_THREADS; i++) {
        pthread_join(producer_threads[i], NULL);
    }

    for (int i = 0; i < NUM_CONSUMER_THREADS; i++) {
        pthread_join(consumer_threads[i], NULL);
    }
}