#include "sgx_tcrypto.h"
#include "openssl/hmac.h"
#include "openssl/evp.h"
#include "sig.h"
#include "platform.h"
#include "ref.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sgx_trts.h>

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

int aes_gcm_encrypt(char *plaintext, int plaintext_len, char *iv, int iv_len, char *sig, int sig_len, char *ciphertext, page_type type, uint64 version)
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
  opaque_ghash_4kib(plaintext, plaintext_len, iv, iv_len, sig, ciphertext, version);
  return 0;
}

int aes_gcm_decrypt(char *ciphertext, int ciphertext_len, char *iv, int iv_len, char *sig, int sig_len, char *plaintext, page_type type, uint64 version)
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
  opaque_ghash_4kib_decrypt(ciphertext, ciphertext_len, iv, iv_len, sig, plaintext, version);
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

void hash_bench() {
   char data[4096];
   char sig[16];
   memset(data, 1, 4096);
   
   uint64_t start = platform_get_timestamp();
   for (int i = 0; i < 100000; i++) {
      // opaque_ghash_4kib(data, 4096, sig, 0);
   }
   uint64_t end = platform_get_timestamp();
   uint64_t duration = end - start;
   platform_default_log("hash_bench: %lu ns for 100000 hashes\n", duration);
   platform_default_log("hash_bench: %lu ns per hash\n", duration / 100000);
}

void encryption_bench() {
    
   const int page_size = 4096;
   const int iterations = 100000;  // Fewer iterations since encryption is more expensive
   
   platform_heap_handle g_hh;
   platform_heap_id g_hid;
   platform_status rc = platform_heap_create(platform_get_module_id(), 2 * GiB, &g_hh, &g_hid);
   platform_assert_status_ok(rc);
   platform_buffer_create(page_size + HASH_SIZE, g_hh, g_hid);

   uint8_t *encrypted_buffer = TYPED_MALLOC_MANUAL(g_hid, encrypted_buffer, page_size * 3 + HASH_SIZE);

   uint8_t *plaintext = encrypted_buffer;
   uint8_t *encrypted = encrypted_buffer + page_size;
   uint8_t *decrypted = encrypted_buffer + 2 * page_size + HASH_SIZE;
   
   // Initialize test data
   memset(plaintext, 0xAB, page_size);
   uint64_t test_addr = 0x12345000;  // Test page address
   page_type test_type = PAGE_TYPE_BRANCH;  // Example page type
   
   platform_default_log("Starting encryption benchmark with %d iterations...\n", iterations);
   
   // Benchmark encryption
   uint64_t encrypt_start = platform_get_timestamp();
   uint8_t iv[IV_SIZE];
    generate_page_iv(test_addr, iv);
   for (int i = 0; i < iterations; i++) {
      // int ret = encrypt_page_data(plaintext, page_size, test_addr + i * page_size, iv, test_type, encrypted);
      // if (ret != 0) {
      //    platform_default_log("Encryption failed at iteration %d\n", i);
      //    return;
      // }
   }
   uint64_t encrypt_end = platform_get_timestamp();
   
   // Benchmark decryption  
   uint64_t decrypt_start = platform_get_timestamp();
   for (int i = 0; i < iterations; i++) {
      // int ret = decrypt_page_data(encrypted, page_size, test_addr, test_type, iv, decrypted);
      // if (ret != 0) {
      //    platform_default_log("Decryption failed at iteration %d\n", i);
      //    return;
      // }
   }
   uint64_t decrypt_end = platform_get_timestamp();
   
   // Verify correctness
   if (memcmp(plaintext, decrypted, page_size) != 0) {
      platform_default_log("ERROR: Decrypted data doesn't match original!\n");
      return;
   }
   
   uint64_t encrypt_time = encrypt_end - encrypt_start;
   uint64_t decrypt_time = decrypt_end - decrypt_start;
   
   platform_default_log("encryption_bench results:\n");
   platform_default_log("Iterations: %d\n", iterations);
   platform_default_log("Encryption: %lu ns total, %lu ns per 4KB page\n", 
                         encrypt_time, encrypt_time / iterations);
   platform_default_log("Decryption: %lu ns total, %lu ns per 4KB page\n", 
                         decrypt_time, decrypt_time / iterations);
   platform_default_log("Total crypto: %lu ns per page (encrypt+decrypt)\n", 
                         (encrypt_time + decrypt_time) / iterations);
}

// Page-level encryption/decryption implementations

static uint8_t page_aes_key[QE_AES_KEY_SIZE] = {
    '0', '1', '2', '3',
    '4', '5', '6', '7', 
    '8', '9', 'a', 'b',
    'c', 'd', 'e', 'f'
};
char* print_iv(const char* iv) {
   #include <stdio.h>
  char buffer[IV_SIZE * 2 + 1];
  for (int i = 0; i < IV_SIZE; i++) {
      snprintf(buffer + i * 2, 3, "%02x", (unsigned char)iv[i]);
  }
  buffer[IV_SIZE * 2] = '\0';
  return strdup(buffer);
}
void generate_page_iv(uint64_t page_addr, uint8_t *iv) 
{
    // Generate random non-zero IV using SGX random number generator
    sgx_status_t status;
    do {
        status = sgx_read_rand(iv, IV_SIZE);
        if (status != SGX_SUCCESS) {
            // Fallback to deterministic IV if random generation fails
            memset(iv, 0, IV_SIZE);
            memcpy(iv, &page_addr, sizeof(page_addr));
            iv[8] = 0xAB;
            iv[9] = 0xCD; 
            iv[10] = 0xEF;
            iv[11] = 0x01;
            return;
        }
        // Check if any byte is zero and regenerate if needed
        int all_zero = 1;
        for (int i = 0; i < IV_SIZE; i++) {
            if (iv[i] != 0) {
                all_zero = 0;
                break;
            }
        }
        if (!all_zero) break;
    } while (1);
   //  platform_default_log("Generate page iv for page_addr: %lu, iv: %s\n", page_addr, print_iv((char*)iv));
}

bool is_zero_iv(const uint8_t *iv) {
      // Check if the IV is all zeros
      for (int i = 0; i < IV_SIZE; i++) {
         if (iv[i] != 0) return FALSE;
      }
      return TRUE;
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

   if (is_zero_iv((const uint8_t*)(plaintext_page + page_size - IV_SIZE))) {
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
