#include <time.h>
#include <stdint.h>
#include "timer_dev.h"

#include "Enclave_t.h"

volatile uint64_t  internal_counter = 0;

extern struct timer_dev *timer;
/*
 * Get the value of our internal counter to track time monotonically. Time is
 * measured outside the enclave and updates a shared memory structure. We check
 * our own internal shadow value against the external value and return a new
 * nano value that is guaranteed to grow monotonically.
 *
 * Because the external timer is only periodically updated (every 5ms as of the
 * * time this was written) multiple calls to `enclave_nanos` will result in the
 * * external nanos count ending up behind the internal view. For example:
 *
 * | Point in time | External | Internal | Result |
 * | ------------- | -------- | -------- | ------ |
 * | A             | 10       | 0        | 10     |
 * | B             | 10       | 10       | 11     |
 * | C             | 10       | 11       | 12     |
 * | D             | 15       | 12       | 15     |
 *
 */

uint64_t enclave_nanos()
{
    uint64_t e = timer->nanos;
    uint64_t i = internal_counter;
    if (e > i)
    {
        if (__atomic_compare_exchange_n(&internal_counter, &i, e, 0, 0, 0))
            return e;
        else
            return i;
    }
    else
    {
        return __atomic_fetch_add(&internal_counter, 1, __ATOMIC_SEQ_CST);
    }
}

uint64_t sgx_host_nanos() {
   uint64_t ts;
   ocall_host_nanos(&ts);
   return ts;
}
