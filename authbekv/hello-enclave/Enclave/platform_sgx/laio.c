// Copyright 2018-2021 VMware, Inc.
// SPDX-License-Identifier: Apache-2.0

/*
 * laio_io.h --
 *
 *     This file contains the inplementation for a libaio wrapper.
 */

#define POISON_FROM_PLATFORM_IMPLEMENTATION
#include "platform.h"

#include "laio.h"
#include "needledb_measurement.h"
#include "clockcache.h"
#include "rc_allocator.h"
#include "task.h"
#include <sys/types.h>
#include <unistd.h>
#include <errno.h>


#if 0
extern unsigned long authbekv_laio_get_iovec(uint64 req_ptr, uint64 *count);
extern unsigned long authbekv_laio_get_metadata(uint64 req_ptr);

extern int authbekv_fs_io_destroy(unsigned long ctx_ptr,
                                  unsigned long req_ptr,
                                  unsigned long req_hand_ptr);

extern int authbekv_fs_io_setup(unsigned long *clock_cache_ptr,
                                unsigned long *ioh_ptr,
                                int *fd);
#endif
extern int authbekv_get_untrusted_ptr(
   unsigned long *untrusted_cc,
   unsigned long *untrusted_al,
   unsigned long *untrusted_ts,
   unsigned long *untrusted_async_write_params_per_thread);

#define LAIO_HAND_BATCH_SIZE 32

platform_status laio_read          (io_handle *ioh, void *buf, uint64 bytes, uint64 addr);
platform_status laio_write         (io_handle *ioh, void *buf, uint64 bytes, uint64 addr);
io_async_req *  laio_get_async_req (io_handle *ioh, bool blocking);
struct iovec *  laio_get_iovec     (io_handle *ioh, io_async_req *req);
void *          laio_get_metadata  (io_handle *ioh, io_async_req *req);
platform_status laio_read_async    (io_handle *ioh, io_async_req *req, io_callback_fn callback, uint64 count, uint64 addr);
platform_status laio_write_async   (io_handle *ioh, io_async_req *req, io_callback_fn callback, uint64 count, uint64 addr);
void            laio_cleanup       (io_handle *ioh, uint64 count);
void            laio_cleanup_all   (io_handle *ioh);

io_async_req * laio_get_kth_req   (laio_handle *io, uint64 k);

static io_ops laio_ops = {
   .read          = laio_read,
   .write         = laio_write,
   .get_iovec     = laio_get_iovec,
   .get_async_req = laio_get_async_req,
   .get_metadata  = laio_get_metadata,
   .read_async    = laio_read_async,
   .write_async   = laio_write_async,
   .cleanup       = laio_cleanup,
   .cleanup_all   = laio_cleanup_all,
};

#ifdef SGX1_OPTIMIZED
static clockcache   *untrusted_cc;
#endif // SGX1_OPTIMIZED
static rc_allocator *untrusted_al;
static task_system  *untrusted_ts;

platform_status
io_handle_init(laio_handle          *io,
               io_config            *cfg,
               platform_heap_handle  hh,
               platform_heap_id      hid)
{
   int status;
   uint64 req_size;
   uint64 total_req_size;
   uint64 i, j;
   io_async_req *req;

   platform_assert(cfg->async_queue_size % LAIO_HAND_BATCH_SIZE == 0);
   memset(io, 0, sizeof(*io));
   io->super.ops = &laio_ops;
   io->cfg = cfg;
   io->heap_id = hid;

   req_size = sizeof(io_async_req) + cfg->async_max_pages * sizeof(struct iovec);
   total_req_size = req_size * cfg->async_queue_size;
   io->req = TYPED_ZALLOC_MANUAL(io->heap_id, io->req, total_req_size);
   platform_assert(io->req);
   for (i = 0; i < cfg->async_queue_size; i++) {
      req = laio_get_kth_req(io, i);
      req->number = i;
      req->busy = FALSE;
      for (j = 0; j < cfg->async_max_pages; j++)
         req->iovec[j].iov_len = cfg->page_size;
      platform_assert(cfg->async_max_pages >= IO_WRITEBACK_SCRATCH_PAGES);
      req->writeback_encrypted_scratch = TYPED_ARRAY_MALLOC(
         io->heap_id,
         req->writeback_encrypted_scratch,
         IO_WRITEBACK_SCRATCH_PAGES * cfg->page_size);
      req->writeback_req_data_ptr_scratch =
         TYPED_ARRAY_MALLOC(io->heap_id,
                            req->writeback_req_data_ptr_scratch,
                            IO_WRITEBACK_SCRATCH_PAGES);
      platform_assert(req->writeback_encrypted_scratch != NULL);
      platform_assert(req->writeback_req_data_ptr_scratch != NULL);
   }
   io->max_batches_nonblocking_get =
      cfg->async_queue_size / LAIO_HAND_BATCH_SIZE;

#if 0
   status = authbekv_fs_io_setup(&io->clock_cache_ptr,
                                 &io->ioh_ptr,
                                 &io->fd);
   platform_assert(status == 0);
   platform_assert(io->fd >= 0);
#endif

   unsigned long untrusted_cc_ptr = 0;
   unsigned long untrusted_async_write_params_per_thread = 0;

#ifdef SGX1_OPTIMIZED
   status = authbekv_fs_pread_buffer_setup();
   platform_assert(status == 0);
#endif // SGX1_OPTIMIZED

   authbekv_get_untrusted_ptr(&untrusted_cc_ptr,
                              (unsigned long *)&untrusted_al,
                              (unsigned long *)&untrusted_ts,
                              &untrusted_async_write_params_per_thread);
   platform_assert(untrusted_al != NULL && untrusted_ts != NULL);
#ifdef SGX1_OPTIMIZED
   untrusted_cc = (clockcache *)untrusted_cc_ptr;
   platform_assert(untrusted_cc != NULL && untrusted_async_write_params_per_thread != 0);
   authbekv_set_async_write_param_pointer(untrusted_async_write_params_per_thread);
#endif // SGX1_OPTIMIZED

   return STATUS_OK;
}

