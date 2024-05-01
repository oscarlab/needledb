#ifndef ENCLAVE_U_H__
#define ENCLAVE_U_H__

#include <stdint.h>
#include <wchar.h>
#include <stddef.h>
#include <string.h>
#include "sgx_edger8r.h" /* for sgx_status_t etc. */

#include "sgx_tseal.h"

#include <stdlib.h> /* for size_t */

#define SGX_CAST(type, item) ((type)(item))

#ifdef __cplusplus
extern "C" {
#endif

#ifndef OCALL_PRINT_DEFINED__
#define OCALL_PRINT_DEFINED__
void SGX_UBRIDGE(SGX_NOCONVENTION, ocall_print, (const char* str));
#endif
#ifndef OCALL_PLATFORM_GET_REAL_TIME_DEFINED__
#define OCALL_PLATFORM_GET_REAL_TIME_DEFINED__
void SGX_UBRIDGE(SGX_NOCONVENTION, ocall_platform_get_real_time, (unsigned long int* timestamp));
#endif
#ifndef OCALL_PRINT_HEX_DEFINED__
#define OCALL_PRINT_HEX_DEFINED__
void SGX_UBRIDGE(SGX_NOCONVENTION, ocall_print_hex, (const char* buf, int len));
#endif
#ifndef OCALL_OPEN_DEFINED__
#define OCALL_OPEN_DEFINED__
int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_open, (char* name, int len, int flags, unsigned int perms));
#endif
#ifndef OCALL_CLOSE_DEFINED__
#define OCALL_CLOSE_DEFINED__
int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_close, (int fd));
#endif
#ifndef OCALL_PREAD_DEFINED__
#define OCALL_PREAD_DEFINED__
unsigned long int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_pread, (char* buf, unsigned long int bytes, unsigned long int addr));
#endif
#ifndef OCALL_PWRITE_DEFINED__
#define OCALL_PWRITE_DEFINED__
unsigned long int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_pwrite, (char* buf, unsigned long int bytes, unsigned long int addr));
#endif
#ifndef OCALL_MALLOC_DEFINED__
#define OCALL_MALLOC_DEFINED__
unsigned long int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_malloc, (int bytes));
#endif
#ifndef OCALL_FREE_DEFINED__
#define OCALL_FREE_DEFINED__
void SGX_UBRIDGE(SGX_NOCONVENTION, ocall_free, (unsigned long int addr));
#endif
#ifndef OCALL_HOST_NANOS_DEFINED__
#define OCALL_HOST_NANOS_DEFINED__
unsigned long int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_host_nanos, (void));
#endif
#ifndef OCALL_IO_SETUP_DEFINED__
#define OCALL_IO_SETUP_DEFINED__
int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_io_setup, (unsigned long int* cc_ptr, unsigned long int* ioh_ptr, int* fd));
#endif
#ifndef OCALL_IO_DESTROY_DEFINED__
#define OCALL_IO_DESTROY_DEFINED__
int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_io_destroy, (void));
#endif
#ifndef OCALL_FS_READ_ASYNC_DEFINED__
#define OCALL_FS_READ_ASYNC_DEFINED__
int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_fs_read_async, (unsigned long int req_ptr, unsigned long int count, unsigned long int addr));
#endif
#ifndef OCALL_FS_WRITE_ASYNC_DEFINED__
#define OCALL_FS_WRITE_ASYNC_DEFINED__
int SGX_UBRIDGE(SGX_NOCONVENTION, ocall_fs_write_async, (unsigned long int req_ptr, unsigned long int count, unsigned long int addr));
#endif
#ifndef OCALL_LAIO_CLEANUP_DEFINED__
#define OCALL_LAIO_CLEANUP_DEFINED__
void SGX_UBRIDGE(SGX_NOCONVENTION, ocall_laio_cleanup, (unsigned long int count));
#endif
#ifndef OCALL_LAIO_CLEANUP_ALL_DEFINED__
#define OCALL_LAIO_CLEANUP_ALL_DEFINED__
void SGX_UBRIDGE(SGX_NOCONVENTION, ocall_laio_cleanup_all, (void));
#endif
#ifndef OCALL_SLEEP_DEFINED__
#define OCALL_SLEEP_DEFINED__
void SGX_UBRIDGE(SGX_NOCONVENTION, ocall_sleep, (int sec));
#endif
#ifndef SGX_OC_CPUIDEX_DEFINED__
#define SGX_OC_CPUIDEX_DEFINED__
void SGX_UBRIDGE(SGX_CDECL, sgx_oc_cpuidex, (int cpuinfo[4], int leaf, int subleaf));
#endif
#ifndef SGX_THREAD_WAIT_UNTRUSTED_EVENT_OCALL_DEFINED__
#define SGX_THREAD_WAIT_UNTRUSTED_EVENT_OCALL_DEFINED__
int SGX_UBRIDGE(SGX_CDECL, sgx_thread_wait_untrusted_event_ocall, (const void* self));
#endif
#ifndef SGX_THREAD_SET_UNTRUSTED_EVENT_OCALL_DEFINED__
#define SGX_THREAD_SET_UNTRUSTED_EVENT_OCALL_DEFINED__
int SGX_UBRIDGE(SGX_CDECL, sgx_thread_set_untrusted_event_ocall, (const void* waiter));
#endif
#ifndef SGX_THREAD_SETWAIT_UNTRUSTED_EVENTS_OCALL_DEFINED__
#define SGX_THREAD_SETWAIT_UNTRUSTED_EVENTS_OCALL_DEFINED__
int SGX_UBRIDGE(SGX_CDECL, sgx_thread_setwait_untrusted_events_ocall, (const void* waiter, const void* self));
#endif
#ifndef SGX_THREAD_SET_MULTIPLE_UNTRUSTED_EVENTS_OCALL_DEFINED__
#define SGX_THREAD_SET_MULTIPLE_UNTRUSTED_EVENTS_OCALL_DEFINED__
int SGX_UBRIDGE(SGX_CDECL, sgx_thread_set_multiple_untrusted_events_ocall, (const void** waiters, size_t total));
#endif
#ifndef PTHREAD_WAIT_TIMEOUT_OCALL_DEFINED__
#define PTHREAD_WAIT_TIMEOUT_OCALL_DEFINED__
int SGX_UBRIDGE(SGX_CDECL, pthread_wait_timeout_ocall, (unsigned long long waiter, unsigned long long timeout));
#endif
#ifndef PTHREAD_CREATE_OCALL_DEFINED__
#define PTHREAD_CREATE_OCALL_DEFINED__
int SGX_UBRIDGE(SGX_CDECL, pthread_create_ocall, (unsigned long long self));
#endif
#ifndef PTHREAD_WAKEUP_OCALL_DEFINED__
#define PTHREAD_WAKEUP_OCALL_DEFINED__
int SGX_UBRIDGE(SGX_CDECL, pthread_wakeup_ocall, (unsigned long long waiter));
#endif
#ifndef U_SGXSSL_FTIME_DEFINED__
#define U_SGXSSL_FTIME_DEFINED__
void SGX_UBRIDGE(SGX_NOCONVENTION, u_sgxssl_ftime, (void* timeptr, uint32_t timeb_len));
#endif

