#include "Enclave_u.h"
#include "sgx_urts.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>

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
#include <x86intrin.h>

extern sgx_enclave_id_t global_eid;
extern void print_hex(const char *buf, int length, int width, int error);

#define AUTHBEKV_MAX_SPLINTERS 1
#define CC_DEFAULT_MAX_IO_EVENTS 32
#define LAIO_HAND_BATCH_SIZE 32

#define NUM_ENCLAVE_THREADS 5
static char *ocall_pread_buffers[NUM_ENCLAVE_THREADS];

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

static async_write_param* g_async_write_param_per_thread[MAX_THREADS]; // Should hold one async_write_param per thread

#define ASYNC_OP_READ (1)
#define ASYNC_OP_WRITE (0)

//////////////////////////////////////
//////////// Worker Threads //////////
//////////////////////////////////////
#define MAX_WORKER_THREADS 64
#define DEFAULT_WORKER_THREADS 4
#define ISOLATED_CPU_START 20
static uint32 g_num_worker_threads = DEFAULT_WORKER_THREADS;
static volatile uint32 g_shutdown_flag;
static platform_thread g_untrusted_workers[MAX_WORKER_THREADS];
static worker_thread_flags g_untrusted_worker_flags[MAX_WORKER_THREADS];
static per_thread_request g_slots[MAX_WORKER_THREADS];
static uint32 assignment_counter = 0;

static uint64 pread_count = 0;
static uint64 pread_total_time = 0;

void pin_thread_to_cpu(int cpu_id) {
    cpu_set_t cpuset;
    pthread_t thread = pthread_self();
    
    CPU_ZERO(&cpuset);
    CPU_SET(cpu_id, &cpuset);
    
    int result = pthread_setaffinity_np(thread, sizeof(cpu_set_t), &cpuset);
}

static void pool_worker_thread(void *arg) {
   worker_thread_flags *flags = (worker_thread_flags *)arg;
   uint64 diff = (uint64) flags - (uint64) g_untrusted_worker_flags;
   int cpuid = diff / (uint64) sizeof(worker_thread_flags);
   pin_thread_to_cpu(cpuid + ISOLATED_CPU_START); // Marking CPU core 20-23 to be isolated on Bunsen 20;
   platform_default_log("pinned to CPU - %d\n", cpuid + ISOLATED_CPU_START);

   threadid tid;
   while (!g_shutdown_flag) {
      while(flags->claimed_flag == 0) {
         platform_pause();
      }
      
      tid = flags->claimed_flag;
      platform_assert(g_slots[tid].addr != 0);
      platform_assert(g_slots[tid].finished == 0);
      platform_set_tid(tid);
      // uint64 start = _rdtsc();
      g_slots[tid].entry_number = clockcache_load_untrusted_entry(g_cc, g_slots[tid].addr);
      // uint64 diff = _rdtsc() - start;
      flags->claimed_flag = 0;
      __asm__ __volatile__("" ::: "memory");  
      g_slots[tid].finished = 1;
      // uint64 curr_count = __atomic_add_fetch(&pread_count, 1, __ATOMIC_ACQUIRE);
      // uint64 curr_total = __atomic_add_fetch(&pread_total_time, diff, __ATOMIC_ACQUIRE);
      // if(curr_count % 100000 == 0) {
      //    platform_assert(curr_count == 100000);
      //    platform_default_log("average pread time: %lu\n", curr_total / curr_count);
      //    __atomic_fetch_sub(&pread_total_time, curr_total, __ATOMIC_RELEASE);
      //    __atomic_fetch_sub(&pread_count, curr_count, __ATOMIC_RELEASE);
      // }
   }
}
      // int found_work = 0;
      // int count = __atomic_load_n(&g_slot_count, __ATOMIC_ACQUIRE);

      // for (int n = 0; n < count; ++n) {
      //    int idx = (start_idx + n) % count;
      //    per_thread_request *req = g_slots[idx];
      //    if (!req) continue;

      //    if (!__atomic_load_n(&req->finished_flag, __ATOMIC_ACQUIRE)) {
      //       int expected = 0;
      //       if (__atomic_compare_exchange_n(&req->claimed_flag, &expected, 1, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
      //       {
      //          // platform_default_log("Setting tid from %lu to %lu tim %lu\n", platform_get_tid(), req->tid, tim);
      //          platform_set_tid(req->tid);
      //          req->entry_number = clockcache_load_untrusted_entry(g_cc, req->addr);

      //          __atomic_store_n(&req->finished_flag, 1, __ATOMIC_RELEASE);
      //          found_work = 1;
      //       }
      //    }
      // }

      // if (!found_work)
      //    platform_sleep(1);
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

