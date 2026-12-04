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
  cdtime_t interval;
} stub_dispatch_t;

extern stub_dispatch_t stub_dispatches[STUB_MAX];
extern int stub_dispatches_num;
extern int stub_log_counts[8]; /* by LOG_ level */
void stub_reset(void);
/* How many messages at level contain text, since stub_reset(). */
int stub_logged(int level, const char *text);

/* The read callbacks the plugin registered, in order. */
typedef struct {
  char name[128];
  int (*callback)(user_data_t *);
  cdtime_t interval;
  void *data;
} stub_read_t;
extern stub_read_t stub_reads[STUB_MAX];
extern int stub_reads_num;
extern cdtime_t stub_interval; /* plugin_get_interval() */

#endif
