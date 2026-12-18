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
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#if SPLINTERDB_LAIO_ANY_WORKER_BACKEND
#include <pthread.h>
#include <sched.h>
#endif
#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
#include "../lockfree_queue/mpmc.h"
#endif

#define LAIO_HAND_BATCH_SIZE 32

#if SPLINTERDB_LAIO_ANY_WORKER_BACKEND
#define LAIO_DEFAULT_ASYNC_WORKERS 1
#define LAIO_DEFAULT_SYNC_READ_WORKERS 4
#define LAIO_OFFLOAD_NUM_PRODUCERS MAX_THREADS
/* Match optimized AuthBeKV and avoid native benchmark reader CPUs 0-15. */
#define LAIO_ASYNC_WORKER_CPU_START 19
#define LAIO_SYNC_WORKER_CPU_START 20
#define LAIO_ASYNC_WORKER_CPU_END   35
#define LAIO_SYNC_READ_CHUNK_BYTES (1024 * 1024)

#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
typedef struct {
   uint64       addr;
   uint64       number;
   io_async_req *req;
   struct iovec iov;
   uint32       is_read;
   char        *buffer;
} PLATFORM_CACHELINE_ALIGNED laio_queue_entry;

typedef struct {
   struct iocb  iocb;
   struct iocb *iocb_p;
   uint64       number;
   uint64       worker_id;
} PLATFORM_CACHELINE_ALIGNED laio_async_submit_req;

typedef struct {
   laio_handle *io;
   uint64       worker_id;
} laio_async_worker_arg;
#endif

#if SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND
typedef enum {
   LAIO_SYNC_REQ_SUBMITTED,
   LAIO_SYNC_REQ_RECEIVED,
   LAIO_SYNC_REQ_FINISHED,
} laio_sync_req_state;

typedef struct {
   uint64              addr;
   uint64              bytes_to_read;
   char               *page_cache;
   ssize_t             return_code;
   laio_sync_req_state state_flag;
} PLATFORM_CACHELINE_ALIGNED laio_sync_read_slot;

typedef struct {
   laio_handle *io;
   uint64       worker_id;
} laio_sync_worker_arg;
#endif

static inline uint64
laio_round_up_to_multiple(uint64 value, uint64 multiple)
{
   return ((value + multiple - 1) / multiple) * multiple;
}

static inline uint64
laio_offload_queue_entries(const io_config *cfg)
{
   uint64 entries = cfg->async_queue_size;
   if (entries < LAIO_OFFLOAD_NUM_PRODUCERS) {
      entries = LAIO_OFFLOAD_NUM_PRODUCERS;
   }
   return laio_round_up_to_multiple(entries, LAIO_OFFLOAD_NUM_PRODUCERS);
}

static inline uint64
laio_benchmark_producer_id(void)
{
   const threadid tid = platform_get_tid();
   debug_assert(tid < LAIO_OFFLOAD_NUM_PRODUCERS);
   return tid;
}

#if SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND
static inline uint64
laio_sync_read_chunk_bytes(const io_config *cfg)
{
   uint64 chunk_bytes = LAIO_SYNC_READ_CHUNK_BYTES;
   if (chunk_bytes < cfg->page_size) {
      chunk_bytes = cfg->page_size;
   }
   return laio_round_up_to_multiple(chunk_bytes, cfg->page_size);
}
#endif

static inline void
laio_pin_current_thread_to_cpu_range(const char *worker_name,
                                     uint64      cpu_start,
                                     uint64      cpu_end,
                                     uint64      cpu_id)
{
#ifdef __linux__
   const uint64 cpu_count = cpu_end - cpu_start + 1;
   const uint64 target_cpu = cpu_start + ((cpu_id - cpu_start) % cpu_count);

   if (target_cpu >= CPU_SETSIZE) {
      platform_error_log("laio %s target CPU %lu exceeds CPU_SETSIZE=%d\n",
                         worker_name,
                         target_cpu,
                         CPU_SETSIZE);
      return;
   }

   cpu_set_t mask;
   CPU_ZERO(&mask);
   CPU_SET(target_cpu, &mask);

   int rc = pthread_setaffinity_np(pthread_self(), sizeof(mask), &mask);
   if (rc != 0) {
      platform_error_log("laio %s pin to CPU %lu failed: %s\n",
                         worker_name,
                         target_cpu,
                         strerror(rc));
   } else {
      platform_default_log("laio %s pinned to CPU %lu\n",
                           worker_name,
                           target_cpu);
   }
#else
   (void)worker_name;
   (void)cpu_start;
   (void)cpu_end;
   (void)cpu_id;
#endif
}