void authbekv_init_untrusted_cache(int argc, char *argv[]) {
   int                   config_argc = argc - 1;
   char                **config_argv = argv + 1;
   platform_status       rc;
   bool                  benchmark = FALSE, async = FALSE;
   uint64                seed;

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

   uint8 num_bg_threads[NUM_TASK_TYPES] = { 0, 1 }; // no bg threads
   rc = test_init_task_system(g_hid, g_io, &g_ts, g_splinter_cfg->use_stats, TRUE,
         num_bg_threads);
   if (!SUCCESS(rc)) {
      platform_error_log("Failed to init splinter state: %s\n",
                         platform_status_to_string(rc));
      platform_assert(FALSE);
   }

   rc_allocator_init(&g_al, &g_al_cfg, (io_handle *)g_io, g_hh, g_hid,
                     platform_get_module_id());

   g_cc = TYPED_MALLOC(g_hid, g_cc);
   rc = clockcache_init(g_cc, &g_cache_cfg, (io_handle *)g_io, (allocator *)&g_al,
                        "test", g_ts, g_hh, g_hid, platform_get_module_id());
   platform_assert_status_ok(rc);

   // setup untrusted worker threads
   g_shutdown_flag = 0;

   for (uint32 i = 0; i < g_num_worker_threads; i++) {
      platform_default_log("Creating thread\n");
      platform_thread_create(&g_untrusted_workers[i], TRUE, pool_worker_thread, &g_untrusted_worker_flags[i], g_hid);
   }
}

void authbekv_deinit_untrusted_cache() {
   platform_status       rc = STATUS_OK;
   clockcache_deinit(g_cc);
   platform_free(g_hid, g_cc);
   rc_allocator_deinit(&g_al);
   test_deinit_task_system(g_hid, g_ts);
   io_handle_deinit(g_io);
   platform_free(g_hid, g_io);
   platform_free(g_hid, g_splinter_cfg);
   platform_heap_destroy(&g_hh);

   for(int i = 0; i < MAX_THREADS; i++) {
      if (g_async_write_param_per_thread[i] != NULL) {
         platform_assert(g_async_write_param_per_thread[i]->addr_arr != NULL);
         platform_free(g_hid, g_async_write_param_per_thread[i]->addr_arr);
         platform_assert(g_async_write_param_per_thread[i]->handle_arr != NULL);
         platform_free(g_hid, g_async_write_param_per_thread[i]->handle_arr);

         platform_free(g_hid, g_async_write_param_per_thread[i]);
         g_async_write_param_per_thread[i] = NULL;
      }
   }

   if (!g_shutdown_flag) {
      g_shutdown_flag = 1;
      for (uint32 i = 0; i < g_num_worker_threads; i++) {
         platform_thread_join(g_untrusted_workers[i]);
      }
   }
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
   uint64 start = host_nanos();
   uint64 tid = platform_get_tid();

   // Make sure bytes and adddr are page-aligned
   platform_assert(bytes % g_al.cfg->io_cfg->page_size == 0);
   platform_assert(addr  % g_al.cfg->io_cfg->page_size == 0);

   cache *cc = (cache*) g_cc;

   int copied_len = 0;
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
}

void ocall_load_untrusted_entry(unsigned long addr, uint64 *entry_number) {
   // platform_status status = io_read(g_cc->io, data, cache_page_size((cache*)g_cc), addr);
   // platform_assert_status_ok(status);

   *entry_number = clockcache_load_untrusted_entry((clockcache*)g_cc, addr);
}

