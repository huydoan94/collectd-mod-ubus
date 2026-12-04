/**
 * collectd - src/ubus.c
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
 * Reads numeric fields from ubus method replies on OpenWrt and dispatches
 * them as collectd values. The calls themselves, the paths, lookups and
 * marks are done by rpcd's object collectd.ubus (a ucode script shipped
 * with this plugin): this plugin sends it the configured calls and paths
 * and dispatches the numbers it returns.
 **/

#include "collectd.h"

#include "plugin.h"
#include "utils/common/common.h"
#include "utils_complain.h"

#include <libubox/blobmsg.h>
#include <libubox/blobmsg_json.h>
#include <libubus.h>

/* The rpcd object that does the calls (ucode script collectd-ubus). */
#define RPC_OBJECT "collectd.ubus"

/* blobmsg_check_attr()'s second argument: a table member (named) or an
 * array element (unnamed). */
#define ATTR_NAMED true
#define ATTR_IN_ARRAY false

/* One configured <Value>: where to find a number in the reply and how to
 * name and type it. A named <Value NAME> is a lookup instead: rpcd keeps
 * the strings its path finds as a table, which marks {query.NAME} in other
 * paths use to rename keys; it is never dispatched. */
typedef struct ubus_value_s {
  char *leaf;            /* the Path as configured, NULL without one */
  char *type;            /* collectd type, single data source */
  char *type_instance;   /* NULL: rpcd's default (the last key) */
  char *plugin_instance; /* NULL: the query name */
  int ds_type;           /* DS_TYPE_*, set at init */
  char *name;            /* lookup values only */
} ubus_value_t;

/* One configured <Query>: a method call and the values taken from its
 * reply. */
typedef struct {
  char *name;
  char *object;
  char *method;
  char *root;           /* the query's Path, or NULL */
  struct blob_buf args; /* message sent with the call; empty without Args */
  cdtime_t interval;    /* 0: collectd's global interval */
  ubus_value_t *values;
  size_t values_num;
  bool invalid; /* rpcd reported a path mistake: no longer read */
} ubus_query_t;

/* One ubus call made for every query asking the same: same Object, Method,
 * Args and interval. Each reply is read by all of its queries, in config
 * order. */
typedef struct {
  ubus_query_t **queries; /* the first one's Object, Method, Args are used */
  size_t queries_num;
  char label[128];        /* 'query "a"' or 'queries "a", "b"', for logs */
  c_complain_t complaint; /* logs a failed call once, and its recovery */
  int status;             /* from the last read: UBUS_STATUS_* */
  bool late; /* the last reply was one rpcd kept from a slow call */
} ubus_call_t;

/* A path of a read request: the value and its query. */
typedef struct {
  ubus_query_t *query;
  ubus_value_t *value;
} ubus_slot_t;

/* One read of rpcd's collectd.ubus per interval, for all calls of queries
 * with that interval: one read callback, one request. */
typedef struct {
  cdtime_t interval;
  ubus_call_t **calls;
  size_t calls_num;
  /* The request, the calls in it (index = call index in the request) and
   * the value each of its paths belongs to (index = path index). */
  struct blob_buf msg;
  ubus_call_t **sent;
  size_t sent_num;
  ubus_slot_t *slots;
  size_t slots_num;
  uint32_t object_id;   /* rpcd's object, from the last lookup ... */
  uint64_t object_conn; /* ... on connection ubus_conn; 0: none */
  bool dropped; /* the last reply dropped a query: rebuild the request */
} ubus_read_t;

/* read_once() result besides UBUS_STATUS_*: rpcd's object is missing. */
#define CALL_NO_RPCD (-2)

static char *conf_socket; /* NULL: the libubus default */
static int conf_timeout_ms = 2000;
static bool conf_failed;

/* Queries are allocated one by one so the read callbacks can keep a
 * pointer to theirs. */
static ubus_query_t **queries;
static size_t queries_num;

/* The calls of the valid queries and the reads that make them, built at
 * init; reads are allocated one by one for the read callbacks. */
static ubus_call_t **calls;
static size_t calls_num;
static ubus_read_t **reads;
static size_t reads_num;

/* One connection shared by all queries. A ubus_context is not safe for
 * concurrent requests and collectd runs read callbacks on several threads,
 * so every use of it holds ubus_lock. */
static struct ubus_context *ubus_ctx;
static pthread_mutex_t ubus_lock = PTHREAD_MUTEX_INITIALIZER;
/* Counts successful (re)connections. Object ids belong to one ubusd, so a
 * read's cached id is only used on the connection it was looked up on. */
static uint64_t ubus_conn;

/* "query"/"queries", "call"/"calls" and so on, for log lines. */
static const char *plural(size_t n, const char *one, const char *many) {
  return n == 1 ? one : many;
}

