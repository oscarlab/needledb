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
void print_sig(char *data, int data_len, char *info);
void encryption_bench();
void hash_bench();

// Free the calling thread's cached AES-GCM contexts.
void sig_cleanup_thread_context(void);

// Compute authentication tag for page data without producing ciphertext
int compute_page_auth_tag(char      *data,
                          int        data_len,
                          char      *iv,
                          int        iv_len,
                          char      *tag,
                          int        tag_len,
                          page_type  type,
                          uint64     version);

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
// Create this thread's AES-GCM context and fault in the AES code before
// timed work starts.
int sig_warmup_thread_context(void);

#endif //_SIG_H_
