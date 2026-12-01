/* SPDX-License-Identifier: MIT */
/* Unit tests for src/utils/ubus_path: the path syntax and its errors. */
#include "../src/utils/ubus_path/ubus_path.h"

#include "unit.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* Parses str and checks it gives exactly the steps in spec: one entry per
 * step, "*" for UBUS_PATH_ANY, "#N" for UBUS_PATH_INDEX N, else the key. */
static void ok(const char *str, size_t wildcards, size_t n, ...) {
  ubus_path_t path;
  char err[128];
  va_list ap;

  if (ubus_path_parse(&path, str, err, sizeof(err)) != 0) {
    fprintf(stderr, "path ok: \"%s\" rejected: %s\n", str, err);
    unit_failures++;
    return;
  }
  if (path.wildcards != wildcards) {
    fprintf(stderr, "path ok: \"%s\": %zu wildcards, expected %zu\n", str,
            path.wildcards, wildcards);
    unit_failures++;
  }
  if (path.steps_num != n) {
    fprintf(stderr, "path ok: \"%s\": %zu steps, expected %zu\n", str,
            path.steps_num, n);
    unit_failures++;
    ubus_path_free(&path);
    return;
  }
  va_start(ap, n);
  for (size_t i = 0; i < n; i++) {
    const char *want = va_arg(ap, const char *);
    const ubus_path_step_t *s = &path.steps[i];
    char got[256];

    if (s->kind == UBUS_PATH_ANY)
      snprintf(got, sizeof(got), "*");
    else if (s->kind == UBUS_PATH_INDEX)
      snprintf(got, sizeof(got), "#%ld", s->index);
    else
      snprintf(got, sizeof(got), "%s", s->key);
    if (strcmp(got, want) != 0) {
      fprintf(stderr, "path ok: \"%s\" step %zu: \"%s\", expected \"%s\"\n",
              str, i, got, want);
      unit_failures++;
    }
    if (s->kind == UBUS_PATH_INDEX)
      EXPECT(strtol(s->key, NULL, 10) == s->index);
  }
  va_end(ap);
  ubus_path_free(&path);
  EXPECT(path.steps == NULL && path.steps_num == 0);
}

/* Parses str and checks it fails with message want. */
static void bad(const char *str, const char *want) {
  ubus_path_t path;
  char err[128];

  if (ubus_path_parse(&path, str, err, sizeof(err)) == 0) {
    fprintf(stderr, "path bad: \"%s\" accepted\n", str);
    unit_failures++;
    ubus_path_free(&path);
    return;
  }
  if (strcmp(err, want) != 0) {
    fprintf(stderr, "path bad: \"%s\": \"%s\", expected \"%s\"\n", str, err,
            want);
    unit_failures++;
  }
  EXPECT(path.steps == NULL && path.steps_num == 0 && path.wildcards == 0);
}

static void path_dot_form(void) {
  ok("memory.free", 0, 2, "memory", "free");
  ok("uptime", 0, 1, "uptime");
  ok("*.load", 1, 2, "*", "load");
  ok("clients.0.signal", 0, 3, "clients", "0", "signal");
  ok("aa:bb:cc.roam-state-machine.kick-count", 0, 3, "aa:bb:cc",
     "roam-state-machine", "kick-count");
  ok("a]b.c'd\"e", 0, 2, "a]b", "c'd\"e");
  ok("a*.*b", 0, 2, "a*", "*b");
  ok("@", 0, 1, "@");
  ok("@foo.$bar", 0, 2, "@foo", "$bar");
}

static void path_jsonfilter_form(void) {
  ok("@.memory.free", 0, 2, "memory", "free");
  ok("$.memory.free", 0, 2, "memory", "free");
  ok("@[\"hostapd.phy1-ap0\"][*].signal", 1, 3, "hostapd.phy1-ap0", "*",
     "signal");
  ok("[\"hostapd.phy1-ap0\"].*.signal", 1, 3, "hostapd.phy1-ap0", "*",
     "signal");
  ok("clients[0].signal", 0, 3, "clients", "#0", "signal");
  ok("a['b.c']['d']", 0, 3, "a", "b.c", "d");
  ok("@.a[ \"b\" ][ 12 ][ * ]", 1, 4, "a", "b", "#12", "*");
  ok("@['ipv4-address'][0].address", 0, 3, "ipv4-address", "#0", "address");
  ok("[\"*\"]", 0, 1, "*"); /* a key named "*", not a wildcard */
  ok("[\"\"]", 0, 1, "");
}

