#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define DEFAULT_VEPC_DEVICE "/dev/sgx_vepc"
#define EPC_TOTAL_GLOB "/sys/devices/system/node/node*/x86/sgx_total_bytes"
#define GIB ((uint64_t)1024 * 1024 * 1024)
#define PROGRESS_STEP GIB

static sigjmp_buf sigbus_env;
static volatile sig_atomic_t can_recover_sigbus;
static volatile sig_atomic_t stop_signal;
static volatile sig_atomic_t child_process_group = -1;
static volatile uint64_t fault_offset;

static void
usage(FILE *stream, const char *program)
{
   fprintf(stream,
           "Usage:\n"
           "  %s --leave-gib GIB [--device PATH] [--dry-run] [-- COMMAND...]\n"
           "  %s --reserve-gib GIB [--device PATH] [--dry-run] [-- COMMAND...]\n"
           "\n"
           "Reserve non-reclaimable SGX virtual-EPC pages, optionally run a\n"
           "command while the reservation is held, verify every reserved page\n"
           "before release, and release every page on exit.  --leave-gib\n"
           "computes the reservation from the EPC totals in sysfs.  Run as\n"
           "root when /dev/sgx_vepc is not accessible.\n",
           program,
           program);
}

static int
parse_gib(const char *text, long double *value)
{
   char       *end = NULL;
   long double parsed;

   errno  = 0;
   parsed = strtold(text, &end);
   if (errno != 0 || end == text || *end != '\0' || !isfinite(parsed)
       || parsed <= 0) {
      return -1;
   }
   *value = parsed;
   return 0;
}

static int
gib_to_bytes(long double gib, uint64_t *bytes)
{
   long double value = gib * (long double)GIB;

   if (value > (long double)UINT64_MAX) {
      return -1;
   }
   *bytes = (uint64_t)value;
   return 0;
}

static int
read_u64_file(const char *path, uint64_t *value)
{
   FILE    *file = fopen(path, "r");
   uint64_t parsed;

   if (file == NULL) {
      return -1;
   }
   if (fscanf(file, "%" SCNu64, &parsed) != 1) {
      fclose(file);
      errno = EINVAL;
      return -1;
   }
   if (fclose(file) != 0) {
      return -1;
   }
   *value = parsed;
   return 0;
}

static int
read_total_epc_bytes(uint64_t *total)
{
   glob_t paths = {0};
   int    result;

   result = glob(EPC_TOTAL_GLOB, 0, NULL, &paths);
   if (result != 0) {
      fprintf(stderr,
              "Could not find EPC totals at %s (glob status %d).\n",
              EPC_TOTAL_GLOB,
              result);
      globfree(&paths);
      return -1;
   }

   *total = 0;
   for (size_t i = 0; i < paths.gl_pathc; ++i) {
      uint64_t node_bytes;

      if (read_u64_file(paths.gl_pathv[i], &node_bytes) != 0) {
         fprintf(stderr,
                 "Could not read %s: %s\n",
                 paths.gl_pathv[i],
                 strerror(errno));
         globfree(&paths);
         return -1;
      }
      if (UINT64_MAX - *total < node_bytes) {
         fprintf(stderr, "The reported EPC total is too large.\n");
         globfree(&paths);
         return -1;
      }
      *total += node_bytes;
   }
   globfree(&paths);

   if (*total == 0) {
      fprintf(stderr, "The kernel reported zero bytes of EPC.\n");
      return -1;
   }
   return 0;
}

static int
find_misc_minor(const char *device_name, unsigned int *minor)
{
   FILE        *file = fopen("/proc/misc", "r");
   unsigned int candidate;
   char         name[128];

   if (file == NULL) {
      return -1;
   }
   while (fscanf(file, "%u %127s", &candidate, name) == 2) {
      if (strcmp(name, device_name) == 0) {
         fclose(file);
         *minor = candidate;
         return 0;
      }
   }
   fclose(file);
   errno = ENODEV;
   return -1;
}

