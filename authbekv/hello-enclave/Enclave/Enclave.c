#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>

#include "Enclave_t.h"

#include "platform.h"

#include "config.h"
#include "splinterdb/data.h"
#include "splinterdb/splinterdb.h"
#include "splinterdb/default_data_config.h"
#include "rc_allocator.h"
#include "sig.h"

#include "allocator.h"
#include "btree.h"
#include "clockcache.h"
#include "io.h"
#include "iterator.h"
#include "task.h"
#include "test_data.h"
#include "util.h"
#include "poison.h"
#include "async.h"
#ifndef SGX1_OPTIMIZED
#include "mpmc.h"
#endif // !SGX1_OPTIMIZED

//////////////////////////////////
///////////////// Time //////////
//////////////////////////////////
#include "timer_dev.h"
struct timer_dev *timer = NULL;
//////////////////////////////////
//////////////////////////////////
//////////////////////////////////
#define NUM_MEMTABLES_PER_TABLE (2)
#define NUM_CONFIG (1)

extern void laio_callback(io_async_req *req);

// Global variables
#ifdef SGX1_OPTIMIZED
static async_write_param** untrusted_async_write_param_per_thread = NULL;
#else // !SGX1_OPTIMIZED
static rc_allocator*         g_untrusted_al;
#endif // SGX1_OPTIMIZED

// For task_system initialization
static bool use_stats = FALSE;
static bool use_bg_threads = FALSE;
static uint8 num_bg_threads[NUM_TASK_TYPES] = { 0 };

#ifndef SGX1_OPTIMIZED
static queue_entry*        untrusted_queue_entries;
static mpmc_queue_t*       untrusted_submission_queue;
static mpmc_queue_t*       untrusted_response_queue;
static mpmc_queue_t*       untrusted_free_queue;
#endif // !SGX1_OPTIMIZED

#define BUF_SIZE 2048

// sgx_printf: Invokes OCALL to display the enclave buffer to the terminal
int sgx_printf(const char *fmt, ...) {
  char buf[BUF_SIZE] = {'\0'};
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, BUF_SIZE, fmt, ap);
  va_end(ap);
  ocall_print(buf);
  return (int)platform_strnlen(buf, BUF_SIZE - 1) + 1;
}

void sgx_platform_get_real_time(uint64 *timestamp) {
   ocall_platform_get_real_time(timestamp);
}

void authbekv_sleep(int sec) {
   ocall_sleep(sec);
}

void sgx_printf_hex(const char* buf, int len) { ocall_print_hex(buf, len); }


void dump_print(void) {
#ifdef NEEDLEDB_MEASUREMENT
   needledb_measurement_record_ecall(NEEDLEDB_ECALL_DUMP_PRINT);
#endif
   platform_default_log("dump_print is called ...\n");
}

int ecall_laio_callback(uint64 handle_arr, unsigned long num_pages,
                        uint64 req_ptr, int page_size,
                        int is_read) {
#ifdef NEEDLEDB_MEASUREMENT
   needledb_measurement_record_ecall(NEEDLEDB_ECALL_LAIO_CALLBACK);
#endif
   page_handle **handles = (page_handle **)handle_arr;
   io_async_req *req = (io_async_req *)req_ptr;
   int i = 0;

   //platform_default_log("%s handles[0]->disk_addr=%lx\n", __func__, handles[0]->disk_addr);
   platform_assert(req->count == num_pages);
   for (i = 0; i < num_pages; i++) {
      if (handles[i] != NULL) {
         if (is_read == 1) {
            memcpy(req->iovec[i].iov_base, handles[i]->data, page_size);
         } else {
            memcpy(handles[i]->data, req->iovec[i].iov_base, page_size);
         }
      }
   }
   laio_callback(req);
   return 0;
}

int authbekv_fs_open(char *name, int len, int flags, unsigned int perms) {
  int fd;
  sgx_status_t ret = ocall_open(&fd, name, len, flags, perms);
  return fd;
}

int authbekv_fs_close(int fd) {
   int ptr;
   int ret = ocall_close(&ptr, fd);
   return ret;
}

