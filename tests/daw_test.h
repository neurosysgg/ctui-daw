#ifndef DAW_TEST_H
#define DAW_TEST_H

/* the suites' assert / summary pair (ctui-mus's mus_test.h shape): the
 * engine's tests link no ctui */

#include <stdio.h>

static int daw_test_pass = 0;
static int daw_test_fail = 0;

#define DAW_TEST_ASSERT(cond, ...)                                             \
  do {                                                                         \
    if (cond) {                                                                \
      daw_test_pass++;                                                         \
      printf("  ok  " __VA_ARGS__);                                            \
      printf("\n");                                                            \
    } else {                                                                   \
      daw_test_fail++;                                                         \
      printf("FAIL  " __VA_ARGS__);                                            \
      printf("  (%s:%d)\n", __FILE__, __LINE__);                               \
    }                                                                          \
  } while (0)

static inline int daw_test_summary(void) {
  printf("%d passed, %d failed\n", daw_test_pass, daw_test_fail);
  return daw_test_fail == 0 ? 0 : 1;
}

#endif
