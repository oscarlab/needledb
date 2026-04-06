#ifndef _SIG_H_
#define _SIG_H_

#include "allocator.h"

extern const char secret_key[10];

#define QE_AES_KEY_SIZE         16
#define QE_AES_IV_SIZE          12
#define SGX_AESGCM_MAC_SIZE     16

#define KEYLEN 8
#define VALLEN 100

struct authbekv_btree_leaf {
   char data[4096];
};

extern uint64_t hash_compute_count;
extern uint64_t total_ns_compute_hash;

void init_hash_counters();
void print_hash_counters();
int aes_gcm_encrypt(const char *plaintext, int plaintext_len, const char *iv, int iv_len, char *sig, int sig_len, char *ciphertext, page_type type, uint64 version);
int aes_gcm_decrypt(const char *ciphertext, int ciphertext_len, const char *iv, int iv_len, char *sig, int sig_len, char *plaintext, page_type type, uint64 version);
void print_sig(char *data, int data_len, char *info);
void encryption_bench();
void hash_bench();
void opaque_ghash_4kib(const unsigned char *plaintext, int plaintext_len, const unsigned char *iv, int iv_len, char *sig, unsigned char *ciphertext, unsigned long long version);
void opaque_ghash_4kib_decrypt(const unsigned char*ciphertext, int ciphertext_len, const unsigned char *iv, int iv_len, char *sig, unsigned char *plaintext, unsigned long long version);

// Compute authentication tag for page data without producing ciphertext
static inline int
compute_page_auth_tag(char      *data,
                      int        data_len,
                      char      *iv,
                      int        iv_len,
                      char      *tag,
                      int        tag_len,
                      page_type  type,
                      uint64     version)
{
   return aes_gcm_encrypt(
      data, data_len, iv, iv_len, tag, tag_len, NULL, type, version);
}

// Page-level encryption/decryption helpers
int encrypt_page_data(const char *plaintext_page, 
                      int page_size,
                      uint64_t page_addr,  // Used for IV generation
                      page_type type,
                      char *encrypted_page,
                      char *tag,
                      int tag_len);

int decrypt_page_data(const char *encrypted_page,
                      int page_size, 
                      uint64_t page_addr,  // Used for IV generation
                      page_type type,
                      char *plaintext_page,
                      char *tag,
                      int tag_len);

// Generate deterministic IV from page address
void generate_page_iv(uint64_t page_addr, char *iv);
bool is_zero_iv(const char *iv);
#endif //_SIG_H_
