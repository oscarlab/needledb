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

const char secret_key[10] = {'b', 'e', 't', 'r', 'e', 'e', 'g', 'o', 'o', 'd'};

static uint8_t aes_key[QE_AES_KEY_SIZE] = {
    '0', '1', '2', '3',
    '4', '5', '6', '7',
    '8', '9', 'a', 'b',
    'c', 'd', 'e', 'f'
};

static uint8_t aes_iv[QE_AES_IV_SIZE] = {
    'h', 'e', 'l', 'l',
    'o', 'w', 'o', 'r',
    'l', 'd', '0', '1'
};

sgx_status_t sign_kv_aes_gcm128(
    const char *kv_addr,
    int kv_size,
    const char *next_key,
    int next_keylen,
    uint8_t *sig,
    int sig_size,
    uint8_t *p_aad)
{
    sgx_status_t se_ret = SGX_SUCCESS;
    sgx_aes_state_handle_t aes_gcm_state = NULL;

    sgx_key_128bit_t key;
    memcpy(&key, aes_key, sizeof(key));

    if (SGX_AESGCM_MAC_SIZE != sig_size) {
        platform_default_log("sig size (%d) is invalid\n", sig_size);
        return SGX_ERROR_UNEXPECTED;
    }
    //memset(sig, sig_size, 0);

    if (!p_aad) {
        platform_default_log("add buf is NULL\n");
        return SGX_ERROR_UNEXPECTED;
    }
    memcpy(p_aad, kv_addr, kv_size);
    memcpy(p_aad + kv_size, next_key, next_keylen);

    sgx_aes_gcm_128bit_tag_t tag;

    se_ret = sgx_rijndael128GCM_encrypt(
         &key,
         NULL,
         0,
         NULL,
         &aes_iv[0],
         QE_AES_IV_SIZE,
         p_aad,
         kv_size + next_keylen,
         &tag
    );

    if(SGX_SUCCESS != se_ret) {
        platform_default_log("sgx_rijndael128GCM_encrypt failed\n");
        return se_ret;
    }
    memcpy(sig, &tag, sizeof(tag));

    return se_ret;
}

// data, key, iv, aad : Input
// tags : Output
int ghash(char *data, int data_len, char *sig, int sig_len) {
  EVP_CIPHER_CTX *ctx;
  int outlen;

  ctx = EVP_CIPHER_CTX_new();
  EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL);
  //IV : 12 bytes (96bits)
  EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, 12, NULL);
  EVP_EncryptInit_ex(ctx, NULL, NULL, aes_key, aes_iv);
  //AAD : 16 bytes (128bits)
  EVP_EncryptUpdate(ctx, NULL, &outlen, (const unsigned char*)data, data_len);
  EVP_EncryptFinal_ex(ctx, NULL, &outlen);
  //tags : 16 bytes (128bits)
  EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, sig);
  EVP_CIPHER_CTX_free(ctx);
  return 0;
}

int symmetric_encrypt_aes_gcm128(const uint8_t *plaintext,
                                   int plaintext_len,
                                   const uint8_t *iv,
                                   int iv_len,
                                   uint8_t *ciphertext,
                                   int *ciphertext_len,
                                   uint8_t *tag,
                                   int tag_len)
{
   sgx_status_t se_ret = SGX_SUCCESS;
   sgx_key_128bit_t key;
   memcpy(&key, aes_key, sizeof(key));

   if (tag_len != SGX_AESGCM_MAC_SIZE) {
      return -1;
   }

   // se_ret = sgx_rijndael128GCM_encrypt(
   //    &key,
   //    plaintext,
   //    plaintext_len,
   //    ciphertext,
   //    (uint8_t*)iv,
   //    iv_len,
   //    NULL,
   //    0,
   //    (sgx_aes_gcm_128bit_tag_t *)tag
   // );
   uint8_t counter[16];
   memset(counter, 0, 16);
   
   if (iv_len == 12) {
       // Common case: 12-byte IV + 4-byte counter (starting at 1)
       memcpy(counter, iv, 12);
       counter[15] = 1;  // Initialize counter to 1
   } else if (iv_len == 16) {
       // Use IV directly as counter block
       memcpy(counter, iv, 16);
   } else {
       return -1;  // Unsupported IV length
   }
   se_ret = sgx_aes_ctr_encrypt(
       &key,
       plaintext,
       plaintext_len,
       counter,        // 16-byte counter block
       32,            // Increment lower 32 bits (or 128 for full counter)
       ciphertext
   );


   if (SGX_SUCCESS != se_ret) {
      return -1;
   }
   *ciphertext_len = plaintext_len;

   return 0;
}