/* Logs the first connection to ubus, once, as daemons log their start. */
static void connected_log(void) {
  if (ubus_conn == 1)
    INFO("ubus plugin: connected to ubus at %s",
         conf_socket != NULL ? conf_socket : "its default socket");
}

static void value_free(ubus_value_t *v) {
  sfree(v->name);
  sfree(v->leaf);
  sfree(v->type);
  sfree(v->type_instance);
  sfree(v->plugin_instance);
}

static bool attr_is_number(const struct blob_attr *attr) {
  switch (blobmsg_type(attr)) {
  case BLOBMSG_TYPE_INT8:
  case BLOBMSG_TYPE_INT16:
  case BLOBMSG_TYPE_INT32:
  case BLOBMSG_TYPE_INT64:
  case BLOBMSG_TYPE_DOUBLE:
    return true;
  default:
    return false;
  }
}

/* Converts a numeric leaf for a data source of ds_type. Returns -1 when the
 * number cannot be represented: negative for COUNTER/ABSOLUTE, or a double
 * that is not finite or out of range for an integer type. */
static int value_convert(struct blob_attr *leaf, int ds_type, value_t *out) {
  if (!attr_is_number(leaf))
    return -1;

  bool is_double = blobmsg_type(leaf) == BLOBMSG_TYPE_DOUBLE;
  double d = is_double ? blobmsg_get_double(leaf) : 0.0;
  int64_t i = is_double ? 0 : blobmsg_cast_s64(leaf);

  if (ds_type == DS_TYPE_GAUGE) {
    out->gauge = is_double ? d : (gauge_t)i;
    return 0;
  }

  if (is_double) {
    /* 2^63 is exactly representable; anything at or beyond it overflows. */
    if (!isfinite(d) || d <= -9223372036854775808.0 ||
        d >= 9223372036854775808.0)
      return -1;
    i = (int64_t)d;
  }

  switch (ds_type) {
  case DS_TYPE_DERIVE:
    out->derive = (derive_t)i;
    return 0;
  case DS_TYPE_COUNTER:
    if (i < 0)
      return -1;
    out->counter = (counter_t)i;
    return 0;
  case DS_TYPE_ABSOLUTE:
    if (i < 0)
      return -1;
    out->absolute = (absolute_t)i;
    return 0;
  default:
    return -1;
  }
}

/* Sets the message sent with every call of q from a JSON object. Returns -1
 * if json is not valid JSON or not an object. */
static int query_args_set(ubus_query_t *q, const char *json) {
  blob_buf_init(&q->args, 0);
  if (!blobmsg_add_json_from_string(&q->args, json)) {
    blob_buf_init(&q->args, 0);
    return -1;
  }
  return 0;
}

static void query_free(ubus_query_t *q) {
  if (q == NULL)
    return;
  for (size_t i = 0; i < q->values_num; i++)
    value_free(&q->values[i]);
  sfree(q->values);
  blob_buf_free(&q->args);
  sfree(q->root);
  sfree(q->name);
  sfree(q->object);
  sfree(q->method);
  sfree(q);
}

/* Parses a <Value> block into a new value of q. Returns 0 or -1. */
static int value_config(ubus_query_t *q, oconfig_item_t *ci) {
  ubus_value_t v = {0};
  int status = 0;

  if (ci->values_num > 0) {
    /* <Value NAME>: a lookup. */
    status = cf_util_get_string(ci, &v.name);
    if (status != 0) {
      ERROR("ubus plugin: query \"%s\": a lookup <Value> takes one name, "
            "for example <Value \"name\">",
            q->name);
    } else if (v.name[0] == '\0' || strchr(v.name, '.') != NULL) {
      ERROR("ubus plugin: query \"%s\": lookup name \"%s\" must not contain "
            "a dot or be empty (marks refer to it as {%s.%s})",
            q->name, v.name, q->name, v.name);
      status = -1;
    }
  }

  for (int i = 0; i < ci->children_num && status == 0; i++) {
    oconfig_item_t *child = ci->children + i;

    if (strcasecmp("Path", child->key) == 0)
      status = cf_util_get_string(child, &v.leaf);
    else if (strcasecmp("Type", child->key) == 0)
      status = cf_util_get_string(child, &v.type);
    else if (strcasecmp("TypeInstance", child->key) == 0)
      status = cf_util_get_string(child, &v.type_instance);
    else if (strcasecmp("PluginInstance", child->key) == 0)
      status = cf_util_get_string(child, &v.plugin_instance);
    else if (strcasecmp("Map", child->key) == 0) {
      ERROR("ubus plugin: query \"%s\": unknown option \"Map\" in <Value>; "
            "mark the \"*\" instead, for example Path "
            "\"*.*{names.name}.signal\"",
            q->name);
      status = -1;
    } else {
      ERROR("ubus plugin: query \"%s\": unknown option \"%s\" in <Value>",
            q->name, child->key);
      status = -1;
    }
  }

  if (status == 0 && v.name != NULL &&
      (v.type != NULL || v.type_instance != NULL ||
       v.plugin_instance != NULL)) {
    ERROR("ubus plugin: query \"%s\": <Value \"%s\"> is a lookup: it takes "
          "only a Path, and is not dispatched",
          q->name, v.name);
    status = -1;
  }
  if (status == 0 && v.name == NULL && v.type == NULL) {
    ERROR("ubus plugin: query \"%s\": <Value> \"%s\" needs a Type", q->name,
          v.leaf != NULL ? v.leaf : "");
    status = -1;
  }

  ubus_value_t *values = NULL;
  if (status == 0) {
    values = realloc(q->values, (q->values_num + 1) * sizeof(*values));
    if (values == NULL) {
      ERROR("ubus plugin: realloc failed");
      status = -1;
    }
  }
  if (status != 0) {
    value_free(&v);
    return -1;
  }
  q->values = values;
  q->values[q->values_num++] = v;
  return 0;
}

