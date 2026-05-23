#include "clockcache.h"
#include "task.h"

#ifdef SGX1_OPTIMIZED

typedef struct {
   cache *             cc;                      // IN
   task_system *       ts;                      // IN
   platform_heap_id    hid;                     // IN
   uint64 *            addr_arr;                // IN array of page addrs
   page_handle **      handle_arr;              // page handles
   uint64              curr_arr_size;
} async_write_param;

#else // !SGX1_OPTIMIZED

enum request_state {
   STATE_SUBMITTED,
   STATE_RECEIVED,
   STATE_FINISHED
};

typedef struct {
   uint64 tid;
   uint64 addr;
   uint64 bytes_to_read;
   void* page_cache;
   int return_code;
   enum request_state state_flag;
} PLATFORM_CACHELINE_ALIGNED per_thread_request;
typedef struct {
   uint32 start_index;
} worker_thread_arg;

typedef struct {
   uint64              addr;
   uint64              number;       // just to keep track which entry it is
   uint64              trusted_req_ptr;         // For trusted callback
   struct iovec        iovec;
   platform_heap_id    hid;                     // Not used but put it here just in case
   uint32              is_read;
   char*               buffer;
} PLATFORM_CACHELINE_ALIGNED queue_entry;

#endif // SGX1_OPTIMIZED