int symmetric_decrypt_aes_gcm128(const uint8_t *ciphertext,
                                   int ciphertext_len,
                                   const uint8_t *iv,
                                   int iv_len,
                                   const uint8_t *tag,
                                   int tag_len,
                                   uint8_t *plaintext,
                                   int *plaintext_len)
{
   sgx_status_t se_ret = SGX_SUCCESS;
   sgx_key_128bit_t key;
   memcpy(&key, aes_key, sizeof(key));

   // Construct same 16-byte counter block from IV
   uint8_t counter[16];
   memset(counter, 0, 16);
   
   if (iv_len == 12) {
      // Common case: 12-byte IV + 4-byte counter (starting at 1)
      memcpy(counter, iv, 12);
      counter[15] = 1;  // Initialize counter to 1
   } else if (iv_len == 16) {
      // Use IV directly as counter block
      memcpy(counter, iv, 16);
   } else {
      return -1;  // Unsupported IV length
   }

   se_ret = sgx_aes_ctr_decrypt(
      &key,
      ciphertext,
      ciphertext_len,
      counter,        // Same 16-byte counter block
      32,            // Increment lower 32 bits (or 128 for full counter)
      plaintext
   );

   if (SGX_SUCCESS != se_ret) {
      return -1;
   }
   *plaintext_len = ciphertext_len;

   return 0;
}

////////////////////////////////////////////////////////////////////
//static unsigned char *key = (unsigned char*)"This is your secret";
int old_ghash(char *data, int data_len, char *sig, int sig_len)
{
   sgx_status_t se_ret = SGX_SUCCESS;

   sgx_key_128bit_t key;
   memcpy(&key, aes_key, sizeof(key));

   sgx_aes_gcm_128bit_tag_t tag;
   se_ret = sgx_rijndael128GCM_encrypt(
            &key,
            NULL,
            0,
            NULL,
            &aes_iv[0],
            QE_AES_IV_SIZE,
            data,
            data_len,
            &tag);

  if(SGX_SUCCESS != se_ret) {
     platform_default_log("sgx_rijndael128GCM_encrypt failed\n");
     platform_assert(0);
  }
  memcpy(sig, &tag, sizeof(tag));
  return 0;
}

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

int trunk_hmac_aad_version(char *data, int data_len, char *sig, int sig_len, page_type type, uint64 version)
{
  hash_compute_count += 1;
  platform_assert(type == PAGE_TYPE_MINI_KEYED_META); // only used for mini branch now
  platform_assert(data_len <= 4096);
  platform_assert(sig_len == 16);
  opaque_ghash_4kib(data, data_len, sig, version);
  return 0;
}

int trunk_hmac(char *data, int data_len, char *sig, int sig_len, page_type type)
{
  hash_compute_count += 1;
  if (type == PAGE_TYPE_BRANCH) {
     hash_compute_branch_count += 1;
  } else if (type == PAGE_TYPE_LOG) {
     hash_compute_log_count += 1;
  } else if (type == PAGE_TYPE_FILTER) {
     hash_compute_filter_count += 1;
  } else {
     platform_assert(type != PAGE_TYPE_MEMTABLE);
     hash_compute_cow_btree_pack_count += 1;
  }
#if 1
  //int ret = ghash(data, data_len, sig, sig_len);
  //return ret;
  platform_assert(data_len <= 4096);
  platform_assert(sig_len == 16);
  opaque_ghash_4kib(data, data_len, sig, 0);
  return 0;
#else
  char buf[16] ={1};
  memcpy(sig, buf, 16);
  return 0;
#endif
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
      opaque_ghash_4kib(data, 4096, sig, 0);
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
   platform_buffer_create(page_size + ENCRYPTION_META_SIZE, g_hh, g_hid);

   uint8_t *encrypted_buffer = TYPED_MALLOC_MANUAL(g_hid, encrypted_buffer, page_size * 3 + ENCRYPTION_META_SIZE);

   uint8_t *plaintext = encrypted_buffer;
   uint8_t *encrypted = encrypted_buffer + page_size;
   uint8_t *decrypted = encrypted_buffer + 2 * page_size + ENCRYPTION_META_SIZE;
   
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
      int ret = encrypt_page_data(plaintext, page_size, test_addr + i * page_size, iv, test_type, encrypted);
      if (ret != 0) {
         platform_default_log("Encryption failed at iteration %d\n", i);
         return;
      }
   }
   uint64_t encrypt_end = platform_get_timestamp();
   
   // Benchmark decryption  
   uint64_t decrypt_start = platform_get_timestamp();
   for (int i = 0; i < iterations; i++) {
      int ret = decrypt_page_data(encrypted, page_size, test_addr, test_type, iv, decrypted);
      if (ret != 0) {
         platform_default_log("Decryption failed at iteration %d\n", i);
         return;
      }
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
                      const char *iv, 
                      page_type type,
                      char *encrypted_page)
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

   if (type == PAGE_TYPE_FILTER || type == PAGE_TYPE_MINI_KEYED_META) {
      // for filter page, we only encrypt the data starting from offset ENCRYPTION_META_SIZE
      const char* encrypt_iv = plaintext_page + HASH_SIZE;
      if (is_zero_iv(encrypt_iv)) {
         if (is_zero_iv((const uint8_t*)iv)) {
            platform_default_log("Encrypt filter/mini branch page failed: plaintext is zero for page_addr: %lu type %d\n", page_addr, type);
            return -1;
         }
         encrypt_iv = iv;
      }
      // platform_default_log("Encrypt filter page, page_addr: %lu, iv: %s, type: %d\n", page_addr, print_iv(encrypt_iv), type);
      int cypher_text_len;
      sgx_status_t status = symmetric_encrypt_aes_gcm128(
          (const uint8_t*)plaintext_page + ENCRYPTION_META_SIZE,
          page_size - ENCRYPTION_META_SIZE,
          (const uint8_t*)encrypt_iv,
          IV_SIZE,
          (uint8_t*)encrypted_page + ENCRYPTION_META_SIZE,
          &cypher_text_len,
          NULL,
          HASH_SIZE
      );
      // copy the first ENCRYPTION_META_SIZE bytes as is
      memcpy(encrypted_page, plaintext_page, ENCRYPTION_META_SIZE);
      if (status != SGX_SUCCESS) {
         platform_default_log("Encrypt filter page failed for page_addr: %lu\n", page_addr);
         return -1;
      }
      return 0;
   }

   if (is_zero_iv((const uint8_t*)iv)) {
      platform_default_log("Encrypt page data failed: IV is zero for page_addr: %lu\n", page_addr);
      return -1;
   }

   // platform_default_log("Encrypt page data for addr: %lu, iv: %s, type: %d\n", page_addr, print_iv(iv), type);
    sgx_status_t status;
    int ciphertext_len;
    // Encrypt the page data using SGX crypto
    status = symmetric_encrypt_aes_gcm128(
        plaintext_page,
        page_size,
        iv,
        IV_SIZE,
        encrypted_page,
        &ciphertext_len,
        NULL,
        HASH_SIZE
    );
    
    if (status != SGX_SUCCESS) {
        return -1;
    }
    
    return 0;
}