/* Parses a <Query> block and adds it to queries. An invalid query is
 * dropped with an error; the other queries still run. */
static int query_config(oconfig_item_t *ci) {
  ubus_query_t *q = calloc(1, sizeof(*q));
  int status = 0;

  if (q == NULL) {
    ERROR("ubus plugin: calloc failed");
    return -1;
  }
  blob_buf_init(&q->args, 0);
  if (cf_util_get_string(ci, &q->name) != 0) {
    query_free(q);
    return -1;
  }

  for (int i = 0; i < ci->children_num && status == 0; i++) {
    oconfig_item_t *child = ci->children + i;

    if (strcasecmp("Object", child->key) == 0)
      status = cf_util_get_string(child, &q->object);
    else if (strcasecmp("Method", child->key) == 0)
      status = cf_util_get_string(child, &q->method);
    else if (strcasecmp("Interval", child->key) == 0)
      status = cf_util_get_cdtime(child, &q->interval);
    else if (strcasecmp("Path", child->key) == 0)
      status = cf_util_get_string(child, &q->root);
    else if (strcasecmp("Value", child->key) == 0)
      status = value_config(q, child);
    else if (strcasecmp("Args", child->key) == 0) {
      char *json = NULL;
      status = cf_util_get_string(child, &json);
      if (status == 0 && query_args_set(q, json) != 0) {
        ERROR("ubus plugin: query \"%s\": invalid Args: expected a JSON "
              "object, got: %s",
              q->name, json);
        status = -1;
      }
      sfree(json);
    } else {
      ERROR("ubus plugin: query \"%s\": unknown option \"%s\"", q->name,
            child->key);
      status = -1;
    }
  }

  if (status == 0 && q->object == NULL) {
    ERROR("ubus plugin: query \"%s\" needs an Object", q->name);
    status = -1;
  }
  if (status == 0 && q->method == NULL) {
    ERROR("ubus plugin: query \"%s\" needs a Method", q->name);
    status = -1;
  }
  if (status == 0 && q->values_num == 0) {
    ERROR("ubus plugin: query \"%s\" needs at least one <Value>", q->name);
    status = -1;
  }
  for (size_t i = 0; i < q->values_num && status == 0; i++) {
    const ubus_value_t *v = &q->values[i];
    if (q->root == NULL && v->leaf == NULL) {
      ERROR("ubus plugin: query \"%s\": <Value> needs a Path", q->name);
      status = -1;
    }
  }
  for (size_t i = 0; i < q->values_num && status == 0; i++) {
    const ubus_value_t *a = &q->values[i];
    for (size_t j = i + 1; j < q->values_num && a->name != NULL; j++) {
      const ubus_value_t *b = &q->values[j];
      if (b->name != NULL && strcmp(a->name, b->name) == 0) {
        ERROR("ubus plugin: query \"%s\": two <Value \"%s\"> lookups", q->name,
              a->name);
        status = -1;
      }
    }
  }
  for (size_t i = 0; i < queries_num && status == 0; i++) {
    if (strcmp(queries[i]->name, q->name) == 0) {
      ERROR("ubus plugin: query \"%s\" is defined twice", q->name);
      status = -1;
    }
  }

  ubus_query_t **list = NULL;
  if (status == 0) {
    list = realloc(queries, (queries_num + 1) * sizeof(*list));
    if (list == NULL) {
      ERROR("ubus plugin: realloc failed");
      status = -1;
    }
  }
  if (status != 0) {
    ERROR("ubus plugin: query \"%s\" ignored", q->name);
    query_free(q);
    return -1;
  }
  queries = list;
  queries[queries_num++] = q;
  return 0;
}

