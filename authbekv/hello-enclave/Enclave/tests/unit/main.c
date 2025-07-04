/* Copyright 2011-2021 Bas van den Berg
 * Copyright 2021 VMware, Inc.
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>

#define CTEST_MAIN

#include <setjmp.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>

#include "util.h"
#include "ctest.h"

#define MSG_SIZE 4096

static size_t      ctest_errorsize;
static char       *ctest_errormsg;
static char        ctest_errorbuffer[MSG_SIZE];
static jmp_buf     ctest_err;
static int         color_output  = 1;
static const char *suite_name    = NULL;
static const char *testcase_name = NULL;

typedef int (*ctest_filter_func)(struct ctest *);

/*
 * Global handles to command-line args are provided so that we can access
 * argc/argv indirectly thru these global variables inside setup methods.
 */
int          Ctest_argc = 0;
const char **Ctest_argv = NULL;

CTEST(suite, test) {}

int
ctest_main(int argc, const char *argv[]);

void
ctest_usage(const char *progname, int program_is_unit_test);

static int
ctest_process_args(const int    argc,
                   const char  *argv[],
                   int          program_is_unit_test,
                   const char **suite_name,
                   const char **testcase_name);

int
ctest_is_unit_test(const char *argv0);

static int
suite_all(struct ctest *t);

static int
suite_filter(struct ctest *t);

static int
testcase_filter(struct ctest *t);

/*
 * ---------------------------------------------------------------------------
 * CTest main():
 * ---------------------------------------------------------------------------
 */
int
sgx_test_main(int argc, const char *argv[])
{
   int result = ctest_main(argc, argv);
   return result;
}

/*
 * ---------------------------------------------------------------------------
 * ctest_main():
 * ---------------------------------------------------------------------------
 */