#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
static inline laio_queue_entry *
laio_get_queue_entry(laio_handle *io, uint64 index)
{
   return &((laio_queue_entry *)io->queue_entries)[index];
}

static inline laio_async_submit_req *
laio_get_async_submit_req(laio_handle *io, uint64 index)
{
   return &((laio_async_submit_req *)io->async_submit_reqs)[index];
}
#endif

#if SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND
static inline laio_sync_read_slot *
laio_get_sync_read_slot(laio_handle *io, threadid tid)
{
   return &((laio_sync_read_slot *)io->sync_read_slots)[tid];
}
#endif

#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
static inline void
laio_copy_req_to_queue_entry(laio_queue_entry *entry)
{
   io_async_req *req    = entry->req;
   uint64        offset = 0;

   for (uint64 i = 0; i < req->count; i++) {
      memcpy(entry->buffer + offset,
             req->iovec[i].iov_base,
             req->iovec[i].iov_len);
      offset += req->iovec[i].iov_len;
   }

   debug_assert(offset == req->bytes);
   entry->iov.iov_base = entry->buffer;
   entry->iov.iov_len  = req->bytes;
}

static inline void
laio_copy_queue_entry_to_req(laio_queue_entry *entry)
{
   io_async_req *req    = entry->req;
   uint64        offset = 0;

   for (uint64 i = 0; i < req->count; i++) {
      memcpy(req->iovec[i].iov_base,
             entry->buffer + offset,
             req->iovec[i].iov_len);
      offset += req->iovec[i].iov_len;
   }

   debug_assert(offset == req->bytes);
}
#endif
#endif

platform_status
laio_read(io_handle *ioh, void *buf, uint64 bytes, uint64 addr);
platform_status
laio_write(io_handle *ioh, void *buf, uint64 bytes, uint64 addr);
io_async_req *
laio_get_async_req(io_handle *ioh, bool blocking);
struct iovec *
laio_get_iovec(io_handle *ioh, io_async_req *req);
void *
laio_get_metadata(io_handle *ioh, io_async_req *req);
platform_status
laio_read_async(io_handle     *ioh,
                io_async_req  *req,
                io_callback_fn callback,
                uint64         count,
                uint64         addr);
platform_status
laio_write_async(io_handle     *ioh,
                 io_async_req  *req,
                 io_callback_fn callback,
                 uint64         count,
                 uint64         addr);
void
laio_cleanup(io_handle *ioh, uint64 count);
void
laio_cleanup_all(io_handle *ioh);

io_async_req *
laio_get_kth_req(laio_handle *io, uint64 k);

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

#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
void
laio_callback(io_context_t ctx, struct iocb *iocb, long res, long res2);

static inline void
laio_complete_req(io_async_req *req)
{
   platform_status status = STATUS_OK;

   req->callback(req->metadata,
                 req->iovec,
                 req->count,
                 req->encrypted_buffer,
                 req->req_data_ptr_arr,
                 status);
   req->busy = FALSE;
}

static inline void
laio_async_worker_enqueue_response(laio_handle *io, uint64 worker_id, uint64 index)
{
   __sync_synchronize();
   bool ret = mpmc_enqueue((mpmc_queue_t *)io->response_queue, worker_id, index);
   debug_assert(ret);
   (void)ret;
}

