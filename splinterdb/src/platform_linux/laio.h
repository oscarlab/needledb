// Copyright 2018-2021 VMware, Inc.
// SPDX-License-Identifier: Apache-2.0

/*
 * laio.h --
 *
 *     This file contains the interface for a libaio wrapper.
 */

#ifndef __LAIO_H
#define __LAIO_H

#include "io.h"
#include "task.h"
#include <libaio.h>

/*
 * Custom I/O (CUSTOM_IO=1 in the Makefile). Asynchronous reads and writes go
 * through lock-free queues to an I/O worker thread, and synchronous reads go
 * to polling worker threads, instead of each caller using io_submit,
 * io_getevents and pread itself. Off by default.
 */
#ifndef SPLINTERDB_CUSTOM_IO
#define SPLINTERDB_CUSTOM_IO 0
#endif
#if (SPLINTERDB_CUSTOM_IO != 0) && (SPLINTERDB_CUSTOM_IO != 1)
#error "SPLINTERDB_CUSTOM_IO must be 0 or 1."
#endif
#define SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND     SPLINTERDB_CUSTOM_IO
#define SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND SPLINTERDB_CUSTOM_IO
#define SPLINTERDB_LAIO_ANY_WORKER_BACKEND                                     \
   (SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND || SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND)

struct io_async_req {
   struct iocb    iocb;         // laio callback
   struct iocb   *iocb_p;       // laio callback pointer
   io_callback_fn callback;     // issuer callback
   char           metadata[64]; // issuer callback data
   uint64         number;       // request number/id
   bool           busy;         // request in-use flag
   uint64         bytes;        // total bytes in the IO request
   uint64         count;        // number of vector elements
   char*          encrypted_buffer;
   char**         req_data_ptr_arr; // array of pointers to data in clockcache
   struct iovec   iovec[];      // vector with IO offsets and size
};

typedef struct laio_handle {
   io_handle        super;
   io_config       *cfg;
   int              fd;
   io_context_t     ctx;
   io_async_req    *req;
   uint64           max_batches_nonblocking_get;
   uint64           req_hand_base;
   uint64           req_hand[MAX_THREADS];
   platform_heap_id heap_id;
#if SPLINTERDB_LAIO_ASYNC_WORKER_BACKEND
   void            *submission_queue;
   void            *response_queue;
   void            *free_queue;
   void            *queue_entries;
   void            *async_submit_reqs;
   void            *async_worker_args;
   platform_thread *async_workers;
   char            *queue_buffer;
   uint64           offload_queue_entries;
   uint64           num_async_workers;
   bool             async_shutdown;
#endif
#if SPLINTERDB_LAIO_SYNC_READ_WORKER_BACKEND
   void            *sync_read_slots;
   void            *sync_worker_args;
   platform_thread *sync_workers;
   char            *sync_read_buffer;
   uint64           sync_read_chunk_bytes;
   uint64           num_sync_workers;
   bool             sync_read_shutdown;
#endif
} laio_handle;

#endif //__LAIO_H
