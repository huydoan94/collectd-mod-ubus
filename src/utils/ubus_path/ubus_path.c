/**
 * collectd - src/utils/ubus_path/ubus_path.c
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
 * Path syntax:
 *   path    = [ "@" | "$" ] steps     ("@"/"$" only when "." or "[" follows)
 *   step    = ( label | "." label | "[" ( "*" | index | string ) "]" )
 *             [ mark ]
 *   label   = characters up to the next ".", "[" or "{"; exactly "*" is the
 *             wildcard
 *   string  = '…' or "…" with jsonfilter's escapes, at most 127 bytes
 *   mark    = "{" query "." lookup "}", only after a wildcard: the key the
 *             wildcard matched is replaced with a name from that lookup
 * Without a prefix the first label has no leading dot. Spaces are allowed
 * just inside brackets. A leaf path (the part of a value's path below its
 * query's Path) takes no prefix.
 **/

#include "utils/ubus_path/ubus_path.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  const char *str;
  size_t pos;
  ubus_path_t *path;
  char *err;
  size_t err_size;
} parser_t;

static int fail(parser_t *p, size_t pos, const char *reason) {
  if (p->err != NULL && p->err_size > 0)
    snprintf(p->err, p->err_size, "%s at offset %zu", reason, pos);
  return -1;
}

/* Appends a step that takes ownership of key. pos is where the step
 * starts, for the error message. */
static int step_add(parser_t *p, ubus_path_kind_t kind, char *key, long index,
                    size_t pos) {
  ubus_path_t *path = p->path;

  if (key == NULL)
    return fail(p, pos, "out of memory");
  ubus_path_step_t *steps =
      realloc(path->steps, (path->steps_num + 1) * sizeof(*steps));
  if (steps == NULL) {
    free(key);
    return fail(p, pos, "out of memory");
  }
  path->steps = steps;
  if (kind == UBUS_PATH_ANY)
    path->wildcards++;
  steps[path->steps_num++] =
      (ubus_path_step_t){.kind = kind, .key = key, .index = index, .map = NULL};
  return 0;
}

/* A dot-form key: everything up to the next ".", "[" or "{". */
static int parse_label(parser_t *p) {
  size_t start = p->pos;
  size_t len = strcspn(p->str + start, ".[{");

  if (len == 0)
    return fail(p, start, "empty key");
  p->pos += len;
  bool any = len == 1 && p->str[start] == '*';
  return step_add(p, any ? UBUS_PATH_ANY : UBUS_PATH_KEY,
                  strndup(p->str + start, len), 0, start);
}

static int hex_value(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  return tolower((unsigned char)c) - 'a' + 10;
}

/* Appends code point code (at most 0xFFFF) as UTF-8. Returns false when it
 * does not fit. */
static bool utf8_put(char *buf, size_t *len, unsigned int code) {
  unsigned char bytes[3];
  size_t n;

  if (code < 0x80) {
    bytes[0] = (unsigned char)code;
    n = 1;
  } else if (code < 0x800) {
    bytes[0] = (unsigned char)(0xC0 | (code >> 6));
    bytes[1] = (unsigned char)(0x80 | (code & 0x3F));
    n = 2;
  } else {
    bytes[0] = (unsigned char)(0xE0 | (code >> 12));
    bytes[1] = (unsigned char)(0x80 | ((code >> 6) & 0x3F));
    bytes[2] = (unsigned char)(0x80 | (code & 0x3F));
    n = 3;
  }
  if (*len + n > UBUS_PATH_STRING_MAX)
    return false;
  memcpy(buf + *len, bytes, n);
  *len += n;
  return true;
}

/* Reads one escape sequence after a backslash at p->pos; sets *code to the
 * character it stands for and *numeric for \u, \x and octal escapes, which
 * are written as UTF-8 like in jsonfilter. Returns -1 when it is invalid. */