static inline void
laio_async_worker_cleanup(laio_handle *io, uint64 count)
{
   struct io_event event   = {0};
   struct timespec timeout = {0};

   for (uint64 i = 0; ((count == 0) || (i < count)); i++) {
      int status = io_getevents(io->ctx, 0, 1, &event, &timeout);
      if (status < 0) {
         platform_error_log("io_getevents failed with error: %s\n",
                            strerror(-status));
         i--;
         continue;
      }
      if (status == 0) {
         break;
      }

      laio_async_submit_req *submit =
         (laio_async_submit_req *)((char *)event.obj
                                   - offsetof(laio_async_submit_req, iocb));
      laio_async_worker_enqueue_response(io, submit->worker_id, submit->number);
   }
}

static void
laio_async_worker_thread(void *arg)
{
   laio_async_worker_arg *worker    = arg;
   laio_handle           *io        = worker->io;
   uint64                 alternate = worker->worker_id;

   laio_pin_current_thread_to_cpu_range("async worker",
                                        LAIO_ASYNC_WORKER_CPU_START,
                                        LAIO_ASYNC_WORKER_CPU_END,
                                        LAIO_ASYNC_WORKER_CPU_START
                                           + worker->worker_id);

   while (!io->async_shutdown) {
      uint64 index;
      bool   found = mpmc_dequeue((mpmc_queue_t *)io->submission_queue,
                                  alternate,
                                  &index);
      if (found) {
         laio_queue_entry      *entry  = laio_get_queue_entry(io, index);
         laio_async_submit_req *submit = laio_get_async_submit_req(io, index);
         int                    status;

         submit->worker_id = worker->worker_id;
         if (entry->is_read) {
            io_prep_preadv(&submit->iocb, io->fd, &entry->iov, 1, entry->addr);
         } else {
            io_prep_pwritev(&submit->iocb, io->fd, &entry->iov, 1, entry->addr);
         }
         io_set_callback(&submit->iocb, laio_callback);
         do {
            status = io_submit(io->ctx, 1, &submit->iocb_p);
            if (status < 0) {
               platform_error_log("io_submit error %s\n", strerror(-status));
            }
            laio_async_worker_cleanup(io, 0);
         } while ((status != 1) && !io->async_shutdown);

         if (status == 1) {
            submit->worker_id = worker->worker_id;
         }
      } else {
         laio_async_worker_cleanup(io, 0);
      }
      alternate++;
   }

   laio_async_worker_cleanup(io, 0);
}
#endif

#if SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND

static void
laio_sync_read_worker_thread(void *arg)
{
   laio_sync_worker_arg *worker    = arg;
   laio_handle          *io        = worker->io;
   uint64                start_idx = worker->worker_id;

   laio_pin_current_thread_to_cpu_range("sync read worker",
                                        LAIO_SYNC_WORKER_CPU_START,
                                        LAIO_ASYNC_WORKER_CPU_END,
                                        LAIO_SYNC_WORKER_CPU_START
                                           + worker->worker_id);

   while (!io->sync_read_shutdown) {
      bool found_work = FALSE;

      for (uint64 n = 0; n < MAX_THREADS; n++) {
         uint64               idx  = (start_idx + n) % MAX_THREADS;
         laio_sync_read_slot *slot = laio_get_sync_read_slot(io, idx);

         if (__atomic_load_n(&slot->state_flag, __ATOMIC_ACQUIRE)
             != LAIO_SYNC_REQ_SUBMITTED)
         {
            continue;
         }

         laio_sync_req_state expected = LAIO_SYNC_REQ_SUBMITTED;
         if (__atomic_compare_exchange_n(&slot->state_flag,
                                         &expected,
                                         LAIO_SYNC_REQ_RECEIVED,
                                         FALSE,
                                         __ATOMIC_ACQUIRE,
                                         __ATOMIC_RELAXED))
         {
            slot->return_code =
               pread(io->fd, slot->page_cache, slot->bytes_to_read, slot->addr);
            __atomic_store_n(&slot->state_flag,
                             LAIO_SYNC_REQ_FINISHED,
                             __ATOMIC_RELEASE);
            found_work = TRUE;
         }
      }

      if (!found_work) {
         platform_sleep(1);
      }
   }
}
#endif

