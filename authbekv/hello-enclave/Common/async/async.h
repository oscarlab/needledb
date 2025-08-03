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
   uint64 tid;
   uint64 addr;
   uint64 bytes_to_read;
   void* page_cache;
   int return_code;
   volatile uint32 finished_flag;
   volatile uint32 claimed_flag;
} PLATFORM_CACHELINE_ALIGNED per_thread_request;

typedef struct {
   uint32 start_index;
} worker_thread_arg;