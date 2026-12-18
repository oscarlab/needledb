// Copyright 2018-2021 VMware, Inc.
// SPDX-License-Identifier: Apache-2.0

#ifndef PLATFORM_LINUX_INLINE_H
#define PLATFORM_LINUX_INLINE_H

#define XXH_INLINE_ALL
#include "xxhash.h"
#include "needledb_measurement.h"

extern int sgx_printf(const char* fmt, ...);
extern void sgx_printf_hex(const char* buf, int len);
extern void sgx_platform_get_real_time(uint64 *ts);
extern uint64 enclave_nanos();

#include <string.h> // for memcpy, strerror

static inline size_t
platform_strnlen(const char *s, size_t maxlen)
{
   return strnlen(s, maxlen);
}

static inline uint32 platform_hash32(const void *input, size_t length, unsigned int seed) {
   uint32 ret = XXH32(input, length, seed);
   return ret;
}

#define platform_checksum32  XXH32
#define platform_checksum64  XXH64
#define platform_checksum128 XXH128

//#define platform_hash32      XXH32
#define platform_hash64      XXH64
#define platform_hash128     XXH128

static inline bool
platform_checksum_is_equal(checksum128 left,
                           checksum128 right)
{
   return XXH128_isEqual(left, right);
}

static inline void
platform_free_from_heap(platform_heap_id UNUSED_PARAM(heap_id),
                        void *ptr)
{
   needledb_measurement_heap_free(ptr);
   free(ptr);
}

static inline timestamp
platform_get_timestamp(void)
{
   return enclave_nanos();
}

static inline timestamp
platform_timestamp_elapsed(timestamp tv)
{
   return enclave_nanos() - tv;
}
static inline timestamp
platform_timestamp_diff(timestamp start,
                        timestamp end)
{
   return end - start;
}

static inline timestamp
platform_get_real_time(void)
{
   return enclave_nanos();
}

static inline void
platform_pause()
{
   __builtin_ia32_pause();
}

static inline void
platform_sleep(uint64 ns)
{
   for (uint64 i = 0; i < ns / 5 + 1; i++) {
      platform_pause();
   }
}

extern void authbekv_sleep(int sec);

static inline void
platform_sleep_host(uint64 sec)
{
   authbekv_sleep(sec);
}

static inline platform_status
platform_mutex_lock(platform_mutex *mu)
{
   int ret;

   ret = pthread_mutex_lock(mu);

   return CONST_STATUS(ret);
}

static inline platform_status
platform_mutex_unlock(platform_mutex *mu)
{
   int ret;

   ret = pthread_mutex_unlock(mu);

   return CONST_STATUS(ret);
}

static inline platform_status
platform_spin_lock(platform_spinlock *lock)
{
   int ret;

   ret = sgx_spin_lock(lock);

   return CONST_STATUS(ret);
}

static inline platform_status
platform_spin_unlock(platform_spinlock *lock)
{
   int ret;

   ret = sgx_spin_unlock(lock);

   return CONST_STATUS(ret);
}

static inline threadid
platform_get_tid()
{
   extern __thread threadid xxxtid;
   return xxxtid;
}

static inline void
platform_set_request(void *request_ptr)
{
   extern __thread void *request;
   request = request_ptr;
}

static inline void*
platform_get_request()
{
   extern __thread void *request;
   return request;
}

static inline void
platform_set_tid(threadid t)
{
   extern __thread threadid xxxtid;
   xxxtid = t;
}

/*
   * We have two SplinterDB instances - one trusted and one untrusted.
   * The trusted instance is used for all operations that are done in the enclave,
   * while the untrusted instance is used only for clockcache.
   * We need one logical thread ID for each instance.
   * Since the enclave have access to both instances, it needs to keep two thread IDs.
   * The untrusted thread ID here is the same as the thread ID used when enclave thread ocalls out. 
 */
static inline threadid
platform_get_tid_untrusted()
{
   extern __thread threadid untrusted_tid;
   return untrusted_tid;
}

static inline void
platform_set_tid_untrusted(threadid t)
{
   extern __thread threadid untrusted_tid;
   untrusted_tid = t;
}

static inline threadid
platform_get_async_id()
{
   extern __thread uint64 async_id;
   return async_id;
}

static inline void
platform_set_async_id(uint64 t)
{
   extern __thread threadid  async_id;
   async_id = t;
}

static inline void
platform_yield()
{}

// platform predicates
static inline bool
STATUS_IS_EQ(const platform_status s1,
             const platform_status s2)
{
   return s1.r == s2.r;
}

#define PLATFORM_DEFAULT_LOG_HANDLE NULL
#define PLATFORM_ERR_LOG_HANDLE NULL
#define PLATFORM_CR "\r"


static inline platform_status
platform_open_log_stream(platform_stream_handle *stream)
{
   return STATUS_OK;
}
/*
static inline void
platform_flush_log_stream(platform_stream_handle *stream)
{
   fflush(stream->stream);
}
*/
static inline void
platform_close_log_stream(platform_stream_handle *stream,
                          platform_log_handle    *log_handle)
{
}

static inline platform_log_handle *
platform_log_stream_to_log_handle(platform_stream_handle *stream)
{
   return NULL;
}


#ifdef SGX_MEMTABLE_DEBUG
#define platform_print_hex     sgx_printf_hex

