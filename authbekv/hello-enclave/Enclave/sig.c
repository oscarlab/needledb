#include "sgx_tcrypto.h"
#include "openssl/evp.h"
#include "sig.h"
#include "platform.h"
#include "ref.h"

#include <errno.h>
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

// Demonstration-only fixed 32-byte AES-256 key used by the
// encrypt/decrypt functions below. This is a literal byte array and
// should be replaced by real key management in production.
static uint8_t aes_key[32] = {
   '0','1','2','3','4','5','6','7',
   '8','9','a','b','c','d','e','f',
   'A','B','C','D','E','F','G','H',
   'a','b','c','d','x','y','z','!'
};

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

static __thread EVP_CIPHER_CTX *tls_encrypt_ctx;
static __thread EVP_CIPHER_CTX *tls_decrypt_ctx;

static inline EVP_CIPHER_CTX *
sig_get_tls_ctx(EVP_CIPHER_CTX **slot, const char *name, int encrypt)
{
   if (*slot == NULL) {
      *slot = EVP_CIPHER_CTX_new();
      if (*slot == NULL) {
         platform_default_log("Error: Failed to create %s cipher context\n", name);
         return NULL;
      }
      if (EVP_CipherInit_ex(*slot, EVP_aes_256_gcm(), NULL, NULL, NULL,
                            encrypt) != 1) {
         platform_default_log("Error: Failed to initialize %s cipher context\n", name);
         EVP_CIPHER_CTX_free(*slot);
         *slot = NULL;
         return NULL;
      }
   }
   return *slot;
}

void
sig_cleanup_thread_context(void)
{
   if (tls_encrypt_ctx != NULL) {
      EVP_CIPHER_CTX_free(tls_encrypt_ctx);
      tls_encrypt_ctx = NULL;
   }
   if (tls_decrypt_ctx != NULL) {
      EVP_CIPHER_CTX_free(tls_decrypt_ctx);
      tls_decrypt_ctx = NULL;
   }
}

int encrypt_4kib(const unsigned char *plaintext, unsigned int plaintext_len,
                 const unsigned char *iv, unsigned int iv_len,
                 unsigned char *tag, unsigned int tag_len,
                 unsigned char *ciphertext,
                 const unsigned char *aad, unsigned int aad_len)
{
   EVP_CIPHER_CTX *ctx = NULL;
   int len = 0;
   int ciphertext_len = 0;
   int ret = -1;
   unsigned char local_cipher[4096];
   unsigned char *out = ciphertext;

   // A reused context would otherwise keep the previous message's IV.
   if (iv == NULL || iv_len == 0) {
      return ret;
   }

   if (out == NULL) {
      platform_assert(plaintext_len <= sizeof(local_cipher));
      out = local_cipher;
   }

   // Init context
   ctx = sig_get_tls_ctx(&tls_encrypt_ctx, "encrypt", 1);
   if (ctx == NULL) {
      return ret;
   }

   // Set IV length
   if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, iv_len, NULL) != 1) {
      platform_default_log("Error: Failed to set IV length\n");
      goto out;
   }

   // Initialize key and IV
   if (EVP_EncryptInit_ex(ctx, NULL, NULL, aes_key, iv) != 1) {
      platform_default_log("Error: Failed to set key and IV\n");
      goto out;
   }

   // Provide AAD
   if (aad) {
      if (EVP_EncryptUpdate(ctx, NULL, &len, aad, aad_len) != 1) {
         platform_default_log("Error: Failed to process AAD\n");
         goto out;
      }
   }

   // Provide the plaintext to encrypt
   if (EVP_EncryptUpdate(ctx, out, &len, plaintext, plaintext_len) != 1) {
      platform_default_log("Error: Failed to encrypt plaintext\n");
      goto out;
   }
   ciphertext_len = len;

   // Finalize the encryption
   if (EVP_EncryptFinal_ex(ctx, out + len, &len) != 1) {
      platform_default_log("Error: Failed to finalize encryption\n");
      goto out;
   }
   ciphertext_len += len;

   // Get the authentication tag
   if (tag && tag_len > 0) {
      if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, tag_len, tag) != 1) {
         platform_default_log("Error: Failed to get authentication tag\n");
         goto out;
      }
   }
   ret = ciphertext_len;

