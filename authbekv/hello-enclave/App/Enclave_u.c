#include "Enclave_u.h"
#include <errno.h>

typedef struct ms_ecall_laio_callback_t {
	int ms_retval;
	unsigned long int ms_handle_arr;
	int ms_num_pages;
	unsigned long int ms_req_ptr;
	int ms_page_size;
	int ms_is_read;
} ms_ecall_laio_callback_t;

typedef struct ms_ecall_splinter_test_t {
	int ms_retval;
	int ms_argc;
	const char** ms_argv;
	void* ms_timer_;
} ms_ecall_splinter_test_t;

typedef struct ms_ecall_splinterdb_setup_t {
	int ms_retval;
	void* ms_splinterdb_cfg_;
	void* ms_spl_;
	int ms_preloaded;
	void* ms_timer_;
	void* ms_untrusted_cc;
} ms_ecall_splinterdb_setup_t;

typedef struct ms_ecall_splinterdb_teardown_t {
	int ms_retval;
} ms_ecall_splinterdb_teardown_t;

typedef struct ms_ecall_splinterdb_init_t {
	int ms_retval;
	unsigned long int* ms_tid;
} ms_ecall_splinterdb_init_t;

typedef struct ms_ecall_splinterdb_close_t {
	int ms_retval;
	unsigned long int ms_tid;
} ms_ecall_splinterdb_close_t;

typedef struct ms_ecall_splinterdb_read_t {
	int ms_retval;
	const char* ms_data;
	int ms_len;
	unsigned long int ms_tid;
} ms_ecall_splinterdb_read_t;

typedef struct ms_ecall_splinterdb_scan_t {
	int ms_retval;
	const char* ms_key;
	int ms_size;
	int ms_len;
	unsigned long int ms_tid;
} ms_ecall_splinterdb_scan_t;

typedef struct ms_ecall_splinterdb_update_t {
	int ms_retval;
	const char* ms_key;
	int ms_keylen;
	const char* ms_val;
	int ms_vallen;
	unsigned long int ms_tid;
} ms_ecall_splinterdb_update_t;

typedef struct ms_ecall_splinterdb_insert_t {
	int ms_retval;
	const char* ms_key;
	int ms_keylen;
	const char* ms_val;
	int ms_vallen;
	unsigned long int ms_tid;
} ms_ecall_splinterdb_insert_t;

typedef struct ms_ecall_splinterdb_delete_t {
	int ms_retval;
	const char* ms_key;
	int ms_keylen;
	unsigned long int ms_tid;
} ms_ecall_splinterdb_delete_t;

typedef struct ms_seal_t {
	sgx_status_t ms_retval;
	uint8_t* ms_plaintext;
	size_t ms_plaintext_len;
	sgx_sealed_data_t* ms_sealed_data;
	size_t ms_sealed_size;
} ms_seal_t;

typedef struct ms_unseal_t {
	sgx_status_t ms_retval;
	sgx_sealed_data_t* ms_sealed_data;
	size_t ms_sealed_size;
	uint8_t* ms_plaintext;
	uint32_t ms_plaintext_len;
} ms_unseal_t;

typedef struct ms_ocall_print_t {
	const char* ms_str;
} ms_ocall_print_t;

typedef struct ms_ocall_platform_get_real_time_t {
	unsigned long int* ms_timestamp;
} ms_ocall_platform_get_real_time_t;

typedef struct ms_ocall_print_hex_t {
	const char* ms_buf;
	int ms_len;
} ms_ocall_print_hex_t;

typedef struct ms_ocall_open_t {
	int ms_retval;
	char* ms_name;
	int ms_len;
	int ms_flags;
	unsigned int ms_perms;
} ms_ocall_open_t;

typedef struct ms_ocall_close_t {
	int ms_retval;
	int ms_fd;
} ms_ocall_close_t;

typedef struct ms_ocall_pread_t {
	unsigned long int ms_retval;
	char* ms_buf;
	unsigned long int ms_bytes;
	unsigned long int ms_addr;
} ms_ocall_pread_t;

typedef struct ms_ocall_pwrite_t {
	unsigned long int ms_retval;
	char* ms_buf;
	unsigned long int ms_bytes;
	unsigned long int ms_addr;
} ms_ocall_pwrite_t;

