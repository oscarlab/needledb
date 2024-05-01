#include <openssl/hmac.h>
#include <openssl/evp.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *key = (unsigned char*)"This is your secret";

#define HASH_SIZE 16

int hmac(char *data, int data_len, char *sig, int sig_len)
{
  unsigned char *ret;
  // TODO(yizheng.jiao): we are using sha256
  // the digest is 32 bytes.
  unsigned char hash[32];
  unsigned int hash_len;

  ret = HMAC(EVP_sha256(),
             key,
             strlen((char *)key),
             (unsigned char*)data,
             data_len,
             hash,
             &hash_len);
  (void)ret;
  // HASH_SIZE is 16 bytes, what is why
  // we need to do the copy
  memcpy(sig, hash, HASH_SIZE);
  return 0;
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
   char buf[36] = {0};
   hexStr(data, data_len, buf);
}

//////////////////////////////////////////////////
//////////////////////////////////////////////////
//////////////////////////////////////////////////
const char secret_key[10] = {'b', 'e', 't', 'r', 'e', 'e', 'g', 'o', 'o', 'd'};

static uint8_t aes_key[16] = {
    '0', '1', '2', '3',
    '4', '5', '6', '7',
    '8', '9', 'a', 'b',
    'c', 'd', 'e', 'f'
};

static uint8_t aes_iv[12] = {
    'h', 'e', 'l', 'l',
    'o', 'w', 'o', 'r',
    'l', 'd', '0', '1'
};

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

void init_hash_counters() {
}

void print_hash_counters() {
}


int trunk_hmac(char *data, int data_len, char *sig, int sig_len, int type) {
  int ret = ghash(data, data_len, sig, sig_len);
  return ret;
}

void hash_bench() {
   int i;
   char buf[4096];
   for (i = 0; i < 3000000; i++) {
      char sig[16];
      int ret = ghash(buf, 4096, sig, 16);
   }
}


