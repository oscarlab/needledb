#include "sgx_tcrypto.h"
#include "openssl/evp.h"
#include "sig.h"
#include "needledb_measurement.h"
#ifdef NEEDLEDB_MEASUREMENT
#include <sgx_edger8r.h>
#endif
#include "platform.h"
#include "ref.h"

#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sgx_trts.h>

uint64 hash_compute_count;
uint64 hash_compute_branch_count;
uint64 hash_compute_log_count;
uint64 hash_compute_filter_count;
uint64 hash_compute_cow_btree_pack_count;
uint64 total_ns_compute_hash;

#ifdef NEEDLEDB_MEASUREMENT
uint64 aes_gcm_read_invocations[NUM_PAGE_TYPES];
uint64 aes_gcm_read_bytes[NUM_PAGE_TYPES];
uint64 aes_gcm_read_cycles[NUM_PAGE_TYPES];
uint64 aes_gcm_write_invocations[NUM_PAGE_TYPES];
uint64 aes_gcm_write_bytes[NUM_PAGE_TYPES];
uint64 aes_gcm_write_cycles[NUM_PAGE_TYPES];
static uint64 needledb_ecall_invocations[NEEDLEDB_NUM_ECALLS];
static uint64 needledb_ocall_invocations[NEEDLEDB_NUM_OCALLS];
static uint64 needledb_tsc_hz;

static const char *const needledb_ecall_names[NEEDLEDB_NUM_ECALLS] = {
   "ecall_laio_callback",
   "ecall_splinter_test",
   "dump_print",
   "ecall_splinterdb_setup",
   "ecall_splinterdb_teardown",
   "ecall_splinterdb_init",
   "ecall_splinterdb_close",
   "ecall_splinterdb_read",
   "ecall_splinterdb_scan",
   "ecall_splinterdb_update",
   "ecall_splinterdb_insert",
   "ecall_splinterdb_delete",
   "seal",
   "unseal",
};

static const char *const needledb_ocall_names[NEEDLEDB_NUM_OCALLS] = {
   "ocall_print",
   "ocall_platform_get_real_time",
   "ocall_print_hex",
   "ocall_open",
   "ocall_close",
   "ocall_pread",
   "ocall_pwrite",
   "ocall_malloc",
   "ocall_free",
   "ocall_host_nanos",
   "ocall_io_setup",
   "ocall_io_destroy",
   "ocall_get_untrusted_ptr",
   "ocall_register_thread",
   "ocall_deregister_thread",
   "ocall_pread_buffer_setup",
   "ocall_pread_buffer_destroy",
   "ocall_fs_read_async",
   "ocall_fs_write_async",
   "ocall_laio_cleanup",
   "ocall_laio_cleanup_all",
   "ocall_sleep",
   "sgx_oc_cpuidex",
   "sgx_thread_wait_untrusted_event_ocall",
   "sgx_thread_set_untrusted_event_ocall",
   "sgx_thread_setwait_untrusted_events_ocall",
   "sgx_thread_set_multiple_untrusted_events_ocall",
   "pthread_wait_timeout_ocall",
   "pthread_create_ocall",
   "pthread_wakeup_ocall",
   "u_sgxssl_ftime",
};

#define NEEDLEDB_MAX_COMPACTION_RECORDS 1024
#define NEEDLEDB_HEAP_TABLE_SIZE         16384
#define NEEDLEDB_HEAP_TOMBSTONE          ((void *)1)

struct needledb_compaction_record {
   uint64 id;
   uint32 type;
   uint16 height;
   uint16 status;
   uint32 finished;
   uint64 start_cycles;
   uint64 active_start_cycles;
   uint64 active_cycles;
   uint64 wall_cycles;
   uint64 input_tuples;
   uint64 input_bytes;
   uint64 output_tuples;
   uint64 output_bytes;
   uint64 heap_allocated_bytes;
   uint64 heap_live_bytes;
   uint64 heap_peak_bytes;
   uint64 served_pages[NUM_PAGE_TYPES];
   uint64 hit_pages[NUM_PAGE_TYPES];
   uint64 demand_miss_pages[NUM_PAGE_TYPES];
   uint64 prefetch_read_pages[NUM_PAGE_TYPES];
   uint64 allocated_pages[NUM_PAGE_TYPES];
   uint64 written_pages[NUM_PAGE_TYPES];
   uint64 physical_read_bytes;
   uint64 physical_write_bytes;
};

typedef struct needledb_heap_entry {
   void                         *ptr;
   uint64                        bytes;
   needledb_compaction_record   *record;
} needledb_heap_entry;

static needledb_compaction_record needledb_compaction_records[
   NEEDLEDB_MAX_COMPACTION_RECORDS];
static needledb_heap_entry needledb_heap_table[NEEDLEDB_HEAP_TABLE_SIZE];
static uint64 needledb_compaction_record_count;
static uint64 needledb_compaction_records_dropped;
static uint64 needledb_heap_table_overflows;
static uint64 needledb_load_logical_bytes;
static uint64 needledb_total_io_read_bytes;
static uint64 needledb_total_io_write_bytes;
static uint64 needledb_compaction_heap_live_bytes;
static uint64 needledb_compaction_heap_peak_bytes;
static uint32 needledb_heap_table_lock;
static uint32 needledb_measurement_active;
static __thread needledb_compaction_record *needledb_current_compaction;

static inline void
needledb_update_max(uint64 *maximum, uint64 value)
{
   uint64 previous = __atomic_load_n(maximum, __ATOMIC_RELAXED);
   while (value > previous
          && !__atomic_compare_exchange_n(maximum,
                                          &previous,
                                          value,
                                          FALSE,
                                          __ATOMIC_RELAXED,
                                          __ATOMIC_RELAXED))
   {}
}

static inline bool
needledb_page_type_valid(uint32 type)
{
   return type >= PAGE_TYPE_FIRST && type < NUM_PAGE_TYPES;
}

static inline void
needledb_heap_lock(void)
{
   while (__sync_lock_test_and_set(&needledb_heap_table_lock, 1)) {
      while (__atomic_load_n(&needledb_heap_table_lock, __ATOMIC_RELAXED)) {}
   }
}

static inline void
needledb_heap_unlock(void)
{
   __sync_lock_release(&needledb_heap_table_lock);
}

static inline uint64
needledb_heap_hash(void *ptr)
{
   return (((uintptr_t)ptr) >> 6) % NEEDLEDB_HEAP_TABLE_SIZE;
}

static inline bool
aes_gcm_measurement_type_is_valid(page_type type)
{
   return type >= PAGE_TYPE_FIRST && type < NUM_PAGE_TYPES;
}

