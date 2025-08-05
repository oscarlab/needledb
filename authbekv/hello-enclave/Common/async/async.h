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
   platform_heap_id    hid;                     // Not used but put it here just in case
   uint64              addr;                    
   uint64              bytes;        // total bytes in the IO request
   uint64              count;        // number of vector elements
   uint64              trusted_req_ptr;         // For trusted callback
   uint64              req_size;                // size of each request as defined in io handle initialization
   io_async_req       *req;
   char                _padding[4096 - sizeof(struct {
       platform_heap_id hid; uint64 addr; uint64 bytes; 
       uint64 count; uint64 trusted_req_ptr; uint64 req_size; 
       io_async_req *req;
   })];
   char                buffer[1024 * 1024];
} __attribute__((aligned(4096))) queue_entry;