// Copyright 2018-2021 VMware, Inc.
// SPDX-License-Identifier: Apache-2.0

/*
 * splinter_test.c --
 *
 *     This file contains the test interfaces for SplinterDB.
 */

#include "platform.h"

#include "splinter.h"
#include "btree.h"
#include "merge.h"
#include "test.h"
#include "allocator.h"
#include "rc_allocator.h"
#include "cache.h"
#include "clockcache.h"
#include "data.h"
#include "task.h"
#include "test_functionality.h"
#include "util.h"
#include "splinter_test.h"
#include "test_async.h"

#include "random.h"
#include "poison.h"

#define TEST_INSERT_GRANULARITY 4096
#define TEST_RANGE_GRANULARITY  512
#define TEST_VERIFY_GRANULARITY 100000

// operaton types supported in parallel test
typedef enum test_splinter_pthread_op_type {
   OP_INSERT = 0,
   OP_LOOKUP,

   NUM_OP_TYPES
} test_splinter_pthread_op_type;

typedef enum lookup_type {
   SYNC_LU = 0,
   ASYNC_LU,

   NUM_LOOKUP_TYPES
} lookup_type;

typedef struct stats_lookup {
   uint64               num_found;
   uint64               num_not_found;
   uint64               latency_max;
} stats_lookup;

typedef struct stats_insert {
   uint64               latency_max;
   uint64               duration;
} stats_insert;

typedef struct test_splinter_thread_params {
   platform_thread     thread;
   splinter_handle   **spl;
   test_config        *test_cfg;
   uint64             *total_ops;
   uint64             *curr_op;
   uint64              op_granularity;
   uint8               num_tables;
   uint64              thread_number;
   task_system        *ts;
   platform_status     rc;
   uint64              range_min;
   uint64              range_max;
   stats_insert        insert_stats;
   message_type        message_type;
   uint64              num_ops_per_thread[NUM_OP_TYPES];   // in each round
   bool                expected_found;
   test_async_lookup  *async_lookup[8];       // async lookup state per table
   uint64              insert_rate;
   stats_lookup        lookup_stats[NUM_LOOKUP_TYPES];
   uint8               lookup_positive_pct;   // parallel lookup positive %
   uint64              seed;
} test_splinter_thread_params;

static inline bool
test_is_done(const uint8 done, const uint8 n)
{
   return ((done >> n) & 1);
}

static inline void
test_set_done(uint8 *done, const uint8 n)
{
   *done |= 1 << n;
}

static inline bool
test_all_done(const uint8 done, const uint8 num_tables)
{
   return (done == ((1 << num_tables) - 1));
}

#define NUM_OPS (10)

void test_splinter_insert_helper(void *arg)
{
   platform_log("%s is called at %d\n", __func__, __LINE__);
   test_splinter_thread_params *params = (test_splinter_thread_params *)arg;

   splinter_handle            **spl_tables     = params->spl;
   const test_config           *test_cfg       = params->test_cfg;
   const uint64                *total_ops      = params->total_ops;
   uint64                      *curr_op        = params->curr_op;
   uint64                       op_granularity = params->op_granularity;
   uint64                       thread_number  = params->thread_number;
   message_type                 type           = params->message_type;
   uint8                        num_tables     = params->num_tables;

   platform_assert(num_tables <= 8);
   uint64 *insert_base = TYPED_ARRAY_ZALLOC(platform_get_heap_id(),
                                            insert_base, num_tables);
   uint64 *insert_cnt = TYPED_ARRAY_ZALLOC(platform_get_heap_id(),
                                            insert_cnt, num_tables);

   uint8 done = 0;

   uint64 num_inserts = 0;
   timestamp next_check_time = platform_get_timestamp();
   // divide the per second insert rate into periods of 10 milli seconds.
   uint64 insert_rate = params->insert_rate / 100;

   platform_log("%s is called at %d\n", __func__, __LINE__);
   while (1) {
      for (uint8 spl_idx = 0; spl_idx < num_tables; spl_idx++) {
         if (test_is_done(done, spl_idx))
            continue;
         platform_throttled_error_log(DEFAULT_THROTTLE_INTERVAL_SEC,
               PLATFORM_CR"inserting %3lu%% complete for table %u\n",
               insert_base[spl_idx] / (total_ops[spl_idx] / 100), spl_idx);
         insert_base[spl_idx] = __sync_fetch_and_add(&curr_op[spl_idx], op_granularity);
         if (insert_base[spl_idx] >= total_ops[spl_idx])
            test_set_done(&done, spl_idx);
         if (test_all_done(done, num_tables))
            goto out;
      }
      //platform_log("\n %s is called at %d\n", __func__, __LINE__);
      for (uint64 op_offset = 0; op_offset != op_granularity; op_offset++) {
         for (uint8 spl_idx = 0; spl_idx < num_tables; spl_idx++) {
            uint64 insert_num = insert_base[spl_idx] + op_offset;
            if (test_is_done(done, spl_idx)) {
               continue;
            }
            splinter_handle *spl = spl_tables[spl_idx];
            char key[MAX_KEY_SIZE], data[MAX_MESSAGE_SIZE];

            timestamp ts;
            if (spl->cfg.use_stats) {
               ts = platform_get_timestamp();
            }
            test_key(key, test_cfg[spl_idx].key_type, insert_num,
                     thread_number, test_cfg[spl_idx].semiseq_freq,
                     splinter_key_size(spl), test_cfg[spl_idx].period);
            test_insert_data((data_handle *)data, 1, (char *)&insert_num,
                             8, splinter_message_size(spl), type);
            platform_log("%s: before splinter_insert, insert_num=%d\n", __func__, insert_num);
            platform_status rc = splinter_insert(spl, key, data);
            platform_assert_status_ok(rc);
            // post insert bookkeeping
            insert_cnt[spl_idx] += 1;
            if (insert_cnt[spl_idx] == NUM_OPS) {
               test_set_done(&done, spl_idx);
               if (test_all_done(done, num_tables)) {
                  goto out;
               }
            }
            if (spl->cfg.use_stats) {
               ts = platform_timestamp_elapsed(ts);
               if (ts > params->insert_stats.latency_max) {
                  params->insert_stats.latency_max = ts;
               }
            }
            // Throttle thread based on insert rate if needed.
            if (insert_rate != 0) {
               timestamp now = platform_get_timestamp();
               if (now <= next_check_time) {
                  num_inserts++;
                  if (num_inserts >= insert_rate) {
                     platform_sleep(next_check_time - now);
                  }
               } else {
                  // reset and check again after 10 msec.
                  num_inserts = 0;
                  next_check_time = now + (USEC_TO_NSEC(10000));
               }
            }
         }
      }
   }
out:
   params->rc = STATUS_OK;
   platform_free(platform_get_heap_id(), insert_cnt);
   platform_free(platform_get_heap_id(), insert_base);
   for (uint64 i = 0; i < num_tables; i++) {
      splinter_handle *spl = spl_tables[i];
      splinter_perform_tasks(spl);
   }
   //task_clear_threadid(params->ts, platform_get_tid());
   platform_log("%s is exiting\n", __func__);
}