static int parse_escape(parser_t *p, unsigned int *code, bool *numeric) {
  const char *in = p->str + p->pos;

  *numeric = true;
  if (in[0] == 'u' || in[0] == 'x') {
    size_t digits = in[0] == 'u' ? 4 : 2;
    *code = 0;
    for (size_t i = 1; i <= digits; i++) {
      if (!isxdigit((unsigned char)in[i]))
        return -1;
      *code = *code * 16 + (unsigned int)hex_value(in[i]);
    }
    p->pos += digits + 1;
    return 0;
  }
  if (in[0] >= '0' && in[0] <= '7') {
    size_t digits = 1;
    while (digits < 3 && in[digits] >= '0' && in[digits] <= '7')
      digits++;
    *code = 0;
    for (size_t i = 0; i < digits; i++)
      *code = *code * 8 + (unsigned int)(in[i] - '0');
    if (*code > 255)
      return -1;
    p->pos += digits;
    return 0;
  }

  *numeric = false;
  switch (in[0]) {
  case 'a':
    *code = '\a';
    break;
  case 'b':
    *code = '\b';
    break;
  case 'e':
    *code = 0x1B;
    break;
  case 'f':
    *code = '\f';
    break;
  case 'n':
    *code = '\n';
    break;
  case 'r':
    *code = '\r';
    break;
  case 't':
    *code = '\t';
    break;
  case 'v':
    *code = '\v';
    break;
  default:
    *code = (unsigned char)in[0];
  }
  p->pos++;
  return 0;
}

/* A quoted key at p->pos; stores the unescaped text in *out. */
static int parse_string(parser_t *p, char **out) {
  char quote = p->str[p->pos];
  size_t start = p->pos;
  char buf[UBUS_PATH_STRING_MAX + 1];
  size_t len = 0;

  p->pos++;
  for (;;) {
    char c = p->str[p->pos];
    unsigned int code = (unsigned char)c;
    bool numeric = false;

    if (c == '\0')
      return fail(p, start, "unterminated string");
    if (c == quote) {
      p->pos++;
      break;
    }
    if (c == '\\') {
      size_t escape = p->pos;
      p->pos++;
      if (p->str[p->pos] == '\0')
        return fail(p, start, "unterminated string");
      if (parse_escape(p, &code, &numeric) != 0)
        return fail(p, escape, "invalid escape");
      if (code == 0)
        return fail(p, escape, "NUL in string");
    } else {
      p->pos++;
    }

    bool fits;
    if (numeric) {
      fits = utf8_put(buf, &len, code);
    } else {
      fits = len < UBUS_PATH_STRING_MAX;
      if (fits)
        buf[len++] = (char)code;
    }
    if (!fits)
      return fail(p, start, "string longer than 127 bytes");
  }

  buf[len] = '\0';
  *out = strdup(buf);
  return 0;
}

static void skip_spaces(parser_t *p) {
  while (p->str[p->pos] == ' ' || p->str[p->pos] == '\t')
    p->pos++;
}

/* "[" ( "*" | index | string ) "]" at p->pos. */
static int parse_bracket(parser_t *p) {
  size_t open = p->pos;
  size_t start;
  ubus_path_kind_t kind;
  char *key = NULL;
  long index = 0;

  p->pos++;
  skip_spaces(p);
  start = p->pos;
  char c = p->str[p->pos];

  if (c == '*') {
    p->pos++;
    kind = UBUS_PATH_ANY;
    key = strdup("*");
  } else if (isdigit((unsigned char)c)) {
    char *end;
    errno = 0;
    index = strtol(p->str + p->pos, &end, 10);
    if (errno != 0 || index > INT_MAX)
      return fail(p, start, "index too large");
    p->pos = (size_t)(end - p->str);
    kind = UBUS_PATH_INDEX;
    key = strndup(p->str + start, p->pos - start);
  } else if (c == '"' || c == '\'') {
    if (parse_string(p, &key) != 0)
      return -1;
    kind = UBUS_PATH_KEY;
  } else if (c == '-' && isdigit((unsigned char)p->str[p->pos + 1])) {
    return fail(p, start, "negative index");
  } else if (c == '\0') {
    return fail(p, open, "missing \"]\"");
  } else {
    return fail(p, start,
                "unsupported expression (only keys, indexes and \"*\")");
  }

  skip_spaces(p);
  if (p->str[p->pos] != ']') {
    free(key);
    if (p->str[p->pos] == '\0')
      return fail(p, open, "missing \"]\"");
    return fail(p, p->pos,
                "unsupported expression (only keys, indexes and \"*\")");
  }
  p->pos++;
  return step_add(p, kind, key, index, start);
}