out:
   if (ret < 0) {
      EVP_CIPHER_CTX_free(tls_encrypt_ctx);
      tls_encrypt_ctx = NULL;
   }
   return ret;
}

int
sig_warmup_thread_context(void)
{
   unsigned char plaintext[4096] = {0};
   unsigned char iv[QE_AES_IV_SIZE] = {0};
   unsigned char tag[SGX_AESGCM_MAC_SIZE];

   /*
    * Exercise the same encrypt-without-output-buffer path used by the shard
    * log.  Besides creating the thread-local EVP context, this faults in the
    * AES implementation and touches its 4 KiB stack/output workspace before
    * the load-start barrier is released.
    */
   iv[sizeof(iv) - 1] = 1;
   int encrypted_bytes = encrypt_4kib(plaintext,
                                      sizeof(plaintext),
                                      iv,
                                      sizeof(iv),
                                      tag,
                                      sizeof(tag),
                                      NULL,
                                      NULL,
                                      0);
   if (encrypted_bytes != (int)sizeof(plaintext)) {
      platform_default_log(
         "Error: failed to warm AES-GCM thread context: result=%d\n",
         encrypted_bytes);
      return EIO;
   }
   return 0;
}

int decrypt_4kib(const unsigned char *ciphertext, unsigned int ciphertext_len,
                 const unsigned char *iv, unsigned int iv_len,
                 unsigned char *tag, unsigned int tag_len,
                 unsigned char *plaintext,
                 const unsigned char *aad, unsigned int aad_len)
{
   EVP_CIPHER_CTX *ctx = NULL;
   int len = 0;
   int plaintext_len = 0;
   int ret = -1;
   unsigned char local_plain[4096];
   unsigned char *out = plaintext;

   // A reused context would otherwise keep the previous message's IV and
   // expected tag. (OpenSSL 3 already rejects GCM decryption without a tag.)
   if (iv == NULL || iv_len == 0 || tag == NULL || tag_len == 0) {
      return ret;
   }

   if (out == NULL) {
      platform_assert(ciphertext_len <= sizeof(local_plain));
      out = local_plain;
   }

   // Init context
   ctx = sig_get_tls_ctx(&tls_decrypt_ctx, "decrypt", 0);
   if (ctx == NULL) {
      return ret;
   }

   // Set IV length
   if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, iv_len, NULL) != 1) {
      goto out;
   }

   // Initialize key and IV
   if (EVP_DecryptInit_ex(ctx, NULL, NULL, aes_key, iv) != 1) {
      goto out;
   }

   // Provide AAD
   if (aad) {
      if (EVP_DecryptUpdate(ctx, NULL, &len, aad, aad_len) != 1) {
         goto out;
      }
   }

   // Provide the message to be decrypted
   if (EVP_DecryptUpdate(ctx, out, &len, ciphertext, ciphertext_len) != 1) {
      goto out;
   }
   plaintext_len = len;

   // Set expected tag value and verify
   if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, tag_len, tag) != 1) {
      platform_default_log("Tag verification failed\n");
      goto out;
   }
   if (EVP_DecryptFinal_ex(ctx, out + plaintext_len, &len) != 1) {
      goto out;
   }
   ret = plaintext_len + len;

out:
   if (ret < 0) {
      EVP_CIPHER_CTX_free(tls_decrypt_ctx);
      tls_decrypt_ctx = NULL;
   }
   return ret;
}

static void record_hash_compute(page_type type)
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
}