static void
verify_tuple(splinter_handle *spl,
             uint64           lookup_num,
             char            *key,
             const char      *data,
             char            *expected_data,
             size_t           data_size,
             bool             expected_found,
             bool             found)
{
   if (found != expected_found) {
      char key_str[128];
      splinter_key_to_string(spl, key, key_str);
      platform_default_log("(%2lu) key %lu (%s): found %d (expected:%d)\n",
                           platform_get_tid(), lookup_num, key_str, found,
                           expected_found);
      splinter_print_lookup(spl, key);
      platform_assert(0);
   }
   if (found && expected_data) {
      char data_str[128];
      test_insert_data((data_handle *)expected_data, 1, (char *)&lookup_num,
                       sizeof(lookup_num), data_size, MESSAGE_TYPE_INSERT);
      if (memcmp(expected_data, data, data_size) != 0) {
         splinter_message_to_string(spl, data, data_str);
         platform_log("key found with data: %s\n", data_str);
         platform_assert(0);
      }
   }
}

void
test_splinter_lookup_helper(void *arg)
{
   test_splinter_thread_params *params = (test_splinter_thread_params *)arg;
   const test_config           *test_cfg       = params->test_cfg;
   const uint64                *total_ops      = params->total_ops;
   uint64                      *curr_op        = params->curr_op;
   uint64                       op_granularity = params->op_granularity;
   uint64                       thread_number  = params->thread_number;
   bool                         expected_found = params->expected_found;
   uint8                        num_tables     = params->num_tables;
   splinter_handle            **spl_tables     = params->spl;

   platform_assert(num_tables <= 8);
   uint64 *lookup_base = TYPED_ARRAY_ZALLOC(platform_get_heap_id(),
                                            lookup_base, num_tables);
   uint64 *lookup_cnt = TYPED_ARRAY_ZALLOC(platform_get_heap_id(),
                                            lookup_cnt, num_tables);
   uint8 done = 0;

   while (1) {
      for (uint8 spl_idx = 0; spl_idx < num_tables; spl_idx++) {
         if (test_is_done(done, spl_idx))
            continue;
         platform_throttled_error_log(DEFAULT_THROTTLE_INTERVAL_SEC,
               PLATFORM_CR"lookups %3lu%% complete for table %u\n",
               lookup_base[spl_idx] / (total_ops[spl_idx] / 100), spl_idx);
         lookup_base[spl_idx] = __sync_fetch_and_add(&curr_op[spl_idx], op_granularity);
         if (lookup_base[spl_idx] >= total_ops[spl_idx])
            test_set_done(&done, spl_idx);
         if (test_all_done(done, num_tables))
            goto out;
      }
      for (uint64 op_offset = 0; op_offset != op_granularity; op_offset++) {
         uint8 spl_idx;
         for (spl_idx = 0; spl_idx < num_tables; spl_idx++) {
            if (test_is_done(done, spl_idx))
               continue;
            splinter_handle *spl = spl_tables[spl_idx];
            uint64 lookup_num = lookup_base[spl_idx] + op_offset;
            timestamp ts;

            {
               platform_status rc;
               char key[MAX_KEY_SIZE], data[MAX_MESSAGE_SIZE];
               bool found;

               test_key(key, test_cfg[spl_idx].key_type, lookup_num,
                        thread_number, test_cfg[spl_idx].semiseq_freq,
                        splinter_key_size(spl), test_cfg[spl_idx].period);
               ts = platform_get_timestamp();
               platform_log("splinter_lookup lookup_num=%d\n", lookup_num);
               rc = splinter_lookup(spl, key, data, &found);
               ts = platform_timestamp_elapsed(ts);
               if (ts > params->lookup_stats[SYNC_LU].latency_max) {
                  params->lookup_stats[SYNC_LU].latency_max = ts;
               }
               platform_assert(SUCCESS(rc));
               verify_tuple(spl, lookup_num, key, data, NULL, 0, expected_found,
                            found);

               lookup_cnt[spl_idx] += 1;
               if (lookup_cnt[spl_idx] == NUM_OPS) {
                  test_set_done(&done, spl_idx);
                  if (test_all_done(done, num_tables)) {
                     goto out;
                  }
               }
            }
         }
      }
      for (uint8 spl_idx = 0; spl_idx < num_tables; spl_idx++) {
         if (test_is_done(done, spl_idx))
            continue;
         splinter_handle *spl = spl_tables[spl_idx];
      }
   }
out:
   platform_log("%s after out\n", __func__);
   params->rc = STATUS_OK;
   platform_free(platform_get_heap_id(), lookup_cnt);
   platform_free(platform_get_heap_id(), lookup_base);
   //task_clear_threadid(params->ts, platform_get_tid());
}

