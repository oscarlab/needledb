#include <openssl/hmac.h>
#include <openssl/evp.h>
#include <string.h>
#include <stdio.h>
#include "platform.h"

#include "ref.h"
#include "sig.h"

uint64 hash_compute_count;
uint64 hash_compute_branch_count;
uint64 hash_compute_log_count;
uint64 hash_compute_filter_count;
uint64 hash_compute_cow_btree_pack_count;
uint64 total_ns_compute_hash;

static unsigned char *key = (unsigned char*)"This is your secret";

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

//////////////////////////////////////////////////
//////////////////////////////////////////////////
//////////////////////////////////////////////////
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
}

// This build keeps no cipher contexts.
void sig_cleanup_thread_context(void) {}

int aes_gcm_encrypt(char *plaintext, int plaintext_len, char *iv, int iv_len, char *sig, int sig_len, char *ciphertext, page_type type, uint64 version)
{
  platform_assert(0);
  return 0;
}

int aes_gcm_decrypt(char *ciphertext, int ciphertext_len, char *iv, int iv_len, char *sig, int sig_len, char *plaintext, page_type type, uint64 version)
{
   platform_assert(0);
   return 0;
}

// Page-level encryption/decryption helpers
// This build never writes pages, so nothing changes for it.
bool page_stored_in_plaintext(uint64_t page_addr, page_type type) {return FALSE;}

int encrypt_page_data(const char *plaintext_page, 
                      int page_size,
                      uint64_t page_addr,  // Used for IV generation
                      page_type type,
                      char *encrypted_page,
                      char *tag,
                      int tag_len){return -1;}

int decrypt_page_data(const char *encrypted_page,
                      int page_size, 
                      uint64_t page_addr,  // Used for IV generation
                      page_type type,
                      char *plaintext_page,
                      char *tag,
                      int tag_len) {return -1;}

// Generate deterministic IV from page address
void generate_page_iv(uint64_t page_addr, uint8_t *iv) {return;}
bool is_zero_iv(const char *iv) {return TRUE;}

