// Copyright 2018-2021 VMware, Inc.
// SPDX-License-Identifier: Apache-2.0

#include "platform.h"

__thread threadid xxxtid;
__thread threadid untrusted_tid;
__thread void *request = NULL;
__thread uint64   async_id = 0;


bool platform_use_hugetlb = FALSE;
bool platform_use_mlock = FALSE;

extern void
qsort_r(void *aa, size_t n, size_t es, int (*cmp)(const void *, const void *, void *), void *arg);

// By default, platform_default_log() messages go to stdout, and
// platform_error_log() messages go to stderr. These can be changed to module-
// or test-specific log files, by overriding these settings.
platform_log_handle *Platform_default_log_handle = NULL;
platform_log_handle *Platform_error_log_handle   = NULL;


platform_status
platform_heap_create(platform_module_id UNUSED_PARAM(module_id),
                     uint32 max,
                     platform_heap_handle *heap_handle,
                     platform_heap_id *heap_id)
{
   *heap_handle = NULL;
   *heap_id = NULL;
   return STATUS_OK;
}

void
platform_heap_destroy(platform_heap_handle UNUSED_PARAM(*heap_handle)) {}

buffer_handle *
platform_buffer_create(size_t length,
                       platform_heap_handle UNUSED_PARAM(heap_handle),
                       platform_module_id UNUSED_PARAM(module_id))
{
   buffer_handle *bh = TYPED_MALLOC(platform_get_heap_id(), bh);

   if (bh != NULL) {
      const size_t alignment = 4096;
      const size_t padding = (alignment - (length % alignment)) % alignment;
      bh->addr = memalign(alignment, length + padding);

      if (bh->addr == NULL) {
         platform_error_log("memalign (%lu) failed with error: %s\n", length,
                            strerror(errno));
         goto error;
      }
      memset(bh->addr, 0, length + padding);
   }

   bh->length = length;
   return bh;

error:
   platform_free(platform_get_heap_id(), bh);
   bh = NULL;
   return bh;
}

/*
 * platform_buffer_init() - Initialize an input buffer_handle, bh.
 *
 * Certain modules, e.g. the buffer cache, need a very large buffer which
 * may not be serviceable by the heap. Create the requested buffer using
 * mmap() and initialize the input 'bh' to track this memory allocation.
 */
platform_status
platform_buffer_init(buffer_handle *bh, size_t length)
{
   platform_status rc = STATUS_NO_MEMORY;

#ifndef SGX_CODE
   int prot  = PROT_READ | PROT_WRITE;
   int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
   if (platform_use_hugetlb) {
      flags |= MAP_HUGETLB;
   }

   bh->addr = mmap(NULL, length, prot, flags, -1, 0);
   if (bh->addr == MAP_FAILED) {
      platform_error_log(
         "mmap (%lu bytes) failed with error: %s\n", length, strerror(errno));
      goto error;
   }

   if (platform_use_mlock) {
      int mlock_rv = mlock(bh->addr, length);
      if (mlock_rv != 0) {
         platform_error_log("mlock (%lu bytes) failed with error: %s\n",
                            length,
                            strerror(errno));
         munmap(bh->addr, length);
         rc = CONST_STATUS(errno);
         goto error;
      }
   }
#else
   char *bytes = TYPED_ARRAY_MALLOC(platform_get_heap_id(), bytes, length);
   if (!bytes) {
      goto error;
   }
   bh->addr = bytes;
#endif
   bh->length = length;
   return STATUS_OK;

error:
   // Reset, in case mmap() or mlock() failed.
   bh->addr = NULL;
   return rc;
}

/*
 * platform_buffer_deinit() - Deinit the buffer handle, which involves
 * unmapping the memory for the large buffer created using mmap().
 * This is expected to be called on a 'bh' that has been successfully
 * initialized, thru a prior platform_buffer_init() call.
 */
platform_status
platform_buffer_deinit(buffer_handle *bh)
{
#ifndef SGX_CODE
   int ret;
   ret = munmap(bh->addr, bh->length);
   if (ret) {
      return CONST_STATUS(errno);
   }
#else
   platform_free(platform_get_heap_id(), bh->addr);
#endif
   bh->addr   = NULL;
   bh->length = 0;
   return STATUS_OK;
}

void *
platform_buffer_getaddr(const buffer_handle *bh)
{
   return bh->addr;
}

platform_status
platform_buffer_destroy(buffer_handle *bh)
{
   platform_status rv = platform_buffer_deinit(bh);
   free(bh);

   return rv;
}

platform_status
platform_thread_create(platform_thread       *thread,
                       bool                   detached,
                       platform_thread_worker worker,
                       void                  *arg,
                       platform_heap_id       UNUSED_PARAM(heap_id))
{
   int ret;

   platform_assert(detached == FALSE);
   if (detached) {
#if 0
      pthread_attr_t attr;
      pthread_attr_init(&attr);
      size_t stacksize = 16UL * 1024UL;
      pthread_attr_setstacksize(&attr, stacksize);
      pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
      ret = pthread_create(thread, &attr, (void *(*)(void *))worker, arg);
      pthread_attr_destroy(&attr);
#endif
   } else {
      ret = pthread_create(thread, NULL,  (void *(*)(void *))worker, arg);
      platform_default_log("%s ret=%d\n", __func__,  ret);
      if (ret == 0) return STATUS_OK;
   }

  return CONST_STATUS(ret);
}

platform_status
platform_thread_join(platform_thread thread)
{
   int ret;
   void *retval;
   platform_default_log("%s is started\n", __func__);
   ret = pthread_join(thread, &retval);
   platform_default_log("%s is done\n", __func__);
   return CONST_STATUS(ret);
}