void
io_handle_deinit(laio_handle *io)
{
   int status;
#if 0
   status = authbekv_fs_io_destroy(io->ctx,
                                   io->req->inner_ptr,
                                   io->req_hand);
   if (status != 0) {
      platform_error_log("io_destroy failed with error: %s\n",
                         strerror(-status));
   }
   platform_assert(status == 0);
#endif

#ifdef SGX1_OPTIMIZED
   status = authbekv_fs_pread_buffer_destroy();
   platform_assert(status == 0);
#endif // SGX1_OPTIMIZED
   for (uint64 i = 0; i < io->cfg->async_queue_size; i++) {
      io_async_req *req = laio_get_kth_req(io, i);
      platform_free(io->heap_id, req->writeback_encrypted_scratch);
      platform_free(io->heap_id, req->writeback_req_data_ptr_scratch);
   }
   platform_free(io->heap_id, io->req);
}

platform_status
laio_read(io_handle *ioh,
          void      *buf,
          uint64     bytes,
          uint64     addr)
{
   laio_handle *io;
   int ret;
   io = (laio_handle *)ioh;

#ifdef SGX1_OPTIMIZED
   threadid tid = platform_get_tid_untrusted();
   ret = clockcache_try_copy_page_into_enclave(untrusted_cc, addr, tid, buf);
   if (bytes - ret != 0) {
      ret += authbekv_fs_pread((char *)buf + ret, bytes - ret, addr + ret);
   }
   if (ret == bytes) {
      return STATUS_OK;
   }
   return STATUS_IO_ERROR;
#else // !SGX1_OPTIMIZED
   ret = authbekv_fs_pread(buf, bytes, addr);
   
   if (ret == bytes) {
      return STATUS_OK;
   }
   return STATUS_IO_ERROR;
#endif // SGX1_OPTIMIZED
}

platform_status
laio_write(io_handle *ioh,
           void      *buf,
           uint64     bytes,
           uint64     addr)
{
   laio_handle *io;
   int ret;

   //platform_default_log("%s called at %d, addr=%p\n", __func__, __LINE__, addr);
   io = (laio_handle *)ioh;
   ret = authbekv_fs_pwrite(buf, bytes, addr);
   if (ret == bytes) {
      //platform_default_log("%s called at %d\n", __func__, __LINE__);
      return STATUS_OK;
   }
   return STATUS_IO_ERROR;
}

io_async_req *
laio_get_kth_req(laio_handle *io,
                 uint64       k)
{
   char *cursor;
   uint64 req_size;

   req_size = sizeof(io_async_req) + io->cfg->async_max_pages * sizeof(struct iovec);
   cursor = (char *)io->req;
   return (io_async_req *)(cursor + k * req_size);
}

io_async_req *
laio_get_async_req(io_handle *ioh, bool blocking)
{
   laio_handle *io;
   io_async_req *req;
   uint64 batches = 0;
   const threadid tid = platform_get_tid();

   io = (laio_handle *)ioh;
   debug_assert(tid < MAX_THREADS);
   while (1) {
      if (io->req_hand[tid] % LAIO_HAND_BATCH_SIZE == 0) {
         if (!blocking && batches++ >= io->max_batches_nonblocking_get) {
            return NULL;
         }
         io->req_hand[tid] = __sync_fetch_and_add(&io->req_hand_base, 32)
            % io->cfg->async_queue_size;
         laio_cleanup(ioh, 0);
      }
      req = laio_get_kth_req(io, io->req_hand[tid]++);
      if (__sync_bool_compare_and_swap(&req->busy, FALSE, TRUE)) {
	      return req;
      }
   }
   // should not get here
   platform_assert(0);
   return NULL;
}

