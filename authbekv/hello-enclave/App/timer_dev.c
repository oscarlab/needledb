#include <errno.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>
#include "platform.h"
#include "timer_dev.h"

#define NSEC_PER_SEC 1000000000

uint64_t counter_start_offset;

uint64_t host_nanos()
{
    struct timespec m;
    clock_gettime(CLOCK_MONOTONIC, &m);

    return (uint64_t)((m.tv_sec * NSEC_PER_SEC) + m.tv_nsec);
}

/*
 * Initializes our monotonic time generator's shared memory data structure
 */
int timerdev_init(struct timer_dev** timer)
{
    struct timer_dev* timer_dev_mem =
        (struct timer_dev*)malloc(sizeof(struct timer_dev));

    if (timer_dev_mem == NULL)
    {
        platform_default_log("Timer device shared memory alloc failed\n");
        return -1;
    }

    /* initialize to current monotonic time */
    counter_start_offset = host_nanos();

    /* Set up shared structure */
    timer_dev_mem->version = 0;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    timer_dev_mem->nanos = 0;
    timer_dev_mem->init_walltime_sec = ts.tv_sec;
    timer_dev_mem->init_walltime_nsec = ts.tv_nsec;

    *timer = timer_dev_mem;

    return 0;
}

int timerdev_deinit(struct timer_dev** timer)
{
    if (*timer == NULL)
    {
        platform_default_log("Timer device deinit failed\n");
        return -1;
    }

    free(*timer);
    return 0;
}

/*
 * Task run by an indepedent pthread to update a shared data structure with
 * a monontonically increasing counter of time advancing outside of the enclave.
 * The shared data structure is used in enclave_timer.c to provide a time source
 * for a monotonic timer.
 */
void* timerdev_task(struct timer_dev* timer_dev_mem)
{
    struct timespec ts;
    ts.tv_sec = 0;
    platform_default_log("%s: timer_dev_mem=%p\n", __func__, timer_dev_mem);
    // TODO: make configurable
    ts.tv_nsec = 10;

    for (;;)
    {
        clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, NULL);

        timer_dev_mem->nanos = host_nanos() - counter_start_offset;
    }
}

