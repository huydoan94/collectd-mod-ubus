/* SPDX-License-Identifier: MIT */
/* Host benchmark of the reply path: walking a reply, refilling a lookup
 * table and dispatching values, for a router with 300 Wi-Fi clients. The
 * plugin is compiled into this file, like tests/unit.c; build it without
 * sanitizers (make bench). Prints the time and the allocations per reply.
 */
#include "../src/ubus.c"

#include "unit.h"

#include <time.h>

int unit_failures;

/* Allocations made by the plugin (linked with -Wl,--wrap=...). */
static long allocs;
void *__real_malloc(size_t size);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *p, size_t size);
char *__real_strdup(const char *s);
void *__wrap_malloc(size_t size) {
  allocs++;
  return __real_malloc(size);
}
void *__wrap_calloc(size_t n, size_t size) {
  allocs++;
  return __real_calloc(n, size);
}
void *__wrap_realloc(void *p, size_t size) {
  allocs++;
  return __real_realloc(p, size);
}
char *__wrap_strdup(const char *s) {
  allocs++;
  return __real_strdup(s);
}

#define CLIENTS 300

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
static oconfig_item_t *item(oconfig_item_t *it, const char *key,
                            const char *value, int children_num) {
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
static void value_item(oconfig_item_t *it, const char *name, const char *path,
                       const char *type, const char *type_instance) {
  int n = 1 + (type != NULL) + (type_instance != NULL);
  oconfig_item_t *c = item(it, "Value", name, n);
  item(c++, "Path", path, 0);
  if (type != NULL)
    item(c++, "Type", type, 0);
  if (type_instance != NULL)
    item(c, "TypeInstance", type_instance, 0);
}

/* <Plugin ubus>: a lookup of host names, and the signal and byte counters
 * of every client, named by the lookup. */
static oconfig_item_t *bench_config(void) {
  static oconfig_item_t plugin;
  oconfig_item_t *q = item(&plugin, "Plugin", "ubus", 2);

  oconfig_item_t *c = item(&q[0], "Query", "names", 3);
  item(&c[0], "Object", "luci-rpc", 0);
  item(&c[1], "Method", "getHostHints", 0);
  value_item(&c[2], "name", "*.name", NULL, NULL);

  c = item(&q[1], "Query", "wifi", 6);
  item(&c[0], "Object", "hostapd.phy1-ap0", 0);
  item(&c[1], "Method", "get_clients", 0);
  item(&c[2], "Path", "clients.*{names.name}", 0);
  value_item(&c[3], NULL, "signal", "signal_power", NULL);
  value_item(&c[4], NULL, "bytes.rx", "derive", "rx");
  value_item(&c[5], NULL, "bytes.tx", "derive", "tx");
  return &plugin;
}

static void mac(char *buf, size_t size, int i) {
  snprintf(buf, size, "aa:bb:cc:dd:%02x:%02x", i / 256, i % 256);
}

/* luci-rpc getHostHints: MAC -> {name, ipaddrs}. */
static void names_reply(struct blob_buf *b) {
  blob_buf_init(b, 0);
  for (int i = 0; i < CLIENTS; i++) {
    char key[32], name[32];
    mac(key, sizeof(key), i);
    snprintf(name, sizeof(name), "host-%d.lan", i);
    void *t = blobmsg_open_table(b, key);
    blobmsg_add_string(b, "name", name);
    void *a = blobmsg_open_array(b, "ipaddrs");
    blobmsg_add_string(b, NULL, "192.0.2.1");
    blobmsg_close_array(b, a);
    blobmsg_close_table(b, t);
  }
}

/* hostapd get_clients, with the fields hostapd sends. */
static void clients_reply(struct blob_buf *b) {
  blob_buf_init(b, 0);
  blobmsg_add_u32(b, "freq", 5180);
  void *cs = blobmsg_open_table(b, "clients");
  for (int i = 0; i < CLIENTS; i++) {
    char key[32];
    mac(key, sizeof(key), i);
    void *c = blobmsg_open_table(b, key);
    blobmsg_add_u8(b, "auth", 1);
    blobmsg_add_u8(b, "assoc", 1);
    blobmsg_add_u8(b, "authorized", 1);
    blobmsg_add_u32(b, "aid", (uint32_t)i + 1);
    void *r = blobmsg_open_array(b, "rrm");
    for (int j = 0; j < 5; j++)
      blobmsg_add_u32(b, NULL, 0);
    blobmsg_close_array(b, r);
    void *e = blobmsg_open_array(b, "extended_capabilities");
    for (int j = 0; j < 8; j++)
      blobmsg_add_u32(b, NULL, 0);
    blobmsg_close_array(b, e);
    void *by = blobmsg_open_table(b, "bytes");
    blobmsg_add_u64(b, "rx", 123456789ull + (uint64_t)i);
    blobmsg_add_u64(b, "tx", 987654321ull + (uint64_t)i);
    blobmsg_close_table(b, by);
    blobmsg_add_u32(b, "signal", (uint32_t)(-40 - i % 40));
    blobmsg_add_u32(b, "inactive", 10);
    blobmsg_close_table(b, c);
  }
  blobmsg_close_table(b, cs);
}

static double now_s(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* Runs fn on msg for about a second; prints microseconds and allocations
 * per reply. */
static void measure(const char *what, ubus_query_t *q, struct blob_attr *msg) {
  int n = 0;
  long a0 = allocs;
  double t0 = now_s(), t;

  do {
    for (int i = 0; i < 100; i++)
      query_dispatch_reply(q, msg);
    n += 100;
    t = now_s() - t0;
  } while (t < 1.0);
  printf("%-28s %8.1f us/reply %8.1f allocations/reply\n", what, t * 1e6 / n,
         (double)(allocs - a0) / n);
}

int main(void) {
  if (ubus_plugin_config(bench_config()) != 0 || queries_num != 2) {
    fprintf(stderr, "bench: config failed\n");
    return 1;
  }
  for (size_t i = 0; i < queries_num; i++)
    if (query_init(queries[i]) != 0) {
      fprintf(stderr, "bench: query \"%s\" failed\n", queries[i]->name);
      return 1;
    }

  struct blob_buf names = {0}, clients = {0};
  names_reply(&names);
  clients_reply(&clients);
  query_dispatch_reply(queries[0], names.head);
  stub_reset();
  query_dispatch_reply(queries[1], clients.head);
  /* The stub keeps the first STUB_MAX values; later ones return at once,
   * so the times below are the plugin's own. */
  if (stub_dispatches_num != STUB_MAX ||
      strcmp(stub_dispatches[0].plugin_instance, "wifi-host-0.lan") != 0) {
    fprintf(stderr, "bench: %d values, first \"%s\"\n", stub_dispatches_num,
            stub_dispatches[0].plugin_instance);
    return 1;
  }

  printf("bench: %d clients, %zu bytes and %zu bytes of reply\n", CLIENTS,
         (size_t)blob_raw_len(names.head), (size_t)blob_raw_len(clients.head));
  measure("lookup refill (names)", queries[0], names.head);
  measure("walk + 900 values (wifi)", queries[1], clients.head);

  blob_buf_free(&names);
  blob_buf_free(&clients);
  ubus_plugin_shutdown();
  return 0;
}
