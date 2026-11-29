/* SPDX-License-Identifier: MIT */
/* Host unit tests: the plugin is compiled into this file so its static
 * functions can be driven with synthetic input. */
#include "../src/ubus.c"

#include "unit.h"

int unit_failures;

/* Collects reply_walk callbacks for assertions. */
typedef struct {
  int num;
  char keys[256][DATA_MAX_NAME_LEN];
  int64_t ints[256];
  int types[256];
} walk_record_t;

static void walk_record(const ubus_query_t *q, const ubus_value_t *v,
                        const char *key, struct blob_attr *leaf, void *ctx) {
  walk_record_t *r = ctx;
  (void)q;
  (void)v;
  if (r->num >= 256)
    return;
  sstrncpy(r->keys[r->num], key != NULL ? key : "", DATA_MAX_NAME_LEN);
  r->types[r->num] = blobmsg_type(leaf);
  r->ints[r->num] = blobmsg_cast_s64(leaf);
  r->num++;
}

/* Walks path over the reply in b and records the matches. */
static walk_record_t walk(struct blob_buf *b, const char *path) {
  ubus_query_t q = {.name = "test"};
  ubus_value_t v = {0};
  walk_record_t r = {0};
  if (path_parse(&v, path, NULL, 0) == 0)
    reply_walk(&q, &v, b->head, walk_record, &r);
  value_free(&v);
  return r;
}

static void walk_table_leaf(void) {
  struct blob_buf b = {0};
  blob_buf_init(&b, 0);
  void *t = blobmsg_open_table(&b, "memory");
  blobmsg_add_u64(&b, "free", 1024);
  blobmsg_close_table(&b, t);
  walk_record_t r = walk(&b, "memory.free");
  EXPECT(r.num == 1);
  EXPECT(r.types[0] == BLOBMSG_TYPE_INT64 && r.ints[0] == 1024);
  EXPECT(r.keys[0][0] == '\0');
  blob_buf_free(&b);
}

/* {clients: [{signal: -60}, {signal: -70}]} */
static void build_clients(struct blob_buf *b) {
  blob_buf_init(b, 0);
  void *a = blobmsg_open_array(b, "clients");
  void *t = blobmsg_open_table(b, NULL);
  blobmsg_add_u32(b, "signal", (uint32_t)-60);
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, NULL);
  blobmsg_add_u32(b, "signal", (uint32_t)-70);
  blobmsg_close_table(b, t);
  blobmsg_close_array(b, a);
}

static void walk_array_index(void) {
  struct blob_buf b = {0};
  build_clients(&b);
  walk_record_t r = walk(&b, "clients.1.signal");
  EXPECT(r.num == 1 && r.ints[0] == -70);
  r = walk(&b, "clients.2.signal");
  EXPECT(r.num == 0);
  r = walk(&b, "clients.x.signal");
  EXPECT(r.num == 0);
  blob_buf_free(&b);
}

static void walk_wildcard_table(void) {
  struct blob_buf b = {0};
  blob_buf_init(&b, 0);
  void *t = blobmsg_open_table(&b, "phy0");
  blobmsg_add_u32(&b, "load", 12);
  blobmsg_close_table(&b, t);
  t = blobmsg_open_table(&b, "phy1");
  blobmsg_add_u32(&b, "load", 40);
  blobmsg_close_table(&b, t);
  walk_record_t r = walk(&b, "*.load");
  EXPECT(r.num == 2);
  EXPECT(r.num == 2 && strcmp(r.keys[0], "phy0") == 0 && r.ints[0] == 12);
  EXPECT(r.num == 2 && strcmp(r.keys[1], "phy1") == 0 && r.ints[1] == 40);
  blob_buf_free(&b);
}

static void walk_wildcard_array(void) {
  struct blob_buf b = {0};
  build_clients(&b);
  walk_record_t r = walk(&b, "clients.*.signal");
  EXPECT(r.num == 2);
  EXPECT(r.num == 2 && strcmp(r.keys[0], "0") == 0 && r.ints[0] == -60);
  EXPECT(r.num == 2 && strcmp(r.keys[1], "1") == 0 && r.ints[1] == -70);
  blob_buf_free(&b);
}

