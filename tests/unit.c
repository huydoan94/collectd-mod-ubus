/* SPDX-License-Identifier: MIT */
/* Host unit tests: the plugin is compiled into this file so its static
 * functions can be driven with synthetic input. */
#include "../src/ubus.c"

#include "unit.h"

int unit_failures;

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

/* A value as config leaves it, all strings owned by the value. */
static void value_make(ubus_value_t *v, const char *leaf, const char *type) {
  memset(v, 0, sizeof(*v));
  v->leaf = leaf != NULL ? strdup(leaf) : NULL;
  v->type = type != NULL ? strdup(type) : NULL;
  const data_set_t *ds = type != NULL ? plugin_get_ds(type) : NULL;
  const data_source_t *source = ds != NULL ? ds->ds : NULL;
  v->ds_type = source != NULL ? source->type : DS_TYPE_GAUGE;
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

static void same_call_rules(void) {
  ubus_query_t a = {.name = "a", .object = "usteer", .method = "get"};
  ubus_query_t b = {.name = "b", .object = "usteer", .method = "get"};

  blob_buf_init(&a.args, 0);
  blob_buf_init(&b.args, 0);
  a.interval = b.interval = TIME_T_TO_CDTIME_T(2);
  EXPECT(query_same_call(&a, &b));
  b.method = "other";
  EXPECT(!query_same_call(&a, &b));
  b.method = "get";
  b.object = "usteer2";
  EXPECT(!query_same_call(&a, &b));
  b.object = "usteer";
  b.interval = TIME_T_TO_CDTIME_T(3);
  EXPECT(!query_same_call(&a, &b));
  b.interval = a.interval;
  EXPECT(query_args_set(&a, "{\"a\": 1}") == 0);
  EXPECT(query_args_set(&b, "{\"a\": 2}") == 0);
  EXPECT(!query_same_call(&a, &b));
  EXPECT(query_args_set(&b, "{\"a\": 1}") == 0);
  EXPECT(query_same_call(&a, &b));
  EXPECT(query_args_set(&a, "{}") == 0);
  blob_buf_init(&b.args, 0); /* no Args at all */
  EXPECT(query_same_call(&a, &b));
  blob_buf_free(&a.args);
  blob_buf_free(&b.args);
}

static void calls_grouping(void) {
  ubus_query_t q[4] = {
      {.name = "sta", .object = "usteer", .method = "get"},
      {.name = "other", .object = "usteer", .method = "local"},
      {.name = "lm", .object = "usteer", .method = "get"},
      {.name = "names", .object = "usteer", .method = "get"},
  };

  for (int i = 0; i < 4; i++) {
    blob_buf_init(&q[i].args, 0);
    q[i].interval = TIME_T_TO_CDTIME_T(1);
    EXPECT(calls_add(&q[i]) == 0);
  }
  EXPECT(calls_num == 2);
  if (calls_num == 2) {
    EXPECT(calls[0]->queries_num == 3 && calls[0]->queries[1] == &q[2]);
    EXPECT(strcmp(calls[0]->label, "queries \"sta\", \"lm\", \"names\"") == 0);
    EXPECT(strcmp(calls[1]->label, "query \"other\"") == 0);
  }
  for (size_t i = 0; i < calls_num; i++)
    call_free(calls[i]);
  sfree(calls);
  calls_num = 0;
  for (int i = 0; i < 4; i++)
    blob_buf_free(&q[i].args);
}

/* The JSON of a blob buffer, for comparisons. */
static bool json_is(const struct blob_buf *b, const char *want) {
  const bool as_list = true; /* the whole buffer, braces included */
  char *got = blobmsg_format_json(b->head, as_list);
  bool same = got != NULL && strcmp(got, want) == 0;
  if (!same)
    fprintf(stderr, "json: got %s\n      want %s\n", got, want);
  free(got);
  return same;
}

/* A lookup query "names" (hints get) and two usteer queries sharing one
 * call ("sta" with three values, "lm" with a query Path), as config and
 * init leave them. */
typedef struct {
  ubus_value_t sv[3], lv[1], nv[1];
  ubus_query_t sta, lm, names;
  ubus_query_t *list[3];
} fixture_t;

static void fixture_init(fixture_t *f) {
  memset(f, 0, sizeof(*f));
  f->names = (ubus_query_t){.name = strdup("names"),
                            .object = strdup("hints"),
                            .method = strdup("get"),
                            .values = f->nv};
  f->sta = (ubus_query_t){.name = strdup("sta"),
                          .object = strdup("usteer"),
                          .method = strdup("get"),
                          .values = f->sv};
  f->lm = (ubus_query_t){.name = strdup("lm"),
                         .object = strdup("usteer"),
                         .method = strdup("get"),
                         .values = f->lv,
                         .root = strdup("*.*{names.name}")};
  ubus_query_t *qs[3] = {&f->names, &f->sta, &f->lm};
  ubus_value_t *nv = f->nv, *sv = f->sv, *lv = f->lv;
  value_make(&nv[0], "*.name", NULL);
  nv[0].name = strdup("name");
  value_make(&sv[0], "*.*{names.name}.signal", "signal_power");
  value_make(&sv[1], "*.*.btm", "gauge");
  sv[1].type_instance = strdup("btm");
  value_make(&sv[2], "a.b", "gauge");
  sv[2].plugin_instance = strdup("radio");
  value_make(&lv[0], "measurements[*].rssi", "signal_power");
  qs[0]->values_num = 1;
  qs[1]->values_num = 3;
  qs[2]->values_num = 1;
  queries = f->list;
  queries_num = 3;
  for (int i = 0; i < 3; i++) {
    blob_buf_init(&qs[i]->args, 0);
    qs[i]->interval = TIME_T_TO_CDTIME_T(2);
    f->list[i] = qs[i];
    EXPECT(calls_add(qs[i]) == 0);
  }
  for (size_t i = 0; i < calls_num; i++)
    EXPECT(call_request_build(calls[i]) == 0);
}

static void fixture_free(fixture_t *f) {
  for (size_t i = 0; i < calls_num; i++)
    call_free(calls[i]);
  sfree(calls);
  calls_num = 0;
  for (int i = 0; i < 3; i++) {
    ubus_query_t *q = f->list[i];
    for (size_t j = 0; j < q->values_num; j++)
      value_free(&q->values[j]);
    blob_buf_free(&q->args);
    sfree(q->name);
    sfree(q->object);
    sfree(q->method);
    sfree(q->root);
  }
  queries = NULL;
  queries_num = 0;
}

/* The read requests rpcd gets: every path with its naming parts, every
 * lookup, the wait. */
static void request_flow(void) {
  fixture_t f;
  fixture_init(&f);
  EXPECT(calls_num == 2);
  EXPECT(json_is(&calls[0]->msg,
                 "{\"object\":\"hints\",\"method\":\"get\",\"args\":{},"
                 "\"paths\":[{\"path\":\"*.name\",\"lookup\":\"names.name\"}],"
                 "\"lookups\":[\"names.name\"],\"wait\":2000}"));
  EXPECT(json_is(
      &calls[1]->msg,
      "{\"object\":\"usteer\",\"method\":\"get\",\"args\":{},\"paths\":["
      "{\"path\":\"*.*{names.name}.signal\",\"base\":\"sta\",\"type\":"
      "\"signal_power\"},"
      "{\"path\":\"*.*.btm\",\"base\":\"sta\",\"type\":\"gauge\",\"ti\":"
      "\"btm\"},"
      "{\"path\":\"a.b\",\"base\":\"radio\",\"type\":\"gauge\"},"
      "{\"root\":\"*.*{names.name}\",\"path\":\"measurements[*].rssi\","
      "\"base\":\"lm\",\"type\":\"signal_power\"}],"
      "\"lookups\":[\"names.name\"],\"wait\":2000}"));
  const ubus_slot_t *slots = calls[1]->slots;
  EXPECT(calls[1]->slots_num == 4 && slots[3].query == &f.lm);
  fixture_free(&f);
}

static bool dispatched(const char *plugin_instance, const char *type_instance,
                       double gauge) {
  for (int i = 0; i < stub_dispatches_num; i++) {
    const stub_dispatch_t *d = &stub_dispatches[i];
    if (strcmp(d->plugin_instance, plugin_instance) == 0 &&
        strcmp(d->type_instance, type_instance) == 0 && d->gauge == gauge)
      return true;
  }
  fprintf(stderr, "not dispatched: %s/%s = %g\n", plugin_instance,
          type_instance, gauge);
  return false;
}

/* Feeds a read reply (JSON) to call c as libubus would. */
static void read_json(ubus_call_t *c, const char *json) {
  struct blob_buf b = {0};
  struct ubus_request req = {.priv = c};

  blob_buf_init(&b, 0);
  EXPECT(json == NULL || blobmsg_add_json_from_string(&b, json));
  read_reply(&req, 0, json != NULL ? b.head : NULL);
  blob_buf_free(&b);
}

static void read_flow(void) {
  fixture_t f;
  fixture_init(&f);
  ubus_call_t *c = calls[1]; /* sta and lm: slots sv0 sv1 sv2 lv0 */

  stub_reset();
  read_json(c, "{\"values\":["
               "[0,\"sta-hostapd.phy1-ap0-phone-1.lan\",\"signal\",-61],"
               "[1,\"sta-hostapd.phy1-ap0-aa_bb\",\"btm\",1],"
               "[2,\"radio\",\"b\",7],"
               "[3,\"lm-hostapd.phy1-ap0-phone-1.lan-0\",\"rssi\",-55]]}");
  EXPECT(stub_dispatches_num == 4);
  EXPECT(dispatched("sta-hostapd.phy1-ap0-phone-1.lan", "signal", -61));
  EXPECT(dispatched("sta-hostapd.phy1-ap0-aa_bb", "btm", 1));
  EXPECT(dispatched("radio", "b", 7));
  EXPECT(dispatched("lm-hostapd.phy1-ap0-phone-1.lan-0", "rssi", -55));
  EXPECT(strcmp(stub_dispatches[0].plugin, "ubus") == 0 &&
         strcmp(stub_dispatches[0].type, "signal_power") == 0);

  /* Names longer than collectd's are cut, not refused. */
  char longer[301];
  memset(longer, 'k', 300);
  longer[300] = '\0';
  char *json = ssnprintf_alloc("{\"values\":[[2,\"%s\",\"t\",1]]}", longer);
  stub_reset();
  read_json(c, json);
  sfree(json);
  EXPECT(stub_dispatches_num == 1 &&
         strlen(stub_dispatches[0].plugin_instance) == DATA_MAX_NAME_LEN - 1);

  /* Malformed entries are skipped, the rest still dispatched. */
  stub_reset();
  read_json(c, "{\"values\":[[9,\"x\",\"\",1],[-1,\"x\",\"\",1],"
               "[0,5,\"\",1],[0,\"k\",\"\"],[0,\"k\",\"\",\"text\"],"
               "[\"0\",\"k\",\"\",1],7,[0,\"k\",\"\",1,2],[0,\"k\",3,1],"
               "[1,\"ok\",\"btm\",3]],\"other\":[[0,\"x\",\"\",1]]}");
  EXPECT(stub_dispatches_num == 1 && dispatched("ok", "btm", 3));
  stub_reset();
  read_json(c, NULL);
  read_json(c, "{}");
  read_json(c, "{\"values\":{\"0\":1}}");
  EXPECT(stub_dispatches_num == 0);

  /* A reply rpcd kept from a slow call is dispatched and marked late. */
  c->late = false;
  read_json(c, "{\"values\":[[1,\"late\",\"btm\",4]],\"late\":true}");
  EXPECT(c->late && dispatched("late", "btm", 4));
  c->late = false;
  read_json(c, "{\"late\":\"yes\"}");
  EXPECT(!c->late);
  fixture_free(&f);
}

/* rpcd's errors: logged once, the query dropped, the request rebuilt
 * without it; a warning when none is left. */
static void read_errors(void) {
  fixture_t f;
  fixture_init(&f);
  ubus_call_t *c = calls[1];

  stub_reset();
  read_json(c, "{\"values\":[[3,\"lm-x\",\"rssi\",-50]],\"errors\":["
               "[2,\"invalid Path \\\"a..b\\\": empty key at offset 2\"],"
               "[0,\"again, same query\"],[9,\"no such path\"],"
               "[\"1\",\"x\"],[1,5],[1]]}");
  EXPECT(f.sta.invalid && !f.lm.invalid && c->dropped);
  EXPECT(stub_log_counts[LOG_ERR] == 2);
  EXPECT(dispatched("lm-x", "rssi", -50));
  EXPECT(call_request_build(c) == 0);
  const ubus_slot_t *slots = c->slots;
  EXPECT(c->slots_num == 1 && slots[0].value == &f.lv[0]);
  EXPECT(strcmp(c->label, "query \"lm\"") == 0);

  stub_reset();
  queries_left_check();
  EXPECT(stub_log_counts[LOG_WARNING] == 0);
  f.lm.invalid = f.names.invalid = true;
  queries_left_check();
  EXPECT(stub_log_counts[LOG_WARNING] == 1);
  fixture_free(&f);
}

/* Replies rpcd should never send, or anything posing as it: no crash and
 * no read past an attribute. */
static void bad_replies(void) {
  fixture_t f;
  fixture_init(&f);
  struct blob_buf b = {0};
  struct ubus_request req = {.priv = calls[1]};

  /* Strings without their NUL, in a value and in an error. */
  blob_buf_init(&b, 0);
  void *a = blobmsg_open_array(&b, "values");
  void *t = blobmsg_open_array(&b, NULL);
  blobmsg_add_u32(&b, NULL, 0);
  blobmsg_add_field(&b, BLOBMSG_TYPE_STRING, NULL, "abcd", 4);
  blobmsg_add_string(&b, NULL, "");
  blobmsg_add_u32(&b, NULL, 5);
  blobmsg_close_array(&b, t);
  blobmsg_close_array(&b, a);
  a = blobmsg_open_array(&b, "errors");
  t = blobmsg_open_array(&b, NULL);
  blobmsg_add_u32(&b, NULL, 0);
  blobmsg_add_field(&b, BLOBMSG_TYPE_STRING, NULL, "oops", 4);
  blobmsg_close_array(&b, t);
  blobmsg_close_array(&b, a);
  stub_reset();
  read_reply(&req, 0, b.head);
  EXPECT(stub_dispatches_num == 0 && !f.sta.invalid);

  /* A value for a lookup path is never dispatched. */
  struct ubus_request names = {.priv = calls[0]};
  read_reply(&names, 0, NULL);
  blob_buf_init(&b, 0);
  EXPECT(blobmsg_add_json_from_string(&b, "{\"values\":[[0,\"x\",\"\",1]]}"));
  read_reply(&names, 0, b.head);
  EXPECT(stub_dispatches_num == 0);
  blob_buf_free(&b);
  fixture_free(&f);
}

/* Random replies of every shape fed to read_reply() under ASan: nothing
 * read out of bounds, whatever rpcd (or anything posing as it) sends. */
static uint32_t fuzz_state = 0x2545F491;

static uint32_t fuzz_next(void) {
  fuzz_state ^= fuzz_state << 13;
  fuzz_state ^= fuzz_state >> 17;
  fuzz_state ^= fuzz_state << 5;
  return fuzz_state;
}

static void fuzz_leaf(struct blob_buf *b, const char *name) {
  switch (fuzz_next() % 6) {
  case 0:
    blobmsg_add_u32(b, name, fuzz_next() % 8);
    break;
  case 1:
    blobmsg_add_u64(b, name, ((uint64_t)fuzz_next() << 32) | fuzz_next());
    break;
  case 2:
    blobmsg_add_double(b, name, (double)(int32_t)fuzz_next() / 3.0);
    break;
  case 3:
    blobmsg_add_string(b, name, fuzz_next() % 2 ? "k" : "");
    break;
  case 4:
    blobmsg_add_u8(b, name, (uint8_t)fuzz_next());
    break;
  default: {
    void *t = blobmsg_open_table(b, name);
    blobmsg_add_u32(b, "x", 1);
    blobmsg_close_table(b, t);
  }
  }
}

static void fuzz_read_replies(void) {
  fixture_t f;
  long dispatched_total = 0;

  fixture_init(&f);
  ubus_call_t *c = calls[1];

  for (int round = 0; round < 5000; round++) {
    struct blob_buf b = {0};
    struct ubus_request req = {.priv = c};

    blob_buf_init(&b, 0);
    const char *name = fuzz_next() % 6 ? "values" : "errors";
    void *list = fuzz_next() % 8 ? blobmsg_open_array(&b, name)
                                 : blobmsg_open_table(&b, name);
    for (uint32_t n = fuzz_next() % 6; n > 0; n--) {
      if (fuzz_next() % 5 == 0) {
        fuzz_leaf(&b, NULL);
        continue;
      }
      void *t = blobmsg_open_array(&b, NULL);
      for (uint32_t k = fuzz_next() % 6; k > 0; k--)
        fuzz_leaf(&b, NULL);
      blobmsg_close_array(&b, t);
    }
    blobmsg_close_array(&b, list);
    stub_reset();
    read_reply(&req, 0, b.head);
    dispatched_total += stub_dispatches_num;
    blob_buf_free(&b);
    /* Keep every query: an error entry may have dropped one. */
    f.sta.invalid = f.lm.invalid = false;
  }
  printf("fuzz: %ld dispatched from random read replies\n", dispatched_total);
  EXPECT(dispatched_total > 0);
  fixture_free(&f);
}

int main(void) {
  convert();
  args_valid();
  args_invalid();
  same_call_rules();
  calls_grouping();
  request_flow();
  read_flow();
  read_errors();
  bad_replies();
  fuzz_read_replies();
  if (unit_failures) {
    fprintf(stderr, "unit: %d failure(s)\n", unit_failures);
    return 1;
  }
  printf("unit: all passed\n");
  return 0;
}