int authbekv_fs_pread(void *buf, unsigned long bytes, unsigned long addr) {
   sgx_status_t ret;
   unsigned long read_bytes;
#ifdef SGX1_OPTIMIZED
   void *untrusted_buf = NULL;
   ret = ocall_pread(&read_bytes, &untrusted_buf, bytes, addr);
   platform_assert(ret == SGX_SUCCESS);
   platform_assert(read_bytes == bytes);
   platform_assert(untrusted_buf != NULL);
   memcpy(buf, untrusted_buf, bytes);
   return bytes;
#else // !SGX1_OPTIMIZED
   unsigned long curr_addr = addr;
   unsigned long total_read = 0;
   char *dest_buf = (char *)buf;
   // Read up to 1 MiB per request. The untrusted side's per-thread buffer
   // (page_cache, allocated in App/authbekv.c) holds 256 pages, 1 MiB with
   // 4 KiB pages.
   const unsigned long CHUNK_SIZE = 1024 * 1024;

   per_thread_request *req = platform_get_request();
   
   while (total_read < bytes) {
      unsigned long bytes_to_read = (bytes - total_read > CHUNK_SIZE) ? 
                                    CHUNK_SIZE : (bytes - total_read);
      req->addr = curr_addr;
      req->bytes_to_read = bytes_to_read;

      // submit request
      __atomic_store_n(&req->state_flag, STATE_SUBMITTED, __ATOMIC_RELEASE);

      // wait until finish
      while (__atomic_load_n(&req->state_flag, __ATOMIC_ACQUIRE) != STATE_FINISHED) {
         platform_sleep(1);
      }
      read_bytes = req->return_code;
      platform_assert(read_bytes == bytes_to_read);

      // copy into trusted buffer
      memcpy(dest_buf + total_read, req->page_cache, read_bytes);
      total_read += read_bytes;
      curr_addr += read_bytes;
   }
   
   return total_read;
#endif // SGX1_OPTIMIZED
}

int authbekv_fs_pwrite(void *buf, unsigned long bytes, unsigned long addr) {
   sgx_status_t ret;

   unsigned long written_bytes;
   platform_default_log("%s is called\n", __func__);
   ret = ocall_pwrite(&written_bytes, buf, bytes, addr);
   platform_assert(ret == SGX_SUCCESS);
   platform_assert(written_bytes == bytes);
   return bytes;
}

int authbekv_fs_io_setup(unsigned long *clock_cache_ptr,
                         unsigned long *ioh_ptr, int *fd) {
   int ptr;
   sgx_status_t ret = ocall_io_setup(&ptr, clock_cache_ptr, ioh_ptr, fd);
   platform_assert(ret == SGX_SUCCESS && ptr == 0);
   return 0;
}

int authbekv_fs_io_destroy(void) {
   int ptr;
   sgx_status_t ret = ocall_io_destroy(&ptr);
   platform_assert(ret == SGX_SUCCESS && ptr == 0);
   return 0;
}

int authbekv_fs_pread_buffer_setup() {
#ifdef SGX1_OPTIMIZED
   sgx_status_t status = ocall_pread_buffer_setup();
   platform_assert(status == SGX_SUCCESS);
#endif // SGX1_OPTIMIZED
   return 0;
}

int authbekv_fs_pread_buffer_destroy(void) {
#ifdef SGX1_OPTIMIZED
   sgx_status_t status = ocall_pread_buffer_destroy();
   platform_assert(status == SGX_SUCCESS);
#endif // SGX1_OPTIMIZED
   return 0;
}