/* "{" query "." lookup "}" at p->pos, after the step it marks. */
static int parse_mark(parser_t *p) {
  ubus_path_t *path = p->path;
  size_t open = p->pos;
  ubus_path_step_t *step =
      path->steps_num > 0 ? &path->steps[path->steps_num - 1] : NULL;

  if (step == NULL || step->kind != UBUS_PATH_ANY || step->map != NULL)
    return fail(p, open, "a mark needs a \"*\" before it");
  const char *start = p->str + open + 1;
  const char *close = strchr(start, '}');
  if (close == NULL)
    return fail(p, open, "missing \"}\"");
  size_t len = (size_t)(close - start);
  if (len == 0)
    return fail(p, open, "empty mark");
  const char *dot = NULL;
  for (const char *c = start; c < close; c++)
    if (*c == '.')
      dot = c;
  if (dot == NULL || dot == start || dot + 1 == close)
    return fail(p, open, "mark must be \"query.lookup\"");
  step->map = strndup(start, len);
  if (step->map == NULL)
    return fail(p, open, "out of memory");
  p->pos = open + len + 2;
  return 0;
}

/* A whole path, or a leaf below a query's Path (no prefix). */
typedef enum { PATH_WHOLE, PATH_LEAF } path_mode_t;

static int parse(ubus_path_t *path, const char *str, path_mode_t mode,
                 char *err, size_t err_size) {
  parser_t p = {
      .str = str, .pos = 0, .path = path, .err = err, .err_size = err_size};
  bool prefixed =
      (str[0] == '@' || str[0] == '$') && (str[1] == '.' || str[1] == '[');
  int status = 0;

  path->steps = NULL;
  path->steps_num = 0;
  path->wildcards = 0;
  if (err != NULL && err_size > 0)
    err[0] = '\0';

  if (str[0] == '\0')
    return fail(&p, 0, "empty path");
  if (prefixed && mode == PATH_LEAF)
    return fail(&p, 0, "prefix \"@\" or \"$\" only on the query's Path");
  if (prefixed)
    p.pos = 1;

  for (bool first = !prefixed; status == 0 && str[p.pos] != '\0';
       first = false) {
    char c = str[p.pos];

    if (c == '{') {
      status = parse_mark(&p);
    } else if (c == '[') {
      status = parse_bracket(&p);
    } else if (first) {
      status = parse_label(&p);
    } else if (c == '.') {
      p.pos++;
      status = parse_label(&p);
    } else {
      status = fail(&p, p.pos, "expected \".\" or \"[\"");
    }
  }

  if (status != 0)
    ubus_path_free(path);
  return status;
}

int ubus_path_parse(ubus_path_t *path, const char *str, char *err,
                    size_t err_size) {
  return parse(path, str, PATH_WHOLE, err, err_size);
}

int ubus_path_parse_leaf(ubus_path_t *path, const char *str, char *err,
                         size_t err_size) {
  return parse(path, str, PATH_LEAF, err, err_size);
}

static int steps_copy(ubus_path_t *dst, const ubus_path_t *src) {
  for (size_t i = 0; i < src->steps_num; i++) {
    const ubus_path_step_t *s = &src->steps[i];
    ubus_path_step_t *d = &dst->steps[dst->steps_num];

    *d = (ubus_path_step_t){.kind = s->kind, .index = s->index};
    d->key = strdup(s->key);
    d->map = s->map != NULL ? strdup(s->map) : NULL;
    dst->steps_num++;
    if (d->key == NULL || (s->map != NULL && d->map == NULL))
      return -1;
    if (s->kind == UBUS_PATH_ANY)
      dst->wildcards++;
  }
  return 0;
}

int ubus_path_concat(ubus_path_t *dst, const ubus_path_t *root,
                     const ubus_path_t *leaf) {
  size_t n = root->steps_num + leaf->steps_num;

  dst->steps_num = 0;
  dst->wildcards = 0;
  dst->steps = n > 0 ? calloc(n, sizeof(*dst->steps)) : NULL;
  if (n > 0 && dst->steps == NULL)
    return -1;
  if (steps_copy(dst, root) != 0 || steps_copy(dst, leaf) != 0) {
    ubus_path_free(dst);
    return -1;
  }
  return 0;
}

void ubus_path_free(ubus_path_t *path) {
  for (size_t i = 0; i < path->steps_num; i++) {
    ubus_path_step_t *step = &path->steps[i];
    free(step->key);
    free(step->map);
  }
  free(path->steps);
  path->steps = NULL;
  path->steps_num = 0;
  path->wildcards = 0;
}
