/* SPDX-License-Identifier: MIT */
/* Minimal test harness shared by tests/unit.c and tests/stubs.c. */
#ifndef UNIT_H
#define UNIT_H

#include <stdio.h>

extern int unit_failures;

#define EXPECT(cond)                                                           \
  do {                                                                         \
    if (!(cond)) {                                                             \
      fprintf(stderr, "%s:%d: %s: expected %s\n", __FILE__, __LINE__,          \
              __func__, #cond);                                                \
      unit_failures++;                                                         \
    }                                                                          \
  } while (0)

/* Records of the collectd calls the plugin made, filled by tests/stubs.c. */
#define STUB_MAX 512
typedef struct {
  char plugin[128], plugin_instance[128], type[128], type_instance[128];
  double gauge;
  long long derive;
  unsigned long long counter;
} stub_dispatch_t;

extern stub_dispatch_t stub_dispatches[STUB_MAX];
extern int stub_dispatches_num;
extern int stub_log_counts[8]; /* by LOG_ level */
void stub_reset(void);

/* tests/unit_path.c */
void path_syntax_tests(void);

#endif