__attribute__((no_sanitize_address)) int
ctest_main(int argc, const char *argv[])
{
   platform_default_log("ctest_main is called\n");
   static int               num_ok   = 0;
   static int               num_fail = 0;
   static int               num_skip = 0;
   static int               idx      = 1;
   static ctest_filter_func filter   = suite_all;

   int program_is_unit_test = ctest_is_unit_test(argv[0]);

   int print_list = 0; // Are we processing --list arg?

   // Process --help | --list arg up-front, before processing other variations.
   if ((argc >= 2)) {
      if (strcmp(argv[1], "--help") == 0) {
         ctest_usage(argv[0], program_is_unit_test);
         return num_fail;
      } else if (strcmp(argv[1], "--list") == 0) {
         print_list = 1;
      }
   }

   platform_default_log("before ctest_process_args\n");
   // Establish test-suite and test-case name filters
   int num_filter_args = ctest_process_args(
      argc, argv, program_is_unit_test, &suite_name, &testcase_name);
   platform_default_log("after ctest_process_args\n");
   if (num_filter_args < 0) {
      platform_default_log("Incorrect usage. \n");
      ctest_usage(argv[0], program_is_unit_test);
      return num_fail;
   }

   // Reset global argument related variables. These will be used in some
   // unit-tests to extract any --<config params> provided on the command-line,
   // using the config_parse() interface. Here, we want argv to point to just
   // the --<config params> args, if any.
   // NOTE: "-1", "+1" below is to move past argv[0], the binary name.
   Ctest_argc = (argc - num_filter_args - 1);
   Ctest_argv = (argv + 1);

   // Setup filter function depending on the way the program is being invoked
   if (program_is_unit_test) {
      if (suite_name != NULL) {
         filter = suite_filter;
      }
   } else if (testcase_name != NULL) {
      filter = testcase_filter;
   }

   color_output = 0;

   // Fabricate placeholder begin / end test suite marker
   struct ctest *ctest_begin = &CTEST_IMPL_TNAME(suite, test);
   struct ctest *ctest_end   = &CTEST_IMPL_TNAME(suite, test);

   // find begin and end of section by comparing magics
   while (1) {
      struct ctest *t = ctest_begin - 1;
      if (t->magic != CTEST_IMPL_MAGIC) {
         break;
      }
      ctest_begin--;
   }
   while (1) {
      struct ctest *t = ctest_end + 1;
      if (t->magic != CTEST_IMPL_MAGIC) {
         break;
      }
      ctest_end++;
   }
   ctest_end++; // end after last one

   if (print_list) {
      platform_default_log("test list is not supported\n");
      return 0;
   }
   static struct ctest *test;

   // Establish count of # of test-suites & test cases we will run (next).
   static int  total           = 0;
   static int  num_suites      = 0;
   const char *curr_suite_name = "";
   for (test = ctest_begin; test != ctest_end; test++) {
      if (test == &CTEST_IMPL_TNAME(suite, test)) {
         continue;
      }

      if (filter(test)) {
         if (strcmp(test->ssname, curr_suite_name)) {
            curr_suite_name = test->ssname;
            num_suites++;
         }
         total++; // Counts total # of test cases to run.
      }
   }

   // If we are running a standalone unit-test, register suite's name
   if (!suite_name && (num_suites == 1)) {
      suite_name = curr_suite_name;
   }
   platform_default_log("Running %d CTests, suite name '%s', test case '%s'.\n",
          num_suites,
          (suite_name ? suite_name : "all"),
          (testcase_name ? testcase_name : "all"));

   /*
    * ------------------------------------------------------------------
    * Main driver loop: Plough through the list of candidate test suite
    * names. And execute qualifying test cases in each suite.
    * ------------------------------------------------------------------
    */
   for (test = ctest_begin; test != ctest_end; test++) {
      if (test == &CTEST_IMPL_TNAME(suite, test)) {
         continue;
      }
      if (filter(test)) {
         ctest_errorbuffer[0] = 0;
         ctest_errorsize      = MSG_SIZE - 1;
         ctest_errormsg       = ctest_errorbuffer;

         platform_default_log("TEST %d/%d %s:%s \n", idx, total, test->ssname, test->ttname);

         // Skip test cases that should be skipped.
         if (test->skip) {
            platform_default_log("[SKIPPED]\n");
            num_skip++;
         } else {
            int result = setjmp(ctest_err);
            if (result == 0) {
               if (test->setup && *test->setup) {
                  (*test->setup)(test->data);
               }
               if (test->data) {
                  test->run.unary(test->data);
               } else {
                  test->run.nullary();
               }
               if (test->teardown && *test->teardown)
                  (*test->teardown)(test->data);
                  // if we got here it's ok
               platform_default_log("[OK]\n");
               num_ok++;
            } else {
               platform_default_log("[FAIL]\n");
               num_fail++;
            }
            if (ctest_errorsize != MSG_SIZE - 1) {
               platform_default_log("%s\n", ctest_errorbuffer);
            }
         }
         idx++;
      }
   }

   char        results[80];
   snprintf(results,
            sizeof(results),
            "RESULTS: %d tests (%d ok, %d failed, %d skipped)\n",
            total,
            num_ok,
            num_fail,
            num_skip);
   platform_default_log(results);
   return num_fail;
}

/*
 * ---------------------------------------------------------------------------
 * Helper Functions.
 * ---------------------------------------------------------------------------
 */
/*
 * ---------------------------------------------------------------------------
 * Identify the name of the program being executed (argv[0]). The usage will
 * vary depending on whether the top-level 'unit_test' or a stand-alone
 * unit-test binary is being invoked.
 *
 * Returns:
 *  1 - If it is 'unit_test'
 *  0 - For all other stand-alone unit-test binaries being invoked.
 * -1 - For any other error / unknown conditions.
 * ---------------------------------------------------------------------------
 */