int authbekv_get_untrusted_ptr(unsigned long *untrusted_cc, // clockcache pointer
                               unsigned long *untrusted_al, // allocator pointer
                               unsigned long *untrusted_ts, // task system pointer
                               unsigned long *untrusted_async_write_params_per_thread) {
   unsigned long unused_cc = 0;
   unsigned long unused_async_write_params = 0;
   unsigned long unused_submission_queue = 0;
   unsigned long unused_response_queue = 0;
   unsigned long unused_free_queue = 0;
   unsigned long unused_queue_entries = 0;

   if (untrusted_cc == NULL) {
      untrusted_cc = &unused_cc;
   }
   if (untrusted_async_write_params_per_thread == NULL) {
      untrusted_async_write_params_per_thread = &unused_async_write_params;
   }

   sgx_status_t ret = ocall_get_untrusted_ptr(
      untrusted_cc,
      untrusted_al,
      untrusted_ts,
      untrusted_async_write_params_per_thread,
#ifdef SGX1_OPTIMIZED
      &unused_submission_queue,
      &unused_response_queue,
      &unused_free_queue,
      &unused_queue_entries
#else // !SGX1_OPTIMIZED
      (unsigned long *)&untrusted_submission_queue,
      (unsigned long *)&untrusted_response_queue,
      (unsigned long *)&untrusted_free_queue,
      (unsigned long *)&untrusted_queue_entries
#endif // SGX1_OPTIMIZED
   );
   platform_assert(ret == SGX_SUCCESS && *untrusted_al != 0 && *untrusted_ts != 0);
#ifdef SGX1_OPTIMIZED
   platform_assert(*untrusted_cc != 0 && *untrusted_async_write_params_per_thread != 0);
#else // !SGX1_OPTIMIZED
   platform_assert(untrusted_submission_queue != NULL && untrusted_response_queue != NULL && untrusted_free_queue != NULL && untrusted_queue_entries != NULL);

   g_untrusted_al = (rc_allocator*)(*untrusted_al);
#endif // SGX1_OPTIMIZED
   return 0;
}

void authbekv_set_async_write_param_pointer(unsigned long async_write_param_per_thread) {
#ifdef SGX1_OPTIMIZED
   untrusted_async_write_param_per_thread = (async_write_param **)async_write_param_per_thread;
   platform_assert(untrusted_async_write_param_per_thread != NULL);
#else // !SGX1_OPTIMIZED
   (void)async_write_param_per_thread;
#endif // SGX1_OPTIMIZED
}

// equivalent to io_cleanup, clockcache_wait, etc.
int authbekv_laio_cleanup(unsigned long count) {
#ifdef SGX1_OPTIMIZED
   sgx_status_t status = ocall_laio_cleanup(count);
   platform_assert(status == SGX_SUCCESS);
   return 0;
#else // !SGX1_OPTIMIZED
   uint64 index;
   uint64 async_id = platform_get_async_id();
   uint64 page_size = g_untrusted_al->cfg->io_cfg->page_size;

   for (int i = 0; ((count == 0) || (i < count)); i++) {
      // process response
      int ret = mpmc_dequeue(untrusted_response_queue, 0, &index);
      if(ret) {
         queue_entry* entry = &untrusted_queue_entries[index]; 
         io_async_req* req = (io_async_req*) entry->trusted_req_ptr;

         if(entry->is_read) {
            for(int i = 0; i < req->count; i++) {
               memcpy(req->iovec[i].iov_base, &entry->buffer[i * page_size], page_size);
            }
         }
         laio_callback(req);
         __sync_synchronize();
         // readd entry into free list
         mpmc_enqueue(untrusted_free_queue, async_id, index);
      } else {
         break;
      }
   }

   return 0;
#endif // SGX1_OPTIMIZED
}

#ifndef SGX1_OPTIMIZED
// The free and submission queues have one producer ring per async id.
uint64 authbekv_async_id_count(void) {
   return untrusted_submission_queue->num_producers;
}
#endif // !SGX1_OPTIMIZED

int authbekv_fs_read_async(unsigned long req_ptr,
                           unsigned long count,
                           unsigned long addr) {
#ifdef SGX1_OPTIMIZED
   int ptr;
   sgx_status_t status = ocall_fs_read_async(&ptr, req_ptr, count, addr);
   platform_assert(status == SGX_SUCCESS && ptr == 0);
   return 0;
#else // !SGX1_OPTIMIZED
   uint64 async_id = platform_get_async_id();
   // platform_default_log("async id is set to be %lu\n");

   uint64 index;
   while(!mpmc_dequeue(untrusted_free_queue, async_id, &index)) {
      authbekv_laio_cleanup(0);
   }

   queue_entry* entry = &untrusted_queue_entries[index]; 
   io_async_req* req = (io_async_req*) req_ptr;

   uint64 page_size = g_untrusted_al->cfg->io_cfg->page_size;
   // update metadata
   entry->is_read = TRUE; 
   entry->addr  = addr;
   entry->trusted_req_ptr = req_ptr;
   entry->iovec.iov_base = &entry->buffer[0]; 
   entry->iovec.iov_len = req->bytes;
   platform_assert(count * page_size == req->bytes);
   // platform_default_log("queuing into submission queue %lu with req ptr %p\n", index, req);
    __sync_synchronize();
   bool ret = mpmc_enqueue(untrusted_submission_queue, async_id, index);
   if(!ret) {
      platform_default_log("failed enqueue at authbekv read async\n");
      platform_assert(0);
   }

   return 0;
#endif // SGX1_OPTIMIZED
}

