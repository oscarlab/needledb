// Copyright 2018-2021 VMware, Inc.
// SPDX-License-Identifier: Apache-2.0

/*
 * clockcache.h --
 *
 *     This file contains interface for a concurrent clock cache.
 */

#ifndef __CLOCKCACHE_H
#define __CLOCKCACHE_H

#include "allocator.h"
#include "cache.h"
#include "io.h"
#include "task.h"
#include "iceberg_table.h"

//#define ADDR_TRACING
#define TRACE_ADDR  (UINT64_MAX - 1)
#define TRACE_ENTRY (UINT32_MAX - 1)

// #define RECORD_ACQUISITION_STACKS

/* how distributed the rw locks are */
#define CC_RC_WIDTH 4

#define ENCLAVE_CACHE_MAX_SIZE 80 * MiB

/*
 * Configuration struct to setup the clock cache sub-system.
 */
typedef struct clockcache_config {
   cache_config super;
   io_config   *io_cfg;
   uint64       capacity;
   bool         use_stats;
   bool         authentication_debug_mode;
   char         logfile[MAX_STRING_LENGTH];

   // computed
   uint64 log_page_size;
   uint64 extent_mask;
   uint64 page_capacity;
   uint64 batch_capacity;
   uint64 cacheline_capacity;
   uint64 pages_per_extent;
} clockcache_config;

typedef struct clockcache       clockcache;
typedef struct clockcache_entry clockcache_entry;

#ifdef RECORD_ACQUISITION_STACKS

// Provide a small number of backtrace history records.
#   define NUM_HISTORY_RECORDS 32

typedef struct history_record {
   uint32 status;
   int    refcount;
   void  *backtrace[NUM_HISTORY_RECORDS];
} history_record;
#endif // RECORD_ACQUISITION_STACKS


typedef uint32 entry_status; // Saved in clockcache_entry->status

/*
 *-----------------------------------------------------------------------------
 * clockcache_entry --
 *
 *     The meta data entry in the cache. Each entry has the underlying
 *     page_handle together with some flags.
 *-----------------------------------------------------------------------------
 */
struct clockcache_entry {
   page_handle           page;
   volatile entry_status status;
   page_type             type;
   // point to the signatue in the page
   char                  sig[HASH_SIZE];
#ifdef RECORD_ACQUISITION_STACKS
   int            next_history_record;
   history_record history[NUM_HISTORY_RECORDS];
#endif
};

/*
 *----------------------------------------------------------------------
 * clockcache -- A multi-threaded cache using a clock algorithm for eviction
 *
 *      Pages are indexed by a direct mapping, cc->lookup, which is an array.
 *      For a given address, cc->lookup[addr / page_size] returns an
 *      entry_number which can be used to access the metadata and data of the
 *      page.
 *
 *      Each page in the cache has an entry cc->entry[entry_number] with:
 *         --status: flags, e.g. free, write locked, flushing, etc.
 *         --page: disk address and pointer to the page data
 *         --type: used for stats
 *
 *      Each page has a distributed ref count, accessed by
 *      clockcache_[get,inc,dec]_ref(cc, entry_number, tid) and stored in
 *      cc->refcount (it is striped to avoid false sharing in certain
 *      workloads)
 *         -- a read lock is obtained by speculatively incrementing the ref
 *         count before checking the write lock bit, so the ref count should
 *         generally be treated as a lower bound.
 *
 *      Each thread has a batch of pages indicated by cc->thread_free_hand[tid]
 *      from which it draws free pages. When a thread doesn't find a free page
 *      in its batch, it obtains a pair of new batches: one to evict
 *      (from cc->free_hand) and one to clean. The batch to clean is
 *      cc->cleaner_gap batches ahead of the current evictor head, so that
 *      cleaned pages have time to flush before eviction. Both cleaning and
 *      eviction use cc->batch_busy to avoid conflicts and contention.
 *----------------------------------------------------------------------
 */
struct clockcache {
   cache              super;
   clockcache_config *cfg;
   allocator         *al;
   io_handle         *io;

   iceberg_table lookup;
   clockcache_entry    *entry;
   buffer_handle       *bh;   // actual memory for pages
   char                *data; // convenience pointer for bh
   platform_log_handle *logfile;
   platform_heap_handle heap_handle;
   platform_heap_id     heap_id;

   // Distributed locks (the write bit is in the status uint32 of the entry)
   buffer_handle  *rc_bh;
   volatile uint8 *refcount;
   volatile uint8 *pincount;

   // Clock hands and related metadata
   volatile uint64 evict_hand;
   volatile uint64 free_hand;
   volatile bool  *batch_busy;
   uint64          cleaner_gap;

   volatile struct {
      volatile uint64 free_hand;
      bool            enable_sync_get;
   } PLATFORM_CACHELINE_ALIGNED per_thread[MAX_THREADS];

   // shared semaphore for asynchronous read 
   platform_semaphore sem;

   // Stats
   cache_stats stats[MAX_THREADS];

   task_system *ts;
};

struct prefetch_ctxt {
   clockcache* cc;
   platform_semaphore* sem;
}


/*
 *-----------------------------------------------------------------------------
 * Function declarations
 *-----------------------------------------------------------------------------
 */

void
clockcache_config_init(clockcache_config *cache_config,
                       io_config         *io_cfg,
                       uint64             capacity,
                       const char        *cache_logfile,
                       uint64             use_stats,
                       bool               authentication_debug_mode);

platform_status
clockcache_init(clockcache          *cc,   // OUT
                clockcache_config   *cfg,  // IN
                io_handle           *io,   // IN
                allocator           *al,   // IN
                char                *name, // IN
                task_system         *ts,   // IN
                platform_heap_handle hh,   // IN
                platform_heap_id     hid,  // IN
                platform_module_id   mid);   // IN

void
clockcache_deinit(clockcache *cc); // IN

page_handle *
clockcache_alloc_maybe_fail(clockcache *cc, uint64 addr, page_type type);

int clockcache_copy_into_enclave_after_load(clockcache   *untrusted_cc,    // IN
                                            uint64        addr,            // IN
                                            uint64        count,           // IN
                                            threadid      tid,             // IN
                                            void         *buffer);         // OUT

void
clockcache_unlock_from_enclave(clockcache *untrusted_cc, page_handle *page);

void
clockcache_unclaim_from_enclave(clockcache *untrusted_cc, page_handle *page);

void
clockcache_unget_from_enclave(clockcache *untrusted_cc, page_handle *page, threadid tid);

void
clockcache_mark_dirty_from_enclave(clockcache *untrusted_cc, page_handle *page);

int
clockcache_prefetch_with_semaphore(clockcache *cc, uint64 base_addr, page_type type);

int clockcache_copy_into_enclave_after_load(clockcache   *untrusted_cc,    // IN
                                            uint64        addr,            // IN
                                            uint64        count,           // IN
                                            threadid      tid,             // IN
                                            void         *buffer);         // OUT

void
clockcache_unlock_from_enclave(clockcache *untrusted_cc, page_handle *page);

void
clockcache_unclaim_from_enclave(clockcache *untrusted_cc, page_handle *page);

void
clockcache_unget_from_enclave(clockcache *untrusted_cc, page_handle *page, threadid tid);

void
clockcache_mark_dirty_from_enclave(clockcache *untrusted_cc, page_handle *page);

#endif // __CLOCKCACHE_H
