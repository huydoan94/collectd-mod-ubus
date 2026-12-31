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
                        const char *const *keys, size_t keys_num,
                        struct blob_attr *leaf, void *ctx) {
  walk_record_t *r = ctx;
  char joined[2 * DATA_MAX_NAME_LEN];
  const char *key = keys_join(v, keys, keys_num, joined, sizeof(joined));
  (void)q;
  if (r->num >= 256)
    return;
  sstrncpy(r->keys[r->num], key != NULL ? key : "", DATA_MAX_NAME_LEN);
  r->types[r->num] = blobmsg_type(leaf);
  r->ints[r->num] = blobmsg_cast_s64(leaf);
  r->num++;
}

/* Calls cb for every leaf v's path matches in msg: v walked alone. */
static void reply_walk(const ubus_query_t *q, ubus_value_t *v,
                       struct blob_attr *msg, walk_cb cb, void *ctx) {
  walk_part_t part = {.wildcards = value_wildcards(v)};

  EXPECT(tree_add(&part.tree, v) == 0);
  part_walk(q, &part, msg, cb, ctx);
  tree_free(&part.tree);
}

/* Walks path over the reply in b and records the matches. */
static walk_record_t walk(struct blob_buf *b, const char *path) {
  ubus_query_t q = {.name = "test"};
  ubus_value_t v = {0};
  walk_record_t r = {0};
  if (ubus_path_parse(&v.steps, path, NULL, 0) == 0)
    reply_walk(&q, &v, b->head, walk_record, &r);
  value_free(&v);
  return r;
}