int authbekv_fs_write_async(unsigned long req_ptr,
                            unsigned long count,
                            unsigned long addr) {

#ifdef SGX1_OPTIMIZED
   threadid untrusted_tid = platform_get_tid_untrusted();
   unsigned long written_bytes;
   sgx_status_t status;
   io_async_req *req = (io_async_req *)req_ptr;

   platform_assert(req->count == count);
   platform_assert(req->encrypted_buffer != NULL);

   status = ocall_pwrite(&written_bytes, req->encrypted_buffer, req->bytes, addr);
   platform_assert(status == SGX_SUCCESS);
   platform_assert(written_bytes == req->bytes);

   status = ocall_fs_write_async(count, addr);

   platform_assert(status == SGX_SUCCESS);
   platform_assert(untrusted_async_write_param_per_thread != NULL);

   async_write_param *param =
      untrusted_async_write_param_per_thread[untrusted_tid];
   platform_assert(param != NULL);

   page_handle **handles = param->handle_arr;
   clockcache *cc = (clockcache *)param->cc;

   for (int i = 0; i < count; i++) {
      memcpy(handles[i]->data,
             req->iovec[i].iov_base,
             cc->cfg->io_cfg->page_size);
   }
   laio_callback(req);

   for (int k = 0; k < count; k++) {
      platform_assert(handles[k] != NULL);
      clockcache_mark_clean_from_enclave(cc, handles[k]);
      clockcache_unlock_from_enclave(cc, handles[k]);
      clockcache_unclaim_from_enclave(cc, handles[k]);
      clockcache_unget_from_enclave(cc, handles[k], untrusted_tid);
   }

   return 0;
#else // !SGX1_OPTIMIZED
   // threadid untrusted_tid = platform_get_tid_untrusted();
   // sgx_status_t status = ocall_fs_write_async(count, addr);

   // platform_assert(status == SGX_SUCCESS);

   // async_write_param *param = untrusted_async_write_param_per_thread[untrusted_tid];
   
   // const uint64 *addr_arr = param->addr_arr;
   // page_handle **handles = param->handle_arr;
   // clockcache *cc = (clockcache*)param->cc;
   // task_system *ts = param->ts;

   // io_async_req *req = (io_async_req *)req_ptr;

   // platform_assert(req->count == count);
   uint64 async_id = platform_get_async_id();
   // platform_default_log("async id is set to be %lu\n");

   uint64 index;
   while(!mpmc_dequeue(untrusted_free_queue, async_id, &index)) {
      authbekv_laio_cleanup(0);
   }

   queue_entry* entry = &untrusted_queue_entries[index]; 
   io_async_req* req = (io_async_req*) req_ptr;

   uint64 page_size = g_untrusted_al->cfg->io_cfg->page_size;
   entry->is_read = FALSE; 
   entry->addr  = addr;
   entry->trusted_req_ptr = req_ptr;
   entry->iovec.iov_base = &entry->buffer[0]; 
   entry->iovec.iov_len = req->bytes;
   platform_assert(count * page_size == req->bytes);
   for (int i = 0; i < count; i++) {
      memcpy(&entry->buffer[i * page_size], req->iovec[i].iov_base, page_size); // Assuming allocator, g_al, page size is same as clockcache page size
   }
   // platform_default_log("queuing into submission queue %lu with req ptr %p\n", index, req);
    __sync_synchronize();
   bool ret = mpmc_enqueue(untrusted_submission_queue, async_id, index);
   if(!ret) {
      platform_default_log("failed enqueue at authbekv read async\n");
      platform_assert(0);
   }
   // laio_callback(req);

   // for (int k = 0; k < count; k++) {
   //    platform_assert(handles[k] != NULL);
   //    clockcache_mark_dirty_from_enclave(cc, handles[k]);
   //    clockcache_unlock_from_enclave(cc, handles[k]);
   //    clockcache_unclaim_from_enclave(cc, handles[k]);
   //    clockcache_unget_from_enclave(cc, handles[k], untrusted_tid);
   // }

   return 0;
#endif // SGX1_OPTIMIZED
}

