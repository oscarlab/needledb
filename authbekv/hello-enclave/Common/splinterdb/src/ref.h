#ifndef __REF__H
#define __REF__H

#define HASH_SIZE 16
#define IV_SIZE 12

// Number of page bytes available before the trailing IV.
#define PAGE_PAYLOAD_SIZE(page_size) ((page_size) - IV_SIZE)

// Number of page bytes available before a reserved suffix plus trailing IV.
#define PAGE_PAYLOAD_SIZE_WITH_RESERVED(page_size, reserved_size) \
   ((page_size) - (reserved_size) - IV_SIZE)

// Pointer to the trailing IV stored at the end of a page buffer.
#define PAGE_IV_PTR(page_data, page_size) ((page_data) + PAGE_PAYLOAD_SIZE(page_size))

typedef struct __attribute__((packed)) page_reference {
  uint64 addr;
  char hash[HASH_SIZE];
} page_reference;

#endif
