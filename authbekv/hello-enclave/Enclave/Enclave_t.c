#include "Enclave_t.h"

#include "sgx_trts.h" /* for sgx_ocalloc, sgx_is_outside_enclave */
#include "sgx_lfence.h" /* for sgx_lfence */

#include <errno.h>
#include <mbusafecrt.h> /* for memcpy_s etc */
#include <stdlib.h> /* for malloc/free etc */

#define CHECK_REF_POINTER(ptr, siz) do {	\
	if (!(ptr) || ! sgx_is_outside_enclave((ptr), (siz)))	\
		return SGX_ERROR_INVALID_PARAMETER;\
} while (0)

#define CHECK_UNIQUE_POINTER(ptr, siz) do {	\
	if ((ptr) && ! sgx_is_outside_enclave((ptr), (siz)))	\
		return SGX_ERROR_INVALID_PARAMETER;\
} while (0)

#define CHECK_ENCLAVE_POINTER(ptr, siz) do {	\
	if ((ptr) && ! sgx_is_within_enclave((ptr), (siz)))	\
		return SGX_ERROR_INVALID_PARAMETER;\
} while (0)

#define ADD_ASSIGN_OVERFLOW(a, b) (	\
	((a) += (b)) < (b)	\
)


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

static sgx_status_t SGX_CDECL sgx_ecall_laio_callback(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_laio_callback_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_laio_callback_t* ms = SGX_CAST(ms_ecall_laio_callback_t*, pms);
	sgx_status_t status = SGX_SUCCESS;



	ms->ms_retval = ecall_laio_callback(ms->ms_handle_arr, ms->ms_num_pages, ms->ms_req_ptr, ms->ms_page_size, ms->ms_is_read);


	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinter_test(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinter_test_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinter_test_t* ms = SGX_CAST(ms_ecall_splinter_test_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	const char** _tmp_argv = ms->ms_argv;
	void* _tmp_timer_ = ms->ms_timer_;



	ms->ms_retval = ecall_splinter_test(ms->ms_argc, (const char**)_tmp_argv, _tmp_timer_);


	return status;
}

static sgx_status_t SGX_CDECL sgx_dump_print(void* pms)
{
	sgx_status_t status = SGX_SUCCESS;
	if (pms != NULL) return SGX_ERROR_INVALID_PARAMETER;
	dump_print();
	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_setup(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_setup_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_setup_t* ms = SGX_CAST(ms_ecall_splinterdb_setup_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	void* _tmp_splinterdb_cfg_ = ms->ms_splinterdb_cfg_;
	void* _tmp_spl_ = ms->ms_spl_;
	void* _tmp_timer_ = ms->ms_timer_;
	void* _tmp_untrusted_cc = ms->ms_untrusted_cc;



	ms->ms_retval = ecall_splinterdb_setup(_tmp_splinterdb_cfg_, _tmp_spl_, ms->ms_preloaded, _tmp_timer_, _tmp_untrusted_cc);


	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_teardown(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_teardown_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_teardown_t* ms = SGX_CAST(ms_ecall_splinterdb_teardown_t*, pms);
	sgx_status_t status = SGX_SUCCESS;



	ms->ms_retval = ecall_splinterdb_teardown();


	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_init(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_init_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_init_t* ms = SGX_CAST(ms_ecall_splinterdb_init_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	unsigned long int* _tmp_tid = ms->ms_tid;
	size_t _len_tid = 1 * sizeof(unsigned long int);
	unsigned long int* _in_tid = NULL;

	if (sizeof(*_tmp_tid) != 0 &&
		1 > (SIZE_MAX / sizeof(*_tmp_tid))) {
		return SGX_ERROR_INVALID_PARAMETER;
	}

	CHECK_UNIQUE_POINTER(_tmp_tid, _len_tid);

	//
	// fence after pointer checks
	//
	sgx_lfence();

	if (_tmp_tid != NULL && _len_tid != 0) {
		if ( _len_tid % sizeof(*_tmp_tid) != 0)
		{
			status = SGX_ERROR_INVALID_PARAMETER;
			goto err;
		}
		if ((_in_tid = (unsigned long int*)malloc(_len_tid)) == NULL) {
			status = SGX_ERROR_OUT_OF_MEMORY;
			goto err;
		}

		memset((void*)_in_tid, 0, _len_tid);
	}

	ms->ms_retval = ecall_splinterdb_init(_in_tid);
	if (_in_tid) {
		if (memcpy_s(_tmp_tid, _len_tid, _in_tid, _len_tid)) {
			status = SGX_ERROR_UNEXPECTED;
			goto err;
		}
	}

err:
	if (_in_tid) free(_in_tid);
	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_close(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_close_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_close_t* ms = SGX_CAST(ms_ecall_splinterdb_close_t*, pms);
	sgx_status_t status = SGX_SUCCESS;



	ms->ms_retval = ecall_splinterdb_close(ms->ms_tid);


	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_read(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_read_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_read_t* ms = SGX_CAST(ms_ecall_splinterdb_read_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	const char* _tmp_data = ms->ms_data;



	ms->ms_retval = ecall_splinterdb_read((const char*)_tmp_data, ms->ms_len, ms->ms_tid);


	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_scan(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_scan_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_scan_t* ms = SGX_CAST(ms_ecall_splinterdb_scan_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	const char* _tmp_key = ms->ms_key;



	ms->ms_retval = ecall_splinterdb_scan((const char*)_tmp_key, ms->ms_size, ms->ms_len, ms->ms_tid);


	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_update(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_update_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_update_t* ms = SGX_CAST(ms_ecall_splinterdb_update_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	const char* _tmp_key = ms->ms_key;
	const char* _tmp_val = ms->ms_val;



	ms->ms_retval = ecall_splinterdb_update((const char*)_tmp_key, ms->ms_keylen, (const char*)_tmp_val, ms->ms_vallen, ms->ms_tid);


	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_insert(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_insert_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_insert_t* ms = SGX_CAST(ms_ecall_splinterdb_insert_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	const char* _tmp_key = ms->ms_key;
	const char* _tmp_val = ms->ms_val;



	ms->ms_retval = ecall_splinterdb_insert((const char*)_tmp_key, ms->ms_keylen, (const char*)_tmp_val, ms->ms_vallen, ms->ms_tid);


	return status;
}

static sgx_status_t SGX_CDECL sgx_ecall_splinterdb_delete(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_ecall_splinterdb_delete_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_ecall_splinterdb_delete_t* ms = SGX_CAST(ms_ecall_splinterdb_delete_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	const char* _tmp_key = ms->ms_key;



	ms->ms_retval = ecall_splinterdb_delete((const char*)_tmp_key, ms->ms_keylen, ms->ms_tid);


	return status;
}

static sgx_status_t SGX_CDECL sgx_seal(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_seal_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_seal_t* ms = SGX_CAST(ms_seal_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	uint8_t* _tmp_plaintext = ms->ms_plaintext;
	size_t _tmp_plaintext_len = ms->ms_plaintext_len;
	size_t _len_plaintext = _tmp_plaintext_len;
	uint8_t* _in_plaintext = NULL;
	sgx_sealed_data_t* _tmp_sealed_data = ms->ms_sealed_data;
	size_t _tmp_sealed_size = ms->ms_sealed_size;
	size_t _len_sealed_data = _tmp_sealed_size;
	sgx_sealed_data_t* _in_sealed_data = NULL;

	CHECK_UNIQUE_POINTER(_tmp_plaintext, _len_plaintext);
	CHECK_UNIQUE_POINTER(_tmp_sealed_data, _len_sealed_data);

	//
	// fence after pointer checks
	//
	sgx_lfence();

	if (_tmp_plaintext != NULL && _len_plaintext != 0) {
		if ( _len_plaintext % sizeof(*_tmp_plaintext) != 0)
		{
			status = SGX_ERROR_INVALID_PARAMETER;
			goto err;
		}
		_in_plaintext = (uint8_t*)malloc(_len_plaintext);
		if (_in_plaintext == NULL) {
			status = SGX_ERROR_OUT_OF_MEMORY;
			goto err;
		}

		if (memcpy_s(_in_plaintext, _len_plaintext, _tmp_plaintext, _len_plaintext)) {
			status = SGX_ERROR_UNEXPECTED;
			goto err;
		}

	}
	if (_tmp_sealed_data != NULL && _len_sealed_data != 0) {
		if ((_in_sealed_data = (sgx_sealed_data_t*)malloc(_len_sealed_data)) == NULL) {
			status = SGX_ERROR_OUT_OF_MEMORY;
			goto err;
		}

		memset((void*)_in_sealed_data, 0, _len_sealed_data);
	}

	ms->ms_retval = seal(_in_plaintext, _tmp_plaintext_len, _in_sealed_data, _tmp_sealed_size);
	if (_in_sealed_data) {
		if (memcpy_s(_tmp_sealed_data, _len_sealed_data, _in_sealed_data, _len_sealed_data)) {
			status = SGX_ERROR_UNEXPECTED;
			goto err;
		}
	}

err:
	if (_in_plaintext) free(_in_plaintext);
	if (_in_sealed_data) free(_in_sealed_data);
	return status;
}

static sgx_status_t SGX_CDECL sgx_unseal(void* pms)
{
	CHECK_REF_POINTER(pms, sizeof(ms_unseal_t));
	//
	// fence after pointer checks
	//
	sgx_lfence();
	ms_unseal_t* ms = SGX_CAST(ms_unseal_t*, pms);
	sgx_status_t status = SGX_SUCCESS;
	sgx_sealed_data_t* _tmp_sealed_data = ms->ms_sealed_data;
	size_t _tmp_sealed_size = ms->ms_sealed_size;
	size_t _len_sealed_data = _tmp_sealed_size;
	sgx_sealed_data_t* _in_sealed_data = NULL;
	uint8_t* _tmp_plaintext = ms->ms_plaintext;
	uint32_t _tmp_plaintext_len = ms->ms_plaintext_len;
	size_t _len_plaintext = _tmp_plaintext_len;
	uint8_t* _in_plaintext = NULL;

	CHECK_UNIQUE_POINTER(_tmp_sealed_data, _len_sealed_data);
	CHECK_UNIQUE_POINTER(_tmp_plaintext, _len_plaintext);

	//
	// fence after pointer checks
	//
	sgx_lfence();

	if (_tmp_sealed_data != NULL && _len_sealed_data != 0) {
		_in_sealed_data = (sgx_sealed_data_t*)malloc(_len_sealed_data);
		if (_in_sealed_data == NULL) {
			status = SGX_ERROR_OUT_OF_MEMORY;
			goto err;
		}

		if (memcpy_s(_in_sealed_data, _len_sealed_data, _tmp_sealed_data, _len_sealed_data)) {
			status = SGX_ERROR_UNEXPECTED;
			goto err;
		}

	}
	if (_tmp_plaintext != NULL && _len_plaintext != 0) {
		if ( _len_plaintext % sizeof(*_tmp_plaintext) != 0)
		{
			status = SGX_ERROR_INVALID_PARAMETER;
			goto err;
		}
		if ((_in_plaintext = (uint8_t*)malloc(_len_plaintext)) == NULL) {
			status = SGX_ERROR_OUT_OF_MEMORY;
			goto err;
		}

		memset((void*)_in_plaintext, 0, _len_plaintext);
	}

	ms->ms_retval = unseal(_in_sealed_data, _tmp_sealed_size, _in_plaintext, _tmp_plaintext_len);
	if (_in_plaintext) {
		if (memcpy_s(_tmp_plaintext, _len_plaintext, _in_plaintext, _len_plaintext)) {
			status = SGX_ERROR_UNEXPECTED;
			goto err;
		}
	}

err:
	if (_in_sealed_data) free(_in_sealed_data);
	if (_in_plaintext) free(_in_plaintext);
	return status;
}

SGX_EXTERNC const struct {
	size_t nr_ecall;
	struct {void* ecall_addr; uint8_t is_priv; uint8_t is_switchless;} ecall_table[14];
} g_ecall_table = {
	14,
	{
		{(void*)(uintptr_t)sgx_ecall_laio_callback, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinter_test, 0, 0},
		{(void*)(uintptr_t)sgx_dump_print, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_setup, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_teardown, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_init, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_close, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_read, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_scan, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_update, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_insert, 0, 0},
		{(void*)(uintptr_t)sgx_ecall_splinterdb_delete, 0, 0},
		{(void*)(uintptr_t)sgx_seal, 0, 0},
		{(void*)(uintptr_t)sgx_unseal, 0, 0},
	}
};

SGX_EXTERNC const struct {
	size_t nr_ocall;
	uint8_t entry_table[26][14];
} g_dyn_entry_table = {
	26,
	{
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, },
	}
};


sgx_status_t SGX_CDECL ocall_print(const char* str)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_str = str ? strlen(str) + 1 : 0;

	ms_ocall_print_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_print_t);
	void *__tmp = NULL;


	CHECK_ENCLAVE_POINTER(str, _len_str);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (str != NULL) ? _len_str : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_print_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_print_t));
	ocalloc_size -= sizeof(ms_ocall_print_t);

	if (str != NULL) {
		ms->ms_str = (const char*)__tmp;
		if (_len_str % sizeof(*str) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		if (memcpy_s(__tmp, ocalloc_size, str, _len_str)) {
			sgx_ocfree();
			return SGX_ERROR_UNEXPECTED;
		}
		__tmp = (void *)((size_t)__tmp + _len_str);
		ocalloc_size -= _len_str;
	} else {
		ms->ms_str = NULL;
	}
	
	status = sgx_ocall(0, ms);

	if (status == SGX_SUCCESS) {
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_platform_get_real_time(unsigned long int* timestamp)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_timestamp = 1 * sizeof(unsigned long int);

	ms_ocall_platform_get_real_time_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_platform_get_real_time_t);
	void *__tmp = NULL;


	CHECK_ENCLAVE_POINTER(timestamp, _len_timestamp);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (timestamp != NULL) ? _len_timestamp : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_platform_get_real_time_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_platform_get_real_time_t));
	ocalloc_size -= sizeof(ms_ocall_platform_get_real_time_t);

	if (timestamp != NULL) {
		ms->ms_timestamp = (unsigned long int*)__tmp;
		if (_len_timestamp % sizeof(*timestamp) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		if (memcpy_s(__tmp, ocalloc_size, timestamp, _len_timestamp)) {
			sgx_ocfree();
			return SGX_ERROR_UNEXPECTED;
		}
		__tmp = (void *)((size_t)__tmp + _len_timestamp);
		ocalloc_size -= _len_timestamp;
	} else {
		ms->ms_timestamp = NULL;
	}
	
	status = sgx_ocall(1, ms);

	if (status == SGX_SUCCESS) {
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_print_hex(const char* buf, int len)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_buf = len * sizeof(char);

	ms_ocall_print_hex_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_print_hex_t);
	void *__tmp = NULL;


	CHECK_ENCLAVE_POINTER(buf, _len_buf);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (buf != NULL) ? _len_buf : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_print_hex_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_print_hex_t));
	ocalloc_size -= sizeof(ms_ocall_print_hex_t);

	if (buf != NULL) {
		ms->ms_buf = (const char*)__tmp;
		if (_len_buf % sizeof(*buf) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		if (memcpy_s(__tmp, ocalloc_size, buf, _len_buf)) {
			sgx_ocfree();
			return SGX_ERROR_UNEXPECTED;
		}
		__tmp = (void *)((size_t)__tmp + _len_buf);
		ocalloc_size -= _len_buf;
	} else {
		ms->ms_buf = NULL;
	}
	
	ms->ms_len = len;
	status = sgx_ocall(2, ms);

	if (status == SGX_SUCCESS) {
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_open(int* retval, char* name, int len, int flags, unsigned int perms)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_name = len * sizeof(char);

	ms_ocall_open_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_open_t);
	void *__tmp = NULL;


	CHECK_ENCLAVE_POINTER(name, _len_name);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (name != NULL) ? _len_name : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_open_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_open_t));
	ocalloc_size -= sizeof(ms_ocall_open_t);

	if (name != NULL) {
		ms->ms_name = (char*)__tmp;
		if (_len_name % sizeof(*name) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		if (memcpy_s(__tmp, ocalloc_size, name, _len_name)) {
			sgx_ocfree();
			return SGX_ERROR_UNEXPECTED;
		}
		__tmp = (void *)((size_t)__tmp + _len_name);
		ocalloc_size -= _len_name;
	} else {
		ms->ms_name = NULL;
	}
	
	ms->ms_len = len;
	ms->ms_flags = flags;
	ms->ms_perms = perms;
	status = sgx_ocall(3, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_close(int* retval, int fd)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_close_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_close_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_close_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_close_t));
	ocalloc_size -= sizeof(ms_ocall_close_t);

	ms->ms_fd = fd;
	status = sgx_ocall(4, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_pread(unsigned long int* retval, char* buf, unsigned long int bytes, unsigned long int addr)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_buf = bytes * sizeof(char);

	ms_ocall_pread_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_pread_t);
	void *__tmp = NULL;

	void *__tmp_buf = NULL;

	CHECK_ENCLAVE_POINTER(buf, _len_buf);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (buf != NULL) ? _len_buf : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_pread_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_pread_t));
	ocalloc_size -= sizeof(ms_ocall_pread_t);

	if (buf != NULL) {
		ms->ms_buf = (char*)__tmp;
		__tmp_buf = __tmp;
		if (_len_buf % sizeof(*buf) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		memset(__tmp_buf, 0, _len_buf);
		__tmp = (void *)((size_t)__tmp + _len_buf);
		ocalloc_size -= _len_buf;
	} else {
		ms->ms_buf = NULL;
	}
	
	ms->ms_bytes = bytes;
	ms->ms_addr = addr;
	status = sgx_ocall(5, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
		if (buf) {
			if (memcpy_s((void*)buf, _len_buf, __tmp_buf, _len_buf)) {
				sgx_ocfree();
				return SGX_ERROR_UNEXPECTED;
			}
		}
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_pwrite(unsigned long int* retval, char* buf, unsigned long int bytes, unsigned long int addr)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_buf = bytes * sizeof(char);

	ms_ocall_pwrite_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_pwrite_t);
	void *__tmp = NULL;


	CHECK_ENCLAVE_POINTER(buf, _len_buf);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (buf != NULL) ? _len_buf : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_pwrite_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_pwrite_t));
	ocalloc_size -= sizeof(ms_ocall_pwrite_t);

	if (buf != NULL) {
		ms->ms_buf = (char*)__tmp;
		if (_len_buf % sizeof(*buf) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		if (memcpy_s(__tmp, ocalloc_size, buf, _len_buf)) {
			sgx_ocfree();
			return SGX_ERROR_UNEXPECTED;
		}
		__tmp = (void *)((size_t)__tmp + _len_buf);
		ocalloc_size -= _len_buf;
	} else {
		ms->ms_buf = NULL;
	}
	
	ms->ms_bytes = bytes;
	ms->ms_addr = addr;
	status = sgx_ocall(6, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_malloc(unsigned long int* retval, int bytes)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_malloc_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_malloc_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_malloc_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_malloc_t));
	ocalloc_size -= sizeof(ms_ocall_malloc_t);

	ms->ms_bytes = bytes;
	status = sgx_ocall(7, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_free(unsigned long int addr)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_free_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_free_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_free_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_free_t));
	ocalloc_size -= sizeof(ms_ocall_free_t);

	ms->ms_addr = addr;
	status = sgx_ocall(8, ms);

	if (status == SGX_SUCCESS) {
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_host_nanos(unsigned long int* retval)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_host_nanos_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_host_nanos_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_host_nanos_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_host_nanos_t));
	ocalloc_size -= sizeof(ms_ocall_host_nanos_t);

	status = sgx_ocall(9, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_io_setup(int* retval, unsigned long int* cc_ptr, unsigned long int* ioh_ptr, int* fd)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_cc_ptr = 1 * sizeof(unsigned long int);
	size_t _len_ioh_ptr = 1 * sizeof(unsigned long int);
	size_t _len_fd = 1 * sizeof(int);

	ms_ocall_io_setup_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_io_setup_t);
	void *__tmp = NULL;

	void *__tmp_cc_ptr = NULL;
	void *__tmp_ioh_ptr = NULL;
	void *__tmp_fd = NULL;

	CHECK_ENCLAVE_POINTER(cc_ptr, _len_cc_ptr);
	CHECK_ENCLAVE_POINTER(ioh_ptr, _len_ioh_ptr);
	CHECK_ENCLAVE_POINTER(fd, _len_fd);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (cc_ptr != NULL) ? _len_cc_ptr : 0))
		return SGX_ERROR_INVALID_PARAMETER;
	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (ioh_ptr != NULL) ? _len_ioh_ptr : 0))
		return SGX_ERROR_INVALID_PARAMETER;
	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (fd != NULL) ? _len_fd : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_io_setup_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_io_setup_t));
	ocalloc_size -= sizeof(ms_ocall_io_setup_t);

	if (cc_ptr != NULL) {
		ms->ms_cc_ptr = (unsigned long int*)__tmp;
		__tmp_cc_ptr = __tmp;
		if (_len_cc_ptr % sizeof(*cc_ptr) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		memset(__tmp_cc_ptr, 0, _len_cc_ptr);
		__tmp = (void *)((size_t)__tmp + _len_cc_ptr);
		ocalloc_size -= _len_cc_ptr;
	} else {
		ms->ms_cc_ptr = NULL;
	}
	
	if (ioh_ptr != NULL) {
		ms->ms_ioh_ptr = (unsigned long int*)__tmp;
		__tmp_ioh_ptr = __tmp;
		if (_len_ioh_ptr % sizeof(*ioh_ptr) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		memset(__tmp_ioh_ptr, 0, _len_ioh_ptr);
		__tmp = (void *)((size_t)__tmp + _len_ioh_ptr);
		ocalloc_size -= _len_ioh_ptr;
	} else {
		ms->ms_ioh_ptr = NULL;
	}
	
	if (fd != NULL) {
		ms->ms_fd = (int*)__tmp;
		__tmp_fd = __tmp;
		if (_len_fd % sizeof(*fd) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		memset(__tmp_fd, 0, _len_fd);
		__tmp = (void *)((size_t)__tmp + _len_fd);
		ocalloc_size -= _len_fd;
	} else {
		ms->ms_fd = NULL;
	}
	
	status = sgx_ocall(10, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
		if (cc_ptr) {
			if (memcpy_s((void*)cc_ptr, _len_cc_ptr, __tmp_cc_ptr, _len_cc_ptr)) {
				sgx_ocfree();
				return SGX_ERROR_UNEXPECTED;
			}
		}
		if (ioh_ptr) {
			if (memcpy_s((void*)ioh_ptr, _len_ioh_ptr, __tmp_ioh_ptr, _len_ioh_ptr)) {
				sgx_ocfree();
				return SGX_ERROR_UNEXPECTED;
			}
		}
		if (fd) {
			if (memcpy_s((void*)fd, _len_fd, __tmp_fd, _len_fd)) {
				sgx_ocfree();
				return SGX_ERROR_UNEXPECTED;
			}
		}
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_io_destroy(int* retval)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_io_destroy_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_io_destroy_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_io_destroy_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_io_destroy_t));
	ocalloc_size -= sizeof(ms_ocall_io_destroy_t);

	status = sgx_ocall(11, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_fs_read_async(int* retval, unsigned long int req_ptr, unsigned long int count, unsigned long int addr)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_fs_read_async_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_fs_read_async_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_fs_read_async_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_fs_read_async_t));
	ocalloc_size -= sizeof(ms_ocall_fs_read_async_t);

	ms->ms_req_ptr = req_ptr;
	ms->ms_count = count;
	ms->ms_addr = addr;
	status = sgx_ocall(12, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_fs_write_async(int* retval, unsigned long int req_ptr, unsigned long int count, unsigned long int addr)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_fs_write_async_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_fs_write_async_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_fs_write_async_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_fs_write_async_t));
	ocalloc_size -= sizeof(ms_ocall_fs_write_async_t);

	ms->ms_req_ptr = req_ptr;
	ms->ms_count = count;
	ms->ms_addr = addr;
	status = sgx_ocall(13, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_laio_cleanup(unsigned long int count)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_laio_cleanup_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_laio_cleanup_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_laio_cleanup_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_laio_cleanup_t));
	ocalloc_size -= sizeof(ms_ocall_laio_cleanup_t);

	ms->ms_count = count;
	status = sgx_ocall(14, ms);

	if (status == SGX_SUCCESS) {
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL ocall_laio_cleanup_all(void)
{
	sgx_status_t status = SGX_SUCCESS;
	status = sgx_ocall(15, NULL);

	return status;
}
sgx_status_t SGX_CDECL ocall_sleep(int sec)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_ocall_sleep_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_ocall_sleep_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_ocall_sleep_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_ocall_sleep_t));
	ocalloc_size -= sizeof(ms_ocall_sleep_t);

	ms->ms_sec = sec;
	status = sgx_ocall(16, ms);

	if (status == SGX_SUCCESS) {
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL sgx_oc_cpuidex(int cpuinfo[4], int leaf, int subleaf)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_cpuinfo = 4 * sizeof(int);

	ms_sgx_oc_cpuidex_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_sgx_oc_cpuidex_t);
	void *__tmp = NULL;

	void *__tmp_cpuinfo = NULL;

	CHECK_ENCLAVE_POINTER(cpuinfo, _len_cpuinfo);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (cpuinfo != NULL) ? _len_cpuinfo : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_sgx_oc_cpuidex_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_sgx_oc_cpuidex_t));
	ocalloc_size -= sizeof(ms_sgx_oc_cpuidex_t);

	if (cpuinfo != NULL) {
		ms->ms_cpuinfo = (int*)__tmp;
		__tmp_cpuinfo = __tmp;
		if (_len_cpuinfo % sizeof(*cpuinfo) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		memset(__tmp_cpuinfo, 0, _len_cpuinfo);
		__tmp = (void *)((size_t)__tmp + _len_cpuinfo);
		ocalloc_size -= _len_cpuinfo;
	} else {
		ms->ms_cpuinfo = NULL;
	}
	
	ms->ms_leaf = leaf;
	ms->ms_subleaf = subleaf;
	status = sgx_ocall(17, ms);

	if (status == SGX_SUCCESS) {
		if (cpuinfo) {
			if (memcpy_s((void*)cpuinfo, _len_cpuinfo, __tmp_cpuinfo, _len_cpuinfo)) {
				sgx_ocfree();
				return SGX_ERROR_UNEXPECTED;
			}
		}
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL sgx_thread_wait_untrusted_event_ocall(int* retval, const void* self)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_sgx_thread_wait_untrusted_event_ocall_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_sgx_thread_wait_untrusted_event_ocall_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_sgx_thread_wait_untrusted_event_ocall_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_sgx_thread_wait_untrusted_event_ocall_t));
	ocalloc_size -= sizeof(ms_sgx_thread_wait_untrusted_event_ocall_t);

	ms->ms_self = self;
	status = sgx_ocall(18, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL sgx_thread_set_untrusted_event_ocall(int* retval, const void* waiter)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_sgx_thread_set_untrusted_event_ocall_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_sgx_thread_set_untrusted_event_ocall_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_sgx_thread_set_untrusted_event_ocall_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_sgx_thread_set_untrusted_event_ocall_t));
	ocalloc_size -= sizeof(ms_sgx_thread_set_untrusted_event_ocall_t);

	ms->ms_waiter = waiter;
	status = sgx_ocall(19, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL sgx_thread_setwait_untrusted_events_ocall(int* retval, const void* waiter, const void* self)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_sgx_thread_setwait_untrusted_events_ocall_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_sgx_thread_setwait_untrusted_events_ocall_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_sgx_thread_setwait_untrusted_events_ocall_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_sgx_thread_setwait_untrusted_events_ocall_t));
	ocalloc_size -= sizeof(ms_sgx_thread_setwait_untrusted_events_ocall_t);

	ms->ms_waiter = waiter;
	ms->ms_self = self;
	status = sgx_ocall(20, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL sgx_thread_set_multiple_untrusted_events_ocall(int* retval, const void** waiters, size_t total)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_waiters = total * sizeof(void*);

	ms_sgx_thread_set_multiple_untrusted_events_ocall_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_sgx_thread_set_multiple_untrusted_events_ocall_t);
	void *__tmp = NULL;


	CHECK_ENCLAVE_POINTER(waiters, _len_waiters);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (waiters != NULL) ? _len_waiters : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_sgx_thread_set_multiple_untrusted_events_ocall_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_sgx_thread_set_multiple_untrusted_events_ocall_t));
	ocalloc_size -= sizeof(ms_sgx_thread_set_multiple_untrusted_events_ocall_t);

	if (waiters != NULL) {
		ms->ms_waiters = (const void**)__tmp;
		if (_len_waiters % sizeof(*waiters) != 0) {
			sgx_ocfree();
			return SGX_ERROR_INVALID_PARAMETER;
		}
		if (memcpy_s(__tmp, ocalloc_size, waiters, _len_waiters)) {
			sgx_ocfree();
			return SGX_ERROR_UNEXPECTED;
		}
		__tmp = (void *)((size_t)__tmp + _len_waiters);
		ocalloc_size -= _len_waiters;
	} else {
		ms->ms_waiters = NULL;
	}
	
	ms->ms_total = total;
	status = sgx_ocall(21, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL pthread_wait_timeout_ocall(int* retval, unsigned long long waiter, unsigned long long timeout)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_pthread_wait_timeout_ocall_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_pthread_wait_timeout_ocall_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_pthread_wait_timeout_ocall_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_pthread_wait_timeout_ocall_t));
	ocalloc_size -= sizeof(ms_pthread_wait_timeout_ocall_t);

	ms->ms_waiter = waiter;
	ms->ms_timeout = timeout;
	status = sgx_ocall(22, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL pthread_create_ocall(int* retval, unsigned long long self)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_pthread_create_ocall_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_pthread_create_ocall_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_pthread_create_ocall_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_pthread_create_ocall_t));
	ocalloc_size -= sizeof(ms_pthread_create_ocall_t);

	ms->ms_self = self;
	status = sgx_ocall(23, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL pthread_wakeup_ocall(int* retval, unsigned long long waiter)
{
	sgx_status_t status = SGX_SUCCESS;

	ms_pthread_wakeup_ocall_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_pthread_wakeup_ocall_t);
	void *__tmp = NULL;


	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_pthread_wakeup_ocall_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_pthread_wakeup_ocall_t));
	ocalloc_size -= sizeof(ms_pthread_wakeup_ocall_t);

	ms->ms_waiter = waiter;
	status = sgx_ocall(24, ms);

	if (status == SGX_SUCCESS) {
		if (retval) *retval = ms->ms_retval;
	}
	sgx_ocfree();
	return status;
}