static int aes_gcm_encrypt(const char *plaintext, int plaintext_len,
                           const char *iv, unsigned int iv_len, char *sig,
                           int sig_len, char *ciphertext, page_type type,
                           uint64 version)
{
   const unsigned char *aad = (version == 0 ? NULL : (const unsigned char *)&version);

   record_hash_compute(type);
   platform_assert(plaintext_len <= 4096);
   platform_assert(sig_len == 16);
   return encrypt_4kib((const unsigned char *)plaintext,
                       (unsigned int)plaintext_len,
                       (const unsigned char *)iv,
                       iv_len,
                       (unsigned char *)sig,
                       HASH_SIZE,
                       (unsigned char *)ciphertext,
                       aad,
                       sizeof(uint64));
}

static int aes_gcm_decrypt(const char *ciphertext,
                           unsigned int ciphertext_len,
                           const char *iv, unsigned int iv_len, const char *sig,
                           int sig_len, char *plaintext, page_type type,
                           uint64 version)
{
   const unsigned char *aad = (version == 0 ? NULL : (const unsigned char *)&version);

   record_hash_compute(type);
   platform_assert(ciphertext_len <= 4096);
   platform_assert(sig_len == 16);
   return decrypt_4kib((const unsigned char *)ciphertext,
                       ciphertext_len,
                       (const unsigned char *)iv,
                       iv_len,
                       (unsigned char *)sig,
                       HASH_SIZE,
                       (unsigned char *)plaintext,
                       aad,
                       sizeof(uint64));
}