static void walk_through_scalar_skips(void) {
  struct blob_buf b = {0};
  blob_buf_init(&b, 0);
  blobmsg_add_string(&b, "memory", "x");
  blobmsg_add_u32(&b, "uptime", 5);
  walk_record_t r = walk(&b, "memory.free");
  EXPECT(r.num == 0);
  r = walk(&b, "uptime.more");
  EXPECT(r.num == 0);
  r = walk(&b, "*.x");
  EXPECT(r.num == 0);
  r = walk(&b, "missing");
  EXPECT(r.num == 0);
  blob_buf_free(&b);
}

static void wildcard_empty_table(void) {
  struct blob_buf b = {0};
  blob_buf_init(&b, 0);
  void *t = blobmsg_open_table(&b, "radios");
  blobmsg_close_table(&b, t);
  walk_record_t r = walk(&b, "radios.*");
  EXPECT(r.num == 0);
  blob_buf_free(&b);
}

static void wildcard_many_keys(void) {
  struct blob_buf b = {0};
  char name[16];
  blob_buf_init(&b, 0);
  for (int i = 0; i < 200; i++) {
    snprintf(name, sizeof(name), "c%d", i);
    void *t = blobmsg_open_table(&b, name);
    blobmsg_add_u32(&b, "signal", (uint32_t)i);
    blobmsg_close_table(&b, t);
  }
  walk_record_t r = walk(&b, "*.signal");
  EXPECT(r.num == 200);
  EXPECT(r.num == 200 && strcmp(r.keys[199], "c199") == 0 &&
         r.ints[199] == 199);
  blob_buf_free(&b);
}

/* Converts the first attribute of a one-field reply. */
static int convert_one(struct blob_buf *b, int ds_type, value_t *out) {
  return value_convert(blob_data(b->head), ds_type, out);
}

static void convert(void) {
  struct blob_buf b = {0};
  value_t out;

  blob_buf_init(&b, 0);
  blobmsg_add_u8(&b, "up", 1);
  EXPECT(convert_one(&b, DS_TYPE_GAUGE, &out) == 0 && out.gauge == 1.0);

  blob_buf_init(&b, 0);
  blobmsg_add_u32(&b, "n", (uint32_t)-5);
  EXPECT(convert_one(&b, DS_TYPE_COUNTER, &out) == -1);
  EXPECT(convert_one(&b, DS_TYPE_ABSOLUTE, &out) == -1);
  EXPECT(convert_one(&b, DS_TYPE_DERIVE, &out) == 0 && out.derive == -5);
  EXPECT(convert_one(&b, DS_TYPE_GAUGE, &out) == 0 && out.gauge == -5.0);

  blob_buf_init(&b, 0);
  blobmsg_add_u16(&b, "n", 7);
  EXPECT(convert_one(&b, DS_TYPE_COUNTER, &out) == 0 && out.counter == 7);

  blob_buf_init(&b, 0);
  blobmsg_add_double(&b, "d", 2.9);
  EXPECT(convert_one(&b, DS_TYPE_DERIVE, &out) == 0 && out.derive == 2);
  EXPECT(convert_one(&b, DS_TYPE_GAUGE, &out) == 0 && out.gauge == 2.9);

  blob_buf_init(&b, 0);
  blobmsg_add_double(&b, "d", NAN);
  EXPECT(convert_one(&b, DS_TYPE_DERIVE, &out) == -1);
  EXPECT(convert_one(&b, DS_TYPE_GAUGE, &out) == 0 && isnan(out.gauge));

  blob_buf_init(&b, 0);
  blobmsg_add_double(&b, "d", 1e300);
  EXPECT(convert_one(&b, DS_TYPE_DERIVE, &out) == -1);

  blob_buf_init(&b, 0);
  blobmsg_add_string(&b, "s", "12");
  EXPECT(convert_one(&b, DS_TYPE_GAUGE, &out) == -1);
  blob_buf_free(&b);
}

static void identity(const char *query, const char *path, const char *type,
                     const char *type_instance, const char *plugin_instance,
                     const char *key, value_list_t *vl) {
  ubus_query_t q = {.name = (char *)query};
  ubus_value_t v = {0};
  EXPECT(path_parse(&v, path, NULL, 0) == 0);
  v.type = (char *)type;
  v.type_instance = (char *)type_instance;
  v.plugin_instance = (char *)plugin_instance;
  memset(vl, 0, sizeof(*vl));
  value_identity(&q, &v, key, vl);
  v.type = v.type_instance = v.plugin_instance = NULL;
  value_free(&v);
}

