/* SPDX-License-Identifier: MIT */
/* Host unit tests: the plugin is compiled into this file so its static
 * functions can be driven with synthetic input. */
#include "../src/ubus.c"

#include "liboconfig/oconfig.h"
#include "unit.h"

#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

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
  EXPECT(convert_one(&b, DS_TYPE_ABSOLUTE, &out) == 0 && out.absolute == 7);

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

/* Frees the calls and reads calls_add() made. */
static void calls_reset(void) {
  for (size_t i = 0; i < reads_num; i++)
    read_free(reads[i]);
  sfree(reads);
  reads_num = 0;
  for (size_t i = 0; i < calls_num; i++)
    call_free(calls[i]);
  sfree(calls);
  calls_num = 0;
}

/* Queries asking the same share a call; calls of one interval share a
 * read. */
static void calls_grouping(void) {
  ubus_query_t q[5] = {
      {.name = "sta", .object = "usteer", .method = "get"},
      {.name = "other", .object = "usteer", .method = "local"},
      {.name = "lm", .object = "usteer", .method = "get"},
      {.name = "names", .object = "usteer", .method = "get"},
      {.name = "slow", .object = "usteer", .method = "get"},
  };

  for (int i = 0; i < 5; i++) {
    blob_buf_init(&q[i].args, 0);
    q[i].interval = TIME_T_TO_CDTIME_T(i == 4 ? 30 : 1);
    EXPECT(calls_add(&q[i]) == 0);
  }
  EXPECT(calls_num == 3 && reads_num == 2);
  if (calls_num == 3 && reads_num == 2) {
    EXPECT(calls[0]->queries_num == 3 && calls[0]->queries[1] == &q[2]);
    EXPECT(strcmp(calls[0]->label, "queries \"sta\", \"lm\", \"names\"") == 0);
    EXPECT(strcmp(calls[1]->label, "query \"other\"") == 0);
    EXPECT(reads[0]->calls_num == 2 && reads[0]->calls[1] == calls[1] &&
           reads[0]->interval == TIME_T_TO_CDTIME_T(1));
    EXPECT(reads[1]->calls_num == 1 && reads[1]->calls[0] == calls[2] &&
           reads[1]->interval == TIME_T_TO_CDTIME_T(30));
  }
  calls_reset();
  for (int i = 0; i < 5; i++)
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
 * call ("sta" with three values, "lm" with a query Path), one interval: one
 * read, as config and init leave them. Path indexes: names 0, sta 1-3,
 * lm 4. */
typedef struct {
  ubus_value_t sv[3], lv[1], nv[1];
  ubus_query_t sta, lm, names;
  ubus_query_t *list[3];
  ubus_read_t *r;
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
  EXPECT(reads_num == 1);
  f->r = reads[0];
  EXPECT(read_request_build(f->r) == 0);
}

static void fixture_free(fixture_t *f) {
  calls_reset();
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

/* The read request rpcd gets: every call with its paths and their naming
 * parts, every lookup, the wait. */
static void request_flow(void) {
  fixture_t f;
  fixture_init(&f);
  ubus_read_t *r = f.r;
  EXPECT(calls_num == 2);
  EXPECT(json_is(
      &r->msg,
      "{\"calls\":["
      "{\"object\":\"hints\",\"method\":\"get\",\"args\":{},"
      "\"paths\":[{\"path\":\"*.name\",\"lookup\":\"names.name\"}]},"
      "{\"object\":\"usteer\",\"method\":\"get\",\"args\":{},\"paths\":["
      "{\"path\":\"*.*{names.name}.signal\",\"base\":\"sta\",\"type\":"
      "\"signal_power\"},"
      "{\"path\":\"*.*.btm\",\"base\":\"sta\",\"type\":\"gauge\",\"ti\":"
      "\"btm\"},"
      "{\"path\":\"a.b\",\"base\":\"radio\",\"type\":\"gauge\"},"
      "{\"root\":\"*.*{names.name}\",\"path\":\"measurements[*].rssi\","
      "\"base\":\"lm\",\"type\":\"signal_power\"}]}],"
      "\"lookups\":[\"names.name\"],\"wait\":2000}"));
  const ubus_slot_t *slots = r->slots;
  EXPECT(r->slots_num == 5 && slots[0].query == &f.names &&
         slots[4].query == &f.lm && slots[4].value == &f.lv[0]);
  EXPECT(r->sent_num == 2 && r->sent[0] == calls[0]);

  /* A call whose queries are all dropped is not sent. */
  f.names.invalid = true;
  EXPECT(read_request_build(r) == 0);
  slots = r->slots;
  EXPECT(r->sent_num == 1 && r->sent[0] == calls[1] && r->slots_num == 4 &&
         slots[0].value == &f.sv[0]);
  f.sta.invalid = f.lm.invalid = true;
  EXPECT(read_request_build(r) == 0);
  EXPECT(r->sent_num == 0 && r->slots_num == 0);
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

/* Feeds a read reply (JSON) to read r as libubus would. */
static void read_json(ubus_read_t *r, const char *json) {
  struct blob_buf b = {0};
  struct ubus_request req = {.priv = r};

  blob_buf_init(&b, 0);
  EXPECT(json == NULL || blobmsg_add_json_from_string(&b, json));
  read_reply(&req, 0, json != NULL ? b.head : NULL);
  blob_buf_free(&b);
}

static void read_flow(void) {
  fixture_t f;
  fixture_init(&f);
  ubus_read_t *r = f.r;

  stub_reset();
  read_json(r, "{\"values\":["
               "[1,\"sta-hostapd.phy1-ap0-phone-1.lan\",\"signal\",-61],"
               "[2,\"sta-hostapd.phy1-ap0-aa_bb\",\"btm\",1],"
               "[3,\"radio\",\"b\",7],"
               "[4,\"lm-hostapd.phy1-ap0-phone-1.lan-0\",\"rssi\",-55]]}");
  EXPECT(stub_dispatches_num == 4);
  EXPECT(dispatched("sta-hostapd.phy1-ap0-phone-1.lan", "signal", -61));
  EXPECT(dispatched("sta-hostapd.phy1-ap0-aa_bb", "btm", 1));
  EXPECT(dispatched("radio", "b", 7));
  EXPECT(dispatched("lm-hostapd.phy1-ap0-phone-1.lan-0", "rssi", -55));
  EXPECT(strcmp(stub_dispatches[0].plugin, "ubus") == 0 &&
         strcmp(stub_dispatches[0].type, "signal_power") == 0 &&
         stub_dispatches[0].interval == TIME_T_TO_CDTIME_T(2));

  /* Names longer than collectd's are cut, not refused. */
  char longer[301];
  memset(longer, 'k', 300);
  longer[300] = '\0';
  char *json = ssnprintf_alloc("{\"values\":[[3,\"%s\",\"t\",1]]}", longer);
  stub_reset();
  read_json(r, json);
  sfree(json);
  EXPECT(stub_dispatches_num == 1 &&
         strlen(stub_dispatches[0].plugin_instance) == DATA_MAX_NAME_LEN - 1);

  /* Malformed entries are skipped, the rest still dispatched. */
  stub_reset();
  read_json(r, "{\"values\":[[9,\"x\",\"\",1],[-1,\"x\",\"\",1],"
               "[1,5,\"\",1],[1,\"k\",\"\"],[1,\"k\",\"\",\"text\"],"
               "[\"1\",\"k\",\"\",1],7,[1,\"k\",\"\",1,2],[1,\"k\",3,1],"
               "[2,\"ok\",\"btm\",3]],\"other\":[[1,\"x\",\"\",1]]}");
  EXPECT(stub_dispatches_num == 1 && dispatched("ok", "btm", 3));
  stub_reset();
  read_json(r, NULL);
  read_json(r, "{}");
  read_json(r, "{\"values\":{\"1\":1}}");
  EXPECT(stub_dispatches_num == 0);

  /* Each call's [ status, late ], in request order; malformed or extra
   * entries are skipped. */
  ubus_call_t *hints = r->sent[0], *usteer = r->sent[1];
  hints->status = usteer->status = UBUS_STATUS_NO_DATA;
  read_json(r, "{\"calls\":[[0,false],[7,true],[0,false]]}");
  EXPECT(hints->status == 0 && !hints->late);
  EXPECT(usteer->status == UBUS_STATUS_TIMEOUT && usteer->late);
  hints->status = usteer->status = UBUS_STATUS_NO_DATA;
  read_json(r, "{\"calls\":[[0,\"no\"],[-3,false]]}");
  EXPECT(hints->status == UBUS_STATUS_NO_DATA &&
         usteer->status == UBUS_STATUS_UNKNOWN_ERROR);
  read_json(r, "{\"calls\":[[\"0\",false],[0]]}");
  EXPECT(hints->status == UBUS_STATUS_NO_DATA &&
         usteer->status == UBUS_STATUS_UNKNOWN_ERROR);
  fixture_free(&f);
}

/* Logs per call: failure once, recovery, nothing for a late reply. */
static void call_logs(void) {
  fixture_t f;
  fixture_init(&f);
  ubus_call_t *c = calls[1];

  stub_reset();
  call_log(c, UBUS_STATUS_TIMEOUT);
  call_log(c, UBUS_STATUS_TIMEOUT);
  EXPECT(stub_logged(LOG_WARNING, "queries \"sta\", \"lm\": still waiting for "
                                  "the reply of usteer get") == 1);
  c->late = true;
  call_log(c, 0);
  EXPECT(stub_log_counts[LOG_INFO] == 0);
  c->late = false;
  call_log(c, 0);
  EXPECT(stub_logged(LOG_INFO, "queries \"sta\", \"lm\" recovered") == 1);
  call_log(c, CALL_NO_RPCD);
  EXPECT(stub_logged(LOG_WARNING, "rpcd object collectd.ubus not found") == 1);
  call_log(c, 0);
  call_log(c, UBUS_STATUS_NOT_FOUND);
  EXPECT(stub_logged(LOG_WARNING, "calling usteer get failed: Not found") == 1);
  fixture_free(&f);
}

/* rpcd's errors: logged once, the query dropped, the request rebuilt
 * without it; a warning when none is left. */
static void read_errors(void) {
  fixture_t f;
  fixture_init(&f);
  ubus_read_t *r = f.r;

  stub_reset();
  read_json(r, "{\"values\":[[4,\"lm-x\",\"rssi\",-50]],\"errors\":["
               "[3,\"invalid Path \\\"a..b\\\": empty key at offset 2\"],"
               "[1,\"again, same query\"],[9,\"no such path\"],"
               "[\"2\",\"x\"],[2,5],[2]]}");
  EXPECT(f.sta.invalid && !f.lm.invalid && !f.names.invalid && r->dropped);
  EXPECT(stub_log_counts[LOG_ERR] == 2);
  EXPECT(stub_logged(LOG_ERR, "query \"sta\": invalid Path \"a..b\"") == 1);
  EXPECT(dispatched("lm-x", "rssi", -50));
  EXPECT(read_request_build(r) == 0);
  const ubus_slot_t *slots = r->slots;
  EXPECT(r->slots_num == 2 && slots[1].value == &f.lv[0]);
  EXPECT(strcmp(calls[1]->label, "query \"lm\"") == 0);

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
  struct ubus_request req = {.priv = f.r};

  /* Strings without their NUL, in a value and in an error. */
  blob_buf_init(&b, 0);
  void *a = blobmsg_open_array(&b, "values");
  void *t = blobmsg_open_array(&b, NULL);
  blobmsg_add_u32(&b, NULL, 1);
  blobmsg_add_field(&b, BLOBMSG_TYPE_STRING, NULL, "abcd", 4);
  blobmsg_add_string(&b, NULL, "");
  blobmsg_add_u32(&b, NULL, 5);
  blobmsg_close_array(&b, t);
  blobmsg_close_array(&b, a);
  a = blobmsg_open_array(&b, "errors");
  t = blobmsg_open_array(&b, NULL);
  blobmsg_add_u32(&b, NULL, 1);
  blobmsg_add_field(&b, BLOBMSG_TYPE_STRING, NULL, "oops", 4);
  blobmsg_close_array(&b, t);
  blobmsg_close_array(&b, a);
  stub_reset();
  read_reply(&req, 0, b.head);
  EXPECT(stub_dispatches_num == 0 && !f.sta.invalid);

  /* A value for a lookup path is never dispatched. */
  blob_buf_init(&b, 0);
  EXPECT(blobmsg_add_json_from_string(&b, "{\"values\":[[0,\"x\",\"\",1]]}"));
  read_reply(&req, 0, b.head);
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

  for (int round = 0; round < 5000; round++) {
    struct blob_buf b = {0};
    struct ubus_request req = {.priv = f.r};
    static const char *names[] = {"values", "values", "values",
                                  "values", "errors", "calls"};

    blob_buf_init(&b, 0);
    const char *name = names[fuzz_next() % 6];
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
    f.names.invalid = f.sta.invalid = f.lm.invalid = false;
  }
  printf("fuzz: %ld dispatched from random read replies\n", dispatched_total);
  EXPECT(dispatched_total > 0);
  fixture_free(&f);
}

/* ---- Config, init and shutdown, from config text. ---- */

/* Puts the plugin back to its state before any config. */
static void plugin_reset(void) {
  ubus_plugin_shutdown();
  conf_timeout_ms = 2000;
  conf_failed = false;
  ubus_conn = 0;
  stub_reads_num = 0;
  stub_interval = TIME_T_TO_CDTIME_T(10);
  stub_reset();
}

/* Runs the plugin's config callback on "<Plugin ubus> body </Plugin>".
 * Returns its result, or -9 if collectd's parser refused the text. */
static int configure(const char *body) {
  char path[] = "build/unit-conf-XXXXXX";
  int fd = mkstemp(path);
  if (fd < 0)
    return -9;
  FILE *f = fdopen(fd, "w");
  fprintf(f, "<Plugin ubus>\n%s\n</Plugin>\n", body);
  fclose(f);
  oconfig_item_t *root = oconfig_parse_file(path);
  unlink(path);
  if (root == NULL || root->children_num != 1)
    return -9;
  int status = ubus_plugin_config(root->children);
  oconfig_free(root);
  return status;
}

static void config_valid(void) {
  plugin_reset();
  EXPECT(configure("Socket \"/run/x.sock\"\n"
                   "Timeout 500\n"
                   "<Query \"names\">\n Object \"hints\"\n Method \"get\"\n"
                   " <Value name>\n  Path \"*.name\"\n </Value>\n</Query>\n"
                   "<Query \"sta\">\n Object \"usteer\"\n Method \"get\"\n"
                   " Args \"{\\\"a\\\": 1}\"\n Interval 5\n"
                   " Path \"*.*{names.name}\"\n"
                   " <Value>\n  Path \"signal\"\n  Type \"signal_power\"\n"
                   "  TypeInstance \"sig\"\n  PluginInstance \"p\"\n"
                   " </Value>\n</Query>") == 0);
  EXPECT(queries_num == 2 && conf_timeout_ms == 500 && !conf_failed);
  EXPECT(conf_socket != NULL && strcmp(conf_socket, "/run/x.sock") == 0);
  if (queries_num == 2) {
    const ubus_query_t *n = queries[0], *q = queries[1];
    const ubus_value_t *l = n->values, *v = q->values;
    EXPECT(n->values_num == 1 && strcmp(l->name, "name") == 0 &&
           strcmp(l->leaf, "*.name") == 0 && l->type == NULL);
    EXPECT(strcmp(q->object, "usteer") == 0 && strcmp(q->method, "get") == 0);
    EXPECT(q->interval == TIME_T_TO_CDTIME_T(5));
    EXPECT(strcmp(q->root, "*.*{names.name}") == 0);
    EXPECT(json_is(&q->args, "{\"a\":1}"));
    EXPECT(strcmp(v->leaf, "signal") == 0 &&
           strcmp(v->type, "signal_power") == 0 &&
           strcmp(v->type_instance, "sig") == 0 &&
           strcmp(v->plugin_instance, "p") == 0);
  }
  EXPECT(stub_log_counts[LOG_ERR] == 0);
  /* A query Path makes the value Path optional. */
  plugin_reset();
  EXPECT(configure("<Query q>\n Object o\n Method m\n Path \"a.b\"\n"
                   " <Value>\n  Type gauge\n </Value>\n</Query>") == 0);
  EXPECT(queries_num == 1 && queries[0]->values->leaf == NULL);
  plugin_reset();
}

/* Each mistake drops its query, says why and that it is ignored; the
 * other queries stay. */
static void config_errors(void) {
  static const struct {
    const char *body, *error;
  } cases[] = {
      {"Method m\n <Value>\n Path x\n Type gauge\n </Value>",
       "needs an Object"},
      {"Object o\n <Value>\n Path x\n Type gauge\n </Value>", "needs a Method"},
      {"Object o\n Method m", "needs at least one <Value>"},
      {"Object o\n Method m\n <Value>\n Type gauge\n </Value>",
       "<Value> needs a Path"},
      {"Object o\n Method m\n <Value>\n Path x\n </Value>", "needs a Type"},
      {"Object o\n Method m\n <Value>\n Path x\n Type gauge\n Colour red\n"
       " </Value>",
       "unknown option \"Colour\" in <Value>"},
      {"Object o\n Method m\n <Value>\n Path x\n Type gauge\n Map \"n.n\"\n"
       " </Value>",
       "mark the \"*\" instead"},
      {"Object o\n Method m\n <Value n>\n Path \"*.n\"\n Type gauge\n"
       " </Value>",
       "is a lookup"},
      {"Object o\n Method m\n <Value \"a.b\">\n Path \"*.n\"\n </Value>",
       "must not contain a dot"},
      {"Object o\n Method m\n <Value \"\">\n Path \"*.n\"\n </Value>",
       "must not contain a dot or be empty"},
      {"Object o\n Method m\n <Value 5>\n Path \"*.n\"\n </Value>",
       "takes one name"},
      {"Object o\n Method m\n <Value n>\n Path \"*.n\"\n </Value>\n"
       " <Value n>\n Path \"*.m\"\n </Value>",
       "two <Value \"n\"> lookups"},
      {"Object o\n Method m\n Args \"{bad\"\n <Value>\n Path x\n Type gauge\n"
       " </Value>",
       "invalid Args"},
      {"Object o\n Method m\n Interval -1\n <Value>\n Path x\n Type gauge\n"
       " </Value>",
       "not negative"},
      {"Object o\n Method m\n Colour red\n <Value>\n Path x\n Type gauge\n"
       " </Value>",
       "unknown option \"Colour\""},
      {"Object 5\n Method m\n <Value>\n Path x\n Type gauge\n </Value>",
       "string argument"},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char *body = ssnprintf_alloc(
        "<Query ok>\n Object o\n Method m\n <Value>\n Path x\n Type gauge\n"
        " </Value>\n</Query>\n<Query bad>\n %s\n</Query>",
        cases[i].body);
    plugin_reset();
    EXPECT(configure(body) == 0);
    sfree(body);
    if (queries_num != 1 || stub_logged(LOG_ERR, cases[i].error) != 1 ||
        stub_logged(LOG_ERR, "query \"bad\" ignored") != 1) {
      fprintf(stderr, "config_errors: case %zu (%s)\n", i, cases[i].error);
      unit_failures++;
    }
  }
  /* A query name that is not a string. */
  plugin_reset();
  EXPECT(configure("<Query 5>\n Object o\n Method m\n <Value>\n Path x\n"
                   " Type gauge\n </Value>\n</Query>") == 0);
  EXPECT(queries_num == 0 && stub_logged(LOG_ERR, "string argument") == 1);
  /* A query defined twice: the second is dropped. */
  plugin_reset();
  EXPECT(configure("<Query q>\n Object o\n Method m\n <Value>\n Path x\n"
                   " Type gauge\n </Value>\n</Query>\n"
                   "<Query q>\n Object o2\n Method m\n <Value>\n Path x\n"
                   " Type gauge\n </Value>\n</Query>") == 0);
  EXPECT(queries_num == 1 && strcmp(queries[0]->object, "o") == 0 &&
         stub_logged(LOG_ERR, "is defined twice") == 1);
  /* Plugin options: the whole plugin fails. */
  static const char *global[] = {"Timeout 0", "Timeout -5", "Timeout \"x\"",
                                 "Socket 5", "Colour red"};
  for (size_t i = 0; i < sizeof(global) / sizeof(global[0]); i++) {
    plugin_reset();
    EXPECT(configure(global[i]) == -1 && conf_failed);
    EXPECT(ubus_plugin_init() == -1);
  }
  plugin_reset();
}

static void init_flow(void) {
  /* Valid queries: one read callback per call, a start line, a warning
   * when ubus is not there yet. */
  plugin_reset();
  EXPECT(configure("Socket \"build/no-such.sock\"\n"
                   "<Query a>\n Object o\n Method m\n <Value>\n Path x\n"
                   " Type gauge\n </Value>\n</Query>\n"
                   "<Query b>\n Object o\n Method m\n <Value>\n Path y\n"
                   " Type derive\n </Value>\n</Query>\n"
                   "<Query c>\n Object o\n Method m\n Interval 20\n"
                   " <Value>\n Path z\n Type counter\n </Value>\n"
                   " <Value n>\n Path \"*.n\"\n </Value>\n</Query>") == 0);
  EXPECT(ubus_plugin_init() == 0);
  EXPECT(stub_reads_num == 2 && strcmp(stub_reads[0].name, "ubus-a") == 0 &&
         strcmp(stub_reads[1].name, "ubus-c") == 0);
  EXPECT(stub_reads[0].interval == TIME_T_TO_CDTIME_T(10) &&
         stub_reads[1].interval == TIME_T_TO_CDTIME_T(20));
  EXPECT(stub_logged(LOG_INFO, "started: 3 queries in 2 calls, read through "
                               "rpcd's collectd.ubus in 2 requests") == 1);
  EXPECT(stub_logged(LOG_INFO, "queries \"a\", \"b\" share one call of o m") ==
         1);
  EXPECT(stub_logged(LOG_WARNING, "cannot connect to ubus at build/no-such") ==
         1);
  EXPECT(queries[0]->values->ds_type == DS_TYPE_GAUGE &&
         queries[1]->values->ds_type == DS_TYPE_DERIVE &&
         queries[2]->values->ds_type == DS_TYPE_COUNTER);
  plugin_reset();

  /* Mistakes found at init: the query is ignored, the others run. */
  static const struct {
    const char *query, *error;
  } cases[] = {
      {"<Value>\n Path x\n Type nosuch\n </Value>", "unknown Type \"nosuch\""},
      {"<Value>\n Path x\n Type if_octets\n </Value>", "has 2 data sources"},
      {"Interval 1\n <Value>\n Path x\n Type gauge\n </Value>",
       "must be shorter than the query's interval"},
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
    char *body = ssnprintf_alloc(
        "Socket \"build/no-such.sock\"\nTimeout 1500\n"
        "<Query ok>\n Object o\n Method m\n <Value>\n Path x\n Type gauge\n"
        " </Value>\n</Query>\n<Query bad>\n Object o\n Method m2\n %s\n"
        "</Query>",
        cases[i].query);
    plugin_reset();
    EXPECT(configure(body) == 0);
    sfree(body);
    EXPECT(ubus_plugin_init() == 0);
    if (stub_reads_num != 1 || stub_logged(LOG_ERR, cases[i].error) != 1 ||
        stub_logged(LOG_ERR, "query \"bad\" ignored") != 1 ||
        stub_logged(LOG_INFO, "started: 1 query in 1 call") != 1) {
      fprintf(stderr, "init_flow: case %zu (%s)\n", i, cases[i].error);
      unit_failures++;
    }
  }

  /* No valid query: a warning, no read callback. */
  plugin_reset();
  EXPECT(configure("<Query bad>\n Object o\n Method m\n <Value>\n Path x\n"
                   " Type nosuch\n </Value>\n</Query>") == 0);
  EXPECT(ubus_plugin_init() == 0 && stub_reads_num == 0);
  EXPECT(stub_logged(LOG_WARNING, "no valid <Query> configured") == 1);
  plugin_reset();
  EXPECT(configure("") == 0 && ubus_plugin_init() == 0 && stub_reads_num == 0);
  EXPECT(stub_logged(LOG_WARNING, "no valid <Query> configured") == 1);
  plugin_reset();

  module_register(); /* registers config, init, shutdown: stubs accept */
}

/* ---- The read path against a real ubusd and a fake collectd.ubus. ---- */

#define LIVE_DIR "build/unit-live"

typedef struct {
  pid_t ubusd, rpcd;
  int reads; /* "call read" lines the fake object printed so far */
} live_t;

static pid_t spawn(const char *out, char *const argv[]) {
  fflush(stdout);
  fflush(stderr);
  pid_t pid = fork();
  if (pid == 0) {
    FILE *f = freopen(out, "a", stdout);
    (void)f;
    setenv("LD_LIBRARY_PATH", "build/host/lib", 1);
    execv(argv[0], argv);
    _exit(127);
  }
  return pid;
}

static void stop(pid_t *pid) {
  if (*pid > 0) {
    kill(*pid, SIGKILL);
    waitpid(*pid, NULL, 0);
  }
  *pid = 0;
}

/* Waits up to 3 s for object (or, with NULL, the socket) to appear. */
static bool appears(const char *object) {
  for (int i = 0; i < 300; i++) {
    struct ubus_context *ctx = ubus_connect(LIVE_DIR "/ubus.sock");
    uint32_t id;
    bool found = ctx != NULL &&
                 (object == NULL || ubus_lookup_id(ctx, object, &id) == 0);
    if (ctx != NULL)
      ubus_free(ctx);
    if (found)
      return true;
    usleep(10000);
  }
  return false;
}

static void live_ubusd(live_t *l) {
  /* In a user namespace where this user is root, so ubusd lets every
   * client publish (as tests/integration.sh does). */
  char *argv[] = {"/usr/bin/unshare",    "-r", "build/host/sbin/ubusd", "-s",
                  LIVE_DIR "/ubus.sock", NULL};
  unlink(LIVE_DIR "/ubus.sock");
  l->ubusd = spawn(LIVE_DIR "/ubusd.out", argv);
  EXPECT(appears(NULL));
}

static void live_rpcd(live_t *l) {
  char *argv[] = {"build/fake_object", LIVE_DIR "/ubus.sock", "collectd.ubus",
                  LIVE_DIR "/reply.json", NULL};
  l->rpcd = spawn(LIVE_DIR "/rpcd.out", argv);
  EXPECT(appears("collectd.ubus"));
}

static void live_reply(const char *json) {
  FILE *f = fopen(LIVE_DIR "/reply.json", "w");
  fputs(json, f);
  fclose(f);
}

/* Calls read callback 0 once; returns how many calls of rpcd's read it
 * made. */
static int live_read(live_t *l) {
  user_data_t ud = {.data = stub_reads[0].data};
  EXPECT(stub_reads[0].callback(&ud) == 0);
  int n = 0;
  char line[256];
  FILE *f = fopen(LIVE_DIR "/rpcd.out", "r");
  while (f != NULL && fgets(line, sizeof(line), f) != NULL)
    n += strcmp(line, "call read\n") == 0;
  if (f != NULL)
    fclose(f);
  int made = n - l->reads;
  l->reads = n;
  return made;
}

static bool file_is(const char *path, const char *want) {
  char buf[4096] = "";
  FILE *f = fopen(path, "r");
  size_t n = f != NULL ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
  if (f != NULL)
    fclose(f);
  buf[n] = '\0';
  if (strcmp(buf, want) != 0)
    fprintf(stderr, "%s: got %s\n", path, buf);
  return strcmp(buf, want) == 0;
}

static void read_live(void) {
  live_t l = {0};

  mkdir(LIVE_DIR, 0755);
  unlink(LIVE_DIR "/rpcd.out");
  live_reply("{\"values\":[[0,\"q\",\"x\",5]],\"calls\":[[0,false]]}");
  unlink(LIVE_DIR "/ubus.sock");
  plugin_reset();
  EXPECT(configure("Socket \"" LIVE_DIR "/ubus.sock\"\nTimeout 500\n"
                   "<Query q>\n Object o\n Method m\n Args \"{\\\"n\\\": 1}\"\n"
                   " <Value>\n Path x\n Type gauge\n </Value>\n</Query>") == 0);

  /* ubus not there at start: a warning; the first read connects. */
  EXPECT(ubus_plugin_init() == 0 && stub_reads_num == 1);
  EXPECT(stub_logged(LOG_WARNING, "cannot connect to ubus") == 1);
  live_read(&l);
  EXPECT(stub_logged(LOG_WARNING, "Connection failed") == 1);
  live_ubusd(&l);
  live_rpcd(&l);
  stub_reset();
  EXPECT(live_read(&l) == 1);
  EXPECT(stub_logged(LOG_INFO, "connected to ubus at " LIVE_DIR) == 1);

  /* Values dispatched, recovery logged, the request as built. */
  EXPECT(stub_dispatches_num == 1 && dispatched("q", "x", 5));
  EXPECT(stub_logged(LOG_INFO, "query \"q\" recovered") == 1);
  EXPECT(file_is(LIVE_DIR "/reply.json.req",
                 "{\"calls\":[{\"object\":\"o\",\"method\":\"m\","
                 "\"args\":{\"n\":1},\"paths\":[{\"path\":\"x\",\"base\":"
                 "\"q\",\"type\":\"gauge\"}]}],\"lookups\":[],\"wait\":500}"));

  /* rpcd's object missing: one warning, however many reads; back:
   * recovered. */
  stop(&l.rpcd);
  stub_reset();
  live_read(&l);
  live_read(&l);
  EXPECT(stub_logged(LOG_WARNING, "rpcd object collectd.ubus not found") == 1);
  live_rpcd(&l);
  stub_reset();
  EXPECT(live_read(&l) == 1 && stub_logged(LOG_INFO, "recovered") == 1);

  /* rpcd restarted under a new id: looked up again, no warning. */
  stop(&l.rpcd);
  live_rpcd(&l);
  stub_reset();
  EXPECT(live_read(&l) == 1 && stub_dispatches_num == 1);
  EXPECT(stub_log_counts[LOG_WARNING] == 0);

  /* rpcd itself not answering within Timeout: one warning. The call still
   * running (rpcd says so): no second warning; a late reply rpcd kept is
   * dispatched without "recovered"; the next answer in time recovers. */
  live_reply("{\"values\":[[0,\"q\",\"x\",6]],\"calls\":[[0,false]],"
             "\"_delay_ms\":800}");
  stub_reset();
  EXPECT(live_read(&l) == 1 && stub_dispatches_num == 0);
  EXPECT(stub_logged(LOG_WARNING, "still waiting for the reply of o m") == 1);
  usleep(400000); /* let the fake answer the timed-out read */
  live_reply("{\"values\":[],\"calls\":[[7,false]]}");
  stub_reset();
  EXPECT(live_read(&l) == 1 && stub_log_counts[LOG_WARNING] == 0);
  live_reply("{\"values\":[[0,\"q\",\"x\",7]],\"calls\":[[0,true]]}");
  stub_reset();
  EXPECT(live_read(&l) == 1 && dispatched("q", "x", 7));
  EXPECT(stub_log_counts[LOG_INFO] == 0 && stub_log_counts[LOG_WARNING] == 0);
  live_reply("{\"values\":[[0,\"q\",\"x\",8]],\"calls\":[[0,false]]}");
  stub_reset();
  EXPECT(live_read(&l) == 1 && dispatched("q", "x", 8));
  EXPECT(stub_logged(LOG_INFO, "recovered") == 1);

  /* ubusd gone: one warning; back: reconnected and recovered. */
  stop(&l.rpcd);
  stop(&l.ubusd);
  stub_reset();
  live_read(&l);
  live_read(&l);
  EXPECT(stub_logged(LOG_WARNING, "Connection failed") == 1);
  live_ubusd(&l);
  live_rpcd(&l);
  stub_reset();
  EXPECT(live_read(&l) == 1 && dispatched("q", "x", 8));
  EXPECT(stub_logged(LOG_INFO, "recovered") == 1);

  /* A reply without the call's status (another rpcd script): a warning. */
  live_reply("{\"values\":[]}");
  stub_reset();
  EXPECT(live_read(&l) == 1);
  EXPECT(stub_logged(LOG_WARNING, "calling o m failed: No response") == 1);
  /* rpcd refusing the request: the read's status for its calls. */
  live_reply("{\"values\":[],\"calls\":[[0,false]]}");
  live_read(&l);
  live_reply("{\"_status\":2}");
  stub_reset();
  EXPECT(live_read(&l) == 1);
  EXPECT(stub_logged(LOG_WARNING, "calling o m failed: Invalid argument") == 1);
  live_reply("{\"values\":[],\"calls\":[[0,false]]}");
  live_read(&l);

  /* A failed call with a path error: the error is logged, the query
   * dropped, nothing called any more. */
  live_reply("{\"errors\":[[0,\"invalid Path \\\"x\\\": oops\"]],"
             "\"calls\":[[2,false]]}");
  stub_reset();
  EXPECT(live_read(&l) == 1);
  EXPECT(stub_logged(LOG_ERR, "query \"q\": invalid Path \"x\": oops") == 1);
  EXPECT(stub_logged(LOG_ERR, "query \"q\" ignored") == 1);
  EXPECT(stub_logged(LOG_WARNING, "calling o m failed: Invalid argument") == 1);
  EXPECT(stub_logged(LOG_WARNING, "no valid <Query> configured") == 1);
  EXPECT(live_read(&l) == 0);

  plugin_reset();
  EXPECT(ubus_ctx == NULL && queries_num == 0 && calls_num == 0 &&
         reads_num == 0);
  stop(&l.rpcd);
  stop(&l.ubusd);
}

int main(void) {
  convert();
  args_valid();
  args_invalid();
  same_call_rules();
  calls_grouping();
  request_flow();
  read_flow();
  call_logs();
  read_errors();
  bad_replies();
  fuzz_read_replies();
  config_valid();
  config_errors();
  init_flow();
  read_live();
  if (unit_failures) {
    fprintf(stderr, "unit: %d failure(s)\n", unit_failures);
    return 1;
  }
  printf("unit: all passed\n");
  return 0;
}
