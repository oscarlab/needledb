#include "Enclave_u.h"
#include "sgx_urts.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>

#include <sys/types.h>
#include <unistd.h>
#include <fcntl.h>
#include <libaio.h>
#include <time.h>

#include "allocator.h"
#include "cache.h"
#include "clockcache.h"
#include "splinterdb/data.h"
#include "platform.h"
#include "functional/random.h"
#include "rc_allocator.h"
#include "sgx_urts.h"

#include "task.h"
#include "functional/test.h"
#include "util.h"
#include "timer_dev.h"
#include "async.h"
#ifndef SGX1_OPTIMIZED
#include "mpmc.h"
#include "x86intrin.h"
#endif // !SGX1_OPTIMIZED

extern sgx_enclave_id_t global_eid;
extern void print_hex(const char *buf, int length, int width, int error);

#define AUTHBEKV_MAX_SPLINTERS 1
#define CC_DEFAULT_MAX_IO_EVENTS 32
#define LAIO_HAND_BATCH_SIZE 32

#ifdef SGX1_OPTIMIZED
#define NUM_ENCLAVE_THREADS MAX_THREADS
static char *ocall_pread_buffers[NUM_ENCLAVE_THREADS];
static uint64 ocall_pread_buffer_sizes[NUM_ENCLAVE_THREADS];
#endif // SGX1_OPTIMIZED

static data_config          *g_data_cfg;
static io_config             g_io_cfg;
static rc_allocator_config   g_al_cfg;
static clockcache_config     g_cache_cfg;
static shard_log_config      g_log_cfg;

static clockcache           *g_cc;
static rc_allocator          g_al;
static platform_heap_handle  g_hh;
static platform_heap_id      g_hid;
static task_system          *g_ts;
static platform_io_handle   *g_io;
static trunk_config         *g_splinter_cfg;
static test_message_generator g_gen;

/////////////////////////////////////////////
/////////////// Metrics /////////////////////
/////////////////////////////////////////////
static uint64 read_count;
static uint64 read_time_ns;

/////////////////////////////////////////////
/////////////// async /////////////////////
/////////////////////////////////////////////
typedef struct io_async_req authbekv_io_async_req;

typedef struct {
   cache_async_ctxt    ctxt;
   platform_semaphore *sema;
} authbekv_async_ctxt;

typedef struct {
   cache *             cc;                      // IN
   clockcache_config  *cfg;                     // IN
   task_system *       ts;                      // IN
   platform_heap_id    hid;                     // IN
   uint64              req_ptr;                 // IN
   uint64              callback_code;           // IN
   uint64 *            addr_arr;                // IN array of page addrs
   bool *              was_async_arr;
   uint64              num_pages;               // IN #of pages to get
   page_handle **      handle_arr;              // page handles
   authbekv_async_ctxt* ctxt;                   // async_get() contexts
   platform_semaphore  batch_sema;              // batch semaphore
} async_param;

#ifdef SGX1_OPTIMIZED
static async_write_param* g_async_write_param_per_thread[MAX_THREADS];
#else // !SGX1_OPTIMIZED
typedef struct {
   struct iocb    iocb;         // laio callback
   struct iocb   *iocb_p;       // laio callback pointer
   uint64         number;       // The index - enqueue this into response queue
} PLATFORM_CACHELINE_ALIGNED async_write_param;

#define DEFAULT_NUM_QUEUE_ENTRIES 1024
// Thread limits for the enclave profiles (ENCLAVE_PROFILE in the
// Makefile). NUM_ENCLAVE_THREADS is the setup thread plus the YCSB threads.
#ifdef NEEDLEDB_EPC_PROFILE
// EPC-pressure experiment: Enclave/Enclave.epc.config.xml (356 MiB, 5 TCS).
#define NEEDLEDB_ENCLAVE_PROFILE_NAME "epc"
#define NUM_ENCLAVE_THREADS 5
#define DEFAULT_CONCURRENT_ENCLAVE_THREADS 4
#define DEFAULT_NUM_ASYNC_WORKER 1
#else
// Experiments that include TWEEZER: Enclave/Enclave.tweezer.config.xml
// (356 MiB, 20 TCS). All other experiments: Enclave/Enclave.config.xml
// (8 GiB, 20 TCS).
#ifdef NEEDLEDB_TWEEZER_PROFILE
#define NEEDLEDB_ENCLAVE_PROFILE_NAME "tweezer"
#else
#define NEEDLEDB_ENCLAVE_PROFILE_NAME "default"
#endif
#define NUM_ENCLAVE_THREADS 17
#define DEFAULT_CONCURRENT_ENCLAVE_THREADS 16
#define DEFAULT_NUM_ASYNC_WORKER 2
#endif

#define ENCLAVE_CPUID_START 2
// Enclave threads take CPUs from ENCLAVE_CPUID_START on; pin the async
// workers after them.
#define ASYNC_WORKER_CPUID_START (ENCLAVE_CPUID_START + NUM_ENCLAVE_THREADS)
#define SYNC_WORKER_CPUID_START 20

static uint32              g_num_concurrent_enclave_threads = DEFAULT_CONCURRENT_ENCLAVE_THREADS;
static uint32              g_num_async_worker = DEFAULT_NUM_ASYNC_WORKER;
static uint32              g_num_queue_entries = DEFAULT_NUM_QUEUE_ENTRIES;
static volatile uint32     g_shutdown_flag;
static platform_thread     g_async_worker[MAX_THREADS];
static queue_entry         queue_entries[DEFAULT_NUM_QUEUE_ENTRIES];
static char*               queue_buffer;
static async_write_param   async_write_params[DEFAULT_NUM_QUEUE_ENTRIES];
static mpmc_queue_t*       submission_queue;
static mpmc_queue_t*       response_queue;
static mpmc_queue_t*       free_queue;
static struct timespec     timeout = {0, 0};
#endif // SGX1_OPTIMIZED


#define ASYNC_OP_READ (1)
#define ASYNC_OP_WRITE (0)

//////////////////////////////////////
#ifndef SGX1_OPTIMIZED
#define MAX_WORKER_THREADS 64
#ifdef NEEDLEDB_EPC_PROFILE
#define DEFAULT_WORKER_THREADS 4
#else
#define DEFAULT_WORKER_THREADS 16
#endif
static uint32 g_num_worker_threads = DEFAULT_WORKER_THREADS;
static per_thread_request *g_slots[NUM_ENCLAVE_THREADS];
static volatile uint32 g_shutdown_flag;
static platform_thread g_untrusted_workers[MAX_WORKER_THREADS];
static worker_thread_arg g_untrusted_worker_args[MAX_WORKER_THREADS];
static uint32 g_slot_count;