int compute_page_auth_tag(char *data, int data_len, char *iv, int iv_len,
                          char *tag, int tag_len, page_type type,
                          uint64 version)
{
   return aes_gcm_encrypt(data, data_len, iv, iv_len, tag, tag_len, NULL, type, version);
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

   unsigned char *encrypted_buffer =
      TYPED_MALLOC_MANUAL(g_hid, encrypted_buffer, page_size * 3 + HASH_SIZE);

   unsigned char *plaintext = encrypted_buffer;
   unsigned char *encrypted = encrypted_buffer + page_size;
   unsigned char *decrypted = encrypted_buffer + 2 * page_size + HASH_SIZE;
   
   // Initialize test data
   memset(plaintext, 0xAB, page_size);
   uint64_t test_addr = 0x12345000;  // Test page address
   page_type test_type = PAGE_TYPE_BRANCH;  // Example page type
   
   platform_default_log("Starting encryption benchmark with %d iterations...\n", iterations);
   
   // Benchmark encryption
   uint64_t encrypt_start = platform_get_timestamp();
   unsigned char iv[IV_SIZE];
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

char* print_iv(const char* iv) {
   #include <stdio.h>
  char buffer[IV_SIZE * 2 + 1];
  for (int i = 0; i < IV_SIZE; i++) {
      snprintf(buffer + i * 2, 3, "%02x", (unsigned char)iv[i]);
  }
  buffer[IV_SIZE * 2] = '\0';
  return strdup(buffer);
}
void generate_page_iv(uint64_t page_addr, unsigned char *iv) 
{
   int status;
   status = RAND_bytes((unsigned char*)iv, IV_SIZE);
   if (status != 1) {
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

bool
page_stored_in_plaintext(uint64_t page_addr, page_type type)
{
   return page_addr == 0 || page_addr == 4096 || type == PAGE_TYPE_INDEX
          || type == PAGE_TYPE_LOG || type == PAGE_TYPE_MINI_UNKEYED_META;
}

int encrypt_page_data(const char *plaintext_page, 
                      int page_size,
                      uint64_t page_addr,
                      page_type type,
                      char *encrypted_page,
                      char *tag,
                      int tag_len)
{
   int ret = 0;
   if (page_stored_in_plaintext(page_addr, type)) {
      memcpy(encrypted_page, plaintext_page, page_size);
      goto out;
   }

   if (type == PAGE_TYPE_MINI_KEYED_META) {
      uint64 version = 0;
      memcpy(&version, plaintext_page + HASH_SIZE, sizeof(version));
      ret = aes_gcm_encrypt(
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

      // sgx_printf("encrypt version %lu addr %lu\n", version, page_addr);
      goto out;
   }

   if (type == PAGE_TYPE_FILTER) {
      // for filter page, we only encrypt the data starting from offset HASH_SIZE
      ret = aes_gcm_encrypt(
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

      goto out;
   }

   if (is_zero_iv(plaintext_page + page_size - IV_SIZE)) {
      platform_default_log("Encrypt page data failed: IV is zero for page_addr: %lu\n", page_addr);
      ret = -1;
      goto out;
   }


   // platform_default_log("Encrypt page data for addr: %lu, iv: %s, type: %d\n", page_addr, print_iv(iv), type);
   ret = aes_gcm_encrypt(plaintext_page, page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE, tag, tag_len, encrypted_page, type, 0);
   memcpy(encrypted_page + page_size - IV_SIZE, plaintext_page + page_size - IV_SIZE, IV_SIZE);

out:
   return ret;
}

// Decryption may be in place, and then the bytes it leaves as they are need no copy.
static inline void
copy_unless_in_place(char *dst, const char *src, size_t len)
{
   if (dst != src) {
      memcpy(dst, src, len);
   }
}

int decrypt_page_data(const char *encrypted_page,
                      int page_size,
                      uint64_t page_addr, 
                      page_type type,
                      char *plaintext_page,
                      char *tag,
                      int tag_len)
{
   int ret = 0;
   if (page_addr == 0 || page_addr == 4096) {
      // platform_default_log("We don't decrypt page_addr 0 or 4096, page_addr: %lu\n", page_addr);
      copy_unless_in_place(plaintext_page, encrypted_page, page_size);
      goto out;
   }

   if (type == PAGE_TYPE_INDEX) {
      // platform_default_log("We don't decrypt index page, page_addr: %lu, type: %d\n", page_addr, type);
      copy_unless_in_place(plaintext_page, encrypted_page, page_size);
      goto out;
   }

   if (type == PAGE_TYPE_MINI_UNKEYED_META) {
      // platform_default_log("We don't decrypt unkeyed mini allocator meta page, page_addr: %lu, type: %d\n", page_addr, type);
      copy_unless_in_place(plaintext_page, encrypted_page, page_size);
      goto out;
   }

   if (type == PAGE_TYPE_MINI_KEYED_META) {
      uint64 version = 0;
      memcpy(&version, encrypted_page + HASH_SIZE, sizeof(version));
      ret = aes_gcm_decrypt(
         encrypted_page + HASH_SIZE + sizeof(uint64),
         page_size - HASH_SIZE - sizeof(uint64) - IV_SIZE,
         encrypted_page + page_size - IV_SIZE,
         IV_SIZE,
         encrypted_page,
         HASH_SIZE,
         plaintext_page + HASH_SIZE + sizeof(uint64),
         PAGE_TYPE_MINI_KEYED_META,
         version
      );
      copy_unless_in_place(plaintext_page, encrypted_page, HASH_SIZE + sizeof(uint64));
      copy_unless_in_place(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);
      // sgx_printf("decrypt version %lu addr %lu\n", version, page_addr);

      goto out;
   }

   if (type == PAGE_TYPE_FILTER) {
      ret = aes_gcm_decrypt(
         encrypted_page + HASH_SIZE,
         page_size - HASH_SIZE - IV_SIZE,
         encrypted_page + page_size - IV_SIZE,
         IV_SIZE,
         encrypted_page,
         tag_len,
         plaintext_page + HASH_SIZE,
         PAGE_TYPE_FILTER,
         0
      );
      // copy the first HASH_SIZE bytes as is
      copy_unless_in_place(plaintext_page, encrypted_page, HASH_SIZE);
      copy_unless_in_place(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);

      goto out;
   }

   ret = aes_gcm_decrypt(encrypted_page, page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE, tag, tag_len, plaintext_page, type, 0);
   copy_unless_in_place(plaintext_page + page_size - IV_SIZE, encrypted_page + page_size - IV_SIZE, IV_SIZE);
out:
   return ret;
}