void
test_splinter_range_thread(void *arg)
{
   test_splinter_thread_params *params = (test_splinter_thread_params *)arg;

   splinter_handle ** spl_tables     = params->spl;
   const test_config *test_cfg       = params->test_cfg;
   const uint64 *     total_ops      = params->total_ops;
   uint64 *           curr_op        = params->curr_op;
   uint64             op_granularity = params->op_granularity;
   uint64             thread_number  = params->thread_number;
   uint64             range_min      = params->range_min;
   uint64             range_max      = params->range_max;
   uint8              num_tables     = params->num_tables;
   uint64             tuple_size;

   platform_assert(num_tables <= 8);
   uint64 *range_base =
      TYPED_ARRAY_ZALLOC(platform_get_heap_id(), range_base, num_tables);

   uint64 *range_cnt = TYPED_ARRAY_ZALLOC(platform_get_heap_id(),
                                            range_cnt, num_tables);

   uint8 done = 0;

   while (1) {
#if 0
      for (uint8 spl_idx = 0; spl_idx < num_tables; spl_idx++) {
         if (test_is_done(done, spl_idx))
            continue;
         platform_throttled_error_log(
            DEFAULT_THROTTLE_INTERVAL_SEC,
            PLATFORM_CR "range lookups %3lu%% complete for table %u",
            range_base[spl_idx] / (total_ops[spl_idx] / 100),
            spl_idx);
         range_base[spl_idx] =
            __sync_fetch_and_add(&curr_op[spl_idx], op_granularity);
         if (range_base[spl_idx] >= total_ops[spl_idx])
            test_set_done(&done, spl_idx);
         if (test_all_done(done, num_tables))
            goto out;
      }
#endif
      for (uint64 op_offset = 0; op_offset != op_granularity; op_offset++) {
         for (uint8 spl_idx = 0; spl_idx < num_tables; spl_idx++) {
            if (test_is_done(done, spl_idx))
               continue;
            splinter_handle *spl = spl_tables[spl_idx];
            tuple_size = splinter_key_size(spl) + splinter_message_size(spl);
            char *range_output = TYPED_ARRAY_MALLOC(
               platform_get_heap_id(), range_output, range_max * tuple_size);
            platform_assert(range_output);

            char   start_key[MAX_KEY_SIZE];
            uint64 range_num = range_base[spl_idx] + op_offset;
            test_key(start_key,
                     test_cfg[spl_idx].key_type,
                     range_num,
                     thread_number,
                     test_cfg[spl_idx].semiseq_freq,
                     splinter_key_size(spl),
                     test_cfg[spl_idx].period);
            uint64 range_tuples = test_range(range_num, range_min, range_max);
            uint64 returned_tuples;
            platform_status rc = splinter_range(
               spl, start_key, range_tuples, &returned_tuples, range_output);
             platform_log("range lookup tuples_returned=%ld\n", returned_tuples);
            // post range lookup bookkeeping
            range_cnt[spl_idx] += 1;
            if (range_cnt[spl_idx] == NUM_OPS) {
               test_set_done(&done, spl_idx);
               if (test_all_done(done, num_tables)) {
                  goto out;
               }
            }
            platform_assert_status_ok(rc);
            platform_free(platform_get_heap_id(), range_output);
         }
      }
   }
out:
   params->rc = STATUS_OK;
   platform_free(platform_get_heap_id(), range_base);
}

