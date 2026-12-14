/* SPDX-License-Identifier: MIT */
/* Config helpers for the programs that configure the plugin for real
 * (tests/bench.c, tests/fuzz_reply.c); compile them with
 * -DSTUBS_REAL_CONFIG so tests/stubs.c leaves these out. */
#include "collectd.h"

#include "configfile.h"

#include "real_config.h"

/* Working versions of collectd's config helpers (tests/stubs.c has
 * aborting ones for the unit tests). */
/* The only value of ci, if it has that type. */
static const oconfig_value_t *only_value(const oconfig_item_t *ci, int type) {
  const oconfig_value_t *v = ci->values;
  return ci->values_num == 1 && v->type == type ? v : NULL;
}
int cf_util_get_string(const oconfig_item_t *ci, char **ret_string) {
  const oconfig_value_t *v = only_value(ci, OCONFIG_TYPE_STRING);
  if (v == NULL)
    return -1;
  *ret_string = strdup(v->value.string);
  return *ret_string != NULL ? 0 : -1;
}
int cf_util_get_int(const oconfig_item_t *ci, int *ret_value) {
  const oconfig_value_t *v = only_value(ci, OCONFIG_TYPE_NUMBER);
  if (v == NULL)
    return -1;
  *ret_value = (int)v->value.number;
  return 0;
}
int cf_util_get_cdtime(const oconfig_item_t *ci, cdtime_t *ret_value) {
  const oconfig_value_t *v = only_value(ci, OCONFIG_TYPE_NUMBER);
  if (v == NULL)
    return -1;
  *ret_value = DOUBLE_TO_CDTIME_T(v->value.number);
  return 0;
}

/* A config item KEY "VALUE" with children (a block when it has any). */
oconfig_item_t *item(oconfig_item_t *it, const char *key, const char *value,
                     int children_num) {
  memset(it, 0, sizeof(*it));
  it->key = (char *)key;
  if (value != NULL) {
    oconfig_value_t *v = calloc(1, sizeof(*v));
    *v = (oconfig_value_t){.value = {.string = (char *)value},
                           .type = OCONFIG_TYPE_STRING};
    it->values = v;
    it->values_num = 1;
  }
  if (children_num > 0)
    it->children = calloc((size_t)children_num, sizeof(*it->children));
  it->children_num = children_num;
  return it->children;
}

/* <Value [name]> Path ... [Type ...] [TypeInstance ...] </Value> */
void value_item(oconfig_item_t *it, const char *name, const char *path,
                const char *type, const char *type_instance) {
  int n = 1 + (type != NULL) + (type_instance != NULL);
  oconfig_item_t *c = item(it, "Value", name, n);
  item(c++, "Path", path, 0);
  if (type != NULL)
    item(c++, "Type", type, 0);
  if (type_instance != NULL)
    item(c, "TypeInstance", type_instance, 0);
}