/* More "*" than the walk keeps on the stack: the keys move to the heap. */
static void walk_deep_wildcards(void) {
  struct blob_buf b = {0};
  void *t[17];
  char path[64] = "";

  blob_buf_init(&b, 0);
  for (int i = 0; i < 17; i++) {
    char key[16];
    snprintf(key, sizeof(key), "k%d", i);
    t[i] = blobmsg_open_table(&b, key);
    strcat(path, i > 0 ? ".*" : "*");
  }
  blobmsg_add_u32(&b, "v", 9);
  for (int i = 16; i >= 0; i--)
    blobmsg_close_table(&b, t[i]);
  strcat(path, ".v");
  walk_record_t r = walk(&b, path);
  EXPECT(r.num == 1 && r.ints[0] == 9);
  EXPECT(strcmp(r.keys[0], "k0-k1-k2-k3-k4-k5-k6-k7-k8-k9-k10-k11-k12-k13-"
                           "k14-k15-k16") == 0);
  blob_buf_free(&b);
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
  EXPECT(ubus_path_parse(&v.steps, path, NULL, 0) == 0);
  v.type = (char *)type;
  v.type_instance = (char *)type_instance;
  v.plugin_instance = (char *)plugin_instance;
  memset(vl, 0, sizeof(*vl));
  EXPECT(value_names_set(&q, &v) == 0);
  value_identity(&v, key, vl);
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

/* Writes an ACL file into dir with the given mode. */
static void acl_write(const char *dir, const char *name, mode_t mode,
                      const char *json) {
  char path[PATH_MAX];
  snprintf(path, sizeof(path), "%s/%s", dir, name);
  FILE *f = fopen(path, "w");
  EXPECT(f != NULL);
  if (f == NULL)
    return;
  fputs(json, f);
  fclose(f);
  EXPECT(chmod(path, mode) == 0);
}

/* Removes dir and the files in it. */
static void acl_dir_remove(const char *dir) {
  char pattern[PATH_MAX];
  glob_t found;

  snprintf(pattern, sizeof(pattern), "%s/*", dir);
  if (glob(pattern, 0, NULL, &found) == 0) {
    for (size_t i = 0; i < found.gl_pathc; i++)
      unlink(found.gl_pathv[i]);
    globfree(&found);
  }
  rmdir(dir);
}

/* Only what an ACL file for user collectd grants is allowed; object names
 * ending in "*" and the method "*" match as in ubusd. */
static void acl_grants(void) {
  char dir[] = "build/unit-acl-XXXXXX";
  EXPECT(mkdtemp(dir) != NULL);

  acl_write(dir, "a.json", 0644,
            "{\"user\": \"collectd\", \"access\": {"
            "\"system\": {\"methods\": [\"info\", \"board\"]},"
            "\"network.interface.*\": {\"methods\": [\"status\"]},"
            "\"own\": {\"methods\": [\"*\"]},"
            "\"odd\": {\"methods\": [1, {\"x\": 1}, \"get\"]},"
            "\"nomethods\": {\"tags\": [\"x\"]},"
            "\"notatable\": \"info\"}}");
  /* A second file for the same user adds to the first. */
  acl_write(dir, "b.json", 0600,
            "{\"user\": \"collectd\", \"access\": {"
            "\"system\": {\"methods\": [\"uptime\"]},"
            "\"custom-stats\": {\"methods\": [\"peers\"]}}}");
  /* Not read: another user's file, a group's, one others can write, one
   * that is not JSON, one without the .json suffix. */
  acl_write(dir, "other.json", 0644,
            "{\"user\": \"odhcpd\", \"access\": {"
            "\"service\": {\"methods\": [\"event\"]}}}");
  acl_write(dir, "group.json", 0644,
            "{\"group\": \"collectd\", \"access\": {"
            "\"bygroup\": {\"methods\": [\"get\"]}}}");
  acl_write(dir, "writable.json", 0664,
            "{\"user\": \"collectd\", \"access\": {"
            "\"groupwritable\": {\"methods\": [\"get\"]}}}");
  acl_write(dir, "world.json", 0646,
            "{\"user\": \"collectd\", \"access\": {"
            "\"worldwritable\": {\"methods\": [\"get\"]}}}");
  acl_write(dir, "broken.json", 0644, "{\"user\": \"collectd\", \"access\"");
  acl_write(dir, "nosuffix", 0644,
            "{\"user\": \"collectd\", \"access\": {"
            "\"nosuffix\": {\"methods\": [\"get\"]}}}");

  stub_reset();
  acl_load(dir);
  EXPECT(stub_log_counts[LOG_WARNING] == 3); /* writable, world, broken */

  static const char *const allowed[][2] = {
      {"system", "info"},
      {"system", "board"},
      {"system", "uptime"},
      {"network.interface.wan", "status"},
      {"network.interface.", "status"},
      {"own", "anything"},
      {"own", "reboot"},
      {"odd", "get"},
      {"custom-stats", "peers"},
  };
  static const char *const refused[][2] = {
      {"system", "reboot"},
      {"system", "infos"},
      {"system", "inf"},
      {"system", ""},
      {"system", "*"},
      {"systemx", "info"},
      {"syste", "info"},
      {"", "info"},
      {"network.interface", "status"},
      {"network.interface.wan", "up"},
      {"network.device", "status"},
      {"odd", "x"},
      {"nomethods", "x"},
      {"notatable", "info"},
      {"service", "event"},
      {"bygroup", "get"},
      {"groupwritable", "get"},
      {"worldwritable", "get"},
      {"nosuffix", "get"},
      {"file", "exec"},
  };
  for (size_t i = 0; i < STATIC_ARRAY_SIZE(allowed); i++) {
    if (!acl_allows(allowed[i][0], allowed[i][1]))
      fprintf(stderr, "acl_grants: refused %s %s\n", allowed[i][0],
              allowed[i][1]);
    EXPECT(acl_allows(allowed[i][0], allowed[i][1]));
  }
  for (size_t i = 0; i < STATIC_ARRAY_SIZE(refused); i++) {
    if (acl_allows(refused[i][0], refused[i][1]))
      fprintf(stderr, "acl_grants: allowed %s %s\n", refused[i][0],
              refused[i][1]);
    EXPECT(!acl_allows(refused[i][0], refused[i][1]));
  }
  blob_buf_free(&acl);
  acl_dir_remove(dir);
}

/* Without a directory, or without a file in it, nothing is allowed. */
static void acl_missing(void) {
  char dir[] = "build/unit-acl-XXXXXX";
  EXPECT(mkdtemp(dir) != NULL);

  acl_load(dir);
  EXPECT(!acl_allows("system", "info"));
  blob_buf_free(&acl);
  acl_dir_remove(dir);

  acl_load(dir);
  EXPECT(!acl_allows("system", "info"));
  blob_buf_free(&acl);
}

/* The list the package ships grants what the examples call (names for MAC
 * addresses need the user's own file), and nothing that changes the system. */
static void acl_shipped(void) {
  char dir[] = "build/unit-acl-XXXXXX";
  char json[32768];
  EXPECT(mkdtemp(dir) != NULL);

  FILE *f = fopen("openwrt/acl.d/collectd-mod-ubus.json", "r");
  EXPECT(f != NULL);
  if (f == NULL)
    return;
  size_t len = fread(json, 1, sizeof(json) - 1, f);
  EXPECT(feof(f));
  fclose(f);
  json[len] = '\0';
  acl_write(dir, "collectd-mod-ubus.json", 0644, json);

  stub_reset();
  acl_load(dir);
  EXPECT(stub_log_counts[LOG_WARNING] == 0);
  static const char *const allowed[][2] = {
      {"system", "info"},
      {"network.device", "status"},
      {"network.interface.wan", "status"},
      {"odhcp6c.eth0", "get_statistics"},
      {"dnsmasq", "metrics"},
      {"dnsmasq.lan", "metrics"},
      {"hostapd.phy0-ap0", "get_clients"},
      {"hostapd.phy0-ap0", "get_status"},
      {"iwinfo", "assoclist"},
      {"iwinfo", "info"},
      {"usteer", "connected_clients"},
      {"usteer", "get_clients"},
      {"usteer", "local_info"},
      {"usteer", "remote_info"},
  };
  static const char *const refused[][2] = {
      /* Only read, but are for the user's own file: not numeric, or not of
       * a core service. */
      {"system", "board"},
      {"network.interface", "dump"},
      {"iwinfo", "survey"},
      {"rpc-sys", "packagelist"},
      {"babeld", "get_routes"},
      {"wireguard", "status"},
      {"mwan3", "status"},
      {"luci", "getMountPoints"},
      {"luci-rpc", "getHostHints"},
      /* Change something, or do so with the right arguments. */
      {"system", "watchdog"},
      {"network", "restart"},
      {"network.device", "set_state"},
      {"dhcp", "add_lease"},
      {"odhcp6c.eth0", "reset_statistics"},
      {"dnsmasq", "delete_lease"},
      {"hostapd", "config_set"},
      {"hostapd.phy0-ap0", "rrm_nr_list"},
      {"hostapd.phy0-ap0", "wps_start"},
      {"hostapd-auth", "status"},
      {"wpa_supplicant", "config_set"},
      {"qosify", "get_stats"},
      {"rc", "init"},
      {"rpc-sys", "reboot"},
      {"block", "umount"},
      {"lxc", "stop"},
      {"wireguard", "genkey"},
      {"luci", "setPassword"},
      {"luci.wireguard", "generateKeyPair"},
      {"luci.yggdrasil", "generateKeyPair"},
      /* An argument names a file or socket that a root process then
       * opens. */
      {"lxc", "info"},
      {"luci", "getRealtimeStats"},
      {"luci.yggdrasil", "getPeers"},
      /* Their replies may hold secrets. */
      {"service", "list"},
      {"luci", "getProcessList"},
      {"luci-rpc", "getBoardJSON"},
      {"log", "read"},
      {"keepalived", "dump"},
      {"modemmanager", "dump"},
      {"system", "reboot"},
      {"system", "sysupgrade"},
      {"file", "exec"},
      {"rpc-sys", "upgrade_start"},
      {"session", "login"},
      {"uci", "set"},
      {"uci", "get"},
      {"service", "event"},
      {"network.interface.wan", "down"},
      {"hostapd.phy0-ap0", "del_client"},
      {"usteer", "set_config"},
      {"iwinfo", "scan"},
      {"custom-stats", "peers"},
      /* Their replies hold the Wi-Fi keys. */
      {"network.wireless", "status"},
      {"luci-rpc", "getWirelessDevices"},
  };
  for (size_t i = 0; i < STATIC_ARRAY_SIZE(allowed); i++) {
    if (!acl_allows(allowed[i][0], allowed[i][1]))
      fprintf(stderr, "acl_shipped: refused %s %s\n", allowed[i][0],
              allowed[i][1]);
    EXPECT(acl_allows(allowed[i][0], allowed[i][1]));
  }
  for (size_t i = 0; i < STATIC_ARRAY_SIZE(refused); i++)
    EXPECT(!acl_allows(refused[i][0], refused[i][1]));
  blob_buf_free(&acl);
  acl_dir_remove(dir);
}

/* Adds a value to q; the strings stay owned by the caller's literals until
 * query_values_clear() detaches them. */
static void add_value(ubus_query_t *q, const char *path, const char *type,
                      const char *type_instance) {
  ubus_value_t *v = &q->values[q->values_num++];
  memset(v, 0, sizeof(*v));
  EXPECT(ubus_path_parse(&v->steps, path, NULL, 0) == 0);
  v->path = (char *)path;
  v->type = (char *)type;
  v->type_instance = (char *)type_instance;
  EXPECT(value_names_set(q, v) == 0);
  const data_set_t *ds = plugin_get_ds(type);
  const data_source_t *source = ds != NULL ? ds->ds : NULL;
  v->ds_type = source != NULL ? source->type : DS_TYPE_GAUGE;
}

static void query_values_clear(ubus_query_t *q) {
  query_parts_free(q);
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
  /* Values come in reply order: uptime, then memory. */
  EXPECT(stub_dispatches_num == 3);
  if (stub_dispatches_num == 3) {
    stub_dispatch_t *d = stub_dispatches;
    EXPECT(strcmp(d[0].type, "uptime") == 0);
    EXPECT(strcmp(d[0].type_instance, "") == 0);
    EXPECT(d[0].gauge == 1234.0);
    EXPECT(strcmp(d[1].plugin, "ubus") == 0);
    EXPECT(strcmp(d[1].plugin_instance, "system") == 0);
    EXPECT(strcmp(d[1].type, "memory") == 0);
    EXPECT(strcmp(d[1].type_instance, "free") == 0);
    EXPECT(d[1].gauge == 400000.0);
    EXPECT(strcmp(d[2].type_instance, "available") == 0);
    EXPECT(d[2].gauge == 600000.0);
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

/* getHostHints-style lookup reply: names for some MACs (upper case). */
static void build_hints(struct blob_buf *b) {
  blob_buf_init(b, 0);
  void *t = blobmsg_open_table(b, "AA:BB:CC:DD:EE:01");
  blobmsg_add_string(b, "name", "phone-1.lan");
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, "AA:BB:CC:DD:EE:02");
  void *a = blobmsg_open_array(b, "ipaddrs");
  blobmsg_add_string(b, NULL, "192.0.2.2");
  blobmsg_close_array(b, a);
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, "AA:BB:CC:DD:EE:03");
  blobmsg_add_string(b, "name", "");
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, "AA:BB:CC:DD:EE:04");
  blobmsg_add_u32(b, "name", 4);
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, "AA:BB:CC:DD:EE:05");
  blobmsg_add_string(b, "name", "Living Room TV");
  blobmsg_close_table(b, t);
}