static void identity_defaults(void) {
  value_list_t vl;
  identity("system", "memory.free", "memory", NULL, NULL, NULL, &vl);
  EXPECT(strcmp(vl.plugin, "ubus") == 0);
  EXPECT(strcmp(vl.plugin_instance, "system") == 0);
  EXPECT(strcmp(vl.type, "memory") == 0);
  EXPECT(strcmp(vl.type_instance, "free") == 0);

  identity("system", "uptime", "uptime", NULL, NULL, NULL, &vl);
  EXPECT(strcmp(vl.type_instance, "") == 0);

  identity("system", "*.load", "percent", NULL, NULL, "phy0", &vl);
  EXPECT(strcmp(vl.plugin_instance, "system-phy0") == 0);
  EXPECT(strcmp(vl.type_instance, "load") == 0);

  identity("system", "*.load", "percent", "busy", "radio", "phy0", &vl);
  EXPECT(strcmp(vl.plugin_instance, "radio-phy0") == 0);
  EXPECT(strcmp(vl.type_instance, "busy") == 0);

  /* Bracket steps name values like dot steps; an index by its digits. */
  identity("ap1", "[\"hostapd.phy1-ap0\"][*].signal", "signal_power", NULL,
           NULL, "aa:bb", &vl);
  EXPECT(strcmp(vl.plugin_instance, "ap1-aa_bb") == 0);
  EXPECT(strcmp(vl.type_instance, "signal") == 0);

  identity("ap1", "@[\"hostapd.phy1-ap0\"]", "gauge", NULL, NULL, NULL, &vl);
  EXPECT(strcmp(vl.type_instance, "hostapd.phy1-ap0") == 0);

  identity("q", "load[2]", "gauge", NULL, NULL, NULL, &vl);
  EXPECT(strcmp(vl.type_instance, "2") == 0);

  /* Several wildcards: the joined keys follow the query name. */
  identity("usteer-sta", "*.*.signal", "signal_power", NULL, NULL,
           "hostapd.phy1-ap0-aa:bb", &vl);
  EXPECT(strcmp(vl.plugin_instance, "usteer-sta-hostapd.phy1-ap0-aa_bb") == 0);
  EXPECT(strcmp(vl.type_instance, "signal") == 0);
}

static void sanitize_long_and_odd_keys(void) {
  value_list_t vl;
  char s[] = "aa:bb/c d\xc3";
  name_sanitize(s);
  EXPECT(strcmp(s, "aa_bb_c_d_") == 0);

  char key[301];
  memset(key, 'k', 300);
  key[300] = '\0';
  identity("q", "*.x", "gauge", NULL, NULL, key, &vl);
  EXPECT(strlen(vl.plugin_instance) == DATA_MAX_NAME_LEN - 1);
  EXPECT(strncmp(vl.plugin_instance, "q-kkk", 5) == 0);

  identity("q", "*.x", "gauge", NULL, NULL, "aa:bb", &vl);
  EXPECT(strcmp(vl.plugin_instance, "q-aa_bb") == 0);
}

static void args_valid(void) {
  ubus_query_t q = {.name = "t"};
  EXPECT(query_args_set(&q, "{\"device\":\"phy0-ap0\"}") == 0);
  struct blob_attr *attr = blob_data(q.args.head);
  EXPECT(blob_len(q.args.head) > 0);
  EXPECT(blobmsg_type(attr) == BLOBMSG_TYPE_STRING);
  EXPECT(strcmp(blobmsg_name(attr), "device") == 0);
  EXPECT(strcmp(blobmsg_get_string(attr), "phy0-ap0") == 0);
  blob_buf_free(&q.args);
}

static void args_invalid(void) {
  const char *bad[] = {"{bad", "[1,2]", "\"x\"", ""};
  for (size_t i = 0; i < STATIC_ARRAY_SIZE(bad); i++) {
    ubus_query_t q = {.name = "t"};
    int status = query_args_set(&q, bad[i]);
    if (status != -1)
      fprintf(stderr, "args_invalid: accepted \"%s\"\n", bad[i]);
    EXPECT(status == -1);
    blob_buf_free(&q.args);
  }
}

/* Adds a value to q; the strings stay owned by the caller's literals until
 * query_values_clear() detaches them. */
