#include "sgx_urts.h"
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>

#include <sys/types.h>
#include <unistd.h>
#include <time.h>

#include "splinterdb/splinterdb.h"
#include "splinterdb/default_data_config.h"
#include "splinterdb/data.h"
#include "platform.h"

#include "Enclave_t.h"
#include "async.h"
//#include "functional/random.h"
//#include "rc_allocator.h"
//#include "task.h"
//#include "functional/test.h"
//#include "util.h"

////////////////////////////////////////////////////
//////////////////////Global Variables /////////////
////////////////////////////////////////////////////
splinterdb_config         splinterdb_cfg;
data_config               data_cfg;
splinterdb                *spl;
platform_heap_handle      hh;
platform_heap_id          hid;
#ifndef SGX1_OPTIMIZED
// Async ids of the live YCSB threads, one bit per id.
static uint64             async_ids_in_use;
extern uint64             authbekv_async_id_count(void);
#endif // !SGX1_OPTIMIZED
///////////////////////////////////////////////////
///////////////////////////////////////////////////
///////////////////////////////////////////////////
int authbekv_setup(void* splinterdb_cfg_, void* spl_, int preloaded) {
  platform_default_log("authbekv_setup start\n");
  memcpy(&splinterdb_cfg, splinterdb_cfg_, sizeof(splinterdb_config));
  default_data_config_init(/*max_key_size=*/24, &data_cfg);
  splinterdb_cfg.data_cfg = &data_cfg;

  uint64 heap_capacity = 90 * MiB;

  // Create a heap for io, allocator, cache and splinter
  platform_status rc = platform_heap_create(platform_get_module_id(),
                                            heap_capacity,
                                            &hh,
                                            &hid);
  platform_assert_status_ok(rc);
  splinterdb_cfg.heap_handle = &hh;
  splinterdb_cfg.heap_id = &hid;

#ifndef SGX1_OPTIMIZED
   per_thread_request *ptr;
   // registers enclave thread in untrusted clockcache
   sgx_status_t status = ocall_register_thread((void**)&ptr);

   // Since outside thread has taken the slot 0, we expect tmp to be non-zero.
   platform_assert(status == SGX_SUCCESS && ptr->tid != 0);

   /*
     Enclave thread now have access to two splinter tids. One for trusted and one for untrusted.

     The untrusted tid here is registered in untrusted cache, and it is identical to the one used
     when the thread ocalls out into untrusted space.
   */
   platform_default_log("authbekv_init is called, tid=%lu, ptr=%p\n", ptr->tid, ptr);
   platform_set_tid_untrusted(ptr->tid);
   platform_set_request(ptr);
   platform_set_async_id(0);
#endif // !SGX1_OPTIMIZED

  int r;
  if (preloaded) {
    r = splinterdb_open(&splinterdb_cfg, &spl);
  } else {
    r = splinterdb_create(&splinterdb_cfg, &spl);
  }
  platform_assert(r == 0);
  platform_default_log("authbekv_setup is done\n");
  return 0;
}

int authbekv_teardown() {
  splinterdb_close(spl);
#ifndef SGX1_OPTIMIZED
  ocall_deregister_thread(platform_get_request());
#endif // !SGX1_OPTIMIZED
  return 0;
}

#ifndef SGX1_OPTIMIZED
/*
 * A thread's async id selects its producer ring in the free and submission
 * queues, and each ring takes one producer at a time. Two live threads must
 * therefore never share an id: a thread claims the lowest free id here and
 * releases it in authbekv_close(). If every id is taken, it waits for one.
 */