static inline void
aes_gcm_measurement_add(uint64   invocations[NUM_PAGE_TYPES],
                        uint64   bytes[NUM_PAGE_TYPES],
                        uint64   cycles[NUM_PAGE_TYPES],
                        page_type type,
                        uint64    byte_count,
                        uint64    elapsed_cycles)
{
   if (!__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)
       || !aes_gcm_measurement_type_is_valid(type)) {
      return;
   }

   __atomic_fetch_add(&invocations[type], 1, __ATOMIC_RELAXED);
   __atomic_fetch_add(&bytes[type], byte_count, __ATOMIC_RELAXED);
   __atomic_fetch_add(&cycles[type], elapsed_cycles, __ATOMIC_RELAXED);
}

void
needledb_measurement_set_tsc_hz(uint64 tsc_hz)
{
   needledb_tsc_hz = tsc_hz;
}

void
needledb_measurement_record_ecall(needledb_ecall_id id)
{
   if (__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)
       && (uint32)id < NEEDLEDB_NUM_ECALLS) {
      __atomic_fetch_add(&needledb_ecall_invocations[id], 1,
                         __ATOMIC_RELAXED);
   }
}

extern sgx_status_t SGXAPI
__real_sgx_ocall(const unsigned int index, void *ms);

sgx_status_t SGXAPI
__wrap_sgx_ocall(const unsigned int index, void *ms)
{
   if (__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)
       && index < NEEDLEDB_NUM_OCALLS) {
      __atomic_fetch_add(&needledb_ocall_invocations[index], 1,
                         __ATOMIC_RELAXED);
   }
   return __real_sgx_ocall(index, ms);
}

void
needledb_measurement_reset(void)
{
   needledb_current_compaction = NULL;
   __atomic_store_n(&needledb_measurement_active, FALSE, __ATOMIC_RELEASE);
   memset(needledb_compaction_records, 0,
          sizeof(needledb_compaction_records));
   memset(needledb_heap_table, 0, sizeof(needledb_heap_table));
   needledb_compaction_record_count = 0;
   needledb_compaction_records_dropped = 0;
   needledb_heap_table_overflows = 0;
   needledb_load_logical_bytes = 0;
   needledb_total_io_read_bytes = 0;
   needledb_total_io_write_bytes = 0;
   needledb_compaction_heap_live_bytes = 0;
   needledb_compaction_heap_peak_bytes = 0;
   needledb_heap_table_lock = 0;
   __atomic_store_n(&needledb_measurement_active, TRUE, __ATOMIC_RELEASE);
}

void
needledb_measurement_load_begin(void)
{
   init_hash_counters();
   // The LOAD interval is nested inside this already-entered ECALL.
   needledb_measurement_record_ecall(NEEDLEDB_ECALL_SPLINTER_TEST);
}

void
needledb_measurement_load_end(void)
{
   __atomic_store_n(&needledb_measurement_active, FALSE, __ATOMIC_RELEASE);
}

void
needledb_measurement_record_load_bytes(uint64 bytes)
{
   if (__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)) {
      __atomic_fetch_add(&needledb_load_logical_bytes, bytes,
                         __ATOMIC_RELAXED);
   }
}

void
needledb_measurement_record_io_read(uint64 bytes)
{
   if (__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)) {
      __atomic_fetch_add(&needledb_total_io_read_bytes, bytes,
                         __ATOMIC_RELAXED);
   }
}

void
needledb_measurement_record_io_write(uint64 bytes)
{
   if (__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)) {
      __atomic_fetch_add(&needledb_total_io_write_bytes, bytes,
                         __ATOMIC_RELAXED);
   }
}

needledb_compaction_record *
needledb_compaction_begin(uint32 type, uint16 height)
{
   if (!__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)) {
      return NULL;
   }

   uint64 slot = __atomic_fetch_add(&needledb_compaction_record_count,
                                    1,
                                    __ATOMIC_RELAXED);
   if (slot >= NEEDLEDB_MAX_COMPACTION_RECORDS) {
      __atomic_fetch_add(&needledb_compaction_records_dropped, 1,
                         __ATOMIC_RELAXED);
      return NULL;
   }

   needledb_compaction_record *record = &needledb_compaction_records[slot];
   record->id = slot + 1;
   record->type = type;
   record->height = height;
   record->start_cycles = needledb_cycles_begin();
   record->active_start_cycles = record->start_cycles;
   needledb_current_compaction = record;
   return record;
}

needledb_compaction_record *
needledb_compaction_current(void)
{
   if (!__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)) {
      return NULL;
   }
   return needledb_current_compaction;
}

void
needledb_compaction_resume(needledb_compaction_record *record)
{
   if (record == NULL || record->finished
       || !__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)) {
      return;
   }
   record->active_start_cycles = needledb_cycles_begin();
   needledb_current_compaction = record;
}

void
needledb_compaction_pause(needledb_compaction_record *record)
{
   if (record == NULL || record->active_start_cycles == 0) {
      return;
   }
   uint64 end = needledb_cycles_end();
   __atomic_fetch_add(&record->active_cycles,
                      end - record->active_start_cycles,
                      __ATOMIC_RELAXED);
   record->active_start_cycles = 0;
   if (needledb_current_compaction == record) {
      needledb_current_compaction = NULL;
   }
}

void
needledb_compaction_finish(needledb_compaction_record *record,
                           needledb_compaction_status status)
{
   if (record == NULL || record->finished) {
      return;
   }
   needledb_compaction_pause(record);
   record->wall_cycles = needledb_cycles_end() - record->start_cycles;
   record->status = status;
   __atomic_store_n(&record->finished, TRUE, __ATOMIC_RELEASE);
}

void
needledb_compaction_set_input(needledb_compaction_record *record,
                              uint64 tuples,
                              uint64 bytes)
{
   if (record != NULL) {
      record->input_tuples = tuples;
      record->input_bytes = bytes;
   }
}

void
needledb_compaction_set_output(needledb_compaction_record *record,
                               uint64 tuples,
                               uint64 bytes)
{
   if (record != NULL) {
      record->output_tuples = tuples;
      record->output_bytes = bytes;
   }
}

void
needledb_compaction_cache_hit(uint32 type, uint64 bytes)
{
   needledb_compaction_record *record = needledb_current_compaction;
   if (record != NULL && needledb_page_type_valid(type)) {
      __atomic_fetch_add(&record->served_pages[type], 1, __ATOMIC_RELAXED);
      __atomic_fetch_add(&record->hit_pages[type], 1, __ATOMIC_RELAXED);
      (void)bytes;
   }
}

void
needledb_compaction_cache_miss(uint32 type, uint64 bytes)
{
   needledb_compaction_record *record = needledb_current_compaction;
   if (record != NULL && needledb_page_type_valid(type)) {
      __atomic_fetch_add(&record->served_pages[type], 1, __ATOMIC_RELAXED);
      __atomic_fetch_add(&record->demand_miss_pages[type], 1,
                         __ATOMIC_RELAXED);
      __atomic_fetch_add(&record->physical_read_bytes, bytes,
                         __ATOMIC_RELAXED);
   }
}