void pin_thread_to_cpu(int cpu_id) {
#ifdef __linux__
   const int min_cpu = 0;
   const int max_cpu = 35;
   const int cpu_count = max_cpu - min_cpu + 1;

   int target_cpu = cpu_id;
   if (target_cpu < min_cpu || target_cpu > max_cpu) {
      target_cpu = min_cpu + (((target_cpu - min_cpu) % cpu_count) + cpu_count) % cpu_count;
      platform_default_log("pin_thread_to_cpu: remapped requested CPU %d to hardcoded CPU %d (range %d-%d)\n",
                           cpu_id,
                           target_cpu,
                           min_cpu,
                           max_cpu);
   }

   if (target_cpu >= CPU_SETSIZE) {
      platform_default_log("pin_thread_to_cpu: target CPU %d exceeds CPU_SETSIZE=%d\n",
                           target_cpu,
                           CPU_SETSIZE);
      return;
   }

   cpu_set_t target_mask;
   CPU_ZERO(&target_mask);
   CPU_SET(target_cpu, &target_mask);

   int rc = pthread_setaffinity_np(pthread_self(), sizeof(target_mask), &target_mask);
   if (rc != 0) {
      platform_default_log(
         "pin_thread_to_cpu: pthread_setaffinity_np failed for CPU %d (requested %d): %s\n",
         target_cpu,
         cpu_id,
         strerror(rc));
   }
#else
   (void)cpu_id;
#endif
}