static void add_value(ubus_query_t *q, const char *path, const char *type,
                      const char *type_instance) {
  ubus_value_t *v = &q->values[q->values_num++];
  memset(v, 0, sizeof(*v));
  EXPECT(path_parse(v, path, NULL, 0) == 0);
  v->path = (char *)path;
  v->type = (char *)type;
  v->type_instance = (char *)type_instance;
  const data_set_t *ds = plugin_get_ds(type);
  const data_source_t *source = ds != NULL ? ds->ds : NULL;
  v->ds_type = source != NULL ? source->type : DS_TYPE_GAUGE;
}

static void query_values_clear(ubus_query_t *q) {
  for (size_t i = 0; i < q->values_num; i++) {
    ubus_value_t *v = &q->values[i];
    v->path = v->type = v->type_instance = NULL;
    value_free(v);
  }
  q->values_num = 0;
}

static void dup_detect(void) {
  ubus_value_t values[4];
  ubus_query_t q = {.name = "system", .values = values};

  add_value(&q, "memory.free", "memory", NULL);
  add_value(&q, "memory.free", "memory", NULL);
  EXPECT(query_check_duplicates(&q) == -1);
  query_values_clear(&q);

  add_value(&q, "memory.free", "memory", "a");
  add_value(&q, "memory.free", "memory", "b");
  EXPECT(query_check_duplicates(&q) == 0);
  query_values_clear(&q);

  add_value(&q, "*.load", "percent", NULL);
  add_value(&q, "*.noise", "percent", NULL);
  EXPECT(query_check_duplicates(&q) == 0);
  query_values_clear(&q);

  add_value(&q, "*.load", "percent", NULL);
  add_value(&q, "radios.*.load", "percent", NULL);
  EXPECT(query_check_duplicates(&q) == -1);
  query_values_clear(&q);

  add_value(&q, "*.*.signal", "signal_power", NULL);
  add_value(&q, "[*][*].signal", "signal_power", NULL);
  EXPECT(query_check_duplicates(&q) == -1);
  query_values_clear(&q);

  /* Different numbers of keys give different names. */
  add_value(&q, "*.signal", "signal_power", NULL);
  add_value(&q, "*.*.signal", "signal_power", NULL);
  EXPECT(query_check_duplicates(&q) == 0);
  query_values_clear(&q);
}

static void dispatch_reply(void) {
  ubus_value_t values[4];
  ubus_query_t q = {.name = "system", .values = values};
  struct blob_buf b = {0};

  /* Shape of `ubus call system info`. */
  blob_buf_init(&b, 0);
  blobmsg_add_u32(&b, "localtime", 1764240000);
  blobmsg_add_u32(&b, "uptime", 1234);
  void *a = blobmsg_open_array(&b, "load");
  blobmsg_add_u32(&b, NULL, 100);
  blobmsg_close_array(&b, a);
  void *t = blobmsg_open_table(&b, "memory");
  blobmsg_add_u64(&b, "total", 1000000);
  blobmsg_add_u64(&b, "free", 400000);
  blobmsg_add_u64(&b, "available", 600000);
  blobmsg_close_table(&b, t);

  add_value(&q, "memory.free", "memory", NULL);
  add_value(&q, "memory.available", "memory", NULL);
  add_value(&q, "uptime", "uptime", NULL);
  add_value(&q, "memory.missing", "memory", NULL);

  stub_reset();
  query_dispatch_reply(&q, b.head);
  EXPECT(stub_dispatches_num == 3);
  if (stub_dispatches_num == 3) {
    stub_dispatch_t *d = stub_dispatches;
    EXPECT(strcmp(d[0].plugin, "ubus") == 0);
    EXPECT(strcmp(d[0].plugin_instance, "system") == 0);
    EXPECT(strcmp(d[0].type, "memory") == 0);
    EXPECT(strcmp(d[0].type_instance, "free") == 0);
    EXPECT(d[0].gauge == 400000.0);
    EXPECT(strcmp(d[1].type_instance, "available") == 0);
    EXPECT(d[1].gauge == 600000.0);
    EXPECT(strcmp(d[2].type, "uptime") == 0);
    EXPECT(strcmp(d[2].type_instance, "") == 0);
    EXPECT(d[2].gauge == 1234.0);
  }
  query_values_clear(&q);
  blob_buf_free(&b);
}