platform_status
io_handle_init(laio_handle         *io,
               io_config           *cfg,
               platform_heap_handle hh,
               platform_heap_id     hid)
{
   int           status;
   uint64        req_size;
   uint64        total_req_size;
   uint64        i, j;
   io_async_req *req;

   platform_assert(cfg->async_queue_size % LAIO_HAND_BATCH_SIZE == 0);
   memset(io, 0, sizeof(*io));
   io->super.ops = &laio_ops;
   io->cfg       = cfg;
   io->heap_id   = hid;

   status = io_setup(cfg->kernel_queue_size, &io->ctx);
   platform_default_log("io queue size %lu\n", cfg->kernel_queue_size);
   platform_assert(status == 0);
   if (cfg->flags & O_CREAT) {
      io->fd = open(cfg->filename, cfg->flags, cfg->perms);
      int rc = fallocate(io->fd, 0, 0, 128 * 1024);
      if (rc) {
         platform_error_log("fallocate failed: %s\n", strerror(errno));
         return STATUS_IO_ERROR;
      }
   } else {
      io->fd = open(cfg->filename, cfg->flags);
      if (io->fd == -1) {
	   platform_error_log("Failed to open %s\n", cfg->filename);
      }
   }
   if (io->fd == -1){
      platform_error_log("Failed to open database file %s with error: %s\n", cfg->filename, strerror(errno));
      platform_assert(0);
   }

   req_size =
      sizeof(io_async_req) + cfg->async_max_pages * sizeof(struct iovec);
   total_req_size = req_size * cfg->async_queue_size;
   io->req        = TYPED_ZALLOC_MANUAL(io->heap_id, io->req, total_req_size);
   platform_assert(io->req);
   for (i = 0; i < cfg->async_queue_size; i++) {
      req         = laio_get_kth_req(io, i);
      req->iocb_p = &req->iocb;
      req->number = i;
      req->busy   = FALSE;
      for (j = 0; j < cfg->async_max_pages; j++)
         req->iovec[j].iov_len = cfg->page_size;
   }
   io->max_batches_nonblocking_get =
      cfg->async_queue_size / LAIO_HAND_BATCH_SIZE;

#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
   io->num_async_workers   = LAIO_DEFAULT_ASYNC_WORKERS;
   io->offload_queue_entries = laio_offload_queue_entries(cfg);
   io->async_shutdown      = FALSE;

   laio_queue_entry *queue_entries =
      TYPED_ARRAY_ZALLOC(io->heap_id, queue_entries, io->offload_queue_entries);
   platform_assert(queue_entries != NULL);
   io->queue_entries = queue_entries;

   io->queue_buffer = platform_aligned_zalloc(io->heap_id,
                                              cfg->page_size,
                                              io->offload_queue_entries
                                                 * cfg->extent_size);
   platform_assert(io->queue_buffer != NULL);

   laio_async_submit_req *submit_reqs =
      TYPED_ARRAY_ZALLOC(io->heap_id, submit_reqs, io->offload_queue_entries);
   platform_assert(submit_reqs != NULL);
   io->async_submit_reqs = submit_reqs;

   for (i = 0; i < io->offload_queue_entries; i++) {
      queue_entries[i].number      = i;
      queue_entries[i].buffer      = io->queue_buffer + i * cfg->extent_size;
      queue_entries[i].iov.iov_base = queue_entries[i].buffer;
      queue_entries[i].iov.iov_len = 0;
      submit_reqs[i].iocb_p        = &submit_reqs[i].iocb;
      submit_reqs[i].number        = i;
      submit_reqs[i].worker_id     = 0;
   }

   io->submission_queue = mpmc_queue_create(io->heap_id,
                                            LAIO_OFFLOAD_NUM_PRODUCERS,
                                            io->offload_queue_entries,
                                            FALSE);
   io->response_queue = mpmc_queue_create(io->heap_id,
                                          io->num_async_workers,
                                          io->offload_queue_entries,
                                          FALSE);
   io->free_queue = mpmc_queue_create(io->heap_id,
                                      LAIO_OFFLOAD_NUM_PRODUCERS,
                                      io->offload_queue_entries,
                                      TRUE);
   platform_assert(io->submission_queue != NULL);
   platform_assert(io->response_queue != NULL);
   platform_assert(io->free_queue != NULL);

   platform_thread *async_workers =
      TYPED_ARRAY_MALLOC(io->heap_id, async_workers, io->num_async_workers);
   laio_async_worker_arg *worker_args =
      TYPED_ARRAY_ZALLOC(io->heap_id, worker_args, io->num_async_workers);
   platform_assert(async_workers != NULL);
   platform_assert(worker_args != NULL);
   io->async_workers     = async_workers;
   io->async_worker_args = worker_args;

   for (i = 0; i < io->num_async_workers; i++) {
      platform_status rc;

      worker_args[i].io        = io;
      worker_args[i].worker_id = i;
      rc = platform_thread_create(&async_workers[i],
                                  FALSE,
                                  laio_async_worker_thread,
                                  &worker_args[i],
                                  io->heap_id);
      platform_assert_status_ok(rc);
   }
#endif

#if SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND
   io->num_sync_workers      = LAIO_DEFAULT_SYNC_READ_WORKERS;
   io->sync_read_shutdown    = FALSE;
   io->sync_read_chunk_bytes = laio_sync_read_chunk_bytes(cfg);

   laio_sync_read_slot *sync_read_slots =
      TYPED_ARRAY_ZALLOC(io->heap_id, sync_read_slots, MAX_THREADS);
   platform_assert(sync_read_slots != NULL);
   io->sync_read_slots = sync_read_slots;

   io->sync_read_buffer = platform_aligned_zalloc(io->heap_id,
                                                  cfg->page_size,
                                                  MAX_THREADS
                                                     * io->sync_read_chunk_bytes);
   platform_assert(io->sync_read_buffer != NULL);

   for (i = 0; i < MAX_THREADS; i++) {
      sync_read_slots[i].page_cache =
         io->sync_read_buffer + i * io->sync_read_chunk_bytes;
      __atomic_store_n(&sync_read_slots[i].state_flag,
                       LAIO_SYNC_REQ_FINISHED,
                       __ATOMIC_RELAXED);
   }

   platform_thread *sync_workers =
      TYPED_ARRAY_MALLOC(io->heap_id, sync_workers, io->num_sync_workers);
   laio_sync_worker_arg *sync_worker_args =
      TYPED_ARRAY_ZALLOC(io->heap_id, sync_worker_args, io->num_sync_workers);
   platform_assert(sync_workers != NULL);
   platform_assert(sync_worker_args != NULL);
   io->sync_workers     = sync_workers;
   io->sync_worker_args = sync_worker_args;

   for (i = 0; i < io->num_sync_workers; i++) {
      platform_status rc;

      sync_worker_args[i].io        = io;
      sync_worker_args[i].worker_id = i;
      rc = platform_thread_create(&sync_workers[i],
                                  FALSE,
                                  laio_sync_read_worker_thread,
                                  &sync_worker_args[i],
                                  io->heap_id);
      platform_assert_status_ok(rc);
   }
#endif

   // leave req_hand set to 0
   return STATUS_OK;
}

