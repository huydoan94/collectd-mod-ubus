/**
 * collectd - src/utils/ubus_path/ubus_path.h
 * SPDX-License-Identifier: MIT
 *
 * Copyright (C) 2026  collectd-mod-ubus contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 *
 * Parses the key paths of the ubus plugin: dot-separated keys plus the
 * key, index and wildcard parts of jsonfilter's syntax, for example
 * memory.free, clients.*.signal or @["hostapd.phy1-ap0"][*].signal, and
 * marks naming the lookup that renames a wildcard's key, as in
 * *.*{names.name}.signal.
 **/

#ifndef UTILS_UBUS_PATH_H
#define UTILS_UBUS_PATH_H 1

#include <stddef.h>

typedef enum {
  UBUS_PATH_KEY,   /* a table key, or an array index when all digits */
  UBUS_PATH_INDEX, /* [N]: array element N only */
  UBUS_PATH_ANY,   /* "*": every key or element */
} ubus_path_kind_t;

typedef struct {
  ubus_path_kind_t kind;
  char *key;  /* the key; for UBUS_PATH_INDEX its decimal text; "*" */
  long index; /* UBUS_PATH_INDEX only */
  char *map;  /* UBUS_PATH_ANY only: "query.lookup" of its mark, or NULL */
} ubus_path_step_t;

typedef struct {
  ubus_path_step_t *steps;
  size_t steps_num;
  size_t wildcards; /* number of UBUS_PATH_ANY steps */
} ubus_path_t;

/* Longest key a quoted string may hold after unescaping, as in jsonfilter. */
#define UBUS_PATH_STRING_MAX 127

/* Parses str into path. Returns 0, or -1 with a message such as
 * "unterminated string at offset 1" in err (always terminated when
 * err_size > 0). path is empty after a failure; free it either way. */
int ubus_path_parse(ubus_path_t *path, const char *str, char *err,
                    size_t err_size);

/* Like ubus_path_parse(), for the part of a value's path below its query's
 * Path: an "@" or "$" prefix is an error. */
int ubus_path_parse_leaf(ubus_path_t *path, const char *str, char *err,
                         size_t err_size);

/* Copies the steps of root, then those of leaf, into dst. Returns 0, or -1
 * when out of memory (dst is then empty). Free dst either way. */
int ubus_path_concat(ubus_path_t *dst, const ubus_path_t *root,
                     const ubus_path_t *leaf);

void ubus_path_free(ubus_path_t *path);

#endif /* UTILS_UBUS_PATH_H */