static platform_status
test_splinter_create_tables(splinter_handle  ***spl_handles,
                            splinter_config    *cfg,
                            allocator          *al,
                            cache              *cc[],
                            task_system        *ts,
                            platform_heap_id    hid,
                            uint8               num_tables,
                            uint8               num_caches)
{
   uint32 size = sizeof(splinter_handle *) * num_tables;
   splinter_handle **spl_tables;
   spl_tables = platform_aligned_malloc(hid, PLATFORM_CACHELINE_SIZE, size);
   if (spl_tables == NULL) {
      return STATUS_NO_MEMORY;
   }

   for (uint8 spl_idx = 0; spl_idx < num_tables; spl_idx++) {
      cache *cache_to_use = num_caches > 1 ? cc[spl_idx] : *cc;
      spl_tables[spl_idx] =
         splinter_create(&cfg[spl_idx], al, cache_to_use, ts,
                         test_generate_allocator_root_id(), hid);
      platform_log("%s: root_addr=%d\n", __func__, spl_tables[spl_idx]->root_addr);
      if (spl_tables[spl_idx] == NULL) {
         for (uint8 del_idx = 0; del_idx < spl_idx; del_idx++) {
            splinter_destroy(spl_tables[del_idx]);
         }
         platform_free(hid, spl_tables);
         return STATUS_NO_MEMORY;
      }
   }
   *spl_handles = spl_tables;
   platform_log("%s is called\n", __func__);
   return STATUS_OK;
}

static void
test_splinter_destroy_tables(splinter_handle  **spl_tables,
                             platform_heap_id   hid,
                             uint8              num_tables)
{
   for (uint8 spl_idx = 0; spl_idx < num_tables; spl_idx++) {
      platform_log("%s is called\n", __func__);
      splinter_destroy(spl_tables[spl_idx]);
      platform_log("%s is called\n", __func__);
   }
   platform_free(hid, spl_tables);
}

void insert_thread(void *arg)
{
   test_splinter_insert_helper(arg);
}