int authbekv_laio_cleanup_all() {
#ifdef SGX1_OPTIMIZED
   sgx_status_t status = ocall_laio_cleanup_all();
   platform_assert(status == SGX_SUCCESS);
   return 0;
#else // !SGX1_OPTIMIZED
   platform_assert(0); // not used in current implementation
   // platform_sleep(1000000);
   // uint32 index;
   // platform_assert(mpmc_dequeue(untrusted_submission_queue, 0, &index) == FALSE); // make sure submission queue is empty - it almost guaranteed to be empty but there is currently no hard guarantee.

   // platform_default_log("Clearing up everything in untrusted queues!\n");
   // while(mpmc_dequeue(untrusted_response_queue, 0, &index)) { // the correctness of this depends on if we have stopped all the producer threads
   //    queue_entry* entry = &untrusted_queue_entries[index]; 
   //    io_async_req* req = (io_async_req*) entry->trusted_req_ptr;
   //    laio_callback(req);
   //    mpmc_enqueue(untrusted_free_queue, 0, index);
   // }

   return 0;
#endif // SGX1_OPTIMIZED
}

int splinter_test_insert_lookup(int argc, const char **argv);
int splinter_test_insert_lookup_threaded(int argc, const char **argv);
int splinter_test_insert_async_lookup_threaded(int argc, const char **argv);
int splinter_test_pthread(int argc, const char **argv);
int splinter_test_pthread_ts(int argc, const char **argv);
int sgx_test_main(int argc, const char *argv[]);
int sgx_driver_test(int argc, const char *argv[]);
int ycsb_test(const int argc, const char *argv[]);
int ycsb_scan_test(const int argc, const char *argv[], const char *key_name);
int filter_test(int argc, char *argv[]);

int ecall_btree_basic_test(int total_inserts) {
#if 0
  platform_status rc;
  cache *ccp = (cache *)g_cc;

  platform_default_log("Start test_btree_basic ...\n");
  rc = test_btree_basic(ccp, g_mth, g_hid, total_inserts);
  platform_assert_status_ok(rc);
  platform_default_log("Finish test_btree_basic ...\n");
#endif
}

int ecall_splinter_test(int argc, const char **argv, void *timer_) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTER_TEST);
#endif
  int rc = 0;
  if (timer != NULL) {
    platform_assert(timer == timer_);
  } else {
    timer = timer_;
  }
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_set_tsc_hz(timer->tsc_hz);
#endif
  platform_default_log("%s is called\n", __func__);

#ifndef SGX1_OPTIMIZED
  bool did_register_thread = FALSE;