static void path_several_wildcards(void) {
  ok("*.*.signal", 2, 3, "*", "*", "signal");
  ok("*.x.*", 2, 3, "*", "x", "*");
  ok("[*][*][*]", 3, 3, "*", "*", "*");
  ok("@[*][\"a.b\"].*", 2, 3, "*", "a.b", "*");
}

static void path_escapes(void) {
  ok("[\"a\\\"b\"]", 0, 1, "a\"b");
  ok("['it\\'s']", 0, 1, "it's");
  ok("[\"\\\\\"]", 0, 1, "\\");
  ok("[\"\\x41\\101\\u00e9\\n\\t\"]", 0, 1, "AA\xc3\xa9\n\t");
  ok("[\"\\q\\.\"]", 0, 1, "q.");
  ok("[\"\\u20ac\"]", 0, 1, "\xe2\x82\xac");
  ok("[\"\\377\"]", 0, 1, "\xc3\xbf");
}

static void path_string_limit(void) {
  char str[512], want[128];

  memset(want, 'k', 127);
  want[127] = '\0';
  snprintf(str, sizeof(str), "[\"%s\"]", want);
  ok(str, 0, 1, want);
  snprintf(str, sizeof(str), "[\"%sk\"]", want);
  bad(str, "string longer than 127 bytes at offset 1");
}

static void path_errors(void) {
  bad("", "empty path at offset 0");
  bad("a..b", "empty key at offset 2");
  bad(".a", "empty key at offset 0");
  bad("a.", "empty key at offset 2");
  bad("@.", "empty key at offset 2");
  bad("a.[0]", "empty key at offset 2");
  bad("[\"a", "unterminated string at offset 1");
  bad("[\"a\\", "unterminated string at offset 1");
  bad("[\"a\"", "missing \"]\" at offset 0");
  bad("a[", "missing \"]\" at offset 1");
  bad("[]", "unsupported expression (only keys, indexes and \"*\") at "
            "offset 1");
  bad("[\"a\",\"b\"]", "unsupported expression (only keys, indexes and "
                       "\"*\") at offset 4");
  bad("@[@.x>1]", "unsupported expression (only keys, indexes and \"*\") at "
                  "offset 2");
  bad("[-1]", "negative index at offset 1");
  bad("[99999999999999999999]", "index too large at offset 1");
  bad("[\"a\"]x", "expected \".\" or \"[\" at offset 5");
  bad("[\"\\xZZ\"]", "invalid escape at offset 2");
  bad("[\"\\u12\"]", "invalid escape at offset 2");
  bad("[\"\\400\"]", "invalid escape at offset 2");
  bad("[\"a\\0\"]", "NUL in string at offset 3");
}

/* The mark of step i of str, or NULL ("-" in want means no mark). */
static void marks(const char *str, size_t n, ...) {
  ubus_path_t path;
  char err[128];
  va_list ap;

  if (ubus_path_parse(&path, str, err, sizeof(err)) != 0) {
    fprintf(stderr, "marks: \"%s\" rejected: %s\n", str, err);
    unit_failures++;
    return;
  }
  EXPECT(path.steps_num == n);
  va_start(ap, n);
  for (size_t i = 0; i < n && i < path.steps_num; i++) {
    const char *want = va_arg(ap, const char *);
    const char *got = path.steps[i].map;
    if (strcmp(want, "-") == 0 ? got != NULL
                               : got == NULL || strcmp(got, want) != 0) {
      fprintf(stderr, "marks: \"%s\" step %zu: \"%s\", expected \"%s\"\n", str,
              i, got != NULL ? got : "(none)", want);
      unit_failures++;
    }
  }
  va_end(ap);
  ubus_path_free(&path);
}

