#ifndef __CHECKPOINT_H
#define __CHECKPOINT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CHECKPOINT_DB_ID_MAX 64
#define CHECKPOINT_HASH_SIZE 16  /* must match HASH_SIZE in ref.h */

struct cache;
struct trunk_handle;

typedef struct checkpoint_record {
   char     db_id[CHECKPOINT_DB_ID_MAX];
   char     root_hash[CHECKPOINT_HASH_SIZE];
   uint64_t log_magic;
   char     log_checksum[CHECKPOINT_HASH_SIZE];
} checkpoint_record;

extern int               checkpoint_dump_enabled;
extern int               checkpoint_verify_enabled;
extern checkpoint_record checkpoint_expected;
extern char              checkpoint_db_id_global[CHECKPOINT_DB_ID_MAX];

int checkpoint_parse_verify_blob(const char *blob);
void checkpoint_dump(struct trunk_handle *spl);
int checkpoint_verify_at_mount(struct cache *cc,
                               const char   *root_hash,
                               uint64_t      log_addr,
                               uint64_t      log_magic);

#ifdef __cplusplus
}
#endif

#endif
