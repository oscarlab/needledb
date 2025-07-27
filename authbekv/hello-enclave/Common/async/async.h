#include "clockcache.h"
#include "task.h"

typedef struct {
   cache *             cc;                      // IN
   task_system *       ts;                      // IN
   platform_heap_id    hid;                     // IN
   uint64 *            addr_arr;                // IN array of page addrs
   page_handle **      handle_arr;              // page handles
   uint64              curr_arr_size;
} async_write_param;

typedef struct {
   volatile uint32 claimed_flag;
   char padding1[PLATFORM_CACHELINE_SIZE - 4]; 
   volatile uint32 finished_flag;
   char padding2[PLATFORM_CACHELINE_SIZE - 4]; 
} PLATFORM_CACHELINE_ALIGNED worker_thread_flags;
typedef struct {
   uint64 entry_number;
   char padding1[PLATFORM_CACHELINE_SIZE - 4]; 
   uint64 addr;
   char padding2[PLATFORM_CACHELINE_SIZE - 4]; 
} PLATFORM_CACHELINE_ALIGNED per_thread_request;