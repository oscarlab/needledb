#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>

#include "Enclave_t.h"

#include "platform.h"

#include "config.h"
#include "platform_inline.h"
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
static clockcache           g_untrusted_cc;
static rc_allocator         g_untrusted_al;

// For task_system initialization
static bool use_stats = FALSE;
static bool use_bg_threads = FALSE;
static uint8 num_bg_threads[NUM_TASK_TYPES] = { 0 };

static async_write_param** untrusted_async_write_param_per_thread = NULL;

// sgx_print: Invokes OCALL to display the enclave buffer to the terminal
int sgx_print(const char *fmt, ...) {
  char buf[BUFSIZ] = {'\0'};
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, BUFSIZ, fmt, ap);
  va_end(ap);
  ocall_print(buf);
  return (int)platform_strnlen(buf, BUFSIZ - 1) + 1;
}

void sgx_platform_get_real_time(uint64 *timestamp) {
   ocall_platform_get_real_time(timestamp);
}

void authbekv_sleep(int sec) {
   ocall_sleep(sec);
}

void sgx_print_hex(const char* buf, int len) { ocall_print_hex(buf, len); }


void dump_print(void) { platform_default_log("dump_print is called ...\n"); }

int ecall_laio_callback(uint64 handle_arr, unsigned long num_pages,
                        uint64 req_ptr, int page_size,
                        int is_read) {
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
   void *untrusted_buf = NULL;
   ret = ocall_pread(&read_bytes, &untrusted_buf, bytes, addr);
   platform_assert(ret == SGX_SUCCESS);
   platform_assert(read_bytes == bytes);
   platform_assert(untrusted_buf != NULL);
   memcpy(buf, untrusted_buf, bytes);
   return bytes;
}

int authbekv_fs_pwrite(void *buf, unsigned long bytes, unsigned long addr) {
   unsigned long untrusted_buf;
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
   ocall_pread_buffer_setup();
   return 0;
}

int authbekv_fs_pread_buffer_destroy(void) {
   ocall_pread_buffer_destroy();
   return 0;
}

int authbekv_get_untrusted_ptr(unsigned long *untrusted_cc, // clockcache pointer
                               unsigned long *untrusted_al, // allocator pointer
                               unsigned long *untrusted_ts, // task system pointer
                               unsigned long *untrusted_async_write_params_per_thread) { // async param array pointer

   sgx_status_t ret = ocall_get_untrusted_ptr(untrusted_cc, untrusted_al, untrusted_ts, untrusted_async_write_params_per_thread);
   platform_assert(ret == SGX_SUCCESS &&
                   *untrusted_cc != 0 && *untrusted_al != 0 && *untrusted_ts != 0 && *untrusted_async_write_params_per_thread != 0);
   return 0;
}

void authbekv_set_async_write_param_pointer(unsigned long async_write_param_per_thread) {
   untrusted_async_write_param_per_thread = (async_write_param **)async_write_param_per_thread;
   platform_assert(untrusted_async_write_param_per_thread != NULL);
}

int authbekv_fs_read_async(unsigned long req_ptr,
                           unsigned long count,
                           unsigned long addr) {
   int ptr;
   sgx_status_t status = ocall_fs_read_async(&ptr, req_ptr, count, addr);
   platform_assert(status == SGX_SUCCESS && ptr == 0);
   // platform_default_log("async read addr: %lu, count: %lu\n", addr, count);
   return 0;
}

char* print_hash2(const char* hash) {
   #include <stdio.h>
  char buffer[HASH_SIZE * 2 + 1];
  for (int i = 0; i < HASH_SIZE; i++) {
      snprintf(buffer + i * 2, 3, "%02x", (unsigned char)hash[i]);
  }
  buffer[HASH_SIZE * 2] = '\0';
  return strdup(buffer);
}

char* print_iv2(const char* iv) {
   #include <stdio.h>
  char buffer[IV_SIZE * 2 + 1];
  for (int i = 0; i < IV_SIZE; i++) {
      snprintf(buffer + i * 2, 3, "%02x", (unsigned char)iv[i]);
  }
  buffer[IV_SIZE * 2] = '\0';
  return strdup(buffer);
}

