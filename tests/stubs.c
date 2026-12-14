/* SPDX-License-Identifier: MIT */
/* Stand-ins for the collectd daemon functions the plugin calls, recording
 * what it dispatched and logged. Only symbols the unit binary needs. */
#include "collectd.h"

#include "configfile.h"
#include "plugin.h"

#include <stdarg.h>
#include <string.h>

#include "unit.h"

stub_dispatch_t stub_dispatches[STUB_MAX];
int stub_dispatches_num;
int stub_log_counts[8];

void stub_reset(void) {
  stub_dispatches_num = 0;
  memset(stub_log_counts, 0, sizeof(stub_log_counts));
}

void plugin_log(int level, const char *format, ...) {
  va_list ap;
  if (level >= 0 && level < 8)
    stub_log_counts[level]++;
  if (getenv("UNIT_VERBOSE") == NULL)
    return;
  va_start(ap, format);
  vfprintf(stderr, format, ap);
  va_end(ap);
  fputc('\n', stderr);
}

/* A slice of collectd's types.db, enough for the tests. */
static data_source_t ds_gauge[] = {{"value", DS_TYPE_GAUGE, 0, NAN}};
static data_source_t ds_derive[] = {{"value", DS_TYPE_DERIVE, 0, NAN}};
static data_source_t ds_counter[] = {{"value", DS_TYPE_COUNTER, 0, NAN}};
static data_source_t ds_octets[] = {{"rx", DS_TYPE_DERIVE, 0, NAN},
                                    {"tx", DS_TYPE_DERIVE, 0, NAN}};
static data_set_t stub_types[] = {
    {"gauge", 1, ds_gauge},      {"memory", 1, ds_gauge},
    {"uptime", 1, ds_gauge},     {"percent", 1, ds_gauge},
    {"derive", 1, ds_derive},    {"counter", 1, ds_counter},
    {"if_octets", 2, ds_octets}, {"signal_power", 1, ds_gauge}};

const data_set_t *plugin_get_ds(const char *name) {
  for (size_t i = 0; i < sizeof(stub_types) / sizeof(stub_types[0]); i++)
    if (strcmp(stub_types[i].type, name) == 0)
      return &stub_types[i];
  return NULL;
}

int plugin_dispatch_values(value_list_t const *vl) {
  const data_set_t *ds = plugin_get_ds(vl->type);
  stub_dispatch_t *d;
  if (stub_dispatches_num >= STUB_MAX || ds == NULL || vl->values_len != 1)
    return -1;
  d = &stub_dispatches[stub_dispatches_num++];
  snprintf(d->plugin, sizeof(d->plugin), "%s", vl->plugin);
  snprintf(d->plugin_instance, sizeof(d->plugin_instance), "%s",
           vl->plugin_instance);
  snprintf(d->type, sizeof(d->type), "%s", vl->type);
  snprintf(d->type_instance, sizeof(d->type_instance), "%s", vl->type_instance);
  const value_t *value = &vl->values[0];
  d->gauge = value->gauge;
  d->derive = (long long)value->derive;
  d->counter = (unsigned long long)value->counter;
  return 0;
}

cdtime_t stub_interval = TIME_T_TO_CDTIME_T_STATIC(10);

cdtime_t plugin_get_interval(void) { return stub_interval; }

void daemon_log(int level, const char *format, ...) {
  (void)format;
  if (level >= 0 && level < 8)
    stub_log_counts[level]++;
}

/* Pulled in by common.c; the plugin never calls it. */
gauge_t *uc_get_rate(const data_set_t *ds, const value_list_t *vl) {
  (void)ds;
  (void)vl;
  abort();
}

/* Config and registration run against real collectd in the integration
 * test; unit tests never reach them. */
/* tests/bench.c brings working ones. */
#ifndef STUBS_REAL_CONFIG
int cf_util_get_string(const oconfig_item_t *ci, char **ret_string) {
  (void)ci;
  (void)ret_string;
  abort();
}
int cf_util_get_int(const oconfig_item_t *ci, int *ret_value) {
  (void)ci;
  (void)ret_value;
  abort();
}
int cf_util_get_cdtime(const oconfig_item_t *ci, cdtime_t *ret_value) {
  (void)ci;
  (void)ret_value;
  abort();
}
#endif

int plugin_register_complex_config(const char *type,
                                   int (*callback)(oconfig_item_t *)) {
  (void)type;
  (void)callback;
  return 0;
}
int plugin_register_init(const char *name, plugin_init_cb callback) {
  (void)name;
  (void)callback;
  return 0;
}
int plugin_register_shutdown(const char *name, plugin_shutdown_cb callback) {
  (void)name;
  (void)callback;
  return 0;
}
int plugin_register_complex_read(const char *group, const char *name,
                                 plugin_read_cb callback, cdtime_t interval,
                                 user_data_t const *user_data) {
  (void)group;
  (void)name;
  (void)callback;
  (void)interval;
  (void)user_data;
  return 0;
}

int plugin_thread_create(pthread_t *thread, void *(*start_routine)(void *),
                         void *arg, char const *name) {
  (void)thread;
  (void)start_routine;
  (void)arg;
  (void)name;
  return ENOSYS;
}