static int ubus_plugin_config(oconfig_item_t *ci) {
  for (int i = 0; i < ci->children_num; i++) {
    oconfig_item_t *child = ci->children + i;

    if (strcasecmp("Socket", child->key) == 0) {
      if (cf_util_get_string(child, &conf_socket) != 0)
        conf_failed = true;
    } else if (strcasecmp("Timeout", child->key) == 0) {
      if (cf_util_get_int(child, &conf_timeout_ms) != 0 ||
          conf_timeout_ms <= 0) {
        ERROR("ubus plugin: Timeout must be a positive number of "
              "milliseconds");
        conf_failed = true;
      }
    } else if (strcasecmp("Query", child->key) == 0) {
      query_config(child);
    } else {
      ERROR("ubus plugin: unknown option \"%s\"", child->key);
      conf_failed = true;
    }
  }
  return conf_failed ? -1 : 0;
}

/* Checks what needs collectd's type database and the global interval,
 * which the config callback cannot see yet. Returns 0 or -1. */
static int query_init(ubus_query_t *q) {
  for (size_t i = 0; i < q->values_num; i++) {
    ubus_value_t *v = &q->values[i];

    if (v->name != NULL)
      continue;
    const data_set_t *ds = plugin_get_ds(v->type);

    if (ds == NULL) {
      ERROR("ubus plugin: query \"%s\": unknown Type \"%s\"", q->name, v->type);
      return -1;
    }
    if (ds->ds_num != 1) {
      ERROR("ubus plugin: query \"%s\": Type \"%s\" has %" PRIsz
            " data sources; only types with one are supported",
            q->name, v->type, ds->ds_num);
      return -1;
    }
    v->ds_type = ds->ds->type;
  }

  if (q->interval == 0)
    q->interval = plugin_get_interval();
  if (MS_TO_CDTIME_T(conf_timeout_ms) >= q->interval) {
    ERROR("ubus plugin: query \"%s\": Timeout (%d ms) must be shorter than "
          "the query's interval (%.3f s)",
          q->name, conf_timeout_ms, CDTIME_T_TO_DOUBLE(q->interval));
    return -1;
  }
  return 0;
}

/* Whether a and b ask the same call: same Object, Method, Args and
 * interval (after init). */
static bool query_same_call(const ubus_query_t *a, const ubus_query_t *b) {
  const struct blob_buf *aa = &a->args, *ba = &b->args;
  size_t len = blob_raw_len(aa->head);

  return strcmp(a->object, b->object) == 0 &&
         strcmp(a->method, b->method) == 0 && a->interval == b->interval &&
         len == blob_raw_len(ba->head) && memcmp(aa->head, ba->head, len) == 0;
}

static void call_free(ubus_call_t *c) {
  if (c == NULL)
    return;
  sfree(c->queries);
  sfree(c);
}

static void read_free(ubus_read_t *r) {
  if (r == NULL)
    return;
  sfree(r->calls);
  sfree(r->sent);
  sfree(r->slots);
  blob_buf_free(&r->msg);
  sfree(r);
}

/* Names the call's queries for logs, leaving out dropped ones: 'query "a"'
 * or 'queries "a", "b"' (cut at the label's size). Keeps the old name if
 * none is left. */
static void call_label_build(ubus_call_t *c) {
  char names[sizeof(c->label) - sizeof("queries ")] = "";
  size_t n = 0;

  for (size_t i = 0; i < c->queries_num; i++) {
    const ubus_query_t *q = c->queries[i];
    size_t len = strlen(names);
    if (!q->invalid)
      snprintf(names + len, sizeof(names) - len, "%s\"%s\"",
               n++ > 0 ? ", " : "", q->name);
  }
  if (n > 0)
    snprintf(c->label, sizeof(c->label), "%s %s", plural(n, "query", "queries"),
             names);
}

/* Adds call c to the read of its interval, or to a new read. Returns 0
 * or -1. */
static int reads_add(ubus_call_t *c) {
  cdtime_t interval = c->queries[0]->interval;
  ubus_read_t *r = NULL;

  for (size_t i = 0; i < reads_num && r == NULL; i++)
    if (reads[i]->interval == interval)
      r = reads[i];
  if (r == NULL) {
    ubus_read_t **list = realloc(reads, (reads_num + 1) * sizeof(*list));
    if (list == NULL)
      return -1;
    reads = list;
    r = calloc(1, sizeof(*r));
    if (r == NULL)
      return -1;
    r->interval = interval;
    reads[reads_num++] = r;
  }
  ubus_call_t **cs = realloc(r->calls, (r->calls_num + 1) * sizeof(*cs));
  if (cs == NULL)
    return -1;
  r->calls = cs;
  r->calls[r->calls_num++] = c;
  return 0;
}

