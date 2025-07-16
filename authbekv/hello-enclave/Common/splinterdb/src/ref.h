#ifndef __REF__H
#define __REF__H

#include "util.h"

#define HASH_SIZE 16
#define IV_SIZE 12

typedef struct ONDISK page_reference {
  uint64 addr;
  char hash[HASH_SIZE];
  char iv[IV_SIZE];
} page_reference;

#endif