platform_status
test_splinter_perf(splinter_config  *cfg,
                   test_config      *test_cfg,
                   allocator        *al,
                   cache            *cc[],
                   uint64            num_insert_threads,
                   uint64            num_lookup_threads,
                   uint64            num_range_threads,
                   uint32            max_async_inflight,
                   task_system      *ts,
                   platform_heap_id  hid,
                   uint8             num_tables,
                   uint8             num_caches,
                   uint64            insert_rate)
{
   platform_log("splinter_test: splinter performance test started with %d\
                tables\n", num_tables);
   splinter_handle **spl_tables;
   platform_status rc;

   rc = test_splinter_create_tables(&spl_tables, cfg, al, cc, ts, hid,
                                    num_tables, num_caches);

   if (!SUCCESS(rc)) {
      platform_error_log("Failed to create splinter table(s): %s\n",
                         platform_status_to_string(rc));
      return rc;
   }

   uint64 tuple_size, num_inserts;
   uint64 *per_table_inserts = TYPED_ARRAY_MALLOC(hid, per_table_inserts,
                                                  num_tables);
   uint64 *per_table_ranges = TYPED_ARRAY_MALLOC(hid, per_table_ranges,
                                                 num_tables);
   uint64 *curr_op = TYPED_ARRAY_ZALLOC(hid, curr_op, num_tables);
   uint64 total_inserts = 0;

   for (uint8 i = 0; i < num_tables; i++) {
      tuple_size = cfg[i].data_cfg->key_size + cfg[i].data_cfg->message_size;
      num_inserts = test_cfg[i].tree_size / tuple_size;
      if (test_cfg[i].key_type == TEST_PERIODIC) {
         test_cfg[i].period = num_inserts;
         num_inserts *= test_cfg[i].num_periods;
      }
      per_table_inserts[i] = ROUNDUP(num_inserts, TEST_INSERT_GRANULARITY);
      total_inserts += per_table_inserts[i];
   }

   uint64 num_threads = num_insert_threads;

   if (num_lookup_threads > num_threads) {
      num_threads = num_lookup_threads;
   }
   if (num_range_threads > num_threads) {
      num_threads = num_range_threads;
   }

   test_splinter_thread_params *params = TYPED_ARRAY_ZALLOC(hid, params,
                                                            num_threads);
   for (uint64 i = 0; i < num_threads; i++) {
      params[i].spl            = spl_tables;
      params[i].test_cfg       = test_cfg;
      params[i].total_ops      = per_table_inserts;
      params[i].curr_op        = curr_op;
      params[i].op_granularity = TEST_INSERT_GRANULARITY;
      params[i].thread_number  = i;
      params[i].message_type   = MESSAGE_TYPE_INSERT;
      params[i].expected_found = TRUE;
      params[i].num_tables     = num_tables;
      params[i].ts             = ts;
      params[i].insert_rate    = insert_rate / num_insert_threads;
   }

   thread_invoke **insert_threads_to_create = TYPED_ARRAY_ZALLOC(hid, insert_threads_to_create, num_insert_threads);

   uint64 start_time = platform_get_timestamp();

   ////////////////// Insert /////////////////////////
   for (uint64 i = 0; i < num_insert_threads; i++) {
      insert_threads_to_create[i] = TYPED_ZALLOC(hid, insert_threads_to_create[i]);
      platform_status ret;
      ret = task_thread_create("insert_thread",
                               insert_thread,
                               &params[i],
                               splinter_get_scratch_size(),
                               ts,
                               hid,
                               &params[i].thread,
                               insert_threads_to_create[i]);

      platform_log("%s is done\n", __func__);
      if (!SUCCESS(ret)) {
         return ret;
      }
   }
   for (uint64 i = 0; i < num_insert_threads; i++) {
      platform_thread_join(params[i].thread);
      platform_free(hid, insert_threads_to_create[i]);
   }
   platform_free(hid, insert_threads_to_create);

   for (uint64 i = 0; i < num_tables; i++) {
      task_wait_for_completion(ts);
   }

   ZERO_CONTENTS_N(curr_op, num_tables);

   thread_invoke **lookup_threads_to_create = TYPED_ARRAY_ZALLOC(hid, lookup_threads_to_create, num_lookup_threads);
   //////////////////// Lookup ///////////////////////
   for (uint64 i = 0; i < num_lookup_threads; i++) {
      lookup_threads_to_create[i] = TYPED_ZALLOC(hid, lookup_threads_to_create[i]);
      platform_status ret;
      ret = task_thread_create("lookup thread",
                               test_splinter_lookup_helper,
                               &params[i],
                               splinter_get_scratch_size(),
                               ts,
                               hid,
                               lookup_threads_to_create[i]);
      if (!SUCCESS(ret)) {
         return ret;
      }
   }
   for (uint64 i = 0; i < num_lookup_threads; i++) {
      platform_thread_join(params[i].thread);
      platform_free(hid, lookup_threads_to_create[i]);
   }
   platform_free(hid, lookup_threads_to_create);


   //////////////////// Range Lookup ///////////////////////
   for (uint64 i = 0; i < num_threads; i++) {
      params[i].total_ops      = per_table_ranges;
      params[i].op_granularity = TEST_RANGE_GRANULARITY;
      params[i].range_min      = 1;
      params[i].range_max      = 100;
   }

   thread_invoke **range_threads_to_create = TYPED_ARRAY_ZALLOC(hid, range_threads_to_create, nthreads);
   for (uint64 i = 0; i < num_range_threads; i++) {
      range_threads_to_create[i] = TYPED_ZALLOC(hid, range_threads_to_create[i]);
      platform_status ret;
      ret = task_thread_create("range thread",
                               test_splinter_range_thread,
                               &params[i],
                               splinter_get_scratch_size(),
                               ts,
                               hid,
                               &params[i].thread,
                              range_threads_to_create[i]);
      if (!SUCCESS(ret)) {
         return ret;
      }
   }
   for (uint64 i = 0; i < num_range_threads; i++) {
      platform_thread_join(params[i].thread);
      platform_free(hid, range_threads_to_create[i]);
   }
   platform_free(hid, range_threads_to_create);

destroy_splinter:
   test_splinter_destroy_tables(spl_tables, hid, num_tables);
   platform_free(hid, params);
   platform_free(hid, curr_op);
   platform_free(hid, per_table_ranges);
   platform_free(hid, per_table_inserts);
   return rc;
}

static void
usage(const char *argv0) {
   platform_error_log("Usage:\n"
    "\t%s\n"
    "\t%s --perf --max-async-inflight [num] --num-insert-threads [num]\n"
    "\t   --num-lookup-threads [num] --num-range-lookup-threads [num]\n"
    "\t%s --delete --max-async-inflight [num] --num-insert-threads [num]\n"
    "\t   --num-lookup-threads [num] --num-range-lookup-threads [num]\n"
    "\t%s --seq-perf --max-async-inflight [num] --num-insert-threads [num]\n"
    "\t   --num-lookup-threads [num] --num-range-lookup-threads [num]\n"
    "\t%s --semiseq-perf --max-async-inflight [num] --num-insert-threads [num]\n"
    "\t   --num-lookup-threads [num] --num-range-lookup-threads [num]\n"
    "\t%s --functionality NUM_INSERTS CORRECTNESS_CHECK_FREQUENCY\n"
    "\t   --max-async-inflight [num]\n"
    "\t%s --num-tables (number of tables to use for test)\n"
    "\t%s --cache-per-table\n"
    "\t%s --parallel-perf --max-async-inflight [num] --num-pthreads [num] --lookup-positive-percent [num] --seed [num]\n"
    "\t%s --num-bg-threads (number of background threads)\n"
    "\t%s --insert-rate (inserts_done_by_all_threads in a second)\n",
    argv0,
    argv0,
    argv0,
    argv0,
    argv0,
    argv0,
    argv0,
    argv0,
    argv0,
    argv0,
    argv0);
   test_config_usage();
   config_usage();
}