void
needledb_compaction_cache_prefetch(uint32 type, uint64 pages, uint64 bytes)
{
   needledb_compaction_record *record = needledb_current_compaction;
   if (record != NULL && needledb_page_type_valid(type)) {
      __atomic_fetch_add(&record->prefetch_read_pages[type], pages,
                         __ATOMIC_RELAXED);
      __atomic_fetch_add(&record->physical_read_bytes, bytes,
                         __ATOMIC_RELAXED);
   }
}

void
needledb_compaction_cache_alloc(uint32 type, uint64 bytes)
{
   needledb_compaction_record *record = needledb_current_compaction;
   if (record != NULL && needledb_page_type_valid(type)) {
      __atomic_fetch_add(&record->allocated_pages[type], 1,
                         __ATOMIC_RELAXED);
      (void)bytes;
   }
}

void
needledb_compaction_cache_write(uint32 type, uint64 bytes)
{
   needledb_compaction_cache_write_owned(
      needledb_current_compaction, type, bytes);
}

void
needledb_compaction_cache_write_owned(needledb_compaction_record *record,
                                      uint32 type,
                                      uint64 bytes)
{
   if (!__atomic_load_n(&needledb_measurement_active, __ATOMIC_ACQUIRE)) {
      return;
   }
   if (record != NULL && needledb_page_type_valid(type)) {
      __atomic_fetch_add(&record->written_pages[type], 1,
                         __ATOMIC_RELAXED);
      __atomic_fetch_add(&record->physical_write_bytes, bytes,
                         __ATOMIC_RELAXED);
   }
}

static void
needledb_heap_charge(needledb_compaction_record *record, uint64 bytes)
{
   __atomic_fetch_add(&record->heap_allocated_bytes, bytes, __ATOMIC_RELAXED);
   uint64 live = __atomic_add_fetch(&record->heap_live_bytes,
                                    bytes,
                                    __ATOMIC_RELAXED);
   needledb_update_max(&record->heap_peak_bytes, live);
   uint64 global_live = __atomic_add_fetch(
      &needledb_compaction_heap_live_bytes, bytes, __ATOMIC_RELAXED);
   needledb_update_max(&needledb_compaction_heap_peak_bytes, global_live);
}

void
needledb_measurement_heap_adopt(void *ptr,
                                size_t bytes,
                                needledb_compaction_record *record)
{
   if (ptr == NULL || record == NULL || bytes == 0) {
      return;
   }

   needledb_heap_lock();
   uint64 start = needledb_heap_hash(ptr);
   uint64 free_slot = UINT64_MAX;
   for (uint64 offset = 0; offset < NEEDLEDB_HEAP_TABLE_SIZE; offset++) {
      uint64 slot = (start + offset) % NEEDLEDB_HEAP_TABLE_SIZE;
      void *entry_ptr = needledb_heap_table[slot].ptr;
      if (entry_ptr == ptr) {
         needledb_compaction_record *old_record =
            needledb_heap_table[slot].record;
         uint64 old_bytes = needledb_heap_table[slot].bytes;
         if (old_record == record && old_bytes == bytes) {
            needledb_heap_unlock();
            return;
         }
         needledb_heap_table[slot].bytes = bytes;
         needledb_heap_table[slot].record = record;
         needledb_heap_unlock();
         if (old_record != NULL) {
            __atomic_fetch_sub(&old_record->heap_live_bytes,
                               old_bytes,
                               __ATOMIC_RELAXED);
         }
         __atomic_fetch_add(&record->heap_allocated_bytes,
                            bytes,
                            __ATOMIC_RELAXED);
         uint64 live = __atomic_add_fetch(&record->heap_live_bytes,
                                          bytes,
                                          __ATOMIC_RELAXED);
         needledb_update_max(&record->heap_peak_bytes, live);
         if (bytes > old_bytes) {
            uint64 delta = bytes - old_bytes;
            uint64 global_live = __atomic_add_fetch(
               &needledb_compaction_heap_live_bytes,
               delta,
               __ATOMIC_RELAXED);
            needledb_update_max(&needledb_compaction_heap_peak_bytes,
                                global_live);
         } else if (old_bytes > bytes) {
            __atomic_fetch_sub(&needledb_compaction_heap_live_bytes,
                               old_bytes - bytes,
                               __ATOMIC_RELAXED);
         }
         return;
      }
      if (entry_ptr == NEEDLEDB_HEAP_TOMBSTONE && free_slot == UINT64_MAX) {
         free_slot = slot;
      } else if (entry_ptr == NULL) {
         if (free_slot == UINT64_MAX) {
            free_slot = slot;
         }
         break;
      }
   }

   if (free_slot == UINT64_MAX) {
      needledb_heap_table_overflows++;
      needledb_heap_unlock();
      return;
   }
   needledb_heap_table[free_slot].ptr = ptr;
   needledb_heap_table[free_slot].bytes = bytes;
   needledb_heap_table[free_slot].record = record;
   needledb_heap_unlock();
   needledb_heap_charge(record, bytes);
}

void
needledb_measurement_heap_alloc(void *ptr, size_t bytes)
{
   needledb_measurement_heap_adopt(ptr,
                                   bytes,
                                   needledb_current_compaction);
}

void
needledb_measurement_heap_free(void *ptr)
{
   if (ptr == NULL) {
      return;
   }

   needledb_compaction_record *record = NULL;
   uint64 bytes = 0;
   needledb_heap_lock();
   uint64 start = needledb_heap_hash(ptr);
   for (uint64 offset = 0; offset < NEEDLEDB_HEAP_TABLE_SIZE; offset++) {
      uint64 slot = (start + offset) % NEEDLEDB_HEAP_TABLE_SIZE;
      void *entry_ptr = needledb_heap_table[slot].ptr;
      if (entry_ptr == NULL) {
         break;
      }
      if (entry_ptr == ptr) {
         record = needledb_heap_table[slot].record;
         bytes = needledb_heap_table[slot].bytes;
         needledb_heap_table[slot].ptr = NEEDLEDB_HEAP_TOMBSTONE;
         needledb_heap_table[slot].bytes = 0;
         needledb_heap_table[slot].record = NULL;
         break;
      }
   }
   needledb_heap_unlock();

   if (record != NULL) {
      __atomic_fetch_sub(&record->heap_live_bytes, bytes, __ATOMIC_RELAXED);
      __atomic_fetch_sub(&needledb_compaction_heap_live_bytes,
                         bytes,
                         __ATOMIC_RELAXED);
   }
}

static const char *
needledb_compaction_type_name(uint32 type)
{
   static const char *const names[] = {
      "invalid", "memtable", "flush", "leaf_split",
      "single_leaf_split", "space_rec",
   };
   return type < ARRAY_SIZE(names) ? names[type] : "unknown";
}

static const char *
needledb_compaction_status_name(uint16 status)
{
   static const char *const names[] = {
      "completed", "empty", "aborted", "discarded",
   };
   return status < ARRAY_SIZE(names) ? names[status] : "unknown";
}