#endif // !SGX1_OPTIMIZED

  if (!strncmp(argv[1], "--splinter-test-insert-lookup", sizeof("--splinter-test-insert-lookup"))) {
     //rc = splinter_test_insert_lookup(argc-1, &argv[1]);
  } else if (!strncmp(argv[1], "--splinter-test-insert-lookup-threaded", sizeof("--splinter-test-insert-lookup-threaded"))) {
    // rc = splinter_test_insert_lookup_threaded(argc-1, &argv[1]);
  } else if (!strncmp(argv[1], "--splinter-test-insert-async-lookup-threaded", sizeof("--splinter-test-insert-lookup-threaded"))) {
     //rc = splinter_test_insert_async_lookup_threaded(argc-1, &argv[1]);
  } else if (!strncmp(argv[1], "--ycsb-test", sizeof("--ycsb-test"))) {
     rc = ycsb_test(argc-1, &argv[1]);
  } else if (!strncmp(argv[1], "--splinter-test-pthread", sizeof("--splinter-test-pthread"))) {
     //rc = splinter_test_pthread(argc-1, &argv[1]);
  } else if (!strncmp(argv[1], "--splinter-test-pthread-ts", sizeof("--splinter-test-pthread-ts"))) {
     //rc = splinter_test_pthread_ts(argc-1, &argv[1]);
  } else if (!strncmp(argv[1], "--maplet-bench", sizeof("--maplet-bench"))) {
     // filter_test --perf: authenticated, then plain routing filters.
     char *bench_argv[argc];
     bench_argv[0] = "filter_test";
     bench_argv[1] = "--perf";
     for (int i = 2; i < argc; i++) {
        bench_argv[i] = (char *)argv[i];
     }
     rc = filter_test(argc, bench_argv);
  } else if (!strncmp(argv[1], "--btree_test", sizeof("--btree_test"))) {
     const char *argv_new[] = {"btree_test"};
     rc = sgx_test_main(1, argv_new);
  } else if (!strncmp(argv[1], "--writable_buffer_test", sizeof("--writable_buffer_test"))) {
     const char *argv_new[] = {"writable_buffer_test"};
     rc = sgx_test_main(1, argv_new);
  } else if (!strncmp(argv[1], "--btree_stress_test", sizeof("--btree_stress_test"))) {
     const char *argv_new[] = {"btree_stress_test"};
     rc = sgx_test_main(1, argv_new);
  } else if (!strncmp(argv[1], "--unit_test", sizeof("--unit_test"))) {
#ifndef SGX1_OPTIMIZED
    if (platform_get_request() == NULL) {
      per_thread_request *ptr = NULL;
      sgx_status_t status      = ocall_register_thread((void **)&ptr);
      platform_assert(status == SGX_SUCCESS);
      platform_assert(ptr != NULL);
  
      platform_set_tid_untrusted(ptr->tid);
      platform_set_request(ptr);
      platform_set_async_id(0);
      did_register_thread = TRUE;
    }
#endif // !SGX1_OPTIMIZED
    const char **argv_new = alloca(argc - 1);
    argv_new[0] = "unit_test";
    platform_assert(argc >= 2);
    for (int i = 1; i < argc - 1; i++) {
      argv_new[i] = argv[i+1];
    }
    rc = sgx_test_main(argc - 1, argv_new);

#ifndef SGX1_OPTIMIZED
    if (did_register_thread) {
      ocall_deregister_thread(platform_get_request());
      platform_set_request(NULL);
    }
#endif // !SGX1_OPTIMIZED
  } else if (!strncmp(argv[1], "--util_test", sizeof("--util_test"))) {
     const char *argv_new[] = {"util_test"};
     rc = sgx_test_main(1, argv_new);
  } else if (!strncmp(argv[1], "--driver_test", sizeof("--driver_test"))) {
     rc = sgx_driver_test(argc - 1, argv + 1);
  } else if (!strncmp(argv[1], "--splinter_test", sizeof("--splinter_test"))) {
     const char *argv_new[] = {"splinter_test"};
     rc = sgx_test_main(1, argv_new);
  } else if (!strncmp(argv[1], "--hash_bench", sizeof("--hash_bench"))) {
     hash_bench();
     rc = 0;
  } else if (!strncmp(argv[1], "--scan_test", sizeof("--scan_test"))) {
     rc = ycsb_scan_test(argc - 2, &argv[2], argv[2]);
  } else {
     platform_default_log("Fail to run this test: %s\n", argv[1]);
  }

  platform_assert(rc == 0);
  return 0;
}

////////////////////////////////////////////////////
////////////////////////////////////////////////////
////////////////////////////////////////////////////
////////////////////////////////////////////////////
splinterdb_config         splinterdb_cfg;
data_config               data_cfg;
splinterdb                *spl;
platform_heap_handle      hh;
platform_heap_id          hid;
clockcache                *untrusted_cache;