struct iovec *
laio_get_iovec(io_handle *ioh, io_async_req *req)
{
   //platform_default_log("%s called at %d, req=%lx\n", __func__, __LINE__, req);
   return req->iovec;
}

void *
laio_get_metadata(io_handle *ioh, io_async_req *req)
{
   return req->metadata;
}

void laio_callback(io_async_req *req)
{
   //platform_default_log("%s is called\n", __func__);
   platform_status status = STATUS_OK;
   platform_assert(req->callback != NULL);
   req->callback(req->metadata, req->iovec, req->count, req->encrypted_buffer, req->req_data_ptr_arr, status);
   req->busy = FALSE;
}

platform_status
laio_read_async(io_handle      *ioh,
                io_async_req   *req,
                io_callback_fn  callback,
                uint64          count,
                uint64          addr)
{
   //platform_default_log("%s called at %d addr=%p, req=%p\n", __func__, __LINE__, addr, req);
   laio_handle *io;
   int status;

   req->count = count;
   req->callback = callback;

   io = (laio_handle *)ioh;
   status = authbekv_fs_read_async((uint64)req, count, addr);
   if (status == 0) {
      needledb_measurement_record_io_read(req->bytes);
   }
   platform_assert(status == 0);
   //platform_default_log("%s called at %d\n", __func__, __LINE__);
   return STATUS_OK;
}

platform_status
laio_write_async(io_handle      *ioh,
                 io_async_req   *req,
                 io_callback_fn  callback,
                 uint64          count,
                 uint64          addr)
{
   //platform_default_log("!!!!!! %s started at %d, addr=%p, req=%p, count=%d\n", __func__, __LINE__, addr, req, count);
   laio_handle *io;
   int status;

   req->callback = callback;
   req->count = count;

   io = (laio_handle *)ioh;
   status = authbekv_fs_write_async((uint64)req, count, addr);
   if (status == 0) {
      needledb_measurement_record_io_write(req->bytes);
   }
   platform_assert(status == 0);
   //platform_default_log("!!!!!! %s done  at %d\n", __func__, __LINE__);
   return STATUS_OK;
}

void
laio_cleanup(io_handle *ioh,
             uint64     count)
{
   int status;
#if 0
   laio_handle    *io;
   struct io_event event = {0};
   uint64          i;
#endif
   //platform_default_log("(1) %s started at %d\n", __func__, __LINE__);
#ifndef SGX1_OPTIMIZED
   status = authbekv_laio_cleanup(count);
   platform_assert(status == 0);
#endif // !SGX1_OPTIMIZED
   //platform_default_log("(2) %s done at %d, status=%d\n", __func__, __LINE__, status);

#if 0
   io = (laio_handle *)ioh;
   for (i = 0; ((count == 0) || (i < count)); i++) {
      status = io_getevents(io->ctx, 0, 1, &event, NULL);
      if (status < 0) {
         platform_error_log("io_getevents failed with error: %s\n",
                            strerror(-status));
         i--;
         continue;
      }
      if (status == 0)
         break;
      laio_callback(io->ctx, event.obj, event.res, 0);
   }
#endif
}

void
laio_cleanup_all(io_handle *ioh)
{
#ifndef SGX1_OPTIMIZED
   int status;
   laio_handle  *io;
   uint64        i;
   io_async_req *req;

   io = (laio_handle *)ioh;
   for (i = 0; i < io->cfg->async_queue_size; i++) {
      req = laio_get_kth_req(io, i);
      uint64 wait = 0;
      while (req->busy) {
         authbekv_laio_cleanup(0);
         platform_pause();
         wait++;
         if(wait % 100000000 == 0) {
            platform_default_log("waiting unusually long for request %p in shutdown\n", req);
         }
      }
   }
#else // SGX1_OPTIMIZED
   (void)ioh;
#endif // !SGX1_OPTIMIZED
   //platform_default_log("(1) %s started at %d\n", __func__, __LINE__);
   // int status;
   // laio_handle  *io;
   // uint64        i;
   // io_async_req *req;

   // status = authbekv_laio_cleanup_all();
   // platform_assert(status == 0);

   // io = (laio_handle *)ioh;
   // for (i = 0; i < io->cfg->async_queue_size; i++) {
   //    req = laio_get_kth_req(io, i);
   //    while (req->busy)
   //       io_cleanup(ioh, 0);
   // }

   //platform_default_log("(2) %s done at %d, status=%d\n", __func__, __LINE__, status);
}