void
needledb_measurement_print(void)
{
   uint64 served[NUM_PAGE_TYPES] = {0};
   uint64 hits[NUM_PAGE_TYPES] = {0};
   uint64 misses[NUM_PAGE_TYPES] = {0};
   uint64 prefetches[NUM_PAGE_TYPES] = {0};
   uint64 allocations[NUM_PAGE_TYPES] = {0};
   uint64 writes[NUM_PAGE_TYPES] = {0};
   uint64 completed = 0;
   uint64 empty = 0;
   uint64 aborted = 0;
   uint64 discarded = 0;
   uint64 unfinished = 0;
   uint64 input_bytes = 0;
   uint64 output_bytes = 0;
   uint64 active_cycles = 0;
   uint64 wall_cycles = 0;
   uint64 max_wall_cycles = 0;
   uint64 compaction_read_bytes = 0;
   uint64 compaction_write_bytes = 0;

   __atomic_store_n(&needledb_measurement_active, FALSE, __ATOMIC_RELEASE);
   uint64 count = __atomic_load_n(&needledb_compaction_record_count,
                                  __ATOMIC_ACQUIRE);
   if (count > NEEDLEDB_MAX_COMPACTION_RECORDS) {
      count = NEEDLEDB_MAX_COMPACTION_RECORDS;
   }

   for (uint64 i = 0; i < count; i++) {
      needledb_compaction_record *record = &needledb_compaction_records[i];
      if (!__atomic_load_n(&record->finished, __ATOMIC_ACQUIRE)) {
         unfinished++;
         continue;
      }
      switch (record->status) {
         case NEEDLEDB_COMPACTION_COMPLETED: completed++; break;
         case NEEDLEDB_COMPACTION_EMPTY: empty++; break;
         case NEEDLEDB_COMPACTION_ABORTED: aborted++; break;
         case NEEDLEDB_COMPACTION_DISCARDED: discarded++; break;
         default: break;
      }
      input_bytes += record->input_bytes;
      output_bytes += record->output_bytes;
      active_cycles += record->active_cycles;
      wall_cycles += record->wall_cycles;
      if (record->wall_cycles > max_wall_cycles) {
         max_wall_cycles = record->wall_cycles;
      }
      compaction_read_bytes += record->physical_read_bytes;
      compaction_write_bytes += record->physical_write_bytes;
      for (uint32 type = PAGE_TYPE_FIRST; type < NUM_PAGE_TYPES; type++) {
         served[type] += record->served_pages[type];
         hits[type] += record->hit_pages[type];
         misses[type] += record->demand_miss_pages[type];
         prefetches[type] += record->prefetch_read_pages[type];
         allocations[type] += record->allocated_pages[type];
         writes[type] += record->written_pages[type];
      }
   }

   double write_amplification = needledb_load_logical_bytes == 0
      ? 0.0
      : (double)needledb_total_io_write_bytes
           / (double)needledb_load_logical_bytes;
   double total_io_amplification = needledb_load_logical_bytes == 0
      ? 0.0
      : (double)(needledb_total_io_read_bytes
                 + needledb_total_io_write_bytes)
           / (double)needledb_load_logical_bytes;
   double compaction_write_amplification = needledb_load_logical_bytes == 0
      ? 0.0
      : (double)compaction_write_bytes
           / (double)needledb_load_logical_bytes;
   double compaction_io_amplification = needledb_load_logical_bytes == 0
      ? 0.0
      : (double)(compaction_read_bytes + compaction_write_bytes)
           / (double)needledb_load_logical_bytes;

   platform_default_log(
      "needledb_compaction_summary started=%lu completed=%lu empty=%lu "
      "aborted=%lu discarded=%lu unfinished=%lu dropped=%lu "
      "input_bytes=%lu output_bytes=%lu active_cycles=%lu "
      "wall_cycles=%lu max_wall_cycles=%lu\n",
      __atomic_load_n(&needledb_compaction_record_count, __ATOMIC_RELAXED),
      completed,
      empty,
      aborted,
      discarded,
      unfinished,
      needledb_compaction_records_dropped,
      input_bytes,
      output_bytes,
      active_cycles,
      wall_cycles,
      max_wall_cycles);
   platform_default_log(
      "needledb_load_io logical_bytes=%lu read_bytes=%lu write_bytes=%lu "
      "write_amplification=%.6f total_io_amplification=%.6f "
      "compaction_read_bytes=%lu compaction_write_bytes=%lu "
      "compaction_write_amplification=%.6f "
      "compaction_io_amplification=%.6f\n",
      needledb_load_logical_bytes,
      needledb_total_io_read_bytes,
      needledb_total_io_write_bytes,
      write_amplification,
      total_io_amplification,
      compaction_read_bytes,
      compaction_write_bytes,
      compaction_write_amplification,
      compaction_io_amplification);
   platform_default_log(
      "needledb_compaction_heap peak_concurrent_bytes=%lu live_bytes=%lu "
      "tracking_overflows=%lu\n",
      needledb_compaction_heap_peak_bytes,
      needledb_compaction_heap_live_bytes,
      needledb_heap_table_overflows);

   for (uint32 type = PAGE_TYPE_FIRST; type < NUM_PAGE_TYPES; type++) {
      if (served[type] == 0 && prefetches[type] == 0
          && allocations[type] == 0 && writes[type] == 0) {
         continue;
      }
      platform_default_log(
         "needledb_compaction_clockcache page_type=%s served=%lu hits=%lu "
         "demand_misses=%lu prefetch_reads=%lu allocated=%lu written=%lu\n",
         page_type_str[type],
         served[type],
         hits[type],
         misses[type],
         prefetches[type],
         allocations[type],
         writes[type]);
   }

   for (uint64 i = 0; i < count; i++) {
      needledb_compaction_record *record = &needledb_compaction_records[i];
      if (!__atomic_load_n(&record->finished, __ATOMIC_ACQUIRE)) {
         continue;
      }
      platform_default_log(
         "needledb_compaction id=%lu type=%s height=%u status=%s "
         "input_tuples=%lu input_bytes=%lu output_tuples=%lu "
         "output_bytes=%lu active_cycles=%lu wall_cycles=%lu "
         "heap_allocated_bytes=%lu heap_peak_bytes=%lu "
         "heap_live_bytes=%lu read_bytes=%lu write_bytes=%lu\n",
         record->id,
         needledb_compaction_type_name(record->type),
         record->height,
         needledb_compaction_status_name(record->status),
         record->input_tuples,
         record->input_bytes,
         record->output_tuples,
         record->output_bytes,
         record->active_cycles,
         record->wall_cycles,
         record->heap_allocated_bytes,
         record->heap_peak_bytes,
         record->heap_live_bytes,
         record->physical_read_bytes,
         record->physical_write_bytes);
      for (uint32 type = PAGE_TYPE_FIRST; type < NUM_PAGE_TYPES; type++) {
         if (record->served_pages[type] == 0
             && record->prefetch_read_pages[type] == 0
             && record->allocated_pages[type] == 0
             && record->written_pages[type] == 0) {
            continue;
         }
         platform_default_log(
            "needledb_compaction_page id=%lu page_type=%s served=%lu "
            "hits=%lu demand_misses=%lu prefetch_reads=%lu allocated=%lu "
            "written=%lu\n",
            record->id,
            page_type_str[type],
            record->served_pages[type],
            record->hit_pages[type],
            record->demand_miss_pages[type],
            record->prefetch_read_pages[type],
            record->allocated_pages[type],
            record->written_pages[type]);
      }
   }
}
#endif