/* Adds q to the call asking the same, or to a new one in the read of its
 * interval. Returns 0 or -1. */
static int calls_add(ubus_query_t *q) {
  ubus_call_t *c = NULL;
  bool added = false;

  for (size_t i = 0; i < calls_num && c == NULL; i++)
    if (query_same_call(calls[i]->queries[0], q))
      c = calls[i];
  if (c == NULL) {
    ubus_call_t **list = realloc(calls, (calls_num + 1) * sizeof(*list));
    if (list == NULL)
      return -1;
    calls = list;
    c = calloc(1, sizeof(*c));
    if (c == NULL)
      return -1;
    C_COMPLAIN_INIT(&c->complaint);
    calls[calls_num++] = c;
    added = true;
  }
  ubus_query_t **qs = realloc(c->queries, (c->queries_num + 1) * sizeof(*qs));
  if (qs == NULL)
    return -1;
  c->queries = qs;
  c->queries[c->queries_num++] = q;
  call_label_build(c);
  return added ? reads_add(c) : 0;
}

/* Adds one path of v (of query q) to a request: { root, path } and the
 * lookup ("query.name"), or the naming parts rpcd uses for a value. */
static void request_path(struct blob_buf *b, const ubus_query_t *q,
                         const ubus_value_t *v) {
  void *t = blobmsg_open_table(b, NULL);
  if (q->root != NULL)
    blobmsg_add_string(b, "root", q->root);
  if (v->leaf != NULL)
    blobmsg_add_string(b, "path", v->leaf);
  if (v->name != NULL) {
    char *lookup = ssnprintf_alloc("%s.%s", q->name, v->name);
    blobmsg_add_string(b, "lookup", lookup != NULL ? lookup : "");
    sfree(lookup);
  } else {
    blobmsg_add_string(
        b, "base", v->plugin_instance != NULL ? v->plugin_instance : q->name);
    blobmsg_add_string(b, "type", v->type);
    if (v->type_instance != NULL)
      blobmsg_add_string(b, "ti", v->type_instance);
  }
  blobmsg_close_table(b, t);
}

/* Adds every configured lookup, as "query.name", for the marks. */
static void request_lookups(struct blob_buf *b) {
  void *a = blobmsg_open_array(b, "lookups");
  for (size_t i = 0; i < queries_num; i++) {
    const ubus_query_t *q = queries[i];
    for (size_t j = 0; j < q->values_num; j++) {
      const ubus_value_t *v = &q->values[j];
      if (v->name == NULL)
        continue;
      char *lookup = ssnprintf_alloc("%s.%s", q->name, v->name);
      blobmsg_add_string(b, NULL, lookup != NULL ? lookup : "");
      sfree(lookup);
    }
  }
  blobmsg_close_array(b, a);
}

/* The number of paths c sends: those of its valid queries. */
static size_t call_paths(const ubus_call_t *c) {
  size_t n = 0;
  for (size_t i = 0; i < c->queries_num; i++)
    n += c->queries[i]->invalid ? 0 : c->queries[i]->values_num;
  return n;
}

/* Adds call c and its valid queries' paths to r's request, and which value
 * each path index belongs to. */
static void request_call(ubus_read_t *r, ubus_call_t *c) {
  const ubus_query_t *first = c->queries[0];
  const struct blob_buf *call_args = &first->args;
  struct blob_attr *attr;
  size_t rem;

  void *t = blobmsg_open_table(&r->msg, NULL);
  blobmsg_add_string(&r->msg, "object", first->object);
  blobmsg_add_string(&r->msg, "method", first->method);
  void *args = blobmsg_open_table(&r->msg, "args");
  blob_for_each_attr(attr, call_args->head, rem) {
    blob_put_raw(&r->msg, attr, (unsigned int)blob_pad_len(attr));
  }
  blobmsg_close_table(&r->msg, args);
  void *a = blobmsg_open_array(&r->msg, "paths");
  for (size_t i = 0; i < c->queries_num; i++) {
    ubus_query_t *q = c->queries[i];
    for (size_t j = 0; j < q->values_num && !q->invalid; j++) {
      request_path(&r->msg, q, &q->values[j]);
      r->slots[r->slots_num++] = (ubus_slot_t){q, &q->values[j]};
    }
  }
  blobmsg_close_array(&r->msg, a);
  blobmsg_close_table(&r->msg, t);
}

/* Builds r's request for rpcd from the calls with valid queries. Returns 0
 * or -1. */
