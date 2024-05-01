#ifdef ASSERT_EQUAL
#undef ASSERT_EQUAL
#endif

#ifdef ASSERT_NOT_EQUAL
#undef ASSERT_NOT_EQUAL
#endif

#ifdef ASSERT_TRUE
#undef ASSERT_TRUE
#endif

#ifdef ASSERT_FALSE
#undef ASSERT_FALSE
#endif

#ifdef ASSERT_NOT_NULL
#undef ASSERT_NOT_NULL
#endif

#ifdef ASSERT_NULL
#undef ASSERT_NULL
#endif


#define ASSERT_EQUAL(arg1, arg2, ...)                                                \
  do {                                                                               \
     if ((arg1) != (arg2)) {                                                         \
        platform_default_log("assertion failed in %s at %d\n", __func__, __LINE__);  \
        platform_assert(0);                                                          \
     }                                                                               \
  } while (0)                                                                        \

#define ASSERT_NOT_EQUAL(arg1, arg2, ...)                                                \
  do {                                                                               \
     if ((arg1) == (arg2)) {                                                         \
        platform_default_log("assertion failed in %s at %d\n", __func__, __LINE__);  \
        platform_assert(0);                                                          \
     }                                                                               \
  } while (0)                                                                        \


#define ASSERT_TRUE(exp, ...)                                                        \
  do {                                                                               \
     if (!(exp)) {                                                                   \
        platform_default_log("assertion failed in %s at %d\n", __func__, __LINE__);  \
        platform_assert(0);                                                          \
     }                                                                               \
  } while (0)                                                                        \

#define ASSERT_NOT_NULL(exp)                                                         \
  do {                                                                               \
     if ((exp) == NULL) {                                                            \
        platform_default_log("assertion failed in %s at %d\n", __func__, __LINE__);  \
        platform_assert(0);                                                          \
     }                                                                               \
  } while (0)                                                                        \

#define ASSERT_FALSE(exp)                                                            \
  do {                                                                               \
     if ((exp)) {                                                                    \
        platform_default_log("assertion failed in %s at %d\n", __func__, __LINE__);  \
        platform_assert(0);                                                          \
     }                                                                               \
  } while (0)                                                                        \


#define ASSERT_NULL(exp)                                                             \
  do {                                                                               \
     if ((exp) != NULL) {                                                            \
        platform_default_log("assertion failed in %s at %d\n", __func__, __LINE__);  \
        platform_assert(0);                                                          \
     }                                                                               \
  } while (0)                                                                        \


