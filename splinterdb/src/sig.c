#include "openssl/hmac.h"
#include "openssl/evp.h"
#include <openssl/rand.h>
#include "sig.h"
#include "platform.h"
#include "ref.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

uint64 hash_compute_count;
uint64 hash_compute_branch_count;
uint64 hash_compute_log_count;
uint64 hash_compute_filter_count;
uint64 hash_compute_cow_btree_pack_count;
uint64 total_ns_compute_hash;

void init_hash_counters() {
   hash_compute_count = 0;
   hash_compute_branch_count = 0;
   hash_compute_log_count = 0;
   hash_compute_filter_count = 0;
   hash_compute_cow_btree_pack_count = 0;
   total_ns_compute_hash = 0;
}

void print_hash_counters() {
   platform_default_log("%s: hash_compute_count=%lu\n", __func__, hash_compute_count);
   platform_default_log("%s: hash_compute_log_count=%lu\n", __func__, hash_compute_log_count);
   platform_default_log("%s: hash_compute_filter_count=%lu\n", __func__, hash_compute_filter_count);
   platform_default_log("%s: hash_compute_branch_count=%lu\n", __func__, hash_compute_branch_count);
   platform_default_log("%s: hash_compute_cow_btree_pack_count=%lu\n", __func__, hash_compute_cow_btree_pack_count);
   platform_default_log("%s: total_ns_compute_hash=%lu\n", __func__, total_ns_compute_hash);
   // Reset after each print; XXX: benchmark hack - assumes close delineates workload phases
   init_hash_counters();
}

int aes_gcm_encrypt(const char *plaintext, int plaintext_len, const char *iv, int iv_len, char *sig, int sig_len, char *ciphertext, page_type type, uint64 version)
{
  hash_compute_count += 1;
  if (type == PAGE_TYPE_BRANCH) {
      hash_compute_branch_count += 1;
  } else if (type == PAGE_TYPE_LOG) {
      hash_compute_log_count += 1;
  } else if (type == PAGE_TYPE_FILTER) {
      hash_compute_filter_count += 1;
  } else {
      hash_compute_cow_btree_pack_count += 1;
  }
  platform_assert(plaintext_len <= 4096);
  platform_assert(sig_len == 16);
  opaque_ghash_4kib((const unsigned char *)plaintext,
                    plaintext_len,
                    (const unsigned char *)iv,
                    iv_len,
                    sig,
                    (unsigned char *)ciphertext,
                    version);
  return 0;
}

int aes_gcm_decrypt(const char *ciphertext, int ciphertext_len, const char *iv, int iv_len, char *sig, int sig_len, char *plaintext, page_type type, uint64 version)
{
  hash_compute_count += 1;
  if (type == PAGE_TYPE_BRANCH) {
      hash_compute_branch_count += 1;
  } else if (type == PAGE_TYPE_LOG) {
      hash_compute_log_count += 1;
  } else if (type == PAGE_TYPE_FILTER) {
      hash_compute_filter_count += 1;
  } else {
      hash_compute_cow_btree_pack_count += 1;
  }
  platform_assert(ciphertext_len <= 4096);
  platform_assert(sig_len == 16);
  opaque_ghash_4kib_decrypt((const unsigned char *)ciphertext,
                            ciphertext_len,
                            (const unsigned char *)iv,
                            iv_len,
                            sig,
                            (unsigned char *)plaintext,
                            version);
  return 0;
}

