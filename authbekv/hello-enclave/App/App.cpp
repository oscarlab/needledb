#include <stdio.h>
#include <string.h>
#include <cstdlib>
#include <iostream>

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

int main(int argc, char const *argv[]) {
   const char *configured_enclave = std::getenv("AUTHBEKV_ENCLAVE_PATH");
   const char *enclave_path =
       configured_enclave != NULL && configured_enclave[0] != '\0'
           ? configured_enclave
           : "enclave.signed.so";
   std::cout << "AUTHBEKV_ENCLAVE_PATH=" << enclave_path << std::endl;
   if (initialize_enclave(&global_eid, "enclave.token", enclave_path) < 0) {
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
   if (rc != SGX_SUCCESS || ptr != 0) {
      std::cout << "Enclave test failed." << std::endl;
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

   return 0;
}