static int read_request_build(ubus_read_t *r) {
  size_t paths = 0;

  for (size_t i = 0; i < r->calls_num; i++) {
    call_label_build(r->calls[i]);
    paths += call_paths(r->calls[i]);
  }
  sfree(r->slots);
  sfree(r->sent);
  r->slots_num = r->sent_num = 0;
  if (paths == 0)
    return 0;
  r->slots = calloc(paths, sizeof(*r->slots));
  r->sent = calloc(r->calls_num, sizeof(*r->sent));
  if (r->slots == NULL || r->sent == NULL)
    return -1;

  blob_buf_init(&r->msg, 0);
  void *a = blobmsg_open_array(&r->msg, "calls");
  for (size_t i = 0; i < r->calls_num; i++) {
    ubus_call_t *c = r->calls[i];
    if (call_paths(c) == 0)
      continue;
    request_call(r, c);
    r->sent[r->sent_num++] = c;
  }
  blobmsg_close_array(&r->msg, a);
  request_lookups(&r->msg);
  /* How long this plugin waits: rpcd answers within it with the calls done
   * by then, and keeps the others' replies for the next read. */
  blobmsg_add_u32(&r->msg, "wait", (uint32_t)conf_timeout_ms);
  return 0;
}

/* The fields of an array entry of a read reply, if it has n of them. */
static bool entry_fields(struct blob_attr *entry, struct blob_attr **field,
                         size_t n) {
  struct blob_attr *attr;
  size_t rem, i = 0;

  if (!blobmsg_check_attr(entry, ATTR_IN_ARRAY) ||
      blobmsg_type(entry) != BLOBMSG_TYPE_ARRAY)
    return false;
  blobmsg_for_each_attr(attr, entry, rem) {
    /* Unnamed array elements; a string must end inside its attribute. */
    if (!blobmsg_check_attr(attr, ATTR_IN_ARRAY) || i == n)
      return false;
    field[i++] = attr;
  }
  return i == n;
}

/* The slot an entry's first field points to, or NULL. */
static const ubus_slot_t *entry_slot(const ubus_read_t *r,
                                     struct blob_attr *index) {
  if (!attr_is_number(index))
    return NULL;
  int64_t i = blobmsg_cast_s64(index);
  return i >= 0 && (uint64_t)i < r->slots_num ? &r->slots[i] : NULL;
}

/* Dispatches one [ index, plugin_instance, type_instance, number ]. */
static void read_value(const ubus_read_t *r, struct blob_attr *entry) {
  struct blob_attr *field[4];

  if (!entry_fields(entry, field, 4) ||
      blobmsg_type(field[1]) != BLOBMSG_TYPE_STRING ||
      blobmsg_type(field[2]) != BLOBMSG_TYPE_STRING)
    return;
  const ubus_slot_t *slot = entry_slot(r, field[0]);
  if (slot == NULL || slot->value->name != NULL)
    return;
  const ubus_value_t *v = slot->value;

  value_list_t vl = VALUE_LIST_INIT;
  value_t value;
  if (value_convert(field[3], v->ds_type, &value) != 0)
    return;
  sstrncpy(vl.plugin, "ubus", sizeof(vl.plugin));
  sstrncpy(vl.plugin_instance, blobmsg_get_string(field[1]),
           sizeof(vl.plugin_instance));
  sstrncpy(vl.type, v->type, sizeof(vl.type));
  sstrncpy(vl.type_instance, blobmsg_get_string(field[2]),
           sizeof(vl.type_instance));
  vl.values = &value;
  vl.values_len = 1;
  vl.interval = r->interval;
  plugin_dispatch_values(&vl);
}

/* Logs one [ index, message ] of a read reply and drops that query. */
static void read_error(ubus_read_t *r, struct blob_attr *entry) {
  struct blob_attr *field[2];

  if (!entry_fields(entry, field, 2) ||
      blobmsg_type(field[1]) != BLOBMSG_TYPE_STRING)
    return;
  const ubus_slot_t *slot = entry_slot(r, field[0]);
  if (slot == NULL || slot->query->invalid)
    return;
  ERROR("ubus plugin: query \"%s\": %s", slot->query->name,
        blobmsg_get_string(field[1]));
  ERROR("ubus plugin: query \"%s\" ignored", slot->query->name);
  slot->query->invalid = true;
  r->dropped = true;
}

/* Takes call k's [ status, late ] of a read reply. */
static void read_call(ubus_read_t *r, size_t k, struct blob_attr *entry) {
  struct blob_attr *field[2];

  if (k >= r->sent_num || !entry_fields(entry, field, 2) ||
      !attr_is_number(field[0]) || blobmsg_type(field[1]) != BLOBMSG_TYPE_BOOL)
    return;
  int64_t status = blobmsg_cast_s64(field[0]);
  r->sent[k]->status = status >= 0 && status <= INT_MAX
                           ? (int)status
                           : UBUS_STATUS_UNKNOWN_ERROR;
  r->sent[k]->late = blobmsg_get_bool(field[1]);
}