int authbekv_fs_write_async(unsigned long req_ptr,
                            unsigned long count,
                            unsigned long addr,
                            int type) {

   threadid untrusted_tid = platform_get_tid_untrusted();
   sgx_status_t status = ocall_fs_write_async(count, addr);

   platform_assert(status == SGX_SUCCESS);

   async_write_param *param = untrusted_async_write_param_per_thread[untrusted_tid];
   
   const uint64 *addr_arr = param->addr_arr;
   page_handle **handles = param->handle_arr;
   clockcache *cc = (clockcache*)param->cc;
   task_system *ts = param->ts;

   io_async_req *req = (io_async_req *)req_ptr;

   platform_assert(req->count == count);
   for (int i = 0; i < count; i++) {
      if (handles[i] != NULL) {
         // Encrypt page data when copying from enclave to untrusted cache
         uint64_t page_addr = handles[i]->disk_addr;
         if (page_addr != 0 && page_addr != 4096 && type != PAGE_TYPE_FILTER && type != PAGE_TYPE_INDEX) {   
            int page_size = cc->cfg->io_cfg->page_size;
            platform_heap_id hid = platform_get_heap_id();
            
            // Allocate temporary buffer for encrypted data + full signature (tag + IV)
            uint8_t *encrypted_buffer = TYPED_MALLOC_MANUAL(platform_get_heap_id(), 
                                                         encrypted_buffer, 
                                                         page_size + HASH_SIZE + IV_SIZE);
            if (!encrypted_buffer) {
               platform_default_log("Failed to allocate encryption buffer\n");
               platform_assert(0);
            }
            
            platform_default_log("Encrypting page data for addr %lu, size %d, iv: %s\n", 
                                 page_addr, page_size, print_iv2((char*)req->ivvec[i]));
            // Encrypt the page data
            int encrypt_result = encrypt_page_data((uint8_t *)req->iovec[i].iov_base, 
                                                page_size, 
                                                addr, 
                                                req->ivvec[i],
                                                encrypted_buffer);
            if (encrypt_result != 0) {
               platform_free(platform_get_heap_id(), encrypted_buffer);
               platform_default_log("Page encryption failed: %d for addr %lu\n", encrypt_result, addr);
               platform_assert(0);
            }
            
            // Extract the full signature (tag + IV) and store it in clockcache entry
            uint8_t signature[HASH_SIZE + IV_SIZE];
            extract_page_signature(encrypted_buffer, page_size, signature);

            clockcache_store_encryption_tag(cc, handles[i], signature);
            platform_default_log("store tag in cc: %p, addr: %lu, disk_addr: %lu\n", cc, handles[i], handles[i]->disk_addr);
            platform_default_log("Page signature for addr %lu:, iv: %s, hash: %s\n", 
                     page_addr, 
                     print_iv2((const char *)signature + HASH_SIZE), print_hash2((const char *)signature));

            // Copy only the encrypted page data (not the signature) to the untrusted cache
            memcpy(handles[i]->data, encrypted_buffer, page_size);
            
            platform_free(platform_get_heap_id(), encrypted_buffer);
         } else if (type == PAGE_TYPE_FILTER) {
            const char* sig_ptr = (const char*)req->iovec[i].iov_base;
            platform_default_log("Before encryption, filter page %lu, sig: %s\n", page_addr, print_hash2(sig_ptr));
            // For filter pages, store the TAG and IV at the beginning of the page data
            int page_size = cc->cfg->io_cfg->page_size;
            platform_heap_id hid = platform_get_heap_id();
            
            // Allocate temporary buffer for encrypted data + IV + TAG
            uint8_t *encrypted_buffer = TYPED_MALLOC_MANUAL(platform_get_heap_id(), 
                                                         encrypted_buffer, 
                                                         page_size + HASH_SIZE + IV_SIZE);
            if (!encrypted_buffer) {
               platform_default_log("Failed to allocate encryption buffer for filter page\n");
               platform_assert(0);
            }
            
            platform_default_log("Encrypting filter page data for addr %lu, size %d\n", 
                                 page_addr, page_size);
            // Encrypt the page data (excluding the space for TAG and IV)
            int encrypt_result = encrypt_page_data((uint8_t *)req->iovec[i].iov_base + HASH_SIZE + IV_SIZE, 
                                                page_size - HASH_SIZE - IV_SIZE, 
                                                addr, 
                                                (uint8_t*)req->ivvec[i],
                                                encrypted_buffer);
            if (encrypt_result != 0) {
               platform_free(platform_get_heap_id(), encrypted_buffer);
               platform_default_log("Filter page encryption failed: %d for addr %lu\n", encrypt_result, addr);
               platform_assert(0);
            }
            
            // Extract the TAG and IV from the encrypted buffer
            // uint8_t tag[HASH_SIZE];
            uint8_t iv[IV_SIZE];
            // memcpy(tag, encrypted_buffer + page_size - HASH_SIZE - IV_SIZE, HASH_SIZE);
            memcpy(iv, encrypted_buffer + page_size - IV_SIZE, IV_SIZE);
            
            // Store the TAG and IV at the beginning of the page data
            // memcpy(handles[i]->data, tag, HASH_SIZE);
            memcpy(handles[i]->data, sig_ptr, HASH_SIZE);
            memcpy(handles[i]->data + HASH_SIZE, iv, IV_SIZE);
            // // copy the iv to the page data
            memcpy((uint8_t*)req->iovec[i].iov_base + HASH_SIZE, iv, IV_SIZE);
            // Copy the encrypted page data after the TAG and IV
            memcpy(handles[i]->data + HASH_SIZE + IV_SIZE, encrypted_buffer, page_size - HASH_SIZE - IV_SIZE);

            platform_default_log("tag: %s\n", print_hash2(handles[i]->data));
            platform_default_log("iv: %s\n", print_iv2(iv));
            
            platform_free(platform_get_heap_id(), encrypted_buffer);
         } else {
            platform_default_log("We don't encrypt page at addr: %lu\n", page_addr);
            // we store the iv to 0
            uint8_t signature[HASH_SIZE + IV_SIZE] = {0};
            clockcache_store_encryption_tag(cc, handles[i], signature);
            memcpy(handles[i]->data, req->iovec[i].iov_base, cc->cfg->io_cfg->page_size);
         }
      }
   }
   laio_callback(req);

   for (int k = 0; k < count; k++) {
      platform_assert(handles[k] != NULL);
      clockcache_mark_dirty_from_enclave(cc, handles[k]);
      clockcache_unlock_from_enclave(cc, handles[k]);
      clockcache_unclaim_from_enclave(cc, handles[k]);
      clockcache_unget_from_enclave(cc, handles[k], untrusted_tid);
   }

   return 0;
}

