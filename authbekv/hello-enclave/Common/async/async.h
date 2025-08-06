#include "clockcache.h"
#include "task.h"

typedef struct {
   uint64              addr;                    
   uint64              bytes;        // total bytes in the IO request
   uint64              count;        // number of vector elements
   uint64              number;       // just to keep track which entry it is
   uint64              trusted_req_ptr;         // For trusted callback
   uint64              iovec_size;
   struct iovec*       iovec;
   platform_heap_id    hid;                     // Not used but put it here just in case
   uint32              is_read;
   char                _padding[4096 - sizeof(struct {
        uint64 addr; uint64 bytes; uint64 count; 
        uint64 number; uint64 trusted_req_ptr; 
        uint64 iovec_size; struct iovec* iovec;
        platform_heap_id hid; uint32 is_read;
   })];
   char                buffer[1024 * 1024];
} __attribute__((aligned(4096))) queue_entry;