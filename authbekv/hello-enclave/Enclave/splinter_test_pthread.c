#include "platform.h"

#include "trunk.h"
#include "btree.h"
#include "merge.h"
#include "functional/test.h"
#include "allocator.h"
#include "rc_allocator.h"
#include "cache.h"
#include "clockcache.h"
#include "splinterdb/data.h"
#include "task.h"
#include "functional/test_functionality.h"
#include "util.h"
#include "functional/splinter_test.h"
#include "functional/test_async.h"

#include "functional/random.h"
#include "poison.h"

extern void authbekv_sleep();

void hello(void *arg)
{
   platform_default_log("hello is called\n");
}


int splinter_test_pthread(int argc, char *argv[])
{
   // Create a heap for io, allocator, cache and splinter
   uint64 heap_capacity = 16 * MiB;
   platform_heap_handle hh;
   platform_heap_id hid;
   platform_status rc;
   platform_thread     thread;

   rc = platform_heap_create(platform_get_module_id(), heap_capacity, &hh,
                             &hid);
   platform_assert_status_ok(rc);

   
   rc = platform_thread_create(&thread, FALSE, hello, NULL, hid);
   
   platform_thread_join(thread);

   return SUCCESS(rc)? 0 : -1;
}


int splinter_test_pthread_ts(int argc, char *argv[])
{
/*
   data_config         data_cfg;
   io_config           io_cfg;
   rc_allocator_config al_cfg;
   clockcache_config   cache_cfg;
   shard_log_config    log_cfg;
   int                 config_argc = argc - 1;
   char **             config_argv = argv + 1;
   platform_status     rc;
   task_system *       ts;
   bool                benchmark = FALSE, async = FALSE;
   uint64              seed;
   platform_thread    thread;


   if (argc > 1) {
      if (strncmp(argv[1], "--perf", sizeof("--perf")) == 0) {
         benchmark = TRUE;
         config_argc--;
         config_argv++;
      } else if (strncmp(argv[1], "--async", sizeof("--async")) == 0) {
         async = TRUE;
         config_argc--;
         config_argv++;
      }
   }

   platform_default_log("\nStarted splinter_test_pthread_ts!!\n");

   // Create a heap for io, allocator, cache and splinter
   platform_heap_handle hh;
   platform_heap_id     hid;
   rc = platform_heap_create(platform_get_module_id(), 1 * GiB, &hh, &hid);
   platform_assert_status_ok(rc);

   trunk_config *splinter_cfg = TYPED_MALLOC(hid, splinter_cfg);
   rc                         = test_parse_args(splinter_cfg,
                        &data_cfg,
                        &io_cfg,
                        &al_cfg,
                        &cache_cfg,
                        &log_cfg,
                        &seed,
                        config_argc,
                        config_argv);

   if (!SUCCESS(rc)) {
      platform_error_log("splinter_test_pthread: failed to parse config: %s\n",
                         platform_status_to_string(rc));
      goto cleanup;
   }

   if (al_cfg.page_capacity < 5 * cache_cfg.page_capacity) {
      platform_error_log("splinter_test_pthread: disk capacity must be at least 5 times "
                         "cache capacity\n");
      rc = STATUS_BAD_PARAM;
      goto cleanup;
   }

   platform_io_handle *io = TYPED_MALLOC(hid, io);
   platform_assert(io != NULL);
   rc = io_handle_init(io, &io_cfg, hh, hid);
   if (!SUCCESS(rc)) {
      goto free_iohandle;
   }

   uint8 num_bg_threads[NUM_TASK_TYPES] = {0}; // no bg threads
   rc                                   = test_init_splinter(
      hid, io, &ts, splinter_cfg->use_stats, FALSE, num_bg_threads);
   if (!SUCCESS(rc)) {
      platform_error_log("Failed to init splinter state: %s\n",
                         platform_status_to_string(rc));
      goto deinit_iohandle;
   }
*/
   thread_invoke* thread_to_create = TYPED_ZALLOC(hid, threads_to_create);
   rc = task_thread_create("hello",
                           hello,
                           NULL,
                           0,
                           ts,
                           hid,
                           &thread,
                           thread_to_create); 

   platform_thread_join(thread);
   platform_free(hid, thread_to_create);
   test_deinit_splinter(hid, ts);
   rc = STATUS_OK;


deinit_iohandle:
   io_handle_deinit(io);
free_iohandle:
   platform_free(hid, io);
cleanup:
   platform_free(hid, splinter_cfg);
   platform_heap_destroy(&hh);

   return SUCCESS(rc) ? 0 : -1;
}