unsigned long ocall_pwrite(char *buf, unsigned long bytes, unsigned long addr)
{
   int page_size = g_al.cfg->io_cfg->page_size;
   platform_default_log("%s at %d, bytes=%ld, addr=%lx\n", __func__, __LINE__, bytes, addr);
   // Make sure bytes and adddr are page-aligned
   platform_assert(bytes % page_size == 0);
   platform_assert(addr  % page_size == 0);

   cache *cc = (cache *)g_cc;
   int copied_len = 0;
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
      } else {
         ph = cache_alloc(cc, addr + copied_len, PAGE_TYPE_MISC);
      }
      memcpy(ph->data, buf + copied_len, page_size);
      cache_mark_dirty(cc, ph);
      cache_unlock(cc, ph);
      cache_unclaim(cc, ph);
      cache_unget(cc, ph);
      /* XXX: Maybe pass through whether this is sync?; what type for that matter? */
      cache_page_sync(cc, ph, TRUE, PAGE_TYPE_MISC);
      copied_len += page_size;
   }
   platform_default_log("%s is done\n", __func__);
   return bytes;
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

void ocall_pread_buffer_setup(void) {
   platform_default_log("Setting up ocall buffers for pread\n");
   for (int i = 0; i < NUM_ENCLAVE_THREADS; i++) {
       ocall_pread_buffers[i] = TYPED_MALLOC_MANUAL(platform_get_heap_id(), ocall_pread_buffers[i], g_al.cfg->io_cfg->page_size);
       platform_assert(ocall_pread_buffers[i] != NULL);
   }
}

void ocall_pread_buffer_destroy(void) {
   for (int i = 0; i < NUM_ENCLAVE_THREADS; i++) {
      if (ocall_pread_buffers[i]) {
          platform_free(platform_get_heap_id(), ocall_pread_buffers[i]);
          ocall_pread_buffers[i] = NULL;
      }
  }
}