int
ctest_is_unit_test(const char *argv0)
{
   const char *unit_test_str = "unit_test";
   const int   unit_test_len = strlen(unit_test_str);

   if (!argv0) {
      return -1;
   }

   // If we are running some other standalone program of shorter binary length.
   if (strlen(argv0) < unit_test_len) {
      return 0;
   }

   // Check for match of trailing portion of full binary name with 'unit_test'
   const char *startp = (argv0 + strlen(argv0) - unit_test_len);
   if (strncmp(unit_test_str, startp, unit_test_len) == 0) {
      return 1;
   }

   return 0;
}

/*
 * ---------------------------------------------------------------------------
 * Process the command-line arguments. The main job of this function is to
 * do some blind-parsing of the argc/argv[] and to figure out if:
 *
 * - the last arg is a "<suite-name>" or "<test-case-name>" arg.
 * - or the last-2-args is pair of "<suite-name>" "<test-case-name>" args.
 *
 * Handle the following valid usages:
 *
 * 1. We can invoke the top-level unit_test as follows:
 *
 *   unit_test [ --config-options ]* [ <suite-name> [ <test-case-name> ] ]
 *
 * 2. We can invoke an individual stand-alone unit_test as follows:
 *
 *      sub_unit_test [ --config-options ]* [ <test-case-name> ]
 *
 * This routines handles both cases to identify suite_name and test-case_name.
 *
 * Returns:
 *  # of trailing arguments processed; i.e. identified as either suite-name or
 *  test-name and extracted to output args.
 *  -1, in case of any usage / invocation
 * error.
 * ---------------------------------------------------------------------------
 */
static int
ctest_process_args(const int    argc,
                   const char  *argv[],
                   int          program_is_unit_test,
                   const char **suite_name,    // OUT
                   const char **testcase_name) // OUT
{
   if (argc <= 1) {
      return 0;
   }

   uint64 unused;

   /*
    * If the last arg is a --<arg>, then it's a config option with a value.
    * If last arg is parseable as a number, it's probably a "--config <value>"
    * No need for further processing to extract the "name"-args.
    */
   if ((strncmp(argv[argc - 1], "--", 2) == 0)
       || (try_string_to_uint64(argv[argc - 1], &unused)))
   {
      return 0;
   }

   /*
    * Here, argc >= 2; i.e. we are dealing with either one of these cases:
    *   - bin/unit_test <suite-name>
    *   - bin/unit_test <suite-name> <test-case-name>
    *   - bin/unit/standalone <test-case-name>
    * We expect up to 2 trailing "name"-args to be provided.
    */
   if (program_is_unit_test) {
      *suite_name = argv[argc - 1];
   } else {
      *testcase_name = argv[argc - 1];
   }

   if (argc == 2) {
      // We stripped off 1 "name"-argument from list.
      return 1;
   }

   // It's an error to issue: splinter_test --list <any-string>
   if (!program_is_unit_test && (strcmp(argv[argc - 2], "--list") == 0)) {
      return -1;
   }

   // Here, argc >= 3. If the last-but-one arg is a --<option> ...
   if (strncmp(argv[argc - 2], "--", 2) == 0) {
      /*
       * We stripped off the last one "name"-argument from list.
       * Rest are config options, which can be passed-through.
       */
      return 1;
   }

   // Here, still argc >= 3
   if (program_is_unit_test) {
      /*
       * Separately identify these two cases:
       *   - bin/unit_test <suite-name> <test-case-name>
       *   - bin/unit_test <suite-name>
       */
      if (try_string_to_uint64(argv[argc - 2], &unused)) {
         // We have already extracted the very last arg as suite-name.
         // Penultimate one probably belongs to a config option. We are done.
         return 1;
      }

      // Last pair is now parsed as: <suite-name> <test-case-name>
      *suite_name    = argv[argc - 2];
      *testcase_name = argv[argc - 1];
      return 2;
   } else if (!try_string_to_uint64(argv[argc - 2], &unused)) {
      /*
       * We could not parse the penultimate arg as a number. So, it's probably
       * a string. It's an error to issue:
       *   standalone [ config-options ]* <suite-name> <testcase-name>
       */
      return -1;
   }
   /*
    * We are down to the last case of:
    *   sub_unit-test [ config-options ]* <testcase-name>
    */
   return 1;
}

