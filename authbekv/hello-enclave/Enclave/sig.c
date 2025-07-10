#include "sgx_tcrypto.h"
#include "openssl/hmac.h"
#include "openssl/evp.h"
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
    EVP_CIPHER_CTX *ctx;
    int len = 0;
    int ret = 0;

    // Create and initialise the context
    if (!(ctx = EVP_CIPHER_CTX_new())) {
        return -1;
    }

    // Initialise the encryption operation using AES-128-GCM.
    if (1 != EVP_EncryptInit_ex(ctx, EVP_aes_128_gcm(), NULL, NULL, NULL)) {
        ret = -1;
        goto out;
    }

    // Set IV length. GCM recommends 12 bytes.
    if (1 != EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, iv_len, NULL)) {
        ret = -1;
        goto out;
    }

    // Initialise key and IV
    if (1 != EVP_EncryptInit_ex(ctx, NULL, NULL, aes_key, iv)) {
        ret = -1;
        goto out;
    }

    // Encrypt plaintext
    if (1 != EVP_EncryptUpdate(ctx, ciphertext, &len, plaintext, plaintext_len)) {
        ret = -1;
        goto out;
    }
    *ciphertext_len = len;

    // Finalise the encryption.
    if (1 != EVP_EncryptFinal_ex(ctx, ciphertext + len, &len)) {
        ret = -1;
        goto out;
    }
    *ciphertext_len += len;

    // Get the authentication tag
    if (1 != EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, tag_len, tag)) {
        ret = -1;
        goto out;
    }

out:
    EVP_CIPHER_CTX_free(ctx);
    return ret;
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
    EVP_CIPHER_CTX *ctx;
    int len;
    int ret = 0;

    // Create and initialise the context
    if(!(ctx = EVP_CIPHER_CTX_new())) return -1;

    // Initialise the decryption operation.
    if(1 != EVP_DecryptInit_ex(ctx, EVP_aes_128_gcm(), NULL, NULL, NULL)) {
        ret = -1;
        goto out;
    }

    // Set IV length.
    if(1 != EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, iv_len, NULL)) {
        ret = -1;
        goto out;
    }

    // Initialise key and IV
    if(1 != EVP_DecryptInit_ex(ctx, NULL, NULL, aes_key, iv)) {
        ret = -1;
        goto out;
    }

    // Decrypt ciphertext
    if(1 != EVP_DecryptUpdate(ctx, plaintext, &len, ciphertext, ciphertext_len)) {
        ret = -1;
        goto out;
    }
    *plaintext_len = len;

    // Set expected tag value.
    if(1 != EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, tag_len, (void*)tag)) {
        ret = -1;
        goto out;
    }

    // Finalise the decryption. A successful finalisation operation will
    // return 1, anything else is a failure - the plaintext is not
    // authenticated and should be discarded.
    if(EVP_DecryptFinal_ex(ctx, plaintext + len, &len) <= 0) {
        ret = -1;
        goto out;
    }
    *plaintext_len += len;

out:
    EVP_CIPHER_CTX_free(ctx);
    return ret;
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
  opaque_ghash_4kib(data, data_len, sig);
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
   int i;
   char buf[4096];
   for (i = 0; i < 3000000; i++) {
      char sig[16];
      int ret = trunk_hmac(buf, 4096, sig, 16, PAGE_TYPE_LOG);
   }
}
