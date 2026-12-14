/* SPDX-License-Identifier: MIT */
#ifndef REAL_CONFIG_H
#define REAL_CONFIG_H

#include "liboconfig/oconfig.h"

/* Sets it to the item KEY "VALUE" (no value when NULL) and gives it
 * children_num zeroed children; returns them. */
oconfig_item_t *item(oconfig_item_t *it, const char *key, const char *value,
                     int children_num);

/* Sets it to <Value [name]> Path ... [Type ...] [TypeInstance ...]. */
void value_item(oconfig_item_t *it, const char *name, const char *path,
                const char *type, const char *type_instance);

#endif