// Demonstration-only fixed 32-byte AES-256 key used by the
// encrypt/decrypt functions below. This is a literal byte array and
// should be replaced by real key management in production.
static uint8_t aes_key[32] = {
   '0','1','2','3','4','5','6','7',
   '8','9','a','b','c','d','e','f',
   'A','B','C','D','E','F','G','H',
   'a','b','c','d','x','y','z','!'
};

void init_hash_counters() {
   hash_compute_count = 0;
   hash_compute_branch_count = 0;
   hash_compute_log_count = 0;
   hash_compute_filter_count = 0;
   hash_compute_cow_btree_pack_count = 0;
   total_ns_compute_hash = 0;
#ifdef NEEDLEDB_MEASUREMENT
   memset(aes_gcm_read_invocations, 0, sizeof(aes_gcm_read_invocations));
   memset(aes_gcm_read_bytes, 0, sizeof(aes_gcm_read_bytes));
   memset(aes_gcm_read_cycles, 0, sizeof(aes_gcm_read_cycles));
   memset(aes_gcm_write_invocations, 0, sizeof(aes_gcm_write_invocations));
   memset(aes_gcm_write_bytes, 0, sizeof(aes_gcm_write_bytes));
   memset(aes_gcm_write_cycles, 0, sizeof(aes_gcm_write_cycles));
   memset(needledb_ecall_invocations, 0,
          sizeof(needledb_ecall_invocations));
   memset(needledb_ocall_invocations, 0,
          sizeof(needledb_ocall_invocations));
   needledb_measurement_reset();
#endif
}

void print_hash_counters() {
#ifdef NEEDLEDB_MEASUREMENT
   uint64 ecall_snapshot[NEEDLEDB_NUM_ECALLS];
   uint64 ocall_snapshot[NEEDLEDB_NUM_OCALLS];
   uint64 ecall_total = 0;
   uint64 ocall_total = 0;

   for (uint32 id = 0; id < NEEDLEDB_NUM_ECALLS; id++) {
      ecall_snapshot[id] = __atomic_load_n(&needledb_ecall_invocations[id],
                                           __ATOMIC_RELAXED);
      ecall_total += ecall_snapshot[id];
   }
   for (uint32 id = 0; id < NEEDLEDB_NUM_OCALLS; id++) {
      ocall_snapshot[id] = __atomic_load_n(&needledb_ocall_invocations[id],
                                           __ATOMIC_RELAXED);
      ocall_total += ocall_snapshot[id];
   }

   platform_default_log("%s: AES-GCM measurement enabled time_unit=cycles "
                        "calibrated_tsc_hz=%lu\n",
                        __func__,
                        needledb_tsc_hz);
   for (page_type type = PAGE_TYPE_FIRST; type < NUM_PAGE_TYPES; type++) {
      uint64 read_avg =
         aes_gcm_read_invocations[type] == 0
            ? 0
            : aes_gcm_read_cycles[type] / aes_gcm_read_invocations[type];
      uint64 write_avg =
         aes_gcm_write_invocations[type] == 0
            ? 0
            : aes_gcm_write_cycles[type] / aes_gcm_write_invocations[type];

      platform_default_log(
         "%s: aes_gcm_read type=%s invocations=%lu bytes=%lu cycles=%lu "
         "avg_cycles=%lu\n",
         __func__,
         page_type_str[type],
         aes_gcm_read_invocations[type],
         aes_gcm_read_bytes[type],
         aes_gcm_read_cycles[type],
         read_avg);
      platform_default_log(
         "%s: aes_gcm_write type=%s invocations=%lu bytes=%lu cycles=%lu "
         "avg_cycles=%lu\n",
         __func__,
         page_type_str[type],
         aes_gcm_write_invocations[type],
         aes_gcm_write_bytes[type],
         aes_gcm_write_cycles[type],
         write_avg);
   }
   platform_default_log(
      "%s: enclave_transitions ecall_total=%lu ocall_total=%lu total=%lu\n",
      __func__,
      ecall_total,
      ocall_total,
      ecall_total + ocall_total);
   for (uint32 id = 0; id < NEEDLEDB_NUM_ECALLS; id++) {
      platform_default_log("%s: ecall name=%s invocations=%lu\n",
                           __func__,
                           needledb_ecall_names[id],
                           ecall_snapshot[id]);
   }
   for (uint32 id = 0; id < NEEDLEDB_NUM_OCALLS; id++) {
      platform_default_log("%s: ocall name=%s invocations=%lu\n",
                           __func__,
                           needledb_ocall_names[id],
                           ocall_snapshot[id]);
   }
   needledb_measurement_print();
#else
   platform_default_log("%s: hash_compute_count=%lu\n", __func__, hash_compute_count);
   platform_default_log("%s: hash_compute_log_count=%lu\n", __func__, hash_compute_log_count);
   platform_default_log("%s: hash_compute_filter_count=%lu\n", __func__, hash_compute_filter_count);
   platform_default_log("%s: hash_compute_branch_count=%lu\n", __func__, hash_compute_branch_count);
   platform_default_log("%s: hash_compute_cow_btree_pack_count=%lu\n", __func__, hash_compute_cow_btree_pack_count);
   platform_default_log("%s: total_ns_compute_hash=%lu\n", __func__, total_ns_compute_hash);
#endif
   // Reset after each print; XXX: benchmark hack - assumes close delineates workload phases
   init_hash_counters();
}

static __thread EVP_CIPHER_CTX *tls_encrypt_ctx;
static __thread EVP_CIPHER_CTX *tls_decrypt_ctx;

static inline EVP_CIPHER_CTX *
sig_get_tls_ctx(EVP_CIPHER_CTX **slot, const char *name, int encrypt)
{
   if (*slot == NULL) {
      *slot = EVP_CIPHER_CTX_new();
      if (*slot == NULL) {
         platform_default_log("Error: Failed to create %s cipher context\n", name);
         return NULL;
      }
      if (EVP_CipherInit_ex(*slot, EVP_aes_256_gcm(), NULL, NULL, NULL,
                            encrypt) != 1) {
         platform_default_log("Error: Failed to initialize %s cipher context\n", name);
         EVP_CIPHER_CTX_free(*slot);
         *slot = NULL;
         return NULL;
      }
   }
   return *slot;
}

void
sig_cleanup_thread_context(void)
{
   if (tls_encrypt_ctx != NULL) {
      EVP_CIPHER_CTX_free(tls_encrypt_ctx);
      tls_encrypt_ctx = NULL;
   }
   if (tls_decrypt_ctx != NULL) {
      EVP_CIPHER_CTX_free(tls_decrypt_ctx);
      tls_decrypt_ctx = NULL;
   }
}

