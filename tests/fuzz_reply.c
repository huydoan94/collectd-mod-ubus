/* SPDX-License-Identifier: MIT */
/* libFuzzer target: any bytes as the data of a ubus reply, read by
 * configured queries with a lookup, marks, several "*", indexes and a
 * query Path (make fuzz). libubus checks a reply's header, not the
 * attributes inside its data, so the walker must not trust them. */
#include "../src/ubus.c"

#include "real_config.h"
#include "unit.h"

int unit_failures;

int LLVMFuzzerInitialize(int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static oconfig_item_t *fuzz_config(void) {
  static oconfig_item_t plugin;
  oconfig_item_t *q = item(&plugin, "Plugin", "ubus", 3);

  oconfig_item_t *c = item(&q[0], "Query", "names", 3);
  item(&c[0], "Object", "o", 0);
  item(&c[1], "Method", "m", 0);
  value_item(&c[2], "name", "*.name", NULL, NULL);

  c = item(&q[1], "Query", "clients", 6);
  item(&c[0], "Object", "o", 0);
  item(&c[1], "Method", "m", 0);
  item(&c[2], "Path", "clients.*{names.name}", 0);
  value_item(&c[3], NULL, "signal", "gauge", NULL);
  value_item(&c[4], NULL, "bytes.rx", "derive", "rx");
  value_item(&c[5], NULL, "bytes.tx", "counter", "tx");

  c = item(&q[2], "Query", "deep", 5);
  item(&c[0], "Object", "o", 0);
  item(&c[1], "Method", "m", 0);
  value_item(&c[2], NULL, "*.*{names.name}.*", "gauge", NULL);
  value_item(&c[3], NULL, "@[*][1].x", "derive", "x");
  value_item(&c[4], NULL, "a[0][*]['b']", "gauge", "b");
  return &plugin;
}

/* A seed: a well-formed reply that reaches every value above. */
static void seed(const char *dir) {
  struct blob_buf b = {0};
  char path[4096];

  blob_buf_init(&b, 0);
  void *t = blobmsg_open_table(&b, "aa:bb");
  blobmsg_add_string(&b, "name", "phone");
  blobmsg_close_table(&b, t);
  t = blobmsg_open_table(&b, "clients");
  void *c = blobmsg_open_table(&b, "aa:bb");
  blobmsg_add_u32(&b, "signal", (uint32_t)-60);
  void *by = blobmsg_open_table(&b, "bytes");
  blobmsg_add_u64(&b, "rx", 1);
  blobmsg_add_u64(&b, "tx", 2);
  blobmsg_close_table(&b, by);
  blobmsg_close_table(&b, c);
  blobmsg_close_table(&b, t);
  void *a = blobmsg_open_array(&b, "a");
  void *a0 = blobmsg_open_array(&b, NULL);
  t = blobmsg_open_table(&b, NULL);
  blobmsg_add_double(&b, "b", 1.5);
  blobmsg_close_table(&b, t);
  blobmsg_close_array(&b, a0);
  blobmsg_close_array(&b, a);

  snprintf(path, sizeof(path), "%s/seed-reply", dir);
  FILE *fh = fopen(path, "w");
  if (fh != NULL) {
    fwrite(blob_data(b.head), 1, blob_len(b.head), fh);
    fclose(fh);
  }
  blob_buf_free(&b);
}

int LLVMFuzzerInitialize(int *argc, char ***argv) {
  (void)argc;
  (void)argv;
  if (ubus_plugin_config(fuzz_config()) != 0 || queries_num != 3)
    abort();
  for (size_t i = 0; i < queries_num; i++)
    if (query_init(queries[i]) != 0)
      abort();
  const char *dir = getenv("FUZZ_SEED_DIR");
  if (dir != NULL)
    seed(dir);
  return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  struct blob_buf b = {0};

  blob_buf_init(&b, 0);
  if (size > 0 && blob_put_raw(&b, data, size) == NULL) {
    blob_buf_free(&b);
    return 0;
  }
  stub_reset();
  for (size_t i = 0; i < queries_num; i++)
    query_dispatch_reply(queries[i], b.head);
  blob_buf_free(&b);
  return 0;
}
