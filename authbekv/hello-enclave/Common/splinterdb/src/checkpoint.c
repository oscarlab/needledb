// Copyright 2018-2021 VMware, Inc.
// SPDX-License-Identifier: Apache-2.0

#include "platform.h"

#include "checkpoint.h"
#include "cache.h"
#include "log.h"
#include "ref.h"
#include "shard_log.h"
#include "trunk.h"

#include "poison.h"

int               checkpoint_dump_enabled   = 0;
int               checkpoint_verify_enabled = 0;
checkpoint_record checkpoint_expected;
char              checkpoint_db_id_global[CHECKPOINT_DB_ID_MAX] = {0};

_Static_assert(CHECKPOINT_HASH_SIZE == HASH_SIZE, "checkpoint hash size must match HASH_SIZE in ref.h");

static int
checkpoint_hex_nibble(char c)
{
   if (c >= '0' && c <= '9') return c - '0';
   if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
   if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
   return -1;
}

static int
checkpoint_hex_to_bytes(const char *hex, char *out, size_t out_len)
{
   for (size_t i = 0; i < out_len; i++) {
      int hi = checkpoint_hex_nibble(hex[2 * i]);
      int lo = checkpoint_hex_nibble(hex[2 * i + 1]);
      if (hi < 0 || lo < 0) return -1;
      out[i] = (char)((hi << 4) | lo);
   }
   return 0;
}

int
checkpoint_parse_verify_blob(const char *blob)
{
   const char *p1 = strchr(blob, ':');
   if (p1 == NULL) return 0;
   const char *p2 = strchr(p1 + 1, ':');
   if (p2 == NULL) return 0;
   const char *p3 = strchr(p2 + 1, ':');
   if (p3 == NULL) return 0;

   size_t id_len = (size_t)(p1 - blob);
   if (id_len >= CHECKPOINT_DB_ID_MAX) return 0;
   memset(checkpoint_expected.db_id, 0, CHECKPOINT_DB_ID_MAX);
   memcpy(checkpoint_expected.db_id, blob, id_len);

   if ((p2 - (p1 + 1)) != 2 * HASH_SIZE) return 0;
   if (checkpoint_hex_to_bytes(p1 + 1, checkpoint_expected.root_hash, HASH_SIZE) != 0) return 0;

   char log_magic_bytes[sizeof(checkpoint_expected.log_magic)];
   if ((size_t)(p3 - (p2 + 1)) != 2 * sizeof(log_magic_bytes)) return 0;
   if (checkpoint_hex_to_bytes(p2 + 1, log_magic_bytes, sizeof(log_magic_bytes)) != 0) return 0;
   checkpoint_expected.log_magic = 0;
   for (size_t i = 0; i < sizeof(log_magic_bytes); i++) {
      checkpoint_expected.log_magic =
         (checkpoint_expected.log_magic << 8) | (uint64)(unsigned char)log_magic_bytes[i];
   }

   if (platform_strnlen(p3 + 1, 2 * HASH_SIZE + 1) != 2 * HASH_SIZE) return 0;
   if (checkpoint_hex_to_bytes(p3 + 1, checkpoint_expected.log_checksum, HASH_SIZE) != 0) return 0;

   return 1;
}

static void
checkpoint_fill_common(checkpoint_record *out)
{
   memset(out, 0, sizeof(*out));
   size_t id_len = platform_strnlen(checkpoint_db_id_global, CHECKPOINT_DB_ID_MAX);
   if (id_len >= CHECKPOINT_DB_ID_MAX) id_len = CHECKPOINT_DB_ID_MAX - 1;
   memcpy(out->db_id, checkpoint_db_id_global, id_len);
}

static void
checkpoint_read_log_checksum(cache *cc, uint64 log_head_addr, char *out)
{
   if (log_head_addr == 0) return;
   page_reference log_ref;
   log_ref.addr = log_head_addr;
   page_handle *log_page = cache_get_no_auth(cc, &log_ref, TRUE, PAGE_TYPE_LOG);
   if (log_page != NULL) {
      shard_log_hdr *hdr = (shard_log_hdr *)log_page->data;
      memcpy(out, &hdr->checksum, HASH_SIZE);
      cache_unget(cc, log_page);
   }
}

/*
 * Used at dismount: spl->log->magic / log_addr equal what was just written to
 * the on-disk super->previous_log_magic / super->log_addr.
 */
static void
checkpoint_compute_at_dismount(trunk_handle *spl, checkpoint_record *out)
{
   checkpoint_fill_common(out);
   memcpy(out->root_hash, spl->root_ref.hash, HASH_SIZE);
   if (spl->cfg.use_log && spl->log != NULL) {
      out->log_magic = log_magic(spl->log);
      checkpoint_read_log_checksum(spl->cc, log_addr(spl->log), out->log_checksum);
   }
}

/*
 * Used at mount-time verify, reading values directly from the on-disk super
 * before this session creates a fresh log generation.
 */
static void
checkpoint_compute_at_mount(cache             *cc,
                            const char        *root_hash,
                            uint64             log_head_addr,
                            uint64             log_magic_value,
                            checkpoint_record *out)
{
   checkpoint_fill_common(out);
   memcpy(out->root_hash, root_hash, HASH_SIZE);
   out->log_magic = log_magic_value;
   checkpoint_read_log_checksum(cc, log_head_addr, out->log_checksum);
}

void
checkpoint_dump(trunk_handle *spl)
{
   checkpoint_record cp;
   checkpoint_compute_at_dismount(spl, &cp);

   char root_hex[2 * HASH_SIZE + 1];
   char csum_hex[2 * HASH_SIZE + 1];
   for (int i = 0; i < HASH_SIZE; i++) {
      snprintf(root_hex + 2 * i, 3, "%02x", (uint8_t)cp.root_hash[i]);
      snprintf(csum_hex + 2 * i, 3, "%02x", (uint8_t)cp.log_checksum[i]);
   }
   root_hex[2 * HASH_SIZE] = '\0';
   csum_hex[2 * HASH_SIZE] = '\0';

   platform_default_log(
      "[CHECKPOINT] db_id=%s root_hash=%s log_magic=%016lx log_checksum=%s\n",
      cp.db_id, root_hex, cp.log_magic, csum_hex);
}

int
checkpoint_verify_at_mount(cache      *cc,
                           const char *root_hash,
                           uint64_t    log_head_addr,
                           uint64_t    log_magic_value)
{
   checkpoint_record actual;
   checkpoint_compute_at_mount(cc, root_hash, log_head_addr, log_magic_value, &actual);

   if (memcmp(actual.db_id, checkpoint_expected.db_id, CHECKPOINT_DB_ID_MAX) != 0) {
      platform_default_log("[CHECKPOINT-MISMATCH] field=db_id\n");
      return 0;
   }
   if (memcmp(actual.root_hash, checkpoint_expected.root_hash, HASH_SIZE) != 0) {
      platform_default_log("[CHECKPOINT-MISMATCH] field=root_hash\n");
      return 0;
   }
   if (actual.log_magic != checkpoint_expected.log_magic) {
      platform_default_log(
         "[CHECKPOINT-MISMATCH] field=log_magic expected=%016lx actual=%016lx\n",
         checkpoint_expected.log_magic, actual.log_magic);
      return 0;
   }
   if (memcmp(actual.log_checksum, checkpoint_expected.log_checksum, HASH_SIZE) != 0) {
      platform_default_log("[CHECKPOINT-MISMATCH] field=log_checksum\n");
      return 0;
   }
   platform_default_log("[CHECKPOINT-OK]\n");
   return 1;
}