/* libubus data callback of a read: { values, errors, calls }. */
static void read_reply(struct ubus_request *req, int type,
                       struct blob_attr *msg) {
  ubus_read_t *r = req->priv;
  struct blob_attr *attr, *entry;
  size_t rem, rem2;

  (void)type;
  if (msg == NULL)
    return;
  blob_for_each_attr(attr, msg, rem) {
    if (!blobmsg_check_attr(attr, ATTR_NAMED) ||
        blobmsg_type(attr) != BLOBMSG_TYPE_ARRAY)
      continue;
    const char *name = blobmsg_name(attr);
    size_t k = 0;
    blobmsg_for_each_attr(entry, attr, rem2) {
      if (strcmp(name, "values") == 0)
        read_value(r, entry);
      else if (strcmp(name, "errors") == 0)
        read_error(r, entry);
      else if (strcmp(name, "calls") == 0)
        read_call(r, k++, entry);
    }
  }
}

/* Whether libubus saw the socket close. A send to a dead ubusd returns
 * UBUS_STATUS_INVALID_ARGUMENT but marks the socket eof. Must hold
 * ubus_lock. */
static bool connection_lost(void) {
  const struct uloop_fd *sock = &ubus_ctx->sock;
  return sock->eof;
}

/* Looks up rpcd's object for r on the current connection. Must hold
 * ubus_lock. */
static int read_lookup(ubus_read_t *r) {
  uint32_t id;
  int status = ubus_lookup_id(ubus_ctx, RPC_OBJECT, &id);

  if (status == 0) {
    r->object_id = id;
    r->object_conn = ubus_conn;
  }
  return status == UBUS_STATUS_NOT_FOUND ? CALL_NO_RPCD : status;
}

/* Reads once for r: one request to rpcd, waiting up to Timeout; each call's
 * status comes in the reply. Must hold ubus_lock. Returns 0, UBUS_STATUS_*
 * (UBUS_STATUS_CONNECTION_FAILED whenever the connection is gone) or
 * CALL_NO_RPCD.
 *
 * rpcd's object id is looked up once and kept: ubus_lookup_id() has no
 * timeout. It is looked up again on "Not found" (rpcd may have restarted
 * under a new id) and after a reconnect. */
static int read_once(ubus_read_t *r) {
  if (ubus_ctx == NULL) {
    ubus_ctx = ubus_connect(conf_socket);
    if (ubus_ctx == NULL)
      return UBUS_STATUS_CONNECTION_FAILED;
    ubus_conn++;
    connected_log();
  }

  int status = 0;
  for (int attempt = 0; attempt < 2; attempt++) {
    bool looked_up = r->object_conn != ubus_conn;
    if (looked_up)
      status = read_lookup(r);
    /* A call missing from the reply (rpcd from another version). */
    for (size_t i = 0; i < r->sent_num; i++) {
      r->sent[i]->status = UBUS_STATUS_NO_DATA;
      r->sent[i]->late = false;
    }
    struct blob_buf *msg = &r->msg;
    if (status == 0)
      status = ubus_invoke(ubus_ctx, r->object_id, "read", msg->head,
                           read_reply, r, conf_timeout_ms);
    /* A cached id of an rpcd that restarted: look it up and call again. */
    if (status != UBUS_STATUS_NOT_FOUND || looked_up || connection_lost())
      break;
    r->object_conn = 0;
  }
  return connection_lost() ? UBUS_STATUS_CONNECTION_FAILED : status;
}

/* Logs call c's failure once, or its recovery. status: the read's, or else
 * c's own. */
static void call_log(ubus_call_t *c, int status) {
  const ubus_query_t *q = c->queries[0];

  /* A late reply: its values are dispatched, the object is still slow. */
  if (status == 0 && c->late)
    return;
  if (status == 0)
    c_release(LOG_INFO, &c->complaint, "ubus plugin: %s recovered", c->label);
  else if (status == CALL_NO_RPCD)
    c_complain_once(LOG_WARNING, &c->complaint,
                    "ubus plugin: %s: rpcd object " RPC_OBJECT " not found: "
                    "is collectd-mod-ubus's rpcd script installed and rpcd "
                    "restarted?",
                    c->label);
  else if (status == UBUS_STATUS_TIMEOUT)
    c_complain_once(LOG_WARNING, &c->complaint,
                    "ubus plugin: %s: still waiting for the reply of %s %s; "
                    "not calling again until it answers",
                    c->label, q->object, q->method);
  else
    c_complain_once(LOG_WARNING, &c->complaint,
                    "ubus plugin: %s: calling %s %s failed: %s", c->label,
                    q->object, q->method, ubus_strerror(status));
}

