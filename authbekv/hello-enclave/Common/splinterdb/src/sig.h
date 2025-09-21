#ifndef __SIG__
#define __SIG__

#include "allocator.h"

extern uint64 hash_compute_count;
extern uint64 hash_compute_branch_count;
extern uint64 hash_compute_log_count;
extern uint64 hash_compute_filter_count;
extern uint64 hash_compute_cow_btree_pack_count;
extern uint64 total_ns_compute_hash;

void init_hash_counters();
void print_hash_counters();
int aes_gcm_encrypt(char *plaintext, int plaintext_len, char *iv, int iv_len, char *sig, int sig_len, char *ciphertext, page_type type, uint64 version);
int aes_gcm_decrypt(char *ciphertext, int ciphertext_len, char *iv, int iv_len, char *sig, int sig_len, char *plaintext, page_type type, uint64 version);
void print_sig(char *data, int data_len, char *info);

// Page-level encryption/decryption helpers
int encrypt_page_data(const char *plaintext_page, 
                      int page_size,
                      uint64_t page_addr,  // Used for IV generation
                      const char *iv,
                      page_type type,
                      char *encrypted_page,
                      char *tag,
                      int tag_len);

int decrypt_page_data(const char *encrypted_page,
                      int page_size, 
                      uint64_t page_addr,  // Used for IV generation
                      page_type type,
                      const char* iv,
                      char *plaintext_page,
                      char *tag,
                      int tag_len);

// Generate deterministic IV from page address
void generate_page_iv(uint64_t page_addr, uint8_t *iv);
bool is_zero_iv(const uint8_t *iv);
// Extract authentication tag from encrypted page data
int extract_page_tag(const uint8_t *encrypted_page_with_tag,
                     int page_size,
                     uint8_t *tag);

#endif