void
io_handle_deinit(laio_handle *io)
{
   int status;

#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
   laio_cleanup_all(&io->super);
   io->async_shutdown = TRUE;
   for (uint64 i = 0; i < io->num_async_workers; i++) {
      platform_assert_status_ok(platform_thread_join(io->async_workers[i]));
   }

   mpmc_queue_destroy(io->heap_id, (mpmc_queue_t *)io->submission_queue);
   mpmc_queue_destroy(io->heap_id, (mpmc_queue_t *)io->response_queue);
   mpmc_queue_destroy(io->heap_id, (mpmc_queue_t *)io->free_queue);
   platform_free(io->heap_id, io->async_workers);
   platform_free(io->heap_id, io->async_worker_args);
   platform_free(io->heap_id, io->async_submit_reqs);
   platform_free(io->heap_id, io->queue_entries);
   platform_free(io->heap_id, io->queue_buffer);
#endif

#if SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND
   io->sync_read_shutdown = TRUE;
   for (uint64 i = 0; i < io->num_sync_workers; i++) {
      platform_assert_status_ok(platform_thread_join(io->sync_workers[i]));
   }

   platform_free(io->heap_id, io->sync_workers);
   platform_free(io->heap_id, io->sync_worker_args);
   platform_free(io->heap_id, io->sync_read_slots);
   platform_free(io->heap_id, io->sync_read_buffer);
#endif

   status = io_destroy(io->ctx);
   if (status != 0)
      platform_error_log("io_destroy failed with error: %s\n",
                         strerror(-status));
   platform_assert(status == 0);

   status = close(io->fd);
   if (status != 0) {
      platform_error_log("close failed with error: %s\n", strerror(errno));
   }
   platform_assert(status == 0);

   platform_free(io->heap_id, io->req);
}

