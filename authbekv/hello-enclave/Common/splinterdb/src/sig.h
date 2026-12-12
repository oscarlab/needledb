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
void print_sig(char *data, int data_len, char *info);

// Free the calling thread's cached AES-GCM contexts.
void sig_cleanup_thread_context(void);

// Compute authentication tag for page data without producing ciphertext.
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
   platform_assert(0);
   return 0;
}

// Page-level encryption/decryption helpers
// True for pages that encrypt_page_data() stores without encrypting.
bool page_stored_in_plaintext(uint64_t page_addr, page_type type);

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
void generate_page_iv(uint64_t page_addr, uint8_t *iv);
bool is_zero_iv(const char *iv);
// Extract authentication tag from encrypted page data
int extract_page_tag(const uint8_t *encrypted_page_with_tag,
                     int page_size,
                     uint8_t *tag);

#endif
