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
   volatile uint32 exit_flag;
   // clockcache *untrusted_cc;
   uint64 addr;
   uint64 entry_number;
   volatile uint32 finished_flag;
} per_thread_request;

typedef struct {
   uint64 tid;
   per_thread_request *request;
} worker_thread_arg;