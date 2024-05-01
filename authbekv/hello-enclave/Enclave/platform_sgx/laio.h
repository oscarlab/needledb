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

#endif //__LAIO_H