platform_status
laio_read(io_handle *ioh, void *buf, uint64 bytes, uint64 addr)
{
   laio_handle *io;

   io  = (laio_handle *)ioh;
#if SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND
   threadid tid = platform_get_tid();
   uint64   total_read = 0;
   uint64   curr_addr  = addr;
   char    *dest_buf   = buf;

   platform_assert(tid < MAX_THREADS);
   laio_sync_read_slot *slot = laio_get_sync_read_slot(io, tid);

   while (total_read < bytes) {
      uint64 bytes_to_read = bytes - total_read;
      if (bytes_to_read > io->sync_read_chunk_bytes) {
         bytes_to_read = io->sync_read_chunk_bytes;
      }

      slot->addr          = curr_addr;
      slot->bytes_to_read = bytes_to_read;
      __atomic_store_n(&slot->state_flag,
                       LAIO_SYNC_REQ_SUBMITTED,
                       __ATOMIC_RELEASE);

      while (__atomic_load_n(&slot->state_flag, __ATOMIC_ACQUIRE)
             != LAIO_SYNC_REQ_FINISHED)
      {
         platform_sleep(1);
      }

      if (slot->return_code != (ssize_t)bytes_to_read) {
         return STATUS_IO_ERROR;
      }

      memcpy(dest_buf + total_read, slot->page_cache, bytes_to_read);
      total_read += bytes_to_read;
      curr_addr += bytes_to_read;
   }

   return STATUS_OK;
#else
   int ret;

   ret = pread(io->fd, buf, bytes, addr);
   if (ret == bytes) {
      return STATUS_OK;
   }
   return STATUS_IO_ERROR;
#endif
}

platform_status
laio_write(io_handle *ioh, void *buf, uint64 bytes, uint64 addr)
{
   laio_handle *io;
   int          ret;

   io  = (laio_handle *)ioh;
   ret = pwrite(io->fd, buf, bytes, addr);
   if (ret == bytes) {
      return STATUS_OK;
   }
   return STATUS_IO_ERROR;
}

io_async_req *
laio_get_kth_req(laio_handle *io, uint64 k)
{
   char  *cursor;
   uint64 req_size;

   req_size =
      sizeof(io_async_req) + io->cfg->async_max_pages * sizeof(struct iovec);
   cursor = (char *)io->req;
   return (io_async_req *)(cursor + k * req_size);
}

io_async_req *
laio_get_async_req(io_handle *ioh, bool blocking)
{
   laio_handle   *io;
   io_async_req  *req;
   uint64         batches = 0;
   const threadid tid     = platform_get_tid();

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
      if (__sync_bool_compare_and_swap(&req->busy, FALSE, TRUE))
         return req;
   }
   // should not get here
   platform_assert(0);
   return NULL;
}

struct iovec *
laio_get_iovec(io_handle *ioh, io_async_req *req)
{
   return req->iovec;
}

void *
laio_get_metadata(io_handle *ioh, io_async_req *req)
{
   return req->metadata;
}

void
laio_callback(io_context_t ctx, struct iocb *iocb, long res, long res2)
{
   io_async_req   *req;
   platform_status status = STATUS_OK;

   platform_assert(res2 == 0);
   req = (io_async_req *)((char *)iocb - offsetof(io_async_req, iocb));
   req->callback(req->metadata, req->iovec, req->count, req->encrypted_buffer, req->req_data_ptr_arr, status);
   req->busy = FALSE;
}