static void lookup_table(void) {
  ubus_value_t lv[1];
  ubus_query_t names = {.name = "names", .values = lv};
  struct blob_buf b = {0};

  memset(lv, 0, sizeof(lv));
  EXPECT(ubus_path_parse(&lv[0].steps, "*.name", NULL, 0) == 0);
  lv[0].name = strdup("name");
  names.values_num = 1;

  build_hints(&b);
  stub_reset();
  query_dispatch_reply(&names, b.head);
  EXPECT(stub_dispatches_num == 0); /* lookups are not dispatched */
  EXPECT(lv[0].names_num == 2);
  EXPECT(lookup_name(&lv[0], "aa:bb:cc:dd:ee:01") != NULL &&
         strcmp(lookup_name(&lv[0], "aa:bb:cc:dd:ee:01"), "phone-1.lan") == 0);
  EXPECT(lookup_name(&lv[0], "aa:bb:cc:dd:ee:02") == NULL); /* no name */
  EXPECT(lookup_name(&lv[0], "aa:bb:cc:dd:ee:03") == NULL); /* empty */
  EXPECT(lookup_name(&lv[0], "aa:bb:cc:dd:ee:04") == NULL); /* not text */

  /* A failed call keeps the table; a new reply replaces it. */
  query_dispatch_reply(&names, NULL);
  EXPECT(lv[0].names_num == 2);
  blob_buf_init(&b, 0);
  query_dispatch_reply(&names, b.head);
  EXPECT(lv[0].names_num == 0);

  query_parts_free(&names);
  value_free(&lv[0]);
  blob_buf_free(&b);
}

