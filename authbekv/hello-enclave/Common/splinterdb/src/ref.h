#ifndef __REF__H
#define __REF__H

#define HASH_SIZE 16
#define IV_SIZE 12
#define IV_PADDING 4
typedef struct page_reference {
  uint64 addr;
  char hash[HASH_SIZE];
  char iv[IV_SIZE + IV_PADDING];
} page_reference;

#endif