int decrypt_page_data(const char *encrypted_page,
                      int page_size,
                      uint64_t page_addr, 
                      page_type type,
                      const char* iv,
                      char *plaintext_page)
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

   if (type == PAGE_TYPE_FILTER || type == PAGE_TYPE_MINI_KEYED_META) {
      char *decrypt_iv = encrypted_page + HASH_SIZE;
      // for filter page, we only decrypt the data starting from offset ENCRYPTION_META_SIZE
      if (is_zero_iv(decrypt_iv)) {
         if (is_zero_iv((const uint8_t*)iv)) {
            platform_default_log("Decrypt filter/mini branch page failed: encrypted data is zero for page_addr: %lu type %d\n", page_addr, type);
            return -1;
         }
         decrypt_iv = iv;
      }
      
      // platform_default_log("Decrypt filter page, page_addr: %lu, iv: %s, type: %d\n", page_addr, print_iv(decrypt_iv), type);
      int plaintext_len;
      sgx_status_t status = symmetric_decrypt_aes_gcm128(
          (const uint8_t*)encrypted_page + ENCRYPTION_META_SIZE,
          page_size - ENCRYPTION_META_SIZE,
          (const uint8_t*)decrypt_iv,
          IV_SIZE,
          NULL,
          HASH_SIZE,
          (uint8_t*)plaintext_page + ENCRYPTION_META_SIZE,
          &plaintext_len
      );
      // copy the first ENCRYPTION_META_SIZE bytes as is
      memcpy(plaintext_page, encrypted_page, ENCRYPTION_META_SIZE);
      if (status != SGX_SUCCESS) {
         platform_default_log("Decrypt filter page failed for page_addr: %lu\n", page_addr);
         return -1;
      }
      return 0;
   }

   // platform_default_log("Decrypt page data for addr: %lu, iv: %s, type: %d\n", page_addr, print_iv(iv), type);
    sgx_status_t status;
    int plaintext_len;
    
    // Extract tag and IV from the encrypted page
    //  memcpy(tag, encrypted_page + page_size, HASH_SIZE);
    //  we return -1 if iv is zero
    if (is_zero_iv((const uint8_t*)iv)) {
        platform_default_log("Decrypt page data failed: IV is zero for page_addr: %lu\n", page_addr);
        return -1;
    }
    // Decrypt the page data using SGX crypto
    status = symmetric_decrypt_aes_gcm128(
        encrypted_page,
        page_size,
        (const uint8_t*)iv,
        IV_SIZE,
        NULL,
        HASH_SIZE,
        plaintext_page,
        &plaintext_len
    );
    
    if (status != SGX_SUCCESS) {
        return -1;
    }
    
    return 0;
}