static void path_marks(void) {
  ok("*.*{names.name}.signal", 2, 3, "*", "*", "signal");
  marks("*.*{names.name}.signal", 3, "-", "names.name", "-");
  marks("[*]{a.b}", 1, "a.b");
  marks("*{a.b}.*{c.d}", 2, "a.b", "c.d");
  marks("*{a.b.c}", 1, "a.b.c");
  marks("@[\"x\"][*]{q.l}.y", 3, "-", "q.l", "-");
  ok("[\"a{b\"]", 0, 1, "a{b");
  ok("a}b", 0, 1, "a}b");
  bad("*{names.name", "missing \"}\" at offset 1");
  bad("*{}", "empty mark at offset 1");
  bad("*{names}", "mark must be \"query.lookup\" at offset 1");
  bad("*{.x}", "mark must be \"query.lookup\" at offset 1");
  bad("*{x.}", "mark must be \"query.lookup\" at offset 1");
  bad("signal{a.b}", "a mark needs a \"*\" before it at offset 6");
  bad("[\"x\"]{a.b}", "a mark needs a \"*\" before it at offset 5");
  bad("a{b", "a mark needs a \"*\" before it at offset 1");
  bad("{a.b}", "a mark needs a \"*\" before it at offset 0");
  bad("*{a.b}{c.d}", "a mark needs a \"*\" before it at offset 6");
  bad("*{a.b}x", "expected \".\" or \"[\" at offset 6");
}

static void path_leaf(void) {
  ubus_path_t path;
  char err[128];

  EXPECT(ubus_path_parse_leaf(&path, "@.x", err, sizeof(err)) == -1);
  EXPECT(strcmp(err, "prefix \"@\" or \"$\" only on the query's Path at "
                     "offset 0") == 0);
  EXPECT(ubus_path_parse_leaf(&path, "$[0]", err, sizeof(err)) == -1);
  EXPECT(ubus_path_parse_leaf(&path, "[\"k\"].x", err, sizeof(err)) == 0);
  EXPECT(path.steps_num == 2 && strcmp(path.steps[0].key, "k") == 0);
  ubus_path_free(&path);
  EXPECT(ubus_path_parse_leaf(&path, "signal", err, sizeof(err)) == 0);
  EXPECT(path.steps_num == 1);
  ubus_path_free(&path);
  EXPECT(ubus_path_parse_leaf(&path, "@foo", err, sizeof(err)) == 0);
  ubus_path_free(&path);
}

static void path_concat(void) {
  ubus_path_t root, leaf, all;
  char err[128];

  EXPECT(ubus_path_parse(&root, "*.*{n.m}", err, sizeof(err)) == 0);
  EXPECT(ubus_path_parse_leaf(&leaf, "measurements[*].rssi", err,
                              sizeof(err)) == 0);
  EXPECT(ubus_path_concat(&all, &root, &leaf) == 0);
  EXPECT(all.steps_num == 5 && all.wildcards == 3);
  EXPECT(all.steps[1].map != NULL && strcmp(all.steps[1].map, "n.m") == 0);
  EXPECT(all.steps[1].map != root.steps[1].map);
  EXPECT(strcmp(all.steps[2].key, "measurements") == 0);
  EXPECT(all.steps[3].kind == UBUS_PATH_ANY && all.steps[3].map == NULL);
  ubus_path_free(&all);
  EXPECT(root.steps_num == 2 && leaf.steps_num == 3);
  ubus_path_free(&root);
  ubus_path_free(&leaf);
}

static void path_null_err(void) {
  ubus_path_t path;
  EXPECT(ubus_path_parse(&path, "a..b", NULL, 0) == -1);
  EXPECT(ubus_path_parse(&path, "a.b", NULL, 0) == 0);
  ubus_path_free(&path);
}

void path_syntax_tests(void) {
  path_dot_form();
  path_jsonfilter_form();
  path_several_wildcards();
  path_escapes();
  path_string_limit();
  path_errors();
  path_null_err();
  path_marks();
  path_leaf();
  path_concat();
}