void ocall_get_untrusted_ptr(unsigned long *untrusted_cc, unsigned long *untrusted_al, unsigned long *untrusted_ts, unsigned long *untrusted_async_write_params_per_thread, unsigned long *untrusted_slots) {
   *untrusted_cc = (uint64) g_cc;
   *untrusted_al = (uint64) &g_al;
   *untrusted_ts = (uint64) g_ts;
   *untrusted_async_write_params_per_thread = (uint64) g_async_write_param_per_thread;
   *untrusted_slots = (uint64) g_slots;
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

void async_reader_thread(void *arg1, void *arg2)
{
   //platform_default_log("%s is called %d\n", __func__, __LINE__);
   async_param *param = (async_param *) arg1;
   bool need_retry;
   int k;
   uint64 *addr_arr = param->addr_arr;
   page_handle **handle_arr = param->handle_arr;
   cache *cc = param->cc;

   cache_assert_me_no_refs(cc);

   platform_semaphore_init(&param->batch_sema, 0, g_hid);

   do {
      need_retry = test_do_read_batch(param);
      if (need_retry) {
         cache_cleanup(cc);
      }
   } while (need_retry);

   //platform_default_log("%s is called %d\n", __func__, __LINE__);
   int ptr;
   int ret = ecall_laio_callback(global_eid, &ptr,
                                 (uint64)param->handle_arr,
                                 param->num_pages,
                                 (uint64)param->req_ptr,
                                 g_al.cfg->io_cfg->page_size,
                                 ASYNC_OP_READ);
   platform_assert(ret == SGX_SUCCESS);
   //platform_default_log("%s is called %d\n", __func__, __LINE__);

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

unsigned long ocall_get_async_req(void)
{
    return 0;
}

#if 0
void sync_reader_thread(void *arg1, void *arg2)
{
   async_param *param = (async_param *)arg1;
   const uint64 *addr_arr = param->addr_arr;
   page_handle **handle_arr = param->handle_arr;
   cache *cc = param->cc;
   uint64 i, k;
   const uint64 num_pages = param->num_pages;

   for (i = 0; i < num_pages; i++) {
      platform_log("%s i=%d\n", __func__, i);
      handle_arr[i] = cache_get(cc, addr_arr[i], TRUE, PAGE_TYPE_MISC);
   }

   int ptr;
   int ret = ecall_laio_callback(global_eid, &ptr,
                                 (uint64)param->handle_arr,
                                 param->num_pages,
                                 (uint64)param->req_ptr,
                                 g_al.cfg->page_size,
                                 ASYNC_OP_READ);
   platform_assert(ret == SGX_SUCCESS);

   for (k = 0; k < num_pages; k++) {
      platform_assert(handle_arr[k] != NULL);
      cache_unget(cc, handle_arr[k]);
      handle_arr[k] = NULL;
   }
   platform_free(g_hid, param->handle_arr);
   platform_free(g_hid, param->addr_arr);
   platform_free(g_hid, param->ctxt);
   platform_free(g_hid, param);
}
#endif

int ocall_fs_read_async(unsigned long req_ptr, unsigned long count, unsigned long addr)
{
   //platform_default_log("%s called at %d, addr=%lx\n", __func__, __LINE__, addr);
   int i;
   platform_status rc;
   async_param *param;
   platform_assert(addr % g_al.cfg->io_cfg->page_size == 0);

   param = TYPED_ZALLOC(g_hid, param);
   param->cc = (cache *)g_cc;
   param->req_ptr = req_ptr;
   param->num_pages = count;
   param->handle_arr = TYPED_ARRAY_ZALLOC(g_hid, param->handle_arr, param->num_pages);
   param->addr_arr =  TYPED_ARRAY_ZALLOC(g_hid, param->addr_arr, param->num_pages);
   param->was_async_arr= TYPED_ARRAY_ZALLOC(g_hid, param->was_async_arr, param->num_pages);
   param->ctxt =  TYPED_ARRAY_ZALLOC(g_hid, param->ctxt, param->num_pages);

   for (i = 0; i < param->num_pages; i++) {
      param->addr_arr[i] = addr + g_al.cfg->io_cfg->page_size * i;
   }

   rc = task_enqueue(g_ts, TASK_TYPE_NORMAL, async_reader_thread, param, FALSE);
   platform_assert(STATUS_IS_EQ(rc, STATUS_OK));

   return 0;
}

void sync_writer_thread(void *arg1, void *arg2)
{

   platform_assert(0); // This function should not be called in the current implementation

//    async_param *param = (async_param *)arg1;
//    const uint64 *addr_arr = param->addr_arr;
//    page_handle **handle_arr = param->handle_arr;
//    cache *cc = param->cc;
//    cache_assert_me_no_refs(cc);
//    uint64 i, k;
//    const uint64 num_pages = param->num_pages;

//    for (i = 0; i < num_pages; i++) {
//       page_handle tmp = { .disk_addr = addr_arr[i] };
//       if (cache_present(cc, &tmp)) {
//          page_reference ref = {.addr = addr_arr[i]};
//          handle_arr[i] = cache_get_no_auth(cc, &ref, TRUE, PAGE_TYPE_MISC);
//          cache_claim(cc, handle_arr[i]);
//          cache_lock(cc, handle_arr[i]);
//       } else {
//          handle_arr[i] = cache_alloc(cc, addr_arr[i], PAGE_TYPE_MISC);
//       }
//    }

//    int ptr;
//    int ret = ecall_laio_callback(global_eid, &ptr,
//                                  (uint64)param->handle_arr,
//                                  param->num_pages,
//                                  (uint64)param->req_ptr,
//                                  g_al.cfg->io_cfg->page_size,
//                                  ASYNC_OP_WRITE);
//    platform_assert(ret == SGX_SUCCESS);

//    for (k = 0; k < num_pages; k++) {
//       platform_assert(handle_arr[k] != NULL);
//       cache_mark_dirty(cc, handle_arr[k]);
//       cache_unlock(cc, handle_arr[k]);
//       cache_unclaim(cc, handle_arr[k]);
//       /* DEP 10/18/24: Isn't this the sync writer thread? */
//       cache_page_sync(cc, handle_arr[k], TRUE, PAGE_TYPE_LOG);
//       cache_unget(cc, handle_arr[k]);
//       handle_arr[k] = NULL;
//    }
//    platform_free(g_hid, param->handle_arr);
//    platform_free(g_hid, param->addr_arr);
//    platform_free(g_hid, param->ctxt);
//    platform_free(g_hid, param);
//    cache_assert_me_no_refs(cc);
}

void ocall_fs_write_async(unsigned long count, unsigned long addr)
{
   platform_assert(addr % g_al.cfg->io_cfg->page_size == 0); 

   int i;
   platform_status rc;
   threadid tid = platform_get_tid();
   
   async_write_param *param = g_async_write_param_per_thread[tid];
   if(param == NULL) {
      param = TYPED_ZALLOC(g_hid, param);
      g_async_write_param_per_thread[tid] = param;
   } 

   param->cc = (cache *)g_cc;
   param->ts = g_ts;

   if(param->addr_arr == NULL && param->handle_arr == NULL) {
      // If the arrays are not allocated, allocate them.
      // Allocate enough space to prevent reallocation.
      unsigned long num_pages = 128;
      if(count > 128) {
         num_pages = count;
      }

      param->addr_arr =  TYPED_ARRAY_ZALLOC(g_hid, param->addr_arr, num_pages);
      param->handle_arr = TYPED_ARRAY_ZALLOC(g_hid, param->handle_arr, num_pages);
      param->curr_arr_size = num_pages;
   } else if (param->addr_arr != NULL && param->handle_arr != NULL) { 
      // If the arrays are already allocated, check if we need to resize them
      if(param->curr_arr_size < count) {
         platform_free(g_hid, param->addr_arr);
         platform_free(g_hid, param->handle_arr);
         param->addr_arr =  TYPED_ARRAY_ZALLOC(g_hid, param->addr_arr, count);
         param->handle_arr = TYPED_ARRAY_ZALLOC(g_hid, param->handle_arr, count);
         param->curr_arr_size = count;
      }
   } else {
      platform_assert(0); // Should not happen, both should be NULL or both should be non-NULL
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
  //platform_default_log("%s is caled\n", __func__);
  cache_cleanup((cache*)g_cc);
}

void ocall_laio_cleanup_all(void)
{
  //cache_cleanup((cache*)g_cc);
  //platform_default_log("%s is caled, count_dirty=%d\n", __func__, cache_count_dirty((cache*)g_cc));
  //io_cleanup_all(g_cc->io);
}

void* ocall_register_thread(unsigned long* tid) {
   size_t scratch_size = trunk_get_scratch_size();
   task_register_this_thread(g_ts, scratch_size);

   // __atomic_store_n(&slot->finished_flag, 1, __ATOMIC_RELAXED);
   // __atomic_store_n(&slot->claimed_flag, 0, __ATOMIC_RELAXED);
   // slot->tid = platform_get_tid();

   // int slot_found_idx = -1; 

   // int current_count = __atomic_load_n(&g_slot_count, __ATOMIC_ACQUIRE);
   // for (uint32 i = 0; i < current_count; i++) {
   //    per_thread_request *expected_null = NULL;
   //    if (__atomic_compare_exchange_n(&g_slots[i], &expected_null, slot, FALSE, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
   //       slot_found_idx = i;
   //       break;
   //    }
   // }
   int curr = __atomic_fetch_add(&assignment_counter, 1, __ATOMIC_RELEASE);
   void *flags = NULL;
   if(curr < DEFAULT_WORKER_THREADS) {
      flags = &g_untrusted_worker_flags[curr];
   } 
   *tid = platform_get_tid();
   cpu_set_t cpuset;
   CPU_ZERO(&cpuset);
   CPU_SET(curr + 2, &cpuset);  // Pin to core 0
   pthread_setaffinity_np(pthread_self(), sizeof(cpuset), &cpuset);

   // if (slot_found_idx == -1) {
   //    int new_idx = __atomic_fetch_add(&g_slot_count, 1, __ATOMIC_RELEASE);
   //    platform_assert(new_idx < NUM_ENCLAVE_THREADS);
   //    slot_found_idx = new_idx;
   //    g_slots[new_idx] = slot;
   // }

   return flags;
}

void ocall_deregister_thread() {
   task_deregister_this_thread(g_ts);
   __atomic_fetch_sub(&assignment_counter, 1, __ATOMIC_RELEASE);

   // per_thread_request *slot = (per_thread_request *)slot_ptr;
   // if (slot) {

   //    uint32 current_count = __atomic_load_n(&g_slot_count, __ATOMIC_ACQUIRE);
   //    for (uint32 i = 0; i < current_count; i++) {
   //       if (g_slots[i] == slot) {
   //          per_thread_request *expected = slot;

   //          if (__atomic_compare_exchange_n(&g_slots[i], &expected, NULL, FALSE, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
   //             break;
   //          }
   //       }
   //    }
   // }
}

void ocall_register_thread_no_flag(unsigned long* tid) {
   size_t scratch_size = trunk_get_scratch_size();
   task_register_this_thread(g_ts, scratch_size);
   *tid = platform_get_tid();
}

void ocall_deregister_thread_no_flag() {
   task_deregister_this_thread(g_ts);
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
