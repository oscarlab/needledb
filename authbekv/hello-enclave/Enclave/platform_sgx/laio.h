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

struct io_async_req {
   platform_status status;
   io_callback_fn  callback;    // issuer callback
   int             callback_code;    // issuer callback
   uint64          number;      // request number/id
   bool            busy;        // request in-use flag
   unsigned long   bytes;
   char            metadata[64];
   unsigned long   count;
   char*           encrypted_buffer;
   char**         req_data_ptr_arr; // array of pointers to data in clockcache
   // Writeback buffers for IO_WRITEBACK_SCRATCH_PAGES pages, kept for the
   // life of the request.
   char*          writeback_encrypted_scratch;
   char**         writeback_req_data_ptr_scratch;
   struct iovec    iovec[];
};

typedef struct laio_handle {
   io_handle         super;
   io_config        *cfg;
   int               fd;
   uint64            ctx; // pointer to untrusted ctx
   io_async_req     *req; // pointer to io_async_req in trusted memory which points to untrusted req
   uint64            max_batches_nonblocking_get;
   uint64            req_hand_base;
   uint64            req_hand[MAX_THREADS];
   platform_heap_id  heap_id;
} laio_handle;

int authbekv_fs_open(char *name, int len, int flags, unsigned int perms);
int authbekv_fs_close(int fd);
int authbekv_fs_pread(void *buf, uint64 bytes, uint64 addr);
int authbekv_fs_pwrite(void *buf, uint64 bytes, uint64 addr);
int authbekv_fs_pread_buffer_setup(void);
int authbekv_fs_pread_buffer_destroy(void);

int authbekv_fs_read_async(uint64 req_ptr, uint64 count, uint64 addr);
int authbekv_fs_write_async(uint64 req_ptr, uint64 count, uint64 addr);
int authbekv_laio_cleanup_all();
int authbekv_laio_cleanup(uint64 count);
void authbekv_set_async_write_param_pointer(unsigned long async_write_param_per_thread);

#endif //__LAIO_H
