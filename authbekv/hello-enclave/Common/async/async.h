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
   uint64              req_ptr;                 // IN
   char                buffer[1024 * 1024];
} __attribute__((aligned(4096))) queue_entry;