int encrypt_4kib(const unsigned char *plaintext, unsigned int plaintext_len,
                 const unsigned char *iv, unsigned int iv_len,
                 unsigned char *tag, unsigned int tag_len,
                 unsigned char *ciphertext,
                 const unsigned char *aad, unsigned int aad_len)
{
   EVP_CIPHER_CTX *ctx = NULL;
   int len = 0;
   int ciphertext_len = 0;
   int ret = -1;
   unsigned char local_cipher[4096];
   unsigned char *out = ciphertext;

   // A reused context would otherwise keep the previous message's IV.
   if (iv == NULL || iv_len == 0) {
      return ret;
   }

   if (out == NULL) {
      platform_assert(plaintext_len <= sizeof(local_cipher));
      out = local_cipher;
   }

   // Init context
   ctx = sig_get_tls_ctx(&tls_encrypt_ctx, "encrypt", 1);
   if (ctx == NULL) {
      return ret;
   }

   // Set IV length
   if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, iv_len, NULL) != 1) {
      platform_default_log("Error: Failed to set IV length\n");
      goto out;
   }

   // Initialize key and IV
   if (EVP_EncryptInit_ex(ctx, NULL, NULL, aes_key, iv) != 1) {
      platform_default_log("Error: Failed to set key and IV\n");
      goto out;
   }

   // Provide AAD
   if (aad) {
      if (EVP_EncryptUpdate(ctx, NULL, &len, aad, aad_len) != 1) {
         platform_default_log("Error: Failed to process AAD\n");
         goto out;
      }
   }

   // Provide the plaintext to encrypt
   if (EVP_EncryptUpdate(ctx, out, &len, plaintext, plaintext_len) != 1) {
      platform_default_log("Error: Failed to encrypt plaintext\n");
      goto out;
   }
   ciphertext_len = len;

   // Finalize the encryption
   if (EVP_EncryptFinal_ex(ctx, out + len, &len) != 1) {
      platform_default_log("Error: Failed to finalize encryption\n");
      goto out;
   }
   ciphertext_len += len;

   // Get the authentication tag
   if (tag && tag_len > 0) {
      if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, tag_len, tag) != 1) {
         platform_default_log("Error: Failed to get authentication tag\n");
         goto out;
      }
   }
   ret = ciphertext_len;

out:
   if (ret < 0) {
      EVP_CIPHER_CTX_free(tls_encrypt_ctx);
      tls_encrypt_ctx = NULL;
   }
   return ret;
}

int
sig_warmup_thread_context(void)
{
   unsigned char plaintext[4096] = {0};
   unsigned char iv[QE_AES_IV_SIZE] = {0};
   unsigned char tag[SGX_AESGCM_MAC_SIZE];

   /*
    * Exercise the same encrypt-without-output-buffer path used by the shard
    * log.  Besides creating the thread-local EVP context, this faults in the
    * AES implementation and touches its 4 KiB stack/output workspace before
    * the load-start barrier is released.
    */
   iv[sizeof(iv) - 1] = 1;
   int encrypted_bytes = encrypt_4kib(plaintext,
                                      sizeof(plaintext),
                                      iv,
                                      sizeof(iv),
                                      tag,
                                      sizeof(tag),
                                      NULL,
                                      NULL,
                                      0);
   if (encrypted_bytes != (int)sizeof(plaintext)) {
      platform_default_log(
         "Error: failed to warm AES-GCM thread context: result=%d\n",
         encrypted_bytes);
      return EIO;
   }
   return 0;
}

int decrypt_4kib(const unsigned char *ciphertext, unsigned int ciphertext_len,
                 const unsigned char *iv, unsigned int iv_len,
                 unsigned char *tag, unsigned int tag_len,
                 unsigned char *plaintext,
                 const unsigned char *aad, unsigned int aad_len)
{
   EVP_CIPHER_CTX *ctx = NULL;
   int len = 0;
   int plaintext_len = 0;
   int ret = -1;
   unsigned char local_plain[4096];
   unsigned char *out = plaintext;

   // A reused context would otherwise keep the previous message's IV and
   // expected tag. (OpenSSL 3 already rejects GCM decryption without a tag.)
   if (iv == NULL || iv_len == 0 || tag == NULL || tag_len == 0) {
      return ret;
   }

   if (out == NULL) {
      platform_assert(ciphertext_len <= sizeof(local_plain));
      out = local_plain;
   }

   // Init context
   ctx = sig_get_tls_ctx(&tls_decrypt_ctx, "decrypt", 0);
   if (ctx == NULL) {
      return ret;
   }

   // Set IV length
   if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, iv_len, NULL) != 1) {
      goto out;
   }

   // Initialize key and IV
   if (EVP_DecryptInit_ex(ctx, NULL, NULL, aes_key, iv) != 1) {
      goto out;
   }

   // Provide AAD
   if (aad) {
      if (EVP_DecryptUpdate(ctx, NULL, &len, aad, aad_len) != 1) {
         goto out;
      }
   }

   // Provide the message to be decrypted
   if (EVP_DecryptUpdate(ctx, out, &len, ciphertext, ciphertext_len) != 1) {
      goto out;
   }
   plaintext_len = len;

   // Set expected tag value and verify
   if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, tag_len, tag) != 1) {
      platform_default_log("Tag verification failed\n");
      goto out;
   }
   if (EVP_DecryptFinal_ex(ctx, out + plaintext_len, &len) != 1) {
      goto out;
   }
   ret = plaintext_len + len;

out:
   if (ret < 0) {
      EVP_CIPHER_CTX_free(tls_decrypt_ctx);
      tls_decrypt_ctx = NULL;
   }
   return ret;
}

static void record_hash_compute(page_type type)
{
   hash_compute_count += 1;
   if (type == PAGE_TYPE_BRANCH) {
      hash_compute_branch_count += 1;
   } else if (type == PAGE_TYPE_LOG) {
      hash_compute_log_count += 1;
   } else if (type == PAGE_TYPE_FILTER) {
      hash_compute_filter_count += 1;
   } else {
      hash_compute_cow_btree_pack_count += 1;
   }
}