sgx_status_t ecall_laio_callback(sgx_enclave_id_t eid, int* retval, unsigned long int handle_arr, int num_pages, unsigned long int req_ptr, int page_size, int is_read);
sgx_status_t ecall_splinter_test(sgx_enclave_id_t eid, int* retval, int argc, const char** argv, void* timer_);
sgx_status_t dump_print(sgx_enclave_id_t eid);
sgx_status_t ecall_splinterdb_setup(sgx_enclave_id_t eid, int* retval, void* splinterdb_cfg_, void* spl_, int preloaded, void* timer_, void* untrusted_cc);
sgx_status_t ecall_splinterdb_teardown(sgx_enclave_id_t eid, int* retval);
sgx_status_t ecall_splinterdb_init(sgx_enclave_id_t eid, int* retval, unsigned long int* tid);
sgx_status_t ecall_splinterdb_close(sgx_enclave_id_t eid, int* retval, unsigned long int tid);
sgx_status_t ecall_splinterdb_read(sgx_enclave_id_t eid, int* retval, const char* data, int len, unsigned long int tid);
sgx_status_t ecall_splinterdb_scan(sgx_enclave_id_t eid, int* retval, const char* key, int size, int len, unsigned long int tid);
sgx_status_t ecall_splinterdb_update(sgx_enclave_id_t eid, int* retval, const char* key, int keylen, const char* val, int vallen, unsigned long int tid);
sgx_status_t ecall_splinterdb_insert(sgx_enclave_id_t eid, int* retval, const char* key, int keylen, const char* val, int vallen, unsigned long int tid);
sgx_status_t ecall_splinterdb_delete(sgx_enclave_id_t eid, int* retval, const char* key, int keylen, unsigned long int tid);
sgx_status_t seal(sgx_enclave_id_t eid, sgx_status_t* retval, uint8_t* plaintext, size_t plaintext_len, sgx_sealed_data_t* sealed_data, size_t sealed_size);
sgx_status_t unseal(sgx_enclave_id_t eid, sgx_status_t* retval, sgx_sealed_data_t* sealed_data, size_t sealed_size, uint8_t* plaintext, uint32_t plaintext_len);

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif
