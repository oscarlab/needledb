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

extern sgx_enclave_id_t global_eid;
extern void print_hex(const char *buf, int length, int width, int error);

#define AUTHBEKV_MAX_SPLINTERS 1
#define CC_DEFAULT_MAX_IO_EVENTS 32
#define LAIO_HAND_BATCH_SIZE 32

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

void sgx_ret_check(int ret) {
   if (ret == SGX_SUCCESS) {
       platform_assert(ret == SGX_SUCCESS);
   }
   // General errors
   else if (ret == SGX_ERROR_UNEXPECTED) {
       platform_assert(ret != SGX_ERROR_UNEXPECTED);
   }
   else if (ret == SGX_ERROR_INVALID_PARAMETER) {
       platform_assert(ret != SGX_ERROR_INVALID_PARAMETER);
   }
   else if (ret == SGX_ERROR_OUT_OF_MEMORY) {
       platform_assert(ret != SGX_ERROR_OUT_OF_MEMORY);
   }
   else if (ret == SGX_ERROR_ENCLAVE_LOST) {
       platform_assert(ret != SGX_ERROR_ENCLAVE_LOST);
   }
   else if (ret == SGX_ERROR_INVALID_STATE) {
       platform_assert(ret != SGX_ERROR_INVALID_STATE);
   }
   else if (ret == SGX_ERROR_FEATURE_NOT_SUPPORTED) {
       platform_assert(ret != SGX_ERROR_FEATURE_NOT_SUPPORTED);
   }
   else if (ret == SGX_PTHREAD_EXIT) {
       platform_assert(ret != SGX_PTHREAD_EXIT);
   }
   // Enclave call errors
   else if (ret == SGX_ERROR_INVALID_FUNCTION) {
       platform_assert(ret != SGX_ERROR_INVALID_FUNCTION);
   }
   else if (ret == SGX_ERROR_OUT_OF_TCS) {
       platform_assert(ret != SGX_ERROR_OUT_OF_TCS);
   }
   else if (ret == SGX_ERROR_ENCLAVE_CRASHED) {
       platform_assert(ret != SGX_ERROR_ENCLAVE_CRASHED);
   }
   else if (ret == SGX_ERROR_ECALL_NOT_ALLOWED) {
       platform_assert(ret != SGX_ERROR_ECALL_NOT_ALLOWED);
   }
   else if (ret == SGX_ERROR_OCALL_NOT_ALLOWED) {
       platform_assert(ret != SGX_ERROR_OCALL_NOT_ALLOWED);
   }
   else if (ret == SGX_ERROR_STACK_OVERRUN) {
       platform_assert(ret != SGX_ERROR_STACK_OVERRUN);
   }
   // Enclave loading errors
   else if (ret == SGX_ERROR_UNDEFINED_SYMBOL) {
       platform_assert(ret != SGX_ERROR_UNDEFINED_SYMBOL);
   }
   else if (ret == SGX_ERROR_INVALID_ENCLAVE) {
       platform_assert(ret != SGX_ERROR_INVALID_ENCLAVE);
   }
   else if (ret == SGX_ERROR_INVALID_ENCLAVE_ID) {
       platform_assert(ret != SGX_ERROR_INVALID_ENCLAVE_ID);
   }
   else if (ret == SGX_ERROR_INVALID_SIGNATURE) {
       platform_assert(ret != SGX_ERROR_INVALID_SIGNATURE);
   }
   else if (ret == SGX_ERROR_NDEBUG_ENCLAVE) {
       platform_assert(ret != SGX_ERROR_NDEBUG_ENCLAVE);
   }
   else if (ret == SGX_ERROR_OUT_OF_EPC) {
       platform_assert(ret != SGX_ERROR_OUT_OF_EPC);
   }
   else if (ret == SGX_ERROR_NO_DEVICE) {
       platform_assert(ret != SGX_ERROR_NO_DEVICE);
   }
   else if (ret == SGX_ERROR_MEMORY_MAP_CONFLICT) {
       platform_assert(ret != SGX_ERROR_MEMORY_MAP_CONFLICT);
   }
   else if (ret == SGX_ERROR_INVALID_METADATA) {
       platform_assert(ret != SGX_ERROR_INVALID_METADATA);
   }
   else if (ret == SGX_ERROR_DEVICE_BUSY) {
       platform_assert(ret != SGX_ERROR_DEVICE_BUSY);
   }
   else if (ret == SGX_ERROR_INVALID_VERSION) {
       platform_assert(ret != SGX_ERROR_INVALID_VERSION);
   }
   else if (ret == SGX_ERROR_MODE_INCOMPATIBLE) {
       platform_assert(ret != SGX_ERROR_MODE_INCOMPATIBLE);
   }
   else if (ret == SGX_ERROR_ENCLAVE_FILE_ACCESS) {
       platform_assert(ret != SGX_ERROR_ENCLAVE_FILE_ACCESS);
   }
   else if (ret == SGX_ERROR_INVALID_MISC) {
       platform_assert(ret != SGX_ERROR_INVALID_MISC);
   }
   else if (ret == SGX_ERROR_INVALID_LAUNCH_TOKEN) {
       platform_assert(ret != SGX_ERROR_INVALID_LAUNCH_TOKEN);
   }
   // Cryptographic errors
   else if (ret == SGX_ERROR_MAC_MISMATCH) {
       platform_assert(ret != SGX_ERROR_MAC_MISMATCH);
   }
   else if (ret == SGX_ERROR_INVALID_ATTRIBUTE) {
       platform_assert(ret != SGX_ERROR_INVALID_ATTRIBUTE);
   }
   else if (ret == SGX_ERROR_INVALID_CPUSVN) {
       platform_assert(ret != SGX_ERROR_INVALID_CPUSVN);
   }
   else if (ret == SGX_ERROR_INVALID_ISVSVN) {
       platform_assert(ret != SGX_ERROR_INVALID_ISVSVN);
   }
   else if (ret == SGX_ERROR_INVALID_KEYNAME) {
       platform_assert(ret != SGX_ERROR_INVALID_KEYNAME);
   }
   // Service errors
   else if (ret == SGX_ERROR_SERVICE_UNAVAILABLE) {
       platform_assert(ret != SGX_ERROR_SERVICE_UNAVAILABLE);
   }
   else if (ret == SGX_ERROR_SERVICE_TIMEOUT) {
       platform_assert(ret != SGX_ERROR_SERVICE_TIMEOUT);
   }
   else if (ret == SGX_ERROR_AE_INVALID_EPIDBLOB) {
       platform_assert(ret != SGX_ERROR_AE_INVALID_EPIDBLOB);
   }
   else if (ret == SGX_ERROR_SERVICE_INVALID_PRIVILEGE) {
       platform_assert(ret != SGX_ERROR_SERVICE_INVALID_PRIVILEGE);
   }
   else if (ret == SGX_ERROR_EPID_MEMBER_REVOKED) {
       platform_assert(ret != SGX_ERROR_EPID_MEMBER_REVOKED);
   }
   else if (ret == SGX_ERROR_UPDATE_NEEDED) {
       platform_assert(ret != SGX_ERROR_UPDATE_NEEDED);
   }
   else if (ret == SGX_ERROR_NETWORK_FAILURE) {
       platform_assert(ret != SGX_ERROR_NETWORK_FAILURE);
   }
   else if (ret == SGX_ERROR_AE_SESSION_INVALID) {
       platform_assert(ret != SGX_ERROR_AE_SESSION_INVALID);
   }
   else if (ret == SGX_ERROR_BUSY) {
       platform_assert(ret != SGX_ERROR_BUSY);
   }
   else if (ret == SGX_ERROR_MC_NOT_FOUND) {
       platform_assert(ret != SGX_ERROR_MC_NOT_FOUND);
   }
   else if (ret == SGX_ERROR_MC_NO_ACCESS_RIGHT) {
       platform_assert(ret != SGX_ERROR_MC_NO_ACCESS_RIGHT);
   }
   else if (ret == SGX_ERROR_MC_USED_UP) {
       platform_assert(ret != SGX_ERROR_MC_USED_UP);
   }
   else if (ret == SGX_ERROR_MC_OVER_QUOTA) {
       platform_assert(ret != SGX_ERROR_MC_OVER_QUOTA);
   }
   else if (ret == SGX_ERROR_KDF_MISMATCH) {
       platform_assert(ret != SGX_ERROR_KDF_MISMATCH);
   }
   else if (ret == SGX_ERROR_UNRECOGNIZED_PLATFORM) {
       platform_assert(ret != SGX_ERROR_UNRECOGNIZED_PLATFORM);
   }
   else if (ret == SGX_ERROR_UNSUPPORTED_CONFIG) {
       platform_assert(ret != SGX_ERROR_UNSUPPORTED_CONFIG);
   }
   // Privilege errors
   else if (ret == SGX_ERROR_NO_PRIVILEGE) {
       platform_assert(ret != SGX_ERROR_NO_PRIVILEGE);
   }
   // SGX Protected Code Loader errors
   else if (ret == SGX_ERROR_PCL_ENCRYPTED) {
       platform_assert(ret != SGX_ERROR_PCL_ENCRYPTED);
   }
   else if (ret == SGX_ERROR_PCL_NOT_ENCRYPTED) {
       platform_assert(ret != SGX_ERROR_PCL_NOT_ENCRYPTED);
   }
   else if (ret == SGX_ERROR_PCL_MAC_MISMATCH) {
       platform_assert(ret != SGX_ERROR_PCL_MAC_MISMATCH);
   }
   else if (ret == SGX_ERROR_PCL_SHA_MISMATCH) {
       platform_assert(ret != SGX_ERROR_PCL_SHA_MISMATCH);
   }
   else if (ret == SGX_ERROR_PCL_GUID_MISMATCH) {
       platform_assert(ret != SGX_ERROR_PCL_GUID_MISMATCH);
   }
   // File API errors
   else if (ret == SGX_ERROR_FILE_BAD_STATUS) {
       platform_assert(ret != SGX_ERROR_FILE_BAD_STATUS);
   }
   else if (ret == SGX_ERROR_FILE_NO_KEY_ID) {
       platform_assert(ret != SGX_ERROR_FILE_NO_KEY_ID);
   }
   else if (ret == SGX_ERROR_FILE_NAME_MISMATCH) {
       platform_assert(ret != SGX_ERROR_FILE_NAME_MISMATCH);
   }
   else if (ret == SGX_ERROR_FILE_NOT_SGX_FILE) {
       platform_assert(ret != SGX_ERROR_FILE_NOT_SGX_FILE);
   }
   else if (ret == SGX_ERROR_FILE_CANT_OPEN_RECOVERY_FILE) {
       platform_assert(ret != SGX_ERROR_FILE_CANT_OPEN_RECOVERY_FILE);
   }
   else if (ret == SGX_ERROR_FILE_CANT_WRITE_RECOVERY_FILE) {
       platform_assert(ret != SGX_ERROR_FILE_CANT_WRITE_RECOVERY_FILE);
   }
   else if (ret == SGX_ERROR_FILE_RECOVERY_NEEDED) {
       platform_assert(ret != SGX_ERROR_FILE_RECOVERY_NEEDED);
   }
   else if (ret == SGX_ERROR_FILE_FLUSH_FAILED) {
       platform_assert(ret != SGX_ERROR_FILE_FLUSH_FAILED);
   }
   else if (ret == SGX_ERROR_FILE_CLOSE_FAILED) {
       platform_assert(ret != SGX_ERROR_FILE_CLOSE_FAILED);
   }
   // Attestation errors
   else if (ret == SGX_ERROR_UNSUPPORTED_ATT_KEY_ID) {
       platform_assert(ret != SGX_ERROR_UNSUPPORTED_ATT_KEY_ID);
   }
   else if (ret == SGX_ERROR_ATT_KEY_CERTIFICATION_FAILURE) {
       platform_assert(ret != SGX_ERROR_ATT_KEY_CERTIFICATION_FAILURE);
   }
   else if (ret == SGX_ERROR_ATT_KEY_UNINITIALIZED) {
       platform_assert(ret != SGX_ERROR_ATT_KEY_UNINITIALIZED);
   }
   else if (ret == SGX_ERROR_INVALID_ATT_KEY_CERT_DATA) {
       platform_assert(ret != SGX_ERROR_INVALID_ATT_KEY_CERT_DATA);
   }
   else if (ret == SGX_ERROR_PLATFORM_CERT_UNAVAILABLE) {
       platform_assert(ret != SGX_ERROR_PLATFORM_CERT_UNAVAILABLE);
   }
   // Internal errors
   else if (ret == SGX_INTERNAL_ERROR_ENCLAVE_CREATE_INTERRUPTED) {
       platform_assert(ret != SGX_INTERNAL_ERROR_ENCLAVE_CREATE_INTERRUPTED);
   }
   else {
       // Unknown error code - this shouldn't happen with valid SGX return codes
       platform_assert(0); // Force assertion failure for unknown error codes
   }
}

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

unsigned long ocall_pread(char *buf, unsigned long bytes, unsigned long addr, unsigned long tid)
{
   platform_set_tid(tid + 1);
   uint64 start = host_nanos();

   // Make sure bytes and adddr are page-aligned
   platform_assert(bytes % g_al.cfg->io_cfg->page_size == 0);
   platform_assert(addr  % g_al.cfg->io_cfg->page_size == 0);

   cache *cc = (cache*) g_cc;

   int copied_len = 0;
   while (copied_len < bytes) {
      page_reference ref = {.addr = addr + copied_len};
      page_handle *ph = cache_get_no_auth(cc, &ref, TRUE, PAGE_TYPE_MISC);
      memcpy(buf + copied_len, ph->data, g_al.cfg->io_cfg->page_size);
      cache_unget(cc, ph);
      copied_len += g_al.cfg->io_cfg->page_size;
   }
   read_count += 1;
   read_time_ns += (host_nanos() - start);
   return bytes;
}

unsigned long ocall_pwrite(char *buf, unsigned long bytes, unsigned long addr, unsigned long tid)
{
   platform_set_tid(tid + 1);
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
   // platform_default_log("%s is done\n", __func__);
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

#define ASYNC_OP_READ (1)
#define ASYNC_OP_WRITE (0)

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
   async_param *param = (async_param *)arg1;
   const uint64 *addr_arr = param->addr_arr;
   page_handle **handle_arr = param->handle_arr;
   cache *cc = param->cc;
   uint64 i, k;
   const uint64 num_pages = param->num_pages;

   for (i = 0; i < num_pages; i++) {
      page_handle tmp = { .disk_addr = addr_arr[i] };
      if (cache_present(cc, &tmp)) {
         page_reference ref = {.addr = addr_arr[i]};
         handle_arr[i] = cache_get_no_auth(cc, &ref, TRUE, PAGE_TYPE_MISC);
         cache_claim(cc, handle_arr[i]);
         cache_lock(cc, handle_arr[i]);
      } else {
         handle_arr[i] = cache_alloc(cc, addr_arr[i], PAGE_TYPE_MISC);
      }
   }

   int ptr;
   int ret = ecall_laio_callback(global_eid, &ptr,
                                 (uint64)param->handle_arr,
                                 param->num_pages,
                                 (uint64)param->req_ptr,
                                 g_al.cfg->io_cfg->page_size,
                                 ASYNC_OP_WRITE);
   sgx_ret_check(ret);
   platform_assert(ret == SGX_SUCCESS);

   for (k = 0; k < num_pages; k++) {
      platform_assert(handle_arr[k] != NULL);
      cache_mark_dirty(cc, handle_arr[k]);
      cache_unlock(cc, handle_arr[k]);
      cache_unclaim(cc, handle_arr[k]);
      /* DEP 10/18/24: Isn't this the sync writer thread? */
      cache_page_sync(cc, handle_arr[k], TRUE, PAGE_TYPE_LOG);
      cache_unget(cc, handle_arr[k]);
      handle_arr[k] = NULL;
   }
   platform_free(g_hid, param->handle_arr);
   platform_free(g_hid, param->addr_arr);
   platform_free(g_hid, param->ctxt);
   platform_free(g_hid, param);
}

int ocall_fs_write_async(unsigned long req_ptr, unsigned long count, unsigned long addr)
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
   param->addr_arr =  TYPED_ARRAY_ZALLOC(g_hid, param->addr_arr, param->num_pages);
   param->ctxt =  TYPED_ARRAY_ZALLOC(g_hid, param->ctxt, param->num_pages);

   //platform_log("%s is called, addr=%lx\n", __func__, addr);
   for (i = 0; i < param->num_pages; i++) {
       param->addr_arr[i] = addr + g_al.cfg->io_cfg->page_size * i;
   }

   rc = task_enqueue(g_ts, TASK_TYPE_NORMAL, sync_writer_thread, param, FALSE);
   platform_assert(STATUS_IS_EQ(rc, STATUS_OK));

   return 0;
}

void ocall_laio_cleanup(unsigned long count)
{
  //platform_default_log("%s is caled\n", __func__);
  //cache_cleanup((cache*)g_cc);
}

void ocall_laio_cleanup_all(void)
{
  //cache_cleanup((cache*)g_cc);
  //platform_default_log("%s is caled, count_dirty=%d\n", __func__, cache_count_dirty((cache*)g_cc));
  //io_cleanup_all(g_cc->io);
}

void ocall_register_thread() {
   size_t scratch_size = trunk_get_scratch_size();
   task_register_this_thread(g_ts, scratch_size);

}

void ocall_deregister_thread() {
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