sgx_status_t SGX_CDECL u_sgxssl_ftime(void* timeptr, uint32_t timeb_len)
{
	sgx_status_t status = SGX_SUCCESS;
	size_t _len_timeptr = timeb_len;

	ms_u_sgxssl_ftime_t* ms = NULL;
	size_t ocalloc_size = sizeof(ms_u_sgxssl_ftime_t);
	void *__tmp = NULL;

	void *__tmp_timeptr = NULL;

	CHECK_ENCLAVE_POINTER(timeptr, _len_timeptr);

	if (ADD_ASSIGN_OVERFLOW(ocalloc_size, (timeptr != NULL) ? _len_timeptr : 0))
		return SGX_ERROR_INVALID_PARAMETER;

	__tmp = sgx_ocalloc(ocalloc_size);
	if (__tmp == NULL) {
		sgx_ocfree();
		return SGX_ERROR_UNEXPECTED;
	}
	ms = (ms_u_sgxssl_ftime_t*)__tmp;
	__tmp = (void *)((size_t)__tmp + sizeof(ms_u_sgxssl_ftime_t));
	ocalloc_size -= sizeof(ms_u_sgxssl_ftime_t);

	if (timeptr != NULL) {
		ms->ms_timeptr = (void*)__tmp;
		__tmp_timeptr = __tmp;
		memset(__tmp_timeptr, 0, _len_timeptr);
		__tmp = (void *)((size_t)__tmp + _len_timeptr);
		ocalloc_size -= _len_timeptr;
	} else {
		ms->ms_timeptr = NULL;
	}
	
	ms->ms_timeb_len = timeb_len;
	status = sgx_ocall(25, ms);

	if (status == SGX_SUCCESS) {
		if (timeptr) {
			if (memcpy_s((void*)timeptr, _len_timeptr, __tmp_timeptr, _len_timeptr)) {
				sgx_ocfree();
				return SGX_ERROR_UNEXPECTED;
			}
		}
	}
	sgx_ocfree();
	return status;
}