static int
splinter_test_parse_perf_args(char ***argv,
                              int *argc,
                              uint32 *max_async_inflight,
                              uint32 *num_insert_threads,
                              uint32 *num_lookup_threads,
                              uint32 *num_range_lookup_threads,
                              uint32 *num_pthreads,
                              uint8  *lookup_positive_pct)
{
   if (*argc > 1 && strncmp((*argv)[0], "--max-async-inflight",
                        sizeof("--max-async-inflight")) == 0) {
      if (!try_string_to_uint32((*argv)[1], max_async_inflight)) {
         return -1;
      }
      if (*max_async_inflight > TEST_MAX_ASYNC_INFLIGHT) {
         return -1;
      }
      *argc -= 2;
      *argv += 2;
   }
   if (*argc > 1 && strncmp((*argv)[0], "--num-insert-threads",
                        sizeof("--num-insert-threads")) == 0) {
      if (!try_string_to_uint32((*argv)[1], num_insert_threads)) {
         return -1;
      }
      *argc -= 2;
      *argv += 2;
   }
   if (*argc > 1 && strncmp((*argv)[0], "--num-lookup-threads",
                        sizeof("--num-lookup-threads")) == 0) {
      if (!try_string_to_uint32((*argv)[1], num_lookup_threads)) {
         return -1;
      }
      *argc -= 2;
      *argv += 2;
   }
   if (*argc > 1 && strncmp((*argv)[0], "--num-range-lookup-threads",
                        sizeof("--num-range-lookup-threads")) == 0) {
      if (!try_string_to_uint32((*argv)[1], num_range_lookup_threads)) {
         return -1;
      }
      *argc -= 2;
      *argv += 2;
   }
   if (*argc > 1 && strncmp((*argv)[0], "--num-pthreads",
                        sizeof("--num-pthreads")) == 0) {
      if (!try_string_to_uint32((*argv)[1], num_pthreads)) {
         return -1;
      }
      *argc -= 2;
      *argv += 2;
   }
   if (*argc > 1 && strncmp((*argv)[0], "--lookup-positive-percent",
                        sizeof("--lookup-positive-percent")) == 0) {
      if (!try_string_to_uint8((*argv)[1], lookup_positive_pct)) {
         return -1;
      }
      *argc -= 2;
      *argv += 2;
   }

   return 0;
}