static int
open_temporary_vepc_node(void)
{
   unsigned int minor;
   char         directory[] = "/dev/needledb-sgx-vepc.XXXXXX";
   char         path[PATH_MAX];
   int          fd = -1;
   int          saved_errno;

   if (geteuid() != 0) {
      errno = EACCES;
      return -1;
   }
   if (find_misc_minor("sgx_vepc", &minor) != 0) {
      return -1;
   }
   if (mkdtemp(directory) == NULL) {
      return -1;
   }
   if (snprintf(path, sizeof(path), "%s/sgx_vepc", directory)
       >= (int)sizeof(path)) {
      rmdir(directory);
      errno = ENAMETOOLONG;
      return -1;
   }
   if (mknod(path, S_IFCHR | S_IRUSR | S_IWUSR, makedev(10, minor)) != 0) {
      saved_errno = errno;
      rmdir(directory);
      errno = saved_errno;
      return -1;
   }

   fd            = open(path, O_RDWR | O_CLOEXEC);
   saved_errno   = errno;
   (void)unlink(path);
   (void)rmdir(directory);
   errno = saved_errno;
   return fd;
}

static int
open_vepc(const char *device)
{
   int fd = open(device, O_RDWR | O_CLOEXEC);

   if (fd >= 0) {
      return fd;
   }

   int original_errno = errno;
   if (strcmp(device, DEFAULT_VEPC_DEVICE) == 0 && original_errno == ENOENT) {
      fd = open_temporary_vepc_node();
      if (fd >= 0) {
         return fd;
      }
   }

   fprintf(stderr, "Could not open %s: %s\n", device, strerror(errno));
   if (strcmp(device, DEFAULT_VEPC_DEVICE) == 0) {
      fprintf(stderr,
              "The SGX vEPC device must be registered in /proc/misc. "
              "Run this utility with sudo if its /dev node is absent or "
              "not accessible.\n");
   }
   return -1;
}

static void
sigbus_handler(int signal_number)
{
   if (can_recover_sigbus) {
      siglongjmp(sigbus_env, 1);
   }
   _exit(128 + signal_number);
}

static void
stop_handler(int signal_number)
{
   pid_t process_group;

   stop_signal = signal_number;
   process_group = (pid_t)child_process_group;
   if (process_group > 0) {
      (void)kill(-process_group, signal_number);
   }
}

static int
install_handler(int signal_number, void (*handler)(int))
{
   struct sigaction action = {0};

   action.sa_handler = handler;
   sigemptyset(&action.sa_mask);
   action.sa_flags = 0;
   return sigaction(signal_number, &action, NULL);
}

static int
touch_epc_pages(void *mapping, uint64_t bytes, uint64_t page_size)
{
   volatile uint64_t next_progress = PROGRESS_STEP;

   fault_offset = 0;
   if (sigsetjmp(sigbus_env, 1) != 0) {
      can_recover_sigbus = 0;
      fprintf(stderr,
              "vEPC allocation failed with SIGBUS after %.3Lf GiB "
              "(offset=%" PRIu64 ").\n",
              (long double)fault_offset / (long double)GIB,
              fault_offset);
      return -1;
   }

   can_recover_sigbus = 1;
   for (fault_offset = 0; fault_offset < bytes; fault_offset += page_size) {
      ((volatile unsigned char *)mapping)[fault_offset] = 0;

      uint64_t completed = fault_offset + page_size;
      if (completed >= next_progress || completed == bytes) {
         printf("EPC_RESERVE_PROGRESS reserved_bytes=%" PRIu64
                " reserved_gib=%.3Lf\n",
                completed,
                (long double)completed / (long double)GIB);
         fflush(stdout);
         while (next_progress <= completed
                && UINT64_MAX - next_progress >= PROGRESS_STEP) {
            next_progress += PROGRESS_STEP;
         }
      }
      if (stop_signal != 0) {
         can_recover_sigbus = 0;
         return -2;
      }
   }
   can_recover_sigbus = 0;
   return 0;
}

static int
verify_epc_pages(void     *mapping,
                 uint64_t  bytes,
                 uint64_t  page_size,
                 uint64_t *verified_bytes)
{
   volatile unsigned char checksum = 0;

   *verified_bytes = 0;
   fault_offset = 0;
   if (sigsetjmp(sigbus_env, 1) != 0) {
      can_recover_sigbus = 0;
      *verified_bytes = fault_offset;
      return -1;
   }

   can_recover_sigbus = 1;
   for (fault_offset = 0; fault_offset < bytes; fault_offset += page_size) {
      checksum ^= ((volatile unsigned char *)mapping)[fault_offset];
   }
   can_recover_sigbus = 0;
   *verified_bytes = bytes;

   /* Keep the volatile reads observable without changing the reserved pages. */
   (void)checksum;
   return 0;
}