static void dispatch_counter_skips_negative(void) {
  ubus_value_t values[1];
  ubus_query_t q = {.name = "c", .values = values};
  struct blob_buf b = {0};

  blob_buf_init(&b, 0);
  blobmsg_add_u32(&b, "n", (uint32_t)-1);
  add_value(&q, "n", "counter", NULL);
  stub_reset();
  query_dispatch_reply(&q, b.head);
  EXPECT(stub_dispatches_num == 0);
  query_values_clear(&q);
  blob_buf_free(&b);
}

/* usteer-style reply: {"hostapd.phy1-ap0": {"aa:bb": {"signal": -67},
 * "cc:dd": {"signal": -75}}, "0": {"signal": 1}} */
static void build_dotted(struct blob_buf *b) {
  blob_buf_init(b, 0);
  void *ap = blobmsg_open_table(b, "hostapd.phy1-ap0");
  void *t = blobmsg_open_table(b, "aa:bb");
  blobmsg_add_u32(b, "signal", (uint32_t)-67);
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, "cc:dd");
  blobmsg_add_u32(b, "signal", (uint32_t)-75);
  blobmsg_close_table(b, t);
  blobmsg_close_table(b, ap);
  t = blobmsg_open_table(b, "0");
  blobmsg_add_u32(b, "signal", 1);
  blobmsg_close_table(b, t);
}

static void walk_dotted_keys(void) {
  struct blob_buf b = {0};
  build_dotted(&b);
  walk_record_t r = walk(&b, "[\"hostapd.phy1-ap0\"].*.signal");
  EXPECT(r.num == 2);
  EXPECT(r.num == 2 && strcmp(r.keys[0], "aa:bb") == 0 && r.ints[0] == -67);
  EXPECT(r.num == 2 && strcmp(r.keys[1], "cc:dd") == 0 && r.ints[1] == -75);
  r = walk(&b, "@[\"hostapd.phy1-ap0\"][*].signal");
  EXPECT(r.num == 2);
  r = walk(&b, "@['hostapd.phy1-ap0']['cc:dd'].signal");
  EXPECT(r.num == 1 && r.ints[0] == -75 && r.keys[0][0] == '\0');
  /* The dot form still splits at every dot. */
  r = walk(&b, "hostapd.phy1-ap0.*.signal");
  EXPECT(r.num == 0);
  blob_buf_free(&b);
}

static void walk_index_kinds(void) {
  struct blob_buf b = {0};
  build_clients(&b);
  walk_record_t r = walk(&b, "clients[1].signal");
  EXPECT(r.num == 1 && r.ints[0] == -70);
  r = walk(&b, "clients[\"1\"].signal");
  EXPECT(r.num == 1 && r.ints[0] == -70);
  r = walk(&b, "clients[*].signal");
  EXPECT(r.num == 2 && strcmp(r.keys[1], "1") == 0);
  blob_buf_free(&b);

  /* [N] never matches a table key; a key "0" does. */
  build_dotted(&b);
  r = walk(&b, "[0].signal");
  EXPECT(r.num == 0);
  r = walk(&b, "0.signal");
  EXPECT(r.num == 1 && r.ints[0] == 1);
  r = walk(&b, "[\"0\"].signal");
  EXPECT(r.num == 1 && r.ints[0] == 1);
  blob_buf_free(&b);
}

/* {"hostapd.phy0-ap0": {"ee:01": {"signal": -26}},
 *  "hostapd.phy1-ap0": {"aa:bb": {"signal": -67}, "cc:dd": {"signal": -75}},
 *  "m": [[1, 2], [3]]} */
static void build_two_levels(struct blob_buf *b) {
  blob_buf_init(b, 0);
  void *ap = blobmsg_open_table(b, "hostapd.phy0-ap0");
  void *t = blobmsg_open_table(b, "ee:01");
  blobmsg_add_u32(b, "signal", (uint32_t)-26);
  blobmsg_close_table(b, t);
  blobmsg_close_table(b, ap);
  ap = blobmsg_open_table(b, "hostapd.phy1-ap0");
  t = blobmsg_open_table(b, "aa:bb");
  blobmsg_add_u32(b, "signal", (uint32_t)-67);
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, "cc:dd");
  blobmsg_add_u32(b, "signal", (uint32_t)-75);
  blobmsg_close_table(b, t);
  blobmsg_close_table(b, ap);
  void *m = blobmsg_open_array(b, "m");
  void *row = blobmsg_open_array(b, NULL);
  blobmsg_add_u32(b, NULL, 1);
  blobmsg_add_u32(b, NULL, 2);
  blobmsg_close_array(b, row);
  row = blobmsg_open_array(b, NULL);
  blobmsg_add_u32(b, NULL, 3);
  blobmsg_close_array(b, row);
  blobmsg_close_array(b, m);
}

