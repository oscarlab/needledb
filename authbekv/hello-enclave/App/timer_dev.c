#include <errno.h>
#include <sched.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>
#include "platform.h"
#include "timer_dev.h"

#define NSEC_PER_SEC 1000000000
#define TSC_CALIBRATION_RUNS 5
#define TSC_CALIBRATION_NS   250000000L

uint64_t counter_start_offset;

#ifdef NEEDLEDB_MEASUREMENT
static inline uint64_t
tsc_begin(void)
{
    uint32_t lo;
    uint32_t hi;

    __asm__ __volatile__("lfence\n\t"
                         "rdtsc\n\t"
                         : "=a"(lo), "=d"(hi)
                         :
                         : "memory");
    return ((uint64_t)hi << 32) | lo;
}

static inline uint64_t
tsc_end(void)
{
    uint32_t lo;
    uint32_t hi;
    uint32_t aux;

    __asm__ __volatile__("rdtscp\n\t"
                         "lfence\n\t"
                         : "=a"(lo), "=d"(hi), "=c"(aux)
                         :
                         : "memory");
    return ((uint64_t)hi << 32) | lo;
}

static uint64_t
timespec_diff_ns(const struct timespec *start, const struct timespec *end)
{
    int64_t sec = end->tv_sec - start->tv_sec;
    int64_t nsec = end->tv_nsec - start->tv_nsec;

    if (nsec < 0) {
        sec--;
        nsec += NSEC_PER_SEC;
    }
    return (uint64_t)sec * NSEC_PER_SEC + (uint64_t)nsec;
}

static uint64_t
calibrate_tsc_once(void)
{
    const struct timespec delay = {.tv_sec = 0,
                                   .tv_nsec = TSC_CALIBRATION_NS};
    struct timespec start;
    struct timespec end;

    clock_gettime(CLOCK_MONOTONIC_RAW, &start);
    uint64_t start_cycles = tsc_begin();
    nanosleep(&delay, NULL);
    uint64_t end_cycles = tsc_end();
    clock_gettime(CLOCK_MONOTONIC_RAW, &end);

    uint64_t elapsed_ns = timespec_diff_ns(&start, &end);
    if (elapsed_ns == 0 || end_cycles <= start_cycles) {
        return 0;
    }
    return (uint64_t)(((unsigned __int128)(end_cycles - start_cycles)
                       * NSEC_PER_SEC)
                      / elapsed_ns);
}

static uint64_t
calibrate_tsc_hz(void)
{
    uint64_t samples[TSC_CALIBRATION_RUNS];
    cpu_set_t original_set;
    cpu_set_t calibration_set;
    bool restore_affinity = sched_getaffinity(0, sizeof(original_set),
                                               &original_set) == 0;

    if (restore_affinity) {
        int cpu = -1;
        for (int candidate = 0; candidate < CPU_SETSIZE; candidate++) {
            if (CPU_ISSET(candidate, &original_set)) {
                cpu = candidate;
                break;
            }
        }
        if (cpu >= 0) {
            CPU_ZERO(&calibration_set);
            CPU_SET(cpu, &calibration_set);
            if (sched_setaffinity(0, sizeof(calibration_set),
                                  &calibration_set) != 0) {
                restore_affinity = FALSE;
            }
        }
    }

    for (int i = 0; i < TSC_CALIBRATION_RUNS; i++) {
        samples[i] = calibrate_tsc_once();
    }

    if (restore_affinity) {
        (void)sched_setaffinity(0, sizeof(original_set), &original_set);
    }

    for (int i = 1; i < TSC_CALIBRATION_RUNS; i++) {
        uint64_t value = samples[i];
        int j = i;
        while (j > 0 && samples[j - 1] > value) {
            samples[j] = samples[j - 1];
            j--;
        }
        samples[j] = value;
    }
    return samples[TSC_CALIBRATION_RUNS / 2];
}
#endif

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
#ifdef NEEDLEDB_MEASUREMENT
    timer_dev_mem->tsc_hz = calibrate_tsc_hz();
    platform_default_log("NEEDLEDB measurement: calibrated_tsc_hz=%lu\n",
                         timer_dev_mem->tsc_hz);
#else
    timer_dev_mem->tsc_hz = 0;
#endif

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

