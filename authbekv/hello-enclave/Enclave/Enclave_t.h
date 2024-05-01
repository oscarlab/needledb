#ifndef ENCLAVE_T_H__
#define ENCLAVE_T_H__

#include <stdint.h>
#include <wchar.h>
#include <stddef.h>
#include "sgx_edger8r.h" /* for sgx_ocall etc. */

#include "sgx_tseal.h"

#include <stdlib.h> /* for size_t */

#define SGX_CAST(type, item) ((type)(item))

#ifdef __cplusplus
extern "C" {
#endif

int ecall_laio_callback(unsigned long int handle_arr, int num_pages, unsigned long int req_ptr, int page_size, int is_read);
int ecall_splinter_test(int argc, const char** argv, void* timer_);
void dump_print(void);
int ecall_splinterdb_setup(void* splinterdb_cfg_, void* spl_, int preloaded, void* timer_, void* untrusted_cc);
int ecall_splinterdb_teardown(void);
int ecall_splinterdb_init(unsigned long int* tid);
int ecall_splinterdb_close(unsigned long int tid);
int ecall_splinterdb_read(const char* data, int len, unsigned long int tid);
int ecall_splinterdb_scan(const char* key, int size, int len, unsigned long int tid);
int ecall_splinterdb_update(const char* key, int keylen, const char* val, int vallen, unsigned long int tid);
int ecall_splinterdb_insert(const char* key, int keylen, const char* val, int vallen, unsigned long int tid);
int ecall_splinterdb_delete(const char* key, int keylen, unsigned long int tid);
sgx_status_t seal(uint8_t* plaintext, size_t plaintext_len, sgx_sealed_data_t* sealed_data, size_t sealed_size);
sgx_status_t unseal(sgx_sealed_data_t* sealed_data, size_t sealed_size, uint8_t* plaintext, uint32_t plaintext_len);

sgx_status_t SGX_CDECL ocall_print(const char* str);
sgx_status_t SGX_CDECL ocall_platform_get_real_time(unsigned long int* timestamp);
sgx_status_t SGX_CDECL ocall_print_hex(const char* buf, int len);
sgx_status_t SGX_CDECL ocall_open(int* retval, char* name, int len, int flags, unsigned int perms);
sgx_status_t SGX_CDECL ocall_close(int* retval, int fd);
sgx_status_t SGX_CDECL ocall_pread(unsigned long int* retval, char* buf, unsigned long int bytes, unsigned long int addr);
sgx_status_t SGX_CDECL ocall_pwrite(unsigned long int* retval, char* buf, unsigned long int bytes, unsigned long int addr);
sgx_status_t SGX_CDECL ocall_malloc(unsigned long int* retval, int bytes);
sgx_status_t SGX_CDECL ocall_free(unsigned long int addr);
sgx_status_t SGX_CDECL ocall_host_nanos(unsigned long int* retval);
sgx_status_t SGX_CDECL ocall_io_setup(int* retval, unsigned long int* cc_ptr, unsigned long int* ioh_ptr, int* fd);
sgx_status_t SGX_CDECL ocall_io_destroy(int* retval);
sgx_status_t SGX_CDECL ocall_fs_read_async(int* retval, unsigned long int req_ptr, unsigned long int count, unsigned long int addr);
sgx_status_t SGX_CDECL ocall_fs_write_async(int* retval, unsigned long int req_ptr, unsigned long int count, unsigned long int addr);
sgx_status_t SGX_CDECL ocall_laio_cleanup(unsigned long int count);
sgx_status_t SGX_CDECL ocall_laio_cleanup_all(void);
sgx_status_t SGX_CDECL ocall_sleep(int sec);
sgx_status_t SGX_CDECL sgx_oc_cpuidex(int cpuinfo[4], int leaf, int subleaf);
sgx_status_t SGX_CDECL sgx_thread_wait_untrusted_event_ocall(int* retval, const void* self);
sgx_status_t SGX_CDECL sgx_thread_set_untrusted_event_ocall(int* retval, const void* waiter);
sgx_status_t SGX_CDECL sgx_thread_setwait_untrusted_events_ocall(int* retval, const void* waiter, const void* self);
sgx_status_t SGX_CDECL sgx_thread_set_multiple_untrusted_events_ocall(int* retval, const void** waiters, size_t total);
sgx_status_t SGX_CDECL pthread_wait_timeout_ocall(int* retval, unsigned long long waiter, unsigned long long timeout);
sgx_status_t SGX_CDECL pthread_create_ocall(int* retval, unsigned long long self);
sgx_status_t SGX_CDECL pthread_wakeup_ocall(int* retval, unsigned long long waiter);
sgx_status_t SGX_CDECL u_sgxssl_ftime(void* timeptr, uint32_t timeb_len);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif
