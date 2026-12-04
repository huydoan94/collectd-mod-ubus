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

/* Every message logged since the last stub_reset(), one per line, as
 * "LEVEL message". */
static char stub_log[65536];
static size_t stub_log_len;

void stub_reset(void) {
  stub_dispatches_num = 0;
  memset(stub_log_counts, 0, sizeof(stub_log_counts));
  stub_log_len = 0;
  stub_log[0] = '\0';
}

int stub_logged(int level, const char *text) {
  char prefix[8];
  int n = 0;
  snprintf(prefix, sizeof(prefix), "%d ", level);
  for (const char *line = stub_log; *line != '\0';) {
    const char *end = strchr(line, '\n');
    size_t len = end != NULL ? (size_t)(end - line) : strlen(line);
    char buf[1024];
    snprintf(buf, sizeof(buf), "%.*s", (int)len, line);
    if (strncmp(buf, prefix, strlen(prefix)) == 0 && strstr(buf, text) != NULL)
      n++;
    line += len + (end != NULL ? 1 : 0);
  }
  return n;
}

void plugin_log(int level, const char *format, ...) {
  char msg[1024];
  va_list ap;
  if (level >= 0 && level < 8)
    stub_log_counts[level]++;
  va_start(ap, format);
  vsnprintf(msg, sizeof(msg), format, ap);
  va_end(ap);
  int n = snprintf(stub_log + stub_log_len, sizeof(stub_log) - stub_log_len,
                   "%d %s\n", level, msg);
  if (n > 0 && stub_log_len + (size_t)n < sizeof(stub_log))
    stub_log_len += (size_t)n;
  if (getenv("UNIT_VERBOSE") != NULL)
    fprintf(stderr, "%s\n", msg);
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
  d->interval = vl->interval;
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

/* collectd's config helpers, as src/daemon/configfile.c has them. */
int cf_util_get_string(const oconfig_item_t *ci, char **ret_string) {
  const oconfig_value_t *v = ci->values;
  if (ci->values_num != 1 || v[0].type != OCONFIG_TYPE_STRING) {
    plugin_log(LOG_ERR, "The `%s' option requires exactly one string argument.",
               ci->key);
    return -1;
  }
  char *string = strdup(v[0].value.string);
  if (string == NULL)
    return -1;
  free(*ret_string);
  *ret_string = string;
  return 0;
}

int cf_util_get_int(const oconfig_item_t *ci, int *ret_value) {
  const oconfig_value_t *v = ci->values;
  if (ci->values_num != 1 || v[0].type != OCONFIG_TYPE_NUMBER) {
    plugin_log(LOG_ERR,
               "The `%s' option requires exactly one numeric argument.",
               ci->key);
    return -1;
  }
  *ret_value = (int)v[0].value.number;
  return 0;
}

int cf_util_get_cdtime(const oconfig_item_t *ci, cdtime_t *ret_value) {
  const oconfig_value_t *v = ci->values;
  if (ci->values_num != 1 || v[0].type != OCONFIG_TYPE_NUMBER ||
      v[0].value.number < 0.0) {
    plugin_log(LOG_ERR, "The `%s' option requires one number, not negative.",
               ci->key);
    return -1;
  }
  *ret_value = DOUBLE_TO_CDTIME_T(v[0].value.number);
  return 0;
}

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

stub_read_t stub_reads[STUB_MAX];
int stub_reads_num;

int plugin_register_complex_read(const char *group, const char *name,
                                 plugin_read_cb callback, cdtime_t interval,
                                 user_data_t const *user_data) {
  (void)group;
  if (stub_reads_num >= STUB_MAX)
    return -1;
  stub_read_t *r = &stub_reads[stub_reads_num++];
  snprintf(r->name, sizeof(r->name), "%s", name);
  r->callback = callback;
  r->interval = interval;
  r->data = user_data->data;
  return 0;
}