/* A sorted table: every key found whatever its case, the first in the
 * reply when a key repeats, unknown keys not. */
static void lookup_table_many(void) {
  ubus_value_t lv[1];
  ubus_query_t names = {.name = "names", .values = lv};
  struct blob_buf b = {0};

  memset(lv, 0, sizeof(lv));
  EXPECT(ubus_path_parse(&lv[0].steps, "*.name", NULL, 0) == 0);
  lv[0].name = strdup("name");
  names.values_num = 1;
  blob_buf_init(&b, 0);
  for (int i = 99; i >= 0; i--) {
    char key[24], name[24];
    snprintf(key, sizeof(key), "%s:%02X", i % 2 ? "aa:bb" : "AA:BB", i);
    snprintf(name, sizeof(name), "host-%d", i);
    void *t = blobmsg_open_table(&b, key);
    blobmsg_add_string(&b, "name", name);
    blobmsg_close_table(&b, t);
  }
  void *t = blobmsg_open_table(&b, "aa:bb:07");
  blobmsg_add_string(&b, "name", "later");
  blobmsg_close_table(&b, t);
  query_dispatch_reply(&names, b.head);
  EXPECT(lv[0].names_num == 101);
  for (int i = 0; i < 100; i++) {
    char key[24], want[24];
    snprintf(key, sizeof(key), "aa:bb:%02x", i);
    snprintf(want, sizeof(want), "host-%d", i);
    const char *got = lookup_name(&lv[0], key);
    EXPECT(got != NULL && strcmp(got, want) == 0);
  }
  EXPECT(lookup_name(&lv[0], "aa:bb:ff") == NULL);
  EXPECT(lookup_name(&lv[0], "") == NULL);
  EXPECT(lookup_name(&lv[0], "zz") == NULL);
  query_parts_free(&names);
  value_free(&lv[0]);
  blob_buf_free(&b);
}