static void walk_several_wildcards(void) {
  struct blob_buf b = {0};
  build_two_levels(&b);

  walk_record_t r = walk(&b, "*.*.signal");
  EXPECT(r.num == 3);
  EXPECT(r.num == 3 && strcmp(r.keys[0], "hostapd.phy0-ap0-ee:01") == 0 &&
         r.ints[0] == -26);
  EXPECT(r.num == 3 && strcmp(r.keys[1], "hostapd.phy1-ap0-aa:bb") == 0 &&
         r.ints[1] == -67);
  EXPECT(r.num == 3 && strcmp(r.keys[2], "hostapd.phy1-ap0-cc:dd") == 0 &&
         r.ints[2] == -75);

  r = walk(&b, "m[*][*]");
  EXPECT(r.num == 3);
  EXPECT(r.num == 3 && strcmp(r.keys[0], "0-0") == 0 && r.ints[0] == 1);
  EXPECT(r.num == 3 && strcmp(r.keys[1], "0-1") == 0 && r.ints[1] == 2);
  EXPECT(r.num == 3 && strcmp(r.keys[2], "1-0") == 0 && r.ints[2] == 3);

  /* A literal step between two wildcards. */
  r = walk(&b, "*.aa:bb.*");
  EXPECT(r.num == 1 && strcmp(r.keys[0], "hostapd.phy1-ap0-signal") == 0);
  blob_buf_free(&b);
}

/* Reply shapes a service may send after an update, or by mistake: random
 * trees of tables, arrays and leaves of every blobmsg type, with keys that
 * collide with path syntax, read through random paths. Run under
 * AddressSanitizer, this checks that no reply can make the walk, naming or
 * conversion read or write out of bounds. Deterministic seed. */
static uint32_t fuzz_state = 0x2545F491;

static uint32_t fuzz_next(void) {
  fuzz_state ^= fuzz_state << 13;
  fuzz_state ^= fuzz_state >> 17;
  fuzz_state ^= fuzz_state << 5;
  return fuzz_state;
}

static const char *fuzz_keys[] = {
    "a",     "b",   "a.b", "*",      "0",   "1", "hostapd.phy1-ap0",
    "aa:bb", "[x]", "\"",  "signal", "k-k", "@", "",
};

static void fuzz_tree(struct blob_buf *b, const char *name, int depth) {
  uint32_t kind = fuzz_next() % (depth > 3 ? 8 : 10);
  char long_key[300];

  if (fuzz_next() % 16 == 0 && name != NULL) {
    memset(long_key, 'k', sizeof(long_key) - 1);
    long_key[sizeof(long_key) - 1] = '\0';
    name = long_key;
  }
  switch (kind) {
  case 0:
    blobmsg_add_u8(b, name, (uint8_t)fuzz_next());
    break;
  case 1:
    blobmsg_add_u16(b, name, (uint16_t)fuzz_next());
    break;
  case 2:
    blobmsg_add_u32(b, name, fuzz_next());
    break;
  case 3:
    blobmsg_add_u64(b, name, ((uint64_t)fuzz_next() << 32) | fuzz_next());
    break;
  case 4: {
    double d[] = {-1.5, 0.0, 1e300, -1e300, NAN, INFINITY, 9.3e18};
    blobmsg_add_double(b, name, d[fuzz_next() % STATIC_ARRAY_SIZE(d)]);
    break;
  }
  case 5:
    blobmsg_add_string(b, name, "12");
    break;
  case 6:
    blobmsg_add_u8(b, name, fuzz_next() % 2); /* bool on the wire */
    break;
  case 7:
    blobmsg_add_field(b, BLOBMSG_TYPE_UNSPEC, name, NULL, 0);
    break;
  default: {
    bool table = kind == 8;
    void *c = table ? blobmsg_open_table(b, name) : blobmsg_open_array(b, name);
    uint32_t n = fuzz_next() % 5;
    for (uint32_t i = 0; i < n; i++)
      fuzz_tree(b,
                table ? fuzz_keys[fuzz_next() % STATIC_ARRAY_SIZE(fuzz_keys)]
                      : NULL,
                depth + 1);
    if (table)
      blobmsg_close_table(b, c);
    else
      blobmsg_close_array(b, c);
  }
  }
}