static void
restore_default_signal(int signal_number)
{
   struct sigaction action = {0};

   action.sa_handler = SIG_DFL;
   sigemptyset(&action.sa_mask);
   (void)sigaction(signal_number, &action, NULL);
}

static int
run_command(char **command)
{
   pid_t child = fork();
   int   status;

   if (child < 0) {
      fprintf(stderr, "Could not fork the monitored command: %s\n", strerror(errno));
      return 1;
   }
   if (child == 0) {
      (void)setpgid(0, 0);
      restore_default_signal(SIGBUS);
      restore_default_signal(SIGINT);
      restore_default_signal(SIGTERM);
      restore_default_signal(SIGHUP);
      execvp(command[0], command);
      fprintf(stderr, "Could not execute %s: %s\n", command[0], strerror(errno));
      _exit(errno == ENOENT ? 127 : 126);
   }

   (void)setpgid(child, child);
   child_process_group = child;
   while (waitpid(child, &status, 0) < 0) {
      if (errno == EINTR) {
         continue;
      }
      fprintf(stderr, "Could not wait for the monitored command: %s\n", strerror(errno));
      child_process_group = -1;
      return 1;
   }
   child_process_group = -1;

   if (WIFEXITED(status)) {
      return WEXITSTATUS(status);
   }
   if (WIFSIGNALED(status)) {
      return 128 + WTERMSIG(status);
   }
   return 1;
}

