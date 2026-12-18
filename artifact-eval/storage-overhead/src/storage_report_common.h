/*
 * Storage-overhead experiment: definitions shared by the report code compiled
 * into AuthBKV and into the SplinterDB version it is based on.
 *
 * The same source files are compiled into both trees. AuthBKV's ref.h defines
 * HASH_SIZE and its B-tree/trunk code passes 24-byte page references; the base
 * passes 8-byte page addresses. That is the only difference in the report code.
 */
#ifndef STORAGE_REPORT_COMMON_H
#define STORAGE_REPORT_COMMON_H

#ifdef HASH_SIZE
#   define STORAGE_REPORT_SYSTEM "authbkv"
typedef const page_reference *storage_report_root;
#else
#   define STORAGE_REPORT_SYSTEM "splinterdb-base"
typedef uint64 storage_report_root;
#endif

/* Leaves holding >= STORAGE_REPORT_FILL_BUCKETS-1 tuples share the last bucket. */
#define STORAGE_REPORT_FILL_BUCKETS 256

typedef struct storage_report_btree_counts {
   uint64 pages_by_height[BTREE_MAX_HEIGHT];
   uint64 tuples;
   uint64 leaves_by_tuples[STORAGE_REPORT_FILL_BUCKETS];
} storage_report_btree_counts;

#endif /* STORAGE_REPORT_COMMON_H */
