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
int trunk_hmac(char *data, int data_len, char *sig, int sig_len, enum page_type type);
void print_sig(char *data, int data_len, char *info);
void hash_bench();
void opaque_ghash_4kib(const unsigned char*data, int data_len, char *sig);

int symmetric_encrypt_aes_gcm128(const uint8_t *plaintext,
                                   int plaintext_len,
                                   const uint8_t *iv,
                                   int iv_len,
                                   uint8_t *ciphertext,
                                   int *ciphertext_len,
                                   uint8_t *tag,
                                   int tag_len);
int symmetric_decrypt_aes_gcm128(const uint8_t *ciphertext,
                                   int ciphertext_len,
                                   const uint8_t *iv,
                                   int iv_len,
                                   const uint8_t *tag,
                                   int tag_len,
                                   uint8_t *plaintext,
                                   int *plaintext_len);


#endif //_SIG_H_