/* names: a lookup query "names" with <Value name> Path "*.name", filled
 * from build_hints(). */
static void names_lookup(ubus_query_t *names, ubus_value_t *lv) {
  struct blob_buf b = {0};

  memset(lv, 0, sizeof(*lv));
  EXPECT(ubus_path_parse(&lv->steps, "*.name", NULL, 0) == 0);
  lv->name = strdup("name");
  names->name = "names";
  names->values = lv;
  names->values_num = 1;
  build_hints(&b);
  query_dispatch_reply(names, b.head);
  blob_buf_free(&b);
}

/* usteer-style reply with lower-case MACs and link measurements. */
static void build_usteer(struct blob_buf *b) {
  blob_buf_init(b, 0);
  void *ap = blobmsg_open_table(b, "hostapd.phy1-ap0");
  void *t = blobmsg_open_table(b, "aa:bb:cc:dd:ee:01");
  blobmsg_add_u32(b, "signal", (uint32_t)-61);
  void *m = blobmsg_open_array(b, "measurements");
  void *e = blobmsg_open_table(b, NULL);
  blobmsg_add_u32(b, "rssi", (uint32_t)-55);
  blobmsg_close_table(b, e);
  blobmsg_close_array(b, m);
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, "aa:bb:cc:dd:ee:02");
  blobmsg_add_u32(b, "signal", (uint32_t)-70);
  blobmsg_close_table(b, t);
  t = blobmsg_open_table(b, "aa:bb:cc:dd:ee:05");
  blobmsg_add_u32(b, "signal", (uint32_t)-50);
  blobmsg_close_table(b, t);
  blobmsg_close_table(b, ap);
}

/* Builds q's queries list for mark resolution, runs value_marks_resolve()
 * on every non-lookup value, dispatches reply and restores the list. */
static void resolve_and_dispatch(ubus_query_t **list, size_t n, ubus_query_t *q,
                                 struct blob_buf *b) {
  ubus_query_t **saved = queries;
  size_t saved_num = queries_num;

  queries = list;
  queries_num = n;
  for (size_t i = 0; i < q->values_num; i++)
    EXPECT(value_marks_resolve(q, &q->values[i]) == 0);
  queries = saved;
  queries_num = saved_num;
  stub_reset();
  query_dispatch_reply(q, b->head);
}

static bool dispatched(const char *plugin_instance, double gauge) {
  for (int i = 0; i < stub_dispatches_num; i++)
    if (strcmp(stub_dispatches[i].plugin_instance, plugin_instance) == 0 &&
        stub_dispatches[i].gauge == gauge)
      return true;
  fprintf(stderr, "not dispatched: %s = %g\n", plugin_instance, gauge);
  return false;
}

static void marks_rename_marked_key(void) {
  ubus_value_t lv[1], dv[2];
  ubus_query_t names = {0}, sta = {.name = "sta", .values = dv};
  ubus_query_t *list[] = {&names, &sta};
  struct blob_buf b = {0};

  names_lookup(&names, &lv[0]);
  build_usteer(&b);
  add_value(&sta, "*.*{names.name}.signal", "signal_power", "signal");
  resolve_and_dispatch(list, 2, &sta, &b);
  EXPECT(stub_dispatches_num == 3);
  EXPECT(dispatched("sta-hostapd.phy1-ap0-phone-1.lan", -61));
  EXPECT(dispatched("sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_02", -70)); /* kept */
  EXPECT(dispatched("sta-hostapd.phy1-ap0-Living_Room_TV", -50));    /* clean */
  query_values_clear(&sta);

  /* Without a mark nothing is renamed, even with lookups around. */
  add_value(&sta, "*.*.signal", "signal_power", "signal");
  resolve_and_dispatch(list, 2, &sta, &b);
  EXPECT(dispatched("sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01", -61));
  query_values_clear(&sta);

  /* A mark on the first "*": its key has no name, so it stays; the second
   * "*" is not marked and keeps the MAC. */
  add_value(&sta, "*{names.name}.*.signal", "signal_power", "signal");
  resolve_and_dispatch(list, 2, &sta, &b);
  EXPECT(dispatched("sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01", -61));
  query_values_clear(&sta);

  /* The mark in the middle of the path, before an index "*". */
  add_value(&sta, "*.*{names.name}.measurements[*].rssi", "signal_power",
            "rssi");
  resolve_and_dispatch(list, 2, &sta, &b);
  EXPECT(stub_dispatches_num == 1);
  EXPECT(dispatched("sta-hostapd.phy1-ap0-phone-1.lan-0", -55));
  query_values_clear(&sta);

  query_parts_free(&names);
  value_free(&lv[0]);
  blob_buf_free(&b);
}