typedef struct ms_ocall_malloc_t {
	unsigned long int ms_retval;
	int ms_bytes;
} ms_ocall_malloc_t;

typedef struct ms_ocall_free_t {
	unsigned long int ms_addr;
} ms_ocall_free_t;

typedef struct ms_ocall_host_nanos_t {
	unsigned long int ms_retval;
} ms_ocall_host_nanos_t;

typedef struct ms_ocall_io_setup_t {
	int ms_retval;
	unsigned long int* ms_cc_ptr;
	unsigned long int* ms_ioh_ptr;
	int* ms_fd;
} ms_ocall_io_setup_t;

typedef struct ms_ocall_io_destroy_t {
	int ms_retval;
} ms_ocall_io_destroy_t;

typedef struct ms_ocall_fs_read_async_t {
	int ms_retval;
	unsigned long int ms_req_ptr;
	unsigned long int ms_count;
	unsigned long int ms_addr;
} ms_ocall_fs_read_async_t;

typedef struct ms_ocall_fs_write_async_t {
	int ms_retval;
	unsigned long int ms_req_ptr;
	unsigned long int ms_count;
	unsigned long int ms_addr;
} ms_ocall_fs_write_async_t;

typedef struct ms_ocall_laio_cleanup_t {
	unsigned long int ms_count;
} ms_ocall_laio_cleanup_t;

typedef struct ms_ocall_sleep_t {
	int ms_sec;
} ms_ocall_sleep_t;

typedef struct ms_sgx_oc_cpuidex_t {
	int* ms_cpuinfo;
	int ms_leaf;
	int ms_subleaf;
} ms_sgx_oc_cpuidex_t;

typedef struct ms_sgx_thread_wait_untrusted_event_ocall_t {
	int ms_retval;
	const void* ms_self;
} ms_sgx_thread_wait_untrusted_event_ocall_t;

typedef struct ms_sgx_thread_set_untrusted_event_ocall_t {
	int ms_retval;
	const void* ms_waiter;
} ms_sgx_thread_set_untrusted_event_ocall_t;

typedef struct ms_sgx_thread_setwait_untrusted_events_ocall_t {
	int ms_retval;
	const void* ms_waiter;
	const void* ms_self;
} ms_sgx_thread_setwait_untrusted_events_ocall_t;

typedef struct ms_sgx_thread_set_multiple_untrusted_events_ocall_t {
	int ms_retval;
	const void** ms_waiters;
	size_t ms_total;
} ms_sgx_thread_set_multiple_untrusted_events_ocall_t;

typedef struct ms_pthread_wait_timeout_ocall_t {
	int ms_retval;
	unsigned long long ms_waiter;
	unsigned long long ms_timeout;
} ms_pthread_wait_timeout_ocall_t;

typedef struct ms_pthread_create_ocall_t {
	int ms_retval;
	unsigned long long ms_self;
} ms_pthread_create_ocall_t;

typedef struct ms_pthread_wakeup_ocall_t {
	int ms_retval;
	unsigned long long ms_waiter;
} ms_pthread_wakeup_ocall_t;

typedef struct ms_u_sgxssl_ftime_t {
	void* ms_timeptr;
	uint32_t ms_timeb_len;
} ms_u_sgxssl_ftime_t;