/*
 * This is a pass-through filter function, selecting all test suites
 * to run.
 */
static int
suite_all(struct ctest *t)
{
   (void)t; // fix unused parameter warning
   return 1;
}

/*
 * Function to filter which test case name to run. Currently, we only support
 * an exact match of the test casee name. (Wild-card matching may be
 * considered in the future). User can invoke as follows to just run one
 * test case from a specific suite:
 *
 * $ bin/unit_test splinterdb test_splinterdb_iterator_with_startkey
 */
static int
testcase_filter(struct ctest *t)
{
   if (!testcase_name) {
      return 1;
   }
   return strncmp(testcase_name, t->ttname, strlen(testcase_name)) == 0;
}

/*
 * ---------------------------------------------------------------------------
 * Function to filter suite name to run. Currently, we only support an
 * exact match of the suite-name. (Wild-card matching may be considered
 * in the future). Test case name filtering is implicitly subsumed in
 * this function, so that we need to do only one filter()'ing in outer
 * iteration of test execution loop.
 *
 * User can invoke as follows to just run one suite:
 *  $ bin/unit_test splinterdb
 *
 * User can invoke as follows to just run one test case from a suite:
 *  $ bin/unit_test splinterdb test_splinterdb_iterator_with_startkey
 * ---------------------------------------------------------------------------
 */
static int
suite_filter(struct ctest *t)
{
   int rv = (strncmp(suite_name, t->ssname, strlen(suite_name)) == 0);

   // If suite name itself didn't match, we are done.
   if (!rv)
      return rv;

   // Exact match
   if (strlen(suite_name) != strlen(t->ssname))
     return 0;

   // If user didn't request filtering by test case name, we are done.
   if (!testcase_name)
      return rv;

   rv = testcase_filter(t);
   return rv;
}

/*
 * Generate brief usage information to run CTests.
 */
void
ctest_usage(const char *progname, int program_is_unit_test)
{
   platform_default_log("Usage: %s ", progname);
   if (program_is_unit_test) {
      platform_default_log("[--list [ <suite-name> ] ]\n");
      platform_default_log("Usage: %s "
             "[ --<config options> ]* [ <suite-name> [ <test-case-name> ] ]\n",
             progname);
   } else {
      platform_default_log("[ --list | [ --<config options> ]* <test-case-name> ]\n");
   }
}


/*
 * Implements equality assertion check.
 */
void
assert_equal(intmax_t    exp,
             intmax_t    real,
             const char *caller,
             int         line,
             const char *message,
             ...)
{
   if (exp != real) {
     platform_default_log(message);
     platform_default_log("%s:%d  expected %" PRIdMAX ", got %" PRIdMAX,
			  caller,
			  line,
			  exp,
			  real);
     assert(0);
   }
}

void
assert_not_equal(intmax_t    exp,
                 intmax_t    real,
                 const char *caller,
                 int         line,
                 const char *message,
                 ...)
{
   if ((exp) == (real)) {
      platform_default_log(message);
      platform_default_log("%s:%d  Value should not be %" PRIdMAX, caller, line, real);
      assert(0);
   }
}


void
assert_null(void *real, const char *caller, int line)
{
   if ((real) != NULL) {
      platform_default_log("%s:%d  should be NULL", caller, line);
   }
}

void
assert_not_null(const void *real, const char *caller, int line)
{
   if (real == NULL) {
      platform_default_log("%s:%d  should not be NULL", caller, line);
      assert(0);
   }
}

void
assert_true(int real, const char *caller, int line, const char *message, ...)
{
   if ((real) == 0) {
      platform_default_log(message);
      platform_default_log("%s:%d  should be true", caller, line);
      assert(0);
   }
}

void
assert_false(int real, const char *caller, int line, const char *message, ...)
{
   if ((real) != 0) {
      platform_default_log(message);
      platform_default_log("%s:%d  should be false", caller, line);
      assert(0);
   }
}