int ecall_splinterdb_setup(void* splinterdb_cfg_, void* spl_, int preloaded, void* timer_, void* untrusted_cc_) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_SETUP);
#endif
  platform_assert(platform_get_tid() == 0);

  memcpy(&splinterdb_cfg, splinterdb_cfg_, sizeof(splinterdb_config));
  default_data_config_init(/*max_key_size=*/24, &data_cfg);
  splinterdb_cfg.data_cfg = &data_cfg;
  if (timer != NULL) {
    platform_assert(timer == timer_);
  } else {
    timer = timer_;
  }
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_set_tsc_hz(timer->tsc_hz);
#endif
  platform_default_log("%s: timer=%p\n", __func__, timer);

  uint64 heap_capacity = 90 * MiB;
  untrusted_cache = untrusted_cc_;

  // Create a heap for io, allocator, cache and splinter
  platform_status rc = platform_heap_create(platform_get_module_id(), heap_capacity, &hh,
                                            &hid);
  platform_assert_status_ok(rc);

  splinterdb_cfg.heap_handle = &hh;
  splinterdb_cfg.heap_id = &hid;

  int r;
  if (preloaded) {
    r = splinterdb_open(&splinterdb_cfg, &spl);
  } else {
    r = splinterdb_create(&splinterdb_cfg, &spl);
  }
  platform_assert(r == 0);
  return SGX_SUCCESS;
}

int ecall_splinterdb_teardown() {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_TEARDOWN);
#endif
  platform_assert(platform_get_tid() == 0);

  splinterdb_close(spl);
  return SGX_SUCCESS;
}

int ecall_splinterdb_init(uint64 *tid) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_INIT);
#endif
  splinterdb_register_thread(spl);
  *tid = platform_get_tid();
  return SGX_SUCCESS;
}

int ecall_splinterdb_close(uint64 tid) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_CLOSE);
#endif
  platform_set_tid(tid);
  platform_default_log("%s is called, tid=%lu\n", __func__, platform_get_tid());
  splinterdb_deregister_thread(spl);
  return SGX_SUCCESS;
}

int ecall_splinterdb_read(const char *data, int len, uint64 tid) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_READ);
#endif
  platform_set_tid(tid);

  splinterdb_lookup_result  lookup_result;
  splinterdb_lookup_result_init(spl, &lookup_result, 0, NULL);
  slice key_slice = slice_create(len, data);
  assert(!splinterdb_lookup(spl, key_slice, &lookup_result));
  if (!splinterdb_lookup_found(&lookup_result)) {
    platform_default_log("FAILED lookup\n");
    platform_assert(0);
  }
  splinterdb_lookup_result_deinit(&lookup_result);
  return SGX_SUCCESS;
}

int ecall_splinterdb_scan(const char *key, int size, int len, uint64 tid) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_SCAN);
#endif
  platform_set_tid(tid);
  slice key_slice = slice_create(size, key);

  splinterdb_iterator *itor;
  assert(!splinterdb_iterator_init(spl, &itor, key_slice));
  for (int i = 0; i < len; i++) {
    if (!splinterdb_iterator_valid(itor)) {
      break;
    }
    slice key, val;
    splinterdb_iterator_get_current(itor, &key, &val);
    splinterdb_iterator_next(itor);
  }
  platform_assert(!splinterdb_iterator_status(itor));
  splinterdb_iterator_deinit(itor);

  return SGX_SUCCESS;
}

int ecall_splinterdb_update(const char *key, int keylen,
                            const char *val, int vallen,
                            uint64 tid) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_UPDATE);
#endif
  platform_set_tid(tid);
  slice key_slice = slice_create(keylen, key);
  slice val_slice = slice_create(vallen, val);
  platform_assert(!splinterdb_insert(spl, key_slice, val_slice));
  return SGX_SUCCESS;
}

int ecall_splinterdb_insert(const char *key, int keylen,
                            const char *val, int vallen,
                            uint64 tid) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_INSERT);
#endif
  //uint64 start = enclave_nanos();
  platform_set_tid(tid);
  slice key_slice = slice_create(keylen, key);
  slice val_slice = slice_create(vallen, val);
  platform_assert(!splinterdb_insert(spl, key_slice, val_slice));
  //platform_default_log("insert latency=%lu\n", enclave_nanos() - start);
  return SGX_SUCCESS;
}

int ecall_splinterdb_delete(const char *key, int keylen, uint64 tid) {
#ifdef NEEDLEDB_MEASUREMENT
  needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTERDB_DELETE);
#endif
  platform_set_tid(tid);
  slice key_slice = slice_create(keylen, key);
  platform_assert(!splinterdb_delete(spl, key_slice));
  return SGX_SUCCESS;
}