platform_status
laio_read_async(io_handle     *ioh,
                io_async_req  *req,
                io_callback_fn callback,
                uint64         count,
                uint64         addr)
{
   laio_handle *io;

   io = (laio_handle *)ioh;
#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
   req->callback = callback;
   req->count    = count;

   uint64 producer_id = laio_benchmark_producer_id();
   uint64 index;

   while (!mpmc_dequeue((mpmc_queue_t *)io->free_queue, producer_id, &index)) {
      laio_cleanup(ioh, 0);
   }

   laio_queue_entry *entry = laio_get_queue_entry(io, index);
   entry->addr             = addr;
   entry->req              = req;
   entry->is_read          = TRUE;
   entry->iov.iov_base     = entry->buffer;
   entry->iov.iov_len      = req->bytes;
   platform_assert(count * io->cfg->page_size == req->bytes);

   __sync_synchronize();
   bool ret =
      mpmc_enqueue((mpmc_queue_t *)io->submission_queue, producer_id, index);
   debug_assert(ret);
   (void)ret;
   return STATUS_OK;
#else
   int status;

   io_prep_preadv(&req->iocb, io->fd, req->iovec, count, addr);
   req->callback = callback;
   req->count    = count;
   io_set_callback(&req->iocb, laio_callback);
   do {
      status = io_submit(io->ctx, 1, &req->iocb_p);
      if (status < 0) {
         platform_error_log("io_submit error %s\n", strerror(-status));
      }
      io_cleanup(ioh, 0);
   } while (status != 1);

   return STATUS_OK;
#endif
}

platform_status
laio_write_async(io_handle     *ioh,
                 io_async_req  *req,
                 io_callback_fn callback,
                 uint64         count,
                 uint64         addr)
{
   laio_handle *io;

   io = (laio_handle *)ioh;
#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
   req->callback = callback;
   req->count    = count;

   uint64 producer_id = laio_benchmark_producer_id();
   uint64 index;

   while (!mpmc_dequeue((mpmc_queue_t *)io->free_queue, producer_id, &index)) {
      laio_cleanup(ioh, 0);
   }

   laio_queue_entry *entry = laio_get_queue_entry(io, index);
   entry->addr             = addr;
   entry->req              = req;
   entry->is_read          = FALSE;
   platform_assert(count * io->cfg->page_size == req->bytes);
   laio_copy_req_to_queue_entry(entry);

   __sync_synchronize();
   bool ret =
      mpmc_enqueue((mpmc_queue_t *)io->submission_queue, producer_id, index);
   debug_assert(ret);
   (void)ret;
   return STATUS_OK;
#else
   int status;

   io_prep_pwritev(&req->iocb, io->fd, req->iovec, count, addr);
   req->callback = callback;
   req->count    = count;
   io_set_callback(&req->iocb, laio_callback);
   do {
      status = io_submit(io->ctx, 1, &req->iocb_p);
      if (status < 0) {
         platform_error_log("io_submit error %s\n", strerror(-status));
      }
      io_cleanup(ioh, 0);
   } while (status != 1);

   return STATUS_OK;
#endif
}

void
laio_cleanup(io_handle *ioh, uint64 count)
{
   laio_handle    *io;

   io = (laio_handle *)ioh;
#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
   uint64 producer_id = laio_benchmark_producer_id();
   for (uint64 i = 0; ((count == 0) || (i < count)); i++) {
      uint64 index;
      bool found = mpmc_dequeue((mpmc_queue_t *)io->response_queue, 0, &index);
      if (!found) {
         break;
      }

      laio_queue_entry *entry = laio_get_queue_entry(io, index);
      if (entry->is_read) {
         laio_copy_queue_entry_to_req(entry);
      }
      laio_complete_req(entry->req);
      entry->req = NULL;

      __sync_synchronize();
      bool ret = mpmc_enqueue((mpmc_queue_t *)io->free_queue, producer_id, index);
      debug_assert(ret);
      (void)ret;
   }
#else
   struct io_event event = {0};
   uint64          i;
   int             status;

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
   laio_handle  *io;
   uint64        i;
   io_async_req *req;

   io = (laio_handle *)ioh;
   for (i = 0; i < io->cfg->async_queue_size; i++) {
      req = laio_get_kth_req(io, i);
      while (req->busy)
         io_cleanup(ioh, 0);
   }
}