int
splinter_test_insert_lookup_threaded(int argc, char *argv[])
{
   io_config             io_cfg;
   rc_allocator_config   al_cfg;
   shard_log_config      log_cfg;
   int                   config_argc;
   char                **config_argv;
   test_type             test;
   platform_status       rc;
   uint64                seed = 0;
   uint64                test_ops;
   uint64                correctness_check_frequency;
   // Max async IOs inflight per-thread
   uint32                num_insert_threads, num_lookup_threads;
   uint32                num_range_lookup_threads, max_async_inflight;
   uint32                num_pthreads = 0;
   uint8                 num_tables = 1;
   bool                  cache_per_table = FALSE;
                         // no bg threads by default.
   uint8                 num_bg_threads[NUM_TASK_TYPES] = { 0 };
   uint64                insert_rate = 0; // no rate throttling by default.
   task_system          *ts;
   uint8                 lookup_positive_pct = 0;

   // Defaults
   num_insert_threads = num_lookup_threads = num_range_lookup_threads = 1;
   max_async_inflight = 64;
   /*
    * 1. Parse splinter_test options, see usage()
    */
   platform_log("argv[1]=%s\n", argv[1]);
   if (argc > 1 && strncmp(argv[1], "--perf", sizeof("--perf")) == 0) {
      test = perf;
      config_argc = argc - 2;
      config_argv = argv + 2;
      num_insert_threads = 14;
      num_lookup_threads = 20;
      num_range_lookup_threads = 10;
   } else if (argc > 1 && strncmp(argv[1],
            "--delete", sizeof("--delete")) == 0) {
      test = delete;
      config_argc = argc - 2;
      config_argv = argv + 2;
      num_insert_threads = 14;
   } else if (argc > 1 && strncmp(argv[1],
            "--seq-perf", sizeof("--seq-perf")) == 0) {
      test = seq_perf;
      config_argc = argc - 2;
      config_argv = argv + 2;
   } else if (argc > 1 && strncmp(argv[1],
            "--semiseq-perf", sizeof("--semiseq-perf")) == 0) {
      test        = semiseq_perf;
      config_argc = argc - 2;
      config_argv = argv + 2;
   } else if (argc > 1 && strncmp(argv[1],
            "--parallel-perf", sizeof("--parallel-perf")) == 0) {
      test        = parallel_perf;
      config_argc = argc - 2;
      config_argv = argv + 2;
      num_pthreads = 10;
      lookup_positive_pct = 50;
   } else if (argc > 1 && strncmp(argv[1],
            "--functionality", sizeof("--functionality")) == 0) {
      if (argc < 4) {
         usage(argv[0]);
         return -1;
      }
      test = functionality;
      if (0
          || !try_string_to_uint64(argv[2], &test_ops)
          || !try_string_to_uint64(argv[3], &correctness_check_frequency))
      {
         usage(argv[0]);
         return -1;
      }
      config_argc = argc - 4;
      config_argv = argv + 4;
   } else if (argc > 1 && strncmp(argv[1],
            "--periodic", sizeof("--periodic")) == 0) {
      test        = periodic;
      config_argc = argc - 2;
      config_argv = argv + 2;
      num_insert_threads = 14;
      num_lookup_threads = 0;
      num_range_lookup_threads = 0;
   } else {
      test = basic;
      config_argc = argc - 1;
      config_argv = argv + 1;
   }
   if (config_argc > 0 && strncmp(config_argv[0], "--num-tables",
                                  sizeof("--num-tables")) == 0) {
      if (config_argc < 2) {
         usage(argv[0]);
         return -1;
      }
      if (!try_string_to_uint8(config_argv[1], &num_tables)) {
         usage(argv[0]);
         return -1;
      }
      config_argc -= 2;
      config_argv += 2;
   }
   if (config_argc > 0 && strncmp(config_argv[0], "--cache-per-table",
                                  sizeof("--cache-per-table")) == 0) {
      cache_per_table = TRUE;
      config_argc -= 1;
      config_argv += 1;
   }
   if (config_argc > 0 && strncmp(config_argv[0], "--num-bg-threads",
                                 sizeof("--num-bg-threads")) == 0) {
      if (!try_string_to_uint8(config_argv[1], &num_bg_threads[TASK_TYPE_NORMAL])) {
         usage(argv[0]);
         return -1;
      }
      config_argc -= 2;
      config_argv += 2;
   }
   if (config_argc > 0 && strncmp(config_argv[0], "--num-memtable-bg-threads",
                                 sizeof("--num-bg-threads")) == 0) {
      if (!try_string_to_uint8(config_argv[1], &num_bg_threads[TASK_TYPE_MEMTABLE])) {
         usage(argv[0]);
         return -1;
      }
      config_argc -= 2;
      config_argv += 2;
   }

   if (splinter_test_parse_perf_args(&config_argv, &config_argc,
                                     &max_async_inflight,
                                     &num_insert_threads,
                                     &num_lookup_threads,
                                     &num_range_lookup_threads,
                                     &num_pthreads,
                                     &lookup_positive_pct) != 0) {
      usage(argv[0]);
      return -1;
   }

   if (config_argc > 0 && strncmp(config_argv[0], "--insert-rate",
                                  sizeof("--insert-rate")) == 0) {
      if (config_argc < 2) {
         usage(argv[0]);
         return -1;
      }

      if (!try_string_to_uint64(config_argv[1], &insert_rate)) {
         usage(argv[0]);
         return -1;
      }

      config_argc -= 2;
      config_argv += 2;
   }

   /*
    * Allocate 1 GiB for each cache, or 0.5 GiB for each splinter table,
    * whichever is greater.
    * Heap capacity should be within [2 * GiB, UINT32_MAX].
    */
   uint8 num_caches = cache_per_table ? num_tables : 1;
   uint64 heap_capacity = MAX(1024 * MiB * num_caches, 512 * MiB * num_tables);
   heap_capacity = MIN(heap_capacity, UINT32_MAX);
   heap_capacity = MAX(heap_capacity, 2 * GiB);

   // Create a heap for io, allocator, cache and splinter
   platform_heap_handle hh;
   platform_heap_id hid;
   rc = platform_heap_create(platform_get_module_id(), heap_capacity, &hh,
                             &hid);
   platform_assert_status_ok(rc);

   /*
    * 2. Parse test_config options, see test_config_usage()
    */
   test_config *test_cfg = TYPED_ARRAY_MALLOC(hid, test_cfg, num_tables);
   for (uint8 i = 0; i < num_tables; i++) {
      test_config_set_defaults(test, &test_cfg[i]);
   }

   rc = test_config_parse(test_cfg, num_tables, &config_argc, &config_argv);

   if (!SUCCESS(rc)) {
      platform_error_log("splinter_test: failed to parse config: %s\n",
                         platform_status_to_string(rc));
      usage(argv[0]);
      goto heap_destroy;
   }

   /*
    * 3. Parse splinter_config options, see config_usage()
    */
   splinter_config *splinter_cfg = TYPED_ARRAY_MALLOC(hid, splinter_cfg,
                                                      num_tables);
   data_config *data_cfg = TYPED_ARRAY_MALLOC(hid, data_cfg, num_tables);
   clockcache_config *cache_cfg = TYPED_ARRAY_MALLOC(hid, cache_cfg,
                                                     num_tables);

   platform_log("%s is called before test_parse_args_n\n", __func__);
   rc = test_parse_args_n(splinter_cfg, data_cfg, &io_cfg, &al_cfg, cache_cfg,
                          &log_cfg, &seed, num_tables, config_argc, config_argv);

   platform_log("%s is called after test_parse_args_n\n", __func__);
   platform_log("%s: max_memtables=%ld\n", __func__, splinter_cfg->mt_cfg.max_memtables);

   // if there are multiple cache capacity, cache_per_table needs to be TRUE
   bool multi_cap = FALSE;
   for (uint8 i = 0; i < num_tables; i++) {
      if (cache_cfg[i].capacity != cache_cfg[0].capacity) {
         multi_cap = TRUE;
         break;
      }
   }
   if (multi_cap && !cache_per_table) {
      platform_error_log("Multiple cache-capacity set but cache-per-table is "
                         "not set\n");
      rc = STATUS_BAD_PARAM;
   }
   if (!SUCCESS(rc)) {
      platform_error_log("splinter_test: failed to parse config: %s\n",
                         platform_status_to_string(rc));
      usage(argv[0]);
      goto cfg_free;
   }

   // Max active threads
   uint32 total_threads = num_lookup_threads;
   if (total_threads < num_insert_threads) {
      total_threads = num_insert_threads;
   }
   if (total_threads < num_pthreads) {
      total_threads = num_pthreads;
   }
   if (num_bg_threads[TASK_TYPE_NORMAL] != 0 &&
         num_bg_threads[TASK_TYPE_MEMTABLE] == 0) {
      num_bg_threads[TASK_TYPE_MEMTABLE] = num_tables;
   }
   for (task_type type = 0; type != NUM_TASK_TYPES; type++) {
      total_threads += num_bg_threads[type];
   }
   // Check if IO subsystem has enough reqs for max async IOs inflight
   if (io_cfg.async_queue_size < total_threads * max_async_inflight) {
      io_cfg.async_queue_size = ROUNDUP(total_threads * max_async_inflight, 32);
      platform_log("Bumped up IO queue size to %lu\n", io_cfg.async_queue_size);
   }
   if (io_cfg.kernel_queue_size < total_threads * max_async_inflight) {
      io_cfg.kernel_queue_size = ROUNDUP(total_threads * max_async_inflight,
                                         32);
      platform_log("Bumped up IO queue size to %lu\n", io_cfg.kernel_queue_size);
   }

   platform_io_handle *io = TYPED_MALLOC(hid, io);
   platform_assert(io != NULL);
   platform_log("%s before io_handle_init io_cfg.filename=%s, io_cfg->flags=%d\n", __func__, io_cfg.filename, io_cfg.flags);
   rc = io_handle_init(io, &io_cfg, hh, hid);
   if (!SUCCESS(rc)) {
      goto io_free;
   }
   platform_log("%s after io_handle_init\n", __func__);

   bool use_bg_threads = num_bg_threads[TASK_TYPE_NORMAL] != 0;

   rc = test_init_splinter(hid, io, &ts, splinter_cfg->use_stats,
         use_bg_threads, num_bg_threads);
   if (!SUCCESS(rc)) {
      platform_error_log("Failed to init splinter state: %s\n",
                         platform_status_to_string(rc));
      goto handle_deinit;
   }

   rc_allocator al;
   rc_allocator_init(&al, &al_cfg, (io_handle *)io, hh, hid,
                     platform_get_module_id());

   platform_error_log("Running splinter_test with %d caches\n", num_caches);
   clockcache *cc = TYPED_ARRAY_MALLOC(hid, cc, num_caches);
   platform_assert(cc != NULL);
   for (uint8 idx = 0; idx < num_caches; idx++) {
      rc = clockcache_init(&cc[idx], &cache_cfg[idx], (io_handle *)io,
                           (allocator *)&al, "test", ts, hh, hid,
                           platform_get_module_id());
      platform_assert_status_ok(rc);
   }
   allocator *alp = (allocator *)&al;

   // Allocate an array of cache pointers to pass around.
   cache **caches = TYPED_ARRAY_MALLOC(hid, caches, num_caches);
   platform_assert(caches != NULL);
   for (uint8 i = 0; i < num_caches; i++) {
      caches[i] = (cache *)&cc[i];
   }

   switch (test) {
      case seq_perf:
         rc = test_splinter_perf(splinter_cfg, test_cfg, alp, caches,
                                 num_insert_threads, num_lookup_threads,
                                 num_range_lookup_threads, max_async_inflight,
                                 ts, hid, num_tables, num_caches,
                                 insert_rate);
         platform_assert(SUCCESS(rc));
         break;
      default:
         platform_assert(0);
   }

   for (uint8 idx = 0; idx < num_caches; idx++) {
      clockcache_deinit(&cc[idx]);
   }
   platform_free(hid, caches);
   platform_free(hid, cc);
   rc_allocator_deinit(&al);
   test_deinit_splinter(hid, ts);
handle_deinit:
   io_handle_deinit(io);
io_free:
   platform_free(hid, io);
cfg_free:
   platform_free(hid, cache_cfg);
   platform_free(hid, data_cfg);
   platform_free(hid, splinter_cfg);
   platform_free(hid, test_cfg);
heap_destroy:
   platform_heap_destroy(&hh);
   platform_log("%s is done\n", __func__);
   return SUCCESS(rc)? 0 : -1;
}
