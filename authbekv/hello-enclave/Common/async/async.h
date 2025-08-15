#include "clockcache.h"
#include "task.h"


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
   uint64              bytes;        // total bytes in the IO request
   uint64              count;        // number of vector elements
   uint64              number;       // just to keep track which entry it is
   uint64              trusted_req_ptr;         // For trusted callback
   uint64              iovec_size;
   struct iovec        iovec;
   platform_heap_id    hid;                     // Not used but put it here just in case
   uint32              is_read;
   char                buffer[1024 * 1024] __attribute__((aligned(4096)));;
} __attribute__((aligned(4096))) queue_entry;