int authbekv_laio_cleanup(unsigned long count) {
   sgx_status_t status = ocall_laio_cleanup(count);
   platform_assert(status == SGX_SUCCESS);
   return 0;
}

int authbekv_laio_cleanup_all() {
   sgx_status_t status = ocall_laio_cleanup_all();
   platform_assert(status == SGX_SUCCESS);
   return 0;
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
  int rc = 0;
  if (timer != NULL) {
    platform_assert(timer == timer_);
  } else {
    timer = timer_;
  }
  platform_default_log("%s is called\n", __func__);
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
    const char **argv_new = alloca(argc - 1);
    argv_new[0] = "unit_test";
    platform_assert(argc >= 2);
    for (int i = 1; i < argc - 1; i++) {
      argv_new[i] = argv[i+1];
    }
    rc = sgx_test_main(argc - 1, argv_new);
  } else if (!strncmp(argv[1], "--util_test", sizeof("--util_test"))) {
     const char *argv_new[] = {"util_test"};
     rc = sgx_test_main(1, argv_new);
  } else if (!strncmp(argv[1], "--driver_test", sizeof("--driver_test"))) {
     //rc = sgx_driver_test(argc - 1, argv + 1);
  } else if (!strncmp(argv[1], "--splinter_test", sizeof("--splinter_test"))) {
     const char *argv_new[] = {"splinter_test"};
     rc = sgx_test_main(1, argv_new);
  } else if (!strncmp(argv[1], "--hash_bench", sizeof("--hash_bench"))) {
     hash_bench();
     encryption_bench();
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
  platform_assert(platform_get_tid() == 0);

  memcpy(&splinterdb_cfg, splinterdb_cfg_, sizeof(splinterdb_config));
  default_data_config_init(/*max_key_size=*/24, &data_cfg);
  splinterdb_cfg.data_cfg = &data_cfg;
  if (timer != NULL) {
    platform_assert(timer == timer_);
  } else {
    timer = timer_;
  }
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
  platform_assert(platform_get_tid() == 0);

  splinterdb_close(spl);
  return SGX_SUCCESS;
}

int ecall_splinterdb_init(uint64 *tid) {
  splinterdb_register_thread(spl);
  *tid = platform_get_tid();
  return SGX_SUCCESS;
}

int ecall_splinterdb_close(uint64 tid) {
  platform_set_tid(tid);
  platform_default_log("%s is called, tid=%lu\n", __func__, platform_get_tid());
  splinterdb_deregister_thread(spl);
  return SGX_SUCCESS;
}

int ecall_splinterdb_read(const char *data, int len, uint64 tid) {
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
  platform_set_tid(tid);
  slice key_slice = slice_create(keylen, key);
  slice val_slice = slice_create(vallen, val);
  platform_assert(!splinterdb_insert(spl, key_slice, val_slice));
  return SGX_SUCCESS;
}

int ecall_splinterdb_insert(const char *key, int keylen,
                            const char *val, int vallen,
                            uint64 tid) {
  //uint64 start = enclave_nanos();
  platform_set_tid(tid);
  slice key_slice = slice_create(keylen, key);
  slice val_slice = slice_create(vallen, val);
  platform_assert(!splinterdb_insert(spl, key_slice, val_slice));
  //platform_default_log("insert latency=%lu\n", enclave_nanos() - start);
  return SGX_SUCCESS;
}

int ecall_splinterdb_delete(const char *key, int keylen, uint64 tid) {
  platform_set_tid(tid);
  slice key_slice = slice_create(keylen, key);
  platform_assert(!splinterdb_delete(spl, key_slice));
  return SGX_SUCCESS;
}