platform_status
platform_mutex_init(platform_mutex *mu,
                    platform_module_id UNUSED_PARAM(module_id),
                    platform_heap_id UNUSED_PARAM(heap_id))
{
   int ret;

   ret = pthread_mutex_init(mu, NULL);

   return CONST_STATUS(ret);
}

platform_status
platform_mutex_destroy(platform_mutex *mu)
{
   int ret;

   ret = pthread_mutex_destroy(mu);

   return CONST_STATUS(ret);
}

platform_status
platform_spinlock_init(platform_spinlock *lock,
                       platform_module_id UNUSED_PARAM(module_id),
                       platform_heap_id   UNUSED_PARAM(heap_id))
{

   *lock = SGX_SPINLOCK_INITIALIZER;
   return CONST_STATUS(0);
}

platform_status
platform_spinlock_destroy(platform_spinlock *lock)
{
   return CONST_STATUS(0);
}

char *
platform_strtok_r(char *str, const char *delim, platform_strtok_ctx *ctx)
{
   return strtok_r(str, delim, &ctx->token_str);
}

void
platform_sort_slow(void *base,
                   size_t nmemb,
                   size_t size,
                   platform_sort_cmpfn cmpfn,
                   void *cmparg,
                   void *temp)
{
   //int nested_cmp(const void *a, const void *b) {
   //   return cmpfn(a, b, cmparg);
   //}
   //return qsort(base, nmemb, size, nested_cmp);
   return qsort_r(base, nmemb, size, cmpfn, cmparg);
}


platform_status
platform_condvar_init(platform_condvar *cv, platform_heap_id heap_id)
{
   platform_status status;

   status = platform_mutex_init(&cv->lock, platform_get_module_id(), heap_id);
   if (!SUCCESS(status)) {
      return status;
   }

   status.r = pthread_cond_init(&cv->cond, NULL);
   if (!SUCCESS(status)) {
      platform_mutex_destroy(&cv->lock);
   }

   return status;
}

platform_status
platform_condvar_wait(platform_condvar *cv)
{
   int status;

   status = pthread_cond_wait(&cv->cond, &cv->lock);
   return CONST_STATUS(status);
}

platform_status
platform_condvar_signal(platform_condvar *cv)
{
   int status;

   status = pthread_cond_signal(&cv->cond);
   return CONST_STATUS(status);
}

platform_status
platform_condvar_broadcast(platform_condvar *cv)
{
   int status;

   status = pthread_cond_broadcast(&cv->cond);
   return CONST_STATUS(status);
}

/*
 * platform_assert_false() -
 *
 * Platform-specific assert implementation, with support to print an optional
 * message and arguments involved in the assertion failure. The caller-macro
 * ensures that this function will only be called when the 'exprval' is FALSE;
 * i.e. the assertion is failing.
 */
__attribute__((noreturn)) void
platform_assert_false(const char *filename,
                      int         linenumber,
                      const char *functionname,
                      const char *expr,
                      const char *message,
                      ...)
{
   va_list varargs;
   va_start(varargs, message);

   // Run-time assertion messages go to stderr.
   platform_assert_msg(Platform_error_log_handle,
                       filename,
                       linenumber,
                       functionname,
                       expr,
                       message,
                       varargs);
   va_end(varargs);
   platform_error_log("\n");

   abort();
}

/*
 * Lower-level function to generate the assertion message, alone.
 */
void
platform_assert_msg(platform_log_handle *log_handle,
                    const char          *filename,
                    int                  linenumber,
                    const char          *functionname,
                    const char          *expr,
                    const char          *message,
                    va_list              varargs)
{
   static char assert_msg_fmt[] = "Assertion failed at %s:%d:%s(): \"%s\". ";
   platform_log(
      log_handle, assert_msg_fmt, filename, linenumber, functionname, expr);
   //vfprintf(log_handle, message, varargs);
}

void
platform_histo_destroy(platform_heap_id heap_id, platform_histo_handle histo)
{
   platform_assert(histo);
   platform_free(heap_id, histo);
}

void
platform_histo_print(platform_histo_handle histo,
                     const char           *name,
                     platform_log_handle  *log_handle)
{
   if (histo->num == 0) {
      return;
   }

   platform_log(log_handle, "%s\n", name);
   platform_log(log_handle, "min: %ld\n", histo->min);
   platform_log(log_handle, "max: %ld\n", histo->max);
   platform_log(log_handle,
                "mean: %ld\n",
                histo->num == 0 ? 0 : histo->total / histo->num);
   platform_log(log_handle, "count: %ld\n", histo->num);
   for (uint32 i = 0; i < histo->num_buckets; i++) {
      if (i == histo->num_buckets - 1) {
         platform_log(log_handle,
                      "%-12ld  > %12ld\n",
                      histo->count[i],
                      histo->bucket_limits[i - 1]);
      } else {
         platform_log(log_handle,
                      "%-12ld <= %12ld\n",
                      histo->count[i],
                      histo->bucket_limits[i]);
      }
   }
   platform_log(log_handle, "\n");
}


platform_status
platform_histo_create(platform_heap_id       heap_id,
                      uint32                 num_buckets,
                      const int64 *const     bucket_limits,
                      platform_histo_handle *histo)
{
   platform_histo_handle hh;
   hh = TYPED_MALLOC_MANUAL(
      heap_id, hh, sizeof(hh) + num_buckets * sizeof(hh->count[0]));
   if (!hh) {
      return STATUS_NO_MEMORY;
   }
   hh->num_buckets   = num_buckets;
   hh->bucket_limits = bucket_limits;
   hh->total         = 0;
   hh->min           = INT64_MAX;
   hh->max           = INT64_MIN;
   hh->num           = 0;
   memset(hh->count, 0, hh->num_buckets * sizeof(hh->count[0]));

   *histo = hh;
   return STATUS_OK;
}