static uint64 claim_async_id(void) {
  uint64 limit = authbekv_async_id_count();
  platform_assert(limit > 0 && limit <= 64);
  for (;;) {
    uint64 used = __atomic_load_n(&async_ids_in_use, __ATOMIC_ACQUIRE);
    for (uint64 id = 0; id < limit; id++) {
      uint64 bit = 1ULL << id;
      if (used & bit) {
        continue;
      }
      if (__atomic_compare_exchange_n(&async_ids_in_use, &used, used | bit, FALSE,
                                      __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return id;
      }
      break; // another thread changed the set; scan it again
    }
    platform_pause();
  }
}

static void release_async_id(uint64 id) {
  __atomic_fetch_and(&async_ids_in_use, ~(1ULL << id), __ATOMIC_RELEASE);
}
#endif // !SGX1_OPTIMIZED

int authbekv_init() {
  splinterdb_register_thread(spl);

#ifdef SGX1_OPTIMIZED
  void *untrusted_tid_ptr = NULL;
  sgx_status_t status = ocall_register_thread(&untrusted_tid_ptr);
  unsigned long untrusted_tid = (unsigned long)untrusted_tid_ptr;

  // Since outside thread has taken the slot 0, we expect tmp to be non-zero.
  platform_assert(status == SGX_SUCCESS && untrusted_tid != 0);

  /*
    Enclave thread now have access to two splinter tids. One for trusted and one for untrusted.

    The untrusted tid here is registered in untrusted cache, and it is identical to the one used
    when the thread ocalls out into untrusted space.
  */
  platform_set_tid_untrusted(untrusted_tid);
#else // !SGX1_OPTIMIZED
  per_thread_request *ptr;
  // registers enclave thread in untrusted clockcache
  sgx_status_t status = ocall_register_thread((void **)&ptr);

  // Since outside thread has taken the slot 0, we expect tmp to be non-zero.
  platform_assert(status == SGX_SUCCESS && ptr->tid != 0);
  /*
    Enclave thread now have access to two splinter tids. One for trusted and one for untrusted.

    The untrusted tid here is registered in untrusted cache, and it is identical to the one used
    when the thread ocalls out into untrusted space.
  */

  platform_default_log("authbekv_init is called, tid=%lu, ptr=%p\n", ptr->tid, ptr);
  platform_set_tid_untrusted(ptr->tid);
  platform_set_request(ptr);

  uint64 async_id = claim_async_id();
  platform_set_async_id(async_id);
  platform_default_log("async id is set to be %lu\n", platform_get_async_id());
#endif // SGX1_OPTIMIZED

  return 0;
}

int authbekv_wait_for_background_tasks() {
  splinterdb_wait_for_background_tasks(spl);
  return 0;
}

int authbekv_close() {
  splinterdb_deregister_thread(spl);
#ifdef SGX1_OPTIMIZED
  ocall_deregister_thread(NULL);
#else // !SGX1_OPTIMIZED
  ocall_deregister_thread(platform_get_request());
  release_async_id(platform_get_async_id());
#endif // SGX1_OPTIMIZED
  return 0;
}

int authbekv_read(const char *data, int len) {
  splinterdb_lookup_result  lookup_result;
  splinterdb_lookup_result_init(spl, &lookup_result, 0, NULL);
  slice key_slice = slice_create(len, data);
  assert(!splinterdb_lookup(spl, key_slice, &lookup_result));
  if (!splinterdb_lookup_found(&lookup_result)) {
    splinterdb_lookup_result_deinit(&lookup_result);
    return ENOENT; // No such key
  }
  splinterdb_lookup_result_deinit(&lookup_result);
  return 0; // Success
}

int authbekv_scan(const char *key, int size, int len) {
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
  return 0;
}

int authbekv_update(const char *key, int keylen, char *val, int vallen) {
  slice key_slice = slice_create(keylen, key);
  slice val_slice = slice_create(vallen, val);
  platform_assert(!splinterdb_insert(spl, key_slice, val_slice));
  return 0;
}

int authbekv_insert(const char *key, int keylen, char *val, int vallen) {
  slice key_slice = slice_create(keylen, key);
  slice val_slice = slice_create(vallen, val);
  platform_assert(!splinterdb_insert(spl, key_slice, val_slice));
  return 0;
}

int authbekv_delete(const char *key, int keylen) {
  slice key_slice = slice_create(keylen, key);
  platform_assert(!splinterdb_delete(spl, key_slice));
  return 0;
}
