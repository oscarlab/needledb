#ifndef NEEDLEDB_MEASUREMENT_H
#define NEEDLEDB_MEASUREMENT_H

#include <stddef.h>
#include <stdint.h>

typedef struct needledb_compaction_record needledb_compaction_record;

typedef enum needledb_compaction_status {
   NEEDLEDB_COMPACTION_COMPLETED = 0,
   NEEDLEDB_COMPACTION_EMPTY,
   NEEDLEDB_COMPACTION_ABORTED,
   NEEDLEDB_COMPACTION_DISCARDED,
} needledb_compaction_status;

#if defined(NEEDLEDB_MEASUREMENT) && defined(SGX_CODE)

#ifdef __cplusplus
extern "C" {
#endif

void needledb_measurement_reset(void);
void needledb_measurement_load_begin(void);
void needledb_measurement_load_end(void);
void needledb_measurement_record_load_bytes(uint64_t bytes);
void needledb_measurement_record_io_read(uint64_t bytes);
void needledb_measurement_record_io_write(uint64_t bytes);
void needledb_measurement_print(void);

needledb_compaction_record *needledb_compaction_current(void);

needledb_compaction_record *
needledb_compaction_begin(uint32_t type, uint16_t height);
void needledb_compaction_resume(needledb_compaction_record *record);
void needledb_compaction_pause(needledb_compaction_record *record);
void needledb_compaction_finish(needledb_compaction_record *record,
                                needledb_compaction_status status);
void needledb_compaction_set_input(needledb_compaction_record *record,
                                    uint64_t tuples,
                                    uint64_t bytes);
void needledb_compaction_set_output(needledb_compaction_record *record,
                                     uint64_t tuples,
                                     uint64_t bytes);

void needledb_compaction_cache_hit(uint32_t type, uint64_t bytes);
void needledb_compaction_cache_miss(uint32_t type, uint64_t bytes);
void needledb_compaction_cache_prefetch(uint32_t type,
                                        uint64_t pages,
                                        uint64_t bytes);
void needledb_compaction_cache_alloc(uint32_t type, uint64_t bytes);
void needledb_compaction_cache_write(uint32_t type, uint64_t bytes);
void needledb_compaction_cache_write_owned(
   needledb_compaction_record *record, uint32_t type, uint64_t bytes);

void needledb_measurement_heap_alloc(void *ptr, size_t bytes);
void needledb_measurement_heap_adopt(void *ptr, size_t bytes,
                                     needledb_compaction_record *record);
void needledb_measurement_heap_free(void *ptr);

#ifdef __cplusplus
}
#endif

#else

static inline void needledb_measurement_reset(void) {}
static inline void needledb_measurement_load_begin(void) {}
static inline void needledb_measurement_load_end(void) {}
static inline void needledb_measurement_record_load_bytes(uint64_t bytes)
{
   (void)bytes;
}
static inline void needledb_measurement_record_io_read(uint64_t bytes)
{
   (void)bytes;
}
static inline void needledb_measurement_record_io_write(uint64_t bytes)
{
   (void)bytes;
}
static inline void needledb_measurement_print(void) {}
static inline needledb_compaction_record *
needledb_compaction_current(void)
{
   return NULL;
}
static inline needledb_compaction_record *
needledb_compaction_begin(uint32_t type, uint16_t height)
{
   (void)type;
   (void)height;
   return NULL;
}
static inline void
needledb_compaction_resume(needledb_compaction_record *record)
{
   (void)record;
}
static inline void
needledb_compaction_pause(needledb_compaction_record *record)
{
   (void)record;
}
static inline void
needledb_compaction_finish(needledb_compaction_record *record,
                           needledb_compaction_status status)
{
   (void)record;
   (void)status;
}
static inline void
needledb_compaction_set_input(needledb_compaction_record *record,
                              uint64_t tuples,
                              uint64_t bytes)
{
   (void)record;
   (void)tuples;
   (void)bytes;
}
static inline void
needledb_compaction_set_output(needledb_compaction_record *record,
                               uint64_t tuples,
                               uint64_t bytes)
{
   (void)record;
   (void)tuples;
   (void)bytes;
}
static inline void needledb_compaction_cache_hit(uint32_t type,
                                                  uint64_t bytes)
{
   (void)type;
   (void)bytes;
}
static inline void needledb_compaction_cache_miss(uint32_t type,
                                                   uint64_t bytes)
{
   (void)type;
   (void)bytes;
}
static inline void needledb_compaction_cache_prefetch(uint32_t type,
                                                       uint64_t pages,
                                                       uint64_t bytes)
{
   (void)type;
   (void)pages;
   (void)bytes;
}
static inline void needledb_compaction_cache_alloc(uint32_t type,
                                                    uint64_t bytes)
{
   (void)type;
   (void)bytes;
}
static inline void needledb_compaction_cache_write(uint32_t type,
                                                    uint64_t bytes)
{
   (void)type;
   (void)bytes;
}
static inline void needledb_compaction_cache_write_owned(
   needledb_compaction_record *record, uint32_t type, uint64_t bytes)
{
   (void)record;
   (void)type;
   (void)bytes;
}
static inline void needledb_measurement_heap_alloc(void *ptr, size_t bytes)
{
   (void)ptr;
   (void)bytes;
}
static inline void
needledb_measurement_heap_adopt(void *ptr, size_t bytes,
                                needledb_compaction_record *record)
{
   (void)ptr;
   (void)bytes;
   (void)record;
}
static inline void needledb_measurement_heap_free(void *ptr)
{
   (void)ptr;
}

#endif

#endif