static sgx_status_t SGX_CDECL Enclave_ocall_print(void* pms)
{
	ms_ocall_print_t* ms = SGX_CAST(ms_ocall_print_t*, pms);
	ocall_print(ms->ms_str);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_platform_get_real_time(void* pms)
{
	ms_ocall_platform_get_real_time_t* ms = SGX_CAST(ms_ocall_platform_get_real_time_t*, pms);
	ocall_platform_get_real_time(ms->ms_timestamp);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_print_hex(void* pms)
{
	ms_ocall_print_hex_t* ms = SGX_CAST(ms_ocall_print_hex_t*, pms);
	ocall_print_hex(ms->ms_buf, ms->ms_len);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_open(void* pms)
{
	ms_ocall_open_t* ms = SGX_CAST(ms_ocall_open_t*, pms);
	ms->ms_retval = ocall_open(ms->ms_name, ms->ms_len, ms->ms_flags, ms->ms_perms);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_close(void* pms)
{
	ms_ocall_close_t* ms = SGX_CAST(ms_ocall_close_t*, pms);
	ms->ms_retval = ocall_close(ms->ms_fd);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_pread(void* pms)
{
	ms_ocall_pread_t* ms = SGX_CAST(ms_ocall_pread_t*, pms);
	ms->ms_retval = ocall_pread(ms->ms_buf, ms->ms_bytes, ms->ms_addr);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_pwrite(void* pms)
{
	ms_ocall_pwrite_t* ms = SGX_CAST(ms_ocall_pwrite_t*, pms);
	ms->ms_retval = ocall_pwrite(ms->ms_buf, ms->ms_bytes, ms->ms_addr);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_malloc(void* pms)
{
	ms_ocall_malloc_t* ms = SGX_CAST(ms_ocall_malloc_t*, pms);
	ms->ms_retval = ocall_malloc(ms->ms_bytes);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_free(void* pms)
{
	ms_ocall_free_t* ms = SGX_CAST(ms_ocall_free_t*, pms);
	ocall_free(ms->ms_addr);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_host_nanos(void* pms)
{
	ms_ocall_host_nanos_t* ms = SGX_CAST(ms_ocall_host_nanos_t*, pms);
	ms->ms_retval = ocall_host_nanos();

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_io_setup(void* pms)
{
	ms_ocall_io_setup_t* ms = SGX_CAST(ms_ocall_io_setup_t*, pms);
	ms->ms_retval = ocall_io_setup(ms->ms_cc_ptr, ms->ms_ioh_ptr, ms->ms_fd);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_io_destroy(void* pms)
{
	ms_ocall_io_destroy_t* ms = SGX_CAST(ms_ocall_io_destroy_t*, pms);
	ms->ms_retval = ocall_io_destroy();

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_fs_read_async(void* pms)
{
	ms_ocall_fs_read_async_t* ms = SGX_CAST(ms_ocall_fs_read_async_t*, pms);
	ms->ms_retval = ocall_fs_read_async(ms->ms_req_ptr, ms->ms_count, ms->ms_addr);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_fs_write_async(void* pms)
{
	ms_ocall_fs_write_async_t* ms = SGX_CAST(ms_ocall_fs_write_async_t*, pms);
	ms->ms_retval = ocall_fs_write_async(ms->ms_req_ptr, ms->ms_count, ms->ms_addr);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_laio_cleanup(void* pms)
{
	ms_ocall_laio_cleanup_t* ms = SGX_CAST(ms_ocall_laio_cleanup_t*, pms);
	ocall_laio_cleanup(ms->ms_count);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_laio_cleanup_all(void* pms)
{
	if (pms != NULL) return SGX_ERROR_INVALID_PARAMETER;
	ocall_laio_cleanup_all();
	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_ocall_sleep(void* pms)
{
	ms_ocall_sleep_t* ms = SGX_CAST(ms_ocall_sleep_t*, pms);
	ocall_sleep(ms->ms_sec);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_sgx_oc_cpuidex(void* pms)
{
	ms_sgx_oc_cpuidex_t* ms = SGX_CAST(ms_sgx_oc_cpuidex_t*, pms);
	sgx_oc_cpuidex(ms->ms_cpuinfo, ms->ms_leaf, ms->ms_subleaf);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_sgx_thread_wait_untrusted_event_ocall(void* pms)
{
	ms_sgx_thread_wait_untrusted_event_ocall_t* ms = SGX_CAST(ms_sgx_thread_wait_untrusted_event_ocall_t*, pms);
	ms->ms_retval = sgx_thread_wait_untrusted_event_ocall(ms->ms_self);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_sgx_thread_set_untrusted_event_ocall(void* pms)
{
	ms_sgx_thread_set_untrusted_event_ocall_t* ms = SGX_CAST(ms_sgx_thread_set_untrusted_event_ocall_t*, pms);
	ms->ms_retval = sgx_thread_set_untrusted_event_ocall(ms->ms_waiter);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_sgx_thread_setwait_untrusted_events_ocall(void* pms)
{
	ms_sgx_thread_setwait_untrusted_events_ocall_t* ms = SGX_CAST(ms_sgx_thread_setwait_untrusted_events_ocall_t*, pms);
	ms->ms_retval = sgx_thread_setwait_untrusted_events_ocall(ms->ms_waiter, ms->ms_self);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_sgx_thread_set_multiple_untrusted_events_ocall(void* pms)
{
	ms_sgx_thread_set_multiple_untrusted_events_ocall_t* ms = SGX_CAST(ms_sgx_thread_set_multiple_untrusted_events_ocall_t*, pms);
	ms->ms_retval = sgx_thread_set_multiple_untrusted_events_ocall(ms->ms_waiters, ms->ms_total);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_pthread_wait_timeout_ocall(void* pms)
{
	ms_pthread_wait_timeout_ocall_t* ms = SGX_CAST(ms_pthread_wait_timeout_ocall_t*, pms);
	ms->ms_retval = pthread_wait_timeout_ocall(ms->ms_waiter, ms->ms_timeout);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_pthread_create_ocall(void* pms)
{
	ms_pthread_create_ocall_t* ms = SGX_CAST(ms_pthread_create_ocall_t*, pms);
	ms->ms_retval = pthread_create_ocall(ms->ms_self);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_pthread_wakeup_ocall(void* pms)
{
	ms_pthread_wakeup_ocall_t* ms = SGX_CAST(ms_pthread_wakeup_ocall_t*, pms);
	ms->ms_retval = pthread_wakeup_ocall(ms->ms_waiter);

	return SGX_SUCCESS;
}

static sgx_status_t SGX_CDECL Enclave_u_sgxssl_ftime(void* pms)
{
	ms_u_sgxssl_ftime_t* ms = SGX_CAST(ms_u_sgxssl_ftime_t*, pms);
	u_sgxssl_ftime(ms->ms_timeptr, ms->ms_timeb_len);

	return SGX_SUCCESS;
}

static const struct {
	size_t nr_ocall;
	void * table[26];
} ocall_table_Enclave = {
	26,
	{
		(void*)Enclave_ocall_print,
		(void*)Enclave_ocall_platform_get_real_time,
		(void*)Enclave_ocall_print_hex,
		(void*)Enclave_ocall_open,
		(void*)Enclave_ocall_close,
		(void*)Enclave_ocall_pread,
		(void*)Enclave_ocall_pwrite,
		(void*)Enclave_ocall_malloc,
		(void*)Enclave_ocall_free,
		(void*)Enclave_ocall_host_nanos,
		(void*)Enclave_ocall_io_setup,
		(void*)Enclave_ocall_io_destroy,
		(void*)Enclave_ocall_fs_read_async,
		(void*)Enclave_ocall_fs_write_async,
		(void*)Enclave_ocall_laio_cleanup,
		(void*)Enclave_ocall_laio_cleanup_all,
		(void*)Enclave_ocall_sleep,
		(void*)Enclave_sgx_oc_cpuidex,
		(void*)Enclave_sgx_thread_wait_untrusted_event_ocall,
		(void*)Enclave_sgx_thread_set_untrusted_event_ocall,
		(void*)Enclave_sgx_thread_setwait_untrusted_events_ocall,
		(void*)Enclave_sgx_thread_set_multiple_untrusted_events_ocall,
		(void*)Enclave_pthread_wait_timeout_ocall,
		(void*)Enclave_pthread_create_ocall,
		(void*)Enclave_pthread_wakeup_ocall,
		(void*)Enclave_u_sgxssl_ftime,
	}
};
sgx_status_t ecall_laio_callback(sgx_enclave_id_t eid, int* retval, unsigned long int handle_arr, int num_pages, unsigned long int req_ptr, int page_size, int is_read)
{
	sgx_status_t status;
	ms_ecall_laio_callback_t ms;
	ms.ms_handle_arr = handle_arr;
	ms.ms_num_pages = num_pages;
	ms.ms_req_ptr = req_ptr;
	ms.ms_page_size = page_size;
	ms.ms_is_read = is_read;
	status = sgx_ecall(eid, 0, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinter_test(sgx_enclave_id_t eid, int* retval, int argc, const char** argv, void* timer_)
{
	sgx_status_t status;
	ms_ecall_splinter_test_t ms;
	ms.ms_argc = argc;
	ms.ms_argv = argv;
	ms.ms_timer_ = timer_;
	status = sgx_ecall(eid, 1, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t dump_print(sgx_enclave_id_t eid)
{
	sgx_status_t status;
	status = sgx_ecall(eid, 2, &ocall_table_Enclave, NULL);
	return status;
}

sgx_status_t ecall_splinterdb_setup(sgx_enclave_id_t eid, int* retval, void* splinterdb_cfg_, void* spl_, int preloaded, void* timer_, void* untrusted_cc)
{
	sgx_status_t status;
	ms_ecall_splinterdb_setup_t ms;
	ms.ms_splinterdb_cfg_ = splinterdb_cfg_;
	ms.ms_spl_ = spl_;
	ms.ms_preloaded = preloaded;
	ms.ms_timer_ = timer_;
	ms.ms_untrusted_cc = untrusted_cc;
	status = sgx_ecall(eid, 3, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinterdb_teardown(sgx_enclave_id_t eid, int* retval)
{
	sgx_status_t status;
	ms_ecall_splinterdb_teardown_t ms;
	status = sgx_ecall(eid, 4, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinterdb_init(sgx_enclave_id_t eid, int* retval, unsigned long int* tid)
{
	sgx_status_t status;
	ms_ecall_splinterdb_init_t ms;
	ms.ms_tid = tid;
	status = sgx_ecall(eid, 5, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinterdb_close(sgx_enclave_id_t eid, int* retval, unsigned long int tid)
{
	sgx_status_t status;
	ms_ecall_splinterdb_close_t ms;
	ms.ms_tid = tid;
	status = sgx_ecall(eid, 6, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinterdb_read(sgx_enclave_id_t eid, int* retval, const char* data, int len, unsigned long int tid)
{
	sgx_status_t status;
	ms_ecall_splinterdb_read_t ms;
	ms.ms_data = data;
	ms.ms_len = len;
	ms.ms_tid = tid;
	status = sgx_ecall(eid, 7, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinterdb_scan(sgx_enclave_id_t eid, int* retval, const char* key, int size, int len, unsigned long int tid)
{
	sgx_status_t status;
	ms_ecall_splinterdb_scan_t ms;
	ms.ms_key = key;
	ms.ms_size = size;
	ms.ms_len = len;
	ms.ms_tid = tid;
	status = sgx_ecall(eid, 8, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinterdb_update(sgx_enclave_id_t eid, int* retval, const char* key, int keylen, const char* val, int vallen, unsigned long int tid)
{
	sgx_status_t status;
	ms_ecall_splinterdb_update_t ms;
	ms.ms_key = key;
	ms.ms_keylen = keylen;
	ms.ms_val = val;
	ms.ms_vallen = vallen;
	ms.ms_tid = tid;
	status = sgx_ecall(eid, 9, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinterdb_insert(sgx_enclave_id_t eid, int* retval, const char* key, int keylen, const char* val, int vallen, unsigned long int tid)
{
	sgx_status_t status;
	ms_ecall_splinterdb_insert_t ms;
	ms.ms_key = key;
	ms.ms_keylen = keylen;
	ms.ms_val = val;
	ms.ms_vallen = vallen;
	ms.ms_tid = tid;
	status = sgx_ecall(eid, 10, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t ecall_splinterdb_delete(sgx_enclave_id_t eid, int* retval, const char* key, int keylen, unsigned long int tid)
{
	sgx_status_t status;
	ms_ecall_splinterdb_delete_t ms;
	ms.ms_key = key;
	ms.ms_keylen = keylen;
	ms.ms_tid = tid;
	status = sgx_ecall(eid, 11, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t seal(sgx_enclave_id_t eid, sgx_status_t* retval, uint8_t* plaintext, size_t plaintext_len, sgx_sealed_data_t* sealed_data, size_t sealed_size)
{
	sgx_status_t status;
	ms_seal_t ms;
	ms.ms_plaintext = plaintext;
	ms.ms_plaintext_len = plaintext_len;
	ms.ms_sealed_data = sealed_data;
	ms.ms_sealed_size = sealed_size;
	status = sgx_ecall(eid, 12, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

sgx_status_t unseal(sgx_enclave_id_t eid, sgx_status_t* retval, sgx_sealed_data_t* sealed_data, size_t sealed_size, uint8_t* plaintext, uint32_t plaintext_len)
{
	sgx_status_t status;
	ms_unseal_t ms;
	ms.ms_sealed_data = sealed_data;
	ms.ms_sealed_size = sealed_size;
	ms.ms_plaintext = plaintext;
	ms.ms_plaintext_len = plaintext_len;
	status = sgx_ecall(eid, 13, &ocall_table_Enclave, &ms);
	if (status == SGX_SUCCESS && retval) *retval = ms.ms_retval;
	return status;
}