static void marks_two_wildcards(void) {
  ubus_value_t lv[1], av[1], dv[1];
  ubus_query_t names = {0}, aps = {.name = "aps", .values = av};
  ubus_query_t sta = {.name = "sta", .values = dv};
  ubus_query_t *list[] = {&names, &aps, &sta};
  struct blob_buf b = {0};

  names_lookup(&names, &lv[0]);
  memset(av, 0, sizeof(av));
  EXPECT(ubus_path_parse(&av[0].steps, "*.band", NULL, 0) == 0);
  av[0].name = strdup("band");
  aps.values_num = 1;
  blob_buf_init(&b, 0);
  void *t = blobmsg_open_table(&b, "hostapd.phy1-ap0");
  blobmsg_add_string(&b, "band", "5g");
  blobmsg_close_table(&b, t);
  query_dispatch_reply(&aps, b.head);

  build_usteer(&b);
  add_value(&sta, "*{aps.band}.*{names.name}.signal", "signal_power", "signal");
  resolve_and_dispatch(list, 3, &sta, &b);
  EXPECT(dispatched("sta-5g-phone-1.lan", -61));
  EXPECT(dispatched("sta-5g-aa_bb_cc_dd_ee_02", -70));
  query_values_clear(&sta);

  query_parts_free(&names);
  query_parts_free(&aps);
  value_free(&lv[0]);
  value_free(&av[0]);
  blob_buf_free(&b);
}

/* Builds q's values from a root and leaves through value_build(), the way
 * query_config() does. leaves[i] NULL: a <Value> without Path. */
static int build_from(ubus_query_t *q, const char *root, const char **leaves,
                      size_t n) {
  int status = 0;
  ubus_path_t steps = {0};

  q->root = root != NULL ? strdup(root) : NULL;
  if (root != NULL)
    EXPECT(ubus_path_parse(&steps, root, NULL, 0) == 0);
  for (size_t i = 0; i < n; i++) {
    ubus_value_t *v = &q->values[q->values_num++];
    memset(v, 0, sizeof(*v));
    v->path = leaves[i] != NULL ? strdup(leaves[i]) : NULL;
    v->type = strdup("gauge");
    v->ds_type = DS_TYPE_GAUGE;
    if (value_build(q, &steps, v) != 0)
      status = -1;
  }
  ubus_path_free(&steps);
  return status;
}

static void build_clear(ubus_query_t *q) {
  query_parts_free(q);
  for (size_t i = 0; i < q->values_num; i++)
    value_free(&q->values[i]);
  q->values_num = 0;
  sfree(q->root);
}

static void root_and_leaf(void) {
  ubus_value_t dv[4];
  ubus_query_t q = {.name = "sta", .values = dv};
  struct blob_buf b = {0};

  build_usteer(&b);
  const char *leaves[] = {"signal", "measurements[0].rssi", NULL};
  EXPECT(build_from(&q, "*.*", leaves, 2) == 0);
  EXPECT(strcmp(dv[0].path, "*.*.signal") == 0);
  EXPECT(strcmp(dv[1].path, "*.*.measurements[0].rssi") == 0);
  stub_reset();
  query_dispatch_reply(&q, b.head);
  /* Same names as the whole paths give. */
  EXPECT(dispatched("sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01", -61));
  EXPECT(dispatched("sta-hostapd.phy1-ap0-aa_bb_cc_dd_ee_01", -55));
  EXPECT(strcmp(stub_dispatches[0].type_instance, "signal") == 0);
  build_clear(&q);

  /* A leaf starting with "[" is joined without a dot. */
  const char *bracket[] = {"[\"signal\"]"};
  EXPECT(build_from(&q, "*.*", bracket, 1) == 0);
  EXPECT(strcmp(dv[0].path, "*.*[\"signal\"]") == 0);
  build_clear(&q);

  /* No Path under a root: the value is the root itself. */
  EXPECT(build_from(&q, "@.*.*.signal", leaves + 2, 1) == 0);
  EXPECT(strcmp(dv[0].path, "@.*.*.signal") == 0);
  stub_reset();
  query_dispatch_reply(&q, b.head);
  EXPECT(stub_dispatches_num == 3);
  build_clear(&q);

  /* Leaves take no prefix; without a root a value needs a Path. */
  const char *prefixed[] = {"@.signal"};
  EXPECT(build_from(&q, "*.*", prefixed, 1) == -1);
  build_clear(&q);
  EXPECT(build_from(&q, NULL, leaves + 2, 1) == -1);
  build_clear(&q);
  blob_buf_free(&b);
}

