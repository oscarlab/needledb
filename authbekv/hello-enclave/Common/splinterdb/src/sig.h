#ifndef __SIG__
#define __SIG__

#include "allocator.h"
#include "ref.h"

extern uint64 hash_compute_count;
extern uint64 hash_compute_branch_count;
extern uint64 hash_compute_log_count;
extern uint64 hash_compute_filter_count;
extern uint64 hash_compute_cow_btree_pack_count;
extern uint64 total_ns_compute_hash;

void init_hash_counters();
void print_hash_counters();
int trunk_hmac(char *data, int data_len, char *sig, int sig_len, enum page_type type);
void print_sig(char *data, int data_len, char *info);

// Page-level encryption/decryption helpers
int encrypt_page_data(const uint8_t *plaintext_page, 
                      int page_size,
                      uint64_t page_addr,  // Used for IV generation
                      const uint8_t *iv,
                      uint8_t *encrypted_page);

int decrypt_page_data(const uint8_t *encrypted_page,
                      int page_size, 
                      uint64_t page_addr,  // Used for IV generation
                      uint8_t *plaintext_page);

// Generate deterministic IV from page address
void generate_page_iv(uint64_t page_addr, uint8_t *iv);

// Extract authentication tag from encrypted page data
int extract_page_tag(const uint8_t *encrypted_page_with_tag,
                     int page_size,
                     uint8_t *tag);

// New function declarations for IV and full signature extraction
int extract_page_iv(const uint8_t *encrypted_page_with_tag, int page_size, uint8_t *iv);
int extract_page_signature(const uint8_t *encrypted_page_with_tag, int page_size, uint8_t *signature);

#endif
