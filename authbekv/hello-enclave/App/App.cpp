#include <stdio.h>
#include <string.h>
#include <iostream>
#include <pthread.h>

#include "Enclave_u.h"
#include "sgx_urts.h"
#include "sgx_utils/sgx_utils.h"

extern "C" int authbekv_ycsb_test(int argc, const char **argv);
extern "C" int authbekv_splinter_test(int argc, const char **argv);
extern "C" void print_hex(const char *buf, int length, int width, int error);

extern "C" void authbekv_init_untrusted_cache(int argc, const char **argv);
extern "C" void authbekv_deinit_untrusted_cache(void);
extern "C" void create_timer_task();
extern "C" void destroy_timer_task();
extern "C" uint64_t host_nanos();

// Global EID shared by multiple threads
sgx_enclave_id_t global_eid = 0;

extern struct timer_dev* timer_dev_mem;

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

int main(int argc, char const *argv[]) {
   pthread_attr_t attr;
    void *stack_base = NULL;
    size_t stack_size = 0;

    if (pthread_getattr_np(pthread_self(), &attr) == 0) {
        pthread_attr_getstack(&attr, &stack_base, &stack_size);
        pthread_attr_destroy(&attr);
        printf("Thread stack: base=%p, size=%zu bytes (%.1f KiB)\n",
                  stack_base, stack_size, stack_size / 1024.0);
    } else {
        printf("pthread_getattr_np failed – cannot read stack size\n");
    }

   printf("Size of ms_ocall_pread_t %lu\n", sizeof(ms_ocall_pread_t));
   printf("Size of ms_ocall_pwrite_t %lu\n", sizeof(ms_ocall_pwrite_t));

   if (initialize_enclave(&global_eid, "enclave.token", "enclave.signed.so") < 0) {
      std::cout << "Fail to initialize enclave." << std::endl;
      return 1;
   }

   if (argc < 2) {
      std::cout << "Need at one argument" << std::endl;
      return -EINVAL;
   }

   authbekv_init_untrusted_cache(argc, argv);

   // worth noting that the timer_dev_mem is allocated by malloc
   create_timer_task();
   uint64_t start = host_nanos();

   sgx_status_t rc;
   int ptr = 0;
   rc = ecall_splinter_test(global_eid, &ptr, argc, &argv[0], timer_dev_mem);
   if (ptr != SGX_SUCCESS) {
      std::cout << "Fail to initialize splinterdb." << std::endl;
      std::cout << "ptr is " << ptr << std::endl;
      std::cout << "rc is " << rc << std::endl;
      return 1;
   }
   uint64_t end = host_nanos();
   authbekv_deinit_untrusted_cache();

   // char ch;
   std::cout << "total time = " << end - start << " ns" << std::endl;
   //std::cout << "Success, hit a key to exit..." << std::endl;
   //std::cin >> ch;

   destroy_timer_task();
   
   // destory the enclave
   // if (global_eid != 0) {
      sgx_status_t status = sgx_destroy_enclave(global_eid);
      if (status != SGX_SUCCESS) {
         std::cout << "Fail to destroy enclave." << std::endl;
         // return 1;
      }
      global_eid = 0;
   // }

   return 0;
}