static const char *fuzz_steps[] = {
    "a",
    "b",
    "*",
    "0",
    "1",
    "signal",
    "[0]",
    "[1]",
    "[*]",
    "[\"a.b\"]",
    "['hostapd.phy1-ap0']",
    "aa:bb",
    "[\"*\"]",
    "k-k",
};

static void fuzz_path(char *out, size_t size) {
  size_t len = 0;
  uint32_t n = 1 + fuzz_next() % 5;

  out[0] = '\0';
  for (uint32_t i = 0; i < n; i++) {
    const char *step = fuzz_steps[fuzz_next() % STATIC_ARRAY_SIZE(fuzz_steps)];
    const char *sep = (i == 0 || step[0] == '[') ? "" : ".";
    int w = snprintf(out + len, size - len, "%s%s", sep, step);
    if (w < 0 || (size_t)w >= size - len)
      return;
    len += (size_t)w;
  }
}

static void fuzz_replies(void) {
  const char *types[] = {"gauge", "derive", "counter", "absolute"};
  long matched = 0, dispatched = 0, wildcard_matches = 0;

  for (int round = 0; round < 12000; round++) {
    ubus_value_t values[4];
    ubus_query_t q = {.name = "fuzz", .values = values};
    char paths[4][128];
    struct blob_buf b = {0};

    blob_buf_init(&b, 0);
    uint32_t n = 1 + fuzz_next() % 6;
    for (uint32_t i = 0; i < n; i++)
      fuzz_tree(&b, fuzz_keys[fuzz_next() % STATIC_ARRAY_SIZE(fuzz_keys)], 0);

    for (int i = 0; i < 4; i++) {
      fuzz_path(paths[i], sizeof(paths[i]));
      ubus_value_t *v = &q.values[q.values_num];
      memset(v, 0, sizeof(*v));
      if (path_parse(v, paths[i], NULL, 0) != 0)
        continue;
      v->path = paths[i];
      v->type = (char *)types[fuzz_next() % STATIC_ARRAY_SIZE(types)];
      const data_set_t *ds = plugin_get_ds(v->type);
      const data_source_t *source = ds != NULL ? ds->ds : NULL;
      v->ds_type = source != NULL ? source->type : DS_TYPE_GAUGE;
      q.values_num++;
    }

    stub_reset();
    query_dispatch_reply(&q, b.head);
    dispatched += stub_dispatches_num;
    query_dispatch_reply(&q, NULL);
    for (size_t i = 0; i < q.values_num; i++) {
      walk_record_t r = {0};
      reply_walk(&q, &q.values[i], b.head, walk_record, &r);
      matched += r.num;
      if (value_wildcards(&q.values[i]) > 1)
        wildcard_matches += r.num;
    }
    query_values_clear(&q);
    blob_buf_free(&b);
  }
  /* The random paths must really reach numbers, or the test proves nothing. */
  printf("fuzz: %ld matches (%ld under several \"*\"), %ld dispatched\n",
         matched, wildcard_matches, dispatched);
  EXPECT(matched > 2500 && wildcard_matches > 100 && dispatched > 1500);
}

int main(void) {
  path_syntax_tests();
  walk_several_wildcards();
  walk_dotted_keys();
  walk_index_kinds();
  walk_table_leaf();
  walk_array_index();
  walk_wildcard_table();
  walk_wildcard_array();
  walk_through_scalar_skips();
  wildcard_empty_table();
  wildcard_many_keys();
  convert();
  identity_defaults();
  sanitize_long_and_odd_keys();
  args_valid();
  args_invalid();
  dup_detect();
  dispatch_reply();
  dispatch_counter_skips_negative();
  fuzz_replies();
  if (unit_failures) {
    fprintf(stderr, "unit: %d failure(s)\n", unit_failures);
    return 1;
  }
  printf("unit: all passed\n");
  return 0;
}