void hexStr(char *data, int len, char *buf)
{
  char hexmap[] = {'0', '1', '2', '3', '4', '5', '6', '7',
                   '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
  for (int i = 0; i < len; ++i) {
    buf[2 * i]     = hexmap[(data[i] & 0xF0) >> 4];
    buf[2 * i + 1] = hexmap[data[i] & 0x0F];
  }
}

void print_sig(char *data, int data_len, char *info)
{
   platform_default_log("==== %s print sig starts ==== data_len=%d, pid=%ld\n", info, data_len, platform_get_tid());
   char buf[36] = {0};
   hexStr(data, data_len, buf);
   platform_default_log("%s pid=%ld, hash=%s\n", info, platform_get_tid(), buf);
   platform_default_log("==== %s print sig ends ====, pid=%ld\n", info, platform_get_tid());
}


// Page-level encryption/decryption implementations

char* print_iv(const char* iv) {
   #include <stdio.h>
  char buffer[IV_SIZE * 2 + 1];
  for (int i = 0; i < IV_SIZE; i++) {
      snprintf(buffer + i * 2, 3, "%02x", (unsigned char)iv[i]);
  }
  buffer[IV_SIZE * 2] = '\0';
  return strdup(buffer);
}
void generate_page_iv(uint64_t page_addr, char *iv)
{
   int status;
   status = RAND_bytes((unsigned char *)iv, IV_SIZE);
   if (status != 0) {
      // Fallback to deterministic IV if random generation fails
      memset(iv, 0, IV_SIZE);
      memcpy(iv, &page_addr, sizeof(page_addr));
      iv[8] = 0xAB;
      iv[9] = 0xCD; 
      iv[10] = 0xEF;
      iv[11] = 0x01;
      return;
   }
   //  platform_default_log("Generate page iv for page_addr: %lu, iv: %s\n", page_addr, print_iv((char*)iv));
}

bool is_zero_iv(const char *iv) {
   static const unsigned char zero_iv[IV_SIZE] = {0};
   return memcmp(iv, zero_iv, IV_SIZE) == 0;
}

int encrypt_page_data(const char *plaintext_page, 
                      int page_size,
                      uint64_t page_addr,
                      page_type type,
                      char *encrypted_page,
                      char *tag,
                      int tag_len)
{
   if (page_addr == 0 || page_addr == 4096) {
      // platform_default_log("We don't encrypt page_addr 0 or 4096, page_addr: %lu\n", page_addr);
      memcpy(encrypted_page, plaintext_page, page_size);
      return 0;
   }

   if (type == PAGE_TYPE_INDEX) {
      // platform_default_log("We don't encrypt index page, page_addr: %lu, type: %d\n", page_addr, type);
      memcpy(encrypted_page, plaintext_page, page_size);
      return 0;
   }

   if (type == PAGE_TYPE_LOG) {
      // platform_default_log("We don't encrypt log page, page_addr: %lu, type: %d\n", page_addr, type);
      memcpy(encrypted_page, plaintext_page, page_size);
      return 0;
   }

   if (type == PAGE_TYPE_MINI_UNKEYED_META) {
      // platform_default_log("We don't encrypt unkeyed mini allocator meta page, page_addr: %lu, type: %d\n", page_addr, type);
      memcpy(encrypted_page, plaintext_page, page_size);
      return 0;
   }

   if (type == PAGE_TYPE_MINI_KEYED_META) {
      uint64 version = 0;
      memcpy(&version, plaintext_page + HASH_SIZE, sizeof(version));
      aes_gcm_encrypt(
         plaintext_page + HASH_SIZE + sizeof(uint64),
         page_size - HASH_SIZE - sizeof(uint64) - IV_SIZE,
         plaintext_page + page_size - IV_SIZE,
         IV_SIZE,
         NULL,
         HASH_SIZE,
         encrypted_page + HASH_SIZE + sizeof(uint64),
         PAGE_TYPE_MINI_KEYED_META,
         version
      );
      memcpy(encrypted_page, plaintext_page, HASH_SIZE + sizeof(uint64));
      memcpy(encrypted_page + page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE);

      // sgx_print("encrypt version %lu addr %lu\n", version, page_addr);
      return 0;
   }

   if (type == PAGE_TYPE_FILTER) {
      // for filter page, we only encrypt the data starting from offset HASH_SIZE
      aes_gcm_encrypt(
         plaintext_page + HASH_SIZE,
         page_size - HASH_SIZE - IV_SIZE,
         plaintext_page + page_size - IV_SIZE,
         IV_SIZE,
         tag,
         tag_len,
         encrypted_page + HASH_SIZE,
         PAGE_TYPE_FILTER,
         0
      );
      // copy the first HASH_SIZE bytes as is
      memcpy(encrypted_page, plaintext_page, HASH_SIZE);
      memcpy(encrypted_page + page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE);

      return 0;
   }

   if (is_zero_iv(plaintext_page + page_size - IV_SIZE)) {
      platform_default_log("Encrypt page data failed: IV is zero for page_addr: %lu\n", page_addr);
      return -1;
   }


   // platform_default_log("Encrypt page data for addr: %lu, iv: %s, type: %d\n", page_addr, print_iv(iv), type);
   aes_gcm_encrypt(plaintext_page, page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE, tag, tag_len, encrypted_page, type, 0);
   memcpy(encrypted_page + page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE);

   return 0;
}

int decrypt_page_data(const char *encrypted_page,
                      int page_size,
                      uint64_t page_addr, 
                      page_type type,
                      char *plaintext_page,
                      char *tag,
                      int tag_len)
{
   if (page_addr == 0 || page_addr == 4096) {
      // platform_default_log("We don't decrypt page_addr 0 or 4096, page_addr: %lu\n", page_addr);
      memcpy(plaintext_page, encrypted_page, page_size);
      return 0;
   }

   if (type == PAGE_TYPE_INDEX) {
      // platform_default_log("We don't decrypt index page, page_addr: %lu, type: %d\n", page_addr, type);
      memcpy(plaintext_page, encrypted_page, page_size);
      return 0;
   }

   if (type == PAGE_TYPE_MINI_UNKEYED_META) {
      // platform_default_log("We don't decrypt unkeyed mini allocator meta page, page_addr: %lu, type: %d\n", page_addr, type);
      memcpy(plaintext_page, encrypted_page, page_size);
      return 0;
   }

   if (type == PAGE_TYPE_MINI_KEYED_META) {
      uint64 version = 0;
      memcpy(&version, encrypted_page + HASH_SIZE, sizeof(version));
      aes_gcm_decrypt(
         encrypted_page + HASH_SIZE + sizeof(uint64),
         page_size - HASH_SIZE - sizeof(uint64) - IV_SIZE,
         encrypted_page + page_size - IV_SIZE,
         IV_SIZE,
         NULL,
         HASH_SIZE,
         plaintext_page + HASH_SIZE + sizeof(uint64),
         PAGE_TYPE_MINI_KEYED_META,
         version
      );
      memcpy(plaintext_page, encrypted_page, HASH_SIZE + sizeof(uint64));
      memcpy(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);
      // sgx_print("decrypt version %lu addr %lu\n", version, page_addr);

      return 0;
   }

   if (type == PAGE_TYPE_FILTER) {
      aes_gcm_decrypt(
         encrypted_page + HASH_SIZE,
         page_size - HASH_SIZE - IV_SIZE,
         encrypted_page + page_size - IV_SIZE,
         IV_SIZE,
         tag,
         tag_len,
         plaintext_page + HASH_SIZE,
         PAGE_TYPE_FILTER,
         0
      );
      // copy the first HASH_SIZE bytes as is
      memcpy(plaintext_page, encrypted_page, HASH_SIZE);
      memcpy(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);

      return 0;
   }

   aes_gcm_decrypt(encrypted_page, page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE, tag, tag_len, plaintext_page, type, 0);
   memcpy(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);

   return 0;
}
