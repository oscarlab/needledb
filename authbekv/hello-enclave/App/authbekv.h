#include "Enclave_u.h"
#include "sgx_urts.h"

int authbekv_setup(void* splinterdb_cfg_, void* spl_, bool preloaded);

int authbekv_teardown();

int authbekv_init();

int authbekv_close();

int authbekv_read(const char *data, int len);

int authbekv_scan(const char *key, int size, int len);

int authbekv_update(const char *key, int keylen, const char *val, int vallen);

int authbekv_insert(const char *key, int keylen, const char *val, int vallen);

int authbekv_delete(const char *key, int keylen);