#define platform_log(log_handle, ...)           \
   do {                                         \
     sgx_printf(__VA_ARGS__);                    \
   } while (0)


#define platform_log_stream(stream, ...)                                       \
   do {                                                                        \
      platform_log_handle *log_handle =                                        \
         platform_log_stream_to_log_handle(stream);                            \
      platform_log(log_handle, __VA_ARGS__);                                   \
   } while (0)

#define platform_throttled_log sgx_printf

#define platform_default_log(...)   \
   do {                             \
     sgx_printf(__VA_ARGS__);        \
   } while (0)

#define platform_error_log     sgx_printf

#else /* SGX_MEMTABLE_DEBUG */
#define platform_print_hex(buf, len)        	\
   do {                                         \
   } while (0)

#define platform_log(sec, ...)        	        \
   do {                                         \
   } while (0)

#define platform_log_stream(...)                \
   do {                                         \
   } while (0)

#define platform_throttled_log(sec, ...)        \
   do {                                         \
   } while (0)

#define platform_default_log(...)               \
   do {                                         \
   } while (0)

#define platform_error_log(...)                 \
   do {                                         \
   } while (0)
#endif /* SGX_MEMTABLE_DEBUG */

#define platform_throttled_error_log(sec, ...)  \
   do {                                         \
      platform_error_log(__VA_ARGS__);          \
   } while (0)

static inline platform_heap_id
platform_get_heap_id(void)
{
   // void* NULL since we don't actually need a heap id
   return NULL;
}
static inline platform_module_id
platform_get_module_id()
{
   // void* NULL since we don't actually need a module id
   return NULL;
}

/* This is for sgx code */
static inline void *
platform_aligned_malloc(const platform_heap_id UNUSED_PARAM(heap_id),
                        const size_t alignment, // IN
                        const size_t size)      // IN
{
   // Requirement for aligned_alloc
   platform_assert(IS_POWER_OF_2(alignment));

   /*
    * aligned_alloc requires size to be a multiple of alignment
    * round up to nearest multiple of alignment
    *
    * Note that since this is inlined, the compiler will turn the constant
    * (power of 2) alignment mod operations into bitwise &
    */
   const size_t padding = (alignment - (size % alignment)) % alignment;
   void *ptr = memalign(alignment, size + padding);
   needledb_measurement_heap_alloc(ptr, size + padding);
   return ptr;
}

static inline bool
STATUS_IS_NE(const platform_status s1,
             const platform_status s2)
{
   return s1.r != s2.r;
}

static inline const char *
platform_status_to_string(const platform_status status)
{
   return strerror(status.r);
}

static inline void *
platform_realloc(const platform_heap_id UNUSED_PARAM(heap_id),
                 void                  *ptr, // IN
                 const size_t           size)          // IN
{
   /* FIXME: alignment? */
   return realloc(ptr, size);
}

static inline platform_status
platform_condvar_lock(platform_condvar *cv)
{
   int status;

   status = pthread_mutex_lock(&cv->lock);
   return CONST_STATUS(status);
}

static inline platform_status
platform_condvar_unlock(platform_condvar *cv)
{
   int status;

   status = pthread_mutex_unlock(&cv->lock);
   return CONST_STATUS(status);
}

static inline void
platform_condvar_destroy(platform_condvar *cv)
{
   pthread_mutex_destroy(&cv->lock);
   pthread_cond_destroy(&cv->cond);
}

static inline void
platform_histo_insert(platform_histo_handle histo, int64 datum)
{
   int lo = 0, hi = histo->num_buckets - 1;

   while (hi > lo) {
      int mid = lo + (hi - lo) / 2;

      if (datum > histo->bucket_limits[mid]) {
         lo = mid + 1;
      } else {
         hi = mid - 1;
      }
   }
   platform_assert(lo < histo->num_buckets);
   histo->count[lo]++;
   if (histo->num == 0) {
      histo->min = histo->max = datum;
   } else {
      histo->max = MAX(histo->max, datum);
      histo->min = MIN(histo->min, datum);
   }
   histo->total += datum;
   histo->num++;
}

static inline void
platform_histo_merge_in(platform_histo_handle dest_histo,
                        platform_histo_handle src_histo)
{
   uint32 i;
   if (src_histo->num == 0) {
      return;
   }

   platform_assert(dest_histo->num_buckets == src_histo->num_buckets);
   for (i = 0; i < dest_histo->num_buckets - 1; i++) {
      platform_assert(dest_histo->bucket_limits[i]
                      == src_histo->bucket_limits[i]);
   }
   if (src_histo->min < dest_histo->min || dest_histo->num == 0) {
      dest_histo->min = src_histo->min;
   }
   if (src_histo->max > dest_histo->max || dest_histo->num == 0) {
      dest_histo->max = src_histo->max;
   }
   dest_histo->total += src_histo->total;
   dest_histo->num += src_histo->num;

   for (i = 0; i < dest_histo->num_buckets; i++) {
      dest_histo->count[i] += src_histo->count[i];
   }
}


#define platform_thread_cleanup_push(...)                                      \
   do {                                                                        \
      platform_default_log("platform_thread_cleanup_push not supported\n");    \
      assert(0);                                                               \
   } while(0)

#define platform_thread_cleanup_pop(...)                                      \
   do {                                                                       \
      platform_default_log("platform_thread_cleanup_pop not supported\n");    \
      assert(0);                                                              \
   } while(0)


#endif