static int aes_gcm_encrypt(const char *plaintext, int plaintext_len,
                           const char *iv, unsigned int iv_len, char *sig,
                           int sig_len, char *ciphertext, page_type type,
                           uint64 version)
{
   const unsigned char *aad = (version == 0 ? NULL : (const unsigned char *)&version);

   record_hash_compute(type);
   platform_assert(plaintext_len <= 4096);
   platform_assert(sig_len == 16);
#ifdef NEEDLEDB_MEASUREMENT
   uint64 start = needledb_cycles_begin();
   int ret = encrypt_4kib((const unsigned char *)plaintext,
                       (unsigned int)plaintext_len,
                       (const unsigned char *)iv,
                       iv_len,
                       (unsigned char *)sig,
                       HASH_SIZE,
                       (unsigned char *)ciphertext,
                       aad,
                       sizeof(uint64));
   uint64 elapsed_cycles = needledb_cycles_end() - start;
   aes_gcm_measurement_add(aes_gcm_write_invocations,
                           aes_gcm_write_bytes,
                           aes_gcm_write_cycles,
                           type,
                           ret < 0 ? 0 : (uint64)plaintext_len,
                           elapsed_cycles);
   return ret;
#else
   return encrypt_4kib((const unsigned char *)plaintext,
                       (unsigned int)plaintext_len,
                       (const unsigned char *)iv,
                       iv_len,
                       (unsigned char *)sig,
                       HASH_SIZE,
                       (unsigned char *)ciphertext,
                       aad,
                       sizeof(uint64));
#endif
}

static int aes_gcm_decrypt(const char *ciphertext,
                           unsigned int ciphertext_len,
                           const char *iv, unsigned int iv_len, const char *sig,
                           int sig_len, char *plaintext, page_type type,
                           uint64 version)
{
   const unsigned char *aad = (version == 0 ? NULL : (const unsigned char *)&version);

   record_hash_compute(type);
   platform_assert(ciphertext_len <= 4096);
   platform_assert(sig_len == 16);
#ifdef NEEDLEDB_MEASUREMENT
   uint64 start = needledb_cycles_begin();
   int ret = decrypt_4kib((const unsigned char *)ciphertext,
                       ciphertext_len,
                       (const unsigned char *)iv,
                       iv_len,
                       (unsigned char *)sig,
                       HASH_SIZE,
                       (unsigned char *)plaintext,
                       aad,
                       sizeof(uint64));
   uint64 elapsed_cycles = needledb_cycles_end() - start;
   aes_gcm_measurement_add(aes_gcm_read_invocations,
                           aes_gcm_read_bytes,
                           aes_gcm_read_cycles,
                           type,
                           ret < 0 ? 0 : (uint64)ciphertext_len,
                           elapsed_cycles);
   return ret;
#else
   return decrypt_4kib((const unsigned char *)ciphertext,
                       ciphertext_len,
                       (const unsigned char *)iv,
                       iv_len,
                       (unsigned char *)sig,
                       HASH_SIZE,
                       (unsigned char *)plaintext,
                       aad,
                       sizeof(uint64));
#endif
}

int compute_page_auth_tag(char *data, int data_len, char *iv, int iv_len,
                          char *tag, int tag_len, page_type type,
                          uint64 version)
{
   return aes_gcm_encrypt(data, data_len, iv, iv_len, tag, tag_len, NULL, type, version);
}