static void lookup_rules(void) {
  ubus_value_t dv[1];
  ubus_query_t q = {.name = "names", .values = dv};
  const char *two[] = {"*.*.name"}, *none[] = {"name"}, *marked[] = {"*{a.b}"};

  for (int i = 0; i < 3; i++) {
    const char **leaf = i == 0 ? two : i == 1 ? none : marked;
    memset(dv, 0, sizeof(dv));
    dv[0].path = strdup(leaf[0]);
    dv[0].name = strdup("name");
    q.values_num = 1;
    EXPECT(value_build(&q, &(ubus_path_t){0}, &dv[0]) == -1);
    value_free(&dv[0]);
  }
  memset(dv, 0, sizeof(dv));
  dv[0].path = strdup("*.name");
  dv[0].name = strdup("name");
  EXPECT(value_build(&q, &(ubus_path_t){0}, &dv[0]) == 0);
  value_free(&dv[0]);
}

static void mark_resolution(void) {
  ubus_value_t lv[2], nv[1], dv[1];
  ubus_query_t q1 = {.name = "names", .values = lv};
  ubus_query_t q2 = {.name = "net.lan", .values = nv}; /* a dot in the name */
  ubus_query_t q3 = {.name = "sta", .values = dv};
  ubus_query_t *list[3] = {&q1, &q2, &q3};
  ubus_query_t **saved = queries;
  size_t saved_num = queries_num;

  memset(lv, 0, sizeof(lv));
  memset(nv, 0, sizeof(nv));
  memset(dv, 0, sizeof(dv));
  lv[0].name = "name";
  lv[1].name = "ip";
  nv[0].name = "host";
  q1.values_num = 2;
  q2.values_num = 1;
  queries = list;
  queries_num = 3;
  /* Always "query.lookup", split at the last dot; nothing is guessed. */
  EXPECT(mark_resolve("names.name") == &lv[0]);
  EXPECT(mark_resolve("names.ip") == &lv[1]);
  EXPECT(mark_resolve("net.lan.host") == &nv[0]);
  EXPECT(mark_resolve("names.mac") == NULL);
  EXPECT(mark_resolve("other.name") == NULL);

  const char *paths[] = {"*.*{names.ip}.x", "*{names.nosuch}.x",
                         "*{nosuch.name}.x"};
  for (int i = 0; i < 3; i++) {
    EXPECT(ubus_path_parse(&dv[0].steps, paths[i], NULL, 0) == 0);
    EXPECT(value_marks_resolve(&q3, &dv[0]) == (i == 0 ? 0 : -1));
    if (i == 0)
      EXPECT(dv[0].marks[0] == NULL && dv[0].marks[1] == &lv[1]);
    ubus_path_free(&dv[0].steps);
    sfree(dv[0].marks);
  }
  queries = saved;
  queries_num = saved_num;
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

/* One reply of a shared call feeds every query of the call, in config
 * order: a lookup before a query that marks with it names the series from
 * the same reply. */
static void shared_reply_dispatches_all(void) {
  ubus_value_t nv[1], sv[1], mv[1];
  ubus_query_t names = {.name = "names", .values = nv};
  ubus_query_t sta = {.name = "sta", .values = sv};
  ubus_query_t lm = {.name = "lm", .values = mv};
  ubus_query_t *list[] = {&names, &sta, &lm};
  ubus_call_t call = {.queries = list, .queries_num = 3};
  struct blob_buf b = {0};

  memset(nv, 0, sizeof(nv));
  EXPECT(ubus_path_parse(&nv[0].steps, "[\"hostapd.phy1-ap0\"].*.name", NULL,
                         0) == 0);
  nv[0].name = strdup("name");
  names.values_num = 1;
  add_value(&sta, "*.*{names.name}.signal", "signal_power", "signal");
  add_value(&lm, "*.*{names.name}.measurements[*].rssi", "signal_power",
            "rssi");
  ubus_query_t **saved = queries;
  size_t saved_num = queries_num;
  queries = list;
  queries_num = 3;
  EXPECT(value_marks_resolve(&sta, &sv[0]) == 0);
  EXPECT(value_marks_resolve(&lm, &mv[0]) == 0);
  queries = saved;
  queries_num = saved_num;

  blob_buf_init(&b, 0);
  void *ap = blobmsg_open_table(&b, "hostapd.phy1-ap0");
  void *t = blobmsg_open_table(&b, "aa:bb:cc:dd:ee:01");
  blobmsg_add_string(&b, "name", "phone-1.lan");
  blobmsg_add_u32(&b, "signal", (uint32_t)-61);
  void *m = blobmsg_open_array(&b, "measurements");
  void *e = blobmsg_open_table(&b, NULL);
  blobmsg_add_u32(&b, "rssi", (uint32_t)-55);
  blobmsg_close_table(&b, e);
  blobmsg_close_array(&b, m);
  blobmsg_close_table(&b, t);
  blobmsg_close_table(&b, ap);

  call.req.priv = &call;
  stub_reset();
  query_reply(&call.req, 0, b.head);
  EXPECT(stub_dispatches_num == 2);
  EXPECT(dispatched("sta-hostapd.phy1-ap0-phone-1.lan", -61));
  EXPECT(dispatched("lm-hostapd.phy1-ap0-phone-1.lan-0", -55));

  query_values_clear(&sta);
  query_values_clear(&lm);
  query_parts_free(&names);
  value_free(&nv[0]);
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

static int dispatch_compare(const void *a, const void *b) {
  const stub_dispatch_t *x = a, *y = b;
  int c = strcmp(x->plugin_instance, y->plugin_instance);
  if (c == 0)
    c = strcmp(x->type, y->type);
  if (c == 0)
    c = strcmp(x->type_instance, y->type_instance);
  if (c == 0)
    c = memcmp(&x->derive, &y->derive, sizeof(x->derive));
  if (c == 0)
    c = memcmp(&x->gauge, &y->gauge, sizeof(x->gauge));
  return c;
}

/* The walk tree must dispatch exactly what walking each value alone does,
 * in any order. */
static void tree_equals_single_walks(ubus_query_t *q, struct blob_attr *msg) {
  static stub_dispatch_t tree[STUB_MAX];

  stub_reset();
  query_dispatch_reply(q, msg);
  int n = stub_dispatches_num;
  memcpy(tree, stub_dispatches, sizeof(tree));
  stub_reset();
  for (size_t i = 0; i < q->values_num; i++) {
    /* A fresh context per value: no name is reused across values here. */
    dispatch_ctx_t d = {.vl = VALUE_LIST_INIT};
    sstrncpy(d.vl.plugin, "ubus", sizeof(d.vl.plugin));
    reply_walk(q, &q->values[i], msg, dispatch_leaf, &d);
  }
  EXPECT(stub_dispatches_num == n);
  if (stub_dispatches_num != n || n >= STUB_MAX)
    return;
  qsort(tree, (size_t)n, sizeof(*tree), dispatch_compare);
  qsort(stub_dispatches, (size_t)n, sizeof(*tree), dispatch_compare);
  for (int i = 0; i < n; i++)
    EXPECT(dispatch_compare(&tree[i], &stub_dispatches[i]) == 0);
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
      if (ubus_path_parse(&v->steps, paths[i], NULL, 0) != 0)
        continue;
      v->path = paths[i];
      v->type = (char *)types[fuzz_next() % STATIC_ARRAY_SIZE(types)];
      EXPECT(value_names_set(&q, v) == 0);
      const data_set_t *ds = plugin_get_ds(v->type);
      const data_source_t *source = ds != NULL ? ds->ds : NULL;
      v->ds_type = source != NULL ? source->type : DS_TYPE_GAUGE;
      q.values_num++;
    }

    tree_equals_single_walks(&q, b.head);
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
  walk_deep_wildcards();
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
  acl_grants();
  acl_missing();
  acl_shipped();
  dup_detect();
  dispatch_reply();
  dispatch_counter_skips_negative();
  lookup_table();
  lookup_table_many();
  marks_rename_marked_key();
  marks_two_wildcards();
  root_and_leaf();
  lookup_rules();
  mark_resolution();
  same_call_rules();
  calls_grouping();
  shared_reply_dispatches_all();
  fuzz_replies();
  if (unit_failures) {
    fprintf(stderr, "unit: %d failure(s)\n", unit_failures);
    return 1;
  }
  printf("unit: all passed\n");
  return 0;
}
