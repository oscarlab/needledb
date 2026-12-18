/*
 * Storage-overhead experiment (included at the end of splinterdb.c).
 *
 * splinterdb_storage_report() first drains all queued compaction tasks in the
 * calling thread (neither tree runs background threads), so both systems are
 * measured at the same logical point. It then walks the live structure and
 * prints the allocator's per-page-type footprint. The per-type counters cover
 * the lifetime of the process, so call this in the process that loaded the
 * database.
 */
#include "storage_report_common.h"

void
storage_report_trunk(trunk_handle *spl);
void
splinterdb_storage_report(splinterdb *kvs);

void
splinterdb_storage_report(splinterdb *kvs)
{
   platform_default_log("STORAGE_REPORT system=%s event=begin\n",
                        STORAGE_REPORT_SYSTEM);
   task_perform_all(kvs->task_sys);
   platform_default_log("STORAGE_REPORT event=tasks_drained\n");
   storage_report_trunk(kvs->spl);
   /* Neither tree implements allocator_in_use(); the stats table below
    * reports the currently allocated extents. */
   allocator_print_stats((allocator *)&kvs->allocator_handle);
   platform_default_log("STORAGE_REPORT event=end\n");
}