// Polling worker for synchronous read.
static void sync_worker_thread(void *arg) {
   worker_thread_arg *wta = (worker_thread_arg *)arg;
   uint32 start_idx = wta->start_index;
   pin_thread_to_cpu(SYNC_WORKER_CPUID_START + start_idx);
   platform_default_log("pinned sync worker to CPU: %u\n", SYNC_WORKER_CPUID_START + start_idx);

   unsigned idle_spins = 0;
   while (!g_shutdown_flag) {
      int found_work = 0;
      int count = g_slot_count;

      for (int n = 0; n < count; ++n) {
         int idx = (start_idx + n) % count;
         per_thread_request *req = g_slots[idx];
         if (!req) continue;

         // Test Test and Set
         if (__atomic_load_n(&req->state_flag, __ATOMIC_ACQUIRE) == STATE_SUBMITTED) {
            enum request_state expected = STATE_SUBMITTED;
            if (__atomic_compare_exchange_n(&req->state_flag, &expected, STATE_RECEIVED, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            {
               // platform_default_log("Setting tid from %lu to %lu tim %lu\n", platform_get_tid(), req->tid, tim);
               req->return_code = pread(g_io->fd, req->page_cache, req->bytes_to_read, req->addr);

               __atomic_store_n(&req->state_flag, STATE_FINISHED, __ATOMIC_RELEASE);
               found_work = 1;
            }
         }
      }

      if (!found_work)
         platform_sleep(1);
   }
}
#endif // !SGX1_OPTIMIZED
//////////////////////////////////////

/////////////////////////////////////////////
//////////////////// Time Device ////////////
/////////////////////////////////////////////
struct timer_dev* timer_dev_mem = NULL;
pthread_t host_timerdev_task;

/* Timer device interface */

/* Function to initialize and deinitialize the timer device configuration and set up shared
 * memory used to communicate changes in time
 */
extern int timerdev_init(struct timer_dev** timer);
extern int timerdev_deinit(struct timer_dev** timer);

/* Timer device backend task that gets host monotonic time and updates a shared
 * counter
 */
extern void* timerdev_task(void* arg);

void create_timer_task() {
  int ret = timerdev_init(&timer_dev_mem);
  platform_default_log("%s: timer_dev_mem=%p\n", __func__, timer_dev_mem);
  if (ret < 0) {
    platform_default_log("Timer device initialization failed\n");
  } else {
    pthread_create(&host_timerdev_task, NULL, timerdev_task, timer_dev_mem);
    pthread_setname_np(host_timerdev_task, "HOST_TIMER_DEVICE");
  }
}

void destroy_timer_task() {
   if (!timer_dev_mem) {
      platform_default_log("Timer device is not initialized\n");
      return;
   }

   int ret = pthread_cancel(host_timerdev_task);
   if (ret != 0 && ret != ESRCH) {
      platform_default_log("Unable to cancel the thread, failed at %s: %d\n", __func__, ret);
   }
   pthread_join(host_timerdev_task, NULL);

   ret = timerdev_deinit(&timer_dev_mem);
   timer_dev_mem = NULL;
}

#ifndef SGX1_OPTIMIZED
// callback to enqueue into response queue
static inline void async_callback(io_context_t ctx, struct iocb *iocb, long res, long res2)
{
   async_write_param   *param;
   platform_status status = STATUS_OK;

   platform_assert(res2 == 0);
   param = (async_write_param *)((char *)iocb - offsetof(async_write_param, iocb));
   // queue_entry* entry = &queue_entries[param->number];
   // platform_default_log("enqueue into response queue, index %lu, request %p\n", param->number, (void*)entry->trusted_req_ptr);
   bool ret = mpmc_enqueue(response_queue, platform_get_producer_id(), param->number);
   if(!ret) {
      platform_default_log("async callback enqueue failed\n");
      platform_assert(0);
   }
}

// process IO completion
static inline void async_cleanup(io_handle *ioh, uint64 count)
{
   laio_handle    *io;
   struct io_event event = {0};
   uint64          i;
   int             status;

   io = (laio_handle *)ioh;

   // Non-blocking check for events
   status = io_getevents(io->ctx, 0, 1, &event, &timeout);

   if (status < 0) {
      platform_default_log("io_getevents error: %s\n", strerror(-status));
   } else if(status == 0) {
      return;
   } else {
      async_callback(io->ctx, event.obj, event.res, 0);
   }
}

// Worker thread that handles asynchronous IO
static void async_worker_thread(void *arg) {
   uint64 producer_id = (uint64) arg;
   platform_set_producer_id(producer_id);
   platform_default_log("async worker thread activated with id %lu\n", producer_id);
   pin_thread_to_cpu(ASYNC_WORKER_CPUID_START + producer_id);
   platform_default_log("pinned async worker to CPU: %lu\n", ASYNC_WORKER_CPUID_START + producer_id);
   uint64 index;
   uint64 alternate = 0;

   while(!g_shutdown_flag) {
      bool ret = mpmc_dequeue(submission_queue, alternate, &index);
      if(ret) {
         int          status;
         queue_entry* entry = &queue_entries[index];
         // platform_default_log("dequeue from submission queue, index %lu, request %p\n", index, (void*)entry->trusted_req_ptr);
         laio_handle* io = (laio_handle *)g_io;

         if(entry->is_read) {
            io_prep_preadv(&async_write_params[index].iocb, io->fd, &entry->iovec, 1, entry->addr);
            io_set_callback(&async_write_params[index].iocb, async_callback);
            do {
               status = io_submit(io->ctx, 1, &async_write_params[index].iocb_p);
               if (status < 0) {
                  platform_error_log("io_submit error %s\n", strerror(-status));
               }
               async_cleanup((io_handle*)g_io, 0);
            } while (status != 1);
         } else {
            io_prep_pwritev(&async_write_params[index].iocb, io->fd, &entry->iovec, 1, entry->addr);
            io_set_callback(&async_write_params[index].iocb, async_callback);
            do {
               status = io_submit(io->ctx, 1, &async_write_params[index].iocb_p);
               if (status < 0) {
                  platform_error_log("io_submit error %s\n", strerror(-status));
               }
               async_cleanup((io_handle*)g_io, 0);
            } while (status != 1);
         }
      } else {
         async_cleanup((io_handle*)g_io, 0);
      }
      alternate++; // This allows threads to start at different sub-queue for fairness.
   }
}
#endif // !SGX1_OPTIMIZED

void authbekv_init_untrusted_cache(int argc, char *argv[]) {
   int                   config_argc = argc - 1;
   char                **config_argv = argv + 1;
   platform_status       rc;
   bool                  benchmark = FALSE, async = FALSE;
   uint64                seed;

#ifdef SGX1_OPTIMIZED
   /* Initialize untrusted cache on SGX1 platform */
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
   (void)benchmark;
   (void)async;
   (void)config_argc;
   (void)config_argv;

   platform_default_log("\nStarted cache_test!!\n");

   rc = platform_heap_create(platform_get_module_id(), 2 * GiB, &g_hh, &g_hid);
   platform_assert_status_ok(rc);

   g_splinter_cfg = TYPED_MALLOC(g_hid, g_splinter_cfg);
   rc = test_parse_args(g_splinter_cfg,
                        &g_data_cfg,
                        &g_io_cfg,
                        &g_al_cfg,
                        &g_cache_cfg,
                        &g_log_cfg,
                        &seed,
                        &g_gen,
                        0,
                        NULL);
   if (!SUCCESS(rc)) {
      platform_assert(FALSE);
   }

   if (g_al_cfg.page_capacity < 5 * g_cache_cfg.page_capacity) {
      platform_error_log("cache_test: disk capacity must be at least 5 times "
                         "cache capacity\n");
      platform_assert(FALSE);
   }

   g_io = TYPED_MALLOC(g_hid, g_io);
   platform_assert(g_io != NULL);
   rc = io_handle_init(g_io, &g_io_cfg, g_hh, g_hid);
   platform_assert_status_ok(rc);

   uint8 num_bg_threads[NUM_TASK_TYPES] = { 0, 1 };
   rc = test_init_task_system(g_hid,
                              g_io,
                              &g_ts,
                              g_splinter_cfg->use_stats,
                              TRUE,
                              num_bg_threads);
   if (!SUCCESS(rc)) {
      platform_error_log("Failed to init splinter state: %s\n",
                         platform_status_to_string(rc));
      platform_assert(FALSE);
   }

   rc_allocator_init(&g_al,
                     &g_al_cfg,
                     (io_handle *)g_io,
                     g_hh,
                     g_hid,
                     platform_get_module_id());

   g_cc = TYPED_MALLOC(g_hid, g_cc);
   rc = clockcache_init(g_cc,
                        &g_cache_cfg,
                        (io_handle *)g_io,
                        (allocator *)&g_al,
                        "test",
                        g_ts,
                        g_hh,
                        g_hid,
                        platform_get_module_id());
   platform_assert_status_ok(rc);
#else // !SGX1_OPTIMIZED
   /* Initialize untrusted workers on SGX2 platform */
   for (int i = 1; i < argc; i++) {
      if (strcmp(argv[i], "-p") == 0) {
         if (i + 2 < argc) {
            if (strcmp(argv[i + 1], "authbekv.untrusted_worker_threads") == 0) {
               g_num_worker_threads = atoi(argv[i + 2]);
               if (g_num_worker_threads == 0 || g_num_worker_threads > MAX_WORKER_THREADS) {
                  platform_default_log("Warning: Invalid worker thread count for '%s'. Using default %d.\n", argv[i + 1], DEFAULT_WORKER_THREADS);
                  g_num_worker_threads = DEFAULT_WORKER_THREADS;
               }

               for (int j = i; j < argc - 3; j++) {
                     argv[j] = argv[j + 3];
               }
               argc -= 3;
               i--;
            }
         }
      }
   }

   platform_default_log("Set g_num_worker to %u\n", g_num_worker_threads);
   platform_default_log("Enclave profile %s: enclave thread slots %d, "
                        "concurrent enclave threads %d, async workers %d\n",
                        NEEDLEDB_ENCLAVE_PROFILE_NAME,
                        NUM_ENCLAVE_THREADS,
                        DEFAULT_CONCURRENT_ENCLAVE_THREADS,
                        DEFAULT_NUM_ASYNC_WORKER);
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

   platform_default_log("\nStarted cache_test!!\n");

   // Create a heap for io, allocator, cache and splinter
   rc = platform_heap_create(platform_get_module_id(), 2 * GiB, &g_hh, &g_hid);
   platform_assert_status_ok(rc);

   g_splinter_cfg = TYPED_MALLOC(g_hid, g_splinter_cfg);
   rc = test_parse_args(g_splinter_cfg, &g_data_cfg, &g_io_cfg, &g_al_cfg, &g_cache_cfg,
                        &g_log_cfg, &seed, &g_gen, 0, NULL);
   if (!SUCCESS(rc)) {
      platform_assert(FALSE);
   }

   if (g_al_cfg.page_capacity < 5 * g_cache_cfg.page_capacity) {
      platform_error_log("cache_test: disk capacity must be at least 5 times "
                         "cache capacity\n");
      rc = STATUS_BAD_PARAM;
      platform_assert(FALSE);
   }

   g_io = TYPED_MALLOC(g_hid, g_io);
   platform_assert(g_io != NULL);
   rc = io_handle_init(g_io, &g_io_cfg, g_hh, g_hid);
   if (!SUCCESS(rc)) {
      platform_assert(FALSE);
   }

   uint8 num_bg_threads[NUM_TASK_TYPES] = { 0 }; // no bg threads
   rc = test_init_task_system(g_hid, g_io, &g_ts, g_splinter_cfg->use_stats, TRUE,
         num_bg_threads);
   if (!SUCCESS(rc)) {
      platform_error_log("Failed to init splinter state: %s\n",
                         platform_status_to_string(rc));
      platform_assert(FALSE);
   }

   rc_allocator_init(&g_al, &g_al_cfg, (io_handle *)g_io, g_hh, g_hid,
                     platform_get_module_id());

   // g_cc = TYPED_MALLOC(g_hid, g_cc);
   // rc = clockcache_init(g_cc, &g_cache_cfg, (io_handle *)g_io, (allocator *)&g_al,
   //                      "test", g_ts, g_hh, g_hid, platform_get_module_id());
   // platform_assert_status_ok(rc);

   // Test Queue Entries Initialization
   uint64 page_size = g_al.cfg->io_cfg->page_size;
   uint64 extent_size = g_al.cfg->io_cfg->extent_size;
   queue_buffer = platform_aligned_malloc(g_hid, page_size, DEFAULT_NUM_QUEUE_ENTRIES * extent_size);

   platform_default_log("size of queue entry is currently %d\n", (int)sizeof(queue_entry));
   // initialize queue entries 
   for (int i = 0; i < DEFAULT_NUM_QUEUE_ENTRIES; i++) {
      // platform_default_log("queue entries initialized - req ptr: %p,  req_size: %lu\n", queue_entries[i].req, queue_entries[i].req_size);
      queue_entries[i].number = i;
      queue_entries[i].buffer = &queue_buffer[i * extent_size];
   
      // Setting the state of iocb_p structure
      async_write_params[i].iocb_p = &async_write_params[i].iocb;
      async_write_params[i].number = i;
   }

   free_queue = mpmc_queue_create(g_hid, g_num_concurrent_enclave_threads, DEFAULT_NUM_QUEUE_ENTRIES, TRUE); // initialized with entries
   submission_queue = mpmc_queue_create(g_hid, g_num_concurrent_enclave_threads, DEFAULT_NUM_QUEUE_ENTRIES, FALSE); // initially empty
   response_queue = mpmc_queue_create(g_hid, g_num_async_worker, DEFAULT_NUM_QUEUE_ENTRIES, FALSE); // also empty
   platform_assert(free_queue != NULL);
   platform_assert(submission_queue != NULL);
   platform_assert(response_queue != NULL);

   // setup untrusted worker threads
   g_shutdown_flag = 0;

   for (uint32 i = 0; i < g_num_worker_threads; i++) {
      g_untrusted_worker_args[i].start_index = i;
      platform_default_log("Creating thread\n");
      platform_thread_create(&g_untrusted_workers[i], TRUE, sync_worker_thread, &g_untrusted_worker_args[i], g_hid);
   }
   
   for(int i = 0; i < DEFAULT_NUM_ASYNC_WORKER; i++) {
      platform_thread_create(&g_async_worker[i], TRUE, async_worker_thread, 
                       (void*)(unsigned long)i, g_hid);
   }
#endif // SGX1_OPTIMIZED
}

void authbekv_deinit_untrusted_cache() {
#ifdef SGX1_OPTIMIZED
   /* De-initialize untrusted cache on SGX1 platform */
   platform_status rc = STATUS_OK;
   (void)rc;

   for (int i = 0; i < MAX_THREADS; i++) {
      if (g_async_write_param_per_thread[i] != NULL) {
         platform_assert(g_async_write_param_per_thread[i]->addr_arr != NULL);
         platform_free(g_hid, g_async_write_param_per_thread[i]->addr_arr);
         platform_assert(g_async_write_param_per_thread[i]->handle_arr != NULL);
         platform_free(g_hid, g_async_write_param_per_thread[i]->handle_arr);

         platform_free(g_hid, g_async_write_param_per_thread[i]);
         g_async_write_param_per_thread[i] = NULL;
      }
   }

   clockcache_deinit(g_cc);
   platform_free(g_hid, g_cc);
   g_cc = NULL;
   rc_allocator_deinit(&g_al);
   test_deinit_task_system(g_hid, g_ts);
   g_ts = NULL;
   io_handle_deinit(g_io);
   platform_free(g_hid, g_io);
   g_io = NULL;
   platform_free(g_hid, g_splinter_cfg);
   g_splinter_cfg = NULL;
   platform_heap_destroy(&g_hh);
#else // !SGX1_OPTIMIZED
   /* De-initialize untrusted workers on SGX2 platform */
   if (!g_shutdown_flag) {
      g_shutdown_flag = 1;
      for(int i = 0; i < DEFAULT_NUM_ASYNC_WORKER; i++) {
         platform_thread_join(g_async_worker[i]);
      }
   }

   platform_status       rc = STATUS_OK;
   rc_allocator_deinit(&g_al);
   test_deinit_task_system(g_hid, g_ts);
   io_handle_deinit(g_io);
   platform_free(g_hid, g_io);
   platform_free(g_hid, g_splinter_cfg);
   platform_heap_destroy(&g_hh);

   if (!g_shutdown_flag) {
      g_shutdown_flag = 1;
      for (uint32 i = 0; i < g_num_worker_threads; i++) {
         platform_thread_join(g_untrusted_workers[i]);
      }
   }

   for (uint32 i = 0; i < g_slot_count; i++) {
      if (g_slots[i]) {
         platform_free(g_hid, g_slots[i]);
         g_slots[i] = NULL;
      }
   }
   g_slot_count = 0;

   mpmc_queue_destroy(g_hid, submission_queue);
   mpmc_queue_destroy(g_hid, response_queue);
   mpmc_queue_destroy(g_hid, free_queue);
#endif // SGX1_OPTIMIZED
}

// OCall implementations
void ocall_print(const char* str) {
   platform_default_log("[SGX:] %s", str);
}

void ocall_sleep(int sec)
{
   platform_default_log("let us sleep %d seconds\n", sec);
   sleep(sec);
}

// OCall implementations
void ocall_print_hex(const char* buf, int len)
{
   print_hex(buf, len, 16, 0);
}

int ocall_open(char *filename, int len, int flags, unsigned int perms)
{
   return 0;
}

int ocall_close(int fd)
{
   return 0;
}

extern uint64 host_nanos();
uint64 ocall_host_nanos() {
   uint64 ts = host_nanos();
   platform_default_log("%s ts=%lu\n", __func__, ts);
   return ts;
}

unsigned long ocall_pread(void **untrusted_buf, unsigned long bytes, unsigned long addr)
{
#ifdef SGX1_OPTIMIZED
   uint64 start = host_nanos();
   uint64 tid = platform_get_tid();

   platform_assert(bytes % g_al.cfg->io_cfg->page_size == 0);
   platform_assert(addr  % g_al.cfg->io_cfg->page_size == 0);

   cache *cc = (cache*) g_cc;

   unsigned long copied_len = 0;
   platform_assert(tid < NUM_ENCLAVE_THREADS);
   if (bytes > ocall_pread_buffer_sizes[tid]) {
      if (ocall_pread_buffers[tid] != NULL) {
         platform_free(platform_get_heap_id(), ocall_pread_buffers[tid]);
      }
      ocall_pread_buffers[tid] =
         TYPED_MALLOC_MANUAL(platform_get_heap_id(),
                             ocall_pread_buffers[tid],
                             bytes);
      platform_assert(ocall_pread_buffers[tid] != NULL);
      ocall_pread_buffer_sizes[tid] = bytes;
   }
   char *buf = ocall_pread_buffers[tid];
   while (copied_len < bytes) {
      page_reference ref = {.addr = addr + copied_len};
      page_handle *ph = cache_get_no_auth(cc, &ref, TRUE, PAGE_TYPE_MISC);
      memcpy(buf + copied_len, ph->data, g_al.cfg->io_cfg->page_size);
      cache_unget(cc, ph);
      copied_len += g_al.cfg->io_cfg->page_size;
   }
   read_count += 1;
   *untrusted_buf = (void*)buf;

   read_time_ns += (host_nanos() - start);
   return bytes;
#else // !SGX1_OPTIMIZED
   // This code is unreachble on SGX2 platform because NeedleDB uses exit-less I/O.
   platform_assert(FALSE);
   return bytes;
#endif // SGX1_OPTIMIZED
}

unsigned long ocall_pwrite(char *buf, unsigned long bytes, unsigned long addr)
{
   int page_size = g_al.cfg->io_cfg->page_size;
   // Make sure bytes and adddr are page-aligned
   platform_assert(bytes % page_size == 0);
   platform_assert(addr  % page_size == 0);

#ifdef SGX1_OPTIMIZED
   cache *cc = (cache *)g_cc;
   unsigned long copied_len = 0;
   ssize_t ret;

   ret = pwrite(g_io->fd, buf, bytes, addr);
   platform_assert(ret == (ssize_t)bytes);

   while (copied_len < bytes) {
      page_handle *ph;
      page_handle tmp = { .disk_addr = addr + copied_len };
      if (cache_present(cc, &tmp)) {
         do {
            page_reference ref = {.addr = addr + copied_len};
            ph = cache_get_no_auth(cc, &ref, TRUE, PAGE_TYPE_MISC);
            if (cache_claim(cc, ph)) {
               break;
            }
            cache_unget(cc, ph);
            ph = NULL;
         } while (1);
         cache_lock(cc, ph);
         memcpy(ph->data, buf + copied_len, page_size);
         clockcache_mark_clean_from_enclave((clockcache *)cc, ph);
         cache_unlock(cc, ph);
         cache_unclaim(cc, ph);
         cache_unget(cc, ph);
      }
      copied_len += page_size;
   }
   return ret;
#else // !SGX1_OPTIMIZED
   int ret = pwrite(g_io->fd, buf, bytes, addr);
   platform_assert(ret == bytes);
   return ret;
#endif // SGX1_OPTIMIZED
}

unsigned long ocall_malloc(int bytes)
{
   platform_default_log("ocall_malloc is called, bytes=%d\n", bytes);
   platform_heap_id hid = platform_get_heap_id();
   char *buf = TYPED_MALLOC(hid, buf);
   platform_assert(buf != NULL);
   platform_default_log("ocall_malloc is called buf=%p\n", buf);
   return (unsigned long) buf;
}

void ocall_free(unsigned long buf)
{
   platform_heap_id hid = platform_get_heap_id();
   void *addr = (void*)buf;
   platform_free(hid, addr);
}

int ocall_io_setup(unsigned long *cc_ptr, unsigned long *laioh_ptr, int *fd)
{
    cc_ptr[0] = (uint64) g_cc;
    laioh_ptr[0] = (uint64) g_io;
    fd[0] = (uint64) g_io->fd;
    return 0;
}

int ocall_io_destroy(void)
{
   return 0;
}

void ocall_get_untrusted_ptr(unsigned long *untrusted_cc,
                             unsigned long *untrusted_al,
                             unsigned long *untrusted_ts,
                             unsigned long *untrusted_async_write_params_per_thread,
                             unsigned long *untrusted_submission_queue,
                             unsigned long *untrusted_response_queue,
                             unsigned long *untrusted_free_queue,
                             unsigned long *untrusted_queue_entries) {
   *untrusted_cc = (uint64) g_cc;
   *untrusted_al = (uint64) &g_al;
   *untrusted_ts = (uint64) g_ts;
   *untrusted_async_write_params_per_thread =
#ifdef SGX1_OPTIMIZED
      (uint64)g_async_write_param_per_thread;
#else // !SGX1_OPTIMIZED
      0;
#endif // SGX1_OPTIMIZED
#ifndef SGX1_OPTIMIZED
   *untrusted_submission_queue = (uint64) submission_queue;
   *untrusted_response_queue = (uint64) response_queue;
   *untrusted_free_queue = (uint64) free_queue;
   *untrusted_queue_entries = (uint64) queue_entries;
#else // SGX1_OPTIMIZED
   *untrusted_submission_queue = 0;
   *untrusted_response_queue = 0;
   *untrusted_free_queue = 0;
   *untrusted_queue_entries = 0;
#endif // !SGX1_OPTIMIZED
}

void ocall_pread_buffer_setup(void) {
#ifdef SGX1_OPTIMIZED
   platform_default_log("Setting up ocall buffers for pread\n");
   for (int i = 0; i < NUM_ENCLAVE_THREADS; i++) {
      if (ocall_pread_buffers[i] == NULL) {
         ocall_pread_buffer_sizes[i] = g_al.cfg->io_cfg->page_size * 256;
         ocall_pread_buffers[i] = TYPED_MALLOC_MANUAL(platform_get_heap_id(),
                                                      ocall_pread_buffers[i],
                                                      ocall_pread_buffer_sizes[i]);
         platform_assert(ocall_pread_buffers[i] != NULL);
      }
   }
#endif // SGX1_OPTIMIZED
}

void ocall_pread_buffer_destroy(void) {
#ifdef SGX1_OPTIMIZED
   for (int i = 0; i < NUM_ENCLAVE_THREADS; i++) {
      if (ocall_pread_buffers[i]) {
         platform_free(platform_get_heap_id(), ocall_pread_buffers[i]);
         ocall_pread_buffers[i] = NULL;
         ocall_pread_buffer_sizes[i] = 0;
      }
   }
#endif // SGX1_OPTIMIZED
}

void
test_async_callback(cache_async_ctxt *ctxt)
{
   platform_semaphore *batch_sema = ((authbekv_async_ctxt *)ctxt)->sema;

   platform_assert_status_ok(ctxt->status);
   platform_assert(ctxt->page != NULL);
   platform_semaphore_post(batch_sema);
}

// Wait for in flight async lookups
static void
test_wait_inflight(async_param *param,
		   uint64       batch_end)
{
   uint64 j;

   for (j = 0; j < batch_end; j++) {
      platform_status rc;

      do {
         rc = platform_semaphore_try_wait(&param->batch_sema);
         cache_cleanup(param->cc);
      } while (STATUS_IS_EQ(rc, STATUS_BUSY));
      platform_assert(SUCCESS(rc));
   }
}

// Abandon a batch of async lookups we issued
static void
test_abandon_read_batch(async_param *param,
                        uint64       batch_end,
                        bool         was_async[])
{
   page_handle **handle_arr = param->handle_arr;
   const uint64 *addr_arr = param->addr_arr;
   cache *cc = param->cc;
   uint64 j;

   test_wait_inflight(param, batch_end);
   // Unget all pages we have in the batch
   for (j = 0; j < batch_end; j++) {
      cache_async_ctxt *ctxt = &param->ctxt[j].ctxt;

      platform_assert(ctxt->page);
      handle_arr[j] = ctxt->page;
      if (was_async[j]) {
         cache_async_done(cc, PAGE_TYPE_MISC, ctxt);
      }
      cache_unget(cc, handle_arr[j]);
      handle_arr[j] = NULL;
      cache_assert_ungot(cc, addr_arr[j]);
   }
}

// Do async reads for a batch of addresses, and wait for them to complete
static bool
test_do_read_batch(async_param *param)
{
   page_handle **handle_arr = &param->handle_arr[0];
   const uint64 *addr_arr = &param->addr_arr[0];
   cache *cc = param->cc;
   uint64 j;
   int num_pages = param->num_pages;

   // Prepare to do async gets on current batch
   for (j = 0; j < num_pages; j++) {
      authbekv_async_ctxt *ctxt = &param->ctxt[j];
      ctxt->sema = &param->batch_sema;
      cache_ctxt_init(cc, test_async_callback, NULL, &ctxt->ctxt);
   }
   for (j = 0; j < num_pages; j++) {
      cache_async_result res;
      cache_async_ctxt *ctxt = &param->ctxt[j].ctxt;

      cache_assert_ungot(cc, addr_arr[j]);
      page_reference ref = { .addr = addr_arr[j] };
      res = cache_get_async(cc, &ref, PAGE_TYPE_MISC, ctxt);
      switch (res) {
      case async_locked:
      case async_no_reqs:
         cache_assert_ungot(cc, addr_arr[j]);
         /*
          * Need to keep lock order. Lock order is lower disk
          * address to higher disk address. If a writer thread has
          * the page locked, we cannot take read refs on blocks
          * with higher addresses, then come back to take read refs
          * on blocks with lower addresses. This'll be a lock order
          * violation and cause deadlock. So abandon this batch,
          * and ask caller to retry.
          */
         //platform_default_log("%s j=%ld, res=%u, %d\n", __func__, j, res, __LINE__);
         test_abandon_read_batch(param, j, param->was_async_arr);
         return TRUE;
      case async_success:
         //platform_default_log("%s j=%ld, %d\n", __func__, j, __LINE__);
         platform_assert(ctxt->page);
         platform_semaphore_post(&param->batch_sema);
         continue;
      case async_io_started:
         //platform_default_log("%s j=%ld, %d\n", __func__, j, __LINE__);
         param->was_async_arr[j] = TRUE;
         break;
      default:
         platform_assert(0);
      }
   }
   // Wait for the batch of async gets to complete
   test_wait_inflight(param, param->num_pages);
   // Remember the handles we got for unget later, and call done()
   for (j = 0; j < num_pages; j++) {
      cache_async_ctxt *ctxt = &param->ctxt[j].ctxt;
      platform_assert(ctxt->page);
      handle_arr[j] = ctxt->page;
      if (param->was_async_arr[j]) {
         cache_async_done(cc, PAGE_TYPE_MISC, ctxt);
      }
   }
   return FALSE;
}

#ifdef SGX1_OPTIMIZED
void async_reader_thread(void *arg1, void *arg2)
{
   async_param *param = (async_param *)arg1;
   bool need_retry;
   int k;
   uint64 *addr_arr = param->addr_arr;
   page_handle **handle_arr = param->handle_arr;
   cache *cc = param->cc;

   (void)arg2;
   cache_assert_me_no_refs(cc);

   platform_semaphore_init(&param->batch_sema, 0, g_hid);

   do {
      need_retry = test_do_read_batch(param);
      if (need_retry) {
         cache_cleanup(cc);
      }
   } while (need_retry);

   int ptr;
   int ret = ecall_laio_callback(global_eid,
                                 &ptr,
                                 (uint64)param->handle_arr,
                                 param->num_pages,
                                 (uint64)param->req_ptr,
                                 g_al.cfg->io_cfg->page_size,
                                 ASYNC_OP_READ);
   platform_assert(ret == SGX_SUCCESS);

   platform_semaphore_destroy(&param->batch_sema);

   for (k = 0; k < param->num_pages; k++) {
      platform_assert(handle_arr[k] != NULL);
      cache_unget(cc, handle_arr[k]);
      cache_assert_ungot(cc, addr_arr[k]);
   }
   for (k = 0; k < param->num_pages; k++) {
      cache_assert_ungot(cc, addr_arr[k]);
   }

   platform_free(g_hid, param->handle_arr);
   platform_free(g_hid, param->addr_arr);
   platform_free(g_hid, param->was_async_arr);
   platform_free(g_hid, param->ctxt);
   platform_free(g_hid, param);
   cache_assert_me_no_refs(cc);
}

int ocall_fs_read_async(unsigned long req_ptr, unsigned long count, unsigned long addr)
{
   int i;
   platform_status rc;
   async_param *param;
   platform_assert(addr % g_al.cfg->io_cfg->page_size == 0);

   param = TYPED_ZALLOC(g_hid, param);
   param->cc = (cache *)g_cc;
   param->req_ptr = req_ptr;
   param->num_pages = count;
   param->handle_arr = TYPED_ARRAY_ZALLOC(g_hid, param->handle_arr, param->num_pages);
   param->addr_arr = TYPED_ARRAY_ZALLOC(g_hid, param->addr_arr, param->num_pages);
   param->was_async_arr = TYPED_ARRAY_ZALLOC(g_hid, param->was_async_arr, param->num_pages);
   param->ctxt = TYPED_ARRAY_ZALLOC(g_hid, param->ctxt, param->num_pages);

   for (i = 0; i < param->num_pages; i++) {
      param->addr_arr[i] = addr + g_al.cfg->io_cfg->page_size * i;
   }

   rc = task_enqueue(g_ts, TASK_TYPE_NORMAL, async_reader_thread, param, FALSE);
   platform_assert(STATUS_IS_EQ(rc, STATUS_OK));

   return 0;
}

void ocall_fs_write_async(unsigned long count, unsigned long addr)
{
   platform_assert(addr % g_al.cfg->io_cfg->page_size == 0);

   int i;
   threadid tid = platform_get_tid();

   async_write_param *param = g_async_write_param_per_thread[tid];
   if (param == NULL) {
      param = TYPED_ZALLOC(g_hid, param);
      g_async_write_param_per_thread[tid] = param;
   }

   param->cc = (cache *)g_cc;
   param->ts = g_ts;

   if (param->addr_arr == NULL && param->handle_arr == NULL) {
      unsigned long num_pages = 128;
      if (count > 128) {
         num_pages = count;
      }

      param->addr_arr = TYPED_ARRAY_ZALLOC(g_hid, param->addr_arr, num_pages);
      param->handle_arr = TYPED_ARRAY_ZALLOC(g_hid, param->handle_arr, num_pages);
      param->curr_arr_size = num_pages;
   } else if (param->addr_arr != NULL && param->handle_arr != NULL) {
      if (param->curr_arr_size < count) {
         platform_free(g_hid, param->addr_arr);
         platform_free(g_hid, param->handle_arr);
         param->addr_arr = TYPED_ARRAY_ZALLOC(g_hid, param->addr_arr, count);
         param->handle_arr = TYPED_ARRAY_ZALLOC(g_hid, param->handle_arr, count);
         param->curr_arr_size = count;
      }
   } else {
      platform_assert(0);
   }

   for (i = 0; i < count; i++) {
      param->addr_arr[i] = addr + g_al.cfg->io_cfg->page_size * i;
   }

   for (i = 0; i < count; i++) {
      page_handle tmp = { .disk_addr = param->addr_arr[i] };
      if (cache_present(param->cc, &tmp)) {
         page_reference ref = {.addr = param->addr_arr[i]};
         param->handle_arr[i] = cache_get_no_auth(param->cc, &ref, TRUE, PAGE_TYPE_MISC);
         cache_claim(param->cc, param->handle_arr[i]);
         cache_lock(param->cc, param->handle_arr[i]);
      } else {
         param->handle_arr[i] = cache_alloc(param->cc, param->addr_arr[i], PAGE_TYPE_MISC);
      }
   }
}

void ocall_laio_cleanup(unsigned long count)
{
   (void)count;
   cache_cleanup((cache*)g_cc);
}

void ocall_laio_cleanup_all(void)
{
}
#else // !SGX1_OPTIMIZED
int ocall_fs_read_async(unsigned long req_ptr, unsigned long count, unsigned long addr)
{
   (void)req_ptr;
   (void)count;
   (void)addr;
   platform_assert(FALSE);
   return EINVAL;
}

void ocall_fs_write_async(unsigned long count, unsigned long addr)
{
   (void)count;
   (void)addr;
   platform_assert(FALSE);
}

void ocall_laio_cleanup(unsigned long count)
{
   (void)count;
}

void ocall_laio_cleanup_all(void)
{
}
#endif // SGX1_OPTIMIZED

void* ocall_register_thread() {
   size_t scratch_size = trunk_get_scratch_size();
   task_register_this_thread(g_ts, scratch_size);

#ifdef SGX1_OPTIMIZED
   return (void *)platform_get_tid();
#else // !SGX1_OPTIMIZED
   // untrusted worker polls from "slot" to see if there is any pending sync read request
   per_thread_request *slot = TYPED_ZALLOC(g_hid, slot);
   platform_assert(slot);

   // slot starts with "finished" state.
   __atomic_store_n(&slot->state_flag, STATE_FINISHED, __ATOMIC_RELAXED);
   slot->tid = platform_get_tid();

   int slot_found_idx = -1;

   int current_count = __atomic_load_n(&g_slot_count, __ATOMIC_ACQUIRE);
   for (uint32 i = 0; i < current_count; i++) {
      per_thread_request *expected_null = NULL;
      if (__atomic_compare_exchange_n(&g_slots[i], &expected_null, slot, FALSE, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
         slot_found_idx = i;
         break;
      }
   }

   if (slot_found_idx == -1) {
      int new_idx = __atomic_fetch_add(&g_slot_count, 1, __ATOMIC_RELEASE);
      platform_assert(new_idx < NUM_ENCLAVE_THREADS);
      slot_found_idx = new_idx;
      g_slots[new_idx] = slot;
      pin_thread_to_cpu(ENCLAVE_CPUID_START + new_idx);
      platform_default_log("pinned enclave thread to CPU: %d\n", ENCLAVE_CPUID_START + new_idx);
   } else {
      pin_thread_to_cpu(ENCLAVE_CPUID_START + slot_found_idx);
      platform_default_log("pinned enclave thread to CPU: %d\n", ENCLAVE_CPUID_START + slot_found_idx);
   }

   // Holds one synchronous read chunk (authbekv_fs_pread in Enclave.c reads
   // up to 1 MiB at a time): 256 pages.
   g_slots[slot_found_idx]->page_cache = platform_aligned_zalloc(platform_get_heap_id(),
                                                                 g_al.cfg->io_cfg->page_size,
                                                                 g_al.cfg->io_cfg->page_size * 256);

   return slot;
#endif // SGX1_OPTIMIZED
}

void ocall_deregister_thread(void *slot_ptr) {
   task_deregister_this_thread(g_ts);

#ifndef SGX1_OPTIMIZED
   per_thread_request *slot = (per_thread_request *)slot_ptr;
   if (slot) {
      uint32 current_count = __atomic_load_n(&g_slot_count, __ATOMIC_ACQUIRE);
      for (uint32 i = 0; i < current_count; i++) {
         if (g_slots[i] == slot) {
            per_thread_request *expected = slot;

            if (__atomic_compare_exchange_n(&g_slots[i], &expected, NULL, FALSE, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
               platform_free(platform_get_heap_id(), expected->page_cache);
               break;
            }
         }
      }
   }
#else // SGX1_OPTIMIZED
   (void)slot_ptr;
#endif // !SGX1_OPTIMIZED
}

void ocall_platform_get_real_time(unsigned long *timestamp)
{
  *timestamp = platform_get_real_time();
}

///////////////////////////////////////////
int authbekv_setup(void* splinterdb_cfg_, void* spl_, int preloaded) {
  authbekv_init_untrusted_cache(0, NULL);

  int ptr;
  platform_default_log("authbekv_setup is called\n");

  sgx_status_t status = ecall_splinterdb_setup(global_eid, &ptr, splinterdb_cfg_, spl_, preloaded, timer_dev_mem, g_cc);
  if (status != SGX_SUCCESS || ptr != SGX_SUCCESS) {
    platform_default_log("splinterdb_setup failed: status=%d, ptr=%d\n", status, ptr);
    return EINVAL;
  }
  platform_default_log("authbekv_setup is done\n");
  return 0;
}

int authbekv_teardown() {
  int ptr;
  sgx_status_t status = ecall_splinterdb_teardown(global_eid, &ptr);
  if (status != SGX_SUCCESS || ptr != 0) {
     platform_default_log("splinterdb_teardown failed: status=%d, ptr=%d\n", status, ptr);
     return EINVAL;
  }
  authbekv_deinit_untrusted_cache();
  platform_default_log("read_count=%lu\n", read_count);
  platform_default_log("read_time_ns=%lu\n", read_time_ns);
  platform_default_log("average_read_time_ns=%lf\n", 1.0 * read_time_ns/read_count);
  return 0;
}

unsigned long authbekv_get_sgx_tid() {
  unsigned long tid = platform_get_tid();
  void *scratch = g_ts->thread_scratch[tid];
  unsigned long *sgx_tid_ptr = (unsigned long*)scratch;
  return *sgx_tid_ptr;
}

void authbekv_set_sgx_tid(unsigned long sgx_tid) {
  unsigned long tid = platform_get_tid();
  void *scratch = g_ts->thread_scratch[tid];
  unsigned long *sgx_tid_ptr = (unsigned long*)scratch;
  *sgx_tid_ptr = sgx_tid;
}

int authbekv_init() {
  int ptr;
  task_register_this_thread(g_ts, 4096);
  unsigned long sgx_tid;

  sgx_status_t status = ecall_splinterdb_init(global_eid, &ptr, &sgx_tid);
  if (status != SGX_SUCCESS || ptr != 0) {
     platform_default_log("splinterdb_init failed: status=%d, ptr=%d\n", status, ptr);
     return EINVAL;
  }
  authbekv_set_sgx_tid(sgx_tid);
  return 0;
}

int authbekv_close() {
  int ptr;
  unsigned long sgx_tid = authbekv_get_sgx_tid();

  sgx_status_t status = ecall_splinterdb_close(global_eid, &ptr, sgx_tid);
  if (status != SGX_SUCCESS || ptr != 0) {
     platform_default_log("splinterdb_close failed: status=%d, ptr=%d\n", status, ptr);
     return EINVAL;
  }

  task_deregister_this_thread(g_ts);
  return 0;
}

int authbekv_read(const char *data, int len) {
  int ptr;
  unsigned long sgx_tid = authbekv_get_sgx_tid();

  sgx_status_t status = ecall_splinterdb_read(global_eid, &ptr, data, len, sgx_tid);
  if (status != SGX_SUCCESS || ptr != 0) {
     platform_default_log("splinterdb_read failed: status=%d, ptr=%d\n", status, ptr);
     return EINVAL;
  }
  return 0;
}

int authbekv_scan(const char *key, int size, int len) {
  int ptr;
  unsigned long sgx_tid = authbekv_get_sgx_tid();

  sgx_status_t status = ecall_splinterdb_scan(global_eid, &ptr, key, size, len, sgx_tid);
  if (status != SGX_SUCCESS || ptr != 0) {
     platform_default_log("splinterdb_scan failed: status=%d, ptr=%d\n", status, ptr);
     return EINVAL;
  }
  return 0;
}

int authbekv_update(const char *key, int keylen, char *val, int vallen) {
  int ptr;
  unsigned long sgx_tid = authbekv_get_sgx_tid();

  sgx_status_t status = ecall_splinterdb_update(global_eid, &ptr, key, keylen, val, vallen, sgx_tid);
  if (status != SGX_SUCCESS || ptr != 0) {
     platform_default_log("splinterdb_update failed: status=%d, ptr=%d\n", status, ptr);
     return EINVAL;
  }
  return 0;
}

int authbekv_insert(const char *key, int keylen, char *val, int vallen) {
  int ptr;
  unsigned long sgx_tid = authbekv_get_sgx_tid();

  sgx_status_t status = ecall_splinterdb_insert(global_eid, &ptr, key, keylen, val, vallen, sgx_tid);
  if (status != SGX_SUCCESS || ptr != 0) {
     platform_default_log("splinterdb_insert failed: status=%d, ptr=%d\n", status, ptr);
     return EINVAL;
  }
  return 0;
}

int authbekv_delete(const char *key, int keylen) {
  int ptr;
  unsigned long sgx_tid = authbekv_get_sgx_tid();

  sgx_status_t status = ecall_splinterdb_delete(global_eid, &ptr, key, keylen, sgx_tid);
  if (status != SGX_SUCCESS || ptr != 0) {
     platform_default_log("splinterdb_delete failed: status=%d, ptr=%d\n", status, ptr);
     return EINVAL;
  }
  return 0;
}