/* Warns when no query is left: none valid at init, or rpcd's errors have
 * dropped the rest. */
static void queries_left_check(void) {
  for (size_t i = 0; i < queries_num; i++)
    if (!queries[i]->invalid)
      return;
  WARNING("ubus plugin: no valid <Query> configured");
}

static int ubus_plugin_read(user_data_t *ud) {
  ubus_read_t *r = ud->data;
  int status;

  pthread_mutex_lock(&ubus_lock);
  if (r->sent_num == 0) {
    pthread_mutex_unlock(&ubus_lock);
    return 0;
  }
  status = read_once(r);
  /* ubusd restarted or went away: libubus does not reconnect by itself
   * outside uloop. Reconnect and retry once per interval. */
  if (status == UBUS_STATUS_CONNECTION_FAILED && ubus_ctx != NULL) {
    if (ubus_reconnect(ubus_ctx, conf_socket) == 0) {
      ubus_conn++;
      status = read_once(r);
    }
  }
  for (size_t i = 0; i < r->sent_num; i++)
    call_log(r->sent[i], status != 0 ? status : r->sent[i]->status);
  if (r->dropped) {
    r->dropped = false;
    if (read_request_build(r) != 0)
      ERROR("ubus plugin: out of memory");
    queries_left_check();
  }
  pthread_mutex_unlock(&ubus_lock);
  /* Always 0: a failing read callback is suspended by collectd for growing
   * periods, which would delay recovery after ubusd or the object return. */
  return 0;
}

static int ubus_plugin_init(void) {
  if (conf_failed)
    return -1;

  for (size_t i = 0; i < queries_num; i++) {
    ubus_query_t *q = queries[i];

    if (query_init(q) != 0) {
      ERROR("ubus plugin: query \"%s\" ignored", q->name);
      q->invalid = true;
      continue;
    }
    if (calls_add(q) != 0) {
      ERROR("ubus plugin: out of memory");
      return -1;
    }
  }
  if (calls_num == 0) {
    queries_left_check();
    return 0;
  }

  size_t valid = 0;
  for (size_t i = 0; i < queries_num; i++)
    valid += queries[i]->invalid ? 0 : 1;
  INFO("ubus plugin: started: %zu %s in %zu %s, read through rpcd's " RPC_OBJECT
       " in %zu %s (one per interval)",
       valid, plural(valid, "query", "queries"), calls_num,
       plural(calls_num, "call", "calls"), reads_num,
       plural(reads_num, "request", "requests"));

  for (size_t i = 0; i < calls_num; i++) {
    const ubus_call_t *c = calls[i];
    const ubus_query_t *q = c->queries[0];
    if (c->queries_num > 1)
      INFO("ubus plugin: %s share one call of %s %s", c->label, q->object,
           q->method);
  }
  for (size_t i = 0; i < reads_num; i++) {
    ubus_read_t *r = reads[i];
    char name[DATA_MAX_NAME_LEN];

    if (read_request_build(r) != 0) {
      ERROR("ubus plugin: out of memory");
      return -1;
    }
    snprintf(name, sizeof(name), "ubus-%s", r->calls[0]->queries[0]->name);
    plugin_register_complex_read("ubus", name, ubus_plugin_read, r->interval,
                                 &(user_data_t){.data = r});
  }

  pthread_mutex_lock(&ubus_lock);
  ubus_ctx = ubus_connect(conf_socket);
  bool connected = ubus_ctx != NULL;
  if (connected) {
    ubus_conn++;
    connected_log();
  }
  pthread_mutex_unlock(&ubus_lock);
  if (!connected)
    WARNING("ubus plugin: cannot connect to ubus%s%s; retrying on every read",
            conf_socket != NULL ? " at " : "",
            conf_socket != NULL ? conf_socket : "");
  return 0;
}

static int ubus_plugin_shutdown(void) {
  pthread_mutex_lock(&ubus_lock);
  if (ubus_ctx != NULL)
    ubus_free(ubus_ctx);
  ubus_ctx = NULL;
  pthread_mutex_unlock(&ubus_lock);

  for (size_t i = 0; i < reads_num; i++)
    read_free(reads[i]);
  sfree(reads);
  reads_num = 0;
  for (size_t i = 0; i < calls_num; i++)
    call_free(calls[i]);
  sfree(calls);
  calls_num = 0;
  for (size_t i = 0; i < queries_num; i++)
    query_free(queries[i]);
  sfree(queries);
  queries_num = 0;
  sfree(conf_socket);
  return 0;
}

void module_register(void) {
  plugin_register_complex_config("ubus", ubus_plugin_config);
  plugin_register_init("ubus", ubus_plugin_init);
  plugin_register_shutdown("ubus", ubus_plugin_shutdown);
}