int
main(int argc, char **argv)
{
   const char *device = DEFAULT_VEPC_DEVICE;
   long double leave_gib = 0;
   long double reserve_gib = 0;
   bool        have_leave = false;
   bool        have_reserve = false;
   bool        dry_run = false;
   int         command_index = argc;

   for (int i = 1; i < argc; ++i) {
      if (strcmp(argv[i], "--") == 0) {
         command_index = i + 1;
         break;
      }
      if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
         usage(stdout, argv[0]);
         return 0;
      }
      if (strcmp(argv[i], "--dry-run") == 0) {
         dry_run = true;
         continue;
      }
      if (strcmp(argv[i], "--leave-gib") == 0
          || strcmp(argv[i], "--reserve-gib") == 0
          || strcmp(argv[i], "--device") == 0) {
         if (++i >= argc) {
            fprintf(stderr, "%s requires an argument.\n", argv[i - 1]);
            usage(stderr, argv[0]);
            return 2;
         }
         if (strcmp(argv[i - 1], "--device") == 0) {
            device = argv[i];
         } else if (strcmp(argv[i - 1], "--leave-gib") == 0) {
            if (parse_gib(argv[i], &leave_gib) != 0) {
               fprintf(stderr, "Invalid --leave-gib value: %s\n", argv[i]);
               return 2;
            }
            have_leave = true;
         } else {
            if (parse_gib(argv[i], &reserve_gib) != 0) {
               fprintf(stderr, "Invalid --reserve-gib value: %s\n", argv[i]);
               return 2;
            }
            have_reserve = true;
         }
         continue;
      }

      fprintf(stderr, "Unknown argument: %s\n", argv[i]);
      usage(stderr, argv[0]);
      return 2;
   }

   if (have_leave == have_reserve) {
      fprintf(stderr, "Specify exactly one of --leave-gib and --reserve-gib.\n");
      usage(stderr, argv[0]);
      return 2;
   }

   uint64_t total_bytes;
   uint64_t reserve_bytes;
   uint64_t requested_bytes;
   long     system_page_size = sysconf(_SC_PAGESIZE);

   if (system_page_size <= 0) {
      fprintf(stderr, "Could not determine the system page size.\n");
      return 1;
   }
   if (read_total_epc_bytes(&total_bytes) != 0) {
      return 1;
   }
   if (gib_to_bytes(have_leave ? leave_gib : reserve_gib,
                    &requested_bytes)
       != 0) {
      fprintf(stderr, "The requested EPC size is too large.\n");
      return 2;
   }

   requested_bytes -= requested_bytes % (uint64_t)system_page_size;
   if (have_leave) {
      if (requested_bytes >= total_bytes) {
         fprintf(stderr,
                 "--leave-gib must be smaller than the %.3Lf GiB EPC total.\n",
                 (long double)total_bytes / (long double)GIB);
         return 2;
      }
      reserve_bytes = total_bytes - requested_bytes;
   } else {
      if (requested_bytes >= total_bytes) {
         fprintf(stderr,
                 "--reserve-gib must be smaller than the %.3Lf GiB EPC total.\n",
                 (long double)total_bytes / (long double)GIB);
         return 2;
      }
      reserve_bytes = requested_bytes;
   }
   reserve_bytes -= reserve_bytes % (uint64_t)system_page_size;

   uint64_t target_leave_bytes = total_bytes - reserve_bytes;
   printf("EPC_RESERVE_PLAN total_bytes=%" PRIu64
          " total_gib=%.3Lf reserve_bytes=%" PRIu64
          " reserve_gib=%.3Lf target_leave_bytes=%" PRIu64
          " target_leave_gib=%.3Lf\n",
          total_bytes,
          (long double)total_bytes / (long double)GIB,
          reserve_bytes,
          (long double)reserve_bytes / (long double)GIB,
          target_leave_bytes,
          (long double)target_leave_bytes / (long double)GIB);
   fflush(stdout);

   if (dry_run) {
      return 0;
   }
   if (reserve_bytes > SIZE_MAX) {
      fprintf(stderr, "The reservation does not fit in this process's address space.\n");
      return 1;
   }

   if (install_handler(SIGBUS, sigbus_handler) != 0
       || install_handler(SIGINT, stop_handler) != 0
       || install_handler(SIGTERM, stop_handler) != 0
       || install_handler(SIGHUP, stop_handler) != 0) {
      fprintf(stderr, "Could not install signal handlers: %s\n", strerror(errno));
      return 1;
   }

   int fd = open_vepc(device);
   if (fd < 0) {
      return 1;
   }
   void *mapping = mmap(NULL,
                        (size_t)reserve_bytes,
                        PROT_READ | PROT_WRITE,
                        MAP_SHARED,
                        fd,
                        0);
   int saved_errno = errno;
   close(fd);
   errno = saved_errno;
   if (mapping == MAP_FAILED) {
      fprintf(stderr,
              "Could not map %.3Lf GiB from %s: %s\n",
              (long double)reserve_bytes / (long double)GIB,
              device,
              strerror(errno));
      return 1;
   }

   int touch_status = touch_epc_pages(mapping,
                                      reserve_bytes,
                                      (uint64_t)system_page_size);
   if (touch_status != 0) {
      printf("EPC_RESERVE_RELEASING reserved_before_failure_bytes=%" PRIu64 "\n",
             fault_offset);
      fflush(stdout);
      munmap(mapping, (size_t)reserve_bytes);
      return touch_status == -2 ? 128 + stop_signal : 1;
   }

   printf("EPC_RESERVE_READY reserved_bytes=%" PRIu64
          " reserved_gib=%.3Lf target_leave_bytes=%" PRIu64
          " target_leave_gib=%.3Lf\n",
          reserve_bytes,
          (long double)reserve_bytes / (long double)GIB,
          target_leave_bytes,
          (long double)target_leave_bytes / (long double)GIB);
   fflush(stdout);

   int command_status = 0;
   if (command_index < argc) {
      command_status = run_command(&argv[command_index]);
   } else {
      printf("Holding the EPC reservation; press Ctrl-C to release it.\n");
      fflush(stdout);
      while (stop_signal == 0) {
         pause();
      }
      command_status = 128 + stop_signal;
   }

   uint64_t verified_bytes = 0;
   int verify_status = verify_epc_pages(mapping,
                                        reserve_bytes,
                                        (uint64_t)system_page_size,
                                        &verified_bytes);
   printf("EPC_RESERVE_VERIFY expected_bytes=%" PRIu64
          " verified_bytes=%" PRIu64 " unchanged=%d\n",
          reserve_bytes,
          verified_bytes,
          verify_status == 0 && verified_bytes == reserve_bytes);
   fflush(stdout);
   if (verify_status != 0 && command_status == 0) {
      command_status = 1;
   }

   printf("EPC_RESERVE_RELEASING reserved_bytes=%" PRIu64 "\n", reserve_bytes);
   fflush(stdout);
   if (munmap(mapping, (size_t)reserve_bytes) != 0) {
      fprintf(stderr, "Could not release the vEPC mapping: %s\n", strerror(errno));
      return 1;
   }
   printf("EPC_RESERVE_RELEASED reserved_bytes=%" PRIu64 "\n", reserve_bytes);
   fflush(stdout);
   return command_status;
}