void hexStr(char *data, int len, char *buf)
{
  char hexmap[] = {'0', '1', '2', '3', '4', '5', '6', '7',
                   '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
  for (int i = 0; i < len; ++i) {
    buf[2 * i]     = hexmap[(data[i] & 0xF0) >> 4];
    buf[2 * i + 1] = hexmap[data[i] & 0x0F];
  }
}

void print_sig(char *data, int data_len, char *info)
{
   platform_default_log("==== %s print sig starts ==== data_len=%d, pid=%ld\n", info, data_len, platform_get_tid());
   char buf[36] = {0};
   hexStr(data, data_len, buf);
   platform_default_log("%s pid=%ld, hash=%s\n", info, platform_get_tid(), buf);
   platform_default_log("==== %s print sig ends ====, pid=%ld\n", info, platform_get_tid());
}

void hash_bench() {
   char data[4096];
   char sig[16];
   memset(data, 1, 4096);
   
   uint64_t start = platform_get_timestamp();
   for (int i = 0; i < 100000; i++) {
      // opaque_ghash_4kib(data, 4096, sig, 0);
   }
   uint64_t end = platform_get_timestamp();
   uint64_t duration = end - start;
   platform_default_log("hash_bench: %lu ns for 100000 hashes\n", duration);
   platform_default_log("hash_bench: %lu ns per hash\n", duration / 100000);
}

void encryption_bench() {
    
   const int page_size = 4096;
   const int iterations = 100000;  // Fewer iterations since encryption is more expensive
   
   platform_heap_handle g_hh;
   platform_heap_id g_hid;
   platform_status rc = platform_heap_create(platform_get_module_id(), 2 * GiB, &g_hh, &g_hid);
   platform_assert_status_ok(rc);
   platform_buffer_create(page_size + HASH_SIZE, g_hh, g_hid);

   unsigned char *encrypted_buffer =
      TYPED_MALLOC_MANUAL(g_hid, encrypted_buffer, page_size * 3 + HASH_SIZE);

   unsigned char *plaintext = encrypted_buffer;
   unsigned char *encrypted = encrypted_buffer + page_size;
   unsigned char *decrypted = encrypted_buffer + 2 * page_size + HASH_SIZE;
   
   // Initialize test data
   memset(plaintext, 0xAB, page_size);
   uint64_t test_addr = 0x12345000;  // Test page address
   page_type test_type = PAGE_TYPE_BRANCH;  // Example page type
   
   platform_default_log("Starting encryption benchmark with %d iterations...\n", iterations);
   
   // Benchmark encryption
   uint64_t encrypt_start = platform_get_timestamp();
   unsigned char iv[IV_SIZE];
   generate_page_iv(test_addr, iv);
   for (int i = 0; i < iterations; i++) {
      // int ret = encrypt_page_data(plaintext, page_size, test_addr + i * page_size, iv, test_type, encrypted);
      // if (ret != 0) {
      //    platform_default_log("Encryption failed at iteration %d\n", i);
      //    return;
      // }
   }
   uint64_t encrypt_end = platform_get_timestamp();
   
   // Benchmark decryption  
   uint64_t decrypt_start = platform_get_timestamp();
   for (int i = 0; i < iterations; i++) {
      // int ret = decrypt_page_data(encrypted, page_size, test_addr, test_type, iv, decrypted);
      // if (ret != 0) {
      //    platform_default_log("Decryption failed at iteration %d\n", i);
      //    return;
      // }
   }
   uint64_t decrypt_end = platform_get_timestamp();
   
   // Verify correctness
   if (memcmp(plaintext, decrypted, page_size) != 0) {
      platform_default_log("ERROR: Decrypted data doesn't match original!\n");
      return;
   }
   
   uint64_t encrypt_time = encrypt_end - encrypt_start;
   uint64_t decrypt_time = decrypt_end - decrypt_start;
   
   platform_default_log("encryption_bench results:\n");
   platform_default_log("Iterations: %d\n", iterations);
   platform_default_log("Encryption: %lu ns total, %lu ns per 4KB page\n", 
                         encrypt_time, encrypt_time / iterations);
   platform_default_log("Decryption: %lu ns total, %lu ns per 4KB page\n", 
                         decrypt_time, decrypt_time / iterations);
   platform_default_log("Total crypto: %lu ns per page (encrypt+decrypt)\n", 
                         (encrypt_time + decrypt_time) / iterations);
}

// Page-level encryption/decryption implementations

char* print_iv(const char* iv) {
   #include <stdio.h>
  char buffer[IV_SIZE * 2 + 1];
  for (int i = 0; i < IV_SIZE; i++) {
      snprintf(buffer + i * 2, 3, "%02x", (unsigned char)iv[i]);
  }
  buffer[IV_SIZE * 2] = '\0';
  return strdup(buffer);
}
void generate_page_iv(uint64_t page_addr, unsigned char *iv) 
{
   int status;
   status = RAND_bytes((unsigned char*)iv, IV_SIZE);
   if (status != 1) {
      // Fallback to deterministic IV if random generation fails
      memset(iv, 0, IV_SIZE);
      memcpy(iv, &page_addr, sizeof(page_addr));
      iv[8] = 0xAB;
      iv[9] = 0xCD; 
      iv[10] = 0xEF;
      iv[11] = 0x01;
      return;
   }
   //  platform_default_log("Generate page iv for page_addr: %lu, iv: %s\n", page_addr, print_iv((char*)iv));
}

bool is_zero_iv(const char *iv) {
   static const unsigned char zero_iv[IV_SIZE] = {0};
   return memcmp(iv, zero_iv, IV_SIZE) == 0;
}

bool
page_stored_in_plaintext(uint64_t page_addr, page_type type)
{
   return page_addr == 0 || page_addr == 4096 || type == PAGE_TYPE_INDEX
          || type == PAGE_TYPE_LOG || type == PAGE_TYPE_MINI_UNKEYED_META;
}

int encrypt_page_data(const char *plaintext_page, 
                      int page_size,
                      uint64_t page_addr,
                      page_type type,
                      char *encrypted_page,
                      char *tag,
                      int tag_len)
{
   int ret = 0;
   if (page_stored_in_plaintext(page_addr, type)) {
      memcpy(encrypted_page, plaintext_page, page_size);
      goto out;
   }

   if (type == PAGE_TYPE_MINI_KEYED_META) {
      uint64 version = 0;
      memcpy(&version, plaintext_page + HASH_SIZE, sizeof(version));
      ret = aes_gcm_encrypt(
         plaintext_page + HASH_SIZE + sizeof(uint64),
         page_size - HASH_SIZE - sizeof(uint64) - IV_SIZE,
         plaintext_page + page_size - IV_SIZE,
         IV_SIZE,
         NULL,
         HASH_SIZE,
         encrypted_page + HASH_SIZE + sizeof(uint64),
         PAGE_TYPE_MINI_KEYED_META,
         version
      );
      memcpy(encrypted_page, plaintext_page, HASH_SIZE + sizeof(uint64));
      memcpy(encrypted_page + page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE);

      // sgx_printf("encrypt version %lu addr %lu\n", version, page_addr);
      goto out;
   }

   if (type == PAGE_TYPE_FILTER) {
      // for filter page, we only encrypt the data starting from offset HASH_SIZE
      ret = aes_gcm_encrypt(
         plaintext_page + HASH_SIZE,
         page_size - HASH_SIZE - IV_SIZE,
         plaintext_page + page_size - IV_SIZE,
         IV_SIZE,
         tag,
         tag_len,
         encrypted_page + HASH_SIZE,
         PAGE_TYPE_FILTER,
         0
      );
      // copy the first HASH_SIZE bytes as is
      memcpy(encrypted_page, plaintext_page, HASH_SIZE);
      memcpy(encrypted_page + page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE);

      goto out;
   }

   if (is_zero_iv(plaintext_page + page_size - IV_SIZE)) {
      platform_default_log("Encrypt page data failed: IV is zero for page_addr: %lu\n", page_addr);
      ret = -1;
      goto out;
   }


   // platform_default_log("Encrypt page data for addr: %lu, iv: %s, type: %d\n", page_addr, print_iv(iv), type);
   ret = aes_gcm_encrypt(plaintext_page, page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE, tag, tag_len, encrypted_page, type, 0);
   memcpy(encrypted_page + page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE);

out:
   return ret;
}

// Decryption may be in place, and then the bytes it leaves as they are need no copy.
static inline void
copy_unless_in_place(char *dst, const char *src, size_t len)
{
   if (dst != src) {
      memcpy(dst, src, len);
   }
}

int decrypt_page_data(const char *encrypted_page,
                      int page_size,
                      uint64_t page_addr, 
                      page_type type,
                      char *plaintext_page,
                      char *tag,
                      int tag_len)
{
   int ret = 0;
   if (page_addr == 0 || page_addr == 4096) {
      // platform_default_log("We don't decrypt page_addr 0 or 4096, page_addr: %lu\n", page_addr);
      copy_unless_in_place(plaintext_page, encrypted_page, page_size);
      goto out;
   }

   if (type == PAGE_TYPE_INDEX) {
      // platform_default_log("We don't decrypt index page, page_addr: %lu, type: %d\n", page_addr, type);
      copy_unless_in_place(plaintext_page, encrypted_page, page_size);
      goto out;
   }

   if (type == PAGE_TYPE_MINI_UNKEYED_META) {
      // platform_default_log("We don't decrypt unkeyed mini allocator meta page, page_addr: %lu, type: %d\n", page_addr, type);
      copy_unless_in_place(plaintext_page, encrypted_page, page_size);
      goto out;
   }

   if (type == PAGE_TYPE_MINI_KEYED_META) {
      uint64 version = 0;
      memcpy(&version, encrypted_page + HASH_SIZE, sizeof(version));
      ret = aes_gcm_decrypt(
         encrypted_page + HASH_SIZE + sizeof(uint64),
         page_size - HASH_SIZE - sizeof(uint64) - IV_SIZE,
         encrypted_page + page_size - IV_SIZE,
         IV_SIZE,
         encrypted_page,
         HASH_SIZE,
         plaintext_page + HASH_SIZE + sizeof(uint64),
         PAGE_TYPE_MINI_KEYED_META,
         version
      );
      copy_unless_in_place(plaintext_page, encrypted_page, HASH_SIZE + sizeof(uint64));
      copy_unless_in_place(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);
      // sgx_printf("decrypt version %lu addr %lu\n", version, page_addr);

      goto out;
   }

   if (type == PAGE_TYPE_FILTER) {
      ret = aes_gcm_decrypt(
         encrypted_page + HASH_SIZE,
         page_size - HASH_SIZE - IV_SIZE,
         encrypted_page + page_size - IV_SIZE,
         IV_SIZE,
         encrypted_page,
         tag_len,
         plaintext_page + HASH_SIZE,
         PAGE_TYPE_FILTER,
         0
      );
      // copy the first HASH_SIZE bytes as is
      copy_unless_in_place(plaintext_page, encrypted_page, HASH_SIZE);
      copy_unless_in_place(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);

      goto out;
   }

   ret = aes_gcm_decrypt(encrypted_page, page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE, tag, tag_len, plaintext_page, type, 0);
   copy_unless_in_place(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);
out:
   return ret;
}
